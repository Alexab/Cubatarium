#include "World/Core/WorldCooperativeOps.h"
#include "World/Streaming/ColumnStreamingDriver.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "Core/FrameDeadline.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "World/Streaming/CooperativeDirtyPatch.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/RootStorageSource.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Core/CooperativeParallelGenState.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/EnterLitDiagnostics.h"
#include "World/Fluids/FluidColumnSummary.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Persistence/WorldSaveRelocation.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/WorldStreaming.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "WorldGen/Core/CooperativePopulateDispatch.h"
#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include "glog/logging.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <unordered_set>

namespace cutum
{

namespace
{

bool IsWorldColumnSourceTraceEnabled()
{
  const char *value = std::getenv("CUBA_WORLD_COLUMN_SOURCE_TRACE");
  return value && value[0] == '1';
}

void ParkSpawnRingMeshWhileRelightDeferred(UWorld &world)
{
  if (!world.IsLightingRelightDeferred())
  {
    return;
  }
  const auto &phys = world.GetPhysicsTelemetry();
  if (ShouldSkipParkSpawnRingForMissHeal(
          world.NeedsSpawnRingCatchUp(), phys.FocusMissingMesh != 0,
          phys.MissHoriz, world.IsEnterSessionActive()))
  {
    return;
  }
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  world.GetMeshService().ParkDirtyWithinHorizontalRadius(
      focus, EnterVisualWorkRadiusChunks());
}

} // namespace

UWorldCooperativeSession::GenerationPoolDomain UWorldCooperativeSession::GetGenerationPoolDomain() const
{
  if(!ParallelGen)return {};
  const auto jobs=InspectCooperativeDispatch(ParallelGen->Pool,ParallelGen->Populator.get(),
                                             &ParallelGen->Completed);
  if(jobs)return {&ParallelGen->Pool,jobs->pool.workers,jobs->pool.pending,jobs->pool.active,
                  jobs->requestBytes,jobs->pendingBytes,jobs->activeUpper,true};
  const auto state=ParallelGen->Pool.GetSnapshot();
  return {&ParallelGen->Pool,state.workers,state.pending,state.active};
}

std::optional<uint64_t> CooperativeTerrainBounds::CombinedUpper(bool parallel_generation) const noexcept
{
  static_assert(sizeof(size_t)<=sizeof(uint64_t));
  const auto &generation=parallel_generation?worker:synchronous;
  if(!spatial_known || !generation)return std::nullopt;
  const auto disk=spatial_disk.CheckedCount(); // Actual cooperative spatial-disk cardinality source.
  const auto generated=generation->CheckedCount(),overlap=generation->Intersect(spatial_disk).CheckedCount();
  if(!disk || !generated || !overlap || *overlap>*generated || *overlap>*disk)return std::nullopt;
  const auto novel=*generated-*overlap;
  if(novel>UINT64_MAX-*disk)return std::nullopt;
  const auto combined=*disk+novel,legacy=static_cast<uint64_t>(legacy_file_candidates);
  if(legacy>UINT64_MAX-combined)return std::nullopt;
  return legacy+combined;
}

namespace
{

// Load-path weights tuned for saved worlds (e.g. World_091): mesh build
// dominates, relight second, chunk IO/metadata are short slices of wall-clock
// time.
constexpr float kPhaseWeightMetadata = 0.01f;
constexpr float kPhaseWeightEntities = 0.01f;
constexpr float kPhaseWeightChunks = 0.12f;
constexpr float kPhaseWeightSpatial = 0.04f;
constexpr float kPhaseWeightRelight = 0.18f;
constexpr float kPhaseWeightMeshWarmup = 0.58f;
constexpr float kPhaseWeightPrepareView = 0.06f;

// Rare empty-world path: procedural generation replaces chunk IO budget.
constexpr float kProceduralFillWeightGenerate = 0.28f;
constexpr float kProceduralFillWeightMeshWarmup = 0.46f;

// Create-world path: column generation then relight/mesh.
constexpr float kCreateWeightInit = 0.02f;
constexpr float kCreateWeightGenerate = 0.30f;
constexpr float kCreateWeightRelight = 0.16f;
constexpr float kCreateWeightMeshWarmup = 0.48f;
constexpr float kCreateWeightPrepare = 0.04f;

constexpr int kMeshWarmupMaxTicks = 50000;
/// Large saved worlds can sit in MeshWarmup at low FPS; tick-only timeout never
/// fires before flight-sim safety wall. Cap wall time so EnterGame can proceed.
constexpr int kMeshWarmupMaxWallMs = 75000;
/// Hidden-window flight-sim: RelightColumns can stall >2min on World_164.
constexpr int kRelightColumnsMaxWallMs = 60000;
constexpr int kStreamUnloadMarginChunks = 1;

int CooperativeGenerationSampleBudget(int budget)
{
  if(budget<0 || budget>INT_MAX/CHUNK_SIZE)throw std::length_error("Cooperative generation budget overflow");
  return budget*CHUNK_SIZE;
}

glm::ivec3 ResolveSpatialLoadCenter(const UWorld &world)
{
  return UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
}

bool UseParallelChunkGeneration(const UWorld &world)
{
  return world.GetProceduralSettings().AsyncChunkGeneration &&
         std::thread::hardware_concurrency() > 1;
}

bool CooperativeTerrainMeshesIncompleteInPatch(const UWorld &world,
                                               int patch_min_x, int patch_max_x,
                                               int patch_min_z,
                                               int patch_max_z);

bool CooperativeTerrainMeshesIncomplete(const UWorld &world, int patch_min_x,
                                        int patch_max_x, int patch_min_z,
                                        int patch_max_z)
{
  if (CooperativeTerrainMeshesIncompleteInPatch(world, patch_min_x, patch_max_x,
                                                patch_min_z, patch_max_z))
  {
    return true;
  }
  const glm::ivec3 spawn_chunk =
      UChunkManager::WorldToChunk(WorldPosToBlock(world.GetSpawnPoint()));
  const glm::ivec3 spawn_ground(spawn_chunk.x, 0, spawn_chunk.z);
  const int spawn_radius = world.GetRenderDistanceChunks() + 1;
  if (world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
          world.GetBlockWorld(), spawn_ground, spawn_radius))
  {
    return true;
  }
  return world.GetMeshService().HasDirtyWithinHorizontalRadius(spawn_ground,
                                                               spawn_radius);
}

bool CooperativeTerrainMeshesIncompleteInPatch(const UWorld &world,
                                               int patch_min_x, int patch_max_x,
                                               int patch_min_z, int patch_max_z)
{
  const ProceduralSettings &settings = world.GetProceduralSettings();
  const int sea = settings.SeaLevel;
  const int cy0 = std::max(FloorDiv(settings.MinHeight, CHUNK_SIZE),
                           FloorDiv(sea - CHUNK_SIZE, CHUNK_SIZE));
  const int cy1 = std::min(FloorDiv(settings.MaxHeight, CHUNK_SIZE),
                           FloorDiv(sea + CHUNK_SIZE * 2, CHUNK_SIZE));
  const int min_cx = FloorDiv(patch_min_x, CHUNK_SIZE);
  const int max_cx = FloorDiv(patch_max_x, CHUNK_SIZE);
  const int min_cz = FloorDiv(patch_min_z, CHUNK_SIZE);
  const int max_cz = FloorDiv(patch_max_z, CHUNK_SIZE);
  for (int cx = min_cx; cx <= max_cx; ++cx)
  {
    for (int cz = min_cz; cz <= max_cz; ++cz)
    {
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(cx, cy, cz);
        if (!world.GetBlockWorld().GetChunkManager().HasChunk(coord))
        {
          continue;
        }
        if (!world.GetMeshService().HasGreedyMesh(coord))
        {
          return true;
        }
      }
    }
  }
  return false;
}

bool IsCreateSpawnWarmupSettled(const UWorld &world)
{
  return world.IsCreateSpawnWarmupSettled();
}

void TickCreateSpawnMeshWarmup(UWorld &world, int budget)
{
  world.DrainSpawnRadiusMeshWarmup(budget);
  const int emerge_budget = std::max(1, budget / 2);
  if (world.IsEnterLitGateActive())
  {
    world.TickEnterGateMeshDrain(emerge_budget);
  }
  else
  {
    world.TickEnterStreamingWarmup(emerge_budget);
  }
}

static_assert(kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks +
                      kPhaseWeightSpatial + kPhaseWeightRelight +
                      kPhaseWeightMeshWarmup + kPhaseWeightPrepareView ==
                  1.0f,
              "load progress weights must sum to 1");

static_assert(kCreateWeightInit + kCreateWeightGenerate + kCreateWeightRelight +
                      kCreateWeightMeshWarmup + kCreateWeightPrepare ==
                  1.0f,
              "create progress weights must sum to 1");

float CooperativeLoadProgressBase()
{
  return kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks +
         kPhaseWeightSpatial;
}

float CooperativeLoadProgressAfterMesh()
{
  return CooperativeLoadProgressBase() + kPhaseWeightRelight +
         kPhaseWeightMeshWarmup;
}

float CooperativeLoadMeshProgressBase()
{
  return CooperativeLoadProgressBase() + kPhaseWeightRelight;
}

float ProceduralFillProgressBase()
{
  return kPhaseWeightMetadata + kPhaseWeightEntities;
}

float ProceduralFillProgressAfterGenerate()
{
  return ProceduralFillProgressBase() + kProceduralFillWeightGenerate;
}

float ProceduralFillMeshProgressBase()
{
  return ProceduralFillProgressAfterGenerate() + kPhaseWeightRelight;
}

float CooperativeCreateMeshProgressBase()
{
  return kCreateWeightInit + kCreateWeightGenerate + kCreateWeightRelight;
}

float ComputeRelightLoadProgress(float progress_base, float relight_weight,
                                 size_t chunk_index, size_t chunk_total,
                                 size_t column_done, size_t column_total,
                                 int async_in_flight)
{
  const float chunk_progress =
      chunk_total == 0
          ? 1.0f
          : static_cast<float>(chunk_index) / static_cast<float>(chunk_total);
  const float chunk_part = 0.4f * std::min(1.0f, chunk_progress);

  float column_progress = 1.0f;
  if (column_total > 0)
  {
    column_progress = (static_cast<float>(column_done) +
                       0.5f * static_cast<float>(async_in_flight)) /
                      static_cast<float>(column_total);
    column_progress = std::min(1.0f, column_progress);
  }
  else if (chunk_total > 0 && chunk_index < chunk_total)
  {
    column_progress = 0.0f;
  }
  const float column_part = 0.6f * column_progress;
  return progress_base + relight_weight * (chunk_part + column_part);
}

void MarkSpawnAreaPreparedAfterCooperativeLoad(UWorld &world,
                                               WorldCoopKind kind)
{
  if (kind != WorldCoopKind::Load)
  {
    return;
  }
  // PrepareView already required spawn-ring Presentable + vis. Always mark so
  // GpuWarmup is upload-only (do not wait on post-EndEnterLitGate live debt).
  world.MarkSpawnAreaPreparedByCooperativeLoad();
}

void FinalizeCooperativeLoadForEnterGame(UWorld &world, WorldCoopKind kind,
                                         bool spatial_load)
{
  // PERF holes H-1/H-2 (World_245 witness): the load skylight bulk queue is
  // built from the chunks loaded at that moment; columns generated later are
  // missed by the bulk pass and receive only the single column-phase bump
  // (LightFieldRevision==1). The self-consistent low field passes meshed-vs-
  // field and halo checks (neighbors share rev 1), so dark faces persist
  // until an edit forces a real relight. Reconcile once at load completion:
  // any non-air chunk still at the initial revision gets a synchronous real
  // relight with all neighbors present.
  if (world.HasBlockRegistry())
  {
    // The outer data ring only supplies neighbours. Reconciling its own
    // lighting would read beyond the lease, create transient results and
    // strand pending requests. Once the camera moves, the required light
    // scan takes ownership of columns entering the light ring.
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const int light_radius = RequiredWorldDomain::ForRenderDistance(
        world.GetRequiredPresentationRadius(), world.RequiresLightingLitGate()).light;
    int reconciled = 0;
    world.GetBlockWorld().GetChunkManager().ForEachChunk(
        [&](const UChunk &chunk)
        {
          const auto coord = chunk.GetCoord();
          if (spatial_load && kind == WorldCoopKind::Load &&
              std::max(std::abs(int64_t(coord.x) - focus.x),
                       std::abs(int64_t(coord.z) - focus.z)) > light_radius)
            return;
          if (chunk.IsAirOnly() || chunk.GetLightFieldRevision() > 1)
          {
            return;
          }
          world.GetLightingPipeline().RelightChunk(
              world.GetBlockWorld(), world.GetBlockRegistry(), chunk.GetCoord(),
              false, true);
          world.NoteChunkSliceLightCalculationSettled(chunk.GetCoord());
          ++reconciled;
        });
    uint64_t rev0 = 0, rev1 = 0, rev2p = 0;
    world.GetBlockWorld().GetChunkManager().ForEachChunk(
        [&](const UChunk &chunk)
        {
          if (chunk.IsAirOnly())
          {
            return;
          }
          const uint64_t rev = chunk.GetLightFieldRevision();
          if (rev == 0)
          {
            ++rev0;
          }
          else if (rev == 1)
          {
            ++rev1;
          }
          else
          {
            ++rev2p;
          }
        });
    CubatariumLogInfo("WorldLoad",
                      "SkylightReconcile relit=" + std::to_string(reconciled) +
                          " rev0=" + std::to_string(rev0) +
                          " rev1=" + std::to_string(rev1) +
                          " rev2p=" + std::to_string(rev2p));
  }
  if (kind == WorldCoopKind::Load)
  {
    MarkSpawnAreaPreparedAfterCooperativeLoad(world, kind);
  }
}

void NoteColumnLightCalculationSettled(UWorld &world,
                                       glm::ivec2 column_block_xz,
                                       int min_world_y, int max_world_y)
{
  if (max_world_y < min_world_y)
  {
    return;
  }
  const glm::ivec3 ground = UChunkManager::WorldToChunk(
      glm::ivec3(column_block_xz.x, 0, column_block_xz.y));
  const ProceduralSettings &settings = world.GetProceduralSettings();
  const int cy0 =
      std::max(FloorDiv(settings.MinHeight, CHUNK_SIZE),
               FloorDiv(std::max(settings.MinHeight, min_world_y), CHUNK_SIZE));
  const int cy1 =
      std::min(FloorDiv(settings.MaxHeight, CHUNK_SIZE),
               FloorDiv(std::min(settings.MaxHeight, max_world_y), CHUNK_SIZE));
  UChunkManager &chunks = world.GetBlockWorld().GetChunkManager();
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground.x, cy, ground.z);
    if (chunks.HasChunk(coord))
    {
      world.NoteChunkSliceLightCalculationSettled(coord);
    }
  }
}

} // namespace

UWorldCooperativeSession::~UWorldCooperativeSession()
{
  delete ParallelGen;
  ParallelGen = nullptr;
}

void UWorldCooperativeSession::BeginDeferredRelightQueue(UWorld &world)
{
  world.CancelAsyncRelightWork();
  if (world.Persistence)
  {
    world.Persistence->ClearPendingRelights(
        "cooperative_deferred_relight_start");
  }
  BeginColumnRelightQueue(world);
}

void UWorldCooperativeSession::BeginBulkChunkRelightQueue(UWorld &world)
{
  Relight.BulkRelightChunkQueue.clear();
  Relight.BulkRelightChunkScheduledIndex = 0;
  Relight.BulkRelightChunkAppliedCount = 0;
  Relight.ColumnRelightQueue.clear();
  Relight.ColumnRelightIndex = 0;
  Relight.ColumnRelightScheduledIndex = 0;
  Relight.ColumnRelightAppliedCount = 0;
  Relight.RelightQueue.clear();
  Relight.RelightQueueIndex = 0;

  world.BlockWorld.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      { Relight.BulkRelightChunkQueue.push_back(chunk.GetCoord()); });

  world.SetLightingRelightDeferred(false);
  world.SetLightingSkylightBulkComplete(true);

  std::cout << "[WorldLoad] RelightBulkChunks: "
            << Relight.BulkRelightChunkQueue.size() << " chunks" << std::endl;

  if (Relight.BulkRelightChunkQueue.empty())
  {
    BeginEmissiveBlockLightQueue(world);
    return;
  }

  CurrentPhase = Phase::RelightBulkChunks;
}

void UWorldCooperativeSession::BeginColumnRelightQueue(UWorld &world)
{
  Relight.ColumnRelightQueue.clear();
  Relight.ColumnRelightIndex = 0;
  Relight.ColumnRelightScheduledIndex = 0;
  Relight.ColumnRelightAppliedCount = 0;

  std::unordered_set<glm::ivec3, IVec3Hash> ground_columns;
  world.BlockWorld.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        const glm::ivec3 coord = chunk.GetCoord();
        const glm::ivec3 ground(coord.x, 0, coord.z);
        // The last saved ring supplies inputs to the light ring. It cannot
        // itself be lit completely until more terrain enters the domain.
        if (Kind == WorldCoopKind::Load && Spatial.SpatialStreamingLoad &&
            std::max(std::abs(int64_t(ground.x) - Spatial.SpatialCenter.x),
                     std::abs(int64_t(ground.z) - Spatial.SpatialCenter.z)) >=
                Spatial.SpatialRadius)
          return;
        if (ground_columns.insert(ground).second)
        {
          Relight.ColumnRelightQueue.push_back(
              glm::ivec2(ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE));
        }
      });

  world.SetLightingRelightDeferred(false);
  world.SetLightingSkylightBulkComplete(true);
  Relight.RelightQueue.clear();
  Relight.RelightQueueIndex = 0;

  std::cout << "[WorldLoad] RelightColumns: "
            << Relight.ColumnRelightQueue.size() << " terrain columns"
            << std::endl;

  if (Relight.ColumnRelightQueue.empty())
  {
    BeginEmissiveBlockLightQueue(world);
    return;
  }

  // Lighting can drain before the first normal streaming tick. Publish
  // its actual predecessor without changing the requested terrain lease.
  if (Kind == WorldCoopKind::Load && world.Streaming && world.Streaming->GetStreamer())
    world.Streaming->GetStreamer()->PrepareTerrainIngress();
  Relight.RelightColumnsStartedAt = std::chrono::steady_clock::now();
  CurrentPhase = Phase::RelightColumns;
}

void UWorldCooperativeSession::FinishEmissiveBlockLightRelight(UWorld &world)
{
  std::cout << "[WorldLoad] RelightEmissiveBlockLight done: "
            << Relight.EmissiveChunkRelightQueue.size() << " chunks"
            << std::endl;
  Relight.EmissiveChunkRelightQueue.clear();
  Relight.EmissiveChunkRelightIndex = 0;
  if (Kind == WorldCoopKind::Create && !PrepareCreateVisuals)
  {
    FinishHeadlessCreate(world);
    return;
  }
  if (Kind != WorldCoopKind::Load || !Spatial.SpatialStreamingLoad)
    world.MeshService->MarkAllDirtyFromWorld(world.BlockWorld);
  BeginMeshWarmupInner(world);
}

void UWorldCooperativeSession::FinishHeadlessCreate(UWorld &world)
{
  world.SetLightingRelightDeferred(false);
  world.SetLightingSkylightBulkComplete(false);
  world.BlockCounter.MarkNeedsRecount();

  bool has_terrain_chunks = false;
  world.BlockWorld.GetChunkManager().ForEachChunk(
      [&](const UChunk &) { has_terrain_chunks = true; });
  world.BlockWorldReady = has_terrain_chunks || world.CachedBlockCount > 0;
  CurrentPhase = Phase::Done;
  Active = false;
}

void UWorldCooperativeSession::BeginEmissiveBlockLightQueue(UWorld &world)
{
  Relight.EmissiveChunkRelightQueue.clear();
  Relight.EmissiveChunkRelightIndex = 0;
  Relight.ColumnRelightQueue.clear();
  Relight.ColumnRelightIndex = 0;
  Relight.ColumnRelightScheduledIndex = 0;
  Relight.ColumnRelightAppliedCount = 0;

  world.CancelAsyncRelightWork();

  // On create/load we still need emissive block light to be correct near the
  // player. Full-world scans can be very expensive, so we only scan near the
  // spawn/focus radius.
  const bool coop_create_or_load =
      Kind == WorldCoopKind::Create || Kind == WorldCoopKind::Load;
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(WorldPosToBlock(world.GetSpawnPoint()));
  const glm::ivec3 focus_ground(focus_chunk.x, 0, focus_chunk.z);
  const int focus_radius = world.GetRenderDistanceChunks() + 1;

  if (world.BlockRegistry)
  {
    // UX U2/S4: the cheap radius filter builds the candidate list here; the
    // per-chunk 16^3 emissive scan moved into the phase tick (batched),
    // where a focus-radius burst of 10-25M block reads used to run in one
    // tick.
    world.BlockWorld.GetChunkManager().ForEachChunk(
        [&](const UChunk &chunk)
        {
          if (coop_create_or_load)
          {
            const glm::ivec3 coord = chunk.GetCoord();
            const int dx = std::abs(coord.x - focus_ground.x);
            const int dz = std::abs(coord.z - focus_ground.z);
            if (std::max(dx, dz) > focus_radius)
            {
              return;
            }
          }
          Relight.EmissiveChunkScanQueue.push_back(chunk.GetCoord());
        });
  }

  std::cout << "[WorldLoad] RelightEmissiveBlockLight: "
            << Relight.EmissiveChunkRelightQueue.size() << " chunks"
            << std::endl;

  if (Relight.EmissiveChunkRelightQueue.empty())
  {
    if (Kind == WorldCoopKind::Create && !PrepareCreateVisuals)
    {
      FinishHeadlessCreate(world);
      return;
    }
    if (Kind != WorldCoopKind::Load || !Spatial.SpatialStreamingLoad)
      world.MeshService->MarkAllDirtyFromWorld(world.BlockWorld);
    BeginMeshWarmupInner(world);
    return;
  }

  CurrentPhase = Phase::RelightEmissiveBlockLight;
}

void UWorldCooperativeSession::BeginMeshWarmupInner(UWorld &world)
{
  // Skylight-only bulk relight ends here; gameplay edits/streaming need block
  // light.
  world.SetLightingSkylightBulkComplete(false);
  const size_t pending_now =
      world.MeshService->GetDirtyCount() +
      static_cast<size_t>(world.MeshService->GetAsyncInFlightCount());
  if (MeshWarmup.MeshWarmupFinalizeOnly)
  {
    // Era51: continue residual drain — do not MarkAllDirty the whole world
    // again.
    if (MeshWarmup.MeshWarmupTicks == 0)
    {
      MeshWarmup.MeshWarmupStartedAt = std::chrono::steady_clock::now();
      MeshWarmup.MeshWarmupStartPending = std::max<size_t>(1, pending_now);
      MeshWarmup.MeshWarmupSeenTotal = MeshWarmup.MeshWarmupStartPending;
      MeshWarmup.MinimumPending = MeshWarmup.MeshWarmupStartPending;
      MeshWarmup.TicksWithoutProgress = 0;
      std::cout << "[WorldLoad] MeshWarmup finalize: pending=" << pending_now
                << std::endl;
    }
    CurrentPhase = Phase::MeshWarmup;
    return;
  }
  world.BlockCounter.MarkNeedsRecount();
  world.MeshService->CancelAsyncInFlightKeepDirty();
  bool has_chunks = false;
  world.BlockWorld.GetChunkManager().ForEachChunk([&](const UChunk &)
                                                  { has_chunks = true; });
  if (has_chunks)
  {
    auto &cache = world.MeshService->GetCache();
    if (Kind == WorldCoopKind::Load && Spatial.SpatialStreamingLoad)
    {
      // Only presentation and approach columns consume meshes. The light
      // and data rings remain resident for sampling. Streaming schedules
      // them as the approach ring moves, just like ordinary prefetched data.
      const int approach = world.GetRenderDistanceChunks() + 1;
      world.BlockWorld.GetChunkManager().ForEachChunk([&](const UChunk &chunk)
      {
        const auto coord = chunk.GetCoord();
        if (std::max(std::abs(int64_t(coord.x) - Spatial.SpatialCenter.x),
                     std::abs(int64_t(coord.z) - Spatial.SpatialCenter.z)) <= approach)
          cache.MarkDirty(coord);
      });
    }
    else
      cache.MarkAllDirtyFromWorld(world.BlockWorld, false);
    if (Kind == WorldCoopKind::Create)
    {
      const auto &settings = world.GetProceduralSettings();
      CooperativeDirtyPatch(Gen.GenPatchMinX, Gen.GenPatchMaxX, Gen.GenPatchMinZ,
                            Gen.GenPatchMaxZ, settings.MinHeight, settings.SeaLevel)
          .Apply(*world.MeshService);
    }
  }
  if (Kind == WorldCoopKind::Load)
  {
    ParkSpawnRingMeshWhileRelightDeferred(world);
  }
  MeshWarmup.MeshWarmupTicks = 0;
  MeshWarmup.MeshWarmupStartedAt = {};
  MeshWarmup.TicksWithoutProgress = 0;
  MeshWarmup.MeshWarmupStartPending =
      world.MeshService->GetDirtyCount() +
      static_cast<size_t>(world.MeshService->GetAsyncInFlightCount());
  if (MeshWarmup.MeshWarmupStartPending == 0)
  {
    MeshWarmup.MeshWarmupStartPending = 1;
  }
  MeshWarmup.MeshWarmupSeenTotal = MeshWarmup.MeshWarmupStartPending;
  MeshWarmup.MinimumPending = MeshWarmup.MeshWarmupStartPending;
  CurrentPhase = Phase::MeshWarmup;
}

