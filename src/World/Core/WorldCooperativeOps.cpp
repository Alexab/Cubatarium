#include "World/Core/Cooperative/IUCooperativeWorldOp.h"
#include "World/Core/Cooperative/CooperativeOpsInternal.h"

#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/RootStorageSource.h"
#include "Core/Platform/Log.h"
#include "Core/QA/IUNativeQaHook.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/CooperativeParallelGenState.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/World.h"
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
#include "World/Persistence/WorldQuarantineService.h"
#include "World/Persistence/WorldSaveRelocation.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnStreamingDriver.h"
#include "World/Streaming/CooperativeDirtyPatch.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/WorldStreaming.h"
#include "WorldGen/Core/CooperativePopulateDispatch.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/WorldGenContentPin.h"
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
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <unordered_set>

namespace cutum
{
using namespace cooperative_ops_internal;

namespace cooperative_ops_internal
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

} // namespace cooperative_ops_internal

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


RuntimeTextInputSourceSnapshot UWorldCooperativeSession::ReadGenerationPlanTextStorage() const noexcept
{
  std::array<size_t,4> requests{};bool known=true,overflow=false;
  for(size_t i=0;i<requests.size();++i){StlSourceStorage s;s.Text(Gen.PlanTextKeys[i]);requests[i]=s.bytes.requested;known&=s.bytes.supported;overflow|=s.bytes.overflow;}
  return ComposeRuntimeTextInputRequests(requests,known,overflow);
}

namespace
{
bool SameGenerationPlanRect(const TerrainColumnRectangle &a,
                            const TerrainColumnRectangle &b) noexcept
{
  return a.min_x == b.min_x && a.max_x == b.max_x && a.min_z == b.min_z &&
         a.max_z == b.max_z;
}
std::array<uint32_t, 4>
GenerationPlanConfiguration(const UComposableWorldGenerator &actual) noexcept
{
  const auto &config = actual.GetConfig();
  static_assert(sizeof(config.TerrainMode) == sizeof(uint32_t) &&
                sizeof(config.HeightPreset) == sizeof(uint32_t));
  const std::array<bool, 16> fields{
      config.UseBiomeSurface, config.Fluids,       config.Ravines,
      config.Valleys,         config.Lakes,        config.Caves,
      config.Ores,            config.Vegetation,   config.GroundCover,
      config.Decoration,      config.Structures,   config.LavaPools,
      config.FirePatch,       config.Geology,      config.Aquifers,
      config.CaveFeatures};
  uint32_t flags = 0;
  for (size_t i = 0; i < fields.size(); ++i)
    flags |= uint32_t(fields[i]) << i;
  return {static_cast<uint32_t>(config.TerrainMode),
          static_cast<uint32_t>(config.HeightPreset), flags,
          actual.GetStageMask().Bits};
}
template <class A, class B>
bool SameGenerationPlanOwner(const A &a, const B &b) noexcept
{
  return !a.owner_before(b) && !b.owner_before(a);
}
GenerationInputEnvironment
GenerationPlanEnvironment(const UBlockRegistry &registry)
{
  GenerationInputEnvironment out;
  out.mutable_revision = ReadWorldGenMutableInputRevision();
  out.registry = registry.GetLifetimeIdentity();
  out.definitions = registry.GetDefinitionsCatalogSnapshot();
  if (out.mutable_revision != ReadWorldGenMutableInputRevision())
    out.mutable_revision = 0;
  return out;
}
WorldGenContentSnapshot CurrentGenerationPlanContent()
{
  return GetPinnedWorldGenContent() ? *GetPinnedWorldGenContent()
                                    : CaptureWorldGenContentSnapshot();
}
bool SameGenerationPlanContent(
    const CooperativeTerrainGenerationPlanCapture &a,
    const WorldGenContentSnapshot &b) noexcept
{
  return SameGenerationPlanOwner(a.pack, b.Pack) &&
         SameGenerationPlanOwner(a.biomes, b.Biomes) &&
         SameGenerationPlanOwner(a.features, b.Features) &&
         SameGenerationPlanOwner(a.refs, b.Refs);
}
bool SameGenerationPlanText(const std::array<std::string, 4> &keys,
                            const ProceduralSettings &settings,
                            const std::string &label) noexcept
{
  return keys[0] == settings.SeedText && keys[1] == settings.WorldGenPackId &&
         keys[2] == settings.WorldGenPresetId && keys[3] == label;
}
void PublishGenerationPlanText(std::array<std::string, 4> &keys,
                               const ProceduralSettings &settings,
                               const std::string &label)
{
  if (SameGenerationPlanText(keys, settings, label))
    return;
  std::array<std::string, 4> next{settings.SeedText, settings.WorldGenPackId,
                                  settings.WorldGenPresetId, label};
  keys.swap(next);
}
} // namespace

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


const IUCooperativeWorldOp &GetCooperativeWorldOp(WorldCoopKind kind) noexcept
{
  static const UWorldLoadOp LoadOp;
  static const UWorldSaveOp SaveOp;
  static const UWorldCreateOp CreateOp;
  switch (kind)
  {
  case WorldCoopKind::Load:
    return LoadOp;
  case WorldCoopKind::Save:
    return SaveOp;
  case WorldCoopKind::Create:
    return CreateOp;
  }
  return LoadOp;
}


bool UWorldCooperativeSession::Tick(UWorld &world, IUProgressSink &sink,
                                     int chunkBudget,
                                     WorldSaveRelocation *relocation)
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
      (world.GetWorldFolderPath() !=
           (StagedSaveSource.empty() ? FolderPath : StagedSaveSource) ||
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

  const IUCooperativeWorldOp &op = GetCooperativeWorldOp(Kind);
  if (CurrentPhase == Phase::Init)
  {
    HandlePhaseInit(world, sink, budget);
  }
  else if (CurrentPhase == Phase::MeshWarmup)
  {
    HandlePhaseMeshWarmup(world, sink, budget);
  }
  else if (CurrentPhase == Phase::FinalizeWorld)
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
    }
    else
    {
      BeginPrepareEnter();
    }
  }
  else if (CurrentPhase == Phase::PrepareEnter)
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
            : (ProceduralFillLoadPath
                   ? (ProceduralFillMeshProgressBase() +
                      kProceduralFillWeightMeshWarmup)
                   : CooperativeLoadProgressAfterMesh());
    Report(sink, "prepare_enter", prepare_base, "Placing player...");
  }
  else if (CurrentPhase == Phase::PrepareView)
  {
    HandlePhasePrepareView(world, sink, budget);
  }
  else if (CurrentPhase == Phase::Done)
  {
    Active = false;
    return true;
  }
  else
  {
    (void)op.HandlePhase(*this, world, sink, budget, relocation);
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
  if (Kind == WorldCoopKind::Save && CurrentPhase == Phase::Init &&
      world.GetSaveBlockingUnresolvedTerrainColumn())
    return false;
  if (Kind != WorldCoopKind::Save)
    throw;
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
  GetCooperativeWorldOp(Kind).HandleInit(*this, world, sink, budget);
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
} // namespace cutum
