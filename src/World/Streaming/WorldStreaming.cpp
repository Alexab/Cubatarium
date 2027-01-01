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

namespace cutum
{
void UWorldStreaming::RecordGpuAllocationTelemetry(UWorld &world)
{
  {
    auto &phys = world.PhysicsTelemetryData;
    size_t free_slots = 0, bound_slots = 0, max_slots = 0;
    uint64_t staging_failures = 0;
    world.GetMeshService().GetGpuAllocationCounters(
        free_slots, bound_slots, max_slots, staging_failures);
    phys.GpuMeshSlotMaxN =
        static_cast<int>(std::min<size_t>(max_slots, INT_MAX));
    phys.GpuMeshSlotFreeN =
        static_cast<int>(std::min<size_t>(free_slots, INT_MAX));
    phys.GpuMeshSlotBoundN =
        static_cast<int>(std::min<size_t>(bound_slots, INT_MAX));
    const size_t allocated_slots =
        max_slots > free_slots ? max_slots - free_slots : 0;
    const size_t unbound_allocated =
        allocated_slots > bound_slots ? allocated_slots - bound_slots : 0;
    phys.GpuMeshSlotUnboundAllocatedN =
        static_cast<int>(std::min<size_t>(unbound_allocated, INT_MAX));
    phys.GpuStagingAllocationFailureN = staging_failures;
    phys.GpuStagingAllocationFailureDelta =
        staging_failures >= LastGpuStagingAllocationFailure
            ? staging_failures - LastGpuStagingAllocationFailure
            : staging_failures;
    LastGpuStagingAllocationFailure = staging_failures;
    const UChunkMeshCache &mesh_cache = world.GetMeshService().GetCache();
    phys.GpuMeshSlotEvictionN = mesh_cache.GetGpuSlotEvictionCount();
    phys.GpuMeshSlotNoVictimN = mesh_cache.GetGpuSlotNoVictimCount();
    phys.GpuZeroQuadSlotReleaseN = mesh_cache.GetGpuZeroQuadSlotReleaseCount();
  }
}

bool UWorldStreaming::PrepareChunkScheduler(UWorld &world)
{
  if (ChunkGenerationWorldRetirementPending)
    return false;
  if(!TryRetireChunkGeneration(ChunkScheduler,ChunkPopulator,ChunkSchedulerReplacementPending))
    return false;
  if (!world.BlockRegistry)
  {
    ChunkSchedulerReplacementPending=false;
    return false;
  }
  ChunkSchedulerReplacementPending=true;
  try {
    auto populator=std::make_unique<UPipelineChunkPopulator>(
        *world.BlockRegistry,world.ObjectLibrary,world.WorldgenOwnerPackId);
    auto scheduler = std::make_unique<UChunkLoadScheduler>(
        *populator, ChunkGenTokens,
        IsEnvironmentFlagEnabled("CUBATARIUM_WORLD_MEMORY_PHASES"),
        world.EnsureSharedCpuJobPool());
    ChunkPopulator=std::move(populator);
    ChunkScheduler=std::move(scheduler);
  } catch(const std::bad_alloc &) { return false; }
  ChunkSchedulerReplacementPending=false;
  return true;
}

namespace
{

constexpr float kBadFrameMs = 24.0f;
constexpr double kNearCompleteBudgetMs = 10.0;
constexpr double kFarStreamingBudgetMs = 5.0;
// M587 still showed a 3<->4 fog-RD oscillation after the 0.9 s grace: the
// facing-miss samples on this route commonly clear briefly, then recur. Hold
// the pulled horizon until readiness has stayed clear long enough to avoid
// exposing those short gaps as a moving fog boundary.

bool IsWorldColumnSourceTraceEnabled()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_WORLD_COLUMN_SOURCE_TRACE");
    return value && value[0] == '1';
  }();
  return enabled;
}

bool IsStreamerUnloadTraceEnabled()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_STREAMER_UNLOAD_TRACE");
    return value && value[0] == '1';
  }();
  return enabled;
}

void LogWorldColumnSource(const char *source, const char *outcome,
                          glm::ivec3 ground, const std::string &details)
{
  if (!IsWorldColumnSourceTraceEnabled())
  {
    return;
  }
  const std::string message = std::string("source=") + source +
                              " outcome=" + outcome + " coord=(" +
                              std::to_string(ground.x) + ",0," +
                              std::to_string(ground.z) + ") " + details;
  CubatariumLogInfo("WorldColumnSource", message);
}

void LogWorldColumnUnload(const char *outcome, glm::ivec3 ground,
                          const std::string &details)
{
  if (!IsStreamerUnloadTraceEnabled())
  {
    return;
  }
  const std::string message = std::string("source=unload_column outcome=") +
                              outcome + " coord=(" + std::to_string(ground.x) +
                              ",0," + std::to_string(ground.z) + ") " + details;
  CubatariumLogInfo("WorldColumnSource", message);
}

/// SoftDefer / rim FirstMesh repair anchor: nearest miss witness when present.
/// Manual 191432 exit stuck miss_horiz=2–3 while tickets stayed on focus_xz.
inline glm::ivec2 RepairColumnFromMissWitness(const PhysicsTelemetry &phys,
                                              glm::ivec2 focus_xz)
{
  if (phys.FocusMissingMesh != 0 && phys.MissHoriz > 0)
  {
    return glm::ivec2(phys.MissCx, phys.MissCz);
  }
  return focus_xz;
}

struct KeepPrewarmGate
{
  bool allow{false};
  int max_ops{0};
};

KeepPrewarmGate EvaluateKeepPrewarmGate(double frame_ms, int gen_backlog_total,
                                        int mesh_async, size_t mesh_dirty,
                                        bool near_mesh_backlog)
{
  KeepPrewarmGate gate;
  // Protect visual path only when near is actually starving AND gen is busy.
  // mesh_async saturation alone must not block keep prewarm (keep does not
  // mesh).
  if (near_mesh_backlog && (gen_backlog_total > 6 || mesh_dirty > 96))
  {
    return gate;
  }
  if (gen_backlog_total > 16 || frame_ms > 32.0)
  {
    return gate;
  }
  // Soft prewarm: allow 1 op under moderate load so keep-shell actually warms.
  if (!near_mesh_backlog && gen_backlog_total < 12 && frame_ms < 24.0)
  {
    gate.allow = true;
    gate.max_ops = frame_ms < 14.0 && gen_backlog_total < 6 ? 2 : 1;
    return gate;
  }
  if (frame_ms < 18.0 && gen_backlog_total < 8 && mesh_dirty < 128)
  {
    gate.allow = true;
    gate.max_ops = 1;
    (void)mesh_async;
  }
  return gate;
}


float QueryTerrainSurfaceWorldY(UWorld &world, const glm::vec3 &eye)
{
  UBlockRegistry &registry = world.GetBlockRegistry();
  const glm::ivec3 block = WorldPosToBlock(eye);
  const int surface_block_y =
      FindTopSolidSurfaceY(world.GetBlockWorld(), registry, block.x, block.z,
                           world.GetProceduralSettings().MaxHeight,
                           world.GetProceduralSettings().MinHeight);
  if (surface_block_y < world.GetProceduralSettings().MinHeight)
  {
    return 0.0f;
  }
  return BlockTopY(surface_block_y);
}

} // namespace

UWorldStreaming::UWorldStreaming()
    : EmergeCoordinator(std::make_unique<UChunkEmergeCoordinator>()),
      ColumnFlowExecutor(std::make_unique<UColumnFlowExecutor>())
{
}

void UWorldStreaming::ResetRuntimeState()
{
  RuntimeState_.Reset();
  FogAndRd_.Reset();
  LastRingReadiness_ = {};
  if (EmergeCoordinator)
  {
    EmergeCoordinator->ResetRuntimeState();
  }
}

UWorldStreaming::~UWorldStreaming()
{
  StopChunkGenerationAndJoin();
}

void UWorldStreaming::StopChunkGenerationAndJoin() noexcept
{
  NoteTerrainLifecycleTransition();
  if (Streamer)
    Streamer->SetEnabled(false);
  try
  {
    CancelChunkGeneration("world_shutdown");
  }
  catch (...)
  {
    // Diagnostic allocation or cancellation bookkeeping cannot skip the join.
  }
  ChunkScheduler.reset();
  ChunkPopulator.reset();
}

void UWorldStreaming::EnsureStreamer(UBlockWorld &blockWorld,
                                     UBlockRegistry &registry, uint32_t seed,
                                     const ProceduralSettings &settings)
{
  if (!Streamer)
  {
    Streamer = std::make_unique<UChunkStreamer>(
        blockWorld, registry, seed, settings.MinHeight, settings.MaxHeight,
        settings.MinHeight);
    Streamer->SetRingGateEnabled(settings.RingGateEnabled);
  }
}

void UWorldStreaming::SetRenderDistance(int distance)
{
  if (Streamer)
  {
    Streamer->SetRenderDistance(distance);
  }
}

void UWorldStreaming::SetStreamerMaxLoadOpsPerFrame(int value)
{
  if (Streamer)
  {
    Streamer->SetMaxLoadOpsPerFrame(value);
  }
}

void UWorldStreaming::PrepareEnterGameSession(UWorld &world)
{
  LoggedActiveSaveMemory = false;
  if (!world.BlockRegistry)
  {
    return;
  }

  // The candidate tracker is diagnostic session state, not scheduler state.
  RefreshProbe.near_focus_tracked_witness_valid = false;
  RefreshProbe.near_focus_tracked_witness_coord = glm::ivec3(-1);
  RefreshProbe.near_focus_tracked_witness_age_frames = 0;
  RefreshProbe.near_focus_tracked_witness_sample_cd = 0;
  RefreshProbe.near_focus_tracked_witness_entered_fog = false;
  RefreshProbe.near_focus_tracked_witness_last_distance = -1.0f;
  RefreshProbe.near_focus_tracked_witness_resolved_before_fog_total = 0;
  RefreshProbe.near_focus_tracked_witness_entered_fog_unready_total = 0;
  RefreshProbe.near_focus_tracked_witness_resolved_after_fog_total = 0;
  RefreshProbe.near_focus_tracked_witness_exited_fog_unready_total = 0;
  RefreshProbe.near_focus_tracked_witness_terminal_coords.clear();

  if (auto user = world.GetCurrentUser())
  {
    world.ApplyUserToCamera(user);
  }
  else
  {
    world.ApplySpawnToCamera();
  }
  world.ConsumeSpawnAreaPreparedByCooperativeLoad();
  // Era20: thinner enter gate (r≤2) — longer burst so SpawnRingCatchUp paints
  // the rest of RD without a multi-second enter hitch.
  world.BeginEnterGameMeshBurst(18);
  // Era29 P3: pin Capture witness at spawn so first InGame frames don't
  // retarget SoftDefer empty thrash (manual 091332 ENTER retarget_d=15).
  {
    const glm::ivec3 focus =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    SoftDeferCapturePinValid = true;
    SoftDeferCapturePinCx = focus.x;
    SoftDeferCapturePinCz = focus.z;
    SoftDeferCapturePinCy = focus.y;
    SoftDeferCapturePinHoriz = 0;
    SoftDeferCapturePinAge = 0;
    SoftDeferCapturePinDrawableRun = 0;
    SoftDeferCaptureLastAgedKickAge = -1;
    SoftDeferCapturePinMaxAge = EnterSpawnCapturePinFrames();
  }
}

void UWorldStreaming::WarmupSpawnAreaForEnterGame(UWorld &world)
{
  PrepareEnterGameSession(world);
  world.WarmupVisibleListAtCamera();
}

