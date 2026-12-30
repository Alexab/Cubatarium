#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/ChunkMeshRevisionRegistry.h"
#include "Render/Mesh/DirtyDeferredDomain.h"
#include "Render/Mesh/DirtyMotionDomain.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Render/Mesh/MeshPublicationThreadState.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <new>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace cutum
{
using namespace mesh_cache_detail;
constexpr int kRemeshDeferredRingMax = DeferredRemeshRing::Capacity;
void UChunkMeshCache::RequeueSoftDeferHeld()
{
  if (SoftDeferHeld.empty())
  {
    SoftDeferHeldAge.clear();
    return;
  }
  const int kRequeueBudget = std::max(0, WorkAdmission.softdefer_requeue);
  int requeued = 0;
  const auto refresh_limit = MeshScheduleBudget::Begin(
      MeshScheduleBudget::Pass::Held, SoftDeferHeld.size());
  size_t ticket_refresh = 0;
  const int dirty_fm_live = GetLiveDirtyFirstMeshCount();
  for (auto it = SoftDeferHeld.begin(); it != SoftDeferHeld.end();)
  {
    const glm::ivec3 coord = *it;
    // Era51b: enter SoftDefer terminal keeps SoftDeferHeld even if drawable
    // FullyDark (Hide⇒Ticket — exclude from void telem / no Dirty requeue).
    if (EnterGpuQuiesceDrain && EnterTerminalHeld.count(coord) > 0 &&
        HasDrawableGreedyMesh(coord))
    {
      ++it;
      continue;
    }
    if (HasDrawableGreedyMesh(coord) || IsPendingGpuApply(coord) ||
        HasInflightMeshBuild(coord) || Dirty.Contains(coord) ||
        HasMeshSatisfyingColumnReady(coord))
    {
      SoftDeferHeldAge.erase(coord);
      it = SoftDeferHeld.erase(it);
      continue;
    }
    // SRBR-P0/enter: keep Held until resident — erase lost spawn ownership
    // (manual 143303: missing=1 dirty=0 ring stuck ~96%).
    if (!ShouldAdmitDirtyCoord(coord))
    {
      ++it;
      continue;
    }
    const bool still_deferred = ShouldDeferBakedMeshUntilLit(coord);
    int horiz = 999;
    bool in_focus = false;
    if (MeshFocusValid)
    {
      horiz = MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk);
      in_focus = horiz <= MeshFocusRadiusChunks;
    }
    const bool miss_or_focus = StarveRemeshForHoles || in_focus;
    // Era22/Era24: refresh FirstMesh Contains while Held. Under miss/focus
    // SoftDefer empty ownership — rim soft cap (not global 2).
    const auto ticket_cap = miss_or_focus ? refresh_limit : std::min<size_t>(refresh_limit, 2);
    if (OnSoftDeferHeld && ticket_refresh < ticket_cap)
    {
      ++ticket_refresh;
      try
      {
        OnSoftDeferHeld(coord);
      }
      catch (const std::bad_alloc &)
      {
        ++it;
        continue;
      }
    }
    int &held_age = SoftDeferHeldAge[coord];
    if (held_age < INT_MAX) ++held_age;
    // R4.3: protect-ring witness stuck in ticket-only Held with empty Dirty FM
    // → force MarkDirty so schedule→GPU finish can progress.
    // R4.5.2: nh≤2 force Dirty even when dirty_fm_live>0 (only this coord).
    const bool near_force_dirty = MeshFocusValid && horiz <= 2 &&
                                  (StarveRemeshForHoles || miss_or_focus) &&
                                  held_age >= 4 && ShouldAdmitDirtyCoord(coord);
    const bool witness_protect = MeshFocusValid && horiz <= 4 &&
                                 (StarveRemeshForHoles || miss_or_focus) &&
                                 dirty_fm_live == 0 && held_age >= 4 &&
                                 ShouldAdmitDirtyCoord(coord);
    if ((witness_protect || near_force_dirty) && still_deferred)
    {
      ++it;
      if (TryReleaseSoftDeferToDirty(coord))
        ++requeued;
      continue;
    }
    // ColPipe P5: while SoftDefer still holds publication, ticket-only —
    // MarkDirty every tick refeeds dirty_revisit + remesh thrash.
    if (still_deferred)
    {
      ++it;
      continue;
    }
    // SoftDefer lifted: one Dirty admit then drop Held (FirstMesh owns heal).
    // EnterLitQuiesce spawn undrawn: force transfer even when Dirty admit is
    // exhausted — otherwise Held+ticket orphan miss+async (225948).
    const bool enter_spawn_transfer =
        EnterLitQuiesceKeepSpawnUndrawnDirtyLitRingBridge(
            EnterLitQuiesce, HasDrawableGreedyMesh(coord), horiz);
    if (!enter_spawn_transfer &&
        (requeued >= kRequeueBudget || !TryConsumeDirtyAdmit()))
    {
      ++it;
      continue;
    }
    ++it;
    if (TryReleaseSoftDeferToDirty(coord))
      ++requeued;
    else if (!enter_spawn_transfer)
      ++DirtyAdmitRemaining;
  }
  // Drop age entries for coords no longer Held (other erase sites).
  for (auto ait = SoftDeferHeldAge.begin(); ait != SoftDeferHeldAge.end();)
  {
    if (SoftDeferHeld.count(ait->first) == 0)
    {
      ait = SoftDeferHeldAge.erase(ait);
    }
    else
    {
      ++ait;
    }
  }
}

bool UChunkMeshCache::ShouldBumpChunkMeshRevisionOnDirty(
    glm::ivec3 chunk_coord, MeshRevisionBumpReason reason) const
{
  if (reason != MeshRevisionBumpReason::PriorityRelitInstallRepair &&
      reason != MeshRevisionBumpReason::PriorityLightDependencyRepair)
  {
    return true;
  }

  // Light-only repair changes a mesh input, not voxel geometry. If a newer
  // geometry revision is already waiting for publication, retain that target
  // and let its fresh light/input stamps cover the repair. Advancing geometry
  // again only invalidates pending work and can keep the drawable predecessor
  // permanently behind.
  return MeshRevisions.Current(chunk_coord) <=
         GetMeshPublishRevs(chunk_coord).geom_rev;
}

bool UChunkMeshCache::TryPrepareRenderLight(
    uint64_t source_world_epoch,
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    const SectionGeometryRenderInputs &geometry,
    const std::optional<SectionRenderLightSnapshot> &light, bool provisional,
    std::shared_ptr<SectionRenderLightBinding> &prepared,
    const SectionNoSurfaceProof *no_surface)
{
  prepared.reset();
  const auto trace = [&](const char *decision)
  {
    const glm::ivec3 coord = stamps ? (*stamps)[0].coord : geometry.coord;
    if (!IsPublicationTraceChunk(coord))
      return;
    std::ostringstream message;
    message << "resource coord=(" << coord.x << "," << coord.y << "," << coord.z
            << ") frame_epoch=" << MeshFocusFrameEpoch
            << " decision=" << decision
            << " source_epoch=" << source_world_epoch
            << " current_epoch=" << CaptureStore.WorldEpoch()
            << " geometry_valid=" << geometry.valid << " unknown_mask="
            << UnknownGeometryInputMask(stamps ? stamps->data() : nullptr)
            << " physical_snapshot=" << bool(light)
            << " provisional=" << provisional << " field_geometry_match="
            << (light && light->MatchesGeometry(geometry)) << " catalog_match="
            << (light && light->GeometryInputs().catalog == geometry.catalog);
    CubatariumLogInfo("ChunkPublication", message.str());
  };
  const auto reject = [&](const char *reason)
  {
    trace(reason);
    return false;
  };
  if (source_world_epoch == 0 ||
      source_world_epoch != CaptureStore.WorldEpoch())
    return reject("source_epoch");
  if (!PrepareRenderLight)
    return true;
  if (!GeometryMatchesSourceStamps(stamps, geometry))
    return reject("source_geometry");
  // This private geometry proof is independent of output light. An empty
  // result alone cannot bypass resource admission or certify physical light.
  if (no_surface && no_surface->Matches(geometry))
    return true;
  if (provisional)
    return reject("provisional_light");
  if (!light)
    return reject("missing_physical_snapshot");
  if (!light->MatchesGeometry(geometry))
    return reject("field_geometry");
  auto candidate = PrepareRenderLight(source_world_epoch, geometry, *light);
  if (source_world_epoch != CaptureStore.WorldEpoch())
    return reject("epoch_after_prepare");
  if (!candidate)
    return reject("resource_owner");
  if (!candidate->Matches(source_world_epoch, geometry, *light))
    return reject("binding_mismatch");
  prepared = std::move(candidate);
  trace("prepared");
  return true;
}

bool UChunkMeshCache::CanRefreshPublishedLight(
    const UBlockWorld &world, glm::ivec3 coord,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog) const
{
  const auto found = GreedyCache.find(coord);
  if (!PrepareRenderLight || !Render.GreedyMeshing ||
      Render.Lighting != LightingMode::Full ||
      world.GetLightingConfigurationIdentity() ==
          static_cast<uint64_t>(LightingMode::Flat) ||
      found == GreedyCache.end())
    return false;
  const auto &mesh = found->second;
  const auto trace = [&](const char *reason,
                         const SectionGeometryRenderInputs *current = nullptr)
  {
    if (!IsPublicationTraceChunk(coord))
      return;
    // One selected section only. Repeat a stable state at most every120 paints;
    // transitions retain the exact first refusal without logging every probe.
    const auto field = world.GetChunkManager().GetSectionLightField(coord);
    const auto revision = MeshRevisions.Current(coord);
    const auto field_revision = field ? field->GetRevision() : 0;
    auto &last_cache=detail::CallingMeshPublicationThreadState().LastCache;
    auto &last_state=detail::CallingMeshPublicationThreadState().LastState;
    auto &last_frame=detail::CallingMeshPublicationThreadState().LastFrame;
    std::ostringstream state;
    state << CaptureStore.WorldEpoch() << ':' << reason << ':' << revision
          << ':' << mesh.PublishRevs.geom_rev << ':' << field_revision;
    if (last_cache == this && last_state == state.str() &&
        MeshFocusFrameEpoch >= last_frame &&
        MeshFocusFrameEpoch - last_frame < 120)
      return;
    last_cache = this;
    last_state = state.str();
    last_frame = MeshFocusFrameEpoch;
    std::ostringstream message;
    message << "refresh_admission coord=(" << coord.x << ',' << coord.y << ','
            << coord.z << ") frame_epoch=" << MeshFocusFrameEpoch
            << " decision=" << reason
            << " world_epoch=" << CaptureStore.WorldEpoch()
            << " geometry_revision=" << revision
            << " published_geometry_revision=" << mesh.PublishRevs.geom_rev
            << " publication=" << mesh.PublishCount
            << " source_owner=" << ActiveMeshSourceRevision.count(coord)
            << " pending_gpu=" << IsPendingGpuApply(coord)
            << " bound_field_incarnation="
            << (mesh.RenderLight ? mesh.RenderLight->FieldIncarnation() : 0)
            << " bound_field_revision="
            << (mesh.RenderLight ? mesh.RenderLight->FieldRevision() : 0)
            << " live_field_incarnation="
            << (field ? field->GetIncarnation() : 0)
            << " live_field_revision=" << field_revision;
    if (current)
      for (size_t n = 0; n < current->stamps.size(); ++n)
      {
        const auto &old = mesh.RenderGeometryInputs.stamps[n];
        const auto &now = current->stamps[n];
        if (old.incarnation == now.incarnation && old.content == now.content &&
            old.missingEvidence == now.missingEvidence)
          continue;
        message << " changed_stamp=" << n << " input_coord=(" << now.coord.x
                << ',' << now.coord.y << ',' << now.coord.z
                << ") saved_incarnation=" << old.incarnation
                << " current_incarnation=" << now.incarnation
                << " saved_content=" << old.content
                << " current_content=" << now.content;
        break;
      }
    CubatariumLogInfo("ChunkPublication", message.str());
  };
  const auto reject = [&](const char *reason)
  {
    trace(reason);
    return false;
  };
  if (!mesh.RenderGeometryInputs.valid || !mesh.RenderLight)
    return reject("missing_publication_proof");
  const bool geometry_catalog_current =
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField
          ? SameGeometryCatalog(mesh.RenderGeometryInputs.catalog, catalog)
          : mesh.RenderGeometryInputs.catalog == catalog;
  if (!geometry_catalog_current)
    return reject("catalog");
  if (MeshRevisions.Current(coord) != mesh.PublishRevs.geom_rev)
    return reject("geometry_revision");
  if (ActiveMeshSourceRevision.count(coord) || IsPendingGpuApply(coord))
    return reject("active_geometry_owner");
  if (mesh.BoundaryOverlay.active &&
      mesh.BoundaryOverlay.missingNeighborFaces != 0)
    return reject("missing_neighbor_overlay");
  const auto current_geometry =
      world.CaptureGeometryRenderInputs(coord, catalog);
  if (!mesh.RenderGeometryInputs.Matches(current_geometry))
  {
    trace("geometry_inputs", &current_geometry);
    return false;
  }
  const auto compatible = [&](const auto &binding)
  {
    return binding && binding->SupportsLightRefresh() && binding->IsLive() &&
           binding->WorldEpoch() == CaptureStore.WorldEpoch() &&
           binding->GeometryInputs().Matches(mesh.RenderGeometryInputs);
  };
  if (!compatible(mesh.RenderLightBinding))
    return reject("cpu_binding");
  if (mesh.GpuResident && mesh.GpuQuadCount > 0 &&
      !compatible(mesh.GpuRenderLightBinding))
    return reject("gpu_binding");
  trace("eligible");
  return true;
}

bool UChunkMeshCache::QueuePublishedLightRefresh(
    const UBlockWorld &world, glm::ivec3 coord,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
try
{
  using Stage = PublishedLightRefreshTicket::Stage;
  if (const auto pending = PublishedLightRefreshPending_.find(coord);
      pending != PublishedLightRefreshPending_.end() &&
      pending->second.stage == Stage::RetireToStaleLight)
    return false;
  if (!CanRefreshPublishedLight(world, coord, catalog))
  {
    DropPublishedLightRefresh(coord);
    return false;
  }
  const auto &mesh = GreedyCache.at(coord);
  const auto retire_repair_hints = [&]()
  {
    Dirty.Erase(coord);
    RemeshAfterApply.erase(coord);
  };
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = CaptureStore.WorldEpoch();
  auto &demand = GetRenderDemandStore();
  demand.NoteDemand(coord, mesh.PublishRevs.geom_rev,
                    chunk->GetLightFieldRevision(), 0, 0.0, epoch,
                    chunk->GetIncarnation());
  auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending != PublishedLightRefreshPending_.end() &&
      pending->second.world_epoch == CaptureStore.WorldEpoch() &&
      pending->second.publication_count == mesh.PublishCount)
  {
    retire_repair_hints();
    return true;
  }
  // A repair hint is not new executable work. Enter warmup repeatedly asks
  // about already-current sections; creating an owner here would keep the
  // required-presentation barrier closed indefinitely after actual readiness.
  const auto light = world.CaptureRenderLightSnapshot(coord);
  const auto same_data = [&](const SectionRenderLightSnapshot &snapshot)
  {
    return light && snapshot.LightCatalog() == light->LightCatalog() &&
           snapshot.FieldIncarnation() == light->FieldIncarnation() &&
           snapshot.FieldRevision() == light->FieldRevision() &&
           snapshot.Volume() && light->Volume() &&
           (snapshot.Volume() == light->Volume() ||
            snapshot.Volume()->cells == light->Volume()->cells);
  };
  const auto current_binding = [&](const auto &binding)
  {
    return binding && light &&
           binding->Matches(epoch, mesh.RenderGeometryInputs, *light) &&
           same_data(binding->LightSnapshot());
  };
  if (light && light->LightCatalog() == catalog &&
      light->MatchesGeometry(mesh.RenderGeometryInputs) &&
      world.HasCompleteLightSamplingCalculation(coord, catalog) &&
      mesh.MeshedLightRevision == chunk->GetLightFieldRevision() &&
      mesh.PublishRevs.light_rev == chunk->GetLightFieldRevision() &&
      same_data(*mesh.RenderLight) &&
      current_binding(mesh.RenderLightBinding) &&
      (!(mesh.GpuResident && mesh.GpuQuadCount > 0) ||
       current_binding(mesh.GpuRenderLightBinding)))
  {
    PendingStaleLightRemeshes_.erase(coord);
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    demand.NotePublishedRevs(coord, mesh.PublishRevs.geom_rev,
                             mesh.PublishRevs.light_rev);
    DropPublishedLightRefresh(coord);
    retire_repair_hints();
    return true;
  }
  auto &queue = PublishedLightRefreshQueue_;
  if (pending == PublishedLightRefreshPending_.end())
  {
    const auto position = queue.insert(queue.end(), coord);
    try
    {
      PublishedLightRefreshPending_.emplace(
          coord, PublishedLightRefreshTicket{
                     epoch, mesh.PublishCount, Stage::Refresh, false,
                     NextPublishedLightRefreshTicket_ + 1, position});
    }
    catch (...)
    {
      queue.erase(position);
      throw;
    }
  }
  else
  {
    const auto position = pending->second.position;
    queue.splice(queue.end(), queue, position);
    pending->second = {epoch, mesh.PublishCount, Stage::Refresh, false,
                       NextPublishedLightRefreshTicket_ + 1, position};
  }
  ++NextPublishedLightRefreshTicket_;
  retire_repair_hints();
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}

