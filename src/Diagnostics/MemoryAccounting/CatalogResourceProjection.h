#pragma once
#include "Diagnostics/MemoryAccounting/CatalogMemberProjection.h"
#include "Diagnostics/MemoryAccounting/LiveCatalogCharge.h"
#include "Diagnostics/MemoryAccounting/CatalogWrapperCharge.h"
#include "App/ApplicationActionLifetime.h"
#include "Diagnostics/MemoryAccounting/CooperativeSettingsStorage.h"
#include "Diagnostics/MemoryAccounting/GenerationTextStorage.h"
#include "Diagnostics/MemoryAccounting/PrefabPublicationHistory.h"
#include "Core/Memory/MemberCallbackStorage.h"

namespace cutum
{
// One owning desktop world at a stable launcher boundary. Stored callback
// cells are inspected without invocation. Queued and external callbacks and
// earlier catalog versions are separate obligations.
struct CatalogResourceProjection
{
  using Family=CatalogInputFamily;
  std::array<size_t,4> bytes{};
  uint64_t supplied{};
  size_t distinctBytes{},callbackCells{},callbackBytes{},present{};
  bool sharedBase{},callbacksKnown{},closedRejected{};
  uint64_t callbackMask{};
  CatalogOwnerProfileBinding observed;
  LiveCatalogCharge live;
  CatalogWrapperCharge wrappers;
  ExecutingApplicationAction::Storage actions;
  ApplicationWidgetCallbacks widgets;
  UMeshCaptureWorker::DispatchStorage captureDispatch;
  UAsyncMeshBuilder::DispatchStorage meshDispatch;
  UAsyncRelightBuilder::DispatchStorage relightDispatch;
  UChunkLoadScheduler::DispatchStorage generationDispatch;
  UAsyncChunkIO::DispatchStorage ioDispatch;
  CatalogRootSources::PublicationBounds publications;
  CatalogInputSourceStamp mergeStamp;
  ManagedCatalogDocument::LiveDocuments documents;
  size_t documentFactories{},settingsText{},nameText{};
  CatalogNameBuffer::State retainedNames;
  CooperativeSettingsStorage::State cooperative;
  GenerationTextStorage::State generationText;
  PrefabPublicationHistory::Sample retiredPrefabs;
  DefinitionPublicationStorage::State definitions;
  size_t currentDefinition{},otherDefinitions{};
  size_t settingsReserved{},settingsLimit{};
  bool schedulerPresent{};
  uint64_t worldRevision{};
  uint64_t proofRevision{};
  bool separateDefinition{};
  std::array<uint64_t,4> publicationVersions{};
  uintptr_t gpuChild{};
  ExecutingApplicationAction::PackSources actionPacks;
  enum class Stage { Roots, Members, Definitions, Dispatch, Callbacks, Widgets, Publications, Inputs, Complete };

  // Called on the launcher thread while its roots are stable. Never accept
  // a caller's earlier projection. This supplies current terms only, not a
  // history bound or a reservation across concurrent workers.
  template<class Core,class App,class Launcher,class Consume>
  static bool WithCurrentSources(const Core &core,const App &app,const Launcher &launcher,
      Consume &&consume,Stage *stage=nullptr)
  {
    if (!launcher.core || launcher.core->get()!=&core ||
        !launcher.application || launcher.application->get()!=&app ||
        !launcher.world || !launcher.world->HasBlockRegistry() || !launcher.geometry) return false;
    const CatalogMemberProjection::Boundary boundary;
    if (!boundary.builds.Idle()) return false;
    CatalogRootSources roots;
    roots.Content(CaptureWorldGenContentSnapshot());
    roots.Core(&core);
    roots.Application(&app);
    roots.World(launcher.world.get());
    roots.Geometry(launcher.geometry.get());
    roots.BlockStorage(launcher.blocks,"launcher");
    roots.TextureBases(launcher.bases);
    roots.TextureCubes(launcher.cubes);
    roots.Library(launcher.objects);
    if (stage) *stage=Stage::Members;
    const auto members=CatalogMemberProjection::Read(roots,boundary);
    if (!members) return false;
    const auto resource=Read(core,app,launcher,*members,roots,stage);
    if (!resource || !roots.Mesh().proof_owners.Current() ||
        !resource->documents.Current() || !resource->retainedNames.Current() ||
        !resource->cooperative.Current() || !resource->generationText.Current() || !resource->definitions.Current() ||
        !resource->retiredPrefabs.Current() || !boundary.builds.Current()) return false;
    if (stage) *stage=Stage::Complete;
    return consume(*members,*resource);
  }

