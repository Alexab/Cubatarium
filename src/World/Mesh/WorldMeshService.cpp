#include "World/Mesh/WorldMeshService.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "World/View/IUWorldCameraView.h"
#include "Render/Camera/Frustum.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GreedyMesher.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Math/GridMath.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/EditMeshRemeshPolicy.h"
#include "World/Physics/PhysicsTelemetry.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "glog/logging.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <unordered_set>
#include <vector>

namespace cutum
{

std::optional<SectionNoSurfaceProof> UWorldMeshService::CaptureNoSurface(
    const UBlockWorld &world, glm::ivec3 coord, UBlockRegistry &registry,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
{
  return UGreedyMesher::CaptureNoSurface(world, coord, registry, catalog);
}

auto UWorldMeshService::MakeStoredUWorldMeshService0()
{
  return [this](glm::ivec3 chunk_coord)
      {
        NotifyChunkBlocksChanged(chunk_coord);
        if (OnMeshColumnDirtyFn)
        {
          OnMeshColumnDirtyFn(chunk_coord);
        }
      };
}

UWorldMeshService::UWorldMeshService()
{
  Cache.SetOnMeshDependencyAppliedFn(
      MakeStoredUWorldMeshService0());
}

void UWorldMeshService::SetRenderSettings(const RenderSettings &settings)
{
  Cache.SetRenderSettings(settings);
}

void UWorldMeshService::SetRenderDistanceChunks(int distance)
{
  Cache.SetRenderDistanceChunks(distance);
}

void UWorldMeshService::SetMeshRebuildFocus(glm::ivec3 ground_chunk_coord,
                                            int radius_chunks,
                                            uint64_t frame_epoch)
{
  Cache.SetMeshRebuildFocus(ground_chunk_coord, radius_chunks, frame_epoch);
}

void UWorldMeshService::SetMeshVerticalPriority(int preferred_cy,
                                                bool prefer_lower_cy)
{
  Cache.SetMeshVerticalPriority(preferred_cy, prefer_lower_cy);
}

void UWorldMeshService::ClearMeshVerticalPriority()
{
  Cache.ClearMeshVerticalPriority();
}

void UWorldMeshService::SetMeshForwardBias(float bias_k, glm::vec2 forward_xz)
{
  Cache.SetMeshForwardBias(bias_k, forward_xz);
}

void UWorldMeshService::SetDeferMeshUntilLitFn(
    std::function<bool(glm::ivec3)> fn)
{
  Cache.SetDeferMeshUntilLitFn(std::move(fn));
}

void UWorldMeshService::SetIsLightRepairRemeshFn(
    std::function<bool(glm::ivec3)> fn)
{
  Cache.SetIsLightRepairRemeshFn(std::move(fn));
}

void UWorldMeshService::SetChunkResidentFn(std::function<bool(glm::ivec3)> fn)
{
  Cache.SetChunkResidentFn(std::move(fn));
}

int UWorldMeshService::PruneGhostDirty(UBlockWorld &world, int cap)
{
  return Cache.PruneGhostDirty(world, cap);
}

void UWorldMeshService::SetOnLitPendingNeededFn(
    std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnLitPendingNeededFn(std::move(fn));
}

void UWorldMeshService::SetOnSoftDeferHeldFn(std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnSoftDeferHeldFn(std::move(fn));
}

void UWorldMeshService::SetOnLitDrawableCommittedFn(
    std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnLitDrawableCommittedFn(std::move(fn));
}

void UWorldMeshService::SetOnFirstDrawableCoverageFn(
    std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnFirstDrawableCoverageFn(std::move(fn));
}

void UWorldMeshService::SetOnBoundaryOverlayPublishedFn(
    std::function<void(glm::ivec3, uint8_t)> fn)
{
  Cache.SetOnBoundaryOverlayPublishedFn(std::move(fn));
}

void UWorldMeshService::SetOnFaceDebtFn(std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnFaceDebtFn(std::move(fn));
}

void UWorldMeshService::SetOnFaceDebtDirtyFn(std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnFaceDebtDirtyFn(std::move(fn));
}

void UWorldMeshService::SetOnFaceDebtMaskFn(
    std::function<void(glm::ivec3, uint8_t)> fn)
{
  Cache.SetOnFaceDebtMaskFn(std::move(fn));
}

void UWorldMeshService::SetOnGpuPipelineProgressFn(
    std::function<void(glm::ivec3)> fn)
{
  Cache.SetOnGpuPipelineProgressFn(std::move(fn));
}

void UWorldMeshService::SetOnMeshColumnDirtyFn(
    std::function<void(glm::ivec3)> fn)
{
  OnMeshColumnDirtyFn = std::move(fn);
}

void UWorldMeshService::SetColumnFlowContainsFn(
    std::function<bool(glm::ivec2)> fn)
{
  ColumnFlowContainsFn = std::move(fn);
}

void UWorldMeshService::SetStarveOutsideFocusMesh(bool starve)
{
  Cache.SetStarveOutsideFocusMesh(starve);
}

void UWorldMeshService::SetStarveRemeshForHoles(bool starve)
{
  Cache.SetStarveRemeshForHoles(starve);
}

void UWorldMeshService::SetStarveRemeshKeepHoriz(int keep_h)
{
  Cache.SetStarveRemeshKeepHoriz(keep_h);
}

void UWorldMeshService::SetMeshWorkAdmission(const MeshWorkAdmission &adm)
{
  Cache.SetMeshWorkAdmission(adm);
}

void UWorldMeshService::SetEnterGpuQuiesceDrain(bool active)
{
  Cache.SetEnterGpuQuiesceDrain(active);
}

bool UWorldMeshService::IsEnterGpuQuiesceDrain() const
{
  return Cache.IsEnterGpuQuiesceDrain();
}

void UWorldMeshService::SetEnterLitQuiesce(bool active)
{
  Cache.SetEnterLitQuiesce(active);
}

bool UWorldMeshService::IsEnterLitQuiesce() const
{
  return Cache.IsEnterLitQuiesce();
}

void UWorldMeshService::HoldEnterTerminal(glm::ivec3 chunk_coord)
{
  Cache.HoldEnterTerminal(chunk_coord);
}

void UWorldMeshService::ClearEnterTerminalHeld()
{
  Cache.ClearEnterTerminalHeld();
}

bool UWorldMeshService::IsEnterTerminalHeld(glm::ivec3 chunk_coord) const
{
  return Cache.IsEnterTerminalHeld(chunk_coord);
}

size_t UWorldMeshService::GetEnterTerminalHeldCount() const
{
  return Cache.GetEnterTerminalHeldCount();
}

void UWorldMeshService::SyncEnterGateDoneColumns(
    const std::vector<glm::ivec2> &done_cols)
{
  Cache.SyncEnterGateDoneColumns(done_cols);
}

size_t UWorldMeshService::GetEnterGateDoneColumnCount() const
{
  return Cache.GetEnterGateDoneColumnCount();
}

void UWorldMeshService::SetEnterVoidTelemLitReadyFn(
    std::function<bool(glm::ivec2)> fn)
{
  Cache.SetEnterVoidTelemLitReadyFn(std::move(fn));
}

int UWorldMeshService::PruneEnterPhantomDirty(const UBlockWorld &world)
{
  return Cache.PruneEnterPhantomDirty(world);
}

uint64_t UWorldMeshService::GetEnterPhantomDirtyPrunedTotal() const
{
  return Cache.GetEnterPhantomDirtyPrunedTotal();
}

const MeshWorkAdmission &UWorldMeshService::GetMeshWorkAdmission() const
{
  return Cache.GetMeshWorkAdmission();
}

bool UWorldMeshService::TryConsumeDirtyAdmit()
{
  return Cache.TryConsumeDirtyAdmit();
}

int UWorldMeshService::DropRemeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                                   int keep_radius, int keep_cy,
                                                   bool remesh_only)
{
  return Cache.DropRemeshDirtyBeyondRadius(center_chunk, keep_radius, keep_cy,
                                           remesh_only);
}

int UWorldMeshService::DropFarFirstMeshDirtyBeyondRadius(
    glm::ivec3 center_chunk, int keep_radius, int keep_cy)
{
  return Cache.DropFarFirstMeshDirtyBeyondRadius(center_chunk, keep_radius,
                                                 keep_cy);
}

int UWorldMeshService::ParkDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                       int radius_chunks)
{
  return Cache.ParkDirtyWithinHorizontalRadius(center_chunk, radius_chunks);
}

