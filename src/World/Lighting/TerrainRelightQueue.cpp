#include "World/Lighting/TerrainRelightQueue.h"

#include "Core/Environment.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/Platform/Log.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/NearFovWorkPriority.h"
#include "World/Streaming/RelightCaptureQueue.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/WorldStreaming.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <queue>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cutum
{
namespace
{
// The shared FIFO holds at most the default runtime pressure budget, including
// priority work. The visible reserve below owns up to eight additional targets.
constexpr int kTerrainRelightFifoCapacity = UTerrainRelightQueue::kTerrainRelightFifoCapacity;
constexpr int kVisibleDrawGateRelightTargetLimit = UTerrainRelightQueue::kVisibleDrawGateRelightTargetLimit;
constexpr int kVisibleRelightFifoBackpressure = 16 + kVisibleDrawGateRelightTargetLimit;
constexpr auto kDeferredFarRelightAgeServiceDelay =
    std::chrono::milliseconds(1500);
constexpr auto kDeferredFarRelightAgeServiceInterval =
    std::chrono::milliseconds(250);

glm::ivec2 RelightColumnOrigin(glm::ivec2 block_xz)
{
  return glm::ivec2(FloorDiv(block_xz.x, CHUNK_SIZE),
                   FloorDiv(block_xz.y, CHUNK_SIZE)) * CHUNK_SIZE;
}

std::optional<glm::ivec2> RelightBlockOrigin(glm::ivec2 column)
{
  const int64_t x = int64_t(column.x) * CHUNK_SIZE;
  const int64_t z = int64_t(column.y) * CHUNK_SIZE;
  if (x < std::numeric_limits<int>::min() || x > std::numeric_limits<int>::max() ||
      z < std::numeric_limits<int>::min() || z > std::numeric_limits<int>::max())
    return std::nullopt;
  return glm::ivec2(static_cast<int>(x), static_cast<int>(z));
}

// The per-frame mesh census cannot distinguish a newly deferred column from
// one that was admitted and displaced again within the same frame.
void TraceMeshRelight(const UWorld *world, const UTerrainRelightMarkers &markers,
                      glm::ivec2 column, int queued, const char *event,
                      const char *reason, int distance = -1)
{
  static const bool enabled = IsEnvironmentFlagEnabled("CUBATARIUM_MESH_OWNER_TRACE");
  if (!enabled || !world || !world->GetStreamingFrameEpoch())
    return;
  const auto key = RelightBlockOrigin(column);
  const auto kind = key ? markers.VisibleKind(*key) : std::nullopt;
  const auto steady_us = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  CubatariumLogInfo("MeshOwnerRelight",
      "epoch=" + std::to_string(world->GetStreamingFrameEpoch()) +
      " steady_us=" + std::to_string(steady_us) +
      " column=" + std::to_string(column.x) + "," + std::to_string(column.y) +
      " event=" + event + " reason=" + (reason ? reason : "unknown") +
      " fifo=" + std::to_string(queued) +
      " distance=" + std::to_string(distance) +
      " first=" + std::to_string(kind == RelightBandKind::FirstMesh) +
      " draw=" + std::to_string(kind == RelightBandKind::DrawGate) +
      " pending=" + std::to_string(world->IsPendingLightBeforeMesh(column)));
}

int ColumnTopBlockY(const UWorld &world, glm::ivec2 ground_xz, int max_y)
{
  const glm::ivec3 ground(ground_xz.x, 0, ground_xz.y);
  const int top_cy =
      GetHighestNonAirChunkSlice(world.GetBlockWorld(), ground, max_y,
                                 world.GetProceduralSettings().MinHeight);
  if (top_cy == kNoTerrainChunkSlice)
  {
    return -1;
  }
  return std::min(max_y, (top_cy + 1) * CHUNK_SIZE - 1);
}

bool ColumnSurfaceBandNeedsRelight(const UWorld &world, glm::ivec2 ground_xz,
                                   int band_min, int band_max)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (!mesh.HasGreedyMesh(coord))
    {
      continue;
    }
    if (mesh.GetCache().ChunkHasFullyDarkFace(coord))
    {
      return true;
    }
  }
  return world.IsPendingLightBeforeMesh(ground_xz);
}

// Only inspect faces after checking current coverage of this exact band.
// Coarse Empty/LitReady and an absent mesh cannot certify disk light.
bool CoveredBandHasUnsettledOrStaleDarkFace(const UWorld &world,
                                            glm::ivec2 ground_xz,
                                            int band_min, int band_max)
{
  // A zero-light face is not automatically stale (caves and shaded faces are
  // common). Keep relight work while that slice is unsettled, or when the
  // current light field proves the baked dark face stale.
  const UWorldMeshService &mesh = world.GetMeshService();
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (!mesh.HasGreedyMesh(coord) ||
        !mesh.GetCache().ChunkHasFullyDarkFace(coord))
    {
      continue;
    }
    if (!world.HasCurrentChunkSliceLightSettlement(coord) ||
        mesh.GetCache().ChunkHasStaleDarkFaces(coord, world.GetBlockWorld()))
    {
      return true;
    }
  }
  return world.IsPendingLightBeforeMesh(ground_xz);
}

} // namespace

void UTerrainRelightQueue::ClearColumnLightComplete(glm::ivec2 ground_xz,
                                                    const char *reason)
{
  if (PersistenceOwner)
  {
    PersistenceOwner->ClearColumnLightComplete(ground_xz, reason);
  }
}

void UTerrainRelightQueue::EnqueueTerrainColumnRelight(int world_x, int world_z,
                                                    const bool priority,
                                                    int min_y, int max_y,
                                                    const char *producer,
                                                    UWorld *world_context)
{
  EnqueueTerrainColumnRelightImpl(world_x, world_z, priority, min_y, max_y,
                                  /*visible_admission=*/false, producer,
                                  world_context);
}

void UTerrainRelightQueue::EnqueueBoundaryDependencyRelight(UWorld &world,
                                                         int world_x,
                                                         int world_z, int min_y,
                                                         int max_y)
{
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 world_key(ground_xz.x * CHUNK_SIZE,
                             ground_xz.y * CHUNK_SIZE);
  RelightMarkers.MarkBoundary(world_key);

  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int distance = std::max(std::abs(ground_xz.x - focus.x),
                                std::abs(ground_xz.y - focus.z));
  // Direct neighbors near the active view need prompt repair. Far work still
  // uses the normal bounded FIFO/deferred path.
  const bool priority = distance <= 1;
  EnqueueTerrainColumnRelightImpl(
      world_key.x, world_key.y, priority, min_y, max_y,
      /*visible_admission=*/false, "boundary_dependency", &world);
}

void UTerrainRelightQueue::TraceDeniedRelightAdmission(
    glm::ivec2 ground_xz, int min_y, int max_y, UWorld *world_context,
    const char *producer, int fifo_n, int horiz, glm::ivec2 key, bool priority)
{
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    int loaded_slices = 0;
    int settled_slices = 0;
    int pending_slices = 0;
    int audit_min_y = -1;
    int audit_max_y = -1;
    bool band_needs_relight = false;
    std::string dark_face_cy;
    std::string unsettled_dark_face_cy;
    std::string stale_dark_face_checked_cy;
    std::string stale_dark_face_witness;
    bool pending_column = false;
    bool lit_ready = false;
    if (world_context)
    {
      pending_column = world_context->IsPendingLightBeforeMesh(ground_xz);
      lit_ready = world_context->IsColumnLitReady(
          glm::ivec3(ground_xz.x, 0, ground_xz.y));
      const int world_min_y = world_context->ProceduralTemplate.MinHeight;
      const int world_max_y = world_context->ProceduralTemplate.MaxHeight;
      audit_min_y = std::clamp(min_y, world_min_y, world_max_y);
      const int requested_max_y = max_y >= audit_min_y ? max_y : world_max_y;
      audit_max_y = std::clamp(requested_max_y, audit_min_y, world_max_y);
      const auto deferred = DeferredFarRelightColumns.find(ground_xz);
      if (deferred != DeferredFarRelightColumns.end())
      {
        const int deferred_min_y =
            std::clamp(deferred->second.y_band.x, world_min_y, world_max_y);
        const int deferred_max_y = deferred->second.y_band.y >= deferred_min_y
                                       ? std::clamp(deferred->second.y_band.y,
                                                    deferred_min_y, world_max_y)
                                       : world_max_y;
        audit_min_y = std::min(audit_min_y, deferred_min_y);
        audit_max_y = std::max(audit_max_y, deferred_max_y);
      }
      band_needs_relight =
          !world_context->HasCurrentColumnLightCoverage(ground_xz, audit_min_y, audit_max_y) ||
          CoveredBandHasUnsettledOrStaleDarkFace(*world_context, ground_xz,
                                                 audit_min_y, audit_max_y);
      const int min_cy = FloorDiv(audit_min_y, CHUNK_SIZE);
      const int max_cy = FloorDiv(audit_max_y, CHUNK_SIZE);
      const UChunkManager &chunks = world_context->BlockWorld.GetChunkManager();
      const UWorldMeshService &mesh = world_context->GetMeshService();
      for (int cy = min_cy; cy <= max_cy; ++cy)
      {
        const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
        if (chunks.GetChunk(coord))
        {
          ++loaded_slices;
          if (world_context->HasCurrentChunkSliceLightSettlement(coord))
          {
            ++settled_slices;
          }
          if (world_context->IsPendingLightBeforeMeshSlice(coord))
          {
            ++pending_slices;
          }
        }
        if (mesh.HasGreedyMesh(coord) &&
            mesh.GetCache().ChunkHasFullyDarkFace(coord))
        {
          if (!dark_face_cy.empty())
          {
            dark_face_cy += ",";
          }
          dark_face_cy += std::to_string(cy);
          if (!world_context->HasCurrentChunkSliceLightSettlement(coord))
          {
            if (!unsettled_dark_face_cy.empty())
            {
              unsettled_dark_face_cy += ",";
            }
            unsettled_dark_face_cy += std::to_string(cy);
          }
          else
          {
            if (!stale_dark_face_checked_cy.empty())
            {
              stale_dark_face_checked_cy += ",";
            }
            stale_dark_face_checked_cy += std::to_string(cy);
            UChunkMeshCache::StaleDarkWitness witness{};
            if (mesh.GetCache().ChunkHasStaleDarkFaces(
                    coord, world_context->GetBlockWorld(), &witness))
            {
              if (!stale_dark_face_witness.empty())
              {
                stale_dark_face_witness += ",";
              }
              stale_dark_face_witness +=
                  std::to_string(cy) + "@" +
                  std::to_string(witness.sampled_block.x) + "," +
                  std::to_string(witness.sampled_block.y) + "," +
                  std::to_string(witness.sampled_block.z);
            }
          }
        }
      }
    }
    CubatariumLogInfo(
        "RelightAudit",
        "relight_fifo event=deny source=" +
            std::string(producer ? producer : "unspecified") + " column=(" +
            std::to_string(ground_xz.x) + "," + std::to_string(ground_xz.y) +
            ") block_key=(" + std::to_string(key.x) + "," +
            std::to_string(key.y) + ") band=" + std::to_string(min_y) + ":" +
            std::to_string(max_y) + " priority=" + std::to_string(priority) +
            " horiz=" + std::to_string(horiz) +
            " fifo_n=" + std::to_string(fifo_n) + " priority_n=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " world_state=" + (world_context ? "available" : "unavailable") +
            " pending_column=" + std::to_string(pending_column) +
            " lit_ready=" + std::to_string(lit_ready) +
            " loaded_slices=" + std::to_string(loaded_slices) +
            " settled_slices=" + std::to_string(settled_slices) +
            " pending_slices=" + std::to_string(pending_slices) +
            " audit_band=" + std::to_string(audit_min_y) + ":" +
            std::to_string(audit_max_y) + " band_needs=" +
            std::to_string(band_needs_relight) + " dark_face_cy=" +
            (dark_face_cy.empty() ? std::string("none") : dark_face_cy) +
            " unsettled_dark_face_cy=" +
            (unsettled_dark_face_cy.empty() ? std::string("none")
                                            : unsettled_dark_face_cy) +
            " stale_dark_face_checked_cy=" +
            (stale_dark_face_checked_cy.empty() ? std::string("none")
                                                : stale_dark_face_checked_cy) +
            " stale_dark_face=" +
            (stale_dark_face_witness.empty() ? std::string("none")
                                             : stale_dark_face_witness));
  }
}

void UTerrainRelightQueue::LogQueueRequestAudit(
    glm::ivec2 ground_xz, glm::ivec2 key, bool priority, int min_y, int max_y,
    bool visible_admission, const char *producer, UWorld *world_context,
    const char *outcome) const
{
  int horiz = 0;
  if (RelightFifoTrimFocusValid)
  {
    horiz = std::max(std::abs(ground_xz.x - RelightFifoTrimFocusCx),
                     std::abs(ground_xz.y - RelightFifoTrimFocusCz));
  }
  int priority_index = -1;
  int fifo_index = -1;
  for (size_t i = 0; i < PendingTerrainColumnRelightsPriority.size(); ++i)
  {
    if (PendingTerrainColumnRelightsPriority[i] == key)
    {
      priority_index = static_cast<int>(i);
      break;
    }
  }
  for (size_t i = 0; i < PendingTerrainColumnRelights.size(); ++i)
  {
    if (PendingTerrainColumnRelights[i] == key)
    {
      fifo_index = static_cast<int>(i);
      break;
    }
  }
  const char *queue =
      priority_index >= 0 ? "priority" : (fifo_index >= 0 ? "fifo" : "none");
  const int queue_index = priority_index >= 0 ? priority_index : fifo_index;
  const auto queued_band = RelightMarkers.FindBand(key, RelightBandKind::Queued);
  const bool pending_light =
      world_context && world_context->IsPendingLightBeforeMesh(ground_xz);
  const bool lit_ready =
      world_context &&
      world_context->IsColumnLitReady(glm::ivec3(ground_xz.x, 0, ground_xz.y));
  CubatariumLogInfo(
      "RelightAudit",
      "relight_admission event=queue_request outcome=" +
          std::string(outcome ? outcome : "unspecified") +
          " source=" + std::string(producer ? producer : "unspecified") +
          " column=(" + std::to_string(ground_xz.x) + "," +
          std::to_string(ground_xz.y) + ") block_key=(" +
          std::to_string(key.x) + "," + std::to_string(key.y) +
          ") requested_band=" + std::to_string(min_y) + ":" +
          std::to_string(max_y) + " queued_band=" +
          (queued_band ? std::to_string(queued_band->x) + ":" +
                             std::to_string(queued_band->y)
                       : std::string("none")) +
          " priority=" + std::to_string(priority) +
          " visible=" + std::to_string(visible_admission) +
          " fifo_n=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
          " horiz=" + std::to_string(horiz) + " keyed=" +
          std::to_string(PendingTerrainColumnRelightKeys.count(key)) +
          " queue=" + queue + " queue_index=" + std::to_string(queue_index) +
          " deferred_far=" +
          std::to_string(DeferredFarRelightColumns.count(ground_xz)) +
          " pending=" + std::to_string(pending_light) +
          " lit_ready=" + std::to_string(lit_ready));
}

void UTerrainRelightQueue::EnqueueTerrainColumnRelightImpl(
    int world_x, int world_z, const bool priority, int min_y, int max_y,
    const bool visible_admission, const char *producer, UWorld *world_context)
{
  // Block-space key → column xz for light_complete invalidation.
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 key = ground_xz * CHUNK_SIZE;
  const bool audit_admission =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto log_queue_request = [&](const char *outcome)
  {
    if (audit_admission)
    {
      LogQueueRequestAudit(ground_xz, key, priority, min_y, max_y,
                           visible_admission, producer, world_context, outcome);
    }
  };
  // Apply the settled/no-op guard before FIFO admission, not only when the
  // queue is full. Otherwise normal-capacity producers can repeatedly capture
  // an already-lit column and create self-sustaining relight churn.
  if (!visible_admission && world_context &&
      !RelightMarkers.HasBoundary(key) &&
      PendingTerrainColumnRelightKeys.count(key) == 0)
  {
    const int world_min_y = world_context->ProceduralTemplate.MinHeight;
    const int world_max_y = world_context->ProceduralTemplate.MaxHeight;
    int no_op_min_y = std::clamp(min_y, world_min_y, world_max_y);
    const int requested_max_y = max_y >= no_op_min_y ? max_y : world_max_y;
    int no_op_max_y = std::clamp(requested_max_y, no_op_min_y, world_max_y);
    const auto deferred = DeferredFarRelightColumns.find(ground_xz);
    if (deferred != DeferredFarRelightColumns.end())
    {
      const int deferred_min_y =
          std::clamp(deferred->second.y_band.x, world_min_y, world_max_y);
      const int deferred_max_y = deferred->second.y_band.y >= deferred_min_y
                                     ? std::clamp(deferred->second.y_band.y,
                                                  deferred_min_y, world_max_y)
                                     : world_max_y;
      no_op_min_y = std::min(no_op_min_y, deferred_min_y);
      no_op_max_y = std::max(no_op_max_y, deferred_max_y);
    }

    const bool pending_light =
        world_context->IsPendingLightBeforeMesh(ground_xz);
    const bool column_lit_ready = !pending_light &&
        world_context->HasCurrentColumnLightCoverage(ground_xz, no_op_min_y, no_op_max_y);
    const bool band_needs_relight = column_lit_ready &&
        CoveredBandHasUnsettledOrStaleDarkFace(*world_context, ground_xz,
                                               no_op_min_y, no_op_max_y);
    if (ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                            band_needs_relight))
    {
      ++world_context->GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
      const bool cleared_deferred = deferred != DeferredFarRelightColumns.end();
      if (cleared_deferred)
      {
        ClearDeferredFarRelightColumn(ground_xz, "already_satisfied");
      }
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      {
        CubatariumLogInfo(
            "RelightAudit",
            "relight_admission event=noop_skip source=" +
                std::string(producer ? producer : "unspecified") + " column=(" +
                std::to_string(ground_xz.x) + "," +
                std::to_string(ground_xz.y) +
                ") band=" + std::to_string(no_op_min_y) + ":" +
                std::to_string(no_op_max_y) +
                " pending=" + std::to_string(pending_light) +
                " lit_ready=" + std::to_string(column_lit_ready) +
                " band_needs=" + std::to_string(band_needs_relight) +
                " cleared_deferred=" + std::to_string(cleared_deferred));
      }
      return;
    }
  }
  // Phase 5.7R5: unified FIFO admit — new enqueues outside nh≤1 blocked under
  // BP. Already-keyed columns may still Promote (drain-owner / pin repair).
  const bool is_pin = ShouldProtectRelightFifoPinKey(
      ground_xz.x, ground_xz.y, RelightFifoPinValid, RelightFifoPinCx,
      RelightFifoPinCz);
  const bool force_priority =
      priority || ShouldForcePinColumnPriority(is_pin, RelightEnqueueMissHoriz_,
                                               RelightEnqueueWitnessHoldN_);
  if (PendingTerrainColumnRelightKeys.count(key) == 0)
  {
    const int fifo_n = static_cast<int>(PendingTerrainColumnRelightKeys.size());
    int horiz = 0;
    if (RelightFifoTrimFocusValid)
    {
      horiz = std::max(std::abs(ground_xz.x - RelightFifoTrimFocusCx),
                       std::abs(ground_xz.y - RelightFifoTrimFocusCz));
    }
    const bool fifo_backpressured =
        !ShouldAdmitRelightFifoEnqueue(fifo_n, horiz);
    const bool saturated_pin = is_pin && force_priority &&
        fifo_n >= kTerrainRelightFifoCapacity;
    if (!visible_admission && fifo_backpressured && !saturated_pin)
    {
      // A prior denial already retained this exact work in DeferredFar. While
      // the same pressure rule still blocks it, repeated producers must merge
      // their coverage into that durable owner instead of re-running the
      // denial path every frame. DeferredFar is serviced before producers on
      // the next capture tick; visible admissions bypass this coalescing path.
      const auto deferred_owner = DeferredFarRelightColumns.find(ground_xz);
      if (deferred_owner != DeferredFarRelightColumns.end())
      {
        // DeferredFar is only an in-memory retry owner. If the process exits
        // before it is serviced, disk must not claim this column's light is
        // complete and let a later load trust a stale lightmap.
        ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
        DeferFarRelightColumn(ground_xz, min_y, max_y, priority,
                              "deferred_owner_backpressure");
        if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
        {
          const auto merged = DeferredFarRelightColumns.find(ground_xz);
          const glm::ivec2 band = merged != DeferredFarRelightColumns.end()
                                      ? merged->second.y_band
                                      : glm::ivec2(min_y, max_y);
          CubatariumLogInfo(
              "RelightAudit",
              "relight_admission event=deferred_owner_skip source=" +
                  std::string(producer ? producer : "unspecified") +
                  " column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) + ") fifo_n=" +
                  std::to_string(fifo_n) + " horiz=" + std::to_string(horiz) +
                  " band=" + std::to_string(band.x) + ":" +
                  std::to_string(band.y));
        }
        return;
      }

      // A reserved first mesh already owns its complete Y interval. Promotion
      // merges that interval into the FIFO, and expiry or displacement moves
      // it to DeferredFar. Repeated producers must not create another owner
      // between visible retries. Keep boundary and draw-gate work independent.
      if (const auto visible = DeferredVisibleDrawGateRelightYBands.find(key);
          visible != DeferredVisibleDrawGateRelightYBands.end() &&
          !is_pin && min_y <= max_y && visible->second.x <= min_y &&
          visible->second.y >= max_y && !RelightMarkers.HasBoundary(key) &&
          RelightMarkers.FindBand(key, RelightBandKind::FirstMesh) &&
          !RelightMarkers.FindBand(key, RelightBandKind::DrawGate))
      {
        ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
        log_queue_request("covered_by_visible_first_mesh");
        return;
      }

      TraceDeniedRelightAdmission(ground_xz, min_y, max_y, world_context,
                                  producer, fifo_n, horiz, key, priority);
      // A FIFO admission denial is backpressure, not completion. Keep the
      // exact column/band in DeferredFar so PendingLight cannot outlive every
      // executable or retryable in-memory owner.
      // The retry record itself is not persisted, so also invalidate the disk
      // light-complete bit before returning from this admission path.
      ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
      DeferFarRelightColumn(ground_xz, min_y, max_y, priority,
                            "fifo_admission_denied");
      return;
    }
    if (fifo_n >= kTerrainRelightFifoCapacity)
    {
      const bool can_replace = !visible_admission && force_priority &&
          (is_pin || (RelightFifoTrimFocusValid && horiz <= 1));
      if (!can_replace ||
          EvictFarthestTerrainRelight(
              {ground_xz.x, 0, ground_xz.y}, RelightFifoTrimProtectHoriz(),
              {}, "fifo_capacity_replacement") < 0)
      {
        ClearColumnLightComplete(ground_xz, "relight_fifo_capacity");
        DeferFarRelightColumn(ground_xz, min_y, max_y, force_priority,
                              "fifo_capacity_deferred");
        log_queue_request("fifo_capacity_deferred");
        return;
      }
    }
  }
  ClearColumnLightComplete(ground_xz, "relight_enqueued");
  if (max_y >= min_y)
  {
    auto &band = RelightMarkers.EnsureBand(key, RelightBandKind::Queued, glm::ivec2{});
    if (PendingTerrainColumnRelightKeys.count(key) == 0)
    {
      band = glm::ivec2(min_y, max_y);
    }
    else
    {
      band.x = std::min(band.x, min_y);
      band.y = std::max(band.y, max_y);
    }
  }
  if (!PendingTerrainColumnRelightKeys.insert(key).second)
  {
    // Already keyed: promote-from-far or repair Keys-without-deque ghosts.
    // Always run Promote so non-priority requeues cannot leave ghosts stuck
    // (those blocked MarkRelit forever with pending_light≈30, relight_drain≈0).
    PromoteTerrainColumnRelight(key);
    log_queue_request("coalesced");
    return;
  }
  if (force_priority)
  {
    if (is_pin)
    {
      PendingTerrainColumnRelightsPriority.insert(
          PendingTerrainColumnRelightsPriority.begin(), key);
      ++RelightFifoPriorityInsertN;
    }
    else
    {
      PendingTerrainColumnRelightsPriority.push_back(key);
    }
  }
  else
  {
    PendingTerrainColumnRelights.push_back(key);
  }
  const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
  // Bound far FIFO growth: drop oldest far entries (priority deque untouched).
  // P1: never pop the pinned miss / hold key — scan for the next victim.
  while (soft_cap > 0 &&
         static_cast<int>(PendingTerrainColumnRelights.size()) > soft_cap)
  {
    auto victim_it = PendingTerrainColumnRelights.end();
    for (auto it = PendingTerrainColumnRelights.begin();
         it != PendingTerrainColumnRelights.end(); ++it)
    {
      const int cx = FloorDiv(it->x, CHUNK_SIZE);
      const int cz = FloorDiv(it->y, CHUNK_SIZE);
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              RelightFifoTrimFocusValid, RelightFifoTrimFocusCx,
              RelightFifoTrimFocusCz))
      {
        ++RelightFifoPinSavedN;
        continue;
      }
      victim_it = it;
      break;
    }
    if (victim_it == PendingTerrainColumnRelights.end())
    {
      ++RelightFifoProtectBlockN;
      break;
    }
    const glm::ivec2 victim = *victim_it;
    PreserveRelightFifoVictimAsDeferred(victim, /*priority=*/false,
                                        "soft_cap_overflow");
    PendingTerrainColumnRelights.erase(victim_it);
    PendingTerrainColumnRelightKeys.erase(victim);
    RelightMarkers.EraseBand(victim, RelightBandKind::Queued);
    ++RelightFifoOverflowDroppedN;
  }
  log_queue_request("inserted");
}