bool UChunkMeshCache::RequestPublishedLightRefresh(
    const UBlockWorld &world, const UBlockRegistry &registry, glm::ivec3 coord)
{
  return QueuePublishedLightRefresh(world, coord,
                                    registry.GetDefinitionsCatalogSnapshot());
}

bool UChunkMeshCache::QueuePublishedLightHint(glm::ivec3 coord)
{
  const auto found = GreedyCache.find(coord);
  return RepairGuardWorld && found != GreedyCache.end() &&
         QueuePublishedLightRefresh(*RepairGuardWorld, coord,
                                    RepairGuardWorld->GetCurrentLightCatalog());
}

void UChunkMeshCache::DropPublishedLightRefresh(glm::ivec3 coord)
{
  const auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end())
    return;
  PublishedLightRefreshQueue_.erase(pending->second.position);
  PublishedLightRefreshPending_.erase(pending);
}

void UChunkMeshCache::RetirePublishedLightRefreshToStaleLight(glm::ivec3 coord)
{
  const auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end())
    return;
  pending->second.stage = PublishedLightRefreshTicket::Stage::RetireToStaleLight;
  try
  {
    PendingStaleLightRemeshes_.insert(coord);
  }
  catch (const std::bad_alloc &)
  {
    // The existing node retains both the cancellation and its successor.
    return;
  }
  DropPublishedLightRefresh(coord);
}

void UChunkMeshCache::ClearPublishedLightRefresh(bool keep_debt)
{
  if (keep_debt)
  {
    for (auto it = PublishedLightRefreshPending_.begin(); it != PublishedLightRefreshPending_.end();)
      RetirePublishedLightRefreshToStaleLight((it++)->first);
    return;
  }
  PublishedLightRefreshPending_.clear();
  PublishedLightRefreshQueue_.clear();
}

void UChunkMeshCache::FinishPublishedLightRefresh(const UBlockWorld &world,
                                                 glm::ivec3 coord)
{
  using Stage = PublishedLightRefreshTicket::Stage;
  auto pending = PublishedLightRefreshPending_.find(coord);
  const auto ticket = pending->second;
  const auto &mesh = GreedyCache.at(coord);
  const auto &chunks = world.GetChunkManager();
  const auto *chunk = chunks.GetChunk(coord);
  if (!chunk || chunk->GetIncarnation() != mesh.RenderGeometryInputs.stamps[0].incarnation ||
      ticket.world_epoch != CaptureStore.WorldEpoch() || !mesh.RenderLight)
  {
    DropPublishedLightRefresh(coord);
    return;
  }
  const auto geometry_revision = mesh.PublishRevs.geom_rev;
  const auto light_revision = mesh.PublishRevs.light_rev;
  const auto field_incarnation = mesh.RenderLight->FieldIncarnation();
  const auto field_revision = mesh.RenderLight->FieldRevision();
  const auto light_catalog = mesh.RenderLight->LightCatalog();
  const auto same_field = [&]()
  {
    const auto *live_chunk = chunks.GetChunk(coord);
    const auto live_field = chunks.GetSectionLightField(coord);
    return live_chunk && live_chunk->GetLightFieldRevision() == light_revision &&
           world.GetCurrentLightCatalog() == light_catalog &&
           world.HasCompleteLightSamplingCalculation(coord, light_catalog) &&
           live_field && live_field->GetIncarnation() == field_incarnation &&
           live_field->GetRevision() == field_revision &&
           MeshRevisions.Current(coord) == geometry_revision;
  };
  if (!same_field())
  {
    pending->second.stage = Stage::Refresh;
    return;
  }
  if (ticket.stage == Stage::Demand)
  {
    auto &demand = GetRenderDemandStore();
    demand.NoteDemand(coord, geometry_revision, light_revision, 0, 0.0,
                      ticket.world_epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, ticket.world_epoch, chunk->GetIncarnation(),
                                      light_revision, chunk->GetBlockIdRevision());
    demand.NotePublishedRevs(coord, geometry_revision, light_revision);
    if (const auto &target = PublicationTraceChunk(); target && *target == coord)
    {
      std::ostringstream message;
      message << "field_refresh coord=(" << coord.x << "," << coord.y << ","
              << coord.z << ") source_epoch=" << ticket.world_epoch
              << " geometry_publication=" << ticket.publication_count
              << " geometry_revision=" << geometry_revision
              << " field_incarnation=" << field_incarnation
              << " field_revision=" << field_revision;
      CubatariumLogInfo("ChunkPublication", message.str());
    }
    pending->second.stage = Stage::Notify;
  }
  if (ticket.notify_lit && OnLitDrawableCommitted)
    OnLitDrawableCommitted(coord);
  // The callback can retire the exact ticket or request a newer field.
  pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end() ||
      pending->second.sequence != ticket.sequence || pending->second.stage != Stage::Notify)
    return;
  if (same_field())
    DropPublishedLightRefresh(coord);
  else
    pending->second.stage = Stage::Refresh;
}

int UChunkMeshCache::DrainPublishedLightRefresh(const UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_count)
{
  if (DrainingPublishedLightRefresh_)
    return 0;
  auto &queue = PublishedLightRefreshQueue_;
  const size_t count =
      std::min(queue.size(),
               MeshDeliveryBudgetLimitedBridge(max_count));
  if (count == 0)
    return 0;
  DrainingPublishedLightRefresh_ = true;
  struct DrainGuard
  {
    bool &draining;
    ~DrainGuard() { draining = false; }
  };
  const DrainGuard guard{DrainingPublishedLightRefresh_};

  using Stage = PublishedLightRefreshTicket::Stage;
  int refreshed = 0;
  for (size_t n = 0; n < count && !queue.empty(); ++n)
  try
  {
    const glm::ivec3 coord = queue.front();
    const auto ticket = PublishedLightRefreshPending_.at(coord);
    // Waiters retain their queue node and give the next peer a turn even
    // when the allocator cannot admit a replacement geometry request.
    queue.splice(queue.end(), queue, queue.begin());
    const auto retry_geometry = [&]()
    {
      if (!world.GetChunkManager().HasChunk(coord) || Dirty.Contains(coord) ||
          HasInflightGeometryBuild(coord) || IsPendingGpuApply(coord))
      {
        DropPublishedLightRefresh(coord);
        return;
      }
      Dirty.MarkDirtyPriority(coord);
      try
      {
        InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidatePublishedLightRetry);
      }
      catch (const std::bad_alloc &)
      {
        // Dirty owns the rebuild now. Force recapture if a revision or
        // diagnostic allocation interrupted the retirement.
        CaptureStore.Invalidate(coord);
      }
      InvalidateVisibleList();
    };
    const auto found = GreedyCache.find(coord);
    if (found == GreedyCache.end())
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (found->second.PublishCount != ticket.publication_count)
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.stage == Stage::RetireToStaleLight)
    {
      if (ticket.world_epoch == CaptureStore.WorldEpoch() &&
          world.GetChunkManager().HasChunk(coord))
        RetirePublishedLightRefreshToStaleLight(coord);
      else
        DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.stage != Stage::Refresh)
    {
      FinishPublishedLightRefresh(world, coord);
      continue;
    }
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    if (ticket.world_epoch != CaptureStore.WorldEpoch() ||
        !CanRefreshPublishedLight(world, coord, catalog))
    {
      retry_geometry();
      continue;
    }
    const auto light = world.CaptureRenderLightSnapshot(coord);
    if (!light || light->LightCatalog() != catalog ||
        !light->MatchesGeometry(found->second.RenderGeometryInputs) ||
        !world.HasCompleteLightSamplingCalculation(coord, catalog))
    {
      continue;
    }
    const auto geometry = found->second.RenderGeometryInputs;
    const std::array<std::shared_ptr<SectionRenderLightBinding>, 2> bindings{
        found->second.RenderLightBinding,
        found->second.GpuResident && found->second.GpuQuadCount > 0
            ? found->second.GpuRenderLightBinding
            : nullptr};
    bool success = true;
    for (size_t i = 0; i < bindings.size(); ++i)
    {
      if (!bindings[i] || (i && bindings[i] == bindings[0]))
        continue;
      const auto words = bindings[i]->ShaderWords();
      if (!bindings[i]->RefreshLight(ticket.world_epoch, *light) ||
          !bindings[i]->Matches(ticket.world_epoch, geometry, *light) ||
          bindings[i]->ShaderWords() != words)
      {
        success = false;
        break;
      }
    }
    // A backend callback can cancel, replace storage, or edit the world.
    // Re-find the artifact and prove its source before changing cache metadata.
    const auto current = GreedyCache.find(coord);
    const auto pending = PublishedLightRefreshPending_.find(coord);
    if (pending == PublishedLightRefreshPending_.end() ||
        pending->second.sequence != ticket.sequence ||
        pending->second.stage != Stage::Refresh)
      continue;
    if (current == GreedyCache.end() ||
        current->second.PublishCount != ticket.publication_count)
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.world_epoch != CaptureStore.WorldEpoch() ||
        !CanRefreshPublishedLight(world, coord,
                                  registry.GetDefinitionsCatalogSnapshot()))
    {
      retry_geometry();
      continue;
    }
    const auto latest = world.CaptureRenderLightSnapshot(coord);
    if (!success || !latest ||
        latest->LightCatalog() != light->LightCatalog() ||
        latest->FieldIncarnation() != light->FieldIncarnation() ||
        latest->FieldRevision() != light->FieldRevision())
    {
      continue;
    }
    auto &mesh = current->second;
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const bool changed =
        mesh.RenderLight->LightCatalog() != light->LightCatalog() ||
        mesh.MeshedLightRevision != chunk->GetLightFieldRevision() ||
        mesh.RenderLight->FieldIncarnation() != light->FieldIncarnation() ||
        mesh.RenderLight->FieldRevision() != light->FieldRevision();
    mesh.RenderLight = *light;
    mesh.MeshedLightRevision = chunk->GetLightFieldRevision();
    mesh.PublishRevs.light_rev = mesh.MeshedLightRevision;
    mesh.ProvisionalLightPreview = false;
    pending->second.stage = Stage::Demand;
    pending->second.notify_lit = changed;
    PendingStaleLightRemeshes_.erase(coord);
    ++PublishedLightRefreshCount_;
    ++refreshed;
    FinishPublishedLightRefresh(world, coord);
  }
  catch (const std::bad_alloc &)
  {
    // The ticket keeps its current stage and yields the turn to other peers.
  }
  return refreshed;
}

void UChunkMeshCache::RecordPublishedGeomStamps(
    ChunkGreedyMesh &mesh,
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    SectionGeometryRenderInputs geometry_inputs,
    std::optional<SectionRenderLightSnapshot> source_light,
    const SectionNoSurfaceProof *no_surface, uint64_t source_world_epoch)
{
  SectionGeometryRenderInputs validated_geometry;
  if (stamps && geometry_inputs.valid)
  {
    std::array<ChunkInputStamp, 7> source;
    std::copy_n(stamps->begin(), source.size(), source.begin());
    const auto expected = SectionGeometryRenderInputs::FromStamps(
        source[0].coord, geometry_inputs.world_geometry_identity,
        geometry_inputs.profile, geometry_inputs.catalog, source);
    if (geometry_inputs.Matches(expected))
      validated_geometry = std::move(geometry_inputs);
  }
  std::shared_ptr<const SectionNoSurfaceProof> proof;
  if (source_world_epoch && no_surface &&
      no_surface->Matches(validated_geometry))
    proof = std::make_shared<SectionNoSurfaceProof>(*no_surface);
  if (source_light && !source_light->MatchesGeometry(validated_geometry))
    source_light.reset();

  mesh.RenderGeometryInputs = std::move(validated_geometry);
  mesh.RenderLight = std::move(source_light);
  mesh.NoSurfaceWorldEpoch = proof ? source_world_epoch : 0;
  mesh.PublishedNoSurface = std::move(proof);
  ++mesh.PublishCount;
  if (!stamps)
  {
    mesh.PublishedGeomStampsValid = false;
    return;
  }
  // Index 0 = center, 1..6 = face neighbors (see ChunkMeshSnapshot::Capture).
  for (size_t i = 0; i < mesh.PublishedGeomStamps.size(); ++i)
  {
    mesh.PublishedGeomStamps[i] = (*stamps)[i];
    mesh.PublishedGeomStamps[i].readsLight = false;
    mesh.PublishedGeomStamps[i].readsContent = true;
  }
  mesh.PublishedGeomStampsValid = true;
}

void UChunkMeshCache::ReconcilePublishedMeshInputs(const UBlockWorld &world,
                                                   int max_checks)
{
  ++ReconcileFrame;
  if (max_checks <= 0)
  {
    return;
  }
  constexpr uint64_t kCooldownFrames = 240;
  const UChunkManager &chunks = world.GetChunkManager();
  const auto maintenance = ReconcileOrder.Visit(
      GreedyCache, static_cast<size_t>(max_checks),
      [&](glm::ivec3 coord, ChunkGreedyMesh &mesh)
  {
    const bool physical_no_surface =
        CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField &&
        mesh.PublishedNoSurface;
    if (!physical_no_surface && !mesh.PublishedGeomStampsValid)
      return;
    if (!chunks.GetChunk(coord))
    {
      return;
    }
    if (ScheduledThisFrame_.count(coord) > 0 ||
        Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        HasInflightMeshBuild(coord) || IsPendingGpuApply(coord) ||
        IsPendingGpuQueued(coord) || IsGpuExtractInFlight(coord))
    {
      return;
    }
    bool current = true;
    if (physical_no_surface)
    {
      // NoDraw owns a geometry/catalog/profile/epoch certificate, not sampled
      // light. Raw chunk stamps alone miss catalog and capture-epoch changes.
      current = IsPublishedMeshCurrentForInputs(coord, world);
    }
    else
      for (const ChunkInputStamp &stamp : mesh.PublishedGeomStamps)
      {
        if (!ChunkMeshSnapshot::MeshInputStampMatchesWorld(stamp, world))
        {
          current = false;
          break;
        }
      }
    if (current)
    {
      return;
    }
    const auto last = ReconcileLastRepair.find(coord);
    // A successor publication can incur a distinct new geometry obligation.
    // The prior publication's retry throttle must not delay that repair.
    if (last != ReconcileLastRepair.end() &&
        last->second.Publication == mesh.PublishCount &&
        ReconcileFrame - last->second.Frame < kCooldownFrames)
    {
      return;
    }
    const auto publication = mesh.PublishCount;
    MarkDirty(coord);
    ++ReconcileRedirtyN;
    try
    {
      // Throttling is optional after executable debt has been admitted. A
      // failed admission must never suppress the retained record next pass.
      ReconcileLastRepair[coord] = {ReconcileFrame, publication};
    }
    catch (const std::bad_alloc &)
    {
      // Ordinary Dirty/light owner already exists; leave no cooldown stamp.
    }
  });
  if (maintenance.invalid_cursor)
    throw std::logic_error("Resident reconciliation cursor mismatch");
}

bool UChunkMeshCache::HasPhysicalNoSurfacePublication(glm::ivec3 coord) const
{
  const auto found = GreedyCache.find(coord);
  return CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField &&
         found != GreedyCache.end() && found->second.PublishedNoSurface;
}