void UWorldMeshService::SetSyncHoleFillRadius(int radius_chunks)
{
  Cache.SetSyncHoleFillRadius(radius_chunks);
}

void UWorldMeshService::SetMaxOutsideFocusMeshPerFrame(int count)
{
  Cache.SetMaxOutsideFocusMeshPerFrame(count);
}

void UWorldMeshService::SetMaxRearFocusMeshPerFrame(int count)
{
  Cache.SetMaxRearFocusMeshPerFrame(count);
}

void UWorldMeshService::SetMeshScheduleMaxHorizontalDist(int radius_chunks)
{
  Cache.SetMeshScheduleMaxHorizontalDist(radius_chunks);
}

void UWorldMeshService::SetMeshScheduleOverflowPerFrame(int count)
{
  Cache.SetMeshScheduleOverflowPerFrame(count);
}

void UWorldMeshService::SetMeshSnapshotBudgetMs(double ms)
{
  Cache.SetMeshSnapshotBudgetMs(ms);
}

void UWorldMeshService::SetMeshEmergeTotalBudgetMs(double ms)
{
  Cache.SetMeshEmergeTotalBudgetMs(ms);
}

double UWorldMeshService::GetMeshEmergeTotalBudgetMs() const
{
  return Cache.GetMeshEmergeTotalBudgetMs();
}

void UWorldMeshService::SetAltitudeCullState(float altitude_above_terrain,
                                             int threshold_blocks)
{
  Cache.SetAltitudeCullState(altitude_above_terrain, threshold_blocks);
}

void UWorldMeshService::NotifyChunkBlocksChanged(glm::ivec3 chunk_coord)
{
  if (MeshSink)
  {
    MeshSink->OnChunkBlocksChanged(chunk_coord);
  }
}

void UWorldMeshService::NotifyChunkUnloaded(glm::ivec3 chunk_coord)
{
  if (MeshSink)
  {
    MeshSink->OnChunkUnloaded(chunk_coord);
  }
}

void UWorldMeshService::MarkDirty(glm::ivec3 chunk_coord)
{
  MarkDirty(chunk_coord, MeshRevisionBumpReason::MarkDirtyEnqueued);
}

void UWorldMeshService::MarkDirty(glm::ivec3 chunk_coord,
                                  MeshRevisionBumpReason reason)
{
  if (!Cache.ShouldAdmitDirtyCoord(chunk_coord))
  {
    return;
  }
  Cache.MarkDirty(chunk_coord, reason);
  NotifyChunkBlocksChanged(chunk_coord);
  if (OnMeshColumnDirtyFn)
  {
    OnMeshColumnDirtyFn(chunk_coord);
  }
}

void UWorldMeshService::MarkDirtyPriority(glm::ivec3 chunk_coord)
{
  MarkDirtyPriority(chunk_coord, MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UWorldMeshService::MarkDirtyPriority(glm::ivec3 chunk_coord,
                                          MeshRevisionBumpReason reason)
{
#ifndef NDEBUG
  if (ColumnFlowContainsFn)
  {
    const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
    if (!ColumnFlowContainsFn(col))
    {
      LOG(WARNING)
          << "[OWNERSHIP_VIOLATION] MarkDirtyPriority outside ColumnFlow col="
          << col.x << "," << col.y << " cy=" << chunk_coord.y;
    }
  }
#endif
  if (!Cache.ShouldAdmitDirtyCoord(chunk_coord))
  {
    return;
  }
  Cache.MarkDirtyPriority(chunk_coord, reason);
  NotifyChunkBlocksChanged(chunk_coord);
  if (OnMeshColumnDirtyFn)
  {
    OnMeshColumnDirtyFn(chunk_coord);
  }
}

void UWorldMeshService::RequeueDirtyPriority(glm::ivec3 chunk_coord,
                                             MeshRevisionBumpReason reason)
{
#ifndef NDEBUG
  if (ColumnFlowContainsFn)
  {
    const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
    if (!ColumnFlowContainsFn(col))
    {
      LOG(WARNING) << "[OWNERSHIP_VIOLATION] RequeueDirtyPriority outside "
                      "ColumnFlow col="
                   << col.x << "," << col.y << " cy=" << chunk_coord.y;
    }
  }
#endif
  if (!Cache.ShouldAdmitDirtyCoord(chunk_coord))
  {
    return;
  }
  Cache.RequeueDirtyPriority(chunk_coord, reason);
  NotifyChunkBlocksChanged(chunk_coord);
  if (OnMeshColumnDirtyFn)
  {
    OnMeshColumnDirtyFn(chunk_coord);
  }
}

void UWorldMeshService::QueueMeshDependencyInvalidations(
    const UBlockWorld &world,
    const std::vector<glm::ivec3> &changed_input_chunks, const char *cause)
{
  Cache.QueueMeshDependencyInvalidations(world, changed_input_chunks, cause);
}

void UWorldMeshService::QueueMeshDependencyInvalidationsForChunk(
    const UBlockWorld &world, glm::ivec3 changed_input_chunk,
    const char *cause)
{
  Cache.QueueMeshDependencyInvalidationsForChunk(world, changed_input_chunk,
                                                 cause);
}

void UWorldMeshService::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk)
{
  Cache.QueueMeshDependencyInvalidation(dependent_chunk);
}

void UWorldMeshService::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk, MeshRevisionBumpReason reason)
{
  Cache.QueueMeshDependencyInvalidation(dependent_chunk, reason);
}

void UWorldMeshService::QueueStaleLightRemesh(glm::ivec3 chunk_coord)
{
  Cache.QueueStaleLightRemesh(chunk_coord, "settled_light_install");
}

void UWorldMeshService::PrefetchMeshCapture(const UBlockWorld &world,
                                            glm::ivec3 chunk_coord)
{
  Cache.PrefetchMeshCapture(world, chunk_coord);
}

bool UWorldMeshService::IsWorkerCaptureEnabled() const noexcept
{
  return UMeshCaptureWorker::kWorkerCaptureEnabled;
}

int UWorldMeshService::GetReadbackRingDepth() noexcept
{
  return UGpuMeshPipeline::kReadbackRing;
}

void UWorldMeshService::PumpCaptureWorkerCommits()
{
  Cache.PumpCaptureWorkerCommits();
}

void UWorldMeshService::PrefetchMeshCaptureBand(const UBlockWorld &world,
                                                glm::ivec3 ground_chunk_coord,
                                                int min_y, int max_y)
{
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    Cache.PrefetchMeshCapture(
        world, glm::ivec3(ground_chunk_coord.x, cy, ground_chunk_coord.z));
  }
}

void UWorldMeshService::RequestRemeshAfterApply(glm::ivec3 chunk_coord)
{
  Cache.RequestRemeshAfterApply(chunk_coord);
}

size_t UWorldMeshService::GetRemeshAfterApplyCount() const
{
  return Cache.GetRemeshAfterApplyCount();
}

bool UWorldMeshService::IsRemeshAfterApplyPending(glm::ivec3 chunk_coord) const
{
  return Cache.IsRemeshAfterApplyPending(chunk_coord);
}

bool UWorldMeshService::FindFirstDirtyInHorizontalRadius(
    glm::ivec3 center_chunk, int radius_chunks, glm::ivec3 &out_coord) const
{
  return Cache.FindFirstDirtyInHorizontalRadius(center_chunk, radius_chunks,
                                                out_coord);
}