bool UTerrainRelightQueue::EnqueueVisibleRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *out_victim_horiz, const char *producer)
{
  // Outcome: 1=normal admission, 2=no replaceable victim,
  // 3=victim replaced and target queued, 4=target failed after victim removal,
  // 5=already queued, 6=outside horizon, 7=normal admission failed,
  // 8=already in flight, 9=admitted into the bounded visible-repair reserve,
  // 10=visible-repair reserve insertion failed, 14=nearer exact target
  // replaced a farther, not-yet-promoted deferred target.
  if (outcome)
  {
    *outcome = 0;
  }
  if (out_victim_horiz)
  {
    *out_victim_horiz = -1;
  }
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 key = ground_xz * CHUNK_SIZE;
  const int horiz = std::max(std::abs(ground_xz.x - focus_ground.x),
                             std::abs(ground_xz.y - focus_ground.z));
  if (max_horiz < 0 || horiz > max_horiz)
  {
    if (outcome)
    {
      *outcome = 6;
    }
    return false;
  }

  // A visible first-mesh request may be retrying a durable far-deferred
  // relight for the same column. Transfer that band into the visible owner so
  // accepting this request cannot leave a duplicate deferred record behind.
  const auto deferred_far = DeferredFarRelightColumns.find(ground_xz);
  if (deferred_far != DeferredFarRelightColumns.end() &&
      deferred_far->second.y_band.y >= deferred_far->second.y_band.x)
  {
    min_y = std::min(min_y, deferred_far->second.y_band.x);
    max_y = std::max(max_y, deferred_far->second.y_band.y);
  }
  const auto clear_deferred_far = [&]()
  { ClearDeferredFarRelightColumn(ground_xz, "visible_relight_admitted"); };

  if (auto deferred = DeferredVisibleDrawGateRelightYBands.find(key);
      deferred != DeferredVisibleDrawGateRelightYBands.end())
  {
    deferred->second.x = std::min(deferred->second.x, min_y);
    deferred->second.y = std::max(deferred->second.y, max_y);
    clear_deferred_far();
    if (outcome)
    {
      *outcome = 9;
    }
    return true;
  }

  const auto prioritize_visible_repair = [&]()
  {
    auto remove_key = [&](std::deque<glm::ivec2> &queue)
    {
      const auto it = std::find(queue.begin(), queue.end(), key);
      if (it != queue.end())
      {
        queue.erase(it);
      }
    };
    remove_key(PendingTerrainColumnRelights);
    remove_key(PendingTerrainColumnRelightsPriority);

    // Preserve the active miss witness at the front, including when it was
    // still in the far deque. Exact renderer rejects follow it immediately,
    // ahead of generic focus work that can otherwise starve visible repair.
    const glm::ivec2 pin_key(RelightFifoPinCx * CHUNK_SIZE,
                             RelightFifoPinCz * CHUNK_SIZE);
    if (RelightFifoPinValid && pin_key == key)
    {
      PendingTerrainColumnRelightsPriority.push_front(key);
      return;
    }
    bool pin_front = false;
    if (RelightFifoPinValid && pin_key != key &&
        PendingTerrainColumnRelightKeys.count(pin_key) != 0)
    {
      auto pin_it =
          std::find(PendingTerrainColumnRelightsPriority.begin(),
                    PendingTerrainColumnRelightsPriority.end(), pin_key);
      if (pin_it == PendingTerrainColumnRelightsPriority.end())
      {
        pin_it = std::find(PendingTerrainColumnRelights.begin(),
                           PendingTerrainColumnRelights.end(), pin_key);
        if (pin_it != PendingTerrainColumnRelights.end())
        {
          PendingTerrainColumnRelights.erase(pin_it);
          PendingTerrainColumnRelightsPriority.push_front(pin_key);
          pin_front = true;
        }
      }
      else
      {
        if (pin_it != PendingTerrainColumnRelightsPriority.begin())
        {
          PendingTerrainColumnRelightsPriority.erase(pin_it);
          PendingTerrainColumnRelightsPriority.push_front(pin_key);
        }
        pin_front = true;
      }
    }

    auto insert_it = PendingTerrainColumnRelightsPriority.begin();
    if (pin_front)
    {
      ++insert_it;
    }
    PendingTerrainColumnRelightsPriority.insert(insert_it, key);
  };

  if (PendingTerrainColumnRelightKeys.count(key) != 0)
  {
    EnqueueTerrainColumnRelight(world_x, world_z, /*priority=*/true, min_y,
                                max_y, producer ? producer : __FUNCTION__);
    prioritize_visible_repair();
    clear_deferred_far();
    if (outcome)
    {
      *outcome = 5;
    }
    return true;
  }

  const int fifo_n = GetPendingTerrainColumnRelightCount();
  if (fifo_n < kTerrainRelightFifoCapacity &&
      ShouldAdmitRelightFifoEnqueue(fifo_n, horiz))
  {
    // This branch has already admitted against the caller's current focus.
    // Bypass EnqueueTerrainColumnRelight's second pressure check, which uses
    // the FIFO trim focus and can reject the same visible target while moving.
    EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true, min_y,
                                    max_y, /*visible_admission=*/true,
                                    producer);
    const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
    if (admitted)
    {
      prioritize_visible_repair();
      clear_deferred_far();
    }
    if (outcome)
    {
      *outcome = admitted ? 1 : 7;
    }
    return admitted;
  }

  const int victim_horiz = EvictFarthestTerrainRelight(
      focus_ground, horiz, protected_visible_columns, "visible_exact_replacement");
  if (victim_horiz < 0)
  {
    // Keep the existing shared-FIFO reserve first. If no safe victim exists,
    // retain a small number of exact draw-gate targets outside the shared FIFO;
    // the capture dequeue promotes these directly when it is ready to consume
    // another item. This preserves visible work without growing/churning the
    // priority deque.
    constexpr int kVisibleRelightReserve = kVisibleDrawGateRelightTargetLimit;
    if (fifo_n < kTerrainRelightFifoCapacity && ShouldAdmitRelightFifoEnqueue(
            fifo_n, horiz, kVisibleRelightFifoBackpressure))
    {
      EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true,
                                      min_y, max_y,
                                      /*visible_admission=*/true, producer);
      const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
      if (admitted)
      {
        prioritize_visible_repair();
        clear_deferred_far();
      }
      if (outcome)
      {
        *outcome = admitted ? 9 : 10;
      }
      return admitted;
    }
    if (DeferredVisibleDrawGateRelightYBands.size() <
        static_cast<size_t>(kVisibleRelightReserve))
    {
      ClearColumnLightComplete(ground_xz, "visible_relight_reserved");
      DeferredVisibleDrawGateRelightYBands.emplace(key,
                                                   glm::ivec2(min_y, max_y));
      clear_deferred_far();
      if (outcome)
      {
        *outcome = 9;
      }
      return true;
    }

    // The exact-target side lane is intentionally bounded, but retaining its
    // first eight requests forever can starve a newly visible near target.
    // Replace only an unpromoted entry and only when the incoming target is
    // strictly closer. Keep both the active miss pin and targets already
    // promoted into the shared FIFO out of the victim set.
    auto farthest_deferred = DeferredVisibleDrawGateRelightYBands.end();
    int farthest_deferred_horiz = horiz;
    for (auto it = DeferredVisibleDrawGateRelightYBands.begin();
         it != DeferredVisibleDrawGateRelightYBands.end(); ++it)
    {
      const glm::ivec2 deferred_key = it->first;
      const int deferred_cx = FloorDiv(deferred_key.x, CHUNK_SIZE);
      const int deferred_cz = FloorDiv(deferred_key.y, CHUNK_SIZE);
      if (ShouldProtectRelightFifoPinKey(deferred_cx, deferred_cz,
                                         RelightFifoPinValid, RelightFifoPinCx,
                                         RelightFifoPinCz) ||
          PendingTerrainColumnRelightKeys.count(deferred_key) != 0)
      {
        continue;
      }
      const int deferred_horiz =
          std::max(std::abs(deferred_cx - focus_ground.x),
                   std::abs(deferred_cz - focus_ground.z));
      if (deferred_horiz > farthest_deferred_horiz)
      {
        farthest_deferred = it;
        farthest_deferred_horiz = deferred_horiz;
      }
    }
    if (farthest_deferred != DeferredVisibleDrawGateRelightYBands.end())
    {
      const glm::ivec2 victim = farthest_deferred->first;
      PreserveRelightFifoVictimAsDeferred(victim, /*priority=*/true,
                                          "visible_exact_replacement");
      DeferredVisibleDrawGateRelightYBands.erase(farthest_deferred);
      RelightMarkers.EraseBand(victim, RelightBandKind::DrawGate);
      ClearColumnLightComplete(ground_xz, "visible_relight_reserved");
      DeferredVisibleDrawGateRelightYBands.emplace(key,
                                                   glm::ivec2(min_y, max_y));
      clear_deferred_far();
      if (outcome)
      {
        *outcome = 14;
      }
      return true;
    }
    if (outcome)
    {
      *outcome = 2;
    }
    return false;
  }

  TraceMeshRelight(WorldContext, RelightMarkers, ground_xz, fifo_n,
                   "replace", producer, horiz);
  if (out_victim_horiz)
  {
    *out_victim_horiz = victim_horiz;
  }
  EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true, min_y,
                                  max_y, /*visible_admission=*/true, producer);
  const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
  if (admitted)
  {
    prioritize_visible_repair();
    clear_deferred_far();
  }
  if (outcome)
  {
    *outcome = admitted ? 3 : 4;
  }
  return admitted;
}

int UTerrainRelightQueue::EvictFarthestTerrainRelight(
    glm::ivec3 focus_ground, int farther_than,
    const std::vector<glm::ivec2> &protected_columns, const char *reason)
{
  std::deque<glm::ivec2> *victim_queue = nullptr;
  std::deque<glm::ivec2>::iterator victim;
  int victim_horiz = farther_than;
  // A nearer request can take the next turn without sending a visible first
  // mesh back to DeferredFar. Only protect it while the shared FIFO reserve
  // has room. At capacity the existing nearest-first replacement still wins.
  const bool reserve_available = !RelightFifoBackpressured(
      GetPendingTerrainColumnRelightCount(), kVisibleRelightFifoBackpressure);
  const auto find_victim = [&](std::deque<glm::ivec2> &queue)
  {
    for (auto it = queue.begin(); it != queue.end(); ++it)
    {
      const glm::ivec2 column(FloorDiv(it->x, CHUNK_SIZE),
                              FloorDiv(it->y, CHUNK_SIZE));
      const int horiz = std::max(std::abs(column.x - focus_ground.x),
                                 std::abs(column.y - focus_ground.z));
      if (horiz <= victim_horiz ||
          (reserve_available && horiz <= kVisualStageLitDrawableHoriz &&
           RelightMarkers.VisibleKind(*it) == RelightBandKind::FirstMesh) ||
          ShouldProtectRelightFifoPinKey(column.x, column.y, RelightFifoPinValid,
                                        RelightFifoPinCx, RelightFifoPinCz) ||
          std::find(protected_columns.begin(), protected_columns.end(), column) !=
              protected_columns.end())
      {
        continue;
      }
      victim_queue = &queue;
      victim = it;
      victim_horiz = horiz;
    }
  };
  find_victim(PendingTerrainColumnRelights);
  find_victim(PendingTerrainColumnRelightsPriority);
  if (!victim_queue)
    return -1;

  const glm::ivec2 key = *victim;
  TraceMeshRelight(WorldContext, RelightMarkers, key / CHUNK_SIZE,
                   GetPendingTerrainColumnRelightCount(), "evict", reason, victim_horiz);
  PreserveRelightFifoVictimAsDeferred(
      key, victim_queue == &PendingTerrainColumnRelightsPriority, reason);
  victim_queue->erase(victim);
  PendingTerrainColumnRelightKeys.erase(key);
  RelightMarkers.EraseBand(key, RelightBandKind::Queued);
  ++RelightFifoOverflowDroppedN;
  return victim_horiz;
}

bool UTerrainRelightQueue::EnqueueVisibleDrawGateRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *out_victim_horiz, const char *producer)
{
  return EnqueueVisibleRelight(world_x, world_z, min_y, max_y, focus_ground,
                               max_horiz, protected_visible_columns, outcome,
                               out_victim_horiz, producer);
}

void UTerrainRelightQueue::NoteVisibleFirstMeshRelight(glm::ivec2 world_block_key,
                                                    int min_y, int max_y)
{
  if (max_y < min_y)
  {
    return;
  }
  RelightMarkers.MergeBand(RelightColumnOrigin(world_block_key), RelightBandKind::FirstMesh,
                           {min_y, max_y});
}

void UTerrainRelightQueue::ClearVisibleFirstMeshRelightIfNotQueued(
    glm::ivec2 world_block_key)
{
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  world_block_key = ground_xz * CHUNK_SIZE;
  if (!HasQueuedTerrainRelightOwner(world_block_key) &&
      DeferredFarRelightColumns.count(ground_xz) == 0)
  {
    RelightMarkers.EraseBand(world_block_key, RelightBandKind::FirstMesh);
  }
}

bool UTerrainRelightQueue::TryEnqueueTerrainColumnRelight(UWorld &world,
                                                       int world_x, int world_z,
                                                       const bool priority,
                                                       int min_y, int max_y)
{
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const int max_y_eff =
      max_y != -1 ? max_y : world.ProceduralTemplate.MaxHeight;
  const int band_min = std::clamp(min_y, world.ProceduralTemplate.MinHeight,
                                  world.ProceduralTemplate.MaxHeight);
  const int band_max = std::clamp(std::max(band_min, max_y_eff), band_min,
                                  world.ProceduralTemplate.MaxHeight);
  const bool pending_light = world.IsPendingLightBeforeMesh(ground_xz);
  const bool column_lit_ready = !pending_light &&
      world.HasCurrentColumnLightCoverage(ground_xz, band_min, band_max);
  const bool band_needs_relight = column_lit_ready &&
      CoveredBandHasUnsettledOrStaleDarkFace(world, ground_xz, band_min, band_max);
  if (ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                          band_needs_relight))
  {
    ++world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
    return false;
  }
  EnqueueTerrainColumnRelight(world_x, world_z, priority, min_y, max_y,
                              __FUNCTION__, &world);
  return true;
}

void UTerrainRelightQueue::DeferFarRelightColumn(glm::ivec2 ground_xz, int min_y,
                                              int max_y, bool priority,
                                              const char *reason)
{
  DeferredColumnAdmissions.BeforeInput(DeferredFarRelightColumns.size(),1);
  auto [it, inserted] = DeferredFarRelightColumns.try_emplace(ground_xz);
  const glm::ivec2 old_band =
      inserted ? glm::ivec2(min_y, max_y) : it->second.y_band;
  const bool old_priority = inserted ? false : it->second.priority;
  if (inserted)
  {
    it->second.y_band = glm::ivec2(min_y, max_y);
    it->second.first_deferred_at = std::chrono::steady_clock::now();
    TraceMeshRelight(WorldContext, RelightMarkers, ground_xz,
                     GetPendingTerrainColumnRelightCount(), "defer", reason);
    DeferredFarRelightRetirement.Append(it->second.retirement, ground_xz,
                                       DeferredFarRelightColumns.size());
  }
  else if (max_y >= min_y)
  {
    if (it->second.y_band.y < it->second.y_band.x)
    {
      it->second.y_band = glm::ivec2(min_y, max_y);
    }
    else
    {
      it->second.y_band.x = std::min(it->second.y_band.x, min_y);
      it->second.y_band.y = std::max(it->second.y_band.y, max_y);
    }
  }
  it->second.priority = it->second.priority || priority;

  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT") &&
      (inserted || old_band != it->second.y_band ||
       old_priority != it->second.priority))
  {
    int priority_index = -1;
    int fifo_index = -1;
    for (size_t i = 0; i < PendingTerrainColumnRelightsPriority.size(); ++i)
    {
      if (PendingTerrainColumnRelightsPriority[i] ==
          glm::ivec2(ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))
      {
        priority_index = static_cast<int>(i);
        break;
      }
    }
    for (size_t i = 0; i < PendingTerrainColumnRelights.size(); ++i)
    {
      if (PendingTerrainColumnRelights[i] ==
          glm::ivec2(ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))
      {
        fifo_index = static_cast<int>(i);
        break;
      }
    }
    const char *queue =
        priority_index >= 0 ? "priority" : (fifo_index >= 0 ? "fifo" : "none");
    const int queue_index = priority_index >= 0 ? priority_index : fifo_index;
    CubatariumLogInfo(
        "RelightAudit",
        "deferred_far owner=defer column=(" + std::to_string(ground_xz.x) +
            "," + std::to_string(ground_xz.y) +
            ") reason=" + std::string(reason ? reason : "unspecified") +
            " outcome=" + (inserted ? "insert" : "merge") +
            " band=" + std::to_string(it->second.y_band.x) + ":" +
            std::to_string(it->second.y_band.y) +
            " priority=" + std::to_string(it->second.priority) + " keyed=" +
            std::to_string(PendingTerrainColumnRelightKeys.count(glm::ivec2(
                ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))) +
            " queue=" + queue + " queue_index=" + std::to_string(queue_index) +
            " priority_n=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " fifo_n=" + std::to_string(PendingTerrainColumnRelights.size()) +
            " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()));
  }
}