void UWorldCooperativeSession::BeginMeshWarmup(UWorld &world)
{
  if (world.IsLightingRelightDeferred() && world.BlockRegistry)
  {
    BeginDeferredRelightQueue(world);
    return;
  }
  BeginMeshWarmupInner(world);
}

void UWorldCooperativeSession::BeginPrepareEnter()
{
  CurrentPhase = Phase::PrepareEnter;
}

void UWorldCooperativeSession::ReportMeshWarmupStart(IUProgressSink &sink) const
{
  if (CurrentPhase != Phase::MeshWarmup)
  {
    return;
  }
  const float mesh_base =
      Kind == WorldCoopKind::Create
          ? CooperativeCreateMeshProgressBase()
          : (ProceduralFillLoadPath ? ProceduralFillMeshProgressBase()
                                    : CooperativeLoadMeshProgressBase());
  Report(sink, "mesh_warmup", mesh_base,
         "Building terrain meshes... 0/" +
             std::to_string(MeshWarmup.MeshWarmupStartPending),
         0, static_cast<int>(MeshWarmup.MeshWarmupStartPending));
}

const char *UWorldCooperativeSession::PhaseId() const
{
  switch (CurrentPhase)
  {
  case Phase::Init:
    return "init";
  case Phase::Metadata:
    return "metadata";
  case Phase::Entities:
    return "entities";
  case Phase::ScanChunks:
    return "scan_chunks";
  case Phase::LoadChunks:
    return "load_chunks";
  case Phase::SpatialChunks:
    return "spatial_chunks";
  case Phase::RelightChunks:
    return "relight_chunks";
  case Phase::RelightColumns:
    return "relight_columns";
  case Phase::RelightBulkChunks:
    return "relight_bulk_chunks";
  case Phase::RelightEmissiveBlockLight:
    return "relight_emissive_blocklight";
  case Phase::MeshWarmup:
    return "mesh_warmup";
  case Phase::PrepareEnter:
    return "prepare_enter";
  case Phase::PrepareView:
    return "prepare_view";
  case Phase::PostLoadAnalysis:
    return "post_load_analysis";
  case Phase::ProceduralFill:
    return "procedural_fill";
  case Phase::FinalizeWorld:
    return "finalize_world";
  case Phase::ScanSaveChunks:
    return "scan_save_chunks";
  case Phase::DrainAsyncIo:
    return "drain_async_io";
  case Phase::CopySaveSource:
    return "copy_save_source";
  case Phase::SaveChunks:
    return "save_chunks";
  case Phase::SaveMetadataMarker:
  case Phase::SaveMetadataUsers:
  case Phase::SaveMetadataCreatures:
  case Phase::SaveMetadataWorldData:
  case Phase::SaveMetadataDiag:
    return "save_metadata";
  case Phase::GenerateColumns:
    return "generate_columns";
  case Phase::ResolveSpawn:
    return "resolve_spawn";
  case Phase::PostCreate:
    return "post_create";
  case Phase::Done:
    return "done";
  }
  return "unknown";
}

void UWorldCooperativeSession::Report(IUProgressSink &sink,
                                      const std::string &phaseId,
                                      float fraction,
                                      const std::string &message, int subDone,
                                      int subTotal) const
{
  sink.Report(phaseId, fraction, message, subDone, subTotal);
}

void UWorldCooperativeSession::RecordPhaseTiming(const UWorld &world)
{
  const auto now = std::chrono::steady_clock::now();
  const std::string current_phase = PhaseId();
  if (TimedPhaseId.empty())
  {
    TimedPhaseId = current_phase;
    OperationStartedAt = now;
    PhaseStartedAt = now;
    return;
  }
  if (current_phase == TimedPhaseId)
  {
    return;
  }

  const double phase_ms =
      std::chrono::duration<double, std::milli>(now - PhaseStartedAt).count();
  const double operation_ms =
      std::chrono::duration<double, std::milli>(now - OperationStartedAt)
          .count();
  const char *kind = Kind == WorldCoopKind::Load
                         ? "load"
                         : (Kind == WorldCoopKind::Create ? "create" : "save");
  const ProceduralSettings &settings = world.GetProceduralSettings();
  const bool has_cooperative_generation =
      Kind == WorldCoopKind::Create || ProceduralFillLoadPath;
  const size_t generation_workers =
      has_cooperative_generation
          ? (settings.AsyncChunkGeneration
                 ? ComputeWorkerThreadCount(JobPoolKind::CoopGeneration)
                 : 1)
          : 0;
  const auto spatial_rectangle=SpatialInputRectangle(Spatial.SpatialCenter,Spatial.SpatialRadius);
  const int spatial_total=Spatial.SpatialRadius>0 && spatial_rectangle ? int(*spatial_rectangle->CheckedCount()) : 0;

  std::string line =
      std::string("kind=") + kind + " phase=" + TimedPhaseId +
      " phase_ms=" + std::to_string(phase_ms) +
      " operation_ms=" + std::to_string(operation_ms) +
      " chunk_files_seen=" + std::to_string(std::max(ChunkFiles.size(), CompletedChunkFileCount)) +
      " chunk_files_read=" + std::to_string(ChunkFilesRead) +
      " voxels_from_files=" + std::to_string(VoxelsFromChunkFiles) +
      " spatial_columns=" + std::to_string(Spatial.SpatialColumnsVisited) +
      "/" + std::to_string(spatial_total) +
      " generation_columns=" + std::to_string(Gen.GenDoneColumns) + "/" +
      std::to_string(Gen.GenTotalColumns) +
      " async_generation=" + (settings.AsyncChunkGeneration ? "1" : "0") +
      " generation_workers=" + std::to_string(generation_workers) +
      " async_chunk_io=" + (settings.AsyncChunkIo ? "1" : "0");
  CubatariumLogInfo("WorldLoadPerf", line);
  std::cerr << "[WorldLoadPerf] " << line << std::endl;

  // UX U4 watchdog: a phase whose AVERAGE tick exceeded 250ms still means a
  // frozen bar for its duration (the frame loop pumps between ticks, so the
  // per-tick cost is what the user feels).
  if (const long long total_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(now -
                                                                PhaseStartedAt)
              .count();
      total_ms > 250)
  {
    const std::string slow_line = std::string("phase=") + TimedPhaseId +
                                  " total_ms=" + std::to_string(total_ms);
    CubatariumLogInfo("WorldLoadPerf", "slow-phase " + slow_line);
    std::cerr << "[WorldLoadPerf][slow-phase] " << slow_line << std::endl;
  }

  TimedPhaseId = current_phase;
  PhaseStartedAt = now;
}

bool UWorldCooperativeSession::ForceCapEnterGameVisual(UWorld &world,
                                                       IUProgressSink &sink)
{
  if (!Active || Kind != WorldCoopKind::Load)
  {
    return false;
  }
  if (CurrentPhase == Phase::Done)
  {
    return true;
  }
  world.FinalizePlayerAfterWorldLoad();
  if (auto user = world.GetCurrentUser())
  {
    world.ApplyUserToCamera(user);
  }
  else
  {
    world.ApplySpawnToCamera();
  }
  world.WarmupVisibleListAtCamera();
  FinalizeCooperativeLoadForEnterGame(world, Kind, Spatial.SpatialStreamingLoad);
  CurrentPhase = Phase::Done;
  Active = false;
  StreamingWarmup.StreamingWarmupTicks = 0;
  StreamingWarmup.StreamingWarmupPeakDebt = 0;
  Report(sink, "done", 1.f, "World loaded.");
  RecordPhaseTiming(world);
  return true;
}

void UWorldCooperativeSession::Cancel()
{
  CompletedChunkFileCount=std::max(CompletedChunkFileCount,ChunkFiles.size());
  Input.LegacyKnown=true;
  if(!Input.SpatialKnown){Input.SpatialRectangle={};Input.SpatialKnown=true;}
  Active = false;
  CurrentPhase = Phase::Done;
  ChunkScanCursor = {};
  decltype(ChunkFiles){}.swap(ChunkFiles);
  ChunkFileIndex = 0;
  CancelBackgroundWorkers();
}

void UWorldCooperativeSession::CancelBackgroundWorkers()
{
  AdvanceTerrainLifecycle();
  if (ParallelGen)
  {
    ParallelGen->Cancelled.store(true,std::memory_order_release);
    ParallelGen->Pool.CancelPendingJobs();
    (void)ParallelGen->Completed.DrainAll();
    ParallelGen->InFlight = 0;
  }
  // A35 R0 / A31 P4: join fluid summary worker on coop cancel / world switch.
  (void)ShutdownFluidSummaryWorker(2000);
}

bool UWorldCooperativeSession::BlocksStreamingTick() const
{
  if (!Active)
  {
    return false;
  }
  if (Kind == WorldCoopKind::Save)
  {
    return true;
  }
  switch (CurrentPhase)
  {
  case Phase::PrepareView:
  case Phase::PrepareEnter:
  case Phase::Done:
    return false;
  default:
    return true;
  }
}

bool UWorldCooperativeSession::IsEnterVisualWarmupActive() const
{
  if (!Active || Kind != WorldCoopKind::Load)
  {
    return false;
  }
  return CurrentPhase >= Phase::MeshWarmup &&
         CurrentPhase <= Phase::PrepareView;
}

void UWorldCooperativeSession::AdvanceTerrainLifecycle() noexcept
{
  if(TerrainLifecycleRevision==UINT64_MAX)Input.WorldBound=false;
  else ++TerrainLifecycleRevision;
}

void UWorldCooperativeSession::ResetForOperation()
{
  // Keep the SAME physical bank through operation resets. Escaped results
  // and buffer copies may still own its credits after the old pool joins.
  const auto retained=WorkerSources;
  const auto *retained_world=WorkerWorld;
  const auto retained_clock=WorkerClock;
  delete ParallelGen;ParallelGen=nullptr;
  InvalidateGenerationPlanSource();
  for(auto &key:Gen.PlanTextKeys)std::string{}.swap(key);
  try {*this=UWorldCooperativeSession{};}
  catch(...) {WorkerSources=retained;WorkerWorld=retained_world;WorkerClock=retained_clock;throw;}
  WorkerSources=retained;WorkerWorld=retained_world;WorkerClock=retained_clock;
}

void UWorldCooperativeSession::BeginLoad(UWorld &world,
                                         const std::string &world_folder_path)
{
  world.OwnershipWriteBlocked = true;
  world.OwnershipRecoveryNotice = false;
  const ProceduralSettings &runtime_settings = world.GetProceduralSettings();
  const bool runtime_async_chunk_generation =
      runtime_settings.AsyncChunkGeneration;
  const bool runtime_async_chunk_io = runtime_settings.AsyncChunkIo;
  const int runtime_max_chunk_commits_per_frame =
      runtime_settings.MaxChunkCommitsPerFrame;
  ResetForOperation();
  Kind = WorldCoopKind::Load;
  Active = true;
  BeginInputSource(world);
  RuntimeAsyncChunkGeneration = runtime_async_chunk_generation;
  RuntimeAsyncChunkIo = runtime_async_chunk_io;
  RuntimeMaxChunkCommitsPerFrame = runtime_max_chunk_commits_per_frame;
  FolderPath = world_folder_path;
  CurrentPhase = Phase::Init;
  TimedPhaseId = "init";
  OperationStartedAt = std::chrono::steady_clock::now();
  PhaseStartedAt = OperationStartedAt;
  (void)world;
}

void UWorldCooperativeSession::BeginSave(UWorld &world,
                                         const std::string &world_folder_path,
                                         bool resume_streaming_after_save)
{
  world.RequireOwnershipWrite();
  // The queue of missing barriers ends with the session, the terrain does not.
  if (!resume_streaming_after_save && world.Streaming)
  {
    const auto begun = std::chrono::steady_clock::now();
    if (const int served = world.Streaming->ServeAllTerrainShoreSeals(world))
      CubatariumLogInfo("World", "sealed " + std::to_string(served) +
          " columns before the save in " + std::to_string(
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - begun).count()) + " ms");
  }
  ResetForOperation();
  Kind = WorldCoopKind::Save;
  Active = true;
  BeginInputSource(world);
  ResumeStreamingAfterSave = resume_streaming_after_save;
  FolderPath = world_folder_path;
  CurrentPhase = Phase::Init;
  TimedPhaseId = "init";
  OperationStartedAt = std::chrono::steady_clock::now();
  PhaseStartedAt = OperationStartedAt;
  (void)world;
}

void UWorldCooperativeSession::BeginStagedSave(UWorld &world,
                                              const std::string &staging_folder)
{
  auto source = world.GetWorldFolderPath();
  BeginSave(world, staging_folder, false);
  StagedSaveSource = std::move(source);
}

bool UWorldCooperativeSession::CanCommitStagedSave(const UWorld &world) const
{
  if (StagedSaveSource.empty() || Active || Failed || CurrentPhase != Phase::Done ||
      world.GetWorldFolderPath() != StagedSaveSource ||
      world.ProceduralTemplate.MinHeight != Save.MinY ||
      world.ProceduralTemplate.MaxHeight != Save.MaxY || !world.Persistence ||
      !world.Persistence->IsAsyncChunkIoQuiescent(ChunkIoDrainIntent::SessionSave) ||
      !world.Persistence->SessionLightFlagsCurrent(Save.LightFlagsRevision) ||
      !world.BlockRegistry || world.BlockRegistry->GetDefinitionsCatalogSnapshot() != Save.Catalog)
    return false;

  const auto &manager = world.BlockWorld.GetChunkManager();
  if (world.GetSaveBlockingUnresolvedTerrainColumn())
    return false;
  for (const auto &[ground, stamp] : Save.WrittenColumns)
    if (!stamp.Covers(ground, Save.MinY, Save.MaxY) || !stamp.Matches(manager))
      return false;
  const int min_cy = FloorDiv(Save.MinY, CHUNK_SIZE);
  const int max_cy = FloorDiv(Save.MaxY, CHUNK_SIZE);
  for (const auto &modified : world.ModifiedChunks)
    if (!world.IsTerrainColumnQuarantined(modified) &&
        (modified.y < min_cy || modified.y > max_cy ||
         !Save.WrittenColumns.count({modified.x, 0, modified.z})))
      return false;
  bool all_current_columns_written = true;
  manager.ForEachTerrainDataColumn([&](glm::ivec3 ground) {
    if (!world.IsTerrainColumnQuarantined(ground) && !Save.WrittenColumns.count(ground) &&
        IsSessionTerrainColumnSaveCandidate(world, ground, Save.MaxY, Save.MinY))
      all_current_columns_written = false;
  });
  return all_current_columns_written;
}

void UWorldCooperativeSession::CommitStagedSave(UWorld &world,
                                                std::string destination) noexcept
{
  auto &manager = world.BlockWorld.GetChunkManager();
  for (const auto &[ground, stamp] : Save.WrittenColumns)
    AcknowledgeTerrainColumnEdits(manager, world.ModifiedChunks, ground, stamp,
                                  Save.MinY, Save.MaxY);
  world.Persistence->AcknowledgeSessionLightFlags(Save.LightFlagsRevision);
  world.Persistence->ActivateRelocatedFolder(std::move(destination));
  std::string{}.swap(StagedSaveSource);
}

void UWorldCooperativeSession::BeginCreate(UWorld &world,
                                           const std::string &world_name,
                                           const bool prepare_visuals)
{
  world.OwnershipWriteBlocked = false;
  world.OwnershipRecoveryNotice = false;
  ResetForOperation();
  Kind = WorldCoopKind::Create;
  Active = true;
  BeginInputSource(world);
  PrepareCreateVisuals = prepare_visuals;
  TargetWorldName = world_name;
  CurrentPhase = Phase::Init;
  TimedPhaseId = "init";
  OperationStartedAt = std::chrono::steady_clock::now();
  PhaseStartedAt = OperationStartedAt;
  (void)world;
}

bool UWorldCooperativeSession::ScanChunkFilesBatch(double maxWallMs)
{
  const auto batch_start = std::chrono::steady_clock::now();
  const std::filesystem::directory_iterator end;
  while (ChunkScanCursor != end)
  {
    const auto &path = ChunkScanCursor->path();
    const auto ext = path.extension();
    if (ext == ".json" || ext == ".cchunk")
      ChunkFiles.push_back(path);
    ++ChunkScanCursor;
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - batch_start)
            .count();
    if (elapsed_ms >= maxWallMs)
      break;
  }
  const bool complete=ChunkScanCursor==end;
  if(complete){CompletedChunkFileCount=ChunkFiles.size();Input.LegacyKnown=true;}
  return complete;
}

void UWorldCooperativeSession::BeginInputSource(const UWorld &world) noexcept
{
  const auto &manager=world.BlockWorld.GetChunkManager();
  Input.World=&world;Input.Clock=manager.GetInputRevisionIdentity();
  Input.Epoch=NewRootStorageEpoch();Input.Kind=Kind;Input.WorldBound=true;
  Input.PredecessorRevision=manager.GetInputRevision();
  Input.PredecessorColumns=manager.GetResidentTerrainColumnCount();
  Input.LegacyKnown=Input.SpatialKnown=Kind!=WorldCoopKind::Load;
}

void UWorldCooperativeSession::NoteInputWorld(const UWorld &world) noexcept
{
  const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  if(Input.World!=&world || Input.Clock.expired() || Input.Clock.owner_before(clock) || clock.owner_before(Input.Clock))
    Input.WorldBound=false;
}

std::optional<TerrainColumnRectangle> UWorldCooperativeSession::SpatialInputRectangle(glm::ivec3 center,int radius) noexcept
{
  if(radius<0)return std::nullopt;
  const int64_t x=center.x,z=center.z,r=radius;
  const TerrainColumnRectangle rectangle{x-r,x+r,z-r,z+r};
  const auto count=rectangle.CheckedCount();
  // Both the actual queue coordinates and its int progress total must fit.
  if(rectangle.min_x<INT_MIN || rectangle.max_x>INT_MAX || rectangle.min_z<INT_MIN || rectangle.max_z>INT_MAX ||
     !count || *count>INT_MAX)return std::nullopt;
  return rectangle;
}

void UWorldCooperativeSession::SealSpatialInput()
{
  Input.SpatialKnown=false;
  const auto rectangle=SpatialInputRectangle(Spatial.SpatialCenter,Spatial.SpatialRadius);
  if(!rectangle)throw std::length_error("Cooperative spatial input exceeds coordinate or progress domain");
  Input.SpatialRectangle=*rectangle;Input.SpatialPlan=true;Input.SpatialKnown=true;
}

CooperativeTerrainInputSource UWorldCooperativeSession::ReadTerrainInputSource(const UWorld &world) const noexcept
{
  CooperativeTerrainInputSource out;out.owner=this;out.world=&world;
  const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();out.clock=clock;
  out.initialized=Input.World!=nullptr;out.active=Active;out.kind=int(Kind);out.phase=int(CurrentPhase);
  out.epoch=Input.Epoch;out.predecessor_revision=Input.PredecessorRevision;
  out.predecessor_columns=Input.PredecessorColumns;out.covered|=1; // Actual cooperative predecessor input source.
  out.legacy_candidates=CompletedChunkFileCount;out.candidate_paths=ChunkFiles.size();out.candidate_index=ChunkFileIndex;out.covered|=2;
  out.spatial=Input.SpatialRectangle;out.spatial_plan=Input.SpatialPlan;
  out.spatial_rows=Spatial.SpatialColumnQueue.size();out.spatial_index=Spatial.SpatialColumnQueueIndex;
  out.spatial_async_rows=Spatial.SpatialAsyncColumns.size();out.spatial_visited=Spatial.SpatialColumnsVisited;out.covered|=4;
  out.world_bound=!out.initialized?!Active:Input.WorldBound && Input.World==&world && Input.Kind==Kind &&
    !Input.Clock.expired() && !Input.Clock.owner_before(clock) && !clock.owner_before(Input.Clock);
  out.legacy_known=!out.initialized || Input.LegacyKnown;out.spatial_known=!out.initialized || Input.SpatialKnown;
  if(Input.SpatialPlan){const auto current=SpatialInputRectangle(Spatial.SpatialCenter,Spatial.SpatialRadius);
    out.spatial_known&=current && current->min_x==out.spatial.min_x && current->max_x==out.spatial.max_x &&
      current->min_z==out.spatial.min_z && current->max_z==out.spatial.max_z;}
  return out;
}

bool UWorldCooperativeSession::IsTerrainInputSourceCurrent(const UWorld &world,const CooperativeTerrainInputSource &s) const noexcept
{
  if(!s.Complete())return false;
  const auto c=ReadTerrainInputSource(world);
  return c.Complete() && s.owner==c.owner && s.world==c.world && !s.clock.owner_before(c.clock) && !c.clock.owner_before(s.clock) &&
    s.epoch==c.epoch && s.predecessor_revision==c.predecessor_revision && s.predecessor_columns==c.predecessor_columns &&
    s.legacy_candidates==c.legacy_candidates && s.candidate_paths==c.candidate_paths && s.candidate_index==c.candidate_index &&
    s.spatial.min_x==c.spatial.min_x && s.spatial.max_x==c.spatial.max_x && s.spatial.min_z==c.spatial.min_z && s.spatial.max_z==c.spatial.max_z &&
    s.spatial_rows==c.spatial_rows && s.spatial_index==c.spatial_index && s.spatial_async_rows==c.spatial_async_rows && s.spatial_visited==c.spatial_visited &&
    s.covered==c.covered && s.kind==c.kind && s.phase==c.phase && s.initialized==c.initialized && s.active==c.active &&
    s.world_bound==c.world_bound && s.legacy_known==c.legacy_known && s.spatial_known==c.spatial_known && s.spatial_plan==c.spatial_plan;
}

CooperativeTerrainBounds UWorldCooperativeSession::GetTerrainColumnBounds(
    const std::optional<WorldGenWriteExtents> &extents) const
{
  CooperativeTerrainBounds bounds;
  bounds.legacy_file_candidates = std::max(ChunkFiles.size(), CompletedChunkFileCount);
  if (!Spatial.SpatialColumnQueue.empty())
  {
    const int64_t x = Spatial.SpatialCenter.x;
    const int64_t z = Spatial.SpatialCenter.z;
    const int64_t radius = Spatial.SpatialRadius;
    bounds.spatial_known=radius>=0;
    bounds.spatial_disk = {x - radius, x + radius, z - radius, z + radius};
  }
  if (Gen.GenColumnQueue.empty() && Gen.GenChunkQueue.empty())
  {
    bounds.synchronous = bounds.worker = TerrainColumnRectangle{};
    return bounds;
  }
  if (!extents)
    return bounds;

  const int64_t x0 = Gen.GenPatchMinX, x1 = Gen.GenPatchMaxX;
  const int64_t z0 = Gen.GenPatchMinZ, z1 = Gen.GenPatchMaxZ;
  bounds.synchronous=TerrainColumnRectangle::ExpandedBlocks(x0,x1,z0,z1,extents->synchronous_sample,false);
  bounds.worker=TerrainColumnRectangle::ExpandedBlocks(x0,x1,z0,z1,extents->worker_sample,true);
  return bounds;
}

