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
#include <atomic>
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
    if (!UWorldQuarantineService::IsColumnQuarantined(world, modified) &&
        (modified.y < min_cy || modified.y > max_cy ||
         !Save.WrittenColumns.count({modified.x, 0, modified.z})))
      return false;
  bool all_current_columns_written = true;
  manager.ForEachTerrainDataColumn([&](glm::ivec3 ground) {
    if (!UWorldQuarantineService::IsColumnQuarantined(world, ground) && !Save.WrittenColumns.count(ground) &&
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


void UWorldCooperativeSession::ScanSaveChunkCoords(UWorld &world)
{
  // Reject an already broken generation before publishing terrain or its marker.
  // CommitOwnershipBundle checks again against changes during the save.
  (void)LoadOwnershipBundle(FolderPath);
  Save.SaveChunkCoords.clear();
  Save.WrittenColumns.clear();
  Save.WrittenColumnDurable.clear();
  Save.UnchangedSkippedCount = 0;
  Save.MinY = world.ProceduralTemplate.MinHeight;
  Save.MaxY = world.ProceduralTemplate.MaxHeight;
  Save.Catalog = world.BlockRegistry
                     ? world.BlockRegistry->GetDefinitionsCatalogSnapshot()
                     : nullptr;
  Save.SaveChunkIndex = 0;
  Save.SaveUsesTerrainColumns = true;
  std::unordered_set<glm::ivec3, IVec3Hash> grounds;
  std::unordered_set<glm::ivec3, IVec3Hash> modified_grounds;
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
    const glm::ivec3 g(modified.x, 0, modified.z);
    grounds.insert(g);
    modified_grounds.insert(g);
  }
  const bool can_skip_unchanged =
      StagedSaveSource.empty() && world.Persistence != nullptr &&
      Save.Catalog != nullptr && !FolderPath.empty();
  const bool require_durable =
      TerrainFileDurability() == WorldFileDurability::Flushed;
  Save.SaveChunkCoords.reserve(grounds.size());
  for (const glm::ivec3 &ground : grounds)
  {
    // Quarantined columns have no files left and no complete resident data.
    if (UWorldQuarantineService::IsColumnQuarantined(world, ground))
      continue;
    if (can_skip_unchanged && !modified_grounds.count(ground))
    {
      TerrainColumnSaveStamp matched_stamp;
      bool matched_durable = false;
      if (world.Persistence->HasCurrentPersistedColumnSave(
              world, ground, FolderPath, Save.MinY, Save.MaxY, Save.Catalog,
              require_durable, &matched_stamp, &matched_durable))
      {
        Save.WrittenColumns.insert_or_assign(ground, std::move(matched_stamp));
        Save.WrittenColumnDurable[ground] = matched_durable;
        ++Save.UnchangedSkippedCount;
        continue;
      }
    }
    Save.SaveChunkCoords.push_back(ground);
  }
  // With no terrain, metadata is the first write. Otherwise the first
  // publishable column prepares the ID table after validation and staging.
  if (Save.SaveChunkCoords.empty() && world.Persistence)
    world.Persistence->PrepareBlockIdTableForSave(world, FolderPath);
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
  // Live in-game autosave (ResumeStreamingAfterSave) must stay frame-bounded so
  // draining pending disk loads never stalls gameplay into single-digit FPS.
  const bool drained =
      !world.Persistence ||
      ((ResumeStreamingAfterSave && budget <= 1)
           ? world.Persistence->TickDrainAsyncChunkIoBounded(
                 world, /*max_slice_applies=*/4, /*max_apply_ms=*/2.5,
                 ChunkIoDrainIntent::SessionSave)
           : world.Persistence->TickDrainAsyncChunkIo(
                 world, std::max(budget * 2, 8),
                 ChunkIoDrainIntent::SessionSave));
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
  const bool write_durable =
      TerrainFileDurability() == WorldFileDurability::Flushed;
  int saved = 0;

  // After column 0 has staged and prepared the block ID table on the main
  // thread, non-interactive bulk saves (PostCreateSave, ExitSave, ExplicitSave,
  // Relocation — all passing budget >= 2; live gameplay autosave passes 1)
  // snapshot up to max(budget, 16) columns on the main thread and execute
  // their independent file serialization + atomic flushes in parallel.
  if (save_by_ground_column &&
      Save.SaveChunkIndex > 0 && budget >= 2 &&
      Save.SaveChunkCoords.size() - Save.SaveChunkIndex >= 2)
  {
    struct ParallelSaveItem
    {
      size_t index{0};
      glm::ivec3 coord{0};
      TerrainColumnSaveStamp stamp;
      UChunkStorageService::PreparedTerrainColumnSave prepared;
      std::error_code failure;
      bool ok{false};
    };
    const size_t max_batch = std::min<size_t>(
        std::max<size_t>(static_cast<size_t>(budget), 16),
        Save.SaveChunkCoords.size() - Save.SaveChunkIndex);
    std::vector<ParallelSaveItem> items;
    items.reserve(max_batch);
    auto &storage = world.GetChunkStorage();
    for (size_t k = 0; k < max_batch; ++k)
    {
      const size_t idx = Save.SaveChunkIndex + k;
      const glm::ivec3 coord = Save.SaveChunkCoords[idx];
      if (world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(
              coord))
      {
        break;
      }
      if (!IsTerrainChunkComplete(world.BlockWorld, coord,
                                  world.ProceduralTemplate.MaxHeight,
                                  kNoTerrainChunkSlice,
                                  world.ProceduralTemplate.MinHeight))
      {
        break;
      }
      ParallelSaveItem item;
      item.index = idx;
      item.coord = coord;
      item.stamp = TerrainColumnSaveStamp(world.BlockWorld.GetChunkManager(),
                                          coord, Save.MinY, Save.MaxY);
      if (!storage.PrepareTerrainColumnSave(
              coord, world.BlockWorld, FolderPath, *world.BlockRegistry,
              world.ProceduralTemplate.MaxHeight,
              world.ProceduralTemplate.MinHeight, item.prepared))
      {
        break;
      }
      items.push_back(std::move(item));
    }
    if (items.size() >= 2)
    {
      const bool verify_staged = !StagedSaveSource.empty();
      const size_t hw = std::max<size_t>(2, std::thread::hardware_concurrency());
      const size_t worker_count = std::min<size_t>(items.size(), std::min<size_t>(hw, 8));
      std::atomic<size_t> next_item{0};
      const auto run_worker = [&]()
      {
        for (;;)
        {
          const size_t i = next_item.fetch_add(1, std::memory_order_relaxed);
          if (i >= items.size())
            break;
          auto &it = items[i];
          it.ok = storage.WritePreparedTerrainColumn(it.prepared, FolderPath,
                                                     &it.failure, verify_staged);
        }
      };
      if (auto shared_pool = world.EnsureSharedCpuJobPool())
      {
        UJobThreadPool save_pool(shared_pool, JobPriority::ChunkGeneration,
                                 worker_count - 1, "SaveColumn");
        for (size_t w = 1; w < worker_count; ++w)
        {
          save_pool.Enqueue(run_worker);
        }
        run_worker();
        save_pool.WaitIdle();
      }
      else
      {
        run_worker();
      }
      for (auto &it : items)
      {
        if (!it.ok)
        {
          Save.SaveChunkIndex = it.index;
          SaveFailureCode = it.failure;
          FailSave(world, sink,
                   "Terrain save failed. Local edits remain in memory; retry saving before leaving.");
          return;
        }
        Save.WrittenColumns.insert_or_assign(it.coord, std::move(it.stamp));
        Save.WrittenColumnDurable[it.coord] = write_durable;
        Save.SaveChunkIndex = it.index + 1;
        ++saved;
      }
    }
  }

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
        if (const IUNativeQaHook *qa_hook = UNativeQaHookRegistry::GetHook();
            !complete && qa_hook && qa_hook->WantsIncompleteTerrainSaveDump())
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
          qa_hook->WriteIncompleteTerrainSaveDump(failed.dump(2), failed.dump());
        }
        FailSave(world, sink, complete
            ? "Terrain save failed. Local edits remain in memory; retry saving before leaving."
            : "Terrain is incomplete. Local edits and saved terrain were preserved; retry saving before leaving.");
        return;
      }
      Save.WrittenColumns.insert_or_assign(coord, std::move(stamp));
      Save.WrittenColumnDurable[coord] = write_durable;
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


void UWorldCooperativeSession::HandleInitSave(UWorld &world,
                                              IUProgressSink &sink)
{
  if (const auto blocked = world.GetSaveBlockingUnresolvedTerrainColumn())
  {
    if (!StagedSaveSource.empty())
    {
      FailSave(world, sink, "Some terrain in the current save could not be read.");
      return;
    }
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
               UWorldQuarantineService::FormatUnreadableColumnSaveError(*blocked));
      return;
    }
    if (!world.ProceduralTemplate.AsyncChunkIo && world.BlockRegistry)
    {
      if (world.Persistence)
        world.Persistence->TickAsyncChunkIo(world, 10, 6.0);
      if (world.Streaming && world.Streaming->GetStreamer())
        world.Streaming->GetStreamer()->RecordTerrainIngress(
            TerrainColumnRectangle{blocked->x, blocked->x, blocked->z, blocked->z});
      try
      {
        const auto producer = world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
            IsCooperativeDiskInputCurrent(world, *blocked, world.GetWorldFolderPath(), false, true)
                ? TerrainCreationProducerKind::Cooperative
                : TerrainCreationProducerKind::Unsupported,
            uint64_t{1});
        world.GetChunkStorage().LoadTerrainColumn(
            *blocked, world.BlockWorld, world.GetWorldFolderPath(),
            *world.BlockRegistry, world.ProceduralTemplate.MaxHeight,
            world.ProceduralTemplate.MinHeight);
      }
      catch (const std::bad_alloc &)
      {
        return;
      }
    }
    else if (world.Persistence)
    {
      world.Persistence->RequestAsyncTerrainColumnLoad(world, *blocked);
      world.Persistence->TickAsyncChunkIo(world, 10, 6.0);
    }
    Report(sink, "save_waiting_for_terrain", -1.f, "Saving world...");
    return;
  }
  if (world.Streaming)
  {
    world.Streaming->CancelChunkGeneration();
  }
  if (world.Persistence)
  {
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
    if (world.Streaming && world.Streaming->HasStreamer())
      world.Streaming->GetStreamer()->SetEnabled(false);
    ScanSaveChunkCoords(world);
    CurrentPhase = Phase::SaveChunks;
    Report(sink, "scan", 0.02f, "Collecting chunks...");
    CubatariumLogInfo("Save",
                      std::string("scan_save_chunks end count=") +
                          std::to_string(Save.SaveChunkCoords.size()) +
                          " unchanged_skipped=" +
                          std::to_string(Save.UnchangedSkippedCount));
  }
  else
  {
    CurrentPhase = Phase::DrainAsyncIo;
    Report(sink, "init", 0.f, "Preparing save...");
  }
}