void UWorldMeshService::NotifyFluidSurfaceDirtyAtBlock(const UBlockWorld &world,
                                                       UBlockRegistry *registry,
                                                       glm::ivec3 block_pos)
{
  // This notification follows a mutation. Its new dry contents cannot prove
  // the old cached surface was dry (including waterlogged non-liquid blocks).
  (void)world;
  (void)registry;
  Cache.InvalidateFluidSurfaceForChunk(UChunkManager::WorldToChunk(block_pos));
}

void UWorldMeshService::InvalidateFluidSurfaceForColumn(
    glm::ivec3 ground_chunk_coord, bool include_neighbors)
{
  Cache.InvalidateFluidSurfaceForColumn(ground_chunk_coord, include_neighbors);
}

void UWorldMeshService::MarkAllDirtyFromWorld(const UBlockWorld &world)
{
  Cache.MarkAllDirtyFromWorld(world);
}

void UWorldMeshService::RemoveChunk(glm::ivec3 chunk_coord)
{
  Cache.RemoveChunk(chunk_coord);
  NotifyChunkUnloaded(chunk_coord);
}

void UWorldMeshService::RemoveColumn(glm::ivec3 ground_coord, int min_cy,
                                     int max_cy)
{
  Cache.RemoveColumn(ground_coord, min_cy, max_cy);
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  for (int cy = min_cy; cy <= max_cy; ++cy)
  {
    NotifyChunkUnloaded(glm::ivec3(ground_coord.x, cy, ground_coord.z));
  }
}

void UWorldMeshService::MarkColumnMeshDirty(int world_x, int world_z, int min_y,
                                            int max_y)
{
  // Terrain data changed even if visual dirty admission is refused. Fluid
  // maps are a separate derived cache and must not retain a pre-arrival view.
  Cache.InvalidateFluidSurfaceForColumn(
      UChunkManager::WorldToChunk(glm::ivec3(world_x, 0, world_z)), true);
  const glm::ivec3 base =
      UChunkManager::WorldToChunk(glm::ivec3(world_x, min_y, world_z));
  const glm::ivec3 top =
      UChunkManager::WorldToChunk(glm::ivec3(world_x, max_y, world_z));
  std::unordered_set<glm::ivec3, IVec3Hash> dirty_chunks;
  for (int dx = -1; dx <= 1; ++dx)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      for (int cy = base.y; cy <= top.y; ++cy)
      {
        dirty_chunks.insert(glm::ivec3(base.x + dx, cy, base.z + dz));
      }
    }
  }
  for (const glm::ivec3 &coord : dirty_chunks)
  {
    MarkDirty(coord, MeshRevisionBumpReason::TerrainColumnInvalidation);
  }
}

void UWorldMeshService::MarkTerrainChunkMeshDirtySeamed(
    glm::ivec3 ground_chunk_coord, int min_y, int max_y,
    bool include_horizontal_neighbors)
{
  MarkTerrainChunkMeshDirtySeamed(
      ground_chunk_coord, min_y, max_y, include_horizontal_neighbors,
      MeshRevisionBumpReason::TerrainChunkEmergence);
}

void UWorldMeshService::MarkTerrainChunkMeshDirtySeamed(
    glm::ivec3 ground_chunk_coord, int min_y, int max_y,
    bool include_horizontal_neighbors, MeshRevisionBumpReason reason)
{
  if (min_y > max_y)
    return;
  Cache.InvalidateFluidSurfaceForColumn(ground_chunk_coord,
                                        include_horizontal_neighbors);
  ForEachSeamedRepairSlice(ground_chunk_coord, min_y, max_y,
                           include_horizontal_neighbors, [&](glm::ivec3 coord)
  {
    MarkDirty(coord, reason);
  });
}

void UWorldMeshService::MarkTerrainChunkMeshDirty(glm::ivec3 ground_chunk_coord,
                                                  int min_y, int max_y)
{
  MarkTerrainChunkMeshDirtySeamed(ground_chunk_coord, min_y, max_y, true);
}

void UWorldMeshService::MarkTerrainChunkMeshDirtySeamedPriority(
    glm::ivec3 ground_chunk_coord, int min_y, int max_y,
    bool include_horizontal_neighbors)
{
  MarkTerrainChunkMeshDirtySeamedPriority(
      ground_chunk_coord, min_y, max_y, include_horizontal_neighbors,
      MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UWorldMeshService::MarkTerrainChunkMeshDirtySeamedPriority(
    glm::ivec3 ground_chunk_coord, int min_y, int max_y,
    bool include_horizontal_neighbors, MeshRevisionBumpReason reason)
{
  if (min_y > max_y)
    return;
  Cache.InvalidateFluidSurfaceForColumn(ground_chunk_coord,
                                        include_horizontal_neighbors);
  ForEachSeamedRepairSlice(ground_chunk_coord, min_y, max_y,
                           include_horizontal_neighbors, [&](glm::ivec3 coord)
  {
    MarkDirtyPriority(coord, reason);
  });
}

int UWorldMeshService::MarkMissingSlicesDirtyPriority(
    const UBlockWorld &world, glm::ivec3 ground_chunk_coord, int min_y,
    int max_y)
{
  if (min_y > max_y)
    return 0;
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  int marked = 0;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_chunk_coord.x, cy, ground_chunk_coord.z);
    const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
    const bool mesh_satisfying = chunk && HasMeshSatisfyingColumnReady(coord);
    const bool geometry_debt =
        mesh_satisfying &&
        HasScreenRayRepairableGeometryDebt(coord, chunk->GetIncarnation());
    if (!chunk || (mesh_satisfying && !geometry_debt) ||
        IsPendingGpuApply(coord) || IsPendingGpuQueued(coord) ||
        IsPendingGpuKickedOrDispatched(coord) || IsGpuExtractInFlight(coord) ||
        HasInflightMeshBuild(coord) || Cache.HasPendingCaptureWork(coord) ||
        Cache.WasScheduledThisFrame(coord))
    {
      continue;
    }
    const bool solid = !chunk->IsAirOnly();
    if (!solid)
    {
      continue;
    }
    const uint64_t mesh_revision = GetChunkMeshRevision(coord);
    const MeshPublishRevs published = Cache.GetMeshPublishRevs(coord);
    if (mesh_revision != 0 && mesh_revision > published.geom_rev)
    {
      // FirstMesh tickets can revisit a slice after the scheduler removed its
      // temporary Dirty owner. Keep retrying the outstanding revision instead
      // of invalidating its worker target on every ticket pass.
      RequeueDirtyPriority(coord,
                           MeshRevisionBumpReason::PriorityDirtyEnqueued);
    }
    else
    {
      MarkDirtyPriority(coord, MeshRevisionBumpReason::PriorityDirtyEnqueued);
    }
    if (geometry_debt)
    {
      // A drawable predecessor routes through RemeshQ. Keep visible stale
      // geometry at the head of its repair lane instead of the ordinary tail.
      (void)Cache.PrioritizeVisibleLightRepairRemesh(coord);
    }
    ++marked;
  }
  return marked;
}

int UWorldMeshService::EnqueueColumnMissingDigSeamBelow(
    const UBlockWorld &world, glm::ivec3 block_pos, int max_enqueue,
    int min_world_y)
{
  if (max_enqueue <= 0)
  {
    return 0;
  }
  const int gx = FloorDiv(block_pos.x, CHUNK_SIZE);
  const int gz = FloorDiv(block_pos.z, CHUNK_SIZE);
  const int placed_cy = FloorDiv(block_pos.y, CHUNK_SIZE);
  int enqueued = 0;
  for (int cy = FloorDiv(min_world_y, CHUNK_SIZE);
       cy < placed_cy && enqueued < max_enqueue; ++cy)
  {
    const glm::ivec3 coord(gx, cy, gz);
    const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
    if (!chunk || HasMeshSatisfyingColumnReady(coord) ||
        IsPendingGpuApply(coord) || HasInflightMeshBuild(coord))
    {
      continue;
    }
    const bool solid = !chunk->IsAirOnly();
    if (!solid)
    {
      continue;
    }
    EnqueueDigSeam(coord);
    ++enqueued;
  }
  return enqueued;
}