void UWorldCooperativeSession::ScanSaveChunkCoords(UWorld &world)
{
  // Reject an already broken generation before publishing terrain or its marker.
  // CommitOwnershipBundle checks again against changes during the save.
  (void)LoadOwnershipBundle(FolderPath);
  Save.SaveChunkCoords.clear();
  Save.WrittenColumns.clear();
  Save.MinY = world.ProceduralTemplate.MinHeight;
  Save.MaxY = world.ProceduralTemplate.MaxHeight;
  Save.Catalog = world.BlockRegistry
                     ? world.BlockRegistry->GetDefinitionsCatalogSnapshot()
                     : nullptr;
  Save.SaveChunkIndex = 0;
  Save.SaveUsesTerrainColumns = true;
  std::unordered_set<glm::ivec3, IVec3Hash> grounds;
  world.BlockWorld.GetChunkManager().ForEachTerrainDataColumn(
      [&](glm::ivec3 column)
      {
        if (IsSessionTerrainColumnSaveCandidate(world, column,
                                         world.ProceduralTemplate.MaxHeight,
                                         world.ProceduralTemplate.MinHeight))
          grounds.insert(column);
      });
  for (const glm::ivec3 &modified : world.ModifiedChunks)
  {
    grounds.insert(glm::ivec3(modified.x, 0, modified.z));
  }
  Save.SaveChunkCoords.reserve(grounds.size());
  for (const glm::ivec3 &ground : grounds)
  {
    // Quarantined columns have no files left and no complete resident data.
    if (!world.IsTerrainColumnQuarantined(ground))
      Save.SaveChunkCoords.push_back(ground);
  }
  // With no terrain, metadata is the first write. Otherwise the first
  // publishable column prepares the ID table after validation and staging.
  if (Save.SaveChunkCoords.empty() && world.Persistence)
    world.Persistence->PrepareBlockIdTableForSave(world, FolderPath);
}

namespace
{
bool SameGenerationPlanRect(const TerrainColumnRectangle &a,const TerrainColumnRectangle &b) noexcept
{return a.min_x==b.min_x&&a.max_x==b.max_x&&a.min_z==b.min_z&&a.max_z==b.max_z;}
std::array<uint32_t,4> GenerationPlanConfiguration(const UComposableWorldGenerator &actual) noexcept
{
  const auto &config=actual.GetConfig();
  static_assert(sizeof(config.TerrainMode)==sizeof(uint32_t)&&sizeof(config.HeightPreset)==sizeof(uint32_t));
  const std::array<bool,16> fields{config.UseBiomeSurface,config.Fluids,config.Ravines,config.Valleys,
      config.Lakes,config.Caves,config.Ores,config.Vegetation,config.GroundCover,config.Decoration,
      config.Structures,config.LavaPools,config.FirePatch,config.Geology,config.Aquifers,config.CaveFeatures};
  uint32_t flags=0;for(size_t i=0;i<fields.size();++i)flags|=uint32_t(fields[i])<<i;
  return {static_cast<uint32_t>(config.TerrainMode),static_cast<uint32_t>(config.HeightPreset),flags,actual.GetStageMask().Bits};
}
template<class A,class B> bool SameGenerationPlanOwner(const A &a,const B &b) noexcept
{return !a.owner_before(b)&&!b.owner_before(a);}
GenerationInputEnvironment GenerationPlanEnvironment(const UBlockRegistry &registry)
{
  GenerationInputEnvironment out;out.mutable_revision=ReadWorldGenMutableInputRevision();
  out.registry=registry.GetLifetimeIdentity();out.definitions=registry.GetDefinitionsCatalogSnapshot();
  if(out.mutable_revision!=ReadWorldGenMutableInputRevision())out.mutable_revision=0;
  return out;
}
WorldGenContentSnapshot CurrentGenerationPlanContent()
{return GetPinnedWorldGenContent()?*GetPinnedWorldGenContent():CaptureWorldGenContentSnapshot();}
bool SameGenerationPlanContent(const CooperativeTerrainGenerationPlanCapture &a,const WorldGenContentSnapshot &b) noexcept
{return SameGenerationPlanOwner(a.pack,b.Pack)&&SameGenerationPlanOwner(a.biomes,b.Biomes)&&
    SameGenerationPlanOwner(a.features,b.Features)&&SameGenerationPlanOwner(a.refs,b.Refs);}
bool SameGenerationPlanText(const std::array<std::string,4> &keys,const ProceduralSettings &settings,const std::string &label) noexcept
{return keys[0]==settings.SeedText&&keys[1]==settings.WorldGenPackId&&keys[2]==settings.WorldGenPresetId&&keys[3]==label;}
void PublishGenerationPlanText(std::array<std::string,4> &keys,const ProceduralSettings &settings,const std::string &label)
{
  if(SameGenerationPlanText(keys,settings,label))return;
  // Transactional metadata copy. A refusal leaves the old keys measurable;
  // the caller invalidates numeric qualification before entering this path.
  std::array<std::string,4> next{settings.SeedText,settings.WorldGenPackId,settings.WorldGenPresetId,label};
  keys.swap(next);
}
}

RuntimeTextInputSourceSnapshot UWorldCooperativeSession::ReadGenerationPlanTextStorage() const noexcept
{
  std::array<size_t,4> requests{};bool known=true,overflow=false;
  for(size_t i=0;i<requests.size();++i){StlSourceStorage s;s.Text(Gen.PlanTextKeys[i]);requests[i]=s.bytes.requested;known&=s.bytes.supported;overflow|=s.bytes.overflow;}
  return ComposeRuntimeTextInputRequests(requests,known,overflow);
}

void UWorldCooperativeSession::InvalidateGenerationPlanSource() noexcept
{
  const auto previous=Gen.PlanSource.revision;
  if(previous==UINT64_MAX){Gen.PlanSource.known=false;return;}
  Gen.PlanSource={};Gen.PlanSource.revision=previous+1;
}

void UWorldCooperativeSession::PublishGenerationPlanSource(UWorld &world,const ProceduralSettings *worker_settings) noexcept
{
  InvalidateGenerationPlanSource();auto &capture=Gen.PlanSource;
  if(capture.revision==UINT64_MAX||!Gen.GridReady||!world.BlockRegistry)return;
  try
  {
    const auto input=ReadTerrainInputSource(world);
    if(!input.initialized||!input.world_bound||!input.epoch)return;
    capture.patch={Gen.GenPatchMinX,Gen.GenPatchMaxX,Gen.GenPatchMinZ,Gen.GenPatchMaxZ};
    capture.worker=worker_settings!=nullptr;
    capture.objects=world.ObjectLibrary;
    const auto content=CurrentGenerationPlanContent();if(!content.Pack||!content.Features)return;
    std::optional<UWorldGenContentPinScope> pin;if(!GetPinnedWorldGenContent())pin.emplace(content);
    std::optional<TerrainColumnRectangle> envelope;
    if(worker_settings)
    {
      if(!ParallelGen||!ParallelGen->Populator)return;
      const auto *actual=dynamic_cast<const UPipelineChunkPopulator*>(ParallelGen->Populator.get());
      if(!actual||typeid(*actual)!=typeid(UPipelineChunkPopulator))return;
      PublishGenerationPlanText(Gen.PlanTextKeys,*worker_settings,actual->GetQueuedInputOwnerLabel());
      capture.producer=ParallelGen->Populator.get();capture.settings=MakePipelineSettingsKey(*worker_settings);
      USettingsTextBudget settings_budget(*worker_settings);ChunkPopulateRequest request;
      request.chunkCoord={0,0,0};request.settings=*worker_settings;request.content=content;request.objects=world.ObjectLibrary;
      const auto source=ParallelGen->Populator->ReadUnscheduledGridInputSource(request);
      if(!source.Complete())return;capture.environment=source.environment;
      // Outward rounding of the representative full-chunk envelope is a
      // conservative relative extent for every actual worker grid address.
      const WorldGenWriteExtent extent{int64_t(source.write.min_x)*CHUNK_SIZE,int64_t(source.write.max_x)*CHUNK_SIZE,
          int64_t(source.write.min_z)*CHUNK_SIZE,int64_t(source.write.max_z)*CHUNK_SIZE};
      envelope=TerrainColumnRectangle::ExpandedBlocks(capture.patch.min_x,capture.patch.max_x,capture.patch.min_z,capture.patch.max_z,extent,true);
    }
    else
    {
      const auto *actual=dynamic_cast<const UComposableWorldGenerator*>(world.WorldGen.get());
      if(!actual||typeid(*actual)!=typeid(UComposableWorldGenerator)||
         &actual->GetContext().World!=&world.BlockWorld||&actual->GetContext().Registry!=world.BlockRegistry.get()||
         !actual->InspectRetainedStorageForWorld(true,&world).supported)return;
      const auto &ctx=actual->GetContext();const ObjectFeatureConfig *features=content.Features.get();
      capture.objects=ctx.Objects;
      PublishGenerationPlanText(Gen.PlanTextKeys,ctx.Settings,ctx.WorldgenOwnerPackId);
      if(ctx.ObjectFeatures&&(!ctx.ObjectFeatures->Vegetation.empty()||!ctx.ObjectFeatures->GroundCover.empty()||
          !ctx.ObjectFeatures->Decoration.empty()||!ctx.ObjectFeatures->Structures.empty()||!ctx.ObjectFeatures->CaveFeatures.empty()))
      {
        if(ctx.ObjectFeatures!=&world.GetResolvedObjectFeatures())return;
        features=ctx.ObjectFeatures;capture.resolved_revision=world.GetWorldGenInputState().SettingsRevision();
        if(!capture.resolved_revision||capture.resolved_revision==UINT64_MAX)return;
      }
      capture.producer=actual;capture.settings=MakePipelineSettingsKey(ctx.Settings);
      capture.configuration=GenerationPlanConfiguration(*actual);
      const WorldGenWriteInputView view{ctx.Settings,ctx.Registry,ctx.Objects,*features,ctx.WorldgenOwnerPackId};
      for(int attempt=0;attempt<2;++attempt)
      {
        const auto environment=GenerationPlanEnvironment(*world.BlockRegistry);
        const auto extents=GetWorldGenWriteExtents(view,actual->GetConfig(),actual->GetStageMask());
        if(!environment.Complete()||!environment.Same(GenerationPlanEnvironment(*world.BlockRegistry)))continue;
        if(!extents)return;capture.environment=environment;
        envelope=TerrainColumnRectangle::ExpandedBlocks(capture.patch.min_x,capture.patch.max_x,capture.patch.min_z,capture.patch.max_z,extents->synchronous_sample,false);break;
      }
    }
    if(!envelope||!envelope->CheckedCount()||!*envelope->CheckedCount())return;
    capture.envelope=*envelope;capture.pack=content.Pack;capture.biomes=content.Biomes;capture.features=content.Features;capture.refs=content.Refs;
    capture.known=capture.environment.Complete()&&capture.environment.mutable_revision==ReadWorldGenMutableInputRevision();
  }
  catch(...){capture.known=false;}
}

CooperativeTerrainGenerationPlanSource UWorldCooperativeSession::ReadTerrainGenerationPlanSource(const UWorld &world) const noexcept
{
  CooperativeTerrainGenerationPlanSource out;out.owner=this;out.world=&world;
  out.clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();out.manager_revision=world.BlockWorld.GetChunkManager().GetInputRevision();
  const auto input=ReadTerrainInputSource(world);out.epoch=input.epoch;out.frame=world.GetStreamingFrameEpoch();out.capture=Gen.PlanSource;
  out.patch={Gen.GenPatchMinX,Gen.GenPatchMaxX,Gen.GenPatchMinZ,Gen.GenPatchMaxZ};out.grid_ready=Gen.GridReady;
  out.direct_rows=Gen.GenColumnQueue.size();out.direct_index=Gen.GenColumnIndex;out.worker_rows=Gen.GenChunkQueue.size();out.worker_index=Gen.GenChunkScheduleIndex;
  out.worker=world.GetProceduralSettings().AsyncChunkGeneration;
  out.known=!out.clock.expired()&&((!input.initialized&&!Active&&!out.direct_rows&&!out.worker_rows)||(input.initialized&&input.world_bound&&input.epoch));
  out.known=out.known&&out.frame!=UINT64_MAX&&out.manager_revision!=UINT64_MAX&&out.direct_index<=out.direct_rows&&out.worker_index<=out.worker_rows&&out.capture.revision!=UINT64_MAX;
  if(!out.known||!out.Remaining())return out;
  out.known=false;
  try
  {
    if(!out.grid_ready||!out.capture.known||out.capture.worker!=out.worker||!world.BlockRegistry||
       !SameGenerationPlanRect(out.patch,out.capture.patch)||!out.capture.environment.Same(GenerationPlanEnvironment(*world.BlockRegistry))||
       !out.capture.environment.Complete()||!SameGenerationPlanContent(out.capture,CurrentGenerationPlanContent()))return out;
    if(out.worker)
    {
      if(!ParallelGen||!ParallelGen->Populator||out.capture.objects!=world.ObjectLibrary||out.capture.producer!=ParallelGen->Populator.get()||
         out.capture.settings!=MakePipelineSettingsKey(world.GetProceduralSettings()))return out;
      const auto *actual=dynamic_cast<const UPipelineChunkPopulator*>(ParallelGen->Populator.get());
      if(!actual||!SameGenerationPlanText(Gen.PlanTextKeys,world.GetProceduralSettings(),actual->GetQueuedInputOwnerLabel()))return out;
    }
    else
    {
      const auto *actual=dynamic_cast<const UComposableWorldGenerator*>(world.WorldGen.get());
      if(!actual||out.capture.producer!=actual||actual->GetContext().Objects!=out.capture.objects||
         &actual->GetContext().World!=&world.BlockWorld||&actual->GetContext().Registry!=world.BlockRegistry.get()||
         out.capture.configuration!=GenerationPlanConfiguration(*actual)||
         !actual->InspectRetainedStorageForWorld(true,&world).supported||out.capture.settings!=MakePipelineSettingsKey(actual->GetContext().Settings))return out;
      if(!SameGenerationPlanText(Gen.PlanTextKeys,actual->GetContext().Settings,actual->GetContext().WorldgenOwnerPackId))return out;
      if(out.capture.resolved_revision&&(actual->GetContext().ObjectFeatures!=&world.GetResolvedObjectFeatures()||out.capture.resolved_revision!=world.GetWorldGenInputState().SettingsRevision()))return out;
      if(!out.capture.resolved_revision&&actual->GetContext().ObjectFeatures&&
          (!actual->GetContext().ObjectFeatures->Vegetation.empty()||!actual->GetContext().ObjectFeatures->GroundCover.empty()||
           !actual->GetContext().ObjectFeatures->Decoration.empty()||!actual->GetContext().ObjectFeatures->Structures.empty()||!actual->GetContext().ObjectFeatures->CaveFeatures.empty()))return out;
    }
    out.known=true;
  }
  catch(...){out.known=false;}
  return out;
}

bool UWorldCooperativeSession::IsTerrainGenerationPlanSourceCurrent(const UWorld &world,const CooperativeTerrainGenerationPlanSource &s) const noexcept
{
  if(!s.InputColumnsUpper())return false;const auto c=ReadTerrainGenerationPlanSource(world);
  const auto &a=s.capture;const auto &b=c.capture;
  return c.InputColumnsUpper()&&s.owner==c.owner&&s.world==c.world&&SameGenerationPlanOwner(s.clock,c.clock)&&
      s.epoch==c.epoch&&s.frame==c.frame&&s.manager_revision==c.manager_revision&&s.direct_rows==c.direct_rows&&s.direct_index==c.direct_index&&
      s.worker_rows==c.worker_rows&&s.worker_index==c.worker_index&&s.worker==c.worker&&s.grid_ready==c.grid_ready&&s.known==c.known&&
      SameGenerationPlanRect(s.patch,c.patch)&&a.revision==b.revision&&a.producer==b.producer&&a.objects==b.objects&&a.resolved_revision==b.resolved_revision&&
      a.worker==b.worker&&a.known==b.known&&a.settings==b.settings&&a.configuration==b.configuration&&a.environment.Same(b.environment)&&
      SameGenerationPlanRect(a.patch,b.patch)&&SameGenerationPlanRect(a.envelope,b.envelope)&&
      SameGenerationPlanOwner(a.pack,b.pack)&&SameGenerationPlanOwner(a.biomes,b.biomes)&&SameGenerationPlanOwner(a.features,b.features)&&SameGenerationPlanOwner(a.refs,b.refs);
}

void UWorldCooperativeSession::InitGenerationGrid(
    UWorld &world, const bool center_on_load_focus)
{
  InvalidateGenerationPlanSource();
  Gen.GridReady=false;
  const auto focus=center_on_load_focus?world.GetPreferredLoadFocusBlock():glm::ivec3(0);
  const int collision=world.PhysicsFlags.EnableCollisionReadinessGate?world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks:1;
  const auto plan=CooperativeGenerationGrid::From(focus.x,focus.z,world.RenderDistanceChunks,collision,kStreamUnloadMarginChunks);
  if(!plan)throw std::length_error("Cooperative generation grid exceeds coordinate or progress domain");
  if (!world.WorldGen)
  {
    world.RebuildWorldGenPipeline();
  }
  else if (world.ObjectLibrary && world.BlockRegistry)
  {
    world.ObjectLibrary->RebindBlockIds(*world.BlockRegistry);
  }
  Gen.GenCenterX=focus.x;Gen.GenCenterZ=focus.z;
  const int min_x=int(plan->blocks.min_x),max_x=int(plan->blocks.max_x),min_z=int(plan->blocks.min_z),max_z=int(plan->blocks.max_z);
  Gen.GenPatchMinX = min_x;
  Gen.GenPatchMaxX = max_x;
  Gen.GenPatchMinZ = min_z;
  Gen.GenPatchMaxZ = max_z;

  Gen.GenColumnQueue.clear();
  Gen.GenColumnQueue.reserve(static_cast<size_t>(plan->samples));
  for (int64_t x = min_x; x <= max_x; ++x)
  {
    for (int64_t z = min_z; z <= max_z; ++z)
    {
      Gen.GenColumnQueue.push_back({int(x), int(z)});
    }
  }
  std::sort(Gen.GenColumnQueue.begin(), Gen.GenColumnQueue.end(),
            [this](const GenColumnEntry &a, const GenColumnEntry &b)
            {
              const int64_t ax=int64_t(a.X)-Gen.GenCenterX,az=int64_t(a.Z)-Gen.GenCenterZ,bx=int64_t(b.X)-Gen.GenCenterX,bz=int64_t(b.Z)-Gen.GenCenterZ;
              const int64_t da=ax*ax+az*az,db=bx*bx+bz*bz;
              return da < db;
            });

  Gen.GenColumnIndex = 0;
  Gen.GenTotalColumns = static_cast<int>(Gen.GenColumnQueue.size());
  Gen.GenDoneColumns = 0;

  Gen.GenChunkQueue.clear();
  Gen.GenChunkScheduleIndex = 0;
  delete ParallelGen;
  ParallelGen = nullptr;
  const auto chunk_bounds = TerrainColumnRectangle::FromBlocks(min_x, max_x, min_z, max_z);
  const int min_cx = static_cast<int>(chunk_bounds.min_x);
  const int max_cx = static_cast<int>(chunk_bounds.max_x);
  const int min_cz = static_cast<int>(chunk_bounds.min_z);
  const int max_cz = static_cast<int>(chunk_bounds.max_z);
  Gen.GenChunkQueue.reserve(static_cast<size_t>(*plan->columns.CheckedCount()));
  for (int cx = min_cx; cx <= max_cx; ++cx)
  {
    for (int cz = min_cz; cz <= max_cz; ++cz)
    {
      Gen.GenChunkQueue.push_back({cx, cz});
    }
  }
  std::sort(Gen.GenChunkQueue.begin(), Gen.GenChunkQueue.end(),
            [this](const GenChunkEntry &a, const GenChunkEntry &b)
            {
              const int64_t ax = int64_t(a.Cx) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t az = int64_t(a.Cz) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t bx = int64_t(b.Cx) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t bz = int64_t(b.Cz) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t da = (ax - Gen.GenCenterX) * (ax - Gen.GenCenterX) +
                             (az - Gen.GenCenterZ) * (az - Gen.GenCenterZ);
              const int64_t db = (bx - Gen.GenCenterX) * (bx - Gen.GenCenterX) +
                             (bz - Gen.GenCenterZ) * (bz - Gen.GenCenterZ);
              return da < db;
            });
  if (world.GetProceduralSettings().AsyncChunkGeneration)
  {
    // Parallel generation commits complete chunks, so its progress numerator
    // advances by CHUNK_SIZE squared per result rather than one column entry.
    Gen.GenTotalColumns =
        static_cast<int>(plan->worker_samples);
  }
  Gen.GridReady=true;
  if(!world.GetProceduralSettings().AsyncChunkGeneration)PublishGenerationPlanSource(world);
}

bool UWorldCooperativeSession::EnsureParallelGenerationInfrastructure(
    UWorld &world)
{
  const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  if(WorkerSources&&(WorkerWorld!=&world||WorkerClock.expired()||WorkerClock.owner_before(clock)||clock.owner_before(WorkerClock)))
  {
    if(WorkerSources->bank.Read().leased)return false;
    WorkerSources.reset();WorkerWorld=nullptr;WorkerClock.reset();
  }
  if(!WorkerSources){WorkerSources=std::make_shared<GenerationResultSourceOwner>();WorkerWorld=&world;WorkerClock=clock;}
  if (!ParallelGen)
  {
    ParallelGen = new CooperativeParallelGenState();
  }
  if (!ParallelGen->Populator ||
      ParallelGen->PopulatorObjectLibrary != world.ObjectLibrary || ParallelGen->PopulatorRegistry!=world.BlockRegistry.get())
  {
    const auto work=ParallelGen->Pool.GetSnapshot();
    if(work.pending || work.active)return false;
    ParallelGen->Populator = std::make_unique<UPipelineChunkPopulator>(
        *world.BlockRegistry, world.ObjectLibrary, world.WorldgenOwnerPackId);
    ParallelGen->PopulatorObjectLibrary = world.ObjectLibrary;
    ParallelGen->PopulatorRegistry=world.BlockRegistry.get();
  }
  return !ParallelGen->Cancelled.load(std::memory_order_acquire);
}

