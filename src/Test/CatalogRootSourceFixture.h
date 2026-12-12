#pragma once
#include "WorldGen/Core/CatalogRootSources.h"
#include "WorldGen/Core/WorldGenPublicationHistory.h"
#include "WorldGen/Core/CatalogThreadReads.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace cutum
{
inline nlohmann::json CatalogAliasControls()
{
  using Registry=UBiomeDefinitionRegistry;
  const BiomeKey name="test:retained";
  auto registry=std::make_shared<Registry>(std::vector<BiomeKey>{name});
  std::weak_ptr<const Registry> weak=registry;
  auto pack=std::make_shared<WorldGenPack>();
  pack->BiomeRegistry=registry;
  BiomeKeyRef key(std::shared_ptr<const BiomeKey>(registry,registry->Key(registry->Find(name))));
  CatalogRootSources active,missing,wrong,retained,mismatch,ambiguous;
  WorldGenContentSnapshot content;
  content.Pack=pack;
  content.Biomes=registry;
  active.Content(content);
  active.Alias(key,{weak});
  content.Biomes.reset();
  mismatch.Content(content);
  content.Pack.reset();
  missing.Content({});
  missing.Alias(key,{});
  wrong.Content({});
  wrong.Alias(BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,&name)),{weak});
  ambiguous.Library(registry);
  ambiguous.Library(std::shared_ptr<const Registry>(registry.get(),[](const Registry *){}));
  pack.reset();
  registry.reset();
  retained.Content({});
  retained.Alias(BiomeKeyRefForId(BiomeId::Plains),{});
  const bool builtin=retained.Valid() && !retained.Escaped();
  retained.Alias(key,{weak});
  retained.Alias(key,{weak});
  const bool once=retained.Valid() && retained.Escaped()==1 && !weak.expired();
  key={};
  return {{"builtin",builtin},{"active_once",active.Valid() && !active.Escaped()},
      {"missing_rejected",!missing.Valid()},{"wrong_rejected",!wrong.Valid()},
      {"ambiguous_rejected",!ambiguous.Valid()},{"mismatch_rejected",!mismatch.Valid()},
      {"retained_once",once},{"released",weak.expired()}};
}

inline nlohmann::json CatalogThreadControls(const CatalogRootSources &roots)
{
  using Lifetime=CatalogThreadLifetime;
  const auto base=Lifetime::Read();
  const auto start=roots.Threads();
  if (!start) return nullptr;
  const auto &d=start->domain;
  const auto rejects=[&](Lifetime v){return !CatalogThreadSources::Join(d,v,v);};
  auto missing=base, detached=base, huge=base, uncovered=base;
  missing.callers=0;
  detached.known=false;
  huge.workers=SIZE_MAX;
  uncovered.workers=0;
  bool nested=false,overlap=false,restored=false,joined=false;
  std::atomic<bool> worker{false};
  {
    Lifetime::Caller inner;
    nested=Lifetime::Read().epoch==base.epoch;
    UJobThreadPool replacement(2,"CatalogReplacement");
    replacement.Enqueue([&]{
      UCatalogThreadReadsScope reads;
      UWorldGenContentPinScope pin(CaptureWorldGenContentSnapshot());
      const auto now=Lifetime::Read();
      worker=now.known && now.workers==base.workers+2 && !Lifetime::Calling() &&
          GetPinnedWorldGenContent()==&pin.Get() && bool(pin.Get().Pack);
    });
    replacement.WaitIdle();
    const auto during=roots.Threads();
    overlap=during && during->domain.pool_workers==d.pool_workers &&
        during->domain.constructing_workers==d.constructing_workers+2 &&
        during->owners.thread_reader_slots==start->owners.thread_reader_slots+14 &&
        during->owners.pin_slots==start->owners.pin_slots+8 &&
        during->text.copies==start->text.copies+12;
  }
  const auto retired=Lifetime::Read();
  restored=retired.known && retired.workers==base.workers && retired.callers==base.callers;
  {
    UJobThreadPool retiring(1,"CatalogRetirement");
    retiring.ShutdownForProcessExit(std::chrono::seconds(5));
    joined=Lifetime::Read().workers==base.workers;
  }
  const auto end=Lifetime::Read();
  const auto layout=GetPipelineWeakShellLayout();
  return {{"callers",d.calling_threads},{"workers",base.workers},{"extra",d.constructing_workers},
      {"readers",start->owners.thread_reader_slots},{"pins",start->owners.pin_slots},
      {"names",start->text.name_threads},{"copies",start->text.copies},
      {"shared",d.shared_work_slots},{"coop",d.cooperative_workers},{"locals",d.cooperative_scheduling_locals},
      {"weak_sizes",layout.requests},{"weak_bytes",start->shells.requested_upper},
      {"checks",{{"nested",nested},{"worker",worker.load()},{"overlap",overlap},
          {"retired",restored},{"joined",joined && end.workers==base.workers && end.known},
          {"changed",!CatalogThreadSources::Join(d,base,end)},{"missing",rejects(missing)},
          {"detached",rejects(detached)},{"overflow",rejects(huge)},{"uncovered",rejects(uncovered)},
          {"partial",!start->owners.supported && !d.caller_domain_known && !d.source_profile_known}}}};
}

