#include "World/Chunks/ChunkStreamer.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkLoadPriority.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/IO/TerrainSliceInstallDomain.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Math/GridMath.h"
#include "World/Physics/CollisionReadiness.h"
#include "World/Streaming/RequiredDataCoverage.h"
#include "World/Streaming/StreamerAmortizePolicy.h"
#include "World/Streaming/WorldColumnRequestId.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "World/Chunks/ChunkUnloadScheduler.h"

namespace cutum
{
namespace
{
bool IsStreamerUnloadTraceEnabled()
{
  const char *value = std::getenv("CUBA_STREAMER_UNLOAD_TRACE");
  return value && value[0] == '1';
}

void LogStreamerUnloadPhase(const char *phase, glm::ivec3 ground,
                            const std::string &details)
{
  const std::string message =
      std::string("phase=") + phase + " coord=(" +
      std::to_string(ground.x) + ",0," + std::to_string(ground.z) + ") " +
      details;
  CubatariumLogInfo("StreamerUnloadPhase", message);
}

// A cursor/deferred coordinate is only a scheduling hint. Another unload can
// retire its data before it is visited; saving that absence would cause
// persistence to classify the column as incomplete and delete its disk copy.
bool HasTerrainUnloadAuthority(const UBlockWorld &world, glm::ivec3 ground,
                               int min_cy, int max_cy)
{
  if (world.GetChunkManager().HasUnresolvedTerrainColumnRead(ground))
    return false;
  bool geometry = false;
  bool decoded_data = false;
  bool decoded_profile = true;
  for (int cy = min_cy; cy <= max_cy; ++cy)
  {
    const glm::ivec3 slice(ground.x, cy, ground.z);
    geometry |= world.GetChunkManager().HasChunk(slice);
    const bool decoded =
        world.GetChunkManager().HasDecodedTerrainSlice(slice);
    decoded_data |= decoded;
    decoded_profile &= decoded;
  }
  if (decoded_profile)
    return true;
  if (!geometry)
    return false;
  // One geometry holder is not completion authority for a partial disk load.
  // Scan before deciding: decoded AIR may occur above that holder, while
  // decoded non-AIR may occur below cy=0. Preserve both and local edits until
  // the ordinary column-completion contract permits saving them together.
  if (decoded_data)
    return IsTerrainChunkComplete(world, ground,
                                  (max_cy + 1) * CHUNK_SIZE - 1,
                                  kNoTerrainChunkSlice, min_cy * CHUNK_SIZE);
  // Legacy procedural-only partial columns retain their existing cleanup
  // contract. Replacing that contract requires explicit producer receipts.
  return true;
}

bool ChunkAabbIntersectsPlayer(glm::ivec3 chunkCoord, const glm::vec3 &eyePos,
                               const PlayerCapsule &cap)
{
  const float feetY = cap.feetY(eyePos);
  const float px0 = eyePos.x - cap.halfWidth;
  const float px1 = eyePos.x + cap.halfWidth;
  const float py0 = feetY;
  const float py1 = feetY + cap.height;
  const float pz0 = eyePos.z - cap.halfZ();
  const float pz1 = eyePos.z + cap.halfZ();

  const float cx0 = static_cast<float>(chunkCoord.x * CHUNK_SIZE) - 0.5f;
  const float cx1 = static_cast<float>((chunkCoord.x + 1) * CHUNK_SIZE) - 0.5f;
  const float cy0 = static_cast<float>(chunkCoord.y * CHUNK_SIZE) - 0.5f;
  const float cy1 = static_cast<float>((chunkCoord.y + 1) * CHUNK_SIZE) - 0.5f;
  const float cz0 = static_cast<float>(chunkCoord.z * CHUNK_SIZE) - 0.5f;
  const float cz1 = static_cast<float>((chunkCoord.z + 1) * CHUNK_SIZE) - 0.5f;

  return px0 <= cx1 && px1 >= cx0 && py0 <= cy1 && py1 >= cy0 && pz0 <= cz1 &&
         pz1 >= cz0;
}

} // namespace

void UChunkUnloadScheduler::NoteUnloadSaveCompleted(
    UChunkStreamer &streamer, glm::ivec3 ground)
{
  streamer.NoteUnloadSaveCompleted(ground);
}

void UChunkUnloadScheduler::UnloadDistantChunks(
    UChunkStreamer &streamer, glm::ivec3 centerChunk, glm::ivec3 feetBlockPos,
    const glm::vec3 &eyePos, const PlayerCapsule &cap)
{
  streamer.UnloadDistantChunks(centerChunk, feetBlockPos, eyePos, cap);
}

void UChunkUnloadScheduler::UnloadPass(
    UChunkStreamer &streamer, glm::ivec3 cameraBlockPos,
    const glm::vec3 &eyePos, const PlayerCapsule &cap)
{
  streamer.UnloadPass(cameraBlockPos, eyePos, cap);
}

void UChunkUnloadScheduler::DrainDeferredUnloadSaves(
    UChunkStreamer &streamer, glm::ivec3 feetBlockPos, const glm::vec3 &eyePos,
    const PlayerCapsule &cap, int max_ops)
{
  streamer.DrainDeferredUnloadSaves(feetBlockPos, eyePos, cap, max_ops);
}

void UChunkStreamer::NoteUnloadSaveCompleted(glm::ivec3 ground)
{
  const auto capacity = CompletedUnloadColumns.size();
  if (CompletedUnloadCount == capacity)
  {
    TraceChunkResidency("hint_full", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
    return;
  }
  ground.y = 0;
  for (size_t i = 0; i < CompletedUnloadCount; ++i)
    if (CompletedUnloadColumns[(CompletedUnloadHead + i) % capacity] == ground)
    {
      TraceChunkResidency("hint_duplicate", ground, ground, i, &World.GetChunkManager());
      return;
    }
  TraceChunkResidency("hint_push", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
  CompletedUnloadColumns[(CompletedUnloadHead + CompletedUnloadCount) % capacity] = ground;
  ++CompletedUnloadCount;
}

void UChunkStreamer::UnloadDistantChunks(glm::ivec3 /*centerChunk*/,
                                         glm::ivec3 feetBlockPos,
                                         const glm::vec3 &eyePos,
                                         const PlayerCapsule &cap)
{
  // ForEachChunk over resident set is O(chunks) — skip entirely when budget is 0
  // (was still scanning then breaking; CB wall_no_holes streamer≈100ms+).
  if (EffectiveUnloadOpsPerFrame <= 0)
  {
    return;
  }
  const int mode = URuntimeTuning::Get().UnloadAmortizeMode;
  if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
  {
    return;
  }
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  const int limit = KeepRenderDistance + UnloadMargin;
  const int minCy = FloorDiv(MinHeight, CHUNK_SIZE);
  const int maxCy = FloorDiv(MaxHeight, CHUNK_SIZE);
  const int player_cy_min =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(cap.feetY(eyePos)), 0))
          .y;
  const int player_cy_max =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(eyePos.y), 0)).y;
  const int keep_cy_min = std::max(minCy, player_cy_min - 1);
  const int keep_cy_max = std::min(maxCy, player_cy_max + 1);

  const bool use_cursor = UnloadModeUsesScanCursor(mode) || IsTerrainColumnAdmissionFull();
  const bool trace_unload = IsStreamerUnloadTraceEnabled();
  if (!use_cursor || UnloadColumnSnapshot.empty() ||
      UnloadScanCursor >= UnloadColumnSnapshot.size())
  {
    const auto snapshot_started = std::chrono::steady_clock::now();
    const UChunkManager &chunk_manager = World.GetChunkManager();
    UnloadColumnSnapshot.clear();
    UnloadColumnSnapshot.reserve(chunk_manager.GetResidentTerrainColumnCount());
    chunk_manager.ForEachTerrainDataColumn(
        [&](const glm::ivec3 &ground)
        { UnloadColumnSnapshot.push_back(ground); });
    std::sort(UnloadColumnSnapshot.begin(), UnloadColumnSnapshot.end(),
              [](const glm::ivec3 &a, const glm::ivec3 &b)
              {
                if (a.x != b.x)
                {
                  return a.x < b.x;
                }
                return a.z < b.z;
              });
    UnloadScanCursor = 0;
    if (trace_unload)
    {
      LogStreamerUnloadPhase(
          "snapshot_rebuild", glm::ivec3(0),
          "duration_ms=" +
              std::to_string(std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 snapshot_started)
                                 .count()) +
              " resident_chunks=" +
              std::to_string(chunk_manager.GetResidentChunkCount()) +
              " resident_columns=" +
              std::to_string(UnloadColumnSnapshot.size()));
    }
  }

  int unloadOps = 0;
  const int unload_limit = EffectiveUnloadOpsPerFrame;
  const size_t scan_budget =
      use_cursor ? static_cast<size_t>(kUnloadScanBudgetPerFrame)
                 : UnloadColumnSnapshot.size();
  size_t scanned = 0;
  std::unordered_set<glm::ivec3, IVec3Hash> savedColumns;

  auto try_unload_column = [&](const glm::ivec3 &ground, const char *path) -> bool
  {
    const auto candidate_started = std::chrono::steady_clock::now();
    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      return false;
    }
    const int dx = std::abs(ground.x - feetChunk.x);
    const int dz = std::abs(ground.z - feetChunk.z);
    if (std::max(dx, dz) <= limit || RequiredData.Contains(ground))
    {
      return true; // scanned ok, not a candidate
    }

    if (!HasTerrainUnloadAuthority(World, ground, minCy, maxCy))
      return true;

    bool keepColumn = false;
    for (int cy = keep_cy_min; cy <= keep_cy_max; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasChunk(slice))
      {
        continue;
      }
      if (ShouldKeepChunkLoaded(slice, feetBlockPos, eyePos, cap))
      {
        keepColumn = true;
        break;
      }
    }
    if (keepColumn)
    {
      return true;
    }
    ++LastFrameStats.unloadCandidatesThisFrame;

    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      if (UnloadModeDefersSave(mode) &&
          DeferredUnloadSaveSet.insert(ground).second)
      {
        DeferredUnloadSaves.push_back(ground);
      }
      return false;
    }

    if (OnUnloadColumn)
    {
      const auto unload_callback_started = std::chrono::steady_clock::now();
      TraceChunkResidency(path, ground, ground, CompletedUnloadCount, &World.GetChunkManager());
      const bool unload_allowed = OnUnloadColumn(ground, maxCy);
      const double unload_callback_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - unload_callback_started)
              .count();
      if (trace_unload)
      {
        LogStreamerUnloadPhase(
            unload_allowed ? "column_callback" : "column_callback_veto",
            ground, "duration_ms=" + std::to_string(unload_callback_ms) +
                        " candidate_preflight_ms=" +
                        std::to_string(std::chrono::duration<double,
                                                             std::milli>(
                                           unload_callback_started -
                                           candidate_started)
                                           .count()));
      }
      if (!unload_allowed)
      {
        ++LastFrameStats.unloadVetoesThisFrame;
        // Count a veto as the frame's bounded unload attempt. Otherwise the
        // scan keeps saving every active column without evicting any of them.
        ++unloadOps;
        return true;
      }
    }

    if (OnSaveChunk && savedColumns.insert(ground).second)
    {
      const auto save_callback_started = std::chrono::steady_clock::now();
      OnSaveChunk(ground);
      if (trace_unload)
      {
        LogStreamerUnloadPhase(
            "save_callback", ground,
            "duration_ms=" +
                std::to_string(std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() -
                                   save_callback_started)
                                   .count()));
      }
      ++LastFrameStats.savesThisFrame;
    }

    const auto remove_chunks_started = std::chrono::steady_clock::now();
    int removed_slices = 0;
    for (int cy = minCy; cy <= maxCy; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasLoadedTerrainSlice(slice))
      {
        continue;
      }
      World.GetChunkManager().RemoveChunk(slice);
      if (OnUnloadChunk && !OnUnloadColumn)
      {
        OnUnloadChunk(slice);
      }
      LastFrameStats.unloadedCoords.push_back(slice);
      ++LastFrameStats.unloadsThisFrame;
      ++removed_slices;
    }
    if (trace_unload)
    {
      LogStreamerUnloadPhase(
          "chunk_remove", ground,
          "duration_ms=" +
              std::to_string(std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 remove_chunks_started)
                                 .count()) +
              " removed_slices=" + std::to_string(removed_slices) +
              " max_cy=" + std::to_string(maxCy));
    }
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(ground);
    InvalidateTerrainCompleteCache(ground);
    DeferredUnloadSaveSet.erase(ground);
    ++unloadOps;
    return true;
  };

  // Spend at most one existing scan slot on a completed write. Alternate
  // with the cursor when a single attempt can consume the whole pass.
  glm::ivec3 revisited(0);
  bool used_hint = false;
  if (CompletedUnloadCount && scan_budget && unload_limit > 0 &&
      (!PreferOrdinaryUnload || (unload_limit > 1 && scan_budget > 1)))
  {
    revisited = CompletedUnloadColumns[CompletedUnloadHead];
    CompletedUnloadHead = (CompletedUnloadHead + 1) % CompletedUnloadColumns.size();
    --CompletedUnloadCount;
    ++scanned;
    used_hint = true;
    PreferOrdinaryUnload = true;
    TraceChunkResidency("hint_pop", revisited, revisited, CompletedUnloadCount, &World.GetChunkManager());
    if (!try_unload_column(revisited, "attempt_hint"))
      return;
  }
  while (unloadOps < unload_limit && scanned < scan_budget &&
         UnloadScanCursor < UnloadColumnSnapshot.size())
  {
    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      break;
    }
    const glm::ivec3 ground = UnloadColumnSnapshot[UnloadScanCursor++];
    ++scanned;
    if (used_hint && ground == revisited)
      continue;
    PreferOrdinaryUnload = false;
    if (!try_unload_column(ground, "attempt_cursor"))
    {
      break;
    }
  }
}

