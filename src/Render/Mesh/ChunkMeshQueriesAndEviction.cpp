#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Engine/GreedyPassBatchRefs.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/ChunkMeshRevisionRegistry.h"
#include "Render/Mesh/DirtyDeferredDomain.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Render/Mesh/MeshLightSampling.h"
#include "Render/Mesh/MeshPublicationThreadState.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <sstream>
#include <vector>

namespace cutum
{
using namespace mesh_cache_detail;
constexpr int kRemeshDeferredRingMax = DeferredRemeshRing::Capacity;
bool UChunkMeshCache::HasPendingDirty() const
{
  return !Dirty.empty() || HasPendingAsyncMeshWork();
}

bool UChunkMeshCache::HasGreedyMesh(glm::ivec3 chunk_coord) const
{
  return GreedyCache.find(chunk_coord) != GreedyCache.end();
}

bool UChunkMeshCache::ChunkHasLiveGpuDraw(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end() || !it->second.GpuResident ||
      it->second.GpuQuadCount == 0)
  {
    return false;
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  return pipe && pipe->HasGpuMesh(chunk_coord);
}

uint64_t
UChunkMeshCache::QueryLiveGpuResidencyToken(glm::ivec3 chunk_coord) const
{
  if (!ChunkHasLiveGpuDraw(chunk_coord))
  {
    return 0;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end() || it->second.GpuSlotIndex < 0)
  {
    return 0;
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  const GpuMeshSlot *slot =
      pipe ? pipe->GetAllocator().GetSlot(chunk_coord) : nullptr;
  const uint32_t quads =
      slot ? slot->QuadCount : static_cast<uint32_t>(it->second.GpuQuadCount);
  if (quads == 0)
  {
    return 0;
  }
  return (static_cast<uint64_t>(quads) << 32) |
         static_cast<uint32_t>(it->second.GpuSlotIndex);
}

void UChunkMeshCache::ClearStaleGpuResidentFlags(glm::ivec3 chunk_coord)
{
  auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return;
  }
  if (!it->second.GpuResident || it->second.GpuQuadCount == 0)
  {
    return;
  }
  it->second.GpuResident = false;
  it->second.GpuSlotIndex = -1;
  it->second.GpuQuadCount = 0;
  it->second.GpuRenderLightBinding.reset();
  it->second.GpuHasDarkFace = false;
  it->second.GpuHasLitDrawableFace = false;
  it->second.GpuBlockRanges.clear();
  it->second.GpuTransparent = false;
}

bool UChunkMeshCache::TryEvictFarthestGpuMeshForStagingSlot(
    const UBlockWorld &world, UGpuMeshPipeline &pipeline)
{
  UGpuMeshSlotAllocator &allocator = pipeline.GetAllocator();
  if (allocator.GetFreeSlotCount() != 0)
  {
    return false;
  }

  // A slot is reusable only when its chunk is outside both the draw horizon
  // and the active rebuild focus. Keep an extra two-chunk guard band so a
  // small camera/focus lag cannot turn an eviction into a visible hole.
  const int protected_radius =
      std::max({RenderDistanceChunks,
                MeshFocusValid ? MeshFocusRadiusChunks : 0, 1}) +
      2;
  auto best = GreedyCache.end();
  bool best_has_cpu_fallback = false;
  int best_horizontal_distance = -1;
  int best_vertical_distance = -1;

  for (auto it = GreedyCache.begin(); it != GreedyCache.end(); ++it)
  {
    const glm::ivec3 coord = it->first;
    const ChunkGreedyMesh &mesh = it->second;
    if (!MeshFocusValid || !mesh.GpuResident || mesh.GpuQuadCount == 0 ||
        !world.GetChunkManager().HasChunk(coord))
    {
      continue;
    }

    const int horizontal_distance =
        std::max(std::abs(coord.x - MeshFocusGroundChunk.x),
                 std::abs(coord.z - MeshFocusGroundChunk.z));
    if (horizontal_distance <= protected_radius)
    {
      continue;
    }

    if (!pipeline.HasGpuMesh(coord))
    {
      continue;
    }
    const GpuMeshSlot *slot = allocator.GetSlot(coord);
    if (!slot || slot->QuadCount == 0 || slot->ChunkCoord != coord)
    {
      continue;
    }

    // Never retire a chunk while work is actively reading or publishing this
    // mesh. Dormant Dirty/RAA/dependency/demand work is not a slot owner: it
    // remains queued and can rebuild the chunk if it returns to the draw ring.
    if (ActiveMeshSourceRevision.count(coord) > 0 || IsPendingGpuApply(coord) ||
        GpuExtractInFlight.count(coord) > 0 ||
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        HasPendingCaptureWork(coord))
    {
      continue;
    }

    const bool has_cpu_fallback = std::any_of(
        mesh.batches.begin(), mesh.batches.end(),
        [](const GreedyMeshBatch &batch)
        { return !batch.vertices.empty() && !batch.indices.empty(); });
    const int vertical_distance = std::abs(coord.y - MeshFocusGroundChunk.y);
    const bool is_better = best == GreedyCache.end() ||
                           (has_cpu_fallback && !best_has_cpu_fallback) ||
                           (has_cpu_fallback == best_has_cpu_fallback &&
                            (horizontal_distance > best_horizontal_distance ||
                             (horizontal_distance == best_horizontal_distance &&
                              vertical_distance > best_vertical_distance)));
    if (is_better)
    {
      best = it;
      best_has_cpu_fallback = has_cpu_fallback;
      best_horizontal_distance = horizontal_distance;
      best_vertical_distance = vertical_distance;
    }
  }

  if (best == GreedyCache.end())
  {
    if (MeshFocusFrameEpoch == 0 ||
        LastGpuSlotNoVictimFrameEpoch_ != MeshFocusFrameEpoch)
    {
      ++GpuSlotNoVictimCount_;
      LastGpuSlotNoVictimFrameEpoch_ = MeshFocusFrameEpoch;
    }
    return false;
  }

  const glm::ivec3 evicted_coord = best->first;
  pipeline.FreeChunk(evicted_coord);
  ClearStaleGpuResidentFlags(evicted_coord);

  // The mesh becomes a first-mesh hole only after it leaves the guarded draw
  // radius. The existing focus hole-fill path will rebuild it if the camera
  // later returns; no far-away Dirty work is injected into the live queue.
  ++GpuSlotEvictionCount_;
  ++MeshRevision;
  GreedyBatchesDirty = true;
  LastFlatCullInputKey = {};
  return true;
}

bool UChunkMeshCache::HasAnyValidatedDrawRefs() const
{
  for (const GreedyBatchRef &ref : GreedyOpaqueCutoutRefs)
  {
    const GreedyMeshBatch *batch = TryGetGreedyBatch(ref);
    if (batch && !batch->vertices.empty() && !batch->indices.empty())
    {
      return true;
    }
  }
  for (const GreedyBatchRef &ref : GreedyTransparentRefs)
  {
    const GreedyMeshBatch *batch = TryGetGreedyBatch(ref);
    if (batch && !batch->vertices.empty() && !batch->indices.empty())
    {
      return true;
    }
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  if (pipe)
  {
    for (const GpuPackedChunkRef &ref : GpuPackedOpaqueRefs)
    {
      if (pipe->HasGpuMesh(ref.chunkCoord))
      {
        return true;
      }
    }
    for (const GpuPackedChunkRef &ref : GpuPackedTransparentRefs)
    {
      if (pipe->HasGpuMesh(ref.chunkCoord))
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::HasDrawableGreedyMesh(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.GpuResident && it->second.GpuQuadCount > 0)
  {
    // Quads on GPU are a mesh even if compact cull hid the draw this frame.
    // Requiring live instance count made underfeet_has_mesh=0 / reason=7
    // after enter warmup uploaded geometry (manual 191142 blue screen).
    return true;
  }
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    if (!batch.vertices.empty() && !batch.indices.empty())
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HasPublishedSectionDraw(glm::ivec3 chunk_coord) const
{
  if (HasDrawableGreedyMesh(chunk_coord) || HasLiveGpuDraw(chunk_coord))
    return true;
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() && HasCrossInstances(it->second.crossCenters);
}

bool UChunkMeshCache::HasActiveBoundaryOverlay(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  return it->second.BoundaryOverlay.active;
}

bool UChunkMeshCache::HasActiveBoundaryOverlayFace(glm::ivec3 chunk_coord,
                                                   int face) const
{
  if (face < 0 || face > 5)
  {
    return false;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  const BoundaryOverlayState &ov = it->second.BoundaryOverlay;
  if (!ov.active)
  {
    return false;
  }
  return (ov.missingNeighborFaces & static_cast<uint8_t>(1u << face)) != 0;
}

bool UChunkMeshCache::HasMeshSatisfyingColumnReady(glm::ivec3 chunk_coord) const
{
  if (HasDrawableGreedyMesh(chunk_coord))
  {
    return true;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  // A zero-quad mesh has no prior image to retain while its inputs are being
  // replaced. Do not let an accepted empty result greenwash an outstanding
  // geometry repair; drawable meshes still follow the retain-old-image path
  // above.
  if (Dirty.Contains(chunk_coord) || HasInflightMeshBuild(chunk_coord) ||
      RemeshAfterApply.count(chunk_coord) > 0 ||
      IsPendingGpuApply(chunk_coord) || IsGpuExtractInFlight(chunk_coord))
  {
    return false;
  }
  // The queue flags above are executor-local. A repair can lose its Dirty
  // entry while the per-slice demand remains newer than the last published
  // image; in that case a zero-quad result is not proof that the current
  // geometry is intentionally occluded. Keep the slice unsatisfied so the
  // FirstMesh recovery path can reclaim that orphaned obligation. A drawable
  // prior image takes the retain-old-image path at the start of this method.
  // A retained face debt with every revision published is different: the
  // zero-quad publication IS the current truth (nothing to draw on this
  // side), and the debt parks until the peer loads — it must not pin the
  // slice as missing (PERF-0.30 trace witness: fully-solid interior slices,
  // des==published geom + coverage, face_debt_mask=1 against an unloaded
  // peer, census stuck at MissingMesh for the whole stop).
  if (const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(chunk_coord))
  {
    const bool geometry_unpublished =
        demand->desired_geom_rev > it->second.PublishRevs.geom_rev;
    const bool coverage_unpublished =
        demand->desired_coverage_gen > demand->published_coverage_gen;
    if (geometry_unpublished || coverage_unpublished ||
        demand->retained_awaiting_successor)
    {
      return false;
    }
  }
  const bool defer_active = ShouldDeferBakedMeshUntilLit(chunk_coord);
  const bool soft_held = SoftDeferHeld.count(chunk_coord) > 0;
  if (IsIntentionalOccludedEmptyReadyBridge(true, false, it->second.GpuResident,
                                      it->second.GpuQuadCount, soft_held,
                                      defer_active))
  {
    return true;
  }
  bool cpu_empty = true;
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    if (!batch.vertices.empty())
    {
      cpu_empty = false;
      break;
    }
  }
  return IsCpuPublishedOccludedEmptyReadyBridge(true, false, cpu_empty, soft_held,
                                          defer_active);
}

bool UChunkMeshCache::QueryGreedyGpuResident(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() && it->second.GpuResident;
}

int UChunkMeshCache::QueryGreedyGpuQuadCount(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() ? static_cast<int>(it->second.GpuQuadCount)
                                 : 0;
}

bool UChunkMeshCache::IsGpuExtractInFlight(glm::ivec3 chunk_coord) const
{
  return GpuExtractInFlight.count(chunk_coord) > 0;
}

bool UChunkMeshCache::IsPendingGpuApply(glm::ivec3 chunk_coord) const
{
  if (HasGpuDeliveryOwner() && !GpuDelivery_->applying &&
      GpuDelivery_->pending.coord == chunk_coord)
    return true;
  EnsurePendingGpuIndex();
  return PendingGpuIndex.find(chunk_coord) != PendingGpuIndex.end();
}

bool UChunkMeshCache::IsPendingGpuQueued(glm::ivec3 chunk_coord) const
{
  EnsurePendingGpuIndex();
  const auto it = PendingGpuIndex.find(chunk_coord);
  return it != PendingGpuIndex.end() &&
         it->second == PendingGpuApply::Phase::Queued;
}

bool UChunkMeshCache::IsPendingGpuKickedOrDispatched(
    glm::ivec3 chunk_coord) const
{
  if (GpuDelivery_ && GpuDelivery_->kick_handoff && GpuDelivery_->pending.coord == chunk_coord)
    return true;
  EnsurePendingGpuIndex();
  const auto it = PendingGpuIndex.find(chunk_coord);
  return it != PendingGpuIndex.end() &&
         (it->second == PendingGpuApply::Phase::Kicked ||
          it->second == PendingGpuApply::Phase::Dispatched);
}

void UChunkMeshCache::EnsurePendingGpuIndex() const
{
  if (PendingGpuIndexEpoch == PendingGpuMutationEpoch)
  {
    return;
  }
  PendingGpuIndex.clear();
  PendingGpuIndex.reserve(PendingGpuApplies.size());
  for (const PendingGpuApply &pending : PendingGpuApplies)
  {
    PendingGpuIndex[pending.coord] = pending.phase;
  }
  PendingGpuIndexEpoch = PendingGpuMutationEpoch;
}

bool UChunkMeshCache::PreferKickPendingGpuQueued(glm::ivec3 chunk_coord)
{
  // Closeout F: cancel-stale / reorder GPU apply only — not a remesh owner.
  // Era15 TD-051: also promote Kicked/Dispatched to front so Finish drains
  // nearest tops stall (API was Queued-only → PreferKick no-op under Kick).
  auto promote = [&](PendingGpuApply::Phase want) -> bool
  {
    for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();
         ++it)
    {
      if (it->coord != chunk_coord || it->phase != want)
      {
        continue;
      }
      if (it == PendingGpuApplies.begin())
      {
        return true;
      }
      // Reserve the front before moving the original. A refused deque block
      // or nested default allocation leaves the queued GPU ticket in place.
      const auto offset = it - PendingGpuApplies.begin();
      static_assert(std::is_nothrow_move_assignable_v<PendingGpuApply>);
      PendingGpuApplies.emplace_front();
      const auto old = PendingGpuApplies.begin() + offset + 1;
      PendingGpuApplies.front() = std::move(*old);
      PendingGpuApplies.erase(old);
      TouchPendingGpuIndex();
      return true;
    }
    return false;
  };
  if (promote(PendingGpuApply::Phase::Queued))
  {
    return true;
  }
  if (promote(PendingGpuApply::Phase::Kicked))
  {
    return true;
  }
  return promote(PendingGpuApply::Phase::Dispatched);
}

bool UChunkMeshCache::DropQueuedPendingGpuApply(glm::ivec3 chunk_coord)
{
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end(); ++it)
  {
    if (it->coord != chunk_coord)
    {
      continue;
    }
    if (it->phase != PendingGpuApply::Phase::Queued)
    {
      return false;
    }
    // Queued has no fence/staging yet — erase + clear Active so Immediate can
    // Capture a fresh revision without fighting Kick/Finish.
    ActiveMeshSourceRevision.erase(chunk_coord);
    GpuExtractInFlight.erase(chunk_coord);
    PendingGpuApplies.erase(it);
    TouchPendingGpuIndex();
    return true;
  }
  return false;
}

void UChunkMeshCache::NoteGeometryDirty(glm::ivec3 chunk_coord)
{
  GeometryDirtyChunks.insert(chunk_coord);
}

void UChunkMeshCache::LinkMeshPublicationNotice(MeshPublicationNotice &notice)
{
  notice.previous = LastMeshPublicationNotice_;
  notice.next = nullptr;
  if (LastMeshPublicationNotice_)
    LastMeshPublicationNotice_->next = &notice;
  else
    FirstMeshPublicationNotice_ = &notice;
  LastMeshPublicationNotice_ = &notice;
  ++MeshPublicationNoticeCount_;
}

void UChunkMeshCache::UnlinkMeshPublicationNotice(MeshPublicationNotice &notice)
{
  if (notice.previous)
    notice.previous->next = notice.next;
  else
    FirstMeshPublicationNotice_ = notice.next;
  if (notice.next)
    notice.next->previous = notice.previous;
  else
    LastMeshPublicationNotice_ = notice.previous;
  notice.previous = nullptr;
  notice.next = nullptr;
  --MeshPublicationNoticeCount_;
}

std::pair<UChunkMeshCache::GreedyCacheMap::iterator, bool>
UChunkMeshCache::TryEmplaceGreedyChunk(glm::ivec3 coord)
{
  auto admitted = GreedyCache.try_emplace(coord);
  if (admitted.second &&
      !ReconcileOrder.LinkAfterSuccessfulAdmission(GreedyCache, coord))
  {
    // A failed link owns no queue ticket; undo only this new placeholder.
    GreedyCache.erase(admitted.first);
    throw std::logic_error("Resident reconciliation admission link mismatch");
  }
  if (admitted.second)
  {
    ++GreedyCacheContentEpoch_;
  }
  return admitted;
}

void UChunkMeshCache::EraseGreedyChunk(glm::ivec3 coord)
{
  const auto mesh = GreedyCache.find(coord);
  if (mesh == GreedyCache.end())
    return;
  if (!ReconcileOrder.UnlinkBeforeErase(GreedyCache, coord))
    throw std::logic_error("Resident reconciliation retirement link mismatch");
  if (mesh->second.PendingNotice.stages)
    UnlinkMeshPublicationNotice(mesh->second.PendingNotice);
  GreedyCache.erase(mesh);
  ++GreedyCacheContentEpoch_;
}

uint64_t UChunkMeshCache::QueueMeshPublicationNotice(
    const UBlockWorld &world, glm::ivec3 coord, bool had_mesh, bool is_drawable,
    bool lit_drawable, bool lit_pending, MeshPublicationEffects effects)
{
  auto &mesh = GreedyCache.at(coord);
  auto &notice = mesh.PendingNotice;
  const auto epoch = CaptureStore.WorldEpoch();
  const auto capture_generation = CaptureStore.CapturePolicyGeneration();
  const auto incarnation = ChunkIncarnationAtBridge(world, coord);
  constexpr auto coverage = static_cast<uint8_t>(MeshNoticeStage::Coverage);
  const bool carry_coverage = is_drawable && (notice.stages & coverage) &&
      notice.world_epoch == epoch && notice.capture_generation == capture_generation &&
      notice.incarnation == incarnation && notice.publication + 1u == mesh.PublishCount;
  if (notice.stages)
    UnlinkMeshPublicationNotice(notice);
  notice.stages = 0;
  if (effects.path != MeshPublicationPath::KeepPacked)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::GeometryDirty);
  if (OnBoundaryOverlayPublished)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::Boundary);
  if (OnFirstDrawableCoverage &&
      (carry_coverage || ShouldNotifyFirstDrawableCoverage(had_mesh, is_drawable)))
    notice.stages |= coverage;
  if (OnLitDrawableCommitted && lit_drawable)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::LitDrawable);
  if (OnLitPendingNeeded && lit_pending)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::LitPending);
  if (notice.stages || RemeshAfterApply.count(coord) || effects.refresh_after_stale)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::Repair);
  if (!notice.stages)
    return 0;
  notice.coord = coord;
  notice.publication = mesh.PublishCount;
  notice.world_epoch = epoch;
  notice.capture_generation = capture_generation;
  notice.incarnation = incarnation;
  notice.sequence = ++NextMeshPublicationNotice_;
  notice.effects = effects;
  // The resident mesh owns the list node. Publication and retry need no
  // additional allocation, and a refusal cannot consume a completed peer.
  LinkMeshPublicationNotice(notice);
  return notice.sequence;
}

