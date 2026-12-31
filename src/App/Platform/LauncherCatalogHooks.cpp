#include "App/Platform/LauncherCatalogHooks.h"
#include "App/Application.h"
#include "App/CatalogApplyEntry.h"
#include "App/Core.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Preview/ItemLabSceneRenderer.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Core/World.h"
#include "World/Lighting/LightFieldOwnerSource.h"
#include "Diagnostics/MemoryAccounting/CatalogMemberProjection.h"
#include "Diagnostics/MemoryAccounting/CatalogResourceProjection.h"
#include "Diagnostics/MemoryAccounting/CatalogRootSources.h"
#include "Diagnostics/MemoryAccounting/CatalogWorkerSources.h"
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include <array>

namespace cutum
{
static bool LauncherRowsCurrent(const CatalogLauncherRootsView &launcher,const CatalogApplyEntry &entry,
                                uint64_t *coverage=nullptr)
{
  const auto *world=launcher.world.get();
  if (!world || !entry.external.Matches(entry.live,entry.domain.escaped_root_slots,
                                        WorldGenPublicationHistory::Capacity)) return false;
  const auto workers=CatalogWorkerSources::Read(std::array<const UWorld *,1>{world});
  if (!workers || !entry.RowsMatch(*workers,coverage)) return false;
  const auto &d=entry.domain;
  LightFieldOwnerSource light;
  const auto credits=UPipelineAdmission::Get().ReadReservations();
  return light.Add(world->GetBlockWorld().GetChunkManager()) && d.installed_fields==light.fields &&
      d.no_surface_proofs==SectionNoSurfaceProof::Owners().slots &&
      d.capture_snapshots==CatalogMeshSources::Captures && d.awaiting_results==CatalogMeshSources::Awaiting &&
      d.pending_gpu==credits.gpu_pending_limit/CatalogMeshSources::PacketMinimum &&
      credits.work_slot_limit==d.shared_work_slots && credits.work_slots<=credits.work_slot_limit &&
      credits.snapshot_bytes<=credits.snapshot_limit && credits.result_bytes<=credits.result_limit &&
      credits.gpu_pending_bytes<=credits.gpu_pending_limit;
}

static bool ReadLauncherCallbacks(const CatalogLauncherRootsView &launcher,
                                  const ExecutingApplicationAction::PackSources &expected,
                                  CatalogCallbackOwners &out)
{
  if (!launcher.core || !*launcher.core || !launcher.world || !launcher.geometry ||
      !launcher.application || !*launcher.application) return false;
  const auto &app=**launcher.application;
  const auto &world=*launcher.world;
  const auto *geometry=launcher.geometry->GetWorldForStorage()==&world ? launcher.geometry.get() : nullptr;
  AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
  const auto members=world.InspectStoredMemberCallbacks(geometry,&app,phase,true);
  const auto operations=app.InspectOperationStorage(phase,true);
  const auto active=ExecutingApplicationAction::Join(app,phase,operations,members);
  const auto packs=ExecutingApplicationAction::Packs(app,operations);
  if (!active || !packs || !(*packs==expected)) return false;
  const auto ui=app.InspectWidgetCallbacks(phase);
  if (!ui.supported) return false;
  const auto owned=world.InspectOwnedGeneratorsAndCallbacks(launcher.core->get(),&app,true);
  return out.Capture(members,owned,ui,*active,&app.GetGui(),app.GetGui().GetScreen()) &&
      phase.IsOpen() && packs->Covered(out.total);
}

bool LauncherResourcesCurrent(const void *source,const CatalogApplyEntry &entry)
{
  const auto &launcher=*static_cast<const CatalogLauncherRootsView *>(source);
  if (!launcher.world || !launcher.application || !*launcher.application ||
      (*launcher.application)->StartupSucceeded()!=(entry.source==CatalogApplyEntry::Source::Members))
    return false;
  const auto proofs=SectionNoSurfaceProof::Owners();
  CatalogCallbackOwners now;
  if (!entry.worldHistory.Same(CatalogWorldHistory::Read(*launcher.world)) ||
      !ReadLauncherCallbacks(launcher,entry.actionPacks,now) ||
      !entry.callbackOwners.Same(now) || entry.callbacks!=now.total ||
      !LauncherRowsCurrent(launcher,entry)) return false;
  const auto &p=entry.publications;
  const auto maps=launcher.world->GetBlockRegistry().ReadMapSource();
  const auto &wrappers=entry.wrappers;
  if (!wrappers.Total(entry.domain.resource_roots) || wrappers.identity!=maps.identity ||
      wrappers.revision!=maps.revision || wrappers.registry!=maps.UniqueBytes() ||
      bool(wrappers.independentBase)==p.sharedBase) return false;
  const auto library=ReadPrefabLibraryInputFamily(launcher.objects);
  const auto cpu=ReadCpuTextureInputFamily(launcher.bases);
  const auto gpu=ReadGpuPublicationInputFamily(launcher.cubes);
  if (p.identities!=std::array<uintptr_t,4>{reinterpret_cast<uintptr_t>(launcher.objects.get()),
      reinterpret_cast<uintptr_t>(launcher.bases.get()),reinterpret_cast<uintptr_t>(launcher.cubes.get()),
      gpu.Stamp().child_identity} || p.versions!=std::array<uint64_t,4>{library.Stamp().revision,
      cpu.Stamp().revision,gpu.Stamp().revision,gpu.Stamp().child_revision} ||
      p.sharedBase!=gpu.HasPeer(cpu)) return false;
  return proofs.Current() && entry.revisions==std::array<uint64_t,8>{
      ManagedCatalogDocument::ReadLive().revision,CatalogNameBuffer::Read().revision,
      CooperativeSettingsStorage::Read().revision,PrefabPublicationHistory::Read().revision,
      DefinitionPublicationStorage::Read().revision,proofs.revision,
      launcher.world->GetWorldGenInputState().SettingsRevision(),GenerationTextStorage::Read().revision};
}

bool ReadLauncherCatalog(const void *source,CatalogApplyEntry &entry)
{
  const auto &launcher=*static_cast<const CatalogLauncherRootsView *>(source);
  if (!launcher.core || !*launcher.core || !launcher.application || !*launcher.application) return false;
  const auto &app=**launcher.application;
  CatalogResourceProjection::Stage stage{};
  const bool read=CatalogResourceProjection::WithCurrentSources(**launcher.core,app,launcher,
      [&](const CatalogMemberProjection &members,const CatalogResourceProjection &resources) {
        if (members.loaderRevision!=entry.builds.revision ||
            members.candidateRevision!=entry.builds.candidateRevision || !resources.callbacksKnown ||
            resources.observed.supplied_families!=CatalogOwnerProfileBinding::AllFamilies) return false;
        entry.slots=members.slots;
        entry.total=members.total;
        entry.domain=members.threads.domain;
        entry.threadEpoch=members.threads.epoch;
        entry.profile=resources.observed;
        entry.worldHistory=CatalogWorldHistory::Read(*launcher.world);
        const auto &stamp=resources.mergeStamp;
        entry.mergeOrigin={reinterpret_cast<uintptr_t>((*launcher.core)->GetBlockMergeRegistry().get()),
            stamp.child_identity,stamp.revision,stamp.child_revision,
            resources.publications.cacheIds,resources.publications.cacheRevisions};
        if (!ReadLauncherCallbacks(launcher,resources.actionPacks,entry.callbackOwners) ||
            entry.callbackOwners.memberBytes!=resources.callbackBytes ||
            entry.callbackOwners.actions.additional!=resources.actions.additional ||
            entry.callbackOwners.widgets.bytes!=resources.widgets.bytes) return false;
        entry.callbacks=entry.callbackOwners.total;
        entry.source=app.StartupSucceeded() ? CatalogApplyEntry::Source::Members : CatalogApplyEntry::Source::Bootstrap;
        entry.revisions={resources.documents.revision,resources.retainedNames.revision,
            resources.cooperative.revision,resources.retiredPrefabs.revision,resources.definitions.revision,
            resources.proofRevision,resources.worldRevision,resources.generationText.revision};
        entry.definitions=resources.definitions.count;
        entry.gpuDefinition=resources.currentDefinition;
        entry.otherDefinitions=resources.otherDefinitions;
        entry.separateDefinition=resources.separateDefinition;
        entry.publications={resources.publicationVersions,
            {reinterpret_cast<uintptr_t>(launcher.objects.get()),reinterpret_cast<uintptr_t>(launcher.bases.get()),
             reinterpret_cast<uintptr_t>(launcher.cubes.get()),resources.gpuChild},
            resources.bytes[1],resources.bytes[2],resources.bytes[3],resources.sharedBase};
        entry.actionPacks=resources.actionPacks;
        entry.live=resources.live;
        const auto &v=members.versions;
        entry.external={v.packs,v.features,v.refs,v.detachedRegistries,v.detachedImages,
            v.detachedDiagnostics,resources.documents.owners,v.parentAliases,v.detachedAliases};
        entry.producers={resources.generationDispatch.workers,resources.meshDispatch.workers,
            resources.captureDispatch.workers,resources.relightDispatch.workers,
            resources.ioDispatch.workers,members.threads.shells.requested_upper};
        entry.wrappers=resources.wrappers;
        return LauncherRowsCurrent(launcher,entry,&entry.checkedRows);
      },&stage);
  entry.stage=static_cast<unsigned>(stage);
  return read;
}
} // namespace cutum