void UTerrainRelightQueue::ClearDeferredFarRelightColumn(glm::ivec2 ground_xz,
                                                      const char *reason)
{
  const auto it = DeferredFarRelightColumns.find(ground_xz);
  if (it == DeferredFarRelightColumns.end())
  {
    return;
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo(
        "RelightAudit",
        "deferred_far owner=clear column=(" + std::to_string(ground_xz.x) +
            "," + std::to_string(ground_xz.y) +
            ") reason=" + std::string(reason ? reason : "unspecified") +
            " band=" + std::to_string(it->second.y_band.x) + ":" +
            std::to_string(it->second.y_band.y) + " priority=" +
            std::to_string(it->second.priority) + " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()));
  }
  TraceMeshRelight(WorldContext, RelightMarkers, ground_xz,
                   GetPendingTerrainColumnRelightCount(), "clear", reason);
  DeferredFarRelightRetirement.Forget(it->second.retirement);
  DeferredFarRelightColumns.erase(it);
  DeferredColumnAdmissions.Erased(DeferredFarRelightColumns.empty());
}

void UTerrainRelightQueue::CollectDeferredFarRelightKeys(size_t budget,
                                                     std::vector<glm::ivec2> &keys)
{
  DeferredFarRelightRetirement.Collect(std::min(budget, DeferredFarRelightColumns.size()), keys);
}

void UTerrainRelightQueue::CollectTerrainRelightMarkerKeys(size_t budget,
                                                        std::vector<glm::ivec2> &keys)
{
  RelightMarkers.CollectRetirementKeys(budget, keys);
}

std::optional<bool> UTerrainRelightQueue::QueryQueuedMetadataOwnerCell(ColumnMetadataOwnerCell cell,glm::ivec2 world_key) const noexcept
{
  switch(cell)
  {
  case ColumnMetadataOwnerCell::Fifo: return PendingTerrainColumnRelightKeys.count(world_key)!=0;
  case ColumnMetadataOwnerCell::Visible: return DeferredVisibleDrawGateRelightYBands.count(world_key)!=0; // Actual visible reservation retention guard.
  default:return std::nullopt;
  }
}

bool UTerrainRelightQueue::HasQueuedTerrainRelightOwner(glm::ivec2 world_key) const
{
  // Preserve FIFO-first short circuit. Unknown guard coverage retains work.
  for(const auto cell:{ColumnMetadataOwnerCell::Fifo,ColumnMetadataOwnerCell::Visible})
  {
    const auto owner=QueryQueuedMetadataOwnerCell(cell,world_key);
    if(!owner||*owner)return true;
  }
  return false;
}

int UTerrainRelightQueue::EraseTerrainRelightMarkers(glm::ivec2 world_key)
{
  return static_cast<int>(RelightMarkers.EraseColumn(world_key));
}

void UTerrainRelightQueue::RetireTerrainRelightMarkers(glm::ivec2 ground_xz)
{
  const auto key = RelightBlockOrigin(ground_xz);
  if (key && !HasQueuedTerrainRelightOwner(*key) && DeferredFarRelightColumns.count(ground_xz) == 0)
    EraseTerrainRelightMarkers(*key);
}

bool UTerrainRelightQueue::TryRetireDeferredFarRelightColumn(glm::ivec2 ground_xz)
{
  if (DeferredFarRelightColumns.count(ground_xz) == 0)
    return false;
  const auto world_key = RelightBlockOrigin(ground_xz);
  if (world_key && HasQueuedTerrainRelightOwner(*world_key))
    return false;

  ClearColumnLightComplete(ground_xz, "deferred_relight_left_interest");
  ClearDeferredFarRelightColumn(ground_xz, "deferred_relight_left_interest");
  if (world_key)
    EraseTerrainRelightMarkers(*world_key);
  return true;
}

void UTerrainRelightQueue::PreserveRelightFifoVictimAsDeferred(
    glm::ivec2 world_block_key, bool priority, const char *reason)
{
  int min_y = 0;
  int max_y = -1;
  const auto merge_band = [&](glm::ivec2 band)
  {
    if (band.y < band.x)
    {
      return;
    }
    if (max_y < min_y)
    {
      min_y = band.x;
      max_y = band.y;
    }
    else
    {
      min_y = std::min(min_y, band.x);
      max_y = std::max(max_y, band.y);
    }
  };
  for (const auto kind : {RelightBandKind::Queued, RelightBandKind::DrawGate, RelightBandKind::FirstMesh})
  {
    if (const auto band = RelightMarkers.FindBand(world_block_key, kind))
      merge_band(*band);
  }
  // A bounded visible-side-lane victim has no shared-FIFO band entry.
  // Capture its exact interval before the producer erases the old owner.
  if (const auto it = DeferredVisibleDrawGateRelightYBands.find(world_block_key);
      it != DeferredVisibleDrawGateRelightYBands.end())
  {
    merge_band(it->second);
  }
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  RelightDeferralReason deferral_reason = RelightDeferralReason::Other;
  if (reason && std::string_view(reason) == "soft_cap_overflow")
  {
    deferral_reason = RelightDeferralReason::SoftCapOverflow;
  }
  else if (reason && std::string_view(reason) == "visible_exact_replacement")
  {
    deferral_reason = RelightDeferralReason::VisibleExactReplacement;
  }
  else if (reason && std::string_view(reason) == "farthest_trim")
  {
    deferral_reason = RelightDeferralReason::FarthestTrim;
  }
  UJobStageTrace::NoteRelightDeferred(ground_xz.x, ground_xz.y,
                                      deferral_reason);
  DeferFarRelightColumn(ground_xz, min_y, max_y, priority, reason);
}

void UTerrainRelightQueue::CollectDeferredFarCandidates(
    glm::ivec3 focus_ground, int pin_horiz,
    std::vector<glm::ivec2> &candidates) const
{
  const size_t deferred_before = DeferredFarRelightColumns.size();
  const auto distance_to_focus = [&](glm::ivec2 column)
  {
    return std::max(std::abs(int64_t(column.x) - focus_ground.x),
                    std::abs(int64_t(column.y) - focus_ground.z));
  };
  const uint64_t diameter = 2 * uint64_t(pin_horiz) + 1;
  const uint64_t area = diameter * diameter;
  candidates.clear();
  candidates.reserve(
      static_cast<size_t>(std::min<uint64_t>(deferred_before, area)));
  if (deferred_before <= area)
  {
    for (const auto &entry : DeferredFarRelightColumns)
      if (distance_to_focus(entry.first) <= pin_horiz)
        candidates.push_back(entry.first);
  }
  else
  {
    const auto lower = [pin_horiz](int axis)
    {
      return std::max<int64_t>((std::numeric_limits<int>::min)(),
                               int64_t(axis) - pin_horiz);
    };
    const auto upper = [pin_horiz](int axis)
    {
      return std::min<int64_t>((std::numeric_limits<int>::max)(),
                               int64_t(axis) + pin_horiz);
    };
    for (int64_t x = lower(focus_ground.x); x <= upper(focus_ground.x); ++x)
      for (int64_t z = lower(focus_ground.z); z <= upper(focus_ground.z); ++z)
      {
        const glm::ivec2 column(static_cast<int>(x), static_cast<int>(z));
        if (DeferredFarRelightColumns.count(column))
          candidates.push_back(column);
      }
  }
  if (pin_horiz > RelightMissPinMaxHoriz())
  {
    std::partition(candidates.begin(), candidates.end(), [&](glm::ivec2 col)
                   { return distance_to_focus(col) <= RelightMissPinMaxHoriz(); });
  }
}

int UTerrainRelightQueue::AdmitDeferredFarRelightColumns(UWorld &world,
                                                      glm::ivec3 focus_ground,
                                                      int pin_horiz)
{
  const bool audit_admission =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  auto &last_admission_audit = LastAdmissionAudit;
  auto &last_aged_service_detail_audit = LastAgedServiceDetailAudit;
  if (DeferredFarRelightColumns.empty() || pin_horiz < 0)
  {
    world.GetPhysicsTelemetryMutable().RelightDeferredFarPendingN =
        static_cast<int>(DeferredFarRelightColumns.size());
    return 0;
  }
  const size_t deferred_before = DeferredFarRelightColumns.size();
  const int fifo_before = GetPendingTerrainColumnRelightCount();
  int admitted = 0;
  int in_range = 0;
  int fifo_blocked = 0;
  int already_queued = 0;
  int already_inflight = 0;
  int enqueue_attempts = 0;
  int enqueue_rejected = 0;
  int enqueue_trimmed = 0;
  int aged_service_admitted = 0;
  int aged_service_waiting_previous = 0;
  int nearest_horiz = -1;
  glm::ivec2 nearest_coord{};
  bool have_aged_service_candidate = false;
  glm::ivec2 aged_service_coord{};
  bool aged_service_priority = false;
  int aged_service_horiz = -1;
  auto oldest_aged_service_time = std::chrono::steady_clock::time_point::max();
  const auto admission_now = std::chrono::steady_clock::now();
  const auto distance_to_focus = [&](glm::ivec2 column)
  {
    return std::max(std::abs(int64_t(column.x) - focus_ground.x),
                    std::abs(int64_t(column.y) - focus_ground.z));
  };
  std::vector<glm::ivec2> candidates;
  CollectDeferredFarCandidates(focus_ground, pin_horiz, candidates);
  const size_t outside_range = deferred_before - candidates.size();

  const auto transfer_to_fifo = [&](glm::ivec2 column, DeferredFarRelightEntry entry)
  {
    const glm::ivec2 world_key = column * CHUNK_SIZE;
    const glm::ivec2 band = entry.y_band;
    const int dropped_before = RelightFifoOverflowDroppedN;
    ++enqueue_attempts;
    // Coalesce the deferred interval into a queued successor, even while an
    // older job is running. Column identity alone does not establish coverage.
    EnqueueTerrainColumnRelightImpl(world_key.x, world_key.y, entry.priority,
                                    band.x, band.y, /*visible_admission=*/true);
    if (!GetTerrainColumnRelightQueueInfo(world_key).in_deque)
    {
      ++enqueue_rejected;
      enqueue_trimmed += RelightFifoOverflowDroppedN > dropped_before ? 1 : 0;
      return false;
    }
    world.TryNotePendingLightBeforeMesh({column.x, 0, column.y}, band.x, band.y, __FUNCTION__);
    // A later admission can displace this key back into deferred storage.
    // Retire the transferred record now so the new deferral survives.
    ClearDeferredFarRelightColumn(column, "deferred_far_admitted");
    ++admitted;
    return true;
  };

  // Admission can add a displaced FIFO key to the map. Walk the captured
  // keys instead of advancing a map iterator across that mutation.
  for (const glm::ivec2 ground_xz : candidates)
  {
    const auto found = DeferredFarRelightColumns.find(ground_xz);
    if (found == DeferredFarRelightColumns.end())
      continue;
    const DeferredFarRelightEntry entry = found->second;
    const int horiz = static_cast<int>(distance_to_focus(ground_xz));
    if (nearest_horiz < 0 || horiz < nearest_horiz)
    {
      nearest_horiz = horiz;
      nearest_coord = ground_xz;
    }
    ++in_range;
    // A different in-flight relight may have satisfied this deferred request
    // after it was recorded. Do not re-admit stale work just because its
    // deferred owner has not yet been revisited; the capture path would later
    // discard the same band as a no-op after it had occupied queue capacity.
    const int band_min =
        std::max(world.ProceduralTemplate.MinHeight, entry.y_band.x);
    const int band_max =
        std::max(band_min, entry.y_band.y >= band_min
                               ? entry.y_band.y
                               : world.ProceduralTemplate.MaxHeight);
    const glm::ivec2 world_key = ground_xz * CHUNK_SIZE;
    const bool boundary_dependency = RelightMarkers.HasBoundary(world_key);
    const bool pending_light = world.IsPendingLightBeforeMesh(ground_xz);
    const bool column_lit_ready = !boundary_dependency && !pending_light &&
        world.HasCurrentColumnLightCoverage(ground_xz, band_min, band_max);
    const bool band_needs_relight = column_lit_ready &&
        CoveredBandHasUnsettledOrStaleDarkFace(world, ground_xz, band_min, band_max);
    if (!boundary_dependency &&
        ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                            band_needs_relight))
    {
      ++world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
      ClearDeferredFarRelightColumn(ground_xz, "already_satisfied");
      if (audit_admission)
      {
        CubatariumLogInfo(
            "RelightAudit",
            "deferred_far_skip coord=(" + std::to_string(ground_xz.x) + "," +
                std::to_string(ground_xz.y) +
                ") reason=already_satisfied band=" +
                std::to_string(entry.y_band.x) + ":" +
                std::to_string(entry.y_band.y) +
                " pending=" + std::to_string(pending_light) +
                " lit_ready=" + std::to_string(column_lit_ready) +
                " band_needs=" + std::to_string(band_needs_relight));
      }
      continue;
    }
    // Use the same live-FIFO predicate as EnqueueTerrainColumnRelightImpl.
    // The wider retry radius is a service horizon, not the
    // FIFO's tighter nh<=1 pressure admission rule.
    const int fifo_n = GetPendingTerrainColumnRelightCount();
    const bool queued_before = IsTerrainColumnRelightQueued(world_key);
    if (!queued_before && !ShouldAdmitRelightFifoEnqueue(fifo_n, horiz))
    {
      ++fifo_blocked;
      if (entry.first_deferred_at != std::chrono::steady_clock::time_point{} &&
          admission_now - entry.first_deferred_at >=
              kDeferredFarRelightAgeServiceDelay)
      {
        const bool older = !have_aged_service_candidate ||
                           entry.first_deferred_at < oldest_aged_service_time;
        const bool same_age_but_better =
            have_aged_service_candidate &&
            entry.first_deferred_at == oldest_aged_service_time &&
            (entry.priority != aged_service_priority
                 ? entry.priority
                 : (horiz < aged_service_horiz ||
                    (horiz == aged_service_horiz &&
                     (ground_xz.x < aged_service_coord.x ||
                      (ground_xz.x == aged_service_coord.x &&
                       ground_xz.y < aged_service_coord.y)))));
        if (older || same_age_but_better)
        {
          have_aged_service_candidate = true;
          aged_service_coord = ground_xz;
          aged_service_priority = entry.priority;
          aged_service_horiz = horiz;
          oldest_aged_service_time = entry.first_deferred_at;
        }
      }
      continue;
    }
    already_queued += queued_before ? 1 : 0;
    already_inflight += world.IsAsyncRelightColumnInFlight(ground_xz) ? 1 : 0;
    transfer_to_fifo(ground_xz, entry);
  }
  const int fifo_soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
  const int aged_service_fifo_limit =
      std::clamp(fifo_soft_cap, 0, kTerrainRelightFifoCapacity) * 3 / 4;
  const bool aged_service_interval_elapsed =
      LastDeferredFarAgeServiceAttemptAt ==
          std::chrono::steady_clock::time_point{} ||
      admission_now - LastDeferredFarAgeServiceAttemptAt >=
          kDeferredFarRelightAgeServiceInterval;
  const glm::ivec2 aged_service_world_key(aged_service_coord.x * CHUNK_SIZE,
                                          aged_service_coord.y * CHUNK_SIZE);
  const bool aged_service_previous_is_same =
      LastDeferredFarAgeServiceWorldKeyValid &&
      LastDeferredFarAgeServiceWorldKey == aged_service_world_key;
  const bool aged_service_previous_waiting =
      have_aged_service_candidate && LastDeferredFarAgeServiceWorldKeyValid &&
      !aged_service_previous_is_same &&
      GetTerrainColumnRelightQueueInfo(LastDeferredFarAgeServiceWorldKey)
          .in_deque;
  if (aged_service_previous_waiting)
  {
    ++aged_service_waiting_previous;
  }
  if (have_aged_service_candidate && aged_service_fifo_limit > 0 &&
      GetPendingTerrainColumnRelightCount() < aged_service_fifo_limit &&
      aged_service_interval_elapsed && !aged_service_previous_waiting)
  {
    LastDeferredFarAgeServiceAttemptAt = admission_now;
    const glm::ivec2 world_key = aged_service_world_key;
    const bool async_owned =
        world.IsAsyncRelightColumnInFlight(aged_service_coord);
    const bool queued_before = IsTerrainColumnRelightQueued(world_key);
    const int aged_service_fifo_before = GetPendingTerrainColumnRelightCount();
    const auto found = DeferredFarRelightColumns.find(aged_service_coord);
    const bool accepted = found != DeferredFarRelightColumns.end() &&
        transfer_to_fifo(aged_service_coord, found->second);
    if (accepted)
    {
      const bool pin_in_flight =
          RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                     RelightFifoPinCx, RelightFifoPinCz));
      PrioritizeTerrainColumnRelight(world_key, pin_in_flight);
      ++aged_service_admitted;
      ++world.GetPhysicsTelemetryMutable().RelightDeferredFarAgeAdmitN;
      LastDeferredFarAgeServiceWorldKey = world_key;
      LastDeferredFarAgeServiceWorldKeyValid = true;
    }
    if (audit_admission && (last_aged_service_detail_audit ==
                                std::chrono::steady_clock::time_point{} ||
                            admission_now - last_aged_service_detail_audit >=
                                kDeferredFarRelightAgeServiceInterval))
    {
      last_aged_service_detail_audit = admission_now;
      const auto queue_info = GetTerrainColumnRelightQueueInfo(world_key);
      const bool pin_valid = RelightFifoPinValid;
      const glm::ivec2 pin_coord(RelightFifoPinCx, RelightFifoPinCz);
      const bool pin_in_flight =
          pin_valid && world.IsAsyncRelightColumnInFlight(pin_coord);
      const auto age_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              admission_now - oldest_aged_service_time)
              .count();
      CubatariumLogInfo(
          "RelightAudit",
          std::string("deferred_far_age_service coord=(") +
              std::to_string(aged_service_coord.x) + "," +
              std::to_string(aged_service_coord.y) +
              ") age_ms=" + std::to_string(age_ms) + " focus=(" +
              std::to_string(focus_ground.x) + "," +
              std::to_string(focus_ground.z) +
              ") horiz=" + std::to_string(aged_service_horiz) +
              " fifo=" + std::to_string(aged_service_fifo_before) + "->" +
              std::to_string(GetPendingTerrainColumnRelightCount()) +
              " async=" + (async_owned ? "1" : "0") +
              " queued_before=" + (queued_before ? "1" : "0") +
              " accepted=" + (accepted ? "1" : "0") +
              " queue_keyed=" + (queue_info.keyed ? "1" : "0") +
              " priority=" + (queue_info.priority ? "1" : "0") +
              " queue_index=" + std::to_string(queue_info.queue_index) +
              " queue_size=" + std::to_string(queue_info.queue_size) +
              " pin_valid=" + (pin_valid ? "1" : "0") + " pin=(" +
              std::to_string(pin_coord.x) + "," + std::to_string(pin_coord.y) +
              ") pin_inflight=" + (pin_in_flight ? "1" : "0"));
    }
  }
  auto &telem = world.GetPhysicsTelemetryMutable();
  telem.RelightDeferredFarPendingN =
      static_cast<int>(DeferredFarRelightColumns.size());
  const auto audit_now = std::chrono::steady_clock::now();
  if (audit_admission &&
      (last_admission_audit == std::chrono::steady_clock::time_point{} ||
       audit_now - last_admission_audit >= std::chrono::seconds(1)))
  {
    last_admission_audit = audit_now;
    CubatariumLogInfo(
        "RelightAudit",
        std::string("deferred_far_admit focus=(") +
            std::to_string(focus_ground.x) + "," +
            std::to_string(focus_ground.z) +
            ") pending=" + std::to_string(deferred_before) + "->" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " fifo=" + std::to_string(fifo_before) + "->" +
            std::to_string(GetPendingTerrainColumnRelightCount()) +
            " pin=" + std::to_string(pin_horiz) +
            " in_range=" + std::to_string(in_range) +
            " outside=" + std::to_string(outside_range) +
            " fifo_blocked=" + std::to_string(fifo_blocked) +
            " age_service_admitted=" + std::to_string(aged_service_admitted) +
            " age_service_wait_previous=" +
            std::to_string(aged_service_waiting_previous) +
            " queued=" + std::to_string(already_queued) +
            " inflight=" + std::to_string(already_inflight) +
            " enqueue=" + std::to_string(enqueue_attempts) +
            " rejected=" + std::to_string(enqueue_rejected) +
            " trimmed=" + std::to_string(enqueue_trimmed) +
            " admitted=" + std::to_string(admitted) + " nearest=(" +
            std::to_string(nearest_coord.x) + "," +
            std::to_string(nearest_coord.y) +
            ")/h=" + std::to_string(nearest_horiz));
  }
  return admitted;
}

void UTerrainRelightQueue::SetRelightFifoPin(glm::ivec2 chunk_xz, bool valid)
{
  RelightFifoPinValid = valid;
  RelightFifoPinCx = chunk_xz.x;
  RelightFifoPinCz = chunk_xz.y;
}

int UTerrainRelightQueue::TakeRelightFifoOverflowDropped()
{
  const int n = RelightFifoOverflowDroppedN;
  RelightFifoOverflowDroppedN = 0;
  return n;
}

int UTerrainRelightQueue::TakeRelightFifoPinSaved()
{
  const int n = RelightFifoPinSavedN;
  RelightFifoPinSavedN = 0;
  return n;
}

int UTerrainRelightQueue::TakeRelightFifoPriorityInsert()
{
  const int n = RelightFifoPriorityInsertN;
  RelightFifoPriorityInsertN = 0;
  return n;
}

int UTerrainRelightQueue::TakeRelightFifoProtectBlock()
{
  const int n = RelightFifoProtectBlockN;
  RelightFifoProtectBlockN = 0;
  return n;
}