void UChunkMeshCache::FinishMeshPublicationRepair(glm::ivec3 coord,
                                                   MeshPublicationEffects effects)
{
  if (RemeshAfterApply.count(coord))
  {
    const bool gpu_pending = IsPendingGpuApply(coord);
    // A newer CPU result already owns the next completion. Its publication
    // will consume modifications that arrived while it was being built.
    if (gpu_pending || !ActiveMeshSourceRevision.count(coord))
    {
      const bool needs_first_mesh = !HasDrawableGreedyMesh(coord);
      const bool packed = effects.path == MeshPublicationPath::Packed;
      const bool fully_dark_drawable =
          !needs_first_mesh && ChunkHasFullyDarkFace(coord) &&
          (!packed || !ChunkHasLitDrawableFace(coord));
      const bool enter_gate =
          EnterGateBlocksRaaMarkDirtyBridge(EnterLitQuiesce, EnterGpuQuiesceDrain);
      if (gpu_pending)
      {
        if (effects.path != MeshPublicationPath::KeepPacked || effects.prefer_kept_packed)
          PreferKickPendingGpuQueued(coord);
      }
      else if (ShouldMarkDirtyAfterRemeshAfterApplyCommitBridge(
                   Dirty.Contains(coord), false, enter_gate, needs_first_mesh, fully_dark_drawable) &&
               (!packed || !ShouldSkipSecondaryFullyDarkDirty(fully_dark_drawable)))
      {
        try
        {
          if (needs_first_mesh || (!packed && fully_dark_drawable))
            MarkDirtyPriority(coord);
          else
            MarkDirty(coord);
        }
        catch (const std::bad_alloc &)
        {
          // If the queue owns the repair already, a failed revision or
          // diagnostic update must still force a fresh capture.
          if (Dirty.Contains(coord))
            CaptureStore.Invalidate(coord);
          throw;
        }
        ++RaaCommitMarkDirtyN;
      }
      RemeshAfterApply.erase(coord);
    }
  }
  if (effects.refresh_after_stale && HasDrawableGreedyMesh(coord) && !Dirty.Contains(coord))
  {
    Dirty.MarkDirty(coord);
    ++MeshApplyStaleAcceptedRefreshCount;
  }
}