bool UChunkMeshCache::IsPublishedMeshCurrentForInputs(
    glm::ivec3 chunk_coord, const UBlockWorld &world) const
{
  const auto it = GreedyCache.find(chunk_coord);
  // A privately certified NoDraw publication has no sampled-light inputs.
  // Validate its current geometry/catalog/epoch and outstanding owners; never
  // stamp a light revision or satisfy an independent field consumer here.
  if (it != GreedyCache.end() && it->second.PublishedNoSurface &&
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
    return it->second.NoSurfaceWorldEpoch == CaptureStore.WorldEpoch() &&
           !HasDrawableGreedyMesh(chunk_coord) &&
           HasMeshSatisfyingColumnReady(chunk_coord) &&
           it->second.PublishedNoSurface->Matches(
               world.CaptureCurrentGeometryRenderInputs(chunk_coord));
  if (it != GreedyCache.end() &&
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
  {
    const auto &mesh = it->second;
    const auto *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    const auto current_catalog = world.GetCurrentLightCatalog();
    if (!chunk || mesh.ProvisionalLightPreview || !mesh.RenderLight ||
        !HasMeshSatisfyingColumnReady(chunk_coord) ||
        !mesh.RenderGeometryInputs.valid ||
        !mesh.RenderGeometryInputs.Matches(
            world.CaptureGeometryRenderInputs(chunk_coord, current_catalog)) ||
        !world.HasCompleteLightSamplingCalculation(
            chunk_coord, current_catalog) ||
        mesh.MeshedLightRevision != chunk->GetLightFieldRevision() ||
        mesh.PublishRevs.light_rev != chunk->GetLightFieldRevision())
      return false;
    const auto light = world.CaptureRenderLightSnapshot(chunk_coord);
    if (!light || light->LightCatalog() != current_catalog ||
        !light->MatchesGeometry(mesh.RenderGeometryInputs))
      return false;
    const auto same_field = [&](const SectionRenderLightSnapshot &snapshot)
    {
      return snapshot.LightCatalog() == light->LightCatalog() &&
             snapshot.FieldIncarnation() == light->FieldIncarnation() &&
             snapshot.FieldRevision() == light->FieldRevision() &&
             snapshot.Volume() && light->Volume() &&
             (snapshot.Volume() == light->Volume() ||
              snapshot.Volume()->cells == light->Volume()->cells);
    };
    const auto current_binding = [&](const auto &binding)
    {
      return binding && binding->IsLive() &&
             binding->Matches(CaptureStore.WorldEpoch(),
                              mesh.RenderGeometryInputs, *light) &&
             same_field(binding->LightSnapshot());
    };
    return same_field(*mesh.RenderLight) &&
           current_binding(mesh.RenderLightBinding) &&
           (!(mesh.GpuResident && mesh.GpuQuadCount > 0) ||
            current_binding(mesh.GpuRenderLightBinding));
  }
  if (it == GreedyCache.end() || !it->second.PublishedGeomStampsValid ||
      !it->second.MeshedLightHaloSignaturesValid ||
      it->second.ProvisionalLightPreview)
  {
    return false;
  }
  // Revision zero is a valid computed dark field. Explicit capture/halo
  // validity above proves initialization; treating zero as missing bypassed
  // the repair guard for occluded cave sections and remeshed them forever.
  if (!ShouldSkipRedundantRepairForPublishedMeshBridge(
          HasMeshSatisfyingColumnReady(chunk_coord)))
  {
    return false;
  }
  const UChunkManager &chunks = world.GetChunkManager();
  const UChunk *center = chunks.GetChunk(chunk_coord);
  if (!center ||
      center->GetLightFieldRevision() != it->second.MeshedLightRevision)
  {
    return false;
  }
  for (const ChunkInputStamp &stamp : it->second.PublishedGeomStamps)
  {
    if (!ChunkMeshSnapshot::MeshInputStampMatchesWorld(stamp, world))
    {
      return false;
    }
  }
  return GetPublishedLightHaloState(chunk_coord, world, nullptr, nullptr) ==
         PublishedLightHaloState::MatchesCurrent;
}

namespace
{
/// Repair-class dirty reasons: re-requested by census/repair passes. They never
/// carry new input (edits and streaming commits use other reasons), so when the
/// published mesh already reflects the current inputs they only cause identical
/// republications (traced: dozens per chunk, flipping the light preview).
bool IsRedundantRepairReason(MeshRevisionBumpReason reason)
{
  return reason == MeshRevisionBumpReason::PriorityWorldStreamingRepair ||
         reason == MeshRevisionBumpReason::PriorityChunkEmergeRepair ||
         reason == MeshRevisionBumpReason::PriorityWorldCoreRepair ||
         reason == MeshRevisionBumpReason::PriorityLightDependencyRepair ||
         reason == MeshRevisionBumpReason::MissingHoleSeamNeighbor ||
         reason == MeshRevisionBumpReason::FaceDebtCallback;
}
} // namespace

void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord)
{
  MarkDirty(chunkCoord, MeshRevisionBumpReason::MarkDirtyEnqueued);
}

void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord,
                                MeshRevisionBumpReason reason)
{
  // This is an input-change hint, not evidence that completed geometry is
  // obsolete. Its bounded owner validates the actual seven geometry inputs
  // before pairing; real edits retire it there, while repeated repair hints
  // cannot turn the same result back into a worker job.
  if (GeometryAwaitingLight_.count(chunkCoord))
    return;
  if (QueuePublishedLightHint(chunkCoord))
    return;
  static const bool repair_guard_off =
      std::getenv("CUBA_NO_REPAIR_GUARD") != nullptr;
  if (!repair_guard_off && RepairGuardWorld &&
      (IsRedundantRepairReason(reason) ||
       HasPhysicalNoSurfacePublication(chunkCoord)) &&
      IsPublishedMeshCurrentForInputs(chunkCoord, *RepairGuardWorld))
  {
    // The published mesh is a function of exactly these inputs: nothing to
    // repair. Adopt the requested revision so geometry-debt checks that compare
    // Current() with the published revision settle.
    const auto adopt = GreedyCache.find(chunkCoord);
    if (adopt != GreedyCache.end())
    {
      adopt->second.PublishRevs.geom_rev =
          std::max(adopt->second.PublishRevs.geom_rev,
                   MeshRevisions.Current(chunkCoord));
      const auto *chunk =
          RepairGuardWorld->GetChunkManager().GetChunk(chunkCoord);
      const auto *record = GetRenderDemandStore().Find(chunkCoord);
      if (chunk && record && record->world_epoch == CaptureStore.WorldEpoch() &&
          record->incarnation == chunk->GetIncarnation())
      {
        // Cache and demand must observe the same proven equivalent publication.
        // Advancing only the cache leaves an ownerless desired/published gap.
        GetRenderDemandStore().NotePublishedRevs(
            chunkCoord, adopt->second.PublishRevs.geom_rev,
            adopt->second.PublishRevs.light_rev);
      }
    }
    ++RedundantRepairSkipN;
    return;
  }
  if (const char *trace_env = []() -> const char *
      {
        static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
        return v;
      }())
  {
    int tx = 0, ty = 0, tz = 0;
    if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
        chunkCoord == glm::ivec3(tx, ty, tz))
    {
      std::ostringstream message;
      message << "mark_dirty" << "" << " coord=(" << tx << "," << ty << ","
              << tz << ") reason=" << static_cast<int>(reason)
              << " drawable=" << HasDrawableGreedyMesh(chunkCoord)
              << " inDirty=" << Dirty.Contains(chunkCoord);
      CubatariumLogInfo("ChunkTrace", message.str());
    }
  }
  if (!ShouldAdmitDirtyCoord(chunkCoord))
  {
    return;
  }
  // Era51: EnterTerminalHeld SoftDefer survives MarkDirty under enter gate.
  const bool keep_terminal = EnterGpuQuiesceDrain &&
                             EnterTerminalHeld.count(chunkCoord) > 0 &&
                             HasDrawableGreedyMesh(chunkCoord);
  if (keep_terminal)
  {
    // PreferKick only — do not re-Dirty FullyDark terminal remesh churn.
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
    }
    return;
  }
  // Coalesce only while an executable owner still covers the scheduled attempt.
  // A new edit after publication must not be dropped by its historical marker.
  if (ScheduledThisFrame_.count(chunkCoord) > 0 &&
      (HasInflightMeshBuild(chunkCoord) || HasCpuMeshBuildInFlight(chunkCoord) ||
       IsPendingGpuApply(chunkCoord) || IsGpuExtractInFlight(chunkCoord)))
  {
    ++LastDirtyScheduleDedupN;
    return;
  }
  // FZ2.4-P0c / FZ2.7-P3: in-flight coalesce remesh; FirstMesh holes never
  // skip.
  if (ActiveMeshSourceRevision.count(chunkCoord) > 0 && AsyncBuilder &&
      AsyncBuilder->IsInFlight(chunkCoord))
  {
    int64_t horiz = 999;
    if (MeshFocusValid)
    {
      horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    }
    const bool first_mesh_missing = !HasDrawableGreedyMesh(chunkCoord);
    if (ShouldSkipInFlightDirtyRescheduleBridge(
            true, ChunkHasFullyDarkFace(chunkCoord), horiz, first_mesh_missing))
    {
      ++LastDirtyScheduleDedupN;
      return;
    }
  }
  SoftDeferHeld.erase(chunkCoord);
  // Mid-flight MarkDirty used to re-insert Dirty while Active stayed set —
  // Apply then immediately rescheduled forever (standing Dirty≈535 async=42).
  // Defer one remesh after Apply instead of stacking Dirty.
  if (ActiveMeshSourceRevision.find(chunkCoord) !=
      ActiveMeshSourceRevision.end())
  {
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
      return;
    }
    // Era50 / Q2b: FullyDark under enter drain → RemeshQ (not RAA PreferKick
    // loop).
    if (ChunkHasFullyDarkFace(chunkCoord) &&
        HasDrawableGreedyMesh(chunkCoord) && !EnterLitQuiesce)
    {
      // fall through to Dirty.MarkDirty below (erase Active gate via Dirty)
    }
    else
    {
      // Era47 P3 / Era50: EnterLitQuiesce only when worklist remaining==0.
      if (EnterLitQuiesce && HasDrawableGreedyMesh(chunkCoord))
      {
        return;
      }
      if (RemeshAfterApply.count(chunkCoord) > 0 || Dirty.Contains(chunkCoord))
      {
        return;
      }
      RequestRemeshAfterApply(chunkCoord);
      ++MarkDirtyToRaaN;
      return;
    }
  }
  SoftDeferHeld.erase(chunkCoord);
  // Audit16 R1 Gap C: missing drawable in LitDrawable ∪ presentable cy band
  // must enter FirstMeshQ (MarkDirty alone → RemeshQ and Pass1 never
  // schedules).
  if (MeshFocusValid && !HasDrawableGreedyMesh(chunkCoord))
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= kVisualStageLitDrawableHoriz)
    {
      const int pref_cy = MeshVerticalPriorityValid ? MeshVerticalPreferredCy
                                                    : MeshFocusGroundChunk.y;
      // Approximate EnterSpawnPresentableCyRange without sea SoT on cache:
      // player±1 expanded one cy down (sea band).
      if (RepairSliceInPreferredBand(chunkCoord.y, pref_cy))
      {
        MarkDirtyPriority(chunkCoord);
        return;
      }
    }
  }
  if (StarveRemeshForHoles && MeshFocusValid && !HasGreedyMesh(chunkCoord))
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= kVisualStageLitDrawableHoriz)
    {
      MarkDirtyPriority(chunkCoord);
      return;
    }
  }
  const size_t before = Dirty.GetCount();
  Dirty.MarkDirty(chunkCoord);
  if (Dirty.GetCount() == before)
  {
    return;
  }
  int64_t horiz = 999;
  if (MeshFocusValid)
  {
    horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
  }
  if ((!ShouldDeferRimRevisionBumpForPendingGpu(
           MeshFocusValid, horiz, IsPendingGpuApply(chunkCoord),
           HasDrawableGreedyMesh(chunkCoord),
           kI18WitnessComfortEnabled && WitnessSwapGrace_.frames_left > 0 &&
               WitnessSwapGrace_.prior_xz.x == chunkCoord.x &&
               WitnessSwapGrace_.prior_xz.y == chunkCoord.z) ||
       (kI18UnderfeetGraceEnabled && horiz <= 1 &&
        WitnessSwapGrace_.frames_left > 0 &&
        WitnessSwapGrace_.prior_xz.x == chunkCoord.x &&
        WitnessSwapGrace_.prior_xz.y == chunkCoord.z)) &&
      ShouldBumpChunkMeshRevisionOnDirty(chunkCoord, reason))
  {
    BumpChunkMeshRevision(chunkCoord, reason);
  }
  // Do not InvalidateFluidSurface here: full-column remesh calls MarkDirty for
  // every cy×seam and kept fluid_map_dirty permanently high (100+), burning
  // 100–500ms/frame. Fluid map is invalidated once per column on gen/light.
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
}
void UChunkMeshCache::MarkDirtyPriority(glm::ivec3 chunkCoord)
{
  MarkDirtyPriority(chunkCoord, MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UChunkMeshCache::MarkDirtyPriority(glm::ivec3 chunkCoord,
                                        MeshRevisionBumpReason reason)
{
  MarkDirtyPriorityImpl(chunkCoord, reason,
                        ShouldBumpChunkMeshRevisionOnDirty(chunkCoord, reason));
}

void UChunkMeshCache::RequeueDirtyPriority(glm::ivec3 chunkCoord,
                                           MeshRevisionBumpReason reason)
{
  MarkDirtyPriorityImpl(chunkCoord, reason, false);
}

void UChunkMeshCache::MarkDirtyPriorityImpl(glm::ivec3 chunkCoord,
                                            MeshRevisionBumpReason reason,
                                            bool bump_revision,
                                            bool orphaned_retry)
{
  // A completed result is a live owner even after the worker releases it.
  // Revalidate actual input identities in the bounded queue instead of
  // invalidating that owner on an untyped dirty/repair notification.
  if ((!orphaned_retry && GeometryAwaitingLight_.count(chunkCoord)) ||
      std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                  [&](const auto &result) { return result.coord == chunkCoord; }))
    return;
  if (QueuePublishedLightHint(chunkCoord))
    return;
  static const bool repair_guard_off =
      std::getenv("CUBA_NO_REPAIR_GUARD") != nullptr;
  if (!repair_guard_off && RepairGuardWorld &&
      (IsRedundantRepairReason(reason) ||
       HasPhysicalNoSurfacePublication(chunkCoord)) &&
      IsPublishedMeshCurrentForInputs(chunkCoord, *RepairGuardWorld))
  {
    // The published mesh is a function of exactly these inputs: nothing to
    // repair. Adopt the requested revision so geometry-debt checks that compare
    // Current() with the published revision settle.
    const auto adopt = GreedyCache.find(chunkCoord);
    if (adopt != GreedyCache.end())
    {
      adopt->second.PublishRevs.geom_rev =
          std::max(adopt->second.PublishRevs.geom_rev,
                   MeshRevisions.Current(chunkCoord));
      const auto *chunk =
          RepairGuardWorld->GetChunkManager().GetChunk(chunkCoord);
      const auto *record = GetRenderDemandStore().Find(chunkCoord);
      if (chunk && record && record->world_epoch == CaptureStore.WorldEpoch() &&
          record->incarnation == chunk->GetIncarnation())
      {
        // Cache and demand must observe the same proven equivalent publication.
        // Advancing only the cache leaves an ownerless desired/published gap.
        GetRenderDemandStore().NotePublishedRevs(
            chunkCoord, adopt->second.PublishRevs.geom_rev,
            adopt->second.PublishRevs.light_rev);
      }
    }
    ++RedundantRepairSkipN;
    return;
  }
  if (const char *trace_env = []() -> const char *
      {
        static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
        return v;
      }())
  {
    int tx = 0, ty = 0, tz = 0;
    if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
        chunkCoord == glm::ivec3(tx, ty, tz))
    {
      std::ostringstream message;
      message << "mark_dirty" << "_priority" << " coord=(" << tx << "," << ty
              << "," << tz << ") reason=" << static_cast<int>(reason)
              << " drawable=" << HasDrawableGreedyMesh(chunkCoord)
              << " inDirty=" << Dirty.Contains(chunkCoord);
      CubatariumLogInfo("ChunkTrace", message.str());
    }
  }
  if (!ShouldAdmitDirtyCoord(chunkCoord))
  {
    return;
  }
  const bool keep_terminal = EnterGpuQuiesceDrain &&
                             EnterTerminalHeld.count(chunkCoord) > 0 &&
                             HasDrawableGreedyMesh(chunkCoord);
  if (keep_terminal)
  {
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
    }
    return;
  }
  // SRBR-P0.2: SoftDeferHeld under enter → transfer Dirty before
  // ScheduledThisFrame dedup (MarkEnter was a no-op while SoftDeferHeld+ticket
  // owned 000708).
  if (ShouldForceEnterHoleDirtyBridge(EnterLitQuiesce, EnterGpuQuiesceDrain) &&
      SoftDeferHeld.count(chunkCoord) > 0 && !HasDrawableGreedyMesh(chunkCoord))
  {
    const bool existed = Dirty.Contains(chunkCoord);
    Dirty.MarkDirtyPriority(chunkCoord);
    SoftDeferHeld.erase(chunkCoord);
    RemeshAfterApply.erase(chunkCoord);
    if (bump_revision && !existed)
    {
      BumpChunkMeshRevision(chunkCoord,
                            MeshRevisionBumpReason::PriorityEnterSoftDefer);
    }
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    return;
  }
  // SRBR-P0.2: enter FirstMesh hole → one Dirty owner immediately. Bypass
  // Active/RAA/PreferKick — SoftDeferHeld handled above.
  // Do not Invalidate live Inflight here (try_schedule keep-Dirty owns wait).
  if (ShouldForceEnterHoleDirtyBridge(EnterLitQuiesce, EnterGpuQuiesceDrain) &&
      !HasDrawableGreedyMesh(chunkCoord) &&
      SoftDeferHeld.count(chunkCoord) == 0)
  {
    const bool existed = Dirty.Contains(chunkCoord);
    Dirty.MarkDirtyPriority(chunkCoord);
    RemeshAfterApply.erase(chunkCoord);
    if (bump_revision && !existed)
    {
      BumpChunkMeshRevision(chunkCoord,
                            MeshRevisionBumpReason::PriorityEnterFirstMesh);
    }
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    return;
  }
  if (!orphaned_retry && ScheduledThisFrame_.count(chunkCoord) > 0 &&
      (HasInflightMeshBuild(chunkCoord) || HasCpuMeshBuildInFlight(chunkCoord) ||
       IsPendingGpuApply(chunkCoord) || IsGpuExtractInFlight(chunkCoord)))
  {
    ++LastDirtyScheduleDedupN;
    return;
  }
  // FZ2.4-P0c / FZ2.7-P3: in-flight coalesce remesh; FirstMesh holes never
  // skip.
  if (!orphaned_retry && ActiveMeshSourceRevision.count(chunkCoord) > 0 && AsyncBuilder &&
      AsyncBuilder->IsInFlight(chunkCoord))
  {
    int64_t horiz = 999;
    if (MeshFocusValid)
    {
      horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    }
    const bool first_mesh_missing = !HasDrawableGreedyMesh(chunkCoord);
    if (ShouldSkipInFlightDirtyRescheduleBridge(
            true, ChunkHasFullyDarkFace(chunkCoord), horiz, first_mesh_missing))
    {
      ++LastDirtyScheduleDedupN;
      return;
    }
  }
  const bool was_soft_held = SoftDeferHeld.count(chunkCoord) > 0;
  if (!orphaned_retry)
    SoftDeferHeld.erase(chunkCoord);
  int64_t miss_horiz = 999;
  if (MeshFocusValid)
  {
    miss_horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
  }
  if (!orphaned_retry && ActiveMeshSourceRevision.find(chunkCoord) !=
      ActiveMeshSourceRevision.end())
  {
    // Hole (!Drawable): Active+RemeshAfterApply-only left miss sticky after
    // CancelOutside / epoch DiscardedLate (manual 213543). Invalidate only
    // orphan Active (no builder / GPU pending) — invalidating live flight
    // every SoftDefer tick caused DiscardedLate storms (phase2 autofly).
    if (!HasDrawableGreedyMesh(chunkCoord))
    {
      const bool inflight =
          AsyncBuilder && AsyncBuilder->IsInFlight(chunkCoord);
      const bool gpu_pending =
          GpuExtractInFlight.find(chunkCoord) != GpuExtractInFlight.end();
      const bool pending_gpu_apply = IsPendingGpuApply(chunkCoord);
      // SoftDefer empty / Hide⇒Ticket undrawn (EnterLitQuiesce Invalidate
      // below).
      const bool soft_undrawn = was_soft_held || HasGreedyMesh(chunkCoord);
      // FZ2.7-P17: FirstMesh miss undrawn always holds supersede under live
      // flight (manual 100413: !soft_undrawn Forgot → discarded_late storm).
      const bool miss_undrawn = true;
      if (pending_gpu_apply &&
          !ShouldForceEnterHoleDirtyBridge(EnterLitQuiesce, EnterGpuQuiesceDrain))
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      // SRBR-P0.2: enter gate/quiesce hole → one Dirty owner. Do not Invalidate
      // live Inflight (aborts heal); PreferKick pending GPU. P17 miss_undrawn
      // KEEP outside enter.
      const bool live_flight = inflight || gpu_pending || pending_gpu_apply;
      const bool enter_hole_force =
          ShouldForceEnterHoleDirtyBridge(EnterLitQuiesce, EnterGpuQuiesceDrain);
      if (enter_hole_force)
      {
        if (pending_gpu_apply)
        {
          PreferKickPendingGpuQueued(chunkCoord);
        }
        RemeshAfterApply.erase(chunkCoord);
        // fall through to Dirty.MarkDirtyPriority below (Inflight may finish)
      }
      else if (pending_gpu_apply)
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      else if (live_flight ||
               (ShouldHoldInflightSupersedeUnderMissUndrawn(
                    soft_undrawn || miss_undrawn, live_flight,
                    /*has_drawable=*/false) &&
                !ShouldBypassRaAParkForCruiseFirstMesh(
                    WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
                        WorkAdmission.admission_carve_out,
                    miss_horiz,
                    !HasDrawableGreedyMesh(chunkCoord) && LastDirtyFmN == 0,
                    ColumnLoadedNoMeshPressure_ > 0, LastMeshDirtyScheduleOkN,
                    /*first_mesh_floor=*/4,
                    IsFmConsumerStarved(LastDirtyFmN,
                                        LastMeshDirtyScheduleOkN))))
      {
        if (RemeshAfterApply.count(chunkCoord) > 0 ||
            Dirty.Contains(chunkCoord))
        {
          return;
        }
        RequestRemeshAfterApply(chunkCoord);
        ++MarkDirtyToRaaN;
        return;
      }
      else
      {
        InvalidateInFlightMeshBuild(chunkCoord, MeshRevisionBumpReason::InvalidateOrphanedBuild);
        if (AsyncBuilder)
        {
          AsyncBuilder->ForgetInflight(chunkCoord);
        }
      }
    }
    else
    {
      if (IsPendingGpuApply(chunkCoord))
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      // Era50 / Q2b: FullyDark remesh under enter drain → RemeshQ
      // (StaleVertexLight), not FirstMeshQ. Demote if Closeout C parked it in
      // FM.
      if (ChunkHasFullyDarkFace(chunkCoord) && !EnterLitQuiesce)
      {
        const bool existed_dark = Dirty.Contains(chunkCoord);
        Dirty.MarkDirty(chunkCoord, /*demote_first_mesh=*/true);
        if (bump_revision && !existed_dark)
        {
          BumpChunkMeshRevision(
              chunkCoord, MeshRevisionBumpReason::PriorityFullyDarkRemesh);
        }
        InstancesDirty = true;
        GreedyBatchesDirty = true;
        CrossBatchesDirty = true;
        return;
      }
      // Era47 P3 / Era50: EnterLitQuiesce only when worklist remaining==0.
      if (EnterLitQuiesce)
      {
        return;
      }
      if (RemeshAfterApply.count(chunkCoord) > 0 || Dirty.Contains(chunkCoord))
      {
        return;
      }
      RequestRemeshAfterApply(chunkCoord);
      ++MarkDirtyToRaaN;
      return;
    }
  }
  // Re-prioritize / re-queue: bump only when newly entering Dirty.
  // Q2b: MissingResident → FirstMeshQ; published FullyDark → RemeshQ.
  const bool existed = Dirty.Contains(chunkCoord);
  const bool has_drawable = HasDrawableGreedyMesh(chunkCoord);
  const bool fully_dark = ChunkHasFullyDarkFace(chunkCoord);
  if (ShouldRouteRemeshToFirstMeshQueue(has_drawable, fully_dark))
  {
    Dirty.MarkDirtyPriority(chunkCoord);
  }
  else
  {
    Dirty.MarkDirty(chunkCoord, /*demote_first_mesh=*/true);
  }
  if (orphaned_retry)
    SoftDeferHeld.erase(chunkCoord);
  if (bump_revision && !existed)
  {
    BumpChunkMeshRevision(chunkCoord, reason);
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
}