template<class Core,class App,class Launcher>
void WriteCatalogRootSources(const Core &core,const App &app,const Launcher &launcher,
    const char *entrypoint,const char *phase)
{
  const auto *dir=std::getenv("CUBA_CATALOG_ROOT_SOURCE");
  if (!dir || !*dir) return;
  CatalogRootSources roots;
  roots.Content(CaptureWorldGenContentSnapshot());
  roots.Core(&core);
  roots.Application(&app);
  const auto visit=[&] {
    roots.World(launcher.world.get());
    roots.Geometry(launcher.geometry.get());
    roots.BlockStorage(launcher.blocks,"launcher");
    roots.TextureBases(launcher.bases);
    roots.TextureCubes(launcher.cubes);
    roots.Library(launcher.objects);
  };
  visit();
  const auto resources=roots.Resources(),worlds=roots.Worlds();
  visit();
  const auto domain=roots.Domain();
  nlohmann::json report={{"phase",phase},{"entrypoint",entrypoint},{"active",roots.activeSlots},
      {"worlds",worlds},{"resources",resources},{"catalogs",roots.catalogs},
      {"stable",resources==roots.Resources() && worlds==roots.Worlds()},
      {"launcher",launcher.core && launcher.core->get()==&core && launcher.application &&
          launcher.application->get()==&app && bool(launcher.world)},
      {"valid",roots.Valid()},{"controls",CatalogAliasControls()},{"joined",bool(domain)}};
  WorldGenPublicationHistory::Sample versions;
  const bool observed=WorldGenPublicationHistory::Read(CaptureWorldGenContentSnapshot(),versions);
  report["worldgen_history"]={{"matched",observed},{"old_packs",versions.oldPacks},
      {"old_features",versions.oldFeatures},{"old_refs",versions.oldRefs},
      {"capacity",WorldGenPublicationHistory::Capacity},{"inline_bytes",sizeof(WorldGenPublicationHistory)},
      {"observer_bytes",WorldGenPublicationHistory::ObserverBytes()}};
  if (domain)
  {
    report["workers"]=domain->pool_workers;
    report["threads"]=CatalogThreadControls(roots);
    report["saves"]={{"receipt_limit",domain->save_receipts},
        {"persistence",domain->persistence_owners},{"sessions",domain->cooperative_sessions},
        {"slots",BoundCatalogOwnerSource(*domain).save_catalog_slots}};
    const auto &m=roots.Mesh();
    const auto budget=UPipelineAdmission::Get().ReadReservations();
    report["mesh"]={{"caches",m.caches},{"geometry",m.geometry},{"light",m.light},
        {"cache_leases",m.cache_leases},{"backend_leases",m.backend_leases},{"references",m.references},
        {"memo_inputs",m.memo_inputs},{"memo_proofs",m.memo_proofs},{"published",m.proofs},
        {"extra_proofs",m.ExtraProofs().value()},{"proof_revision",m.proof_owners.revision},
        {"proofs",domain->no_surface_proofs},{"capture_max",domain->capture_snapshots},
        {"captures",m.captures},{"awaiting",m.awaiting},{"awaiting_max",domain->awaiting_results},
        {"awaiting_bytes",m.awaiting_bytes},{"pending",m.pending},{"pending_max",domain->pending_gpu},
        {"gpu_limit",budget.gpu_pending_limit},{"gpu_minimum",CatalogMeshSources::PacketMinimum},
        {"snapshot_limit",budget.snapshot_limit},{"result_limit",budget.result_limit}};
    if (const auto fields=roots.Fields())
      report["lighting"]={{"fields",domain->installed_fields},{"memos",domain->world_memos},
          {"weak_entries",fields->weak_entries},{"weak_limit",fields->weak_limit},
          {"publication_slots",BoundCatalogOwnerSource(*domain).publication_catalog_slots}};
    report["member_worlds"]=domain->worlds;
    report["member_resources"]=domain->resource_roots;
    report["whole_supported"]=BoundCatalogOwnerSource(*domain).supported;
  }
  std::ofstream(std::filesystem::path(dir)/(std::string(phase)+".json"))<<report.dump(2);
}
}