bool UWorldCooperativeSession::AdvanceParallelGeneration(UWorld &world,
                                                         int budget)
{
  NoteInputWorld(world);
  if(!Input.WorldBound || Input.World!=&world)return false;
  if(!EnsureParallelGenerationInfrastructure(world))return false;
  if (!ParallelGen || !ParallelGen->Populator)
  {
    return AdvanceGeneration(world, budget);
  }

  world.SetCooperativeBulkGenerating(true);
  CooperativeSettingsStorage::Scheduling scheduling;
  const ProceduralSettings settings = world.GetProceduralSettings();
  PublishGenerationPlanSource(world,&settings);
  const std::size_t max_inflight = ParallelGen->Pool.GetWorkerCount()*2;
  UChunkGenerationRegistry *tokens =
      world.Streaming ? &world.Streaming->GetChunkGenTokens() : nullptr;

  auto ready = ParallelGen->Completed.DrainUpTo(static_cast<std::size_t>(budget) * 2);
  size_t acknowledged = 0;
  try
  {
    for (ChunkPopulateResult &result : ready)
    {
      if (result.discarded)
      {
        if (ParallelGen->InFlight > 0)
        {
          --ParallelGen->InFlight;
        }
        ++acknowledged;
        continue;
      }
      if (tokens)
      {
        const uint64_t current = tokens->Current(result.coord).sequence;
        if (!result.token.IsValidFor(result.coord, current))
        {
          if (ParallelGen->InFlight > 0)
          {
            --ParallelGen->InFlight;
          }
          ++acknowledged;
          continue;
        }
      }
      if(Gen.GenDoneColumns>INT_MAX-CHUNK_SIZE*CHUNK_SIZE)throw std::length_error("Cooperative worker progress overflow");
      RecordWorkerInstallSource(result); // Actual cooperative worker preinstall source.
      {
        const auto input=ReadTerrainInputSource(world);
        const auto worker=ReadTerrainWorkerSource(world);
        const auto &lease=result.cooperativeSourceLease;
        const bool known=input.initialized&&input.active&&input.InputColumnsUpper()&&IsTerrainInputSourceCurrent(world,input)&&
            worker.operation_initialized&&worker.active_operation&&worker.world_bound&&worker.epoch==input.epoch&&
            !worker.clock.owner_before(input.clock)&&!input.clock.owner_before(worker.clock)&&
            lease&&WorkerSources&&lease->owner==WorkerSources&&result.buffer.IsCooperativeGenerationSourceBoundTo(lease,result.coord);
        const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
            known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,
            known?std::optional<uint64_t>{result.buffer.GetGenerationColumnWriteSource().columns_upper}:std::nullopt);
        result.buffer.ApplyTo(world.BlockWorld);
      }
      Gen.GenDoneColumns += CHUNK_SIZE * CHUNK_SIZE;
      if (ParallelGen->InFlight > 0)
      {
        --ParallelGen->InFlight;
      }
      ++acknowledged;
    }
  }
  catch (...)
  {
    // Every selected value retains its original bounded physical lease.
    // The preallocated ring also covers concurrent worker completions.
    ParallelGen->Completed.PushRange(ready.data() + acknowledged, ready.size() - acknowledged);
    throw;
  }

  int scheduled = 0;
  while (Gen.GenChunkScheduleIndex < Gen.GenChunkQueue.size() &&
         ParallelGen->InFlight < max_inflight && scheduled < int64_t(budget) * 2)
  {
    auto lease=GenerationColumnSourceLease::TryCreate(WorkerSources,typeid(*ParallelGen->Populator)==typeid(UPipelineChunkPopulator));
    if(!lease)break;
    const GenChunkEntry &entry = Gen.GenChunkQueue[Gen.GenChunkScheduleIndex];
    ChunkPopulateRequest request;
    request.chunkCoord = glm::ivec3(entry.Cx, 0, entry.Cz);
    request.settings = settings;
    const auto *cancelled=&ParallelGen->Cancelled;
    if (tokens)
    {
      request.token = tokens->Current(request.chunkCoord);
      const uint64_t start_sequence = request.token.sequence;
      const glm::ivec3 coord = request.chunkCoord;
      request.shouldCancel = [tokens, coord, start_sequence,cancelled]()
      { return cancelled->load(std::memory_order_acquire) || tokens->Current(coord).sequence != start_sequence; };
    }
    else
    {
      request.token.coord = request.chunkCoord;
      request.token.sequence = 1;
      request.shouldCancel=[cancelled]{return cancelled->load(std::memory_order_acquire);};
    }
    request.columnOrigin = glm::ivec2(Gen.GenCenterX, Gen.GenCenterZ);
    request.hasColumnOrigin = true;
    request.objects = world.ObjectLibrary;
    request.content = CaptureWorldGenContentSnapshot();
    request.outputSource=GenerationColumnSourceObserver(lease);
    UPipelineChunkPopulator *populator = ParallelGen->Populator.get();
    UCompletedJobQueue<ChunkPopulateResult> *completed =
        &ParallelGen->Completed;
    EnqueueCooperativePopulate(ParallelGen->Pool,populator,request,completed);
    ++ParallelGen->InFlight;++scheduled;++Gen.GenChunkScheduleIndex;
  }

  const bool queue_empty =
      Gen.GenChunkScheduleIndex >= Gen.GenChunkQueue.size() &&
      ParallelGen->InFlight == 0 && ParallelGen->Completed.Empty();
  if (queue_empty)
  {
    // UX U2/S3: workers may still be running their last jobs; drain over
    // frames (short non-blocking wait per tick) instead of blocking the
    // main thread up to 2 seconds.
    if (ParallelGen->Pool.GetActiveJobCount() > 0)
    {
      (void)ParallelGen->Pool.WaitIdleFor(std::chrono::milliseconds(2));
      return false; // keep the generation phase alive one more frame
    }
    if (ParallelGen->Pool.GetActiveJobCount() == 0 &&
        ParallelGen->Pool.GetPendingJobCount() > 0)
    {
      std::cerr << "CoopGeneration: pending jobs with idle workers"
                << std::endl;
      ParallelGen->Pool.CancelPendingJobs();
      (void)ParallelGen->Completed.DrainAll();
      ParallelGen->InFlight = 0;
    }
    world.SetCooperativeBulkGenerating(false);
    return true;
  }
  return false;
}

void UWorldCooperativeSession::RecordWorkerInstallSource(const ChunkPopulateResult &result)
{
  if(WorkerInstallRevision==UINT64_MAX)WorkerInstalledKnown=false;else ++WorkerInstallRevision;
  const auto &lease=result.cooperativeSourceLease;
  if(!lease || !WorkerSources || lease->owner.owner_before(WorkerSources) || WorkerSources.owner_before(lease->owner) || lease->Invalidated())
  {WorkerInstalledKnown=false;return;}
  if(!result.buffer.Payload)return;
  if(result.buffer.Payload->SourceObserver.lifetime!=lease){WorkerInstalledKnown=false;return;}
  const auto s=result.buffer.GetGenerationColumnWriteSource();
  if(!s.Supported()){WorkerInstalledKnown=false;return;}
  const TerrainColumnRectangle rectangle{s.min_x,s.max_x,s.min_z,s.max_z};
  if(!WorkerInstalled.CheckedCount() || !*WorkerInstalled.CheckedCount())WorkerInstalled=rectangle;
  else {WorkerInstalled.min_x=std::min(WorkerInstalled.min_x,rectangle.min_x);WorkerInstalled.max_x=std::max(WorkerInstalled.max_x,rectangle.max_x);
    WorkerInstalled.min_z=std::min(WorkerInstalled.min_z,rectangle.min_z);WorkerInstalled.max_z=std::max(WorkerInstalled.max_z,rectangle.max_z);}
}

CooperativeTerrainWorkerSource UWorldCooperativeSession::ReadTerrainWorkerSource(const UWorld &world) const noexcept
{
  const auto input=ReadTerrainInputSource(world);CooperativeTerrainWorkerSource out;
  out.owner=this;out.world=&world;out.clock=input.clock;out.epoch=input.epoch;out.operation_initialized=input.initialized;
  out.active_operation=Active;out.kind=int(Kind);out.phase=int(CurrentPhase);out.world_bound=input.world_bound&&
    (!WorkerSources||(WorkerWorld==&world&&!WorkerClock.expired()&&!WorkerClock.owner_before(input.clock)&&!input.clock.owner_before(WorkerClock)));out.covered|=1;
  out.physical_limit=GenerationColumnSourceBank::Capacity;out.covered|=2;
  out.initialized=bool(WorkerSources);out.root=WorkerSources;
  if(WorkerSources)out.outputs=WorkerSources->bank.Read();out.covered|=4; // Actual cooperative retained output source.
  out.installed=WorkerInstalled;out.installed_known=WorkerInstalledKnown;out.install_revision=WorkerInstallRevision;out.covered|=8;
  out.queue_rows=Gen.GenChunkQueue.size();out.queue_index=Gen.GenChunkScheduleIndex;
  if(ParallelGen){const auto pool=ParallelGen->Pool.GetSnapshot();out.pool_initialized=true;out.workers=pool.workers;out.pending=pool.pending;out.active=pool.active;
    out.ready=ParallelGen->Completed.Size();out.inflight=ParallelGen->InFlight;}
  return out;
}

GenerationColumnSourceBank::AdmittedSummary UWorldCooperativeSession::ReadTerrainWorkerAdmittedSource(const UWorld &world) const noexcept
{
  try
  {
    const auto worker=ReadTerrainWorkerSource(world);
    if(!worker.Complete()||!WorkerSources||!world.BlockRegistry)return {};
    const auto env=GenerationPlanEnvironment(*world.BlockRegistry);
    auto out=WorkerSources->bank.ReadAdmitted(env);
    out.known=out.known&&out.revision==worker.outputs.revision&&out.leased==worker.outputs.leased&&
        env.Same(GenerationPlanEnvironment(*world.BlockRegistry));
    return out;
  }
  catch(...){return {};}
}

bool UWorldCooperativeSession::IsTerrainWorkerAdmittedSourceCurrent(const UWorld &world,const GenerationColumnSourceBank::AdmittedSummary &source) const noexcept
{return ReadTerrainWorkerSource(world).Complete()&&source.Same(ReadTerrainWorkerAdmittedSource(world));}

bool UWorldCooperativeSession::IsTerrainWorkerSourceCurrent(const UWorld &world,const CooperativeTerrainWorkerSource &s) const noexcept
{
  if(!s.Complete())return false;const auto c=ReadTerrainWorkerSource(world);
  return c.Complete() && s.owner==c.owner && s.world==c.world && !s.clock.owner_before(c.clock) && !c.clock.owner_before(s.clock) &&
    !s.root.owner_before(c.root) && !c.root.owner_before(s.root) && s.epoch==c.epoch && s.install_revision==c.install_revision &&
    s.outputs.revision==c.outputs.revision && s.outputs.leased==c.outputs.leased && s.outputs.known==c.outputs.known &&
    s.outputs.preparing==c.outputs.preparing && s.outputs.unknown==c.outputs.unknown && s.outputs.empty==c.outputs.empty &&
    s.outputs.columns_sum==c.outputs.columns_sum && s.outputs.columns_max==c.outputs.columns_max && s.outputs.overflow==c.outputs.overflow &&
    s.installed.min_x==c.installed.min_x && s.installed.max_x==c.installed.max_x && s.installed.min_z==c.installed.min_z && s.installed.max_z==c.installed.max_z &&
    s.physical_limit==c.physical_limit && s.workers==c.workers && s.pending==c.pending && s.active==c.active && s.ready==c.ready && s.inflight==c.inflight &&
    s.queue_rows==c.queue_rows && s.queue_index==c.queue_index && s.covered==c.covered && s.kind==c.kind && s.phase==c.phase &&
    s.initialized==c.initialized && s.operation_initialized==c.operation_initialized && s.active_operation==c.active_operation &&
    s.world_bound==c.world_bound && s.installed_known==c.installed_known && s.pool_initialized==c.pool_initialized;
}

bool UWorldCooperativeSession::IsCooperativeDiskInputCurrent(const UWorld &world,glm::ivec3 coord,
    const std::string &folder,bool declared,bool column) const
{
  const auto input=ReadTerrainInputSource(world);
  if(!world.Persistence||!world.BlockRegistry||!input.initialized||!input.active||!input.InputColumnsUpper()||
     !IsTerrainInputSourceCurrent(world,input)||folder!=world.GetWorldFolderPath())return false;
  const auto read=world.Persistence->ReadTerrainReadAdmissionSource(world);
  if(!world.Persistence->IsTerrainReadAdmissionSourceBound(world,read))return false;
  if(column)
  {
    const auto &settings=world.GetProceduralSettings();
    if(coord.y!=0||settings.MinHeight>settings.MaxHeight||
       !TerrainSliceInstallDomain::Addressable({coord.x,FloorDiv(settings.MinHeight,CHUNK_SIZE),coord.z},CHUNK_SIZE)||
       !TerrainSliceInstallDomain::Addressable({coord.x,FloorDiv(settings.MaxHeight,CHUNK_SIZE),coord.z},CHUNK_SIZE))return false;
  }
  else if(!TerrainSliceInstallDomain::Addressable(coord,CHUNK_SIZE))return false;
  if(Kind==WorldCoopKind::Save)
  {
    const auto *streamer=world.Streaming?world.Streaming->GetStreamer():nullptr;
    const auto ingress=streamer?streamer->GetTerrainIngressSource():TerrainIngressSource{};
    return column&&world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(coord)&&streamer&&
      ingress.Complete()&&ingress.owner==streamer&&ingress.manager==&world.BlockWorld.GetChunkManager();
  }
  return Kind==WorldCoopKind::Load&&declared;
}

bool UWorldCooperativeSession::LoadOneChunkFile(
    UWorld &world, const std::filesystem::path &path)
{
  NoteInputWorld(world);
  const std::string stem = path.stem().string();
  const size_t u1 = stem.find('_');
  const size_t u2 = stem.find('_', u1 + 1);
  if (u1 == std::string::npos || u2 == std::string::npos)
  {
    return false;
  }
  try
  {
    const int cx = std::stoi(stem.substr(0, u1));
    const int cy = std::stoi(stem.substr(u1 + 1, u2 - u1 - 1));
    const int cz = std::stoi(stem.substr(u2 + 1));
    if (!world.BlockRegistry)
    {
      return false;
    }
    const int placed = [&]
    {
      const bool declared=Input.LegacyKnown&&ChunkFileIndex<ChunkFiles.size()&&ChunkFiles[ChunkFileIndex]==path;
      const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
          IsCooperativeDiskInputCurrent(world,{cx,cy,cz},FolderPath,declared,false)?
            TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,uint64_t{1});
      return world.GetChunkStorage().LoadChunk(glm::ivec3(cx,cy,cz),world.BlockWorld,FolderPath,*world.BlockRegistry);
    }();
    if (placed >= 0)
    {
      ++ChunkFilesRead;
      VoxelsFromChunkFiles += static_cast<size_t>(placed);
      return true;
    }
  }
  catch (const std::bad_alloc &)
  {
    throw;
  }
  catch (const std::exception &e)
  {
    std::cerr << "Skipping chunk file " << path.string() << ": " << e.what()
              << std::endl;
  }
  return false;
}

bool UWorldCooperativeSession::AdvanceGeneration(UWorld &world, int budget)
{
  NoteInputWorld(world);
  PublishGenerationPlanSource(world);
  if (!world.WorldGen)
  {
    return true;
  }
  // UX U2/S2: the sync fallback previously trusted a column-count budget;
  // a heavy column (caves, water) made a single frame unbounded. Wall cap.
  const auto tick_start = std::chrono::steady_clock::now();
  constexpr double kMaxWallMs = 40.0;
  std::optional<UWorldGenContentPinScope> pin;
  if(budget>0 && Gen.GenColumnIndex<Gen.GenColumnQueue.size())
  {
    if(!GetPinnedWorldGenContent())pin.emplace(CaptureWorldGenContentSnapshot());
    if(Direct.Attempts==UINT64_MAX || Direct.Revision==UINT64_MAX)Direct.Unknown=true;
    else {++Direct.Attempts;++Direct.Revision;}
    PublishDirectWriteSource(world); // Actual cooperative direct prewrite source.
  }
  int processed = 0;
  while (processed < budget && Gen.GenColumnIndex < Gen.GenColumnQueue.size())
  {
    if(Gen.GenDoneColumns==INT_MAX)throw std::length_error("Cooperative direct progress overflow");
    const GenColumnEntry &entry = Gen.GenColumnQueue[Gen.GenColumnIndex];
    {
      const auto input=ReadTerrainInputSource(world);
      const auto direct=ReadTerrainDirectSource(world);
      const bool known=input.initialized&&input.active&&input.InputColumnsUpper()&&
          IsTerrainInputSourceCurrent(world,input)&&direct.active&&direct.ColumnsUpper()&&
          IsTerrainDirectSourceCurrent(world,direct)&&direct.last_producer==reinterpret_cast<uintptr_t>(world.WorldGen.get())&&
          (Kind==WorldCoopKind::Load||Kind==WorldCoopKind::Create);
      const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
          known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,direct.ColumnsUpper());
      world.WorldGen->GenerateColumn(entry.X, entry.Z);
    }
    ++Gen.GenColumnIndex;
    ++Gen.GenDoneColumns;
    ++processed;
    const double wall_ms = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tick_start)
                               .count();
    if (wall_ms >= kMaxWallMs)
    {
      break;
    }
  }
  return Gen.GenColumnIndex >= Gen.GenColumnQueue.size();
}

void UWorldCooperativeSession::PublishDirectWriteSource(UWorld &world)
{
  if(Direct.Published==UINT64_MAX){Direct.Unknown=true;return;}
  ++Direct.Published;Direct.LastProducer=reinterpret_cast<uintptr_t>(world.WorldGen.get());
  const auto *actual=dynamic_cast<const UComposableWorldGenerator*>(world.WorldGen.get());
  if(!Gen.GridReady || !actual || typeid(*actual)!=typeid(UComposableWorldGenerator) ||
     &actual->GetContext().World!=&world.BlockWorld || &actual->GetContext().Registry!=world.BlockRegistry.get() ||
     !actual->InspectRetainedStorageForWorld(true,&world).supported){Direct.Unknown=true;return;}
  std::optional<WorldGenWriteExtents> extents;
  try {extents=GetWorldGenWriteExtents(*actual);}catch(...){Direct.Unknown=true;return;}
  if(!extents){Direct.Unknown=true;return;}
  Direct.LastExtent=extents->synchronous_sample;
  const auto rectangle=TerrainColumnRectangle::ExpandedBlocks(Gen.GenPatchMinX,Gen.GenPatchMaxX,Gen.GenPatchMinZ,Gen.GenPatchMaxZ,Direct.LastExtent,false);
  if(!rectangle){Direct.Unknown=true;throw std::length_error("Cooperative direct write domain is unaddressable");}
  if(Direct.Published==1)Direct.Envelope=*rectangle;
  else {Direct.Envelope.min_x=std::min(Direct.Envelope.min_x,rectangle->min_x);Direct.Envelope.max_x=std::max(Direct.Envelope.max_x,rectangle->max_x);
    Direct.Envelope.min_z=std::min(Direct.Envelope.min_z,rectangle->min_z);Direct.Envelope.max_z=std::max(Direct.Envelope.max_z,rectangle->max_z);}
}

CooperativeTerrainDirectSource UWorldCooperativeSession::ReadTerrainDirectSource(const UWorld &world) const noexcept
{
  const auto input=ReadTerrainInputSource(world);CooperativeTerrainDirectSource out;
  out.owner=this;out.world=&world;out.clock=input.clock;out.epoch=input.epoch;out.initialized=input.initialized;
  out.active=Active;out.kind=int(Kind);out.phase=int(CurrentPhase);out.world_bound=input.world_bound;
  out.envelope=Direct.Envelope;out.last_extent=Direct.LastExtent;out.last_producer=Direct.LastProducer;
  out.revision=Direct.Revision;out.attempts=Direct.Attempts;out.published=Direct.Published;out.unknown=Direct.Unknown;return out;
}

bool UWorldCooperativeSession::IsTerrainDirectSourceCurrent(const UWorld &world,const CooperativeTerrainDirectSource &s) const noexcept
{
  if(!s.Complete())return false;const auto c=ReadTerrainDirectSource(world);
  return c.Complete() && s.owner==c.owner && s.world==c.world && !s.clock.owner_before(c.clock) && !c.clock.owner_before(s.clock) &&
    s.epoch==c.epoch && s.revision==c.revision && s.attempts==c.attempts && s.published==c.published && s.last_producer==c.last_producer &&
    s.envelope.min_x==c.envelope.min_x && s.envelope.max_x==c.envelope.max_x && s.envelope.min_z==c.envelope.min_z && s.envelope.max_z==c.envelope.max_z &&
    s.last_extent.min_x==c.last_extent.min_x && s.last_extent.max_x==c.last_extent.max_x && s.last_extent.min_z==c.last_extent.min_z && s.last_extent.max_z==c.last_extent.max_z &&
    s.initialized==c.initialized && s.active==c.active && s.world_bound==c.world_bound && s.unknown==c.unknown && s.kind==c.kind && s.phase==c.phase;
}

bool UWorldCooperativeSession::SealFluidInGenerationPatchRow(UWorld &world)
{
  const ProceduralSettings &settings = world.GetProceduralSettings();
  if (!settings.FillWater || !world.BlockRegistry)
  {
    return true;
  }
  const int min_cx = FloorDiv(Gen.GenPatchMinX, CHUNK_SIZE);
  const int max_cx = FloorDiv(Gen.GenPatchMaxX, CHUNK_SIZE);
  const int min_cz = FloorDiv(Gen.GenPatchMinZ, CHUNK_SIZE);
  const int max_cz = FloorDiv(Gen.GenPatchMaxZ, CHUNK_SIZE);
  if (Gen.FluidSealNextCx == INT_MIN)
  {
    Gen.FluidSealNextCx = min_cx;
  }
  if (Gen.FluidSealNextCx > max_cx)
  {
    Gen.FluidSealNextCx = INT_MIN;
    return true;
  }
  for (int cz = min_cz; cz <= max_cz; ++cz)
  {
    (void)SealFluidShoreOnChunkCommitted(
        world.BlockWorld, *world.BlockRegistry, settings,
        world.WorldgenOwnerPackId, glm::ivec3(Gen.FluidSealNextCx, 0, cz));
  }
  ++Gen.FluidSealNextCx;
  return Gen.FluidSealNextCx > max_cx;
}

void UWorldCooperativeSession::SealFluidInGenerationPatch(UWorld &world)
{
  // UX U2/S5: kept for synchronous callers (headless); the coop create path
  // uses SealFluidInGenerationPatchRow across frames.
  Gen.FluidSealNextCx = INT_MIN;
  while (!SealFluidInGenerationPatchRow(world))
  {
  }
}

bool UWorldCooperativeSession::Tick(UWorld &world, IUProgressSink &sink,
                                     int chunkBudget, WorldSaveRelocation *relocation)