void UWorldMeshService::MarkTerrainChunkMeshDirtyPriority(
    glm::ivec3 ground_chunk_coord, int min_y, int max_y)
{
  MarkTerrainChunkMeshDirtySeamedPriority(ground_chunk_coord, min_y, max_y,
                                          true);
}

bool UWorldMeshService::HasMissingGreedyMeshInHorizontalRadius(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 *missing_coord_out, bool *memo_hit_out) const
{
  return Cache.HasMissingGreedyMeshInHorizontalRadius(
      world, center_ground_chunk, radius_chunks, missing_coord_out,
      memo_hit_out);
}

bool UWorldMeshService::FindNearestMissingGreedyMesh(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 &out_coord) const
{
  return Cache.FindNearestMissingGreedyMesh(world, center_ground_chunk,
                                            radius_chunks, out_coord);
}

void UWorldMeshService::UpdateStickyNearestHole(glm::ivec3 coord, bool alive)
{
  if (!alive)
  {
    StickyNearestHoleFrames = 0;
    StickyNearestHoleCoord = glm::ivec3(0);
    return;
  }
  if (coord == StickyNearestHoleCoord)
  {
    StickyNearestHoleFrames = std::min(StickyNearestHoleFrames + 1, 1000000);
  }
  else
  {
    StickyNearestHoleCoord = coord;
    StickyNearestHoleFrames = 1;
  }
}

const MeshRebuildTickStats &UWorldMeshService::GetLastRebuildTickStats() const
{
  return Cache.GetLastRebuildTickStats();
}

void UWorldMeshService::RebuildAll(UBlockWorld &world, UBlockRegistry &registry)
{
  Cache.RebuildAll(world, registry);
}

void UWorldMeshService::RebuildDirtyChunks(UBlockWorld &world,
                                           UBlockRegistry &registry,
                                           int max_drain_per_frame,
                                           int max_schedule_per_frame)
{
  Cache.RebuildDirtyChunks(world, registry, max_drain_per_frame,
                           max_schedule_per_frame);
}

MeshRebuildTickStats UWorldMeshService::RebuildDirtyChunksWithStats(
    UBlockWorld &world, UBlockRegistry &registry, int max_drain_per_frame,
    int max_schedule_per_frame, bool force_sync, int max_sync_rebuild,
    double max_sync_ms, bool skip_gpu_consume)
{
  return Cache.RebuildDirtyChunksWithStats(
      world, registry, max_drain_per_frame, max_schedule_per_frame, force_sync,
      max_sync_rebuild, max_sync_ms, skip_gpu_consume);
}

int UWorldMeshService::ConsumeGpuApplyBacklog(UBlockWorld &world,
                                              UBlockRegistry &registry,
                                              int max_drain, int gpu_max,
                                              double gpu_budget_ms)
{
  return Cache.ConsumeGpuApplyBacklog(world, registry, max_drain, gpu_max,
                                      gpu_budget_ms);
}

UChunkMeshCache::AsyncDrainStats UWorldMeshService::DrainAsyncMeshResults(UBlockWorld &world,
                                              UBlockRegistry &registry,
                                              int max_per_frame, bool idle_progress)
{
  return Cache.DrainAsyncMeshResults(world, registry, max_per_frame, idle_progress);
}

void UWorldMeshService::RebuildChunkImmediate(const UBlockWorld &world,
                                              UBlockRegistry &registry,
                                              glm::ivec3 chunk_coord)
{
  Cache.RebuildChunkImmediate(world, registry, chunk_coord);
}

void UWorldMeshService::InvalidateEditMeshNeighborhood(
    const std::vector<glm::ivec3> &block_positions, PhysicsEditInvalidations *batch)
{
  const auto chunks = CollectEditRemeshChunkCoords(block_positions, true, false);
  for (const glm::ivec3 &chunk_coord : chunks)
  {
    if (!batch || batch->NeedsInvalidation(chunk_coord))
      Cache.InvalidateInFlightMeshBuild(chunk_coord, MeshRevisionBumpReason::InvalidateEditNeighborhood);
  }
}

void UWorldMeshService::ResetImmediateMeshStats()
{
  Cache.ResetImmediateMeshStats();
}

void UWorldMeshService::BeginHoleQueryFrame(glm::ivec3 focus_ground_chunk)
{
  Cache.BeginHoleQueryFrame(focus_ground_chunk);
}

void UWorldMeshService::SetPendingLightFocusPressure(int n)
{
  Cache.SetPendingLightFocusPressure(n);
}

void UWorldMeshService::SetVisibleBlackNoTicketPressure(int n)
{
  Cache.SetVisibleBlackNoTicketPressure(n);
}

void UWorldMeshService::SetVisibleBlackFocusPressure(int n)
{
  Cache.SetVisibleBlackFocusPressure(n);
}

void UWorldMeshService::SetEnterFovLitPressure(bool v)
{
  Cache.SetEnterFovLitPressure(v);
}

void UWorldMeshService::SetColumnLoadedNoMeshPressure(int n)
{
  Cache.SetColumnLoadedNoMeshPressure(n);
}

void UWorldMeshService::SetEnterUnderfeetExitBlocked(bool v)
{
  Cache.SetEnterUnderfeetExitBlocked(v);
}

void UWorldMeshService::SetFmDirtyEnqueueReserve(int n)
{
  Cache.SetFmDirtyEnqueueReserve(n);
}

void UWorldMeshService::SetFz2DeferGated(bool v) { Cache.SetFz2DeferGated(v); }

double UWorldMeshService::GetLastMeshImmediateMs() const
{
  return Cache.GetLastMeshImmediateMs();
}

int UWorldMeshService::GetLastMeshImmediateCount() const
{
  return Cache.GetLastMeshImmediateCount();
}

void UWorldMeshService::WaitForAsyncMeshIdle() { Cache.WaitForAsyncMeshIdle(); }

bool UWorldMeshService::WaitForAsyncMeshIdleFor(
    const std::chrono::milliseconds timeout)
{
  return Cache.WaitForAsyncMeshIdleFor(timeout);
}

void UWorldMeshService::CancelAsyncMeshWork() { Cache.CancelAsyncMeshWork(); }

void UWorldMeshService::CancelAsyncInFlightKeepDirty()
{
  Cache.CancelAsyncInFlightKeepDirty();
}

void UWorldMeshService::CancelAsyncInFlightKeepDirty(
    glm::ivec3 focus_ground_chunk, int keep_horiz_lease)
{
  Cache.CancelAsyncInFlightKeepDirty(focus_ground_chunk, keep_horiz_lease);
}

void UWorldMeshService::CancelInFlightOutsideHorizontalRadius(
    glm::ivec3 focus_ground_chunk, int radius_chunks, int keep_horiz_lease)
{
  Cache.CancelInFlightOutsideHorizontalRadius(focus_ground_chunk, radius_chunks,
                                              keep_horiz_lease);
}

bool UWorldMeshService::HasPendingDirty() const
{
  return Cache.HasPendingDirty();
}

bool UWorldMeshService::HasDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                       int radius_chunks) const
{
  return Cache.HasDirtyWithinHorizontalRadius(center_chunk, radius_chunks);
}

int UWorldMeshService::CountDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                        int radius_chunks) const
{
  return Cache.CountDirtyWithinHorizontalRadius(center_chunk, radius_chunks);
}

int UWorldMeshService::GetLastFocusDirtyReconcileDelta() const
{
  return Cache.GetLastFocusDirtyReconcileDelta();
}

bool UWorldMeshService::HasDirtyInColumnBand(glm::ivec2 ground_xz, int min_y,
                                             int max_y) const
{
  return Cache.HasDirtyInColumnBand(ground_xz, min_y, max_y);
}

bool UWorldMeshService::HasPendingAsyncMeshWork() const
{
  return Cache.HasPendingAsyncMeshWork();
}

bool UWorldMeshService::HasAsyncInflightInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  return Cache.HasAsyncInflightInHorizontalRadius(center_ground_chunk,
                                                  radius_chunks);
}