auto UWorldStreaming::MakeStoredInitChunkScheduler0(UWorld &world)
{
  return [this, &world](glm::ivec3 coord, int min_y, int max_y, bool fluid_sealed)
      {
        const glm::ivec3 ground(coord.x, 0, coord.z);
        // A newly committed chunk changes the padded block/light inputs of
        // already drawable meshes across all 26 neighboring slices. The
        // terrain dirty band below only covers a horizontal column band and
        // can intentionally skip far commits; preserve an explicit bounded
        // dependency debt for every committed input chunk.
        if (world.MeshService)
        {
          // Data arrival invalidates query caches before pressure/light gates
          // can defer all visual dirty work for this committed column.
          world.MeshService->InvalidateFluidSurfaceForColumn(ground, true);
          const std::vector<glm::ivec3> changed_input_chunks{coord};
          world.MeshService->QueueMeshDependencyInvalidations(
              world.BlockWorld, changed_input_chunks,
              "procedural_chunk_commit");
        }
        if (Streamer)
        {
          Streamer->NotifyChunkCommitted(coord);
        }
        const ProceduralSettings &settings = world.GetProceduralSettings();
        const glm::ivec3 focus_ground =
            UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
        const int focus_radius = world.GetStreamingFocusRadius();
        const bool near_focus =
            std::abs(coord.x - focus_ground.x) <= focus_radius &&
            std::abs(coord.z - focus_ground.z) <= focus_radius;
        // Generation commits an XZ column, but the physics frontier scanner
        // owns one 16-cube section. Preserve the actual signed result band.
        const int seed_min_y = std::max(settings.MinHeight, min_y);
        const int seed_max_y = std::min(settings.MaxHeight, max_y);
        if (seed_min_y <= seed_max_y)
        {
          const int last_seed_cy = FloorDiv(seed_max_y, CHUNK_SIZE);
          for (int cy = FloorDiv(seed_min_y, CHUNK_SIZE);
               cy <= last_seed_cy; ++cy)
          {
            QueueTerrainPhysicsSeed({coord.x, cy, coord.z});
          }
        }
        if (settings.FillWater)
        {
          // V_fluid: IntraChunkSeal once (populate XOR deferred drain). Never
          // sync IntraChunk on commit — single seal was 100–780ms of
          // commit_seal_ms and dominated hole-frame stream spikes (CB).
          QueueTerrainShoreSeal(ground, !fluid_sealed);
          // W5.1 (water audit A-1): worker sealing runs in a per-chunk
          // scratch world, so a border pocket could not see this chunk's
          // water and stayed unfilled; the neighbor's own one-shot seal
          // drained before this chunk existed. Re-run the neighbors' shore
          // seal now that both sides are committed — but ONLY neighbors
          // whose own commit-time seal already drained (>= LitReady): a
          // still-Lighting neighbor has its own seal queued and will run it
          // with this chunk present. During bulk world load every neighbor
          // is freshly committed, so this keeps the queue at ~1 entry per
          // commit instead of ~5 (load-bar oscillation, user report).
          for (int axis = 0; axis < 2; ++axis)
          {
            for (int sign = -1; sign <= 1; sign += 2)
            {
              glm::ivec3 nb = coord;
              nb[axis == 0 ? 0 : 2] += sign;
              const glm::ivec3 nb_ground(nb.x, 0, nb.z);
              if (world.GetColumnEmergeState(nb_ground) >= ColumnEmergeState::LitReady)
                QueueTerrainShoreSeal(nb_ground, false);
            }
          }
        }
        world.SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
        // Mesh gate band = occupied ∪ sea (not 0..MaxHeight — that flooded
        // Dirty and remeshed unlit slices). MarkRelit remeshes lit ∪ pending ∪
        // sea.
        int dirty_min = std::max(settings.MinHeight, min_y);
        int dirty_max = std::min(settings.MaxHeight, max_y);
        if (settings.FillWater)
        {
          dirty_min =
              std::min(dirty_min, std::max(settings.MinHeight,
                                           settings.SeaLevel - CHUNK_SIZE));
          dirty_max =
              std::max(dirty_max, std::min(settings.MaxHeight,
                                           settings.SeaLevel + CHUNK_SIZE * 2));
        }
        if (near_focus)
        {
          const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
          dirty_min = std::min(dirty_min, std::max(settings.MinHeight,
                                                   focus_block.y - CHUNK_SIZE));
          dirty_max =
              std::max(dirty_max, std::min(settings.MaxHeight,
                                           focus_block.y + CHUNK_SIZE * 2));
        }
        if (dirty_max < dirty_min)
        {
          dirty_min = settings.MinHeight;
          dirty_max = settings.MaxHeight;
        }
        // Spawn r=4 stays voxels-only until first relight; MeshWarmup
        // hinterland still drains via MarkAllDirtyFromWorld.
        if (!world.IsLightingRelightDeferred())
        {
          // Relight Y: sea∪occupied∪player up to sky (not 0..floor). Full
          // 0..MaxHeight columns capped async throughput (~3/s) while flight
          // ingress piled pending_light_focus to 60–80.
          // Far columns: occupied band only — full MaxHeight doubled per-column
          // relight time and starved focus throughput.
          const int relight_min =
              settings.FillWater
                  ? std::max(
                        settings.MinHeight,
                        std::min(dirty_min, settings.SeaLevel - CHUNK_SIZE * 2))
                  : dirty_min;
          // Near focus: mesh gate band + one slice pad for skylight ingress.
          const int relight_max =
              near_focus
                  ? std::min(settings.MaxHeight, dirty_max + CHUNK_SIZE * 2)
                  : std::min(settings.MaxHeight,
                             std::max(dirty_max,
                                      settings.SeaLevel + CHUNK_SIZE * 2));
          const int horiz = std::max(std::abs(coord.x - focus_ground.x),
                                     std::abs(coord.z - focus_ground.z));
          const bool underfeet = horiz <= 1;
          // Include the LitDrawable ring in priority relight admission.
          const bool lit_ring = horiz <= kVisualStageLitDrawableHoriz;
          const bool admit_far_dirty =
              LastPressureCaps.level == StreamingPressureLevel::Green;
          // Flat / no lit-gate: mesh immediately (no PendingLight contract).
          if (!world.RequiresLightingLitGate())
          {
            world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
            if (near_focus)
            {
              world.MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
                  ground, dirty_min, dirty_max,
                  /*include_horizontal_neighbors=*/true,
                  MeshRevisionBumpReason::PriorityWorldStreamingCommit);
              auto &exec = world.GetColumnFlowExecutor();
              ColumnWorkItem fm{};
              fm.column = glm::ivec2(ground.x, ground.z);
              fm.kind = ColumnWorkKind::FirstMesh;
              fm.priority = 105;
              fm.cy =
                  FloorDiv(world.GetPreferredLoadFocusBlock().y, CHUNK_SIZE);
              exec.EnqueueForWorld(world, fm);
            }
            else if (admit_far_dirty)
            {
              world.MeshService->MarkTerrainChunkMeshDirtySeamed(
                  ground, dirty_min, dirty_max, false,
                  MeshRevisionBumpReason::WorldStreamingColumnCommit);
            }
          }
          else
          {
            // A preview never satisfies the two physical light domains.
            const auto &caps = GetActiveRenderBackendCaps();
            const bool neighborhood_ok = world.CanSeedSkylightAtCommit(ground);
            const double commit_frame_ms = world.GetLastMovementFrameMs();
            const bool moving_cruise =
                world.LastMovementSpeed >= settings.MovementPrefetchThreshold;
            const SeedDecision seed_decision =
                EvaluateSeedDecision(SeedDecisionInput{
                    underfeet, near_focus || lit_ring, neighborhood_ok,
                    moving_cruise, commit_frame_ms, LastPendingLightFocus,
                    PreferGpuLightingSeed(caps)});
            const bool relight_priority = seed_decision.priority_fifo;
            auto enqueue_pending_light = [&]()
            {
              const int fifo_n =
                  world.Persistence
                      ? world.Persistence->GetPendingTerrainColumnRelightCount()
                      : 0;
              const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
              const float fifo_frac =
                  URuntimeTuning::Get().RelightFifoAdmitFrac;
              // PendingLightBeforeMesh gate must match the async relight range.
              // If relight_min/max is wider than dirty_min/max, SoftDefer can
              // keep finalize_pending_gate=false for too long → pending stuck.
              const int enqueue_relight_min = std::max(
                  settings.MinHeight, dirty_min - 1 /* air-neighbor pad */);
              const int enqueue_relight_max = std::min(
                  settings.MaxHeight, dirty_max + 1 /* air-neighbor pad */);
              const bool enter_gate_fifo_full =
                  world.IsEnterLitGateActive() &&
                  fifo_n >= UTerrainRelightQueue::kTerrainRelightFifoCapacity - 4;
              const bool defer_far =
                  world.IsEnterLitGateActive()
                      ? enter_gate_fifo_full
                      : ShouldDeferFarRelightEnqueueOnFifoPressure(
                            horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap,
                            fifo_frac);
              if (world.Persistence && defer_far)
              {
                world.Persistence->DeferFarRelightColumn(
                    glm::ivec2(ground.x, ground.z), enqueue_relight_min,
                    enqueue_relight_max, relight_priority,
                    "stream_load_fifo_pressure");
                world.TryNotePendingLightBeforeMesh(ground, enqueue_relight_min,
                                                    enqueue_relight_max,
                                                    __FUNCTION__);
                ++world.PhysicsTelemetryData.RelightDeferredFarEnqueueN;
                world.SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
                return;
              }
              world.Persistence->EnqueueTerrainColumnRelight(
                  ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE,
                  relight_priority, enqueue_relight_min, enqueue_relight_max,
                  "stream_column_commit", &world);
              world.TryNotePendingLightBeforeMesh(ground, enqueue_relight_min,
                                                  enqueue_relight_max,
                                                  __FUNCTION__);
              if (near_focus)
              {
                world.SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
              }
              else if (admit_far_dirty)
              {
                world.MeshService->MarkTerrainChunkMeshDirtySeamed(
                    ground, dirty_min, dirty_max, false,
                    MeshRevisionBumpReason::WorldStreamingColumnCommit);
                world.SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
              }
              else
              {
                world.SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
              }
            };
            auto enqueue_frontier_stage_tickets =
                [&](bool lit_ready_now, bool pending_light_now)
            {
              if (!near_focus)
              {
                return;
              }
              auto &exec = world.GetColumnFlowExecutor();
              const glm::ivec2 col(ground.x, ground.z);
              const bool any_drawable = [&]()
              {
                const int cy0 = FloorDiv(dirty_min, CHUNK_SIZE);
                const int cy1 = FloorDiv(dirty_max, CHUNK_SIZE);
                for (int cy = cy0; cy <= cy1; ++cy)
                {
                  if (world.MeshService->HasDrawableGreedyMesh(
                          glm::ivec3(ground.x, cy, ground.z)))
                  {
                    return true;
                  }
                }
                return false;
              }();
              // SOTA: one ticket per column. Light debt → Relight; else
              // FirstMesh.
              if (FrontierColumnNeedsLightTicket(near_focus, pending_light_now,
                                                 any_drawable,
                                                 /*fully_dark=*/!any_drawable))
              {
                ColumnWorkItem relight{};
                relight.column = col;
                relight.kind = ColumnWorkKind::RelightThenMesh;
                relight.priority = 95;
                relight.scan_full_focus = false;
                relight.cy = kColumnWorkWholeRemeshBandCy;
                exec.EnqueueForWorld(world, relight);
                if (world.PhysicsTelemetryData.DarkFaceVoidNearN > 200 ||
                    world.PhysicsTelemetryData.FocusMissingMesh != 0)
                {
                  world.EnqueueVoidDarkColumnRelightNote(col);
                }
                return;
              }
              if (FrontierColumnNeedsFirstMeshAfterLit(
                      near_focus, lit_ready_now || pending_light_now,
                      any_drawable, /*solid=*/true))
              {
                const int cy0 = FloorDiv(dirty_min, CHUNK_SIZE);
                const int cy1 = FloorDiv(dirty_max, CHUNK_SIZE);
                const int focus_cy =
                    FloorDiv(world.GetPreferredLoadFocusBlock().y, CHUNK_SIZE);
                const int pin_cy = std::clamp(focus_cy, std::min(cy0, cy1),
                                              std::max(cy0, cy1));
                ColumnWorkItem fm{};
                fm.column = col;
                fm.kind = ColumnWorkKind::FirstMesh;
                fm.priority = 105;
                fm.scan_full_focus =
                    world.PhysicsTelemetryData.FocusMissingMesh != 0;
                fm.cy = pin_cy;
                exec.EnqueueForWorld(world, fm);
              }
            };
            if (seed_decision.try_sync_seed)
            {
              auto backend = SelectLightingSeedBackend(world, relight_min,
                                                       relight_max, caps);
              LightingSeedResult seed = backend->TrySeedColumnAtCommit(
                  ground, seed_decision.budget_ms);
              // A completed call can still lack current section proofs.
              if (seed.Applied && world.IsColumnLitReady(ground))
              {
                ++world.PhysicsTelemetryData.SeedAtCommitN;
                world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
                world.MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
                    ground, dirty_min, dirty_max,
                    /*include_horizontal_neighbors=*/true,
                    MeshRevisionBumpReason::PriorityWorldStreamingCommit);
                enqueue_frontier_stage_tickets(/*lit_ready_now=*/true,
                                               /*pending_light_now=*/false);
              }
              else
              {
                enqueue_pending_light();
                enqueue_frontier_stage_tickets(/*lit_ready_now=*/false,
                                               /*pending_light_now=*/true);
              }
            }
            else
            {
              enqueue_pending_light();
              enqueue_frontier_stage_tickets(/*lit_ready_now=*/false,
                                             /*pending_light_now=*/true);
            }
          }
        }
        else if (near_focus)
        {
          world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
          world.MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
              ground, dirty_min, dirty_max, true,
              MeshRevisionBumpReason::PriorityWorldStreamingCommit);
          // Flat/no-relight-deferred path: still pin FirstMesh for near commit.
          {
            auto &exec = world.GetColumnFlowExecutor();
            const int focus_cy =
                FloorDiv(world.GetPreferredLoadFocusBlock().y, CHUNK_SIZE);
            ColumnWorkItem fm{};
            fm.column = glm::ivec2(ground.x, ground.z);
            fm.kind = ColumnWorkKind::FirstMesh;
            fm.priority = 105;
            fm.cy = focus_cy;
            exec.EnqueueForWorld(world, fm);
          }
        }
        else if (LastPressureCaps.level == StreamingPressureLevel::Green)
        {
          world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
          world.MeshService->MarkTerrainChunkMeshDirtySeamed(
              ground, dirty_min, dirty_max, false,
              MeshRevisionBumpReason::WorldStreamingLitFinalize);
        }
        else
        {
          world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
        }
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks0(UWorld &world)
{
  return [this, &world](glm::ivec3 coord, uint64_t demand_id) -> TerrainColumnRead
      {
        UWorldPersistence &persistence = *world.Persistence;
        if (persistence.GetChunkStorage().IsColumnSavePending(coord))
        {
          return TerrainColumnRead::Deferred;
        }
        if (persistence.IsTerrainColumnDiskLoadPending(coord))
        {
          return TerrainColumnRead::Pending;
        }
        const ProceduralSettings &settings = world.GetProceduralSettings();
        if (settings.AsyncChunkIo)
        {
          return persistence.RequestAsyncTerrainColumnLoad(world, coord, demand_id);
        }
        const auto t0 = std::chrono::high_resolution_clock::now();
        if(Streamer)Streamer->RecordTerrainIngress(TerrainColumnRectangle{coord.x,coord.x,coord.z,coord.z}); // Actual synchronous disk ingress source.
        const int loaded = [&]
        {
          const auto ingress=Streamer?Streamer->GetTerrainIngressSource():TerrainIngressSource{};
          const auto source=persistence.ReadTerrainReadAdmissionSource(world);
          const bool declared=world.Streaming.get()==this&&Streamer&&ingress.Complete()&&
              ingress.manager==&world.BlockWorld.GetChunkManager()&&ingress.owner==Streamer.get()&&
              persistence.IsTerrainReadAdmissionSourceBound(world,source)&&coord.y==0&&settings.MinHeight<=settings.MaxHeight&&
              TerrainSliceInstallDomain::Addressable({coord.x,FloorDiv(settings.MinHeight,CHUNK_SIZE),coord.z},CHUNK_SIZE)&&
              TerrainSliceInstallDomain::Addressable({coord.x,FloorDiv(settings.MaxHeight,CHUNK_SIZE),coord.z},CHUNK_SIZE);
          const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
              declared?TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported,uint64_t{1});
          return persistence.LoadTerrainColumn(coord, world.BlockWorld, *world.BlockRegistry,
                                              settings.MaxHeight, settings.MinHeight);
        }();
        const int highest_disk_cy = loaded < 0 ? kNoChunkSliceOnDisk :
            persistence.GetChunkStorage().GetHighestChunkSliceOnDisk(
                world.GetWorldFolderPath(), coord);
        // A validated all-air frame installs real terrain even when the
        // geometry counter is zero. The disk index distinguishes it from a miss.
        const bool found_terrain = highest_disk_cy >= FloorDiv(settings.MinHeight, CHUNK_SIZE);
        if (found_terrain)
        {
          if (!IsTerrainChunkComplete(world.BlockWorld, coord,
                                      settings.MaxHeight, highest_disk_cy,
                                      settings.MinHeight))
          {
            persistence.PreserveIncompleteTerrainColumn(world.BlockWorld,
                                                        coord);
            FrameStreamingIoMs +=
                std::chrono::duration<double, std::milli>(
                    std::chrono::high_resolution_clock::now() - t0)
                    .count();
            return TerrainColumnRead::Deferred;
          }
          QueueLoadedTerrainPhysics(world, coord, highest_disk_cy);
          persistence.TryEnqueueTerrainColumnRelight(
              world, coord.x * CHUNK_SIZE, coord.z * CHUNK_SIZE,
              /*priority=*/false, settings.MinHeight, /*max_y=*/-1);
        }
        FrameStreamingIoMs +=
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - t0)
                .count();
        return found_terrain ? TerrainColumnRead::Loaded :
               loaded < 0 ? TerrainColumnRead::Deferred : TerrainColumnRead::Absent;
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks1(UWorld &world)
{
  return [&world](glm::ivec3 coord)
      {
        const glm::ivec3 ground(coord.x, 0, coord.z);
        // Immediate seamed remesh on streamer-complete (H1 defer queue caused
        // empty/flicker while drain lagged Exhausted). Sea-band neighbor remesh
        // must run even under PendingLight.
        const ProceduralSettings &settings = world.GetProceduralSettings();
        const int remesh_min_y =
            std::max(settings.MinHeight, settings.SeaLevel - CHUNK_SIZE);
        const int remesh_max_y = settings.SeaLevel + CHUNK_SIZE * 2;
        world.GetMeshService().MarkTerrainChunkMeshDirtySeamed(
            ground, remesh_min_y, remesh_max_y, true,
            MeshRevisionBumpReason::StreamerCommitSeaSeam);
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks2(UWorld &world)
{
  return [this, &world](int x, int z, bool terrain_at_capacity) -> bool
      {
        if (!world.AllowProceduralFill || !world.WorldGen)
        {
          return false;
        }
        const auto &chunks = world.BlockWorld.GetChunkManager();
        const glm::ivec3 ground(FloorDiv(x, CHUNK_SIZE), 0, FloorDiv(z, CHUNK_SIZE));
        if (chunks.HasUnresolvedTerrainColumnRead(ground))
          return false;
        auto *composable = dynamic_cast<UComposableWorldGenerator *>(world.WorldGen.get());
        if (terrain_at_capacity)
        {
          if (!composable || !chunks.HasResidentTerrainColumn(ground))
            return false;
          // These modes finish in GenerateColumn before the feature stages.
          // Their terrain and fluid writes are confined to the given XZ.
          const auto mode = composable->GetConfig().TerrainMode;
          if (mode != ComposableTerrainMode::Flat && mode != ComposableTerrainMode::LegacyHash)
            return false;
        }
        // Same CoarseHeightCache as async Populate (D: unify sampling entry).
        if (composable)
        {
          if (ground != SyncCoarseCacheGround)
          {
            if (SyncCoarseCacheGround.x != INT32_MAX)
            {
              composable->EndChunkCoarseCache();
            }
            const int blend_pad = std::clamp(
                static_cast<int>(std::lround(
                    world.GetProceduralSettings().Tuning.biomeBlendRadius)),
                0, 16);
            composable->BeginChunkCoarseCache(
                ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE, blend_pad + 8);
            SyncCoarseCacheGround = ground;
          }
        }
        std::optional<UWorldGenContentPinScope> source_pin;
        if(!GetPinnedWorldGenContent())source_pin.emplace(CaptureWorldGenContentSnapshot());
        std::optional<TerrainColumnRectangle> declared;
        if(composable&&typeid(*composable)==typeid(UComposableWorldGenerator)&&
           &composable->GetContext().World==&world.BlockWorld&& &composable->GetContext().Registry==world.BlockRegistry.get()&&
           composable->InspectRetainedStorageForWorld(true,&world).supported)
        {
          try {if(const auto extent=GetWorldGenWriteExtents(*composable))declared=TerrainColumnRectangle::ExpandedBlocks(x,x,z,z,extent->synchronous_sample,false);}
          catch(...){}
        }
        if(Streamer)Streamer->RecordTerrainIngress(declared); // Actual synchronous generation ingress source.
        const auto t0 = std::chrono::high_resolution_clock::now();
        {
          const auto ingress=Streamer?Streamer->GetTerrainIngressSource():TerrainIngressSource{};
          const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
              declared&&Streamer&&ingress.Complete()&&ingress.manager==&chunks&&ingress.owner==Streamer.get()?
                TerrainCreationProducerKind::Streamer:TerrainCreationProducerKind::Unsupported,
              declared?declared->CheckedCount():std::nullopt);
          world.WorldGen->GenerateColumn(x, z);
        }
        FrameStreamingGenMs +=
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - t0)
                .count();
        return true;
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks3(UWorld &world)
{
  return [this, &world](glm::ivec3 coord)
      {
        world.Collision.RemoveChunkMovementSolidCache(coord);
        if (coord.y == 0 && ChunkScheduler)
        {
          ChunkScheduler->Invalidate(coord);
        }
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks4(UWorld &world)
{
  return [this, &world](glm::ivec3 ground, int max_cy) -> bool
      {
        // Defer before shore work, light invalidation or consuming a receipt.
        if (SessionOwnsTerrainWrites(world.CoopSession.get()))
          return false;
        if (world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(
                ground))
          return false; // A failed read cannot authorize saving/purging local
                        // edits.
        const auto unload_started = std::chrono::steady_clock::now();
        const bool trace_unload = IsStreamerUnloadTraceEnabled();
        const glm::ivec2 col(ground.x, ground.z);
        const glm::ivec2 world_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
        // Cleanup erases the table entry below. Keep an owned snapshot for
        // both the decision and its post-eviction diagnostics.
        const auto *found_record = world.GetColumnRecords().Find(col);
        const std::optional<ColumnRecord> record_snapshot =
            found_record ? std::optional<ColumnRecord>(*found_record)
                         : std::nullopt;
        const auto *rec = record_snapshot ? &*record_snapshot : nullptr;
        // ChunkStreamer calls this only after the column is outside its keep
        // ring and the camera capsule. At that point visual work is
        // cancelable; a pending ticket must not pin resident terrain forever.
        const bool record_want =
            UColumnRecordCoordinator::RecordWantsEvictAfterInterestLoss(true);
        const bool may_evict =
            UColumnRecordCoordinator::DecideEvict(true, record_want, col);
        const double decision_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - unload_started)
                .count();
        if (!may_evict)
        {
          if (trace_unload)
          {
            LogWorldColumnUnload(
                "vetoed", ground,
                "decision_ms=" + std::to_string(decision_ms) + " total_ms=" +
                    std::to_string(
                        std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - unload_started)
                            .count()));
          }
          return false;
        }
        // Before the light and save decisions below, so that they see it.
        ServeTerrainShoreSeal(world, ground, false);

        const auto ownership_started = std::chrono::steady_clock::now();
        UColumnFlowExecutor &flow = world.GetColumnFlowExecutor();
        const auto &flow_scheduler = flow.Scheduler();
        const bool flow_relight_ticket =
            flow_scheduler.Contains(col, ColumnWorkKind::RelightThenMesh) ||
            flow_scheduler.Contains(col, ColumnWorkKind::PromoteRelight);
        const UWorldPersistence::TerrainColumnRelightQueueInfo relight_queue =
            world.Persistence->GetTerrainColumnRelightQueueInfo(world_key);
        const ColumnEmergeState emerge = world.GetColumnEmergeState(ground);
        const bool pending_light_before_mesh =
            world.IsPendingLightBeforeMesh(col);
        const bool relight_inflight = world.IsAsyncRelightColumnInFlight(col);
        const bool record_pending_light = rec && rec->pending_light;
        const bool record_visual_needs_relight =
            rec && rec->visual == ColumnVisualState::NeedRelight;
        const bool record_light_repair_obligation =
            rec && rec->visual_obligation == VisualObligation::LightRepair;
        const bool emerge_lighting = emerge == ColumnEmergeState::Lighting;
        const bool flow_repair_ticket = flow.HasRepairTicket(col);
        const bool disk_load_pending =
            world.Persistence->IsTerrainColumnDiskLoadPending(ground);
        const bool generation_pending =
            ChunkScheduler && ChunkScheduler->IsPending(ground);
        const bool needs_relight =
            pending_light_before_mesh || relight_inflight ||
            relight_queue.keyed || relight_queue.boundary_dependency ||
            relight_queue.deferred_far || relight_queue.deferred_visible ||
            flow_relight_ticket || emerge_lighting || record_pending_light ||
            record_visual_needs_relight || record_light_repair_obligation;
        const bool light_complete_before_unload =
            trace_unload && world.Persistence->IsColumnLightComplete(col);

        bool active_work = needs_relight || flow_repair_ticket ||
                           (rec && ColumnHasActivePending(*rec)) ||
                           disk_load_pending || generation_pending;
        const double ownership_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - ownership_started)
                .count();
        const int min_cy =
            FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
        const int highest_cy = max_cy;
        const UWorldMeshService &mesh = world.GetMeshService();
        const auto mesh_scan_started = std::chrono::steady_clock::now();
        for (int cy = min_cy; cy <= highest_cy; ++cy)
        {
          const glm::ivec3 slice(ground.x, cy, ground.z);
          active_work = active_work || mesh.IsChunkMeshDirty(slice) ||
                        mesh.HasInflightMeshBuild(slice) ||
                        mesh.IsPendingGpuApply(slice) ||
                        mesh.IsGpuExtractInFlight(slice) ||
                        mesh.GetCache().HasPendingCaptureWork(slice);
        }
        const double mesh_scan_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - mesh_scan_started)
                .count();

        // If we interrupt lighting, persist the column as light-incomplete.
        // The next disk load will recompute light rather than trusting a
        // partially updated lightmap saved with otherwise valid voxels.
        const auto light_flags_started = std::chrono::steady_clock::now();
        if (needs_relight)
        {
          world.Persistence->ClearColumnLightComplete(
              col, "column_unload_with_relight_work");
        }
        const bool light_complete_after_invalidation =
            trace_unload && world.Persistence->IsColumnLightComplete(col);
        const double light_flags_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - light_flags_started)
                .count();

        // Preserve data and visual owners while any write is pending/failed.
        // Light flags above are invalidated before taking the save snapshot.
        const auto save_started = std::chrono::high_resolution_clock::now();
        const bool saved = world.Persistence->TrySaveTerrainColumnForUnload(world, ground);
        FrameStreamingIoMs += std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - save_started).count();
        if (!saved)
          return false;

        const auto invalidation_started = std::chrono::steady_clock::now();
        // Follow-up work belongs to the resident column being retired. Keep
        // it through save vetoes, but never let it act on a later incarnation.
        const auto same_column = [ground](glm::ivec3 pending)
        { return pending.x == ground.x && pending.z == ground.z; };
        const auto seed_count = DeferredPhysicsSeedQueue.size();
        const auto shore_count = DeferredShoreSealQueue.size();
        DeferredPhysicsSeedQueue.remove_if([&](const DeferredPhysicsSeed &work)
        {
          if (!same_column(work.Section))
            return false;
          DeferredPhysicsSeedBySection.erase(work.Section);
          return true;
        });
        DeferredShoreSealQueue.erase(
            std::remove_if(DeferredShoreSealQueue.begin(),
                           DeferredShoreSealQueue.end(), same_column),
            DeferredShoreSealQueue.end());
        const bool retired_shore = DeferredShoreSealQueued.erase(ground) > 0;
        const bool retired_intra = DeferredIntraChunkSealNeeded.erase(ground) > 0;
        const bool retired_terrain_work =
            seed_count != DeferredPhysicsSeedQueue.size() ||
            shore_count != DeferredShoreSealQueue.size() ||
            retired_shore || retired_intra;
        flow.ForgetColumnWork(col);
        bool invalidated_work = active_work || retired_terrain_work;
        const int canceled_relight_work =
            world.Persistence->CancelTerrainColumnRelight(world_key);
        invalidated_work = canceled_relight_work > 0 || invalidated_work;
        // Save runs after this callback. Cancelling the worker must not make
        // the resident column incomplete before its serialization snapshot.
        world.Persistence->CancelAsyncTerrainColumnLoad(world, ground, true);
        if (ChunkScheduler)
        {
          ChunkScheduler->Invalidate(ground);
        }
        else
          ChunkGenTokens.Retire(ground,ChunkGenTokens.Current(ground).sequence);
        world.RetirePendingLightBeforeMesh(col);
        world.ClearColumnEmergeState(col); // erase the obsolete column record
        const auto mesh_remove_started = std::chrono::steady_clock::now();
        world.GetMeshService().RemoveColumn(ground, min_cy, highest_cy);
        const double mesh_remove_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - mesh_remove_started)
                .count();
        const auto collision_cleanup_started = std::chrono::steady_clock::now();
        for (int cy = min_cy; cy <= highest_cy; ++cy)
        {
          world.Collision.RemoveChunkMovementSolidCache(
              glm::ivec3(ground.x, cy, ground.z));
        }
        const double collision_cleanup_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - collision_cleanup_started)
                .count();
        const bool light_complete_after_unload =
            trace_unload && world.Persistence->IsColumnLightComplete(col);
        if (ChunkScheduler)
        {
          ChunkScheduler->Invalidate(ground);
        }
        if (invalidated_work)
        {
          Streamer->NoteUnloadActiveWorkInvalidated();
        }
        if (trace_unload)
        {
          const double invalidation_ms =
              std::chrono::duration<double, std::milli>(mesh_remove_started -
                                                        invalidation_started)
                  .count();
          LogWorldColumnUnload(
              "evicted", ground,
              "max_cy=" + std::to_string(highest_cy) +
                  " needs_relight=" + std::to_string(needs_relight) +
                  " relight_keyed=" + std::to_string(relight_queue.keyed) +
                  " relight_deferred_far=" +
                  std::to_string(relight_queue.deferred_far) +
                  " relight_deferred_visible=" +
                  std::to_string(relight_queue.deferred_visible) +
                  " relight_boundary_dependency=" +
                  std::to_string(relight_queue.boundary_dependency) +
                  " relight_inflight=" + std::to_string(relight_inflight) +
                  " pending_light_before_mesh=" +
                  std::to_string(pending_light_before_mesh) +
                  " emerge_state=" + std::to_string(static_cast<int>(emerge)) +
                  " emerge_lighting=" + std::to_string(emerge_lighting) +
                  " record_pending_light=" +
                  std::to_string(record_pending_light) + " record_visual=" +
                  std::to_string(rec ? static_cast<int>(rec->visual) : -1) +
                  " record_visual_needs_relight=" +
                  std::to_string(record_visual_needs_relight) +
                  " record_visual_obligation=" +
                  std::to_string(rec ? static_cast<int>(rec->visual_obligation)
                                     : -1) +
                  " record_light_repair_obligation=" +
                  std::to_string(record_light_repair_obligation) +
                  " record_pending_token=" +
                  std::to_string(rec ? rec->pending.token : 0) +
                  " record_debt_reason=" +
                  std::to_string(rec ? rec->debt.reason : 0) +
                  " flow_relight_ticket=" +
                  std::to_string(flow_relight_ticket) +
                  " flow_repair_ticket=" + std::to_string(flow_repair_ticket) +
                  " disk_load_pending=" + std::to_string(disk_load_pending) +
                  " generation_pending=" + std::to_string(generation_pending) +
                  " relight_cancelled=" +
                  std::to_string(canceled_relight_work) +
                  " light_complete_before=" +
                  std::to_string(light_complete_before_unload) +
                  " light_complete_after_invalidation=" +
                  std::to_string(light_complete_after_invalidation) +
                  " light_complete_after_unload=" +
                  std::to_string(light_complete_after_unload) +
                  " active_work=" + std::to_string(active_work) +
                  " invalidated_work=" + std::to_string(invalidated_work) +
                  " decision_ms=" + std::to_string(decision_ms) +
                  " ownership_ms=" + std::to_string(ownership_ms) +
                  " mesh_scan_ms=" + std::to_string(mesh_scan_ms) +
                  " light_flags_ms=" + std::to_string(light_flags_ms) +
                  " invalidation_ms=" + std::to_string(invalidation_ms) +
                  " mesh_remove_ms=" + std::to_string(mesh_remove_ms) +
                  " collision_cleanup_ms=" +
                  std::to_string(collision_cleanup_ms) + " total_ms=" +
                  std::to_string(
                      std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - unload_started)
                          .count()));
        }
        return true;
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks5(UWorld &world)
{
  const auto &procedural=world.GetProceduralSettings();
  return [this, &world, &procedural](glm::ivec3 coord, int priority,
                                  uint64_t demand_id)
      {
        const glm::ivec3 ground(coord.x, 0, coord.z);
        UWorldPersistence &persistence = *world.Persistence;
        if (persistence.GetChunkStorage().IsColumnSavePending(ground)) return false;
        if (persistence.IsTerrainColumnDiskLoadPending(ground)) return true;
        const bool generation_pending =
            ChunkScheduler && ChunkScheduler->IsPending(ground);
        // Async streaming used to jump straight to procedural generation,
        // bypassing OnLoadChunk. Reuse the bounded disk worker first so a
        // previously visited column is restored with its saved voxel/light
        // data. Do not issue a second disk load while a procedural request owns
        // it; fall through so RequestLoad can refresh that request's priority.
        if (procedural.AsyncChunkIo && !generation_pending)
        {
          const auto disk = persistence.RequestAsyncTerrainColumnLoad(world, ground, demand_id);
          if (disk != TerrainColumnRead::Absent)
            return disk == TerrainColumnRead::Pending;
        }
        if (world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(
                ground))
          return false;
        if (ChunkScheduler)
        {
          const auto focus=UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
          const int radius=std::max(Streamer->GetAsyncRequestRetentionRadius(focus),
                                    world.GetRequiredPresentationRadius()+1);
          const uint64_t side=2*uint64_t(std::max(0,radius))+1;
          const uint64_t reserve=UChunkLoadScheduler::kMaxActiveGenerationRequests;
          const uint64_t available=std::numeric_limits<size_t>::max()-reserve;
          const uint64_t area=side>available/side ? available : side*side;
          ChunkScheduler->SetMetadataCapacity(static_cast<size_t>(area+reserve));
          glm::ivec2 column_origin(0);
          bool has_origin = false;
          if (auto camera = world.GetCurrentCameraView())
          {
            const PlayerCapsule cap = camera->GetPlayerCapsule();
            const glm::vec3 feet(camera->GetPosition().x,
                                 cap.feetY(camera->GetPosition()) + 0.01f,
                                 camera->GetPosition().z);
            const glm::ivec3 feet_block = WorldPosToBlock(feet);
            column_origin = glm::ivec2(feet_block.x, feet_block.z);
            has_origin = true;
          }
          return ChunkScheduler->RequestLoad(ground, priority, procedural,
                                      column_origin, has_origin, demand_id);
        }
        return false;
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks6(UWorld &world)
{
  return [&world, this](glm::ivec3 coord)
      {
        if (ChunkScheduler && ChunkScheduler->IsPending(coord))
        {
          return false;
        }
        // Column identity uses y=0, but complete low terrain need not own
        // that section. Requiring it repeatedly reloads already committed
        // negative-height columns and invalidates their light/mesh inputs.
        return world.IsTerrainColumnCompleteFast({coord.x, 0, coord.z});
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks7(UWorld &world)
{
  return [this, &world](glm::ivec3 coord)
      {
        const glm::ivec3 ground(coord.x, 0, coord.z);
        if (world.Persistence->GetChunkStorage().IsColumnSavePending(ground) ||
            world.Persistence->IsTerrainColumnDiskLoadPending(ground))
        {
          return true;
        }
        return ChunkScheduler && ChunkScheduler->IsPending(ground);
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks8(UWorld &world)
{
  return [&world](glm::ivec3 coord)
      {
        // Outer ring unlock requires LitReady+ (not awaiting first light).
        return !world.IsColumnVisualReadyForRing(coord);
      };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks9(UWorld &world)
{
  return [&world](bool deferred) { world.SetLightingRelightDeferred(deferred); };
}

auto UWorldStreaming::MakeStoredInitStreamerCallbacks10(UWorld &world)
{
  return [this, &world](glm::ivec3 ground)
      {
        const ProceduralSettings &settings = world.GetProceduralSettings();
        std::vector<glm::ivec3> seal_changes;
        if (settings.FillWater && world.BlockRegistry)
        {
          // Sync gen path: IntraChunk once, ShoreAir deferred (cheap).
          SealFluidShoreOnChunkCommitted(world.BlockWorld, *world.BlockRegistry,
                                         settings, world.WorldgenOwnerPackId,
                                         ground, /*include_shore_air=*/false,
                                         &seal_changes);
          QueueTerrainShoreSeal(ground, false);
        }
        world.SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
        const glm::ivec3 focus_ground =
            UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
        const int focus_radius = world.GetStreamingFocusRadius();
        const bool near_focus =
            std::max(std::abs(ground.x - focus_ground.x),
                     std::abs(ground.z - focus_ground.z)) <= focus_radius;
        PublishFluidSealMutations(world, std::move(seal_changes), near_focus);
        const int horiz = std::max(std::abs(ground.x - focus_ground.x),
                                   std::abs(ground.z - focus_ground.z));
        const int fifo_n =
            world.Persistence
                ? world.Persistence->GetPendingTerrainColumnRelightCount()
                : 0;
        const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
        const float fifo_frac = URuntimeTuning::Get().RelightFifoAdmitFrac;
        const int relight_min =
            std::max(settings.MinHeight, settings.SeaLevel - CHUNK_SIZE * 2);
        const int relight_max = settings.MaxHeight;
        const bool enter_gate_fifo_full =
            world.IsEnterLitGateActive() &&
            fifo_n >= UTerrainRelightQueue::kTerrainRelightFifoCapacity - 4;
        const bool defer_far =
            world.IsEnterLitGateActive()
                ? enter_gate_fifo_full
                : ShouldDeferFarRelightEnqueueOnFifoPressure(
                      horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap,
                      fifo_frac);
        if (world.Persistence && defer_far)
        {
          world.Persistence->DeferFarRelightColumn(
              glm::ivec2(ground.x, ground.z), relight_min, relight_max,
              near_focus, "stream_dirty_fifo_pressure");
          world.TryNotePendingLightBeforeMesh(ground, relight_min, relight_max,
                                              __FUNCTION__);
          ++world.PhysicsTelemetryData.RelightDeferredFarEnqueueN;
        }
        else
        {
          world.Persistence->EnqueueTerrainColumnRelight(
              ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE, near_focus,
              /*min_y=*/settings.MinHeight, /*max_y=*/-1,
              "stream_dirty_callback", &world);
        }
      };
}

bool UWorldStreaming::InitChunkScheduler(UWorld &world)
{
  if (!PrepareChunkScheduler(world))
    return false;
  ChunkScheduler->SetMarkDirtyFn(
      MakeStoredInitChunkScheduler0(world));
  world.Persistence->EnsureChunkIoInitialized();
  return true;
}

namespace
{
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

CooperativeTerrainHandoffSource UWorldStreaming::ReadCooperativeTerrainHandoffSource(const UWorld &world) const noexcept
{
  CooperativeTerrainHandoffSource out;out.streaming=this;out.world=&world;out.manager=&world.BlockWorld.GetChunkManager();
  out.clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();out.covered|=1;
  out.streamer=Streamer.get();if(Streamer){out.ingress=Streamer->GetTerrainIngressSource();out.admission=Streamer->GetTerrainColumnAdmissionSourceSnapshot();}out.covered|=2;
  if(world.CoopSession){out.cooperative=true;out.operation=world.CoopSession.get();out.input=world.CoopSession->ReadTerrainInputSource(world);
    out.direct=world.CoopSession->ReadTerrainDirectSource(world);out.worker=world.CoopSession->ReadTerrainWorkerSource(world);out.blocks_streaming=world.CoopSession->BlocksStreamingTick();}out.covered|=4;
  if(ChunkScheduler){out.generation_enabled=true;out.generation=ChunkScheduler->GetGenerationOwnerSourceSnapshot();}out.covered|=8;
  if(world.Persistence){out.io_owner=true;out.io=world.Persistence->ReadTerrainIoInstallSource(world);}out.covered|=16;
  const auto callbacks=InspectStoredCallbacks(*const_cast<UWorld*>(&world),true);
  out.callbacks_known=callbacks.Supported((uint64_t{1}<<14)-1)&&callbacks.rows[static_cast<size_t>(MemberCallbackCell::Load)].present&&
    callbacks.rows[static_cast<size_t>(MemberCallbackCell::Generate)].present;out.covered|=32;
  // The load session owns column relighting before FinalizeWorld installs
  // the scheduler and streamer callbacks. No callback can publish terrain
  // here. Partial tables and unrecognized callbacks remain unsupported.
  if (!out.callbacks_known && Streamer && !ChunkScheduler && out.blocks_streaming &&
      world.CoopSession && world.CoopSession->OwnsLoadColumnRelight() &&
      callbacks.Supported((uint64_t{1} << 14) - 1))
  {
    bool empty = true;
    for (size_t i = 0; i < 14; ++i) empty &= !callbacks.rows[i].present;
    out.callbacks_known = empty;
  }
  out.entry_session=world.IsEnterSessionActive();out.entry_gate=world.IsEnterLitGateActive();
  out.owned_service=world.Streaming.get()==this&&(!Streamer||(world.BlockRegistry&&&Streamer->Registry==world.BlockRegistry.get()&&!Streamer->RegistryIdentity.expired()&&!Streamer->RegistryIdentity.owner_before(world.BlockRegistry->GetLifetimeIdentity())&&!world.BlockRegistry->GetLifetimeIdentity().owner_before(Streamer->RegistryIdentity)));out.covered|=64; // Actual current world lifecycle ownership source.
  out.persistence=world.Persistence.get();out.registry=world.BlockRegistry.get();
  if(world.BlockRegistry)out.registry_lifetime=world.BlockRegistry->GetLifetimeIdentity();
  out.frame=world.GetStreamingFrameEpoch();out.streaming_revision=TerrainLifecycleRevision;
  out.operation_revision=world.CoopSession?world.CoopSession->GetTerrainLifecycleRevision():0;
  out.entry_phase=int(world.GetEnterSessionPhase());out.streaming_enabled=StreamingEnabled;out.streamer_enabled=Streamer&&Streamer->IsEnabled();
  out.fill_allowed=world.AllowProceduralFill;out.quiesce_finished=world.IsBackgroundQuiesceFinished();
  out.scheduler_replacement=ChunkSchedulerReplacementPending;out.world_retirement=ChunkGenerationWorldRetirementPending;
  out.populator=ChunkPopulator.get();out.has_worldgen=bool(world.WorldGen);
  // This count proves only explicit inactivity, never a nonempty bound.
  out.resident_columns=world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount();
  out.inactive_empty=!Streamer&&!ChunkScheduler&&!ChunkPopulator&&!world.WorldGen&&!out.resident_columns&&
    (!world.CoopSession||(!world.CoopSession->Active&&out.input.InputColumnsUpper()==0&&out.direct.ColumnsUpper()==0&&out.worker.OutputColumnsUpper()==0))&&
    out.io.Complete()&&!out.io.reads.plans&&!out.io.reads.cooldowns&&!out.io.saves.batches&&!out.io.saves.markers&&!out.io.saves.receipts;
  for(const auto n:out.io.reads.io.admitted)if(n)out.inactive_empty=false;
  for(const auto n:out.io.saves.io.admitted)if(n)out.inactive_empty=false;
  return out;
}

bool UWorldStreaming::IsCooperativeTerrainHandoffSourceCurrent(const UWorld &world,const CooperativeTerrainHandoffSource &s) const noexcept
{
  if(!s.ColumnsUpper()||s.streaming!=this||world.Streaming.get()!=this||s.world!=&world||
     s.manager!=&world.BlockWorld.GetChunkManager()||s.persistence!=world.Persistence.get()||!world.Persistence||!world.Persistence->IsTerrainIoInstallSourceCurrent(world,s.io))return false;
  if(s.cooperative&&(!world.CoopSession||s.operation!=world.CoopSession.get()||!world.CoopSession->IsTerrainInputSourceCurrent(world,s.input)||
    !world.CoopSession->IsTerrainDirectSourceCurrent(world,s.direct)||!world.CoopSession->IsTerrainWorkerSourceCurrent(world,s.worker)))return false;
  const auto c=ReadCooperativeTerrainHandoffSource(world);
  if(!c.Complete()||s.cooperative!=c.cooperative||s.generation_enabled!=c.generation_enabled||s.blocks_streaming!=c.blocks_streaming||
     s.entry_session!=c.entry_session||s.entry_gate!=c.entry_gate||s.ColumnsUpper()!=c.ColumnsUpper()||s.registry!=c.registry||
     s.registry_lifetime.owner_before(c.registry_lifetime)||c.registry_lifetime.owner_before(s.registry_lifetime)||
     s.frame!=c.frame||s.streaming_revision!=c.streaming_revision||s.operation_revision!=c.operation_revision||s.entry_phase!=c.entry_phase||
     s.streaming_enabled!=c.streaming_enabled||s.streamer_enabled!=c.streamer_enabled||s.fill_allowed!=c.fill_allowed||s.quiesce_finished!=c.quiesce_finished||
     s.scheduler_replacement!=c.scheduler_replacement||s.world_retirement!=c.world_retirement||s.populator!=c.populator||s.has_worldgen!=c.has_worldgen||s.inactive_empty!=c.inactive_empty)return false;
  if(s.inactive_empty)return c.inactive_empty;
  if(!Streamer||s.streamer!=Streamer.get()||!Streamer->IsTerrainIngressSourceCurrent(s.ingress)||!Streamer->IsTerrainColumnAdmissionSourceCurrent(s.admission))return false;
  if(!s.generation_enabled)return true;
  const auto &a=s.generation;const auto &b=c.generation;
  return a.owner==b.owner&&a.request_capacity==b.request_capacity&&a.state_capacity==b.state_capacity&&a.result_capacity==b.result_capacity&&
    a.queued==b.queued&&a.queue_index==b.queue_index&&a.active==b.active&&a.states==b.states&&a.retained==b.retained&&a.ready==b.ready&&
    a.source.revision==b.source.revision&&a.source.leased==b.source.leased&&a.source.known==b.source.known&&a.source.preparing==b.source.preparing&&
    a.source.unknown==b.source.unknown&&a.source.empty==b.source.empty&&a.source.columns_sum==b.source.columns_sum&&a.source.columns_max==b.source.columns_max&&a.source.overflow==b.source.overflow;
}

TerrainAdmittedUnionSource UWorldStreaming::ReadTerrainAdmittedUnionSource(const UWorld &world) const noexcept
{
  TerrainAdmittedUnionSource out;
  try
  {
    out.handoff=ReadCooperativeTerrainHandoffSource(world);out.covered|=1;
    out.retained=world.BlockWorld.GetChunkManager().ReadTerrainAdmittedColumnSource();out.covered|=2;
    if(!out.handoff.ColumnsUpper()||!out.retained.ColumnsUpper())return out;
    if(world.CoopSession)out.grid=world.CoopSession->ReadTerrainGenerationPlanSource(world);out.covered|=4;
    if(ChunkScheduler)out.scheduler=ChunkScheduler->GetAdmittedGenerationOutputSourceSnapshot();out.covered|=8;
    if(world.CoopSession)out.cooperative=world.CoopSession->ReadTerrainWorkerAdmittedSource(world);out.covered|=16;
    out.covered|=32;out.bound=true;
    if(!IsTerrainAdmittedUnionSourceCurrent(world,out))out.bound=false;
  }
  catch(...){out.bound=false;}
  return out;
}

bool UWorldStreaming::IsTerrainAdmittedUnionSourceCurrent(const UWorld &world,const TerrainAdmittedUnionSource &s) const noexcept
{
  try
  {
    if(!s.ColumnsUpper()||!IsCooperativeTerrainHandoffSourceCurrent(world,s.handoff)||
       !world.BlockWorld.GetChunkManager().IsTerrainAdmittedColumnSourceCurrent(s.retained))return false;
    if(s.handoff.cooperative&&(!world.CoopSession||!world.CoopSession->IsTerrainGenerationPlanSourceCurrent(world,s.grid)||
       !world.CoopSession->IsTerrainWorkerAdmittedSourceCurrent(world,s.cooperative)))return false;
    return !s.handoff.generation_enabled||(ChunkScheduler&&ChunkScheduler->IsAdmittedGenerationOutputSourceCurrent(s.scheduler));
  }
  catch(...){return false;}
}

std::optional<std::size_t> UWorldStreaming::RefreshTerrainAdmission(UWorld &world)
{
  if (!Streamer)
    return std::nullopt;
  if (world.IsEnterSessionActive() || world.IsEnterLitGateActive())
  {
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto domain = RequiredWorldDomain::ForRenderDistance(
        world.GetRequiredPresentationRadius(), world.RequiresLightingLitGate());
    Streamer->SetRequiredDataDomain(focus, domain.data, true);
  }
  else
    Streamer->ClearEntryTerrainReserve();
  return Streamer->GetTerrainColumnAdmissionLimit();
}

int UWorldStreaming::GetColumnWorkRetentionRadius(const UWorld &world, glm::ivec3 focus) const
{
  const int terrain_radius = Streamer ? Streamer->GetAsyncRequestRetentionRadius(focus) : 0;
  return std::max(terrain_radius, world.GetRequiredPresentationRadius() + 1);
}

std::optional<bool> UWorldStreaming::QueryColumnRetentionOwnerCell(ColumnRetentionOwnerCell cell,
    const UWorld &world,glm::ivec2 column,glm::ivec3 focus,int radius) const noexcept
{
  const glm::ivec3 ground(column.x, 0, column.y);
  switch(cell)
  {
  case ColumnRetentionOwnerCell::Interest:
    return ColumnInterestDomain::Read(focus,radius).Contains(column);
  case ColumnRetentionOwnerCell::Terrain: return world.GetBlockWorld().GetChunkManager().HasResidentTerrainColumn(ground); // Actual resident terrain retention guard.
  case ColumnRetentionOwnerCell::Generation: return ChunkScheduler&&ChunkScheduler->IsPending(ground);
  case ColumnRetentionOwnerCell::Relight: return world.IsAsyncRelightColumnInFlight(column);
  case ColumnRetentionOwnerCell::Io:
    if(world.Persistence)return world.Persistence->HasTerrainColumnIoOwner(ground);
    return std::nullopt;
  default:return std::nullopt;
  }
}

bool UWorldStreaming::HasColumnWorkRetentionOwner(const UWorld &world,glm::ivec2 column,
    glm::ivec3 focus,int radius) const
{
  // Keep the original cheap-to-expensive short-circuit order. A missing
  // source is conservative retention,never permission to retire a key.
  for(unsigned i=0;i<static_cast<unsigned>(ColumnRetentionOwnerCell::Count);++i)
  {
    const auto owner=QueryColumnRetentionOwnerCell(static_cast<ColumnRetentionOwnerCell>(i),world,column,focus,radius);
    if(!owner||*owner)return true;
  }
  return false;
}

ColumnRelightProducerSource UWorldStreaming::ReadColumnRelightProducerSource(const UWorld &world) const noexcept
{
  ColumnRelightProducerSource out;out.world=&world;out.streaming=this;out.manager=&world.BlockWorld.GetChunkManager();
  out.clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  out.input_revision=world.BlockWorld.GetChunkManager().GetInputRevision();out.frame=world.GetStreamingFrameEpoch();
  out.streaming_revision=TerrainLifecycleRevision;out.owned_service=world.GetStreamingService()==this;
  out.builder=world.AsyncRelight.get();out.next_id=world.NextAsyncRelightJobId;
  const auto reservations=UPipelineAdmission::Get().ReadReservations();
  out.work_limit=reservations.work_slot_limit;out.reserved_predecessor=reservations.work_slots;
  // Every production World constructor/setter path uses a positive bounded
  // completed queue. An existing lossless builder is deliberately unsupported.
  out.completed_envelope=UAsyncRelightBuilder::kMaxCompletedSlots;
  if(world.AsyncRelight)
  {out.submit_epoch=world.AsyncRelight->SubmitEpoch();out.completed_capacity=world.AsyncRelight->GetCompletedCapacity();}
  out.covered=7;return out;
}

bool UWorldStreaming::IsColumnRelightProducerSourceCurrent(const UWorld &world,const ColumnRelightProducerSource &source) const noexcept
{
  // Worker credit release can conservatively expire this same-call packet.
  return source.Known()&&source.Same(ReadColumnRelightProducerSource(world));
}

ColumnRetentionOwnerSource UWorldStreaming::ReadColumnRetentionOwnerSource(const UWorld &world,
    glm::ivec2 column,glm::ivec3 focus,int radius) const noexcept
{
  ColumnRetentionOwnerSource out;out.world=&world;out.streaming=this;out.manager=&world.BlockWorld.GetChunkManager();
  out.persistence=world.Persistence.get();out.clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  out.input_revision=world.BlockWorld.GetChunkManager().GetInputRevision();out.frame=world.GetStreamingFrameEpoch();
  out.streaming_revision=TerrainLifecycleRevision;out.column=column;out.focus=focus;out.radius=radius;out.owned_service=world.GetStreamingService()==this;
  for(unsigned i=0;i<static_cast<unsigned>(ColumnRetentionOwnerCell::Count);++i)
    if(const auto owner=QueryColumnRetentionOwnerCell(static_cast<ColumnRetentionOwnerCell>(i),world,column,focus,radius))
    {out.covered|=1u<<i;if(*owner)out.owners|=1u<<i;}
  return out;
}

bool UWorldStreaming::IsColumnRetentionOwnerSourceCurrent(const UWorld &world,glm::ivec2 column,
    glm::ivec3 focus,int radius,const ColumnRetentionOwnerSource &source) const noexcept
{
  return source.Known()&&source.Same(ReadColumnRetentionOwnerSource(world,column,focus,radius));
}

ColumnCoarseProducerBound UWorldStreaming::ReadColumnCoarseProducerBound(const UWorld &world,glm::ivec2 column,glm::ivec3 focus,int radius) const noexcept
{
  ColumnCoarseProducerBound out;
  try
  {
    out.guard=ReadColumnRetentionOwnerSource(world,column,focus,radius);out.covered|=1;
    out.terrain=ReadTerrainAdmittedUnionSource(world);out.covered|=2;
    out.covered|=4; // Actual generation source is retained inside terrain.handoff.
    out.relight=ReadColumnRelightProducerSource(world);out.covered|=8;
    out.covered|=16; // Actual IO source is retained inside terrain.handoff.
    out.bound=true;if(!IsColumnCoarseProducerBoundCurrent(world,column,focus,radius,out))out.bound=false;
  }
  catch(...){out.bound=false;}
  return out;
}

bool UWorldStreaming::IsColumnCoarseProducerBoundCurrent(const UWorld &world,glm::ivec2 column,glm::ivec3 focus,int radius,const ColumnCoarseProducerBound &s) const noexcept
{
  return s.ColumnsUpper()&&IsColumnRetentionOwnerSourceCurrent(world,column,focus,radius,s.guard)&&
      IsTerrainAdmittedUnionSourceCurrent(world,s.terrain)&&IsColumnRelightProducerSourceCurrent(world,s.relight);
}

std::optional<bool> UWorldStreaming::QueryColumnRetryOwnerCell(ColumnRetryOwnerCell cell,const UWorld &world,
    const RelightJobSpec &job,glm::ivec3 focus,int radius) const noexcept
{
  const auto has_sample=[&](glm::ivec3 section){return world.GetRenderDemandStore().HasLightSampleDemand(section,
    world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),world.GetStreamingFrameEpoch());};
  switch(cell)
  {
  case ColumnRetryOwnerCell::ExplicitLifetime:return !job.follows_terrain_column_lifetime;
  case ColumnRetryOwnerCell::EmptyInput:return job.block_positions.empty();
  case ColumnRetryOwnerCell::Coarse:
    if(job.block_positions.empty())return false;
    {const auto c=UChunkManager::WorldToChunk(job.block_positions.front());return HasColumnWorkRetentionOwner(world,{c.x,c.z},focus,radius);}
  case ColumnRetryOwnerCell::Metadata:
    if(job.block_positions.empty())return false;
    if(!world.Persistence)return std::nullopt;
    {const auto c=UChunkManager::WorldToChunk(job.block_positions.front());return world.Persistence->HasTerrainColumnMetadataOwner({c.x,0,c.z});}
  case ColumnRetryOwnerCell::KnownAir: if(!world.MeshService)return false;return std::any_of(job.known_air_output_sections.begin(),job.known_air_output_sections.end(),has_sample); // Actual known AIR retry retention guard.
  case ColumnRetryOwnerCell::LightSample: if(!world.MeshService)return false;return std::any_of(job.light_sample_output_sections.begin(),job.light_sample_output_sections.end(),has_sample); // Actual light sample retry retention guard.
  default:return std::nullopt;
  }
}

bool UWorldStreaming::CanRetireTerrainRetry(const UWorld &world,const RelightJobSpec &job,glm::ivec3 focus,int radius) const noexcept
{
  // Preserve the production lifetime/input/coarse/metadata/AIR/sample order.
  // Missing coverage retains the exact request at its real queue owner.
  for(unsigned i=0;i<static_cast<unsigned>(ColumnRetryOwnerCell::Count);++i)
  {
    const auto owner=QueryColumnRetryOwnerCell(static_cast<ColumnRetryOwnerCell>(i),world,job,focus,radius);
    if(!owner||*owner)return false;
  }
  return true;
}

ColumnRetryProducerBound UWorldStreaming::ReadColumnRetryProducerBound(
    const UWorld &world, uint64_t job_id, glm::ivec3 focus, int radius,
    std::optional<uint64_t> index) const noexcept
{
  ColumnRetryProducerBound out;
  if (!world.Persistence || world.GetStreamingService()!=this) return out;
  try
  {
    auto column=focus;
    if (job_id)
    {
      out.selected=ReadColumnRetryLeaseBound(world,job_id,focus,radius,index);
      if (!out.selected.ReferencesUpper()) return out;
      const auto *job=world.DeferredRelightRetries.FindJob(job_id);
      if (!job || job!=out.selected.guard.job ||
          job->GetAdmission().WorldAdmissionLimit()!=UWorld::kAsyncRelightRequestLimit)
        return out;
      if (!job->block_positions.empty())
        column=UChunkManager::WorldToChunk(job->block_positions.front());
    }
    else
    {
      if (index || !world.DeferredRelightRetries.Empty()) return out;
      out.selected.guard=ReadColumnRetrySampleSource(world,0,focus,radius);
    }
    column.y=0;
    out.context=world.Persistence->ReadColumnMetadataProducerBound(world,column,focus,radius);
    const auto owners=world.ReadRelightOwnerInputs();
    if (!owners) return out;
    out.owners=*owners;
    out.limit=UWorld::kAsyncRelightRequestLimit;
    out.bound=true;
    if (!out.PhaseUpper()) out.bound=false;
  }
  catch (...) { out.bound=false; }
  return out;
}

bool UWorldStreaming::IsColumnRetryProducerBoundCurrent(
    const UWorld &world, uint64_t job_id, glm::ivec3 focus, int radius,
    const ColumnRetryProducerBound &source) const noexcept
{
  if (!source.PhaseUpper() || !world.Persistence) return false;
  const auto now=ReadColumnRetryProducerBound(world,job_id,focus,radius,source.selected.index);
  return now.bound && source.limit==now.limit && source.selected.Same(now.selected) &&
      ColumnRetryProducerBound::SameInputs(source.owners.obligations,now.owners.obligations) &&
      ColumnRetryProducerBound::SameInputs(source.owners.completed,now.owners.completed) &&
      ColumnRetryProducerBound::SameInputs(source.owners.workers,now.owners.workers) &&
      world.Persistence->IsColumnMetadataProducerBoundCurrent(
          world,now.context.queue.metadata.ground,focus,radius,source.context);
}

ColumnRetryLeaseBound UWorldStreaming::ReadColumnRetryLeaseBound(
    const UWorld &world, uint64_t job_id, glm::ivec3 focus, int radius,
    std::optional<uint64_t> index) const noexcept
{
  ColumnRetryLeaseBound out;
  out.guard = ReadColumnRetrySampleSource(world, job_id, focus, radius);
  const auto &guard = out.guard;
  if (!guard.Known() || !guard.member) return out;
  const auto input = world.ReadDeferredRelightInput(job_id);
  if (!input.known || input.explicit_mode || input.positions != guard.positions ||
      input.air != guard.air_outputs || input.samples != guard.sample_outputs)
    return out;
  out.air = input.air;
  out.samples = input.samples;
  out.targets = input.targets;
  out.index = index;
  if (index)
  {
    // Reacquire from the queue. Never follow a pointer from an old packet.
    const auto *job = world.DeferredRelightRetries.FindJob(job_id);
    if (!job || job != guard.job) return out;
    if (*index < input.air)
      out.coord = job->known_air_output_sections[*index];
    else if (*index - input.air < input.samples)
      out.coord = job->light_sample_output_sections[*index - input.air];
    else
      return out;
    const auto &demand = world.GetRenderDemandStore();
    const auto *record = demand.Find(out.coord);
    if (record && record->world_epoch == guard.world_epoch)
    {
      out.lease = record->light_sample_lease.id;
      out.through = record->light_sample_lease.through_frame;
    }
    out.active = demand.HasLightSampleDemand(out.coord, guard.world_epoch, guard.frame);
  }
  out.bound = true;
  return out;
}

bool UWorldStreaming::IsColumnRetryLeaseBoundCurrent(
    const UWorld &world, uint64_t job_id, glm::ivec3 focus, int radius,
    const ColumnRetryLeaseBound &source) const noexcept
{
  return source.ReferencesUpper() &&
         source.Same(ReadColumnRetryLeaseBound(world, job_id, focus, radius, source.index));
}

ColumnRetrySampleSource UWorldStreaming::ReadColumnRetrySampleSource(const UWorld &world,uint64_t job_id,
    glm::ivec3 focus,int radius) const noexcept
{
  ColumnRetrySampleSource out;out.world=&world;out.streaming=this;out.queue=&world.DeferredRelightRetries;
  const auto &manager=world.BlockWorld.GetChunkManager();out.clock=manager.GetInputRevisionIdentity();out.input_revision=manager.GetInputRevision();
  out.job_id=job_id;out.focus=focus;out.radius=radius;out.frame=world.GetStreamingFrameEpoch();out.streaming_revision=TerrainLifecycleRevision;
  out.owned_service=world.GetStreamingService()==this;out.retry_count=world.DeferredRelightRetries.Size();out.suspended=world.DeferredRelightRetries.IsSuspended();
  if(world.MeshService){out.mesh=world.MeshService.get();out.demand=&world.GetRenderDemandStore();
    out.world_epoch=world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();out.lease_serial=world.GetRenderDemandStore().LightSampleLeaseSerial();}
  const auto *job=world.DeferredRelightRetries.FindJob(job_id);out.job=job;out.member=job!=nullptr;
  out.empty=!job_id&&world.DeferredRelightRetries.Empty();out.peers_known=out.empty;
  if(!job)return out;
  out.positions=job->block_positions.size();out.air_outputs=job->known_air_output_sections.size();out.sample_outputs=job->light_sample_output_sections.size();
  out.peers_known=job->block_positions.empty();
  if(!job->block_positions.empty()&&world.Persistence){const auto c=UChunkManager::WorldToChunk(job->block_positions.front());
    out.peers_known=ReadColumnRetentionOwnerSource(world,{c.x,c.z},focus,radius).Known()&&
      world.Persistence->ReadColumnMetadataOwnerSource(world,{c.x,0,c.z}).Known();}
  for(unsigned i=0;i<static_cast<unsigned>(ColumnRetryOwnerCell::Count);++i)
    if(const auto owner=QueryColumnRetryOwnerCell(static_cast<ColumnRetryOwnerCell>(i),world,*job,focus,radius))
    {out.covered|=1u<<i;if(*owner)out.owners|=1u<<i;}
  if(world.MeshService)
  {
    const auto active=[&](glm::ivec3 c){return world.GetRenderDemandStore().HasLightSampleDemand(c,out.world_epoch,out.frame);};
    out.protected_outputs={static_cast<size_t>(std::count_if(job->known_air_output_sections.begin(),job->known_air_output_sections.end(),active)),
      static_cast<size_t>(std::count_if(job->light_sample_output_sections.begin(),job->light_sample_output_sections.end(),active))};
  }
  return out;
}

bool UWorldStreaming::IsColumnRetrySampleSourceCurrent(const UWorld &world,uint64_t job_id,glm::ivec3 focus,int radius,
    const ColumnRetrySampleSource &source) const noexcept
{
  // Read by ID first;never dereference a caller's potentially retired member.
  return source.Known()&&source.Same(ReadColumnRetrySampleSource(world,job_id,focus,radius));
}

UWorldStreaming::RecordRetirementResult UWorldStreaming::RetireUnownedColumnRecords(
    UWorld &world, UColumnFlowExecutor &flow, glm::ivec3 center,
    int retention_radius, size_t budget, bool limit_history)
{
  RecordRetirementResult result;
  flow.BindDecideWorld(&world);
  auto &persistence = *world.Persistence;
  result.deferred_prewrite_upper=persistence.ReadDeferredColumnAdmissionSource(world).ColumnsUpper();
  result.marker_prewrite_upper=persistence.ReadMarkerColumnAdmissionSource(world).ColumnsUpper();
  const auto has_current_owner = [&](glm::ivec2 column)
  {
    return HasColumnWorkRetentionOwner(world, column, center, retention_radius);
  };
  const auto retire_record = [&](glm::ivec2 column)
  {
    flow.ForgetColumnWork(column);
    world.RetirePendingLightBeforeMesh(column);
    world.ClearColumnEmergeState(column);
  };

  const size_t visit_budget = std::min(budget, size_t{32});
  constexpr size_t unlimited = std::numeric_limits<size_t>::max();
  const auto add_bounded = [unlimited](size_t base, size_t addition)
  {
    return base + std::min(addition, unlimited - base);
  };
  result.deferred_limit = unlimited;
  if (limit_history)
  {
    const uint64_t side = 2 * uint64_t(std::max(0, retention_radius)) + 1;
    const auto queues = persistence.GetTerrainRelightQueueSizes();
    size_t owners = static_cast<size_t>(std::min<uint64_t>(side * side, unlimited));
    // A conservative union bound. Each indexed owner can protect one key.
    for (const auto count : {world.GetBlockWorld().GetChunkManager().GetResidentTerrainColumnCount(),
                             ChunkScheduler ? ChunkScheduler->States.size() : size_t{0},
                             world.AsyncRelightColumnsInFlight.size(),
                             persistence.GetTerrainColumnIoOwnerCountUpperBound(),
                             queues.fifo_keys, queues.visible_reservations})
      owners = add_bounded(owners, count);
    result.deferred_limit = add_bounded(owners, visit_budget);
  }

  // Each pass starts with the usual batch. Above the retention limit, continue
  // in the same rotation with at most one visit per original key. Retiring a
  // key cannot create an owner in the lane being visited.
  std::vector<glm::ivec2> keys;
  const auto sweep = [&](auto count, auto collect, auto retire, size_t limit)
  {
    size_t remaining = count();
    size_t visited = 0;
    do
    {
      collect(std::min(visit_budget, remaining));
      if (keys.empty())
        break;
      remaining -= keys.size();
      visited += keys.size();
      for (const auto column : keys)
        if (!has_current_owner(column))
          retire(column);
    } while (remaining != 0 && count() > limit);
    return visited;
  };

  // Deferred entries can protect marker and record keys, so bound them first.
  const auto deferred_count = [&]() { return persistence.GetTerrainRelightQueueSizes().deferred_columns; };
  result.deferred_visited = sweep(deferred_count,
      [&](size_t count) { persistence.CollectDeferredFarRelightKeys(count, keys); },
      [&](glm::ivec2 column) {
        if (persistence.TryRetireDeferredFarRelightColumn(column))
          retire_record(column);
      }, result.deferred_limit);
  // The actual policy threshold was fixed before this phase. A zero-budget,
  // unbounded-history or throwing pass supplies no completed history proof.
  if(limit_history&&visit_budget&&result.deferred_limit!=unlimited&&deferred_count()<=result.deferred_limit)
  {
    const auto retained=persistence.ReadDeferredColumnAdmissionSource(world).ColumnsUpper();
    if(retained)
    {
      persistence.PublishDeferredHistoryCeiling(result.deferred_limit);
      result.deferred_post_sweep_upper=persistence.ReadDeferredColumnAdmissionSource(world).ColumnsUpper();
      result.deferred_history_completed=result.deferred_post_sweep_upper.has_value();
    }
  }
  result.related_limit = add_bounded(result.deferred_limit, deferred_count());

  const auto retries = world.DeferredRelightRetries.RetireTerrainColumns(visit_budget,
      [&](const RelightJobSpec &job) {
        return CanRetireTerrainRetry(world,job,center,retention_radius);
      });
  result.retry_visited = retries.visited;
  result.retry_retired = retries.retired;

  result.marker_visited = sweep([&]() { return persistence.GetTerrainRelightQueueSizes().marker_columns; },
      [&](size_t count) { persistence.CollectTerrainRelightMarkerKeys(count, keys); },
      [&](glm::ivec2 column) { persistence.RetireTerrainRelightMarkers(column); },
      result.related_limit);

  if(limit_history&&visit_budget&&result.related_limit!=unlimited&&
      persistence.GetTerrainRelightQueueSizes().marker_columns<=result.related_limit)
  {
    const auto retained=persistence.ReadMarkerColumnAdmissionSource(world).ColumnsUpper();
    if(retained)
    {
      persistence.PublishMarkerHistoryCeiling(result.related_limit);
      result.marker_post_sweep_upper=persistence.ReadMarkerColumnAdmissionSource(world).ColumnsUpper();
      result.marker_history_completed=result.marker_post_sweep_upper.has_value();
    }
  }

  auto &records = world.GetColumnRecords();
  result.visited = sweep([&]() { return records.Size(); },
      [&](size_t count) { records.CollectRetirementKeys(count, keys); },
      [&](glm::ivec2 column) {
        if (!persistence.HasTerrainColumnMetadataOwner({column.x, 0, column.y}))
        {
          retire_record(column);
          ++result.retired;
        }
      }, result.related_limit);
  return result;
}

bool UWorldStreaming::TryRetireTerrainWorkForWorldReplace()
{
  NoteTerrainLifecycleTransition();
  if (Streamer)
    Streamer->SetEnabled(false);
  ChunkSchedulerReplacementPending = false;
  if (!TryRetireChunkGeneration(ChunkScheduler, ChunkPopulator,
                                ChunkGenerationWorldRetirementPending,
                                "world_replacement"))
    return false;

  ChunkGenerationWorldRetirementPending = false;
  SyncCoarseCacheGround = glm::ivec3(INT32_MAX, 0, INT32_MAX);
  DeferredPhysicsSeedQueue.clear();
  DeferredPhysicsSeedBySection.clear();
  GiveFarPhysicsSeedTurn = false;
  DeferredShoreSealQueue.clear();
  DeferredShoreSealQueued.clear();
  DeferredIntraChunkSealNeeded.clear();
  return true;
}

void UWorldStreaming::QuiesceBackgroundWork(
    UWorld &world, const std::chrono::milliseconds async_io_timeout)
{
  NoteTerrainLifecycleTransition();
  if (Streamer)
  {
    Streamer->SetEnabled(false);
  }
  // Session save/resume keeps the same terrain and its accepted follow-up
  // work. Only permanent world replacement retires these obligations.
  PauseChunkGeneration(async_io_timeout);
  if (world.Persistence)
  {
    // Quiesce is also used for session save/resume. Retain accepted relight
    // FIFO/deferred/player requests; permanent world replacement retires them
    // explicitly in UWorld::AbandonTerrainForWorldReplace.
    for (int pass = 0; pass < 64; ++pass)
    {
      if (world.Persistence->TickDrainAsyncChunkIo(world, 8))
      {
        break;
      }
    }
    (void)world.Persistence->AbortAsyncChunkIoFor(world, async_io_timeout);
  }
}

void UWorldStreaming::CancelChunkGeneration(const char *reason)
{
  NoteTerrainLifecycleTransition();
  ChunkSchedulerReplacementPending=false;
  if (!ChunkScheduler)
  {
    return;
  }
  // Zero wait: clear queue + bump tokens so shouldCancel trips; do not join.
  ChunkScheduler->CancelAllPending(std::chrono::milliseconds(0), reason);
}

void UWorldStreaming::AbandonWorkersForProcessExit(
    const std::chrono::milliseconds timeout,
    FastGenerationExitObservation *observation)
{
  NoteTerrainLifecycleTransition();
  if (Streamer)
  {
    Streamer->SetEnabled(false);
  }
  SyncCoarseCacheGround = glm::ivec3(INT32_MAX, 0, INT32_MAX);
  CancelChunkGeneration("process_exit");
  if (!ChunkScheduler)
  {
    ChunkPopulator.reset();
    return;
  }
  if (ChunkScheduler->WaitForWorkersIdle(timeout))
  {
    ChunkScheduler.reset();
    ChunkPopulator.reset();
    return;
  }
  // Workers still in carve/populate: detach threads, then leak scheduler +
  // populator so in-flight jobs do not use-after-free during process teardown.
  ChunkScheduler->ShutdownForProcessExit(std::chrono::milliseconds(0));
  auto *scheduler = ChunkScheduler.release();
  auto *populator = ChunkPopulator.release();
  if (observation)
    *observation = {scheduler, populator};
}

void UWorldStreaming::PauseChunkGeneration(
    const std::chrono::milliseconds worker_wait)
{
  NoteTerrainLifecycleTransition();
  ChunkSchedulerReplacementPending=false;
  if (!ChunkScheduler)
  {
    return;
  }
  ChunkScheduler->CancelAllPending(worker_wait, "paused_for_quiesce");
  if (worker_wait.count() > 0)
  {
    (void)ChunkScheduler->WaitForWorkersIdle(worker_wait);
  }
}

void UWorldStreaming::ResumeStreamerAfterQuiesce()
{
  NoteTerrainLifecycleTransition();
  if (Streamer && StreamingEnabled && !ChunkSchedulerReplacementPending &&
      !ChunkGenerationWorldRetirementPending)
  {
    Streamer->SetEnabled(true);
  }
}

void UWorldStreaming::TickMeshEmerge(UWorld &world)
{
  world.GetColumnFlowExecutor().BindDecideWorld(&world);
  CUBA_ZONE("TickMeshEmerge");
  const auto emerge_function_t0 = std::chrono::high_resolution_clock::now();
  auto emerge_elapsed_ms = [&]()
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - emerge_function_t0)
        .count();
  };
  const auto coordinator_t0 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("streaming.emerge_scheduler_tick");
    EmergeCoordinator->TickMeshEmerge(world, LastPressureCaps);
  }
  world.PhysicsTelemetryData.MeshEmergeCoordinatorMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - coordinator_t0)
          .count();
  UFrameStageWatchdog::Scope telemetry_stage("streaming.emerge_post_tick");
  // MeshWorkAdmission SoT lands in LastBudget at end of TickMeshEmerge.
  // finish_telemetry in TickAsyncChunkSystems runs *before* emerge — write
  // final schedule/drain/mode here so periods see HoleDrain under miss.
  auto post_stage_sample_t0 = std::chrono::high_resolution_clock::now();
  {
    const auto &budget = EmergeCoordinator->GetLastBudget();
    world.PhysicsTelemetryData.MeshScheduleFinal = budget.MaxMeshSchedule;
    world.PhysicsTelemetryData.MeshDrainFinal = budget.MaxMeshDrain;
    world.PhysicsTelemetryData.MeshAdmissionMode = budget.AdmissionMode;
  }
  world.SampleColumnEmergeStageTelemetry();
  world.PhysicsTelemetryData.MeshEmergePostStageSampleMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - post_stage_sample_t0)
          .count();

  auto post_gpu_counts_t0 = std::chrono::high_resolution_clock::now();
  world.PhysicsTelemetryData.PendingGpuAppliesN =
      static_cast<int>(world.GetMeshService().GetPendingGpuAppliesCount());
  world.PhysicsTelemetryData.PendingGpuQueuedN =
      static_cast<int>(world.GetMeshService().GetPendingGpuQueuedCount());
  world.PhysicsTelemetryData.PendingGpuKickedN =
      static_cast<int>(world.GetMeshService().GetPendingGpuKickedCount());
  world.PhysicsTelemetryData.GpuKickN =
      world.GetMeshService().GetLastGpuKickN();
  world.PhysicsTelemetryData.GpuKickDebtForcedN =
      world.GetMeshService().GetLastGpuKickDebtForcedN();
  world.PhysicsTelemetryData.GpuKickDeferReason =
      world.GetMeshService().GetLastGpuKickDeferReason();
  world.PhysicsTelemetryData.GpuFinishN =
      world.GetMeshService().GetLastGpuFinishN();
  world.PhysicsTelemetryData.GpuFinishNotReadyN =
      world.GetMeshService().GetLastGpuFinishNotReadyN();
  world.PhysicsTelemetryData.MeshEmergePostGpuCountsMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - post_gpu_counts_t0)
          .count();

  auto post_mesh_snapshot_t0 = std::chrono::high_resolution_clock::now();
  world.PhysicsTelemetryData.MeshSyncMs =
      world.GetMeshService().GetLastMeshSyncMs();
  world.PhysicsTelemetryData.MeshSnapshotMs =
      world.GetMeshService().GetLastMeshSnapshotMs();
  world.PhysicsTelemetryData.MeshImmediateMs =
      world.GetMeshService().GetLastMeshImmediateMs();
  world.PhysicsTelemetryData.MeshImmediateCount =
      world.GetMeshService().GetLastMeshImmediateCount();
  world.PhysicsTelemetryData.EditImmediateN =
      world.GetMeshService().GetLastEditImmediateN();
  world.PhysicsTelemetryData.EditDirtyN =
      world.GetMeshService().GetLastEditDirtyN();
  world.PhysicsTelemetryData.EditNeighborPendingFrames = static_cast<uint64_t>(
      (std::max)(0, world.GetMeshService().GetAsyncInFlightCount()));
  world.PhysicsTelemetryData.ChunkNotReady = static_cast<uint64_t>(
      (std::max)(0, world.PhysicsTelemetryData.UnfinishedVisual));
  world.PhysicsTelemetryData.ChunkMeshedUnlit = static_cast<uint64_t>(
      (std::max)(0, world.PhysicsTelemetryData.FocusDarkMesh));
  world.PhysicsTelemetryData.ChunkMeshedUnlitHidden = static_cast<uint64_t>(
      (std::max)(0, world.PhysicsTelemetryData.FocusDarkMeshHidden));
  world.PhysicsTelemetryData.ChunkMeshedUnlitPreview = static_cast<uint64_t>(
      (std::max)(0, world.PhysicsTelemetryData.FocusDarkMeshPreview));
  world.PhysicsTelemetryData.MeshDirtyTickMs =
      world.GetMeshService().GetLastMeshDirtyTickMs();
  world.PhysicsTelemetryData.MeshDirtyPrePruneMs =
      world.GetMeshService().GetLastMeshDirtyPrePruneMs();
  world.PhysicsTelemetryData.MeshDirtyPruneMs =
      world.GetMeshService().GetLastMeshDirtyPruneMs();
  world.PhysicsTelemetryData.MeshDirtyPruneN =
      world.GetMeshService().GetLastMeshDirtyPruneN();
  world.PhysicsTelemetryData.MeshDirtySortMs =
      world.GetMeshService().GetLastMeshDirtySortMs();
  world.PhysicsTelemetryData.MeshDirtyDrainMs =
      world.GetMeshService().GetLastMeshDirtyDrainMs();
  world.PhysicsTelemetryData.MeshDirtyDrainN =
      world.GetMeshService().GetLastMeshDirtyDrainN();
  world.PhysicsTelemetryData.MeshDirtyScheduleMs =
      world.GetMeshService().GetLastMeshDirtyScheduleMs();
  world.PhysicsTelemetryData.MeshDirtyScheduleOkN =
      world.GetMeshService().GetLastMeshDirtyScheduleOkN();
  world.PhysicsTelemetryData.MeshDirtyScheduleOkFmN =
      world.GetMeshService().GetLastMeshDirtyScheduleOkFmN();
  world.PhysicsTelemetryData.MeshDirtyScheduleOkRemeshN =
      world.GetMeshService().GetLastMeshDirtyScheduleOkRemeshN();
  world.PhysicsTelemetryData.MeshDirtyScheduleSkipN =
      world.GetMeshService().GetLastMeshDirtyScheduleSkipN();
  world.PhysicsTelemetryData.MeshDirtyGpuMs =
      world.GetMeshService().GetLastMeshDirtyGpuMs();
  world.PhysicsTelemetryData.MeshDirtyGpuN =
      world.GetMeshService().GetLastMeshDirtyGpuN();
  world.PhysicsTelemetryData.MeshDirtySyncMs =
      world.GetMeshService().GetLastMeshDirtySyncMs();
  world.PhysicsTelemetryData.MeshDirtySyncN =
      world.GetMeshService().GetLastMeshDirtySyncN();
  world.PhysicsTelemetryData.MeshGpuKickMs =
      world.GetMeshService().GetLastMeshGpuKickMs();
  world.PhysicsTelemetryData.MeshGpuFinishMs =
      world.GetMeshService().GetLastMeshGpuFinishMs();
  world.PhysicsTelemetryData.MeshAsyncDrainMs =
      world.GetMeshService().GetLastMeshAsyncDrainMs();
  world.PhysicsTelemetryData.MeshCaptureStoreHitN =
      world.GetMeshService().GetLastMeshCaptureStoreHitN();
  world.PhysicsTelemetryData.MeshCaptureStoreMissN =
      world.GetMeshService().GetLastMeshCaptureStoreMissN();
  world.PhysicsTelemetryData.MeshEmergePostMeshSnapshotMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - post_mesh_snapshot_t0)
          .count();

  auto post_capture_store_t0 = std::chrono::high_resolution_clock::now();
  {
    const auto &capture_store =
        world.GetMeshService().GetCache().GetCaptureStore();
    auto &telemetry = world.PhysicsTelemetryData;
    telemetry.MeshCaptureStoreEntriesN =
        static_cast<int>(std::min<size_t>(capture_store.Size(), INT_MAX));
    telemetry.MeshCaptureStoreStaleEvictionsN =
        capture_store.StaleEntryEvictions();
    telemetry.MeshCaptureStoreCapacityEvictionsN =
        capture_store.CapacityEvictions();
    telemetry.MeshCaptureStorePressureEvictionsN =
        capture_store.PressureEvictions();
    telemetry.MeshSnapshotPendingBytes =
        static_cast<uint64_t>(UPipelineAdmission::Get().SnapshotPendingBytes());
  }
  world.PhysicsTelemetryData.MeshEmergePostCaptureStoreMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - post_capture_store_t0)
          .count();

  auto post_tail_snapshot_t0 = std::chrono::high_resolution_clock::now();
  world.PhysicsTelemetryData.MeshPendingCaptureN =
      world.GetMeshService().GetLastMeshPendingCaptureN();
  world.PhysicsTelemetryData.MeshScheduleRetryAfterCaptureN =
      world.GetMeshService().GetLastMeshScheduleRetryAfterCaptureN();
  world.PhysicsTelemetryData.MeshWorkerInflightN =
      world.GetMeshService().GetLastMeshWorkerInflightN();
  world.PhysicsTelemetryData.MeshPendingCaptureReadyN =
      world.GetMeshService().GetLastMeshPendingCaptureReadyN();
  world.PhysicsTelemetryData.MeshPendingCaptureStaleN =
      world.GetMeshService().GetLastMeshPendingCaptureStaleN();
  world.PhysicsTelemetryData.MeshPendingCaptureMaxAge =
      world.GetMeshService().GetLastMeshPendingCaptureMaxAge();
  world.PhysicsTelemetryData.MeshDegradedCaptureN =
      world.GetMeshService().GetLastMeshDegradedCaptureN();
  world.PhysicsTelemetryData.DirtyTouchN =
      world.GetMeshService().GetLastDirtyTouchN();
  world.PhysicsTelemetryData.DirtyRevisitSameN =
      world.GetMeshService().GetLastDirtyRevisitSameN();
  world.PhysicsTelemetryData.DirtyFmN =
      std::max(world.GetMeshService().GetLastDirtyFmN(),
               world.GetMeshService().GetLiveDirtyFirstMeshCount());
  world.PhysicsTelemetryData.DirtyRemeshN =
      world.GetMeshService().GetLastDirtyRemeshN();
  world.PhysicsTelemetryData.MeshEmergePostTailSnapshotMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - post_tail_snapshot_t0)
          .count();

  const double post_telemetry_ms =
      std::max(0.0, emerge_elapsed_ms() -
                        world.PhysicsTelemetryData.MeshEmergeCoordinatorMs);
  const double measured_post_ms =
      world.PhysicsTelemetryData.MeshEmergePostStageSampleMs +
      world.PhysicsTelemetryData.MeshEmergePostGpuCountsMs +
      world.PhysicsTelemetryData.MeshEmergePostMeshSnapshotMs +
      world.PhysicsTelemetryData.MeshEmergePostCaptureStoreMs +
      world.PhysicsTelemetryData.MeshEmergePostTailSnapshotMs;
  world.PhysicsTelemetryData.MeshEmergePostTelemetryMs = post_telemetry_ms;
  world.PhysicsTelemetryData.MeshEmergePostUnattributedMs =
      std::max(0.0, post_telemetry_ms - measured_post_ms);
}