try
{
  NoteInputWorld(world);
  if (!Active || Failed)
  {
    return true;
  }

  const int budget = std::max(1, chunkBudget);

  if (Kind == WorldCoopKind::Save && CurrentPhase >= Phase::SaveChunks &&
      CurrentPhase <= Phase::SaveMetadataDiag &&
      (world.GetWorldFolderPath() != (StagedSaveSource.empty() ? FolderPath : StagedSaveSource) ||
       world.ProceduralTemplate.MinHeight != Save.MinY ||
       world.ProceduralTemplate.MaxHeight != Save.MaxY ||
       (world.BlockRegistry
            ? world.BlockRegistry->GetDefinitionsCatalogSnapshot()
            : nullptr) != Save.Catalog))
  {
    FailSave(world, sink,
             "World save context changed. Local edits remain in memory; retry "
             "saving.");
    return true;
  }

  switch (CurrentPhase)
  {
  case Phase::Init:
  {
    HandlePhaseInit(world, sink, budget);
    break;
  }
  case Phase::Metadata:
  {
    world.LoadWorldData(FolderPath + "/world_data.json");
    ProceduralSettings settings = world.GetProceduralSettings();
    settings.AsyncChunkGeneration = RuntimeAsyncChunkGeneration;
    settings.AsyncChunkIo = RuntimeAsyncChunkIo;
    settings.MaxChunkCommitsPerFrame = RuntimeMaxChunkCommitsPerFrame;
    world.SetProceduralSettings(settings, /*rebuildPipeline=*/false);
    if (world.OnAfterWorldDataLoaded)
    {
      world.OnAfterWorldDataLoaded();
    }
    CurrentPhase = Phase::Entities;
    Report(sink, "metadata", kPhaseWeightMetadata, "Loading world data...");
    break;
  }
  case Phase::Entities:
  {
    world.ResetCreaturesBeforeEntityLoad();
    auto &plan = *OwnershipPlan;
    world.Persistence->LoadUsers(world, FolderPath + "/users.json", &plan.users);
    if (plan.recovery || std::filesystem::exists(FolderPath + "/creatures.json"))
      world.Environment.LoadCreatures(FolderPath + "/creatures.json", &plan.creatures);
    world.LinkUsersToPlayerCreatures();
    world.RefreshBlockRegistry();
    UWorldItemSystem::Instance().ReconcileOwnership(world);
    PublishOwnershipRepair(FolderPath, plan);
    if (plan.recovery)
      CubatariumLogInfo("Load", "ownership_recovered backup=" + plan.backup.string());
    world.OwnershipRecoveryNotice = plan.recovery;
    OwnershipPlan.reset();
    world.OwnershipWriteBlocked = false;
    world.GetChunkStorage().ApplyStorageMarkerFromDisk(FolderPath);
    // The catalog is final (RefreshBlockRegistry above) and nothing has been
    // decoded yet: bind the world's block id table before ScanChunks.
    if (world.Persistence)
      world.Persistence->ApplyBlockIdTable(world);
    Spatial.SpatialStreamingLoad =
        world.IsStreamingEnabled() && world.HasPersistedSave;
    // Read the saved halo before warming meshes. Otherwise the approach
    // ring repeatedly requests transient light until gameplay has applied
    // hundreds of already persisted sections one by one.
    if (world.RenderDistanceChunks < 0 || world.RenderDistanceChunks > INT_MAX - 3)
      throw std::length_error("Cooperative spatial radius overflow");
    Spatial.SpatialRadius = RequiredWorldDomain::ForRenderDistance(
        world.RenderDistanceChunks, world.RequiresLightingLitGate()).data;
    Spatial.SpatialCenter = ResolveSpatialLoadCenter(world);
    CurrentPhase = Phase::ScanChunks;
    Report(sink, "entities", -1.f, "Loading entities...");
    break;
  }
  case Phase::ScanChunks:
  {
    // UX U2/S8: one directory batch per tick under a wall budget; a large
    // worlds dir no longer sweeps in a single tick.
    if (!Spatial.SpatialStreamingLoad && ChunkScanCursor == std::filesystem::directory_iterator{})
    {
      const auto chunks_dir = std::filesystem::path(FolderPath) / "chunks";
      if (std::filesystem::exists(chunks_dir))
        ChunkScanCursor = std::filesystem::directory_iterator(chunks_dir);
    }
    if (ScanChunkFilesBatch(8.0))
    {
      std::sort(ChunkFiles.begin(), ChunkFiles.end());
      CurrentPhase = Phase::LoadChunks;
    }
    Report(sink, "scan", -1.f, "Scanning chunk files...");
    break;
  }
  case Phase::LoadChunks:
  {
    HandlePhaseLoadChunks(world, sink, budget);
    break;
  }
  case Phase::SpatialChunks:
  {
    HandlePhaseSpatialChunks(world, sink, budget);
    break;
  }
  case Phase::RelightChunks:
  {
    HandlePhaseRelightChunks(world, sink, budget);
    break;
  }
  case Phase::RelightBulkChunks:
  {
    HandlePhaseRelightBulkChunks(world, sink, budget);
    break;
  }
  case Phase::RelightColumns:
  {
    HandlePhaseRelightColumns(world, sink, budget);
    break;
  }
  case Phase::RelightEmissiveBlockLight:
  {
    HandlePhaseRelightEmissiveBlockLight(world, sink, budget);
    break;
  }
  case Phase::MeshWarmup:
  {
    HandlePhaseMeshWarmup(world, sink, budget);
    break;
  }
  case Phase::PostLoadAnalysis:
  {
    HandlePhasePostLoadAnalysis(world, sink, budget);
    break;
  }
  case Phase::ProceduralFill:
  {
    HandlePhaseProceduralFill(world, sink, budget);
    break;
  }
  case Phase::ResolveSpawn:
  {
    HandlePhaseResolveSpawn(world, sink, budget);
    break;
  }
  case Phase::FinalizeWorld:
  {
    world.InitStreamerCallbacks();
    if (world.Streaming->HasStreamer() && world.LoadedFromChunkSave)
    {
      world.Streaming->MarkPersistedColumnsFromWorld();
    }
    if (world.MeshService->HasPendingDirty() ||
        world.MeshService->HasPendingAsyncMeshWork())
    {
      MeshWarmup.MeshWarmupFinalizeOnly = true;
      BeginMeshWarmup(world);
      Report(sink, "mesh_warmup",
             ProceduralFillLoadPath ? ProceduralFillProgressAfterGenerate()
                                    : CooperativeLoadProgressBase(),
             "Building terrain meshes...");
      break;
    }
    BeginPrepareEnter();
    break;
  }
  case Phase::PrepareEnter:
  {
    world.FinalizePlayerAfterWorldLoad();
    if (auto user = world.GetCurrentUser())
    {
      world.ApplyUserToCamera(user);
    }
    else
    {
      world.ApplySpawnToCamera();
    }
    CurrentPhase = Phase::PrepareView;
    const float prepare_base =
        Kind == WorldCoopKind::Create
            ? (CooperativeCreateMeshProgressBase() + kCreateWeightMeshWarmup)
            : (ProceduralFillLoadPath ? (ProceduralFillMeshProgressBase() +
                                         kProceduralFillWeightMeshWarmup)
                                      : CooperativeLoadProgressAfterMesh());
    Report(sink, "prepare_enter", prepare_base, "Placing player...");
    break;
  }
  case Phase::PrepareView:
  {
    HandlePhasePrepareView(world, sink, budget);
    break;
  }
  case Phase::DrainAsyncIo:
  {
    HandlePhaseDrainAsyncIo(world, sink, budget);
    break;
  }
  case Phase::CopySaveSource:
  {
    if (!relocation || world.GetWorldFolderPath() != StagedSaveSource)
    {
      FailSave(world, sink, "The current save location changed while preparing the move.");
      break;
    }
    Report(sink, "copy_save_source", -1.f, "Copying world files...");
    if (relocation->TickCopy(budget))
    {
      std::filesystem::create_directories(std::filesystem::path(FolderPath) / "chunks");
      ScanSaveChunkCoords(world);
      CurrentPhase = Phase::SaveChunks;
    }
    break;
  }
  case Phase::ScanSaveChunks:
  {
    // Streaming is paused and older writes have drained. A shore pass can
    // dirty a neighboring column, so collect the save list only afterwards.
    // One column per tick, including when a caller gives us a large I/O budget.
    if (ResumeStreamingAfterSave && world.Streaming &&
        world.Streaming->ServeNextTerrainShoreSealForSave(world))
    {
      Report(sink, "scan", 0.01f, "Preparing shore barriers...");
      break;
    }
    CubatariumLogInfo("Save", "scan_save_chunks begin");
    ScanSaveChunkCoords(world);
    CurrentPhase = Phase::SaveChunks;
    Report(sink, "scan", 0.02f, "Collecting chunks...");
    CubatariumLogInfo("Save", std::string("scan_save_chunks end count=") +
                                  std::to_string(Save.SaveChunkCoords.size()));
    break;
  }
  case Phase::SaveChunks:
  {
    HandlePhaseSaveChunks(world, sink, budget);
    break;
  }
  case Phase::SaveMetadataMarker:
  {
    // Separate filesystem phases, except for the two halves of ownership.
    // They must observe the same game tick, including during autosave.
    CubatariumLogInfo("Save", "save_metadata begin");
    if (!world.GetChunkStorage().WriteStorageMarker(FolderPath,
                                                   &SaveFailureCode))
    {
      FailSave(world, sink,
               "Cannot save world metadata. Local changes remain in memory.");
      break;
    }
    CurrentPhase = Phase::SaveMetadataUsers;
    Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    break;
  }
  case Phase::SaveMetadataUsers:
  {
    // A pickup between these calls would be absent from both snapshots.
    world.SaveUsers(FolderPath + "/users.pending.json");
    world.SaveCreatures(FolderPath + "/creatures.pending.json");
    CurrentPhase = Phase::SaveMetadataCreatures;
    Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    break;
  }
  case Phase::SaveMetadataCreatures:
  {
    PublishOwnershipSave(FolderPath);
    CurrentPhase = Phase::SaveMetadataWorldData;
    Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    break;
  }
  case Phase::SaveMetadataWorldData:
  {
    world.SaveWorldData(FolderPath + "/world_data.json");
    CurrentPhase = Phase::SaveMetadataDiag;
    Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    break;
  }
  case Phase::SaveMetadataDiag:
  {
    if (world.Persistence)
      Save.LightFlagsRevision = world.Persistence->WriteSessionLightFlags(FolderPath);
    if (!StagedSaveSource.empty())
    {
      const auto folder = std::filesystem::path(FolderPath);
      if (!ValidOwnershipBundle(ReadOwnershipJson(folder / "ownership_snapshot.json")) ||
          ReadOwnershipJson(folder / "world_data.json").at("world_name") != world.GetWorldName())
      {
        FailSave(world, sink, "The relocated world metadata could not be verified.");
        break;
      }
      CurrentPhase = Phase::Done;
      Active = false;
      Report(sink, "save_staged", -1.f, "Checking the relocated world...");
      break;
    }
    world.SaveMovementDiagnostics(FolderPath + "/movement_diagnostics.json");
    if (world.Persistence)
      world.Persistence->AcknowledgeSessionLightFlags(Save.LightFlagsRevision);
    auto &manager = world.BlockWorld.GetChunkManager();
    for (const auto &[ground, stamp] : Save.WrittenColumns)
    {
      if (stamp.Matches(manager))
        AcknowledgeTerrainColumnEdits(manager, world.ModifiedChunks, ground,
                                      stamp, Save.MinY, Save.MaxY);
      else
        world.ModifiedChunks.insert(
            {ground.x, FloorDiv(Save.MinY, CHUNK_SIZE), ground.z});
    }
    manager.ForEachTerrainDataColumn(
        [&](glm::ivec3 ground)
        {
          if (!world.IsTerrainColumnQuarantined(ground) && !Save.WrittenColumns.count(ground) &&
              IsSessionTerrainColumnSaveCandidate(world, ground, Save.MaxY,
                                           Save.MinY))
            world.ModifiedChunks.insert(
                {ground.x, FloorDiv(Save.MinY, CHUNK_SIZE), ground.z});
        });
    // Quarantine preserves its dirty entries in memory, but they no longer
    // cause an endless save retry when leaving or relocating this world.
    const bool pending_edits = std::any_of(world.ModifiedChunks.begin(), world.ModifiedChunks.end(),
        [&world](glm::ivec3 cell) { return !world.IsTerrainColumnQuarantined(cell); });
    if (!ResumeStreamingAfterSave && pending_edits)
    {
      FailSave(world, sink,
               "New changes arrived while saving. Save again before leaving.");
      break;
    }
    if (ResumeStreamingAfterSave)
    {
      CubatariumLogInfo("Save", "save_metadata resume_streaming");
      world.EnsureStreamingActiveAfterBackgroundQuiesce();
    }
    CurrentPhase = Phase::Done;
    Active = false;
    CubatariumLogInfo("Save", "save_metadata end");
    Report(sink, "done", 1.f,
           !pending_edits
               ? "World saved."
               : "Save finished. New changes remain to be saved.");
    break;
  }
  case Phase::GenerateColumns:
  {
    HandlePhaseGenerateColumns(world, sink, budget);
    break;
  }
  case Phase::PostCreate:
  {
    HandlePhasePostCreate(world, sink, budget);
    break;
  }
  case Phase::Done:
    Active = false;
    return true;
  }

  if (CurrentPhase != LastDiagPhase)
  {
    LogWorldLoadDiag(PhaseId(), world);
    LastDiagPhase = CurrentPhase;
  }

  RecordPhaseTiming(world);

  return CurrentPhase == Phase::Done;
}
catch (const std::system_error &error)
{
  if (Kind != WorldCoopKind::Save)
    throw;
  SaveFailureCode = error.code();
  FailSave(world, sink, error.what());
  return true;
}
catch (const std::bad_alloc &error)
{
  // An unresolved read still owns this Save Init retry. Keep it silent even
  // if the enclosing tick's timing/progress diagnostics also cannot allocate.
  if(Kind==WorldCoopKind::Save&&CurrentPhase==Phase::Init&&world.GetSaveBlockingUnresolvedTerrainColumn())
    return false;
  if(Kind!=WorldCoopKind::Save)throw;
  SaveFailureCode = std::make_error_code(std::errc::io_error);
  FailSave(world, sink, error.what());
  return true;
}
catch (const nlohmann::json::exception &error)
{
  if (Kind != WorldCoopKind::Save)
    throw;
  SaveFailureCode = std::make_error_code(std::errc::invalid_argument);
  FailSave(world, sink, error.what());
  return true;
}
catch (const std::exception &error)
{
  if (Kind != WorldCoopKind::Save)
    throw;
  SaveFailureCode = std::make_error_code(std::errc::io_error);
  FailSave(world, sink, error.what());
  return true;
}