bool UWorldMeshService::FindFirstUndrawableAsyncMeshInHorizontalBand(
    glm::ivec3 center_ground_chunk, int radius_chunks, int min_cy, int max_cy,
    glm::ivec3 &out_coord, bool &out_completed) const
{
  return Cache.FindFirstUndrawableAsyncMeshInHorizontalBand(
      center_ground_chunk, radius_chunks, min_cy, max_cy, out_coord,
      out_completed);
}

bool UWorldMeshService::HasUnsatisfiedDirtyInHorizontalRadiusBand(
    glm::ivec3 center_chunk, int radius_chunks, int min_cy, int max_cy) const
{
  return Cache.HasUnsatisfiedDirtyInHorizontalRadiusBand(
      center_chunk, radius_chunks, min_cy, max_cy);
}

size_t UWorldMeshService::GetDirtyCount() const
{
  return Cache.GetDirtyCount();
}

void UWorldMeshService::ReserveDirtyCapacity(size_t n)
{
  Cache.ReserveDirtyCapacity(n);
}

int UWorldMeshService::MaybeDropFarthestDirty(glm::ivec3 focus_ground_chunk,
                                              size_t soft_cap,
                                              int min_keep_horiz)
{
  return Cache.MaybeDropFarthestDirty(focus_ground_chunk, soft_cap,
                                      min_keep_horiz);
}

int UWorldMeshService::GetAsyncInFlightCount() const
{
  return Cache.GetAsyncInFlightCount();
}

size_t UWorldMeshService::GetMeshCompletedSize() const
{
  return Cache.GetMeshCompletedSize();
}

size_t UWorldMeshService::GetMeshCompletedCapacity() const
{
  return Cache.GetMeshCompletedCapacity();
}

uint64_t UWorldMeshService::GetMeshCompletedDiscardedOverflow() const
{
  return Cache.GetMeshCompletedDiscardedOverflow();
}

void UWorldMeshService::SetMeshCompletedCapacity(size_t cap)
{
  Cache.SetMeshCompletedCapacity(cap);
}

uint64_t UWorldMeshService::GetMeshDiscardedLateCount() const
{
  return Cache.GetMeshDiscardedLateCount();
}

uint64_t UWorldMeshService::GetMeshDiscardedLateEpochCount() const
{
  return Cache.GetMeshDiscardedLateEpochCount();
}