void UTerrainRelightQueue::PromoteTerrainColumnRelight(glm::ivec2 world_block_key)
{
  // Queue keys are world-block coordinates; the protected pin is a chunk
  // coordinate. Compare in one coordinate space or every non-origin column
  // is incorrectly treated as a different pinned target.
  const glm::ivec2 column(FloorDiv(world_block_key.x, CHUNK_SIZE),
                          FloorDiv(world_block_key.y, CHUNK_SIZE));
  world_block_key = column * CHUNK_SIZE;
  if (RelightFifoPinValid &&
      column != glm::ivec2(RelightFifoPinCx, RelightFifoPinCz))
  {
    ++RelightFifoProtectBlockN;
    return;
  }
  for (const glm::ivec2 &queued : PendingTerrainColumnRelightsPriority)
  {
    if (queued == world_block_key)
    {
      return;
    }
  }
  auto it = std::find(PendingTerrainColumnRelights.begin(),
                      PendingTerrainColumnRelights.end(), world_block_key);
  if (it != PendingTerrainColumnRelights.end())
  {
    PendingTerrainColumnRelights.erase(it);
    PendingTerrainColumnRelightsPriority.push_back(world_block_key);
    return;
  }
  // Keys-without-deque ghost: Drain used to re-Enqueue in-flight columns and
  // leave Keys set with no FIFO entry — pending_light then stuck forever.
  if (PendingTerrainColumnRelightKeys.count(world_block_key) != 0)
  {
    PendingTerrainColumnRelightsPriority.push_back(world_block_key);
  }
}

bool UTerrainRelightQueue::PrioritizeTerrainColumnRelight(
    glm::ivec2 world_block_key, bool pin_in_flight)
{
  world_block_key = RelightColumnOrigin(world_block_key);
  if (PendingTerrainColumnRelightKeys.count(world_block_key) == 0)
  {
    return false;
  }

  const auto erase_key = [](std::deque<glm::ivec2> &queue, glm::ivec2 key)
  {
    const auto it = std::find(queue.begin(), queue.end(), key);
    if (it != queue.end())
      queue.erase(it);
  };

  const glm::ivec2 pin_key(RelightFifoPinCx * CHUNK_SIZE,
                           RelightFifoPinCz * CHUNK_SIZE);
  const bool target_is_pin = RelightFifoPinValid && pin_key == world_block_key;
  const bool pin_queued = RelightFifoPinValid && !pin_in_flight &&
                          !target_is_pin &&
                          PendingTerrainColumnRelightKeys.count(pin_key) != 0;
  if (pin_queued)
  {
    // Move the witness itself. Removing the target here instead would leave
    // an extra copy of the pin in the FIFO on every promotion.
    erase_key(PendingTerrainColumnRelightsPriority, pin_key);
    erase_key(PendingTerrainColumnRelights, pin_key);
    PendingTerrainColumnRelightsPriority.push_front(pin_key);
  }

  erase_key(PendingTerrainColumnRelightsPriority, world_block_key);
  erase_key(PendingTerrainColumnRelights, world_block_key);
  auto insert_at = PendingTerrainColumnRelightsPriority.begin();
  if (pin_queued && !target_is_pin)
  {
    ++insert_at;
  }
  PendingTerrainColumnRelightsPriority.insert(insert_at, world_block_key);
  return true;
}

bool UTerrainRelightQueue::PrioritizeNearestTerrainColumnRelight(
    UWorld &world, glm::ivec3 focus_ground, int radius_chunks, int scan_cap,
    bool async_capture)
{
  if (radius_chunks < 0 || scan_cap <= 0)
  {
    return false;
  }
  const auto target_service_radius = [&](glm::ivec2 world_key)
  {
    return RelightMarkers.FindBand(world_key, RelightBandKind::FirstMesh)
               ? std::max(radius_chunks,
                          kVisualStageFirstMeshRelightForwardHoriz)
               : radius_chunks;
  };

  // Exact renderer rejections that could not safely enter the shared FIFO stay
  // in a bounded side lane. Promote one just-in-time, ahead of ordinary work
  // but immediately behind the active miss pin. Keep the reservation until the
  // corresponding capture is submitted.
  bool have_visible_target = false;
  bool visible_target_is_deferred = false;
  glm::ivec2 visible_target{};
  glm::ivec2 visible_band{};
  int visible_distance = radius_chunks + 1;
  const bool fifo_full = GetPendingTerrainColumnRelightCount() >= kTerrainRelightFifoCapacity;
  std::vector<glm::ivec2> expired_visible;
  for (const auto &entry : DeferredVisibleDrawGateRelightYBands)
  {
    const glm::ivec2 world_key = entry.first;
    const glm::ivec2 column(FloorDiv(world_key.x, CHUNK_SIZE),
                            FloorDiv(world_key.y, CHUNK_SIZE));
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    const int service_radius = target_service_radius(world_key);
    const bool already_queued =
        PendingTerrainColumnRelightKeys.count(world_key) != 0;
    if (!already_queued && distance > service_radius)
    {
      DeferFarRelightColumn(column, entry.second.x, entry.second.y,
                            /*priority=*/true, "visible_gate_expired");
      RelightMarkers.EraseBand(world_key, RelightBandKind::DrawGate);
      expired_visible.push_back(world_key);
      continue;
    }
    if (distance > service_radius || world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    if (!already_queued && fifo_full &&
        !HasTerrainRelightCaptureInput(world, column, async_capture))
    {
      continue;
    }
    if (!have_visible_target || distance < visible_distance ||
        (distance == visible_distance &&
         (world_key.x < visible_target.x ||
          (world_key.x == visible_target.x && world_key.y < visible_target.y))))
    {
      have_visible_target = true;
      visible_target_is_deferred = true;
      visible_target = world_key;
      visible_band = entry.second;
      visible_distance = distance;
    }
  }
  for (const glm::ivec2 &world_key : expired_visible)
  {
    DeferredVisibleDrawGateRelightYBands.erase(world_key);
  }

  // Visible repair for admitted columns can only select live FIFO keys.
  // The separate reserve above supplies candidates still waiting for a slot.
  for (const glm::ivec2 world_key : PendingTerrainColumnRelightKeys)
  {
    const auto visible_kind = RelightMarkers.VisibleKind(world_key);
    if (!visible_kind)
    {
      continue;
    }
    const glm::ivec2 column(FloorDiv(world_key.x, CHUNK_SIZE),
                            FloorDiv(world_key.y, CHUNK_SIZE));
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    const int service_radius = *visible_kind == RelightBandKind::FirstMesh
        ? std::max(radius_chunks, kVisualStageFirstMeshRelightForwardHoriz) : radius_chunks;
    if (distance > service_radius ||
        world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    if (!have_visible_target || distance < visible_distance ||
        (distance == visible_distance &&
         (world_key.x < visible_target.x ||
          (world_key.x == visible_target.x && world_key.y < visible_target.y))))
    {
      have_visible_target = true;
      visible_target_is_deferred = false;
      visible_target = world_key;
      visible_distance = distance;
    }
  }

  if (have_visible_target)
  {
    // The nearest FirstMesh can otherwise win every capture while stepping
    // through the heights of a single column. Alternate the outer part of
    // the publication ring with pending multi-section boundary repairs.
    // Preserve the near FOV, draw-gate reservations and the active miss pin.
    const auto epoch = world.GetStreamingFrameEpoch();
    if (async_capture && epoch && epoch % 2 == 0 && !visible_target_is_deferred &&
        visible_distance > kVisualStageNearFovHoriz && visible_distance <= radius_chunks &&
        !RelightMarkers.HasBoundary(visible_target) &&
        !RelightMarkers.FindBand(visible_target, RelightBandKind::DrawGate))
    {
      for (const auto key : PendingTerrainColumnRelightsPriority)
      {
        if (!RelightMarkers.HasBoundary(key) ||
            !RelightMarkers.FindBand(key, RelightBandKind::FirstMesh) ||
            RelightMarkers.FindBand(key, RelightBandKind::DrawGate))
          continue;
        const auto band = RelightMarkers.FindBand(key, RelightBandKind::Queued);
        if (!band || FloorDiv(band->x, CHUNK_SIZE) >= FloorDiv(band->y, CHUNK_SIZE))
          continue;
        const glm::ivec2 column = key / CHUNK_SIZE;
        const int distance = std::max(std::abs(column.x - focus_ground.x),
                                      std::abs(column.y - focus_ground.z));
        if (distance <= kVisualStageNearFovHoriz || distance > radius_chunks ||
            !world.IsPendingLightBeforeMesh(column) ||
            world.IsAsyncRelightColumnInFlight(column) ||
            !HasTerrainRelightCaptureInput(world, column, async_capture))
          continue;
        visible_target = key;
        TraceMeshRelight(&world, RelightMarkers, column, GetPendingTerrainColumnRelightCount(),
                         "promote", "pending_boundary", distance);
        break;
      }
    }
    if (visible_target_is_deferred &&
        PendingTerrainColumnRelightKeys.count(visible_target) == 0)
    {
      // A ready reserved target gets a slot even when the shared queue is
      // full. The displaced key keeps its band and retry age in DeferredFar.
      if (!fifo_full || EvictFarthestTerrainRelight(focus_ground, -1, {},
                                                   "visible_exact_replacement") >= 0)
      {
        const glm::ivec2 column(FloorDiv(visible_target.x, CHUNK_SIZE),
                                FloorDiv(visible_target.y, CHUNK_SIZE));
        glm::ivec2 queued_band = visible_band;
        const auto deferred = DeferredFarRelightColumns.find(column);
        if (deferred != DeferredFarRelightColumns.end() &&
            deferred->second.y_band.y >= deferred->second.y_band.x)
        {
          queued_band.x = std::min(queued_band.x, deferred->second.y_band.x);
          queued_band.y = std::max(queued_band.y, deferred->second.y_band.y);
        }
        EnqueueTerrainColumnRelightImpl(visible_target.x, visible_target.y,
                                        /*priority=*/true, queued_band.x,
                                        queued_band.y, /*visible_admission=*/true);
        if (PendingTerrainColumnRelightKeys.count(visible_target) != 0)
        {
          ClearDeferredFarRelightColumn(column, "visible_target_admitted");
          if (!RelightMarkers.FindBand(visible_target, RelightBandKind::FirstMesh))
          {
            RelightMarkers.SetBand(visible_target, RelightBandKind::DrawGate, visible_band);
          }
        }
      }
    }
    if (PendingTerrainColumnRelightKeys.count(visible_target) != 0)
    {
      const bool pin_in_flight =
          RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                     RelightFifoPinCx, RelightFifoPinCz));
      return PrioritizeTerrainColumnRelight(visible_target, pin_in_flight);
    }
  }

  if (PendingTerrainColumnRelightsPriority.empty())
  {
    return false;
  }

  const int scan_n = std::min(
      static_cast<int>(PendingTerrainColumnRelightsPriority.size()), scan_cap);
  int best_index = -1;
  int best_distance = radius_chunks + 1;
  for (int i = 0; i < scan_n; ++i)
  {
    const glm::ivec2 key = PendingTerrainColumnRelightsPriority[i];
    const glm::ivec2 column(FloorDiv(key.x, CHUNK_SIZE),
                            FloorDiv(key.y, CHUNK_SIZE));
    if (RelightFifoPinValid &&
        column == glm::ivec2(RelightFifoPinCx, RelightFifoPinCz))
    {
      continue;
    }
    if (world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    if (distance > radius_chunks)
    {
      continue;
    }
    // Prefer nearer targets; break ties in favor of the oldest queued entry.
    if (best_index < 0 || distance < best_distance ||
        (distance == best_distance && i > best_index))
    {
      best_index = i;
      best_distance = distance;
    }
  }
  if (best_index < 0)
  {
    return false;
  }

  const glm::ivec2 target = PendingTerrainColumnRelightsPriority[best_index];
  const bool pin_in_flight =
      RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                 RelightFifoPinCx, RelightFifoPinCz));
  return PrioritizeTerrainColumnRelight(target, pin_in_flight);
}

int UTerrainRelightQueue::PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground,
                                                        int radius_chunks)
{
  if (radius_chunks < 0 || PendingTerrainColumnRelights.empty())
  {
    return 0;
  }
  int promoted = 0;
  for (auto it = PendingTerrainColumnRelights.begin();
       it != PendingTerrainColumnRelights.end();)
  {
    // Keys are block-space column origins (world_x, world_z).
    const int cx = FloorDiv(it->x, CHUNK_SIZE);
    const int cz = FloorDiv(it->y, CHUNK_SIZE);
    const int dist =
        std::max(std::abs(cx - focus_ground.x), std::abs(cz - focus_ground.z));
    if (dist > radius_chunks)
    {
      ++it;
      continue;
    }
    PendingTerrainColumnRelightsPriority.push_back(*it);
    it = PendingTerrainColumnRelights.erase(it);
    ++promoted;
  }
  return promoted;
}

struct UTerrainRelightQueue::DrainContext
{
  bool AuditRelight{false};
  int MaxY{0};
  glm::ivec3 FocusBlock{0};
  int SurfaceBandMin{0};
  int SurfaceBandMax{0};
  bool AsyncBg{false};
  glm::ivec3 FocusChunk{0};
  int RelightRetentionRadius{0};
  glm::ivec3 FocusHoriz{0};
  int FocusRadius{0};
  int PendingLightFocusN{0};
  int NearFovPendingLightN{0};
  bool FocusPendingHigh{false};
  bool FocusPendingMid{false};
  bool VisualHoles{false};
  bool IdleRecovery{false};
  bool EnterFovLit{false};
  int VbNoTicketN{0};
  int VbFocusN{0};
  int MaxInflight{0};
  bool Moving{false};
  bool HoldNh2{false};
  bool DrawGateTargetPinned{false};
  double CaptureDrainBudgetMs{0.0};
  double CaptureHotSkipMs{0.0};
  double FrameMsSoFar{0.0};
  int BgCap{0};
  int BandCy{0};
  std::chrono::high_resolution_clock::time_point DrainLoopT0{};
};

struct UTerrainRelightQueue::ColumnDrainSelection
{
  glm::ivec2 Col{0};
  glm::ivec2 GroundXz{0};
  glm::ivec2 QueuedBand{0};
  bool QueuedBandDefined{false};
  bool ExactDrawGateBand{false};
  bool ExactFirstMeshBand{false};
  bool ExactBoundaryDependencyBand{false};
  bool SurfaceBandAdjusted{false};
  bool HasRemainder{false};
  bool FinalizeGate{true};
  bool EarlyReturn{false};
  bool ContinueDrain{false};
  int RelightMin{0};
  int RelightMax{0};
  int RequestedRelightMin{0};
  int RequestedRelightMax{0};
  int RemainderMin{0};
  int RemainderMax{0};
  int ColTopY{0};
  int HorizDist{0};
};

void UTerrainRelightQueue::LogCaptureState(UWorld &world, const char *phase,
                                           int cap, int drained) const
{
  if (!IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    return;
  }
  const auto &capture_telem = world.GetPhysicsTelemetry();
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const glm::ivec2 front =
      !PendingTerrainColumnRelightsPriority.empty()
          ? PendingTerrainColumnRelightsPriority.front()
          : (!PendingTerrainColumnRelights.empty()
                 ? PendingTerrainColumnRelights.front()
                 : glm::ivec2(-1));
  int boundary_markers_in_fifo = 0;
  int boundary_markers_in_deferred = 0;
  int boundary_markers_without_owner = 0;
  int boundary_markers = 0;
  RelightMarkers.VisitBoundaryKeys([&](glm::ivec2 key) {
    ++boundary_markers;
    const bool in_fifo = PendingTerrainColumnRelightKeys.count(key) != 0;
    const glm::ivec2 ground_xz(FloorDiv(key.x, CHUNK_SIZE),
                               FloorDiv(key.y, CHUNK_SIZE));
    const bool in_deferred = DeferredFarRelightColumns.count(ground_xz) != 0;
    boundary_markers_in_fifo += in_fifo ? 1 : 0;
    boundary_markers_in_deferred += in_deferred ? 1 : 0;
    boundary_markers_without_owner += (in_fifo || in_deferred) ? 0 : 1;
  });
  CubatariumLogInfo(
      "RelightAudit",
      std::string("capture phase=") + phase + " drained=" +
          std::to_string(drained) + " cap=" + std::to_string(cap) +
          " stop=" + std::to_string(capture_telem.RelightCaptureStopReason) +
          " fifo=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
          " boundary_markers=" + std::to_string(boundary_markers) +
          " boundary_in_fifo=" + std::to_string(boundary_markers_in_fifo) +
          " boundary_in_deferred=" +
          std::to_string(boundary_markers_in_deferred) +
          " boundary_without_owner=" +
          std::to_string(boundary_markers_without_owner) + " fifo_front=(" +
          std::to_string(front.x) + "," + std::to_string(front.y) +
          ") focus=(" + std::to_string(focus.x) + "," +
          std::to_string(focus.z) + ") pending_light=" +
          std::to_string(world.GetPendingLightBeforeMeshCount()) +
          " inflight=" + std::to_string(world.GetAsyncRelightInFlightCount()) +
          " completed=" + std::to_string(world.GetRelightCompletedSize()));
}

void UTerrainRelightQueue::HarvestFifoOverflow(UWorld &world)
{
  auto &telem = world.GetPhysicsTelemetryMutable();
  const int overflow = TakeRelightFifoOverflowDropped();
  const int saved = TakeRelightFifoPinSaved();
  const int priority_insert = TakeRelightFifoPriorityInsert();
  const int protect_block = TakeRelightFifoProtectBlock();
  telem.RelightFifoDropN += overflow;
  telem.RelightFifoOverflowDropN += overflow;
  telem.RelightFifoPinSavedN += saved;
  telem.RelightFifoPriorityInsertN += priority_insert;
  telem.RelightFifoProtectBlockN += protect_block;
  telem.RelightFifoDropped += static_cast<uint64_t>((std::max)(0, overflow));
  telem.RelightFifoOverflowDroppedTotal +=
      static_cast<uint64_t>((std::max)(0, overflow));
}

void UTerrainRelightQueue::PrepareDrainPriorityAndPins(UWorld &world,
                                                       DrainContext &ctx)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

  // Continuously re-order priority FIFO by effective distance + forward bias.
  if (PendingTerrainColumnRelightsPriority.size() > 1)
  {
    const glm::vec2 fwd = world.GetLastMovementDirXz();
    const float bias_k = tune.MeshForwardBiasK;
    auto effective = [&](glm::ivec2 col) -> float
    {
      const int cx = FloorDiv(col.x, CHUNK_SIZE);
      const int cz = FloorDiv(col.y, CHUNK_SIZE);
      float d = static_cast<float>(
          std::max(std::abs(cx - focus_horiz.x), std::abs(cz - focus_horiz.z)));
      if (bias_k <= 0.0f)
      {
        return d;
      }
      const float flen = glm::length(fwd);
      if (flen < 0.01f)
      {
        return d;
      }
      const float dx = static_cast<float>(cx - focus_horiz.x);
      const float dz = static_cast<float>(cz - focus_horiz.z);
      const float clen = std::sqrt(dx * dx + dz * dz);
      if (clen < 0.01f)
      {
        return d;
      }
      const float bias = std::max(0.0f, (dx / clen) * (fwd.x / flen) +
                                            (dz / clen) * (fwd.y / flen));
      return d - bias_k * bias;
    };
    std::stable_sort(PendingTerrainColumnRelightsPriority.begin(),
                     PendingTerrainColumnRelightsPriority.end(),
                     [&](const glm::ivec2 &a, const glm::ivec2 &b)
                     { return effective(a) < effective(b); });
  }

  // SoftDefer hole: pin nearest missing column to front so the hot-frame
  // Capture bypass clears the lit gate for the visible hole first. If the hole
  // is PendingLight but missing from FIFO (Keys ghost / far-only), enqueue it.
  // P1: nh≤2 pending witness hold — do not hop to a new nearest miss.
  glm::ivec3 soft_defer_hole{};
  bool soft_defer_hole_valid = false;
  const auto &phys_pin = world.GetPhysicsTelemetry();
  RelightEnqueueMissHoriz_ = phys_pin.MissHoriz;
  RelightEnqueueWitnessHoldN_ = phys_pin.RelightWitnessHoldN;
  const glm::ivec2 miss_xz(phys_pin.MissCx, phys_pin.MissCz);
  hold_nh2 =
      visual_holes && phys_pin.FocusMissingMesh > 0 &&
      ShouldHoldPinnedRelightWitness(phys_pin.MissHoriz,
                                     world.IsPendingLightBeforeMesh(miss_xz),
                                     phys_pin.FocusMissingMesh > 0);
  if (hold_nh2)
  {
    soft_defer_hole = glm::ivec3(miss_xz.x, 0, miss_xz.y);
    soft_defer_hole_valid = true;
  }
  else if (visual_holes && world.MeshService)
  {
    soft_defer_hole_valid = world.MeshService->FindNearestMissingGreedyMesh(
        world.GetBlockWorld(), focus_horiz, focus_radius, soft_defer_hole);
  }
  if (soft_defer_hole_valid)
  {
    const glm::ivec2 hole_key(soft_defer_hole.x * CHUNK_SIZE,
                              soft_defer_hole.z * CHUNK_SIZE);
    const glm::ivec2 hole_xz(soft_defer_hole.x, soft_defer_hole.z);
    auto &prio = PendingTerrainColumnRelightsPriority;
    auto &far = PendingTerrainColumnRelights;
    const auto prio_it = std::find(prio.begin(), prio.end(), hole_key);
    if (prio_it != prio.end())
    {
      if (prio_it != prio.begin())
      {
        prio.erase(prio_it);
        prio.push_front(hole_key);
      }
    }
    else
    {
      const auto far_it = std::find(far.begin(), far.end(), hole_key);
      if (far_it != far.end())
      {
        far.erase(far_it);
        prio.push_front(hole_key);
      }
      else
      {
        // Era40: force Enqueue for miss/SoftDefer hole even if not yet in FIFO
        // (PendingLight, or SoftDefer-empty HasGreedy∧!Drawable).
        bool undrawn = false;
        if (world.MeshService)
        {
          const int min_cy_hole =
              FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
          const int max_cy_hole = FloorDiv(max_y, CHUNK_SIZE);
          for (int cy = min_cy_hole; cy <= max_cy_hole; ++cy)
          {
            const glm::ivec3 coord(soft_defer_hole.x, cy, soft_defer_hole.z);
            if (world.MeshService->HasGreedyMesh(coord) &&
                !world.MeshService->HasDrawableGreedyMesh(coord))
            {
              undrawn = true;
              break;
            }
          }
        }
        const bool pending_or_void =
            world.IsPendingLightBeforeMesh(hole_xz) || undrawn;
        if (ShouldForceMissColumnFifoEnqueue(/*miss=*/true, pending_or_void,
                                             /*already_in_fifo=*/false,
                                             phys_pin.RelightWitnessHoldN / 60))
        {
          EnqueueTerrainColumnRelight(hole_key.x, hole_key.y, /*priority=*/true,
                                      world.ProceduralTemplate.MinHeight, max_y,
                                      __FUNCTION__, &world);
          const auto again = std::find(prio.begin(), prio.end(), hole_key);
          if (again != prio.end() && again != prio.begin())
          {
            prio.erase(again);
            prio.push_front(hole_key);
          }
        }
      }
    }
  }

  // Era18: while VisibleBlack, pin nearest focus PendingLight column to FIFO
  // front so far orphans do not starve Capture (manual 165953 fifo frozen,
  // pending_light outside focus).
  if (world.GetPhysicsTelemetry().VisibleBlackFocusN > 0)
  {
    auto &pending_cols = ScratchPendingCols;
    pending_cols.clear();
    world.CollectPendingLightFocusColumns(focus_horiz, focus_radius,
                                          pending_cols, /*max_cols=*/4);
    if (!pending_cols.empty())
    {
      const glm::ivec2 nearest = pending_cols.front();
      const glm::ivec2 nearest_key(nearest.x * CHUNK_SIZE,
                                   nearest.y * CHUNK_SIZE);
      auto &prio = PendingTerrainColumnRelightsPriority;
      auto &far = PendingTerrainColumnRelights;
      const auto prio_it = std::find(prio.begin(), prio.end(), nearest_key);
      if (prio_it != prio.end())
      {
        if (prio_it != prio.begin())
        {
          prio.erase(prio_it);
          prio.push_front(nearest_key);
        }
      }
      else
      {
        const auto far_it = std::find(far.begin(), far.end(), nearest_key);
        if (far_it != far.end())
        {
          far.erase(far_it);
          prio.push_front(nearest_key);
        }
        else
        {
          EnqueueTerrainColumnRelight(
              nearest_key.x, nearest_key.y, /*priority=*/true,
              world.ProceduralTemplate.MinHeight, max_y, __FUNCTION__, &world);
          const auto again = std::find(prio.begin(), prio.end(), nearest_key);
          if (again != prio.end() && again != prio.begin())
          {
            prio.erase(again);
            prio.push_front(nearest_key);
          }
        }
      }
    }
  }


}

