#pragma once
#include "Diagnostics/MemoryAccounting/CatalogWorkerSources.h"
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunCatalogWorkers(const std::filesystem::path &report)
{
  using Sources=CatalogWorkerSources;
  using Setup=CooperativeTerrainHandoffSourceProbe;
  Json out={{"status","FAIL"}};
  TerrainPublicEditContext context;
  try
  {
    context.Init();
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json") &&
            UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json") &&
            UWorldGenPack::LoadPackId("default"),"worker content");
    UWorld w(nullptr,nullptr),coop(nullptr,nullptr);
    const std::array<const UWorld*,1> one{&w}, second{&coop},missing{nullptr};
    const std::array<const UWorld*,3> all{&w,&coop,&w};
    const auto fresh=Sources::Read(one);
    Require(fresh && !Sources::Read(missing),"lazy world and absent owner");
    Setup::Configure(w,report.string()+".main");
    Setup::Configure(coop,report.string()+".coop");
    Require(w.Streaming->InitChunkScheduler(w),"generation and IO setup");
    w.EnsureAsyncRelightBuilder();
    auto &mesh=w.GetMeshService().GetCache();
    mesh.SetMeshCompletedCapacity(7);
    w.AsyncRelight->SetCompletedCapacity(5);
    const auto ordinary=Sources::Read(one).value();
    Require(ordinary.mesh_capacity==7 && ordinary.relight_capacity==5 &&
            ordinary.pools>=5 && ordinary.workers>=ordinary.pools,"member capacities");
    mesh.SetMeshCompletedCapacity(0);
    Require(!Sources::Read(all),"lossless mesh is not a finite limit");
    mesh.SetMeshCompletedCapacity(11);
    w.AsyncRelight->SetCompletedCapacity(0);
    Require(!Sources::Read(all),"lossless relight is not a finite limit");
    w.AsyncRelight->SetCompletedCapacity(3);
    w.ReturnedRelightResult.emplace();
    const auto returned=Sources::Read(one).value();
    Require(returned.relight_returned==1 && returned.Domain()->relight_completed_slots==4,
            "returned relight survives a refilled completion ring");
    w.ReturnedRelightResult.reset();
    coop.BeginCooperativeCreate("unused-worker-source",false);
    auto settings=coop.GetProceduralSettings();
    settings.AsyncChunkGeneration=true;
    coop.SetProceduralSettings(settings);
    auto &op=*coop.CoopSession;
    op.InitGenerationGrid(coop,true);
    op.AdvanceParallelGeneration(coop,1);
    CooperativeTerrainWorkerSourceProbe::Wait(op);
    const auto pool=op.GetGenerationPoolDomain();
    const auto a=Sources::Read(one).value(), b=Sources::Read(second).value();
    const auto joined=Sources::Read(all).value();
    Require(a.mesh_capacity==11 && a.relight_capacity==3 && !a.relight_returned &&
            joined.worlds==2 && joined.pools==a.pools+b.pools &&
            joined.workers==a.workers+b.workers && pool.workers &&
            joined.cooperative==pool.workers && joined.scheduling==1,"unique physical pools");
    const auto domain=joined.Domain().value();
    const auto bound=BoundCatalogOwnerSource(domain);
    Require(domain.persistence_owners==2 && domain.save_receipts==512 &&
            domain.cooperative_sessions==a.sessions+b.sessions && b.sessions==1 &&
            bound.save_catalog_slots==514+joined.sessions,"shared world aliases do not duplicate save owners");
    auto invalid=joined;
    invalid.receipt_limit=0;
    Require(!invalid.Domain(),"missing receipt cap rejected");
    invalid=joined;
    invalid.receipts=joined.receipt_limit+1;
    Require(!invalid.Domain(),"over-cap receipt source rejected");
    invalid=joined;
    invalid.worlds=SIZE_MAX;
    Require(!invalid.Domain(),"overflowing world count rejected");
    Require(!bound.supported && !bound.overflow && domain.completed_capacities_positive &&
            bound.shared_work_catalog_slots==32 && bound.cooperative_content_slots==4*(3*pool.workers+1) &&
            bound.completed_catalog_slots==2*(11+b.mesh_capacity)+3+b.relight_capacity,
            "catalog counts without implicit caller coverage");
    auto &admission=UPipelineAdmission::Get();
    Require(!admission.WorkSlotsInUse() && joined.work_limit==8,"idle shared admission");
    {
      struct Credits {
        UPipelineAdmission &owner;
        size_t held{};
        bool acquire(){if(!owner.TryAcquireWorkSlot())return false;++held;return true;}
        void release(){owner.ReleaseWorkSlot();--held;}
        ~Credits(){while(held)release();}
      } credits{admission};
      for(size_t i=0;i<joined.work_limit;++i) Require(credits.acquire(),"fill shared work");
      Require(!credits.acquire(),"excess work was admitted");
      {
        observation::Scope stop(0);
        const auto saturated=Sources::Read(all);
        Require(saturated && saturated->work_limit==joined.work_limit &&
                saturated->workers==joined.workers && !observation::Snapshot().attempts,
                "passive saturated read");
      }
      credits.release();
      Require(credits.acquire(),"shared work resume");
    }
    Require(!admission.WorkSlotsInUse(),"release all shared credits");
    Require(w.TryAbandonTerrainForWorldReplace() && coop.TryAbandonTerrainForWorldReplace(),
            "worker retirement");
    // Cancel clears logical work but keeps the cooperative pool alive.
    const auto cancelled=Sources::Read(all).value();
    const auto held=op.GetGenerationPoolDomain();
    const auto state=op.ReadTerrainWorkerSource(coop);
    Require(!w.Streaming->GetChunkScheduler() && !op.Active && pool.identity==held.identity &&
            !held.pending && !held.active && !state.inflight && !state.ready &&
            cancelled.cooperative==pool.workers && cancelled.pools<joined.pools &&
            cancelled.workers<joined.workers,"cancelled cooperative pool still charged");
    op.BeginCreate(coop,"unused-worker-reset",false);
    const auto end=Sources::Read(all).value();
    Require(!op.GetGenerationPoolDomain().identity && !end.cooperative && !end.scheduling &&
            end.pools+1==cancelled.pools && end.workers+pool.workers==cancelled.workers,
            "physical cooperative pool released at operation reset");
    out["saves"]={{"slots",bound.save_catalog_slots},{"sessions",joined.sessions},
        {"persistence",domain.persistence_owners},{"receipt_limit",joined.receipt_limit}};
    out["counts"]={{"worlds",joined.worlds},{"pools",joined.pools},{"workers",joined.workers},
      {"retired_pools",joined.pools-end.pools},{"cooperative",joined.cooperative},
      {"cancelled_workers",cancelled.workers},{"reset_workers",end.workers},
      {"coop_roots",bound.cooperative_content_slots},{"shared_roots",bound.shared_work_catalog_slots},
      {"completed_roots",bound.completed_catalog_slots},{"mesh",domain.mesh_completed_slots},
      {"relight",domain.relight_completed_slots},{"returned_relight",returned.relight_returned},
      {"lazy_pools",fresh->pools},{"whole_domain",bound.supported}};
    out["status"]="PASS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