void UWorldCooperativeSession::HandlePhaseSaveScan(UWorld &world,
                                                   IUProgressSink &sink)
{
  if (ResumeStreamingAfterSave && world.Streaming &&
      world.Streaming->ServeNextTerrainShoreSealForSave(world))
  {
    Report(sink, "scan", 0.01f, "Preparing shore barriers...");
    return;
  }
  CubatariumLogInfo("Save", "scan_save_chunks begin");
  ScanSaveChunkCoords(world);
  CurrentPhase = Phase::SaveChunks;
  Report(sink, "scan", 0.02f, "Collecting chunks...");
  CubatariumLogInfo("Save", std::string("scan_save_chunks end count=") +
                                std::to_string(Save.SaveChunkCoords.size()) +
                                " unchanged_skipped=" +
                                std::to_string(Save.UnchangedSkippedCount));
}

void UWorldCooperativeSession::HandlePhaseSaveMetadataUsers(
    UWorld &world, IUProgressSink &sink)
{
  world.SaveUsers(FolderPath + "/users.pending.json");
  world.SaveCreatures(FolderPath + "/creatures.pending.json");
  CurrentPhase = Phase::SaveMetadataCreatures;
  Report(sink, "save_metadata", -1.f, "Saving world metadata...");
}

void UWorldCooperativeSession::HandlePhaseSaveMetadataWorldData(
    UWorld &world, IUProgressSink &sink)
{
  world.SaveWorldData(FolderPath + "/world_data.json");
  CurrentPhase = Phase::SaveMetadataDiag;
  Report(sink, "save_metadata", -1.f, "Saving world metadata...");
}