void UWorldStreaming::InitStreamerCallbacks(UWorld &world)
{
  if (!Streamer)
  {
    return;
  }
  if(!InitChunkScheduler(world)){
    Streamer->SetEnabled(false);
    return;
  }
  const ProceduralSettings &procedural = world.GetProceduralSettings();

  Streamer->SetRenderDistance(world.RenderDistanceChunks);
  Streamer->SetMaxLoadOpsPerFrame(world.MaxLoadOpsPerFrame);
  Streamer->SetMaxUnloadOpsPerFrame(world.MaxUnloadOpsPerFrame);
  Streamer->SetMaxTerrainHeight(procedural.MaxHeight);
  Streamer->SetMinTerrainHeight(procedural.MinHeight);
  Streamer->SetEnabled(StreamingEnabled);
  Streamer->SetWorldFolder(world.GetWorldFolderPath());
  Streamer->SetCallbacks(
      MakeStoredInitStreamerCallbacks0(world),
      nullptr, // Save admission/completion is owned by the unload callback.
      MakeStoredInitStreamerCallbacks1(world),
      MakeStoredInitStreamerCallbacks2(world),
      MakeStoredInitStreamerCallbacks3(world),true);
  Streamer->SetUnloadColumnCallback(
      MakeStoredInitStreamerCallbacks4(world));
  Streamer->SetAsyncGeneration(procedural.AsyncChunkGeneration);
  Streamer->SetAsyncCallbacks(
      MakeStoredInitStreamerCallbacks5(world),
      MakeStoredInitStreamerCallbacks6(world),true);
  Streamer->SetColumnPendingCallback(
      MakeStoredInitStreamerCallbacks7(world));
  Streamer->SetColumnPendingLightCallback(
      MakeStoredInitStreamerCallbacks8(world));
  Streamer->SetGenerationLightingHooks(
      MakeStoredInitStreamerCallbacks9(world),
      MakeStoredInitStreamerCallbacks10(world));
}