void UTerrainRelightQueue::PinNearEmptyAndMissColumns(UWorld &world,
                                                      DrainContext &ctx)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

  // Era38 A3 / Era40: pin SoftDefer-empty / miss rim (horiz<=LitDrawable ring)
  // PendingLight columns so Capture clears lit gate before hinterland trees.
  if (world.MeshService)
  {
    auto &prio = PendingTerrainColumnRelightsPriority;
    auto &far = PendingTerrainColumnRelights;
    auto pin_key = [&](glm::ivec2 nearest_key)
    {
      const auto prio_it = std::find(prio.begin(), prio.end(), nearest_key);
      if (prio_it != prio.end())
      {
        if (prio_it != prio.begin())
        {
          prio.erase(prio_it);
          prio.push_front(nearest_key);
        }
        return;
      }
      const auto far_it = std::find(far.begin(), far.end(), nearest_key);
      if (far_it != far.end())
      {
        far.erase(far_it);
        prio.push_front(nearest_key);
        return;
      }
      EnqueueTerrainColumnRelight(
          nearest_key.x, nearest_key.y, /*priority=*/true,
          world.ProceduralTemplate.MinHeight, max_y, __FUNCTION__, &world);
      const auto again = std::find(prio.begin(), prio.end(), nearest_key);
      if (again != prio.end() && again != prio.begin())
      {
        prio.erase(again);
        prio.push_front(nearest_key);
      }
    };
    const int pin_max_horiz = RelightMissPinMaxHoriz();
    const int min_cy_pin =
        FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
    const int max_cy_pin = FloorDiv(max_y, CHUNK_SIZE);
    int pinned = 0;
    auto &near_empty = ScratchNearEmpty;
    near_empty.clear();
    near_empty.reserve(
        static_cast<size_t>((pin_max_horiz * 2 + 1) * (pin_max_horiz * 2 + 1)));
    for (int dx = -pin_max_horiz; dx <= pin_max_horiz; ++dx)
    {
      for (int dz = -pin_max_horiz; dz <= pin_max_horiz; ++dz)
      {
        const int horiz = std::max(std::abs(dx), std::abs(dz));
        if (horiz > pin_max_horiz)
        {
          continue;
        }
        const glm::ivec2 col(focus_horiz.x + dx, focus_horiz.z + dz);
        if (!world.IsPendingLightBeforeMesh(col))
        {
          continue;
        }
        bool softdefer_empty = false;
        for (int cy = min_cy_pin; cy <= max_cy_pin; ++cy)
        {
          const glm::ivec3 coord(col.x, cy, col.y);
          if (world.MeshService->HasGreedyMesh(coord) &&
              !world.MeshService->HasDrawableGreedyMesh(coord))
          {
            softdefer_empty = true;
            break;
          }
        }
        if (!softdefer_empty)
        {
          continue;
        }
        near_empty.emplace_back(horiz, col);
      }
    }
    std::stable_sort(near_empty.begin(), near_empty.end(),
                     [](const auto &a, const auto &b)
                     { return a.first > b.first; });
    // Pin farthest first so nearest ends at front after push_front.
    if (!hold_nh2)
    {
      for (const auto &entry : near_empty)
      {
        if (pinned >= 4)
        {
          break;
        }
        const glm::ivec2 key(entry.second.x * CHUNK_SIZE,
                             entry.second.y * CHUNK_SIZE);
        pin_key(key);
        ++pinned;
      }
    }
    // Era40 / P1: pin FOV miss witness. Hold nh≤2 pending until MarkRelit.
    const auto &phys = world.GetPhysicsTelemetry();
    if (phys.FocusMissingMesh > 0 &&
        (hold_nh2 || ShouldPreferMissFinalizeBand(phys.MissHoriz) ||
         phys.MissHoriz <= RelightMissPinMaxHoriz()))
    {
      const glm::ivec2 miss_col(phys.MissCx, phys.MissCz);
      bool undrawn = false;
      for (int cy = min_cy_pin; cy <= max_cy_pin; ++cy)
      {
        const glm::ivec3 coord(miss_col.x, cy, miss_col.y);
        if (world.MeshService->HasGreedyMesh(coord) &&
            !world.MeshService->HasDrawableGreedyMesh(coord))
        {
          undrawn = true;
          break;
        }
      }
      const bool pending_or_void =
          world.IsPendingLightBeforeMesh(miss_col) || undrawn;
      const glm::ivec2 miss_key(miss_col.x * CHUNK_SIZE,
                                miss_col.y * CHUNK_SIZE);
      const bool already_in_fifo =
          PendingTerrainColumnRelightKeys.count(miss_key) != 0;
      if (pending_or_void &&
          (already_in_fifo ||
           ShouldForceMissColumnFifoEnqueue(/*miss=*/true, pending_or_void,
                                            already_in_fifo,
                                            phys.RelightWitnessHoldN / 60)))
      {
        pin_key(miss_key);
      }
    }
  }


}

void UTerrainRelightQueue::EscalatePostStopVbStuck(UWorld &world,
                                                   DrainContext &ctx)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

  // FP-E2.3: post-stop VB stuck — escalate priority insert after 20s no
  // progress.
  if (!moving && (vb_no_ticket_n > 0 || vb_focus_n >= 20))
  {
    int &stop_vb_stuck_frames = StopVbStuckFrames;
    int &last_stop_vb_no_ticket = LastStopVbNoTicket;
    int &stop_vb_focus_plateau_frames = StopVbFocusPlateauFrames;
    int &last_stop_vb_focus = LastStopVbFocus;
    if (last_stop_vb_no_ticket >= 0 && vb_no_ticket_n >= last_stop_vb_no_ticket)
    {
      ++stop_vb_stuck_frames;
    }
    else
    {
      stop_vb_stuck_frames = 0;
    }
    last_stop_vb_no_ticket = vb_no_ticket_n;
    if (last_stop_vb_focus >= 0 &&
        vb_focus_n >= std::max(20, last_stop_vb_focus - 2))
    {
      ++stop_vb_focus_plateau_frames;
    }
    else
    {
      stop_vb_focus_plateau_frames = 0;
    }
    last_stop_vb_focus = vb_focus_n;
    world.GetPhysicsTelemetryMutable().StopVbStuckFrames =
        std::max(stop_vb_stuck_frames, stop_vb_focus_plateau_frames);
    if (stop_vb_stuck_frames > 1200 || stop_vb_focus_plateau_frames > 600)
    {
      auto &stuck_cols = ScratchStuckCols;
      stuck_cols.clear();
      world.CollectPendingLightFocusColumns(focus_horiz, focus_radius,
                                            stuck_cols,
                                            /*max_cols=*/6);
      for (const glm::ivec2 &col : stuck_cols)
      {
        const glm::ivec2 col_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
        if (!PendingTerrainColumnRelightKeys.count(col_key))
        {
          EnqueueTerrainColumnRelight(col_key.x, col_key.y, /*priority=*/true,
                                      world.ProceduralTemplate.MinHeight, max_y,
                                      __FUNCTION__, &world);
        }
        else
        {
          PromoteTerrainColumnRelight(col_key);
        }
        ++RelightFifoPriorityInsertN;
      }
    }
  }


}

void UTerrainRelightQueue::PromoteDrawGateTargetsForDrain(UWorld &world,
                                                          DrainContext &ctx)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

  draw_gate_target_keys.clear();
  // RecentRendererDrawGateRejections is the direct view-level observation.
  // Do not require the separately sampled VisibleBlack census as a second
  // gate: its update cadence can leave zero here while real draw candidates
  // were rejected in the previous render frame.
  if (async_bg && world.MeshService)
  {
    std::vector<DrawGateRelightTarget> draw_gate_targets;
    const int draw_gate_radius =
        std::min(focus_radius, RelightMissPinMaxHoriz());
    world.CollectDrawGateRelightTargets(focus_chunk, draw_gate_radius,
                                        draw_gate_targets,
                                        kVisibleDrawGateRelightTargetLimit);
    auto &protected_visible_columns = ScratchProtectedVisibleColumns;
    protected_visible_columns.clear();
    protected_visible_columns.reserve(draw_gate_targets.size());
    for (const DrawGateRelightTarget &target : draw_gate_targets)
    {
      if (!target.settled_mesh_repair)
      {
        protected_visible_columns.emplace_back(target.column.x,
                                               target.column.y);
      }
    }
    for (auto target_it = draw_gate_targets.rbegin();
         target_it != draw_gate_targets.rend(); ++target_it)
    {
      const DrawGateRelightTarget &target = *target_it;
      const glm::ivec2 draw_gate_target_key{target.column.x * CHUNK_SIZE,
                                            target.column.y * CHUNK_SIZE};
      // Avoid duplicate capture debt while the column is already being
      // repaired. A queued entry still receives the witness band so it can
      // survive the top-down remainder.
      const bool already_queued =
          IsTerrainColumnRelightQueued(draw_gate_target_key);
      const glm::ivec2 target_column(target.column.x, target.column.y);
      const bool already_inflight =
          world.IsAsyncRelightColumnInFlight(target_column);
      uint8_t draw_gate_admission_outcome = 0;
      int draw_gate_victim_horiz = -1;
      bool target_pinned = false;
      if (target.settled_mesh_repair)
      {
        bool repair_queued = false;
        target_pinned = world.QueueSettledDrawGateMeshRepair(
            target.rejected_slice, &repair_queued);
        // 11=queued an exact mesh-only repair, 12=not admitted, 13=kept an
        // existing repair ticket pinned while its mesh owner/backoff settles.
        draw_gate_admission_outcome =
            !target_pinned ? 12 : (repair_queued ? 11 : 13);
      }
      else if (already_queued || !already_inflight)
      {
        target_pinned = EnqueueVisibleDrawGateRelight(
            draw_gate_target_key.x, draw_gate_target_key.y, target.min_world_y,
            target.max_world_y, focus_chunk, draw_gate_radius,
            protected_visible_columns, &draw_gate_admission_outcome,
            &draw_gate_victim_horiz);
      }
      else
      {
        draw_gate_admission_outcome = 8;
      }
      if (target_pinned)
      {
        draw_gate_target_pinned = true;
        if (std::find(draw_gate_target_keys.begin(),
                      draw_gate_target_keys.end(),
                      draw_gate_target_key) == draw_gate_target_keys.end())
        {
          draw_gate_target_keys.push_back(draw_gate_target_key);
        }
        if (!target.settled_mesh_repair)
        {
          RelightMarkers.MergeBand(draw_gate_target_key, RelightBandKind::DrawGate,
                                   {target.min_world_y, target.max_world_y});
        }
      }
      if (UJobStageTrace::VisualBlackTraceEnabled())
      {
        VisualBlackTraceRecord trace{};
        trace.sample_kind = 3;
        trace.cx = target.rejected_slice.x;
        trace.cy = target.rejected_slice.y;
        trace.cz = target.rejected_slice.z;
        trace.focus_cx = focus_chunk.x;
        trace.focus_cz = focus_chunk.z;
        trace.frame_epoch = world.GetStreamingFrameEpoch();
        trace.camera_x = focus_block.x;
        trace.camera_y = focus_block.y;
        trace.camera_z = focus_block.z;
        trace.draw_gate_ready = 0;
        trace.draw_gate_repair_mode = target.settled_mesh_repair ? 1u : 0u;
        trace.flags = target_pinned
                          ? 4u
                          : (already_inflight && !already_queued ? 1u : 2u);
        trace.cause = draw_gate_admission_outcome;
        trace.face_debt_mask = static_cast<uint8_t>(
            std::clamp(draw_gate_victim_horiz, 0, static_cast<int>(UINT8_MAX)));
        trace.relight_y_band_defined = 1;
        trace.relight_band_min_y = target.min_world_y;
        trace.relight_band_max_y = target.max_world_y;
        if (const ChunkRenderDemandRecord *demand =
                world.GetRenderDemandStore().Find(target.rejected_slice))
        {
          trace.world_epoch = demand->world_epoch;
          trace.demand_incarnation = demand->incarnation;
          trace.attempt_id =
              demand->has_active_attempt ? demand->active_attempt_id : 0;
          trace.desired_geom_rev = demand->desired_geom_rev;
          trace.desired_light_rev = demand->desired_light_rev;
          trace.demand_published_geom_rev = demand->published_geom_rev;
          trace.demand_published_light_rev = demand->published_light_rev;
          trace.settled_light_rev = demand->settled_light_rev;
          trace.has_settled_light = demand->has_settled_light ? 1u : 0u;
          trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        }
        if (const UChunk *chunk =
                world.GetBlockWorld().GetChunkManager().GetChunk(
                    target.rejected_slice))
        {
          trace.non_air_blocks = chunk->GetNonAirCount();
          trace.chunk_content_revision = chunk->GetContentRevision();
          trace.incarnation = chunk->GetIncarnation();
          trace.field_light_rev = chunk->GetLightFieldRevision();
        }
        if (world.MeshService)
        {
          const auto &cache = world.MeshService->GetCache();
          trace.mesh_work_owner_flags =
              (cache.IsChunkMeshDirty(target.rejected_slice) ? 1u << 0 : 0u) |
              (world.MeshService->HasInflightMeshBuild(target.rejected_slice)
                   ? 1u << 1
                   : 0u) |
              (cache.IsRemeshAfterApplyPending(target.rejected_slice) ? 1u << 2
                                                                      : 0u) |
              (cache.IsPendingGpuApply(target.rejected_slice) ? 1u << 3 : 0u) |
              (cache.IsPendingGpuQueued(target.rejected_slice) ? 1u << 4 : 0u) |
              (cache.IsPendingGpuKickedOrDispatched(target.rejected_slice)
                   ? 1u << 5
                   : 0u) |
              (cache.IsGpuExtractInFlight(target.rejected_slice) ? 1u << 6
                                                                 : 0u) |
              (cache.HasPendingCaptureWork(target.rejected_slice) ? 1u << 7
                                                                  : 0u);
          trace.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
              target.rejected_slice, trace.mesh_dirty_queue_index,
              trace.mesh_dirty_queue_size);
          trace.mesh_revision =
              cache.GetChunkMeshRevision(target.rejected_slice);
          const MeshPublishRevs published =
              cache.GetMeshPublishRevs(target.rejected_slice);
          trace.published_geom_rev = published.geom_rev;
          trace.published_light_rev = published.light_rev;
          trace.meshed_light_rev =
              cache.GetMeshedLightRevision(target.rejected_slice);
        }
        const TerrainColumnRelightQueueInfo queue_info =
            GetTerrainColumnRelightQueueInfo(draw_gate_target_key);
        trace.relight_queue_kind =
            queue_info.deferred_visible && !queue_info.keyed
                ? 6
                : (queue_info.deferred_far && !queue_info.keyed
                       ? 7
                       : (!queue_info.keyed
                              ? 0
                              : (!queue_info.in_deque
                                     ? 3
                                     : (queue_info.priority ? 1 : 2))));
        trace.relight_queue_index = queue_info.queue_index;
        trace.relight_queue_size = queue_info.queue_size;
        UJobStageTrace::NoteVisualBlack(trace);
      }
    }
  }


}

