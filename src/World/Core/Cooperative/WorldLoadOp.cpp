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


void UWorldCooperativeSession::HandleInitLoad(UWorld &world,
                                              IUProgressSink &sink)
{
  OwnershipPlan = std::make_shared<OwnershipReadPlan>(ReadOwnershipPlan(FolderPath));
  if (OwnershipPlan->recovery || OwnershipPlan->needsMigrationBackup)
    OwnershipPlan->backup = BackupOwnership(FolderPath);
  world.SetWorldFolderPath(FolderPath);
  UWorldQuarantineService::ClearForWorldReset(world);
  world.ClearSpawnAreaPreparedByCooperativeLoad();
  world.SetLightingRelightDeferred(true);
  world.SetLightingSkylightBulkComplete(false);
  world.BlockWorldReady = false;
  world.LoadedFromChunkSave = false;
  world.MeshService->CancelAsyncMeshWork();
  world.BlockWorld.Clear();
  if (world.Streaming)
  {
    world.Streaming->ResetStreamerForWorldChange();
  }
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
    throw std::runtime_error(unsupported);
  {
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

void UWorldCooperativeSession::HandlePhaseLoadMetadata(UWorld &world,
                                                       IUProgressSink &sink)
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
}

void UWorldCooperativeSession::HandlePhaseLoadEntities(UWorld &world,
                                                       IUProgressSink &sink)
{
  world.ResetCreaturesBeforeEntityLoad();
  auto &plan = *OwnershipPlan;
  world.Persistence->LoadUsers(world, FolderPath + "/users.json", &plan.users);
  if (plan.recovery || std::filesystem::exists(FolderPath + "/creatures.json"))
    world.Environment.LoadCreatures(FolderPath + "/creatures.json", &plan.creatures);
  world.LinkUsersToPlayerCreatures();
  world.RefreshBlockRegistry();
  world.GetItemSystem().ReconcileOwnership(world);
  PublishOwnershipRepair(FolderPath, plan);
  if (plan.recovery)
    CubatariumLogInfo("Load", "ownership_recovered backup=" + plan.backup.string());
  world.OwnershipRecoveryNotice = plan.recovery;
  OwnershipPlan.reset();
  world.OwnershipWriteBlocked = false;
  world.GetChunkStorage().ApplyStorageMarkerFromDisk(FolderPath);
  if (world.Persistence)
    world.Persistence->ApplyBlockIdTable(world);
  Spatial.SpatialStreamingLoad =
      world.IsStreamingEnabled() && world.HasPersistedSave;
  if (world.RenderDistanceChunks < 0 || world.RenderDistanceChunks > INT_MAX - 3)
    throw std::length_error("Cooperative spatial radius overflow");
  Spatial.SpatialRadius = RequiredWorldDomain::ForRenderDistance(
      world.RenderDistanceChunks, world.RequiresLightingLitGate()).data;
  Spatial.SpatialCenter = ResolveSpatialLoadCenter(world);
  CurrentPhase = Phase::ScanChunks;
  Report(sink, "entities", -1.f, "Loading entities...");
}

void UWorldLoadOp::HandleInit(UWorldCooperativeSession &s, UWorld &world,
                              IUProgressSink &sink, int /*budget*/) const
{
  s.HandleInitLoad(world, sink);
}

bool UWorldLoadOp::HandlePhase(UWorldCooperativeSession &s, UWorld &world,
                               IUProgressSink &sink, int budget,
                               WorldSaveRelocation * /*relocation*/) const
{
  using Phase = UWorldCooperativeSession::Phase;
  switch (s.CurrentPhase)
  {
  case Phase::Metadata:
    s.HandlePhaseLoadMetadata(world, sink);
    return true;
  case Phase::Entities:
    s.HandlePhaseLoadEntities(world, sink);
    return true;
  case Phase::ScanChunks:
  {
    if (!s.Spatial.SpatialStreamingLoad &&
        s.ChunkScanCursor == std::filesystem::directory_iterator{})
    {
      const auto chunks_dir = std::filesystem::path(s.FolderPath) / "chunks";
      if (std::filesystem::exists(chunks_dir))
        s.ChunkScanCursor = std::filesystem::directory_iterator(chunks_dir);
    }
    if (s.ScanChunkFilesBatch(8.0))
    {
      std::sort(s.ChunkFiles.begin(), s.ChunkFiles.end());
      s.CurrentPhase = Phase::LoadChunks;
    }
    s.Report(sink, "scan", -1.f, "Scanning chunk files...");
    return true;
  }
  case Phase::LoadChunks:
    s.HandlePhaseLoadChunks(world, sink, budget);
    return true;
  case Phase::SpatialChunks:
    s.HandlePhaseSpatialChunks(world, sink, budget);
    return true;
  case Phase::RelightChunks:
    s.HandlePhaseRelightChunks(world, sink, budget);
    return true;
  case Phase::RelightBulkChunks:
    s.HandlePhaseRelightBulkChunks(world, sink, budget);
    return true;
  case Phase::RelightColumns:
    s.HandlePhaseRelightColumns(world, sink, budget);
    return true;
  case Phase::RelightEmissiveBlockLight:
    s.HandlePhaseRelightEmissiveBlockLight(world, sink, budget);
    return true;
  case Phase::PostLoadAnalysis:
    s.HandlePhasePostLoadAnalysis(world, sink, budget);
    return true;
  case Phase::ProceduralFill:
    s.HandlePhaseProceduralFill(world, sink, budget);
    return true;
  default:
    return false;
  }
}

} // namespace cutum