void UWorldStreaming::RetryChunkSchedulerReplacement(UWorld &world)
{
  if(ChunkSchedulerReplacementPending)InitStreamerCallbacks(world);
}

void UWorldStreaming::RefreshStreamerSettings(
    const ProceduralSettings &settings, int maxLoadOpsPerFrame,
    int maxUnloadOpsPerFrame)
{
  if (!Streamer)
  {
    return;
  }
  Streamer->SetAsyncGeneration(settings.AsyncChunkGeneration);
  Streamer->SetMaxTerrainHeight(settings.MaxHeight);
  Streamer->SetMinTerrainHeight(settings.MinHeight);
  Streamer->SetMaxLoadOpsPerFrame(maxLoadOpsPerFrame);
  Streamer->SetMaxUnloadOpsPerFrame(maxUnloadOpsPerFrame);
  Streamer->SetRingGateEnabled(settings.RingGateEnabled);
}

NameStorageEnvelope UWorldStreaming::AppendTerrainStorageCensus(
    const UWorld &world, glm::ivec3 focus, std::ostream &out,
    std::unordered_set<const SectionLightVolume *> *padded_owners) const
{
  const auto census_frame = world.GetStreamingFrameEpoch();
  const auto light = world.BlockWorld.InspectRetainedRelightStorage(padded_owners);
  const auto &manager = world.BlockWorld.GetChunkManager();
  const auto geometry = manager.GetResidentChunkCount();
  const auto recycled = manager.GetFreeListSize();
  const auto geometry_bytes = (geometry + recycled) * sizeof(UChunk);
  const auto chunk_metadata = manager.GetMetadataAllocationSnapshot().live_bytes;
  const auto relight = world.AsyncRelight ? world.AsyncRelight->InspectStorage() :
                                            UAsyncRelightBuilder::StorageSnapshot{};
  const auto world_retries = world.DeferredRelightRetries.InspectStorage();
  const size_t returned_relight_count = world.ReturnedRelightResult.has_value();
  StlSourceStorage returned_relight;
  if (world.ReturnedRelightResult)
    world.ReturnedRelightResult->AddOutputStorage(returned_relight);
  const auto mesh = UPipelineAdmission::Get().ReadReservations();
  const auto mesh_storage = world.MeshService ? world.MeshService->GetCache().InspectAsyncMeshStorage() :
                                              UAsyncMeshBuilder::RetryStorageSnapshot{};
  const auto column_record_bytes = world.ColumnRecords.GetAllocationSnapshot().live_bytes;
  const auto io = world.Persistence->ReadIoAdmission();
  const auto generation_metadata = ChunkScheduler ?
      ChunkScheduler->GetMetadataStorageSnapshot().containers.live_bytes : 0;
  const auto generation_controls = ChunkScheduler ?
      ChunkScheduler->GetControlAllocationSnapshot().live_bytes : 0;

  // Source-layout terms read at this checkpoint. Shared result payload may
  // also belong to a world field. Charging both is conservative for these
  // terms. Admission reservations and I/O counts are reported separately.
  auto named = light.owned;
  const auto add_storage = [&](const NameStorageEnvelope &term) {
    named.supported &= term.supported;
    named.overflow |= term.overflow;
    NameStorageAdd(named, term.requested);
  };
  add_storage(world_retries);
  add_storage(returned_relight.bytes);
  if (world.AsyncRelight)
  {
    add_storage(relight.capture_backing);
    add_storage(relight.completed_slots);
    add_storage(relight.completed_backing);
    add_storage(relight.retry_storage);
  }
  const auto mesh_slot_bytes = NameStorageBufferRequest(mesh_storage.completed_slots, sizeof(MeshBuildResult), named);
  for (const auto term : {geometry_bytes, chunk_metadata, generation_metadata, generation_controls,
                          column_record_bytes, mesh_slot_bytes, mesh_storage.jobs.live_bytes,
                          mesh_storage.discarded.live_bytes})
    NameStorageAdd(named, term);
  NameStorageEnvelope charged{};
  NameStorageEnvelope charge_limit{};
  for (const auto term : {mesh.snapshot_bytes, mesh.result_bytes, mesh.gpu_pending_bytes})
    NameStorageAdd(charged, term);
  for (const auto term : {mesh.snapshot_limit, mesh.result_limit, mesh.gpu_pending_limit})
    NameStorageAdd(charge_limit, term);
  out << "frame_epoch=" << census_frame
      << " focus_x=" << focus.x << " focus_z=" << focus.z
      << " supported=" << (light.owned.supported && !light.owned.overflow)
      << " fields=" << light.fields << " padded=" << light.padded_volumes
      << " proof_slots=" << light.proof_slots << " contexts=" << light.contexts
      << " certificates=" << light.certificates << " memo_entries=" << light.memo_entries
      << " memo_only=" << light.memo_only_contexts << " expired=" << light.expired_contexts
      << " light_bytes=" << light.owned.requested
      << " field_bytes=" << light.field_bytes << " padded_bytes=" << light.padded_bytes
      << " context_bytes=" << light.context_bytes << " certificate_bytes=" << light.certificate_bytes
      << " memo_bytes=" << light.memo_bytes
      << " resident_geometry=" << geometry << " recycled_geometry=" << recycled
      << " recycle_cap=" << manager.GetMaxFreeListChunks()
      << " recycled_light_fields=" << light.fields - manager.GetSectionLightFieldCount()
      << " geometry_bytes=" << geometry_bytes
      << " chunk_manager_metadata_bytes=" << chunk_metadata
      << " column_record_bytes=" << column_record_bytes
      << " relight_capture_count=" << relight.captures
      << " relight_capture_bytes=" << relight.capture_backing.requested
      << " relight_capture_peak_count=" << relight.capture_peak_count
      << " relight_capture_peak_bytes=" << relight.capture_peak_bytes
      << " relight_completed_count=" << relight.completed
      << " relight_completed_limit=" << world.GetRelightCompletedCapacity()
      << " relight_result_slot_bytes=" << sizeof(RelightComputeResult)
      << " relight_completed_slots_bytes=" << relight.completed_slots.requested
      << " relight_completed_backing_bytes=" << relight.completed_backing.requested
      << " relight_builder_retry_count=" << relight.retries
      << " relight_builder_retry_bytes=" << relight.retry_storage.requested
      << " relight_world_retry_count=" << world.DeferredRelightRetries.Size()
      << " relight_world_retry_bytes=" << world_retries.requested
      << " relight_returned_count=" << returned_relight_count
      << " relight_returned_bytes=" << returned_relight.bytes.requested
      << " relight_outstanding_request_count=" << relight.retries + world.DeferredRelightRetries.Size() + returned_relight_count
      << " relight_outstanding_request_limit=" << UWorld::kAsyncRelightRequestLimit
      << " mesh_completed_count=" << mesh_storage.completed_count
      << " mesh_completed_slots_bytes=" << mesh_slot_bytes
      << " mesh_job_index_bytes=" << mesh_storage.jobs.live_bytes
      << " mesh_discarded_index_bytes=" << mesh_storage.discarded.live_bytes
      << " mesh_retry_count=" << mesh_storage.overflow_count + mesh_storage.discarded_count
      << " mesh_snapshot_reserved_bytes=" << mesh.snapshot_bytes
      << " mesh_result_reserved_bytes=" << mesh.result_bytes
      << " gpu_pending_reserved_bytes=" << mesh.gpu_pending_bytes
      << " snapshot_credit_limit_bytes=" << mesh.snapshot_limit
      << " result_credit_limit_bytes=" << mesh.result_limit
      << " gpu_pending_credit_limit_bytes=" << mesh.gpu_pending_limit
      << " pipeline_work_slots=" << mesh.work_slots << " pipeline_work_slot_limit=" << mesh.work_slot_limit
      << " pipeline_credit_bytes=" << charged.requested
      << " pipeline_credit_limit_bytes=" << charge_limit.requested
      << " pipeline_credit_sample_valid=" << (!charged.overflow && !charge_limit.overflow &&
          mesh.snapshot_bytes <= mesh.snapshot_limit && mesh.result_bytes <= mesh.result_limit &&
          mesh.gpu_pending_bytes <= mesh.gpu_pending_limit && mesh.work_slots <= mesh.work_slot_limit)
      << " generation_metadata_bytes=" << generation_metadata
      << " generation_control_bytes=" << generation_controls
      << " generation_reserved_bytes=" << (ChunkScheduler ? ChunkScheduler->BufferReservedBytes() : 0)
      << " generation_buffer_limit_bytes=" << (ChunkScheduler ? ChunkScheduler->BufferBudgetLimit() : 0)
      << " generation_settings_reserved_bytes=" << (ChunkScheduler ? ChunkScheduler->SettingsPayloadBytes() : 0)
      << " generation_settings_limit_bytes=" << (ChunkScheduler ? ChunkScheduler->SettingsPayloadLimit() : 0)
      << " generation_retained_results=" << (ChunkScheduler ? ChunkScheduler->GetRetainedGenerationResultCount() : 0)
      << " terrain_io_owners=" << world.Persistence->GetTerrainColumnIoOwnerCountUpperBound()
      << " io_load_credits=" << io.loads << " io_load_credit_limit=" << io.load_limit
      << " io_write_credits=" << io.writes << " io_write_credit_limit=" << io.write_limit
      << " io_flag_save_credits=" << io.light_flags << " io_flag_save_credit_limit=" << io.light_flag_limit
      << " streaming_named_supported=" << (named.supported && !named.overflow)
      << " streaming_named_bytes=" << named.requested;
  return named;
}

