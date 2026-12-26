#include "World/Streaming/MissProbeHold.h"
#include "World/Streaming/NearMeshGap.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/ColumnRetryProducerBound.h"
#include "World/Streaming/FastGenerationExitObservation.h"
#include "App/Platform/Log.h"
#include "App/Settings/RenderSettings.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Camera/Camera.h"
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
#include "World/Diagnostics/FramePerfMonitor.h"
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
#include "Core/Memory/WindowsProcessMemory.h"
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
        *populator, ChunkGenTokens, IsEnvironmentFlagEnabled("CUBATARIUM_WORLD_MEMORY_PHASES"));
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
constexpr int kRelightBacklogStuckWindowMs = 1500;
constexpr int kRelightBgClampCooldownMs = 400;
constexpr int kAdaptiveRdMin = 3;
constexpr double kAdaptiveRdHysteresisSec = 2.5;
// M587 still showed a 3<->4 fog-RD oscillation after the 0.9 s grace: the
// facing-miss samples on this route commonly clear briefly, then recur. Hold
// the pulled horizon until readiness has stayed clear long enough to avoid
// exposing those short gaps as a moving fog boundary.
constexpr double kFogDebtClearGraceSec = 4.0;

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

int gLastBgRelightBacklog = 0;
std::chrono::steady_clock::time_point gLastBgRelightBacklogTs{};
std::chrono::steady_clock::time_point gBgRelightClampUntil{};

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
    : EmergeCoordinator(std::make_unique<UChunkEmergeCoordinator>())
{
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
              auto &exec = GetColumnFlowExecutor();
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
              if (world.Persistence &&
                  ShouldDeferFarRelightEnqueueOnFifoPressure(
                      horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap,
                      fifo_frac))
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
              auto &exec = GetColumnFlowExecutor();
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
              if (seed.applied && world.IsColumnLitReady(ground))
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
            auto &exec = GetColumnFlowExecutor();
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

void UWorldStreaming::QueueLoadedTerrainPhysics(UWorld &world, glm::ivec3 column,
                                                 int highest_disk_cy)
{
  const auto profile = world.GetPhysicsProfile();
  const auto &flags = world.GetPhysicsFeatureFlags();
  if (profile == PhysicsProfile::Primitive ||
      (profile == PhysicsProfile::Standard && !flags.EnableFluids &&
       !flags.EnableMaterialRules && !flags.EnableFalling))
    return;

  const auto &settings = world.GetProceduralSettings();
  const auto &chunks = world.GetBlockWorld().GetChunkManager();
  const int top = std::min(highest_disk_cy, FloorDiv(settings.MaxHeight, CHUNK_SIZE));
  for (int cy = FloorDiv(settings.MinHeight, CHUNK_SIZE); cy <= top; ++cy)
  {
    const glm::ivec3 section(column.x, cy, column.z);
    if (chunks.HasLoadedTerrainSlice(section))
      QueueTerrainPhysicsSeed(section);
  }
}

void UWorldStreaming::QueueTerrainShoreSeal(glm::ivec3 column, bool needs_intra)
{
  // Both seal passes cover the entire XZ column, including on eviction.
  column.y = 0;
  const auto [key, inserted] = DeferredShoreSealQueued.insert(column);
  bool added_intra = false;
  try
  {
    if (needs_intra)
      added_intra = DeferredIntraChunkSealNeeded.insert(column).second;
    if (inserted)
      DeferredShoreSealQueue.push_back(column);
  }
  catch (...)
  {
    // Restore only this admission. A prior neighbor request still owns its turn.
    if (added_intra)
      DeferredIntraChunkSealNeeded.erase(column);
    if (inserted)
      DeferredShoreSealQueued.erase(key);
    throw;
  }
}

bool UWorldStreaming::ServeTerrainShoreSeal(UWorld &world, glm::ivec3 column,
                                            bool near_column)
{
  column.y = 0;
  if (DeferredShoreSealQueued.erase(column) == 0)
    return false;
  const auto queued = std::find(DeferredShoreSealQueue.begin(),
                                DeferredShoreSealQueue.end(), column);
  if (queued != DeferredShoreSealQueue.end())
    DeferredShoreSealQueue.erase(queued);
  const ProceduralSettings &settings = world.GetProceduralSettings();
  bool changed = false;
  std::vector<glm::ivec3> changed_chunks;
  const auto seal_t0 = std::chrono::high_resolution_clock::now();
  if (DeferredIntraChunkSealNeeded.erase(column) > 0)
  {
    changed = SealFluidIntraChunkOnCommitted(
        world.BlockWorld, *world.BlockRegistry, settings,
        world.WorldgenOwnerPackId, column, &changed_chunks);
  }
  changed = SealFluidShoreAirOnChunkCommitted(
                world.BlockWorld, *world.BlockRegistry, settings,
                world.WorldgenOwnerPackId, column, &changed_chunks) ||
            changed;
  world.PhysicsTelemetryData.CommitSealMs +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - seal_t0)
          .count();
  if (changed || !changed_chunks.empty())
    PublishFluidSealMutations(world, std::move(changed_chunks), near_column);
  return true;
}

bool UWorldStreaming::ServeNextTerrainShoreSealForSave(UWorld &world)
{
  if (DeferredShoreSealQueue.size() != DeferredShoreSealQueued.size() ||
      DeferredIntraChunkSealNeeded.size() > DeferredShoreSealQueue.size())
    throw std::runtime_error("Inconsistent terrain shore queue during save.");
  if (DeferredShoreSealQueue.empty())
    return false;
  if (!world.BlockRegistry ||
      !ServeTerrainShoreSeal(world, DeferredShoreSealQueue.front(), false))
    throw std::runtime_error("Could not process pending terrain shores during save.");
  return true;
}

int UWorldStreaming::ServeAllTerrainShoreSeals(UWorld &world)
{
  int served = 0;
  while (!DeferredShoreSealQueue.empty() &&
         ServeTerrainShoreSeal(world, DeferredShoreSealQueue.front(), false))
    ++served;
  return served;
}

void UWorldStreaming::QueueTerrainPhysicsSeed(glm::ivec3 section)
{
  auto [index, inserted] = DeferredPhysicsSeedBySection.try_emplace(
      section, DeferredPhysicsSeedQueue.end());
  if (!inserted)
  {
    auto &work = *index->second;
    if (work.FallingSeeded || work.Frontier.Cell != 0 || work.Frontier.Action != 0)
      work.Rescan = true;
    return;
  }

  try
  {
    index->second = DeferredPhysicsSeedQueue.insert(
        DeferredPhysicsSeedQueue.end(), DeferredPhysicsSeed{section});
  }
  catch (...)
  {
    DeferredPhysicsSeedBySection.erase(index);
    throw;
  }
}