void UChunkMeshCache::DispatchMeshPublicationNotice(
    const UBlockWorld &world, glm::ivec3 coord, uint64_t sequence,
    MeshNoticeStage stage)
{
  if (!sequence || DispatchingMeshPublicationNotice_)
    return;
  // A synchronous Apply still owns its result until it returns. Completion
  // observers must see the retired delivery, or they reject the current draw
  // as in-flight and consume their only completion event. The installed mesh
  // retains the notice, including refusal/retry state, across that boundary.
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    return;
  auto mesh = GreedyCache.find(coord);
  if (mesh == GreedyCache.end())
    return;
  auto &notice = mesh->second.PendingNotice;
  if (!notice.stages || notice.sequence != sequence)
    return;
  if (notice.publication != mesh->second.PublishCount ||
      notice.world_epoch != CaptureStore.WorldEpoch() ||
      notice.capture_generation != CaptureStore.CapturePolicyGeneration() ||
      notice.incarnation != ChunkIncarnationAtBridge(world, coord))
  {
    UnlinkMeshPublicationNotice(notice);
    notice.stages = 0;
    return;
  }
  const auto bit = static_cast<uint8_t>(stage);
  if ((notice.stages & bit) == 0 || (notice.stages & (bit - 1)) != 0)
    return;

  DispatchingMeshPublicationNotice_ = true;
  struct FinishDispatch
  {
    bool &dispatching;
    ~FinishDispatch() { dispatching = false; }
  } finish{DispatchingMeshPublicationNotice_};
  try
  {
    switch (stage)
    {
    case MeshNoticeStage::GeometryDirty:
      NoteGeometryDirty(coord);
      break;
    case MeshNoticeStage::Boundary:
      NoteBoundaryOverlayPublished(coord, notice.effects.missing_faces);
      break;
    case MeshNoticeStage::Coverage:
      if (OnFirstDrawableCoverage)
        OnFirstDrawableCoverage(coord);
      break;
    case MeshNoticeStage::LitDrawable:
      if (OnLitDrawableCommitted)
        OnLitDrawableCommitted(coord);
      break;
    case MeshNoticeStage::LitPending:
      if (OnLitPendingNeeded)
        OnLitPendingNeeded(coord);
      break;
    case MeshNoticeStage::Repair:
      FinishMeshPublicationRepair(coord, notice.effects);
      break;
    }
  }
  catch (const std::bad_alloc &)
  {
    return;
  }
  // A callback can evict the mesh or enqueue a newer publication in its place.
  mesh = GreedyCache.find(coord);
  if (mesh != GreedyCache.end())
  {
    auto &current = mesh->second.PendingNotice;
    if (current.stages && current.sequence == sequence)
    {
      current.stages &= static_cast<uint8_t>(~bit);
      if (!current.stages)
        UnlinkMeshPublicationNotice(current);
    }
  }
}

void UChunkMeshCache::DrainMeshPublicationNotices(const UBlockWorld &world,
                                                  int max_count)
{
  if (DispatchingMeshPublicationNotice_)
    return;
  const auto available = std::min(MeshPublicationNoticeCount_,
                                  MeshDeliveryBudgetLimitedBridge(max_count));
  for (size_t i = 0; i < available && FirstMeshPublicationNotice_; ++i)
  {
    auto &notice = *FirstMeshPublicationNotice_;
    const auto coord = notice.coord;
    const auto sequence = notice.sequence;
    UnlinkMeshPublicationNotice(notice);
    LinkMeshPublicationNotice(notice);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::GeometryDirty);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Boundary);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Coverage);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::LitDrawable);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::LitPending);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Repair);
  }
}

void UChunkMeshCache::AppendGreedyPassBatchRefs(
    glm::ivec3 coord, bool transparent_pass,
    std::vector<GreedyBatchRef> &out) const
{
  const auto it = GreedyCache.find(coord);
  if (it == GreedyCache.end())
    return;
  AppendGreedyPassBatchRefsFromBatches(coord, transparent_pass,
                                       it->second.batches, out);
}

void UChunkMeshCache::BeginGpuPassDirtyFrame() const
{
  GpuPassDirtyFrame = GeometryDirtyChunks;
}

bool UChunkMeshCache::GpuPassDirtyHitsChunk(glm::ivec3 chunk_coord) const
{
  return GpuPassDirtyFrame.count(chunk_coord) > 0;
}

void UChunkMeshCache::ConsumeGeometryDirtyChunks(
    std::unordered_set<glm::ivec3, IVec3Hash> &out) const
{
  out.swap(GeometryDirtyChunks);
  GeometryDirtyChunks.clear();
}