void UWorldCooperativeSession::HandlePhaseSaveMetadataDiag(
    UWorld &world, IUProgressSink &sink)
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
      return;
    }
    CurrentPhase = Phase::Done;
    Active = false;
    Report(sink, "save_staged", -1.f, "Checking the relocated world...");
    return;
  }
  world.SaveMovementDiagnostics(FolderPath + "/movement_diagnostics.json");
  if (world.Persistence)
    world.Persistence->AcknowledgeSessionLightFlags(Save.LightFlagsRevision);
  auto &manager = world.BlockWorld.GetChunkManager();
  for (const auto &[ground, stamp] : Save.WrittenColumns)
  {
    if (stamp.Matches(manager))
    {
      AcknowledgeTerrainColumnEdits(manager, world.ModifiedChunks, ground,
                                    stamp, Save.MinY, Save.MaxY);
      if (world.Persistence)
      {
        const auto dur_it = Save.WrittenColumnDurable.find(ground);
        const bool durable =
            dur_it != Save.WrittenColumnDurable.end() && dur_it->second;
        world.Persistence->RecordPersistedColumnSave(
            ground, FolderPath, Save.MinY, Save.MaxY, Save.Catalog, stamp,
            durable);
      }
    }
    else
      world.ModifiedChunks.insert(
          {ground.x, FloorDiv(Save.MinY, CHUNK_SIZE), ground.z});
  }
  manager.ForEachTerrainDataColumn(
      [&](glm::ivec3 ground)
      {
        if (!UWorldQuarantineService::IsColumnQuarantined(world, ground) &&
            !Save.WrittenColumns.count(ground) &&
            IsSessionTerrainColumnSaveCandidate(world, ground, Save.MaxY,
                                                Save.MinY))
          world.ModifiedChunks.insert(
              {ground.x, FloorDiv(Save.MinY, CHUNK_SIZE), ground.z});
      });
  const bool pending_edits =
      UWorldQuarantineService::HasPendingNonQuarantinedEdits(
          world, world.ModifiedChunks);
  if (!ResumeStreamingAfterSave && pending_edits)
  {
    FailSave(world, sink,
             "New changes arrived while saving. Save again before leaving.");
    return;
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
}

