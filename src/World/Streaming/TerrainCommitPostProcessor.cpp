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
#include "World/Streaming/WorldColumnRequestId.h"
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

#include "World/Streaming/TerrainCommitPostProcessor.h"

namespace cutum
{
namespace
{
constexpr float kBadFrameMs = 24.0f;
constexpr double kNearCompleteBudgetMs = 10.0;
constexpr double kFarStreamingBudgetMs = 5.0;
constexpr int kRelightBacklogStuckWindowMs = 1500;
constexpr int kRelightBgClampCooldownMs = 400;

bool IsWorldColumnSourceTraceEnabled()
{
  return WorldColumnSourceTraceEnabled();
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
  if (near_mesh_backlog && (gen_backlog_total > 6 || mesh_dirty > 96))
  {
    return gate;
  }
  if (gen_backlog_total > 16 || frame_ms > 32.0)
  {
    return gate;
  }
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
} // namespace

void UTerrainCommitPostProcessor::QueueLoadedTerrainPhysics(
    UWorldStreaming &streaming, UWorld &world, glm::ivec3 column,
    int highest_disk_cy)
{
  streaming.QueueLoadedTerrainPhysics(world, column, highest_disk_cy);
}

void UTerrainCommitPostProcessor::QueueTerrainShoreSeal(
    UWorldStreaming &streaming, glm::ivec3 column, bool needs_intra)
{
  streaming.QueueTerrainShoreSeal(column, needs_intra);
}

bool UTerrainCommitPostProcessor::ServeTerrainShoreSeal(
    UWorldStreaming &streaming, UWorld &world, glm::ivec3 column,
    bool near_column)
{
  return streaming.ServeTerrainShoreSeal(world, column, near_column);
}

bool UTerrainCommitPostProcessor::ServeNextTerrainShoreSealForSave(
    UWorldStreaming &streaming, UWorld &world)
{
  return streaming.ServeNextTerrainShoreSealForSave(world);
}

int UTerrainCommitPostProcessor::ServeAllTerrainShoreSeals(
    UWorldStreaming &streaming, UWorld &world)
{
  return streaming.ServeAllTerrainShoreSeals(world);
}

void UTerrainCommitPostProcessor::QueueTerrainPhysicsSeed(
    UWorldStreaming &streaming, glm::ivec3 section)
{
  streaming.QueueTerrainPhysicsSeed(section);
}

void UTerrainCommitPostProcessor::PublishFluidSealMutations(
    UWorldStreaming &streaming, UWorld &world,
    std::vector<glm::ivec3> changed_chunks, bool near_column)
{
  streaming.PublishFluidSealMutations(world, std::move(changed_chunks),
                                      near_column);
}

void UTerrainCommitPostProcessor::TickAsyncChunkSystems(
    UWorldStreaming &streaming, UWorld &world)
{
  streaming.TickAsyncChunkSystems(world);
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
          uint64_t &scheduler_budget_skip_frames = RuntimeState_.SchedulerBudgetSkipFrames;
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
  ColumnFlowExecutor->BeginFrame();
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
      int &ingress_stall_frames = RuntimeState_.IngressStallFrames;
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
  if (RuntimeState_.LastBgRelightBacklogTs == std::chrono::steady_clock::time_point{})
  {
    RuntimeState_.LastBgRelightBacklogTs = now;
    RuntimeState_.LastBgRelightBacklog = pending_bg;
  }
  else if (now - RuntimeState_.LastBgRelightBacklogTs >=
           std::chrono::milliseconds(kRelightBacklogStuckWindowMs))
  {
    if (pending_bg >= RuntimeState_.LastBgRelightBacklog)
    {
      RuntimeState_.BgRelightClampUntil =
          now + std::chrono::milliseconds(kRelightBgClampCooldownMs);
    }
    RuntimeState_.LastBgRelightBacklog = pending_bg;
    RuntimeState_.LastBgRelightBacklogTs = now;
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
  if (now < RuntimeState_.BgRelightClampUntil && !near_mesh_backlog && !near_pending_light &&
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
    int &enter_post_lit_frames = RuntimeState_.EnterPostLitFrames;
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
    auto &exec = world.GetColumnFlowExecutor();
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
          world.NoteUnfinishedColumnDirty(repair_xz);
          if (SoftDeferCapturePinValid)
          {
            world.NoteUnfinishedColumnDirty(
                glm::ivec2(SoftDeferCapturePinCx, SoftDeferCapturePinCz));
          }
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
      auto &exec = world.GetColumnFlowExecutor();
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
        int &periods_since_witness_retarget = RuntimeState_.PeriodsSinceWitnessRetarget;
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
        int &last_witness_vb_no_ticket = RuntimeState_.LastWitnessVbNoTicket;
        const int vb_nt_now = world.PhysicsTelemetryData.VisibleBlackNoTicketN;
        const bool vb_no_ticket_rising = vb_nt_now > last_witness_vb_no_ticket;
        last_witness_vb_no_ticket = vb_nt_now;
        const bool miss_witness_kick = ShouldKickMissWitnessPin(
            world.PhysicsTelemetryData.MissStuckRunFrames,
            world.PhysicsTelemetryData.MeshDirtyScheduleOkN,
            SoftDeferCapturePinAge, moving_now);
        const ColumnJobStage pin_stage =
            SoftDeferCapturePinValid
                ? world.GetColumnFlowExecutor().GetColumnJobStage(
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
        world.GetColumnFlowExecutor().SetCaptureWitnessPin(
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
            world.NoteUnfinishedColumnDirty(repair_xz);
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
        auto &exec = world.GetColumnFlowExecutor();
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
    auto &exec = world.GetColumnFlowExecutor();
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
    auto &exec = world.GetColumnFlowExecutor();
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
      int &stop_vb_budget_frames = RuntimeState_.StopVbBudgetFrames;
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


} // namespace cutum