void UChunkStreamer::UnloadPass(glm::ivec3 cameraBlockPos, const glm::vec3 &eyePos,
                                const PlayerCapsule &cap)
{
  if (!Enabled)
  {
    return;
  }
  const glm::ivec3 feetBlockPos =
      WorldPosToBlock(glm::vec3(eyePos.x, cap.feetY(eyePos) + 0.01f, eyePos.z));
  const glm::ivec3 loadCenter =
      glm::ivec3(UChunkManager::WorldToChunk(feetBlockPos).x, 0,
                 UChunkManager::WorldToChunk(feetBlockPos).z);
  (void)cameraBlockPos;
  const int unload_mode = URuntimeTuning::Get().UnloadAmortizeMode;
  if ((MaxLoadOpsPerFrame > 2 || unload_mode >= kUnloadAmortizeUD || IsTerrainColumnAdmissionFull()) &&
      EffectiveUnloadOpsPerFrame > 0)
  {
    UnloadDistantChunks(loadCenter, feetBlockPos, eyePos, cap);
  }
}

void UChunkStreamer::DrainDeferredUnloadSaves(glm::ivec3 feetBlockPos,
                                               const glm::vec3 &eyePos,
                                               const PlayerCapsule &cap,
                                               int max_ops)
{
  if (max_ops <= 0 || DeferredUnloadSaves.empty())
  {
    return;
  }
  if (UFrameDeadline::Get().Exhausted())
  {
    return;
  }
  const int minCy = FloorDiv(MinHeight, CHUNK_SIZE);
  const int maxCy = FloorDiv(MaxHeight, CHUNK_SIZE);
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  const int limit = KeepRenderDistance + UnloadMargin;
  const int player_cy_min = UChunkManager::WorldToChunk(
                                glm::ivec3(0, static_cast<int>(cap.feetY(eyePos)), 0))
                                .y;
  const int player_cy_max =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(eyePos.y), 0))
          .y;
  const int keep_cy_min = std::max(minCy, player_cy_min - 1);
  const int keep_cy_max = std::min(maxCy, player_cy_max + 1);
  int ops = 0;
  while (ops < max_ops && !DeferredUnloadSaves.empty())
  {
    if (UFrameDeadline::Get().Exhausted())
    {
      break;
    }
    const glm::ivec3 ground = DeferredUnloadSaves.front();
    DeferredUnloadSaves.pop_front();
    DeferredUnloadSaveSet.erase(ground);
    ++LastFrameStats.unloadCandidatesThisFrame;

    if (RequiredData.Contains(ground) ||
        std::max(std::abs(ground.x - feetChunk.x),
                 std::abs(ground.z - feetChunk.z)) <= limit)
    {
      ++ops;
      continue;
    }
    if (!HasTerrainUnloadAuthority(World, ground, minCy, maxCy))
    {
      ++ops;
      continue;
    }

    bool keepColumn = false;
    for (int cy = keep_cy_min; cy <= keep_cy_max; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (World.GetChunkManager().HasChunk(slice) &&
          ShouldKeepChunkLoaded(slice, feetBlockPos, eyePos, cap))
      {
        keepColumn = true;
        break;
      }
    }
    if (keepColumn)
    {
      ++ops;
      continue;
    }

    if (OnUnloadColumn)
    {
      TraceChunkResidency("attempt_deferred", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
      if (!OnUnloadColumn(ground, maxCy))
      {
        ++LastFrameStats.unloadVetoesThisFrame;
        ++ops;
        continue;
      }
    }
    if (OnSaveChunk)
    {
      OnSaveChunk(ground);
      ++LastFrameStats.savesThisFrame;
    }
    for (int cy = minCy; cy <= maxCy; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasLoadedTerrainSlice(slice))
      {
        continue;
      }
      World.GetChunkManager().RemoveChunk(slice);
      if (OnUnloadChunk && !OnUnloadColumn)
      {
        OnUnloadChunk(slice);
      }
      LastFrameStats.unloadedCoords.push_back(slice);
      ++LastFrameStats.unloadsThisFrame;
    }
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(ground);
    InvalidateTerrainCompleteCache(ground);
    ++ops;
  }
}


} // namespace cutum