void UWorldSaveOp::HandleInit(UWorldCooperativeSession &s, UWorld &world,
                              IUProgressSink &sink, int /*budget*/) const
{
  s.HandleInitSave(world, sink);
}

bool UWorldSaveOp::HandlePhase(UWorldCooperativeSession &s, UWorld &world,
                               IUProgressSink &sink, int budget,
                               WorldSaveRelocation *relocation) const
{
  using Phase = UWorldCooperativeSession::Phase;
  switch (s.CurrentPhase)
  {
  case Phase::DrainAsyncIo:
    s.HandlePhaseDrainAsyncIo(world, sink, budget);
    return true;
  case Phase::CopySaveSource:
  {
    if (!relocation || world.GetWorldFolderPath() != s.StagedSaveSource)
    {
      s.FailSave(world, sink, "The current save location changed while preparing the move.");
      return true;
    }
    s.Report(sink, "copy_save_source", -1.f, "Copying world files...");
    if (relocation->TickCopy(budget))
    {
      std::filesystem::create_directories(std::filesystem::path(s.FolderPath) / "chunks");
      s.ScanSaveChunkCoords(world);
      s.CurrentPhase = Phase::SaveChunks;
    }
    return true;
  }
  case Phase::ScanSaveChunks:
    s.HandlePhaseSaveScan(world, sink);
    return true;
  case Phase::SaveChunks:
    s.HandlePhaseSaveChunks(world, sink, budget);
    return true;
  case Phase::SaveMetadataMarker:
  {
    CubatariumLogInfo("Save", "save_metadata begin");
    if (!world.GetChunkStorage().WriteStorageMarker(s.FolderPath,
                                                   &s.SaveFailureCode))
    {
      s.FailSave(world, sink,
                 "Cannot save world metadata. Local changes remain in memory.");
      return true;
    }
    s.CurrentPhase = Phase::SaveMetadataUsers;
    s.Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    return true;
  }
  case Phase::SaveMetadataUsers:
    s.HandlePhaseSaveMetadataUsers(world, sink);
    return true;
  case Phase::SaveMetadataCreatures:
  {
    PublishOwnershipSave(s.FolderPath);
    s.CurrentPhase = Phase::SaveMetadataWorldData;
    s.Report(sink, "save_metadata", -1.f, "Saving world metadata...");
    return true;
  }
  case Phase::SaveMetadataWorldData:
    s.HandlePhaseSaveMetadataWorldData(world, sink);
    return true;
  case Phase::SaveMetadataDiag:
    s.HandlePhaseSaveMetadataDiag(world, sink);
    return true;
  default:
    return false;
  }
}

} // namespace cutum
