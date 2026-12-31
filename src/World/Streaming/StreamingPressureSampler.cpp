#include "World/Streaming/MissProbeHold.h"
#include "World/Streaming/NearMeshGap.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/ColumnRetryProducerBound.h"
#include "World/Streaming/FastGenerationExitObservation.h"
#include "Core/Platform/Log.h"
#include "Core/Settings/RenderSettings.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/ProcessMemorySampler.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Gpu/RenderBackendCaps.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/StreamingAltitudePolicy.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/World.h"
#include "World/Core/WorldCooperativeOps.h"
#include "World/Diagnostics/DrawOracle.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Diagnostics/ScopedPhase.h"
#include "World/Lighting/AsyncRelightBuilder.h"
#include "World/Lighting/LightingSeedBackendFactory.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Physics/ChunkPhysicsSeed.h"
#include "World/Streaming/ShoreSealGate.h"
#include "World/Physics/WorldBlockPhysicsService.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/Streaming/AntiFlickerPolicy.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ChunkGenerationRetirement.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnJobGraph.h"
#include "World/Streaming/ColumnRecordCoordinator.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/FocusIngressPolicy.h"
#include "World/Streaming/FogPullInPolicy.h"
#include "World/Streaming/FrameStreamingBudget.h"
#include "World/Streaming/FrontierStagePolicy.h"
#include "World/Streaming/IdleRecoveryPolicy.h"
#include "World/Streaming/InputFirstPolicy.h"
#include "World/Streaming/MemoryBudgetController.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "World/Streaming/OceanFrontierPolicy.h"
#include "World/Streaming/PhysicsStepPolicy.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/RingReadinessBudget.h"
#include "World/Streaming/SeedDecisionPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/StreamerAmortizePolicy.h"
#include "World/Streaming/UnderfeetTelemetryPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"
#include "World/View/DistanceFog.h"
#include "World/View/ViewRayMath.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Pipelines/ComposableWorldGenerator.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// Psapi requires the Win32 declarations from the preceding SDK include group.
#endif

#include "World/Streaming/StreamingPressureSampler.h"

namespace cutum
{
namespace
{
constexpr float kBadFrameMs = 24.0f;
constexpr double kNearCompleteBudgetMs = 10.0;
constexpr double kFarStreamingBudgetMs = 5.0;
inline glm::ivec2 RepairColumnFromMissWitness(const PhysicsTelemetry &phys,
                                              glm::ivec2 focus_xz)
{
  if (phys.FocusMissingMesh != 0 && phys.MissHoriz > 0)
  {
    return glm::ivec2(phys.MissCx, phys.MissCz);
  }
  return focus_xz;
}

void RecordNearMeshCoverage(const UWorld &world, PhysicsTelemetry &pt,
                            glm::ivec3 focus, bool missing_underfeet)
{
  glm::ivec3 witness{};
  const bool gap = HasNearMeshGap(world.GetMeshService(), world.GetBlockWorld(),
                                  focus, missing_underfeet, witness);
  pt.NearFocusHoles = pt.VisualHoles = gap ? 1 : 0;
  pt.VisualHoleCx = gap ? witness.x : 0;
  pt.VisualHoleCy = gap ? witness.y : 0;
  pt.VisualHoleCz = gap ? witness.z : 0;
}

bool ColumnBandHasPresentableMesh(const UWorld &world, glm::ivec2 under_xz,
                                  int band_min_y, int band_max_y)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  const auto &settings = world.GetProceduralSettings();
  const int min_cy = FloorDiv(settings.MinHeight, CHUNK_SIZE);
  const int max_cy = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
  const int cy0 = std::max(min_cy, FloorDiv(band_min_y, CHUNK_SIZE));
  const int cy1 = std::min(max_cy, FloorDiv(band_max_y, CHUNK_SIZE));
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(under_xz.x, cy, under_xz.y);
    if (mesh.HasMeshSatisfyingColumnReady(coord) ||
        mesh.HasDrawableGreedyMesh(coord) || mesh.IsPendingGpuApply(coord) ||
        mesh.IsGpuExtractInFlight(coord) || mesh.HasInflightMeshBuild(coord))
    {
      return true;
    }
  }
  return false;
}
} // namespace

void UStreamingPressureSampler::Refresh(
    UWorldStreaming &streaming, UWorld &world,
    std::chrono::high_resolution_clock::time_point stream_t0,
    double stream_budget_ms)
{
  streaming.RefreshStreamingPressure(world, stream_t0, stream_budget_ms);
}

