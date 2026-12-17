#pragma once
#include "Test/ColumnRetentionOwnerSourceFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunIndexedCoarseBounds(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K02_complete",false},{"M06_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual generation content");
    const auto root=std::filesystem::path(report.string()+".data");
    {
      UWorld world(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,root/"generation");
      auto *scheduler=world.Streaming->GetChunkScheduler();Require(scheduler,"real world-owned generation scheduler");
      const auto initial=scheduler->GetGenerationOwnerSourceSnapshot();Require(initial.PendingColumnsUpper()==2048&&initial.states==0,"actual configured metadata bound independent of empty census");
      scheduler->SetMetadataCapacity(2);const glm::ivec3 a(-30,0,40),b(-31,0,41),c(-32,0,42);
      Require(scheduler->RequestLoad(a,20,world.GetProceduralSettings())&&scheduler->RequestLoad(b,20,world.GetProceduralSettings()),"actual two admitted generation requests");
      Require(!scheduler->RequestLoad(c,20,world.GetProceduralSettings()),"real configured metadata pressure refuses third key");
      const auto accepted=scheduler->GetGenerationOwnerSourceSnapshot();Require(accepted.PendingColumnsUpper()==2&&accepted.states==2&&accepted.owner==scheduler&&scheduler->IsPending(a)&&scheduler->IsPending(b)&&!scheduler->IsPending(c),"actual pending guards covered by state-cap source");
      const auto guard=world.Streaming->ReadColumnRetentionOwnerSource(world,{a.x,a.z},{0,0,0},0);Require(guard.Known()&&guard.owners==4,"actual coarse generation guard owns admitted key");
      size_t requests;bool passive=true;
      {observation::Scope denied(0);for(int n=0;n<8;++n){const auto s=scheduler->GetGenerationOwnerSourceSnapshot();passive&=s.PendingColumnsUpper()==2&&s.states==2&&s.owner==scheduler&&scheduler->IsPending(a)&&scheduler->IsPending(b);}requests=observation::Snapshot().attempts;}
      Require(passive&&!requests,"generation numeric/actual guard queries allocate0");
      scheduler->SetMetadataCapacity(1);Require(!scheduler->GetGenerationOwnerSourceSnapshot().PendingColumnsUpper()&&scheduler->IsPending(a)&&scheduler->IsPending(b),"cap decrease rejects qualification and retains accepted work");
      scheduler->SetMetadataCapacity(2);Require(scheduler->GetGenerationOwnerSourceSnapshot().PendingColumnsUpper()==2,"exact cap restoration qualifies");
      auto missing=accepted;missing.covered&=~2u;Require(!missing.PendingColumnsUpper(),"missing actual capacity source rejects");
      scheduler->CancelAllPending(std::chrono::milliseconds(0));Require(!scheduler->IsPending(a)&&!scheduler->IsPending(b),"actual cancellation releases pending guards");
      pass("X01",{{"default_state_capacity",2048},{"active_request_capacity",initial.request_capacity},{"configured_capacity",2},{"accepted_requests",2},{"third_refused",true},{"cap_decrease_preserved_work",true},{"missing_source_rejected",true},{"cancelled_guards",true},{"queries",8},{"query_requests",requests}});
    }
    {
      UWorld world(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(world,root/"io");auto &p=*world.Persistence;
      const auto idle=p.ReadTerrainIoInstallSource(world);Require(idle.CoarseGuardColumnsUpper()==544&&p.IsTerrainIoInstallSourceCurrent(world,idle)&&idle.reads.plans==0&&idle.saves.batches==0&&idle.saves.markers==0,"actual idle IO has configured future guard bound544");
      const glm::ivec3 ground(-32,0,42);TerrainReadAdmissionSourceProbe::BadFrame(world,ground);auto &io=TerrainReadAdmissionSourceProbe::ActualIo(world);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      Require(p.RequestAsyncTerrainColumnLoad(world,ground,91001)==TerrainColumnRead::Pending,"real accepted cold read plan");
      const auto active=p.ReadTerrainIoInstallSource(world);Require(active.CoarseGuardColumnsUpper()==544&&p.IsTerrainIoInstallSourceCurrent(world,active)&&!p.IsTerrainIoInstallSourceCurrent(world,idle)&&p.HasTerrainColumnIoOwner(ground),"real IO guard and current source after admission");
      const auto guard=world.Streaming->ReadColumnRetentionOwnerSource(world,{ground.x,ground.z},{0,0,0},0);Require(guard.Known()&&guard.owners==16,"actual coarse IO protection bit");
      const auto clock=active.resident.clock.lock();const auto refs=clock.use_count();size_t requests;bool passive=true;
      {observation::Scope denied(0);for(int n=0;n<8;++n){const auto s=p.ReadTerrainIoInstallSource(world);passive&=s.CoarseGuardColumnsUpper()==544&&p.IsTerrainIoInstallSourceCurrent(world,s)&&p.HasTerrainColumnIoOwner(ground)&&clock.use_count()==refs;}requests=observation::Snapshot().attempts;}
      Require(passive&&!requests&&clock.use_count()==refs,"IO bound queries allocate0 and preserve actual owners");
      auto missing=active;missing.reads.covered&=~1u;Require(!missing.CoarseGuardColumnsUpper(),"missing IO cap source rejects");
      auto overflow=active;overflow.reads.plan_limit=SIZE_MAX;overflow.reads.owner_limit=SIZE_MAX;Require(!overflow.CoarseGuardColumnsUpper(),"checked IO indexed sum rejects overflow");
      p.CancelAsyncTerrainColumnLoad(world,ground);gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(5)),"actual IO worker cancellation completes");io.NoteLoadCancellation();io.DiscardCancelledLoads();
      Require(io.GetOutstandingLoadCount()==0&&!p.HasTerrainColumnIoOwner(ground),"actual cancel ACK releases coarse IO guard");
      pass("X02",{{"read_plan_limit",idle.reads.plan_limit},{"save_batch_limit",idle.saves.batch_limit},{"save_marker_limit",idle.saves.marker_limit},{"coarse_columns_upper",544},{"idle_plans",idle.reads.plans},{"active_plans",active.reads.plans},{"actual_guard_bit",16},{"old_source_rejected",true},{"queries",8},{"query_requests",requests},{"strong_count_preserved",true},{"missing_source_rejected",true},{"overflow_rejected",true},{"actual_cancel_ack",true}});
    }
    out["status"]="PASS_CURRENT_GENERATION_IO_CONTRIBUTIONS_TERRAIN_RELIGHT_AND_K02_JOIN_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