bool UChunkMeshCache::BatchesHaveFullyDarkFace(
    const std::vector<GreedyMeshBatch> &batches)
{
  // A21 P4: observational dark-face census only. Do NOT use as sole remesh
  // / LightValidity trigger — zero sky+block is legal in caves. Remesh demand
  // comes from light revision mismatch or explicit invalid
  // (MeshLightStalePolicy). Bottom faces (−Y, faceIndex 5) are normally light=0
  // (air/solid below has no skylight). Counting them made
  // SoftDefer/reject/sticky treat every outdoor mesh as "dark" and drowned
  // sticky side/top bake in diagnostics.
  for (const GreedyMeshBatch &batch : batches)
  {
    for (const GreedyMeshVertex &v : batch.vertices)
    {
      if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
      {
        continue;
      }
      if (v.skyLight <= 0.0f && v.blockLight <= 0.0f)
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::BatchesHaveLitDrawableFace(
    const std::vector<GreedyMeshBatch> &batches)
{
  for (const GreedyMeshBatch &batch : batches)
  {
    for (const GreedyMeshVertex &v : batch.vertices)
    {
      if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
      {
        continue;
      }
      if (v.skyLight > 0.0f || v.blockLight > 0.0f)
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::ChunkHasFullyDarkFace(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.GpuResident)
  {
    return it->second.GpuHasDarkFace;
  }
  return it->second.CpuHasDarkFace;
}

bool UChunkMeshCache::ChunkHasLitDrawableFace(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  // Keep-until-replace: classify the live GPU image independently from any
  // CPU staging batches that may be waiting to replace it.
  if (ChunkHasLiveGpuDraw(chunk_coord))
  {
    return it->second.GpuHasLitDrawableFace;
  }
  return it->second.CpuHasLitDrawableFace;
}

void UChunkMeshCache::FillLitApplyMeshProbe(glm::ivec3 chunk_coord,
                                            LitApplyMeshProbe &out) const
{
  out = LitApplyMeshProbe{};
  const auto it = GreedyCache.find(chunk_coord);
  if (it != GreedyCache.end())
  {
    out.has_greedy = true;
    const ChunkGreedyMesh &mesh = it->second;
    out.meshed_light_rev = mesh.MeshedLightRevision;
    out.gpu_resident = mesh.GpuResident;
    out.gpu_has_dark_face = mesh.GpuHasDarkFace;
    if (mesh.GpuResident && mesh.GpuQuadCount > 0)
    {
      out.has_drawable = true;
    }
    else
    {
      for (const GreedyMeshBatch &batch : mesh.batches)
      {
        if (!batch.vertices.empty() && !batch.indices.empty())
        {
          out.has_drawable = true;
          break;
        }
      }
    }
    if (out.has_drawable)
    {
      const bool has_dark_surface =
          mesh.GpuResident ? mesh.GpuHasDarkFace : mesh.CpuHasDarkFace;
      const bool has_lit_surface = ChunkHasLitDrawableFace(chunk_coord);
      // A dark vertex is common on shaded/cave faces. Only a drawable with no
      // lit side/top surface is a fully-dark mesh candidate for repair policy.
      out.fully_dark = has_dark_surface && !has_lit_surface;
    }
  }
  out.is_dirty = Dirty.Contains(chunk_coord);
  out.raa_pending = RemeshAfterApply.count(chunk_coord) > 0;
  out.inflight = ActiveMeshSourceRevision.find(chunk_coord) !=
                 ActiveMeshSourceRevision.end();
  out.soft_defer = SoftDeferHeld.count(chunk_coord) > 0;
  out.gpu_pending = IsPendingGpuApply(chunk_coord);
}

bool UChunkMeshCache::ChunkHasStaleDarkFaces(glm::ivec3 chunk_coord,
                                             const UBlockWorld &world,
                                             StaleDarkWitness *witness) const
{
  // The scan below samples light of the chunk itself and of its six face
  // neighbors and reads the published vertices; the answer can only change
  // when one of those inputs changes. Profiling (sample_profile) showed this
  // function at ~17% of the main thread, called many times per frame per
  // chunk, so memoize on the exact inputs. Witness callers want the sampled
  // cell, so they take the uncached path.
  if (witness)
  {
    return ChunkHasStaleDarkFacesUncached(chunk_coord, world, witness);
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  uint64_t key = 1469598103934665603ull;
  auto mix = [&key](uint64_t value)
  { key ^= value + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2); };
  const ChunkGreedyMesh &mesh = it->second;
  // Full physical draws use their private field. Baked zero vertices carry
  // no illumination evidence; resource liveness/refresh has separate owners.
  if (mesh.RenderLightBinding && mesh.RenderLight &&
      mesh.RenderGeometryInputs.valid &&
      mesh.RenderLight->MatchesGeometry(mesh.RenderGeometryInputs))
    return false;
  // A mesh baked from exactly the light that is current now (same light
  // revision, same neighbor halo signatures) is a deterministic function of
  // that input: rebuilding it would reproduce the same vertices. Its dark
  // faces are real (caves, undersides), so it cannot be "stale dark". Without
  // this the heuristic scan below kept flagging such chunks and the remesh
  // loop republished identical meshes (traced: same chunk, same light/content
  // revisions, dozens of consecutive commits) which also flipped the
  // provisional-light preview flag and made light levels blink while moving.
  if (mesh.MeshedLightHaloSignaturesValid && !mesh.ProvisionalLightPreview)
  {
    const UChunk *center = world.GetChunkManager().GetChunk(chunk_coord);
    if (center && center->GetLightFieldRevision() == mesh.MeshedLightRevision &&
        GetPublishedLightHaloState(chunk_coord, world, nullptr, nullptr) ==
            PublishedLightHaloState::MatchesCurrent)
    {
      return false;
    }
  }
  mix(mesh.PublishRevs.geom_rev);
  mix(mesh.MeshedLightRevision);
  mix(mesh.GpuResident ? (1ull + mesh.GpuQuadCount) : 0ull);
  mix(mesh.GpuHasDarkFace ? 1ull : 0ull);
  mix(static_cast<uint64_t>(mesh.batches.size()));
  static constexpr glm::ivec3 kOffsets[7] = {{0, 0, 0}, {1, 0, 0},  {-1, 0, 0},
                                             {0, 1, 0}, {0, -1, 0}, {0, 0, 1},
                                             {0, 0, -1}};
  for (const glm::ivec3 &offset : kOffsets)
  {
    const UChunk *chunk =
        world.GetChunkManager().GetChunk(chunk_coord + offset);
    mix(chunk ? chunk->GetIncarnation() : 0ull);
    mix(chunk ? chunk->GetLightFieldRevision() : 0ull);
    mix(chunk ? chunk->GetContentRevision() : 0ull);
  }
  const auto memo = StaleDarkMemo_.find(chunk_coord);
  if (memo != StaleDarkMemo_.end() && memo->second.first == key)
  {
    return memo->second.second;
  }
  const bool result =
      ChunkHasStaleDarkFacesUncached(chunk_coord, world, nullptr);
  if (StaleDarkMemo_.size() > 16384)
  {
    StaleDarkMemo_.clear();
  }
  StaleDarkMemo_[chunk_coord] = {key, result};
  return result;
}

bool UChunkMeshCache::ChunkHasStaleDarkFacesUncached(
    glm::ivec3 chunk_coord, const UBlockWorld &world,
    StaleDarkWitness *witness) const
{
  if (witness)
  {
    *witness = {};
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.RenderLightBinding && it->second.RenderLight &&
      it->second.RenderGeometryInputs.valid &&
      it->second.RenderLight->MatchesGeometry(it->second.RenderGeometryInputs))
    return false;
  auto face_air_offset = [](int fi) -> glm::ivec3
  {
    switch (fi)
    {
    case 0:
      return {0, 0, 1};
    case 1:
      return {1, 0, 0};
    case 2:
      return {0, 0, -1};
    case 3:
      return {-1, 0, 0};
    case 4:
      return {0, 1, 0};
    default:
      return {0, -1, 0};
    }
  };
  auto note_witness = [&](glm::ivec3 sampled_block, uint8_t packed_light,
                          uint8_t face_index, bool gpu_probe)
  {
    if (!witness)
    {
      return;
    }
    witness->sampled_block = sampled_block;
    witness->source_chunk = UChunkManager::WorldToChunk(sampled_block);
    witness->packed_light = packed_light;
    witness->face_index = face_index;
    witness->gpu_probe = gpu_probe;
    if (const UChunk *source =
            world.GetChunkManager().GetChunk(witness->source_chunk))
    {
      witness->source_incarnation = source->GetIncarnation();
      witness->source_light_revision = source->GetLightFieldRevision();
    }
  };
  // GPU-resident meshes clear CPU batches — probe sky light on solids / +Y air.
  // Any-light was too aggressive (caves + surface mixed → remesh forever).
  if (it->second.batches.empty())
  {
    if (!(it->second.GpuResident && it->second.GpuHasDarkFace))
    {
      return false;
    }
    const UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    if (!chunk)
    {
      return false;
    }
    const glm::ivec3 base = chunk_coord * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; z += 2)
    {
      for (int y = 0; y < CHUNK_SIZE; y += 2)
      {
        for (int x = 0; x < CHUNK_SIZE; x += 2)
        {
          const glm::ivec3 local(x, y, z);
          if (chunk->GetBlockLocal(local) == BLOCK_AIR)
          {
            continue;
          }
          const glm::ivec3 solid = base + local;
          const uint8_t solid_light = SampleLightPacked(world, solid);
          if (UnpackSky(solid_light) > 0)
          {
            note_witness(solid, solid_light, 255, true);
            return true;
          }
          const glm::ivec3 above = solid + glm::ivec3(0, 1, 0);
          const uint8_t above_light = SampleLightPacked(world, above);
          if (UnpackSky(above_light) > 0)
          {
            note_witness(above, above_light, 4, true);
            return true;
          }
        }
      }
    }
    return false;
  }
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    // AppendGreedyQuad writes exactly four vertices per rectangle and assigns
    // the same packed light sample to all four. Probe the rectangle center,
    // not each corner: a corner lies on the boundary between voxel cells, and
    // mapping that point independently can inspect a lit neighbor outside the
    // quad. That made valid dark faces look stale and repeatedly schedule the
    // same no-op remesh.
    for (size_t vertex = 0; vertex + 3 < batch.vertices.size(); vertex += 4)
    {
      const GreedyMeshVertex &v0 = batch.vertices[vertex];
      const GreedyMeshVertex &v1 = batch.vertices[vertex + 1];
      const GreedyMeshVertex &v2 = batch.vertices[vertex + 2];
      const GreedyMeshVertex &v3 = batch.vertices[vertex + 3];
      const GreedyMeshVertex &v = v0;
      if (v.skyLight > 0.0f || v.blockLight > 0.0f)
      {
        continue;
      }
      const int fi = static_cast<int>(v.faceIndex + 0.5f);
      if (fi == 5)
      {
        continue; // −Y bottoms often legitimately unlit
      }
      const glm::ivec3 off = face_air_offset(fi);
      const glm::vec3 face_center =
          (glm::vec3(v0.px, v0.py, v0.pz) + glm::vec3(v1.px, v1.py, v1.pz) +
           glm::vec3(v2.px, v2.py, v2.pz) + glm::vec3(v3.px, v3.py, v3.pz)) *
          0.25f;
      const glm::ivec3 solid(
          WorldCoordToBlockIndex(face_center.x -
                                 0.5f * static_cast<float>(off.x)),
          WorldCoordToBlockIndex(face_center.y -
                                 0.5f * static_cast<float>(off.y)),
          WorldCoordToBlockIndex(face_center.z -
                                 0.5f * static_cast<float>(off.z)));
      const glm::ivec3 air = solid + off;
      const uint8_t air_light = SampleLightPacked(world, air);
      if (air_light != 0)
      {
        note_witness(air, air_light, static_cast<uint8_t>(fi), false);
        return true;
      }
      const uint8_t solid_light = SampleLightPacked(world, solid);
      if (solid_light != 0)
      {
        note_witness(solid, solid_light, static_cast<uint8_t>(fi), false);
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::FindNearestDarkFaceNear(
    const glm::vec3 &camera_pos, float max_dist, int chunk_radius,
    DarkFaceHit &out, int *out_count_near, const UBlockWorld *world,
    int *out_stale_dark, int *out_void_edge) const
{
  if (out_count_near)
  {
    *out_count_near = 0;
  }
  if (out_stale_dark)
  {
    *out_stale_dark = 0;
  }
  if (out_void_edge)
  {
    *out_void_edge = 0;
  }
  if (max_dist <= 0.0f || chunk_radius < 0 || GreedyCache.empty())
  {
    return false;
  }
  const float max_dist2 = max_dist * max_dist;
  const glm::ivec3 cam_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(WorldCoordToBlockIndex(camera_pos.x),
                 WorldCoordToBlockIndex(camera_pos.y),
                 WorldCoordToBlockIndex(camera_pos.z)));
  bool found = false;
  float best_d2 = max_dist2;
  DarkFaceHit best{};
  int count = 0;
  int stale_n = 0;
  int void_n = 0;
  auto face_air_offset = [](int fi) -> glm::ivec3
  {
    switch (fi)
    {
    case 0:
      return {0, 0, 1};
    case 1:
      return {1, 0, 0};
    case 2:
      return {0, 0, -1};
    case 3:
      return {-1, 0, 0};
    case 4:
      return {0, 1, 0};
    default:
      return {0, -1, 0};
    }
  };
  for (const auto &entry : GreedyCache)
  {
    const glm::ivec3 &cc = entry.first;
    const glm::ivec2 col_xz(cc.x, cc.z);
    const bool chunk_terminal =
        SoftDeferHeld.count(cc) > 0 || EnterTerminalHeld.count(cc) > 0;
    const bool col_done = EnterGateDoneColumns.count(col_xz) > 0;
    const int dx = std::abs(cc.x - cam_chunk.x);
    const int dy = std::abs(cc.y - cam_chunk.y);
    const int dz = std::abs(cc.z - cam_chunk.z);
    if ((std::max)(dx, (std::max)(dy, dz)) > chunk_radius)
    {
      continue;
    }
    // PhysicalField CPU meshes (including RebuildChunkImmediate) intentionally
    // write zero baked vertex light because the fragment shader samples the 3D
    // SectionLightAtlas. Never classify baked-zero CPU vertices as dark faces.
    if (CaptureStore.LightInputsPolicy() != MeshLightInputs::PhysicalField)
    {
      for (const GreedyMeshBatch &batch : entry.second.batches)
      {
        for (const GreedyMeshVertex &v : batch.vertices)
        {
          // Skip −Y bottoms — same as BatchesHaveFullyDarkFace.
          if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
          {
            continue;
          }
          if (v.skyLight > 0.0f || v.blockLight > 0.0f)
          {
            continue;
          }
          const float ddx = v.px - camera_pos.x;
          const float ddy = v.py - camera_pos.y;
          const float ddz = v.pz - camera_pos.z;
          const float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
          if (d2 > max_dist2)
          {
            continue;
          }
          bool is_void_edge = false;
          bool is_stale = false;
          if (world)
          {
            const int fi = static_cast<int>(v.faceIndex + 0.5f);
            const glm::ivec3 off = face_air_offset(fi);
            const glm::ivec3 solid(
                WorldCoordToBlockIndex(v.px - 0.5f * static_cast<float>(off.x)),
                WorldCoordToBlockIndex(v.py - 0.5f * static_cast<float>(off.y)),
                WorldCoordToBlockIndex(v.pz - 0.5f * static_cast<float>(off.z)));
            const glm::ivec3 air = solid + off;
            if (SampleLightPacked(*world, air) != 0 ||
                SampleLightPacked(*world, solid) != 0)
            {
              is_stale = true;
            }
            else
            {
              is_void_edge = true;
            }
          }
          // Era52: terminal / gate-Done / LitReady void-edge — not unfinished
          // void.
          if (EnterVoidTelemFaceExcludedBridge(
                  chunk_terminal, col_done, is_void_edge, EnterGpuQuiesceDrain,
                  EnterVoidTelemLitReadyFn && EnterVoidTelemLitReadyFn(col_xz)))
          {
            continue;
          }
          ++count;
          if (is_stale)
          {
            ++stale_n;
          }
          else if (is_void_edge)
          {
            ++void_n;
          }
          if (d2 < best_d2)
          {
            best_d2 = d2;
            best.block = glm::ivec3(WorldCoordToBlockIndex(v.px),
                                    WorldCoordToBlockIndex(v.py),
                                    WorldCoordToBlockIndex(v.pz));
            best.chunk = cc;
            best.blockId = batch.blockId;
            best.faceIndex = static_cast<int>(v.faceIndex);
            best.dist = std::sqrt(d2);
            found = true;
          }
        }
      }
    }
    // GPU-resident FullyDark (no CPU batches): count near dark chunks.
    if (entry.second.batches.empty() && entry.second.GpuResident &&
        entry.second.GpuHasDarkFace && entry.second.GpuQuadCount > 0)
    {
      const glm::vec3 center(
          static_cast<float>(cc.x * CHUNK_SIZE + CHUNK_SIZE / 2),
          static_cast<float>(cc.y * CHUNK_SIZE + CHUNK_SIZE / 2),
          static_cast<float>(cc.z * CHUNK_SIZE + CHUNK_SIZE / 2));
      const float ddx = center.x - camera_pos.x;
      const float ddy = center.y - camera_pos.y;
      const float ddz = center.z - camera_pos.z;
      const float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
      if (d2 <= max_dist2)
      {
        const bool is_stale = world && ChunkHasStaleDarkFaces(cc, *world);
        const bool is_void_edge = !is_stale;
        if (!EnterVoidTelemFaceExcludedBridge(
                chunk_terminal, col_done, is_void_edge, EnterGpuQuiesceDrain,
                EnterVoidTelemLitReadyFn && EnterVoidTelemLitReadyFn(col_xz)))
        {
          ++count;
          if (is_stale)
          {
            ++stale_n;
          }
          else
          {
            ++void_n;
          }
          if (d2 < best_d2)
          {
            best_d2 = d2;
            best.chunk = cc;
            best.block = glm::ivec3(cc.x * CHUNK_SIZE, cc.y * CHUNK_SIZE,
                                    cc.z * CHUNK_SIZE);
            best.dist = std::sqrt(d2);
            found = true;
          }
        }
      }
    }
  }
  if (out_count_near)
  {
    *out_count_near = count;
  }
  if (out_stale_dark)
  {
    *out_stale_dark = stale_n;
  }
  if (out_void_edge)
  {
    *out_void_edge = void_n;
  }
  if (found)
  {
    out = best;
  }
  return found;
}

bool UChunkMeshCache::IsChunkMeshDirty(glm::ivec3 chunk_coord) const
{
  if (Dirty.Contains(chunk_coord))
    return true;
  const auto &root = DeferredSynchronousMeshes;
  for (auto *link = root.next; link != &root; link = link->next)
    if (link->chunk->GetCoord() == chunk_coord)
      return true;
  return false;
}

uint8_t UChunkMeshCache::GetDirtyQueueTrace(glm::ivec3 chunk_coord,
                                            int32_t &index, int32_t &size) const
{
  index = -1;
  size = 0;
  if (!Dirty.Contains(chunk_coord))
    return 0;
  const bool first = Dirty.IsFirstMesh(chunk_coord);
  const auto lane = Dirty.PendingLane(first);
  size = static_cast<int32_t>(lane.size());
  int32_t position = 0;
  for (const auto key : lane)
  {
    if (key == chunk_coord)
    {
      index = position;
      break;
    }
    ++position;
  }
  return first ? 1 : (Dirty.IsPriorityRemesh(chunk_coord) ? 2 : 3);
}

int UChunkMeshCache::MaybeDropFarthestDirty(glm::ivec3 focus_ground_chunk,
                                            size_t soft_cap, int min_keep_horiz)
{
  return Dirty.MaybeDropFarthest(focus_ground_chunk, soft_cap, min_keep_horiz,
                                 [this](glm::ivec3 c)
                                 { return !HasGreedyMesh(c); });
}

bool UChunkMeshCache::HasCpuMeshBuildInFlight(glm::ivec3 chunk_coord) const
{
  return AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord);
}

UChunkMeshCache::SectionWorkObservation
UChunkMeshCache::ObserveSectionWork(glm::ivec3 coord) const
{
  if (GeometryAwaitingLight_.count(coord))
    return {"geometry_awaiting_light", "consume_retained_geometry"};
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    return {"synchronous_mesh_delivery", "consume_retained_geometry"};
  if (std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                  [coord](const auto &result) { return result.coord == coord; }))
    return {"returned_cpu_mesh_result", "retry_result_delivery"};
  if (HasGpuDeliveryOwner() && GpuDelivery_->pending.coord == coord)
    return {"packed_mesh_delivery", "retry_result_delivery"};
  if (IsPendingGpuQueued(coord))
    return {"gpu_mesh_queue", "dispatch_gpu_geometry"};
  if (IsPendingGpuApply(coord) || IsGpuExtractInFlight(coord))
    return {"gpu_mesh_pipeline", "consume_gpu_result"};
  if (HasCpuMeshBuildInFlight(coord))
    return {"async_mesh_builder", "complete_or_drain_cpu_result"};
  if (AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(coord))
    return {"async_mesh_builder_retry", "admit_geometry_retry"};
  if (HasPendingCaptureWork(coord))
    return {"mesh_capture", "consume_geometry_capture"};
  if (PublishedLightRefreshPending_.count(coord))
    return {"published_light_refresh", "refresh_published_light"};
  if (Dirty.Contains(coord))
    return {"dirty_mesh_queue", "admit_geometry"};
  return {"none", "recover_publication_demand"};
}

bool UChunkMeshCache::HasInflightMeshBuild(glm::ivec3 chunk_coord) const
{
  return PublishedLightRefreshPending_.count(chunk_coord) ||
         HasInflightGeometryBuild(chunk_coord);
}

bool UChunkMeshCache::HasInflightGeometryBuild(glm::ivec3 coord) const
{
  return (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord) ||
         ActiveMeshSourceRevision.count(coord);
}

uint64_t
UChunkMeshCache::GetInflightSourceRevision(glm::ivec3 chunk_coord) const
{
  const auto it = ActiveMeshSourceRevision.find(chunk_coord);
  if (it == ActiveMeshSourceRevision.end())
  {
    return 0;
  }
  return it->second;
}

bool UChunkMeshCache::HasMissingGreedyMeshInHorizontalRadius(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 *missing_coord_out, bool *memo_hit_out) const
{
  if (missing_coord_out)
  {
    *missing_coord_out = glm::ivec3(0);
  }
  if (memo_hit_out)
  {
    *memo_hit_out = false;
  }
  if (radius_chunks < 0)
  {
    return false;
  }
  if (MissingMemo.epoch == HoleQueryEpoch &&
      MissingMemo.center == center_ground_chunk &&
      MissingMemo.radius == radius_chunks)
  {
    if (memo_hit_out)
    {
      *memo_hit_out = true;
    }
    if (missing_coord_out && MissingMemo.result)
    {
      *missing_coord_out = MissingMemo.missing_coord;
    }
    return MissingMemo.result;
  }
  // Ground-focus queries inspect the configured vertical world range. A
  // concrete vertical focus narrows the scan to its presentable slice band.
  int cy_scan_lo = world.GetVerticalProfile().MinChunkY(CHUNK_SIZE);
  int cy_scan_hi = world.GetVerticalProfile().MaxChunkY(CHUNK_SIZE);
  if (center_ground_chunk.y != 0)
  {
    cy_scan_lo = RepairBlockBandLower(center_ground_chunk.y, 1, cy_scan_lo);
    cy_scan_hi = RepairBlockBandUpper(center_ground_chunk.y, 1, cy_scan_hi);
  }
  bool missing = false;
  glm::ivec3 missing_coord{0};
  world.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        if (missing)
        {
          return;
        }
        const glm::ivec3 coord = chunk.GetCoord();
        if (coord.y < cy_scan_lo || coord.y > cy_scan_hi)
        {
          return;
        }
        const auto dx = ChunkRepairAxisDistance(coord.x, center_ground_chunk.x);
        const auto dz = ChunkRepairAxisDistance(coord.z, center_ground_chunk.z);
        if (std::max(dx, dz) > radius_chunks)
        {
          return;
        }
        if (HasMeshSatisfyingColumnReady(coord))
        {
          return;
        }
        // Empty SoftDefer / undrawn placeholder (!ready, often !GpuResident) is
        // still a hole for solid chunks (manual 101824). Intentional 0-quad
        // GPU commits are ready via HasMeshSatisfyingColumnReady.
        if (IsPendingGpuApply(coord))
        {
          return;
        }
        if (AsyncBuilder && AsyncBuilder->IsInFlight(coord))
        {
          return; // pipeline already building — not a stuck hole
        }
        // Ignore empty air slices — they never get a mesh and must not keep
        // underfeet_need / near_focus_holes stuck true forever.
        if (!chunk.IsAirOnly())
        {
          missing = true;
          missing_coord = coord;
        }
      });
  MissingMemo.epoch = HoleQueryEpoch;
  MissingMemo.center = center_ground_chunk;
  MissingMemo.radius = radius_chunks;
  MissingMemo.result = missing;
  MissingMemo.missing_coord = missing_coord;
  if (missing_coord_out && missing)
  {
    *missing_coord_out = missing_coord;
  }
  return missing;
}

void UChunkMeshCache::BeginHoleQueryFrame(glm::ivec3 focus_ground_chunk)
{
  if (focus_ground_chunk != LastHoleQueryFocus_)
  {
    LastHoleQueryFocus_ = focus_ground_chunk;
    RequeueDeferredRemesh(static_cast<int>(RemeshDeferredRing_.size()));
  }
  // Share expensive missing/nearest queries within one streaming update, but
  // refresh their memo at the next frame. Mesh state can change asynchronously
  // while the focus remains in the same chunk; focus-only invalidation could
  // otherwise preserve a stale hole result until the player crossed a border.
  ++HoleQueryEpoch;
}

bool UChunkMeshCache::DeferRemeshCoord(const glm::ivec3 &coord)
{
  if (RemeshDeferredSet_.count(coord) > 0)
    return true;
  // The bounded execution index cannot silently retire another live request.
  // A refused transfer stays in Dirty, owned by the caller until space returns.
  if (static_cast<int>(RemeshDeferredRing_.size()) >= kRemeshDeferredRingMax)
    return false;
  // Only release the caller's Dirty ticket after both indexes own it.
  try
  {
    const auto entry = RemeshDeferredSet_.insert(coord);
    try
    {
      if (!RemeshDeferredRing_.Push(coord))
      {
        RemeshDeferredSet_.erase(entry.first);
        return false;
      }
    }
    catch (...)
    {
      RemeshDeferredSet_.erase(entry.first);
      throw;
    }
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::RequeueDeferredRemesh(int max_n)
{
  if (max_n <= 0 || RemeshDeferredRing_.empty())
  {
    return;
  }
  const auto capped = DirtyDeferredDomain::Budget(RemeshDeferredRing_.size(), max_n);
  for (size_t i = 0; i < capped; ++i)
  {
    const glm::ivec3 c = RemeshDeferredRing_.front();
    try
    {
      if (!Dirty.Contains(c))
        Dirty.MarkDirty(c);
    }
    catch (const std::bad_alloc &)
    {
      // Retry this same head on the next drain, retaining both indexes.
      break;
    }
    RemeshDeferredRing_.pop_front();
    RemeshDeferredSet_.erase(c);
  }
}

bool UChunkMeshCache::FindNearestMissingGreedyMesh(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 &out_coord) const
{
  if (radius_chunks < 0)
  {
    return false;
  }
  if (NearestMemo.epoch == HoleQueryEpoch &&
      NearestMemo.center == center_ground_chunk &&
      NearestMemo.radius == radius_chunks)
  {
    if (NearestMemo.found)
    {
      out_coord = NearestMemo.coord;
    }
    return NearestMemo.found;
  }
  // Ring-order + early exit. ForEachChunk over the whole resident set used to
  // cost 70–120ms mesh_emerge_prep on hole frames (CB spike_holes) while
  // searching for a nearest xz that is usually underfeet (r≤1).
  // Ground-focus queries inspect the configured vertical world range. A
  // concrete vertical focus narrows the scan to its presentable slice band.
  const UChunkManager &chunks = world.GetChunkManager();
  int cy_scan_lo = world.GetVerticalProfile().MinChunkY(CHUNK_SIZE);
  int cy_scan_hi = world.GetVerticalProfile().MaxChunkY(CHUNK_SIZE);
  if (center_ground_chunk.y != 0)
  {
    cy_scan_lo = RepairBlockBandLower(center_ground_chunk.y, 1, cy_scan_lo);
    cy_scan_hi = RepairBlockBandUpper(center_ground_chunk.y, 1, cy_scan_hi);
  }
  auto chunk_is_solid_missing = [&](glm::ivec3 coord) -> bool
  {
    if (HasMeshSatisfyingColumnReady(coord))
    {
      return false;
    }
    // SRBR-P0.2: do not skip Inflight/PendingGpu — HasMissing still counts
    // them; skipping left pin aiming rim while underfeet hole was Inflight
    // (094710 dirty=0 miss=1). PipelineOwns/keep-Dirty handle dual feed.
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      return false;
    }
    const bool any_solid = !chunk->IsAirOnly();
    if (!any_solid)
    {
      return false;
    }
    // SoftDefer-empty far below focus cy must not win nearest (enter SoT is
    // presentable band; 100846 pinned miss_cy=0 bedrock while uf_ready=1).
    constexpr int kSoftDeferEmptyNearestCySlack = 1;
    if (HasGreedyMesh(coord) && !HasDrawableGreedyMesh(coord) &&
        ChunkRepairAxisDistance(coord.y, center_ground_chunk.y) >
            kSoftDeferEmptyNearestCySlack)
    {
      return false;
    }
    return true;
  };
  bool found = false;
  glm::ivec3 best{0};
  // Probe nearby rings first. For large or vertically sparse queries,
  // visit residents once in the same logical (ring, height, z, x, y) order.
  using Rank = std::tuple<int64_t, int64_t, int, int, int>;
  Rank best_rank{};
  auto consider = [&](glm::ivec3 coord, int64_t ring) {
    const Rank rank{ring, ChunkRepairAxisDistance(coord.y, center_ground_chunk.y),
                    coord.z, coord.x, coord.y};
    if ((!found || rank < best_rank) && chunk_is_solid_missing(coord))
    {
      best_rank = rank;
      best = coord;
      found = true;
    }
  };
  const int64_t height = int64_t(cy_scan_hi) - cy_scan_lo + 1;
  const auto probes = std::max<size_t>(256, chunks.GetResidentChunkCount());
  for (int64_t ring = 0; height > 0 && ring <= radius_chunks && !found; ++ring)
  {
    const uint64_t side = 2 * ring + 1;
    if (side > probes / uint64_t(height) / side)
    {
      chunks.ForEachChunk([&](const UChunk &chunk) {
        const auto coord = chunk.GetCoord();
        if (coord.y < cy_scan_lo || coord.y > cy_scan_hi) return;
        const auto distance = ChunkRepairHorizontalDistance(
            {coord.x, coord.z}, {center_ground_chunk.x, center_ground_chunk.z});
        if (distance >= ring && distance <= radius_chunks)
          consider(coord, distance);
      });
      break;
    }
    for (int64_t dz = -ring; dz <= ring; ++dz)
    {
      const auto z = int64_t(center_ground_chunk.z) + dz;
      if (z < INT_MIN || z > INT_MAX) continue;
      const auto step = std::abs(dz) == ring ? 1 : 2 * ring;
      for (int64_t dx = -ring; dx <= ring; dx += step)
      {
        const auto x = int64_t(center_ground_chunk.x) + dx;
        if (x < INT_MIN || x > INT_MAX) continue;
        for (int cy = cy_scan_lo; cy <= cy_scan_hi; ++cy)
          consider({int(x), cy, int(z)}, ring);
      }
    }
  }
  NearestMemo.epoch = HoleQueryEpoch;
  NearestMemo.center = center_ground_chunk;
  NearestMemo.radius = radius_chunks;
  NearestMemo.found = found;
  NearestMemo.coord = best;
  if (found)
  {
    out_coord = best;
  }
  return found;
}

void UChunkMeshCache::BumpChunkMeshRevision(glm::ivec3 chunk_coord,
                                            MeshRevisionBumpReason reason)
{
  const uint64_t revision_before = MeshRevisions.Current(chunk_coord);
  const uint64_t mesh_revision = MeshRevisions.Bump(chunk_coord);
  // Demand geometry must follow this same source-revision domain. A demand can
  // be noted before MarkDirty bumps the mesh generation, so advance the target
  // here rather than comparing Chunk::ContentRevision with PublishedRev.
  if (kChunkDemandShadow())
  {
    UChunkRenderDemandStore &demand = GetRenderDemandStore();
    if (const ChunkRenderDemandRecord *rec = demand.Find(chunk_coord))
    {
      if (rec->desired_geom_rev != mesh_revision &&
          (rec->desired_geom_rev != 0 || rec->desired_light_rev != 0 ||
           rec->desired_coverage_gen != 0 || rec->face_debt_mask != 0))
      {
        const uint64_t desired_light = rec->desired_light_rev;
        const uint64_t desired_coverage = rec->desired_coverage_gen;
        demand.NoteDemand(chunk_coord, mesh_revision, desired_light,
                          desired_coverage);
      }
    }
  }
  if (UJobStageTrace::VisualBlackTraceEnabled())
  {
    DemandTransitionSpan trace{};
    trace.cx = chunk_coord.x;
    trace.cy = chunk_coord.y;
    trace.cz = chunk_coord.z;
    trace.world_epoch = CaptureStore.WorldEpoch();
    trace.mesh_revision_before = revision_before;
    trace.mesh_revision_after = mesh_revision;
    trace.mesh_revision_bump_reason = reason;
    trace.mesh_dirty_queue_kind = GetDirtyQueueTrace(
        chunk_coord, trace.mesh_dirty_queue_index, trace.mesh_dirty_queue_size);
    trace.mesh_dirty_queue_age_frames = Dirty.GetEnqueueAgeFrames(chunk_coord);
    if (const auto source_it = ActiveMeshSourceRevision.find(chunk_coord);
        source_it != ActiveMeshSourceRevision.end())
    {
      trace.has_active_mesh_source_revision = 1;
      trace.active_mesh_source_revision = source_it->second;
    }
    if (const auto capture_it = PendingCaptureSet_.find(chunk_coord);
        capture_it != PendingCaptureSet_.end())
    {
      trace.has_pending_capture = 1;
      trace.pending_capture_source_revision =
          capture_it->second.source_revision;
    }
    if (const auto ready_it = PendingCaptureReady_.find(chunk_coord);
        ready_it != PendingCaptureReady_.end())
    {
      trace.has_pending_capture_ready = 1;
      trace.pending_capture_ready_source_revision = ready_it->second;
    }
    trace.async_builder_inflight =
        AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord) ? 1 : 0;
    trace.gpu_extract_inflight =
        GpuExtractInFlight.count(chunk_coord) > 0 ? 1 : 0;
    trace.pending_gpu_apply = IsPendingGpuApply(chunk_coord) ? 1 : 0;
    trace.pending_gpu_queued = IsPendingGpuQueued(chunk_coord) ? 1 : 0;
    trace.pending_gpu_kicked_or_dispatched =
        IsPendingGpuKickedOrDispatched(chunk_coord) ? 1 : 0;
    trace.mesh_scheduled_this_frame =
        ScheduledThisFrame_.count(chunk_coord) > 0 ? 1 : 0;
    if (const ChunkRenderDemandRecord *rec =
            GetRenderDemandStore().Find(chunk_coord))
    {
      trace.incarnation = rec->incarnation;
      trace.previous_attempt_id = rec->active_attempt_id;
      trace.attempt_id = rec->active_attempt_id;
      trace.previous_desired_geom_rev = rec->desired_geom_rev;
      trace.desired_geom_rev = rec->desired_geom_rev;
      trace.previous_desired_light_rev = rec->desired_light_rev;
      trace.desired_light_rev = rec->desired_light_rev;
      trace.previous_desired_coverage_gen = rec->desired_coverage_gen;
      trace.desired_coverage_gen = rec->desired_coverage_gen;
      trace.previous_published_geom_rev = rec->published_geom_rev;
      trace.published_geom_rev = rec->published_geom_rev;
      trace.previous_published_light_rev = rec->published_light_rev;
      trace.published_light_rev = rec->published_light_rev;
      trace.previous_published_coverage_gen = rec->published_coverage_gen;
      trace.published_coverage_gen = rec->published_coverage_gen;
      trace.face_debt_mask = rec->face_debt_mask;
      trace.overlay_face_debt_mask = rec->overlay_face_debt_mask;
      trace.peer_face_debt_mask = rec->peer_face_debt_mask;
      trace.previous_stage = rec->active_stage;
      trace.stage = rec->active_stage;
      trace.had_active_attempt = rec->has_active_attempt ? 1 : 0;
      trace.has_active_attempt = rec->has_active_attempt ? 1 : 0;
      trace.retained_awaiting_successor =
          rec->retained_awaiting_successor ? 1 : 0;
    }
    if (Dirty.Contains(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 0;
    }
    if (ActiveMeshSourceRevision.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 1;
    }
    if (PendingCaptureSet_.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 2;
    }
    if (PendingCaptureReady_.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 3;
    }
    if (AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 4;
    }
    if (GpuExtractInFlight.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 5;
    }
    if (IsPendingGpuApply(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 6;
    }
    if (RemeshAfterApply.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 7;
    }
    UJobStageTrace::NoteMeshRevisionBump(trace, revision_before, mesh_revision,
                                         reason, trace.mesh_owner_flags);
  }
  CaptureStore.Invalidate(chunk_coord);
}

void UChunkMeshCache::PumpCaptureWorkerCommits(const UBlockWorld *world,
                                               const UBlockRegistry *registry)
{
  if (!WorkerCaptureEnabled_)
  {
    return;
  }
  EnsureCaptureWorker();
  if (CaptureWorker && world != nullptr)
  {
    CaptureWorker->PumpUntilIdle(std::chrono::milliseconds(2));
    DrainCaptureWorkerCommits(*world, registry);
  }
}

void UChunkMeshCache::PrefetchMeshCapture(const UBlockWorld &world,
                                          glm::ivec3 chunk_coord,
                                          const UBlockRegistry *registry)
try
{
  if (!ConfigureCapturePolicy(world))
    return;
  CaptureStore.SetNeighborVisualDrawableFn(CacheNeighborVisuallyDrawable, this);
  const uint64_t rev = MeshRevisions.Current(chunk_coord);
  if (CaptureStore.TryGet(world, chunk_coord, rev))
  {
    return;
  }
  if (WorkerCaptureEnabled_)
    (void)SubmitWorkerCapture(world, registry, chunk_coord, rev);
  else
    (void)CaptureAndCommitOnMain(world, registry, chunk_coord, rev);
}
catch (const std::bad_alloc &)
{
  // Prefetch can be skipped. The normal mesh request can capture on demand.
}

void UChunkMeshCache::InvalidateMeshCapture(glm::ivec3 chunk_coord)
{
  CaptureStore.Invalidate(chunk_coord);
}

void UChunkMeshCache::InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord)
{
  InvalidateInFlightMeshBuild(chunk_coord, MeshRevisionBumpReason::InvalidatedInFlight);
}

void UChunkMeshCache::InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord,
                                                 MeshRevisionBumpReason reason)
{
  DropPublishedLightRefresh(chunk_coord);
  DropGeometryAwaitingLight(chunk_coord);
  DropReturnedMeshResult(chunk_coord);
  DropGpuDelivery(chunk_coord);
  ActiveMeshSourceRevision.erase(chunk_coord);
  RemeshAfterApply.erase(chunk_coord);
  BumpChunkMeshRevision(chunk_coord, reason);
}

bool UChunkMeshCache::HasDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                     int radius_chunks) const
{
  return CountDirtyWithinHorizontalRadius(center_chunk, radius_chunks) > 0;
}

int UChunkMeshCache::CountDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                      int radius_chunks) const
{
  LastFocusDirtyReconcileDelta_ = 0;
  return Dirty.CountWithinHorizontalRadius(center_chunk, radius_chunks);
}