bool UChunkMeshCache::PrioritizeVisibleLightRepairRemesh(glm::ivec3 chunkCoord)
{
  // There is no RemeshQ member while an active build owns a follow-up in RAA.
  // Remember priority only for that explicit deferred owner; requests with no
  // live queue/build owner must not leave a detached marker behind.
  if (!Dirty.Contains(chunkCoord) && RemeshAfterApply.count(chunkCoord) == 0)
  {
    return false;
  }
  if (!Dirty.PrioritizeRemesh(chunkCoord))
  {
    return false;
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  return true;
}

bool UChunkMeshCache::PrioritizeScreenRayRepair(glm::ivec3 chunkCoord)
{
  // The slice may have entered RemeshQ before the camera reached it. An exact
  // solid ray witness with no drawable still needs its first publication;
  // transfer that existing ticket without a revision bump or age reset.
  if (Dirty.Contains(chunkCoord) && !HasDrawableGreedyMesh(chunkCoord) &&
      !Dirty.IsFirstMesh(chunkCoord))
    Dirty.MarkDirtyPriority(chunkCoord);
  if (Dirty.IsFirstMesh(chunkCoord))
    return Dirty.PrioritizeScreenRayFirstMesh(chunkCoord);
  // The current Dirty ticket can be consumed while the async/capture/GPU
  // pipeline still owns the target. Keep the exact ray witness through that
  // owner so a later FaceDebtCallback successor does not return to ordinary
  // RemeshQ behind unrelated work.
  const bool has_owner =
      Dirty.Contains(chunkCoord) || RemeshAfterApply.count(chunkCoord) > 0 ||
      ActiveMeshSourceRevision.count(chunkCoord) > 0 ||
      HasInflightMeshBuild(chunkCoord) || IsGpuExtractInFlight(chunkCoord) ||
      IsPendingGpuApply(chunkCoord) || IsPendingGpuQueued(chunkCoord) ||
      IsPendingGpuKickedOrDispatched(chunkCoord) ||
      HasPendingCaptureWork(chunkCoord);
  if (!has_owner)
  {
    return false;
  }
  if (!Dirty.PrioritizeScreenRayRemesh(chunkCoord))
  {
    return false;
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  return true;
}

void UChunkMeshCache::ClearSatisfiedScreenRayRepairPin(glm::ivec3 chunkCoord)
{
  if (Dirty.Contains(chunkCoord) || RemeshAfterApply.count(chunkCoord) > 0 ||
      MeshRevisions.Current(chunkCoord) >
          GetMeshPublishRevs(chunkCoord).geom_rev)
  {
    return;
  }
  // A mesh publication can close the current revision while the slice still
  // owns face/coverage debt. FaceDebtCallback may create a successor after
  // ApplyMeshResult returns, so publishing one revision is not sufficient to
  // retire a ray witness for a still-visible hole.
  if (const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(chunkCoord))
  {
    if (demand->desired_geom_rev > demand->published_geom_rev ||
        demand->desired_coverage_gen > demand->published_coverage_gen ||
        demand->face_debt_mask != 0 || demand->retained_awaiting_successor)
    {
      return;
    }
  }
  Dirty.ClearDeferredScreenRayRemesh(chunkCoord);
}

void UChunkMeshCache::QueueMeshDependencyInvalidations(
    const UBlockWorld &world,
    const std::vector<glm::ivec3> &changed_input_chunks, const char *cause)
{
  QueueMeshDependencyInvalidations(world, changed_input_chunks.data(),
                                   changed_input_chunks.size(), cause);
}

void UChunkMeshCache::QueueMeshDependencyInvalidations(
    const UBlockWorld &world, const glm::ivec3 *changed_input_chunks,
    size_t count, const char *cause)
{
  if (!changed_input_chunks || count == 0)
    return;
  const UChunkManager &chunks = world.GetChunkManager();
  // Relight and open-sky propagation change mesh light inputs without changing
  // voxel geometry. Keep that distinction through the coalescing queue so a
  // stream of neighbor light updates does not keep advancing the geometry
  // target past the mesh already being built. Any geometry-capable cause wins
  // when both kinds of input touch the same dependent before the drain.
  const bool light_only_dependency =
      cause && (std::strcmp(cause, "relight_light_change") == 0 ||
                std::strcmp(cause, "enter_open_sky_boundary") == 0);
  const MeshRevisionBumpReason dependency_reason =
      light_only_dependency
          ? MeshRevisionBumpReason::PriorityLightDependencyRepair
          : MeshRevisionBumpReason::PriorityDirtyEnqueued;
  const bool retain_open_sky_lifecycle =
      cause && std::strcmp(cause, "enter_open_sky_boundary") == 0;
  const auto published_halo_differs_from =
      [this, &chunks, &world](glm::ivec3 dependent_coord,
                              glm::ivec3 changed_coord)
  {
    const auto mesh = GreedyCache.find(dependent_coord);
    if (mesh == GreedyCache.end() ||
        !mesh->second.MeshedLightHaloSignaturesValid)
    {
      return false;
    }
    const auto checked_offset = MeshRepairNeighborOffset(dependent_coord, changed_coord);
    if (!checked_offset)
    {
      return false;
    }
    const glm::ivec3 neighbor_offset = *checked_offset;

    size_t signature_index = 0;
    for (int dy = -1; dy <= 1; ++dy)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          if (dx == 0 && dy == 0 && dz == 0)
          {
            continue;
          }
          if (neighbor_offset == glm::ivec3(dx, dy, dz))
          {
            const UChunk *neighbor = chunks.GetChunk(changed_coord);
            return mesh->second.MeshedLightHaloSignatures[signature_index] !=
                   ChunkMeshLightHaloSignature(
                       neighbor, neighbor_offset,
                       !neighbor && ChunkMeshSnapshot::IsAbsentOpenSkyChunk(
                                        world, changed_coord));
          }
          ++signature_index;
        }
      }
    }
    return false;
  };
  for (size_t changed_index = 0; changed_index < count; ++changed_index)
  {
    const glm::ivec3 changed_coord = changed_input_chunks[changed_index];
    if (retain_open_sky_lifecycle)
    {
      UJobStageTrace::WatchOpenSkyLifecycleChunk(
          changed_coord.x, changed_coord.y, changed_coord.z);
    }
    for (int dy = -1; dy <= 1; ++dy)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          if (dx == 0 && dy == 0 && dz == 0)
          {
            continue;
          }
          const auto checked_coord = OffsetChunkForRepair(changed_coord, {dx,dy,dz});
          if (!checked_coord)
            continue;
          const glm::ivec3 dependent_coord = *checked_coord;
          if (!chunks.HasChunk(dependent_coord) ||
              !ShouldQueueMeshDependencyInvalidation(
                  HasGreedyMesh(dependent_coord),
                  HasDrawableGreedyMesh(dependent_coord),
                  HasActiveBoundaryOverlay(dependent_coord)))
          {
            continue;
          }
          if (retain_open_sky_lifecycle)
          {
            UJobStageTrace::WatchOpenSkyLifecycleChunk(
                dependent_coord.x, dependent_coord.y, dependent_coord.z);
          }
          const auto [pending, inserted] =
              PendingMeshDependencyInvalidations_.try_emplace(
                  dependent_coord, dependency_reason);
          if (!inserted && !light_only_dependency)
          {
            pending->second = dependency_reason;
          }
          if (inserted)
          {
            ++MeshDependencyQueuedSinceDrain_;
          }
          // Dependency queue ownership is retired once a Dirty/remesh owner
          // exists. Keep a separate durable repair ticket when the currently
          // published mesh is proven to have sampled an older light halo, so
          // pruning that ordinary owner cannot strand stale drawable output.
          if (published_halo_differs_from(dependent_coord, changed_coord))
          {
            (void)QueueStaleLightRemesh(dependent_coord,
                                        "published_halo_changed");
          }
          if (UJobStageTrace::VisualBlackTraceEnabled() &&
              UJobStageTrace::IsVisualChunkWatched(
                  dependent_coord.x, dependent_coord.y, dependent_coord.z))
          {
            CubatariumLogInfo(
                "RelightAudit",
                std::string("mesh_dependency event=queued frame_epoch=") +
                    std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
                    " cause=" + (cause ? cause : "unknown") + " source=(" +
                    std::to_string(changed_coord.x) + "," +
                    std::to_string(changed_coord.y) + "," +
                    std::to_string(changed_coord.z) + ") dependent=(" +
                    std::to_string(dependent_coord.x) + "," +
                    std::to_string(dependent_coord.y) + "," +
                    std::to_string(dependent_coord.z) +
                    ") inserted=" + (inserted ? "1" : "0") + " backlog=" +
                    std::to_string(PendingMeshDependencyInvalidations_.size()));
          }
        }
      }
    }
  }
}

PublishedLightHaloState UChunkMeshCache::GetPublishedLightHaloState(
    glm::ivec3 chunk_coord, const UBlockWorld &world, bool *cache_entry_present,
    bool *signature_stamp_valid) const
{
  if (cache_entry_present)
  {
    *cache_entry_present = false;
  }
  if (signature_stamp_valid)
  {
    *signature_stamp_valid = false;
  }
  const auto mesh = GreedyCache.find(chunk_coord);
  if (mesh == GreedyCache.end())
  {
    return PublishedLightHaloState::Unavailable;
  }
  if (cache_entry_present)
  {
    *cache_entry_present = true;
  }
  // A physical publication owns a certified padded volume independently of
  // the worker's historical baked halo. Compare that actual resource first;
  // raw neighbor light writes cannot invalidate its geometry or its proof.
  if (mesh->second.RenderLightBinding && mesh->second.RenderLight &&
      mesh->second.RenderGeometryInputs.valid)
  {
    const auto current = world.CaptureRenderLightSnapshot(chunk_coord);
    if (signature_stamp_valid)
      *signature_stamp_valid = bool(current);
    if (!current)
      return PublishedLightHaloState::Unavailable;
    return current->MatchesGeometry(mesh->second.RenderGeometryInputs) &&
                   current->LightCatalog() == mesh->second.RenderLight->LightCatalog() &&
                   current->FieldIncarnation() ==
                       mesh->second.RenderLight->FieldIncarnation() &&
                   current->FieldRevision() ==
                       mesh->second.RenderLight->FieldRevision()
               ? PublishedLightHaloState::MatchesCurrent
               : PublishedLightHaloState::DiffersFromCurrent;
  }
  if (!mesh->second.MeshedLightHaloSignaturesValid)
  {
    return PublishedLightHaloState::Unavailable;
  }
  if (signature_stamp_valid)
  {
    *signature_stamp_valid = true;
  }

  const UChunkManager &chunks = world.GetChunkManager();
  size_t signature_index = 0;
  for (int dy = -1; dy <= 1; ++dy)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      for (int dx = -1; dx <= 1; ++dx)
      {
        if (dx == 0 && dy == 0 && dz == 0)
        {
          continue;
        }
        const glm::ivec3 offset(dx, dy, dz);
        const auto neighbor_coord = OffsetChunkForRepair(chunk_coord, offset);
        if (!neighbor_coord)
        {
          if (signature_stamp_valid)
            *signature_stamp_valid = false;
          return PublishedLightHaloState::Unavailable;
        }
        const UChunk *neighbor = chunks.GetChunk(*neighbor_coord);
        if (mesh->second.MeshedLightHaloSignatures[signature_index++] !=
            ChunkMeshLightHaloSignature(
                neighbor, offset,
                !neighbor && ChunkMeshSnapshot::IsAbsentOpenSkyChunk(
                                 world, *neighbor_coord)))
        {
          return PublishedLightHaloState::DiffersFromCurrent;
        }
      }
    }
  }
  return PublishedLightHaloState::MatchesCurrent;
}