void UTerrainRelightQueue::ComputeDrainCaptureBudget(UWorld &world,
                                                     int max_bg_columns,
                                                     DrainContext &ctx)
{
  const bool async_bg = ctx.AsyncBg;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  const bool draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;

  // Capture() is main-thread and copies a 3x3 column band. Idle used to allow
  // 48–56 Captures/frame with no wall budget → 15–52s spikes and multi-GB
  // snapshot high-water (manual 220018). Always bound Capture wall time.
  // Manual 102936: full-column Capture still ~1.6s — split into top-down Y
  // bands (RelightCaptureBandCy). SoftDefer keeps PendingLight until the
  // final band (finalize_pending_gate=false on partial).
  // Phase B: budgets from RuntimeTuning / streaming_tune.json.
  // Era41b: enter FOV lit pass uses elevated Capture wall to feed workers.
  capture_drain_budget_ms =
      enter_fov_lit ? static_cast<double>(tune.EnterFovLitCaptureDrainMs)
                    : (moving ? static_cast<double>(tune.CaptureDrainMovingMs)
                              : static_cast<double>(tune.CaptureDrainIdleMs));
  // Narrow PendingLight bands are cheaper now; when focus still has missing
  // mesh plus light debt, allow a bit more Capture time so relight can clear
  // the gate instead of holding mesh_async at 0 for many seconds.
  if (!enter_fov_lit && async_bg && visual_holes && focus_pending_mid)
  {
    capture_drain_budget_ms =
        moving ? static_cast<double>(tune.CaptureDrainHolesMovingMs)
               : static_cast<double>(tune.CaptureDrainHolesIdleMs);
    if (focus_pending_high)
    {
      capture_drain_budget_ms =
          moving ? static_cast<double>(tune.CaptureDrainHighPendingMovingMs)
                 : static_cast<double>(tune.CaptureDrainHighPendingIdleMs);
    }
  }
  const double capture_hot_mult =
      std::max(1.0, static_cast<double>(tune.CaptureHotFrameMult));
  capture_hot_skip_ms = capture_drain_budget_ms * capture_hot_mult;
  frame_ms_so_far = world.GetWallFrameDelta() * 1000.0;
  // Hot SoftDefer bypass: at most one Capture so cruise hitch stays bounded.
  // Async SoftDefer hole may enqueue even when wall is high (see drain_one).
  bg_cap = max_bg_columns;
  if (enter_fov_lit && vb_no_ticket_n >= 10)
  {
    bg_cap = std::max(bg_cap, 3);
  }
  else if (enter_fov_lit && vb_no_ticket_n > 0)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  // S2 step A: cruise ≤CaptureMovingBgCap (worker Capture hung — TD-ARCH-015).
  // Era36 B2: dynamic cap based on pending light pressure.
  // Era41b: enter FOV lit keeps caller Capture budget (feed async workers).
  // Cruise SOTA: moving+holes never raise bg above dynamic cap; narrow band_cy.
  band_cy = std::max(0, tune.RelightCaptureBandCy);
  if (moving && !enter_fov_lit)
  {
    const auto &telem = world.GetPhysicsTelemetry();
    int dynamic_cap = tune.CaptureMovingBgCap;
    // P5 / ColdSupply S1: raise above base 1 when Apply unit cheap; high PL
    // ignores one-frame fifo_drop if pin stable. Do not lift RuntimeTuning
    // base.
    if (ShouldAllowDynamicCaptureMovingBgCap(
            telem.RelightFifoDropNPrev, telem.RelightFifoPinDropNPrev,
            telem.RelightApplyMsPrev, telem.RelightApplyNPrev,
            pending_light_focus_n))
    {
      dynamic_cap = DynamicCaptureMovingBgCap(pending_light_focus_n,
                                              tune.CaptureMovingBgCap);
    }
    bg_cap = ClampCaptureMovingBgCapWithHoles(bg_cap, moving, visual_holes,
                                              dynamic_cap);
  }
  // ColdFix P1 / RateMatch R1: admit depth = Apply capacity (apply_n_prev+1),
  // not raw worker max_inflight — SoftDefer/miss keep floor of 1.
  if (!enter_fov_lit)
  {
    const auto &telem = world.GetPhysicsTelemetry();
    const int completed_n = static_cast<int>(world.GetRelightCompletedSize());
    const int inflight_n = world.GetAsyncRelightInFlightCount();
    const bool consume_mode =
        IsTicketedVbConsumeMode(vb_no_ticket_n, telem.VisibleBlackFocusN,
                                telem.VisibleBlackStalledN, moving);
    const double unit_ms_prev =
        telem.RelightApplyNPrev > 0
            ? (telem.RelightApplyMsPrev /
               static_cast<double>(telem.RelightApplyNPrev))
            : telem.RelightApplyMsPrev;
    const double light_unit =
        telem.RelightApplyNPrev > 0
            ? telem.RelightApplyLightMsPrev /
                  static_cast<double>(telem.RelightApplyNPrev)
            : 0.0;
    const double install_unit =
        telem.RelightApplyNPrev > 0
            ? telem.RelightApplyInstallMsPrev /
                  static_cast<double>(telem.RelightApplyNPrev)
            : 0.0;
    const int depth_cap = RelightCapturePipelineDepthCap(
        telem.RelightApplyNPrev, max_inflight,
        static_cast<double>(tune.MissReservedMs), unit_ms_prev, light_unit,
        install_unit, completed_n, telem.RelightFifoN, tune.RelightFifoSoftCap,
        telem.PendingLightN, consume_mode);
    // I15-A2: stop consume_mode keeps Capture refill floor.
    if (consume_mode && !moving)
    {
      bg_cap = std::max(bg_cap, 3);
    }
    // G1: moving cruise with FullyDarkPendingRepair debt — raise Capture so
    // Apply has completed work (stall→repair left consume on but bg stayed 1).
    if (consume_mode && moving && telem.VisibleBlackFullyDarkRepairN >= 20)
    {
      bg_cap = std::max(bg_cap, 2);
    }
    const int fifo_soft_cap = tune.RelightFifoSoftCap;
    const bool fifo_starve =
        telem.RelightFifoN >= 50 ||
        (fifo_soft_cap > 0 && telem.RelightFifoN >= fifo_soft_cap / 2);
    if (!ShouldAdmitRelightCapture(completed_n, inflight_n, depth_cap))
    {
      const bool soft_defer_or_miss =
          (visual_holes && focus_pending_mid) ||
          (visual_holes &&
           ShouldPreferMissFinalizeBand(world.GetPhysicsTelemetry().MissHoriz));
      bg_cap = SoftDeferCaptureFloorWhenDepthFull(
          soft_defer_or_miss, 0, completed_n, fifo_starve, telem.RelightFifoN,
          telem.RelightApplyNPrev);
    }
    if (fifo_soft_cap > 0 && telem.RelightFifoN >= (fifo_soft_cap * 2) / 3 &&
        completed_n < 2)
    {
      const double light_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyLightMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      if (ShouldSuppressProducerBoostWhenConsumerBoundP9(
              telem.RelightApplyNPrev, telem.RelightFifoN, fifo_soft_cap,
              static_cast<ApplyBinding>(telem.ApplyBindingPrev), light_unit,
              static_cast<double>(tune.MissReservedMs), completed_n))
      {
        bg_cap = std::min(bg_cap, 1);
      }
    }
    bg_cap = RelightCaptureBgFloorForFifoStarve(
        bg_cap, telem.RelightFifoN, fifo_soft_cap, completed_n, inflight_n,
        RelightApplyCapUnitMs(unit_ms_prev, light_unit, install_unit));
    // P10: sim kill clamps boosts only — keep Completed-empty refill ≤3.
    bg_cap = ClampCaptureBgAfterSimKill(
        bg_cap, ShouldKillProducerBoostOnSimHot(telem.SimMsPrev), completed_n,
        telem.RelightFifoN);
  }
  if (!enter_fov_lit && frame_ms_so_far >= capture_hot_skip_ms &&
      visual_holes && focus_pending_mid)
  {
    const auto &telem_hot = world.GetPhysicsTelemetry();
    const int fifo_soft = tune.RelightFifoSoftCap;
    const int completed_hot = static_cast<int>(world.GetRelightCompletedSize());
    if (!ShouldBypassCaptureHotSoftDeferClamp(telem_hot.RelightFifoN, fifo_soft,
                                              completed_hot))
    {
      bg_cap = std::min(bg_cap, 1);
    }
  }
  if (enter_fov_lit && vb_no_ticket_n >= 10)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  // FZ2.4-P0b: plateau after nt=0 — raise Capture admit to feed Apply.
  if (!enter_fov_lit && ShouldSuppressPendingLightNote(
                            vb_no_ticket_n, pending_light_focus_n,
                            world.GetPhysicsTelemetry().VisibleBlackFocusN))
  {
    const auto &telem_pl = world.GetPhysicsTelemetry();
    const int fifo_soft = tune.RelightFifoSoftCap;
    if (!ShouldSuppressProducerBoostWhenConsumerBoundP9(
            telem_pl.RelightApplyNPrev, telem_pl.RelightFifoN, fifo_soft,
            static_cast<ApplyBinding>(telem_pl.ApplyBindingPrev),
            telem_pl.RelightApplyNPrev > 0
                ? telem_pl.RelightApplyLightMsPrev /
                      static_cast<double>(telem_pl.RelightApplyNPrev)
                : 0.0,
            static_cast<double>(tune.MissReservedMs),
            static_cast<int>(world.GetRelightCompletedSize())) &&
        !ShouldKillProducerBoostOnSimHot(telem_pl.SimMsPrev))
    {
      bg_cap =
          std::max(bg_cap, std::max(2, EnterFovRelightCaptureBudget() / 2));
    }
  }
  // P11: final floor after all late clamps (hot SoftDefer / plateau).
  if (!enter_fov_lit)
  {
    const auto &telem_final = world.GetPhysicsTelemetry();
    const int completed_final =
        static_cast<int>(world.GetRelightCompletedSize());
    const int fifo_soft_final = tune.RelightFifoSoftCap;
    const double unit_ms_final =
        telem_final.RelightApplyNPrev > 0
            ? (telem_final.RelightApplyMsPrev /
               static_cast<double>(telem_final.RelightApplyNPrev))
            : telem_final.RelightApplyMsPrev;
    const double light_unit_final =
        telem_final.RelightApplyNPrev > 0
            ? telem_final.RelightApplyLightMsPrev /
                  static_cast<double>(telem_final.RelightApplyNPrev)
            : 0.0;
    const double install_unit_final =
        telem_final.RelightApplyNPrev > 0
            ? telem_final.RelightApplyInstallMsPrev /
                  static_cast<double>(telem_final.RelightApplyNPrev)
            : 0.0;
    bg_cap = RelightCaptureBgFloorForFifoStarve(
        bg_cap, telem_final.RelightFifoN, fifo_soft_final, completed_final,
        world.GetAsyncRelightInFlightCount(),
        RelightApplyCapUnitMs(unit_ms_final, light_unit_final,
                              install_unit_final));
    bg_cap = ClampCaptureBgAfterSimKill(
        bg_cap, ShouldKillProducerBoostOnSimHot(telem_final.SimMsPrev),
        completed_final, telem_final.RelightFifoN);
  }
  band_cy = EffectiveRelightCaptureBandCy(
      band_cy, moving && !enter_fov_lit, visual_holes,
      FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE));
  // G1: sticky hitch + FullyDark repair — clamp Capture flood (193536 wall~113
  // @cap=8). 195525: wall>50@cap≤3 cut Apply too hard (miss_stuck↑); only clamp
  // past ~80ms when thrash is clear.
  {
    const auto &telem_hitch = world.GetPhysicsTelemetry();
    if (!enter_fov_lit && frame_ms_so_far > 80.0 &&
        telem_hitch.VisibleBlackFullyDarkRepairN >= 20)
    {
      bg_cap = std::min(bg_cap, 3);
    }
  }
  // Visible FirstMesh slices can be held behind PendingLight debt even after
  // they have an executable FIFO owner. Streaming may pass a one-column
  // budget here, which leaves the relight worker underfed despite an active
  // near-FOV repair target. Keep this near-FOV boost limited to a short
  // in-flight queue: m13 showed that filling the full worker allowance moved
  // the bottleneck into first-mesh scheduling. Exact draw-gate work retains
  // its existing exception. Time budget, completed-queue backpressure and
  // worker limit still bound the capture loop.
  // M120 observed stale vertex-light debt with a one-column capture cap while
  // async inflight stayed near two of forty slots, the completion queue was
  // empty, and memory pressure was absent. Let that measured debt use the same
  // small refill headroom as a near-FOV pending-light target.
  const bool stale_vertex_light_capture_headroom =
      world.GetPhysicsTelemetry().DrawOracleStaleVertexLightN > 0 &&
      world.GetAsyncRelightInFlightCount() < std::min(max_inflight, 2);
  const bool near_fov_capture_headroom =
      near_fov_pending_light_n > 0 &&
      world.GetAsyncRelightInFlightCount() < std::min(max_inflight, 2);
  if (async_bg &&
      (draw_gate_target_pinned || near_fov_capture_headroom ||
       stale_vertex_light_capture_headroom) &&
      world.GetPhysicsTelemetry().MemoryPressure == 0 &&
      world.GetAsyncRelightInFlightCount() < max_inflight &&
      world.GetRelightCompletedSize() < 2)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  {
    auto &telem = world.GetPhysicsTelemetryMutable();
    telem.CaptureBgCapN = bg_cap;
    telem.CaptureBandCy = band_cy;
  }
  if (async_bg)
    world.ReconcileAsyncRelightColumnInFlight();

}

bool UTerrainRelightQueue::SelectAndAdjustBandForColumn(
    UWorld &world, int max_bg_columns, DrainContext &ctx, glm::ivec2 col,
    bool dequeued_priority, ColumnDrainSelection &sel, int &skipped_inflight)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

    TraceMeshRelight(&world, RelightMarkers, col / CHUNK_SIZE,
                     GetPendingTerrainColumnRelightCount(),
                     "pop", dequeued_priority ? "priority" : "ordinary");
    const int queue_size_after_dequeue = static_cast<int>(
        dequeued_priority ? PendingTerrainColumnRelightsPriority.size()
                          : PendingTerrainColumnRelights.size());
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "capture dequeue column=(" +
              std::to_string(FloorDiv(col.x, CHUNK_SIZE)) + "," +
              std::to_string(FloorDiv(col.y, CHUNK_SIZE)) +
              ") queue=" + (dequeued_priority ? "priority" : "fifo") +
              " remaining=" + std::to_string(queue_size_after_dequeue));
    }
    int relight_min = world.ProceduralTemplate.MinHeight;
    int relight_max = max_y;
    const auto band = RelightMarkers.FindBand(col, RelightBandKind::Queued);
    const bool queued_band_defined = band.has_value();
    glm::ivec2 queued_band(world.ProceduralTemplate.MinHeight, max_y);
    if (band)
    {
      queued_band = *band;
      relight_min =
          std::max(world.ProceduralTemplate.MinHeight, band->x);
      relight_max = std::min(max_y, band->y);
      RelightMarkers.EraseBand(col, RelightBandKind::Queued);
      if (relight_max < relight_min)
      {
        relight_min = world.ProceduralTemplate.MinHeight;
        relight_max = max_y;
      }
    }
    const glm::ivec2 ground_xz(FloorDiv(col.x, CHUNK_SIZE),
                               FloorDiv(col.y, CHUNK_SIZE));
    bool exact_draw_gate_band = false;
    bool exact_first_mesh_band = false;
    const bool exact_boundary_dependency_band =
        RelightMarkers.HasBoundary(col);
    const auto retire_boundary_capture = [&]()
    {
      // A different band's capture can leave the deferred exact request live.
      if (exact_boundary_dependency_band &&
          DeferredFarRelightColumns.count(ground_xz) == 0 &&
          PendingTerrainColumnRelightKeys.count(col) == 0)
        RelightMarkers.EraseBoundary(col);
    };
    int retained_band_min = -1;
    int retained_band_max = -1;
    if (async_bg)
    {
      if (const auto visible_band = RelightMarkers.FindBand(col, RelightBandKind::DrawGate))
      {
        const int exact_min =
            std::max(world.ProceduralTemplate.MinHeight, visible_band->x);
        const int exact_max = std::min(max_y, visible_band->y);
        if (exact_max >= exact_min)
        {
          exact_draw_gate_band = true;
          if (queued_band_defined && queued_band != *visible_band)
          {
            retained_band_min =
                std::max(world.ProceduralTemplate.MinHeight, queued_band.x);
            retained_band_max = std::min(max_y, queued_band.y);
          }
          else if (queued_band_defined &&
                   world.IsPendingLightBeforeMesh(ground_xz))
          {
            retained_band_min =
                std::max(world.ProceduralTemplate.MinHeight, queued_band.x);
            retained_band_max = std::min(max_y, queued_band.y);
          }
          else if (!queued_band_defined)
          {
            retained_band_min = world.ProceduralTemplate.MinHeight;
            retained_band_max = max_y;
          }
          relight_min = exact_min;
          relight_max = exact_max;
        }
        else
        {
          RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
          DeferredVisibleDrawGateRelightYBands.erase(col);
        }
      }
    }
    if (!exact_draw_gate_band)
    {
      if (const auto first_mesh_band = RelightMarkers.FindBand(col, RelightBandKind::FirstMesh))
      {
        const int exact_min = std::max(world.ProceduralTemplate.MinHeight,
                                       first_mesh_band->x);
        const int exact_max = std::min(max_y, first_mesh_band->y);
        if (exact_max >= exact_min)
        {
          exact_first_mesh_band = true;
          // Multiple visible slice demands can coalesce under one column key.
          // Preserve the full owned interval; the surface clamp would otherwise
          // silently replace a missing FirstMesh slice with the surface slice.
          relight_min =
              queued_band_defined
                  ? std::min(std::max(world.ProceduralTemplate.MinHeight,
                                      queued_band.x),
                             exact_min)
                  : exact_min;
          relight_max =
              queued_band_defined
                  ? std::max(std::min(max_y, queued_band.y), exact_max)
                  : exact_max;
        }
        else
        {
          RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
        }
      }
    }
    // Surface scheduling is optional; durable requested work cannot be clipped.
    const int requested_relight_min = relight_min;
    const int requested_relight_max = relight_max;
    bool surface_band_adjusted = false;
    const int col_top_y = ColumnTopBlockY(world, ground_xz, max_y);
    if (!exact_draw_gate_band && !exact_first_mesh_band &&
        !exact_boundary_dependency_band &&
        !world.IsPendingLightBeforeMesh(ground_xz))
    {
      const auto col_band = RelightSurfaceBandForColumn(
          focus_block.y, col_top_y, CHUNK_SIZE, max_y, relight_min, relight_max,
          world.ProceduralTemplate.MinHeight);
      surface_band_adjusted =
          col_band.first != relight_min || col_band.second != relight_max;
      relight_min = col_band.first;
      relight_max = col_band.second;
    }
    if (relight_max < relight_min)
    {
      auto &telem = world.GetPhysicsTelemetryMutable();
      if (ColumnSurfaceBandNeedsRelight(world, ground_xz, surface_band_min,
                                        surface_band_max))
      {
        relight_min = surface_band_min;
        relight_max = surface_band_max;
        surface_band_adjusted = true;
        ++telem.RelightSkippedUndergroundN;
        world.TryNotePendingLightBeforeMesh(
            glm::ivec3(ground_xz.x, 0, ground_xz.y), relight_min, relight_max,
            __FUNCTION__);
      }
      else if (world.HasCurrentColumnLightCoverage(
                   ground_xz, requested_relight_min, requested_relight_max))
      {
        if (audit_relight)
        {
          CubatariumLogInfo(
              "RelightAudit",
              "capture discard column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) +
                  ") reason=surface_band_no_relight_needed requested=" +
                  std::to_string(requested_relight_min) + ":" +
                  std::to_string(requested_relight_max));
        }
        world.ClearPendingLightBeforeMesh(ground_xz);
        ++telem.RelightFalseClearN;
        PendingTerrainColumnRelightKeys.erase(col);
        RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
        RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
        retire_boundary_capture();
        DeferredVisibleDrawGateRelightYBands.erase(col);
        sel.EarlyReturn = true;
        sel.ContinueDrain = skipped_inflight < std::max(8, max_bg_columns * 4);
        return false;
      }
      else
      {
        // Surface heuristics cannot discard an unproven underground band.
        relight_min = requested_relight_min;
        relight_max = requested_relight_max;
        surface_band_adjusted = false;
        world.NotePendingLightBeforeMesh({ground_xz.x, 0, ground_xz.y},
                                         relight_min, relight_max,
                                         "retain_unproven_underground");
      }
    }
    sel.Col = col;
    sel.GroundXz = ground_xz;
    sel.QueuedBand = queued_band;
    sel.QueuedBandDefined = queued_band_defined;
    sel.ExactDrawGateBand = exact_draw_gate_band;
    sel.ExactFirstMeshBand = exact_first_mesh_band;
    sel.ExactBoundaryDependencyBand = exact_boundary_dependency_band;
    sel.SurfaceBandAdjusted = surface_band_adjusted;
    sel.RelightMin = relight_min;
    sel.RelightMax = relight_max;
    sel.RequestedRelightMin = requested_relight_min;
    sel.RequestedRelightMax = requested_relight_max;
    sel.ColTopY = col_top_y;
    sel.HorizDist = std::max(std::abs(ground_xz.x - focus_horiz.x),
                             std::abs(ground_xz.y - focus_horiz.z));
    ApplyTopDownBandSplitAndFinalizeDedup(world, ctx, sel, retained_band_min,
                                          retained_band_max);
    return true;
}

void UTerrainRelightQueue::ApplyTopDownBandSplitAndFinalizeDedup(
    UWorld &world, const DrainContext &ctx, ColumnDrainSelection &sel,
    int retained_band_min, int retained_band_max)
{
    const bool async_bg = ctx.AsyncBg;
    const int focus_radius = ctx.FocusRadius;
    const int pending_light_focus_n = ctx.PendingLightFocusN;
    const bool visual_holes = ctx.VisualHoles;
    const bool enter_fov_lit = ctx.EnterFovLit;
    const int vb_no_ticket_n = ctx.VbNoTicketN;
    const int vb_focus_n = ctx.VbFocusN;
    const bool moving = ctx.Moving;
    const int band_cy = ctx.BandCy;
    const glm::ivec2 ground_xz = sel.GroundXz;
    const bool exact_draw_gate_band = sel.ExactDrawGateBand;
    const bool exact_first_mesh_band = sel.ExactFirstMeshBand;
    const int horiz_dist = sel.HorizDist;
    int &relight_min = sel.RelightMin;
    int &relight_max = sel.RelightMax;
    int &remainder_min = sel.RemainderMin;
    int &remainder_max = sel.RemainderMax;
    bool &has_remainder = sel.HasRemainder;
    bool &finalize_gate = sel.FinalizeGate;
    remainder_min = 0;
    remainder_max = 0;
    has_remainder = false;
    finalize_gate = true;
    if (exact_draw_gate_band)
    {
      // This capture settles only the rejected slice. Preserve the coalesced
      // column work and never clear its wider PendingLight obligation here.
      remainder_min = retained_band_min;
      remainder_max = retained_band_max;
      has_remainder = true;
      finalize_gate = false;
    }
    // P2: miss nh≤2 prefers one surface finalize Capture (no partial Y-band).
    // Rim nh=3–4 keeps split. Era41b: enter FOV lit always finalizes.
    const auto &phys_miss = world.GetPhysicsTelemetry();
    int &telemetry_mismatch_frames = TelemetryMismatchFrames;
    if (phys_miss.FocusMissingMesh > 0 && phys_miss.NearMeshRepairPressure == 0 &&
        phys_miss.MissHoriz >= 3 && phys_miss.MissHoriz <= 4)
    {
      ++telemetry_mismatch_frames;
    }
    else
    {
      telemetry_mismatch_frames = 0;
    }
    const bool mismatch_finalize_kick =
        ShouldForceMissFinalizeOnTelemetryMismatch(
            phys_miss.FocusMissingMesh > 0, phys_miss.NearMeshRepairPressure > 0,
            phys_miss.MissHoriz, telemetry_mismatch_frames) ||
        ShouldForceMissFinalizeOnStandWitnessStuck(
            !moving, phys_miss.FocusMissingMesh > 0,
            phys_miss.MissWitnessAgeFramesReport);
    const int finalize_ring =
        moving ? kVisualStageNearFovHoriz : kVisualStageLitDrawableHoriz;
    const bool miss_finalize_band =
        enter_fov_lit || mismatch_finalize_kick ||
        (visual_holes &&
         ShouldPreferMissFinalizeBand(horiz_dist, finalize_ring)) ||
        ShouldFinalizeRelightUnderPlPressure(pending_light_focus_n, horiz_dist,
                                             focus_radius) ||
        ShouldFinalizeRelightUnderVbPressure(vb_no_ticket_n, horiz_dist) ||
        ShouldFinalizeRelightUnderVbSteadyPressure(
            vb_focus_n, pending_light_focus_n, horiz_dist);
    if (!exact_draw_gate_band && !exact_first_mesh_band && async_bg &&
        band_cy > 0 && !miss_finalize_band)
    {
      const int band_h = band_cy * CHUNK_SIZE;
      // Idle focus requests can rebuild the same full band every tick,
      // even without a boundary marker. Resume below proven slices for
      // either producer, or the lower pending sections never get a turn.
      if (const auto pending = world.PendingLightBeforeMesh.find(ground_xz);
          !moving && pending != world.PendingLightBeforeMesh.end())
      {
        relight_max = cutum::PendingBoundaryCaptureTop(
            relight_min, relight_max, band_h, [&](int low, int high)
            {
              return world.HasCurrentColumnLightCoverage(ground_xz, low, high);
            }, pending->second.max_y);
      }
      const int span = relight_max - relight_min;
      if (span > band_h)
      {
        const int band_min = std::max(relight_min, relight_max - band_h + 1);
        if (band_min > relight_min)
        {
          remainder_min = relight_min;
          remainder_max = band_min - 1;
          has_remainder = true;
          relight_min = band_min;
          finalize_gate = false;
        }
      }
    }
    {
      auto &telem = world.GetPhysicsTelemetryMutable();
      telem.RelightCaptureColHoriz = horiz_dist;
      if (finalize_gate)
      {
        const uint64_t epoch = world.GetStreamingFrameEpoch();
        const auto owner = world.PendingLightBeforeMesh.find(ground_xz);
        const auto last_finalize_epoch = owner != world.PendingLightBeforeMesh.end()
            ? owner->second.last_finalize_epoch : std::nullopt;
        const bool band_needs = ColumnSurfaceBandNeedsRelight(
            world, ground_xz, relight_min, relight_max);
        const auto &cap_telem = world.GetPhysicsTelemetry();
        const bool consume_mode = IsTicketedVbConsumeMode(
            cap_telem.VisibleBlackNoTicketN, cap_telem.VisibleBlackFocusN,
            cap_telem.VisibleBlackStalledN);
        const bool plateau_suppress = ShouldSuppressPendingLightNote(
            cap_telem.VisibleBlackNoTicketN, pending_light_focus_n,
            cap_telem.VisibleBlackFocusN);
        const bool consume_finalize_carve = consume_mode && band_needs;
        if (!exact_first_mesh_band && plateau_suppress &&
            cap_telem.RelightApplyNPrev == 0 &&
            world.IsAsyncRelightColumnInFlight(ground_xz) &&
            !consume_finalize_carve)
        {
          finalize_gate = false;
          ++telem.RelightFinalizeDedupN;
        }
        else if (!exact_first_mesh_band &&
                 last_finalize_epoch && epoch >= *last_finalize_epoch &&
                 epoch - *last_finalize_epoch < 4 && !band_needs &&
                 !consume_finalize_carve)
        {
          finalize_gate = false;
          ++telem.RelightFinalizeDedupN;
        }
      }
      telem.RelightCaptureFinalize = finalize_gate ? 1 : 0;
      const int span_y = std::max(0, relight_max - relight_min + 1);
      telem.RelightCaptureBandCySpan = (span_y + CHUNK_SIZE - 1) / CHUNK_SIZE;
    }
}