int UChunkMeshCache::ParkDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                     int radius_chunks)
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  int parked = 0;
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    const auto dx = ChunkRepairAxisDistance(it->x, center_chunk.x);
    const auto dz = ChunkRepairAxisDistance(it->z, center_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      it = Dirty.RemoveAt(it);
      ++parked;
    }
    else
    {
      ++it;
    }
  }
  return parked;
}

bool UChunkMeshCache::FindFirstDirtyInHorizontalRadius(
    glm::ivec3 center_chunk, int radius_chunks, glm::ivec3 &out_coord) const
{
  if (radius_chunks < 0)
  {
    return false;
  }
  for (const glm::ivec3 &coord : Dirty.Pending())
  {
    const auto dx = ChunkRepairAxisDistance(coord.x, center_chunk.x);
    const auto dz = ChunkRepairAxisDistance(coord.z, center_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      out_coord = coord;
      return true;
    }
  }
  return false;
}

size_t UChunkMeshCache::GetPendingGpuQueuedCount() const
{
  size_t n = 0;
  for (const PendingGpuApply &p : PendingGpuApplies)
  {
    if (p.phase == PendingGpuApply::Phase::Queued)
    {
      ++n;
    }
  }
  return n;
}

size_t UChunkMeshCache::GetPendingGpuKickedCount() const
{
  size_t n = GpuDelivery_ && GpuDelivery_->kick_handoff ? 1 : 0;
  for (const PendingGpuApply &p : PendingGpuApplies)
  {
    if (p.phase == PendingGpuApply::Phase::Kicked ||
        p.phase == PendingGpuApply::Phase::Dispatched)
    {
      ++n;
    }
  }
  return n;
}

