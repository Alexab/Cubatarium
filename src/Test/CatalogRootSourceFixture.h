#pragma once
#include "App/CatalogApplyEntry.h"
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "Diagnostics/MemoryAccounting/CatalogRootSources.h"
#include "Diagnostics/MemoryAccounting/CatalogMemberProjection.h"
#include "Diagnostics/MemoryAccounting/CatalogResourceProjection.h"
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/CatalogThreadReads.h"
#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
#include "Core/Memory/GlogResourceSource.h"
#include "Core/Memory/RuntimeSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/RuntimeCoreInlineLayout.h"
// Internal query of the pinned desktop library. Export only the capacity,
// never the text. The string is initialized before the application starts.
namespace google { inline namespace glog_internal_namespace_ {
const std::string &MyUserName();
} }
#endif
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>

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
  auto library=std::make_shared<UObjectLibrary>();
  ambiguous.Library(library);
  ambiguous.Library(std::shared_ptr<const UObjectLibrary>(library.get(),[](const UObjectLibrary *){}));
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

#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
inline nlohmann::json CatalogRegisteredStorage(const CatalogThreadSources &source)
{
  const auto epoch=CatalogThreadLifetime::Read();
  const auto seats=source.owners.thread_upper;
  if (!epoch.known || epoch.epoch!=source.epoch || !seats) return nullptr;
  const auto layout=GetRuntimeCoreInlineLayout();
  std::array<size_t,8> message{};
  GlogResourceCensus resources{};
  if (!CubatariumGlogMessageSourceLayout(message.data(),message.size()) ||
      !CubatariumGlogResourceSource(resources.data(),resources.size())) return nullptr;
  // One non-nested message per registered seat is an explicit scenario.
  // Attach noise separately in the reader to avoid constructing a TLS cache.
  RuntimeMessageSourceDomain domain{seats,seats,1,0,true,true};
  const auto messages=BoundRuntimeMessageSource(message,0,0,true,domain);
  RuntimeInlineDomain cells{};
  cells.os_threads=seats;
  cells.thread_domain_known=cells.coverage_known=cells.base_known=true;
  const auto compose=[&]{
    return ComposeRuntimeInline(layout,cells,messages.named_static_inline,messages.named_tls_inline);
  };
  const auto independent=compose();
  const auto reader=static_cast<size_t>(RuntimeInlineCell::Readers);
  cells.already_counted[reader]=1;
  const auto shared=compose();
  cells.already_counted[reader]=seats+1;
  const bool excess=!compose().supported;
  cells.already_counted[reader]=0;
  cells.coverage_known=false;
  const bool unknown=!compose().supported;
  cells.coverage_known=true;
  cells.os_threads=SIZE_MAX;
  const bool overflow=compose().overflow;
  domain.callback_and_nesting_known=false;
  const bool missing=!BoundRuntimeMessageSource(message,0,0,true,domain).supported;
  const auto &user=google::MyUserName();
  const auto end=CatalogThreadLifetime::Read();
  if (!end.known || end.epoch!=epoch.epoch || !messages.supported || messages.overflow ||
      !independent.supported || independent.overflow || !shared.supported || shared.overflow) return nullptr;
  return {{"epoch",epoch.epoch},{"seats",seats},{"shells",source.shells.requested_upper},
      {"widths",layout.widths},{"messages",message},{"resources",resources},
      {"username_capacity",user.capacity()},{"message_requests",messages.message_heap_upper},
      {"independent",independent.joined_named_inline},{"shared_reader",shared.joined_named_inline},
      {"controls",{excess,unknown,overflow,missing}}};
}
#endif

