#include "Render/Mesh/ChunkMeshCache.h"
#include "Core/FrameDeadline.h"
#include "Render/Diagnostics/WestWetProgress.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Math/GridMath.h"
#include <cstdint>
#include <new>

namespace cutum
{
void UChunkMeshCache::InvalidateFluidSurfaceForChunk(glm::ivec3 chunkCoord)
{
  const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
  FluidSurfaceDirty.insert(ground);
  const bool resets = CpuFluidSurfaceBuild.Ground() == ground;
  if (auto *row = west_wet_progress::ForGround(ground))
  {
    ++row->DirtyInvalidations;
    row->DirtyResets += static_cast<unsigned>(resets);
  }
  if (resets)
  {
    CpuFluidSurfaceBuild.Reset();
  }
  FluidSurfaceCache.erase(ground);
  InvalidateFluidSurfacePackReuseEntry(ground);
}

void UChunkMeshCache::InvalidateFluidSurfaceForColumn(
    glm::ivec3 ground_chunk_coord, bool include_neighbors)
{
  ForEachHorizontalRepairColumn(ground_chunk_coord, include_neighbors,
                               [&](glm::ivec3 ground)
  {
    InvalidateFluidSurfaceForChunk(ground);
  });
}

void UChunkMeshCache::RebuildFluidSurfaceSlice(const UBlockWorld &world,
                                               UBlockRegistry &registry,
                                               glm::ivec3 groundChunkCoord,
                                               int scanHintY,
                                               bool allow_over_deadline)
{
  FluidSurfaceColumnSlice built = BuildFluidSurfaceColumnSlice(
      world, registry, groundChunkCoord, scanHintY, allow_over_deadline);
  // A39 P4: keep dirty while PreferGpu Pending incomplete — cold frame Install.
  // Never overwrite cache with an empty sentinel when deferred without a slice.
  if (!IsFluidPackPendingPreferGpuRetry(groundChunkCoord))
  {
    FluidSurfaceCache[groundChunkCoord] = std::move(built);
    FluidSurfaceDirty.erase(groundChunkCoord);
  }
}

const FluidSurfaceColumnSlice *UChunkMeshCache::GetFluidSurfaceSlice(
    const UBlockWorld &world, UBlockRegistry &registry,
    glm::ivec3 groundChunkCoord, int scanHintY)
{
  FluidSurfaceCpuBudget budget;
  const auto step = AdvanceFluidSurfaceSlice(
      world, registry, groundChunkCoord, scanHintY, budget);
  if (step.State == FluidSurfaceSliceState::Completed)
  {
    AcknowledgeFluidSurfaceStaging(groundChunkCoord);
  }
  return step.Slice;
}

FluidSurfaceSliceStep UChunkMeshCache::AdvanceFluidSurfaceSlice(
    const UBlockWorld &world, UBlockRegistry &registry,
    glm::ivec3 groundChunkCoord, int scanHintY, FluidSurfaceCpuBudget &budget,
    bool allow_over_deadline)
{
  if (PreferGpuFluidColumnScan())
  {
    CancelCpuFluidSurfaceBuild();
    (void)DrainFluidSummaryCompletionsIntoPackCache(/*max_n=*/4);
    if (FluidSurfaceDirty.count(groundChunkCoord) ||
        !FluidSurfaceCache.count(groundChunkCoord))
    {
      RebuildFluidSurfaceSlice(world, registry, groundChunkCoord, scanHintY,
                               allow_over_deadline);
    }
    if (IsFluidPackPendingPreferGpuRetry(groundChunkCoord))
    {
      return {};
    }
    const auto it = FluidSurfaceCache.find(groundChunkCoord);
    return it != FluidSurfaceCache.end()
               ? FluidSurfaceSliceStep{FluidSurfaceSliceState::Cached, &it->second}
               : FluidSurfaceSliceStep{};
  }

  const auto active = CpuFluidSurfaceBuild.Ground();
  auto *row = west_wet_progress::ForGround(groundChunkCoord);
  if (row)
    ++row->Offers;
  else if (auto *progress = west_wet_progress::Active)
    ++progress->OtherOffers;
  if (active != groundChunkCoord && !FluidSurfaceDirty.count(groundChunkCoord))
  {
    const auto it = FluidSurfaceCache.find(groundChunkCoord);
    if (it != FluidSurfaceCache.end())
    {
      if (row)
        ++row->Cached;
      return {FluidSurfaceSliceState::Cached, &it->second};
    }
  }
  if (active && *active != groundChunkCoord)
  {
    if (row)
      row->RecordBlocked(*active,CpuFluidSurfaceBuild.ScannedColumns());
    return {};
  }

  // A started cold/dirty tile owns its original scan band until it is serviced.
  // Camera movement alone does not mix its partially read source with a new band.
  if (active)
  {
    scanHintY = CpuFluidSurfaceBuild.ScanHintY();
  }
  const auto *complete = CpuFluidSurfaceBuild.Step(
      world, registry, CaptureStore.WorldEpoch(), groundChunkCoord, scanHintY,
      budget);
  if (!complete)
  {
    FluidSurfaceCache.erase(groundChunkCoord);
    return {};
  }
  try
  {
    const auto installed = FluidSurfaceCache.insert_or_assign(
        groundChunkCoord, *complete);
    // Keep the candidate and any dirty ticket until staging accepts the tile.
    if (row)
      ++row->CacheInstall;
    return {FluidSurfaceSliceState::Completed, &installed.first->second};
  }
  catch (const std::bad_alloc &)
  {
    if (row)
      ++row->CacheRefusal;
    return {};
  }
}

FluidSurfaceCpuBudget *UChunkMeshCache::GetEarlyFluidSurfaceBudget(uint64_t frameEpoch)
{
  return frameEpoch == EarlyFluidSurfaceBudgetFrame && EarlyFluidSurfaceBudget
             ? &*EarlyFluidSurfaceBudget
             : nullptr;
}

FluidSurfaceCpuBudget &UChunkMeshCache::ShareEarlyFluidSurfaceBudget(uint64_t frameEpoch)
{
  if (auto *budget = GetEarlyFluidSurfaceBudget(frameEpoch))
    return *budget;
  EarlyFluidSurfaceBudgetFrame = frameEpoch;
  return EarlyFluidSurfaceBudget.emplace();
}

int UChunkMeshCache::ResumePendingCpuFluidSurfaceScan(const UBlockWorld &world,
                                                     const UBlockRegistry &registry,
                                                     glm::vec3 renderEye,
                                                     uint64_t frameEpoch)
{
  const auto ground = CpuFluidSurfaceBuild.Ground();
  if (!ground || frameEpoch == 0 || PreferGpuFluidColumnScan() ||
      GetEarlyFluidSurfaceBudget(frameEpoch) ||
      CpuFluidSurfaceBuild.ScannedColumns() == CHUNK_SIZE * CHUNK_SIZE)
  {
    return 0;
  }
  const int64_t radius = GetRenderDistanceChunks();
  const int64_t dx = static_cast<int64_t>(ground->x) -
                     FloorDiv(WorldCoordToBlockIndex(renderEye.x), CHUNK_SIZE);
  const int64_t dz = static_cast<int64_t>(ground->z) -
                     FloorDiv(WorldCoordToBlockIndex(renderEye.z), CHUNK_SIZE);
  if (dx < -radius || dx > radius || dz < -radius || dz > radius)
  {
    return 0;
  }

  const auto &deadline = UFrameDeadline::Get();
  const double sharedRemaining = deadline.RemainingMs();
  if (deadline.BudgetMs() <= 0.0 ||
      sharedRemaining < FluidSurfaceCpuBudget::kColumnEstimateMs)
  {
    return 0;
  }

  auto &budget = ShareEarlyFluidSurfaceBudget(frameEpoch);
  auto *progress = west_wet_progress::Active;
  if (progress)
  {
    progress->EarlyGround = *ground;
    progress->EarlyCursorBefore = CpuFluidSurfaceBuild.ScannedColumns();
    progress->EarlySharedRemainingMs = sharedRemaining;
  }
  // Even a full candidate is revalidated and adopted only by the late path.
  (void)CpuFluidSurfaceBuild.Step(world, registry, CaptureStore.WorldEpoch(), *ground,
                                  CpuFluidSurfaceBuild.ScanHintY(), budget, CHUNK_SIZE);
  if (progress)
  {
    progress->EarlyCursorAfter = CpuFluidSurfaceBuild.ScannedColumns();
    progress->EarlyColumns = budget.ColumnsStarted();
  }
  return budget.ColumnsStarted();
}

void UChunkMeshCache::AcknowledgeFluidSurfaceStaging(glm::ivec3 groundChunkCoord)
{
  if (CpuFluidSurfaceBuild.Ground() == groundChunkCoord &&
      CpuFluidSurfaceBuild.ScannedColumns() == CHUNK_SIZE * CHUNK_SIZE)
  {
    FluidSurfaceDirty.erase(groundChunkCoord);
    CpuFluidSurfaceBuild.Reset();
    if (auto *row = west_wet_progress::ForGround(groundChunkCoord))
      ++row->StageAcknowledged;
  }
}

void UChunkMeshCache::CancelCpuFluidSurfaceBuild()
{
  if (const auto ground = CpuFluidSurfaceBuild.Ground())
  {
    FluidSurfaceCache.erase(*ground);
    CpuFluidSurfaceBuild.Reset();
    if (auto *row = west_wet_progress::ForGround(*ground))
      ++row->Cancellations;
  }
}

void UChunkMeshCache::PruneFluidSurfaceDirtyOutsideWindow(
    glm::ivec2 originBlock, int sizeBlocks)
{
  if (sizeBlocks <= 0 || FluidSurfaceDirty.empty())
  {
    return;
  }
  const int windowMaxX = originBlock.x + sizeBlocks;
  const int windowMaxZ = originBlock.y + sizeBlocks;
  for (auto it = FluidSurfaceDirty.begin(); it != FluidSurfaceDirty.end();)
  {
    const int chunkMinX = it->x * CHUNK_SIZE;
    const int chunkMinZ = it->z * CHUNK_SIZE;
    const bool inside = chunkMinX + CHUNK_SIZE > originBlock.x &&
                        chunkMinX < windowMaxX &&
                        chunkMinZ + CHUNK_SIZE > originBlock.y &&
                        chunkMinZ < windowMaxZ;
    if (!inside)
    {
      it = FluidSurfaceDirty.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

} // namespace cutum