int UChunkMeshCache::CountPendingGpuAppliesInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  int count = 0;
  if (GpuDelivery_ && GpuDelivery_->kick_handoff)
  {
    const auto coord = GpuDelivery_->pending.coord;
    if (std::max(ChunkRepairAxisDistance(coord.x, center_ground_chunk.x),ChunkRepairAxisDistance(coord.z, center_ground_chunk.z))<=radius_chunks)
      ++count;
  }
  for (const PendingGpuApply &pending : PendingGpuApplies)
  {
    const auto dx = ChunkRepairAxisDistance(pending.coord.x, center_ground_chunk.x);
    const auto dz = ChunkRepairAxisDistance(pending.coord.z, center_ground_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      ++count;
    }
  }
  return count;
}

int UChunkMeshCache::DropRemeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                                 int keep_radius, int keep_cy,
                                                 bool remesh_only)
{
  if (keep_radius < 0)
  {
    return 0;
  }
  auto beyond_keep = [&](const glm::ivec3 &coord)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_chunk.z));
    if (horiz > keep_radius)
    {
      return true;
    }
    if (keep_cy != kNoChunkSlice &&
        ChunkRepairAxisDistance(coord.y, center_chunk.y) > keep_cy)
    {
      return true;
    }
    return false;
  };
  const auto trace_dirty_owner = [&](glm::ivec3 coord, const char *event)
  {
    static const auto target = []() -> std::optional<glm::ivec3>
    {
      const char *value = std::getenv("CUBA_TRACE_DIRTY_OWNER");
      int x = 0, y = 0, z = 0;
      if (value && std::sscanf(value, "%d,%d,%d", &x, &y, &z) == 3)
        return glm::ivec3(x, y, z);
      return {};
    }();
    static unsigned emitted = 0;
    if (!target || coord != *target || emitted >= 64)
      return;
    ++emitted;
    const auto published = GetMeshPublishRevs(coord);
    std::ostringstream message;
    message << "event=" << event << " coord=(" << coord.x << "," << coord.y
            << "," << coord.z << ") origin=drop_remesh_beyond_radius"
            << " center=(" << center_chunk.x << "," << center_chunk.y << ","
            << center_chunk.z << ") keep_radius=" << keep_radius
            << " keep_cy=" << keep_cy << " remesh_only=" << remesh_only
            << " first_mesh=" << Dirty.IsFirstMesh(coord)
            << " priority_remesh=" << Dirty.IsPriorityRemesh(coord)
            << " drawable=" << HasDrawableGreedyMesh(coord)
            << " published_draw=" << HasPublishedSectionDraw(coord)
            << " provisional=" << HasProvisionalLightPreview(coord)
            << " geometry_revision=" << MeshRevisions.Current(coord)
            << " published_geometry_revision=" << published.geom_rev;
    CubatariumLogInfo("DirtyOwner", message.str());
  };
  const auto has_live_light_repair_ticket = [this](glm::ivec3 coord)
  { return IsLightRepairRemesh && IsLightRepairRemesh(coord); };
  // The scheduling focus can extend past the render radius. Pruning
  // its first meshes here cancels the just-admitted stop repair each tick.
  const int first_mesh_radius = std::max(RenderDistanceChunks, MeshFocusRadiusChunks);
  int dropped = 0;
  constexpr int kMaxDropPerCall = 6; // A28 T1: DirtyDropped/period ≤800 target
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (!beyond_keep(*it))
    {
      ++it;
      continue;
    }
    trace_dirty_owner(*it, "visit");
    // The eye shell is smaller than the required first-paint ring. An actual
    // FirstMesh ticket in that ring must keep its executable owner, including
    // cross-only predecessors and sections outside the preferred Y band.
    // Retire farther work with the existing policy and drop budget below.
    if (MeshFocusValid && Dirty.IsFirstMesh(*it) &&
        std::max(std::abs(static_cast<int64_t>(it->x) - MeshFocusGroundChunk.x),
                 std::abs(static_cast<int64_t>(it->z) - MeshFocusGroundChunk.z)) <=
            static_cast<int64_t>(first_mesh_radius))
    {
      trace_dirty_owner(*it, "retain_required_first_mesh");
      ++it;
      continue;
    }
    // A visible LightRepair obligation can live in the ordinary remesh lane
    // while its column ticket remains active. Pruning by queue class alone
    // repeatedly erased those slices after stop, then the visual census
    // re-admitted them on the next frame. Preserve both explicit priority
    // entries and ordinary remesh entries that still have a live repair owner.
    if (Dirty.IsPriorityRemesh(*it) || has_live_light_repair_ticket(*it))
    {
      ++it;
      continue;
    }
    // Cruise: never drop first-mesh Dirty (creates holes in the focus ring).
    // Empty SoftDefer placeholders are !Drawable — protect like !HasGreedy.
    // Phase 5.7R7.2.1: Cut B fingerprint/cheap SoftDefer skip reverted after
    // manual 093849 schedule_ok/dirty_fm starve (keep Cut A cull diet only).
    if (remesh_only && !HasDrawableGreedyMesh(*it) &&
        RemeshAfterApply.find(*it) == RemeshAfterApply.end())
    {
      ++it;
      continue;
    }
    trace_dirty_owner(*it, "drop");
    RemeshAfterApply.erase(*it);
    it = Dirty.RemoveAt(it);
    ++dropped;
  }
  for (auto it = RemeshAfterApply.begin(); it != RemeshAfterApply.end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (beyond_keep(it->first) && !has_live_light_repair_ticket(it->first))
    {
      it = RemeshAfterApply.erase(it);
      ++dropped;
    }
    else
    {
      ++it;
    }
  }
  return dropped;
}