void UWorldCooperativeSession::HandlePhaseInit(UWorld &world,
                                               IUProgressSink &sink, int budget)
{
  if (Kind == WorldCoopKind::Load)
  {
    OwnershipPlan = std::make_shared<OwnershipReadPlan>(ReadOwnershipPlan(FolderPath));
    if (OwnershipPlan->recovery || OwnershipPlan->needsMigrationBackup)
      OwnershipPlan->backup = BackupOwnership(FolderPath);
    world.SetWorldFolderPath(FolderPath);
    world.ClearQuarantinedTerrainColumns();
    world.ClearSpawnAreaPreparedByCooperativeLoad();
    world.SetLightingRelightDeferred(true);
    world.SetLightingSkylightBulkComplete(false);
    world.BlockWorldReady = false;
    world.LoadedFromChunkSave = false;
    world.MeshService->CancelAsyncMeshWork();
    world.BlockWorld.Clear();
    world.MeshService->GetCache().MarkAllDirty();
    world.GetRenderDemandStore().Clear();
    ResetFluidSurfacePackReuseCache();
    world.ResetPhysicsRuntimeState();
    world.CancelAsyncRelightWork();
    world.DeferredRelightRetries.Clear();
    world.DeferredRelightRetries.Resume();
    world.ModifiedChunks.clear();
    world.MovementDiagHistory.clear();
    ChunksFileName = FolderPath + "/chunks.json";
    if (const auto unsupported = UChunkStorageService::DescribeUnsupportedStorageFormat(FolderPath);
        !unsupported.empty())
      throw std::runtime_error(unsupported); // Callers outside the runner.
    {
      // Roll back column writes a crash interrupted before any terrain read.
      const auto recovery = world.GetChunkStorage().RecoverUncommittedColumns(FolderPath);
      if (recovery.columns || recovery.other_files)
        CubatariumLogInfo("Load", "recovered_uncommitted_columns columns=" +
                                      std::to_string(recovery.columns) + " slices=" +
                                      std::to_string(recovery.slices) + " quarantine=" +
                                      recovery.quarantine_folder);
      if (!recovery.first_error.empty())
        throw std::runtime_error("Cannot safely recover an interrupted terrain save. " +
                                 recovery.first_error);
    }
    world.HasPersistedSave = UWorld::HasPersistedTerrainOnDisk(FolderPath);
    world.AllowProceduralFill = !world.HasPersistedSave;
    CurrentPhase = Phase::Metadata;
    Report(sink, "init", 0.f, "Preparing world...");
  }
  else if (Kind == WorldCoopKind::Save)
  {
    if (const auto blocked = world.GetSaveBlockingUnresolvedTerrainColumn())
    {
      if (!StagedSaveSource.empty())
      {
        FailSave(world, sink, "Some terrain in the current save could not be read.");
        return;
      }
      // Re-reading below runs every tick. When the same column keeps failing,
      // stop and let the player quarantine it instead of blocking all saves.
      const auto now = std::chrono::steady_clock::now();
      if (!Save.HasUnreadableColumn || Save.UnreadableColumn != *blocked)
      {
        Save.HasUnreadableColumn = true;
        Save.UnreadableColumn = *blocked;
        Save.UnreadableAttempts = 0;
        Save.UnreadableSince = now;
      }
      if (++Save.UnreadableAttempts >= kUnreadableTerrainSaveAttempts &&
          now - Save.UnreadableSince >= std::chrono::seconds(kUnreadableTerrainSaveSeconds))
      {
        // The player can consent to this one column only. Fence its old
        // readers and writers before presenting the choice.
        if (world.Persistence && !world.Persistence->AbortAsyncChunkIoFor(
                world, std::chrono::milliseconds(0), ChunkIoDrainIntent::SessionSave))
        {
          ReportSaveIoWait(world, sink);
          return;
        }
        if (!world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(*blocked))
          return;
        SaveFailureCode = MakeUnreadableTerrainSaveError();
        FailSave(world, sink,
                 "Saved terrain near block (" + std::to_string(blocked->x * CHUNK_SIZE) + ", " +
                     std::to_string(blocked->z * CHUNK_SIZE) +
                     ") could not be read. Quarantine this column to save the rest of the world. "
                     "Its files will be kept in the quarantine folder. Unsaved edits in this "
                     "column will be lost on exit.");
        return;
      }
      // Keep the original world/folder and local edits alive while retrying.
      // Never finish a save or clear ModifiedChunks after skipping terrain.
      if (!world.ProceduralTemplate.AsyncChunkIo && world.BlockRegistry)
      {
        // A runtime switch to synchronous reads must still consume older
        // async write ACKs, otherwise their pending-save flag blocks recovery.
        if (world.Persistence)
          world.Persistence->TickAsyncChunkIo(world, 10, 6.0);
        if(world.Streaming&&world.Streaming->GetStreamer())world.Streaming->GetStreamer()->RecordTerrainIngress(
            TerrainColumnRectangle{blocked->x,blocked->x,blocked->z,blocked->z});
        try
        {
          const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
              IsCooperativeDiskInputCurrent(world,*blocked,world.GetWorldFolderPath(),false,true)?
                TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,uint64_t{1});
          world.GetChunkStorage().LoadTerrainColumn(*blocked,world.BlockWorld,world.GetWorldFolderPath(),
              *world.BlockRegistry,world.ProceduralTemplate.MaxHeight,world.ProceduralTemplate.MinHeight);
        }
        catch(const std::bad_alloc &){return;}
      }
      else if (world.Persistence)
      {
        world.Persistence->RequestAsyncTerrainColumnLoad(world, *blocked);
        world.Persistence->TickAsyncChunkIo(world, 10, 6.0);
      }
      Report(sink, "save_waiting_for_terrain", -1.f,
             "Saving world...");
      return;
    }
    // Never QuiesceBackgroundWork here: it latches BackgroundQuiesceFinished
    // and disables the streamer mid-autosave. Quit already budget-quiesced.
    if (world.Streaming)
    {
      world.Streaming->CancelChunkGeneration();
    }
    if (world.Persistence)
    {
      // Poll cancellation of reads, but preserve and finish older writes
      // before changing the folder/catalog or issuing newer synchronous ones.
      if (!world.Persistence->AbortAsyncChunkIoFor(
              world, std::chrono::milliseconds(0), ChunkIoDrainIntent::SessionSave))
      {
        ReportSaveIoWait(world, sink);
        return;
      }
      Save.IoWaitStartedAt = {};
    }
    if (!StagedSaveSource.empty())
    {
      if (world.Streaming && world.Streaming->HasStreamer())
        world.Streaming->GetStreamer()->SetEnabled(false);
      CurrentPhase = Phase::CopySaveSource;
      return;
    }
    // Quit-save: skip catalog reload (unchanged after quiesce).
    if (ResumeStreamingAfterSave)
    {
      world.RefreshBlockRegistry();
    }
    std::filesystem::create_directories(FolderPath);
    world.SetWorldFolderPath(FolderPath);
    std::filesystem::create_directories(FolderPath + "/chunks");
    Save.SaveDrainIoFrames = 0;
    if (!ResumeStreamingAfterSave)
    {
      // The I/O fence is clear and generation was cancelled above. Keep the
      // producer owned while scanning: a save can fail, or precede replacement.
      if (world.Streaming && world.Streaming->HasStreamer())
        world.Streaming->GetStreamer()->SetEnabled(false);
      ScanSaveChunkCoords(world);
      CurrentPhase = Phase::SaveChunks;
      Report(sink, "scan", 0.02f, "Collecting chunks...");
      CubatariumLogInfo("Save",
                        std::string("scan_save_chunks end count=") +
                            std::to_string(Save.SaveChunkCoords.size()));
    }
    else
    {
      CurrentPhase = Phase::DrainAsyncIo;
      Report(sink, "init", 0.f, "Preparing save...");
    }
  }
  else
  {
    world.ClearCreaturesAndUsers();
    if (world.Persistence)
      world.Persistence->ResetBlockIdTable(); // A new world's ids are the runtime ids.
    world.ClearQuarantinedTerrainColumns();
    world.SetLightingRelightDeferred(true);
    world.BlockWorldReady = false;
    world.HasPersistedSave = false;
    world.LoadedFromChunkSave = false;
    world.AllowProceduralFill = true;
    world.RefreshBlockRegistry();
    if (world.ObjectLibrary && world.BlockRegistry)
    {
      world.ObjectLibrary->RebindBlockIds(*world.BlockRegistry);
    }
    world.WorldGenInputs.AssignDefaults();
    world.RebuildResolvedObjectFeatures();
    world.RebuildWorldGenPipeline();
    world.BlockWorld.Clear();
    world.CancelAsyncRelightWork();
    world.DeferredRelightRetries.Clear();
    world.DeferredRelightRetries.Resume();
    world.ModifiedChunks.clear();
    FolderPath = world.GetWorldFolderPath();
    if (!FolderPath.empty())
    {
      std::filesystem::create_directories(FolderPath);
      std::filesystem::create_directories(FolderPath + "/chunks");
      world.SetWorldFolderPath(FolderPath);
    }
    CurrentPhase = Phase::GenerateColumns;
    InitGenerationGrid(world);
    Report(sink, "init", 0.f, "Generating terrain...");
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseLoadChunks(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  NoteInputWorld(world);
  if(!Spatial.SpatialStreamingLoad){Input.SpatialRectangle={};Input.SpatialKnown=true;}
  int loaded = 0;
  while (ChunkFileIndex < ChunkFiles.size() && loaded < budget)
  {
    try
    {
      LoadOneChunkFile(world, ChunkFiles[ChunkFileIndex]);
    }
    catch (const std::bad_alloc &)
    {
      // Keep this exact input for the next cooperative tick without
      // allocating a progress message while the allocation is refused.
      return;
    }
    ++ChunkFileIndex;
    ++loaded;
  }
  {
    const float chunkBase = kPhaseWeightMetadata + kPhaseWeightEntities;
    const float chunkSpan = kPhaseWeightChunks;
    const float frac =
        ChunkFiles.empty()
            ? chunkBase + chunkSpan
            : chunkBase + chunkSpan * (static_cast<float>(ChunkFileIndex) /
                                       static_cast<float>(ChunkFiles.size()));
    Report(sink, "chunks", frac,
           "Loading chunks (" + std::to_string(ChunkFileIndex) + "/" +
               std::to_string(ChunkFiles.size()) + ")...",
           static_cast<int>(ChunkFileIndex),
           static_cast<int>(ChunkFiles.size()));
  }
  if (ChunkFileIndex >= ChunkFiles.size())
  {
    CompletedChunkFileCount = ChunkFiles.size();
    decltype(ChunkFiles){}.swap(ChunkFiles);
    ChunkFileIndex = 0;
    // UX U2/S6: early-out existence check instead of a full-world scan
    // in one tick (the codebase itself warned these "look like a hang").
    const bool blocksInWorld = world.BlockWorld.HasAnyNonAir();
    world.LoadedFromChunkSave = world.HasPersistedSave || ChunkFilesRead > 0 ||
                                VoxelsFromChunkFiles > 0 || blocksInWorld;
    world.AllowProceduralFill = world.IsStreamingEnabled();
    if (Spatial.SpatialStreamingLoad && world.LoadedFromChunkSave)
    {
      SealSpatialInput();
      Spatial.SpatialColumnQueue.clear();
      Spatial.SpatialAsyncColumns.clear();
      Spatial.SpatialColumnQueueIndex = 0;
      Spatial.SpatialColumnsVisited = 0;
      for (int ring = 0; ring <= Spatial.SpatialRadius; ++ring)
      {
        for (int dx = -ring; dx <= ring; ++dx)
        {
          for (int dz = -ring; dz <= ring; ++dz)
          {
            if (std::max(std::abs(dx), std::abs(dz)) != ring)
            {
              continue;
            }
            Spatial.SpatialColumnQueue.emplace_back(
                Spatial.SpatialCenter.x + dx, 0, Spatial.SpatialCenter.z + dz);
          }
        }
      }
      CurrentPhase = Phase::SpatialChunks;
      Report(sink, "spatial",
             kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks,
             "Loading nearby terrain...");
    }
    else
    {
      Input.SpatialRectangle={};Input.SpatialKnown=true;
      BeginMeshWarmup(world);
    }
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseSpatialChunks(UWorld &world,
                                                        IUProgressSink &sink,
                                                        int budget)
{
  NoteInputWorld(world);
  const auto rectangle=SpatialInputRectangle(Spatial.SpatialCenter,Spatial.SpatialRadius);
  if(!rectangle)throw std::length_error("Cooperative spatial progress overflow");
  const int total=int(*rectangle->CheckedCount());
  int queued = 0;
  while (Spatial.SpatialColumnQueueIndex < Spatial.SpatialColumnQueue.size() &&
         queued < budget)
  {
    const glm::ivec3 ground =
        Spatial.SpatialColumnQueue[Spatial.SpatialColumnQueueIndex];
    const bool async_spatial_load =
        world.Persistence && world.ProceduralTemplate.AsyncChunkIo;
    if (async_spatial_load)
    {
      const auto disk = world.Persistence->RequestAsyncTerrainColumnLoad(world, ground);
      if (disk == TerrainColumnRead::Deferred)
        break;
      if (disk == TerrainColumnRead::Pending)
      {
        Spatial.SpatialAsyncColumns.push_back(ground);
      }
    }
    else if (world.BlockRegistry)
    {
      const auto column_load_started = std::chrono::steady_clock::now();
      int loaded_slices;
      try
      {
        const bool declared=Input.SpatialPlan&&Input.SpatialRectangle.Contains(ground.x,ground.z);
        const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
            IsCooperativeDiskInputCurrent(world,ground,FolderPath,declared,true)?
              TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,uint64_t{1});
        loaded_slices=world.GetChunkStorage().LoadTerrainColumn(ground,world.BlockWorld,FolderPath,*world.BlockRegistry,
            world.ProceduralTemplate.MaxHeight,world.ProceduralTemplate.MinHeight);
      }
      catch(const std::bad_alloc &){return;}
      bool preserved_incomplete_column = false;
      // LoadTerrainColumn returns -1 when a save still owns this column.
      // That is a deferred read, not an absent or torn disk column. Keep the
      // in-memory/save owner intact instead of clearing its chunks and files.
      if (loaded_slices >= 0 &&
          !IsTerrainChunkComplete(
              world.BlockWorld, ground, world.ProceduralTemplate.MaxHeight,
              kNoTerrainChunkSlice, world.ProceduralTemplate.MinHeight))
      {
        if (loaded_slices > 0)
        {
          world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
              ground);
          preserved_incomplete_column = true;
        }
      }
      if (IsWorldColumnSourceTraceEnabled())
      {
        const double column_load_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - column_load_started)
                .count();
        const std::string source = loaded_slices == 0 ? "disk_miss" : "disk";
        std::string outcome = "spatial_load";
        if (loaded_slices < 0)
        {
          outcome = "deferred_save_pending";
        }
        else if (loaded_slices == 0)
        {
          outcome = "absent";
        }
        else if (preserved_incomplete_column)
        {
          outcome = "incomplete_preserved";
        }
        const std::string message =
            "source=" + source + " outcome=" + outcome + " coord=(" +
            std::to_string(ground.x) + ",0," + std::to_string(ground.z) +
            ") slices=" + std::to_string(loaded_slices) +
            " elapsed_ms=" + std::to_string(column_load_ms);
        CubatariumLogInfo("WorldColumnSource", message);
      }
    }
    ++Spatial.SpatialColumnQueueIndex;
    ++Spatial.SpatialColumnsVisited;
    ++queued;
  }
  if (world.Persistence && world.ProceduralTemplate.AsyncChunkIo)
  {
    // The entry gate used to read/decode 121 complete terrain columns
    // synchronously. Reuse the streaming disk worker, but keep the loading
    // screen responsive and bound main-thread deserialization/application.
    world.Persistence->TickAsyncChunkIo(world, 10, 6.0);
  }
  size_t pending_columns = 0;
  if (world.Persistence)
  {
    for (const glm::ivec3 &coord : Spatial.SpatialAsyncColumns)
    {
      if (world.Persistence->IsTerrainColumnDiskLoadPending(coord))
      {
        ++pending_columns;
      }
    }
  }
  const size_t completed_columns =
      Spatial.SpatialColumnsVisited >= pending_columns
          ? Spatial.SpatialColumnsVisited - pending_columns
          : 0;
  const float chunkBase =
      kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks;
  const float frac = chunkBase + kPhaseWeightSpatial *
                                     (static_cast<float>(completed_columns) /
                                      static_cast<float>(std::max(1, total)));
  Report(sink, "spatial", frac,
         "Loading nearby terrain (" + std::to_string(completed_columns) + "/" +
             std::to_string(total) + ")...",
         completed_columns, total);
  if (Spatial.SpatialColumnQueueIndex >= Spatial.SpatialColumnQueue.size() &&
      pending_columns == 0)
  {
    BeginMeshWarmup(world);
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseRelightChunks(UWorld &world,
                                                        IUProgressSink &sink,
                                                        int budget)
{
  if (world.BlockRegistry)
  {
    const int relight_budget = MeshDeliveryBudget::Scale(budget, 4, 16);
    int relit = 0;
    while (Relight.RelightQueueIndex < Relight.RelightQueue.size() &&
           relit < relight_budget)
    {
      const glm::ivec3 coord =
          Relight.RelightQueue[Relight.RelightQueueIndex++];
      world.GetLightingPipeline().RelightChunk(
          world.BlockWorld, *world.BlockRegistry, coord, false, true);
      world.NoteChunkSliceLightCalculationSettled(coord);
      ++relit;
    }
  }
  const float relight_base =
      Kind == WorldCoopKind::Create
          ? (kCreateWeightInit + kCreateWeightGenerate)
          : (ProceduralFillLoadPath ? ProceduralFillProgressAfterGenerate()
                                    : CooperativeLoadProgressBase());
  const float relight_weight = Kind == WorldCoopKind::Create
                                   ? kCreateWeightRelight
                                   : kPhaseWeightRelight;
  const float relight_frac = ComputeRelightLoadProgress(
      relight_base, relight_weight, Relight.RelightQueueIndex,
      Relight.RelightQueue.size(), 0, 0, 0);
  Report(sink, "relight", relight_frac, "Computing lighting...");
  if (Relight.RelightQueueIndex >= Relight.RelightQueue.size())
  {
    BeginColumnRelightQueue(world);
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseRelightBulkChunks(
    UWorld &world, IUProgressSink &sink, int budget)
{
  const auto tick_t0 = std::chrono::steady_clock::now();
  if (world.BlockRegistry)
  {
    const int chunk_budget = MeshDeliveryBudget::Warmup(false, budget);
    int relit = 0;
    while (Relight.BulkRelightChunkScheduledIndex <
               Relight.BulkRelightChunkQueue.size() &&
           relit < chunk_budget)
    {
      const glm::ivec3 coord =
          Relight
              .BulkRelightChunkQueue[Relight.BulkRelightChunkScheduledIndex++];
      world.GetLightingPipeline().RelightChunk(
          world.BlockWorld, *world.BlockRegistry, coord, false, true);
      world.NoteChunkSliceLightCalculationSettled(coord);
      ++relit;
    }
  }

  const bool chunks_done = Relight.BulkRelightChunkScheduledIndex >=
                           Relight.BulkRelightChunkQueue.size();

  const float relight_base =
      Kind == WorldCoopKind::Create
          ? (kCreateWeightInit + kCreateWeightGenerate)
          : (ProceduralFillLoadPath ? ProceduralFillProgressAfterGenerate()
                                    : CooperativeLoadProgressBase());
  const float relight_weight = Kind == WorldCoopKind::Create
                                   ? kCreateWeightRelight
                                   : kPhaseWeightRelight;
  const size_t relight_done = Relight.BulkRelightChunkScheduledIndex;
  const size_t relight_total = Relight.BulkRelightChunkQueue.size();
  const float relight_inner =
      relight_total > 0 ? std::min(1.0f, static_cast<float>(relight_done) /
                                             static_cast<float>(relight_total))
                        : 1.0f;
  const float relight_frac = relight_base + relight_weight * relight_inner;

  if (chunks_done)
  {
    const auto tick_t1 = std::chrono::steady_clock::now();
    const double tick_ms =
        std::chrono::duration<double, std::milli>(tick_t1 - tick_t0).count();
    std::cout << "[WorldLoad] RelightBulkChunks done: " << relight_total
              << " chunks, last_tick_ms=" << tick_ms << std::endl;
    BeginEmissiveBlockLightQueue(world);
    if (CurrentPhase == Phase::MeshWarmup)
    {
      ReportMeshWarmupStart(sink);
    }
  }
  else
  {
    Report(sink, "relight", relight_frac,
           "Computing lighting... " + std::to_string(relight_done) + "/" +
               std::to_string(relight_total),
           relight_done, relight_total);
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseRelightColumns(UWorld &world,
                                                         IUProgressSink &sink,
                                                         int budget)
{
  const int min_y = world.ProceduralTemplate.MinHeight;
  const int max_y = world.ProceduralTemplate.MaxHeight;
  const auto tick_t0 = std::chrono::steady_clock::now();
  const bool use_async = world.ProceduralTemplate.AsyncRelight &&
                         world.AllowsAsyncLighting() && world.BlockRegistry;
  if (use_async)
  {
    // Era26 I-L1: scoped async RelightColumns (snapshot JobPool). Drain
    // without frontier re-queue / priority mesh — streaming is blocked.
    world.DrainAsyncRelightResults(ColumnStreamingDriver::CooperativeApply,
                                   /*priority_mesh=*/false,
                                   /*enqueue_background_frontier=*/false);
    world.ReconcileAsyncRelightColumnInFlight();

    const int workers =
        std::clamp(world.ProceduralTemplate.RelightThreadCount, 1, 8);
    const int max_inflight = workers * 3;
    int schedule_batch = std::clamp(budget, 2, 8);
    while (Relight.ColumnRelightScheduledIndex <
               Relight.ColumnRelightQueue.size() &&
           schedule_batch > 0 &&
           world.GetAsyncRelightInFlightCount() < max_inflight)
    {
      const glm::ivec2 &col =
          Relight.ColumnRelightQueue[Relight.ColumnRelightScheduledIndex];
      // ColumnRelightQueue holds block origins, as in the synchronous
      // branch below. Scaling again sends every nonzero column elsewhere.
      // Physical rendering requires both domains for the first publication.
      const bool full = world.RequiresLightingLitGate() &&
                        (Kind == WorldCoopKind::Load || PrepareCreateVisuals);
      if (!world.EnqueueAsyncTerrainColumnRelight(
          col.x, col.y, min_y, max_y,
          /*include_skylight=*/true, /*include_block_light=*/full,
          /*finalize_pending_gate=*/full,
          /*visible_draw_gate_repair=*/false, "world_load"))
        break;
      ++Relight.ColumnRelightScheduledIndex;
      --schedule_batch;
    }
    Relight.ColumnRelightIndex = Relight.ColumnRelightScheduledIndex;
  }
  else if (world.BlockRegistry)
  {
    const int column_budget = std::clamp(budget, 8, 32);
    int relit = 0;
    while (Relight.ColumnRelightIndex < Relight.ColumnRelightQueue.size() &&
           relit < column_budget)
    {
      const glm::ivec2 &col =
          Relight.ColumnRelightQueue[Relight.ColumnRelightIndex++];
      world.GetLightingPipeline().RelightColumn(
          world.BlockWorld, *world.BlockRegistry, col.x, col.y, min_y, max_y,
          false, true);
      NoteColumnLightCalculationSettled(world, col, min_y, max_y);
      ++relit;
    }
    Relight.ColumnRelightScheduledIndex = Relight.ColumnRelightIndex;
  }

  const bool columns_scheduled =
      Relight.ColumnRelightScheduledIndex >= Relight.ColumnRelightQueue.size();
  const bool async_idle = !use_async || !world.HasPendingAsyncRelightWork();
  const bool columns_done = columns_scheduled && async_idle;
  const size_t relight_done = Relight.ColumnRelightScheduledIndex;
  const size_t relight_total = Relight.ColumnRelightQueue.size();

  bool force_done = columns_done;
  if (!force_done &&
      Relight.RelightColumnsStartedAt.time_since_epoch().count() != 0)
  {
    const auto wall_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - Relight.RelightColumnsStartedAt)
            .count();
    if (wall_ms >= kRelightColumnsMaxWallMs)
    {
      std::cerr << "RelightColumns: wall timeout after " << wall_ms
                << "ms, done=" << relight_done << "/" << relight_total
                << " — continuing to mesh warmup" << std::endl;
      Relight.ColumnRelightIndex = Relight.ColumnRelightQueue.size();
      Relight.ColumnRelightScheduledIndex = Relight.ColumnRelightQueue.size();
      if (use_async)
      {
        world.CancelAsyncRelightWork();
      }
      force_done = true;
    }
  }

  const float relight_base =
      Kind == WorldCoopKind::Create
          ? (kCreateWeightInit + kCreateWeightGenerate)
          : (ProceduralFillLoadPath ? ProceduralFillProgressAfterGenerate()
                                    : CooperativeLoadProgressBase());
  const float relight_weight = Kind == WorldCoopKind::Create
                                   ? kCreateWeightRelight
                                   : kPhaseWeightRelight;
  const float relight_inner =
      relight_total > 0
          ? std::min(1.0f,
                     static_cast<float>(Relight.ColumnRelightScheduledIndex) /
                         static_cast<float>(relight_total))
          : 1.0f;
  const float relight_frac = relight_base + relight_weight * relight_inner;
  Report(sink, "relight", relight_frac,
         force_done ? "Lighting ready."
                    : "Computing lighting... " +
                          std::to_string(Relight.ColumnRelightScheduledIndex) +
                          "/" + std::to_string(relight_total));

  if (force_done)
  {
    if (use_async && world.HasPendingAsyncRelightWork())
    {
      world.CancelAsyncRelightWork();
    }
    const auto tick_t1 = std::chrono::steady_clock::now();
    const double tick_ms =
        std::chrono::duration<double, std::milli>(tick_t1 - tick_t0).count();
    std::cout << "[WorldLoad] RelightColumns done: " << relight_total
              << " columns, async=" << (use_async ? 1 : 0)
              << ", last_tick_ms=" << tick_ms << std::endl;
    BeginEmissiveBlockLightQueue(world);
    if (CurrentPhase == Phase::MeshWarmup)
    {
      ReportMeshWarmupStart(sink);
    }
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseRelightEmissiveBlockLight(
    UWorld &world, IUProgressSink &sink, int budget)
{
  // UX U2/S4: drain the pending 16^3 emissive scans first, a few chunks
  // per tick under a wall budget (the scan burst used to run inside
  // BeginEmissiveBlockLightQueue in one tick).
  if (!Relight.EmissiveChunkScanQueue.empty() && world.BlockRegistry)
  {
    const auto scan_start = std::chrono::steady_clock::now();
    constexpr double kScanMaxWallMs = 12.0;
    while (!Relight.EmissiveChunkScanQueue.empty())
    {
      const glm::ivec3 coord = Relight.EmissiveChunkScanQueue.back();
      Relight.EmissiveChunkScanQueue.pop_back();
      bool has_emissive = false;
      if (const UChunk *chunk =
              world.BlockWorld.GetChunkManager().GetChunk(coord))
      {
        for (int ly = 0; ly < CHUNK_SIZE && !has_emissive; ++ly)
        {
          for (int lz = 0; lz < CHUNK_SIZE && !has_emissive; ++lz)
          {
            for (int lx = 0; lx < CHUNK_SIZE; ++lx)
            {
              const BlockId id = chunk->GetBlockLocal(glm::ivec3(lx, ly, lz));
              if (world.BlockRegistry->GetLightEmission(id) > 0)
              {
                has_emissive = true;
                break;
              }
            }
          }
        }
      }
      if (has_emissive)
      {
        Relight.EmissiveChunkRelightQueue.push_back(coord);
      }
      const double scan_wall_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - scan_start)
              .count();
      if (scan_wall_ms >= kScanMaxWallMs)
      {
        break;
      }
    }
    Report(sink, "relight", -1.f, "Computing block light...");
    return; // scans still pending; keep this phase one more frame
  }
  if (world.BlockRegistry)
  {
    const int relight_budget = MeshDeliveryBudget::Scale(budget, 4, 16);
    int relit = 0;
    while (Relight.EmissiveChunkRelightIndex <
               Relight.EmissiveChunkRelightQueue.size() &&
           relit < relight_budget)
    {
      const glm::ivec3 coord =
          Relight
              .EmissiveChunkRelightQueue[Relight.EmissiveChunkRelightIndex++];
      world.GetLightingPipeline().RelightChunkBlockLight(
          world.BlockWorld, *world.BlockRegistry, coord);
      world.NoteChunkSliceLightCalculationSettled(coord);
      ++relit;
    }
  }
  const float relight_base =
      Kind == WorldCoopKind::Create
          ? (kCreateWeightInit + kCreateWeightGenerate)
          : (ProceduralFillLoadPath ? ProceduralFillProgressAfterGenerate()
                                    : CooperativeLoadProgressBase());
  const float relight_weight = Kind == WorldCoopKind::Create
                                   ? kCreateWeightRelight
                                   : kPhaseWeightRelight;
  const size_t emissive_done = Relight.EmissiveChunkRelightIndex;
  const size_t emissive_total = Relight.EmissiveChunkRelightQueue.size();
  const float relight_frac = ComputeRelightLoadProgress(
      relight_base, relight_weight, emissive_done, emissive_total, 0, 0, 0);
  Report(sink, "relight", relight_frac, "Computing block light...");

  if (Relight.EmissiveChunkRelightIndex >=
      Relight.EmissiveChunkRelightQueue.size())
  {
    FinishEmissiveBlockLightRelight(world);
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseMeshWarmup(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  const bool create_mesh_warmup = Kind == WorldCoopKind::Create;
  const bool force_sync_mesh = create_mesh_warmup;
  const UChunkEmergeCoordinator::FrameBudget mesh_budget =
      create_mesh_warmup
          ? UChunkEmergeCoordinator::CreateMeshWarmupBudget(budget)
          : UChunkEmergeCoordinator::CooperativeWarmupBudget(budget);
  const int pass_limit = MeshDeliveryBudget::Passes(create_mesh_warmup);
  const int sync_mesh_budget =
      force_sync_mesh ? MeshDeliveryBudget::Warmup(true, budget) : mesh_budget.MaxMeshDrain;
  if (Kind == WorldCoopKind::Load)
  {
    ParkSpawnRingMeshWhileRelightDeferred(world);
    if (world.IsEnterSessionActive())
    {
      world.MarkEnterMissingMeshesDirty();
    }
  }
  const size_t dirty_before = world.MeshService->GetDirtyCount();
  MeshRebuildTickStats tick_stats;
  bool light_capacity_refused = false;
  // UX U2/S11: the create path forces sync meshing (8 passes x up to
  // budget*4 chunks); a wall cap keeps each frame bounded on heavy chunks.
  const auto mesh_tick_start = std::chrono::steady_clock::now();
  constexpr double kMeshTickMaxWallMs = 100.0;
  // A repeated entry can inherit the exhausted deadline of the previous
  // world. Start once per cooperative tick, never once per drain pass.
  const ScopedFrameDeadline mesh_deadline(kMeshTickMaxWallMs);
  for (int pass = 0; pass < pass_limit; ++pass)
  {
    if (!world.BlockRegistry)
    {
      break;
    }
    const double mesh_wall_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - mesh_tick_start)
            .count();
    if (pass > 0 && mesh_wall_ms >= kMeshTickMaxWallMs)
    {
      break;
    }
    const int drain_budget =
        force_sync_mesh ? sync_mesh_budget : mesh_budget.MaxMeshDrain;
    const int schedule_budget =
        force_sync_mesh ? sync_mesh_budget : mesh_budget.MaxMeshSchedule;
    MeshRebuildTickStats pass_stats =
        world.MeshService->RebuildDirtyChunksWithStats(
            world.BlockWorld, *world.BlockRegistry, drain_budget,
            schedule_budget, force_sync_mesh);
    tick_stats.Completed = MeshDeliveryBudget::Sum(tick_stats.Completed, pass_stats.Completed);
    tick_stats.Scheduled = MeshDeliveryBudget::Sum(tick_stats.Scheduled, pass_stats.Scheduled);
    tick_stats.SyncRebuilt = MeshDeliveryBudget::Sum(tick_stats.SyncRebuilt, pass_stats.SyncRebuilt);
    if (!force_sync_mesh)
    {
      world.MeshService->DrainAsyncMeshResults(
          world.BlockWorld, *world.BlockRegistry, mesh_budget.MaxMeshDrain);
      // The next pass resets per-pass statistics.
      light_capacity_refused |=
          world.MeshService->GetLastMeshSnapshotDeferStats().GeometryLightCapacityRefused;
    }
    if (!world.MeshService->HasPendingDirty() &&
        !world.MeshService->HasPendingAsyncMeshWork())
    {
      break;
    }
  }
  if (MeshWarmup.MeshWarmupTicks == 0)
  {
    MeshWarmup.MeshWarmupStartedAt = std::chrono::steady_clock::now();
    std::cout << "[WorldLoad] MeshWarmup start: pending="
              << world.MeshService->GetDirtyCount()
              << " inflight=" << world.MeshService->GetAsyncInFlightCount()
              << " sync=" << (force_sync_mesh ? "yes" : "no") << std::endl;
  }
  ++MeshWarmup.MeshWarmupTicks;
  const bool mesh_done_raw = !world.MeshService->HasPendingDirty() &&
                             !world.MeshService->HasPendingAsyncMeshWork();
  bool mesh_done = mesh_done_raw;
  if (mesh_done && Kind == WorldCoopKind::Create &&
      CooperativeTerrainMeshesIncomplete(world, Gen.GenPatchMinX,
                                         Gen.GenPatchMaxX, Gen.GenPatchMinZ,
                                         Gen.GenPatchMaxZ))
  {
    const auto &settings = world.GetProceduralSettings();
    CooperativeDirtyPatch(Gen.GenPatchMinX, Gen.GenPatchMaxX, Gen.GenPatchMinZ,
                          Gen.GenPatchMaxZ, settings.MinHeight, settings.SeaLevel)
        .Apply(*world.MeshService);
    mesh_done = false;
  }
  const size_t pending_now =
      world.MeshService->GetDirtyCount() +
      static_cast<size_t>(world.MeshService->GetAsyncInFlightCount());
  const bool pending_plateau = MeshWarmupBacklogStalled(
      pending_now, MeshWarmup.MinimumPending, MeshWarmup.TicksWithoutProgress);
  // Frozen-total substage display: pending can grow mid-phase (re-dirty,
  // relight installs) - the shown total only grows, the fraction never
  // regresses (progress UX U1).
  if (pending_now > MeshWarmup.MeshWarmupSeenTotal)
  {
    MeshWarmup.MeshWarmupSeenTotal = pending_now;
  }
  const size_t display_total = MeshWarmupDisplayTotal(
      MeshWarmup.MeshWarmupStartPending, MeshWarmup.MeshWarmupSeenTotal);
  const float completed_frac =
      MeshWarmupResolvedFraction(pending_now, display_total);
  const float mesh_base =
      Kind == WorldCoopKind::Create
          ? CooperativeCreateMeshProgressBase()
          : (ProceduralFillLoadPath ? ProceduralFillMeshProgressBase()
                                    : CooperativeLoadMeshProgressBase());
  const float mesh_weight =
      Kind == WorldCoopKind::Create
          ? kCreateWeightMeshWarmup
          : (ProceduralFillLoadPath ? kProceduralFillWeightMeshWarmup
                                    : kPhaseWeightMeshWarmup);
  const float mesh_frac =
      mesh_base + mesh_weight * (mesh_done ? 1.0f : completed_frac);
  Report(sink, "mesh_warmup", mesh_frac,
         mesh_done ? "Terrain meshes ready."
                   : FormatMeshWarmupProgress(pending_now, display_total),
         static_cast<int>(MeshWarmupResolved(pending_now, display_total)),
         static_cast<int>(display_total));
  // Neither spatial loads nor world creation run the streaming producers in this
  // phase. Reacquiring identical snapshots until the wall timeout cannot
  // supply a missing neighbour. Leave dirty entries and retained geometry
  // owned by the cache, then let PrepareView service the dependencies under
  // the normal enter gate. This is a handoff, never a readiness proof.
  // A synchronous rebuild can report Processed while retaining the same
  // dirty ticket. Count progress by the queue drained across the entire
  // tick. Require prior progress and exclude a newly re-dirtied patch.
  const bool stalled_create = create_mesh_warmup && world.IsStreamingEnabled() &&
      !mesh_done_raw && dirty_before < MeshWarmup.MeshWarmupStartPending &&
      pending_now == dirty_before;
  const bool stalled_load = Kind == WorldCoopKind::Load && Spatial.SpatialStreamingLoad &&
      tick_stats.Scheduled == 0 && tick_stats.Completed == 0 &&
      (world.MeshService->GetLastMeshSnapshotDeferStats().MissingNeighborFaces > 0 ||
       world.MeshService->GetCache().GetGeometryAwaitingLightCount() > 0);
  // A full waiting queue returns further builds to Dirty. Those retries
  // keep workers busy even though this phase cannot supply the missing
  // fields. Preserve the running jobs, retries and owners across the same
  // handoff to PrepareView as an idle stall. Visibility is still gated.
  const bool needs_light_input = Kind == WorldCoopKind::Load && Spatial.SpatialStreamingLoad &&
      light_capacity_refused && world.MeshService->GetCache().GetGeometryAwaitingLightCount() > 0;
  // Retries also keep the async queue non-empty without a refusal (e.g.
  // stale inputs during a persisted spatial reload). Count net progress
  // across frames, not attempts. Hand the queue to the streaming stage,
  // where input production resumes. The enter gate still checks readiness.
  const bool busy_stall = Kind == WorldCoopKind::Load && Spatial.SpatialStreamingLoad &&
      pending_plateau && world.MeshService->GetAsyncInFlightCount() > 0;
  const bool needs_streaming = !mesh_done &&
      (busy_stall || needs_light_input || (world.MeshService->GetAsyncInFlightCount() == 0 &&
                             (stalled_create || stalled_load)));
  if (needs_streaming)
    CubatariumLogInfo("WorldLoad", "mesh warmup waiting for streaming inputs dirty=" +
        std::to_string(world.MeshService->GetDirtyCount()) + " sync_rebuilt=" +
        std::to_string(tick_stats.SyncRebuilt) + " missing_neighbors=" +
        std::to_string(world.MeshService->GetLastMeshSnapshotDeferStats().MissingNeighborFaces) +
        " awaiting_light=" +
        std::to_string(world.MeshService->GetCache().GetGeometryAwaitingLightCount()) +
        " capacity_refused=" + std::to_string(light_capacity_refused) +
        " no_progress_ticks=" + std::to_string(MeshWarmup.TicksWithoutProgress) +
        " minimum_pending=" + std::to_string(MeshWarmup.MinimumPending) +
        " scheduled=" + std::to_string(tick_stats.Scheduled) +
        " completed=" + std::to_string(tick_stats.Completed) +
        " inflight=" + std::to_string(world.MeshService->GetAsyncInFlightCount()));
  if (mesh_done || needs_streaming)
  {
    world.SetLightingRelightDeferred(false);
    world.SetLightingSkylightBulkComplete(false);
    if (Kind == WorldCoopKind::Create)
    {
      BeginPrepareEnter();
    }
    else if (MeshWarmup.MeshWarmupFinalizeOnly)
    {
      // Delay the visual gate until PrepareEnter has restored the player and
      // its terrain column is complete. The pre-gate view tick can then
      // request a cold focus column instead of freezing ingress around a
      // missing column that the visual worklist would treat as N/A.
      BeginPrepareEnter();
    }
    else
    {
      // The gate starts in PrepareView after the saved player's camera
      // column has a terminal load/generation result.
      CurrentPhase = Phase::PostLoadAnalysis;
    }
  }
  else
  {
    const auto warmup_elapsed_ms =
        MeshWarmup.MeshWarmupStartedAt.time_since_epoch().count() == 0
            ? 0
            : std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() -
                  MeshWarmup.MeshWarmupStartedAt)
                  .count();
    const bool warmup_wall_timeout = warmup_elapsed_ms >= kMeshWarmupMaxWallMs;
    if (MeshWarmup.MeshWarmupTicks >= kMeshWarmupMaxTicks ||
        warmup_wall_timeout)
    {
      const size_t dirty_residual = world.MeshService->GetDirtyCount();
      std::cerr << "MeshWarmup: timeout with pending dirty=" << dirty_residual
                << " ticks=" << MeshWarmup.MeshWarmupTicks
                << " wall_ms=" << warmup_elapsed_ms << std::endl;
      if (dirty_residual > 0)
      {
        // A35 R0: timeout ≠ MeshWarmup done — stamp residual for AF binding.
        world.GetPhysicsTelemetryMutable().MeshWarmupTimeoutDirtyResidual = 1;
        world.GetPhysicsTelemetryMutable().EnterMeshDirtyResidualN =
            static_cast<int>(
                std::min<size_t>(dirty_residual, static_cast<size_t>(INT_MAX)));
        MeshWarmup.MeshWarmupTimedOutWithDirty = true;
      }
      world.SetLightingRelightDeferred(false);
      world.SetLightingSkylightBulkComplete(false);
      if (Kind == WorldCoopKind::Create || MeshWarmup.MeshWarmupFinalizeOnly)
      {
        if (MeshWarmup.MeshWarmupFinalizeOnly && !world.IsEnterLitGateActive())
        {
          UEnterLitDiagnostics::BeginSession("cooperative_timeout_finalize");
          world.BeginEnterLitGate();
        }
        BeginPrepareEnter();
      }
      else
      {
        CurrentPhase = Phase::PostLoadAnalysis;
      }
    }
  }
  return;
}

void UWorldCooperativeSession::HandlePhasePostLoadAnalysis(UWorld &world,
                                                           IUProgressSink &sink,
                                                           int budget)
{
  // UX U2/S6: existence check - the decision is binary (empty world or
  // not), the full count walked every loaded block in one tick.
  const bool blocksAfterSpatial = world.BlockWorld.HasAnyNonAir();
  NeedsProceduralFill = false;
  if (!blocksAfterSpatial && !world.LoadedFromChunkSave && world.BlockRegistry)
  {
    NeedsProceduralFill = true;
  }
  else if (!blocksAfterSpatial && world.LoadedFromChunkSave)
  {
    if (ChunkFilesRead == 0 && VoxelsFromChunkFiles == 0)
    {
      if (world.IsStreamingEnabled() && world.HasPersistedSave)
      {
        NeedsProceduralFill = false;
      }
      else
      {
        world.HasPersistedSave = false;
        world.LoadedFromChunkSave = false;
        world.AllowProceduralFill = true;
        NeedsProceduralFill = true;
      }
    }
  }
  if (NeedsProceduralFill)
  {
    ProceduralFillLoadPath = true;
    InitGenerationGrid(world, ProceduralFillLoadPath);
    CurrentPhase = Phase::ProceduralFill;
    Report(sink, "generate", ProceduralFillProgressBase(),
           "Generating terrain...");
  }
  else
  {
    CurrentPhase = Phase::FinalizeWorld;
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseProceduralFill(UWorld &world,
                                                         IUProgressSink &sink,
                                                         int budget)
{
  const bool use_parallel = UseParallelChunkGeneration(world);
  const int sample_budget=CooperativeGenerationSampleBudget(budget);
  const bool generation_done =
      use_parallel ? AdvanceParallelGeneration(world, sample_budget)
                   : AdvanceGeneration(world, sample_budget);
  if (generation_done)
  {
    if (!ProceduralFillLoadPath || world.Users.empty())
    {
      // UX U2/S1: spawn resolution moved to the ResolveSpawn phase - the
      // historical one-shot scanned ~2.3k SurfaceYAt candidates in this
      // single tick (multi-second main-thread stall with a frozen bar).
      CurrentPhase = Phase::ResolveSpawn;
    }
    else
    {
      CurrentPhase = Phase::FinalizeWorld;
    }
  }
  const float genFrac =
      ProceduralFillProgressBase() +
      kProceduralFillWeightGenerate *
          (static_cast<float>(Gen.GenDoneColumns) /
           static_cast<float>(std::max(1, Gen.GenTotalColumns)));
  Report(sink, "generate", genFrac, "Generating terrain...", Gen.GenDoneColumns,
         Gen.GenTotalColumns);
  return;
}

void UWorldCooperativeSession::HandlePhasePrepareView(UWorld &world,
                                                      IUProgressSink &sink,
                                                      int budget)
{
  if (Kind == WorldCoopKind::Create)
  {
    HandlePrepareViewCreate(world, sink, budget);
  }
  else
  {
    HandlePrepareViewLoad(world, sink, budget);
  }
  // Shared post-warmup tail (both paths): visible-list warmup, finalize,
  // gate end, done report.
  world.WarmupVisibleListAtCamera();
  WarnIfTerrainMeshesMissing(world, "PrepareView after warmup");
  // Mark before EndEnterLitGate — vis-ready uses the enter snapshot while
  // the gate is still active. Consume happens after GpuWarmup.
  FinalizeCooperativeLoadForEnterGame(world, Kind, Spatial.SpatialStreamingLoad);
  if (world.IsEnterLitGateActive())
  {
    // Capture the exact pre-exit blockers before EndEnterLitGate changes the
    // visibility snapshot and quiesce state. The following sample records
    // the post-transition state and gate_end edge in the same session.
    const double enter_elapsed_ms =
        StreamingWarmup.StreamingWarmupWallStart.time_since_epoch().count() == 0
            ? world.GetEnterLitGateElapsedMs()
            : std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() -
                  StreamingWarmup.StreamingWarmupWallStart)
                  .count();
    EnterLitSample gate_decision_sample{};
    UEnterLitDiagnostics::Sample(world, enter_elapsed_ms, gate_decision_sample);
    UEnterLitDiagnostics::MaybeLog(gate_decision_sample,
                                   /*frame_index=*/0,
                                   /*every_n_frames=*/1);
    world.EndEnterLitGate();
    EnterLitSample gate_end_sample{};
    UEnterLitDiagnostics::Sample(world, enter_elapsed_ms, gate_end_sample);
    UEnterLitDiagnostics::MaybeLog(gate_end_sample, /*frame_index=*/0,
                                   /*every_n_frames=*/1);
    UEnterLitDiagnostics::EndSession();
  }
  CurrentPhase = Phase::Done;
  Active = false;
  StreamingWarmup.StreamingWarmupTicks = 0;
  StreamingWarmup.StreamingWarmupPeakDebt = 0;
  StreamingWarmup.StreamingWarmupLastRawDebt = 0;
  StreamingWarmup.StreamingWarmupDisplayDebt = 0;
  StreamingWarmup.StreamingWarmupLitWarnLogged = false;
  StreamingWarmup.StreamingWarmupAbortDrainMode = false;
  StreamingWarmup.StreamingWarmupAbortLogged = false;
  StreamingWarmup.StreamingWarmupBestFovDebt = INT_MAX;
  StreamingWarmup.StreamingWarmupLitStallLogged = false;
  const float prepare_view_base =
      Kind == WorldCoopKind::Create
          ? (CooperativeCreateMeshProgressBase() + kCreateWeightMeshWarmup)
          : (ProceduralFillLoadPath ? (ProceduralFillMeshProgressBase() +
                                       kProceduralFillWeightMeshWarmup)
                                    : CooperativeLoadProgressAfterMesh());
  const float prepare_weight = Kind == WorldCoopKind::Create
                                   ? kCreateWeightPrepare
                                   : kPhaseWeightPrepareView;
  Report(sink, "prepare_view", prepare_view_base + prepare_weight,
         "Preparing view...");
  Report(sink, "done", 1.f,
         Kind == WorldCoopKind::Create ? "World created." : "World loaded.");
}
void UWorldCooperativeSession::HandlePrepareViewCreate(UWorld &world,
                                                       IUProgressSink &sink,
                                                       int budget)
{
  if (StreamingWarmup.StreamingWarmupTicks == 0)
  {
    WarnIfTerrainMeshesMissing(world, "PrepareView before spawn warmup");
    StreamingWarmup.StreamingWarmupWallStart = std::chrono::steady_clock::now();
    StreamingWarmup.StreamingWarmupPeakDebt = 0;
    StreamingWarmup.StreamingWarmupLastRawDebt = 0;
    StreamingWarmup.StreamingWarmupDisplayDebt = 0;
    StreamingWarmup.StreamingWarmupLitWarnLogged = false;
    StreamingWarmup.StreamingWarmupBestFovDebt = INT_MAX;
    StreamingWarmup.StreamingWarmupLitProgressAt =
        StreamingWarmup.StreamingWarmupWallStart;
    StreamingWarmup.StreamingWarmupLitStallLogged = false;
    if (!world.IsEnterLitGateActive())
    {
      UEnterLitDiagnostics::BeginSession("cooperative_create_prepare_view");
      world.BeginEnterLitGate();
    }
  }
  TickCreateSpawnMeshWarmup(world, std::max(1, budget / 2));
  // Era41: light LitDrawable FOV on create bar (async Capture + workers).
  world.TickEnterFovLitPass(
      std::max(1, URuntimeTuning::Get().EnterFovLitCaptureBudget));
  ++StreamingWarmup.StreamingWarmupTicks;
  bool underfeet_lit = false;
  const int raw_debt = world.CountCreateNearFovWarmupDebt(&underfeet_lit);
  const int fov_debt = world.CountEnterFovLitDebt();
  if (fov_debt < StreamingWarmup.StreamingWarmupBestFovDebt)
  {
    StreamingWarmup.StreamingWarmupBestFovDebt = fov_debt;
    StreamingWarmup.StreamingWarmupLitProgressAt =
        std::chrono::steady_clock::now();
  }
  const auto &phys = world.GetPhysicsTelemetry();
  const int debt = raw_debt + fov_debt + phys.FocusDarkMesh +
                   phys.SoftDeferEmptyPlaceholderN;
  if (debt > StreamingWarmup.StreamingWarmupPeakDebt)
  {
    StreamingWarmup.StreamingWarmupPeakDebt = debt;
  }
  // Era35 P3: monotonic display debt — only decreases, never jumps up.
  StreamingWarmup.StreamingWarmupDisplayDebt =
      StreamingWarmup.StreamingWarmupTicks == 1
          ? debt
          : MonotonicDisplayDebt(StreamingWarmup.StreamingWarmupDisplayDebt,
                                 debt);
  StreamingWarmup.StreamingWarmupLastRawDebt = debt;
  const bool spawn_settled = IsCreateSpawnWarmupSettled(world);
  const float prepare_view_base =
      CooperativeCreateMeshProgressBase() + kCreateWeightMeshWarmup;
  const int denom = std::max(1, StreamingWarmup.StreamingWarmupPeakDebt);
  const float stream_inner =
      spawn_settled
          ? 1.0f
          : (1.0f - CreateBarDebtFraction(
                        StreamingWarmup.StreamingWarmupDisplayDebt, denom));
  const double elapsed_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() -
                                StreamingWarmup.StreamingWarmupWallStart)
                                .count();
  const double ms_since_lit_progress =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() -
          StreamingWarmup.StreamingWarmupLitProgressAt)
          .count();
  const bool lit_progress_stalled = EnterLitDebtProgressStalled(
      fov_debt, StreamingWarmup.StreamingWarmupBestFovDebt, underfeet_lit,
      ms_since_lit_progress, static_cast<double>(EnterLitProgressStallMs()),
      elapsed_ms, static_cast<double>(CreateSpawnWarmupSoftWallMs()));
  if (lit_progress_stalled && !StreamingWarmup.StreamingWarmupLitStallLogged)
  {
    StreamingWarmup.StreamingWarmupLitStallLogged = true;
    std::cerr << "[LitRing] create lit progress-stall abort (" << elapsed_ms
              << "ms, lit=" << fov_debt
              << ", best=" << StreamingWarmup.StreamingWarmupBestFovDebt
              << ")\n";
  }
  EnterLitSample lit_sample{};
  UEnterLitDiagnostics::Sample(world, elapsed_ms, lit_sample);
  UEnterLitDiagnostics::MaybeLog(lit_sample,
                                 StreamingWarmup.StreamingWarmupTicks);
  std::string status;
  if (spawn_settled)
  {
    status = "Preparing view...";
  }
  else if (fov_debt > 0)
  {
    status = "Lighting… " + std::to_string(fov_debt) + " left";
  }
  else
  {
    status = "Loading FOV… " +
             std::to_string(StreamingWarmup.StreamingWarmupDisplayDebt) +
             " left";
  }
  Report(sink, "prepare_view",
         prepare_view_base + kCreateWeightPrepare * stream_inner, status);
  // LitRing C: RequireZero holds until debt clears OR progress stall / wall.
  const bool require_zero = URuntimeTuning::Get().EnterLitRequireZero;
  if (spawn_settled)
  {
    // fall through to Finalize
  }
  else if (fov_debt > 0)
  {
    if (!ShouldHoldEnterBarForFovLit(
            fov_debt, elapsed_ms, URuntimeTuning::Get().EnterFovLitHardWallMs,
            require_zero, lit_progress_stalled))
    {
      std::cerr << "[LitRing] create lit leave (" << elapsed_ms
                << "ms, lit=" << fov_debt
                << ", stall=" << (lit_progress_stalled ? 1 : 0) << ")\n";
    }
    else
    {
      if (!StreamingWarmup.StreamingWarmupLitWarnLogged &&
          elapsed_ms >=
              static_cast<double>(URuntimeTuning::Get().EnterFovLitHardWallMs))
      {
        StreamingWarmup.StreamingWarmupLitWarnLogged = true;
        std::cerr << "[Era42] create lit still draining past warn wall ("
                  << elapsed_ms << "ms, lit=" << fov_debt << ")\n";
      }
      return;
    }
  }
  else if (ShouldSoftLeaveCreateSpawnWarmup(underfeet_lit, elapsed_ms))
  {
    std::cerr << "[Era34] create spawn soft-wall after underfeet lit ("
              << elapsed_ms << "ms, debt=" << debt << ")\n";
  }
  else if (ShouldHardLeaveCreateSpawnWarmup(
               elapsed_ms, StreamingWarmup.StreamingWarmupTicks))
  {
    std::cerr << "[Era34] create spawn hard ceiling (" << elapsed_ms
              << "ms, ticks=" << StreamingWarmup.StreamingWarmupTicks
              << ", debt=" << debt << ")\n";
  }
  else
  {
    return;
  }
}
bool UWorldCooperativeSession::BeginPreparedViewLoad(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  if (!world.IsEnterLitGateActive())
  {
    if (!world.IsEnterFocusTerrainReady())
    {
      const glm::ivec3 focus =
          UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
      world.TickEnterStreamingWarmup(std::max(1, budget / 2));
      Report(sink, "prepare_view",
             ProceduralFillLoadPath ? (ProceduralFillMeshProgressBase() +
                                       kProceduralFillWeightMeshWarmup)
                                    : CooperativeLoadProgressAfterMesh(),
             "Loading player terrain (" + std::to_string(focus.x) + "," +
                 std::to_string(focus.z) + ")...");
      return false;
    }
    UEnterLitDiagnostics::BeginSession("cooperative_load_prepare");
    world.BeginEnterLitGate();
  }
  return true;
}

void UWorldCooperativeSession::ResetLoadViewWarmup()
{
  if (StreamingWarmup.StreamingWarmupTicks == 0)
  {
    StreamingWarmup.StreamingWarmupWallStart = std::chrono::steady_clock::now();
    StreamingWarmup.StreamingWarmupPeakDebt = 0;
    StreamingWarmup.StreamingWarmupLastRawDebt = 0;
    StreamingWarmup.StreamingWarmupDisplayDebt = 0;
    StreamingWarmup.StreamingWarmupLitWarnLogged = false;
    StreamingWarmup.StreamingWarmupAbortDrainMode = false;
    StreamingWarmup.StreamingWarmupAbortLogged = false;
    StreamingWarmup.StreamingWarmupAbortCapLogged = false;
    StreamingWarmup.StreamingWarmupSettleLogged = false;
    StreamingWarmup.StreamingWarmupBestFovDebt = INT_MAX;
    StreamingWarmup.StreamingWarmupLitProgressAt =
        StreamingWarmup.StreamingWarmupWallStart;
    StreamingWarmup.StreamingWarmupLitStallLogged = false;
  }
}

void UWorldCooperativeSession::DrainPreparedViewMeshes(
    UWorld &world, EnterWarmupStepSample &step_sample, int kCoopEnterMeshBudget,
    int gate_iters)
{

  const auto t0 = std::chrono::high_resolution_clock::now();
  world.TickEnterWarmupDrainFrame(kCoopEnterMeshBudget, gate_iters, 12.0);
  const double drain_frame_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - t0)
          .count();
  // Approximate split for profile (gate iters dominate when lit).
  step_sample.drain_mesh_ms = drain_frame_ms * 0.35;
  step_sample.gate_drain_ms = drain_frame_ms * 0.65;
}

void UWorldCooperativeSession::HandlePrepareViewLoad(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  if (!BeginPreparedViewLoad(world, sink, budget))
    return;
  WarnIfTerrainMeshesMissing(world, "PrepareView before warmup");
  if (world.IsEnterLitGateActive())
  {
    ResetLoadViewWarmup();
    EnterWarmupStepSample step_sample{};
    const auto &phys_before = world.GetPhysicsTelemetry();
    const int relight_completed_before = phys_before.RelightCompletedN;
    const int gpu_finish_before = phys_before.GpuFinishN;
    // Era46/47: shared enter drain frame (sets EnterLitQuiesce latch +
    // DrainEnterGameMeshWarmup + TickEnterGateMeshDrain).
    constexpr int kCoopEnterMeshBudget = EnterWarmupMeshBudgetDefault();
    const int gate_iters =
        std::max(1, URuntimeTuning::Get().EnterGateMeshDrainIterations);
    DrainPreparedViewMeshes(world, step_sample, kCoopEnterMeshBudget,
                            gate_iters);
    {
      const auto t0 = std::chrono::high_resolution_clock::now();
      world.TickEnterFovLitPass(
          std::max(1, URuntimeTuning::Get().EnterFovLitCaptureBudget));
      step_sample.lit_pass_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - t0)
              .count();
    }
    ++StreamingWarmup.StreamingWarmupTicks;
    const int fov_debt = world.CountEnterFovLitDebt();
    if (fov_debt < StreamingWarmup.StreamingWarmupBestFovDebt)
    {
      StreamingWarmup.StreamingWarmupBestFovDebt = fov_debt;
      StreamingWarmup.StreamingWarmupLitProgressAt =
          std::chrono::steady_clock::now();
    }
    const double elapsed_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() -
                                  StreamingWarmup.StreamingWarmupWallStart)
                                  .count();
    const double ms_since_lit_progress =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() -
            StreamingWarmup.StreamingWarmupLitProgressAt)
            .count();
    EnterLitSample lit_sample{};
    UEnterLitDiagnostics::Sample(world, elapsed_ms, lit_sample);
    UEnterLitDiagnostics::MaybeLog(lit_sample,
                                   StreamingWarmup.StreamingWarmupTicks);
    UEnterLitDiagnostics::MaybeLogHeartbeat(lit_sample, 2000.0, &world);
    const auto &phys_after = world.GetPhysicsTelemetry();
    step_sample.relight_drain_ms = phys_after.RelightDrainMs;
    step_sample.mesh_emerge_ms = phys_after.MeshEmergeMs;
    step_sample.mesh_immediate_ms = phys_after.MeshImmediateMs;
    step_sample.relight_completed_delta =
        phys_after.RelightCompletedN - relight_completed_before;
    step_sample.gpu_finish_delta = phys_after.GpuFinishN - gpu_finish_before;
    UEnterLitDiagnostics::RecordFrameSteps(step_sample);
    const int combined_debt = EnterWarmupCombinedDebt(lit_sample, fov_debt);
    if (combined_debt > StreamingWarmup.StreamingWarmupPeakDebt)
    {
      StreamingWarmup.StreamingWarmupPeakDebt = combined_debt;
    }
    StreamingWarmup.StreamingWarmupDisplayDebt =
        StreamingWarmup.StreamingWarmupTicks == 1
            ? combined_debt
            : MonotonicDisplayDebt(StreamingWarmup.StreamingWarmupDisplayDebt,
                                   combined_debt);
    StreamingWarmup.StreamingWarmupLastRawDebt = combined_debt;
    const float prepare_view_base = ProceduralFillLoadPath
                                        ? (ProceduralFillMeshProgressBase() +
                                           kProceduralFillWeightMeshWarmup)
                                        : CooperativeLoadProgressAfterMesh();
    const int denom = std::max(1, StreamingWarmup.StreamingWarmupPeakDebt);
    const bool ring_ready = world.IsSpawnMeshRingReady();
    const bool visibility_ready = world.IsEnterVisibilityReady();
    const int visibility_debt = lit_sample.visibility_debt;
    const bool mesh_blockers_clear = !world.NeedsEnterGameMeshWarmup();
    const bool underfeet_present = world.IsEnterUnderfeetPresentReady();
    const glm::ivec3 underfeet_center =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const int underfeet_gpu_pending =
        world.GetMeshService().CountPendingGpuAppliesInHorizontalRadius(
            underfeet_center, 1);
    const bool underfeet_mesh_ok =
        underfeet_present ||
        !world.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(),
            glm::ivec3(underfeet_center.x, 0, underfeet_center.z), 1);
    // Phase 5.7R4: UF Dirty carve before soft_force wall (existing budgets).
    if (ShouldCarveUnderfeetBeforeSoftForce(
            underfeet_present, elapsed_ms,
            URuntimeTuning::Get().EnterForceInGameMs))
    {
      world.MarkSpawnRingUnfinishedDirty(8);
    }
    // Phase 5.4.1: no Quiesce bypass while visibility_debt>0.
    const bool ring_ready_for_exit = EnterRingReadyForExit(
        ring_ready, world.IsEnterSessionActive(), underfeet_present,
        underfeet_gpu_pending, underfeet_mesh_ok, visibility_debt);
    const bool visibility_ready_for_exit = EnterVisibilityReadyForExit(
        visibility_ready, world.IsEnterSessionActive(), underfeet_present,
        fov_debt, underfeet_gpu_pending,
        StreamingWarmup.StreamingWarmupAbortDrainMode, elapsed_ms,
        URuntimeTuning::Get().EnterMeshAbortMs, visibility_debt);
    const bool lit_progress_stalled = EnterLitDebtProgressStalled(
        fov_debt, StreamingWarmup.StreamingWarmupBestFovDebt, underfeet_present,
        ms_since_lit_progress, static_cast<double>(EnterLitProgressStallMs()),
        elapsed_ms, static_cast<double>(CreateSpawnWarmupSoftWallMs()));
    if (lit_progress_stalled && !StreamingWarmup.StreamingWarmupLitStallLogged)
    {
      StreamingWarmup.StreamingWarmupLitStallLogged = true;
      LOG(WARNING) << "[LitRing] load lit progress-stall abort elapsed_ms="
                   << elapsed_ms << " lit=" << fov_debt
                   << " best=" << StreamingWarmup.StreamingWarmupBestFovDebt;
      CubatariumFlushLogs();
    }
    if (lit_progress_stalled)
    {
      StreamingWarmup.StreamingWarmupAbortDrainMode = true;
    }
    const bool abort_underfeet_cap = ShouldReleaseEnterAfterAbortUnderfeetCap(
        StreamingWarmup.StreamingWarmupAbortDrainMode, elapsed_ms,
        URuntimeTuning::Get().EnterForceInGameMs, underfeet_present,
        underfeet_gpu_pending);
    const bool soft_exit_cap = ShouldForceEnterLoadSoftExit(
        StreamingWarmup.StreamingWarmupAbortDrainMode, elapsed_ms,
        URuntimeTuning::Get().EnterForceInGameMs, fov_debt);
    const bool soft_clean_cap = ShouldForceEnterLoadSoftCleanDebt(
        elapsed_ms, combined_debt, underfeet_present);
    // LitRing C: stall with underfeet → settle with FOV holes OK (finite load).
    // Phase5 S4: soft_exit_cap settles without underfeet (stuck missing mesh).
    // Phase 5.2.0: soft_clean_cap settles when debt=0 + underfeet @12s.
    // A35 R0: soft settle blocked while MeshService dirty residual high
    // (EnterLit mesh_dirty can false-clear hinterland).
    const size_t mesh_service_dirty_n =
        world.MeshService ? world.MeshService->GetDirtyCount() : 0;
    // Telemetry stamp MeshWarmup.MeshWarmupTimedOutWithDirty stays for AF; soft
    // settle blocks only while residual dirty is still above cap (drain can
    // clear).
    const bool dirty_residual_blocks_soft =
        EnterMeshDirtyResidualBlocksSoftSettle(mesh_service_dirty_n);
    if (dirty_residual_blocks_soft && (soft_exit_cap || soft_clean_cap) &&
        world.GetPhysicsTelemetryMutable()
                .EnterSoftSettleBlockedDirtyResidual == 0)
    {
      world.GetPhysicsTelemetryMutable().EnterSoftSettleBlockedDirtyResidual =
          1;
      world.GetPhysicsTelemetryMutable().EnterMeshDirtyResidualN =
          static_cast<int>(std::min<size_t>(mesh_service_dirty_n,
                                            static_cast<size_t>(INT_MAX)));
      LOG(WARNING) << "[EnterWarmup] soft_settle_blocked_dirty_residual n="
                   << mesh_service_dirty_n << " warmup_timeout_dirty="
                   << (MeshWarmup.MeshWarmupTimedOutWithDirty ? 1 : 0)
                   << " elapsed_ms=" << elapsed_ms;
      CubatariumFlushLogs();
    }
    const bool soft_exit_ok = soft_exit_cap && !dirty_residual_blocks_soft;
    const bool soft_clean_ok = soft_clean_cap && !dirty_residual_blocks_soft;
    const bool live_blockers_ok =
        ring_ready_for_exit && visibility_ready_for_exit && mesh_blockers_clear;
    const bool load_settled =
        live_blockers_ok ||
        (StreamingWarmup.StreamingWarmupAbortDrainMode && underfeet_present &&
         underfeet_gpu_pending <= 0 && fov_debt <= 0 &&
         !dirty_residual_blocks_soft) ||
        (lit_progress_stalled && underfeet_present &&
         underfeet_gpu_pending <= 0 && !dirty_residual_blocks_soft) ||
        (abort_underfeet_cap && underfeet_present &&
         underfeet_gpu_pending <= 0 &&
         (fov_debt <= 0 || lit_progress_stalled) &&
         !dirty_residual_blocks_soft) ||
        soft_clean_ok || soft_exit_ok;
    if (load_settled && !StreamingWarmup.StreamingWarmupSettleLogged)
    {
      StreamingWarmup.StreamingWarmupSettleLogged = true;
      const char *settle_reason = "live_blockers";
      if (!live_blockers_ok)
      {
        if (soft_clean_ok)
        {
          settle_reason = "soft_clean";
        }
        else if (soft_exit_ok)
        {
          // Phase 5.7R5: soft_force settle_reason only with UF presentable.
          settle_reason = ShouldAllowEnterSoftForceSettle(underfeet_present)
                              ? "soft_force"
                              : "force_ingame_no_uf";
        }
        else if (abort_underfeet_cap)
        {
          settle_reason = "abort_underfeet";
        }
        else if (lit_progress_stalled)
        {
          settle_reason = "lit_stall";
        }
        else
        {
          settle_reason = "abort_drain";
        }
      }
      world.SetLastEnterSettleReason(settle_reason);
      LOG(INFO) << "[EnterWarmup] settle_reason=" << settle_reason
                << " elapsed_ms=" << elapsed_ms
                << " combined_debt=" << combined_debt
                << " needs_mesh=" << (mesh_blockers_clear ? 0 : 1)
                << " mesh_service_dirty=" << mesh_service_dirty_n
                << " underfeet=" << (underfeet_present ? 1 : 0)
                << " ring_ready=" << (ring_ready ? 1 : 0)
                << " visibility_debt=" << visibility_debt;
      if (std::strcmp(settle_reason, "soft_force") == 0 && visibility_debt > 0)
      {
        world.GetPhysicsTelemetryMutable().EnterSettleSoftForceWithDebt = 1;
        world.BeginEnterGameMeshBurst(24);
        world.MarkSpawnRingUnfinishedDirty(8);
      }
      else if (std::strcmp(settle_reason, "force_ingame_no_uf") == 0)
      {
        world.BeginEnterGameMeshBurst(24);
        world.MarkSpawnRingUnfinishedDirty(16);
      }
      CubatariumFlushLogs();
    }
    if ((abort_underfeet_cap || lit_progress_stalled || soft_exit_ok ||
         soft_clean_ok) &&
        load_settled && !StreamingWarmup.StreamingWarmupAbortCapLogged)
    {
      StreamingWarmup.StreamingWarmupAbortCapLogged = true;
      LOG(WARNING) << "[EnterWarmup] coop_abort_underfeet_cap elapsed_ms="
                   << elapsed_ms << " ring_ready=" << (ring_ready ? 1 : 0)
                   << " visibility_debt=" << visibility_debt
                   << " lit_stall=" << (lit_progress_stalled ? 1 : 0)
                   << " soft_exit=" << (soft_exit_ok ? 1 : 0)
                   << " soft_clean=" << (soft_clean_ok ? 1 : 0)
                   << " underfeet=" << (underfeet_present ? 1 : 0);
      CubatariumFlushLogs();
    }
    if (!StreamingWarmup.StreamingWarmupAbortDrainMode &&
        ShouldForceEnterMeshAbort(fov_debt, ring_ready, elapsed_ms,
                                  URuntimeTuning::Get().EnterMeshAbortMs))
    {
      StreamingWarmup.StreamingWarmupAbortDrainMode = true;
      if (!StreamingWarmup.StreamingWarmupAbortLogged)
      {
        StreamingWarmup.StreamingWarmupAbortLogged = true;
        LOG(INFO) << "[EnterWarmup] coop_abort_drain elapsed_ms=" << elapsed_ms
                  << " dirty=" << (lit_sample.mesh_dirty ? 1 : 0)
                  << " gpu_pending=" << lit_sample.mesh_gpu_pending_near
                  << " fifo=" << lit_sample.fifo_n
                  << " ring=" << (ring_ready ? 1 : 0)
                  << " visibility_debt=" << visibility_debt;
        CubatariumFlushLogs();
      }
    }
    // Era46 C: escalate GPU drain only after abort_drain ≥3 min — same
    // pipeline, higher budget; does not weaken gate.
    // Gate-active GPU consume is TickEnterGateMeshDrain only (one consume).
    if (ShouldEscalateEnterWarmupGpuDrain(
            StreamingWarmup.StreamingWarmupAbortDrainMode, elapsed_ms) &&
        world.NeedsEnterGameMeshWarmup() && !world.IsEnterLitGateActive())
    {
      world.DrainEnterGameMeshWarmup(kCoopEnterMeshBudget * 2);
    }
    const float stream_inner =
        load_settled
            ? 1.0f
            : (1.0f - CreateBarDebtFraction(
                          StreamingWarmup.StreamingWarmupDisplayDebt, denom));
    const std::string status = BuildEnterWarmupStatus(
        lit_sample, fov_debt, ring_ready,
        StreamingWarmup.StreamingWarmupAbortDrainMode, elapsed_ms,
        URuntimeTuning::Get().EnterFovLitHardWallMs, visibility_debt);
    Report(sink, "prepare_view",
           prepare_view_base + kPhaseWeightPrepareView * stream_inner, status);
    if (!load_settled)
    {
      return;
    }
    UEnterLitDiagnostics::MaybeLogProfileSummary(lit_sample);
  }
}