void UChunkMeshCache::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk)
{
  QueueMeshDependencyInvalidation(
      dependent_chunk, MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UChunkMeshCache::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk, MeshRevisionBumpReason reason)
{
  if (!ShouldQueueMeshDependencyInvalidation(
          HasGreedyMesh(dependent_chunk),
          HasDrawableGreedyMesh(dependent_chunk),
          HasActiveBoundaryOverlay(dependent_chunk)))
  {
    return;
  }
  const auto [pending, inserted] =
      PendingMeshDependencyInvalidations_.try_emplace(dependent_chunk, reason);
  if (inserted)
  {
    ++MeshDependencyQueuedSinceDrain_;
  }
  else if (reason != MeshRevisionBumpReason::PriorityLightDependencyRepair)
  {
    // This entry point is used for seam/coverage obligations, whose repair can
    // also depend on geometry. Do not let a later light-only input weaken an
    // existing geometry obligation. Geometry-capable input upgrades a
    // coalesced light-only repair.
    pending->second = reason;
  }
  if (UJobStageTrace::VisualBlackTraceEnabled() &&
      UJobStageTrace::IsVisualChunkWatched(dependent_chunk.x, dependent_chunk.y,
                                           dependent_chunk.z))
  {
    const auto retained =
        PendingMeshDependencyInvalidations_.find(dependent_chunk);
    const MeshRevisionBumpReason retained_reason =
        retained == PendingMeshDependencyInvalidations_.end()
            ? reason
            : retained->second;
    CubatariumLogInfo(
        "RelightAudit",
        std::string("mesh_dependency event=queued_single frame_epoch=") +
            std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
            " dependent=(" + std::to_string(dependent_chunk.x) + "," +
            std::to_string(dependent_chunk.y) + "," +
            std::to_string(dependent_chunk.z) +
            ") inserted=" + (inserted ? "1" : "0") + " reason=" +
            UJobStageTrace::MeshRevisionBumpReasonName(retained_reason) +
            " backlog=" +
            std::to_string(PendingMeshDependencyInvalidations_.size()));
  }
}

void UChunkMeshCache::QueueStaleLightRemesh(glm::ivec3 chunk_coord,
                                            const char *cause)
{
  if (!HasDrawableGreedyMesh(chunk_coord) ||
      !PendingStaleLightRemeshes_.insert(chunk_coord).second)
  {
    return;
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo("RelightAudit",
                      "stale_light_debt event=queued coord=(" +
                          std::to_string(chunk_coord.x) + "," +
                          std::to_string(chunk_coord.y) + "," +
                          std::to_string(chunk_coord.z) + ") cause=" +
                          (cause ? cause : "unspecified") + " backlog=" +
                          std::to_string(PendingStaleLightRemeshes_.size()));
  }
}

void UChunkMeshCache::DrainMeshDependencyInvalidations(
    UBlockWorld &world, int max_schedule_per_frame)
{
  LastMeshDependencyQueuedN_ = MeshDependencyQueuedSinceDrain_;
  MeshDependencyQueuedSinceDrain_ = 0;
  LastMeshDependencyAppliedN_ = 0;
  if (PendingMeshDependencyInvalidations_.empty())
  {
    return;
  }

  std::vector<glm::ivec3> candidates;
  try
  {
    candidates.reserve(PendingMeshDependencyInvalidations_.size());
  }
  catch (const std::bad_alloc &)
  {
    // No transfer has started. The persistent index still owns every key.
    return;
  }
  for (const auto &entry : PendingMeshDependencyInvalidations_)
  {
    candidates.push_back(entry.first);
  }
  std::sort(candidates.begin(), candidates.end(),
            [this](glm::ivec3 a, glm::ivec3 b)
            {
              const auto key = [this](glm::ivec3 coord)
              {
                return RepairDependencyOrderKey(
                    coord, MeshFocusGroundChunk, MeshFocusValid);
              };
              return key(a) < key(b);
            });

  // Bound both transfers to an executable owner and retirement of already
  // current publications. Mesh admission/capture/GPU budgets stay unchanged.
  const int enqueue_budget =
      RepairDependencyEnqueueBudget(max_schedule_per_frame);
  int enqueued = 0;
  const auto trace_dependency = [&](const char *event, glm::ivec3 coord,
                                    const char *reason_override = nullptr)
  {
    if (!UJobStageTrace::VisualBlackTraceEnabled() ||
        !UJobStageTrace::IsVisualChunkWatched(coord.x, coord.y, coord.z))
    {
      return;
    }
    const auto pending_reason = PendingMeshDependencyInvalidations_.find(coord);
    const char *reason = reason_override;
    if (!reason)
    {
      reason = pending_reason == PendingMeshDependencyInvalidations_.end()
                   ? "already_drained"
                   : UJobStageTrace::MeshRevisionBumpReasonName(
                         pending_reason->second);
    }
    std::string admission_context;
    if (std::string_view(event) == "admission_failed")
    {
      admission_context =
          " current_inputs=" + std::to_string(IsPublishedMeshCurrentForInputs(coord, world)) +
          " resident_gate=" + std::to_string(ShouldAdmitDirtyCoord(coord)) +
          " guard_world_matches=" + std::to_string(RepairGuardWorld == &world) +
          " awaiting_owner=" + std::to_string(GeometryAwaitingLight_.count(coord) != 0) +
          " returned_owner=" + std::to_string(std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
              [&](const auto &result) { return result.coord == coord; })) +
          " field_hint_owner=" + std::to_string(PublishedLightRefreshPending_.count(coord) != 0) +
          " enter_quiesce=" + std::to_string(EnterLitQuiesce) +
          " enter_gpu_drain=" + std::to_string(EnterGpuQuiesceDrain);
    }
    CubatariumLogInfo(
        "RelightAudit",
        std::string("mesh_dependency event=") + event + " frame_epoch=" +
            std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
            " dependent=(" + std::to_string(coord.x) + "," +
            std::to_string(coord.y) + "," + std::to_string(coord.z) +
            ") dirty=" + (Dirty.Contains(coord) ? "1" : "0") + " raa=" +
            (RemeshAfterApply.count(coord) > 0 ? "1" : "0") + " live=" +
            (((AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
              IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord))
                 ? "1"
                 : "0") +
            " dep_backlog=" +
            std::to_string(PendingMeshDependencyInvalidations_.size()) +
            " reason=" + reason +
            " applied=" + std::to_string(LastMeshDependencyAppliedN_) + admission_context);
  };
  for (const glm::ivec3 coord : candidates)
  {
    if (enqueued >= enqueue_budget)
    {
      break;
    }
    if (!world.GetChunkManager().HasChunk(coord) ||
        !ShouldQueueMeshDependencyInvalidation(HasGreedyMesh(coord),
                                               HasDrawableGreedyMesh(coord),
                                               HasActiveBoundaryOverlay(coord)))
    {
      trace_dependency("drop_no_resident_publication", coord);
      PendingMeshDependencyInvalidations_.erase(coord);
      continue;
    }

    const bool live_pipeline =
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord);
    if (live_pipeline)
    {
      trace_dependency("defer_live_owner", coord);
      continue;
    }
    if (Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0)
    {
      trace_dependency("covered_by_existing_owner", coord);
      PendingMeshDependencyInvalidations_.erase(coord);
      continue;
    }

    InvalidateMeshCapture(coord);
    const auto pending = PendingMeshDependencyInvalidations_.find(coord);
    const MeshRevisionBumpReason reason =
        pending == PendingMeshDependencyInvalidations_.end()
            ? MeshRevisionBumpReason::PriorityDirtyEnqueued
            : pending->second;
    MarkDirtyPriority(coord, reason);
    if (Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord))
    {
      PendingMeshDependencyInvalidations_.erase(coord);
      ++LastMeshDependencyAppliedN_;
      ++enqueued;
      trace_dependency("applied", coord,
                       UJobStageTrace::MeshRevisionBumpReasonName(reason));
      if (OnMeshDependencyAppliedFn_)
      {
        OnMeshDependencyAppliedFn_(coord);
      }
    }
    else if (IsPublishedMeshCurrentForInputs(coord, world))
    {
      // MarkDirtyPriority preserves equivalent revision/demand adoption before
      // returning without work. That proven-current result also settles this
      // dependency;keeping it queued would retry the same no-op indefinitely.
      PendingMeshDependencyInvalidations_.erase(coord);
      ++enqueued;
      trace_dependency("settled_current", coord,
                       UJobStageTrace::MeshRevisionBumpReasonName(reason));
    }
    else
    {
      trace_dependency("admission_failed", coord);
    }
  }
}

void UChunkMeshCache::DrainStaleLightRemeshDebt(UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_schedule_per_frame)
{
  if (max_schedule_per_frame <= 0 || !MeshFocusValid)
  {
    return;
  }

  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const UChunkManager &chunks = world.GetChunkManager();
  // A denied far repair remains durable but must not be injected into Dirty
  // ahead of the normal admission budget. Include the one-chunk approach ring:
  // it can already be on screen even though it is outside the settled publish
  // ring. The existing one-slot-per-four-frames reserve bounds the extra work.
  const int activation_radius =
      std::max(0, std::min(MeshFocusRadiusChunks,
                           kVisualStageFirstMeshRelightApproachHoriz));
  // Discover settled provisional previews, revision-stale drawables, and
  // drawable stale-dark witnesses only when they enter the active visual ring.
  // Far previews retain their ambient fallback without filling the durable
  // queue during long flights.
  for (const auto &entry : GreedyCache)
  {
    const glm::ivec3 coord = entry.first;
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz > activation_radius || !HasDrawableGreedyMesh(coord))
    {
      continue;
    }
    const UChunk *chunk = chunks.GetChunk(coord);
    const uint64_t field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
    const bool revision_stale =
        chunk && (GetMeshedLightRevision(coord) < field_light_rev ||
                  GetMeshPublishRevs(coord).light_rev < field_light_rev);
    const bool has_dark_face = ChunkHasFullyDarkFace(coord);
    const bool stale_dark_face =
        has_dark_face && ChunkHasStaleDarkFaces(coord, world);
    if (!entry.second.ProvisionalLightPreview && !revision_stale &&
        !stale_dark_face)
    {
      continue;
    }
    const ChunkRenderDemandRecord *demand = GetRenderDemandStore().Find(coord);
    if (!chunk || chunk->GetNonAirCount() == 0 || !demand ||
        demand->world_epoch != CaptureStore.WorldEpoch() ||
        demand->incarnation != chunk->GetIncarnation() ||
        !LightSettlementMatchesCurrentCalculationBridge(
            demand, chunk, CaptureStore.WorldEpoch(), world,
            registry.GetDefinitionsCatalogSnapshot()) ||
        demand->desired_light_rev > chunk->GetLightFieldRevision())
    {
      continue;
    }
    QueueStaleLightRemesh(coord, "active_ring_light_probe");
  }
  std::vector<glm::ivec3> candidates;
  try
  {
    candidates.reserve(PendingStaleLightRemeshes_.size());
  }
  catch (const std::bad_alloc &)
  {
    // No transfer has started. The persistent index still owns every key.
    return;
  }
  for (const glm::ivec3 coord : PendingStaleLightRemeshes_)
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= activation_radius)
    {
      candidates.push_back(coord);
    }
  }
  if (candidates.empty())
  {
    return;
  }
  std::sort(candidates.begin(), candidates.end(),
            [this](glm::ivec3 a, glm::ivec3 b)
            {
              const auto key = [this](glm::ivec3 coord)
              {
                return RepairDependencyOrderKey(
                    coord, MeshFocusGroundChunk, MeshFocusValid);
              };
              return key(a) < key(b);
            });

  // Stale-light repair has one enqueue slot per frame, but it still consumes
  // the shared dirty-admission budget. Debt stays in this set when unrelated
  // visible work has exhausted the frame budget.
  constexpr int schedule_budget = 1;
  int admitted = 0;
  for (const glm::ivec3 coord : candidates)
  {
    if (admitted >= schedule_budget)
    {
      break;
    }
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk || chunk->GetNonAirCount() == 0 || !HasDrawableGreedyMesh(coord))
    {
      PendingStaleLightRemeshes_.erase(coord);
      continue;
    }
    if (RequestPublishedLightRefresh(world, registry, coord))
      continue;

    const ChunkRenderDemandRecord *demand = GetRenderDemandStore().Find(coord);
    if (!demand)
    {
      continue;
    }
    if (demand->world_epoch != CaptureStore.WorldEpoch() ||
        demand->incarnation != chunk->GetIncarnation())
    {
      PendingStaleLightRemeshes_.erase(coord);
      continue;
    }
    // Do not hash a published halo while another pipeline stage already owns
    // a replacement. Keep the durable debt and re-evaluate after that owner
    // has either published or been pruned.
    const bool dirty = Dirty.Contains(coord);
    const bool raa_pending = RemeshAfterApply.count(coord) > 0;
    const bool mesh_inflight = HasInflightMeshBuild(coord);
    const bool gpu_owned =
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord) ||
        IsPendingGpuQueued(coord) || IsPendingGpuKickedOrDispatched(coord);
    if (dirty || raa_pending || mesh_inflight || gpu_owned)
    {
      continue;
    }
    // A neighboring mutation can queue this repair while the dependent chunk
    // is still receiving its own settled light. Retain the debt, but do not
    // build a mesh against an intermediate field revision.
    const uint64_t field_light_rev = chunk->GetLightFieldRevision();
    if (!LightSettlementMatchesCurrentCalculationBridge(
            demand, chunk, CaptureStore.WorldEpoch(), world,
            registry.GetDefinitionsCatalogSnapshot()) ||
        demand->desired_light_rev > field_light_rev)
    {
      continue;
    }
    // CommitGpuMeshResult rejects a dark candidate while this column-wide gate
    // is active. Retain the durable halo debt, but do not repeatedly build and
    // upload a candidate that cannot be published until relight opens the gate.
    if (!ShouldAdmitVisualMeshRepairUnderLitGateBridge(
            ShouldDeferBakedMeshUntilLit(coord)))
    {
      continue;
    }

    const uint64_t meshed_light_rev = GetMeshedLightRevision(coord);
    const uint64_t published_light_rev = GetMeshPublishRevs(coord).light_rev;
    const bool has_dark_face = ChunkHasFullyDarkFace(coord);
    const bool stale_dark_face =
        has_dark_face && ChunkHasStaleDarkFaces(coord, world);
    const bool provisional_preview = HasProvisionalLightPreview(coord);
    const bool own_light_current = meshed_light_rev >= field_light_rev &&
                                   published_light_rev >= field_light_rev &&
                                   !provisional_preview && !stale_dark_face;
    const PublishedLightHaloState halo_state =
        GetPublishedLightHaloState(coord, world);
    if (own_light_current &&
        halo_state == PublishedLightHaloState::MatchesCurrent)
    {
      PendingStaleLightRemeshes_.erase(coord);
      if (audit_relight)
      {
        CubatariumLogInfo(
            "RelightAudit",
            "stale_light_debt event=published coord=(" +
                std::to_string(coord.x) + "," + std::to_string(coord.y) + "," +
                std::to_string(coord.z) +
                ") field_light_rev=" + std::to_string(field_light_rev) +
                " meshed_light_rev=" + std::to_string(meshed_light_rev) +
                " published_light_rev=" + std::to_string(published_light_rev) +
                " halo_state=" + std::to_string(static_cast<int>(halo_state)) +
                " backlog=" +
                std::to_string(PendingStaleLightRemeshes_.size()));
      }
      continue;
    }
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    // The stale-light probe samples drawable chunks through the complete lit
    // visual ring (up to activation_radius), while the old fallback only
    // reserved service for the two innermost chunks. Under sustained admission
    // pressure, visible debt at radii 3..8 could therefore stay queued for the
    // whole flight. Preserve the shared budget when it is available, then give
    // one bounded repair slot every four scheduler frames anywhere in that
    // same drawable ring.
    const bool reserved_visible_light_slot =
        horiz <= activation_radius && (Dirty.GetScheduleFrame() % 4u) == 0u;
    if (!TryConsumeDirtyAdmit() && !reserved_visible_light_slot)
    {
      break;
    }

    InvalidateMeshCapture(coord);
    MarkDirty(coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    // Keep a drawable light repair in RemeshQ and apply the existing visible
    // repair priority. MarkDirtyPriority may route ordinary drawable work to
    // the generic remesh lane, where hole/backlog pruning can discard this
    // durable owner's ticket before its light revision is published.
    (void)PrioritizeVisibleLightRepairRemesh(coord);
    const bool has_owner =
        Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        HasInflightMeshBuild(coord) || IsGpuExtractInFlight(coord) ||
        IsPendingGpuApply(coord) || IsPendingGpuQueued(coord) ||
        IsPendingGpuKickedOrDispatched(coord);
    if (!has_owner)
    {
      continue;
    }
    ++admitted;
    if (OnMeshDependencyAppliedFn_)
    {
      OnMeshDependencyAppliedFn_(coord);
    }
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "stale_light_debt event=admitted coord=(" + std::to_string(coord.x) +
              "," + std::to_string(coord.y) + "," + std::to_string(coord.z) +
              ") field_light_rev=" + std::to_string(field_light_rev) +
              " meshed_light_rev=" + std::to_string(meshed_light_rev) +
              " published_light_rev=" + std::to_string(published_light_rev) +
              " dirty=" + std::to_string(Dirty.Contains(coord)) +
              " raa=" + std::to_string(RemeshAfterApply.count(coord) > 0) +
              " mesh_inflight=" + std::to_string(HasInflightMeshBuild(coord)) +
              " gpu_owned=" + std::to_string(gpu_owned) +
              " halo_state=" + std::to_string(static_cast<int>(halo_state)) +
              " backlog=" + std::to_string(PendingStaleLightRemeshes_.size()));
    }
  }
}