int UChunkMeshCache::DropFarFirstMeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                                       int keep_radius,
                                                       int keep_cy)
{
  if (keep_radius < 0)
  {
    return 0;
  }
  auto beyond_keep = [&](const glm::ivec3 &coord)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_chunk.z));
    if (horiz > keep_radius)
    {
      return true;
    }
    if (keep_cy != kNoChunkSlice &&
        ChunkRepairAxisDistance(coord.y, center_chunk.y) > keep_cy)
    {
      return true;
    }
    return false;
  };
  int dropped = 0;
  constexpr int kMaxDropPerCall = 4; // A28 T1: never mass-drop FM into thrash
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (!beyond_keep(*it) || !Dirty.IsFirstMesh(*it))
    {
      ++it;
      continue;
    }
    RemeshAfterApply.erase(*it);
    it = Dirty.RemoveAt(it);
    ++dropped;
  }
  return dropped;
}

int UChunkMeshCache::PruneGhostDirty(UBlockWorld &world, int cap, int *examined)
{
  // Merge the two FIFO heads by admission/last-visit rank. Moving both
  // owners behind the watermark prevents a second visit to the same chunk.
  const auto watermark = Dirty.MaintenanceSequence;
  auto &pending = Dirty.EnqueueFrameByCoord;
  auto &head = Dirty.MaintenanceHead;
  int visits = 0, removed = 0;
  while (visits < cap && (!pending.empty() || !RemeshAfterApply.empty()))
  {
    const bool dirty_first = RemeshAfterApply.empty() ||
        (!pending.empty() && pending.at(head).rank <= RemeshAfterApply.Rank());
    const auto key = dirty_first ? head : RemeshAfterApply.Head();
    const auto oldest = dirty_first ? pending.at(key).rank : RemeshAfterApply.Rank();
    if (oldest > watermark)
      break;
    ++visits;
    const bool queued = pending.count(key) != 0;
    if (ShouldPruneGhostDirtyCoordBridge(world.GetChunkManager().HasChunk(key)))
    {
      if (queued)
        Dirty.Erase(key);
      RemeshAfterApply.erase(key);
      ++removed;
      continue;
    }
    const auto rank = MeshMaintenanceOrder::Advance(Dirty.MaintenanceSequence);
    if (queued)
      MeshMaintenanceOrder::Visit(pending, head, key, rank);
    if (RemeshAfterApply.count(key))
      RemeshAfterApply.Visit(key, rank);
  }
  if (examined)
    *examined = visits;
  // SoftDeferHeld keeps spawn ownership across unload/reload.
  return removed;
}