void UWorldStreaming::UpdateStreaming(
    UWorld &world, UWorldMeshService &meshService, const RenderSettings &render,
    int renderDistanceChunks, int &effectiveRenderDistance,
    float &effectiveFogStartRatio,
    StreamingAltitudePolicyParams &altitudeParams,
    glm::vec3 &lastCameraPosition, float &lastMovementSpeed,
    glm::vec2 &lastMovementDirXz)
{
  CUBA_ZONE("UpdateStreaming");
  RetryChunkSchedulerReplacement(world);
  world.PhysicsTelemetryData.UpdateStreamingPreCoreMs = 0.0;
  world.PhysicsTelemetryData.UpdateStreamingPostCoreMs = 0.0;
  world.PhysicsTelemetryData.UpdateStreamingPostCoreTelemetryMs = 0.0;
  world.PhysicsTelemetryData.FogLatchFocusMissingMesh = 0;
  world.PhysicsTelemetryData.FogLatchMissHoriz = 0;
  world.PhysicsTelemetryData.FogLatchUnfinishedAhead = 0;
  world.PhysicsTelemetryData.FogLatchVisibleBlackFullyDarkStalled = 0;
  world.PhysicsTelemetryData.FogLatchVisibleBlackFocus = 0;
  world.PhysicsTelemetryData.FogLatchNow = 0;
  world.PhysicsTelemetryData.FogClearConditions = 0;
  world.PhysicsTelemetryData.FogHoleHoldFrames = 0;
  world.PhysicsTelemetryData.FogDebtQuietMs = -1.0;
  if (!Streamer || !StreamingEnabled)
  {
    return;
  }
  const auto update_pre_core_t0 = std::chrono::high_resolution_clock::now();
  auto update_post_core_t0 = update_pre_core_t0;
  auto post_core_telemetry_t0 = update_pre_core_t0;
  bool update_core_ran = false;
  Streamer->BeginFrameStats();
  world.PhysicsTelemetryData.VisibilityDebtProbeMs = 0.0;
  world.PhysicsTelemetryData.SpawnCatchUpProbeMs = 0.0;
  world.PhysicsTelemetryData.VisibilityDebtSampleValid = 0;
  world.PhysicsTelemetryData.VisibilityDebtHinterlandSampleValid = 0;
  world.GetColumnFlowExecutor().BindDecideWorld(&world);
  if (kI18WitnessComfortEnabled && WitnessColumnGrace.frames_left > 0)
  {
    --WitnessColumnGrace.frames_left;
  }
  if (kI18WitnessComfortEnabled || kI18UnderfeetGraceEnabled)
  {
    meshService.TickWitnessSwapGrace();
  }
  URuntimeTuning::LoadStreamingTuneFile("streaming_tune.json");
  URuntimeTuning::ApplyEnvOverrides();
  // A memory-pressure resize can be retried after the current queue drains.
  const auto resize_completed = [](auto &&resize) {
    try { resize(); }
    catch (const std::bad_alloc &) {}
  };
  world.PhysicsTelemetryData.PrepRefreshHasMissingMs = 0.0;
  world.PhysicsTelemetryData.AltitudeSurfaceQueryMs = 0.0;
  // Explicit Completed caps from tune (stress / low-mem). slots=0 keeps
  // constructor default and allows CompletedExpandEnabled growth.
  {
    const auto &tune = URuntimeTuning::Get();
    if (tune.MeshCompletedSlots > 0)
    {
      const size_t want = static_cast<size_t>(tune.MeshCompletedSlots);
      if (meshService.GetMeshCompletedCapacity() != want)
      {
        resize_completed([&] { meshService.SetMeshCompletedCapacity(want); });
      }
    }
    if (tune.RelightCompletedSlots > 0)
    {
      const size_t want = (std::min)(UAsyncRelightBuilder::kMaxCompletedSlots,
                                     static_cast<size_t>(tune.RelightCompletedSlots));
      if (world.GetRelightCompletedCapacity() != want)
      {
        resize_completed([&] { world.SetRelightCompletedCapacity(want); });
      }
    }
  }
  if (auto camera = world.GetCurrentCameraView())
  {
    const PlayerCapsule cap = camera->GetPlayerCapsule();
    const glm::vec3 eye = camera->GetPosition();
    glm::vec3 forward = camera->GetFront();
    forward.y = 0.0f;
    if (glm::length(forward) > 0.01f)
    {
      Streamer->SetViewForward(forward);
    }
    const ProceduralSettings &procedural = world.GetProceduralSettings();
    const glm::vec3 delta = eye - lastCameraPosition;
    const float dt = std::max(0.0001f, camera->GetDeltaTime());
    lastMovementSpeed = MovementSpeedFromDisplacement(
        glm::length(glm::vec3(delta.x, 0.0f, delta.z)), dt,
        camera->GetLastPhysicsSubsteps(), kPhysicsFixedDt);
    world.UpdateMotionState(lastMovementSpeed, dt);
    {
      glm::vec2 move_xz(delta.x, delta.z);
      if (glm::length(move_xz) > 0.001f &&
          lastMovementSpeed >= procedural.MovementPrefetchThreshold)
      {
        lastMovementDirXz = glm::normalize(move_xz);
      }
      else
      {
        glm::vec2 view_xz(forward.x, forward.z);
        if (glm::length(view_xz) > 0.01f)
        {
          lastMovementDirXz = glm::normalize(view_xz);
        }
      }
    }
    lastCameraPosition = eye;
    const bool moving_for_unload =
        lastMovementSpeed >= procedural.MovementPrefetchThreshold;
    const double frame_ms = world.GetLastMovementFrameMs();
    const int unload_mode = URuntimeTuning::Get().UnloadAmortizeMode;
    // Move the consumer lease before either cursor or deferred unload can run.
    const auto required_focus =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto prior_domain = RequiredWorldDomain::ForRenderDistance(
        world.GetRequiredPresentationRadius(), world.RequiresLightingLitGate());
    Streamer->SetRequiredDataDomain(required_focus, prior_domain.data,
                                    world.IsEnterSessionActive() || world.IsEnterLitGateActive());
    bool unload_pass_early = false;
    const bool terrain_admission_full = Streamer->IsTerrainColumnAdmissionFull();
    if (terrain_admission_full || (unload_mode >= kUnloadAmortizeUD && moving_for_unload))
    {
      // Give the cursor a chance before column discovery, loading, and mesh
      // pressure work consume the shared streaming deadline.
      Streamer->SetEffectiveUnloadOpsPerFrame(
          std::min(world.MaxUnloadOpsPerFrame, 1));
      const auto unload_t0 = std::chrono::high_resolution_clock::now();
      if (!terrain_admission_full && Streamer->HasDeferredUnloadSaves())
      {
        Streamer->DrainDeferredUnloadSaves(WorldPosToBlock(eye), eye, cap, 1);
      }
      else
      {
        Streamer->UnloadPass(WorldPosToBlock(eye), eye, cap);
      }
      world.PhysicsTelemetryData.StreamerUnloadMs +=
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - unload_t0)
              .count();
      unload_pass_early = true;
    }
    if (render.AltitudeAdaptiveFog)
    {
      altitudeParams.AltitudeThresholdBlocks =
          render.AltitudeFogThresholdBlocks;
      altitudeParams.RenderDistancePenaltyPerChunk = 1;
      altitudeParams.FogStartRatioBoost =
          std::max(0.15f, render.AltitudeFogPenaltyPer16Blocks * 4.0f);
      float ground_y = cap.feetY(eye);
      if (render.AltitudeUseTerrainSurface)
      {
        const auto surface_query_t0 = std::chrono::steady_clock::now();
        ground_y = QueryTerrainSurfaceWorldY(world, eye);
        world.PhysicsTelemetryData.AltitudeSurfaceQueryMs =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - surface_query_t0)
                .count();
      }
      world.SetAltitudeAboveTerrain(std::max(0.0f, eye.y - ground_y));
      meshService.SetAltitudeCullState(world.GetAltitudeAboveTerrain(),
                                       render.AltitudeFogThresholdBlocks);
      const StreamingAltitudeSnapshot alt = ComputeStreamingAltitude(
          renderDistanceChunks, eye.y, ground_y, render.DistanceFogStartRatio,
          altitudeParams);
      effectiveRenderDistance = alt.EffectiveRenderDistance;
      effectiveFogStartRatio = alt.EffectiveFogStartRatio;
    }
    else
    {
      world.SetAltitudeAboveTerrain(0.0f);
      meshService.SetAltitudeCullState(0.0f, render.AltitudeFogThresholdBlocks);
      effectiveRenderDistance = renderDistanceChunks;
      effectiveFogStartRatio = render.DistanceFogStartRatio;
    }

    // Altitude/config base before Adaptive — Keep freeze + Adaptive ceiling.
    const int rd_base = effectiveRenderDistance;

    // Optional adaptive RD under streaming pressure (delegated to FogAndRd_).
    {
      AdaptiveRdInput rd_in{};
      rd_in.AdaptiveEnabled = render.AdaptiveRenderDistance;
      rd_in.BaseRenderDistance = rd_base;
      rd_in.PhysicsStepMs = world.GetPhysicsTelemetry().PhysicsStepMs;
      rd_in.DirtyCount = meshService.GetDirtyCount();
      rd_in.GenBacklogTotal =
          ChunkScheduler ? ChunkScheduler->GetGenBacklogTotal() : 0;
      rd_in.MissHoriz = world.PhysicsTelemetryData.MissHoriz;
      rd_in.DirtyFmN = world.PhysicsTelemetryData.DirtyFmN;
      rd_in.MeshDirtyScheduleOkN =
          world.PhysicsTelemetryData.MeshDirtyScheduleOkN;
      rd_in.MeshAdmissionMode = world.PhysicsTelemetryData.MeshAdmissionMode;
      rd_in.RelightFifoN = world.PhysicsTelemetryData.RelightFifoN;
      effectiveRenderDistance = FogAndRd_.UpdateAdaptiveRenderDistance(
          rd_in, std::chrono::steady_clock::now());
    }

    const glm::ivec3 feet_chunk = UChunkManager::WorldToChunk(
        WorldPosToBlock(glm::vec3(eye.x, cap.feetY(eye) + 0.01f, eye.z)));
    const glm::ivec3 focus_horiz(feet_chunk.x, 0, feet_chunk.z);
    Streamer->SetKeepPrefetchMargin(URuntimeTuning::Get().KeepPrefetchMargin);
    Streamer->SetMaxKeepPrefetchOpsPerFrame(
        URuntimeTuning::Get().MaxKeepPrefetchOpsPerFrame);
    {
      ++StreamingFrameCounter;
      MemoryBudgetSample sample;
      sample.stream_pressure = world.PhysicsTelemetryData.StreamPressure;
      sample.last_wall_ms = world.GetWallFrameDelta() * 1000.0;
      sample.visual_holes = world.PhysicsTelemetryData.NearMeshRepairPressure;
      sample.pending_light_focus = world.PhysicsTelemetryData.PendingLightFocus;
      sample.dirty_chunks = world.PhysicsTelemetryData.FocusDirtyChunks;
      sample.baseline_keep_margin = URuntimeTuning::Get().KeepPrefetchMargin;
      sample.visual_rd = effectiveRenderDistance;
      sample.baseline_visual_rd = rd_base;
      sample.relight_fifo_n = world.PhysicsTelemetryData.RelightFifoN;
      sample.relight_completed_n =
          static_cast<int>(world.GetRelightCompletedSize());
      sample.unfinished_visual = world.PhysicsTelemetryData.UnfinishedVisual;
      sample.ingress_debt_level = world.PhysicsTelemetryData.IngressDebtLevel;
      sample.miss_horiz = world.PhysicsTelemetryData.MissHoriz;
      // Share the low-rate process memory cache (every ~30 frames) so
      // streaming avoids per-tick OS queries without depending on App perf
      // diagnostics.
      const ProcessMemorySample processMemory =
          UProcessMemorySampler::SampleIfDue(StreamingFrameCounter, 30);
      sample.private_mb = processMemory.PrivateMb;
      MemoryBudgetDecision decision;
      MemoryBudget.MaybeEvaluate(StreamingFrameCounter, sample,
                                 URuntimeTuning::Get(), decision);
      LastMemoryDecision = decision;
      world.PhysicsTelemetryData.MemoryPressure = decision.memory_pressure;
      int keep_margin_apply = decision.keep_margin;
      // Every frame (not only MemoryBudget eval @20f): while Adaptive is below
      // altitude base, never run Keep Green+1 — stale LastDecision otherwise
      // left margin=3 → keep_cols=225 at Visual=4 (AF v1/v2).
      if (FogAndRd_.IsAdaptiveBelowBase(rd_base))
      {
        keep_margin_apply =
            std::min(keep_margin_apply, sample.baseline_keep_margin);
      }
      Streamer->SetKeepPrefetchMargin(keep_margin_apply);
      if (!decision.allow_keep_prewarm)
      {
        Streamer->SetMaxKeepPrefetchOpsPerFrame(0);
      }
      // MemoryBudget may shrink mesh RD under pressure; never expand it
      // (Green keep-only — Apply expand fought Adaptive, thrash 4↔5).
      if (decision.max_effective_rd < effectiveRenderDistance)
      {
        ++world.PhysicsTelemetryData.KeepRingShrinkN;
        effectiveRenderDistance = decision.max_effective_rd;
        FogAndRd_.ClampAdaptiveAfterMemoryShrink(effectiveRenderDistance);
      }
      if (decision.emergency_cancel_outside)
      {
        // A hard memory decision can persist for many frames. Mesh admission
        // still requires RD+1, so cancelling at visual RD every frame retires
        // those first builds before they can publish. Use the same current
        // focus as admission, including on the frame crossing a chunk edge.
        meshService.CancelInFlightOutsideHorizontalRadius(
            focus_horiz, world.GetStreamingFocusRadius(), /*keep_horiz_lease=*/1);
      }
      // TD-ARCH-009: soft-cap Dirty/Pending under MemoryBudget pressure.
      // The enter lit pass reconciles its own pending coverage.
      if (!world.IsEnterFovLitPassActive() && sample.dirty_chunks > 400 &&
          sample.pending_light_focus > 8 &&
          ShouldTrimPendingLightUnderHoles(sample.visual_holes > 0,
                                           sample.unfinished_visual,
                                           sample.pending_light_focus))
      {
        const int soft =
            std::max(16, URuntimeTuning::Get().PendingLightSoftCap);
        world.PhysicsTelemetryData.PendingLightTrimMemoryN +=
            world.ReconcilePendingLightUnderPressure(soft);
      }
      // Free-list size tracks Keep footprint (MaxResidentChunks caps pool).
      {
        const auto &tune = URuntimeTuning::Get();
        const int keep_r =
            Streamer->GetVisualRenderDistance() + decision.keep_margin;
        const int diam = 2 * std::max(0, keep_r) + 1;
        const int max_h = world.GetProceduralSettings().MaxHeight;
        const int height_cy =
            std::max(1, (std::max(1, max_h) - 1) / CHUNK_SIZE + 1);
        const int footprint = diam * diam * height_cy;
        int free_cap = std::max(64, footprint / 4);
        if (tune.MaxResidentChunks > 0)
        {
          free_cap = std::min(free_cap, tune.MaxResidentChunks);
        }
        else
        {
          free_cap = std::min(free_cap, 512);
        }
        world.GetBlockWorld().GetChunkManager().SetMaxFreeListChunks(
            static_cast<size_t>(free_cap));
      }
      // Stepped Completed-slot expand when overflow discard rises under RAM
      // headroom (CompletedExpandEnabled). At most once per ~90 frames.
      {
        auto &tune = URuntimeTuning::Get();
        const uint64_t mesh_disc =
            meshService.GetMeshCompletedDiscardedOverflow();
        const uint64_t relight_disc =
            world.GetRelightCompletedDiscardedOverflow();
        const uint64_t mesh_delta = mesh_disc >= LastMeshCompletedDiscarded
                                        ? mesh_disc - LastMeshCompletedDiscarded
                                        : 0;
        const uint64_t relight_delta =
            relight_disc >= LastRelightCompletedDiscarded
                ? relight_disc - LastRelightCompletedDiscarded
                : 0;
        constexpr int kExpandCooldownFrames = 90;
        constexpr uint64_t kDiscardDeltaThreshold = 4;
        constexpr size_t kHardMaxSlots = 128;
        const bool expand_ok =
            tune.CompletedExpandEnabled &&
            sample.private_mb < static_cast<double>(tune.MemoryExpandKeepMb) &&
            decision.memory_pressure == 0 && sample.stream_pressure <= 1 &&
            StreamingFrameCounter - LastCompletedExpandFrame >=
                kExpandCooldownFrames;
        if (expand_ok && mesh_delta >= kDiscardDeltaThreshold)
        {
          size_t cap = meshService.GetMeshCompletedCapacity();
          if (cap == 0)
          {
            cap = 24;
          }
          const size_t next =
              (std::min)(kHardMaxSlots, (std::max)(cap + 1, (cap * 3) / 2));
          if (next > cap)
          {
            resize_completed([&] { meshService.SetMeshCompletedCapacity(next); });
            if (meshService.GetMeshCompletedCapacity() == next)
            {
              ++tune.BufferExpandEvents;
              LastCompletedExpandFrame = StreamingFrameCounter;
            }
          }
        }
        if (expand_ok && relight_delta >= kDiscardDeltaThreshold)
        {
          size_t cap = world.GetRelightCompletedCapacity();
          if (cap == 0)
          {
            cap = 32;
          }
          const size_t next =
              (std::min)(UAsyncRelightBuilder::kMaxCompletedSlots,
                         (std::max)(cap + 1, (cap * 3) / 2));
          if (next > cap)
          {
            resize_completed([&] { world.SetRelightCompletedCapacity(next); });
            if (world.GetRelightCompletedCapacity() == next)
            {
              ++tune.BufferExpandEvents;
              LastCompletedExpandFrame = StreamingFrameCounter;
            }
          }
        }
        LastMeshCompletedDiscarded = mesh_disc;
        LastRelightCompletedDiscarded = relight_disc;
      }
    }
    Streamer->SetRenderDistance(effectiveRenderDistance);
    // Draw at visual RD. Mesh work also covers the adjacent preload ring.
    meshService.SetRenderDistanceChunks(Streamer->GetVisualRenderDistance());

    // Fog-only RD pull-in and asymmetric presentation smoothing (FogAndRd_).
    {
      const URuntimeTuning &fog_tune = URuntimeTuning::Get();
      const auto &phys = world.PhysicsTelemetryData;
      const int sea = world.GetProceduralSettings().SeaLevel;
      const glm::ivec3 camera_block = glm::ivec3(glm::floor(eye));
      FogPullInInput fog_in{};
      fog_in.FogPullInEnabled = render.FogPullInEnabled;
      fog_in.FogWaterUnfinishedBoost = render.FogWaterUnfinishedBoost;
      fog_in.EffectiveRenderDistance = effectiveRenderDistance;
      fog_in.DistanceFogEndMarginBlocks = render.DistanceFogEndMarginBlocks;
      fog_in.BaseFogStartRatio = effectiveFogStartRatio;
      fog_in.FogWaterStartRatioCap = render.FogWaterStartRatioCap;
      fog_in.FogRdMin = render.FogRdMin;
      fog_in.FogPullInShrinkSec = static_cast<double>(fog_tune.FogPullInShrinkSec);
      fog_in.FogPullInSevereWallMs =
          static_cast<double>(fog_tune.FogPullInSevereWallMs);
      fog_in.WallMs = world.GetWallFrameDelta() * 1000.0;
      fog_in.FocusMissingMesh = phys.FocusMissingMesh;
      fog_in.MissHoriz = phys.MissHoriz;
      fog_in.FocusUnfinishedAhead = phys.FocusUnfinishedAhead;
      fog_in.NearMeshRepairPressure = phys.NearMeshRepairPressure;
      fog_in.VisibleBlackFullyDarkStalledN = phys.VisibleBlackFullyDarkStalledN;
      fog_in.VisibleBlackFocusN = phys.VisibleBlackFocusN;
      fog_in.PendingGpuAppliesN = phys.PendingGpuAppliesN;
      fog_in.StreamPressure = phys.StreamPressure;
      fog_in.NearWaterContext = eye.y < static_cast<float>(sea) + 12.0f ||
                                world.HasNearbyFluidSurface(camera_block, 24);
      const FogPullInOutput fog_out =
          FogAndRd_.UpdateFogPullIn(fog_in, std::chrono::steady_clock::now());
      if (render.FogPullInEnabled)
      {
        world.PhysicsTelemetryData.FogLatchFocusMissingMesh =
            phys.FocusMissingMesh;
        world.PhysicsTelemetryData.FogLatchMissHoriz = phys.MissHoriz;
        world.PhysicsTelemetryData.FogLatchUnfinishedAhead =
            phys.FocusUnfinishedAhead;
        world.PhysicsTelemetryData.FogLatchVisibleBlackFullyDarkStalled =
            phys.VisibleBlackFullyDarkStalledN;
        world.PhysicsTelemetryData.FogLatchVisibleBlackFocus =
            phys.VisibleBlackFocusN;
        world.PhysicsTelemetryData.FogLatchNow = fog_out.HoleDebtNow ? 1 : 0;
        world.PhysicsTelemetryData.FogClearConditions =
            fog_out.ClearConditions ? 1 : 0;
        world.PhysicsTelemetryData.FogDebtQuietMs = fog_out.DebtQuietMs;
        world.PhysicsTelemetryData.FogHoleHoldFrames = fog_out.HoleHoldFrames;
        world.PhysicsTelemetryData.FogHoleDebt = fog_out.HoleDebt ? 1 : 0;
      }
      else
      {
        world.PhysicsTelemetryData.FogHoleDebt = 0;
      }
      world.SetEffectiveFogRenderDistance(fog_out.FogRd);
      world.SetEffectiveFogEndMarginBlocks(fog_out.FogMargin);
      world.SetNearWaterUnfinishedFog(fog_out.NearWaterUnfinished);
      effectiveFogStartRatio = fog_out.FogStartRatio;
      world.SetPresentedFogRange(fog_out.PresentedStartBlocks,
                                 fog_out.PresentedHorizonBlocks);
      world.PhysicsTelemetryData.FogPullInRd = fog_out.FogRd;
      world.PhysicsTelemetryData.FogPullInMargin = fog_out.FogMargin;
      world.PhysicsTelemetryData.FogPullInStartRatio = fog_out.FogStartRatio;
      world.PhysicsTelemetryData.FogPresentedStartBlocks =
          fog_out.PresentedStartBlocks;
      world.PhysicsTelemetryData.FogPresentedHorizonBlocks =
          fog_out.PresentedHorizonBlocks;
    }

    const size_t dirty_for_unload = meshService.GetDirtyCount();
    int unload_ops = world.MaxUnloadOpsPerFrame;
    // Legacy unload modes still suppress full scans under movement, dirty, or
    // hitch pressure; U-D uses an early cursor pass and one operation instead.
    // Era21: dirty>64 (same Adaptive RD shrink trigger) — dirty≈100 plateau
    // with FogPullIn VisualRD=1 let brief wall dips unload Keep while
    // near_mesh_backlog blocked reload (land opaque_idle_churn≈1300 / chunks
    // 1149→124). Era20 survived the same telem by luck of unload timing.
    const bool unload_stop_skip =
        unload_mode >= kUnloadAmortizeUC &&
        ShouldSkipUnloadOnStopFrame(moving_for_unload, frame_ms,
                                    UFrameDeadline::Get().Exhausted(),
                                    static_cast<int>(dirty_for_unload));
    const bool unload_during_movement =
        unload_mode >= kUnloadAmortizeUD && moving_for_unload;
    if (unload_during_movement)
    {
      // Keep one bounded cursor/save unit progressing as the camera advances.
      // The old hitch/dirty gates suppressed all far-side cleanup for the
      // entire no-teleport flight, growing the resident world without bound.
      unload_ops = std::min(unload_ops, 1);
    }
    else if (moving_for_unload || frame_ms > 16.0 || dirty_for_unload > 64 ||
             unload_stop_skip)
    {
      unload_ops = 0;
    }
    Streamer->SetEffectiveUnloadOpsPerFrame(unload_ops);

    // NearLoadRadius / MaxLoadOps must be set BEFORE Update — previously they
    // were applied only for Prefetch, so the load loop always saw TickAsync's
    // underfeet clamp (often 2) and stream_loads stayed ~0 while flying.
    const int focus_radius = world.GetStreamingFocusRadius();
    const size_t dirty = meshService.GetDirtyCount();
    const int gen_backlog_total =
        ChunkScheduler ? ChunkScheduler->GetGenBacklogTotal() : 0;
    const int mesh_async = meshService.GetAsyncInFlightCount();
    // R4.2: attribute HasMissing walks on the UpdateStreaming hot path.
    const auto has_missing_t0 = std::chrono::high_resolution_clock::now();
    const bool near_mesh_backlog =
        meshService.HasDirtyWithinHorizontalRadius(focus_horiz, focus_radius) ||
        meshService.HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), feet_chunk, focus_radius);
    const bool visual_holes =
        meshService.HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), feet_chunk, focus_radius);
    const glm::ivec3 camera_ground(focus_horiz.x, 0, focus_horiz.z);
    const bool incomplete_camera_column = [&]() -> bool
    {
      bool complete = false;
      if (Streamer)
      {
        complete = Streamer->IsTerrainChunkCompleteCached(camera_ground);
      }
      else
      {
        complete = IsTerrainChunkComplete(
            world.GetBlockWorld(), camera_ground, procedural.MaxHeight,
            kNoTerrainChunkSlice, procedural.MinHeight);
      }
      LastCameraTerrainCompleteGround = camera_ground;
      LastCameraTerrainComplete = complete;
      LastCameraTerrainCompleteFrame = StreamingFrameCounter;
      return !complete;
    }();
    // ColPipe: feet column only (r=0 mesh + feet pending). Neighbor r=1 must
    // not latch underfeet_need (manual 205129 need=1 forever on cold enter).
    const bool missing_feet_mesh =
        meshService.HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), feet_chunk, /*radius=*/0);
    world.PhysicsTelemetryData.PrepRefreshHasMissingMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - has_missing_t0)
            .count();
    const bool pending_feet = world.IsPendingLightBeforeMesh(
        glm::ivec2(focus_horiz.x, focus_horiz.z));
    const bool underfeet_need = FeetColumnUnderfeetNeed(
        incomplete_camera_column, missing_feet_mesh, pending_feet);
    const KeepPrewarmGate keep_gate = EvaluateKeepPrewarmGate(
        frame_ms, gen_backlog_total, mesh_async, dirty, near_mesh_backlog);
    const bool near_focus_holes =
        visual_holes ||
        world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius);
    const bool moving_fast =
        lastMovementSpeed >= procedural.MovementSpeedBoostThreshold;
    const bool moving_any =
        lastMovementSpeed >= procedural.MovementPrefetchThreshold;
    // Caps from previous TickAsync (hysteresis evaluated once per frame there).
    const StreamingPressureCaps &pressure = LastPressureCaps;
    if (Streamer)
    {
      const int void_n_load = world.PhysicsTelemetryData.DarkFaceVoidNearN;
      const int vb_n_load = world.PhysicsTelemetryData.VisibleBlackFocusN;
      const bool miss_load = world.PhysicsTelemetryData.FocusMissingMesh != 0;
      const int async_q_load = world.PhysicsTelemetryData.StreamAsyncQueued;
      const int absent_load = (moving_fast || moving_any)
                                  ? world.PhysicsTelemetryData.ColumnAbsentInRdN
                                  : 0;
      const bool frontier_moving =
          (moving_fast || moving_any) &&
          IsFrontierPressure(gen_backlog_total, async_q_load, miss_load,
                             void_n_load, 200, vb_n_load, absent_load);
      Streamer->SetFrontierLoadAhead(frontier_moving);
      if (moving_fast || moving_any)
      {
        // Moving used to force NearLoadRadius=-1 (full VisualRD scan). On hole
        // frames that alone was ~150ms streamer_update (CB spike_holes).
        // Audit P3: west-sea rim — underfeet/holes clamp must not leave
        // LitDrawable ring (R=4) unscanned when near water / unfinished.
        // Rim ahead P1/P2: couple NearLoad to FM starve; cruise ceiling vs -1.
        const int sea_lvl = world.GetProceduralSettings().SeaLevel;
        const glm::ivec3 eye_block = glm::ivec3(glm::floor(eye));
        const bool near_water_load =
            eye.y < static_cast<float>(sea_lvl) + 12.0f ||
            world.HasNearbyFluidSurface(eye_block, 24);
        const bool rim_debt =
            world.PhysicsTelemetryData.PostLoadRingNotReady > 0 ||
            world.PhysicsTelemetryData.UnfinishedVisual > 0 ||
            world.PhysicsTelemetryData.ColumnLoadedNoMeshN > 0;
        const bool rim_hole_load =
            world.PhysicsTelemetryData.RimHolePressure > 0;
        const int lit_floor = kVisualStageLitDrawableHoriz;
        const int miss_h_load = world.PhysicsTelemetryData.MissHoriz;
        const int dirty_fm_load = world.PhysicsTelemetryData.DirtyFmN;
        const int schedule_ok_load =
            world.PhysicsTelemetryData.MeshDirtyScheduleOkN;
        const int adm_mode = world.PhysicsTelemetryData.MeshAdmissionMode;
        const bool hole_drain_or_deep =
            adm_mode == static_cast<int>(MeshWorkAdmission::Mode::HoleDrain) ||
            adm_mode == static_cast<int>(MeshWorkAdmission::Mode::DeepBacklog);
        const int fm_floor_load =
            RimIngressFmScheduleFloor(true, miss_h_load, dirty_fm_load);
        const bool defer_prefetch_fm = ShouldDeferPrefetchAheadForFmStarve(
            hole_drain_or_deep, miss_h_load, dirty_fm_load, schedule_ok_load,
            fm_floor_load);
        const bool clamp_lit_debt = ShouldClampIngressForLitConvergenceDebt(
            hole_drain_or_deep, miss_h_load, dirty_fm_load, schedule_ok_load,
            world.PhysicsTelemetryData.RelightFifoN, fm_floor_load);
        if (underfeet_need)
        {
          int clamped = 2;
          if (near_water_load || rim_debt)
          {
            clamped = std::max(clamped, lit_floor);
          }
          Streamer->SetNearLoadRadius(FrontierNearLoadRadius(
              frontier_moving, true, clamped, focus_radius));
        }
        else if (visual_holes || frame_ms > kBadFrameMs)
        {
          int clamped = std::min(focus_radius, 3);
          if (near_water_load || rim_debt)
          {
            clamped = std::max(clamped, lit_floor);
          }
          Streamer->SetNearLoadRadius(FrontierNearLoadRadius(
              frontier_moving, true, clamped, focus_radius));
        }
        else if ((defer_prefetch_fm || clamp_lit_debt) &&
                 (near_water_load || rim_debt || rim_hole_load ||
                  clamp_lit_debt))
        {
          Streamer->SetNearLoadRadius(FrontierNearLoadRadius(
              frontier_moving, true, lit_floor, focus_radius));
        }
        else
        {
          const int cruise_near = CruiseNearLoadRadiusCeiling(
              Streamer->GetVisualRenderDistance(), focus_radius, lit_floor);
          Streamer->SetNearLoadRadius(cruise_near);
        }
        // Hitch / Yellow+: keep fill alive but drop boost so load+mesh do not
        // stack. Red also clamps MaxLoadOps via pressure caps below.
        int load_ops = world.MaxLoadOpsPerFrame;
        if (frame_ms <= 20.0 && moving_fast && pressure.allow_fly_load_boost &&
            !visual_holes && !underfeet_need && !clamp_lit_debt)
        {
          load_ops = procedural.MaxLoadOpsPerFrameBoost;
        }
        // Era51: mesh-only holes must not throttle column load — holes are
        // emerge debt; load_ops=2 with stream_loads=0 was a deadlock.
        if ((underfeet_need && !incomplete_camera_column) ||
            frame_ms > kBadFrameMs)
        {
          load_ops = std::min(load_ops, 2);
        }
        // Era25 I-F5: under frontier_pressure moving, keep NearLoad floor ≥3
        // (UE load-ahead — do not clamp to underfeet-only).
        load_ops = FrontierNearLoadOpsFloor(frontier_moving, true, load_ops);
        // R08-lite: after frontier floor, cap under lit debt (underfeet KEEP).
        load_ops = CapStreamerLoadOpsForLitConvergenceDebt(
            load_ops, clamp_lit_debt,
            underfeet_need || incomplete_camera_column);
        load_ops = ApplyPressureCap(load_ops, pressure.max_load_ops_cap);
        Streamer->SetMaxLoadOpsPerFrame(std::max(1, load_ops));
      }
      else if (underfeet_need)
      {
        Streamer->SetNearLoadRadius(StoppedUnderfeetNearLoadRadius(
            world.PhysicsTelemetryData.FocusMissingMesh > 0,
            world.PhysicsTelemetryData.MissHoriz, focus_radius));
        Streamer->SetMaxLoadOpsPerFrame(ApplyPressureCap(
            world.MaxLoadOpsPerFrame, pressure.max_load_ops_cap));
      }
      else if (pressure.focus_pressure_mode)
      {
        Streamer->SetNearLoadRadius(focus_radius);
        Streamer->SetMaxLoadOpsPerFrame(ApplyPressureCap(
            world.MaxLoadOpsPerFrame, pressure.max_load_ops_cap));
      }
      else
      {
        Streamer->SetNearLoadRadius(-1);
        Streamer->SetMaxLoadOpsPerFrame(ApplyPressureCap(
            world.MaxLoadOpsPerFrame, pressure.max_load_ops_cap));
      }
    }
    {
      const auto update_t0 = std::chrono::high_resolution_clock::now();
      world.PhysicsTelemetryData.UpdateStreamingPreCoreMs =
          std::chrono::duration<double, std::milli>(update_t0 -
                                                    update_pre_core_t0)
              .count();
      // Data/light dependencies remain consumer requirements after startup.
      // Admit them through the ordinary bounded IO/generation path.
      world.MaintainRequiredWorldInputs(4, 32);
      Streamer->Update(WorldPosToBlock(eye), eye, cap);
      if (ChunkScheduler)
      {
        // Requests which were once near the moving focus can otherwise remain
        // in the generation queue after leaving the keep ring, eventually
        // generating terrain far behind the camera and adding first-mesh work.
        ChunkScheduler->CancelPendingOutsideRadius(
            focus_horiz, Streamer->GetAsyncRequestRetentionRadius(focus_horiz));
      }
      if (world.Persistence)
      {
        world.Persistence->CancelAsyncTerrainColumnLoadsOutsideRadius(
            world, focus_horiz,
            Streamer->GetAsyncRequestRetentionRadius(focus_horiz));
      }
      update_post_core_t0 = std::chrono::high_resolution_clock::now();
      world.PhysicsTelemetryData.StreamerUpdateMs +=
          std::chrono::duration<double, std::milli>(update_post_core_t0 -
                                                    update_t0)
              .count();
      update_core_ran = true;
    }
    // SoT 210431: unload timed separately from load core (FrameDeadline).
    {
      const auto unload_t0 = std::chrono::high_resolution_clock::now();
      if (!unload_pass_early)
      {
        Streamer->UnloadPass(WorldPosToBlock(eye), eye, cap);
      }
      if (unload_mode >= kUnloadAmortizeUD && !moving_for_unload &&
          frame_ms <= 12.0 && !UFrameDeadline::Get().Exhausted())
      {
        Streamer->DrainDeferredUnloadSaves(
            WorldPosToBlock(eye), eye, cap,
            std::max(1, world.MaxUnloadOpsPerFrame));
      }
      world.PhysicsTelemetryData.StreamerUnloadMs +=
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - unload_t0)
              .count();
    }

    const auto prefetch_t0 = std::chrono::high_resolution_clock::now();
    int prefetch_visual_ops = 0;
    // Prefetch at cruise speed, but skip when hitch'd, holes, or pressure≠allow
    // — Update still loads; deep ahead would only pile GenQ/Dirty (CB stream
    // spikes). Era25 I-F5: under frontier_pressure keep view-forward
    // PrefetchAhead even with holes (budgeted; still gated by calm wall ≤20ms —
    // no hitch Capture).
    const bool frontier_prefetch =
        Streamer &&
        IsFrontierPressure(gen_backlog_total,
                           world.PhysicsTelemetryData.StreamAsyncQueued,
                           world.PhysicsTelemetryData.FocusMissingMesh != 0,
                           world.PhysicsTelemetryData.DarkFaceVoidNearN, 200,
                           world.PhysicsTelemetryData.VisibleBlackFocusN,
                           (moving_fast || moving_any)
                               ? world.PhysicsTelemetryData.ColumnAbsentInRdN
                               : 0);
    // R4.3: only exact ShedFar sheds prefetch; ShedRim (protect) may keep
    // ahead.
    const bool ingress_debt_prefetch_ok =
        world.PhysicsTelemetryData.IngressDebtLevel !=
        static_cast<int>(IngressDebtLevel::ShedFar);
    // Rim ahead P1: defer PrefetchAhead while rim FM consumer is starved.
    const int miss_h_pf = world.PhysicsTelemetryData.MissHoriz;
    const int dirty_fm_pf = world.PhysicsTelemetryData.DirtyFmN;
    const int schedule_ok_pf = world.PhysicsTelemetryData.MeshDirtyScheduleOkN;
    const int adm_mode_pf = world.PhysicsTelemetryData.MeshAdmissionMode;
    const bool hole_drain_or_deep_pf =
        adm_mode_pf == static_cast<int>(MeshWorkAdmission::Mode::HoleDrain) ||
        adm_mode_pf == static_cast<int>(MeshWorkAdmission::Mode::DeepBacklog);
    const int fm_floor_pf = RimIngressFmScheduleFloor(moving_fast || moving_any,
                                                      miss_h_pf, dirty_fm_pf);
    const bool defer_prefetch_fm = ShouldDeferPrefetchAheadForFmStarve(
        hole_drain_or_deep_pf, miss_h_pf, dirty_fm_pf, schedule_ok_pf,
        fm_floor_pf);
    const bool clamp_lit_debt_pf = ShouldClampIngressForLitConvergenceDebt(
        hole_drain_or_deep_pf, miss_h_pf, dirty_fm_pf, schedule_ok_pf,
        world.PhysicsTelemetryData.RelightFifoN, fm_floor_pf);
    Streamer->SetShedPrefetchLateral(ShouldShedPrefetchLateralForLitDebt(
        clamp_lit_debt_pf, defer_prefetch_fm));
    if (frame_ms <= 20.0 && pressure.allow_prefetch &&
        ingress_debt_prefetch_ok && !defer_prefetch_fm &&
        (((!visual_holes && !underfeet_need) || frontier_prefetch)))
    {
      Streamer->PrefetchAhead(feet_chunk, forward, lastMovementSpeed,
                              procedural.MovementPrefetchThreshold,
                              &prefetch_visual_ops);
    }
    Streamer->SetShedPrefetchLateral(false);
    world.PhysicsTelemetryData.StreamerPrefetchAheadMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - prefetch_t0)
            .count();
    int prefetch_keep_ops = 0;
    // Idle in a hole pocket: keep-shell used to wait until holes cleared, so
    // standing at 100 FPS never requested the missing ring.
    const int keep_mode = URuntimeTuning::Get().KeepShellAmortizeMode;
    const bool idle_underwater =
        !moving_fast && eye.y < static_cast<float>(procedural.SeaLevel) + 2.0f;
    const bool keep_skip =
        ShouldSkipKeepShell(UFrameDeadline::Get().Exhausted(), frame_ms,
                            idle_underwater, keep_mode);
    const auto keep_t0 = std::chrono::high_resolution_clock::now();
    if (!keep_skip && keep_gate.allow &&
        ((!near_focus_holes && !underfeet_need) ||
         (!moving_fast && frame_ms <= 16.0 && near_focus_holes)))
    {
      const int keep_budget = std::min(
          keep_gate.max_ops, URuntimeTuning::Get().MaxKeepPrefetchOpsPerFrame);
      const int idle_hole_budget = (near_focus_holes && frame_ms <= 16.0)
                                       ? std::max(keep_budget, 2)
                                       : keep_budget;
      Streamer->PrefetchKeepShell(feet_chunk, idle_hole_budget,
                                  &prefetch_keep_ops);
    }
    world.PhysicsTelemetryData.StreamerKeepShellMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - keep_t0)
            .count();
    const auto spawn_catch_up_t0 = std::chrono::high_resolution_clock::now();
    const bool spawn_catch_up = world.NeedsSpawnRingCatchUp();
    world.PhysicsTelemetryData.SpawnCatchUpProbeMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - spawn_catch_up_t0)
            .count();
    const bool underfeet_miss_sla =
        world.PhysicsTelemetryData.FocusMissingMesh != 0 &&
        world.PhysicsTelemetryData.MissHoriz <= 1;
    // Phase 5.6.1 / 5.7.3 / 5.7R: sample vis debt + clear PresentableCatchUp;
    // hinterland diagnose on cadence; Mark budget 4 under latch while debt>0
    // (skip Mark under cruise latch — catch-up on stop/idle only).
    {
      auto &pt = world.GetPhysicsTelemetryMutable();
      // CountEnterVisibilityDebt is needed to release the enter-settle latch,
      // not as a cruise-time readiness oracle. Its R=4 scan was unbudgeted and
      // could coincide with the catch-up scan at a chunk boundary.
      int &vis_debt_cd = RuntimeState_.VisDebtCd;
      int &cached_vis_debt = RuntimeState_.CachedVisDebt;
      const bool need_visibility_debt =
          world.IsEnterSessionActive() ||
          world.GetEnterGameMeshBurstFrames() > 0 ||
          pt.EnterSettleSoftForceWithDebt != 0;
      if (need_visibility_debt && --vis_debt_cd <= 0)
      {
        const auto vis_debt_t0 = std::chrono::high_resolution_clock::now();
        cached_vis_debt = world.CountEnterVisibilityDebt();
        pt.VisibilityDebtProbeMs =
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - vis_debt_t0)
                .count();
        vis_debt_cd = moving_fast ? 4 : 1;
      }
      else if (!need_visibility_debt)
      {
        vis_debt_cd = 0;
        cached_vis_debt = 0;
      }
      const int vis_debt = need_visibility_debt ? cached_vis_debt : 0;
      pt.VisibilityDebt = vis_debt;
      pt.VisibilityDebtSampleValid = need_visibility_debt ? 1 : 0;
      // The old R=8 hinterland scan was telemetry-only and walked up to 289
      // columns on the game thread. Leave the sample invalid; the bounded
      // focus-ring readiness counters remain available for cruise diagnosis.
      pt.VisibilityDebtHinterland = 0;
      pt.VisibilityDebtHinterlandSampleValid = 0;
      if (pt.EnterSettleSoftForceWithDebt != 0 &&
          EnterPresentableCatchUpClear(
              pt.SoftDeferOwnedNoGpuN, pt.SoftDeferEmptyStuckN, vis_debt,
              world.CountPostLoadRingNotReady(), pt.FocusMissingMesh,
              // Phase 5.7R4: honest underfeet only (no FocusMissingMesh==0 OR).
              world.IsEnterUnderfeetPresentReady()))
      {
        pt.EnterSettleSoftForceWithDebt = 0;
      }
    }
    const bool latch_debt =
        world.GetPhysicsTelemetry().EnterSettleSoftForceWithDebt != 0 &&
        world.GetPhysicsTelemetry().VisibilityDebt > 0;
    // Phase 5.7R2: latch Mark underfeet while cruise; full budget on stop.
    const bool latch_mark_stand = latch_debt && !moving_fast;
    const bool latch_mark_underfeet =
        latch_debt && moving_fast && underfeet_miss_sla;
    if (!world.IsEnterSessionActive() &&
        (world.GetEnterGameMeshBurstFrames() > 0 || spawn_catch_up ||
         latch_mark_stand || latch_mark_underfeet) &&
        ShouldRunSpawnRingCatchUpHeal(
            spawn_catch_up || latch_mark_stand || latch_mark_underfeet,
            moving_fast, underfeet_miss_sla, world.IsEnterSessionActive()))
    {
      const int dirty_n =
          static_cast<int>(world.GetMeshService().GetDirtyCount());
      if (latch_mark_underfeet)
      {
        world.MarkSpawnRingUnfinishedDirty(/*max_marks=*/2, /*max_horiz=*/1);
      }
      else
      {
        const int mark_budget =
            latch_mark_stand
                ? 4
                : (dirty_n > 48 ? 2
                                : (spawn_catch_up ? (moving_fast ? 6 : 8) : 4));
        world.MarkSpawnRingUnfinishedDirty(mark_budget);
      }
      if (ShouldBurstHealPinnedMiss(
              world.PhysicsTelemetryData.FocusMissingMesh != 0,
              world.PhysicsTelemetryData.MissHoriz,
              world.GetEnterGameMeshBurstFrames() > 0, spawn_catch_up))
      {
        const glm::ivec3 pin(world.PhysicsTelemetryData.MissCx,
                             world.PhysicsTelemetryData.MissCy,
                             world.PhysicsTelemetryData.MissCz);
        world.HealPinnedMissSlice(pin);
      }
    }
    world.PhysicsTelemetryData.IdlePrefetchMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - prefetch_t0)
            .count();
    post_core_telemetry_t0 = std::chrono::high_resolution_clock::now();
    world.PhysicsTelemetryData.PrefetchVisualOps = prefetch_visual_ops;
    world.PhysicsTelemetryData.PrefetchKeepOps = prefetch_keep_ops;
    world.PhysicsTelemetryData.GenBacklogTotal = gen_backlog_total;
    world.PhysicsTelemetryData.VisualCols =
        (2 * Streamer->GetVisualRenderDistance() + 1) *
        (2 * Streamer->GetVisualRenderDistance() + 1);
    world.PhysicsTelemetryData.KeepCols =
        (2 * Streamer->GetKeepRenderDistance() + 1) *
        (2 * Streamer->GetKeepRenderDistance() + 1);
    if (const StreamingFrameStats *st = &Streamer->GetLastFrameStats())
    {
      world.PhysicsTelemetryData.StreamLoads = st->loadsThisFrame;
      world.PhysicsTelemetryData.StreamAsyncQueued = st->asyncQueuedThisFrame;
      world.PhysicsTelemetryData.StreamUnloads = st->unloadsThisFrame;
      world.PhysicsTelemetryData.StreamSaves = st->savesThisFrame;
      world.PhysicsTelemetryData.StreamUnloadCandidates =
          st->unloadCandidatesThisFrame;
      world.PhysicsTelemetryData.StreamUnloadVetoes = st->unloadVetoesThisFrame;
      world.PhysicsTelemetryData.StreamUnloadActiveWorkInvalidated =
          st->unloadActiveWorkInvalidatedThisFrame;
      // R4.6.2: sync+async ingress honesty (loads=0 alone ≠ idle).
      world.PhysicsTelemetryData.StreamIngressOps =
          st->loadsThisFrame + st->asyncQueuedThisFrame;
      world.PhysicsTelemetryData.StreamDiskCompleteN =
          st->diskCompleteThisFrame;
      world.PhysicsTelemetryData.StreamRingBlocked = st->ringGateBlocked;
      world.PhysicsTelemetryData.StreamNearSkipped = st->nearLoadSkipped;
      world.PhysicsTelemetryData.StreamLoadCandidates = st->loadCandidates;
      world.PhysicsTelemetryData.ColumnAbsentInRdN = st->loadCandidates;
    }
    world.PhysicsTelemetryData.AllowProcFill =
        world.AllowProceduralFill ? 1 : 0;
    world.PhysicsTelemetryData.ColumnLoadedNoMeshN =
        world.PhysicsTelemetryData.FocusNotRenderReady;
    if (ChunkScheduler)
    {
      world.PhysicsTelemetryData.StreamGenCommitN =
          ChunkScheduler->GetLastCommitsThisFrame();
    }
    {
      const int void_n = world.PhysicsTelemetryData.DarkFaceVoidNearN;
      const int vb_n = world.PhysicsTelemetryData.VisibleBlackFocusN;
      const bool miss = world.PhysicsTelemetryData.FocusMissingMesh != 0;
      world.PhysicsTelemetryData.FrontierPressure =
          IsFrontierPressure(gen_backlog_total,
                             world.PhysicsTelemetryData.StreamAsyncQueued, miss,
                             void_n, 200, vb_n,
                             (moving_fast || moving_any)
                                 ? world.PhysicsTelemetryData.ColumnAbsentInRdN
                                 : 0)
              ? 1
              : 0;
    }
    world.PhysicsTelemetryData.PendingLightCount =
        static_cast<int>(world.GetPendingLightBeforeMeshCount());
    world.PhysicsTelemetryData.FocusChunkX = focus_horiz.x;
    world.PhysicsTelemetryData.FocusChunkZ = focus_horiz.z;
    {
      const glm::ivec3 fb = world.GetPreferredLoadFocusBlock();
      world.PhysicsTelemetryData.PlayerX = static_cast<float>(fb.x);
      world.PhysicsTelemetryData.PlayerY = static_cast<float>(fb.y);
      world.PhysicsTelemetryData.PlayerZ = static_cast<float>(fb.z);
    }
    world.PhysicsTelemetryData.UnderfeetNeed = underfeet_need ? 1 : 0;
    world.PhysicsTelemetryData.NearMeshRepairPressure = visual_holes ? 1 : 0;
    world.PhysicsTelemetryData.LightDebt =
        world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius) ? 1 : 0;
    RecordNearMeshCoverage(world, world.PhysicsTelemetryData, feet_chunk,
                           missing_feet_mesh && !incomplete_camera_column);
    world.PhysicsTelemetryData.PendingFocusCols =
        world.FormatPendingLightFocusColumns(focus_horiz, focus_radius, 12);
    // StreamPressure / PendingLightFocus already set in
    // RefreshStreamingPressure.
  }
  const auto record_focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int record_radius = GetColumnWorkRetentionRadius(world, record_focus);
  const bool trace_history = UWorld::IsColumnHistoryDiagnosticsEnabled();
  const auto before = trace_history ? world.GetTerrainRelightQueueSizes() : TerrainRelightQueueSizes{};
  const size_t records_before = trace_history ? world.ColumnRecords.Size() : 0;
  const size_t pending_before = trace_history ? world.GetPendingLightBeforeMeshCount() : 0;
  using HistoryClock = std::chrono::steady_clock;
  const auto retirement_start = trace_history ? HistoryClock::now() : HistoryClock::time_point{};
  const auto retirement = RetireUnownedColumnRecords(world, world.GetColumnFlowExecutor(), record_focus,
      record_radius, 32, /*limit_history=*/true);
  if (trace_history)
  {
    const auto elapsed = std::chrono::duration<double, std::milli>(HistoryClock::now() - retirement_start);
    std::ostringstream out;
    out << "event=retirement frame_epoch=" << world.GetStreamingFrameEpoch()
        << " enter_active=" << world.IsEnterSessionActive()
        << " movement_speed=" << world.GetLastMovementSpeed()
        << " focus_x=" << record_focus.x << " focus_z=" << record_focus.z
        << " records_before=" << records_before << " pending_before=" << pending_before
        << " deferred_before=" << before.deferred_columns << " markers_before=" << before.marker_columns
        << " deferred_limit=" << retirement.deferred_limit << " related_limit=" << retirement.related_limit
        << " records_visited=" << retirement.visited << " deferred_visited=" << retirement.deferred_visited
        << " retries_visited=" << retirement.retry_visited << " retries_retired=" << retirement.retry_retired
        << " markers_visited=" << retirement.marker_visited << " retirement_ms=" << elapsed.count()
        << world.FormatColumnHistoryWindow();
    CubatariumLogInfo("ColumnHistory", out.str());
  }
  const auto census_frame = world.GetStreamingFrameEpoch();
  const bool census_due = census_frame <= 1 || census_frame % 128 == 0;
  const bool log_relight_census = census_due && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_CENSUS");
  const char *memory_phase = nullptr;
  if (census_frame > 1 && !world.IsEnterSessionActive() &&
      IsEnvironmentFlagEnabled("CUBATARIUM_WORLD_MEMORY_PHASES"))
  {
    if (!LoggedActiveSaveMemory && world.Persistence->ReadIoAdmission().writes)
    {
      LoggedActiveSaveMemory = true;
      memory_phase = "streaming_active_save";
    }
    else if (census_due && world.GetLastMovementSpeed() > 0.01f)
      memory_phase = "streaming_motion";
  }
  if (memory_phase)
    LogWorldMemoryPhase(world, memory_phase, log_relight_census);
  else if (log_relight_census)
  {
    std::ostringstream out;
    AppendTerrainStorageCensus(world, record_focus, out);
    CubatariumLogInfo("RelightCensus", out.str());
  }
  world.ResetColumnHistoryWindows();
  if(ChunkScheduler)
    ChunkScheduler->RetireCommittedOutsideInterest(record_focus, record_radius,[&](glm::ivec3 ground) {
          return world.BlockWorld.GetChunkManager().HasResidentTerrainColumn(ground) ||
              world.Persistence->HasTerrainColumnMetadataOwner(ground) ||
              world.IsAsyncRelightColumnInFlight({ground.x,ground.z});
        },32);
  if (update_core_ran)
  {
    world.PhysicsTelemetryData.UpdateStreamingPostCoreTelemetryMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - post_core_telemetry_t0)
            .count();
    world.PhysicsTelemetryData.UpdateStreamingPostCoreMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - update_post_core_t0)
            .count();
  }
}