void UWorldStreaming::DrainTerrainPhysicsSeeds(UWorld &world, glm::ivec3 focus,
                                                int focus_radius,
                                                const TerrainPhysicsSeedPass &near_pass,
                                                const TerrainPhysicsSeedPass &far_pass)
{
  if (!world.BlockPhysicsService)
    return;
  auto &physics = *world.BlockPhysicsService;
  enum class SeedLaneResult { Unserved, Empty, Served, Deferred };
  const auto serve = [&](bool near_lane, const TerrainPhysicsSeedPass &pass)
  {
    if (pass.Sections <= 0 || (pass.Budgets.MaxColumnsPerCommit <= 0 &&
                              pass.Budgets.MaxLiquidEnqueuePerCommit <= 0))
      return SeedLaneResult::Unserved;
    int remaining = pass.Sections;
    auto result = SeedLaneResult::Unserved;
    const auto end_of_pass = DeferredPhysicsSeedQueue.size();
    auto it = DeferredPhysicsSeedQueue.begin();
    for (size_t visited = 0; visited < end_of_pass &&
         it != DeferredPhysicsSeedQueue.end() && remaining > 0 &&
         std::chrono::high_resolution_clock::now() < pass.Deadline; ++visited)
    {
      const auto work = it++;
      const bool near_column = std::max(std::abs(work->Section.x - focus.x),
                                        std::abs(work->Section.z - focus.z)) <= focus_radius;
      if (near_column != near_lane ||
          ShoreSealPendingAround(DeferredShoreSealQueued, work->Section))
        continue;
      if (result == SeedLaneResult::Unserved)
        result = SeedLaneResult::Served;
      --remaining;
      if (SeedPhysicsOnChunkCommitted(world, physics, *work, pass.Budgets))
      {
        if (!work->Rescan)
        {
          DeferredPhysicsSeedBySection.erase(work->Section);
          DeferredPhysicsSeedQueue.erase(work);
          continue;
        }
        *work = DeferredPhysicsSeed{work->Section};
      }
      else
        result = SeedLaneResult::Deferred;
      DeferredPhysicsSeedQueue.splice(DeferredPhysicsSeedQueue.end(),
                                       DeferredPhysicsSeedQueue, work);
    }
    return result == SeedLaneResult::Unserved && it == DeferredPhysicsSeedQueue.end()
        ? SeedLaneResult::Empty : result;
  };

  if (GiveFarPhysicsSeedTurn && far_pass.Sections > 0)
  {
    // Carry the turn across full queues and deadlines. A far submission or
    // completion offers the following turn to the near lane.
    const auto fluid_events = physics.GetFluidQueueStats().Enqueued;
    const auto block_events = physics.GetBlockQueueStats().Enqueued;
    const auto far_result = serve(false, far_pass);
    if (far_result == SeedLaneResult::Served || far_result == SeedLaneResult::Empty ||
        physics.GetFluidQueueStats().Enqueued != fluid_events ||
        physics.GetBlockQueueStats().Enqueued != block_events)
      GiveFarPhysicsSeedTurn = false;
    serve(true, near_pass);
  }
  else
  {
    serve(true, near_pass);
    if (serve(false, far_pass) == SeedLaneResult::Deferred)
      GiveFarPhysicsSeedTurn = true;
  }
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
        UColumnFlowExecutor &flow = GetColumnFlowExecutor();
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
          if (auto camera = world.GetCurrentUserCamera())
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
        if (world.Persistence &&
            ShouldDeferFarRelightEnqueueOnFifoPressure(
                horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap, fifo_frac))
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
    auto &flow = GetColumnFlowExecutor();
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
      if (const auto probe_camera = world.GetCurrentUserCamera())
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
      auto &exec = GetColumnFlowExecutor();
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
            GetColumnFlowExecutor().RequestPromoteRelight(miss_xz, 55);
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
    GetColumnFlowExecutor().SetPromoteRelightHold(glm::ivec2(0), false);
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
    const auto &flow = GetColumnFlowExecutor();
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
    world.InvalidateUnfinishedVisualCache();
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
  if (witness_retarget_delta > 0 || pt.FocusDirtyReconcileDelta > 0)
  {
    world.InvalidateUnfinishedVisualCache();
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
      rin.prev_effective_lit_ring =
          RingReadinessLastOutputs().effective_lit_ring;
      rin.frames_in_mode = RingReadinessLastOutputs().frames_in_mode;
      RingReadinessLastOutputs() = EvaluateRingReadinessBudget(rin);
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
      GetColumnFlowExecutor().SetPromoteRelightHold(glm::ivec2(0), false);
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
  else if (const auto dark_face_camera = world.GetCurrentUserCamera();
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
    if (const auto camera = world.GetCurrentUserCamera())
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
      if (const auto camera = world.GetCurrentUserCamera())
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
    if (stream_deadline_hit && !stand_miss_dense)
    {
      ahead = rp.last_ahead;
      behind = rp.last_behind;
    }
    else if (!diet_cruise_cadence_final &&
             (!facing_rim_cadence || stand_miss_dense))
    {
      const auto facing_t0 = std::chrono::high_resolution_clock::now();
      if (stand_miss_dense)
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

void UWorldStreaming::PublishFluidSealMutations(
    UWorld &world, std::vector<glm::ivec3> changed_chunks, bool near_column)
{
  if (changed_chunks.empty())
    return;
  const auto &settings = world.GetProceduralSettings();
  std::sort(changed_chunks.begin(), changed_chunks.end(),
            [](const glm::ivec3 &a, const glm::ivec3 &b)
            { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
  changed_chunks.erase(
      std::unique(changed_chunks.begin(), changed_chunks.end()),
      changed_chunks.end());
  // A seal scans deep water and a one-block strip in neighboring columns.
  // Its actual mutations, including negative slices, own durable repair;
  // pressure may defer admission but must never discard the event.
  auto &cache = world.MeshService->GetCache();
  const uint64_t epoch = cache.GetCaptureStore().WorldEpoch();
  std::unordered_map<glm::ivec2, glm::ivec2, IVec2Hash> relight_bands;
  std::unordered_set<glm::ivec2, IVec2Hash> invalidated_fluid_columns;
  for (const glm::ivec3 changed_coord : changed_chunks)
  {
    if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      CubatariumLogInfo(
          "FluidSealInputMutation",
          "frame_epoch=" + std::to_string(world.GetStreamingFrameEpoch()) +
              " coord=(" + std::to_string(changed_coord.x) + "," +
              std::to_string(changed_coord.y) + "," +
              std::to_string(changed_coord.z) + ")");
    world.ModifiedChunks.insert(changed_coord);
    // Fluid maps own a separate cache. MarkDirty may be deferred or denied
    // and deliberately does not invalidate it; deliver the actual mutation
    // once per XZ column before any best-effort visual admission.
    if (invalidated_fluid_columns.insert({changed_coord.x, changed_coord.z}).second)
      cache.InvalidateFluidSurfaceForChunk(changed_coord);
    QueueTerrainPhysicsSeed(changed_coord);
    if (const UChunk *chunk =
            world.BlockWorld.GetChunkManager().GetChunk(changed_coord))
      world.GetRenderDemandStore().InvalidateLightCalculationSettlement(
          changed_coord, epoch, chunk->GetIncarnation());
    cache.QueueMeshDependencyInvalidation(
        changed_coord, MeshRevisionBumpReason::FluidWorldGeometry);
    if (near_column)
      world.MeshService->MarkDirtyPriority(
          changed_coord, MeshRevisionBumpReason::FluidWorldGeometry);
    else
      world.MeshService->MarkDirty(changed_coord,
                                   MeshRevisionBumpReason::FluidWorldGeometry);
    const auto band =
        settings.GetVerticalProfile().SliceBounds(changed_coord.y, CHUNK_SIZE);
    if (!band)
      continue;
    const glm::ivec2 column(changed_coord.x, changed_coord.z);
    const auto [it, inserted] =
        relight_bands.emplace(column, glm::ivec2(band->first, band->second));
    if (!inserted)
    {
      it->second.x = std::min(it->second.x, band->first);
      it->second.y = std::max(it->second.y, band->second);
    }
  }
  cache.QueueMeshDependencyInvalidations(world.BlockWorld, changed_chunks,
                                         "fluid_seal_mutation");
  for (const auto &entry : relight_bands)
  {
    world.NotePendingLightBeforeMesh({entry.first.x, 0, entry.first.y},
                                     entry.second.x, entry.second.y,
                                     "fluid_seal_mutation");
    world.Persistence->EnqueueBoundaryDependencyRelight(
        world, entry.first.x * CHUNK_SIZE, entry.first.y * CHUNK_SIZE,
        entry.second.x, entry.second.y);
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const auto negative =
        std::count_if(changed_chunks.begin(), changed_chunks.end(),
                      [](glm::ivec3 c) { return c.y < 0; });
    CubatariumLogInfo(
        "FluidSealMutation",
        "changed_chunks=" + std::to_string(changed_chunks.size()) +
            " negative_slices=" + std::to_string(negative) +
            " relight_columns=" + std::to_string(relight_bands.size()));
  }
}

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

void UWorldStreaming::TickAsyncChunkSystems(UWorld &world)
{
  CUBA_ZONE("TickAsyncChunkSystems");
  RetryChunkSchedulerReplacement(world);
  const auto terrain_limit = RefreshTerrainAdmission(world);
  const auto *entry_reserve = Streamer ? Streamer->GetEntryTerrainReserve() : nullptr;
  const auto main_t0 = std::chrono::high_resolution_clock::now();
  auto elapsed_main_ms = [&]()
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - main_t0)
        .count();
  };

  world.PhysicsTelemetryData.CommitApplyMs = 0.0;
  world.PhysicsTelemetryData.CommitSealMs = 0.0;
  world.PhysicsTelemetryData.CommitPhysicsMs = 0.0;
  world.PhysicsTelemetryData.IdlePrefetchMs = 0.0;
  world.PhysicsTelemetryData.AsyncChunkPreSchedulerMs = 0.0;
  world.PhysicsTelemetryData.AsyncChunkSchedulerTickMs = 0.0;
  world.PhysicsTelemetryData.AsyncChunkPostSchedulerMs = 0.0;
  // StreamerUpdate / AsyncIo / RelightDrain accumulate for this tick; do not
  // clear RelightDrainMs here — DrainAsyncRelightResults already timed in
  // World.

  constexpr double kStreamBudgetDefaultMs = 5.0;
  double stream_budget_ms = kStreamBudgetDefaultMs;
  {
    const float phase_budget = URuntimeTuning::Get().StreamingPhaseBudgetMs;
    if (phase_budget > 0.0f && !world.IsEnterLitGateActive() &&
        !world.IsEnterSessionActive())
    {
      // Share StreamingPhaseBudget with emerge — do not let Refresh alone
      // spend the whole phase wall (Phase5.1 T3).
      stream_budget_ms =
          std::min(stream_budget_ms, static_cast<double>(phase_budget) * 0.6);
    }
  }
  RefreshStreamingPressure(world, main_t0, stream_budget_ms);
  // Phase 5.2.2: after Refresh, stop bulk commit/far work at stream_budget
  // (0.6×phase) so emerge keeps time. Protect near miss / underfeet / enter;
  // the over-budget fallback below advances only bounded procedural work.
  {
    const auto &pt = world.PhysicsTelemetryData;
    const bool protect_near =
        pt.FocusMissingMesh != 0 || pt.UnderfeetHasMesh == 0;
    const double pre_scheduler_elapsed_ms = elapsed_main_ms();
    if (pre_scheduler_elapsed_ms >= stream_budget_ms &&
        !world.IsEnterLitGateActive() && !world.IsEnterSessionActive() &&
        !protect_near)
    {
      // M624V showed that this early frame-budget exit can starve both worker
      // admission and ready-result commits for hundreds of frames. Keep the
      // response bounded: admit at most one queued job into a free worker and
      // commit at most one already-ready result.
      int pending_before = 0;
      int ready_before = 0;
      int worker_slots_before = 0;
      int admitted = 0;
      uint64_t skip_frames = 0;
      bool sample_skip = false;
      if (ChunkScheduler)
      {
        pending_before = ChunkScheduler->GetPendingQueueCount();
        ready_before = ChunkScheduler->GetCompletedReadyCount();
        worker_slots_before =
            ChunkScheduler->GetAvailableGenerationWorkerSlots();
        // RefreshStreamingPressure has already admitted these requests. Keep
        // them moving into genuinely idle workers even when its far-stream
        // phase exhausted the frame budget. This is async admission only: it
        // neither applies results nor exceeds the worker pool's capacity.
        const auto &chunks = world.BlockWorld.GetChunkManager();
        const auto *full_terrain = terrain_limit && chunks.GetResidentTerrainColumnCount() >= *terrain_limit
                                       ? &chunks : nullptr;
        admitted = pending_before > 0 && worker_slots_before > 0
                       ? ChunkScheduler->StartQueuedGenerationWorkers(1, full_terrain)
                       : 0;
        if (IsWorldColumnSourceTraceEnabled() &&
            (pending_before > 0 || ready_before > 0))
        {
          static uint64_t scheduler_budget_skip_frames = 0;
          skip_frames = ++scheduler_budget_skip_frames;
          sample_skip = skip_frames == 1 || skip_frames % 60 == 0;
        }
      }
      // RefreshStreamingPressure may have admitted a render demand before this
      // budget exit. Run the bounded orphan reconciliation on the short path
      // too; otherwise repeated early returns leave ownerless Created attempts
      // active indefinitely because finish_telemetry is below this return.
      world.MaintainChunkRenderDemandStore();
      // RefreshStreamingPressure may have queued first-light work. The normal
      // relight capture drain is below the scheduler, so a frame-budget return
      // here would leave PendingLightFocus without a consumer even while the
      // focus mesh is drawable. Service at most one queued capture; the
      // relight drain still applies its own hot-frame and wall-time limits.
      // FocusVisualMissingMeshN covers visual-ring rim columns whose
      // pending relight sits outside the focus/underfeet probes (PERF-0.29
      // manual 20261106: 27 census MissingMesh columns with PendingLightFocus=0
      // lost their only capture consumer to this early return).
      if (pt.PendingLightFocus > 0 || pt.UnderfeetPendingLight != 0 ||
          pt.FocusVisualMissingMeshN > 0)
      {
        world.DrainTerrainRelightQueueBudget(1);
      }
      // The early return skips the post-emerge telemetry sample, so policies
      // reading RelightFifoN/PendingLightN (ShouldEnqueueLatchSideRelight
      // backpressure, pending-light recovery gates) would act on a value
      // frozen at the last full-tick frame while the real persistence FIFO
      // already drained to 0 (PERF-0.30 witness1: RelightFifoN=19 stale,
      // pcols=0 — latch-side RelightThenMesh never enqueued, 20 chunks kept
      // orphaned pending-light markers for the whole stop).
      world.PhysicsTelemetryData.RelightFifoN =
          world.Persistence
              ? world.Persistence->GetPendingTerrainColumnRelightCount()
              : 0;
      world.PhysicsTelemetryData.PendingLightN =
          static_cast<int>(world.GetPendingLightBeforeMeshCount());
      // BeginFrame is skipped on this path. Preserve the current authorization
      // for idle mesh progress without resetting the column or repair state.
      EmergeCoordinator->SetLimitedFrameBudget(EmergeCoordinator->ComputeBudget(
          world.GetProceduralSettings(), world.LastMovementSpeed,
          world.MaxLoadOpsPerFrame, world.GetLastMovementFrameMs()));
      world.PhysicsTelemetryData.AsyncChunkPreSchedulerMs = elapsed_main_ms();
      int bounded_commits = 0;
      if (ChunkScheduler && ready_before > 0)
      {
        const auto bounded_tick_t0 = std::chrono::high_resolution_clock::now();
        // The normal Tick is skipped at this point, but leaving completed
        // columns uncommitted creates visible holes. Apply one ready result;
        // do not start additional work or use the multi-commit drain boost.
        ChunkScheduler->Tick(world.BlockWorld, /*maxCommitsPerFrame=*/1,
                             /*maxGenerationStartsPerFrame=*/0,
                             /*maxApplyMsPerFrame=*/0.0,
                             /*allowBoundedReadyDrain=*/false, terrain_limit,nullptr,
                             Streamer?Streamer->PrepareTerrainIngress():nullptr);
        world.PhysicsTelemetryData.AsyncChunkSchedulerTickMs +=
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - bounded_tick_t0)
                .count();
        world.PhysicsTelemetryData.CommitApplyMs +=
            ChunkScheduler->GetLastTickApplyMs();
        bounded_commits = ChunkScheduler->GetLastCommitsThisFrame();
      }
      // Opt-in, sparse trace keeps the default/metrics-off path silent.
      if (sample_skip && ChunkScheduler)
      {
        const glm::ivec3 skip_focus =
            UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
        LogWorldColumnSource(
            "procedural", "scheduler_budget_limited_tick",
            glm::ivec3(skip_focus.x, 0, skip_focus.z),
            "skip_frames=" + std::to_string(skip_frames) +
                " elapsed_ms=" + std::to_string(pre_scheduler_elapsed_ms) +
                " budget_ms=" + std::to_string(stream_budget_ms) +
                " pending_before=" + std::to_string(pending_before) +
                " ready_before=" + std::to_string(ready_before) +
                " worker_slots_before=" + std::to_string(worker_slots_before) +
                " admitted=" + std::to_string(admitted) + " committed=" +
                std::to_string(bounded_commits) + " pending_after=" +
                std::to_string(ChunkScheduler->GetPendingQueueCount()) +
                " ready_after=" +
                std::to_string(ChunkScheduler->GetCompletedReadyCount()));
      }
      return;
    }
  }
  const StreamingPressureCaps &pressure = LastPressureCaps;

  const ProceduralSettings &procedural = world.GetProceduralSettings();
  EmergeCoordinator->BeginFrame(procedural, world.LastMovementSpeed,
                                world.MaxLoadOpsPerFrame,
                                world.GetLastMovementFrameMs());
  const UChunkEmergeCoordinator::FrameBudget budget =
      EmergeCoordinator->GetLastBudget();
  UChunkEmergeCoordinator::FrameBudget chunk_budget = budget;
  const double frame_ms = world.GetLastMovementFrameMs();
  const int pending_bg =
      world.Persistence
          ? world.Persistence->GetPendingTerrainColumnRelightCount()
          : 0;

  const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_ground = UChunkManager::WorldToChunk(focus_block);
  const glm::ivec3 focus_horiz(focus_ground.x, 0, focus_ground.z);
  const int focus_radius = world.GetStreamingFocusRadius();
  const int pending_pl_radius =
      (world.IsEnterLitGateActive() || world.NeedsEnterGameMeshWarmup() ||
       world.NeedsSpawnRingCatchUp())
          ? EnterVisualWorkRadiusChunks()
          : focus_radius;
  const size_t mesh_dirty = world.GetMeshService().GetDirtyCount();
  // Phase5 S2 R-Dup: reuse Refresh latches — avoid second HasDirty/HasMissing.
  const bool near_mesh_backlog =
      world.PhysicsTelemetryData.FocusDirtyChunks > 0 ||
      world.PhysicsTelemetryData.FocusMissingMesh != 0 ||
      world.PhysicsTelemetryData.NearMeshRepairPressure != 0;
  const int gen_backlog_total =
      ChunkScheduler ? ChunkScheduler->GetGenBacklogTotal() : 0;
  const int mesh_async = world.GetMeshService().GetAsyncInFlightCount();
  const bool keep_prewarm_gate =
      EvaluateKeepPrewarmGate(frame_ms, gen_backlog_total, mesh_async,
                              mesh_dirty, near_mesh_backlog)
          .allow;
  bool keep_prewarm_surplus = keep_prewarm_gate;

  auto is_near_column = [&](glm::ivec3 coord)
  {
    return std::max(std::abs(coord.x - focus_horiz.x),
                    std::abs(coord.z - focus_horiz.z)) <= focus_radius;
  };
  const double near_budget_ms = [&]()
  {
    double nb = near_mesh_backlog ? 6.0 : kNearCompleteBudgetMs;
    const float phase_budget = URuntimeTuning::Get().StreamingPhaseBudgetMs;
    if (phase_budget > 0.0f && !world.IsEnterLitGateActive() &&
        !world.IsEnterSessionActive())
    {
      nb = std::min(nb, static_cast<double>(phase_budget));
    }
    return nb;
  }();
  auto near_exhausted = [&]() { return elapsed_main_ms() >= near_budget_ms; };
  auto far_exhausted = [&]()
  {
    if (!keep_prewarm_surplus)
    {
      return true;
    }
    // Phase 5.2.2: far shed at stream_budget (0.6×phase), not full phase wall.
    if (elapsed_main_ms() >= stream_budget_ms &&
        !world.IsEnterLitGateActive() && !world.IsEnterSessionActive())
    {
      return true;
    }
    return elapsed_main_ms() >= (near_budget_ms + kFarStreamingBudgetMs);
  };

  const auto before_scheduler_t0 = std::chrono::high_resolution_clock::now();
  if (ChunkScheduler && procedural.AsyncChunkGeneration)
  {
    const bool moving_fast =
        world.LastMovementSpeed > procedural.MovementSpeedBoostThreshold;
    const bool moving_any =
        world.LastMovementSpeed >= procedural.MovementPrefetchThreshold;
    if (moving_fast && (mesh_dirty > 16 || pending_bg > 8 || frame_ms > 20.0) &&
        !near_mesh_backlog)
    {
      chunk_budget.MaxChunkCommits = std::min(
          chunk_budget.MaxChunkCommits, procedural.MaxChunkCommitsPerFrame);
      chunk_budget.MaxLoadOps =
          std::min(chunk_budget.MaxLoadOps, procedural.MaxLoadOpsPerFrame);
    }
    // Near-complete first: do not starve commits when focus Dirty is high.
    const bool missing_near_mesh =
        world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), focus_ground, focus_radius);
    // ColPipe: feet r=0 only — neighbor pending/missing must not starve
    // commits.
    const bool missing_underfeet =
        world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), focus_ground, /*radius=*/0);
    const bool pending_underfeet = world.IsPendingLightBeforeMesh(
        glm::ivec2(focus_horiz.x, focus_horiz.z));
    bool incomplete_camera_column = false;
    {
      // Only the camera column completeness gates underfeet commit pressure.
      const glm::ivec3 camera_ground(focus_horiz.x, 0, focus_horiz.z);
      if (LastCameraTerrainCompleteFrame == StreamingFrameCounter &&
          LastCameraTerrainCompleteGround == camera_ground)
      {
        incomplete_camera_column = !LastCameraTerrainComplete;
      }
      else if (Streamer)
      {
        const bool complete =
            Streamer->IsTerrainChunkCompleteCached(camera_ground);
        LastCameraTerrainCompleteGround = camera_ground;
        LastCameraTerrainComplete = complete;
        LastCameraTerrainCompleteFrame = StreamingFrameCounter;
        incomplete_camera_column = !complete;
      }
      else if (!IsTerrainChunkComplete(
                   world.BlockWorld, camera_ground, procedural.MaxHeight,
                   kNoTerrainChunkSlice, procedural.MinHeight))
      {
        incomplete_camera_column = true;
      }
    }
    const bool underfeet_need = FeetColumnUnderfeetNeed(
        incomplete_camera_column, missing_underfeet, pending_underfeet);
    const bool near_focus_holes =
        missing_near_mesh ||
        world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius);
    const bool underfeet_pressure = underfeet_need;
    if (near_focus_holes || underfeet_pressure)
    {
      keep_prewarm_surplus = false;
    }
    if (Streamer)
    {
      // Underfeet first when standing still. Any intentional travel (prefetch
      // threshold) must not clamp — radius=2 + near_skip carved holes
      // mid-flight when speed dipped below boost but player was still moving.
      if (moving_fast || moving_any)
      {
        Streamer->SetNearLoadRadius(-1);
      }
      else if (underfeet_pressure)
      {
        Streamer->SetNearLoadRadius(StoppedUnderfeetNearLoadRadius(
            world.PhysicsTelemetryData.FocusMissingMesh > 0,
            world.PhysicsTelemetryData.MissHoriz, focus_radius));
      }
      else if (near_focus_holes || pressure.focus_pressure_mode)
      {
        // Hold focus NearLoad after holes clear (pressure hysteresis).
        Streamer->SetNearLoadRadius(focus_radius);
      }
      else
      {
        Streamer->SetNearLoadRadius(-1);
      }
    }
    if (underfeet_pressure)
    {
      // Healthy frames: feed the camera ring (commits 2–3). Hitch: 1 only.
      // Previous always-1 left empty underfeet while FPS sat at ~100.
      if (frame_ms > kBadFrameMs)
      {
        chunk_budget.MaxChunkCommits = 1;
        chunk_budget.MaxLoadOps =
            std::max(1, std::min(chunk_budget.MaxLoadOps, 2));
      }
      else
      {
        chunk_budget.MaxChunkCommits =
            std::max(chunk_budget.MaxChunkCommits, moving_fast ? 3 : 2);
        chunk_budget.MaxLoadOps =
            std::max(chunk_budget.MaxLoadOps, moving_fast ? 4 : 3);
      }
    }
    else if (near_mesh_backlog || near_focus_holes)
    {
      chunk_budget.MaxChunkCommits = std::min(chunk_budget.MaxChunkCommits, 2);
      chunk_budget.MaxLoadOps =
          std::max(1, std::min(chunk_budget.MaxLoadOps, 2));
    }
    else if (mesh_dirty > 32)
    {
      chunk_budget.MaxChunkCommits =
          std::max(1, chunk_budget.MaxChunkCommits / 2);
      chunk_budget.MaxLoadOps = std::max(1, chunk_budget.MaxLoadOps / 2);
    }
    // Standing with large dirty: stop feeding NEW far loads, but never starve
    // the focus ring while columns/meshes under the camera are incomplete.
    if (!moving_fast && mesh_dirty > 96 && !near_focus_holes &&
        !underfeet_pressure)
    {
      chunk_budget.MaxLoadOps = 0;
      chunk_budget.MaxChunkCommits = std::max(1, chunk_budget.MaxChunkCommits);
    }
    else if (!moving_fast && mesh_dirty > 48)
    {
      chunk_budget.MaxChunkCommits = std::max(1, chunk_budget.MaxChunkCommits);
    }
    if (!moving_fast && near_focus_holes && !underfeet_pressure)
    {
      chunk_budget.MaxLoadOps = std::max(chunk_budget.MaxLoadOps, 2);
      chunk_budget.MaxChunkCommits =
          std::min(std::max(chunk_budget.MaxChunkCommits, 1), 2);
    }
    // Hitch wins — except underfeet_pressure already capped above.
    if (frame_ms > kBadFrameMs && !underfeet_pressure)
    {
      chunk_budget.MaxChunkCommits = 1;
      chunk_budget.MaxLoadOps =
          std::max(1, std::min(chunk_budget.MaxLoadOps, 2));
    }
    const int completed_ready =
        ChunkScheduler ? ChunkScheduler->GetCompletedReadyCount() : 0;
    if (gen_backlog_total > 0 || completed_ready > 0)
    {
      chunk_budget.MaxChunkCommits = std::max(1, chunk_budget.MaxChunkCommits);
    }
    // Flying floor: near-hole caps above can leave MaxLoadOps=2 and the
    // player outruns the fill bubble. Keep boost while the frame is healthy
    // and streaming pressure allows admission boost.
    if (moving_fast && frame_ms <= kBadFrameMs && pressure.allow_fly_load_boost)
    {
      chunk_budget.MaxLoadOps =
          std::max(chunk_budget.MaxLoadOps, procedural.MaxLoadOpsPerFrameBoost);
      chunk_budget.MaxChunkCommits =
          std::max(chunk_budget.MaxChunkCommits,
                   std::min(3, procedural.MaxChunkCommitsPerFrameBoost));
    }
    // FocusIngressBudget (GotBlocks analog): stall new shell commits when focus
    // mesh is missing and the mesh pool is idle. Do not strand terrain results
    // that have finished generation; applying one can provide the missing
    // source column and keeps the completed queue moving.
    {
      static int ingress_stall_frames = 0;
      if (missing_near_mesh && mesh_async == 0)
      {
        ++ingress_stall_frames;
      }
      else
      {
        ingress_stall_frames = 0;
      }
      if (ingress_stall_frames > 8 && near_focus_holes && moving_fast &&
          completed_ready == 0)
      {
        chunk_budget.MaxChunkCommits = 0;
      }
      // V5 FOV visual SLA (TD-ARCH-007): after stop, do not expand shell while
      // focus unfinished — PendingLight is a mesh concern, not terrain ring.
      const double since_stop = world.GetTimeSinceMotionSec();
      if (since_stop > 0.0 && since_stop <= 8.0 &&
          world.PhysicsTelemetryData.UnfinishedVisual > 0)
      {
        chunk_budget.MaxChunkCommits =
            std::min(chunk_budget.MaxChunkCommits, 1);
        chunk_budget.MaxLoadOps = std::min(chunk_budget.MaxLoadOps, 2);
      }
    }
    chunk_budget.MaxLoadOps =
        ApplyPressureCap(chunk_budget.MaxLoadOps, pressure.max_load_ops_cap);
    chunk_budget.MaxChunkCommits = ApplyPressureCap(
        chunk_budget.MaxChunkCommits, pressure.max_commits_cap);
    // Let Tick decide against the actual drained result batch. A ready-queue
    // snapshot here is stale by the time Completed.DrainAll() runs.
    const auto scheduler_t0 = std::chrono::high_resolution_clock::now();
    ChunkScheduler->Tick(world.BlockWorld, chunk_budget.MaxChunkCommits,
                         chunk_budget.MaxLoadOps, 0.0, moving_any, terrain_limit, entry_reserve,
                         Streamer?Streamer->PrepareTerrainIngress():nullptr);
    world.PhysicsTelemetryData.AsyncChunkSchedulerTickMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - scheduler_t0)
            .count();
    world.PhysicsTelemetryData.CommitApplyMs =
        ChunkScheduler->GetLastTickApplyMs();
  }
  world.PhysicsTelemetryData.AsyncChunkPreSchedulerMs =
      std::chrono::duration<double, std::milli>(before_scheduler_t0 - main_t0)
          .count();

  auto finish_telemetry = [&]()
  {
    world.PhysicsTelemetryData.PendingBackgroundRelights =
        static_cast<uint64_t>(pending_bg);
    world.PhysicsTelemetryData.AsyncRelightInflight =
        static_cast<uint64_t>(world.GetAsyncRelightInFlightCount());
    world.PhysicsTelemetryData.RelightDiscardedLate =
        world.GetRelightDiscardedLateCount();
    world.PhysicsTelemetryData.MeshDiscardedLate =
        world.GetMeshDiscardedLateCount();
    world.PhysicsTelemetryData.MeshDiscardedLateEpoch =
        world.GetMeshDiscardedLateEpochCount();
    world.PhysicsTelemetryData.MeshDiscardedLateJobMismatch =
        world.GetMeshDiscardedLateJobMismatchCount();
    world.PhysicsTelemetryData.MeshApplyStale =
        world.GetMeshService().GetMeshApplyStaleCount();
    world.PhysicsTelemetryData.MeshApplyStaleVisual =
        world.GetMeshService().GetMeshApplyStaleVisualCount();
    world.PhysicsTelemetryData.MeshApplyStaleGeom =
        world.GetMeshService().GetMeshApplyStaleGeomCount();
    world.PhysicsTelemetryData.MeshApplyStaleLight =
        world.GetMeshService().GetMeshApplyStaleLightCount();
    world.PhysicsTelemetryData.MeshApplyStaleCatalog =
        world.GetMeshService().GetMeshApplyStaleCatalogCount();
    world.PhysicsTelemetryData.MeshApplyStaleStampInvalid =
        world.GetMeshService().GetMeshApplyStaleStampInvalidCount();
    world.PhysicsTelemetryData.MeshApplyStaleRev =
        world.GetMeshService().GetMeshApplyStaleRevCount();
    world.PhysicsTelemetryData.MeshApplyStaleGeomAccepted =
        world.GetMeshService().GetCache().GetMeshApplyStaleGeomAcceptedCount();
    world.PhysicsTelemetryData.MeshApplyStaleLightAccepted =
        world.GetMeshService().GetCache().GetMeshApplyStaleLightAcceptedCount();
    world.PhysicsTelemetryData.MeshApplyStaleAcceptedRefresh =
        world.GetMeshService()
            .GetCache()
            .GetMeshApplyStaleAcceptedRefreshCount();
    world.PhysicsTelemetryData.I3tHoldEmptySpoofN =
        world.GetMeshService().GetCache().GetI3tHoldEmptySpoofCount();
    world.PhysicsTelemetryData.MeshApplySuperseded =
        world.GetMeshService().GetMeshApplySupersededCount();
    world.PhysicsTelemetryData.MeshApplyDropNoActive =
        world.GetMeshService().GetMeshApplyDropNoActiveCount();
    world.PhysicsTelemetryData.MeshReplaceHoleAvoided =
        world.GetMeshService().GetMeshReplaceHoleAvoidedCount();
    world.PhysicsTelemetryData.PubRejectLightInvalid =
        world.GetMeshService().GetPubRejectLightInvalidCount();
    const uint64_t pub_reject_source_mismatch =
        world.GetMeshService().GetPubRejectSourceMismatchCount();
    world.PhysicsTelemetryData.PubRejectSourceMismatch =
        pub_reject_source_mismatch;
    world.PhysicsTelemetryData.PubRejectSourceMismatchDelta =
        pub_reject_source_mismatch >= LastPubRejectSourceMismatch
            ? pub_reject_source_mismatch - LastPubRejectSourceMismatch
            : pub_reject_source_mismatch;
    LastPubRejectSourceMismatch = pub_reject_source_mismatch;
    world.PhysicsTelemetryData.PubRejectOther =
        world.GetMeshService().GetPubRejectOtherCount();
    world.PhysicsTelemetryData.PubAcceptFirstPublish =
        world.GetMeshService().GetPubAcceptFirstPublishCount();
    world.PhysicsTelemetryData.PriorLitHoldN =
        world.GetMeshService().GetPriorLitHoldCount();
    world.PhysicsTelemetryData.PriorLitHoldAgeMax =
        world.GetMeshService().GetPriorLitHoldAgeMax();
    world.PhysicsTelemetryData.RaaCommitMarkDirtyN =
        world.GetMeshService().GetCache().GetRaaCommitMarkDirtyCount();
    world.PhysicsTelemetryData.MarkDirtyToRaaN =
        world.GetMeshService().GetCache().GetMarkDirtyToRaaCount();
    world.PhysicsTelemetryData.SoftDeferEmptyPublishAvoided =
        world.GetMeshService().GetSoftDeferEmptyPublishAvoidedCount();
    world.PhysicsTelemetryData.PendingGpuAppliesN =
        static_cast<int>(world.GetMeshService().GetPendingGpuAppliesCount());
    world.PhysicsTelemetryData.PendingGpuQueuedN =
        static_cast<int>(world.GetMeshService().GetPendingGpuQueuedCount());
    world.PhysicsTelemetryData.PendingGpuKickedN =
        static_cast<int>(world.GetMeshService().GetPendingGpuKickedCount());
    RecordGpuAllocationTelemetry(world);
    {
      const auto &budget = EmergeCoordinator->GetLastBudget();
      world.PhysicsTelemetryData.MeshScheduleFinal = budget.MaxMeshSchedule;
      world.PhysicsTelemetryData.MeshDrainFinal = budget.MaxMeshDrain;
      world.PhysicsTelemetryData.MeshAdmissionMode = budget.AdmissionMode;
    }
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
    world.PhysicsTelemetryData.PostLoadRingNotReady =
        world.CountPostLoadRingNotReady();
    {
      const auto &tune = URuntimeTuning::Get();
      world.PhysicsTelemetryData.MeshCompletedN =
          static_cast<int>(world.GetMeshService().GetMeshCompletedSize());
      world.PhysicsTelemetryData.MeshCompletedCap =
          static_cast<int>(world.GetMeshService().GetMeshCompletedCapacity());
      world.PhysicsTelemetryData.MeshCompletedDiscarded =
          world.GetMeshService().GetMeshCompletedDiscardedOverflow();
      world.PhysicsTelemetryData.RelightCompletedN =
          static_cast<int>(world.GetRelightCompletedSize());
      world.PhysicsTelemetryData.RelightCompletedCap =
          static_cast<int>(world.GetRelightCompletedCapacity());
      world.PhysicsTelemetryData.RelightCompletedDiscarded =
          world.GetRelightCompletedDiscardedOverflow();
      world.PhysicsTelemetryData.DirtyN =
          static_cast<int>(world.GetMeshService().GetDirtyCount());
      world.PhysicsTelemetryData.PendingLightN =
          static_cast<int>(world.GetPendingLightBeforeMeshCount());
      // Keep demand-store upkeep at the async stage, but defer the full
      // logger-only census to the post-emerge sample below.
      world.MaintainChunkRenderDemandStore();
      world.PhysicsTelemetryData.RelightFifoN =
          world.Persistence
              ? world.Persistence->GetPendingTerrainColumnRelightCount()
              : 0;
      world.PhysicsTelemetryData.GpuPoolCapMb =
          static_cast<double>(tune.GpuVertexPoolMaxMb);
      world.PhysicsTelemetryData.BufferExpandEvents = tune.BufferExpandEvents;
      if (Streamer)
      {
        world.PhysicsTelemetryData.KeepMarginEff =
            Streamer->GetKeepRenderDistance() -
            Streamer->GetVisualRenderDistance();
      }
    }
    if (Streamer)
    {
      const int v = Streamer->GetVisualRenderDistance();
      const int k = Streamer->GetKeepRenderDistance();
      world.PhysicsTelemetryData.VisualCols = (2 * v + 1) * (2 * v + 1);
      world.PhysicsTelemetryData.KeepCols = (2 * k + 1) * (2 * k + 1);
    }
    world.PhysicsTelemetryData.GenBacklogTotal = gen_backlog_total;
  };

  // Physics seeds use both lanes, with far work restricted to idle windows.
  {
    // During gameplay, keep one bounded near seed when mesh debt persists.
    // Entry still gives first-paint work the entire budget under pressure.
    const bool entering = world.IsEnterLitGateActive() || world.IsEnterSessionActive();
    const int near_physics_budget = near_mesh_backlog ? (entering ? 0 : 1) : 2;
    const int far_physics_budget =
        (keep_prewarm_surplus && !near_mesh_backlog) ? 1 : 0;
    const int pending_seed = static_cast<int>(DeferredPhysicsSeedQueue.size());
    auto make_seed_budgets = [&](bool near_column)
    {
      ChunkPhysicsSeedBudgets budgets;
      // Terrain commits can enqueue a large cold fluid frontier burst.
      // When the queue is long or the frame is already hot, seed only a tiny
      // subset and let later frames continue the scan instead of spiking
      // phys_ms.
      const bool hot_frame = frame_ms > 16.0 || pending_seed > 32;
      const bool cold_backlog = near_mesh_backlog || pending_seed > 96 || gen_backlog_total > 0;
      if (hot_frame)
      {
        if (near_column)
        {
          budgets.MaxColumnsPerCommit = 1;
          budgets.MaxLiquidEnqueuePerCommit = 24;
        }
        else if (keep_prewarm_surplus && !near_mesh_backlog)
        {
          budgets.MaxColumnsPerCommit = 1;
          budgets.MaxLiquidEnqueuePerCommit = 8;
        }
        else
        {
          budgets.MaxColumnsPerCommit = 0;
          budgets.MaxLiquidEnqueuePerCommit = 0;
        }
      }
      if (cold_backlog)
      {
        budgets.MaxColumnsPerCommit =
            std::min(budgets.MaxColumnsPerCommit, near_column ? 1 : 0);
        budgets.MaxLiquidEnqueuePerCommit =
            std::min(budgets.MaxLiquidEnqueuePerCommit, near_column ? 8 : 0);
        if (!near_column && keep_prewarm_surplus && !near_mesh_backlog)
        {
          budgets.MaxColumnsPerCommit =
              std::max(budgets.MaxColumnsPerCommit, 1);
          budgets.MaxLiquidEnqueuePerCommit =
              std::max(budgets.MaxLiquidEnqueuePerCommit, 8);
        }
      }
      return budgets;
    };
    const auto physics_t0 = std::chrono::high_resolution_clock::now();
    const auto deadline_at = [main_t0](double offset_ms)
    {
      return main_t0 + std::chrono::duration_cast<std::chrono::high_resolution_clock::duration>(
          std::chrono::duration<double, std::milli>(offset_ms));
    };
    const double far_seed_budget_ms = entering ? near_budget_ms + kFarStreamingBudgetMs :
        std::min(stream_budget_ms, near_budget_ms + kFarStreamingBudgetMs);
    DrainTerrainPhysicsSeeds(world, focus_horiz, focus_radius,
        {near_physics_budget, make_seed_budgets(true), deadline_at(near_budget_ms)},
        {far_physics_budget, make_seed_budgets(false), deadline_at(far_seed_budget_ms)});
    world.PhysicsTelemetryData.CommitPhysicsMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - physics_t0)
            .count();
  }

  // Shore seal: deferred IntraChunk (if populate skipped) + LiveShoreAir.
  // Cap count+wall time — multi×100–400ms seals/frame were CB hole spikes.
  // Never zero the budget on hot frames: that starved the queue entirely
  // (commit_seal_ms≡0) and deferred work into worse bursts.
  {
    const bool underfeet_pending =
        world.HasPendingLightBeforeMeshNear(focus_horiz, /*radius=*/1) ||
        world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), focus_ground, /*radius=*/1);
    const bool shore_focus_holes =
        near_mesh_backlog ||
        world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius);
    const bool hole_pressure = shore_focus_holes || underfeet_pending;
    // Holes: do not start ShoreAir/IntraChunk on main — a single seal was
    // 200–470ms (CB spike_holes). Drain only on healthy frames; ShoreAir is
    // now 2-pass (was 8) so healthy drains stay cheaper.
    int near_shore_budget = hole_pressure ? 0 : (frame_ms > 16.0 ? 1 : 2);
    const double shore_wall_budget_ms = 10.0;
    const double seal_ms_before = world.PhysicsTelemetryData.CommitSealMs;
    const int far_shore_budget = (keep_prewarm_surplus && !underfeet_pending &&
                                  !hole_pressure && frame_ms <= 16.0)
                                     ? 1
                                     : 0;
    int near_done = 0;
    int far_done = 0;
    auto shore_exhausted = [&]()
    {
      return near_exhausted() || (world.PhysicsTelemetryData.CommitSealMs -
                                  seal_ms_before) >= shore_wall_budget_ms;
    };
    for (auto it = DeferredShoreSealQueue.begin();
         it != DeferredShoreSealQueue.end() && near_done < near_shore_budget &&
         !shore_exhausted();)
    {
      if (!is_near_column(*it))
      {
        ++it;
        continue;
      }
      // Serving erases the entry: go on from the same place in the queue.
      const auto at = it - DeferredShoreSealQueue.begin();
      ServeTerrainShoreSeal(world, *it, true);
      it = DeferredShoreSealQueue.begin() + at;
      ++near_done;
    }
    for (auto it = DeferredShoreSealQueue.begin();
         it != DeferredShoreSealQueue.end() && far_done < far_shore_budget &&
         !shore_exhausted();)
    {
      if (is_near_column(*it))
      {
        ++it;
        continue;
      }
      // Serving erases the entry: go on from the same place in the queue.
      const auto at = it - DeferredShoreSealQueue.begin();
      ServeTerrainShoreSeal(world, *it, false);
      it = DeferredShoreSealQueue.begin() + at;
      ++far_done;
    }
  }

  const bool near_stream_budget_exhausted = near_exhausted();
  {
    const auto io_t0 = std::chrono::high_resolution_clock::now();
    AsyncChunkIoTickMetrics io_metrics;
    if (near_stream_budget_exhausted)
    {
      // Even on a hot frame, let cheap disk slices share one time budget.
      // Publishing one slice per frame can strand a whole light dependency
      // column behind hundreds of already decoded slices. The drain checks
      // elapsed time between applies and returns any unused results.
      io_metrics = world.Persistence->TickAsyncChunkIo(
          world, /*max_slice_applies_override=*/4, /*max_apply_ms=*/2.5,
          terrain_limit, entry_reserve);
    }
    else
    {
      io_metrics = world.Persistence->TickAsyncChunkIo(world, 0, 0.0, terrain_limit, entry_reserve);
    }
    world.PhysicsTelemetryData.AsyncChunkIoDrainMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - io_t0)
            .count();
    auto &io_telem = world.PhysicsTelemetryData;
    io_telem.AsyncChunkIoTickWallMs += io_metrics.tick_wall_ms;
    io_telem.AsyncChunkIoUnattributedMs += io_metrics.unattributed_ms;
    io_telem.AsyncChunkIoLightFlagsResultDrainMs +=
        io_metrics.light_flags_result_drain_ms;
    io_telem.AsyncChunkIoQueueSnapshotMs += io_metrics.queue_snapshot_ms;
    io_telem.AsyncChunkIoDiscardCancelledMs += io_metrics.discard_cancelled_ms;
    io_telem.AsyncChunkIoResultSelectionMs += io_metrics.result_selection_ms;
    io_telem.AsyncChunkIoResultSelectionMutexWaitMs +=
        io_metrics.result_selection_mutex_wait_ms;
    io_telem.AsyncChunkIoResultSelectionMutexHeldMs +=
        io_metrics.result_selection_mutex_held_ms;
    io_telem.AsyncChunkIoResultProcessingMs += io_metrics.result_processing_ms;
    io_telem.AsyncChunkIoWorldApplyMs += io_metrics.world_apply_ms;
    io_telem.AsyncChunkIoColumnFinalizeMs += io_metrics.column_finalize_ms;
    io_telem.AsyncChunkIoResultRequeueMs += io_metrics.result_requeue_ms;
    io_telem.AsyncChunkIoResultRequeueMutexWaitMs +=
        io_metrics.result_requeue_mutex_wait_ms;
    io_telem.AsyncChunkIoResultRequeueMutexHeldMs +=
        io_metrics.result_requeue_mutex_held_ms;
    io_telem.AsyncChunkIoLoadResultPushMutexWaitMs +=
        io_metrics.load_result_push_mutex_wait_ms;
    io_telem.AsyncChunkIoLoadResultPushMutexHeldMs +=
        io_metrics.load_result_push_mutex_held_ms;
    io_telem.AsyncChunkIoLoadResultPushMutexWaitMaxMs =
        (std::max)(io_telem.AsyncChunkIoLoadResultPushMutexWaitMaxMs,
                   io_metrics.load_result_push_mutex_wait_max_ms);
    io_telem.AsyncChunkIoLoadResultPushMutexHeldMaxMs =
        (std::max)(io_telem.AsyncChunkIoLoadResultPushMutexHeldMaxMs,
                   io_metrics.load_result_push_mutex_held_max_ms);
    io_telem.AsyncChunkIoSaveDrainMs += io_metrics.save_drain_ms;
    io_telem.AsyncChunkIoLightFlagsSaveMs += io_metrics.light_flags_save_ms;
    io_telem.AsyncChunkIoLightFlagsSnapshotMs +=
        io_metrics.light_flags_snapshot_ms;
    io_telem.AsyncChunkIoLightFlagsEnqueueMs +=
        io_metrics.light_flags_enqueue_ms;
    if (io_metrics.light_flags_saved_revision != 0)
    {
      io_telem.AsyncChunkIoLightFlagsCompleteColumnsN =
          static_cast<int>(io_metrics.light_flags_complete_columns_n);
      io_telem.AsyncChunkIoLightFlagsSavedRevision =
          io_metrics.light_flags_saved_revision;
    }
    if (io_metrics.light_flags_result_count > 0)
    {
      io_telem.AsyncChunkIoLightFlagsLastResultRevision =
          io_metrics.light_flags_last_result_revision;
      io_telem.AsyncChunkIoLightFlagsLastResultSuccess =
          io_metrics.light_flags_last_result_success;
      io_telem.AsyncChunkIoLightFlagsWorkerQueueWaitMs =
          io_metrics.light_flags_worker_queue_wait_ms;
      io_telem.AsyncChunkIoLightFlagsWorkerServiceMs =
          io_metrics.light_flags_worker_service_ms;
    }
    io_telem.AsyncChunkIoLoadResultPushN +=
        static_cast<int>(io_metrics.load_result_push_n);
    io_telem.AsyncChunkIoCancelledDiscardN +=
        static_cast<int>(io_metrics.cancelled_discard_n);
    io_telem.AsyncChunkIoReadyLoadsBeforeN +=
        static_cast<int>(io_metrics.ready_loads_before_n);
    io_telem.AsyncChunkIoSelectedLoadsN +=
        static_cast<int>(io_metrics.selected_loads_n);
    io_telem.AsyncChunkIoProcessedLoadsN +=
        static_cast<int>(io_metrics.processed_loads_n);
    io_telem.AsyncChunkIoRequeuedLoadsN +=
        static_cast<int>(io_metrics.requeued_loads_n);
    io_telem.AsyncChunkIoAppliedSlicesN +=
        static_cast<int>(io_metrics.applied_slices_n);
    io_telem.AsyncChunkIoSavesProcessedN +=
        static_cast<int>(io_metrics.saves_processed_n);
    io_telem.AsyncChunkIoLoadPendingJobsN =
        static_cast<int>(io_metrics.load_pending_jobs_n);
    io_telem.AsyncChunkIoLoadActiveJobsN =
        static_cast<int>(io_metrics.load_active_jobs_n);
    io_telem.AsyncChunkIoLoadWorkersN =
        static_cast<int>(io_metrics.load_workers_n);
    io_telem.AsyncChunkIoBackgroundPendingJobsN =
        static_cast<int>(io_metrics.background_pending_jobs_n);
    io_telem.AsyncChunkIoBackgroundActiveJobsN =
        static_cast<int>(io_metrics.background_active_jobs_n);
    io_telem.AsyncChunkIoBackgroundWorkersN =
        static_cast<int>(io_metrics.background_workers_n);
    io_telem.AsyncChunkIoLoadResultQueueDepthN =
        static_cast<int>(io_metrics.load_result_queue_depth_n);
    io_telem.AsyncChunkIoSaveResultQueueDepthN =
        static_cast<int>(io_metrics.save_result_queue_depth_n);
    io_telem.AsyncChunkIoApplyTimeBudgetHit +=
        io_metrics.apply_time_budget_hit ? 1 : 0;
  }
  const bool async_bg = procedural.AsyncRelight &&
                        !world.IsLightingRelightDeferred() &&
                        world.AllowsAsyncLighting();
  int bg_budget = async_bg ? (pending_bg > 24 ? 3 : (pending_bg > 8 ? 2 : 1))
                           : (pending_bg > 12 ? 2 : (pending_bg > 0 ? 1 : 0));

  const double flat_ms = world.GetMeshService().GetLastFlatRebuildMs();
  const auto now = std::chrono::steady_clock::now();
  if (gLastBgRelightBacklogTs == std::chrono::steady_clock::time_point{})
  {
    gLastBgRelightBacklogTs = now;
    gLastBgRelightBacklog = pending_bg;
  }
  else if (now - gLastBgRelightBacklogTs >=
           std::chrono::milliseconds(kRelightBacklogStuckWindowMs))
  {
    if (pending_bg >= gLastBgRelightBacklog)
    {
      gBgRelightClampUntil =
          now + std::chrono::milliseconds(kRelightBgClampCooldownMs);
    }
    gLastBgRelightBacklog = pending_bg;
    gLastBgRelightBacklogTs = now;
  }
  if ((frame_ms > kBadFrameMs || flat_ms > 16.0) && !near_mesh_backlog &&
      !world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius))
  {
    bg_budget = std::max(0, bg_budget / 2);
  }
  const bool near_pending_light =
      world.HasPendingLightBeforeMeshNear(focus_horiz, focus_radius);
  const bool underfeet_pending_light =
      world.HasPendingLightBeforeMeshNear(focus_horiz, /*radius=*/1);
  // Stuck clamp must not starve near first-light / visible holes / underfeet.
  if (now < gBgRelightClampUntil && !near_mesh_backlog && !near_pending_light &&
      !underfeet_pending_light)
  {
    bg_budget = pending_bg > 0 ? std::min(std::max(bg_budget, 1), 1) : 0;
  }
  // Far-budget gate may throttle prewarm, but must not cancel lighting for
  // already-committed columns: meshes built at light=0 stay black forever.
  // Also never zero budget when underfeet still awaits first light — Promote
  // below requeues work after pending_bg was snapshotted as 0.
  if (far_exhausted() && !near_mesh_backlog &&
      pending_bg == 0 && !underfeet_pending_light)
  {
    bg_budget = 0;
  }
  if (pending_bg > 0)
  {
    bg_budget = std::max(bg_budget, 1);
    // Idle/FPS-recovered frames: catch up lighting instead of idling black.
    if (!near_mesh_backlog && frame_ms <= kBadFrameMs)
    {
      bg_budget = std::max(bg_budget, pending_bg > 16 ? 4 : 2);
    }
  }
  // Underfeet awaiting light: drain hard while FPS is healthy (logs showed
  // relight_drain≈0 with empty feet at ~100 FPS).
  if (underfeet_pending_light)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 2);
  }
  else if (pending_bg > 0 && (near_mesh_backlog || near_pending_light))
  {
    bg_budget = std::max(bg_budget, pending_bg > 8 ? 3 : 2);
  }
  // Standing in a dark focus pocket: pending_light stays ~30 while wall~14ms
  // because far remesh kept workers busy and bg drain stayed tiny.
  world.ReconcileAsyncRelightColumnInFlight();
  const int pending_light_n =
      static_cast<int>(world.GetPendingLightBeforeMeshCount());
  if (near_pending_light && frame_ms <= kBadFrameMs)
  {
    bg_budget = std::max(bg_budget, 2);
  }
  // Pressure valve: pending_light>~15 kept focus holes permanently open.
  // Capture is main-thread — keep floors tiny; hard_cap below is authoritative.
  if (pending_light_n > 15)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 2 : 3);
  }
  else if (pending_light_n > 10)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 2);
  }
  bg_budget = std::max(bg_budget, pressure.bg_budget_floor);
  // Focus pending stuck while wall healthy: enqueue more async relight jobs
  // (DrainRelightQueues is cheap; MarkRelit is what clears PendingLight).
  const int pending_light_focus_n =
      world.CountPendingLightBeforeMeshNear(focus_horiz, pending_pl_radius);
  const int dark_face_near_n = world.GetPhysicsTelemetry().DarkFaceNearN;
  const int black_sticky_focus =
      world.CountBlackStickyFocusMeshes(focus_horiz, focus_radius);
  // Manual flight: pending_focus climbed while relight_drain≈0 on hitch —
  // keep a floor even when wall>24 so light debt cannot balloon forever.
  // Count floors are Capture-enqueue caps (main-thread). Keep them small —
  // wall time is enforced in DrainRelightQueues; large counts still burn
  // Capture before the first elapsed check (manual 220018: 15–52s).
  if (pending_light_focus_n > 40)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 2 : 4);
  }
  else if (pending_light_focus_n > 15)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 2 : 4);
  }
  else if (pending_light_focus_n > 8)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 3);
  }
  else if (pending_light_focus_n > 4)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 2);
  }
  else if (pending_light_focus_n > 0 && frame_ms <= kBadFrameMs)
  {
    bg_budget = std::max(bg_budget, 2);
  }
  if (pending_light_focus_n > 0 && dark_face_near_n > 500)
  {
    // Standing by black faces while focus pending exists: accelerate relight
    // capture so PendingLight columns do not keep dark meshes for many periods.
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 3 : 4);
  }
  // Era18 I-L2 / Era19 FrameStreamingBudget: VB bg floor via single Evaluate.
  const int visible_black_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
  const int mesh_async_n = world.GetMeshService().GetAsyncInFlightCount();
  const bool missing_focus_mesh =
      world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
          world.GetBlockWorld(), focus_ground, focus_radius);
  const bool moving_now_early =
      world.GetLastMovementSpeed() > procedural.MovementPrefetchThreshold;
  const auto &tune_budget = URuntimeTuning::Get();
  constexpr float kHotFrameMs = 80.0f;
  const int async_queued_budget =
      Streamer ? Streamer->GetLastFrameStats().asyncQueuedThisFrame
               : world.PhysicsTelemetryData.StreamAsyncQueued;
  const int void_n_budget = world.PhysicsTelemetryData.DarkFaceVoidNearN;
  const int vb_no_ticket_n = world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
  const FrameStreamingBudgetDecision early_budget =
      EvaluateFrameStreamingBudget(FrameStreamingBudgetInput{
          frame_ms, kBadFrameMs, kHotFrameMs, missing_focus_mesh,
          world.PhysicsTelemetryData.UnfinishedVisual, visible_black_n,
          pending_light_focus_n, moving_now_early,
          tune_budget.Era18VbCaptureFloor, tune_budget.Era18VbBgBudgetFloor,
          tune_budget.MissFirstFrameBudget, gen_backlog_total,
          async_queued_budget, void_n_budget, vb_no_ticket_n,
          world.IsEnterFovLitPassActive(),
          world.PhysicsTelemetryData.PostLoadRingNotReady > 0,
          world.PhysicsTelemetryData.IngressDebtLevel,
          world.PhysicsTelemetryData.MissHoriz});
  if (early_budget.apply_vb_bg_floor)
  {
    const auto &telem_bp = world.GetPhysicsTelemetry();
    const int fifo_soft = tune_budget.RelightFifoSoftCap;
    if (!ShouldSuppressProducerBoostWhenConsumerBoundP9(
            telem_bp.RelightApplyNPrev, telem_bp.RelightFifoN, fifo_soft,
            static_cast<ApplyBinding>(telem_bp.ApplyBindingPrev),
            telem_bp.RelightApplyNPrev > 0
                ? telem_bp.RelightApplyLightMsPrev /
                      static_cast<double>(telem_bp.RelightApplyNPrev)
                : 0.0,
            static_cast<double>(tune_budget.MissReservedMs),
            static_cast<int>(world.GetRelightCompletedSize())) &&
        !ShouldKillProducerBoostOnSimHot(telem_bp.SimMsPrev))
    {
      bg_budget = std::max(bg_budget, early_budget.vb_bg_budget_floor);
    }
  }
  // Era31 I-T2: Relight carve-out under ocean heal (not stolen by emerge cap).
  // ColdWall S2a: VB-alone without PL/miss must not raise Capture floor.
  if (IsOceanHealPressure(missing_focus_mesh, void_n_budget, visible_black_n) &&
      (missing_focus_mesh || pending_light_focus_n > 0 || void_n_budget > 200))
  {
    bg_budget = std::max(bg_budget, 2);
  }
  else if (!tune_budget.MissFirstFrameBudget &&
           tune_budget.Era18VbBgBudgetFloor &&
           (visible_black_n > 0 || dark_face_near_n > 500))
  {
    // Legacy Era18: dark_face_near also keyed the floor (kill-switch gated).
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 2);
  }
  world.PhysicsTelemetryData.FrameBudgetMs = early_budget.frame_budget_ms;
  world.PhysicsTelemetryData.CaptureOverBudget =
      early_budget.capture_over_budget ? 1 : 0;
  world.PhysicsTelemetryData.HealDeferredForMiss =
      early_budget.heal_deferred_for_miss ? 1 : 0;
  const bool idle_recovery =
      world.GetLastMovementSpeed() <= procedural.MovementPrefetchThreshold &&
      (pending_light_focus_n > 0 || black_sticky_focus > 0 ||
       mesh_async_n >= 36 || missing_focus_mesh || visible_black_n > 0);
  if (idle_recovery)
  {
    bg_budget = ComputeIdleRecoveryBgBudget(IdleRecoveryBgBudgetInput{
        idle_recovery, frame_ms, kBadFrameMs, pending_light_focus_n,
        black_sticky_focus, missing_focus_mesh, mesh_async_n, bg_budget});
  }
  else if (pending_light_focus_n > 0 && frame_ms > kBadFrameMs)
  {
    bg_budget = std::max(bg_budget, 4);
  }
  const bool moving_now =
      world.GetLastMovementSpeed() > procedural.MovementPrefetchThreshold;
  if (moving_now && pending_light_focus_n > 8 && frame_ms <= kBadFrameMs)
  {
    // Was 20–32: main-thread Capture per enqueue; keep walk drain paced.
    bg_budget = std::max(bg_budget, pending_light_focus_n > 24 ? 4 : 3);
  }
  // P0 frontier ingress via FocusIngressPolicy (dedicated floor, not F2 caps).
  // Rim FirstMesh SLA: missing mesh OR clnm/ring debt → prefer admit over
  // Capture/promote thrash (manual 131234 / land_fix miss_stuck / audit16 R1).
  // Note: FocusIngressPolicy has a separate rim_first_mesh_sla (miss&&pendf>4)
  // for admit floors — this flag is Streaming bg_budget + FM pri SoT.
  const bool rim_first_mesh_sla =
      missing_focus_mesh ||
      world.PhysicsTelemetryData.ColumnLoadedNoMeshN >= 1 ||
      world.PhysicsTelemetryData.PostLoadRingNotReady > 0;
  const FocusIngressDecision ingress = EvaluateFocusIngress(FocusIngressInput{
      moving_now, missing_focus_mesh, pending_light_focus_n, mesh_async_n,
      frame_ms, world.PhysicsTelemetryData.UnfinishedVisual,
      world.PhysicsTelemetryData.DarkFaceStaleNearN,
      world.PhysicsTelemetryData.SoftDeferEmptyPlaceholderN, void_n_budget});
  if (ingress.relight_floor > 0)
  {
    bg_budget = std::max(bg_budget, ingress.relight_floor);
  }
  {
    static int enter_post_lit_frames = 999;
    if (world.IsEnterLitGateActive())
    {
      enter_post_lit_frames = 0;
    }
    else if (enter_post_lit_frames < 120)
    {
      ++enter_post_lit_frames;
    }
    if (ShouldDeferFarRelightDuringEnterBurst(enter_post_lit_frames) &&
        world.PhysicsTelemetryData.MissHoriz > 2)
    {
      bg_budget = std::min(bg_budget, 1);
    }
  }
  // Priority SLA (Cubyz-style): while missing, do not let Capture steal
  // FirstMesh. Paced 1–2 (not 0 — land_fix_P1; not 4–6 — manual 170154 softd=4
  // thrash).
  if (rim_first_mesh_sla)
  {
    bg_budget = std::min(bg_budget, moving_now ? 1 : 2);
  }
  // Era40: soft-cap FIFO stuck (completed~0) under FOV miss — keep Capture
  // floor even on hot frames / after rim SLA min (manual 194443 pendf~15).
  {
    const int fifo_n =
        world.Persistence
            ? world.Persistence->GetPendingTerrainColumnRelightCount()
            : 0;
    const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
    if (ShouldBoostRelightDrainUnderFifoMissStarve(
            fifo_n, soft_cap, world.GetAsyncRelightInFlightCount(),
            missing_focus_mesh, world.PhysicsTelemetryData.RelightApplyMsPrev))
    {
      bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 2 : 3);
    }
    const auto &rt = URuntimeTuning::Get();
    if (ShouldCruiseRedFifoLightDrain(
            world.PhysicsTelemetryData.StreamPressure, fifo_n, soft_cap,
            rt.RelightFifoAdmitFrac,
            missing_focus_mesh || world.PhysicsTelemetryData.NearMeshRepairPressure != 0,
            world.PhysicsTelemetryData.PendingLightFocus))
    {
      bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 3 : 4);
      // Era22 F3c: ocean relight debt needs stronger capture floor while
      // moving.
      const int pl_focus = world.PhysicsTelemetryData.PendingLightFocus;
      if (moving_now && pl_focus > 20 && soft_cap > 0 &&
          fifo_n >= (soft_cap / 2))
      {
        bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 4 : 6);
      }
    }
  }
  if (ingress.active && ingress.promote_once)
  {
    auto &exec = GetColumnFlowExecutor();
    const glm::ivec2 focus_xz(focus_horiz.x, focus_horiz.z);
    const glm::ivec2 witness_xz =
        RepairColumnFromMissWitness(world.PhysicsTelemetryData, focus_xz);
    const bool land_frontier =
        IsLandFrontierPressure(moving_now, void_n_budget);
    glm::ivec2 repair_xz = witness_xz;
    if (land_frontier && SoftDeferCapturePinValid &&
        SoftDeferCapturePinAge <
            LandFrontierCaptureWitnessPinFrames(void_n_budget))
    {
      repair_xz = glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz);
      // Single-owner for pin age:
      // SoftDeferCapturePinAge is advanced in the "SoftDefer Capture floor"
      // retarget section. Incrementing here would double-tick and shorten
      // pin lifetime, causing witness retarget thrash.
    }
    else if (witness_xz != focus_xz)
    {
      if (!land_frontier)
      {
        const bool visual_holes_site_a =
            world.PhysicsTelemetryData.NearMeshRepairPressure > 0;
        const int site_a_pin_horiz = SoftDeferCapturePinValid
                                         ? SoftDeferCapturePinHoriz
                                         : world.PhysicsTelemetryData.MissHoriz;
        const int site_a_pin_age =
            SoftDeferCapturePinValid ? SoftDeferCapturePinAge : 0;
        bool site_a_pin_drawable = false;
        bool site_a_pin_pending_gpu = false;
        if (SoftDeferCapturePinValid)
        {
          const glm::ivec3 pin_coord(
              SoftDeferCapturePinCx,
              SoftDeferCapturePinCy != kNoChunkSlice
                  ? SoftDeferCapturePinCy
                  : FloorDiv(world.GetPreferredLoadFocusBlock().y, CHUNK_SIZE),
              SoftDeferCapturePinCz);
          site_a_pin_drawable =
              world.GetMeshService().HasDrawableGreedyMesh(pin_coord);
          site_a_pin_pending_gpu =
              world.GetMeshService().IsPendingGpuApply(pin_coord) ||
              world.GetMeshService().IsGpuExtractInFlight(pin_coord);
        }
        const int schedule_ok_site_a =
            world.GetMeshService().GetLastMeshDirtyScheduleOkN();
        const int dirty_fm_site_a = world.GetMeshService().GetLastDirtyFmN();
        const bool fm_schedule_starved_site_a =
            dirty_fm_site_a > 0 && schedule_ok_site_a < 2;
        const bool emergency_hop_site_a =
            world.PhysicsTelemetryData.MissHoriz >= 0 &&
            world.PhysicsTelemetryData.MissHoriz <= 1 &&
            world.PhysicsTelemetryData.FocusMissingMesh > 0;
        const bool hold_miss_owner_site_a = ShouldHoldMissOwnerUntilDrawable(
            SoftDeferCapturePinValid, site_a_pin_drawable,
            emergency_hop_site_a);
        const bool miss_horiz_zero_site_a =
            world.PhysicsTelemetryData.MissHoriz == 0 &&
            world.PhysicsTelemetryData.FocusMissingMesh > 0;
        const bool block_witness_site_a = ShouldBlockWitnessCaptureRetarget(
            SoftDeferCapturePinValid,
            !site_a_pin_drawable || hold_miss_owner_site_a,
            hold_miss_owner_site_a, miss_horiz_zero_site_a);
        const bool block_pin_sla_site_a = ShouldBlockWitnessRetargetForPinSla(
            site_a_pin_age, site_a_pin_horiz, visual_holes_site_a, moving_now);
        const bool block_gpu_site_a =
            ShouldBlockCaptureRetargetForIngressGpuPending(
                site_a_pin_pending_gpu, site_a_pin_horiz, visual_holes_site_a,
                world.PhysicsTelemetryData.MissHoriz,
                fm_schedule_starved_site_a, site_a_pin_drawable);
        if (!hold_miss_owner_site_a && !block_witness_site_a &&
            !block_pin_sla_site_a && !block_gpu_site_a)
        {
          if (kI18WitnessComfortEnabled ||
              (kI18UnderfeetGraceEnabled &&
               world.PhysicsTelemetryData.MissHoriz <= 1))
          {
            const glm::ivec2 prior_xz =
                SoftDeferCapturePinValid
                    ? glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz)
                    : focus_xz;
            const glm::ivec3 prior_coord(prior_xz.x, focus_horiz.y, prior_xz.y);
            if (world.GetMeshService().HasDrawableGreedyMesh(prior_coord))
            {
              WitnessColumnGrace = {prior_xz, kI18UnderfeetGraceFrames};
              world.GetMeshService().SetWitnessSwapGrace(
                  prior_xz, kI18UnderfeetGraceFrames);
            }
          }
          // FZ2.7-P15a: Site A ingress count (also bumps legacy total).
          ++world.PhysicsTelemetryData.SoftDeferIngressWitnessN;
          ++world.PhysicsTelemetryData.SoftDeferWitnessRetarget;
          world.PhysicsTelemetryData.SoftDeferWitnessHoriz =
              world.PhysicsTelemetryData.MissHoriz;
        }
      }
      else
      {
        SoftDeferCapturePinValid = true;
        SoftDeferCapturePinCx = witness_xz.x;
        SoftDeferCapturePinCz = witness_xz.y;
        SoftDeferCapturePinHoriz = world.PhysicsTelemetryData.MissHoriz;
        SoftDeferCapturePinAge = 0;
        SoftDeferCapturePinDrawableRun = 0;
        SoftDeferCaptureLastAgedKickAge = -1;
        SoftDeferCapturePinMaxAge =
            LandFrontierCaptureWitnessPinFrames(void_n_budget);
      }
    }
    // SOTA: enqueue only — TickMeshEmerge DrainBudget is the single owner.
    if (rim_first_mesh_sla && ingress.first_mesh_admit > 0)
    {
      exec.EnqueueForWorld(world, repair_xz, ColumnWorkKind::FirstMesh, 100);
    }
    else if (ingress.first_mesh_admit > 0)
    {
      exec.EnqueueForWorld(world, repair_xz, ColumnWorkKind::FirstMesh, 80);
    }
    if (!rim_first_mesh_sla)
    {
      exec.RequestPromoteRelight(repair_xz, 40);
    }
  }
  // TD-ARCH-030 / Era19: SoftDefer Capture floor via FrameStreamingBudget SoT.
  // (manual 130338 SoftDefer thrash; Era18 VB floor; Era19 miss-first hitch).
  {
    const int unfinished = world.PhysicsTelemetryData.UnfinishedVisual;
    const int visible_black_n_cap =
        world.GetPhysicsTelemetry().VisibleBlackFocusN;
    const int vb_no_ticket_cap =
        world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
    const auto &tune = URuntimeTuning::Get();
    const FrameStreamingBudgetDecision budget =
        EvaluateFrameStreamingBudget(FrameStreamingBudgetInput{
            frame_ms, kBadFrameMs, /*hot_frame_ms=*/80.0, missing_focus_mesh,
            unfinished, visible_black_n_cap, pending_light_focus_n, moving_now,
            tune.Era18VbCaptureFloor, tune.Era18VbBgBudgetFloor,
            tune.MissFirstFrameBudget, gen_backlog_total, async_queued_budget,
            void_n_budget, vb_no_ticket_cap, world.IsEnterFovLitPassActive(),
            world.PhysicsTelemetryData.PostLoadRingNotReady > 0,
            world.PhysicsTelemetryData.IngressDebtLevel,
            world.PhysicsTelemetryData.MissHoriz});
    world.PhysicsTelemetryData.SoftDeferCaptureBudget =
        budget.soft_defer_capture_budget;
    world.PhysicsTelemetryData.FrameBudgetMs = budget.frame_budget_ms;
    world.PhysicsTelemetryData.CaptureOverBudget =
        budget.capture_over_budget ? 1 : 0;
    world.PhysicsTelemetryData.HealDeferredForMiss =
        budget.heal_deferred_for_miss ? 1 : 0;
    if (budget.apply_vb_bg_floor)
    {
      bg_budget = std::max(bg_budget, budget.vb_bg_budget_floor);
    }
    const int floor_budget = budget.soft_defer_capture_budget;
    if (floor_budget > 0)
    {
      auto &exec = GetColumnFlowExecutor();
      const glm::ivec2 focus_xz(focus_horiz.x, focus_horiz.z);
      // Anchor on miss witness (horiz 2–3 rim), not focus — else
      // HasRepairTicket on focus blocks floor while hole never gets FirstMesh
      // (manual 191432).
      glm::ivec2 cand_xz =
          RepairColumnFromMissWitness(world.PhysicsTelemetryData, focus_xz);
      int cand_cy = kNoChunkSlice;
      int cand_horiz = world.PhysicsTelemetryData.MissHoriz;
      // Era24: SoftDefer empty stuck witness cy under miss Capture.
      if (missing_focus_mesh &&
          world.PhysicsTelemetryData.SoftDeferEmptyStuckN > 0)
      {
        cand_xz = glm::ivec2(world.PhysicsTelemetryData.SoftDeferEmptyStuckCx,
                             world.PhysicsTelemetryData.SoftDeferEmptyStuckCz);
        cand_cy = world.PhysicsTelemetryData.SoftDeferEmptyStuckCy;
        cand_horiz = world.PhysicsTelemetryData.SoftDeferEmptyStuckHoriz;
      }
      // Era27 I-A1: pin Capture witness for T frames — retarget only via
      // ShouldRetargetSoftDeferCaptureWitness (manual 224912 retarget thrash).
      glm::ivec2 repair_xz = cand_xz;
      int repair_cy = cand_cy;
      int repair_horiz = cand_horiz;
      bool did_retarget = false;
      {
        const int unf = world.PhysicsTelemetryData.UnfinishedVisual;
        const bool stuck_n =
            world.PhysicsTelemetryData.SoftDeferEmptyStuckN > 0;
        const glm::ivec2 stuck_xz(
            world.PhysicsTelemetryData.SoftDeferEmptyStuckCx,
            world.PhysicsTelemetryData.SoftDeferEmptyStuckCz);
        const bool pin_is_stuck = SoftDeferCapturePinValid && stuck_n &&
                                  SoftDeferCapturePinCx == stuck_xz.x &&
                                  SoftDeferCapturePinCz == stuck_xz.y;
        bool pinned_still = false;
        bool pin_drawable = false;
        bool pin_pending_or_inflight_gpu = false;
        if (SoftDeferCapturePinValid)
        {
          const glm::ivec3 pin_coord(
              SoftDeferCapturePinCx,
              SoftDeferCapturePinCy != kNoChunkSlice
                  ? SoftDeferCapturePinCy
                  : FloorDiv(world.GetPreferredLoadFocusBlock().y, CHUNK_SIZE),
              SoftDeferCapturePinCz);
          pin_drawable =
              world.GetMeshService().HasDrawableGreedyMesh(pin_coord);
          pin_pending_or_inflight_gpu =
              world.GetMeshService().IsPendingGpuApply(pin_coord) ||
              world.GetMeshService().IsGpuExtractInFlight(pin_coord);
          const bool pin_greedy =
              world.GetMeshService().HasGreedyMesh(pin_coord);
          const bool pin_held =
              world.GetMeshService().IsSoftDeferHeld(pin_coord);
          pinned_still =
              missing_focus_mesh && !pin_drawable && (pin_greedy || pin_held);
          if (SoftDeferCapturePinCy == kNoChunkSlice)
          {
            pinned_still = missing_focus_mesh;
          }
          if (pin_is_stuck && !pin_drawable)
          {
            pinned_still = true;
          }
          // MissOwn VB P2: brief drawable blink still counts as missing for
          // hop.
          if (pin_drawable)
          {
            ++SoftDeferCapturePinDrawableRun;
          }
          else
          {
            SoftDeferCapturePinDrawableRun = 0;
          }
          if (ShouldTreatPinAsStillMissingForHop(
                  pin_drawable, SoftDeferCapturePinDrawableRun))
          {
            pinned_still = pinned_still || missing_focus_mesh;
          }
        }
        if (pin_is_stuck)
        {
          cand_xz = stuck_xz;
          cand_cy = world.PhysicsTelemetryData.SoftDeferEmptyStuckCy;
          cand_horiz = world.PhysicsTelemetryData.SoftDeferEmptyStuckHoriz;
        }
        const bool ocean_heal = IsOceanHealPressure(
            missing_focus_mesh, world.PhysicsTelemetryData.DarkFaceVoidNearN,
            world.PhysicsTelemetryData.VisibleBlackFocusN);
        const bool land_frontier =
            IsLandFrontierPressure(moving_now, void_n_budget);
        const bool visual_holes_cap =
            world.PhysicsTelemetryData.NearMeshRepairPressure > 0;
        const bool rim_witness_idle =
            !moving_now && missing_focus_mesh &&
            world.PhysicsTelemetryData.MissHoriz >= 3 && !visual_holes_cap;
        const int schedule_ok_now =
            world.GetMeshService().GetLastMeshDirtyScheduleOkN();
        const int dirty_fm_now = world.GetMeshService().GetLastDirtyFmN();
        const bool fm_schedule_starved =
            dirty_fm_now > 0 && schedule_ok_now < 2;
        const IngressDebtLevel ingress_debt = static_cast<IngressDebtLevel>(
            world.PhysicsTelemetryData.IngressDebtLevel);
        static int periods_since_witness_retarget = 999;
        ++periods_since_witness_retarget;
        const bool better_horiz_raw = ShouldAllowBetterHorizWitnessRetarget(
            unf, cand_horiz, SoftDeferCapturePinHoriz, moving_now,
            schedule_ok_now, dirty_fm_now,
            world.PhysicsTelemetryData.MissHoriz);
        bool better_horiz = ShouldDampLandFrontierWitnessRetarget(
            land_frontier && !ocean_heal, cand_horiz,
            ShouldDampOceanCaptureRetarget(ocean_heal, cand_horiz,
                                           better_horiz_raw));
        if (ShouldRateLimitWitnessRetargetUnderDebt(
                ingress_debt, periods_since_witness_retarget, visual_holes_cap))
        {
          better_horiz = false;
        }
        if (ShouldDampWitnessRetargetOnUnfinishedCruise(moving_now, unf) ||
            (ShouldDampWitnessRetargetOnRimIdleCruise(rim_witness_idle,
                                                      cand_horiz) &&
             !fm_schedule_starved))
        {
          better_horiz = false;
        }
        if (ShouldDampWitnessRetargetOnIngressDrawable(
                pin_pending_or_inflight_gpu, pin_drawable, visual_holes_cap,
                SoftDeferCapturePinHoriz))
        {
          better_horiz = false;
        }
        // Miss Ownership SLA / VB P2: pin-until-drawable — emergency only nh≤1.
        const bool emergency_hop = world.PhysicsTelemetryData.MissHoriz >= 0 &&
                                   world.PhysicsTelemetryData.MissHoriz <= 1 &&
                                   missing_focus_mesh;
        if (ShouldHoldMissOwnerUntilDrawable(SoftDeferCapturePinValid,
                                             pin_drawable, emergency_hop))
        {
          better_horiz = false;
        }
        int pin_T = ocean_heal ? OceanCaptureWitnessPinFrames()
                    : land_frontier
                        ? LandFrontierCaptureWitnessPinFrames(void_n_budget)
                        : (SoftDeferCapturePinMaxAge > 0
                               ? SoftDeferCapturePinMaxAge
                               : kSoftDeferCaptureWitnessPinFrames);
        if (stuck_n && pinned_still)
        {
          pin_T = std::max(pin_T, 24);
        }
        if (!visual_holes_cap && moving_now && SoftDeferCapturePinHoriz >= 0 &&
            SoftDeferCapturePinHoriz <= 4)
        {
          pin_T = std::max(pin_T, kIngressCaptureWitnessPinMinAgeFrames);
        }
        // R4.6.2: on stop + ShedRim miss, do not extend pin_T past hard expire.
        if (!moving_now && world.PhysicsTelemetryData.FocusMissingMesh > 0 &&
            SoftDeferCapturePinHoriz >= 3 && SoftDeferCapturePinHoriz <= 4)
        {
          pin_T = std::min(pin_T, kIngressCaptureHardExpireFrames);
        }
        const bool hold_nh2 = ShouldHoldPinnedRelightWitness(
            SoftDeferCapturePinHoriz,
            world.IsPendingLightBeforeMesh(
                glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz)),
            missing_focus_mesh, pin_is_stuck);
        static int last_witness_vb_no_ticket = 0;
        const int vb_nt_now = world.PhysicsTelemetryData.VisibleBlackNoTicketN;
        const bool vb_no_ticket_rising = vb_nt_now > last_witness_vb_no_ticket;
        last_witness_vb_no_ticket = vb_nt_now;
        const bool miss_witness_kick = ShouldKickMissWitnessPin(
            world.PhysicsTelemetryData.MissStuckRunFrames,
            world.PhysicsTelemetryData.MeshDirtyScheduleOkN,
            SoftDeferCapturePinAge, moving_now);
        const ColumnJobStage pin_stage =
            SoftDeferCapturePinValid
                ? GetColumnFlowExecutor().GetColumnJobStage(
                      glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz))
                : ColumnJobStage::Absent;
        const bool meshing_sla_kick = ShouldKickMissWitnessOnMeshingSla(
            pin_stage, world.PhysicsTelemetryData.MissWitnessAgeFramesReport);
        const bool capture_backlog_witness =
            world.GetMeshService().GetPendingCaptureCount() >= 8;
        const bool hold_witness_pin =
            hold_nh2 &&
            (ShouldExtendWitnessPinHold(
                 SoftDeferCapturePinAge, pinned_still,
                 RelightWitnessPinHoldFrames,
                 world.PhysicsTelemetryData.MissHoriz, vb_no_ticket_rising,
                 miss_witness_kick || meshing_sla_kick) ||
             (capture_backlog_witness && SoftDeferCapturePinValid));
        const bool era27_would_retarget = ShouldRetargetSoftDeferCaptureWitness(
            SoftDeferCapturePinValid, SoftDeferCapturePinAge, pin_T,
            better_horiz, pinned_still, visual_holes_cap,
            kIngressCaptureRetargetCooldownFrames, cand_horiz,
            SoftDeferCapturePinHoriz);
        const bool retarget_allowed = !world.IsEnterSessionActive();
        const bool miss_horiz_zero_no_drawable =
            world.PhysicsTelemetryData.MissHoriz == 0 &&
            world.PhysicsTelemetryData.FocusMissingMesh > 0;
        const bool block_witness_retarget =
            !URuntimeTuning::Get().StreamSimple &&
            (ShouldBlockWitnessCaptureRetarget(
                 SoftDeferCapturePinValid, pinned_still, hold_witness_pin,
                 miss_horiz_zero_no_drawable,
                 world.PhysicsTelemetryData.RelightFifoDropNPrev > 0,
                 SoftDeferCapturePinAge, kIngressCaptureHardExpireFrames) ||
             (SoftDeferCapturePinValid &&
              pin_stage == ColumnJobStage::GpuPending && !pin_drawable &&
              SoftDeferCapturePinAge < kIngressCaptureHardExpireFrames));
        const bool block_pin_sla = ShouldBlockWitnessRetargetForPinSla(
            SoftDeferCapturePinAge, SoftDeferCapturePinHoriz, visual_holes_cap,
            moving_now);
        const bool block_ingress_gpu_pending =
            ShouldBlockCaptureRetargetForIngressGpuPending(
                pin_pending_or_inflight_gpu, SoftDeferCapturePinHoriz,
                visual_holes_cap, cand_horiz, fm_schedule_starved,
                pin_drawable);
        const bool retarget = retarget_allowed && !block_witness_retarget &&
                              !block_pin_sla && !block_ingress_gpu_pending &&
                              ShouldRetargetRelightWitness(era27_would_retarget,
                                                           hold_witness_pin);
        if (!retarget && era27_would_retarget &&
            (hold_witness_pin || block_witness_retarget || block_pin_sla ||
             block_ingress_gpu_pending))
        {
          ++world.PhysicsTelemetryData.SoftDeferCaptureRetargetBlockedN;
        }
        GetColumnFlowExecutor().SetCaptureWitnessPin(
            glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz),
            SoftDeferCapturePinValid, SoftDeferCapturePinAge, hold_witness_pin);
        if (retarget)
        {
          const bool hard_expire_hop =
              SoftDeferCapturePinAge >= kIngressCaptureHardExpireFrames;
          const int witness_grace_frames =
              capture_backlog_witness ? 30 : kI18UnderfeetGraceFrames;
          if (kI18WitnessComfortEnabled ||
              (kI18UnderfeetGraceEnabled &&
               world.PhysicsTelemetryData.MissHoriz <= 1) ||
              capture_backlog_witness)
          {
            const glm::ivec2 prior_pin_xz(SoftDeferCapturePinCx,
                                          SoftDeferCapturePinCz);
            const glm::ivec3 prior_pin_coord(
                prior_pin_xz.x,
                SoftDeferCapturePinCy != kNoChunkSlice
                    ? SoftDeferCapturePinCy
                    : FloorDiv(world.GetPreferredLoadFocusBlock().y,
                               CHUNK_SIZE),
                prior_pin_xz.y);
            if (world.GetMeshService().HasDrawableGreedyMesh(prior_pin_coord) ||
                capture_backlog_witness)
            {
              WitnessColumnGrace = {prior_pin_xz, witness_grace_frames};
              world.GetMeshService().SetWitnessSwapGrace(prior_pin_xz,
                                                         witness_grace_frames);
            }
          }
          // R4.6.2: after hard-expire hop on stop rim, PreferKick + Dirty so
          // schedule_ok is not stuck at 0 with aged watches.
          if (hard_expire_hop && !moving_now &&
              world.PhysicsTelemetryData.FocusMissingMesh > 0)
          {
            const glm::ivec3 miss_hole(world.PhysicsTelemetryData.MissCx,
                                       world.PhysicsTelemetryData.MissCy,
                                       world.PhysicsTelemetryData.MissCz);
            auto &ms = world.GetMeshService();
            if (ms.IsPendingGpuQueued(miss_hole) ||
                ms.IsPendingGpuApply(miss_hole) ||
                ms.IsPendingGpuKickedOrDispatched(miss_hole))
            {
              ms.PreferKickPendingGpuQueued(miss_hole);
            }
            ms.MarkDirtyPriority(
                miss_hole,
                MeshRevisionBumpReason::PriorityWorldStreamingRepair);
            const glm::ivec3 cand_hole(
                cand_xz.x,
                cand_cy != kNoChunkSlice
                    ? cand_cy
                    : FloorDiv(world.GetPreferredLoadFocusBlock().y,
                               CHUNK_SIZE),
                cand_xz.y);
            if (ms.IsPendingGpuQueued(cand_hole) ||
                ms.IsPendingGpuApply(cand_hole) ||
                ms.IsPendingGpuKickedOrDispatched(cand_hole))
            {
              ms.PreferKickPendingGpuQueued(cand_hole);
            }
            ms.MarkDirtyPriority(
                cand_hole,
                MeshRevisionBumpReason::PriorityWorldStreamingRepair);
          }
          periods_since_witness_retarget = 0;
          SoftDeferCapturePinValid = true;
          SoftDeferCapturePinCx = cand_xz.x;
          SoftDeferCapturePinCz = cand_xz.y;
          SoftDeferCapturePinCy = cand_cy;
          SoftDeferCapturePinHoriz = cand_horiz;
          SoftDeferCapturePinAge = 0;
          SoftDeferCapturePinDrawableRun = 0;
          SoftDeferCaptureLastAgedKickAge = -1;
          SoftDeferCapturePinMaxAge = SoftDeferCapturePinMaxAgeAfterRetarget(
              SoftDeferCapturePinMaxAge, pin_T,
              land_frontier || (stuck_n && pinned_still));
          did_retarget = (cand_xz != focus_xz);
          ++world.PhysicsTelemetryData.MissOwnerHopN;
          world.PhysicsTelemetryData.MissOwnerStableFrames = 0;
        }
        else
        {
          repair_xz = glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz);
          repair_cy = SoftDeferCapturePinCy;
          repair_horiz = SoftDeferCapturePinHoriz;
          ++SoftDeferCapturePinAge;
          if (SoftDeferCapturePinValid && !pin_drawable)
          {
            world.PhysicsTelemetryData.MissOwnerStableFrames =
                SoftDeferCapturePinAge;
          }
          // P1/P3: aged undrawn pin — PreferKick/Dirty without hop,
          // rate-limited.
          if (SoftDeferCapturePinValid && !pin_drawable &&
              SoftDeferCapturePinAge >= kIngressCaptureHardExpireFrames &&
              world.PhysicsTelemetryData.FocusMissingMesh > 0 &&
              ShouldKickAgedUndrawnPin(SoftDeferCapturePinAge,
                                       kIngressCaptureHardExpireFrames,
                                       SoftDeferCaptureLastAgedKickAge))
          {
            const glm::ivec3 pin_hole(
                SoftDeferCapturePinCx,
                SoftDeferCapturePinCy != kNoChunkSlice
                    ? SoftDeferCapturePinCy
                    : FloorDiv(world.GetPreferredLoadFocusBlock().y,
                               CHUNK_SIZE),
                SoftDeferCapturePinCz);
            auto &ms = world.GetMeshService();
            if (ms.IsPendingGpuQueued(pin_hole) ||
                ms.IsPendingGpuApply(pin_hole) ||
                ms.IsPendingGpuKickedOrDispatched(pin_hole))
            {
              ms.PreferKickPendingGpuQueued(pin_hole);
            }
            ms.MarkDirtyPriority(
                pin_hole, MeshRevisionBumpReason::PriorityWorldStreamingRepair);
            SoftDeferCaptureLastAgedKickAge = SoftDeferCapturePinAge;
          }
        }
      }
      // Era21 I-M6: under miss only FirstMesh Contains blocks Capture —
      // Relight/Remesh tickets must not starve rim FirstMesh.
      const bool has_fm =
          exec.Scheduler().Contains(repair_xz, ColumnWorkKind::FirstMesh);
      const bool has_any = exec.HasRepairTicket(repair_xz);
      if (!SoftDeferCaptureBlockedByRepairTicket(missing_focus_mesh, has_fm,
                                                 has_any))
      {
        const ColumnWorkKind kind =
            (missing_focus_mesh || budget.capture_first_mesh_only)
                ? ColumnWorkKind::FirstMesh
                : ColumnWorkKind::RelightThenMesh;
        // Phase 5.7R5: under Relight BP + Apply idle, do not CaptureFloor
        // Relight (FirstMesh miss carve still OK).
        const int fifo_n = world.PhysicsTelemetryData.RelightFifoN;
        const int apply_prev = world.PhysicsTelemetryData.RelightApplyNPrev;
        if (kind == ColumnWorkKind::RelightThenMesh &&
            RelightFifoBackpressured(fifo_n) && apply_prev == 0)
        {
          // skip Capture Relight storm
        }
        else
        {
          ++world.PhysicsTelemetryData.SoftDeferCaptureFloorHits;
          if (did_retarget)
          {
            // FZ2.7-P15a: Site B Capture retarget (also bumps legacy total).
            ++world.PhysicsTelemetryData.SoftDeferCaptureRetargetN;
            ++world.PhysicsTelemetryData.SoftDeferWitnessRetarget;
            world.PhysicsTelemetryData.SoftDeferWitnessHoriz = repair_horiz;
          }
          ColumnWorkItem item{};
          item.column = repair_xz;
          item.kind = kind;
          item.priority = 90;
          item.scan_full_focus = missing_focus_mesh;
          item.cy = repair_cy;
          exec.EnqueueForWorld(world, item);
        }
      }
    }
    else if (!missing_focus_mesh)
    {
      SoftDeferCapturePinValid = false;
      SoftDeferCapturePinAge = 0;
      SoftDeferCapturePinDrawableRun = 0;
      SoftDeferCaptureLastAgedKickAge = -1;
    }
    world.PhysicsTelemetryData.SoftDeferCapturePinAge = SoftDeferCapturePinAge;
    // Era22 P2 / Era23 I-V4 / Era26 I-O2: Capture FirstMesh KEEP under miss;
    // drain Relight when no_ticket OR void pressure; do not clamp away void
    // bg slots under rim_first_mesh_sla.
    bool void_slots_active = false;
    int void_relight_n = 0;
    {
      const int void_n = world.PhysicsTelemetryData.DarkFaceVoidNearN;
      const int vb_n = world.PhysicsTelemetryData.VisibleBlackFocusN;
      const bool void_slots =
          ShouldReserveVoidRelightSlots(void_n, vb_n, missing_focus_mesh);
      const bool ocean_heal =
          IsOceanHealPressure(missing_focus_mesh, void_n, vb_n);
      // Era31: drain under VB/ocean heal even when no_ticket=0 (autofly soft
      // fail relight_drain_near_zero_while_vb_sec).
      if (world.PhysicsTelemetryData.VisibleBlackNoTicketN > 0 || void_slots ||
          ocean_heal)
      {
        void_relight_n = void_slots ? (void_n > 400 ? 2 : 1) : 1;
        if (ocean_heal)
        {
          void_relight_n = std::max(
              void_relight_n,
              OceanVoidRelightDrainCapMoving(void_n > 200 || vb_n > 0, 2));
        }
        void_slots_active = void_slots || ocean_heal;
        bg_budget = std::max(bg_budget, void_relight_n);
        auto &exec = GetColumnFlowExecutor();
        // Phase 5.4.3 RelightMissTops: near-focus only under sticky miss+move.
        // Phase 5.5.1: also when PresentableCatchUp / visibility debt after
        // soft_force.
        int drain_n = void_relight_n;
        const bool presentable_catch_up =
            world.PhysicsTelemetryData.EnterSettleSoftForceWithDebt != 0 ||
            (world.IsEnterLitGateActive() &&
             world.CountEnterVisibilityDebt() > 0);
        if ((moving_now && world.PhysicsTelemetryData.FocusMissingMesh != 0) ||
            presentable_catch_up)
        {
          drain_n = std::min(drain_n, pending_light_focus_n > 0 ? 2 : 1);
        }
        exec.DrainIdlePendingLight(world, focus_horiz, focus_radius, drain_n,
                                   /*allow_sync=*/false, frame_ms,
                                   pending_light_focus_n, missing_focus_mesh);
      }
    }
    if (rim_first_mesh_sla)
    {
      if (ShouldPreserveVoidBgSlotsUnderRimSla(true, void_slots_active))
      {
        bg_budget = std::max(bg_budget, void_relight_n);
      }
      else
      {
        bg_budget = std::min(bg_budget, moving_now ? 1 : 2);
      }
    }
  }
  // Promote via ColumnFlow queue only — TickMeshEmerge DrainBudget owns bump.
  {
    auto &exec = GetColumnFlowExecutor();
    const glm::ivec2 focus_xz(focus_horiz.x, focus_horiz.z);
    const glm::ivec2 promote_xz = exec.ResolveRelightPromoteColumn(
        RepairColumnFromMissWitness(world.PhysicsTelemetryData, focus_xz));
    if (pending_bg > 0 || underfeet_pending_light)
    {
      exec.RequestPromoteRelight(promote_xz, 50);
    }
    if (!rim_first_mesh_sla &&
        (pending_bg > 0 || near_pending_light || pending_light_focus_n > 0))
    {
      exec.RequestPromoteRelight(promote_xz, 40);
    }
  }

  // Re-read queue depth after promote — snapshot pending_bg may have been 0.
  const int pending_bg_after =
      world.Persistence->GetPendingTerrainColumnRelightCount();
  if (pending_bg_after > 0 && underfeet_pending_light)
  {
    bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 1 : 2);
  }
  else if (pending_bg_after > 0 && bg_budget <= 0)
  {
    bg_budget = 1;
  }
  // Pending debt with empty relight FIFO: re-promote + clear lit-ready columns
  // (manual 155539: pend=2, relight_drain≈0). Frontier SoftDefer holes hitch
  // (manual 081734 wall 66–228) — do not require healthy wall when focus is
  // missing mesh, or FIFO stays empty and the hole never meshes.
  if (pending_light_focus_n > 0 && pending_bg_after == 0 &&
      (frame_ms <= kBadFrameMs || missing_focus_mesh) &&
      (idle_recovery || pending_light_focus_n > 8 || missing_focus_mesh ||
       world.GetAsyncRelightInFlightCount() == 0))
  {
    auto &exec = GetColumnFlowExecutor();
    const glm::ivec2 focus_xz(focus_horiz.x, focus_horiz.z);
    const glm::ivec2 promote_xz = exec.ResolveRelightPromoteColumn(
        RepairColumnFromMissWitness(world.PhysicsTelemetryData, focus_xz));
    exec.RequestPromoteRelight(promote_xz, rim_first_mesh_sla ? 45 : 40);
    world.ClearPendingLightAfterMeshCommitted(12);
    // Capture is main-thread: never burst 48–56 idle (manual 220018).
    // While missing: paced 1–2 (priority SLA / manual 170154 softd=4 thrash).
    const int hole_cap =
        rim_first_mesh_sla
            ? (moving_now ? 1 : 2)
            : (moving_now ? 2
                          : ((missing_focus_mesh && mesh_async_n < 8) ? 4 : 3));
    bg_budget = std::max(bg_budget,
                         std::min(hole_cap, pending_light_focus_n +
                                                (missing_focus_mesh ? 1 : 0)));
  }
  // Hard cap Capture enqueue every frame (move + idle). Sync path must stay 0
  // while walking; async Capture still costs hundreds of ms per column.
  if (!async_bg)
  {
    if (moving_now)
    {
      bg_budget = 0;
    }
    else
    {
      bg_budget = std::min(bg_budget, 1);
    }
  }
  else
  {
    // I7: calm stand with remesh debt but no holes — Capture inflates stream
    // (manual calm stream~46 with fd flat). Prefer remesh drain over Capture.
    // P1: lower fd threshold (24→8) once miss is clear so stand stream stays
    // ≤18 without starving rim FirstMesh (missing_focus_mesh excluded).
    const int unfinished_vis = world.PhysicsTelemetryData.UnfinishedVisual;
    const bool calm_fd_plateau =
        !moving_now && !missing_focus_mesh && unfinished_vis <= 0 &&
        pending_light_focus_n == 0 &&
        world.PhysicsTelemetryData.FocusDirtyChunks > 8;
    const int hard_cap =
        moving_now
            ? ((missing_focus_mesh && pending_light_focus_n > 0)
                   // SoftDefer FOV holes: keep Capture hot even if async
                   // already fed (pending plateaus at ~12 while holes stick).
                   ? (frame_ms > kBadFrameMs
                          ? 3
                          : (pending_light_focus_n > 8 ? 6 : 4))
                   : (frame_ms > kBadFrameMs ? 1 : 2))
            : (calm_fd_plateau ? (frame_ms > kBadFrameMs ? 0 : 1)
                               : (frame_ms > kBadFrameMs ? 2 : 3));
    int capture_cap = hard_cap;
    if (moving_now)
    {
      const int sched_ok = world.GetMeshService().GetLastMeshDirtyScheduleOkN();
      const int eff_cap =
          world.GetMeshService().GetLastFirstMeshScheduleEffectiveCap();
      const int consumer_floor = std::max(2, eff_cap > 0 ? eff_cap : 2);
      if (sched_ok < consumer_floor)
      {
        capture_cap = std::min(capture_cap, 1);
      }
    }
    bg_budget = std::min(bg_budget, capture_cap);
    // Era40 miss exception: do not let hard_cap squash soft-cap starve boost.
    {
      const int fifo_n =
          world.Persistence
              ? world.Persistence->GetPendingTerrainColumnRelightCount()
              : 0;
      const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
      if (ShouldBoostRelightDrainUnderFifoMissStarve(
              fifo_n, soft_cap, world.GetAsyncRelightInFlightCount(),
              missing_focus_mesh,
              world.PhysicsTelemetryData.RelightApplyMsPrev))
      {
        bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 2 : 3);
      }
      const auto &rt = URuntimeTuning::Get();
      if (ShouldCruiseRedFifoLightDrain(
              world.PhysicsTelemetryData.StreamPressure, fifo_n, soft_cap,
              rt.RelightFifoAdmitFrac,
              missing_focus_mesh || world.PhysicsTelemetryData.NearMeshRepairPressure != 0,
              world.PhysicsTelemetryData.PendingLightFocus))
      {
        bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 3 : 4);
        // Era22 F3c: ocean relight debt needs stronger capture floor while
        // moving.
        const int pl_focus = world.PhysicsTelemetryData.PendingLightFocus;
        if (moving_now && pl_focus > 20 && soft_cap > 0 &&
            fifo_n >= (soft_cap / 2))
        {
          bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 4 : 6);
        }
      }
    }
    if (LastMemoryDecision.capture_hard_cap >= 0)
    {
      bg_budget = std::min(bg_budget, LastMemoryDecision.capture_hard_cap);
    }
    // FP-E0.3: stop-phase VB drain — dedicated Capture budget while VB debt
    // remains. R4.6.2: when focus miss + FM watches, prefer ConsumeGpu heal
    // over VB inflate.
    if (!moving_now)
    {
      static int stop_vb_budget_frames = 0;
      const int vb_nt = world.PhysicsTelemetryData.VisibleBlackNoTicketN;
      const int vb_focus = world.PhysicsTelemetryData.VisibleBlackFocusN;
      if (vb_nt > 0 || vb_focus >= 20)
      {
        ++stop_vb_budget_frames;
      }
      else
      {
        stop_vb_budget_frames = 0;
      }
      const bool miss_heal_first =
          world.PhysicsTelemetryData.FocusMissingMesh > 0 &&
          world.GetMeshService().GetCache().GetFmDirtyGpuWatchCount() > 0;
      if (stop_vb_budget_frames > 0 && !miss_heal_first)
      {
        bg_budget = std::max(bg_budget, frame_ms > kBadFrameMs ? 4 : 6);
        world.PhysicsTelemetryData.StopVbBudgetActive = 1;
        world.PhysicsTelemetryData.StopVbDrainFrames =
            std::max(world.PhysicsTelemetryData.StopVbDrainFrames,
                     stop_vb_budget_frames);
      }
      else if (stop_vb_budget_frames > 0 && miss_heal_first)
      {
        // Cap VB drain so it does not starve emerge finish budget.
        stop_vb_budget_frames = std::min(stop_vb_budget_frames, 48);
        world.PhysicsTelemetryData.StopVbBudgetActive = 0;
        world.PhysicsTelemetryData.StopVbDrainFrames =
            std::max(world.PhysicsTelemetryData.StopVbDrainFrames,
                     stop_vb_budget_frames);
      }
      else
      {
        world.PhysicsTelemetryData.StopVbBudgetActive = 0;
      }
    }
    // P10: after hard_cap, restore Completed-empty fifo refill floor.
    {
      const int fifo_n =
          world.Persistence
              ? world.Persistence->GetPendingTerrainColumnRelightCount()
              : 0;
      const int completed_n = static_cast<int>(world.GetRelightCompletedSize());
      const int inflight_n = world.GetAsyncRelightInFlightCount();
      const auto &rt = URuntimeTuning::Get();
      const double unit =
          world.PhysicsTelemetryData.RelightApplyNPrev > 0
              ? world.PhysicsTelemetryData.RelightApplyMsPrev /
                    static_cast<double>(
                        world.PhysicsTelemetryData.RelightApplyNPrev)
              : world.PhysicsTelemetryData.RelightApplyMsPrev;
      bg_budget = RelightCaptureBgFloorForFifoStarve(
          bg_budget, fifo_n, rt.RelightFifoSoftCap, completed_n, inflight_n,
          unit);
      bg_budget = ClampCaptureBgAfterSimKill(
          bg_budget,
          ShouldKillProducerBoostOnSimHot(world.PhysicsTelemetryData.SimMsPrev),
          completed_n, fifo_n);
    }
  }
  // Enter / spawn-ring SLA: drain pending before idle-head samples.
  if (ShouldBoostFocusRelight(
          world.IsEnterLitGateActive() || world.NeedsEnterGameMeshWarmup() ||
              world.NeedsSpawnRingCatchUp() ||
              world.GetEnterGameMeshBurstFrames() > 0,
          moving_now, pending_light_focus_n, frame_ms <= kBadFrameMs))
  {
    bg_budget = std::max(bg_budget, 6);
  }
  // Phase 5.4.3 RelightMissTops: soft-cap DrainRelightQueues under sticky miss
  // while moving (cut far/bg first; enter boost above still wins).
  // Phase 5.5.1: PresentableCatchUp also caps hinterland relight for mesh
  // priority.
  const bool presentable_catch_up =
      world.PhysicsTelemetryData.EnterSettleSoftForceWithDebt != 0;
  if (((moving_now && world.PhysicsTelemetryData.FocusMissingMesh != 0) ||
       presentable_catch_up) &&
      !world.IsEnterLitGateActive() && !world.NeedsEnterGameMeshWarmup())
  {
    bg_budget = std::min(bg_budget, 1);
  }

  {
    const auto relight_t0 = std::chrono::high_resolution_clock::now();
    world.Persistence->DrainTerrainColumnRelights(world, bg_budget);
    const double capture_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - relight_t0)
            .count();
    world.PhysicsTelemetryData.RelightCaptureMs += capture_ms;
    world.PhysicsTelemetryData.RelightDrainMs += capture_ms;
  }
  finish_telemetry();
  const double async_elapsed_ms = elapsed_main_ms();
  world.PhysicsTelemetryData.AsyncChunkPostSchedulerMs =
      std::max(0.0, async_elapsed_ms -
                        world.PhysicsTelemetryData.AsyncChunkPreSchedulerMs -
                        world.PhysicsTelemetryData.AsyncChunkSchedulerTickMs);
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
  GetColumnFlowExecutor().BindDecideWorld(&world);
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
  GetColumnFlowExecutor().BindDecideWorld(&world);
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
  if (auto camera = world.GetCurrentUserCamera())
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

    // Optional adaptive RD under streaming pressure (hysteresis).
    PhysMsEma = PhysMsEma <= 0.0
                    ? world.GetPhysicsTelemetry().PhysicsStepMs
                    : (0.85 * PhysMsEma +
                       0.15 * world.GetPhysicsTelemetry().PhysicsStepMs);
    if (render.AdaptiveRenderDistance)
    {
      if (AdaptiveEffectiveRd < 0)
      {
        AdaptiveEffectiveRd = effectiveRenderDistance;
      }
      // Adaptive owns mesh RD ceiling (altitude/base). Memory Green must not
      // raise it — that re-expanded after dirty shrink (manual 120407 thrash).
      // Shrink @64 (overload demote). Expand @48 / PhysMs<28 with gap so
      // cruise dirty~70 holds demoted RD without Memory mesh+1 fight; Keep
      // freeze (baseline_visual_rd) stops Keep≫Visual wall/side-black.
      // Do NOT raise shrink to 96 — that kept Visual=5 under dirty~70 and
      // blew AF wall/clnm (rim_regress_fix_cold 173732).
      const int rd_ceiling = rd_base;
      const size_t dirty = meshService.GetDirtyCount();
      const int gen_backlog_total =
          ChunkScheduler ? ChunkScheduler->GetGenBacklogTotal() : 0;
      const auto now = std::chrono::steady_clock::now();
      const double since_adjust =
          AdaptiveRdLastAdjust.time_since_epoch().count() == 0
              ? kAdaptiveRdHysteresisSec
              : std::chrono::duration<double>(now - AdaptiveRdLastAdjust)
                    .count();
      if (since_adjust >= kAdaptiveRdHysteresisSec)
      {
        int next = AdaptiveEffectiveRd;
        if (dirty > 64 || gen_backlog_total > 12 || PhysMsEma > 40.0)
        {
          next = std::max(kAdaptiveRdMin, AdaptiveEffectiveRd - 1);
        }
        else if (AdaptiveEffectiveRd < rd_ceiling && dirty < 48 &&
                 PhysMsEma < 28.0)
        {
          // Prior-lit ring: no VisualRD expand under FM/relight debt.
          const int miss_h_ad = world.PhysicsTelemetryData.MissHoriz;
          const int dirty_fm_ad = world.PhysicsTelemetryData.DirtyFmN;
          const int schedule_ok_ad =
              world.PhysicsTelemetryData.MeshDirtyScheduleOkN;
          const int adm_ad = world.PhysicsTelemetryData.MeshAdmissionMode;
          const bool hole_drain_or_deep_ad =
              adm_ad == static_cast<int>(MeshWorkAdmission::Mode::HoleDrain) ||
              adm_ad == static_cast<int>(MeshWorkAdmission::Mode::DeepBacklog);
          const int fm_floor_ad =
              RimIngressFmScheduleFloor(true, miss_h_ad, dirty_fm_ad);
          const bool clamp_rd = ShouldClampIngressForLitConvergenceDebt(
              hole_drain_or_deep_ad, miss_h_ad, dirty_fm_ad, schedule_ok_ad,
              world.PhysicsTelemetryData.RelightFifoN, fm_floor_ad);
          if (!clamp_rd)
          {
            next = std::min(rd_ceiling, AdaptiveEffectiveRd + 1);
          }
        }
        if (next != AdaptiveEffectiveRd)
        {
          AdaptiveEffectiveRd = next;
          AdaptiveRdLastAdjust = now;
        }
      }
      AdaptiveEffectiveRd =
          std::clamp(AdaptiveEffectiveRd, kAdaptiveRdMin, rd_ceiling);
      effectiveRenderDistance = AdaptiveEffectiveRd;
    }
    else
    {
      AdaptiveEffectiveRd = -1;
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
      // Prefer FramePerf cached sample (every ~30 frames) — avoid per-tick
      // GetProcessMemoryInfo on the streaming hot path (P0b). When optional
      // perf logging is disabled, keep the MemoryBudget fallback at the same
      // low sampling rate rather than querying the OS every frame.
      sample.private_mb = UFramePerfMonitor::GetLastPrivateMb();
#ifdef _WIN32
      static double fallback_private_mb = 0.0;
      static uint64_t fallback_sample_frame = 0;
      if (sample.private_mb > 0.0)
      {
        fallback_private_mb = sample.private_mb;
        fallback_sample_frame = StreamingFrameCounter;
      }
      if (fallback_private_mb <= 0.0 ||
          StreamingFrameCounter - fallback_sample_frame >= 30)
      {
        const auto memory = ReadWindowsProcessMemory();
        if (memory.observed)
        {
          fallback_private_mb =
              static_cast<double>(memory.privateCommit) / (1024.0 * 1024.0);
          fallback_sample_frame = StreamingFrameCounter;
        }
      }
      if (sample.private_mb <= 0.0)
      {
        sample.private_mb = fallback_private_mb;
      }
#endif
      MemoryBudgetDecision decision;
      MemoryBudget.MaybeEvaluate(StreamingFrameCounter, sample,
                                 URuntimeTuning::Get(), decision);
      LastMemoryDecision = decision;
      world.PhysicsTelemetryData.MemoryPressure = decision.memory_pressure;
      int keep_margin_apply = decision.keep_margin;
      // Every frame (not only MemoryBudget eval @20f): while Adaptive is below
      // altitude base, never run Keep Green+1 — stale LastDecision otherwise
      // left margin=3 → keep_cols=225 at Visual=4 (AF v1/v2).
      if (AdaptiveEffectiveRd >= 0 && AdaptiveEffectiveRd < rd_base)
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
        if (AdaptiveEffectiveRd >= 0)
        {
          AdaptiveEffectiveRd = effectiveRenderDistance;
        }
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

    // Fog-only RD pull-in: mask unfinished gen / thrash without shrinking mesh
    // RD. Manual 161702: UnfinishedVisual max≈5 never hit threshold>8 — fog
    // lagged behind popping trees; config start_ratio=0.85 also left mid-range
    // clear. A+B water: unfinished near fluid/sea → stronger pull-in + wider
    // sky horizon. Manual 084551: do NOT pull from wall≈40 alone (cruise wall
    // often >40 → fog/trees flicker); latch hole_debt + rate-limit
    // shrink/expand. Phase B: expand/shrink/severe-wall from RuntimeTuning (not
    // SoT predicates).
    {
      const URuntimeTuning &fog_tune = URuntimeTuning::Get();
      const double kFogPullInShrinkSec =
          static_cast<double>(fog_tune.FogPullInShrinkSec);
      const double kFogPullInSevereWallMs =
          static_cast<double>(fog_tune.FogPullInSevereWallMs);
      // Shorter latch + fast decay when miss=0 (manual 130338: fog_debt=1
      // forever while unfinished refreshed 90-frame hold → opaque~279).
      constexpr int kFogHoleHoldFrames = 30;
      constexpr int kFogHoleDecayPerFrame = 3;
      int fog_rd = effectiveRenderDistance;
      int fog_margin = render.DistanceFogEndMarginBlocks;
      float fog_start_ratio = effectiveFogStartRatio;
      bool near_water_unfinished = false;
      const auto now = std::chrono::steady_clock::now();
      if (render.FogPullInEnabled)
      {
        if (FogPullInRd < 0)
        {
          FogPullInRd = fog_rd;
        }
        if (FogPullInMarginHeld < 0)
        {
          FogPullInMarginHeld = fog_margin;
        }
        if (FogPullInStartRatioHeld < 0.0f)
        {
          FogPullInStartRatioHeld = fog_start_ratio;
        }
        const auto &phys = world.PhysicsTelemetryData;
        const double wall_ms = world.GetWallFrameDelta() * 1000.0;
        const int unfinished_ahead = phys.FocusUnfinishedAhead;
        const int gpu_pending = phys.PendingGpuAppliesN;
        // Latch on near visual holes OR unfinished/VB rim debt (170548 W1) —
        // use the facing-sector unfinished count here: the all-ring census also
        // includes unrelated columns behind/outside the view and can otherwise
        // keep the water horizon fogged after the focus is ready.
        const bool hole_debt_now = ShouldLatchFogHoleDebtNow(
            phys.FocusMissingMesh, phys.MissHoriz, unfinished_ahead,
            phys.VisibleBlackFullyDarkStalledN, phys.VisibleBlackFocusN);
        const bool clear_conditions = ShouldClearFogHoleDebtLatch(
            phys.FocusMissingMesh, phys.NearMeshRepairPressure, unfinished_ahead,
            phys.VisibleBlackFullyDarkStalledN, phys.VisibleBlackFocusN);
        world.PhysicsTelemetryData.FogLatchFocusMissingMesh =
            phys.FocusMissingMesh;
        world.PhysicsTelemetryData.FogLatchMissHoriz = phys.MissHoriz;
        world.PhysicsTelemetryData.FogLatchUnfinishedAhead = unfinished_ahead;
        world.PhysicsTelemetryData.FogLatchVisibleBlackFullyDarkStalled =
            phys.VisibleBlackFullyDarkStalledN;
        world.PhysicsTelemetryData.FogLatchVisibleBlackFocus =
            phys.VisibleBlackFocusN;
        world.PhysicsTelemetryData.FogLatchNow = hole_debt_now ? 1 : 0;
        world.PhysicsTelemetryData.FogClearConditions =
            clear_conditions ? 1 : 0;
        const double debt_quiet_sec =
            FogPullInLastDebtSeen.time_since_epoch().count() == 0
                ? std::numeric_limits<double>::infinity()
                : std::chrono::duration<double>(now - FogPullInLastDebtSeen)
                      .count();
        world.PhysicsTelemetryData.FogDebtQuietMs =
            std::isfinite(debt_quiet_sec) ? debt_quiet_sec * 1000.0 : -1.0;
        if (hole_debt_now)
        {
          FogPullInHoleHoldFrames = kFogHoleHoldFrames;
          FogPullInLastDebtSeen = now;
        }
        else if (clear_conditions && debt_quiet_sec >= kFogDebtClearGraceSec)
        {
          // Keep a short wall-clock grace after the last local-debt sample so
          // intermittent probes cannot toggle the rendered fog target.
          FogPullInHoleHoldFrames = 0;
        }
        else if (debt_quiet_sec >= kFogDebtClearGraceSec &&
                 ShouldDecayFogHoleDebtHold(phys.FocusMissingMesh,
                                            FogPullInHoleHoldFrames))
        {
          FogPullInHoleHoldFrames =
              std::max(0, FogPullInHoleHoldFrames - kFogHoleDecayPerFrame);
        }
        // else: miss still >0 — hold frames steady (SoT 115048 fog thrash).
        const bool hole_debt = FogPullInHoleHoldFrames > 0;
        world.PhysicsTelemetryData.FogHoleHoldFrames = FogPullInHoleHoldFrames;
        world.PhysicsTelemetryData.FogHoleDebt = hole_debt ? 1 : 0;
        const int sea = world.GetProceduralSettings().SeaLevel;
        const glm::ivec3 camera_block = glm::ivec3(glm::floor(eye));
        const bool near_water_ctx =
            eye.y < static_cast<float>(sea) + 12.0f ||
            world.HasNearbyFluidSurface(camera_block, 24);
        near_water_unfinished =
            render.FogWaterUnfinishedBoost && hole_debt && near_water_ctx;
        int target = effectiveRenderDistance;
        int target_margin = render.DistanceFogEndMarginBlocks;
        float target_start = effectiveFogStartRatio;
        if (!hole_debt)
        {
          // Passthrough: fog mirrors Visual immediately — no rate-limit expand
          // that lagged Adaptive shrink/restore (manual 120407 thrash 4↔5).
          FogPullInRd = effectiveRenderDistance;
          FogPullInMarginHeld = render.DistanceFogEndMarginBlocks;
          FogPullInStartRatioHeld = effectiveFogStartRatio;
          fog_rd = FogPullInRd;
          fog_margin = FogPullInMarginHeld;
          fog_start_ratio = FogPullInStartRatioHeld;
        }
        else
        {
          // Cover incomplete outer ring before decor/trees pop in clear
          // mid-range.
          const int unfinished_eff = std::max(unfinished_ahead, 1);
          int pull = 1 + std::min(2, unfinished_eff / 3) +
                     (phys.NearMeshRepairPressure > 0 ? 1 : 0);
          if (near_water_unfinished)
          {
            pull += 1;
            target_margin += 24;
            target_start = std::min(target_start, render.FogWaterStartRatioCap);
          }
          else
          {
            target_start = std::min(target_start, 0.35f);
          }
          target = std::min(target, effectiveRenderDistance - pull);
          target_margin += 16 + std::min(32, unfinished_eff * 4);
          if (unfinished_ahead > 0)
          {
            target_margin += 8 + std::min(24, unfinished_ahead * 3);
          }
          // Wall alone must NOT shrink fog (cruise wall med≈80 → flicker). Only
          // reinforce while already in hole latch with real missing mesh, or on
          // severe hitch (skip when miss=0 — manual 130338 opaque plateau).
          if (phys.FocusMissingMesh > 0 &&
              (phys.StreamPressure >= 2 || wall_ms > kFogPullInSevereWallMs))
          {
            target = std::min(target, target - 1);
            target_margin += 8;
            target_start = std::min(target_start, 0.40f);
          }
          const int fog_rd_max = std::max(1, effectiveRenderDistance);
          const int fog_rd_min =
              std::min(fog_rd_max, std::max(1, render.FogRdMin));
          target = std::clamp(target, fog_rd_min, fog_rd_max);
          const double since_shrink =
              FogPullInLastShrink.time_since_epoch().count() == 0
                  ? kFogPullInShrinkSec
                  : std::chrono::duration<double>(now - FogPullInLastShrink)
                        .count();
          if (target < FogPullInRd)
          {
            // Rate-limit shrink; severe missing/facing debt may step
            // immediately. gpu_pending alone is not urgent (213546: apply queue
            // ≠ fog hole).
            const bool urgent = phys.NearMeshRepairPressure > 0 || unfinished_ahead >= 3 ||
                                (hole_debt_now && gpu_pending >= 8);
            if (urgent || since_shrink >= kFogPullInShrinkSec)
            {
              FogPullInRd = urgent ? target : std::max(target, FogPullInRd - 1);
              FogPullInLastAdjust = now;
              FogPullInLastShrink = now;
            }
          }
          // Fog never wider than Visual (also clamps after Adaptive shrink).
          FogPullInRd = std::min(FogPullInRd, effectiveRenderDistance);
          fog_rd = FogPullInRd;
          // Margin / start_ratio: snap tighter immediately under hole_debt.
          if (target_margin > FogPullInMarginHeld)
          {
            FogPullInMarginHeld = target_margin;
          }
          if (target_start < FogPullInStartRatioHeld)
          {
            FogPullInStartRatioHeld = target_start;
          }
          fog_margin = FogPullInMarginHeld;
          fog_start_ratio = FogPullInStartRatioHeld;
        }
        // Hard clamp every frame: fog RD ≤ Visual RD.
        FogPullInRd = std::min(FogPullInRd, effectiveRenderDistance);
        fog_rd = FogPullInRd;
      }
      else
      {
        FogPullInRd = -1;
        FogPullInHoleHoldFrames = 0;
        FogPullInLastDebtSeen = {};
        FogPullInMarginHeld = -1;
        FogPullInStartRatioHeld = -1.0f;
        world.PhysicsTelemetryData.FogHoleDebt = 0;
        world.PhysicsTelemetryData.FogPullInRd = 0;
        world.PhysicsTelemetryData.FogPullInMargin = 0;
        world.PhysicsTelemetryData.FogPullInStartRatio = 0.0f;
      }
      world.SetEffectiveFogRenderDistance(fog_rd);
      world.SetEffectiveFogEndMarginBlocks(fog_margin);
      world.SetNearWaterUnfinishedFog(near_water_unfinished);
      effectiveFogStartRatio = fog_start_ratio;
      const float target_horizon =
          std::min(FogHorizonBlocks(fog_rd, fog_margin),
                   RenderHorizonBlocks(effectiveRenderDistance));
      const float target_start_max = std::max(16.0f, target_horizon * 0.85f);
      const float target_start = std::clamp(
          std::max(16.0f,
                   target_horizon * std::clamp(fog_start_ratio, 0.0f, 1.0f)),
          16.0f, target_start_max);
      if (FogPresentedHorizonBlocks < 0.0f || FogPresentedStartBlocks < 0.0f)
      {
        FogPresentedHorizonBlocks = target_horizon;
        FogPresentedStartBlocks = target_start;
        FogHorizonSmoother = {target_horizon, 0.0f};
        FogStartSmoother = {target_start, 0.0f};
      }
      else
      {
        double delta_sec =
            FogPresentationLastUpdate.time_since_epoch().count() == 0
                ? 0.0
                : std::chrono::duration<double>(now - FogPresentationLastUpdate)
                      .count();
        // A suspend/resume or debugger pause must not cause a fog teleport.
        delta_sec = std::clamp(delta_sec, 0.0, 0.1);
        // Asymmetric second-order smoothing (see FogRangeSmoother.h): the wall
        // eases in/out instead of snapping, contracts moderately fast and
        // expands slowly.
        const FogRangeSmootherParams smoother_params{};
        FogPresentedHorizonBlocks = StepFogRangeSmoother(
            FogHorizonSmoother, target_horizon, static_cast<float>(delta_sec),
            smoother_params);
        FogPresentedStartBlocks = StepFogRangeSmoother(
            FogStartSmoother, target_start, static_cast<float>(delta_sec),
            smoother_params);
      }
      // Never fog past geometry that the current visual render radius can draw.
      FogPresentedHorizonBlocks =
          std::min(FogPresentedHorizonBlocks,
                   RenderHorizonBlocks(effectiveRenderDistance));
      FogPresentedStartBlocks =
          std::clamp(FogPresentedStartBlocks, 16.0f,
                     std::max(16.0f, FogPresentedHorizonBlocks * 0.85f));
      // Keep the filter state on what is actually presented (the clamps above
      // can lower it when the visual render radius shrinks).
      FogHorizonSmoother.Value = FogPresentedHorizonBlocks;
      FogStartSmoother.Value = FogPresentedStartBlocks;
      FogPresentationLastUpdate = now;
      world.SetPresentedFogRange(FogPresentedStartBlocks,
                                 FogPresentedHorizonBlocks);
      world.PhysicsTelemetryData.FogPullInRd = fog_rd;
      world.PhysicsTelemetryData.FogPullInMargin = fog_margin;
      world.PhysicsTelemetryData.FogPullInStartRatio = fog_start_ratio;
      world.PhysicsTelemetryData.FogPresentedStartBlocks =
          FogPresentedStartBlocks;
      world.PhysicsTelemetryData.FogPresentedHorizonBlocks =
          FogPresentedHorizonBlocks;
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
      static int vis_debt_cd = 0;
      static int cached_vis_debt = 0;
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
  const auto retirement = RetireUnownedColumnRecords(world, GetColumnFlowExecutor(), record_focus,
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