void UWorldStreaming::RefreshStreamingPressure(
    UWorld &world, std::chrono::high_resolution_clock::time_point stream_t0,
    double stream_budget_ms)
{
  CUBA_ZONE("RefreshStreamingPressure");
  const auto refresh_t0 = std::chrono::high_resolution_clock::now();
  auto lap_ms = [&](const std::chrono::high_resolution_clock::time_point &t0)
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - t0)
        .count();
  };
  auto &pt = world.GetPhysicsTelemetryMutable();
  pt.PrepRefreshMissMs = 0.0;
  pt.PrepRefreshMissRadiusQueryMs = 0.0;
  pt.PrepRefreshScreenRayProbeMs = 0.0;
  pt.PrepRefreshFindNearestMs = 0.0;
  pt.PrepRefreshMissOtherMs = 0.0;
  pt.PrepRefreshPendingMs = 0.0;
  pt.PrepRefreshStickyMs = 0.0;
  pt.PrepRefreshUnfinishedMs = 0.0;
  pt.PrepRefreshVbMs = 0.0;
  pt.PrepRefreshDarkfaceMs = 0.0;
  pt.PrepRefreshFacingMs = 0.0;
  pt.PrepRefreshUnderfeetMs = 0.0;
  pt.PrepRefreshDirtyMs = 0.0;
  pt.PrepRefreshPressureEvalMs = 0.0;
  pt.PrepRefreshUnderfeetProbeMs = 0.0;
  pt.PrepRefreshRingResyncMs = 0.0;
  pt.PrepRefreshVbRawMs = 0.0;
  pt.PrepRefreshGapMs = 0.0;
  pt.PrepRefreshSelfMs = 0.0;
  pt.PrepRefreshCameraCompleteMs = 0.0;
  pt.PrepRefreshBodyMs = 0.0;
  pt.PrepRefreshSetupMs = 0.0;
  pt.PrepRefreshSetupFocusMs = 0.0;
  pt.PrepRefreshSetupRingMs = 0.0;
  pt.PrepRefreshSetupCaptureMs = 0.0;
  pt.PrepRefreshSetupProbeMs = 0.0;
  pt.PrepRefreshInputFillMs = 0.0;
  pt.PrepRefreshDietFlagsMs = 0.0;
  // PrepRefreshHasMissingMs latched in UpdateStreaming (before Refresh).
  pt.RimWitnessLatched = 0;
  pt.FocusDirtyReconcileDelta = 0;
  pt.PrepRefreshDeadlineHit = 0;

  // Phase5: micro-time setup getters — PrepRefreshSetupMs≈64 with ~35 LOC was
  // absurd; isolate which call (or clock/preempt) owns the wall.
  // Cheap locals first; setup_t0 only wraps the suspicious getters.
  const bool stream_simple = URuntimeTuning::Get().StreamSimple;
  auto &rp = RefreshProbe;

  const auto setup_t0 = std::chrono::high_resolution_clock::now();
  auto setup_lap = setup_t0;
  const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
  pt.PrepRefreshSetupFocusMs = lap_ms(setup_lap);
  setup_lap = std::chrono::high_resolution_clock::now();
  const glm::ivec3 focus_ground = UChunkManager::WorldToChunk(focus_block);
  const glm::ivec3 focus_horiz(focus_ground.x, 0, focus_ground.z);
  const int focus_radius = world.GetStreamingFocusRadius();
  const UWorld::FocusRingVisualSample &ring_sample_prev =
      world.GetFocusRingVisualSample();
  pt.PrepRefreshSetupRingMs = lap_ms(setup_lap);
  setup_lap = std::chrono::high_resolution_clock::now();
  const int last_unfinished_hint =
      ring_sample_prev.valid ? ring_sample_prev.unfinished : 0;
  const float movement_speed = world.GetLastMovementSpeed();
  const int pending_capture_n = world.GetMeshService().GetPendingCaptureCount();
  pt.PrepRefreshSetupCaptureMs = lap_ms(setup_lap);
  setup_lap = std::chrono::high_resolution_clock::now();
  const bool capture_backlog = pending_capture_n >= 8;
  const bool capture_calm = pending_capture_n < 4;
  const bool moving_for_telemetry =
      movement_speed > world.GetProceduralSettings().MovementPrefetchThreshold;
  // Phase5 S2: compute enter/spawn probes once — each Needs* was a full ring
  // walk.
  const bool enter_lit = world.IsEnterLitGateActive();
  const bool enter_mesh_warmup = world.NeedsEnterGameMeshWarmup();
  const bool spawn_catch_up = world.NeedsSpawnRingCatchUp();
  const bool enter_miss_probe = ShouldUseEnterSpawnMissProbe(
      enter_lit, enter_mesh_warmup, spawn_catch_up, moving_for_telemetry);
  const int pending_pl_radius =
      (enter_lit || enter_mesh_warmup || spawn_catch_up)
          ? EnterVisualWorkRadiusChunks()
          : focus_radius;
  const int miss_probe_radius =
      enter_miss_probe ? EnterVisualWorkRadiusChunks() : focus_radius;
  // I9-B2: throttle miss probe on cruise — hold positive 8 frames.
  // Perf-root P3: state on RefreshProbe (was static); StreamSimple forces
  // dense.
  if (stream_simple)
  {
    rp.miss_probe_cd = 0;
  }
  pt.PrepRefreshSetupProbeMs = lap_ms(setup_lap);
  pt.PrepRefreshSetupMs = lap_ms(setup_t0);
  const auto miss_t0 = std::chrono::high_resolution_clock::now();
  const bool pending_underfeet_early =
      world.IsPendingLightBeforeMesh(glm::ivec2(focus_horiz.x, focus_horiz.z));
  const int prev_miss_horiz = world.PhysicsTelemetryData.MissHoriz;
  const bool rim_probe_throttle =
      rp.last_missing_near && prev_miss_horiz >= 3 &&
      !pending_underfeet_early && last_unfinished_hint <= 3;
  bool missing_near_probe_result = false;
  bool missing_near_probe_memo_hit = false;
  glm::ivec3 missing_near_probe_coord{0};
  struct MissingNearProbeWitnessState
  {
    int resident{-1};
    int has_mesh{-1};
    int drawable{-1};
    int satisfying{-1};
    int dirty{-1};
    int build_in_flight{-1};
    int pending_gpu_apply{-1};
    int pending_gpu_queued{-1};
    int soft_defer_held{-1};
    int geometry_debt{-1};
    int repairable_debt{-1};
    int flow_ticket_valid{-1};
    int flow_ticket_kind{-1};
    int flow_ticket_priority{-1};
    int column_job_stage{-1};
    uint64_t incarnation{0};
    uint64_t content_revision{0};
    uint64_t light_revision{0};
    uint64_t mesh_revision{0};
    uint64_t inflight_source_revision{0};
  } missing_near_probe_witness_state;
  auto capture_missing_near_probe_witness_state = [&](const glm::ivec3 &coord)
  {
    MissingNearProbeWitnessState state{};
    const UChunk *chunk =
        world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const UWorldMeshService &mesh = world.GetMeshService();
    state.resident = chunk ? 1 : 0;
    state.has_mesh = mesh.HasGreedyMesh(coord) ? 1 : 0;
    state.drawable = mesh.GetCache().HasPublishedSectionDraw(coord) ? 1 : 0;
    state.satisfying = mesh.HasMeshSatisfyingColumnReady(coord) ? 1 : 0;
    state.dirty = mesh.IsChunkMeshDirty(coord) ? 1 : 0;
    state.build_in_flight = mesh.HasInflightMeshBuild(coord) ? 1 : 0;
    state.pending_gpu_apply = mesh.IsPendingGpuApply(coord) ? 1 : 0;
    state.pending_gpu_queued = mesh.IsPendingGpuQueued(coord) ? 1 : 0;
    state.soft_defer_held = mesh.IsSoftDeferHeld(coord) ? 1 : 0;
    if (chunk)
    {
      const uint64_t incarnation = chunk->GetIncarnation();
      state.incarnation = incarnation;
      state.content_revision = chunk->GetContentRevision();
      state.light_revision = chunk->GetLightFieldRevision();
      state.mesh_revision = mesh.GetChunkMeshRevision(coord);
      state.inflight_source_revision = mesh.GetInflightSourceRevision(coord);
      state.geometry_debt =
          mesh.HasGeometryPublicationDebt(coord, incarnation) ? 1 : 0;
      state.repairable_debt =
          mesh.HasScreenRayRepairableGeometryDebt(coord, incarnation) ? 1 : 0;
    }
    const glm::ivec2 column(coord.x, coord.z);
    auto &flow = world.GetColumnFlowExecutor();
    ColumnWorkItem ticket{};
    const bool has_ticket = flow.Scheduler().GetLiveTicket(column, ticket);
    state.flow_ticket_valid = has_ticket ? 1 : 0;
    state.flow_ticket_kind = has_ticket ? static_cast<int>(ticket.kind) : -1;
    state.flow_ticket_priority = has_ticket ? ticket.priority : -1;
    state.column_job_stage = static_cast<int>(flow.GetColumnJobStage(column));
    return state;
  };
  const bool run_miss_probe = enter_miss_probe || rp.miss_probe_cd <= 0 ||
                              (rp.last_missing_near && !rim_probe_throttle) ||
                              (!moving_for_telemetry && !rim_probe_throttle);
  if (run_miss_probe)
  {
    const auto miss_radius_query_t0 = std::chrono::high_resolution_clock::now();
    missing_near_probe_result =
        world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), focus_ground, miss_probe_radius,
            &missing_near_probe_coord, &missing_near_probe_memo_hit);
    pt.PrepRefreshMissRadiusQueryMs += lap_ms(miss_radius_query_t0);
    if (missing_near_probe_result)
    {
      missing_near_probe_witness_state =
          capture_missing_near_probe_witness_state(missing_near_probe_coord);
    }
    if ((moving_for_telemetry || rim_probe_throttle) && !enter_miss_probe)
    {
      rp.miss_probe_cd = missing_near_probe_result ? 0 : 8;
    }
  }
  else if (moving_for_telemetry || rim_probe_throttle)
  {
    --rp.miss_probe_cd;
  }
  bool missing_near = AdvanceMissProbeHold(
      run_miss_probe, missing_near_probe_result, rp.miss_positive_hold);
  rp.last_missing_near = missing_near;
  // Follow one exact raw miss across frames. The radius query usually selects
  // the outer frontier; this probe answers whether that same chunk becomes
  // render-ready before it reaches the configured fog horizon.
  int tracked_witness_outcome_event = 0;
  float tracked_witness_distance_blocks = -1.0f;
  float tracked_witness_fog_horizon_blocks = -1.0f;
  const auto tracked_witness_sample_t0 =
      std::chrono::high_resolution_clock::now();
  const bool tracked_witness_terminal_seen =
      std::any_of(rp.near_focus_tracked_witness_terminal_coords.begin(),
                  rp.near_focus_tracked_witness_terminal_coords.end(),
                  [&](const glm::ivec3 &coord)
                  {
                    return coord.x == missing_near_probe_coord.x &&
                           coord.y == missing_near_probe_coord.y &&
                           coord.z == missing_near_probe_coord.z;
                  });
  if (!rp.near_focus_tracked_witness_valid && run_miss_probe &&
      missing_near_probe_result && !tracked_witness_terminal_seen)
  {
    rp.near_focus_tracked_witness_valid = true;
    rp.near_focus_tracked_witness_coord = missing_near_probe_coord;
    rp.near_focus_tracked_witness_age_frames = 0;
    rp.near_focus_tracked_witness_sample_cd = 0;
    rp.near_focus_tracked_witness_entered_fog = false;
    rp.near_focus_tracked_witness_last_distance = -1.0f;
  }
  if (rp.near_focus_tracked_witness_valid)
  {
    ++rp.near_focus_tracked_witness_age_frames;
    const glm::ivec3 tracked_coord = rp.near_focus_tracked_witness_coord;
    const int fog_rd = world.GetEffectiveFogRenderDistance();
    const int fog_margin = world.GetEffectiveFogEndMarginBlocks(0);
    const float presented_fog_horizon = world.GetPresentedFogHorizonBlocks();
    tracked_witness_fog_horizon_blocks =
        presented_fog_horizon >= 0.0f ? presented_fog_horizon
                                      : FogHorizonBlocks(fog_rd, fog_margin);
    const auto axis_distance_to_chunk = [](int block, int chunk)
    {
      const int min_block = chunk * CHUNK_SIZE;
      const int max_block_exclusive = min_block + CHUNK_SIZE;
      if (block < min_block)
      {
        return min_block - block;
      }
      if (block >= max_block_exclusive)
      {
        return block - (max_block_exclusive - 1);
      }
      return 0;
    };
    const int dx = axis_distance_to_chunk(focus_block.x, tracked_coord.x);
    const int dy = axis_distance_to_chunk(focus_block.y, tracked_coord.y);
    const int dz = axis_distance_to_chunk(focus_block.z, tracked_coord.z);
    tracked_witness_distance_blocks = static_cast<float>(
        std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy +
                  static_cast<double>(dz) * dz));
    const bool within_fog =
        tracked_witness_distance_blocks <= tracked_witness_fog_horizon_blocks;
    const bool near_fog = tracked_witness_distance_blocks <=
                          tracked_witness_fog_horizon_blocks +
                              2.0f * static_cast<float>(CHUNK_SIZE);
    const bool sample_due = rp.near_focus_tracked_witness_sample_cd <= 0;
    if (sample_due)
    {
      MissingNearProbeWitnessState tracked_state{};
      if (run_miss_probe && missing_near_probe_result &&
          missing_near_probe_coord.x == tracked_coord.x &&
          missing_near_probe_coord.y == tracked_coord.y &&
          missing_near_probe_coord.z == tracked_coord.z)
      {
        tracked_state = missing_near_probe_witness_state;
      }
      else
      {
        tracked_state = capture_missing_near_probe_witness_state(tracked_coord);
      }
      rp.near_focus_tracked_witness_resident = tracked_state.resident;
      rp.near_focus_tracked_witness_has_mesh = tracked_state.has_mesh;
      rp.near_focus_tracked_witness_drawable = tracked_state.drawable;
      rp.near_focus_tracked_witness_satisfying = tracked_state.satisfying;
      rp.near_focus_tracked_witness_dirty = tracked_state.dirty;
      rp.near_focus_tracked_witness_build_in_flight =
          tracked_state.build_in_flight;
      rp.near_focus_tracked_witness_pending_gpu_apply =
          tracked_state.pending_gpu_apply;
      rp.near_focus_tracked_witness_geometry_debt = tracked_state.geometry_debt;
      rp.near_focus_tracked_witness_flow_ticket_valid =
          tracked_state.flow_ticket_valid;
      rp.near_focus_tracked_witness_column_job_stage =
          tracked_state.column_job_stage;
      rp.near_focus_tracked_witness_sample_cd = near_fog ? 3 : 7;
    }
    else
    {
      --rp.near_focus_tracked_witness_sample_cd;
    }
    const bool tracked_ready = rp.near_focus_tracked_witness_drawable > 0 &&
                               rp.near_focus_tracked_witness_satisfying > 0;
    if (tracked_ready)
    {
      if (rp.near_focus_tracked_witness_entered_fog || within_fog)
      {
        tracked_witness_outcome_event = 3;
        ++rp.near_focus_tracked_witness_resolved_after_fog_total;
      }
      else
      {
        tracked_witness_outcome_event = 2;
        ++rp.near_focus_tracked_witness_resolved_before_fog_total;
      }
      rp.near_focus_tracked_witness_valid = false;
    }
    else if (within_fog && !rp.near_focus_tracked_witness_entered_fog)
    {
      rp.near_focus_tracked_witness_entered_fog = true;
      tracked_witness_outcome_event = 1;
      ++rp.near_focus_tracked_witness_entered_fog_unready_total;
    }
    else if (rp.near_focus_tracked_witness_entered_fog &&
             rp.near_focus_tracked_witness_last_distance >= 0.0f &&
             tracked_witness_distance_blocks >
                 tracked_witness_fog_horizon_blocks +
                     static_cast<float>(CHUNK_SIZE) &&
             tracked_witness_distance_blocks >
                 rp.near_focus_tracked_witness_last_distance &&
             movement_speed > 2.0f)
    {
      tracked_witness_outcome_event = 4;
      ++rp.near_focus_tracked_witness_exited_fog_unready_total;
      rp.near_focus_tracked_witness_valid = false;
    }
    if (tracked_witness_outcome_event == 2 ||
        tracked_witness_outcome_event == 3 ||
        tracked_witness_outcome_event == 4)
    {
      rp.near_focus_tracked_witness_terminal_coords.push_back(tracked_coord);
      constexpr size_t kTrackedWitnessTerminalHistory = 32;
      while (rp.near_focus_tracked_witness_terminal_coords.size() >
             kTrackedWitnessTerminalHistory)
      {
        rp.near_focus_tracked_witness_terminal_coords.pop_front();
      }
    }
    rp.near_focus_tracked_witness_last_distance =
        tracked_witness_distance_blocks;
  }
  const bool tracked_witness_emitted = tracked_witness_outcome_event != 0;
  pt.NearFocusTrackedWitnessValid =
      (rp.near_focus_tracked_witness_valid || tracked_witness_emitted) ? 1 : 0;
  pt.NearFocusTrackedWitnessCx = pt.NearFocusTrackedWitnessValid
                                     ? rp.near_focus_tracked_witness_coord.x
                                     : -1;
  pt.NearFocusTrackedWitnessCy = pt.NearFocusTrackedWitnessValid
                                     ? rp.near_focus_tracked_witness_coord.y
                                     : -1;
  pt.NearFocusTrackedWitnessCz = pt.NearFocusTrackedWitnessValid
                                     ? rp.near_focus_tracked_witness_coord.z
                                     : -1;
  pt.NearFocusTrackedWitnessAgeFrames =
      pt.NearFocusTrackedWitnessValid ? rp.near_focus_tracked_witness_age_frames
                                      : 0;
  pt.NearFocusTrackedWitnessDistanceBlocks =
      pt.NearFocusTrackedWitnessValid ? tracked_witness_distance_blocks : -1.0f;
  pt.NearFocusTrackedWitnessFogHorizonBlocks =
      pt.NearFocusTrackedWitnessValid ? tracked_witness_fog_horizon_blocks
                                      : -1.0f;
  pt.NearFocusTrackedWitnessInsideFog =
      pt.NearFocusTrackedWitnessValid && tracked_witness_distance_blocks <=
                                             tracked_witness_fog_horizon_blocks
          ? 1
          : 0;
  pt.NearFocusTrackedWitnessOutcome =
      pt.NearFocusTrackedWitnessValid
          ? (rp.near_focus_tracked_witness_entered_fog ? 2 : 1)
          : tracked_witness_outcome_event;
  pt.NearFocusTrackedWitnessResident =
      pt.NearFocusTrackedWitnessValid ? rp.near_focus_tracked_witness_resident
                                      : -1;
  pt.NearFocusTrackedWitnessHasMesh =
      pt.NearFocusTrackedWitnessValid ? rp.near_focus_tracked_witness_has_mesh
                                      : -1;
  pt.NearFocusTrackedWitnessDrawable =
      pt.NearFocusTrackedWitnessValid ? rp.near_focus_tracked_witness_drawable
                                      : -1;
  pt.NearFocusTrackedWitnessSatisfying =
      pt.NearFocusTrackedWitnessValid ? rp.near_focus_tracked_witness_satisfying
                                      : -1;
  pt.NearFocusTrackedWitnessDirty = pt.NearFocusTrackedWitnessValid
                                        ? rp.near_focus_tracked_witness_dirty
                                        : -1;
  pt.NearFocusTrackedWitnessBuildInFlight =
      pt.NearFocusTrackedWitnessValid
          ? rp.near_focus_tracked_witness_build_in_flight
          : -1;
  pt.NearFocusTrackedWitnessPendingGpuApply =
      pt.NearFocusTrackedWitnessValid
          ? rp.near_focus_tracked_witness_pending_gpu_apply
          : -1;
  pt.NearFocusTrackedWitnessGeometryDebt =
      pt.NearFocusTrackedWitnessValid
          ? rp.near_focus_tracked_witness_geometry_debt
          : -1;
  pt.NearFocusTrackedWitnessFlowTicketValid =
      pt.NearFocusTrackedWitnessValid
          ? rp.near_focus_tracked_witness_flow_ticket_valid
          : -1;
  pt.NearFocusTrackedWitnessColumnJobStage =
      pt.NearFocusTrackedWitnessValid
          ? rp.near_focus_tracked_witness_column_job_stage
          : -1;
  pt.NearFocusTrackedWitnessOutcomeEvent = tracked_witness_outcome_event;
  pt.NearFocusTrackedWitnessResolvedBeforeFogTotal =
      rp.near_focus_tracked_witness_resolved_before_fog_total;
  pt.NearFocusTrackedWitnessEnteredFogUnreadyTotal =
      rp.near_focus_tracked_witness_entered_fog_unready_total;
  pt.NearFocusTrackedWitnessResolvedAfterFogTotal =
      rp.near_focus_tracked_witness_resolved_after_fog_total;
  pt.NearFocusTrackedWitnessExitedFogUnreadyTotal =
      rp.near_focus_tracked_witness_exited_fog_unready_total;
  pt.NearFocusTrackedWitnessSampleMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - tracked_witness_sample_t0)
          .count();
  const int prev_miss_cx = world.PhysicsTelemetryData.MissCx;
  const int prev_miss_cz = world.PhysicsTelemetryData.MissCz;
  const int prev_hold_n = world.PhysicsTelemetryData.RelightWitnessHoldN;
  world.PhysicsTelemetryData.MissScreenRaySelectedStateValid = 0;
  world.PhysicsTelemetryData.MissScreenRaySelectedDrawable = -1;
  world.PhysicsTelemetryData.MissScreenRaySelectedSatisfying = -1;
  world.PhysicsTelemetryData.MissScreenRaySelectedRepairableGeometryDebt = -1;
  bool selected_miss = false;
  if (missing_near)
  {
    glm::ivec3 miss_coord{0};
    bool found = false;
    bool screen_ray_candidate = false;
    uint64_t screen_ray_frame_epoch = 0;
    bool capture_screen_ray_trace = false;
    constexpr size_t kMaxScreenRayRepairCandidates = 4;
    std::array<glm::ivec3, kMaxScreenRayRepairCandidates>
        screen_ray_repair_coords{};
    size_t screen_ray_repair_count = 0;
    const int prev_horiz = std::max(std::abs(prev_miss_cx - focus_ground.x),
                                    std::abs(prev_miss_cz - focus_ground.z));
    const glm::ivec3 pinned(prev_miss_cx, world.PhysicsTelemetryData.MissCy,
                            prev_miss_cz);
    auto slice_still_missing =
        [&](glm::ivec3 coord, uint8_t *geometry_debt_out = nullptr,
            uint8_t *repairable_geometry_debt_out = nullptr,
            uint8_t *mesh_satisfying_out = nullptr,
            uint8_t *drawable_mesh_out = nullptr) -> bool
    {
      const UWorldMeshService &mesh = world.GetMeshService();
      if (!world.GetBlockWorld().GetChunkManager().HasChunk(coord))
      {
        return false;
      }
      const UChunk *ch =
          world.GetBlockWorld().GetChunkManager().GetChunk(coord);
      if (!ch)
      {
        return false;
      }
      const bool geometry_debt =
          mesh.HasGeometryPublicationDebt(coord, ch->GetIncarnation());
      const bool repairable_geometry_debt =
          mesh.HasScreenRayRepairableGeometryDebt(coord, ch->GetIncarnation());
      const bool mesh_satisfying = mesh.HasMeshSatisfyingColumnReady(coord);
      const bool drawable_mesh = mesh.HasDrawableGreedyMesh(coord);
      if (geometry_debt_out)
      {
        *geometry_debt_out = geometry_debt ? 1u : 0u;
      }
      if (mesh_satisfying_out)
      {
        *mesh_satisfying_out = mesh_satisfying ? 1u : 0u;
      }
      if (repairable_geometry_debt_out)
      {
        *repairable_geometry_debt_out = repairable_geometry_debt ? 1u : 0u;
      }
      if (drawable_mesh_out)
      {
        *drawable_mesh_out = drawable_mesh ? 1u : 0u;
      }
      if (mesh_satisfying && !repairable_geometry_debt)
      {
        return false;
      }
      // R4.5.1: sparse solid probe (same step-4 as HasMissing) — avoid O(16³).
      return !ch->IsAirOnly();
    };
    if (run_miss_probe)
    {
      if (const auto probe_camera = world.GetCurrentCameraView())
      {
        const int viewport_width = probe_camera->GetViewportWidth();
        const int viewport_height = probe_camera->GetViewportHeight();
        if (viewport_width > 0 && viewport_height > 0)
        {
          struct Candidate
          {
            glm::ivec3 coord{0};
            int sample_count{0};
            int center_rank{INT32_MAX};
            float nearest_distance{std::numeric_limits<float>::max()};
            bool geometry_debt{false};
            bool needs_first_mesh{false};
            bool snapshot_state_initialized{false};
            bool snapshot_state_consistent{true};
            bool snapshot_drawable{false};
            bool snapshot_satisfying{false};
            bool snapshot_repairable_geometry_debt{false};
          };
          struct ScreenRaySampleTrace
          {
            glm::ivec3 coord{0};
            glm::ivec3 block{0};
            glm::vec3 origin{0.0f};
            glm::vec3 direction{0.0f, 0.0f, -1.0f};
            float screen_x{0.0f};
            float screen_y{0.0f};
            float distance{-1.0f};
            float near_distance{0.0f};
            uint32_t known_air_steps{0};
            uint8_t column{0};
            uint8_t row{0};
            uint8_t state{0};
            uint8_t perspective{1};
            uint8_t in_focus_radius{0};
            uint8_t in_height_band{0};
            uint8_t mesh_satisfying{0};
            uint8_t drawable_mesh{0};
            uint8_t geometry_debt{0};
            uint8_t repairable_geometry_debt{0};
            uint8_t needs_light_repair{0};
            uint8_t needs_refresh{0};
            uint8_t candidate{0};
          };
          // Cover five of the renderer oracle's twenty exact X tile centers
          // per probe; rotate phases to scan the full viewport over four calls.
          // Admit a bounded set of distinct debt slices so a center candidate
          // cannot starve other stale geometry in the same view.
          constexpr size_t kRendererPixelColumnCount = 20;
          constexpr size_t kScreenColumnsPerProbe = 5;
          // M319 found repeated raster gaps at this exact dense-probe scanline.
          constexpr std::array<float, 5> kScreenRows = {0.125f, 0.375f, 0.5625f,
                                                        0.625f, 0.875f};
          constexpr size_t kScreenSampleCount =
              kScreenColumnsPerProbe * kScreenRows.size();
          std::array<Candidate, kScreenSampleCount> candidates{};
          std::array<ScreenRaySampleTrace, kScreenSampleCount> ray_traces{};
          screen_ray_frame_epoch = world.GetStreamingFrameEpoch();
          // Capture often enough to observe the four rotating X-column phases
          // near the same camera position. A 60-epoch cadence aliased with the
          // phase cycle in traces and hid which rays ran between pixel probes.
          capture_screen_ray_trace =
              UJobStageTrace::VisualBlackTraceEnabled() &&
              screen_ray_frame_epoch % 15u == 0;
          const glm::ivec3 screen_ray_focus_chunk =
              UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
          size_t candidate_count = 0;
          const size_t column_phase =
              static_cast<size_t>(std::clamp(rp.screen_ray_sample_phase, 0, 3));
          rp.screen_ray_sample_phase = static_cast<int>((column_phase + 1) % 4);
          const float max_distance = std::min(
              static_cast<float>((miss_probe_radius + 1) * CHUNK_SIZE), 192.0f);
          const auto &settings = world.GetProceduralSettings();
          const int min_cy = FloorDiv(settings.MinHeight, CHUNK_SIZE);
          const int max_cy = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
          int cy_scan_lo = min_cy;
          int cy_scan_hi = max_cy;
          if (focus_ground.y > 0)
          {
            cy_scan_lo = std::max(min_cy, focus_ground.y - 1);
            cy_scan_hi = std::min(max_cy, focus_ground.y + 1);
          }
          const auto screen_ray_probe_t0 =
              std::chrono::high_resolution_clock::now();
          ScreenRayTransform screen_ray_transform{};
          const bool screen_ray_transform_ready = BuildScreenRayTransform(
              probe_camera->GetViewMatrix(), probe_camera->GetProjection(),
              screen_ray_transform);
          const glm::ivec4 screen_ray_viewport(0, 0, viewport_width,
                                               viewport_height);
          for (size_t row_index = 0; row_index < kScreenRows.size();
               ++row_index)
          {
            for (size_t sample_column = 0;
                 sample_column < kScreenColumnsPerProbe; ++sample_column)
            {
              const size_t column_index = sample_column * 4 + column_phase;
              const float screen_x =
                  (static_cast<float>(column_index) + 0.5f) /
                  static_cast<float>(kRendererPixelColumnCount);
              const size_t trace_index =
                  row_index * kScreenColumnsPerProbe + sample_column;
              ScreenRaySampleTrace &ray_trace = ray_traces[trace_index];
              ray_trace.column = static_cast<uint8_t>(column_index);
              ray_trace.row = static_cast<uint8_t>(row_index);
              // Match the pixel oracle's framebuffer pixel centers. The
              // camera API takes top-left screen coordinates and flips Y.
              ray_trace.screen_x =
                  screen_x * static_cast<float>(viewport_width) + 0.5f;
              ray_trace.screen_y =
                  kScreenRows[row_index] * static_cast<float>(viewport_height) -
                  0.5f;
              CameraSpaceRay camera_ray{};
              if (!screen_ray_transform_ready ||
                  !ScreenPointToCameraSpaceRay(
                      screen_ray_transform, screen_ray_viewport,
                      ray_trace.screen_x,
                      static_cast<float>(viewport_height) - ray_trace.screen_y,
                      camera_ray))
              {
                continue;
              }
              ray_trace.origin = camera_ray.origin;
              ray_trace.direction = camera_ray.direction;
              ray_trace.near_distance = camera_ray.near_distance;
              ray_trace.perspective = camera_ray.perspective ? 1u : 0u;
              const OpaqueVoxelRayWitness hit = TraceOpaqueVoxelRay(
                  world, camera_ray.origin, camera_ray.direction, max_distance);
              ray_trace.state = hit.state;
              ray_trace.known_air_steps = hit.known_air_unloaded_steps;
              if (hit.state != 1)
              {
                continue;
              }
              const glm::ivec3 coord = UChunkManager::WorldToChunk(hit.block);
              ray_trace.coord = coord;
              ray_trace.block = hit.block;
              ray_trace.distance = hit.distance;
              ray_trace.needs_light_repair =
                  world.IsPendingLightBeforeMeshSlice(coord) ? 1u : 0u;
              const int horiz = std::max(std::abs(coord.x - focus_ground.x),
                                         std::abs(coord.z - focus_ground.z));
              ray_trace.in_focus_radius = horiz <= miss_probe_radius ? 1u : 0u;
              ray_trace.in_height_band =
                  coord.y >= cy_scan_lo && coord.y <= cy_scan_hi ? 1u : 0u;
              if (!ray_trace.in_focus_radius || !ray_trace.in_height_band)
              {
                continue;
              }
              ray_trace.needs_refresh =
                  slice_still_missing(coord, &ray_trace.geometry_debt,
                                      &ray_trace.repairable_geometry_debt,
                                      &ray_trace.mesh_satisfying,
                                      &ray_trace.drawable_mesh)
                      ? 1u
                      : 0u;
              if (!ray_trace.needs_refresh)
              {
                continue;
              }
              ray_trace.candidate = 1;
              size_t candidate_index = 0;
              while (candidate_index < candidate_count &&
                     candidates[candidate_index].coord != coord)
              {
                ++candidate_index;
              }
              if (candidate_index == candidate_count)
              {
                candidates[candidate_count].coord = coord;
                ++candidate_count;
              }
              Candidate &candidate = candidates[candidate_index];
              ++candidate.sample_count;
              const bool sample_drawable = ray_trace.drawable_mesh != 0;
              const bool sample_satisfying = ray_trace.mesh_satisfying != 0;
              const bool sample_repairable_debt =
                  ray_trace.repairable_geometry_debt != 0;
              if (!candidate.snapshot_state_initialized)
              {
                candidate.snapshot_state_initialized = true;
                candidate.snapshot_drawable = sample_drawable;
                candidate.snapshot_satisfying = sample_satisfying;
                candidate.snapshot_repairable_geometry_debt =
                    sample_repairable_debt;
              }
              else if (candidate.snapshot_drawable != sample_drawable ||
                       candidate.snapshot_satisfying != sample_satisfying ||
                       candidate.snapshot_repairable_geometry_debt !=
                           sample_repairable_debt)
              {
                candidate.snapshot_state_consistent = false;
              }
              candidate.geometry_debt = candidate.geometry_debt ||
                                        ray_trace.repairable_geometry_debt != 0;
              candidate.needs_first_mesh =
                  candidate.needs_first_mesh || ray_trace.mesh_satisfying == 0;
              const int row_rank =
                  std::abs(kScreenRows[row_index] - 0.5f) <= 0.125f ? 0 : 2;
              const int x_center_rank =
                  std::min(std::abs(static_cast<int>(column_index) - 9),
                           std::abs(static_cast<int>(column_index) - 10));
              const int center_rank = x_center_rank + row_rank * 20;
              candidate.center_rank =
                  std::min(candidate.center_rank, center_rank);
              candidate.nearest_distance =
                  std::min(candidate.nearest_distance, hit.distance);
            }
          }
          pt.PrepRefreshScreenRayProbeMs += lap_ms(screen_ray_probe_t0);
          std::array<size_t, kScreenSampleCount> candidate_order{};
          for (size_t i = 0; i < candidate_count; ++i)
          {
            candidate_order[i] = i;
          }
          const auto candidate_better = [&](size_t lhs, size_t rhs)
          {
            const Candidate &a = candidates[lhs];
            const Candidate &b = candidates[rhs];
            if (a.geometry_debt != b.geometry_debt)
            {
              return a.geometry_debt;
            }
            if (a.sample_count != b.sample_count)
            {
              return a.sample_count > b.sample_count;
            }
            if (a.center_rank != b.center_rank)
            {
              return a.center_rank < b.center_rank;
            }
            return a.nearest_distance < b.nearest_distance;
          };
          std::sort(candidate_order.begin(),
                    candidate_order.begin() + candidate_count,
                    candidate_better);
          std::array<size_t, kMaxScreenRayRepairCandidates>
              selected_candidate_indices{};
          size_t selected_candidate_count = 0;
          const auto add_selected_candidate = [&](size_t candidate_index)
          {
            if (selected_candidate_count >= selected_candidate_indices.size())
            {
              return;
            }
            const glm::ivec3 coord = candidates[candidate_index].coord;
            for (size_t selected = 0; selected < selected_candidate_count;
                 ++selected)
            {
              const glm::ivec3 prior =
                  candidates[selected_candidate_indices[selected]].coord;
              // ColumnFlow owns one FirstMesh ticket per horizontal column;
              // do not supersede one visible slice with another Y slice.
              if (prior.x == coord.x && prior.z == coord.z)
              {
                return;
              }
            }
            selected_candidate_indices[selected_candidate_count++] =
                candidate_index;
          };
          // Reserve one slot for a screen-hit slice with no satisfying mesh.
          // Previously only geometry-debt hits were sent to ColumnFlow, so a
          // new solid slice outside the one primary focus column could be a
          // visible ray candidate yet never receive a repair ticket.
          for (size_t rank = 0; rank < candidate_count; ++rank)
          {
            const size_t index = candidate_order[rank];
            if (candidates[index].needs_first_mesh)
            {
              add_selected_candidate(index);
              break;
            }
          }
          // Keep stale drawable geometry ahead of ordinary nearby misses in
          // the remaining bounded slots, then use any spare slot for another
          // ray-confirmed first-mesh slice.
          for (size_t rank = 0; rank < candidate_count; ++rank)
          {
            const size_t index = candidate_order[rank];
            if (candidates[index].geometry_debt)
            {
              add_selected_candidate(index);
            }
          }
          for (size_t rank = 0; rank < candidate_count; ++rank)
          {
            add_selected_candidate(candidate_order[rank]);
          }
          for (size_t rank = 0; rank < selected_candidate_count; ++rank)
          {
            screen_ray_repair_coords[rank] =
                candidates[selected_candidate_indices[rank]].coord;
          }
          screen_ray_repair_count = selected_candidate_count;
          if (selected_candidate_count > 0)
          {
            const Candidate &pressure_candidate =
                candidates[candidate_order[0]];
            miss_coord = pressure_candidate.coord;
            found = true;
            screen_ray_candidate = true;
            auto &telem = world.PhysicsTelemetryData;
            telem.MissScreenRaySelectedStateValid =
                pressure_candidate.snapshot_state_initialized &&
                        pressure_candidate.snapshot_state_consistent
                    ? 1
                    : 0;
            if (telem.MissScreenRaySelectedStateValid)
            {
              telem.MissScreenRaySelectedDrawable =
                  pressure_candidate.snapshot_drawable ? 1 : 0;
              telem.MissScreenRaySelectedSatisfying =
                  pressure_candidate.snapshot_satisfying ? 1 : 0;
              telem.MissScreenRaySelectedRepairableGeometryDebt =
                  pressure_candidate.snapshot_repairable_geometry_debt ? 1 : 0;
            }
            const int selected_horiz =
                std::max(std::abs(miss_coord.x - focus_ground.x),
                         std::abs(miss_coord.z - focus_ground.z));
            if (UJobStageTrace::VisualBlackTraceEnabled() &&
                telem.NearMeshRepairPressure == 0 && selected_horiz <= 2)
            {
              // Capture the bounded ray grid when the selected screen-hit
              // candidate is already available. The pixel capture itself is
              // marked from the near-focus proxy edge below, whether or not
              // this grid has a selected candidate.
              capture_screen_ray_trace = true;
            }
          }
          if (capture_screen_ray_trace)
          {
            for (const ScreenRaySampleTrace &ray_trace : ray_traces)
            {
              VisualBlackTraceRecord record{};
              record.sample_kind = 10;
              record.frame_epoch = screen_ray_frame_epoch;
              record.focus_cx = screen_ray_focus_chunk.x;
              record.focus_cz = screen_ray_focus_chunk.z;
              record.cx = ray_trace.coord.x;
              record.cy = ray_trace.coord.y;
              record.cz = ray_trace.coord.z;
              record.screen_ray_x = ray_trace.screen_x;
              record.screen_ray_y = ray_trace.screen_y;
              record.screen_ray_origin_x = ray_trace.origin.x;
              record.screen_ray_origin_y = ray_trace.origin.y;
              record.screen_ray_origin_z = ray_trace.origin.z;
              record.screen_ray_direction_x = ray_trace.direction.x;
              record.screen_ray_direction_y = ray_trace.direction.y;
              record.screen_ray_direction_z = ray_trace.direction.z;
              record.screen_ray_distance = ray_trace.distance;
              record.screen_ray_near_distance = ray_trace.near_distance;
              record.screen_ray_perspective = ray_trace.perspective;
              record.screen_ray_known_air_steps = ray_trace.known_air_steps;
              record.screen_ray_block_x = ray_trace.block.x;
              record.screen_ray_block_y = ray_trace.block.y;
              record.screen_ray_block_z = ray_trace.block.z;
              record.screen_ray_column = ray_trace.column;
              record.screen_ray_row = ray_trace.row;
              record.screen_ray_state = ray_trace.state;
              record.screen_ray_in_focus_radius = ray_trace.in_focus_radius;
              record.screen_ray_in_height_band = ray_trace.in_height_band;
              record.screen_ray_mesh_satisfying = ray_trace.mesh_satisfying;
              record.screen_ray_geometry_debt = ray_trace.geometry_debt;
              record.screen_ray_repairable_geometry_debt =
                  ray_trace.repairable_geometry_debt;
              record.screen_ray_light_debt = ray_trace.needs_light_repair;
              record.screen_ray_needs_refresh = ray_trace.needs_refresh;
              record.screen_ray_candidate = ray_trace.candidate;
              for (size_t rank = 0;
                   rank < selected_candidate_count && ray_trace.candidate;
                   ++rank)
              {
                if (ray_trace.coord ==
                    candidates[selected_candidate_indices[rank]].coord)
                {
                  record.screen_ray_selected = 1;
                  break;
                }
              }
              UJobStageTrace::NoteVisualBlack(record);
            }
          }
        }
      }
    }
    world.PhysicsTelemetryData.MissScreenRayCandidate =
        screen_ray_candidate ? 1 : 0;
    if (!screen_ray_candidate)
    {
      world.PhysicsTelemetryData.MissScreenRaySelectedStateValid = 0;
      world.PhysicsTelemetryData.MissScreenRaySelectedDrawable = -1;
      world.PhysicsTelemetryData.MissScreenRaySelectedSatisfying = -1;
      world.PhysicsTelemetryData.MissScreenRaySelectedRepairableGeometryDebt =
          -1;
    }
    if (!found &&
        ShouldHoldNearMissWitness(prev_horiz, slice_still_missing(pinned)))
    {
      miss_coord = pinned;
      found = true;
    }
    // R4.5.1: when miss probe is throttled, keep pin — do not FindNearest.
    if (!found && run_miss_probe)
    {
      const auto find_nearest_t0 = std::chrono::high_resolution_clock::now();
      found = world.GetMeshService().FindNearestMissingGreedyMesh(
          world.GetBlockWorld(), focus_ground, miss_probe_radius, miss_coord);
      pt.PrepRefreshFindNearestMs += lap_ms(find_nearest_t0);
    }
    if (found)
    {
      selected_miss = true;
      world.PhysicsTelemetryData.MissCx = miss_coord.x;
      world.PhysicsTelemetryData.MissCy = miss_coord.y;
      world.PhysicsTelemetryData.MissCz = miss_coord.z;
      world.PhysicsTelemetryData.MissHoriz =
          std::max(std::abs(miss_coord.x - focus_ground.x),
                   std::abs(miss_coord.z - focus_ground.z));
      auto &exec = world.GetColumnFlowExecutor();
      const glm::ivec2 miss_xz(miss_coord.x, miss_coord.z);
      const bool empty_stuck =
          world.PhysicsTelemetryData.SoftDeferEmptyStuckN > 0 &&
          miss_coord.x == world.PhysicsTelemetryData.SoftDeferEmptyStuckCx &&
          miss_coord.z == world.PhysicsTelemetryData.SoftDeferEmptyStuckCz;
      const bool hold = ShouldHoldPinnedRelightWitness(
          world.PhysicsTelemetryData.MissHoriz,
          world.IsPendingLightBeforeMesh(miss_xz),
          /*pinned_still_missing=*/true, empty_stuck);
      if (hold && miss_coord.x == prev_miss_cx && miss_coord.z == prev_miss_cz)
      {
        world.PhysicsTelemetryData.RelightWitnessHoldN = prev_hold_n + 1;
      }
      else if (hold)
      {
        world.PhysicsTelemetryData.RelightWitnessHoldN = 1;
      }
      else
      {
        world.PhysicsTelemetryData.RelightWitnessHoldN = 0;
      }
      exec.SetPromoteRelightHold(miss_xz, hold);
      if (world.Persistence && hold)
      {
        world.Persistence->SetRelightFifoPin(miss_xz, true);
        if (world.PhysicsTelemetryData.MissHoriz <= 4)
        {
          const glm::ivec2 world_key(miss_xz.x * CHUNK_SIZE,
                                     miss_xz.y * CHUNK_SIZE);
          const bool already_in_fifo =
              world.Persistence->IsTerrainColumnRelightQueued(world_key);
          const bool pending_or_void =
              world.IsPendingLightBeforeMesh(miss_xz) || hold;
          if (ShouldForceMissColumnFifoEnqueue(
                  true, pending_or_void, already_in_fifo,
                  world.PhysicsTelemetryData.RelightWitnessHoldN / 60))
          {
            if (!already_in_fifo)
            {
              world.Persistence->EnqueueTerrainColumnRelight(
                  miss_coord.x * CHUNK_SIZE, miss_coord.z * CHUNK_SIZE,
                  /*priority=*/true, world.GetProceduralSettings().MinHeight,
                  -1, "miss_witness", &world);
            }
            world.GetColumnFlowExecutor().RequestPromoteRelight(miss_xz, 55);
          }
        }
      }
      const bool missing_drawable =
          !world.GetMeshService().HasDrawableGreedyMesh(miss_coord);
      std::vector<glm::ivec2> protected_screen_ray_columns;
      protected_screen_ray_columns.reserve(screen_ray_repair_count);
      for (size_t i = 0; i < screen_ray_repair_count; ++i)
      {
        const glm::ivec3 coord = screen_ray_repair_coords[i];
        const glm::ivec2 column(coord.x, coord.z);
        if (std::find(protected_screen_ray_columns.begin(),
                      protected_screen_ray_columns.end(),
                      column) == protected_screen_ray_columns.end())
        {
          protected_screen_ray_columns.push_back(column);
        }
      }
      const auto write_screen_ray_repair_trace =
          [&](glm::ivec3 coord, bool screen_ray_selected, const char *action,
              bool light_debt, bool async_before, bool flow_before,
              bool flow_after, bool visible_geometry_promoted,
              const char *flow_kind, uint8_t visible_relight_outcome,
              int visible_relight_victim_horiz,
              const UWorldPersistence::TerrainColumnRelightQueueInfo &before,
              const UWorldPersistence::TerrainColumnRelightQueueInfo &after)
      {
        if (!capture_screen_ray_trace || !screen_ray_selected)
        {
          return;
        }
        // Preserve the exact ray witness in the bounded lifecycle/bump rings
        // so later revision churn can be joined to this request by identity.
        UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
        const auto queue_state =
            [](const UWorldPersistence::TerrainColumnRelightQueueInfo &info)
        {
          if (info.in_deque)
          {
            return info.priority ? std::string("priority") : std::string("far");
          }
          if (info.keyed)
          {
            return std::string("keyed_no_deque");
          }
          return info.deferred_far ? std::string("deferred_far")
                                   : std::string("none");
        };
        const UChunk *chunk =
            world.GetBlockWorld().GetChunkManager().GetChunk(coord);
        const ColumnRecord *record =
            world.GetColumnRecords().Find(glm::ivec2(coord.x, coord.z));
        const int record_stage =
            record ? static_cast<int>(
                         UColumnRecordCoordinator::DeriveJobStageFromRecord(
                             *record))
                   : -1;
        const uint64_t record_pending_token =
            record ? record->pending.token : 0;
        const int record_pending_stage =
            record ? static_cast<int>(record->pending.stage) : -1;
        const uint64_t record_inflight_job = record ? record->inflight_job : 0;
        const bool mesh_build_inflight =
            world.GetMeshService().HasInflightMeshBuild(coord);
        const bool mesh_dirty = world.GetMeshService().IsChunkMeshDirty(coord);
        const bool gpu_extract_inflight =
            world.GetMeshService().IsGpuExtractInFlight(coord);
        const bool gpu_apply_pending =
            world.GetMeshService().IsPendingGpuApply(coord);
        const bool gpu_apply_queued =
            world.GetMeshService().IsPendingGpuQueued(coord);
        const bool repairable_geometry_debt =
            chunk && world.GetMeshService().HasScreenRayRepairableGeometryDebt(
                         coord, chunk->GetIncarnation());
        const bool drawable =
            world.GetMeshService().HasDrawableGreedyMesh(coord);
        const bool provisional_light_preview =
            world.GetMeshService().GetCache().HasProvisionalLightPreview(coord);
        const bool mesh_satisfying =
            world.GetMeshService().HasMeshSatisfyingColumnReady(coord);
        const bool geometry_debt =
            chunk && world.GetMeshService().HasGeometryPublicationDebt(
                         coord, chunk->GetIncarnation());
        const int column_emerge_state = static_cast<int>(
            world.GetColumnEmergeState(glm::ivec3(coord.x, 0, coord.z)));
        int32_t mesh_dirty_queue_index = -1;
        int32_t mesh_dirty_queue_size = 0;
        const uint8_t mesh_dirty_queue_kind =
            world.GetMeshService().GetCache().GetDirtyQueueTrace(
                coord, mesh_dirty_queue_index, mesh_dirty_queue_size);
        const uint64_t mesh_dirty_queue_age =
            world.GetMeshService().GetCache().GetDirtyQueueAgeFrames(coord);
        const bool mesh_scheduled_this_frame =
            world.GetMeshService().GetCache().WasScheduledThisFrame(coord);
        const uint64_t mesh_revision =
            world.GetMeshService().GetChunkMeshRevision(coord);
        const uint64_t world_epoch =
            world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
        const uint64_t incarnation = chunk ? chunk->GetIncarnation() : 0;
        const auto published_revisions =
            world.GetMeshService().GetCache().GetMeshPublishRevs(coord);
        int column_mesh_dirty_slices = 0;
        int column_mesh_build_slices = 0;
        int column_gpu_pending_slices = 0;
        const int max_cy =
            FloorDiv(world.GetProceduralSettings().MaxHeight, CHUNK_SIZE);
        for (int cy =
                 FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
             cy <= max_cy; ++cy)
        {
          const glm::ivec3 slice(coord.x, cy, coord.z);
          column_mesh_dirty_slices +=
              world.GetMeshService().IsChunkMeshDirty(slice) ? 1 : 0;
          column_mesh_build_slices +=
              world.GetMeshService().HasInflightMeshBuild(slice) ? 1 : 0;
          column_gpu_pending_slices +=
              (world.GetMeshService().IsGpuExtractInFlight(slice) ||
               world.GetMeshService().IsPendingGpuApply(slice) ||
               world.GetMeshService().IsPendingGpuQueued(slice))
                  ? 1
                  : 0;
        }
        CubatariumLogInfo(
            "ScreenRayRepair",
            "frame=" + std::to_string(screen_ray_frame_epoch) +
                " coord=" + std::to_string(coord.x) + "," +
                std::to_string(coord.y) + "," + std::to_string(coord.z) +
                " world_epoch=" + std::to_string(world_epoch) +
                " incarnation=" + std::to_string(incarnation) + " light_debt=" +
                std::to_string(light_debt ? 1 : 0) + " action=" + action +
                " async_before=" + std::to_string(async_before ? 1 : 0) +
                " fifo_before=" + queue_state(before) + ":" +
                std::to_string(before.queue_index) + "/" +
                std::to_string(before.queue_size) + " fifo_after=" +
                queue_state(after) + ":" + std::to_string(after.queue_index) +
                "/" + std::to_string(after.queue_size) + " flow=" + flow_kind +
                " flow_before=" + std::to_string(flow_before ? 1 : 0) +
                " flow_after=" + std::to_string(flow_after ? 1 : 0) +
                " visible_relight_outcome=" +
                std::to_string(visible_relight_outcome) +
                " visible_relight_victim_horiz=" +
                std::to_string(visible_relight_victim_horiz) +
                " visible_geometry_promoted=" +
                std::to_string(visible_geometry_promoted ? 1 : 0) +
                " flow_column_ticket=" +
                std::to_string(
                    exec.HasRepairTicket(glm::ivec2(coord.x, coord.z)) ? 1
                                                                       : 0) +
                " record_stage=" + std::to_string(record_stage) +
                " record_pending_token=" +
                std::to_string(record_pending_token) +
                " record_pending_stage=" +
                std::to_string(record_pending_stage) +
                " record_inflight_job=" + std::to_string(record_inflight_job) +
                " column_emerge_state=" + std::to_string(column_emerge_state) +
                " column_mesh_dirty_slices=" +
                std::to_string(column_mesh_dirty_slices) +
                " column_mesh_build_slices=" +
                std::to_string(column_mesh_build_slices) +
                " column_gpu_pending_slices=" +
                std::to_string(column_gpu_pending_slices) +
                " mesh_dirty_queue_kind=" +
                std::to_string(mesh_dirty_queue_kind) +
                " mesh_dirty_queue_index=" +
                std::to_string(mesh_dirty_queue_index) + "/" +
                std::to_string(mesh_dirty_queue_size) +
                " mesh_dirty_queue_age=" +
                std::to_string(mesh_dirty_queue_age) +
                " mesh_scheduled_this_frame=" +
                std::to_string(mesh_scheduled_this_frame ? 1 : 0) +
                " mesh_revision=" + std::to_string(mesh_revision) +
                " published_geom_rev=" +
                std::to_string(published_revisions.geom_rev) +
                " published_light_rev=" +
                std::to_string(published_revisions.light_rev) +
                " mesh_build_inflight=" +
                std::to_string(mesh_build_inflight ? 1 : 0) + " mesh_dirty=" +
                std::to_string(mesh_dirty ? 1 : 0) + " gpu_extract_inflight=" +
                std::to_string(gpu_extract_inflight ? 1 : 0) +
                " gpu_apply_pending=" +
                std::to_string(gpu_apply_pending ? 1 : 0) +
                " gpu_apply_queued=" +
                std::to_string(gpu_apply_queued ? 1 : 0) +
                " drawable=" + std::to_string(drawable ? 1 : 0) +
                " provisional_light_preview=" +
                std::to_string(provisional_light_preview ? 1 : 0) +
                " mesh_satisfying=" + std::to_string(mesh_satisfying ? 1 : 0) +
                " geometry_debt=" + std::to_string(geometry_debt ? 1 : 0) +
                " repairable_geometry_debt=" +
                std::to_string(repairable_geometry_debt ? 1 : 0));
      };
      bool screen_ray_preview_marked = false;
      const auto mark_direct_missing_slice = [&](glm::ivec3 coord)
      {
        UWorldMeshService &mesh_service = world.GetMeshService();
        const bool slice_has_owner =
            mesh_service.IsChunkMeshDirty(coord) ||
            mesh_service.HasInflightMeshBuild(coord) ||
            mesh_service.IsGpuExtractInFlight(coord) ||
            mesh_service.IsPendingGpuApply(coord) ||
            mesh_service.IsPendingGpuQueued(coord) ||
            mesh_service.IsPendingGpuKickedOrDispatched(coord) ||
            mesh_service.GetCache().HasPendingCaptureWork(coord) ||
            mesh_service.GetCache().WasScheduledThisFrame(coord);
        const UChunk *slice_chunk =
            world.GetBlockWorld().GetChunkManager().GetChunk(coord);
        const bool slice_needs_geometry =
            !mesh_service.HasMeshSatisfyingColumnReady(coord) ||
            (slice_chunk && mesh_service.HasScreenRayRepairableGeometryDebt(
                                coord, slice_chunk->GetIncarnation()));
        if (slice_has_owner || !slice_needs_geometry)
        {
          return 0;
        }
        const int mark_min = coord.y * CHUNK_SIZE;
        const int mark_max = mark_min + CHUNK_SIZE - 1;
        const glm::ivec2 column(coord.x, coord.z);
        const int marked = mesh_service.MarkMissingSlicesDirtyPriority(
            world.GetBlockWorld(), glm::ivec3(column.x, 0, column.y), mark_min,
            mark_max);
        if (marked > 0)
        {
          world.GetPhysicsTelemetryMutable().FmDirtyEnqueueN += marked;
          world.SetColumnEmergeState(glm::ivec3(column.x, 0, column.y),
                                     ColumnEmergeState::Meshing);
        }
        return marked;
      };
      const auto promote_visible_geometry_debt =
          [&](glm::ivec3 coord, bool screen_ray_selected)
      {
        if (!screen_ray_selected)
        {
          return false;
        }
        const UChunk *chunk =
            world.GetBlockWorld().GetChunkManager().GetChunk(coord);
        if (!chunk ||
            !world.GetMeshService().HasScreenRayRepairableGeometryDebt(
                coord, chunk->GetIncarnation()))
        {
          return false;
        }
        return world.GetMeshService().GetCache().PrioritizeScreenRayRepair(
            coord);
      };
      const auto enqueue_first_mesh =
          [&](glm::ivec3 coord, bool screen_ray_selected)
      {
        const glm::ivec2 column(coord.x, coord.z);
        bool visible_geometry_promoted =
            promote_visible_geometry_debt(coord, screen_ray_selected);
        const bool light_debt = world.IsPendingLightBeforeMeshSlice(coord);
        const glm::ivec2 world_key(coord.x * CHUNK_SIZE, coord.z * CHUNK_SIZE);
        const auto queue_before =
            world.Persistence
                ? world.Persistence->GetTerrainColumnRelightQueueInfo(world_key)
                : UWorldPersistence::TerrainColumnRelightQueueInfo{};
        const bool async_before = world.IsAsyncRelightColumnInFlight(column);
        const auto queue_after_now = [&]()
        {
          return world.Persistence
                     ? world.Persistence->GetTerrainColumnRelightQueueInfo(
                           world_key)
                     : UWorldPersistence::TerrainColumnRelightQueueInfo{};
        };
        if (light_debt)
        {
          const char *light_action = "pending_light_without_persistence";
          bool flow_before = false;
          bool flow_after = false;
          const char *flow_kind = "none";
          uint8_t visible_relight_outcome = 0;
          int visible_relight_victim_horiz = -1;
          bool visible_relight_admitted = false;
          if (screen_ray_selected && world.Persistence && !async_before)
          {
            const int min_world_y = std::max(
                world.GetProceduralSettings().MinHeight, coord.y * CHUNK_SIZE);
            const int max_world_y =
                std::min(world.GetProceduralSettings().MaxHeight,
                         min_world_y + CHUNK_SIZE - 1);
            visible_relight_admitted = world.Persistence->EnqueueVisibleRelight(
                world_key.x, world_key.y, min_world_y, max_world_y, focus_horiz,
                kVisualStageFirstMeshRelightForwardHoriz,
                protected_screen_ray_columns, &visible_relight_outcome,
                &visible_relight_victim_horiz, __FUNCTION__);
            if (visible_relight_admitted)
            {
              world.Persistence->NoteVisibleFirstMeshRelight(
                  world_key, min_world_y, max_world_y);
              flow_before = exec.Scheduler().Contains(
                  column, ColumnWorkKind::RelightThenMesh);
              flow_after = flow_before;
              flow_kind = "screen_ray_visible_relight";
              light_action = "screen_ray_visible_relight_admitted";
            }
          }
          if (visible_relight_admitted)
          {
            // The exact screen-ray target now owns bounded visible FIFO work.
            // Leave any existing Flow ticket alone; it will observe the FIFO
            // owner when drained and cannot enqueue a duplicate relight.
          }
          else if (world.Persistence &&
                   world.Persistence->IsTerrainColumnRelightQueued(world_key))
          {
            bool promoted = false;
            if (!async_before)
            {
              promoted =
                  world.Persistence->PrioritizeTerrainColumnRelight(world_key);
            }
            light_action =
                async_before
                    ? "fifo_queued_async_owner"
                    : (promoted ? "fifo_promoted" : "fifo_promotion_rejected");
          }
          else if (async_before)
          {
            light_action = "async_owner_without_fifo";
          }
          else if (world.Persistence)
          {
            flow_before = exec.Scheduler().Contains(
                column, ColumnWorkKind::RelightThenMesh);
            ColumnWorkItem relight{};
            relight.column = column;
            relight.kind = ColumnWorkKind::RelightThenMesh;
            relight.priority = 116;
            relight.scan_full_focus = false;
            relight.cy = coord.y;
            exec.EnqueueForWorld(world, relight);
            flow_after = exec.Scheduler().Contains(
                column, ColumnWorkKind::RelightThenMesh);
            flow_kind = "relight";
            light_action = flow_after ? "relight_flow_ticket_present"
                                      : "relight_flow_ticket_rejected";
          }
          // Keep the relight owner, and let one exact screen-ray witness
          // produce a bounded ambient first-mesh preview while light settles.
          // The normal snapshot stamps and provisional-light draw path still
          // apply; this only avoids leaving the selected solid slice empty.
          int preview_marked = 0;
          // The selected list already contains only bounded exact-ray solid
          // candidates. Its first no-mesh slice may differ from miss_coord
          // when a higher-ranked stale-geometry hit owns the primary witness.
          if (screen_ray_selected && !screen_ray_preview_marked &&
              !world.GetMeshService().HasDrawableGreedyMesh(coord))
          {
            preview_marked = mark_direct_missing_slice(coord);
            screen_ray_preview_marked = preview_marked > 0;
            if (preview_marked > 0)
              visible_geometry_promoted |=
                  promote_visible_geometry_debt(coord, true);
          }
          if (preview_marked > 0)
          {
            light_action = "relight_plus_unlit_preview_dirty";
          }
          write_screen_ray_repair_trace(
              coord, screen_ray_selected, light_action, light_debt,
              async_before, flow_before, flow_after, visible_geometry_promoted,
              flow_kind, visible_relight_outcome, visible_relight_victim_horiz,
              queue_before, queue_after_now());
          return;
        }
        ColumnWorkItem fm{};
        fm.column = column;
        fm.kind = ColumnWorkKind::FirstMesh;
        fm.priority = 112;
        fm.scan_full_focus = false;
        fm.cy = coord.y;
        const bool flow_before =
            exec.Scheduler().Contains(column, ColumnWorkKind::FirstMesh);
        exec.EnqueueForWorld(world, fm);
        const bool flow_after =
            exec.Scheduler().Contains(column, ColumnWorkKind::FirstMesh);
        int direct_slice_marked = 0;
        // A column-level Flow ticket is not a concrete owner for this slice.
        // It may already be queued behind other column work after the Dirty
        // ticket for this exact geometry/coverage debt was consumed. Let the
        // per-slice owner check decide whether a direct repair is still needed.
        if (screen_ray_selected && !light_debt)
        {
          direct_slice_marked = mark_direct_missing_slice(coord);
          if (direct_slice_marked > 0)
            visible_geometry_promoted |=
                promote_visible_geometry_debt(coord, true);
        }
        if (screen_ray_selected)
        {
          write_screen_ray_repair_trace(
              coord, screen_ray_selected,
              direct_slice_marked > 0
                  ? "first_mesh_slice_dirty_direct"
                  : (flow_after ? "first_mesh_ticket_present"
                                : "first_mesh_ticket_rejected"),
              light_debt, async_before, flow_before, flow_after,
              visible_geometry_promoted, "first_mesh", 0, -1, queue_before,
              queue_after_now());
        }
      };
      const bool primary_first_mesh_enqueued =
          world.PhysicsTelemetryData.MissHoriz <= 1 && missing_drawable;
      if (primary_first_mesh_enqueued)
      {
        bool primary_is_selected_ray = false;
        for (size_t i = 0; i < screen_ray_repair_count; ++i)
        {
          primary_is_selected_ray = primary_is_selected_ray ||
                                    screen_ray_repair_coords[i] == miss_coord;
        }
        enqueue_first_mesh(miss_coord, primary_is_selected_ray);
      }
      // Route a bounded set of ray-confirmed missing or stale geometry slices
      // through ColumnFlow. Existing drawable images remain available until a
      // newer geometry/coverage revision publishes successfully.
      for (size_t i = 0; i < screen_ray_repair_count; ++i)
      {
        const glm::ivec3 coord = screen_ray_repair_coords[i];
        if (primary_first_mesh_enqueued && coord.x == miss_coord.x &&
            coord.z == miss_coord.z)
        {
          const bool visible_geometry_promoted =
              coord != miss_coord && promote_visible_geometry_debt(coord, true);
          if (capture_screen_ray_trace && coord != miss_coord)
          {
            const UWorldPersistence::TerrainColumnRelightQueueInfo queue_info =
                world.Persistence
                    ? world.Persistence->GetTerrainColumnRelightQueueInfo(
                          glm::ivec2(coord.x * CHUNK_SIZE,
                                     coord.z * CHUNK_SIZE))
                    : UWorldPersistence::TerrainColumnRelightQueueInfo{};
            write_screen_ray_repair_trace(
                coord, true, "shadowed_by_primary_column_ticket",
                world.IsPendingLightBeforeMeshSlice(coord),
                world.IsAsyncRelightColumnInFlight(
                    glm::ivec2(coord.x, coord.z)),
                false, false, visible_geometry_promoted, "primary_first_mesh",
                0, -1, queue_info, queue_info);
          }
          continue;
        }
        enqueue_first_mesh(coord, true);
      }
    }
  }
  else
  {
    world.PhysicsTelemetryData.MissCx = 0;
    world.PhysicsTelemetryData.MissCy = 0;
    world.PhysicsTelemetryData.MissCz = 0;
    world.PhysicsTelemetryData.MissHoriz = 0;
    world.PhysicsTelemetryData.MissScreenRayCandidate = 0;
    world.PhysicsTelemetryData.RelightWitnessHoldN = 0;
    world.GetColumnFlowExecutor().SetPromoteRelightHold(glm::ivec2(0), false);
    if (world.Persistence)
    {
      world.Persistence->SetRelightFifoPin(glm::ivec2(0), false);
    }
  }
  pt.PrepRefreshMissMs = lap_ms(miss_t0);
  pt.PrepRefreshMissOtherMs = std::max(
      0.0, pt.PrepRefreshMissMs - pt.PrepRefreshMissRadiusQueryMs -
               pt.PrepRefreshScreenRayProbeMs - pt.PrepRefreshFindNearestMs);
  const glm::ivec3 camera_ground(focus_horiz.x, 0, focus_horiz.z);
  const auto camera_complete_t0 = std::chrono::high_resolution_clock::now();
  bool incomplete_camera_column = false;
  if (LastCameraTerrainCompleteFrame == StreamingFrameCounter &&
      LastCameraTerrainCompleteGround == camera_ground)
  {
    incomplete_camera_column = !LastCameraTerrainComplete;
  }
  else if (Streamer)
  {
    const bool complete = Streamer->IsTerrainChunkCompleteCached(camera_ground);
    LastCameraTerrainCompleteGround = camera_ground;
    LastCameraTerrainComplete = complete;
    LastCameraTerrainCompleteFrame = StreamingFrameCounter;
    incomplete_camera_column = !complete;
  }
  else
  {
    incomplete_camera_column = !IsTerrainChunkComplete(
        world.GetBlockWorld(), camera_ground,
        world.GetProceduralSettings().MaxHeight, kNoTerrainChunkSlice,
        world.GetProceduralSettings().MinHeight);
  }
  pt.PrepRefreshCameraCompleteMs = lap_ms(camera_complete_t0);
  const glm::ivec2 under_xz(focus_horiz.x, focus_horiz.z);
  const auto underfeet_probe_t0 = std::chrono::high_resolution_clock::now();
  int band_min_y = std::max(world.GetProceduralSettings().MinHeight,
                            focus_block.y - CHUNK_SIZE);
  int band_max_y = std::min(world.GetProceduralSettings().MaxHeight,
                            focus_block.y + CHUNK_SIZE * 2);
  const bool missing_underfeet_mesh =
      missing_near &&
      !ColumnBandHasPresentableMesh(world, under_xz, band_min_y, band_max_y);
  pt.PrepRefreshUnderfeetProbeMs = lap_ms(underfeet_probe_t0);
  const bool missing_underfeet =
      missing_underfeet_mesh && !incomplete_camera_column;
  const auto pending_t0 = std::chrono::high_resolution_clock::now();
  const int miss_horiz_early = world.PhysicsTelemetryData.MissHoriz;
  const bool visual_holes_early =
      missing_near && (missing_underfeet || miss_horiz_early <= 2);
  const bool rim_witness_idle_diet_pre =
      missing_near && !visual_holes_early && miss_horiz_early >= 3 &&
      !missing_underfeet && last_unfinished_hint <= 7 && capture_calm &&
      movement_speed > 50.0f;
  const bool diet_cruise_cadence =
      !stream_simple && (moving_for_telemetry || rim_witness_idle_diet_pre);
  const int effective_pl_radius = (diet_cruise_cadence && !visual_holes_early)
                                      ? std::min(pending_pl_radius, 2)
                                      : pending_pl_radius;
  const int pending_light_focus =
      world.CountPendingLightBeforeMeshNear(focus_horiz, effective_pl_radius);
  pt.PrepRefreshPendingMs = lap_ms(pending_t0);
  const auto input_fill_t0 = std::chrono::high_resolution_clock::now();
  const bool pending_underfeet =
      world.IsPendingLightBeforeMesh(glm::ivec2(focus_horiz.x, focus_horiz.z));

  StreamingPressureInput in;
  in.pending_light_total = static_cast<int>(world.GetPendingLightBeforeMeshCount());
  const int service_radius = DeferredRelightServiceRadius(focus_radius);
  const int service_pending = effective_pl_radius == service_radius
      ? pending_light_focus
      : world.CountPendingLightBeforeMeshNear(focus_horiz, service_radius);
  // NeedsSpawnRingCatchUp also fires during travel on any post-load
  // ring miss. Only the actual entry session needs whole-world pressure.
  in.pending_light = enter_lit || enter_mesh_warmup || world.IsEnterSessionActive()
      ? in.pending_light_total
      : PendingLightPressure(in.pending_light_total, service_pending,
                             URuntimeTuning::Get().PendingLightSoftCap);
  in.dirty = static_cast<int>(world.GetMeshService().GetDirtyCount());
  in.frame_ms = world.GetLastMovementFrameMs();
  in.stream_phase_ms = world.PhysicsTelemetryData.WorldStreamingPhaseMs;
  // Pressure focus mode: near miss / underfeet only — rim backlog is not
  // crisis.
  const int miss_horiz = world.PhysicsTelemetryData.MissHoriz;
  in.visual_holes = missing_near && (missing_underfeet || miss_horiz <= 2);
  pt.FocusProxyMissCx = -1;
  pt.FocusProxyMissCy = -1;
  pt.FocusProxyMissCz = -1;
  pt.FocusProxyFlowTicketKind = -1;
  pt.FocusProxyFlowTicketPriority = 0;
  pt.FocusProxyColumnJobStage = -1;
  pt.FocusProxyMeshDirty = 0;
  pt.FocusProxyBuildInFlight = 0;
  pt.FocusProxyPendingGpuApply = 0;
  pt.FocusProxyDrawableMesh = 0;
  pt.FocusProxySatisfyingMesh = 0;
  pt.FocusProxyGeometryDebt = 0;
  pt.FocusProxyRepairableGeometryDebt = 0;
  if (in.visual_holes)
  {
    const glm::ivec3 miss_chunk(pt.MissCx, pt.MissCy, pt.MissCz);
    const glm::ivec2 miss_column(pt.MissCx, pt.MissCz);
    pt.FocusProxyMissCx = miss_chunk.x;
    pt.FocusProxyMissCy = miss_chunk.y;
    pt.FocusProxyMissCz = miss_chunk.z;
    ColumnWorkItem ticket{};
    const auto &flow = world.GetColumnFlowExecutor();
    if (flow.Scheduler().GetLiveTicket(miss_column, ticket))
    {
      pt.FocusProxyFlowTicketKind = static_cast<int>(ticket.kind);
      pt.FocusProxyFlowTicketPriority = ticket.priority;
    }
    pt.FocusProxyColumnJobStage =
        static_cast<int>(flow.GetColumnJobStage(miss_column));
    const UWorldMeshService &mesh_service = world.GetMeshService();
    pt.FocusProxyMeshDirty = mesh_service.IsChunkMeshDirty(miss_chunk) ? 1 : 0;
    pt.FocusProxyBuildInFlight =
        mesh_service.HasInflightMeshBuild(miss_chunk) ? 1 : 0;
    pt.FocusProxyPendingGpuApply =
        mesh_service.IsPendingGpuApply(miss_chunk) ? 1 : 0;
    pt.FocusProxyDrawableMesh =
        mesh_service.HasDrawableGreedyMesh(miss_chunk) ? 1 : 0;
    pt.FocusProxySatisfyingMesh =
        mesh_service.HasMeshSatisfyingColumnReady(miss_chunk) ? 1 : 0;
    const UChunk *proxy_chunk =
        world.GetBlockWorld().GetChunkManager().GetChunk(miss_chunk);
    if (proxy_chunk)
    {
      const uint64_t incarnation = proxy_chunk->GetIncarnation();
      pt.FocusProxyGeometryDebt =
          mesh_service.HasGeometryPublicationDebt(miss_chunk, incarnation) ? 1
                                                                           : 0;
      pt.FocusProxyRepairableGeometryDebt =
          mesh_service.HasScreenRayRepairableGeometryDebt(miss_chunk,
                                                          incarnation)
              ? 1
              : 0;
    }
  }
  in.underfeet_need = FeetColumnUnderfeetNeed(
      incomplete_camera_column, missing_underfeet_mesh, pending_underfeet);
  in.pending_light_focus = pending_light_focus;
  LastPendingLightFocus = pending_light_focus;
  pt.PrepRefreshInputFillMs = lap_ms(input_fill_t0);
  const auto pressure_eval_t0 = std::chrono::high_resolution_clock::now();
  LastPressureCaps = EvaluateStreamingPressure(in, PressureState);
  pt.PrepRefreshPressureEvalMs = lap_ms(pressure_eval_t0);

  const auto diet_flags_t0 = std::chrono::high_resolution_clock::now();
  world.PhysicsTelemetryData.StreamPressure =
      static_cast<int>(LastPressureCaps.level);
  world.PhysicsTelemetryData.BackpressureLevel =
      static_cast<int>(LastPressureCaps.level);
  world.PhysicsTelemetryData.PendingLightFocus = pending_light_focus;
  const bool rim_witness_idle_diet = missing_near && !in.visual_holes &&
                                     miss_horiz >= 3 && !missing_underfeet &&
                                     last_unfinished_hint <= 7 &&
                                     capture_calm && movement_speed > 50.0f;
  const bool diet_cruise_cadence_final =
      !stream_simple && (moving_for_telemetry || rim_witness_idle_diet);
  const bool stand_stable_prep_diet = ShouldUseStandStablePrepDiet(
      moving_for_telemetry, in.visual_holes, miss_horiz, last_unfinished_hint);
  pt.PrepRefreshDietFlagsMs += lap_ms(diet_flags_t0);
  const auto sticky_t0 = std::chrono::high_resolution_clock::now();
  const bool cruise_ring_reuse =
      diet_cruise_cadence_final && !in.visual_holes && !pending_underfeet;

  const int witness_retarget_delta = static_cast<int>(
      world.PhysicsTelemetryData.SoftDeferWitnessRetarget >=
              rp.last_softdefer_witness_retarget
          ? world.PhysicsTelemetryData.SoftDeferWitnessRetarget -
                rp.last_softdefer_witness_retarget
          : 0);
  const int keep_cols_now = (2 * focus_radius + 1) * (2 * focus_radius + 1);
  const bool sticky_focus_jumped =
      focus_ground.x != rp.last_sticky_focus_xz.x ||
      focus_ground.z != rp.last_sticky_focus_xz.y;
  const bool sticky_keep_changed = keep_cols_now != rp.last_sticky_keep_cols;
  const int sticky_epoch_delta =
      ring_sample_prev.valid
          ? world.GetStreamingFrameEpoch() - ring_sample_prev.frame_epoch
          : 999;
  const bool sticky_ring_resync = ShouldRefreshRingResyncForFocusJump(
      sticky_focus_jumped, sticky_keep_changed, ring_sample_prev.valid,
      sticky_epoch_delta, witness_retarget_delta);
  int sticky_remesh = 0;
  int pending_dark = 0;
  int provisional_light_preview = 0;
  double sticky_black_ms = 0.0;
  double pending_dark_ms = 0.0;
  double provisional_preview_ms = 0.0;
  std::size_t sticky_scanned_columns = 0;
  std::size_t sticky_y_slice_checks = 0;
  std::size_t pending_scanned_columns = 0;
  std::size_t pending_y_slice_checks = 0;
  std::size_t provisional_scanned_meshes = 0;
  if (cruise_ring_reuse && !sticky_ring_resync)
  {
    sticky_remesh = ring_sample_prev.black_sticky;
    pending_dark = ring_sample_prev.pending_light;
    provisional_light_preview = ring_sample_prev.provisional_light_preview;
  }
  else
  {
    auto helper_t0 = std::chrono::high_resolution_clock::now();
    sticky_remesh = world.CountBlackStickyFocusMeshes(
        focus_ground, focus_radius, &sticky_scanned_columns,
        &sticky_y_slice_checks);
    sticky_black_ms = lap_ms(helper_t0);
    helper_t0 = std::chrono::high_resolution_clock::now();
    pending_dark = world.CountPendingDarkFocusMeshes(focus_ground, focus_radius,
                                                     &pending_scanned_columns,
                                                     &pending_y_slice_checks);
    pending_dark_ms = lap_ms(helper_t0);
    helper_t0 = std::chrono::high_resolution_clock::now();
    provisional_light_preview = world.CountProvisionalLightPreviewFocusMeshes(
        focus_ground, focus_radius, &provisional_scanned_meshes);
    provisional_preview_ms = lap_ms(helper_t0);
    rp.last_sticky_focus_xz = glm::ivec2(focus_ground.x, focus_ground.z);
    rp.last_sticky_keep_cols = keep_cols_now;
    pt.PrepRefreshRingResyncMs += lap_ms(sticky_t0);
  }
  pt.PrepRefreshStickyMs = lap_ms(sticky_t0);
  if (pt.PrepRefreshRingResyncMs >= 5.0)
  {
    static const char *const detail_trace_env =
        std::getenv("CUBA_STREAMING_DETAIL_TRACE");
    if (detail_trace_env && detail_trace_env[0] == '1')
    {
      const std::string message =
          "detail=ring_resync focus=(" + std::to_string(focus_ground.x) + "," +
          std::to_string(focus_ground.z) +
          ") radius=" + std::to_string(focus_radius) +
          " elapsed_ms=" + std::to_string(pt.PrepRefreshRingResyncMs) +
          " sticky_ms=" + std::to_string(sticky_black_ms) +
          " pending_dark_ms=" + std::to_string(pending_dark_ms) +
          " provisional_ms=" + std::to_string(provisional_preview_ms) +
          " sticky_set_n=" +
          std::to_string(world.StickyRemeshAfterLight.size()) +
          " sticky_scanned_n=" + std::to_string(sticky_scanned_columns) +
          " sticky_y_checks_n=" + std::to_string(sticky_y_slice_checks) +
          " sticky_match_n=" + std::to_string(sticky_remesh) +
          " pending_set_n=" +
          std::to_string(world.PendingLightBeforeMesh.size()) +
          " pending_scanned_n=" + std::to_string(pending_scanned_columns) +
          " pending_y_checks_n=" + std::to_string(pending_y_slice_checks) +
          " pending_match_n=" + std::to_string(pending_dark) +
          " preview_mesh_scan_n=" + std::to_string(provisional_scanned_meshes) +
          " preview_match_n=" + std::to_string(provisional_light_preview);
      CubatariumLogInfo("StreamingDetail", message);
    }
  }
  const int dark_preview = sticky_remesh + pending_dark;
  // Cruise: CountUnfinishedVisualNear/ByFacing walk the whole focus ring with
  // IsTerrainChunkComplete + IsColumnRenderReady — ~5–9ms of stream_ms on
  // no-hole fly (CB wall_ms_no_holes). Idle/stop still needs the full count
  // for F2 fd_end / not_ready. Holes still use HasMissing above.
  // Cruise: sample unfinished every N frames. Hold last SoT count between
  // samples for UnfinishedVisual / FocusNotRenderReady (ARCH gates).
  // FocusPressure = pending+dirty proxy for scheduler pressure only.

  const auto diet_dirty_setup_t0 = std::chrono::high_resolution_clock::now();

  int focus_dirty_chunks = rp.last_focus_dirty;
  const auto &ring_prev_early = world.GetFocusRingVisualSample();
  const int column_no_mesh_hint_early =
      ring_prev_early.valid ? ring_prev_early.column_loaded_no_mesh_n : 0;
  const bool rim_hole_pressure_early = ShouldComputeRimHolePressure(
      miss_horiz, last_unfinished_hint, rp.last_focus_dirty,
      column_no_mesh_hint_early, missing_near);
  if (focus_horiz != rp.last_dirty_focus ||
      focus_radius != rp.last_dirty_radius)
  {
    rp.focus_dirty_sample_cd = 0;
    rp.last_dirty_focus = focus_horiz;
    rp.last_dirty_radius = focus_radius;
  }
  if (!diet_cruise_cadence_final || in.visual_holes ||
      rim_hole_pressure_early || --rp.focus_dirty_sample_cd <= 0)
  {
    pt.PrepRefreshDietFlagsMs += lap_ms(diet_dirty_setup_t0);
    const auto dirty_t0 = std::chrono::high_resolution_clock::now();
    focus_dirty_chunks =
        world.GetMeshService().CountDirtyWithinHorizontalRadius(focus_horiz,
                                                                focus_radius);
    pt.PrepRefreshDirtyMs = lap_ms(dirty_t0);
    pt.FocusDirtyReconcileDelta =
        world.GetMeshService().GetLastFocusDirtyReconcileDelta();
    rp.last_focus_dirty = focus_dirty_chunks;
    rp.focus_dirty_sample_cd = (diet_cruise_cadence_final && !in.visual_holes &&
                                !rim_hole_pressure_early)
                                   ? 8
                                   : 0;
  }
  else
  {
    pt.PrepRefreshDietFlagsMs += lap_ms(diet_dirty_setup_t0);
  }

  const bool unfinished_focus_jumped =
      focus_horiz.x != rp.last_unfinished_focus.x ||
      focus_horiz.z != rp.last_unfinished_focus.z ||
      focus_radius != rp.last_unfinished_radius;
  bool unfinished_census_invalidated = false;
  int unfinished_visual = 0;
  int focus_pressure = 0;
  const auto unfinished_t0 = std::chrono::high_resolution_clock::now();
  if (unfinished_focus_jumped)
  {
    // Keep UnfinishedVisualCache intact so CountUnfinishedVisualNear can slide
    // the overlapping ring instead of reclassifying all (2R+1)^2 columns.
    unfinished_census_invalidated = true;
    rp.last_unfinished_focus = focus_horiz;
    rp.last_unfinished_radius = focus_radius;
    rp.unfinished_sample_cd = 0;
  }
  const auto &ring_prev = world.GetFocusRingVisualSample();
  const int column_no_mesh_hint =
      ring_prev.valid ? ring_prev.column_loaded_no_mesh_n : 0;
  bool rim_hole_pressure = ShouldComputeRimHolePressure(
      miss_horiz, last_unfinished_hint, focus_dirty_chunks, column_no_mesh_hint,
      missing_near);
  if (pt.FocusDirtyReconcileDelta > 0)
  {
    world.InvalidateUnfinishedVisualCache();
    unfinished_census_invalidated = true;
    rp.unfinished_sample_cd = 0;
    rp.unfinished_reuse_age = 0;
  }
  else if (witness_retarget_delta > 0)
  {
    // Retarget sites already marked the 1-2 affected columns dirty in
    // UnfinishedVisualCache; trigger an immediate incremental refresh instead
    // of discarding all (2R+1)^2 cached columns every frame.
    unfinished_census_invalidated = true;
    rp.unfinished_sample_cd = 0;
    rp.unfinished_reuse_age = 0;
  }
  // Publication can finish between two scheduled samples. Keep the held
  // count and the cached classes in sync without forcing a full ring walk.
  if (const auto current = world.RecheckInnerMissingMeshes(focus_horiz, focus_radius))
    rp.last_unfinished_visual = *current;
  // R3.6: do not force every-frame unfinished walk on rim_hole_pressure —
  // heal still sees pressure via admission; scan cadence is diet/telemetry.
  // R4.5.1: under mh∈[1,2] && !underfeet, reuse unfinished 1–2 frames (cadence
  // only — do not starve mh==0 / underfeet / capture backlog).
  const bool near_mh_unfinished_reuse =
      in.visual_holes && miss_horiz >= 1 && miss_horiz <= 2 &&
      !pending_underfeet && !missing_underfeet && rp.unfinished_reuse_age < 2;
  // Never take a cadence-reuse path after invalidating the cache: the held
  // scalar belongs to the previous focus/ownership epoch, while the detailed
  // readiness-class census has just been cleared. Rebuild both from the same
  // focus before publishing telemetry or making downstream budget decisions.
  bool force_full_unfinished = unfinished_census_invalidated ||
                               !diet_cruise_cadence_final ||
                               pending_underfeet || capture_backlog ||
                               (in.visual_holes && !near_mh_unfinished_reuse);
  const bool unfinished_sample_due = --rp.unfinished_sample_cd <= 0;
  // R4.2: under calm cruise rim, reuse unfinished sample for K frames before
  // another full R_stream walk (cruise_scan_fast is computed later; use diet).
  const bool cruise_unfinished_defer =
      diet_cruise_cadence_final && miss_horiz >= 3 && !in.visual_holes &&
      !pending_underfeet && !capture_backlog && rp.unfinished_reuse_age < 6;
  if (force_full_unfinished)
  {
    rp.last_unfinished_visual =
        world.CountUnfinishedVisualNear(focus_horiz, focus_radius);
    unfinished_visual = rp.last_unfinished_visual;
    focus_pressure = unfinished_visual;
    rp.unfinished_sample_cd = 0;
    rp.unfinished_reuse_age = 0;
  }
  else if (near_mh_unfinished_reuse)
  {
    unfinished_visual = rp.last_unfinished_visual;
    ++rp.unfinished_reuse_age;
    rp.unfinished_sample_cd = 2;
    focus_pressure =
        pending_light_focus +
        (focus_dirty_chunks > 0 ? std::min(focus_dirty_chunks, 8) : 0);
    if (focus_pressure < unfinished_visual)
    {
      focus_pressure = unfinished_visual;
    }
  }
  else if (unfinished_sample_due && cruise_unfinished_defer)
  {
    unfinished_visual = rp.last_unfinished_visual;
    ++rp.unfinished_reuse_age;
    rp.unfinished_sample_cd = 4;
    focus_pressure =
        pending_light_focus +
        (focus_dirty_chunks > 0 ? std::min(focus_dirty_chunks, 8) : 0);
    if (focus_pressure < unfinished_visual)
    {
      focus_pressure = unfinished_visual;
    }
  }
  else if (unfinished_sample_due)
  {
    rp.last_unfinished_visual =
        world.CountUnfinishedVisualNear(focus_horiz, focus_radius);
    unfinished_visual = rp.last_unfinished_visual;
    focus_pressure = unfinished_visual;
    rp.unfinished_reuse_age = 0;
    rp.unfinished_sample_cd =
        ShouldUseStandStablePrepDiet(moving_for_telemetry, in.visual_holes,
                                     miss_horiz, unfinished_visual)
            ? UnfinishedSampleCooldownFramesStandStable(unfinished_visual)
            : (diet_cruise_cadence_final && miss_horiz >= 2
                   ? UnfinishedSampleCooldownFramesCruise(
                         diet_cruise_cadence_final, miss_horiz,
                         unfinished_visual)
                   : UnfinishedSampleCooldownFrames(unfinished_visual));
  }
  else if (ShouldReuseUnfinishedVisualSample(
               diet_cruise_cadence_final, in.visual_holes, rim_hole_pressure,
               pending_underfeet, rp.unfinished_sample_cd))
  {
    unfinished_visual = rp.last_unfinished_visual;
    ++rp.unfinished_reuse_age;
    focus_pressure =
        pending_light_focus +
        (focus_dirty_chunks > 0 ? std::min(focus_dirty_chunks, 8) : 0);
    if (focus_pressure < unfinished_visual)
    {
      focus_pressure = unfinished_visual;
    }
  }
  else
  {
    unfinished_visual = rp.last_unfinished_visual;
    if (in.visual_holes && unfinished_visual == 0)
    {
      unfinished_visual = 1;
    }
    focus_pressure =
        pending_light_focus +
        (focus_dirty_chunks > 0 ? std::min(focus_dirty_chunks, 8) : 0);
    if (focus_pressure < unfinished_visual)
    {
      focus_pressure = unfinished_visual;
    }
  }
  rim_hole_pressure = ShouldComputeRimHolePressure(
      miss_horiz, unfinished_visual, focus_dirty_chunks,
      std::max(column_no_mesh_hint, unfinished_visual), missing_near);
  const bool focus_pressure_rising =
      focus_pressure > rp.prev_focus_pressure + 1;
  rp.prev_focus_pressure = focus_pressure;
  const bool rim_perf_diet =
      diet_cruise_cadence_final && !in.visual_holes &&
      !ShouldExitRimPerfDiet(rim_hole_pressure, rp.unfinished_reuse_age,
                             focus_pressure_rising);
  pt.PrepRefreshUnfinishedMs = lap_ms(unfinished_t0);
  const auto body_t0 = std::chrono::high_resolution_clock::now();
  world.SetLastUnfinishedVisualSample(unfinished_visual);
  rp.last_softdefer_witness_retarget =
      world.PhysicsTelemetryData.SoftDeferWitnessRetarget;
  {
    UWorld::FocusRingVisualSample sample{};
    sample.frame_epoch = world.GetStreamingFrameEpoch();
    sample.pending_light = pending_light_focus;
    sample.dirty_n = focus_dirty_chunks;
    sample.black_sticky = sticky_remesh;
    sample.provisional_light_preview = provisional_light_preview;
    sample.unfinished = unfinished_visual;
    sample.valid = true;
    world.SetFocusRingVisualSample(sample);
  }
  world.PhysicsTelemetryData.FocusStickyRemesh = sticky_remesh;
  world.PhysicsTelemetryData.FocusPendingDark = pending_dark;
  world.PhysicsTelemetryData.FocusDarkMesh = dark_preview;
  // Era39 A4: split Type A — pending-dark (hidden) vs sticky remesh (preview).
  world.PhysicsTelemetryData.FocusDarkMeshHidden = pending_dark;
  world.PhysicsTelemetryData.FocusDarkMeshPreview = sticky_remesh;
  world.PhysicsTelemetryData.FocusProvisionalLightPreview =
      provisional_light_preview;
  // Era16 TD-052: VisibleBlack column SoT (independent of StickyRemesh set).
  // Cruise: every 4 frames. Stand: every frame until VB raw stable, then
  // cadence 4 (FZ2.7-P17: idle every-frame scan burned stream_ms on 100413).
  {

    VisibleBlackFocusCounts vb_counts{};
    const bool do_full_scan =
        rp.visible_black_sample_cd <= 0 ||
        (!diet_cruise_cadence_final && rp.vb_focus_stable_frames < 4);
    const bool ticketed_consume_scan =
        !diet_cruise_cadence_final || rp.last_visible_black_no_ticket > 10;
    const auto vb_t0 = std::chrono::high_resolution_clock::now();
    if (do_full_scan)
    {
      const auto vb_raw_t0 = std::chrono::high_resolution_clock::now();
      const int prev_raw = rp.vb_pending_raw;
      vb_counts = world.CountVisibleBlackFocusMeshes(focus_ground, focus_radius,
                                                     ticketed_consume_scan,
                                                     rp.vb_focus_stable_frames);
      const int raw_vb = vb_counts.focus_n;
      pt.PrepRefreshVbRawMs += lap_ms(vb_raw_t0);
      world.PhysicsTelemetryData.VisibleBlackFocusRawN = raw_vb;
      if (prev_raw > 0 && raw_vb == prev_raw)
      {
        ++rp.vb_focus_stable_frames;
      }
      else
      {
        rp.vb_focus_stable_frames = 0;
      }
      rp.last_visible_black_no_ticket = vb_counts.no_ticket;
      rp.last_visible_black_progress = vb_counts.progress;
      rp.last_visible_black_stalled = vb_counts.stalled;
      rp.last_visible_black_stale_lit = vb_counts.stale_lit;
      rp.last_visible_black_fully_dark_repair = vb_counts.fully_dark_repair;
      rp.last_visible_black_fully_dark_no_ticket =
          vb_counts.fully_dark_no_ticket;
      rp.last_visible_black_fully_dark_stalled = vb_counts.fully_dark_stalled;
      rp.last_visible_black_legal_dark = vb_counts.legal_dark;
      world.PhysicsTelemetryData.StalledSampleN = vb_counts.stalled_sample_n;
      world.PhysicsTelemetryData.StalledSampleHasTicketN =
          vb_counts.stalled_sample_has_ticket_n;
      world.PhysicsTelemetryData.StalledSamplePendingLightN =
          vb_counts.stalled_sample_pending_light_n;
      if (std::abs(raw_vb - rp.vb_published) > 3)
      {
        rp.vb_published = raw_vb;
        rp.vb_pending_raw = raw_vb;
        rp.vb_pending_stable = 0;
      }
      else if (raw_vb == rp.vb_pending_raw)
      {
        ++rp.vb_pending_stable;
        if (rp.vb_pending_stable >= 4)
        {
          rp.vb_published = raw_vb;
        }
      }
      else
      {
        rp.vb_pending_raw = raw_vb;
        rp.vb_pending_stable = 1;
      }
      rp.visible_black_sample_cd = VbRawScanCadenceFrames(
          diet_cruise_cadence_final, rp.vb_focus_stable_frames,
          rp.last_visible_black_stalled, rp.vb_published);
      pt.PrepRefreshVbMs += lap_ms(vb_t0);
      UWorld::VisibleBlackFocusSample vb_sample{};
      vb_sample.frame_epoch = world.GetStreamingFrameEpoch();
      vb_sample.focus_n = rp.vb_published;
      vb_sample.no_ticket_n = rp.last_visible_black_no_ticket;
      vb_sample.progress_n = rp.last_visible_black_progress;
      vb_sample.stalled_n = rp.last_visible_black_stalled;
      vb_sample.valid = true;
      world.SetVisibleBlackFocusSample(vb_sample);
    }
    else if (diet_cruise_cadence_final)
    {
      // Phase 5.7.6 / 5.7R: dirty-ring memo — accelerate next full scan without
      // every-frame O(R²). Under focus_missing+cruise floor cd≥2 (not 1).
      if (world.ConsumeVisibleBlackFocusSampleDirty())
      {
        const bool miss_moving =
            world.GetPhysicsTelemetry().FocusMissingMesh != 0 &&
            moving_for_telemetry;
        const int floor_cd = miss_moving ? 2 : 1;
        if (rp.visible_black_sample_cd > floor_cd)
        {
          rp.visible_black_sample_cd = floor_cd;
        }
        else
        {
          --rp.visible_black_sample_cd;
        }
      }
      else
      {
        --rp.visible_black_sample_cd;
      }
    }
    else
    {
      // A cruise cadence can still be armed on the frame movement stops.
      // Advance it in stand mode too, or the last visible-black census remains
      // frozen indefinitely after a flight and stop-tail gates read stale data.
      --rp.visible_black_sample_cd;
    }
    world.PhysicsTelemetryData.VisibleBlackFocusN = rp.vb_published;
    world.PhysicsTelemetryData.VisibleBlackNoTicketN =
        rp.last_visible_black_no_ticket;
    world.PhysicsTelemetryData.VisibleBlackProgressN =
        rp.last_visible_black_progress;
    world.PhysicsTelemetryData.VisibleBlackStalledN =
        rp.last_visible_black_stalled;
    world.PhysicsTelemetryData.VisibleBlackStaleLitN =
        rp.last_visible_black_stale_lit;
    world.PhysicsTelemetryData.VisibleBlackFullyDarkRepairN =
        rp.last_visible_black_fully_dark_repair;
    world.PhysicsTelemetryData.VisibleBlackFullyDarkNoTicketN =
        rp.last_visible_black_fully_dark_no_ticket;
    world.PhysicsTelemetryData.VisibleBlackFullyDarkStalledN =
        rp.last_visible_black_fully_dark_stalled;
    world.PhysicsTelemetryData.VisibleBlackLegalDarkN =
        rp.last_visible_black_legal_dark;
    // A21 P7: refresh RingReadinessBudget outputs each frame (flag-gated
    // readers).
    {
      RingReadinessInputs rin{};
      rin.unfinished_visual = unfinished_visual;
      rin.fully_dark_stalled = rp.last_visible_black_fully_dark_stalled;
      rin.miss_horiz = miss_horiz;
      rin.dirty_fm = focus_dirty_chunks;
      rin.wall_ms = world.GetWallFrameDelta() * 1000.0;
      rin.moving = diet_cruise_cadence_final;
      rin.baseline_lit = kVisualStageLitDrawableHoriz;
      rin.focus_radius = focus_radius;
      rin.prev_effective_lit_ring = LastRingReadiness_.effective_lit_ring;
      rin.frames_in_mode = LastRingReadiness_.frames_in_mode;
      LastRingReadiness_ = EvaluateRingReadinessBudget(rin);
    }
    world.PhysicsTelemetryData.VisibleBlackCensusMismatch =
        cutum::CensusMismatchRequiresOracle(unfinished_visual, rp.vb_published)
            ? 1
            : 0;
    {
      cutum::DrawOracleCensusCounts oracle =
          cutum::AccumulateDrawOracleFromVbCensus(
              unfinished_visual, rp.last_visible_black_stale_lit,
              rp.last_visible_black_fully_dark_repair,
              rp.last_visible_black_fully_dark_no_ticket,
              rp.last_visible_black_fully_dark_stalled,
              rp.last_visible_black_legal_dark);
      const int object_id_miss_n =
          cutum::EstimateObjectIdMissesFromCensusMismatch(unfinished_visual,
                                                          rp.vb_published);
      cutum::ApplyObjectIdMissesToCensus(oracle, object_id_miss_n);
      world.PhysicsTelemetryData.DrawOracleMissingResidentN =
          oracle.missing_resident_n;
      world.PhysicsTelemetryData.DrawOracleMissingCommandN =
          oracle.missing_command_n;
      world.PhysicsTelemetryData.DrawOracleFalseNegCullN =
          oracle.false_neg_cull_n;
      world.PhysicsTelemetryData.DrawOracleStaleVertexLightN =
          oracle.stale_vertex_light_n;
      world.PhysicsTelemetryData.DrawOracleStaleVlRevN = oracle.stale_vl_rev_n;
      world.PhysicsTelemetryData.DrawOracleLegalDarkN = oracle.legal_dark_n;
      world.PhysicsTelemetryData.DrawOracleCorrectLitProxyN =
          oracle.correct_lit_proxy_n;
      world.PhysicsTelemetryData.DrawOracleFullyDarkDebtN =
          oracle.fully_dark_debt_n;
      world.PhysicsTelemetryData.DrawOracleFaultN = oracle.fault_n;

      const int prev_miss_age = rp.oldest_missing_resident_age_frames;
      const int prev_stale_age = rp.oldest_stale_vertex_light_age_frames;
      const int lit_clear_n = world.GetMeshService().GetLastGpuFinishN();
      rp.oldest_missing_resident_age_frames = cutum::AdvanceOldestDebtAgeFrames(
          prev_miss_age, oracle.missing_resident_n > 0,
          rp.prev_oracle_missing_resident_n, oracle.missing_resident_n,
          lit_clear_n);
      rp.oldest_stale_vertex_light_age_frames =
          cutum::AdvanceOldestDebtAgeFrames(
              prev_stale_age, oracle.stale_vertex_light_n > 0,
              rp.prev_oracle_stale_vertex_light_n, oracle.stale_vertex_light_n,
              lit_clear_n);
      rp.prev_oracle_missing_resident_n = oracle.missing_resident_n;
      rp.prev_oracle_stale_vertex_light_n = oracle.stale_vertex_light_n;
      world.PhysicsTelemetryData.OldestMissingResidentAgeFrames =
          rp.oldest_missing_resident_age_frames;
      world.PhysicsTelemetryData.OldestStaleVertexLightAgeFrames =
          rp.oldest_stale_vertex_light_age_frames;
      const int schedule_ok =
          world.GetMeshService().GetLastMeshDirtyScheduleOkN();
      int grew = 0;
      if (cutum::ShouldCountDebtAgeGrewWithSchedule(
              prev_miss_age, rp.oldest_missing_resident_age_frames,
              schedule_ok))
      {
        ++grew;
      }
      if (cutum::ShouldCountDebtAgeGrewWithSchedule(
              prev_stale_age, rp.oldest_stale_vertex_light_age_frames,
              schedule_ok))
      {
        ++grew;
      }
      world.PhysicsTelemetryData.DebtAgeGrewWithScheduleN = grew;
    }
    {
      UWorld::FocusRingVisualSample ring_update =
          world.GetFocusRingVisualSample();
      ring_update.frame_epoch = world.GetStreamingFrameEpoch();
      ring_update.visible_black_focus_n = rp.vb_published;
      ring_update.visible_black_no_ticket_n = rp.last_visible_black_no_ticket;
      ring_update.column_loaded_no_mesh_n =
          world.PhysicsTelemetryData.ColumnLoadedNoMeshN;
      ring_update.valid = true;
      world.SetFocusRingVisualSample(ring_update);
    }
  }
  world.PhysicsTelemetryData.FocusNotRenderReady = unfinished_visual;
  const FocusRingVisualCensus focus_visual = world.GetFocusRingVisualCensus();
  world.PhysicsTelemetryData.FocusVisualTerrainIncompleteN =
      focus_visual.Get(FocusColumnVisualClass::TerrainIncomplete);
  world.PhysicsTelemetryData.FocusVisualPendingLightN =
      focus_visual.Get(FocusColumnVisualClass::PendingLight);
  world.PhysicsTelemetryData.FocusVisualStickyRemeshN =
      focus_visual.Get(FocusColumnVisualClass::StickyRemesh);
  world.PhysicsTelemetryData.FocusVisualStaleDarkN =
      focus_visual.Get(FocusColumnVisualClass::StaleDark);
  world.PhysicsTelemetryData.FocusVisualMissingMeshN =
      focus_visual.Get(FocusColumnVisualClass::MissingMesh);
  world.PhysicsTelemetryData.FocusVisualGpuInFlightN =
      focus_visual.Get(FocusColumnVisualClass::GpuInFlight);
  world.PhysicsTelemetryData.FocusVisualNotLoadedN =
      focus_visual.Get(FocusColumnVisualClass::NotLoaded);
  world.PhysicsTelemetryData.FocusVisualNotReadyStateN =
      focus_visual.Get(FocusColumnVisualClass::NotReadyState);
  world.PhysicsTelemetryData.FocusVisualFaceDebtN =
      focus_visual.Get(FocusColumnVisualClass::FaceDebt);
  world.PhysicsTelemetryData.FocusVisualReadyN =
      focus_visual.Get(FocusColumnVisualClass::Ready);
  world.PhysicsTelemetryData.FocusDataCensusValid =
      focus_visual.data_mesh_valid ? 1 : 0;
  world.PhysicsTelemetryData.FocusDataSampleAgeFrames =
      focus_visual.data_mesh_sample_age_frames;
  world.PhysicsTelemetryData.FocusDataSolidSliceN =
      focus_visual.resident_solid_slice_n;
  world.PhysicsTelemetryData.FocusDataAirSliceN =
      focus_visual.resident_air_slice_n;
  world.PhysicsTelemetryData.FocusDataAbsentSliceN =
      focus_visual.absent_slice_n;
  world.PhysicsTelemetryData.FocusDataNonAirVoxelN =
      focus_visual.non_air_voxel_n;
  world.PhysicsTelemetryData.FocusDataBandSolidSliceN =
      focus_visual.band_solid_slice_n;
  world.PhysicsTelemetryData.FocusDataBandSolidMeshN =
      focus_visual.band_solid_mesh_n;
  world.PhysicsTelemetryData.FocusDataBandSolidNoDrawableN =
      focus_visual.band_solid_no_drawable_n;
  world.PhysicsTelemetryData.FocusDataBandSolidSatisfyingN =
      focus_visual.band_solid_satisfying_n;
  world.PhysicsTelemetryData.FocusDataBandSolidAcceptedEmptyN =
      focus_visual.band_solid_accepted_empty_n;
  world.PhysicsTelemetryData.FocusDataBandSolidPendingMeshN =
      focus_visual.band_solid_pending_mesh_n;
  world.PhysicsTelemetryData.FocusDataBandSolidPendingWorkN =
      focus_visual.band_solid_pending_work_n;
  world.PhysicsTelemetryData.FocusDataBandSolidUnownedN =
      focus_visual.band_solid_unowned_n;
  world.PhysicsTelemetryData.FocusDataCameraBandSolidSliceN =
      focus_visual.camera_band_solid_slice_n;
  world.PhysicsTelemetryData.FocusDataCameraBandSolidNoDrawableN =
      focus_visual.camera_band_solid_no_drawable_n;
  world.PhysicsTelemetryData.FocusDataCameraBandSolidSatisfyingN =
      focus_visual.camera_band_solid_satisfying_n;
  world.PhysicsTelemetryData.FocusDataCameraBandSolidPendingWorkN =
      focus_visual.camera_band_solid_pending_work_n;
  world.PhysicsTelemetryData.FocusDataCameraBandSolidUnownedN =
      focus_visual.camera_band_solid_unowned_n;
  world.PhysicsTelemetryData.FocusDataBandSolidUnresolvedNoWorkN =
      focus_visual.band_solid_unresolved_no_work_n;
  world.PhysicsTelemetryData.FocusDataBandSolidDrawGateClosedN =
      focus_visual.band_solid_draw_gate_closed_n;
  world.PhysicsTelemetryData.FocusDataBandSolidDrawReadyN =
      focus_visual.band_solid_draw_ready_n;
  world.PhysicsTelemetryData.FocusDataBandSolidGpuLiveN =
      focus_visual.band_solid_gpu_live_n;
  world.PhysicsTelemetryData.FocusPressure = focus_pressure;
  world.PhysicsTelemetryData.FocusDirtyChunks = focus_dirty_chunks;
  if (missing_near && world.PhysicsTelemetryData.MissCx != 0)
  {
    const glm::ivec3 witness(world.PhysicsTelemetryData.MissCx,
                             world.PhysicsTelemetryData.MissCy,
                             world.PhysicsTelemetryData.MissCz);
    if (ShouldRetireStaleRimMissWitness(
            miss_horiz, unfinished_visual,
            world.GetMeshService().HasDrawableGreedyMesh(witness),
            world.PhysicsTelemetryData.MissWitnessAgeFramesReport,
            world.PhysicsTelemetryData.ColumnLoadedNoMeshN))
    {
      missing_near = false;
      world.PhysicsTelemetryData.MissCx = 0;
      world.PhysicsTelemetryData.MissCy = 0;
      world.PhysicsTelemetryData.MissCz = 0;
      world.PhysicsTelemetryData.MissHoriz = 0;
      world.PhysicsTelemetryData.MissScreenRayCandidate = 0;
      world.PhysicsTelemetryData.RelightWitnessHoldN = 0;
      world.GetColumnFlowExecutor().SetPromoteRelightHold(glm::ivec2(0), false);
      if (world.Persistence)
      {
        world.Persistence->SetRelightFifoPin(glm::ivec2(0), false);
      }
      rp.last_missing_near = false;
      rp.miss_positive_hold = 0;
    }
  }
  // I9-B1 / I12-A1: cruise fast-path — skip expensive darkface/facing scans.
  // I14b-B: decouple diet fast-path from published VB — VB backlog must not
  // disable facing/darkface skip on rim cruise (manual 204611 VB-spiral).
  // R3.6: phase-over enables scan skip even under rim_hole_pressure (telemetry
  // only; admission carve still frozen when pressure is true).
  // R3.6 fix: stream_phase_ms is zero here because WorldStreamingPhaseMs is
  // written *after* TickWorldStreamingPhase returns.  Use previous-frame wall
  // (frame_ms = GetLastMovementFrameMs) which is already valid.
  // R4.6.2: never enable cruise_scan_fast while focus_missing && mh∈[2,4] —
  // late 135644 had visual_holes=0 with mh=3 → false clear + flicker.
  const bool stream_phase_over_budget =
      moving_for_telemetry && in.frame_ms > 120.0 && !pending_underfeet;
  const bool rim_miss_heal_band =
      missing_near && miss_horiz >= 2 && miss_horiz <= 4 && !pending_underfeet;
  const bool rim_scan_ok = !in.visual_holes && miss_horiz >= 3 &&
                           !pending_underfeet && !capture_backlog &&
                           !rim_miss_heal_band &&
                           (rim_perf_diet || stream_phase_over_budget) &&
                           (unfinished_visual <= 4 || stream_phase_over_budget);
  const bool rim_cruise_fast = rim_scan_ok;
  const bool pressure_cruise_fast = rim_scan_ok;
  const bool cruise_scan_fast = pressure_cruise_fast || rim_cruise_fast;
  pt.PrepRefreshBodyMs = lap_ms(body_t0);
  // Phase5 S2 R-Deadline: after unfinished+body, skip darkface/facing/underfeet
  // heavy walks when shared stream budget is exhausted (never under visual
  // gates).
  const bool stream_deadline_hit = lap_ms(stream_t0) >= stream_budget_ms &&
                                   !in.visual_holes && !in.underfeet_need;
  const ReadinessInputs readiness_inputs{
      world.GetBlockWorld().GetChunkManager().GetInputRevision(),
      world.GetMeshService().GetMeshRevision()};
  if (world.IsEnterSessionActive())
  {
    rp.standing_readiness.Invalidate();
    rp.dark_face_gate.Invalidate();
  }
  if (stream_deadline_hit)
  {
    pt.PrepRefreshDeadlineHit = 1;
  }
  // Actual baked-dark vertices near camera (not PendingLight proxy).
  // Split stale (mesh dark, field lit) vs void-edge (both 0) for ARCH_D3.
  if (stream_deadline_hit)
  {
    // Reuse last DarkFace* samples already latched in telemetry.
  }
  else if (const auto dark_face_camera = world.GetCurrentCameraView();
           !cruise_scan_fast && dark_face_camera &&
           !rp.dark_face_gate.NeedsSample(dark_face_camera->GetPosition(),
                                          readiness_inputs))
  {
    // Nothing the sample reads has changed: telemetry still holds it.
  }
  else if (!cruise_scan_fast)
  {
    const auto darkface_t0 = std::chrono::high_resolution_clock::now();
    world.PhysicsTelemetryData.DarkFaceNearN = 0;
    world.PhysicsTelemetryData.DarkFaceStaleNearN = 0;
    world.PhysicsTelemetryData.DarkFaceVoidNearN = 0;
    world.PhysicsTelemetryData.DarkFaceDist = 0.0;
    if (const auto camera = world.GetCurrentCameraView())
    {
      UChunkMeshCache::DarkFaceHit hit{};
      int near_n = 0;
      int stale_n = 0;
      int void_n = 0;
      if (world.GetMeshService().GetCache().FindNearestDarkFaceNear(
              camera->GetPosition(), /*max_dist=*/24.0f, /*chunk_radius=*/2,
              hit, &near_n, &world.GetBlockWorld(), &stale_n, &void_n))
      {
        world.PhysicsTelemetryData.DarkFaceNearN = near_n;
        world.PhysicsTelemetryData.DarkFaceStaleNearN = stale_n;
        world.PhysicsTelemetryData.DarkFaceVoidNearN = void_n;
        world.PhysicsTelemetryData.DarkFaceBlockX = hit.block.x;
        world.PhysicsTelemetryData.DarkFaceBlockY = hit.block.y;
        world.PhysicsTelemetryData.DarkFaceBlockZ = hit.block.z;
        world.PhysicsTelemetryData.DarkFaceChunkX = hit.chunk.x;
        world.PhysicsTelemetryData.DarkFaceChunkY = hit.chunk.y;
        world.PhysicsTelemetryData.DarkFaceChunkZ = hit.chunk.z;
        world.PhysicsTelemetryData.DarkFaceBlockId =
            static_cast<int>(hit.blockId);
        world.PhysicsTelemetryData.DarkFaceIndex = hit.faceIndex;
        world.PhysicsTelemetryData.DarkFaceDist = hit.dist;
      }
    }
    pt.PrepRefreshDarkfaceMs = lap_ms(darkface_t0);
  }
  else
  {
    rp.dark_face_gate.Invalidate();
    world.PhysicsTelemetryData.DarkFaceNearN = 0;
    world.PhysicsTelemetryData.DarkFaceStaleNearN = 0;
    world.PhysicsTelemetryData.DarkFaceVoidNearN = 0;
    world.PhysicsTelemetryData.DarkFaceDist = 0.0;
  }
  {

    int ahead = 0;
    int behind = 0;
    glm::vec2 fwd = world.GetLastMovementDirXz();
    if (glm::length(fwd) < 0.01f)
    {
      if (const auto camera = world.GetCurrentCameraView())
      {
        const glm::vec3 front = camera->GetFront();
        fwd = glm::vec2(front.x, front.z);
      }
    }
    // R4.6.1: under rim miss / hole pressure, time-slice Facing (Cubyz-style
    // telemetry probes) — stand clear and underfeet/mh≤1 keep dense sample.
    // Phase 5.6.3: stand + miss/SoftDefer stuck → dense facing (no stale
    // ahead).
    const bool stand_miss_dense =
        !moving_for_telemetry &&
        (missing_near || world.PhysicsTelemetryData.SoftDeferEmptyStuckN > 0);
    const bool facing_rim_cadence =
        !stand_miss_dense && (rim_hole_pressure || rim_miss_heal_band) &&
        !in.underfeet_need && !(missing_near && miss_horiz <= 1);
    const bool unfinished_cache_same_ring =
        world.UnfinishedVisualCache.valid &&
        world.UnfinishedVisualCache.focus.x == focus_horiz.x &&
        world.UnfinishedVisualCache.focus.z == focus_horiz.z &&
        world.UnfinishedVisualCache.radius == focus_radius;
    if (stream_deadline_hit && !stand_miss_dense && !unfinished_cache_same_ring)
    {
      ahead = rp.last_ahead;
      behind = rp.last_behind;
    }
    else if (unfinished_cache_same_ring)
    {
      const auto facing_t0 = std::chrono::high_resolution_clock::now();
      if (!world.UnfinishedVisualCache.dirty_cols.empty())
      {
        (void)world.CountUnfinishedVisualNear(focus_horiz, focus_radius);
      }
      world.CountUnfinishedVisualByFacing(focus_horiz, focus_radius, fwd, ahead,
                                          behind);
      pt.PrepRefreshFacingMs = lap_ms(facing_t0);
      rp.last_ahead = ahead;
      rp.last_behind = behind;
      rp.facing_sample_cd = 0;
    }
    else if (!diet_cruise_cadence_final &&
             (!facing_rim_cadence || stand_miss_dense))
    {
      const auto facing_t0 = std::chrono::high_resolution_clock::now();
      if (stand_miss_dense &&
          !rp.standing_readiness.IsCurrent({focus_horiz.x, focus_horiz.z},
                                           focus_radius, readiness_inputs))
      {
        rp.standing_readiness.Invalidate();
      }
      rp.standing_readiness.Refresh(
          {focus_horiz.x, focus_horiz.z}, focus_radius, readiness_inputs,
          [&](int dx, int dz)
          {
            const glm::ivec3 ground(focus_horiz.x + dx, 0, focus_horiz.z + dz);
            return world.IsTerrainColumnCompleteFast(ground) &&
                   !world.IsColumnRenderReady(ground);
          });
      rp.standing_readiness.Count(fwd, ahead, behind);
      pt.PrepRefreshFacingMs = lap_ms(facing_t0);
      rp.last_ahead = ahead;
      rp.last_behind = behind;
      rp.facing_sample_cd = stand_miss_dense ? 0 : 4;
    }
    else if (cruise_scan_fast)
    {
      ahead = rp.last_ahead;
      behind = rp.last_behind;
    }
    else if (rp.facing_sample_cd <= 0)
    {
      const auto facing_t0 = std::chrono::high_resolution_clock::now();
      world.CountUnfinishedVisualByFacing(focus_horiz, focus_radius, fwd, ahead,
                                          behind);
      pt.PrepRefreshFacingMs = lap_ms(facing_t0);
      rp.last_ahead = ahead;
      rp.last_behind = behind;
      rp.facing_sample_cd =
          facing_rim_cadence ? 12 : (rim_cruise_fast ? 24 : 4);
    }
    else
    {
      --rp.facing_sample_cd;
      ahead = rp.last_ahead;
      behind = rp.last_behind;
    }
    world.PhysicsTelemetryData.FocusUnfinishedAhead = ahead;
    world.PhysicsTelemetryData.FocusUnfinishedBehind = behind;
  }
  world.PhysicsTelemetryData.FocusMissingMesh = missing_near ? 1 : 0;
  pt.MeshRadii.rd = focus_radius - 1;
  pt.MeshRadii.SetWitness(missing_near, selected_miss, pt.MissHoriz);
  pt.MeshRadii.Count(world.UnfinishedVisualCache, focus_horiz.x, focus_horiz.z,
                     FocusColumnVisualClass::MissingMesh, pt.FocusVisualMissingMeshN);
  {
    const auto diet_telem_t0 = std::chrono::high_resolution_clock::now();
    world.PhysicsTelemetryData.NearMeshRepairPressure = in.visual_holes ? 1 : 0;
    world.PhysicsTelemetryData.RimWitnessLatched =
        (missing_near && !in.visual_holes) ? 1 : 0;
    world.PhysicsTelemetryData.RimHolePressure = rim_hole_pressure ? 1 : 0;
    world.PhysicsTelemetryData.RimPerfDiet = rim_perf_diet ? 1 : 0;
    world.PhysicsTelemetryData.ColumnBumpDenied = 0;
    world.PhysicsTelemetryData.ColumnFlowUpgradeN = 0;
    world.PhysicsTelemetryData.ColumnFlowDrainedN = 0;
    world.PhysicsTelemetryData.ColumnFlowDeferredN = 0;
    world.PhysicsTelemetryData.ColumnFlowQueueLiveN = 0;
    world.PhysicsTelemetryData.ColumnFlowQueueStaleHeapN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbedN = 0;
    world.PhysicsTelemetryData.ColumnFlowCooldownDeferredN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbeBudgetHitN = 0;
    world.PhysicsTelemetryData.ColumnFlowPostDeadlineUnitMsMax = 0.0;
    world.PhysicsTelemetryData.ColumnFlowDrainRequestN = 0;
    world.PhysicsTelemetryData.ColumnFlowCriticalUnitsAtEntryN = 0;
    world.PhysicsTelemetryData.ColumnFlowCriticalUnitsAtExitN = 0;
    world.PhysicsTelemetryData.ColumnFlowLiveFirstMeshN = 0;
    world.PhysicsTelemetryData.ColumnFlowLiveRelightN = 0;
    world.PhysicsTelemetryData.ColumnFlowLiveSeamN = 0;
    world.PhysicsTelemetryData.ColumnFlowLivePromoteN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbedFirstMeshN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbedRelightN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbedSeamN = 0;
    world.PhysicsTelemetryData.ColumnFlowProbedPromoteN = 0;
    world.PhysicsTelemetryData.ColumnFlowDeferredFirstMeshN = 0;
    world.PhysicsTelemetryData.ColumnFlowDeferredRelightN = 0;
    world.PhysicsTelemetryData.ColumnFlowDeferredSeamN = 0;
    world.PhysicsTelemetryData.ColumnFlowDeferredPromoteN = 0;
    world.PhysicsTelemetryData.ColumnFlowDispatchedFirstMeshN = 0;
    world.PhysicsTelemetryData.ColumnFlowDispatchedRelightN = 0;
    world.PhysicsTelemetryData.ColumnFlowDispatchedSeamN = 0;
    world.PhysicsTelemetryData.ColumnFlowDispatchedPromoteN = 0;
    world.PhysicsTelemetryData.ColumnFlowDispatchFirstMeshMsMax = 0.0;
    world.PhysicsTelemetryData.ColumnFlowDispatchRelightMsMax = 0.0;
    world.PhysicsTelemetryData.ColumnFlowDispatchSeamMsMax = 0.0;
    world.PhysicsTelemetryData.ColumnFlowDispatchPromoteMsMax = 0.0;
    // SoT unfinished (held sample while cruise); not pending-proxy.
    world.PhysicsTelemetryData.UnfinishedVisual = unfinished_visual;
    world.PhysicsTelemetryData.LightDebt = pending_light_focus > 0 ? 1 : 0;
    // A retained drawable can make the whole census ready while its newer
    // revision has lost its queue owner. Check forward slots periodically
    // during travel even when there is no unrelated unfinished column.
    if (unfinished_visual > 0 ||
        (moving_for_telemetry && world.GetStreamingFrameEpoch() % 8 == 0))
      world.AdmitUnfinishedVisualDemand(8);
    if (unfinished_visual > 0)
    {
      world.KickUnfinishedVisualRemesh(
          4); // no-op unless CUBA_KICK_UNFINISHED=1
    }
    // Measure coverage even on frames when the scheduler skips its probe.
    // A repair ray can select an old drawable while another slice is absent.
    RecordNearMeshCoverage(world, pt, focus_ground, missing_underfeet);
    world.PhysicsTelemetryData.NearFocusHoleProbeRan = run_miss_probe ? 1 : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeResult =
        run_miss_probe ? (missing_near_probe_result ? 1 : 0) : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeMemoHit =
        run_miss_probe && missing_near_probe_memo_hit ? 1 : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessValid =
        run_miss_probe && missing_near_probe_result ? 1 : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessCx =
        run_miss_probe && missing_near_probe_result ? missing_near_probe_coord.x
                                                    : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessCy =
        run_miss_probe && missing_near_probe_result ? missing_near_probe_coord.y
                                                    : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessCz =
        run_miss_probe && missing_near_probe_result ? missing_near_probe_coord.z
                                                    : -1;
    const auto witness_flag = [run_miss_probe](int flag) {
      return static_cast<int16_t>(run_miss_probe ? flag : -1);
    };
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessResident =
        witness_flag(missing_near_probe_witness_state.resident);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessHasMesh =
        witness_flag(missing_near_probe_witness_state.has_mesh);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessDrawable =
        witness_flag(missing_near_probe_witness_state.drawable);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessSatisfying =
        witness_flag(missing_near_probe_witness_state.satisfying);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessDirty =
        witness_flag(missing_near_probe_witness_state.dirty);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessBuildInFlight =
        witness_flag(missing_near_probe_witness_state.build_in_flight);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessPendingGpuApply =
        witness_flag(missing_near_probe_witness_state.pending_gpu_apply);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessPendingGpuQueued =
        witness_flag(missing_near_probe_witness_state.pending_gpu_queued);
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessSoftDeferHeld =
        run_miss_probe ? missing_near_probe_witness_state.soft_defer_held : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessGeometryDebt =
        run_miss_probe ? missing_near_probe_witness_state.geometry_debt : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessRepairableDebt =
        run_miss_probe ? missing_near_probe_witness_state.repairable_debt : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessFlowTicketValid =
        run_miss_probe ? missing_near_probe_witness_state.flow_ticket_valid
                       : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessFlowTicketKind =
        run_miss_probe ? missing_near_probe_witness_state.flow_ticket_kind : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessFlowTicketPriority =
        run_miss_probe ? missing_near_probe_witness_state.flow_ticket_priority
                       : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessColumnJobStage =
        run_miss_probe ? missing_near_probe_witness_state.column_job_stage : -1;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessIncarnation =
        run_miss_probe && missing_near_probe_result
            ? missing_near_probe_witness_state.incarnation
            : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessContentRevision =
        run_miss_probe && missing_near_probe_result
            ? missing_near_probe_witness_state.content_revision
            : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessLightRevision =
        run_miss_probe && missing_near_probe_result
            ? missing_near_probe_witness_state.light_revision
            : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessMeshRevision =
        run_miss_probe && missing_near_probe_result
            ? missing_near_probe_witness_state.mesh_revision
            : 0;
    world.PhysicsTelemetryData.NearFocusHoleProbeWitnessInflightSourceRevision =
        run_miss_probe && missing_near_probe_result
            ? missing_near_probe_witness_state.inflight_source_revision
            : 0;
    world.PhysicsTelemetryData.NearFocusHolesLatched =
        (in.visual_holes && !(run_miss_probe && missing_near_probe_result)) ? 1
                                                                            : 0;
    pt.PrepRefreshDietFlagsMs += lap_ms(diet_telem_t0);
  }

  // Underfeet column: catch draw_ok-but-invisible blind spot (manual 201621).
  if (stream_deadline_hit)
  {
    // Reuse last Underfeet* samples; still publish Self/Pressure below.
  }
  else
  {
    const auto underfeet_t0 = std::chrono::high_resolution_clock::now();
    const ColumnRenderableState uf = world.GetColumnRenderableState(under_xz);
    bool has_mesh = false;
    bool pending_gpu = false;
    const auto &settings = world.GetProceduralSettings();
    const int min_cy = FloorDiv(settings.MinHeight, CHUNK_SIZE);
    const int max_cy = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
    const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
    int band_min = std::max(settings.MinHeight, focus_block.y - CHUNK_SIZE);
    int band_max = std::min(settings.MaxHeight, focus_block.y + CHUNK_SIZE * 2);
    int cy0 = std::max(min_cy, FloorDiv(band_min, CHUNK_SIZE));
    int cy1 = std::min(max_cy, FloorDiv(band_max, CHUNK_SIZE));
    const bool cruise_clear =
        !in.visual_holes && world.PhysicsTelemetryData.MissHoriz > 2;
    const bool underfeet_safety_full =
        in.visual_holes || pending_underfeet ||
        (world.PhysicsTelemetryData.MissHoriz >= 0 &&
         world.PhysicsTelemetryData.MissHoriz <= 2);
    if (!cruise_clear || underfeet_safety_full)
    {
      cy0 = min_cy;
      cy1 = max_cy;
    }
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(under_xz.x, cy, under_xz.y);
      if (world.GetMeshService().HasMeshSatisfyingColumnReady(coord) ||
          world.GetMeshService().HasDrawableGreedyMesh(coord))
      {
        has_mesh = true;
        break;
      }
      if (world.GetMeshService().IsPendingGpuApply(coord) ||
          world.GetMeshService().IsGpuExtractInFlight(coord))
      {
        has_mesh = true;
        pending_gpu = true;
        break;
      }
    }
    const bool opaque_present =
        world.PhysicsTelemetryData.UnderfeetOpaquePresentLatched != 0;

    bool inflight = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(under_xz.x, cy, under_xz.y);
      if (world.GetMeshService().HasInflightMeshBuild(coord))
      {
        inflight = true;
        break;
      }
    }
    const bool opaque_predicted = UnderfeetOpaquePresentPredictedHeld(
        opaque_present, uf.draw_ok, pending_gpu, inflight,
        rp.uf_predicted_latched, rp.uf_predicted_hold);
    has_mesh = UnderfeetColumnHasDrawable(has_mesh, pending_gpu, uf.draw_ok,
                                          opaque_present || opaque_predicted);
    world.PhysicsTelemetryData.UnderfeetDrawOk = uf.draw_ok ? 1 : 0;
    world.PhysicsTelemetryData.UnderfeetHasMesh = has_mesh ? 1 : 0;
    world.PhysicsTelemetryData.UnderfeetOpaquePresentPredicted =
        opaque_predicted ? 1 : 0;
    world.PhysicsTelemetryData.UnderfeetSticky =
        world.IsColumnStickyRemesh(under_xz) ? 1 : 0;
    world.PhysicsTelemetryData.UnderfeetPendingLight =
        world.IsPendingLightBeforeMesh(under_xz) ? 1 : 0;
    world.PhysicsTelemetryData.UnderfeetReason =
        static_cast<int>(ReconcileUnderfeetBlockReason(
            uf.reason, has_mesh, uf.draw_ok, pending_gpu));
    world.PhysicsTelemetryData.UnderfeetStage = static_cast<int>(uf.stage);
    world.PhysicsTelemetryData.LightingRelightDeferred =
        world.IsLightingRelightDeferred() ? 1 : 0;
    pt.PrepRefreshUnderfeetMs = lap_ms(underfeet_t0);
  }
  pt.PrepRefreshPressureMs = lap_ms(refresh_t0);
  {
    // R4.5.1: RingResyncMs is sticky full-walk only (no unfinished
    // double-count). BodyMs covers VB+latch after unfinished; do not also
    // subtract VbRaw.
    const double sticky_excl =
        std::max(0.0, pt.PrepRefreshStickyMs - pt.PrepRefreshRingResyncMs);
    pt.PrepRefreshSelfMs =
        pt.PrepRefreshPressureMs -
        (pt.PrepRefreshMissMs + pt.PrepRefreshPendingMs + sticky_excl +
         pt.PrepRefreshUnfinishedMs + pt.PrepRefreshRingResyncMs +
         pt.PrepRefreshDarkfaceMs + pt.PrepRefreshFacingMs +
         pt.PrepRefreshUnderfeetMs + pt.PrepRefreshDirtyMs +
         pt.PrepRefreshPressureEvalMs + pt.PrepRefreshUnderfeetProbeMs +
         pt.PrepRefreshCameraCompleteMs + pt.PrepRefreshBodyMs +
         pt.PrepRefreshSetupMs + pt.PrepRefreshInputFillMs +
         pt.PrepRefreshDietFlagsMs);
    // PrepRefreshHasMissingMs is UpdateStreaming HasMissing (outside Refresh);
    // reported separately for stream attribution, not subtracted from self.
    pt.PrepRefreshSelfMs = std::max(0.0, pt.PrepRefreshSelfMs);
    // Compat alias for existing JSON consumers / gates.
    pt.PrepRefreshGapMs = pt.PrepRefreshSelfMs;
  }
}


} // namespace cutum