bool UChunkMeshCache::HasDirtyInColumnBand(glm::ivec2 ground_xz, int min_y,
                                           int max_y) const
{
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  for (const glm::ivec3 &coord : Dirty.Pending())
  {
    if (coord.x == ground_xz.x && coord.z == ground_xz.y && coord.y >= cy0 &&
        coord.y <= cy1)
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HasSoftDeferHeldInColumn(glm::ivec2 ground_xz) const
{
  for (const glm::ivec3 &coord : SoftDeferHeld)
  {
    if (coord.x == ground_xz.x && coord.z == ground_xz.y)
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HoldSoftDeferFirstMesh(glm::ivec3 chunk_coord)
{
  if (!OnSoftDeferHeld)
    return false;
  if (SoftDeferHeld.count(chunk_coord) > 0)
    return true;
  if (SoftDeferHeld.size() >= kSoftDeferHeldCapacity)
    return false;

  // The caller keeps its executable request until both the local membership
  // and the initial ColumnFlow notice are in place.
  try
  {
    SoftDeferHeld.insert(chunk_coord);
    SoftDeferHeldAge.insert_or_assign(chunk_coord, 0);
    OnSoftDeferHeld(chunk_coord);
  }
  catch (const std::bad_alloc &)
  {
    SoftDeferHeldAge.erase(chunk_coord);
    SoftDeferHeld.erase(chunk_coord);
    return false;
  }
  return true;
}

void UChunkMeshCache::HoldEnterTerminal(glm::ivec3 chunk_coord)
{
  if (HoldSoftDeferFirstMesh(chunk_coord))
    EnterTerminalHeld.insert(chunk_coord);
}

void UChunkMeshCache::ClearEnterTerminalHeld()
{
  EnterTerminalHeld.clear();
  ClearEnterGateDoneColumns();
  ClearEnterVoidTelemLitReadyFn();
  EnterPhantomDirtyPrunedTotal = 0;
}

void UChunkMeshCache::SyncEnterGateDoneColumns(
    const std::vector<glm::ivec2> &done_cols)
{
  EnterGateDoneColumns.clear();
  EnterGateDoneColumns.insert(done_cols.begin(), done_cols.end());
}

void UChunkMeshCache::ClearEnterGateDoneColumns()
{
  EnterGateDoneColumns.clear();
}

int UChunkMeshCache::PruneEnterPhantomDirty(const UBlockWorld &world)
{
  if (!EnterGpuQuiesceDrain)
  {
    return 0;
  }
  int pruned = 0;
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    const glm::ivec3 &c = *it;
    // Terminal hold protects an already visible mesh from enter-time churn.
    // A held coordinate with no drawable FirstMesh is still a live visual
    // obligation, not a phantom queue entry.
    const bool terminal_mesh_drawable =
        EnterTerminalHeld.count(c) > 0 && HasDrawableGreedyMesh(c);
    if (ShouldPruneEnterPhantomDirtyCoordBridge(
            terminal_mesh_drawable, world.GetChunkManager().HasChunk(c),
            terminal_mesh_drawable && IsPublishedMeshCurrentForInputs(c, world),
            Dirty.IsPriorityRemesh(c)))
    {
      RemeshAfterApply.erase(c);
      it = Dirty.RemoveAt(it);
      ++pruned;
      continue;
    }
    // Resident FirstMesh / SoftDefer-empty holes keep Dirty — MarkEnter owns.
    ++it;
  }
  EnterPhantomDirtyPrunedTotal += static_cast<uint64_t>(pruned);
  return pruned;
}

void UChunkMeshCache::ClearDirtyAndRemeshAfterApply(glm::ivec3 chunk_coord)
{
  Dirty.Erase(chunk_coord);
  RemeshAfterApply.erase(chunk_coord);
}

void UChunkMeshCache::NoteSoftDeferEmptyPublishAvoided(glm::ivec3 coord)
{
  SoftDeferEmptyAvoidFrames[coord] = 0;
  ++SoftDeferEmptyPublishAvoided;
}

bool UChunkMeshCache::TryHoldSoftDeferEmptyResult(glm::ivec3 coord)
{
  bool staged = false;
  try
  {
    staged = SoftDeferEmptyAvoidFrames.try_emplace(coord, 0).second;
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  if (!HoldSoftDeferFirstMesh(coord))
  {
    if (staged)
      SoftDeferEmptyAvoidFrames.erase(coord);
    return false;
  }
  NoteSoftDeferEmptyPublishAvoided(coord);
  return true;
}

int UChunkMeshCache::PriorLitHold::ElapsedMs(std::chrono::steady_clock::time_point now) const
{
  if (!attempts || now <= started) return 0;
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - started);
  const int deadlineMs = PriorLitConvergeDeadlineMsBridge();
  return elapsed.count() >= deadlineMs
             ? deadlineMs : static_cast<int>(elapsed.count());
}

void UChunkMeshCache::NotePriorLitHold(glm::ivec3 coord)
{
  auto &hold = PriorLitHolds[coord];
  // A reserved node may still be rolled back before the first successful
  // retry handoff. Only a committed hold starts the clock, and only once.
  if (!hold.attempts)
  {
    hold.started = std::chrono::steady_clock::now();
    ++PriorLitHoldN;
  }
  if (hold.attempts < (std::numeric_limits<int>::max)()) ++hold.attempts;
  PriorLitHoldAgeMax = (std::max)(PriorLitHoldAgeMax, hold.attempts);
}

void UChunkMeshCache::ClearPriorLitHoldAge(glm::ivec3 coord)
{
  const auto it = PriorLitHolds.find(coord);
  if (it == PriorLitHolds.end()) return;
  if (it->second.attempts && PriorLitHoldN) --PriorLitHoldN;
  PriorLitHolds.erase(it);
}

int UChunkMeshCache::GetPriorLitHoldAgeMs(glm::ivec3 coord) const
{
  const auto it = PriorLitHolds.find(coord);
  return it == PriorLitHolds.end() ? 0 : it->second.ElapsedMs(std::chrono::steady_clock::now());
}

void UChunkMeshCache::AgeSoftDeferEmptyAvoidFrames()
{
  for (auto it = SoftDeferEmptyAvoidFrames.begin();
       it != SoftDeferEmptyAvoidFrames.end();)
  {
    ++it->second;
    if (it->second > 120)
    {
      it = SoftDeferEmptyAvoidFrames.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

void UChunkMeshCache::MaybeMarkDirtyAfterSoftDeferEmptyAvoid(glm::ivec3 coord,
                                                           bool consuming_dirty)
{
  const bool has_ticket =
      IsPendingGpuApply(coord) || HasInflightMeshBuild(coord) ||
      IsPendingGpuQueued(coord) || IsPendingGpuKickedOrDispatched(coord) ||
      (!consuming_dirty && Dirty.Contains(coord));
  int frames = 999;
  const auto it = SoftDeferEmptyAvoidFrames.find(coord);
  if (it != SoftDeferEmptyAvoidFrames.end())
  {
    frames = it->second;
  }
  const bool underfeet =
      MeshFocusValid &&
      MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk) <= 1;
  if (SoftDeferEmptyShouldMarkDirtyAfterAvoidBridge(has_ticket, frames, 4, underfeet))
  {
    if (SoftDeferHeld.count(coord) > 0)
      TryReleaseSoftDeferToDirty(coord);
    else
      MarkDirtyPriority(coord);
  }
  else if (consuming_dirty)
  {
    Dirty.Erase(coord);
  }
}

bool UChunkMeshCache::TryReleaseSoftDeferToDirty(glm::ivec3 coord)
{
  auto hold = SoftDeferHeld.extract(coord);
  try
  {
    MarkDirtyPriority(coord);
  }
  catch (const std::bad_alloc &)
  {
    // Dirty can already own the request if the revision update refused.
  }
  if (!Dirty.Contains(coord))
  {
    // Inserting the same node back cannot grow the original bucket load.
    SoftDeferHeld.insert(std::move(hold));
    return false;
  }
  SoftDeferHeldAge.erase(coord);
  return true;
}


} // namespace cutum