bool UTerrainRelightQueue::SubmitAndRequeueColumn(
    UWorld &world, int max_bg_columns, DrainContext &ctx,
    const ColumnDrainSelection &sel,
    RelightCapturePass<glm::ivec2> &capture_pass, int &skipped_inflight)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

  const glm::ivec2 col = sel.Col;
  const glm::ivec2 ground_xz = sel.GroundXz;
  const glm::ivec2 queued_band = sel.QueuedBand;
  const bool queued_band_defined = sel.QueuedBandDefined;
  const bool exact_draw_gate_band = sel.ExactDrawGateBand;
  const bool exact_first_mesh_band = sel.ExactFirstMeshBand;
  const bool exact_boundary_dependency_band = sel.ExactBoundaryDependencyBand;
  const bool surface_band_adjusted = sel.SurfaceBandAdjusted;
  bool has_remainder = sel.HasRemainder;
  const bool finalize_gate = sel.FinalizeGate;
  const int relight_min = sel.RelightMin;
  const int relight_max = sel.RelightMax;
  const int requested_relight_min = sel.RequestedRelightMin;
  const int requested_relight_max = sel.RequestedRelightMax;
  const int remainder_min = sel.RemainderMin;
  const int remainder_max = sel.RemainderMax;
  const int col_top_y = sel.ColTopY;
  const int horiz_dist = sel.HorizDist;
  const auto retire_boundary_capture = [&]()
  {
    if (exact_boundary_dependency_band &&
        DeferredFarRelightColumns.count(ground_xz) == 0 &&
        PendingTerrainColumnRelightKeys.count(col) == 0)
    {
      RelightMarkers.EraseBoundary(col);
    }
  };
    if (async_bg && world.IsAsyncRelightColumnInFlight(ground_xz))
    {
      // Ghost InFlight (worker count 0) — reconcile then fall through.
      // Live in-flight: requeue at end; never erase Keys (Keys-without-deque
      // ghosts blocked MarkRelit with pendf plateau / relight_drain≈0).
      world.ReconcileAsyncRelightColumnInFlight();
      if (world.IsAsyncRelightColumnInFlight(ground_xz) &&
          world.GetAsyncRelightInFlightCount() > 0)
      {
        if (has_remainder)
        {
          RelightMarkers.SetBand(col, RelightBandKind::Queued, {remainder_min, remainder_max});
        }
        else if (relight_min > world.ProceduralTemplate.MinHeight ||
                 relight_max < max_y)
        {
          RelightMarkers.SetBand(col, RelightBandKind::Queued, {relight_min, relight_max});
        }
        // ColdApply A5: do not push_back a second deque entry if already keyed.
        if (PendingTerrainColumnRelightKeys.insert(col).second)
        {
          PendingTerrainColumnRelightsPriority.push_back(col);
        }
        else
        {
          PromoteTerrainColumnRelight(col);
        }
        if (audit_relight)
        {
          CubatariumLogInfo(
              "RelightAudit",
              "capture requeue column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) + ") reason=inflight queue=" +
                  std::to_string(PendingTerrainColumnRelightKeys.count(col)) +
                  " fifo=" +
                  std::to_string(GetPendingTerrainColumnRelightCount()));
        }
        ++skipped_inflight;
        capture_telem.RelightCaptureStopReason = 9;
        ++capture_telem.RelightCaptureInflightScanN;
        return skipped_inflight < std::max(8, max_bg_columns * 4);
      }
    }
    if (frame_ms_so_far >= capture_hot_skip_ms && async_bg &&
        draw_gate_target_pinned &&
        std::find(draw_gate_target_keys.begin(), draw_gate_target_keys.end(),
                  col) != draw_gate_target_keys.end())
    {
      world.GetPhysicsTelemetryMutable().RelightCaptureHotSkipDrawGate = 1;
    }
    TraceMeshRelight(&world, RelightMarkers, ground_xz,
                     GetPendingTerrainColumnRelightCount(), "submit",
                     async_bg ? "async" : "sync", horiz_dist);
    if (exact_draw_gate_band)
    {
      // Keep the precise rejected slice attached while the request is merely
      // dequeued or requeued behind in-flight work. It is consumed only when
      // the corresponding relight job is actually submitted below.
      RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
    }
    if (exact_first_mesh_band)
    {
      RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
    }
    DeferredVisibleDrawGateRelightYBands.erase(col);
    PendingTerrainColumnRelightKeys.erase(col);
    const auto capture_t0 = std::chrono::high_resolution_clock::now();
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "capture submit column=(" + std::to_string(ground_xz.x) + "," +
              std::to_string(ground_xz.y) +
              ") band=" + std::to_string(relight_min) + ":" +
              std::to_string(relight_max) + " queued=" +
              (queued_band_defined ? (std::to_string(queued_band.x) + ":" +
                                      std::to_string(queued_band.y))
                                   : std::string("none")) +
              " requested=" + std::to_string(requested_relight_min) + ":" +
              std::to_string(requested_relight_max) +
              " surface_adjusted=" + std::to_string(surface_band_adjusted) +
              " focus_y=" + std::to_string(focus_block.y) +
              " column_top=" + std::to_string(col_top_y) +
              " finalize=" + std::to_string(finalize_gate) +
              " draw_gate=" + std::to_string(exact_draw_gate_band) +
              " first_mesh_exact=" + std::to_string(exact_first_mesh_band) +
              " boundary_exact=" +
              std::to_string(exact_boundary_dependency_band) +
              " horiz=" + std::to_string(horiz_dist) +
              " fifo=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
              " inflight=" +
              std::to_string(world.GetAsyncRelightInFlightCount()));
    }
    if (async_bg)
    {
      world.EnqueueAsyncTerrainColumnRelight(
          col.x, col.y, relight_min, relight_max, true, true, finalize_gate,
          exact_draw_gate_band,
          exact_boundary_dependency_band ? "boundary_dependency"
                                         : "streaming_fifo");
    }
    else
    {
      world.RelightTerrainColumn(col.x, col.y, relight_min, relight_max, false);
    }
    // Enqueue also accepts an unchanged transient calculation or an
    // already deferred request without starting an asynchronous job.
    const bool submitted = !async_bg || world.IsAsyncRelightColumnInFlight(ground_xz);
    retire_boundary_capture();
    if (submitted && finalize_gate)
    {
      // Only unfinished light work can benefit from this short retry delay.
      const auto owner = world.PendingLightBeforeMesh.find(ground_xz);
      if (owner != world.PendingLightBeforeMesh.end())
        owner->second.last_finalize_epoch = world.GetStreamingFrameEpoch();
    }
    // A sliced job owns only its captured band. Retain every unproved
    // remainder, including negative sections below the surface heuristic.
    if (has_remainder && world.HasCurrentColumnLightCoverage(
                             ground_xz, remainder_min, remainder_max))
      has_remainder = false;
    if (has_remainder)
    {
      RelightMarkers.MarkBoundary(col);
      // SoftDefer: remainder band must stay hot within focus, otherwise
      // finalize_pending_gate=true can be starved and PendingLight keeps
      // rising while mesh_async stays at 0.
      const bool remainder_priority = horiz_dist <= focus_radius;
      // ColdFix / RateMatch R1: stash when Apply-capacity depth is full.
      const auto &telem = world.GetPhysicsTelemetry();
      const bool consume_mode = IsTicketedVbConsumeMode(
          telem.VisibleBlackNoTicketN, telem.VisibleBlackFocusN,
          telem.VisibleBlackStalledN, moving);
      const double unit_ms_prev =
          telem.RelightApplyNPrev > 0
              ? (telem.RelightApplyMsPrev /
                 static_cast<double>(telem.RelightApplyNPrev))
              : telem.RelightApplyMsPrev;
      const double light_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyLightMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      const double install_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyInstallMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      const int depth_cap = RelightCapturePipelineDepthCap(
          telem.RelightApplyNPrev, max_inflight,
          static_cast<double>(tune.MissReservedMs), unit_ms_prev, light_unit,
          install_unit, static_cast<int>(world.GetRelightCompletedSize()),
          telem.RelightFifoN, tune.RelightFifoSoftCap, telem.PendingLightN,
          consume_mode);
      const bool depth_full = !ShouldAdmitRelightCapture(
          static_cast<int>(world.GetRelightCompletedSize()),
          world.GetAsyncRelightInFlightCount(), depth_cap);
      if (depth_full && PendingTerrainColumnRelightKeys.count(col) == 0 &&
          GetPendingTerrainColumnRelightCount() < kTerrainRelightFifoCapacity)
      {
        RelightMarkers.SetBand(col, RelightBandKind::Queued, {remainder_min, remainder_max});
        PendingTerrainColumnRelightKeys.insert(col);
        if (remainder_priority)
        {
          PendingTerrainColumnRelightsPriority.push_back(col);
        }
        else
        {
          PendingTerrainColumnRelights.push_back(col);
        }
      }
      else
      {
        EnqueueTerrainColumnRelight(col.x, col.y, remainder_priority,
                                    remainder_min, remainder_max, __FUNCTION__,
                                    &world);
      }
    }
    const double capture_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - capture_t0)
            .count();
    capture_pass.Record(col, submitted);
    capture_telem.RelightCaptureStopReason = 10;
    // One expensive Capture consumes the frame budget — stop the loop.
    if (capture_ms >= capture_drain_budget_ms)
    {
      return false;
    }
    return true;

}

bool UTerrainRelightQueue::DrainOneColumn(
    UWorld &world, int max_bg_columns, DrainContext &ctx,
    RelightCapturePass<glm::ivec2> &capture_pass, int &skipped_inflight)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight = ctx.AuditRelight;
  const int max_y = ctx.MaxY;
  const glm::ivec3 focus_block = ctx.FocusBlock;
  const int surface_band_min = ctx.SurfaceBandMin;
  const int surface_band_max = ctx.SurfaceBandMax;
  const bool async_bg = ctx.AsyncBg;
  const glm::ivec3 focus_chunk = ctx.FocusChunk;
  const int relight_retention_radius = ctx.RelightRetentionRadius;
  const glm::ivec3 focus_horiz = ctx.FocusHoriz;
  const int focus_radius = ctx.FocusRadius;
  const int pending_light_focus_n = ctx.PendingLightFocusN;
  const int near_fov_pending_light_n = ctx.NearFovPendingLightN;
  const bool focus_pending_high = ctx.FocusPendingHigh;
  const bool focus_pending_mid = ctx.FocusPendingMid;
  const bool visual_holes = ctx.VisualHoles;
  const bool idle_recovery = ctx.IdleRecovery;
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = ctx.EnterFovLit;
  const int vb_no_ticket_n = ctx.VbNoTicketN;
  const int vb_focus_n = ctx.VbFocusN;
  const int max_inflight = ctx.MaxInflight;
  const bool moving = ctx.Moving;
  bool &hold_nh2 = ctx.HoldNh2;
  bool &draw_gate_target_pinned = ctx.DrawGateTargetPinned;
  double &capture_drain_budget_ms = ctx.CaptureDrainBudgetMs;
  double &capture_hot_skip_ms = ctx.CaptureHotSkipMs;
  double &frame_ms_so_far = ctx.FrameMsSoFar;
  int &bg_cap = ctx.BgCap;
  int &band_cy = ctx.BandCy;
  auto &draw_gate_target_keys = ScratchDrawGateTargetKeys;
  (void)capture_telem; (void)audit_relight; (void)max_y; (void)focus_block;
  (void)surface_band_min; (void)surface_band_max; (void)async_bg; (void)focus_chunk;
  (void)relight_retention_radius; (void)focus_horiz; (void)focus_radius;
  (void)pending_light_focus_n; (void)near_fov_pending_light_n;
  (void)focus_pending_high; (void)focus_pending_mid; (void)visual_holes;
  (void)idle_recovery; (void)tune; (void)enter_fov_lit; (void)vb_no_ticket_n;
  (void)vb_focus_n; (void)max_inflight; (void)moving; (void)hold_nh2;
  (void)draw_gate_target_pinned; (void)capture_drain_budget_ms;
  (void)capture_hot_skip_ms; (void)frame_ms_so_far; (void)bg_cap; (void)band_cy;
  (void)draw_gate_target_keys;

    if (capture_pass.Captures() >= bg_cap || !capture_pass.CanContinue())
    {
      capture_telem.RelightCaptureStopReason = 3;
      return false;
    }
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - ctx.DrainLoopT0)
            .count();
    if (elapsed_ms >= capture_drain_budget_ms)
    {
      capture_telem.RelightCaptureStopReason = 4;
      return false;
    }
    // Frame already far over Capture budget (sticky hitch) — skip this frame.
    // SoftDefer hole exception: cruise wall often 40–200ms from stream, so the
    // hot-frame skip starved Capture (fifo~96, rd≈0, miss=1 16s+).
    // SoftDefer hole: async enqueue is cheap — always allow one even on hot
    // frames (startup wall 280–450 blocked @sync_skip and plated cold=6). Sync
    // Capture still skips when wall ≥ CaptureSyncSkipWallMs.
    if (capture_pass.Captures() == 0 && frame_ms_so_far >= capture_hot_skip_ms)
    {
      const bool soft_defer_hole = visual_holes && focus_pending_mid;
      // Era40: miss rim (horiz<=4) also bypasses hot-frame Capture skip.
      const bool miss_rim_pin =
          visual_holes &&
          ShouldPreferMissFinalizeBand(world.GetPhysicsTelemetry().MissHoriz,
                                       moving ? kVisualStageNearFovHoriz
                                              : kVisualStageLitDrawableHoriz);
      // Idle PendingLight progress (TD-ARCH-010): when holes=0 the SoftDefer
      // exception never fired and FIFO stalled. Allow one Capture/enqueue if
      // inflight is empty and wall is not catastrophic.
      const bool idle_pending_progress =
          !moving && focus_pending_mid &&
          world.GetAsyncRelightInFlightCount() == 0 &&
          frame_ms_so_far <
              static_cast<double>(tune.CaptureIdlePendingMaxWallMs);
      const bool draw_gate_hot_bypass =
          async_bg && draw_gate_target_pinned &&
          std::any_of(
              draw_gate_target_keys.begin(), draw_gate_target_keys.end(),
              [&](glm::ivec2 target_key)
              {
                return PendingTerrainColumnRelightKeys.count(target_key) != 0 ||
                       DeferredVisibleDrawGateRelightYBands.count(target_key) !=
                           0;
              });
      if (!enter_fov_lit && !soft_defer_hole && !miss_rim_pin &&
          !idle_pending_progress && !draw_gate_hot_bypass)
      {
        capture_telem.RelightCaptureStopReason = 5;
        return false;
      }
      if (!async_bg &&
          frame_ms_so_far >= static_cast<double>(tune.CaptureSyncSkipWallMs) &&
          !idle_pending_progress)
      {
        capture_telem.RelightCaptureStopReason = 6;
        return false;
      }
    }
    const int inflight_now = world.GetAsyncRelightInFlightCount();
    capture_telem.RelightCaptureInFlightN = inflight_now;
    // Keep the FIFO entry and its exact band until World can own it.
    // Only the main thread admits new World requests.
    if (async_bg && (inflight_now >= max_inflight || !world.HasAsyncRelightAdmissionRoom()))
    {
      capture_telem.RelightCaptureStopReason = 7;
      return false;
    }
    if (async_bg && GetPendingTerrainColumnRelightCount() != 0)
    {
      // Generation and meshing share these slots with relight. Keep the
      // priority, exact band and boundary marker in the FIFO while full.
      // The builder still acquires its own slot and handles a racing denial.
      const auto pool = UPipelineAdmission::Get().ReadReservations();
      if (pool.work_slots >= pool.work_slot_limit)
      {
        const auto front = !PendingTerrainColumnRelightsPriority.empty()
                               ? PendingTerrainColumnRelightsPriority.front()
                               : PendingTerrainColumnRelights.front();
        TraceMeshRelight(&world, RelightMarkers, front / CHUNK_SIZE,
                         GetPendingTerrainColumnRelightCount(), "wait", "worker_slots");
        capture_telem.RelightCaptureStopReason = 7;
        return false;
      }
    }
    PrioritizeNearestTerrainColumnRelight(
        world, focus_chunk, RelightMissPinMaxHoriz(), /*scan_cap=*/64, async_bg);
    bool dequeued_priority = false;
    const auto next_column = cutum::PopRelightColumn(
        PendingTerrainColumnRelightsPriority, PendingTerrainColumnRelights,
        [&](glm::ivec2 key)
        {
          const glm::ivec2 column(FloorDiv(key.x, CHUNK_SIZE), FloorDiv(key.y, CHUNK_SIZE));
          if (capture_pass.Waiting(key) ||
              (async_bg && world.IsAsyncRelightColumnInFlight(column)))
            return RelightQueueDecision::Wait;
          if (HasTerrainRelightCaptureInput(world, column, async_bg))
            return RelightQueueDecision::Capture;
          if (!world.Streaming || world.Streaming->HasColumnWorkRetentionOwner(
                                      world, column, focus_chunk, relight_retention_radius))
            return RelightQueueDecision::Wait;
          RetireTerrainRelightColumnState(key, "capture_outside_interest");
          return RelightQueueDecision::Retire;
        },
        dequeued_priority);
    if (!next_column)
    {
      capture_telem.RelightCaptureStopReason = 8;
      return false;
    }

  ColumnDrainSelection sel{};
  if (!SelectAndAdjustBandForColumn(world, max_bg_columns, ctx, *next_column,
                                    dequeued_priority, sel, skipped_inflight))
  {
    return sel.EarlyReturn ? sel.ContinueDrain : false;
  }
  return SubmitAndRequeueColumn(world, max_bg_columns, ctx, sel, capture_pass,
                                skipped_inflight);
}