void UChunkMeshCache::RequestPackedSettingsRetirement()
{
  PackedSettingsRetirementPending_ = PackedSettingsRetirementPending_ ||
      GetPendingGpuAppliesCount() != 0 ||
      std::any_of(GeometryAwaitingLight_.begin(), GeometryAwaitingLight_.end(),
                  [](const auto &entry) { return entry.second.gpu.has_value(); });
}

void UChunkMeshCache::ReleasePendingGpuTicket(PendingGpuApply &pending)
{
  pending.kick_notice_step = PendingGpuApply::KickNoticeStep::None;
  // valid describes usable compute output, not ownership of the staging slot.
  // Counter/readback failures can invalidate output before the cache cancels
  // it.
  if (GpuPipeline)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(pending.ticket.slotKey);
  if (GpuPipeline && GpuPipeline->MatchesReadbackStorage(pending.ticket) &&
      pending.ticket.fence)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glDeleteSync(pending.ticket.fence);
#endif
  }
  if (GpuPipeline)
    GpuPipeline->ReleaseReadbackSlot(pending.ticket);
  pending.ticket = {};
}

bool UChunkMeshCache::TryDispatchGpuKickNotice(PendingGpuApply &pending)
{
  using Step = PendingGpuApply::KickNoticeStep;
  try
  {
    if (pending.kick_notice_step == Step::Stage)
    {
      if (pending.stageTrace.job_id != 0)
        NoteMeshJobStage(pending.stageTrace, JobStage::GpuKicked);
      pending.kick_notice_step = Step::Extract;
    }
    if (pending.kick_notice_step == Step::Extract)
    {
      GpuExtractInFlight.insert(pending.coord);
      pending.kick_notice_step = Step::Progress;
    }
    if (pending.kick_notice_step == Step::Progress)
    {
      NoteGpuPipelineProgress(pending.coord);
      pending.kick_notice_step = Step::None;
    }
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::ResetGpuDelivery()
{
  auto &delivery = *GpuDelivery_;
  auto &pending = delivery.pending;
  delivery.waiting = false;
  delivery.kick_handoff = false;
  delivery.cancelled = false;
  pending.kick_notice_step = PendingGpuApply::KickNoticeStep::None;
  pending.resultCredit.reset();
  pending.gpuCredit.reset();
  pending.inputCatalog.reset();
  pending.snapshot.renderLight.reset();
  pending.snapshot.worldGeometryIdentity.reset();
  pending.crossCenters.clear();
  pending.ticket = {};
  delivery.result = {};
}

void UChunkMeshCache::DropGpuDelivery(glm::ivec3 coord)
{
  if (!HasGpuDeliveryOwner() || GpuDelivery_->pending.coord != coord)
    return;
  auto &delivery = *GpuDelivery_;
  if (delivery.applying)
  {
    delivery.cancelled = true;
    return;
  }
  if (delivery.kick_handoff)
    ReleasePendingGpuTicket(delivery.pending);
  else if (GpuPipeline)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(delivery.result.slotKey);
  if (delivery.pending.stageTrace.job_id)
    UJobStageTrace::NoteTerminal(delivery.pending.stageTrace, JobStage::Cancelled,
                                 JobTerminalReason::JobIdentityReplaced);
  ResetGpuDelivery();
}

bool UChunkMeshCache::PublishGpuDelivery(const UBlockWorld &world,
                                        UBlockRegistry &registry, bool replay)
{
  auto &delivery = *GpuDelivery_;
  auto &pending = delivery.pending;
  const auto coord = pending.coord;
  const auto &snapshot = pending.snapshot;
  if (replay)
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active == ActiveMeshSourceRevision.end() || active->second != pending.sourceRevision)
    {
      DropGpuDelivery(coord);
      return false;
    }
    if (!world.GetChunkManager().HasChunk(coord))
    {
      ActiveMeshSourceRevision.erase(active);
      DropGpuDelivery(coord);
      return false;
    }
    bool stale = false;
    try
    {
      const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
      const bool catalog_current = snapshot.lightInputs == MeshLightInputs::PhysicalField
          ? SameGeometryCatalog(pending.inputCatalog, current_catalog)
          : pending.inputCatalog == current_catalog;
      stale = !MeshCaptureOwnerStillCurrent(world, snapshot.sourceWorldEpoch,
                                            snapshot.sourceCaptureGeneration, snapshot.lightInputs) ||
          pending.sourceRevision != MeshRevisions.Current(coord) ||
          !catalog_current ||
          (snapshot.lightInputs == MeshLightInputs::PhysicalField &&
           !snapshot.InputsStillValid(world));
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }
    if (stale)
    {
      delivery.applying = true;
      const bool transferred = TryTransferMeshRetryToDirty(world, coord);
      delivery.applying = false;
      if (transferred)
      {
        CaptureStore.Invalidate(coord);
        DropGpuDelivery(coord);
      }
      return false;
    }
  }
  bool defer = false;
  bool committed = false;
  delivery.applying = true;
  {
    struct FinishApply { bool &flag; ~FinishApply() { flag = false; } } finish{delivery.applying};
    committed = CommitGpuMeshResult(
        world, registry, coord, pending.sourceRevision, std::move(delivery.result),
        std::move(pending.crossCenters), pending.accepted_input_stale,
        snapshot.inputStampsValid ? snapshot.inputStamps[0].light : 0ull,
        snapshot.inputStampsValid, snapshot.boundaryOverlay, pending.accepted_geom_stale,
        pending.stageTrace, snapshot.inputStampsValid ? &snapshot.inputStamps : nullptr,
        snapshot.GeometryRenderInputs(pending.inputCatalog), snapshot.renderLight,
        snapshot.sourceWorldEpoch, std::move(pending.resultCredit), &snapshot.lightHaloSignatures,
        snapshot.lightInputs, snapshot.sourceCaptureGeneration, &defer, &delivery.cancelled);
  }
  if (defer && !delivery.cancelled)
    return false;
  if (!GeometryAwaitingLight_.count(coord))
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active != ActiveMeshSourceRevision.end() && active->second == pending.sourceRevision)
      ActiveMeshSourceRevision.erase(active);
  }
  if (defer)
    DropGpuDelivery(coord);
  else
    ResetGpuDelivery();
  return committed;
}

void UChunkMeshCache::CancelPendingGpuOutsideLease(glm::ivec3 focus,
                                                   int keep_horiz_lease)
{
  if (HasGpuDeliveryOwner())
  {
    const auto coord = GpuDelivery_->pending.coord;
    const auto distance = std::max(ChunkRepairAxisDistance(coord.x, focus.x), ChunkRepairAxisDistance(coord.z, focus.z));
    if (keep_horiz_lease < 0 || distance > keep_horiz_lease)
      DropGpuDelivery(coord);
  }
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(it->coord.x, focus.x),
                               ChunkRepairAxisDistance(it->coord.z, focus.z));
    if (keep_horiz_lease >= 0 && horiz <= keep_horiz_lease)
    {
      ++it;
      continue;
    }
    ReleasePendingGpuTicket(*it);
    UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                JobTerminalReason::SubmissionEpochChanged);
    GpuExtractInFlight.erase(it->coord);
    it = PendingGpuApplies.erase(it); // releases pending payload byte credit
    TouchPendingGpuIndex();
  }
}

void UChunkMeshCache::RequeueFailedGpuMesh(glm::ivec3 coord)
{
  // Do not resubmit the same oversized section to the same bounded GPU slot.
  // Retain any drawable predecessor while the ordinary worker budget admits
  // a canonical CPU successor with freshly captured inputs.
  if (CpuMeshRecovery.insert(coord).second)
    CubatariumLogInfo("GpuMeshRecovery", "event=cpu_fallback coord=(" +
                                             std::to_string(coord.x) + "," +
                                             std::to_string(coord.y) + "," +
                                             std::to_string(coord.z) + ")");
  CaptureStore.Invalidate(coord);
  if (HasDrawableGreedyMesh(coord))
    Dirty.MarkDirty(coord);
  else
    Dirty.MarkDirtyPriority(coord);
}

void UChunkMeshCache::EnsureGpuPipeline()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!GpuPipelineInitAttempted)
  {
    GpuPipelineInitAttempted = true;
    if (Render.GpuPackedMeshing)
    {
      GpuPipeline = std::make_unique<UGpuMeshPipeline>();
      if (!GpuPipeline->Init())
      {
        GpuPipeline.reset();
      }
    }
  }
#endif
}

UGpuMeshPipeline *UChunkMeshCache::GetGpuMeshPipeline()
{
  EnsureGpuPipeline();
  return GpuPipeline.get();
}

const UGpuMeshPipeline *UChunkMeshCache::GetGpuMeshPipeline() const
{
  return GpuPipeline.get();
}

void UChunkMeshCache::RemoveChunk(glm::ivec3 chunkCoord)
{
  DropDeferredSynchronousMeshes(chunkCoord, chunkCoord.y);
  DropBakedMeshFollowUp(chunkCoord, chunkCoord.y);
  DropPublishedLightRefresh(chunkCoord);
  DropGeometryAwaitingLight(chunkCoord);
  DropReturnedMeshResult(chunkCoord);
  DropGpuDelivery(chunkCoord);
  ClearPriorLitHoldAge(chunkCoord);
  GetRenderDemandStore().RemoveGeometry(chunkCoord);
  CpuMeshRecovery.erase(chunkCoord);
  PendingStaleLightRemeshes_.erase(chunkCoord);
  PendingMeshDependencyInvalidations_.erase(chunkCoord);
  if (GpuPipeline)
  {
    GpuPipeline->FreeChunk(chunkCoord);
  }
  GpuExtractInFlight.erase(chunkCoord);
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    if (it->coord == chunkCoord)
    {
      ActiveMeshSourceRevision.erase(chunkCoord);
      ReleasePendingGpuTicket(*it);
      UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                   JobTerminalReason::ChunkNotResident);
      it = PendingGpuApplies.erase(it);
      TouchPendingGpuIndex();
    }
    else
    {
      ++it;
    }
  }
  Cache.erase(chunkCoord);
  EraseGreedyChunk(chunkCoord);
  NoteGeometryDirty(chunkCoord);
  const auto vIt = GreedyVertexCountByChunk.find(chunkCoord);
  if (vIt != GreedyVertexCountByChunk.end())
  {
    GreedyVertexCountTotal -= vIt->second;
    GreedyVertexCountByChunk.erase(vIt);
  }
  Dirty.Erase(chunkCoord);
  RemeshAfterApply.erase(chunkCoord);
  RemeshDeferredSet_.erase(chunkCoord);
  RemeshDeferredRing_.Erase(chunkCoord);
  ScheduledThisFrame_.erase(chunkCoord);
  if (AsyncBuilder)
    AsyncBuilder->ForgetInflight(chunkCoord);
  MeshRevisions.Erase(chunkCoord);
  ActiveMeshSourceRevision.erase(chunkCoord);
  if (PendingCaptureSet_.erase(chunkCoord) && CaptureWorker)
    CaptureWorker->CancelCoord(chunkCoord);
  PendingCaptureReady_.erase(chunkCoord);
  CaptureStore.Invalidate(chunkCoord);
  SoftDeferHeld.erase(chunkCoord);
  SoftDeferHeldAge.erase(chunkCoord);
  EnterTerminalHeld.erase(chunkCoord);
  GreedyBatchesDirty = true;
  if (chunkCoord.y == 0)
  {
    const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
    if (CpuFluidSurfaceBuild.Ground() == ground)
    {
      CancelCpuFluidSurfaceBuild();
    }
    FluidSurfaceCache.erase(ground);
    FluidSurfaceDirty.erase(ground);
  }
  ++MeshRevision;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  InvalidateVisibleList();
}

void UChunkMeshCache::RemoveColumn(glm::ivec3 ground_coord, int min_cy,
                                   int max_cy)
{
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  DropDeferredSynchronousMeshes({ground_coord.x, min_cy, ground_coord.z}, max_cy);
  DropBakedMeshFollowUp({ground_coord.x, min_cy, ground_coord.z}, max_cy);
  // Match RemoveChunk, but visit pending tickets once for the signed range.
  // An old ticket can otherwise restore a screen-ray pin after Dirty.Erase.
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    const auto coord = it->coord;
    if (coord.x != ground_coord.x || coord.z != ground_coord.z ||
        coord.y < min_cy || coord.y > max_cy)
    {
      ++it;
      continue;
    }
    ReleasePendingGpuTicket(*it);
    UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                 JobTerminalReason::ChunkNotResident);
    it = PendingGpuApplies.erase(it);
    TouchPendingGpuIndex();
  }
  ForEachChunkRepairSlice(min_cy, max_cy, [&](int cy)
  {
    const glm::ivec3 slice(ground_coord.x, cy, ground_coord.z);
    DropPublishedLightRefresh(slice);
    DropGeometryAwaitingLight(slice);
    DropReturnedMeshResult(slice);
    DropGpuDelivery(slice);
    ClearPriorLitHoldAge(slice);
    GetRenderDemandStore().RemoveGeometry(slice);
    PendingStaleLightRemeshes_.erase(slice);
    PendingMeshDependencyInvalidations_.erase(slice);
    if (GpuPipeline)
    {
      GpuPipeline->FreeChunk(slice);
    }
    Cache.erase(slice);
    EraseGreedyChunk(slice);
    NoteGeometryDirty(slice);
    const auto vIt = GreedyVertexCountByChunk.find(slice);
    if (vIt != GreedyVertexCountByChunk.end())
    {
      GreedyVertexCountTotal -= vIt->second;
      GreedyVertexCountByChunk.erase(vIt);
    }
    Dirty.Erase(slice);
    RemeshAfterApply.erase(slice);
    GpuExtractInFlight.erase(slice);
    RemeshDeferredSet_.erase(slice);
    RemeshDeferredRing_.Erase(slice);
    ScheduledThisFrame_.erase(slice);
    MeshRevisions.Erase(slice);
    ActiveMeshSourceRevision.erase(slice);
    if (PendingCaptureSet_.erase(slice) && CaptureWorker)
      CaptureWorker->CancelCoord(slice);
    PendingCaptureReady_.erase(slice);
    CaptureStore.Invalidate(slice);
    SoftDeferHeld.erase(slice);
    SoftDeferHeldAge.erase(slice);
    if (AsyncBuilder)
    {
      AsyncBuilder->ForgetInflight(slice);
    }
  });
  if (CpuFluidSurfaceBuild.Ground() == ground_coord)
  {
    CancelCpuFluidSurfaceBuild();
  }
  FluidSurfaceCache.erase(ground_coord);
  FluidSurfaceDirty.erase(ground_coord);
  ++MeshRevision;
  GreedyBatchesDirty = true;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  InvalidateVisibleList();
}

bool UChunkMeshCache::NeedsPhysicalFieldInputColumn(glm::ivec3 column) const
{
  if (column.y != 0 ||
      CaptureStore.LightInputsPolicy() != MeshLightInputs::PhysicalField)
    return false;
  for (const auto &[coord, pending] : GeometryAwaitingLight_)
  {
    const auto &result = pending.result;
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (std::max(std::abs(coord.x - column.x), std::abs(coord.z - column.z)) <=
            1 &&
        !HasDrawableGreedyMesh(coord) &&
        CaptureStore.MatchesCaptureOwner(result.sourceWorldEpoch,
                                         result.sourceCaptureGeneration,
                                         result.lightInputs) &&
        result.sourceRevision == MeshRevisions.Current(coord) &&
        active != ActiveMeshSourceRevision.end() &&
        active->second == result.sourceRevision)
      return true;
  }
  return false;
}

bool UChunkMeshCache::ConfigureCapturePolicy(const UBlockWorld &world)
{
  if (PendingKeepDirtyCancellation_)
  {
    if (!TryCancelMeshWorkKeepingDirty(*PendingKeepDirtyCancellation_, &world))
      return false;
    PendingKeepDirtyCancellation_.reset();
  }
  const auto policy = Render.GreedyMeshing && PrepareRenderLight &&
                              Render.Lighting == LightingMode::Full &&
                              world.GetLightingConfigurationIdentity() !=
                                  static_cast<uint64_t>(LightingMode::Flat)
                          ? MeshLightInputs::PhysicalField
                          : MeshLightInputs::Baked;
  return TryRetireMeshWorkForSettings(
      &world, CaptureStore.LightInputsPolicy() != policy ? std::optional<MeshLightInputs>(policy)
                                                        : std::nullopt);
}