void UWorldCooperativeSession::HandlePhaseDrainAsyncIo(UWorld &world,
                                                       IUProgressSink &sink,
                                                       int budget)
{
  if (Save.SaveDrainIoFrames == 0)
  {
    if (world.Streaming)
      world.Streaming->CancelChunkGeneration();
    CubatariumLogInfo("Save", "drain_async_io begin");
  }
  const bool drained = !world.Persistence || world.Persistence->TickDrainAsyncChunkIo(
      world, std::max(budget * 2, 8), ChunkIoDrainIntent::SessionSave);
  ++Save.SaveDrainIoFrames;
  if (!drained)
  {
    ReportSaveIoWait(world, sink);
    return; // A frame count cannot authorize writes over an active worker.
  }
  Save.IoWaitStartedAt = {};
  CubatariumLogInfo("Save", "drain_async_io end drained=1 frames=" +
                                  std::to_string(Save.SaveDrainIoFrames));
  CurrentPhase = Phase::ScanSaveChunks;
}

void UWorldCooperativeSession::FailSave(UWorld &world, IUProgressSink &sink,
                                      const std::string &message)
{
  Failed = true;
  Active = false;
  CurrentPhase = Phase::Done;
  ErrorMessage = message;
  if (ResumeStreamingAfterSave)
    world.EnsureStreamingActiveAfterBackgroundQuiesce();
  Report(sink, "save_failed", -1.f, ErrorMessage);
}