void UTerrainRelightQueue::DrainTerrainColumnRelights(UWorld &world,
                                                      int max_bg_columns)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  capture_telem.RelightCaptureStopReason = 0;
  capture_telem.RelightCaptureInFlightN = world.GetAsyncRelightInFlightCount();
  capture_telem.RelightCaptureInFlightLimit = 0;
  capture_telem.RelightCaptureInflightScanN = 0;
  if (world.BlocksAsyncRelightDrain())
  {
    capture_telem.RelightCaptureStopReason = 1;
    LogCaptureState(world, "blocked", max_bg_columns, 0);
    return;
  }
  capture_telem.RelightCaptureHotSkipDrawGate = 0;
  {
    const glm::ivec3 focus_chunk =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    RelightFifoTrimFocusValid = true;
    RelightFifoTrimFocusCx = focus_chunk.x;
    RelightFifoTrimFocusCz = focus_chunk.z;
    const glm::ivec3 focus_horiz(focus_chunk.x, 0, focus_chunk.z);
    AdmitDeferredFarRelightColumns(
        world, focus_horiz,
        DeferredRelightServiceRadius(world.GetStreamingFocusRadius()));
  }
  {
    const auto &phys = world.GetPhysicsTelemetry();
    const auto &exec = world.GetColumnFlowExecutor();
    if (exec.HasPromoteRelightHold())
    {
      SetRelightFifoPin(exec.GetPromoteRelightHoldColumn(), true);
    }
    else
    {
      SetRelightFifoPin(
          glm::ivec2(phys.MissCx, phys.MissCz),
          phys.FocusMissingMesh > 0 &&
              ShouldHoldPinnedRelightWitness(phys.MissHoriz, true, true));
    }
  }
  if (max_bg_columns <= 0)
  {
    capture_telem.RelightCaptureStopReason = 2;
    LogCaptureState(world, "no_budget", max_bg_columns, 0);
    HarvestFifoOverflow(world);
    return;
  }
  world.ReconcileAsyncRelightColumnInFlight();

  DrainContext ctx{};
  ctx.AuditRelight = IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  ctx.MaxY = world.ProceduralTemplate.MaxHeight;
  ctx.FocusBlock = world.GetPreferredLoadFocusBlock();
  ctx.SurfaceBandMin = RelightSurfaceBandMinY(
      ctx.FocusBlock.y, CHUNK_SIZE, world.ProceduralTemplate.MinHeight);
  ctx.SurfaceBandMax = RelightSurfaceBandMaxY(
      ctx.FocusBlock.y, CHUNK_SIZE, ctx.MaxY, ctx.MaxY,
      world.ProceduralTemplate.MinHeight);
  ctx.AsyncBg = world.ProceduralTemplate.AsyncRelight &&
                !world.IsLightingRelightDeferred() &&
                world.AllowsAsyncLighting();
  ctx.FocusChunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  ctx.RelightRetentionRadius =
      world.Streaming
          ? world.Streaming->GetColumnWorkRetentionRadius(world, ctx.FocusChunk)
          : 0;
  ctx.FocusHoriz = glm::ivec3(ctx.FocusChunk.x, 0, ctx.FocusChunk.z);
  ctx.FocusRadius = world.GetStreamingFocusRadius();
  ctx.PendingLightFocusN =
      world.CountPendingLightBeforeMeshNear(ctx.FocusHoriz, ctx.FocusRadius);
  ctx.NearFovPendingLightN = world.CountPendingLightBeforeMeshNear(
      ctx.FocusHoriz, kVisualStageNearFovHoriz);
  ctx.FocusPendingHigh = ctx.PendingLightFocusN > 15;
  ctx.FocusPendingMid = ctx.PendingLightFocusN > 0;
  ctx.VisualHoles =
      world.MeshService &&
      world.MeshService->HasMissingGreedyMeshInHorizontalRadius(
          world.GetBlockWorld(), ctx.FocusHoriz, ctx.FocusRadius);
  ctx.Moving = world.GetLastMovementSpeed() >
               world.ProceduralTemplate.MovementPrefetchThreshold;
  ctx.IdleRecovery = !ctx.Moving && (ctx.FocusPendingMid || ctx.VisualHoles);
  const URuntimeTuning &tune = URuntimeTuning::Get();
  ctx.EnterFovLit = world.IsEnterFovLitPassActive();
  ctx.VbNoTicketN = world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
  ctx.VbFocusN = world.GetPhysicsTelemetry().VisibleBlackFocusN;
  int inflight_mult = 2;
  if (ctx.EnterFovLit)
  {
    inflight_mult = (std::max)(3, tune.EnterFovLitInflightMult);
  }
  else if (ctx.FocusPendingHigh || ctx.VisualHoles)
  {
    inflight_mult = (std::max)(3, tune.RelightInflightMultHoles);
  }
  else if (ctx.IdleRecovery || ctx.FocusPendingMid)
  {
    inflight_mult = (std::max)(2, tune.RelightInflightMultHigh);
  }
  ctx.MaxInflight =
      ctx.AsyncBg ? std::clamp(world.ProceduralTemplate.RelightThreadCount, 1, 8) *
                        inflight_mult
                  : 0;
  capture_telem.RelightCaptureInFlightN = world.GetAsyncRelightInFlightCount();
  capture_telem.RelightCaptureInFlightLimit = ctx.MaxInflight;

  PrepareDrainPriorityAndPins(world, ctx);
  PinNearEmptyAndMissColumns(world, ctx);
  EscalatePostStopVbStuck(world, ctx);
  PromoteDrawGateTargetsForDrain(world, ctx);
  ComputeDrainCaptureBudget(world, max_bg_columns, ctx);

  RelightCapturePass<glm::ivec2> capture_pass;
  int skipped_inflight = 0;
  ctx.DrainLoopT0 = std::chrono::high_resolution_clock::now();
  while (DrainOneColumn(world, max_bg_columns, ctx, capture_pass,
                        skipped_inflight))
  {
  }
  LogCaptureState(world, "end", ctx.BgCap, capture_pass.Captures());
  HarvestFifoOverflow(world);
}

bool UTerrainRelightQueue::HasTerrainRelightCaptureInput(const UWorld &world, glm::ivec2 column,
                                                      bool async_capture) const
{
  const auto &blocks = world.GetBlockWorld();
  if (blocks.GetChunkManager().HasResidentTerrainColumn({column.x, 0, column.y}))
    return true;
  if (!async_capture || !world.MeshService)
    return false;

  // A geometry-free column can still produce a demanded physical AIR field.
  const auto &demand = world.GetRenderDemandStore();
  const auto epoch = world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const auto &profile = blocks.GetVerticalProfile();
  for (int cy = profile.MinChunkY(CHUNK_SIZE); cy <= profile.MaxChunkY(CHUNK_SIZE); ++cy)
  {
    const glm::ivec3 coord(column.x, cy, column.y);
    if (demand.HasLightSampleDemand(coord, epoch, world.GetStreamingFrameEpoch()) &&
        blocks.IsKnownAbsentAirChunk(coord))
      return true;
  }
  return false;
}

int UTerrainRelightQueue::GetPendingTerrainColumnRelightCount() const
{
  return static_cast<int>(PendingTerrainColumnRelights.size() +
                          PendingTerrainColumnRelightsPriority.size());
}

std::optional<RelightQueueStorage>
UTerrainRelightQueue::ReadRelightQueueStorage(
    const UWorldPersistence &persistence, const UWorld &world,
    const ColumnMetadataQueueBound &queue,
    const DeferredColumnAdmissionSource &deferred,
    const MarkerColumnAdmissionSource &markers) const noexcept
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto &m = queue.metadata;
  const auto d = deferred.ColumnsUpper(), n = markers.ColumnsUpper();
  const auto kinds = markers.MarkerEntriesUpper();
  if (!StlSourceStorage::SupportedProfile() || !d || !n || !kinds ||
      !persistence.IsColumnMetadataQueueBoundCurrent(world, m.ground, queue) ||
      !persistence.IsDeferredColumnAdmissionSourceCurrent(world, deferred) ||
      !persistence.IsMarkerColumnAdmissionSourceCurrent(world, markers) ||
      queue.shared_fifo_limit != 96 || queue.visible_limit != 8 ||
      m.fifo_entries != m.lanes[4] || m.lanes[3] > *d ||
      m.markers[1] > *n || m.markers[0] > *kinds)
    return std::nullopt;

  RelightQueueStorage out;
  // Each deque can retain its own peak. Two coordinates per block, plus
  // a partially occupied block at each end, fit a 64-slot doubling map.
  static_assert(sizeof(glm::ivec2) == 8);
  out.fifo = 2 * 64 * (2 * sizeof(glm::ivec2) + sizeof(void *));
  out.key_buckets = PendingTerrainColumnRelightKeys.bucket_count();
  out.visible_buckets = DeferredVisibleDrawGateRelightYBands.bucket_count();
  // Default MSVC hash growth from 8 to 64 to 512. Price the whole
  // bucket vector even after erasure, plus one sentinel per list.
  if (out.key_buckets > 512 || out.visible_buckets > 64)
    return std::nullopt;
  using Key = decltype(PendingTerrainColumnRelightKeys)::value_type;
  using Band = decltype(DeferredVisibleDrawGateRelightYBands)::value_type;
  StlSourceStorage keys, visible, total;
  keys.Buffer(512, 2 * sizeof(void *));
  keys.Add(97 * sizeof(std::_List_node<Key, void *>));
  visible.Buffer(64, 2 * sizeof(void *));
  visible.Add(9 * sizeof(std::_List_node<Band, void *>));
  out.keys = keys.bytes.requested;
  out.visible = visible.bytes.requested;

  using Far = decltype(DeferredFarRelightColumns)::value_type;
  out.deferred_node = sizeof(std::_Tree_node<Far, void *>);
  out.marker_node = UTerrainRelightMarkers::NodeWidth();
  // Individual small node requests. All marker bits share a column node.
  if (!out.marker_node || out.marker_node >= 4096 || out.deferred_node >= 4096 ||
      *d >= SIZE_MAX / out.deferred_node || *n >= SIZE_MAX / out.marker_node ||
      m.markers[2] != (m.markers[1] + 1) * out.marker_node)
    return std::nullopt;
  out.deferred = (*d + 1) * out.deferred_node;
  out.markers = (*n + 1) * out.marker_node;
  for (auto bytes : {out.fifo, out.keys, out.visible, out.deferred, out.markers})
    total.Add(bytes);
  if (!total.bytes.supported || total.bytes.overflow)
    return std::nullopt;
  out.retained_upper = total.bytes.requested;
  return out;
#else
  return std::nullopt;
#endif
}

TerrainRelightQueueSizes UTerrainRelightQueue::GetTerrainRelightQueueSizes() const
{
  return {PendingTerrainColumnRelights.size() + PendingTerrainColumnRelightsPriority.size(),
          PendingTerrainColumnRelightKeys.size(), DeferredFarRelightColumns.size(),
          DeferredVisibleDrawGateRelightYBands.size(), RelightMarkers.MarkerCount(),
          RelightMarkers.ColumnCount(), RelightMarkers.GetAllocationSnapshot().live_bytes};
}

bool UTerrainRelightQueue::IsTerrainColumnRelightQueued(
    glm::ivec2 world_block_key) const
{
  return PendingTerrainColumnRelightKeys.count(RelightColumnOrigin(world_block_key)) != 0;
}

int UTerrainRelightQueue::RetireTerrainRelightColumnState(glm::ivec2 world_block_key, const char *reason)
{
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  int removed = static_cast<int>(PendingTerrainColumnRelightKeys.erase(world_block_key));
  removed += EraseTerrainRelightMarkers(world_block_key);
  removed += DeferredVisibleDrawGateRelightYBands.erase(world_block_key);
  if (WorldContext)
  {
    const auto owner = WorldContext->PendingLightBeforeMesh.find(ground_xz);
    if (owner != WorldContext->PendingLightBeforeMesh.end() && owner->second.last_finalize_epoch)
    {
      owner->second.last_finalize_epoch.reset();
      ++removed;
    }
  }
  if (DeferredFarRelightColumns.count(ground_xz) != 0)
  {
    ClearDeferredFarRelightColumn(ground_xz, reason);
    ++removed;
  }
  if (RelightFifoPinValid && RelightFifoPinCx == ground_xz.x &&
      RelightFifoPinCz == ground_xz.y)
  {
    RelightFifoPinValid = false;
    ++removed;
  }
  return removed;
}

int UTerrainRelightQueue::CancelTerrainColumnRelight(glm::ivec2 world_block_key)
{
  world_block_key = RelightColumnOrigin(world_block_key);
  const auto remove_from_queue = [&](std::deque<glm::ivec2> &queue)
  {
    const auto before = queue.size();
    queue.erase(std::remove(queue.begin(), queue.end(), world_block_key), queue.end());
    return static_cast<int>(before - queue.size());
  };
  const int priority_removed = remove_from_queue(PendingTerrainColumnRelightsPriority);
  const int ordinary_removed = remove_from_queue(PendingTerrainColumnRelights);
  const int removed = priority_removed + ordinary_removed +
      RetireTerrainRelightColumnState(world_block_key, "column_evicted");
  if (removed > 0 && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const glm::ivec2 ground_xz = world_block_key / CHUNK_SIZE;
    CubatariumLogInfo("RelightAudit",
                      "cancel relight column=(" + std::to_string(ground_xz.x) +
                          "," + std::to_string(ground_xz.y) +
                          ") removed=" + std::to_string(removed));
  }
  return removed;
}

TerrainColumnRelightQueueInfo
UTerrainRelightQueue::GetTerrainColumnRelightQueueInfo(
    glm::ivec2 world_block_key) const
{
  world_block_key = RelightColumnOrigin(world_block_key);
  TerrainColumnRelightQueueInfo out{};
  out.keyed = PendingTerrainColumnRelightKeys.count(world_block_key) != 0;
  out.boundary_dependency = RelightMarkers.HasBoundary(world_block_key);
  out.deferred_visible =
      DeferredVisibleDrawGateRelightYBands.count(world_block_key) != 0;
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  const auto far_it = DeferredFarRelightColumns.find(ground_xz);
  out.deferred_far = far_it != DeferredFarRelightColumns.end();
  if (out.deferred_far)
  {
    out.priority = far_it->second.priority;
    out.y_band_defined = far_it->second.y_band.y >= far_it->second.y_band.x;
    out.min_world_y = far_it->second.y_band.x;
    out.max_world_y = far_it->second.y_band.y;
  }

  auto find_position = [&](const std::deque<glm::ivec2> &queue) -> int
  {
    const auto it = std::find(queue.begin(), queue.end(), world_block_key);
    return it == queue.end() ? -1 : static_cast<int>(it - queue.begin());
  };
  const int priority_index =
      find_position(PendingTerrainColumnRelightsPriority);
  if (priority_index >= 0)
  {
    out.priority = true;
    out.in_deque = true;
    out.queue_index = priority_index;
    out.queue_size =
        static_cast<int>(PendingTerrainColumnRelightsPriority.size());
  }
  else
  {
    const int far_index = find_position(PendingTerrainColumnRelights);
    if (far_index >= 0)
    {
      out.in_deque = true;
      out.queue_index = far_index;
      out.queue_size = static_cast<int>(PendingTerrainColumnRelights.size());
    }
  }

  if (const auto band = RelightMarkers.FindBand(world_block_key, RelightBandKind::Queued))
  {
    out.y_band_defined = true;
    out.min_world_y = band->x;
    out.max_world_y = band->y;
  }
  else if (const auto visible_it =
               DeferredVisibleDrawGateRelightYBands.find(world_block_key);
           visible_it != DeferredVisibleDrawGateRelightYBands.end())
  {
    out.y_band_defined = true;
    out.min_world_y = visible_it->second.x;
    out.max_world_y = visible_it->second.y;
  }
  // After displacement the deferred interval owns all merged heights. The
  // narrower first-mesh marker is only a fallback for an unknown interval.
  else if (const auto first_mesh_band =
               RelightMarkers.FindBand(world_block_key, RelightBandKind::FirstMesh);
           !out.y_band_defined && first_mesh_band)
  {
    out.y_band_defined = true;
    out.min_world_y = first_mesh_band->x;
    out.max_world_y = first_mesh_band->y;
  }
  return out;
}

int UTerrainRelightQueue::TrimFarRelightFifoFarthest(glm::ivec3 focus_ground,
                                                  int soft_cap,
                                                  int protect_horiz)
{
  RelightFifoTrimFocusValid = true;
  RelightFifoTrimFocusCx = focus_ground.x;
  RelightFifoTrimFocusCz = focus_ground.z;
  const int protect =
      protect_horiz >= 0 ? protect_horiz : RelightFifoTrimProtectHoriz();
  auto total_fifo = [this]()
  {
    return static_cast<int>(PendingTerrainColumnRelights.size() +
                            PendingTerrainColumnRelightsPriority.size());
  };
  if (soft_cap <= 0 || total_fifo() <= soft_cap)
  {
    return 0;
  }
  const int need = total_fifo() - soft_cap;
  // Phase 5.7.5 / 5.7R: max-heap farthest + survivor rebuild — O(N + D log N)
  // (no per-drop std::find/erase O(N·D)).
  struct HeapEntry
  {
    int dist{0};
    glm::ivec2 key{0};
    bool operator<(const HeapEntry &o) const { return dist < o.dist; }
  };
  auto push_unprotected =
      [&](const std::deque<glm::ivec2> &q, std::priority_queue<HeapEntry> &heap)
  {
    for (const glm::ivec2 &key : q)
    {
      const int cx = FloorDiv(key.x, CHUNK_SIZE);
      const int cz = FloorDiv(key.y, CHUNK_SIZE);
      const int dist = std::max(std::abs(cx - focus_ground.x),
                                std::abs(cz - focus_ground.z));
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              true, focus_ground.x, focus_ground.z, protect) ||
          dist <= RelightMissPinMaxHoriz())
      {
        continue;
      }
      heap.push(HeapEntry{dist, key});
    }
  };
  std::priority_queue<HeapEntry> far_heap;
  std::priority_queue<HeapEntry> prio_heap;
  push_unprotected(PendingTerrainColumnRelights, far_heap);
  push_unprotected(PendingTerrainColumnRelightsPriority, prio_heap);
  std::unordered_set<glm::ivec2, IVec2Hash> victims;
  victims.reserve(static_cast<size_t>(std::max(0, need)));
  auto take_victim = [&](std::priority_queue<HeapEntry> &heap) -> bool
  {
    while (!heap.empty())
    {
      const HeapEntry top = heap.top();
      heap.pop();
      const glm::ivec2 victim = top.key;
      const int cx = FloorDiv(victim.x, CHUNK_SIZE);
      const int cz = FloorDiv(victim.y, CHUNK_SIZE);
      const int dist = std::max(std::abs(cx - focus_ground.x),
                                std::abs(cz - focus_ground.z));
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              true, focus_ground.x, focus_ground.z, protect) ||
          dist <= RelightMissPinMaxHoriz())
      {
        continue;
      }
      if (!victims.insert(victim).second)
      {
        continue;
      }
      return true;
    }
    return false;
  };
  while (static_cast<int>(victims.size()) < need)
  {
    if (!PendingTerrainColumnRelights.empty() && take_victim(far_heap))
    {
      continue;
    }
    if (!PendingTerrainColumnRelightsPriority.empty() && take_victim(prio_heap))
    {
      continue;
    }
    ++RelightFifoProtectBlockN;
    break;
  }
  if (victims.empty())
  {
    return 0;
  }
  auto rebuild = [&](std::deque<glm::ivec2> &q, bool priority)
  {
    std::deque<glm::ivec2> kept;
    for (const glm::ivec2 &key : q)
    {
      if (victims.count(key) == 0)
      {
        kept.push_back(key);
      }
      else
      {
        PreserveRelightFifoVictimAsDeferred(key, priority, "farthest_trim");
        PendingTerrainColumnRelightKeys.erase(key);
        RelightMarkers.EraseBand(key, RelightBandKind::Queued);
      }
    }
    q.swap(kept);
  };
  rebuild(PendingTerrainColumnRelights, /*priority=*/false);
  rebuild(PendingTerrainColumnRelightsPriority, /*priority=*/true);
  return static_cast<int>(victims.size());
}

void UTerrainRelightQueue::ClearPendingRelights(const char *reason)
{
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const std::string reason_text = reason ? reason : "unspecified";
    CubatariumLogInfo(
        "RelightAudit",
        "clear pending relights reason=" + reason_text + " priority=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " fifo=" + std::to_string(PendingTerrainColumnRelights.size()) +
            " keyed=" + std::to_string(PendingTerrainColumnRelightKeys.size()) +
            " deferred_far=" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " deferred_visible=" +
            std::to_string(DeferredVisibleDrawGateRelightYBands.size()));
    const auto log_key = [&](const char *owner, glm::ivec2 world_key)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "clear pending relight key reason=" + reason_text +
              " owner=" + owner + " column=(" +
              std::to_string(FloorDiv(world_key.x, CHUNK_SIZE)) + "," +
              std::to_string(FloorDiv(world_key.y, CHUNK_SIZE)) + ")");
    };
    for (const auto &key : PendingTerrainColumnRelightsPriority)
    {
      log_key("priority", key);
    }
    for (const auto &key : PendingTerrainColumnRelights)
    {
      log_key("fifo", key);
    }
    for (const auto &entry : DeferredFarRelightColumns)
    {
      CubatariumLogInfo("RelightAudit",
                        "clear pending relight key reason=" + reason_text +
                            " owner=deferred_far column=(" +
                            std::to_string(entry.first.x) + "," +
                            std::to_string(entry.first.y) + ")");
    }
  }
  PendingTerrainColumnRelights.clear();
  PendingTerrainColumnRelightsPriority.clear();
  PendingTerrainColumnRelightKeys.clear();
  RelightMarkers.Clear();
  DeferredVisibleDrawGateRelightYBands.clear();
  DeferredFarRelightRetirement.Clear();
  DeferredFarRelightColumns.clear();
  DeferredColumnAdmissions.Cleared();
  if (WorldContext)
    for (auto &entry : WorldContext->PendingLightBeforeMesh)
      entry.second.last_finalize_epoch.reset();
  LastDeferredFarAgeServiceAttemptAt = {};
  LastDeferredFarAgeServiceWorldKey = {};
  LastDeferredFarAgeServiceWorldKeyValid = false;
}

std::optional<glm::ivec2> UTerrainRelightQueue::RelightBlockOrigin(
    glm::ivec2 column)
{
  const int64_t x = int64_t(column.x) * CHUNK_SIZE;
  const int64_t z = int64_t(column.y) * CHUNK_SIZE;
  if (x < (std::numeric_limits<int>::min)() ||
      x > (std::numeric_limits<int>::max)() ||
      z < (std::numeric_limits<int>::min)() ||
      z > (std::numeric_limits<int>::max)())
  {
    return std::nullopt;
  }
  return glm::ivec2(static_cast<int>(x), static_cast<int>(z));
}

} // namespace cutum