bool UChunkMeshCache::TryRetireMeshWorkForSettings(
    const UBlockWorld *world, std::optional<MeshLightInputs> new_policy)
{
  const bool capture_policy_changed = new_policy.has_value();
  const bool reset_mesh_work = capture_policy_changed || CpuSettingsRetirementPending_;
  if (!reset_mesh_work && !PackedSettingsRetirementPending_)
    return true;
  if (MeshDeliveryIsApplying())
    return false;

  // Preserve the original lanes, age and deferred priority hints if preparing
  // any replacement fails. Make a staging copy only if a lane must change.
  auto *settings = DirtySettingsDomain::observer;
  if (settings)
    settings->Begin(Dirty, {ActiveMeshSourceRevision.size(), PendingCaptureSet_.size(),
        PendingCaptureReady_.size(), GeometryAwaitingLight_.size(), ReturnedMeshResults_.size(),
        size_t(bool(SynchronousMeshDelivery_)), PendingGpuApplies.size(), size_t(HasGpuDeliveryOwner()),
        GpuExtractInFlight.size(), RemeshAfterApply.size(), SoftDeferHeld.size(),
        capture_policy_changed ? GreedyCache.size() : 0,
        capture_policy_changed ? PublishedLightRefreshPending_.size() : 0});
  std::optional<UChunkDirtySet> replacement;
  const auto stage_retry = [&](glm::ivec3 coord)
  {
    if (world && !world->GetChunkManager().HasChunk(coord))
      return;
    const bool first_mesh = !HasDrawableGreedyMesh(coord);
    const auto &staged = replacement ? *replacement : Dirty;
    if (first_mesh ? staged.IsFirstMesh(coord) : staged.Contains(coord))
      return;
    if (!replacement)
      replacement.emplace(Dirty);
    if (first_mesh)
      replacement->MarkDirtyPriority(coord);
    else
      replacement->MarkDirty(coord);
    if (settings) settings->Check(*replacement, true);
  };
  const auto has_other_mesh_owner = [&](glm::ivec3 coord, uint64_t revision)
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    const auto awaiting = GeometryAwaitingLight_.find(coord);
    return (active != ActiveMeshSourceRevision.end() && active->second != revision) ||
           (awaiting != GeometryAwaitingLight_.end() && !awaiting->second.gpu) ||
           (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord) ||
           (AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(coord)) ||
           std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                       [&](const auto &result) { return result.coord == coord; });
  };
  const auto visit_packed_sources = [&](const auto &visit)
  {
    if (HasGpuDeliveryOwner())
      visit(GpuDelivery_->pending.coord, GpuDelivery_->pending.sourceRevision);
    for (const auto &pending : PendingGpuApplies)
      visit(pending.coord, pending.sourceRevision);
    for (const auto &[coord, owner] : GeometryAwaitingLight_)
      if (owner.gpu)
        visit(coord, owner.result.sourceRevision);
  };
  try
  {
    if (reset_mesh_work)
    {
      if (capture_policy_changed)
      {
        for (const auto &[coord, mesh] : GreedyCache)
          stage_retry(coord);
        for (const auto &[coord, state] : PublishedLightRefreshPending_)
          stage_retry(coord);
      }
      for (const auto &[coord, revision] : ActiveMeshSourceRevision)
        stage_retry(coord);
      for (const auto &[coord, state] : PendingCaptureSet_)
        stage_retry(coord);
      for (const auto &[coord, state] : PendingCaptureReady_)
        stage_retry(coord);
      for (const auto &[coord, state] : GeometryAwaitingLight_)
        stage_retry(coord);
      for (const auto &result : ReturnedMeshResults_)
        stage_retry(result.coord);
      if (SynchronousMeshDelivery_)
        stage_retry(SynchronousMeshDelivery_->coord);
      if (HasGpuDeliveryOwner())
        stage_retry(GpuDelivery_->pending.coord);
      for (const auto &pending : PendingGpuApplies)
        stage_retry(pending.coord);
      for (const auto &coord : GpuExtractInFlight)
        stage_retry(coord);
      for (const auto &[coord, link] : RemeshAfterApply)
        stage_retry(coord);
      for (const auto &coord : SoftDeferHeld)
        stage_retry(coord);

      // The builder reserves its completed drain before changing submission
      // ownership. Workers cannot publish into the cancelled epoch afterward.
      if (AsyncBuilder)
        AsyncBuilder->CancelPending();
    }
    else
    {
      visit_packed_sources([&](glm::ivec3 coord, uint64_t revision)
      {
        if (!has_other_mesh_owner(coord, revision))
          stage_retry(coord);
      });
    }
  }
  catch (const std::bad_alloc &)
  {
    if (settings)
    {
      settings->refused = true;
      if (replacement) settings->Check(*replacement, true);
      settings->Check(Dirty, false);
    }
    return false;
  }
  static_assert(std::is_nothrow_move_assignable_v<UChunkDirtySet>);
  if (replacement)
    Dirty = std::move(*replacement);
  if (settings)
  {
    settings->committed = true;
    settings->Check(Dirty, false);
  }
  if (!reset_mesh_work)
  {
    visit_packed_sources([&](glm::ivec3 coord, uint64_t revision)
    {
      if (has_other_mesh_owner(coord, revision))
        return;
      ActiveMeshSourceRevision.erase(coord);
      RemeshAfterApply.erase(coord);
      ScheduledThisFrame_.erase(coord);
      CaptureStore.Invalidate(coord);
    });
    for (auto it = GeometryAwaitingLight_.begin(); it != GeometryAwaitingLight_.end();)
    {
      const auto current = it++;
      if (current->second.gpu)
        DropGeometryAwaitingLight(current->first, JobTerminalReason::SubmissionEpochChanged);
    }
    CancelPendingGpuOutsideLease(glm::ivec3(0), -1);
    GpuExtractInFlight.clear();
    PackedSettingsRetirementPending_ = false;
    return true;
  }
  if (capture_policy_changed)
    CaptureStore.SetLightInputsPolicy(*new_policy);
  RetireCaptureRequests({glm::ivec3(0), -1});
  ClearReturnedMeshResults(JobTerminalReason::SubmissionEpochChanged);
  ClearGeometryAwaitingLight(JobTerminalReason::SubmissionEpochChanged);
  if (HasGpuDeliveryOwner())
    DropGpuDelivery(GpuDelivery_->pending.coord);
  for (auto &pending : PendingGpuApplies)
    ReleasePendingGpuTicket(pending);
  PendingGpuApplies.clear();
  TouchPendingGpuIndex();
  GpuExtractInFlight.clear();
  ActiveMeshSourceRevision.clear();
  RemeshAfterApply.clear();
  SoftDeferHeld.clear();
  SoftDeferHeldAge.clear();
  CpuSettingsRetirementPending_ = false;
  PackedSettingsRetirementPending_ = false;
  return true;
}

bool UChunkMeshCache::ShouldDeferBakedMeshUntilLit(glm::ivec3 coord) const
{
  // Physical geometry has no sampled-light inputs. Its separate publication
  // owner still requires the current calculated field before any surface draw.
  return CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked &&
         DeferMeshUntilLit && DeferMeshUntilLit(coord);
}

bool UChunkMeshCache::MeshCaptureOwnerStillCurrent(const UBlockWorld &world,
                                                   uint64_t world_epoch,
                                                   uint64_t generation,
                                                   MeshLightInputs policy) const
{
  return CaptureStore.MatchesCaptureOwner(world_epoch, generation, policy) &&
         (policy != MeshLightInputs::PhysicalField ||
          (PrepareRenderLight && Render.Lighting == LightingMode::Full &&
           world.GetLightingConfigurationIdentity() !=
               static_cast<uint64_t>(LightingMode::Flat)));
}

bool UChunkMeshCache::IsCurrentPhysicalGeometry(
    const UBlockWorld &world, const UBlockRegistry &registry,
    const MeshBuildResult &result) const
{
  const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
  const bool catalog_current = result.lightInputs == MeshLightInputs::PhysicalField
      ? SameGeometryCatalog(result.InputCatalog, current_catalog)
      : result.InputCatalog == current_catalog;
  return PrepareRenderLight && Render.Lighting == LightingMode::Full &&
         world.GetLightingConfigurationIdentity() !=
             static_cast<uint64_t>(LightingMode::Flat) &&
         MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                      result.sourceCaptureGeneration,
                                      result.lightInputs) &&
         result.InputStampsValid && result.GeometryInputs.valid &&
         (!result.BoundaryOverlay.active ||
          result.BoundaryOverlay.missingNeighborFaces == 0) &&
         result.InputCatalog == result.GeometryInputs.catalog && catalog_current &&
         GeometryMatchesSourceStamps(&result.InputStamps,
                                     result.GeometryInputs) &&
         result.GeometryInputs.Matches(world.CaptureGeometryRenderInputs(
             result.coord, current_catalog));
}

namespace
{
struct MeshPublicationLightStorage
{
  const std::unordered_set<const SectionLightVolume *> &world_volumes;
  std::unordered_set<const SectionLightVolume *> seen;
  StlSourceStorage outside_world;
  size_t references{}, shared_with_world{};

  void LightSnapshot(const SectionRenderLightSnapshot &snapshot)
  {
    const auto *volume = snapshot.Volume().get();
    if (!volume)
      return;
    ++references;
    if (!seen.insert(volume).second)
      return;
    if (world_volumes.count(volume))
      ++shared_with_world;
    else
      outside_world.SharedObject<SectionLightVolume>();
  }
  void Binding(const std::shared_ptr<SectionRenderLightBinding> &binding)
  {
    if (binding)
      LightSnapshot(binding->LightSnapshot());
  }
  void MeshSnapshot(const ChunkMeshSnapshot &snapshot)
  {
    if (snapshot.renderLight)
      LightSnapshot(*snapshot.renderLight);
  }
  void MeshResult(const MeshBuildResult &result)
  {
    if (result.RenderLight)
      LightSnapshot(*result.RenderLight);
    if (result.PendingSnapshot)
      MeshSnapshot(*result.PendingSnapshot);
    for (const auto &batch : result.batches)
      DrawBatch(batch);
  }
  template<class Batch> void DrawBatch(const Batch &batch)
  {
    Binding(batch.renderLightBinding);
  }
  void CrossBatch(const CrossInstanceBatch &batch)
  {
    for (const auto &range : batch.lightRanges)
      Binding(range.binding);
  }
  void Geometry(const SectionGeometryRenderInputs &) {}
  void BlockCatalog(const std::shared_ptr<const BlockDefinitionCatalog> &) {}
  void NoSurface(const std::shared_ptr<const SectionNoSurfaceProof> &) {}
};
} // namespace

NameStorageEnvelope UChunkMeshCache::InspectPackedPendingBacking(
    const PendingGpuApply &pending, packed_host_phase::PacketChildren *children) noexcept
{
  StlSourceStorage backing;
  backing.Hash(pending.crossCenters);
  for (const auto &entry : pending.crossCenters)
    backing.VectorBacking(entry.second);
  const auto cross_bytes = backing.bytes.requested;
  backing.VectorBacking(pending.ticket.blockPalette);
  const size_t result_credit_bytes = pending.resultCredit ? sizeof(UPipelineCreditGuard) : 0;
  const size_t gpu_credit_bytes = pending.gpuCredit ? sizeof(UPipelineCreditGuard) : 0;
  backing.Add(result_credit_bytes);
  backing.Add(gpu_credit_bytes);
  if (children)
  {
    children->bytes = backing.bytes.requested;
    children->cross_entries = pending.crossCenters.size();
    children->cross_bytes = cross_bytes;
    children->palette = UGpuMeshPipeline::InspectPackedHostPalette(pending.ticket);
    children->result_credit_id = reinterpret_cast<uintptr_t>(pending.resultCredit.get());
    children->gpu_credit_id = reinterpret_cast<uintptr_t>(pending.gpuCredit.get());
    children->result_credit_bytes = result_credit_bytes;
    children->gpu_credit_bytes = gpu_credit_bytes;
  }
  return backing.bytes;
}

void UChunkMeshCache::ObservePackedHostPhase(
    const PendingGpuApply &pending, const GpuStagingSlotKey &staging,
    packed_host_phase::Point point, packed_host_phase::RangeKind range_kind,
    packed_host_phase::Outcome outcome, const GpuMeshProcessResult *range,
    bool local_packet) const noexcept
{
  using namespace packed_host_phase;
  Sample sample;
  sample.point = point;
  sample.range_kind = range_kind;
  sample.outcome = outcome;
  sample.cache = reinterpret_cast<uintptr_t>(this);
  sample.pipeline = GpuPipeline->InspectPackedHostPipeline();
  sample.world_epoch = CaptureStore.WorldEpoch();
  sample.frame = MeshFocusFrameEpoch;
  sample.job = pending.stageTrace.job_id;
  sample.capture_generation = pending.snapshot.sourceCaptureGeneration;
  sample.staging_storage = reinterpret_cast<uintptr_t>(staging.StorageIdentity());
  sample.staging_index = staging.Index();
  sample.staging_generation = staging.Generation();
  sample.candidate = UGpuMeshPipeline::InspectPackedHostPalette(pending.ticket);
  const auto current = InspectPublicationBacking();
  sample.published = current.published_cpu;
  sample.awaiting = current.awaiting_cpu;
  sample.returned = current.returned_cpu;
  sample.synchronous_delivery = current.synchronous_delivery_cpu;
  sample.packed_delivery = current.packed_delivery_cpu;
  sample.gpu_pending = current.gpu_pending_host;
  sample.capture_cache = current.capture_cache.backing;
  if (point == Point::FinishBefore || point == Point::Delivery)
  {
    InspectPackedPendingBacking(pending, &sample.owner_children);
    sample.gpu_pending_count = current.gpu_pending_snapshots;
    sample.gpu_pending_queue_bytes = current.gpu_pending_queue_requested_bytes;
    if (GpuDelivery_)
    {
      sample.delivery_owner = reinterpret_cast<uintptr_t>(GpuDelivery_.get());
      if (&pending == &GpuDelivery_->pending)
        sample.delivery_children = sample.owner_children;
      else
        InspectPackedPendingBacking(GpuDelivery_->pending, &sample.delivery_children);
      StlSourceStorage delivery_range;
      delivery_range.VectorBacking(GpuDelivery_->result.blockRanges);
      sample.delivery_range_bytes = delivery_range.bytes.requested;
    }
  }
  const auto published = GreedyCache.find(pending.coord);
  if (published != GreedyCache.end())
  {
    StlSourceStorage backing;
    backing.VectorBacking(published->second.GpuBlockRanges);
    sample.published_range = backing.bytes;
    sample.published_range_id = reinterpret_cast<uintptr_t>(published->second.GpuBlockRanges.data());
  }
  if (AsyncBuilder)
  {
    const auto retry = AsyncBuilder->GetRetryStorageSnapshot();
    sample.worker = reinterpret_cast<uintptr_t>(AsyncBuilder.get());
    sample.worker_in_flight = retry.in_flight_count;
    sample.worker_completed = retry.completed_count;
    sample.worker_job_bytes = retry.jobs.live_bytes;
    sample.worker_retry_bytes = retry.discarded.live_bytes;
    StlSourceStorage slots, ready, inactive, allocator;
    allocator.SharedObject<UConcurrentAllocationCountingResource>();
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t capacity) {
          slots.Buffer(capacity, sizeof(MeshBuildResult));
          sample.worker_task_bytes = AsyncBuilder->InspectTaskStorage().live_bytes;
        }, [&](const MeshBuildResult &value, bool is_ready) {
          AddMeshResultBacking(is_ready ? ready : inactive, value);
        });
    sample.worker_slots = slots.bytes;
    sample.worker_ready = ready.bytes;
    sample.worker_inactive = inactive.bytes;
    sample.worker_task_allocator = allocator.bytes;
  }
  const auto note_palette = [&](const auto &entry, PaletteOwner owner) {
    if (GpuPipeline->OwnsReadbackSlot(entry.ticket))
    {
      auto palette = UGpuMeshPipeline::InspectPackedHostPalette(entry.ticket);
      palette.owner = owner;
      sample.cache_palettes[palette.index] = palette;
    }
  };
  for (const auto &entry : PendingGpuApplies)
    note_palette(entry, PaletteOwner::Pending);
  if (GpuDelivery_)
    note_palette(GpuDelivery_->pending, PaletteOwner::Delivery);
  sample.has_local_packet = local_packet;
  if (local_packet)
  {
    sample.local_packet = InspectPackedPendingBacking(pending);
    sample.local_cross_owner = reinterpret_cast<uintptr_t>(&pending.crossCenters);
    sample.local_cross_entries = pending.crossCenters.size();
    sample.local_result_credit = reinterpret_cast<uintptr_t>(pending.resultCredit.get());
    sample.local_gpu_credit = reinterpret_cast<uintptr_t>(pending.gpuCredit.get());
    sample.local_credit_bytes = (bool(pending.resultCredit) + bool(pending.gpuCredit)) *
                               sizeof(UPipelineCreditGuard);
    sample.local_cross_bytes = sample.local_packet.requested - sample.local_credit_bytes -
                              sample.candidate.bytes;
  }
  if (range)
  {
    StlSourceStorage backing;
    backing.VectorBacking(range->blockRanges);
    sample.range = backing.bytes;
    sample.range_id = reinterpret_cast<uintptr_t>(range->blockRanges.data());
    sample.range_capacity = range->blockRanges.capacity();
  }
  Observe(Context, sample);
}