  template<class Core,class App,class Launcher>
  static std::optional<CatalogResourceProjection> Read(const Core &core,const App &app,
      const Launcher &launcher,const CatalogMemberProjection &members,const CatalogRootSources &roots,
      Stage *stage=nullptr)
  {
    const auto start=CatalogBuildLifetime::Read();
    if (!start.Idle() || start.revision!=members.loaderRevision ||
        start.candidateRevision!=members.candidateRevision ||
        members.threads.domain.worlds!=1 || !launcher.world || !launcher.geometry ||
        !launcher.bases || !launcher.cubes || !launcher.objects) return std::nullopt;
    const auto same=[](const auto &a,const auto &b) {
      return a && a.get()==b.get() && !a.owner_before(b) && !b.owner_before(a);
    };
    if (!same(core.GetObjectLibrary(),launcher.objects) ||
        !same(core.GetTextureCubeStorage(),launcher.cubes)) return std::nullopt;
    const auto merge=core.GetBlockMergeRegistry();
    if (!merge) return std::nullopt;
    const auto sources=[&] {
      return std::array<CatalogInputVersionSource,4>{
        ReadBlockMergeInputFamily(merge),ReadPrefabLibraryInputFamily(launcher.objects),
        ReadCpuTextureInputFamily(launcher.bases),ReadGpuPublicationInputFamily(launcher.cubes)};
    };
    const auto initial=sources();
    CatalogResourceProjection out;
    if (stage) *stage=Stage::Definitions;
    out.proofRevision=roots.Mesh().proof_owners.revision;
    const auto storage=core.GetBlockDefinitionStorage();
    const auto active=storage ? storage->GetCatalogSnapshot() : nullptr;
    if (!active) return std::nullopt;
    // LoadConfig creates the core catalog before the first texture rebuild.
    // Until then only the launcher's original catalog may be the GPU child.
    auto gpu=active;
    if (initial[3].Stamp().child_identity!=reinterpret_cast<uintptr_t>(active.get()))
    {
      if (app.StartupSucceeded() || !launcher.blocks) return std::nullopt;
      gpu=launcher.blocks->GetCatalogSnapshot();
      if (!gpu || initial[3].Stamp().child_identity!=reinterpret_cast<uintptr_t>(gpu.get()) ||
          (!gpu.owner_before(active) && !active.owner_before(gpu))) return std::nullopt;
      out.separateDefinition=true;
    }
    out.definitions=DefinitionPublicationStorage::Read();
    out.currentDefinition=gpu->RetainedPublicationSourceUpper();
    if (!out.definitions.Known() || !out.definitions.count || !out.currentDefinition ||
        out.currentDefinition>out.definitions.upper) return std::nullopt;
    out.otherDefinitions=out.definitions.upper-out.currentDefinition;
    if (out.separateDefinition && (out.definitions.count<2 || !active->RetainedPublicationSourceUpper() ||
        active->RetainedPublicationSourceUpper()>out.otherDefinitions)) return std::nullopt;
    out.retiredPrefabs=PrefabPublicationHistory::Read();
    if (!out.retiredPrefabs.revision) return std::nullopt;
    out.cooperative=CooperativeSettingsStorage::Read();
    out.generationText=GenerationTextStorage::Read();
    if (!out.generationText.Fits(members.threads.owners.thread_upper)) return std::nullopt;
    if (!out.cooperative.Fits(members.threads.domain.cooperative_workers)) return std::nullopt;
    out.documents=ManagedCatalogDocument::ReadLive();
    const auto &worldInputs=launcher.world->GetWorldGenInputState();
    const std::shared_ptr<const WorldGenInputState> state(launcher.world,&worldInputs);
    const std::shared_ptr<const UBlockRegistry> registry(launcher.world,&launcher.world->GetBlockRegistry());
    const auto worldSource=ReadWorldInputsInputFamily(state);
    const auto settingsSource=ReadRuntimeTextInputFamily(launcher.world);
    const auto nameSource=ReadRuntimeTextInputFamily(registry);
    out.worldRevision=worldInputs.SettingsRevision();
    out.sharedBase=initial[3].HasPeer(initial[2]);
    if (initial[3].SharesIdentity(initial[2])!=out.sharedBase) return std::nullopt;
    const auto *world=launcher.world.get();
    if (stage) *stage=Stage::Dispatch;
    const auto dispatch=world->GetMeshService().GetCache().InspectCaptureDispatch();
    if (!dispatch || dispatch->workers>1) return std::nullopt;
    out.captureDispatch=*dispatch;
    const auto mesh=world->GetMeshService().GetCache().InspectMeshDispatch();
    if (!mesh || mesh->workers>8) return std::nullopt;
    out.meshDispatch=*mesh;
    const auto relight=roots.SingleWorldRelight();
    if (!relight || relight->workers>4) return std::nullopt;
    out.relightDispatch=*relight;
    const auto io=roots.SingleWorldIo();
    if (!io || io->workers>6) return std::nullopt;
    out.ioDispatch=*io;
    if (const auto *stream=world->GetStreamingService())
      if (const auto *scheduler=stream->GetChunkScheduler())
      {
        out.schedulerPresent=true;
        const auto jobs=scheduler->InspectDispatchStorage();
        if (!jobs || jobs->workers>4) return std::nullopt;
        out.generationDispatch=*jobs;
        out.settingsReserved=scheduler->SettingsPayloadBytes();
        out.settingsLimit=scheduler->SettingsPayloadLimit();
        if (out.settingsReserved>out.settingsLimit ||
            out.settingsLimit<UChunkLoadScheduler::kSettingsPayloadBudget) return std::nullopt;
      }
    const auto *geometry=launcher.geometry->GetWorldForStorage()==world ? launcher.geometry.get() : nullptr;
    AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
    if (stage) *stage=Stage::Callbacks;
    const auto callbacks=world->InspectStoredMemberCallbacks(geometry,&app,phase,true);
    const auto operations=app.InspectOperationStorage(phase,true);
    const auto actions=ExecutingApplicationAction::Join(app,phase,operations,callbacks);
    if (!actions || actions->additional>SIZE_MAX-callbacks.Requested()) return std::nullopt;
    out.actions=*actions;
    const auto packs=ExecutingApplicationAction::Packs(app,operations);
    if (!packs) return std::nullopt;
    out.actionPacks=*packs;
    if (stage) *stage=Stage::Widgets;
    out.widgets=app.InspectWidgetCallbacks(phase);
    if (!out.widgets.supported || out.widgets.total>SIZE_MAX-callbacks.Requested()-actions->additional)
      return std::nullopt;
    phase.Close();
    out.closedRejected=!world->InspectStoredMemberCallbacks(geometry,&app,phase,true).Supported(MemberCallbackAll) &&
        !app.InspectWidgetCallbacks(phase).supported;
    out.callbackMask=callbacks.provided;
    out.callbacksKnown=callbacks.Supported(MemberCallbackAll);
    out.callbackBytes=callbacks.Requested();
    if (out.callbackBytes==SIZE_MAX) return std::nullopt;
    for (size_t i=0;i<callbacks.rows.size();++i)
    {
      const auto &row=callbacks.rows[i];
      if (!row.cell && (row.present || row.requests)) return std::nullopt;
      if (row.cell)
      {
        for (size_t j=0;j<i;++j) if (row.cell==callbacks.rows[j].cell) return std::nullopt;
        ++out.callbackCells;
      }
      out.present+=row.present;
    }
    if (stage) *stage=Stage::Publications;
    const auto final=sources();
    out.mergeStamp=final[0].Stamp();
    out.publicationVersions={final[1].Stamp().revision,final[2].Stamp().revision,
        final[3].Stamp().revision,final[3].Stamp().child_revision};
    out.gpuChild=final[3].Stamp().child_identity;
    const auto all=roots.Publications(final);
    if (!all || roots.Resources()!=members.threads.domain.resource_roots) return std::nullopt;
    out.publications=*all;
    constexpr Family expected[]={Family::BlockMerge,Family::PrefabLibrary,Family::CpuTexture,Family::GpuPublication};
    for (size_t i=0;i<initial.size();++i)
    {
      const auto &s=initial[i];
      if (s.InputFamily()!=expected[i] || !s.SameObjects(final[i]) ||
          !s.SameControl(final[i]) || !(s.Stamp()==final[i].Stamp())) return std::nullopt;
      const auto body=s.Current();
      if (body.overflow) return std::nullopt;
      if (!body.supported) continue;
      out.supplied|=uint64_t{1}<<static_cast<size_t>(expected[i]);
      auto bound=body;
      bound.requested_heap_upper=all->upper[i];
      bound.decoder_request_bytes=all->decoder[i];
      if (expected[i]==Family::PrefabLibrary)
        bound.requested_heap_upper=std::max(bound.requested_heap_upper,out.retiredPrefabs.largest);
      if (expected[i]==Family::GpuPublication)
      {
        // The current GPU child already includes its own catalog factory.
        if (bound.requested_heap_upper<out.currentDefinition) return std::nullopt;
        bound.requested_heap_upper=std::max(bound.requested_heap_upper,out.otherDefinitions);
      }
      out.observed.Supply(expected[i],bound);
      out.bytes[i]=body.requested_heap_upper;
      // GPU publication includes the base payload and its factory.
      if (i==2 && out.sharedBase) continue;
      if (out.bytes[i]>SIZE_MAX-out.distinctBytes) return std::nullopt;
      out.distinctBytes+=out.bytes[i];
    }
    if (out.sharedBase && !out.bytes[3]) out.distinctBytes=0;
    // Per-family bounds, not a sum of overlapping world subobjects.
    // A selected caller and world do not prove the full runtime history.
    if (stage) *stage=Stage::Inputs;
    const auto &v=members.versions;
    auto &profile=out.observed;
    profile.Supply(Family::PackRegistry,{v.packBytes,v.decoderBytes,true,false});
    profile.Supply(Family::FeaturesRefs,{v.pairBytes,0,true,false});
    profile.detached_diagnostic_bytes=v.detachedBytes;
    profile.detached_registry_bytes=v.registryBytes;
    profile.detached_image_bytes=v.imageBytes;
    const auto worldPayload=worldSource.Current();
    out.retainedNames=CatalogNameBuffer::Read();
    const auto settings=settingsSource.Current();
    const auto names=nameSource.Current();
    if (worldPayload.overflow || settings.overflow || names.overflow ||
        out.worldRevision!=worldInputs.SettingsRevision()) return std::nullopt;
    if (worldPayload.supported) profile.Supply(Family::WorldInputs,worldPayload);
    if (settings.supported && names.supported && out.retainedNames.Current())
    {
      out.settingsText=settings.requested_heap_upper;
      out.nameText=names.requested_heap_upper;
      const auto &n=out.retainedNames;
      const auto allNames=n.bytes[0]+n.bytes[1];
      if (out.nameText>allNames || n.owners[0]>members.threads.owners.thread_upper ||
          n.owners[1]>members.threads.owners.thread_upper) return std::nullopt;
      // Aggregate live requests bound a single thread's pair. Do not add
      // caller storage or scheduler reservations again to the source sum.
      profile.Supply(Family::RuntimeText,{std::max({out.settingsText,allNames,out.cooperative.bytes,
          out.generationText.scheduled,out.generationText.temporary}),0,true,false});
      profile.runtime_text_copies=members.threads.text.copies;
      profile.registry_name_threads=members.threads.text.name_threads;
    }
    // Aggregate live payload bounds each document. The shared factory is
    // additional exactly once per distinct managed owner. No standalone DOM
    // or unmanaged parser is covered by this interval.
    if (!out.documents.Current()) return std::nullopt;
    StlSourceStorage factory;
    factory.SharedObject<ManagedCatalogDocument>();
    if (!factory.bytes.supported || factory.bytes.overflow || !factory.bytes.requested ||
        out.documents.owners>SIZE_MAX/factory.bytes.requested) return std::nullopt;
    out.documentFactories=out.documents.owners*factory.bytes.requested;
    if (out.documentFactories>SIZE_MAX-out.documents.payload) return std::nullopt;
    profile.Supply(Family::ManagedFiles,{out.documents.payload+out.documentFactories,0,true,false});
    const auto library=launcher.objects->GetInputFamilySourceSnapshot();
    if (!library.payload.supported || library.payload.overflow ||
        library.revision!=out.publicationVersions[0] || library.payload.requested!=out.bytes[1])
      return std::nullopt;
    const auto &old=out.retiredPrefabs;
    StlSourceStorage libraryOwner;
    libraryOwner.SharedObject<UObjectLibrary>();
    if (!libraryOwner.bytes.supported || libraryOwner.bytes.overflow) return std::nullopt;
    out.live={v.packTotal,v.featureTotal,v.refTotal,v.factoryTotal,
        v.detachedBytes,v.registryBytes,v.imageBytes,
        library.definitions,old.count,old.factory,old.total,
        out.documents.payload,out.documentFactories,libraryOwner.bytes.requested,true};
    if (!out.live.Total()) return std::nullopt;
    // G02. Only the launcher's normal graph can use these factory sizes.
    // A replacement may have a second cache until the registry swaps it.
    const auto maps=registry->ReadMapSource();
    if (roots.Registries()!=1 || all->count!=std::array<size_t,4>{1,1,1,1} ||
        !CatalogInputVersionSource::UsesDefinitions(*launcher.cubes,out.separateDefinition ? launcher.blocks : storage))
      return std::nullopt;
    StlSourceStorage mergeFactory,gpuFactory,cacheFactory,blockFactory,baseFactory;
    mergeFactory.SharedObject<UBlockMergeRegistry>();
    gpuFactory.SharedObject<UTextureCubeStorage>();
    cacheFactory.SharedObject<UPlaceholderTextureCache>();
    blockFactory.SharedObject<UBlockDefinitionStorage>();
    if (!out.sharedBase) baseFactory.SharedObject<UTextureBaseStorage>();
    for (const auto *part:{&mergeFactory,&gpuFactory,&cacheFactory,&blockFactory,&baseFactory})
      if (!part->bytes.supported || part->bytes.overflow) return std::nullopt;
    out.wrappers={maps.revision,maps.identity,maps.UniqueBytes(),roots.blockStorages,roots.catalogs,
        all->cacheCount,mergeFactory.bytes.requested,gpuFactory.bytes.requested,cacheFactory.bytes.requested,
        blockFactory.bytes.requested,baseFactory.bytes.requested};
    if (!out.wrappers.Total(roots.Resources())) return std::nullopt;
    const auto threads=CatalogThreadLifetime::Read();
    if (!threads.known || members.threads.epoch!=threads.epoch || !start.Current() ||
        !out.cooperative.Current() || !out.generationText.Current() || !out.retiredPrefabs.Current() ||
        !out.definitions.Current()) return std::nullopt;
    return out;
  }
};
}