uint64_t UWorldMeshService::GetMeshDiscardedLateJobMismatchCount() const
{
  return Cache.GetMeshDiscardedLateJobMismatchCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleCount() const
{
  return Cache.GetMeshApplyStaleCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleVisualCount() const
{
  return Cache.GetMeshApplyStaleVisualCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleGeomCount() const
{
  return Cache.GetMeshApplyStaleGeomCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleLightCount() const
{
  return Cache.GetMeshApplyStaleLightCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleCatalogCount() const
{
  return Cache.GetMeshApplyStaleCatalogCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleStampInvalidCount() const
{
  return Cache.GetMeshApplyStaleStampInvalidCount();
}

uint64_t UWorldMeshService::GetMeshApplyStaleRevCount() const
{
  return Cache.GetMeshApplyStaleRevCount();
}

uint64_t UWorldMeshService::GetMeshApplySupersededCount() const
{
  return Cache.GetMeshApplySupersededCount();
}

uint64_t UWorldMeshService::GetMeshApplyDropNoActiveCount() const
{
  return Cache.GetMeshApplyDropNoActiveCount();
}

uint64_t UWorldMeshService::GetMeshReplaceHoleAvoidedCount() const
{
  return Cache.GetMeshReplaceHoleAvoidedCount();
}

uint64_t UWorldMeshService::GetPubRejectLightInvalidCount() const
{
  return Cache.GetPubRejectLightInvalidCount();
}

uint64_t UWorldMeshService::GetPubRejectSourceMismatchCount() const
{
  return Cache.GetPubRejectSourceMismatchCount();
}

uint64_t UWorldMeshService::GetPubRejectOtherCount() const
{
  return Cache.GetPubRejectOtherCount();
}

uint64_t UWorldMeshService::GetPubAcceptFirstPublishCount() const
{
  return Cache.GetPubAcceptFirstPublishCount();
}

uint64_t UWorldMeshService::GetPriorLitHoldCount() const
{
  return Cache.GetPriorLitHoldCount();
}

int UWorldMeshService::GetPriorLitHoldAgeMax() const
{
  return Cache.GetPriorLitHoldAgeMax();
}

uint64_t UWorldMeshService::GetSoftDeferEmptyPublishAvoidedCount() const
{
  return Cache.GetSoftDeferEmptyPublishAvoidedCount();
}

size_t UWorldMeshService::GetPendingGpuAppliesCount() const
{
  return Cache.GetPendingGpuAppliesCount();
}

size_t UWorldMeshService::GetPendingGpuQueuedCount() const
{
  return Cache.GetPendingGpuQueuedCount();
}

size_t UWorldMeshService::GetPendingGpuKickedCount() const
{
  return Cache.GetPendingGpuKickedCount();
}

int UWorldMeshService::GetLastGpuKickN() const
{
  return Cache.GetLastGpuKickN();
}

int UWorldMeshService::GetLastGpuKickDebtForcedN() const
{
  return Cache.GetLastGpuKickDebtForcedN();
}

const std::string &UWorldMeshService::GetLastGpuKickDeferReason() const
{
  return Cache.GetLastGpuKickDeferReason();
}

int UWorldMeshService::GetLastGpuFinishN() const
{
  return Cache.GetLastGpuFinishN();
}

int UWorldMeshService::GetLastGpuFinishNotReadyN() const
{
  return Cache.GetLastGpuFinishNotReadyN();
}

int UWorldMeshService::CountPendingGpuAppliesInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  return Cache.CountPendingGpuAppliesInHorizontalRadius(center_ground_chunk,
                                                        radius_chunks);
}

int UWorldMeshService::DrainPendingGpuMeshes(UBlockWorld &world,
                                             UBlockRegistry &registry,
                                             int max_count, double budget_ms)
{
  return Cache.DrainPendingGpuMeshes(world, registry, max_count, budget_ms);
}

double UWorldMeshService::GetLastFlatRebuildMs() const
{
  return Cache.GetLastFlatRebuildMs();
}

double UWorldMeshService::GetLastMeshSyncMs() const
{
  return Cache.GetLastMeshSyncMs();
}

double UWorldMeshService::GetLastMeshSnapshotMs() const
{
  return Cache.GetLastMeshSnapshotMs();
}

double UWorldMeshService::GetLastMeshDirtyTickMs() const
{
  return Cache.GetLastMeshDirtyTickMs();
}

double UWorldMeshService::GetLastMeshDirtyPrePruneMs() const
{
  return Cache.GetLastMeshDirtyPrePruneMs();
}

double UWorldMeshService::GetLastMeshDirtyPruneMs() const
{
  return Cache.GetLastMeshDirtyPruneMs();
}

int UWorldMeshService::GetLastMeshDirtyPruneN() const
{
  return Cache.GetLastMeshDirtyPruneN();
}

double UWorldMeshService::GetLastMeshDirtySortMs() const
{
  return Cache.GetLastMeshDirtySortMs();
}

double UWorldMeshService::GetLastMeshDirtyDrainMs() const
{
  return Cache.GetLastMeshDirtyDrainMs();
}

int UWorldMeshService::GetLastMeshDirtyDrainN() const
{
  return Cache.GetLastMeshDirtyDrainN();
}

double UWorldMeshService::GetLastMeshDirtyScheduleMs() const
{
  return Cache.GetLastMeshDirtyScheduleMs();
}

int UWorldMeshService::GetLastMeshDirtyScheduleOkN() const
{
  return Cache.GetLastMeshDirtyScheduleOkN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleOkFmN() const
{
  return Cache.GetLastMeshDirtyScheduleOkFmN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleOkRemeshN() const
{
  return Cache.GetLastMeshDirtyScheduleOkRemeshN();
}

int UWorldMeshService::GetLastFirstMeshScheduleEffectiveCap() const
{
  return Cache.GetLastFirstMeshScheduleEffectiveCap();
}

int UWorldMeshService::GetLastScheduleLaneStarveReason() const
{
  return Cache.GetLastScheduleLaneStarveReason();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipPipelineN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipPipelineN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipSnapshotN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipSnapshotN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipSoftDeferN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipSoftDeferN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipLockedN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipLockedN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipOrphanN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipOrphanN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipRemeshStarveN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipRemeshStarveN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipOtherN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipOtherN();
}

int UWorldMeshService::GetLastMeshDirtyScheduleSkipOutsideFocusFmN() const
{
  return Cache.GetLastMeshDirtyScheduleSkipOutsideFocusFmN();
}

int UWorldMeshService::GetLastFmConsumerStarvedActive() const
{
  return Cache.GetLastFmConsumerStarvedActive();
}

uint64_t UWorldMeshService::GetFreeChunkLiveN() const
{
  return Cache.GetFreeChunkLiveN();
}

double UWorldMeshService::GetLastMeshDirtyGpuMs() const
{
  return Cache.GetLastMeshDirtyGpuMs();
}

int UWorldMeshService::GetLastMeshDirtyGpuN() const
{
  return Cache.GetLastMeshDirtyGpuN();
}

double UWorldMeshService::GetLastMeshDirtySyncMs() const
{
  return Cache.GetLastMeshDirtySyncMs();
}

int UWorldMeshService::GetLastMeshDirtySyncN() const
{
  return Cache.GetLastMeshDirtySyncN();
}

double UWorldMeshService::GetLastMeshGpuKickMs() const
{
  return Cache.GetLastMeshGpuKickMs();
}

double UWorldMeshService::GetLastMeshGpuFinishMs() const
{
  return Cache.GetLastMeshGpuFinishMs();
}

double UWorldMeshService::GetLastMeshAsyncDrainMs() const
{
  return Cache.GetLastMeshAsyncDrainMs();
}

int UWorldMeshService::GetLastMeshCaptureStoreHitN() const
{
  return Cache.GetLastMeshCaptureStoreHitN();
}

int UWorldMeshService::GetLastMeshCaptureStoreMissN() const
{
  return Cache.GetLastMeshCaptureStoreMissN();
}

int UWorldMeshService::GetLastMeshPendingCaptureN() const
{
  return Cache.GetLastMeshPendingCaptureN();
}

int UWorldMeshService::GetLastMeshScheduleRetryAfterCaptureN() const
{
  return Cache.GetLastMeshScheduleRetryAfterCaptureN();
}

void UWorldMeshService::ResetFrameCaptureRetryTelemetry()
{
  Cache.ResetFrameCaptureRetryTelemetry();
}

int UWorldMeshService::GetLastMeshWorkerInflightN() const
{
  return Cache.GetLastMeshWorkerInflightN();
}

int UWorldMeshService::GetLastMeshPendingCaptureReadyN() const
{
  return Cache.GetLastMeshPendingCaptureReadyN();
}

int UWorldMeshService::GetLastMeshPendingCaptureStaleN() const
{
  return Cache.GetLastMeshPendingCaptureStaleN();
}

int UWorldMeshService::GetLastMeshPendingCaptureMaxAge() const
{
  return Cache.GetLastMeshPendingCaptureMaxAge();
}

int UWorldMeshService::GetPendingCaptureCount() const
{
  return Cache.GetPendingCaptureCount();
}

int UWorldMeshService::GetLastMeshDegradedCaptureN() const
{
  return Cache.GetLastMeshDegradedCaptureN();
}

int UWorldMeshService::GetLastDirtyTouchN() const
{
  return Cache.GetLastDirtyTouchN();
}

int UWorldMeshService::GetLastDirtyRevisitSameN() const
{
  return Cache.GetLastDirtyRevisitSameN();
}

int UWorldMeshService::GetLastDirtyFmN() const
{
  return Cache.GetLastDirtyFmN();
}

int UWorldMeshService::GetLiveDirtyFirstMeshCount() const
{
  return Cache.GetLiveDirtyFirstMeshCount();
}

int UWorldMeshService::GetLastDirtyRemeshN() const
{
  return Cache.GetLastDirtyRemeshN();
}

size_t UWorldMeshService::GetGreedyCacheSize() const
{
  return Cache.GetGreedyCacheSize();
}

bool UWorldMeshService::HasGreedyMesh(glm::ivec3 chunk_coord) const
{
  return Cache.HasGreedyMesh(chunk_coord);
}

bool UWorldMeshService::HasDrawableGreedyMesh(glm::ivec3 chunk_coord) const
{
  return Cache.HasDrawableGreedyMesh(chunk_coord);
}

bool UWorldMeshService::HasActiveBoundaryOverlay(glm::ivec3 chunk_coord) const
{
  return Cache.HasActiveBoundaryOverlay(chunk_coord);
}

bool UWorldMeshService::HasActiveBoundaryOverlayFace(glm::ivec3 chunk_coord,
                                                     int face) const
{
  return Cache.HasActiveBoundaryOverlayFace(chunk_coord, face);
}

bool UWorldMeshService::HasMeshSatisfyingColumnReady(
    glm::ivec3 chunk_coord) const
{
  return Cache.HasMeshSatisfyingColumnReady(chunk_coord);
}

bool UWorldMeshService::HasGeometryPublicationDebt(glm::ivec3 chunk_coord,
                                                   uint64_t incarnation) const
{
  const ChunkRenderDemandRecord *demand =
      Cache.GetRenderDemandStore().Find(chunk_coord);
  if (!demand || incarnation == 0 || demand->incarnation != incarnation)
  {
    return false;
  }
  const MeshPublishRevs published = Cache.GetMeshPublishRevs(chunk_coord);
  return demand->desired_geom_rev > published.geom_rev ||
         demand->desired_coverage_gen > demand->published_coverage_gen ||
         demand->face_debt_mask != 0 || demand->retained_awaiting_successor;
}

bool UWorldMeshService::HasScreenRayRepairableGeometryDebt(
    glm::ivec3 chunk_coord, uint64_t incarnation) const
{
  const ChunkRenderDemandRecord *demand =
      Cache.GetRenderDemandStore().Find(chunk_coord);
  if (!demand || incarnation == 0 || demand->incarnation != incarnation)
  {
    return false;
  }
  const MeshPublishRevs published = Cache.GetMeshPublishRevs(chunk_coord);
  if (demand->desired_geom_rev > published.geom_rev)
  {
    return true;
  }
  // Face debt has its own bounded owner. In particular, an active boundary
  // overlay is a valid published fallback while its neighbor is unavailable;
  // treating it as stale geometry causes the screen-ray path to re-dirty the
  // same already-drawable slice after every publication.
  if (demand->face_debt_mask != 0)
  {
    return false;
  }
  return demand->desired_coverage_gen > demand->published_coverage_gen ||
         demand->retained_awaiting_successor;
}

size_t UWorldMeshService::GetSoftDeferHeldCount() const
{
  return Cache.GetSoftDeferHeldCount();
}

bool UWorldMeshService::IsSoftDeferHeld(glm::ivec3 chunk_coord) const
{
  return Cache.IsSoftDeferHeld(chunk_coord);
}

bool UWorldMeshService::HasSoftDeferHeldInColumn(glm::ivec2 ground_xz) const
{
  return Cache.HasSoftDeferHeldInColumn(ground_xz);
}

bool UWorldMeshService::IsGpuExtractInFlight(glm::ivec3 chunk_coord) const
{
  return Cache.IsGpuExtractInFlight(chunk_coord);
}

bool UWorldMeshService::IsPendingGpuApply(glm::ivec3 chunk_coord) const
{
  return Cache.IsPendingGpuApply(chunk_coord);
}

void UWorldMeshService::SetWitnessSwapGrace(glm::ivec2 prior_xz, int frames)
{
  Cache.SetWitnessSwapGrace(prior_xz, frames);
}

void UWorldMeshService::TickWitnessSwapGrace() { Cache.TickWitnessSwapGrace(); }

bool UWorldMeshService::IsPendingGpuQueued(glm::ivec3 chunk_coord) const
{
  return Cache.IsPendingGpuQueued(chunk_coord);
}

bool UWorldMeshService::IsPendingGpuKickedOrDispatched(
    glm::ivec3 chunk_coord) const
{
  return Cache.IsPendingGpuKickedOrDispatched(chunk_coord);
}

bool UWorldMeshService::PreferKickPendingGpuQueued(glm::ivec3 chunk_coord)
{
  return Cache.PreferKickPendingGpuQueued(chunk_coord);
}

bool UWorldMeshService::DropQueuedPendingGpuApply(glm::ivec3 chunk_coord)
{
  return Cache.DropQueuedPendingGpuApply(chunk_coord);
}

bool UWorldMeshService::ChunkHasStaleDarkFaces(glm::ivec3 chunk_coord,
                                               const UBlockWorld &world) const
{
  return Cache.ChunkHasStaleDarkFaces(chunk_coord, world);
}

void UWorldMeshService::FillLitApplyMeshProbe(
    glm::ivec3 chunk_coord, UChunkMeshCache::LitApplyMeshProbe &out) const
{
  Cache.FillLitApplyMeshProbe(chunk_coord, out);
}

bool UWorldMeshService::ChunkHasLitDrawableFace(glm::ivec3 chunk_coord) const
{
  return Cache.ChunkHasLitDrawableFace(chunk_coord);
}

bool UWorldMeshService::IsChunkMeshDirty(glm::ivec3 chunk_coord) const
{
  return Cache.IsChunkMeshDirty(chunk_coord);
}

uint64_t UWorldMeshService::GetChunkMeshRevision(glm::ivec3 chunk_coord) const
{
  return Cache.GetChunkMeshRevision(chunk_coord);
}

bool UWorldMeshService::HasInflightMeshBuild(glm::ivec3 chunk_coord) const
{
  return Cache.HasInflightMeshBuild(chunk_coord);
}

uint64_t
UWorldMeshService::GetInflightSourceRevision(glm::ivec3 chunk_coord) const
{
  return Cache.GetInflightSourceRevision(chunk_coord);
}

uint64_t UWorldMeshService::GetMeshRevision() const
{
  return Cache.GetMeshRevision();
}

uint64_t UWorldMeshService::GetCullRevision() const
{
  return Cache.GetCullRevision();
}

size_t UWorldMeshService::GetGreedyVertexCount() const
{
  return Cache.GetGreedyVertexCount();
}

size_t UWorldMeshService::GetInstanceCount() const
{
  return Cache.GetInstanceCount();
}

void UWorldMeshService::UpdateVisibleInstances(const Frustum &frustum,
                                               const glm::mat4 &view_proj,
                                               const glm::vec3 &camera_pos)
{
  Cache.UpdateVisibleInstances(frustum, view_proj, camera_pos);
}

void UWorldMeshService::WarmupVisibleListFromViewProj(
    const glm::mat4 &view_proj, const glm::vec3 &camera_pos)
{
  UpdateVisibleInstances(Frustum::FromViewProjection(view_proj), view_proj,
                         camera_pos);
}

const std::vector<FaceInstance> &UWorldMeshService::PrepareFaceInstances(
    UBlockWorld &world, UBlockRegistry &registry,
    const std::shared_ptr<IUWorldCameraView> &camera, int max_drain_per_frame,
    int max_schedule_per_frame)
{
  (void)world;
  (void)registry;
  (void)max_drain_per_frame;
  (void)max_schedule_per_frame;
  if (camera)
  {
    const glm::mat4 view = camera->GetViewMatrix();
    const glm::mat4 proj = camera->GetProjection();
    const glm::mat4 vp = proj * view;
    Cache.UpdateVisibleInstances(Frustum::FromViewProjection(vp), vp,
                                 camera->GetRenderPosition());
  }
  return Cache.GetFaceInstances();
}

const std::vector<GreedyMeshBatch> &UWorldMeshService::GetGreedyRenderBatches(
    UBlockWorld &world, UBlockRegistry &registry,
    const std::shared_ptr<IUWorldCameraView> &camera)
{
  PrepareFaceInstances(world, registry, camera);
  // Legacy API retained only for older call sites; prefer PrepareGreedyDraw.
  static const std::vector<GreedyMeshBatch> kEmpty;
  (void)world;
  (void)registry;
  (void)camera;
  return kEmpty;
}

UWorldMeshService::GreedyDrawSnapshot UWorldMeshService::PrepareGreedyDraw(
    UBlockWorld &world, UBlockRegistry &registry,
    const std::shared_ptr<IUWorldCameraView> &camera)
{
  PrepareFaceInstances(world, registry, camera);
  return GreedyDrawSnapshot{Cache,
                            Cache.GetGreedyOpaqueCutoutRefs(),
                            Cache.GetGreedyTransparentRefs(),
                            Cache.GetCrossBatches(),
                            Cache.GetMeshRevision(),
                            Cache.GetCullRevision()};
}

const std::vector<CrossInstanceBatch> &
UWorldMeshService::GetCrossRenderBatches(
    UBlockWorld &world, UBlockRegistry &registry,
    const std::shared_ptr<IUWorldCameraView> &camera)
{
  PrepareFaceInstances(world, registry, camera);
  return Cache.GetCrossBatches();
}

void UWorldMeshService::MarkChunksContainingBlockIds(
    const UBlockWorld &block_world, const std::vector<BlockId> &block_ids)
{
  if (block_ids.empty())
  {
    MarkAllDirtyFromWorld(block_world);
    return;
  }
  std::unordered_set<BlockId> targets(block_ids.begin(), block_ids.end());
  block_world.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        bool contains_target = false;
        for (int local_y = 0; local_y < CHUNK_SIZE && !contains_target;
             ++local_y)
        {
          for (int local_z = 0; local_z < CHUNK_SIZE && !contains_target;
               ++local_z)
          {
            for (int local_x = 0; local_x < CHUNK_SIZE && !contains_target;
                 ++local_x)
            {
              if (targets.count(chunk.GetBlockLocal(
                      glm::ivec3(local_x, local_y, local_z))) != 0)
              {
                contains_target = true;
              }
            }
          }
        }
        if (contains_target)
        {
          MarkDirty(chunk.GetCoord(),
                    MeshRevisionBumpReason::BlockRegistryInvalidation);
        }
      });
}

void UWorldMeshService::MarkBlockChunkDirtyFromEdit(
    UBlockWorld &block_world, UBlockRegistry *registry, glm::ivec3 block_pos,
    std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks,
    bool sync_neighbor_chunks, bool sync_light_ring, PhysicsImmediateBatch *batch)
{
  MarkBlocksChunkDirtyBatchFromEdit(block_world, registry, {block_pos},
                                    modified_chunks, sync_neighbor_chunks,
                                    sync_light_ring, false, nullptr, batch);
}

void UWorldMeshService::MarkBlocksChunkDirtyBatchFromEdit(
    UBlockWorld &block_world, UBlockRegistry *registry,
    const std::vector<glm::ivec3> &block_positions,
    std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks,
    bool sync_neighbor_chunks, bool sync_light_ring, bool collect_break_diag,
    PhysicsTelemetry *break_tele, PhysicsImmediateBatch *batch)
{
  if (block_positions.empty())
  {
    return;
  }

  // Persist the sections containing edits. Neighbor faces and the light
  // ring may require new meshes even when their terrain is not resident.
  for (const glm::ivec3 block_pos : block_positions)
    modified_chunks.insert(UChunkManager::WorldToChunk(block_pos));

  for (const glm::ivec3 block_pos : block_positions)
    NotifyFluidSurfaceDirtyAtBlock(block_world, registry, block_pos);

  EditMeshRemeshInput policy_in;
  policy_in.BlockPositions = block_positions;
  policy_in.SyncNeighborChunks = sync_neighbor_chunks;
  policy_in.SyncLightRing = sync_light_ring;
  policy_in.HasRegistry = registry != nullptr;
  const RenderSettings &render = Cache.GetRenderSettings();
  policy_in.AsyncMeshing = render.AsyncMeshing;
  policy_in.GreedyMeshing = render.GreedyMeshing;
  const bool physical_field =
      Cache.GetCaptureStore().LightInputsPolicy() ==
      MeshLightInputs::PhysicalField;
  policy_in.GeometryBoundaryDepth2 = physical_field;

  std::unordered_set<glm::ivec3, IVec3Hash> center_chunks;
  for (const glm::ivec3 &block_pos : block_positions)
  {
    center_chunks.insert(detail::EditWorldToChunk(block_pos));
  }
  auto boundary_neighbors =
      physical_field ? CollectEditGeometryBoundaryNeighborChunks(block_positions)
                     : CollectEditBoundaryNeighborChunks(block_positions);
  for (const glm::ivec3 &c : center_chunks)
  {
    boundary_neighbors.erase(c);
  }
  // Single-block edits and localized vegetation/snow cascades (block +
  // unsupported grass/flowers above) must rebuild center chunks and their
  // affected geometry-boundary neighbors atomically in the same frame. In
  // PhysicalField mode, deferring a neighbor whose BoundaryContentRevisions
  // changed blocks RefreshSurfaceLight and briefly exposes pitch-black faces.
  const size_t total_atomic = center_chunks.size() + boundary_neighbors.size();
  const bool atomic_boundary_edit =
      (!boundary_neighbors.empty() || center_chunks.size() == 2) &&
      center_chunks.size() <= 2 && total_atomic <= 6;
  policy_in.ImmediateChunkCap =
      atomic_boundary_edit ? static_cast<int>(total_atomic) : 2;
  policy_in.PreferGpuStorePatch = PreferGpuStorePatch;

  const EditMeshRemeshDecision decision = EvaluateEditMeshRemesh(policy_in);
  LastEditImmediateN = decision.ImmediateChunks.size();
  LastEditDirtyN = decision.DirtyChunks.size();
  if (break_tele)
  {
    break_tele->EditImmediateN = LastEditImmediateN;
    break_tele->EditDirtyN = LastEditDirtyN;
  }

  if (!registry)
  {
    for (const glm::ivec3 &chunk_coord : decision.DirtyChunks)
    {
      MarkDirtyPriority(chunk_coord);
    }
    return;
  }

  auto note_race_before_immediate = [&](glm::ivec3 chunk_coord)
  {
    if (collect_break_diag && break_tele && HasInflightMeshBuild(chunk_coord))
    {
      ++break_tele->BreakInflightRaceN;
    }
  };
  auto note_dark_after_immediate = [&](glm::ivec3 chunk_coord)
  {
    if (collect_break_diag && break_tele &&
        Cache.ChunkHasFullyDarkFace(chunk_coord))
    {
      ++break_tele->BreakDarkFaceN;
    }
  };

  auto is_face_adj = [&](const glm::ivec3 &chunk_coord) -> bool
  {
    for (const glm::ivec3 &c : center_chunks)
    {
      const int dx = std::abs(chunk_coord.x - c.x);
      const int dy = std::abs(chunk_coord.y - c.y);
      const int dz = std::abs(chunk_coord.z - c.z);
      if (dx + dy + dz == 1)
      {
        return true;
      }
    }
    return false;
  };

  const auto imm_budget_t0 = std::chrono::high_resolution_clock::now();
  constexpr double kEditImmediateBudgetMs = 8.0;
  const int immediate_max_hot =
      atomic_boundary_edit ? policy_in.ImmediateChunkCap : 1;
  int immediate_done = 0;
  for (const glm::ivec3 &chunk_coord : decision.ImmediateChunks)
  {
    const double spent_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - imm_budget_t0)
            .count();
    if (immediate_done >= immediate_max_hot ||
        (!atomic_boundary_edit && immediate_done > 0 &&
         spent_ms > kEditImmediateBudgetMs))
    {
      MarkDirtyPriority(chunk_coord);
      // Face Immediate demoted by P2 → DigSeam (manual 215711 side X-ray).
      if (is_face_adj(chunk_coord) || center_chunks.count(chunk_coord) == 0)
      {
        EnqueueDigSeam(chunk_coord);
      }
      continue;
    }
    const auto published = batch ? Cache.GetPublishCount(chunk_coord) : 0;
    if (batch && batch->Matches(chunk_coord, Cache.GetChunkMeshRevision(chunk_coord), published) &&
        Cache.IsPublishedMeshCurrentForInputs(chunk_coord, block_world))
    {
      // Consume the same budget slot. Each seam neighbor is checked separately.
      ++batch->reused;
      ++immediate_done;
      continue;
    }
    note_race_before_immediate(chunk_coord);
    RebuildChunkImmediate(block_world, *registry, chunk_coord);
    if (batch && Cache.GetPublishCount(chunk_coord) != published)
      batch->Record(chunk_coord, Cache.GetChunkMeshRevision(chunk_coord),
                    Cache.GetPublishCount(chunk_coord));
    note_dark_after_immediate(chunk_coord);
    ++immediate_done;
  }
  for (const glm::ivec3 &chunk_coord : decision.DirtyChunks)
  {
    MarkDirtyPriority(chunk_coord);
  }
}

void UWorldMeshService::EnqueueDigSeam(glm::ivec3 chunk_coord)
{
  DigSeam.Enqueue(chunk_coord);
}

void UWorldMeshService::TickDigSeamDrain(UBlockWorld &block_world,
                                         UBlockRegistry &registry,
                                         const PhysicsTelemetry *frame_tele)
{
  LastDigSeamRemeshN = 0;
  LastDigSeamPendingN = static_cast<int>(DigSeam.Size());
  if (DigSeam.Empty())
  {
    return;
  }
  // Never stack a second Immediate on a frame that already ran edit rebuilds.
  if (GetLastMeshImmediateCount() > 0)
  {
    return;
  }
  (void)frame_tele;

  const auto drain_t0 = std::chrono::steady_clock::now();
  constexpr int kMaxDigSeamPerFrame = 2;
  constexpr double kMaxDigSeamBudgetMs = 4.0;
  while (!DigSeam.Empty() && LastDigSeamRemeshN < kMaxDigSeamPerFrame)
  {
    if (LastDigSeamRemeshN > 0)
    {
      const double elapsed_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - drain_t0)
              .count();
      if (elapsed_ms >= kMaxDigSeamBudgetMs)
      {
        break;
      }
    }
    glm::ivec3 coord;
    if (!DigSeam.TryPop(coord))
    {
      break;
    }
    LastDigSeamPendingN = static_cast<int>(DigSeam.Size());

    // Era23 I-P1: !drawable underfeet/near is a hole — remesh Immediate, do not
    // treat SoftDefer empty as "already ok".
    RebuildChunkImmediate(block_world, registry, coord);
    ++LastDigSeamRemeshN;
  }
}

void UWorldMeshService::GetGpuAllocationCounters(size_t &freeSlots,
                                                 size_t &boundSlots,
                                                 size_t &maxSlots,
                                                 uint64_t &stagingFailures)
{
  freeSlots = boundSlots = maxSlots = 0;
  stagingFailures = 0;
  if (auto *pipeline = Cache.GetGpuMeshPipeline())
  {
    const auto &allocator = pipeline->GetAllocator();
    freeSlots = allocator.GetFreeSlotCount();
    boundSlots = allocator.GetBoundSlotCount();
    maxSlots = allocator.GetMaxSlots();
    stagingFailures = allocator.GetStagingAllocationFailureCount();
  }
}

MemberCallbackStorageSnapshot UWorldMeshService::InspectStoredDependencyCallback(bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorldMeshService*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::MeshDependency,&Cache.OnMeshDependencyAppliedFn_,self.MakeStoredUWorldMeshService0(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