UChunkMeshCache::PublicationStorage UChunkMeshCache::InspectPublicationBacking() const
{
  PublicationStorage out;
  StlSourceStorage published, awaiting, returned, sync_delivery, gpu_delivery, gpu_pending;
  published.Hash(GreedyCache);
  published.Hash(Cache);
  for (const auto &entry : Cache)
    published.VectorBacking(entry.second);
  for (const auto &[coord, mesh] : GreedyCache)
  {
    AddMeshCpuBacking(published, mesh.batches, mesh.crossCenters);
    published.VectorBacking(mesh.GpuBlockRanges);
    const bool drawable = mesh.GpuResident || !mesh.batches.empty() ||
                          HasCrossInstances(mesh.crossCenters);
    out.published += drawable;
    if (drawable && GeometryAwaitingLight_.count(coord))
    {
      ++out.prior_with_awaiting;
      out.packed_prior_with_awaiting += mesh.GpuResident;
    }
  }
  published.VectorBacking(Instances);
  published.VectorBacking(GreedyOpaqueCutoutRefs);
  published.VectorBacking(GreedyTransparentRefs);
  for (const auto *refs : {&GpuPackedOpaqueRefs, &GpuPackedTransparentRefs})
  {
    published.VectorBacking(*refs);
    for (const auto &ref : *refs)
      published.VectorBacking(ref.blockRanges);
  }
  published.VectorBacking(CrossBatches);
  for (const auto &batch : CrossBatches)
  {
    published.VectorBacking(batch.instances);
    published.VectorBacking(batch.lightRanges);
  }

  awaiting.Hash(GeometryAwaitingLight_);
  awaiting.VectorBacking(GeometryAwaitingLightQueue_);
  out.awaiting = GeometryAwaitingLight_.size();
  for (const auto &entry : GeometryAwaitingLight_)
  {
    const auto &owner = entry.second;
    AddMeshResultBacking(awaiting, owner.result);
    if (owner.gpu)
    {
      awaiting.VectorBacking(owner.gpu->blockRanges);
      ++out.awaiting_packed_slots;
    }
  }
  out.awaiting_packed_slot_bytes = out.awaiting_packed_slots * UGpuMeshSlotAllocator::kBytesPerSlot;
  const auto add_deliveries = [&](const std::vector<MeshBuildResult> &batch) {
    returned.VectorBacking(batch);
    out.returned += batch.size();
    for (const auto &result : batch)
      AddMeshResultBacking(returned, result);
  };
  add_deliveries(ReturnedMeshResults_);
  if (ActiveMeshDelivery_)
    add_deliveries(ActiveMeshDelivery_->batch);
  if (SynchronousMeshDelivery_)
  {
    sync_delivery.Add(sizeof(MeshBuildResult));
    AddMeshResultBacking(sync_delivery, *SynchronousMeshDelivery_);
  }
  const auto add_gpu_payload = [](StlSourceStorage &storage, const PendingGpuApply &pending) {
    const auto backing = InspectPackedPendingBacking(pending);
    storage.Add(backing.requested);
    storage.bytes.supported &= backing.supported;
    storage.bytes.overflow |= backing.overflow;
  };
  // Deque blocks already hold the inline GPU snapshots.
  out.gpu_pending_snapshots = PendingGpuApplies.size();
  out.gpu_pending_queue_requested_bytes = PendingGpuMemory.GetSnapshot().live_bytes;
  gpu_pending.Add(out.gpu_pending_queue_requested_bytes);
  for (const auto &pending : PendingGpuApplies)
    add_gpu_payload(gpu_pending, pending);
  if (GpuDelivery_)
  {
    gpu_delivery.Add(sizeof(PackedGpuDelivery));
    add_gpu_payload(gpu_delivery, GpuDelivery_->pending);
    gpu_delivery.VectorBacking(GpuDelivery_->result.blockRanges);
    if ((GpuDelivery_->waiting && GpuDelivery_->result.slotIndex >= 0) ||
        (GpuDelivery_->kick_handoff && GpuDelivery_->pending.ticket.slotKey.IsValid()))
      out.packed_delivery_slot_bytes = UGpuMeshSlotAllocator::kBytesPerSlot;
  }
  out.gpu_pending_host = gpu_pending.bytes;
  out.capture_cache = CaptureStore.InspectStorage();
  out.published_cpu = published.bytes;
  out.awaiting_cpu = awaiting.bytes;
  out.returned_cpu = returned.bytes;
  out.synchronous_delivery_cpu = sync_delivery.bytes;
  out.packed_delivery_cpu = gpu_delivery.bytes;
  out.pending_publication_notices = MeshPublicationNoticeCount_;
  // This backing is part of published.Hash(GreedyCache) above.
  out.embedded_notice_bytes = GreedyCache.size() * sizeof(MeshPublicationNotice);
  out.synchronous_delivery = bool(SynchronousMeshDelivery_);
  return out;
}

UChunkMeshCache::PublicationStorage UChunkMeshCache::InspectPublicationStorage(
    const std::unordered_set<const SectionLightVolume *> &world_volumes) const
{
  auto out = InspectPublicationBacking();
  MeshPublicationLightStorage light{world_volumes};
  InspectCatalogRoots(light);
  StlSourceStorage completed, completed_inactive, completed_slots;
  StlSourceStorage mesh_task_allocator;
  if (AsyncBuilder)
  {
    mesh_task_allocator.SharedObject<UConcurrentAllocationCountingResource>();
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t slots) {
          out.mesh_tasks = AsyncBuilder->InspectTaskStorage();
          out.completed_slot_capacity = slots;
          completed_slots.Buffer(slots, sizeof(MeshBuildResult));
        }, [&](const MeshBuildResult &result, bool ready) {
          if (ready)
          {
            ++out.completed_results;
            out.completed_gpu_snapshots += bool(result.PendingSnapshot);
            out.completed_result_credits += result.ResultCredit && result.ResultCredit->Held();
          }
          else
            ++out.completed_inactive_slots;
          AddMeshResultBacking(ready ? completed : completed_inactive, result);
          light.MeshResult(result);
        });
  }
  out.completed_result_backing = completed.bytes;
  out.completed_result_inactive_backing = completed_inactive.bytes;
  out.completed_result_slots = completed_slots.bytes;
  out.mesh_task_allocator = mesh_task_allocator.bytes;
  out.light_outside_world = light.outside_world.bytes;
  out.light_references = light.references;
  out.distinct_lights = light.seen.size();
  out.world_shared_lights = light.shared_with_world;
  return out;
}

bool UChunkMeshCache::IsApplyingAwaitingLight(glm::ivec3 coord) const
{
  return ApplyingAwaitingLight_ && ApplyingAwaitingLight_->result.coord == coord;
}

void UChunkMeshCache::ReleaseAwaitingLightStorage(const GeometryAwaitingLight &owner)
{
  if (GpuPipeline && owner.gpu)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(owner.gpu->slotKey);
  GeometryAwaitingLightBytes_ -= owner.bytes;
}

void UChunkMeshCache::DropGeometryAwaitingLight(glm::ivec3 coord,
                                                 JobTerminalReason reason)
{
  const auto found = GeometryAwaitingLight_.find(coord);
  if (found == GeometryAwaitingLight_.end())
    return;
  if (&found->second == ApplyingAwaitingLight_)
  {
    found->second.cancelled = true;
    return;
  }
  if (found->second.result.jobId)
    UJobStageTrace::NoteTerminal(found->second.result.stageTrace,
                                 JobStage::Cancelled,
                                 reason);
  ReleaseAwaitingLightStorage(found->second);
  GeometryAwaitingLight_.erase(found);
  const auto queued = std::find(GeometryAwaitingLightQueue_.begin(),
                                GeometryAwaitingLightQueue_.end(), coord);
  if (queued != GeometryAwaitingLightQueue_.end())
    GeometryAwaitingLightQueue_.erase(queued);
}

void UChunkMeshCache::ClearGeometryAwaitingLight(JobTerminalReason reason)
{
  for (auto it = GeometryAwaitingLight_.begin(); it != GeometryAwaitingLight_.end();)
  {
    auto &owner = it->second;
    if (&owner == ApplyingAwaitingLight_)
    {
      owner.cancelled = true;
      ++it;
      continue;
    }
    if (owner.result.jobId)
      UJobStageTrace::NoteTerminal(owner.result.stageTrace,
                                   JobStage::Cancelled, reason);
    ReleaseAwaitingLightStorage(owner);
    it = GeometryAwaitingLight_.erase(it);
  }
  GeometryAwaitingLightQueue_.clear();
  GeometryAwaitingLightDrainPhase_ = 0;
}

bool UChunkMeshCache::RetainGeometryAwaitingLight(
    const UBlockWorld &world, const UBlockRegistry &registry,
    MeshBuildResult &&result, GpuMeshProcessResult *gpu,
    bool *allocation_refused)
{
  if (result.GpuExtractPending || result.PendingSnapshot ||
      !IsCurrentPhysicalGeometry(world, registry, result) ||
      result.sourceRevision != MeshRevisions.Current(result.coord))
    return false;
  if (gpu && (!GpuPipeline || gpu->slotIndex != gpu->slotKey.Index() ||
              !GpuPipeline->GetAllocator().OwnsStagingSlot(gpu->slotKey)))
    return false;
  const auto active = ActiveMeshSourceRevision.find(result.coord);
  if (active != ActiveMeshSourceRevision.end() &&
      active->second != result.sourceRevision)
    return false;
  StlSourceStorage storage;
  storage.Add(sizeof(GeometryAwaitingLight));
  AddMeshCpuBacking(storage, result.batches, result.crossCenters);
  if (gpu)
  {
    storage.VectorBacking(gpu->blockRanges);
    storage.Add(UGpuMeshSlotAllocator::kBytesPerSlot);
  }
  const size_t bytes = storage.bytes.requested;
  if (storage.bytes.overflow || GeometryAwaitingLight_.count(result.coord))
    return false;
  if (GeometryAwaitingLight_.size() >= kAwaitingLightMaxCount ||
      bytes > kAwaitingLightMaxBytes - GeometryAwaitingLightBytes_)
  {
    // The existing caller owns the retry. Only record why it was needed.
    LastMeshSnapshotDeferStats.GeometryLightCapacityRefused = true;
    return false;
  }
  const glm::ivec3 coord = result.coord;
  auto owner = GeometryAwaitingLight_.end();
  try
  {
    GeometryAwaitingLightQueue_.reserve(kAwaitingLightMaxCount);
    owner = GeometryAwaitingLight_.try_emplace(coord).first;
    if (active == ActiveMeshSourceRevision.end())
      ActiveMeshSourceRevision.try_emplace(coord, result.sourceRevision);
  }
  catch (const std::bad_alloc &)
  {
    if (owner != GeometryAwaitingLight_.end())
      GeometryAwaitingLight_.erase(owner);
    if (allocation_refused)
      *allocation_refused = true;
    return false;
  }
  // Move-assign into the allocated node. Move construction of an STL hash
  // table may need a new sentinel on the pinned Windows implementation.
  static_assert(std::is_nothrow_move_assignable_v<MeshBuildResult>);
  static_assert(std::is_nothrow_move_constructible_v<GpuMeshProcessResult>);
  owner->second.result = std::move(result);
  if (gpu)
    owner->second.gpu.emplace(std::move(*gpu));
  owner->second.bytes = bytes;
  GeometryAwaitingLightQueue_.push_back(coord);
  GeometryAwaitingLightBytes_ += bytes;
  Dirty.Erase(coord);
  RemeshAfterApply.erase(coord);
  LastApplyWasRetainedPrior_ = true;
  if (owner->second.result.jobId)
    NoteMeshJobStage(owner->second.result.stageTrace, JobStage::AwaitingLight);
  return true;
}

bool UChunkMeshCache::NotifyGeometryLightReady(glm::ivec3 coord)
{
  const auto found = GeometryAwaitingLight_.find(coord);
  if (found == GeometryAwaitingLight_.end())
    return false;
  if (!found->second.lightReadyHint)
  {
    found->second.lightReadyHint = true;
    if (IsPublicationTraceChunk(coord))
    {
      std::ostringstream message;
      message << "field_completion_hint coord=(" << coord.x << "," << coord.y
              << "," << coord.z << ") frame_epoch=" << MeshFocusFrameEpoch
              << " source_revision=" << found->second.result.sourceRevision;
      CubatariumLogInfo("ChunkPublication", message.str());
    }
  }
  return true;
}

int UChunkMeshCache::DrainGeometryAwaitingLight(const UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_count)
{
  if (ApplyingAwaitingLight_)
    return 0;
  const size_t count =
      std::min(GeometryAwaitingLightQueue_.size(),
               MeshDeliveryBudgetLimitedBridge(max_count));
  int published = 0;
  for (size_t n = 0; n < count && !GeometryAwaitingLightQueue_.empty(); ++n)
  {
    auto selected = GeometryAwaitingLightQueue_.begin();
    // Two checks per four may prefer a completed field; the other two keep
    // FIFO progress even under repeated hints and one-check drain budgets.
    if (GeometryAwaitingLightDrainPhase_ < 2)
    {
      const auto hinted = std::find_if(
          GeometryAwaitingLightQueue_.begin(),
          GeometryAwaitingLightQueue_.end(), [this](glm::ivec3 candidate)
          { return GeometryAwaitingLight_.at(candidate).lightReadyHint; });
      if (hinted != GeometryAwaitingLightQueue_.end())
        selected = hinted;
    }
    GeometryAwaitingLightDrainPhase_ =
        (GeometryAwaitingLightDrainPhase_ + 1) % 4;
    const glm::ivec3 coord = *selected;
    GeometryAwaitingLightQueue_.erase(selected);
    auto &owner = GeometryAwaitingLight_.at(coord);
    owner.lightReadyHint = false;
    auto &ready = owner.result;
    const auto retry = [&]() { GeometryAwaitingLightQueue_.push_back(coord); };
    const auto retire = [&]()
    {
      ReleaseAwaitingLightStorage(owner);
      GeometryAwaitingLight_.erase(coord);
    };
    const auto active = ActiveMeshSourceRevision.find(coord);
    const bool owned = active != ActiveMeshSourceRevision.end() &&
                       active->second == ready.sourceRevision;
    const bool capture_current = MeshCaptureOwnerStillCurrent(
        world, ready.sourceWorldEpoch, ready.sourceCaptureGeneration, ready.lightInputs);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const bool geometry_current = IsCurrentPhysicalGeometry(world, registry, ready);
    const bool revision_current = ready.sourceRevision == MeshRevisions.Current(coord);
    const bool slot_current = !owner.gpu ||
        (GpuPipeline && GpuPipeline->GetAllocator().OwnsStagingSlot(owner.gpu->slotKey));
    if (!capture_current || !owned || !revision_current || !geometry_current || !slot_current)
    {
      const bool bump_revision = capture_current && owned && revision_current && !geometry_current;
      // A newer active revision already owns its demand. Otherwise establish
      // the current Dirty request before releasing the stale candidate.
      if (chunk && (owned || active == ActiveMeshSourceRevision.end()))
      {
        if (!TryTransferMeshRetryToDirty(world, coord, bump_revision))
        {
          retry();
          continue;
        }
        CaptureStore.Invalidate(coord);
      }
      else if (owned)
        ActiveMeshSourceRevision.erase(active);
      if (ready.jobId)
        UJobStageTrace::NoteTerminal(ready.stageTrace, JobStage::Retired,
            capture_current ? JobTerminalReason::StaleGeometryInput
                            : JobTerminalReason::SubmissionEpochChanged);
      retire();
      continue;
    }

    std::optional<SectionRenderLightSnapshot> light;
    bool settled = false;
    try
    {
      light = world.CaptureRenderLightSnapshot(coord);
      const auto *demand = GetRenderDemandStore().Find(coord);
      settled = light && light->MatchesGeometry(ready.GeometryInputs) &&
          LightSettlementMatchesCurrentCalculationBridge(demand, chunk,
              CaptureStore.WorldEpoch(), world, light->LightCatalog());
    }
    catch (const std::bad_alloc &)
    {
      retry();
      continue;
    }
    if (!settled)
    {
      // Retention removes the Dirty producer. Keep this in-focus consumer
      // visible to the bounded world light service until its field arrives.
      // Never create a new demand identity from an old geometry candidate.
      const auto epoch = CaptureStore.WorldEpoch();
      auto &store = GetRenderDemandStore();
      const auto *record = store.Find(coord);
      if (MeshFocusValid && !IsOutsideScheduleFocus(coord) && chunk &&
          record && record->world_epoch == epoch &&
          record->incarnation == chunk->GetIncarnation())
      {
        try
        {
          store.RequestLightSample(coord, epoch, MeshFocusFrameEpoch, 8);
        }
        catch (const std::bad_alloc &)
        {
          // The retained result remains the retry owner on the next visit.
        }
      }
      retry();
      continue;
    }

    ready.RenderLight = std::move(light);
    ready.ProvisionalLightPreview = false;
    ready.IndependentPhysicalField = true;
    const auto before = GetPublishCount(coord);
    ApplyingAwaitingLight_ = &owner;
    bool deferred = false;
    try
    {
      if (owner.gpu)
      {
        owner.gpu->provisionalLightPreview = false;
        const bool committed = CommitGpuMeshResult(
            world, registry, coord, ready.sourceRevision, std::move(*owner.gpu),
            std::move(ready.crossCenters), false, chunk->GetLightFieldRevision(),
            true, ready.BoundaryOverlay, false, ready.stageTrace,
            &ready.InputStamps, ready.GeometryInputs, ready.RenderLight,
            ready.sourceWorldEpoch, std::move(ready.ResultCredit),
            &ready.InputLightHaloSignatures, ready.lightInputs,
            ready.sourceCaptureGeneration, &deferred, &owner.cancelled);
        if (committed)
        {
          ++LastGpuFinishN;
          NoteGpuPipelineProgress(coord);
        }
      }
      else
        ApplyMeshResult(world, registry, std::move(ready), &deferred);
    }
    catch (...)
    {
      ApplyingAwaitingLight_ = nullptr;
      if (owner.cancelled)
        retire();
      else
        retry();
      throw;
    }
    ApplyingAwaitingLight_ = nullptr;
    if (deferred && !owner.cancelled)
      retry();
    else
      retire();
    published += GetPublishCount(coord) != before;
  }
  return published;
}


} // namespace cutum