void UWorldStreaming::EnsureCollisionChunks(const glm::ivec3 &feetBlock,
                                            const glm::vec3 &forward)
{
  if (!Streamer || !StreamingEnabled)
  {
    return;
  }
  if (glm::length(forward) > 0.01f)
  {
    Streamer->SetViewForward(forward);
  }
  Streamer->EnsureCollisionChunks(feetBlock);
}

void UWorldStreaming::ResetFrameTiming()
{
  FrameStreamingGenMs = 0.0;
  FrameStreamingIoMs = 0.0;
}

const StreamingFrameStats *UWorldStreaming::GetLastFrameStats() const
{
  return Streamer ? &Streamer->GetLastFrameStats() : nullptr;
}

void UWorldStreaming::MarkPersistedColumnsFromWorld()
{
  if (Streamer)
  {
    Streamer->MarkPersistedColumnsFromWorld();
  }
}

void UWorldStreaming::ResetStreamerForWorldChange()
{
  NoteTerrainLifecycleTransition();
  RequiredLightInputs = RequiredLightScan{};
  if (Streamer)
  {
    Streamer->ResetForWorldChange();
  }
}

MemberCallbackStorageSnapshot UWorldStreaming::InspectStoredCallbacks(UWorld &world,bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorldStreaming*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::SchedulerDirty,ChunkScheduler?&ChunkScheduler->MarkDirty:nullptr,self.MakeStoredInitChunkScheduler0(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetEmptyMemberCallback(out,MemberCallbackCell::SchedulerColumnDirty,ChunkScheduler?&ChunkScheduler->ColumnMeshDirty:nullptr,known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Load,Streamer?&Streamer->OnLoadChunk:nullptr,self.MakeStoredInitStreamerCallbacks0(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Dirty,Streamer?&Streamer->OnMarkDirty:nullptr,self.MakeStoredInitStreamerCallbacks1(world),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Generate,Streamer?&Streamer->OnGenerateColumn:nullptr,self.MakeStoredInitStreamerCallbacks2(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Unload,Streamer?&Streamer->OnUnloadChunk:nullptr,self.MakeStoredInitStreamerCallbacks3(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::UnloadColumn,Streamer?&Streamer->OnUnloadColumn:nullptr,self.MakeStoredInitStreamerCallbacks4(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::AsyncRequest,Streamer?&Streamer->OnRequestAsyncChunk:nullptr,self.MakeStoredInitStreamerCallbacks5(world),3,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Committed,Streamer?&Streamer->OnIsChunkCommitted:nullptr,self.MakeStoredInitStreamerCallbacks6(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Pending,Streamer?&Streamer->OnIsColumnPending:nullptr,self.MakeStoredInitStreamerCallbacks7(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::PendingLight,Streamer?&Streamer->OnIsColumnPendingLight:nullptr,self.MakeStoredInitStreamerCallbacks8(world),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::DeferRelight,Streamer?&Streamer->OnSetLightingRelightDeferred:nullptr,self.MakeStoredInitStreamerCallbacks9(world),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::RelightColumn,Streamer?&Streamer->OnRelightTerrainColumn:nullptr,self.MakeStoredInitStreamerCallbacks10(world),2,reinterpret_cast<uintptr_t>(this),known);
  SetEmptyMemberCallback(out,MemberCallbackCell::Save,Streamer?&Streamer->OnSaveChunk:nullptr,known);
  return out;
}

} // namespace cutum