inline nlohmann::json CatalogThreadControls(const CatalogRootSources &roots)
{
  using Lifetime=CatalogThreadLifetime;
  const auto base=Lifetime::Read();
  const auto start=roots.Threads();
  if (!start) return nullptr;
  const auto &d=start->domain;
  nlohmann::json registered;
#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
  registered["entry"]=CatalogRegisteredStorage(*start);
#endif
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
#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
    if (during) registered["overlap"]=CatalogRegisteredStorage(*during);
#endif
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
#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
  if (const auto final=roots.Threads()) registered["retired"]=CatalogRegisteredStorage(*final);
#endif
  const auto layout=GetPipelineWeakShellLayout();
  return {{"callers",d.calling_threads},{"workers",base.workers},{"extra",d.constructing_workers},
      {"registered",registered},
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
  const CatalogMemberProjection::Boundary boundary;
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
  const auto projection=CatalogMemberProjection::Read(roots,boundary);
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
    if (projection)
    {
      const auto &p=*projection;
      const auto resource=CatalogResourceProjection::Read(core,app,launcher,p,roots);
      if (!resource)
      {
        AllocatorSourcePhase diagnostic(NewRootStorageEpoch(),1);
        const auto w=app.InspectWidgetCallbacks(diagnostic);
        report["widget_diagnostic"]={{"present",w.present},{"checked",w.checked},
            {"attached",w.attached},{"context",w.context},{"supported",w.supported}};
        diagnostic.Close();
      }
      if (resource)
      {
        const auto &r=*resource;
        const auto &profile=r.observed;
        const auto &live=r.live;
        const auto &w=r.wrappers;
        const auto maps=launcher.world->GetBlockRegistry().ReadMapSource();
        report["wrapper_sources"]={{"revision",w.revision},{"registry",w.registry},{"text",maps.text},
            {"tables",maps.tables},{"token",maps.token},{"storages",w.storages},{"catalogs",w.catalogs},
            {"caches",w.caches},{"units",{w.merge,w.gpu,w.cacheUnit,w.storageUnit,w.independentBase}},
            {"total",w.Total(roots.Resources())}};
        report["live_versions"]={{"bodies",{live.packs,live.features,live.refs}},
            {"factories",live.factories},{"detached",{live.diagnostics,live.registries,live.images}},
            {"definitions",live.prefabCount},{"library_factory",live.libraryFactory},{"total",live.Total()}};
        const auto &docs=r.documents;
        const auto &names=r.retainedNames;
        const auto &actions=r.actions;
        const auto &widgets=r.widgets;
        report["widget_callbacks"]={{"present",widgets.present},{"checked",widgets.checked},
            {"attached",widgets.attached},{"context",widgets.context},{"supported",widgets.supported},
            {"menu",widgets.menuActions},{"progress",widgets.progressActions},{"hud",widgets.hudActions},
            {"window",widgets.windowActions},{"bytes",widgets.bytes},{"total",widgets.total},
            {"joined",widgets.total+r.callbackBytes+actions.additional}};
        const auto &capture=r.captureDispatch;
        const auto &builder=r.meshDispatch;
        const auto &light=r.relightDispatch;
        const auto &gen=r.generationDispatch;
        const auto &io=r.ioDispatch;
        report["io_dispatch"]={{"workers",io.workers},{"active",io.active},
            {"pending",io.pending},{"admitted",io.admitted},{"separate",io.separateBackground},
            {"queue_bytes",io.queueBytes},{"callable_bytes",io.callableBytes}};
        report["generation_dispatch"]={{"workers",gen.workers},{"active",gen.active},
            {"pending",gen.pending},{"retained",gen.retained},{"present",r.schedulerPresent},
            {"queue_bytes",gen.queueBytes},{"inline_size",gen.inlineSize}};
        report["relight_dispatch"]={{"workers",light.workers},{"active",light.active},
            {"precaptured",light.precaptured},{"world",light.world},{"inputs",light.inputs},
            {"queue_bytes",light.queueBytes},{"inline_size",light.inlineSize}};
        report["mesh_dispatch"]={{"workers",builder.workers},{"pending",builder.pending},
            {"active",builder.active},{"tasks",builder.tasks},{"task_bytes",builder.taskBytes},
            {"queue_bytes",builder.queueBytes},{"snapshot_reservation",builder.snapshotReservation}};
        report["capture_dispatch"]={{"workers",capture.workers},{"pending",capture.pending},
            {"active",capture.active},{"ready",capture.ready},{"packets",capture.packets},
            {"queue_bytes",capture.queueBytes},{"inline_size",capture.inlineSize}};
        report["action_storage"]={{"depth",actions.depth},{"executing",actions.executing},
            {"wrappers",actions.wrappers},{"captured",actions.captured},{"runner",actions.runner},
            {"additional",actions.additional},{"joined",r.callbackBytes+actions.additional}};
        const auto &pub=r.publications;
        report["publications"]={{"count",pub.count},{"upper",pub.upper},{"decoder",pub.decoder},
            {"cache_count",pub.cacheCount},{"cache_upper",pub.cacheUpper},{"backing",pub.backing}};
        const auto &old=r.retiredPrefabs;
        report["definition_storage"]={{"revision",r.definitions.revision},{"count",r.definitions.count},
            {"upper",r.definitions.upper},{"unknown",r.definitions.unknown},{"current",r.currentDefinition},
            {"other",r.otherDefinitions},{"static_bytes",DefinitionPublicationStorage::StaticBytes()}};
        report["retired_prefabs"]={{"revision",old.revision},{"count",old.count},{"total",old.total},
            {"largest",old.largest},{"factory",old.factory},{"weak_reserve",old.weakReserve},
            {"capacity",PrefabPublicationHistory::Capacity},{"inline_bytes",sizeof(PrefabPublicationHistory)}};
        const auto &jobs=r.generationText;
        report["job_text"]={{"revision",jobs.revision},{"threads",jobs.threads},{"copies",jobs.copies},
            {"snapshots",jobs.snapshots},{"scheduled",jobs.scheduled},{"temporary",jobs.temporary},
            {"static_bytes",GenerationTextStorage::StaticBytes()},{"tls_bytes",GenerationTextStorage::ThreadBytes()}};
        report["cooperative_text"]={{"revision",r.cooperative.revision},{"holders",r.cooperative.holders},
            {"bytes",r.cooperative.bytes},{"stable",r.cooperative.Stable()},
            {"static_bytes",CooperativeSettingsStorage::StaticBytes()}};
        report["name_storage"]={{"revision",names.revision},{"owners",names.owners},{"bytes",names.bytes},
            {"stable",names.Stable()},{"static_bytes",CatalogNameBuffer::StaticBytes()},
            {"scheduler",r.schedulerPresent},{"settings_reserved",r.settingsReserved},
            {"settings_limit",r.settingsLimit},{"default_limit",UChunkLoadScheduler::kSettingsPayloadBudget}};
        nlohmann::json payloads=nlohmann::json::array();
        for (const auto &family:profile.families) payloads.push_back(family.requested_heap_upper);
        report["current_inputs"]={{"mask",profile.supplied_families},{"bytes",payloads},
            {"world_revision",r.worldRevision},{"settings_text",r.settingsText},{"name_text",r.nameText},
            {"text_copies",profile.runtime_text_copies},{"name_threads",profile.registry_name_threads},
            {"documents",docs.owners},{"document_payload",docs.payload},{"document_epoch",docs.revision},
            {"document_factories",r.documentFactories},{"document_static",ManagedCatalogDocument::StaticBytes()},
            {"coverage",profile.covered_rows},{"history",profile.runtime_history_known}};
        auto staleProjection=p;
        staleProjection.loaderRevision=0;
        report["resource_projection"]={{"bytes",r.bytes},{"distinct",r.distinctBytes},
            {"supplied",r.supplied},{"shared_base",r.sharedBase},{"started",boundary.builds.started},
            {"callbacks_known",r.callbacksKnown},{"callback_mask",r.callbackMask},
            {"cells",r.callbackCells},{"present",r.present},{"callback_bytes",r.callbackBytes},
            {"closed_rejected",r.closedRejected},{"stale_rejected",!CatalogResourceProjection::Read(core,app,launcher,staleProjection,roots)},
            {"registry_bytes",p.versions.registryBytes},{"image_bytes",p.versions.imageBytes},
            {"registry_source_static",PackPublicationHistory::RegistrySourceBytes()}};
      }
      const auto &v=p.versions;
      const auto &d=p.threads.domain;
      auto stale=boundary;
      stale.builds.revision=0;
      report["member_projection"]={{"slots",p.slots},{"total",p.total},
          {"owner_total",p.threads.owners.catalog_root_slots},{"thread_epoch",p.threads.epoch},
          {"load_epoch",p.loaderRevision},{"build_bytes",WorldGenBuildLifetime::StaticBytes()},
          {"weak_reserve",p.weakReserve},{"thread_weak",p.threads.shells.requested_upper},
          {"text_copies",p.threads.text.copies},{"thread_count",p.threads.owners.thread_upper},
          {"mesh_completed",d.mesh_completed_slots},{"relight_completed",d.relight_completed_slots},
          {"pack_bytes",v.packBytes},{"pair_bytes",v.pairBytes},{"detached_bytes",v.detachedBytes},
          {"versions",{v.packs,v.features,v.refs}},{"escaped_keys",roots.Escaped()},
          {"caller_known",d.caller_domain_known},{"source_known",d.source_profile_known},
          {"whole",p.threads.owners.supported},
          {"reject_missing",!CatalogMemberProjection::Read(CatalogRootSources{},boundary)},
          {"reject_stale",!CatalogMemberProjection::Read(roots,stale)}};
    }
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
  using Resource=CatalogResourceProjection;
  auto missing=launcher;
  missing.application=nullptr;
  size_t calls=0;
  const auto count=[&](const auto &,const auto &) {++calls;return true;};
  const bool invalid=!Resource::WithCurrentSources(core,app,missing,count);
  const auto original=CatalogApplyScope::Read(core);
  bool nested=false;
  {
    const CatalogApplyScope inner(core,nullptr,nullptr);
    nested=CatalogApplyScope::Read(core).source==CatalogApplyEntry::Source::Missing;
  }
  const auto restored=CatalogApplyScope::Read(core);
  size_t rejectedRows{}, rejectedFactors{};
  const auto reject=[&](auto change) {
    auto candidate=original;
    change(candidate);
    return !CatalogApplyScope::ResourcesCurrent(core,candidate);
  };
  for (size_t i=0;i<original.slots.size();++i)
    rejectedRows+=reject([&](auto &e){ ++e.slots[i]; --e.slots[i ? 0 : 1]; });
  rejectedFactors+=reject([](auto &e){e.domain.completed_capacities_positive=false;});
  rejectedFactors+=reject([](auto &e){e.domain.thread_domain_known=false;});
  rejectedFactors+=reject([](auto &e){++e.domain.constructing_workers;});
  rejectedFactors+=reject([](auto &e){++e.domain.mesh_completed_slots;});
  rejectedFactors+=reject([](auto &e){++e.domain.relight_completed_slots;});
  rejectedFactors+=reject([](auto &e){++e.domain.shared_work_slots;});
  rejectedFactors+=reject([](auto &e){++e.domain.save_receipts;});
  rejectedFactors+=reject([](auto &e){e.domain.binding_leases=SIZE_MAX;});
  rejectedFactors+=reject([](auto &e){++e.producers.weakBytes;});
  rejectedFactors+=reject([](auto &e){++e.producers.capture;});
  rejectedFactors+=reject([](auto &e){++e.profile.runtime_text_copies;});
  rejectedFactors+=reject([](auto &e){++e.profile.registry_name_threads;});
  rejectedFactors+=reject([](auto &e){e.profile.supplied_families^=1;});
  rejectedFactors+=reject([](auto &e){e.profile.families[0].supported=false;});
  rejectedFactors+=reject([](auto &e){++e.profile.detached_registry_bytes;});
  rejectedFactors+=reject([](auto &e){++e.external.diagnostics;});
  rejectedFactors+=reject([](auto &e){++e.domain.construction_root_slots;});
  rejectedFactors+=reject([](auto &e){++e.threadEpoch;});
  report["row_controls"]={rejectedRows,rejectedFactors,CatalogApplyScope::ResourcesCurrent(core,original)};
  size_t changedCells{},changedOwners{},changedGroups{},changedContext{};
  for (size_t i=0;i<original.callbackOwners.cells.size();++i)
  {
    changedCells+=reject([&](auto &e){e.callbackOwners.cells[i].cell^=1;});
    changedOwners+=reject([&](auto &e){e.callbackOwners.cells[i].owner^=1;});
  }
  for (size_t i=0;i<ApplicationWidgetCallbacks::Count;++i)
    changedGroups+=reject([&](auto &e){++e.callbackOwners.widgets.bytes[i];});
  changedContext+=reject([](auto &e){++e.callbackOwners.generator;});
  changedContext+=reject([](auto &e){++e.callbackOwners.world;});
  changedContext+=reject([](auto &e){++e.callbackOwners.gui;});
  changedContext+=reject([](auto &e){++e.callbackOwners.screen;});
  changedContext+=reject([](auto &e){++e.callbackOwners.actions.depth;});
  changedContext+=reject([](auto &e){++e.callbackOwners.actions.runner;});
  changedContext+=reject([](auto &e){++e.callbackOwners.actions.executing;});
  changedContext+=reject([](auto &e){++e.callbacks;});
  report["callback_controls"]={changedCells,changedOwners,changedGroups,changedContext,
                               CatalogApplyScope::ResourcesCurrent(core,original)};
  size_t altered=0;
  for (size_t i=0;i<original.revisions.size();++i)
  {
    auto changed=original;
    changed.revisions[i]^=1;
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
  }
  for (size_t i=0;i<original.publications.versions.size();++i)
  {
    auto changed=original;
    ++changed.publications.versions[i];
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
    changed=original;
    ++changed.publications.identities[i];
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
  }
  auto flipped=original;
  for (size_t i=0;i<original.actionPacks.stored.size();++i)
  {
    auto changed=original;
    ++changed.actionPacks.stored[i].selection;
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
    changed=original;
    ++changed.actionPacks.bytes[i];
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
  }
  auto expired=original;
  ++expired.actionPacks.revision;
  altered+=!CatalogApplyScope::ResourcesCurrent(core,expired);
  report["action_packs"]={{"covered",original.actionPacks.Covered(original.callbacks)},
      {"runner",original.actionPacks.stored[2].Complete()},
      {"requests",original.actionPacks.bytes},{"executing",original.actionPacks.executing},
      {"revision",original.actionPacks.revision},{"callbacks",original.callbacks}};
  flipped.publications.sharedBase=!flipped.publications.sharedBase;
  altered+=!CatalogApplyScope::ResourcesCurrent(core,flipped);
  const bool current=CatalogApplyScope::ResourcesCurrent(core,original);
  const auto alterWrapper=[&](auto field) {
    auto changed=original;
    ++(changed.wrappers.*field);
    altered+=!CatalogApplyScope::ResourcesCurrent(core,changed);
  };
  alterWrapper(&CatalogWrapperCharge::identity);
  alterWrapper(&CatalogWrapperCharge::revision);
  alterWrapper(&CatalogWrapperCharge::registry);
  alterWrapper(&CatalogWrapperCharge::storages);
  auto absent=original;
  absent.live.known=false;
  altered+=!CatalogApplyScope::ResourcesCurrent(core,absent);
  absent=original;
  absent.live.factories=SIZE_MAX;
  altered+=!CatalogApplyScope::ResourcesCurrent(core,absent);
  {
    const std::string label(65536,'w');
    const auto charge=FreshStringTextBound(label);
    CatalogApplyEntry activeText;
    bool staleText=false;
    {
      USettingsTextBudget temporary(charge);
      const std::string copy(label);
      staleText=!CatalogApplyScope::ResourcesCurrent(core,original);
      activeText=CatalogApplyScope::Read(core);
      staleText=staleText && copy==label && CatalogApplyScope::ResourcesCurrent(core,activeText);
    }
    const auto refreshed=CatalogApplyScope::Read(core);
    constexpr auto index=static_cast<size_t>(CatalogInputFamily::RuntimeText);
    report["job_text_control"]={{"charge",charge},{"before",original.profile.families[index].requested_heap_upper},
        {"active",activeText.profile.families[index].requested_heap_upper},
        {"after",refreshed.profile.families[index].requested_heap_upper},
        {"changed",staleText && !CatalogApplyScope::ResourcesCurrent(core,activeText) &&
            CatalogApplyScope::ResourcesCurrent(core,refreshed)}};
  }
  bool busyEntry=false;
  bool busy=false;
  {
    const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Managed);
    busyEntry=CatalogApplyScope::Read(core).source==CatalogApplyEntry::Source::Incomplete &&
              !original.SoleApply() && !original.MatchesApply(true);
    busy=!Resource::WithCurrentSources(core,app,launcher,count);
  }
  const bool refused=!Resource::WithCurrentSources(core,app,launcher,
      [&](const auto &,const auto &) {++calls;return false;});
  nlohmann::json samples=nlohmann::json::array();
  ManagedCatalogDocument::LiveDocuments held;
  const auto sample=[&](const CatalogMemberProjection &m,const Resource &r) {
    held=r.documents;
    samples.push_back({{"build",m.loaderRevision},{"revision",held.revision},
        {"owners",held.owners},{"payload",held.payload},{"factory",r.documentFactories},{"live",r.live.Total()},
        {"slots",m.total},{"history",r.observed.runtime_history_known}});
    return true;
  };
  const bool before=Resource::WithCurrentSources(core,app,launcher,sample);
  std::istringstream input(R"({"name":"retained catalog source for same-call refresh"})");
  auto document=ManagedCatalogDocument::ReadStream(input,"refresh.json",CatalogJsonKind::Pack);
  const auto payload=document->Payload().requested;
  const bool added=Resource::WithCurrentSources(core,app,launcher,sample);
  document.reset();
  const bool stale=!held.Current();
  const bool retired=Resource::WithCurrentSources(core,app,launcher,sample);
  report["apply_controls"]={{"members",original.source==CatalogApplyEntry::Source::Members},
      {"altered",altered},{"current",current},{"released",!CatalogApplyScope::ResourcesCurrent(core,original)},
      {"nested",nested},{"restored",restored.source==CatalogApplyEntry::Source::Members &&
          restored.builds.revision==original.builds.revision && restored.total==original.total},
      {"busy",busyEntry},{"stale",!original.SoleApply() && !original.builds.Current()}};
  report["refresh"]={{"invalid",invalid},{"busy",busy},{"refused",refused},{"calls",calls},
      {"before",before},{"added",added},{"retired",retired},{"stale",stale},
      {"payload",payload},{"samples",samples}};
  std::ofstream(std::filesystem::path(dir)/(std::string(phase)+".json"))<<report.dump(2);
}
}