void UWorldCooperativeSession::ReportSaveIoWait(UWorld &world, IUProgressSink &sink)
{
  const auto now = std::chrono::steady_clock::now();
  if (Save.IoWaitStartedAt == std::chrono::steady_clock::time_point{})
    Save.IoWaitStartedAt = now;
  if (now - Save.IoWaitStartedAt >= std::chrono::seconds(10))
  {
    FailSave(world, sink,
             "World files are still busy. Local edits remain in memory; retry saving before leaving.");
    return;
  }
  Report(sink, "save_waiting_for_io", -1.f, "Finishing pending world writes...");
}

void UWorldCooperativeSession::HandlePhaseSaveChunks(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  if (!world.BlockRegistry)
  {
    CurrentPhase = Phase::SaveMetadataMarker;
    return;
  }
  const bool save_by_ground_column = Save.SaveUsesTerrainColumns;
  int saved = 0;
  while (Save.SaveChunkIndex < Save.SaveChunkCoords.size() && saved < budget)
  {
    const glm::ivec3 coord = Save.SaveChunkCoords[Save.SaveChunkIndex++];
    if (world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(
            coord))
    {
      if (!StagedSaveSource.empty())
      {
        FailSave(world, sink, "Some terrain in the current save could not be read.");
        return;
      }
      --Save.SaveChunkIndex;
      CurrentPhase = Phase::Init;
      Report(sink, "save_waiting_for_terrain", -1.f,
             "Saving world...");
      return;
    }
    std::function<void()> prepare_ids;
    if (Save.SaveChunkIndex == 1 && world.Persistence)
      prepare_ids = [&]() { world.Persistence->PrepareBlockIdTableForSave(world, FolderPath); };
    if (save_by_ground_column)
    {
      TerrainColumnSaveStamp stamp(world.BlockWorld.GetChunkManager(), coord,
                                   Save.MinY, Save.MaxY);
      const bool complete = IsTerrainChunkComplete(
          world.BlockWorld, coord, world.ProceduralTemplate.MaxHeight,
          kNoTerrainChunkSlice, world.ProceduralTemplate.MinHeight);
      const bool written = complete && world.GetChunkStorage().SaveTerrainColumn(
          coord, world.BlockWorld, FolderPath, *world.BlockRegistry,
          world.ProceduralTemplate.MaxHeight, world.ProceduralTemplate.MinHeight,
          &SaveFailureCode, !StagedSaveSource.empty(), prepare_ids);
      if (!written)
      {
        --Save.SaveChunkIndex;
        if (!complete && (std::getenv("CUBA_FLIGHT_QA_PROGRESS") ||
                          std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES")))
        {
          const auto &blocks = world.BlockWorld;
          const auto &manager = blocks.GetChunkManager();
          auto failed = nlohmann::json::array();
          for (const auto &g : Save.SaveChunkCoords)
          {
            if (IsTerrainChunkComplete(blocks, g, Save.MaxY, kNoTerrainChunkSlice, Save.MinY))
              continue;
            auto slices = nlohmann::json::array();
            for (int cy = FloorDiv(Save.MinY,CHUNK_SIZE); cy <= FloorDiv(Save.MaxY,CHUNK_SIZE); ++cy)
            {
              const glm::ivec3 key(g.x,cy,g.z);
              const auto *c = manager.GetChunk(key);
              const bool edited = world.ModifiedChunks.count(key) != 0;
              if (edited || c || manager.HasLoadedTerrainSlice(key))
                slices.push_back({{"y",cy},{"decoded",manager.HasDecodedTerrainSlice(key)},
                    {"edited",edited},{"non_air",c ? static_cast<int>(c->GetNonAirCount()) : -1}});
            }
            int gaps = 0;
            for (int x = 0; x < CHUNK_SIZE; ++x)
              for (int z = 0; z < CHUNK_SIZE; ++z)
                gaps += TerrainColumnNeedsFill(blocks, g.x*CHUNK_SIZE+x, g.z*CHUNK_SIZE+z,
                                               Save.MaxY, Save.MinY);
            failed.push_back({{"xz",{g.x,g.z}},{"gaps",gaps},
                {"emerge",static_cast<int>(world.GetColumnEmergeState(g))},
                {"disk_top",world.GetChunkStorage().GetHighestChunkSliceOnDisk(world.GetWorldFolderPath(),g)},
                {"automatic",IsSessionTerrainColumnSaveCandidate(world,g,Save.MaxY,Save.MinY)},
                {"unresolved",manager.HasUnresolvedTerrainColumnRead(g)},{"slices",std::move(slices)}});
          }
          if (const char *output = std::getenv("CUBA_FLIGHT_QA_PROGRESS"))
            std::ofstream(std::filesystem::path(output) / "incomplete.json") << failed.dump(2);
          else if (const char *trace = std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES"))
            std::ofstream(std::string(trace) + ".terrain",std::ios::app) << failed.dump() << '\n';
        }
        FailSave(world, sink, complete
            ? "Terrain save failed. Local edits remain in memory; retry saving before leaving."
            : "Terrain is incomplete. Local edits and saved terrain were preserved; retry saving before leaving.");
        return;
      }
      Save.WrittenColumns.insert_or_assign(coord, std::move(stamp));
    }
    else
    {
      const UChunk *chunk = world.BlockWorld.GetChunkManager().GetChunk(coord);
      if (chunk)
      {
        if (prepare_ids)
          prepare_ids();
        if (!world.GetChunkStorage().SaveChunk(coord, *chunk, FolderPath,
                                               *world.BlockRegistry,
                                               &SaveFailureCode, !StagedSaveSource.empty()))
        {
          --Save.SaveChunkIndex;
          FailSave(world, sink,
                   "Terrain save failed. Local edits remain in memory.");
          return;
        }
      }
    }
    ++saved;
  }
  const float frac =
      Save.SaveChunkCoords.empty()
          ? 0.85f
          : 0.05f + 0.8f * (static_cast<float>(Save.SaveChunkIndex) /
                            static_cast<float>(Save.SaveChunkCoords.size()));
  Report(sink, "chunks", frac,
         "Saving chunks (" + std::to_string(Save.SaveChunkIndex) + "/" +
             std::to_string(Save.SaveChunkCoords.size()) + ")...",
         static_cast<int>(Save.SaveChunkIndex),
         static_cast<int>(Save.SaveChunkCoords.size()));
  if (Save.SaveChunkIndex >= Save.SaveChunkCoords.size())
  {
    CurrentPhase = Phase::SaveMetadataMarker;
  }
  return;
}

void UWorldCooperativeSession::HandlePhaseGenerateColumns(UWorld &world,
                                                          IUProgressSink &sink,
                                                          int budget)
{
  const bool use_parallel = UseParallelChunkGeneration(world);
  const int sample_budget=CooperativeGenerationSampleBudget(budget);
  const bool generation_done =
      use_parallel ? AdvanceParallelGeneration(world, sample_budget)
                   : AdvanceGeneration(world, sample_budget);
  if (generation_done)
  {
    // UX U2/S1: spawn resolution moved to the ResolveSpawn phase.
    CurrentPhase = Phase::ResolveSpawn;
  }
  const float frac = kCreateWeightInit +
                     kCreateWeightGenerate *
                         (static_cast<float>(Gen.GenDoneColumns) /
                          static_cast<float>(std::max(1, Gen.GenTotalColumns)));
  Report(sink, "generate", frac, "Generating terrain...");
  return;
}

void UWorldCooperativeSession::HandlePhaseResolveSpawn(UWorld &world,
                                                       IUProgressSink &sink,
                                                       int budget)
{
  if (!world.WorldGen)
  {
    CurrentPhase = (Kind == WorldCoopKind::Create) ? Phase::PostCreate
                                                   : Phase::FinalizeWorld;
    return;
  }
  glm::vec3 resolved = world.SpawnPoint;
  if (world.BlockRegistry)
  {
    // Nearest-first candidate probes; a multi-second one-tick scan is now
    // spread over frames with live progress (UX U2/S1).
    world.WorldGen->TickSpawnResolve(world.BlockWorld, *world.BlockRegistry, 0,
                                     0, 64, resolved);
  }
  else
  {
    resolved = world.WorldGen->DefaultSpawnPosition(0, 0);
  }
  if (world.WorldGen->SpawnResolveFinished())
  {
    world.SpawnPoint = resolved;
    CurrentPhase = (Kind == WorldCoopKind::Create) ? Phase::PostCreate
                                                   : Phase::FinalizeWorld;
  }
  Report(sink, "spawn", -1.f, "Finding spawn point...");
}

void UWorldCooperativeSession::HandlePhasePostCreate(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  // UX U2/S5: seal one chunk row per tick; the whole-patch sweep used to
  // run in this single tick.
  if (!SealFluidInGenerationPatchRow(world))
  {
    Report(sink, "post_create", -1.f, "Sealing shorelines...");
    return;
  }
  world.WorldName = TargetWorldName;
  world.WorldGenInputs.AssignDefaults();
  world.RebuildResolvedObjectFeatures();
  world.RebuildWorldGenPipeline();
  world.AllowProceduralFill = world.IsStreamingEnabled();
  world.InitStreamerCallbacks();
  if (world.Streaming->HasStreamer())
  {
    world.Streaming->MarkPersistedColumnsFromWorld();
  }
  if (PrepareCreateVisuals)
  {
    BeginMeshWarmup(world);
  }
  else if (world.IsLightingRelightDeferred() && world.BlockRegistry)
  {
    // CLI generation persists voxel and lighting data, not render caches or
    // a camera-ready view. Keep full terrain relighting, then finish without
    // scheduling the create-only mesh/view warmup.
    BeginDeferredRelightQueue(world);
  }
  else
  {
    FinishHeadlessCreate(world);
  }
  if (CurrentPhase == Phase::MeshWarmup)
  {
    Report(sink, "mesh_warmup", CooperativeCreateMeshProgressBase(),
           "Building terrain meshes...");
  }
  return;
}

} // namespace cutum
