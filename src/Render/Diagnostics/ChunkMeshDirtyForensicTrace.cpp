#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include <algorithm>
#include <chrono>

namespace cutum
{

void UChunkMeshCache::EmitDirtyTickForensicTraces(
    const UBlockWorld &world, int scheduled, int max_schedule_per_frame,
    int first_mesh_cap_base, int first_mesh_cap,
    int pre_first_mesh_schedule_limit, int max_pipeline,
    double snapshot_budget_ms,
    std::chrono::high_resolution_clock::time_point dirty_tick_t0)
{
  if (MeshFocusValid && UJobStageTrace::VisualBlackTraceEnabled())
  {
    struct PeakScheduleCaptureContext
    {
      UChunkMeshCache *cache{nullptr};
      const UBlockWorld *world{nullptr};
      int scheduled{0};
      int max_schedule{0};
      int pre_first_mesh_limit{0};
      int max_pipeline{0};
      double snapshot_budget_ms{0.0};
      std::chrono::high_resolution_clock::time_point tick_started{};
    } context{this,
              &world,
              scheduled,
              max_schedule_per_frame,
              pre_first_mesh_schedule_limit,
              max_pipeline,
              snapshot_budget_ms,
              dirty_tick_t0};
    const auto capture_peak_schedule = [](int32_t cx, int32_t cy, int32_t cz,
                                          uint8_t peak_kind, void *opaque)
    {
      auto *capture = static_cast<PeakScheduleCaptureContext *>(opaque);
      if (!capture || !capture->cache || !capture->world)
      {
        return;
      }
      UChunkMeshCache &cache = *capture->cache;
      const glm::ivec3 coord(cx, cy, cz);
      const UChunk *chunk = capture->world->GetChunkManager().GetChunk(coord);

      VisualBlackTraceRecord trace{};
      trace.sample_kind = 18;
      trace.camera_band_peak_kind = peak_kind;
      trace.camera_band_peak_schedule_phase = 0;
      trace.cause = 255; // End-of-tick snapshot, no try_schedule result.
      trace.cx = cx;
      trace.cy = cy;
      trace.cz = cz;
      trace.focus_cx = cache.MeshFocusGroundChunk.x;
      trace.focus_cz = cache.MeshFocusGroundChunk.z;
      trace.frame_epoch = cache.MeshFocusFrameEpoch;
      trace.renderer_target_resident = chunk ? 1 : 0;
      trace.incarnation = chunk ? chunk->GetIncarnation() : 0;
      trace.non_air_blocks = chunk ? chunk->GetNonAirCount() : 0;
      trace.mesh_revision = cache.MeshRevisions.Current(coord);
      const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
      trace.published_geom_rev = published.geom_rev;
      trace.published_light_rev = published.light_rev;
      trace.meshed_light_rev = cache.GetMeshedLightRevision(coord);
      trace.field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
      trace.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
          coord, trace.mesh_dirty_queue_index, trace.mesh_dirty_queue_size);
      trace.mesh_dirty_queue_age_frames =
          cache.Dirty.GetEnqueueAgeFrames(coord);

      const bool drawable = cache.HasDrawableGreedyMesh(coord);
      const bool builder_inflight =
          cache.AsyncBuilder && cache.AsyncBuilder->IsInFlight(coord);
      const bool gpu_apply = cache.IsPendingGpuApply(coord);
      const bool gpu_queued = cache.IsPendingGpuQueued(coord);
      const bool gpu_kicked = cache.IsPendingGpuKickedOrDispatched(coord);
      const bool gpu_extract = cache.GpuExtractInFlight.find(coord) !=
                               cache.GpuExtractInFlight.end();
      const bool soft_defer =
          cache.DeferMeshUntilLit && cache.DeferMeshUntilLit(coord);
      trace.mesh_work_owner_flags =
          (cache.Dirty.Contains(coord) ? 1u << 0 : 0u) |
          (builder_inflight ? 1u << 1 : 0u) |
          (cache.IsRemeshAfterApplyPending(coord) ? 1u << 2 : 0u) |
          (gpu_apply ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
          (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
          (cache.HasPendingCaptureWork(coord) ? 1u << 7 : 0u) |
          (cache.IsGeometryAwaitingLight(coord) ? 1u << 12 : 0u);
      trace.flags =
          (drawable ? 1u << 0 : 0u) |
          (cache.Dirty.IsPriorityRemesh(coord) ? 1u << 1 : 0u) |
          (cache.Dirty.IsFirstMesh(coord) ? 1u << 2 : 0u) |
          (cache.Dirty.Contains(coord) ? 1u << 3 : 0u) |
          (builder_inflight ? 1u << 4 : 0u) | (gpu_apply ? 1u << 5 : 0u) |
          (gpu_queued ? 1u << 6 : 0u) | (gpu_kicked ? 1u << 7 : 0u) |
          (gpu_extract ? 1u << 8 : 0u) | (soft_defer ? 1u << 9 : 0u) |
          (cache.StarveRemeshForHoles ? 1u << 10 : 0u) |
          (cache.EnterLitQuiesce ? 1u << 11 : 0u) |
          (cache.EnterGpuQuiesceDrain ? 1u << 12 : 0u) |
          (cache.AsyncBuilder && cache.AsyncBuilder->GetInFlightCount() >=
                                     capture->max_pipeline
               ? 1u << 13
               : 0u);
      trace.frontier_horiz_distance_chunks =
          std::max(MeshScheduleBudget::Axis(cx, cache.MeshFocusGroundChunk.x),
                   MeshScheduleBudget::Axis(cz, cache.MeshFocusGroundChunk.z));
      trace.frontier_vertical_distance_chunks =
          MeshScheduleBudget::Axis(cy, cache.MeshFocusGroundChunk.y);
      trace.frontier_max_schedule = capture->max_schedule;
      trace.frontier_first_mesh_cap_base =
          cache.WorkAdmission.enforce_schedule_lanes
              ? std::max(0, cache.WorkAdmission.first_mesh_schedule)
              : cache.WorkAdmission.first_mesh_schedule;
      trace.frontier_first_mesh_cap =
          cache.LastFirstMeshScheduleEffectiveCap_;
      trace.frontier_pre_first_mesh_limit = capture->pre_first_mesh_limit;
      trace.frontier_scheduled_this_tick = capture->scheduled;
      trace.frontier_pipeline_inflight =
          cache.AsyncBuilder ? cache.AsyncBuilder->GetInFlightCount() : 0;
      trace.frontier_pipeline_cap = capture->max_pipeline;
      trace.frontier_soft_defer = soft_defer ? 1 : 0;
      trace.frontier_snapshot_ms = cache.LastMeshSnapshotMs;
      trace.frontier_snapshot_budget_ms = capture->snapshot_budget_ms;
      trace.frontier_tick_elapsed_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() -
              capture->tick_started)
              .count();
      trace.frontier_tick_budget_ms = cache.MeshEmergeTotalBudgetMs;
      trace.frontier_snapshot_credits_left =
          static_cast<int32_t>(cache.CaptureRefreshBudgetLeft);
      trace.frontier_first_mesh_capture_reserve_left =
          cache.FirstMeshCaptureReserveLeft;
      trace.frontier_snapshot_time_defers =
          cache.LastMeshSnapshotDeferStats.ScheduleTimeBudget;
      trace.frontier_snapshot_refresh_defers =
          cache.LastMeshSnapshotDeferStats.RefreshCountBudget;
      trace.frontier_snapshot_pipeline_bytes_defers =
          cache.LastMeshSnapshotDeferStats.PipelineBytes;
      trace.frontier_snapshot_missing_band_defers =
          cache.LastMeshSnapshotDeferStats.MissingCaptureBand;
      trace.frontier_snapshot_dependency_defers =
          cache.LastMeshSnapshotDeferStats.DependencyChanged;
      trace.frontier_snapshot_publication_defers =
          cache.LastMeshSnapshotDeferStats.PublicationRejected;
      trace.frontier_snapshot_store_commit_defers =
          cache.LastMeshSnapshotDeferStats.StoreCommitRejected;
      if (cache.ScheduledThisFrame_.count(coord) != 0)
      {
        trace.flags |= 1u << 14;
      }
      if (const ChunkRenderDemandRecord *demand =
              cache.GetRenderDemandStore().Find(coord))
      {
        trace.world_epoch = demand->world_epoch;
        trace.demand_incarnation = demand->incarnation;
        if (trace.incarnation == 0)
        {
          trace.incarnation = demand->incarnation;
        }
        trace.attempt_id =
            demand->has_active_attempt ? demand->active_attempt_id : 0;
        trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        trace.desired_geom_rev = demand->desired_geom_rev;
        trace.desired_light_rev = demand->desired_light_rev;
        trace.demand_published_geom_rev = demand->published_geom_rev;
        trace.demand_published_light_rev = demand->published_light_rev;
      }
      UJobStageTrace::NoteVisualBlack(trace);
    };
    UJobStageTrace::ForEachCameraBandPeakChunkWatched(
        MeshFocusFrameEpoch, capture_peak_schedule, &context);
  }
  if (MeshFocusValid && UJobStageTrace::VisualBlackTraceEnabled())
  {
    constexpr size_t kFrontierScanLimit = 64;
    constexpr uint64_t kFrontierMinimumAgeFrames = 8;
    const int focus_radius = std::max(2, MeshFocusRadiusChunks);
    const auto first_mesh_queue = Dirty.PendingLane(true);
    const size_t scan_n =
        std::min(kFrontierScanLimit, first_mesh_queue.size());
    size_t selected_index = first_mesh_queue.size();
    uint64_t selected_age = kFrontierMinimumAgeFrames - 1;
    glm::ivec3 selected_coord{};
    const UChunk *selected_chunk = nullptr;
    auto frontier = first_mesh_queue.begin();
    for (size_t i = 0; i < scan_n; ++i, ++frontier)
    {
      const glm::ivec3 coord = *frontier;
      const int horiz = MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk);
      if (horiz > focus_radius)
      {
        continue;
      }
      const uint64_t age = Dirty.GetEnqueueAgeFrames(coord);
      if (age < kFrontierMinimumAgeFrames || age <= selected_age)
      {
        continue;
      }
      const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
      if (!chunk || chunk->GetNonAirCount() <= 0 ||
          HasDrawableGreedyMesh(coord))
      {
        continue;
      }
      selected_index = i;
      selected_age = age;
      selected_coord = coord;
      selected_chunk = chunk;
    }
    if (selected_chunk)
    {
      VisualBlackTraceRecord trace{};
      trace.sample_kind = 14;
      trace.focus_state = 1;
      trace.cx = selected_coord.x;
      trace.cy = selected_coord.y;
      trace.cz = selected_coord.z;
      trace.focus_cx = MeshFocusGroundChunk.x;
      trace.focus_cz = MeshFocusGroundChunk.z;
      trace.frame_epoch = MeshFocusFrameEpoch;
      trace.non_air_blocks = selected_chunk->GetNonAirCount();
      trace.incarnation = selected_chunk->GetIncarnation();
      trace.field_light_rev = selected_chunk->GetLightFieldRevision();
      trace.mesh_revision = MeshRevisions.Current(selected_coord);
      const MeshPublishRevs published = GetMeshPublishRevs(selected_coord);
      trace.published_geom_rev = published.geom_rev;
      trace.published_light_rev = published.light_rev;
      trace.meshed_light_rev = GetMeshedLightRevision(selected_coord);
      trace.mesh_dirty_queue_kind = 1;
      trace.mesh_dirty_queue_index = static_cast<int32_t>(selected_index);
      trace.mesh_dirty_queue_size =
          static_cast<int32_t>(first_mesh_queue.size());
      trace.mesh_dirty_queue_age_frames = selected_age;
      trace.frontier_scan_limit = static_cast<int32_t>(kFrontierScanLimit);
      trace.frontier_focus_radius_chunks = focus_radius;
      trace.frontier_horiz_distance_chunks =
          MeshScheduleBudget::Horizontal(selected_coord, MeshFocusGroundChunk);
      trace.frontier_vertical_distance_chunks =
          MeshScheduleBudget::Axis(selected_coord.y, MeshFocusGroundChunk.y);
      trace.frontier_max_schedule = max_schedule_per_frame;
      trace.frontier_first_mesh_cap_base = first_mesh_cap_base;
      trace.frontier_first_mesh_cap = first_mesh_cap;
      trace.frontier_pre_first_mesh_limit = pre_first_mesh_schedule_limit;
      trace.frontier_scheduled_this_tick = scheduled;
      trace.frontier_pipeline_inflight = AsyncBuilder->GetInFlightCount();
      trace.frontier_pipeline_cap = max_pipeline;
      trace.frontier_soft_defer =
          DeferMeshUntilLit && DeferMeshUntilLit(selected_coord) ? 1 : 0;
      trace.frontier_snapshot_ms = LastMeshSnapshotMs;
      trace.frontier_snapshot_budget_ms = snapshot_budget_ms;
      trace.frontier_tick_elapsed_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - dirty_tick_t0)
              .count();
      trace.frontier_tick_budget_ms = MeshEmergeTotalBudgetMs;
      trace.frontier_snapshot_credits_left = CaptureRefreshBudgetLeft;
      trace.frontier_first_mesh_capture_reserve_left =
          FirstMeshCaptureReserveLeft;
      trace.frontier_capture_credits_initial =
          LastMeshSnapshotRefreshCreditsInitialN_;
      trace.frontier_snapshot_time_defers =
          LastMeshSnapshotDeferStats.ScheduleTimeBudget;
      trace.frontier_snapshot_refresh_defers =
          LastMeshSnapshotDeferStats.RefreshCountBudget;
      trace.frontier_snapshot_pipeline_bytes_defers =
          LastMeshSnapshotDeferStats.PipelineBytes;
      trace.frontier_snapshot_missing_band_defers =
          LastMeshSnapshotDeferStats.MissingCaptureBand;
      trace.frontier_snapshot_dependency_defers =
          LastMeshSnapshotDeferStats.DependencyChanged;
      trace.frontier_snapshot_publication_defers =
          LastMeshSnapshotDeferStats.PublicationRejected;
      trace.frontier_snapshot_store_commit_defers =
          LastMeshSnapshotDeferStats.StoreCommitRejected;
      const bool builder_inflight = AsyncBuilder->IsInFlight(selected_coord);
      const bool gpu_apply = IsPendingGpuApply(selected_coord);
      const bool gpu_queued = IsPendingGpuQueued(selected_coord);
      const bool gpu_kicked = IsPendingGpuKickedOrDispatched(selected_coord);
      const bool gpu_extract =
          GpuExtractInFlight.find(selected_coord) != GpuExtractInFlight.end();
      const bool soft_defer =
          DeferMeshUntilLit && DeferMeshUntilLit(selected_coord);
      trace.mesh_work_owner_flags =
          (Dirty.Contains(selected_coord) ? 1u << 0 : 0u) |
          (builder_inflight ? 1u << 1 : 0u) |
          (IsRemeshAfterApplyPending(selected_coord) ? 1u << 2 : 0u) |
          (gpu_apply ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
          (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
          (IsGeometryAwaitingLight(selected_coord) ? 1u << 12 : 0u) |
          (IsPublishedLightRefreshPending(selected_coord) ? 1u << 13 : 0u);
      trace.flags = soft_defer ? 1u : 0u;
      if (const ChunkRenderDemandRecord *demand =
              GetRenderDemandStore().Find(selected_coord))
      {
        trace.world_epoch = demand->world_epoch;
        trace.demand_incarnation = demand->incarnation;
        trace.attempt_id = demand->active_attempt_id;
        trace.desired_geom_rev = demand->desired_geom_rev;
        trace.desired_light_rev = demand->desired_light_rev;
        trace.demand_published_geom_rev = demand->published_geom_rev;
        trace.demand_published_light_rev = demand->published_light_rev;
        trace.active_stage = static_cast<uint8_t>(demand->active_stage);
      }
      UJobStageTrace::NoteVisualBlack(trace);
    }
  }
}

} // namespace cutum
