#pragma once

#include "Blocks/BlockRegistry.h"
#include "World/Chunks/ChunkBuffer.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/World.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/ColumnEmergeState.h"
#include <fstream>

namespace cutum
{
// The view can still request an unload between cooperative save ticks. Keep
// the resident columns and the single writer guarantee from BeginSave until
// completion, failure or cancellation. Already admitted jobs still drain.
inline bool SessionOwnsTerrainWrites(const UWorldCooperativeSession *session) noexcept
{
  return session && session->Active && session->Kind == WorldCoopKind::Save;
}

// A light request may mark a partially read column Lighting just before
// streaming is quiesced. Do not trust the visual state or infer AIR. Verify
// every file, including the missing resident slices, without touching live
// geometry or lighting. The current binary format carries its own fluid data.
inline bool SessionLightingSubsetMatchesDisk(const UWorld &world,
                                              glm::ivec3 column,
                                              int base, int disk_top)
{
  const auto &storage = world.GetChunkStorage();
  const auto &folder = world.GetWorldFolderPath();
  const auto &chunks = world.GetBlockWorld().GetChunkManager();
  if (storage.IsColumnSavePending(column) ||
      storage.HasPendingColumnCommit(folder, column))
    return false;

  UBlockRegistry registry(nullptr); // No legacy liquid inference for v4.
  for (int cy = base; cy <= disk_top; ++cy)
  {
    const glm::ivec3 key(column.x, cy, column.z);
    const auto format = ChunkDiskFormat::Binary;
    std::ifstream file(storage.ChunkFilePath(folder, key, format), std::ios::binary);
    const auto bytes = UChunkStorageService::ReadBinaryChunkBytes(file);
    if (bytes.size() < 5 || bytes[4] != UBinaryChunkSerializer::kVersion)
      return false;
    const auto decoded = storage.DeserializeChunk(bytes, key, format, registry);
    if (!decoded.HasDecodedTerrainFrame(key))
      return false;
    if (!chunks.HasLoadedTerrainSlice(key))
      continue;

    const auto *chunk = chunks.GetChunk(key);
    if (!chunk)
    {
      if (!decoded.GetDecodedAirSlice(key))
        return false;
      continue;
    }
    const auto origin = key * CHUNK_SIZE;
    for (int i = 0; i < CHUNK_VOLUME; ++i)
    {
      const auto pos = origin + glm::ivec3(i % CHUNK_SIZE, i / CHUNK_SIZE % CHUNK_SIZE,
                                          i / (CHUNK_SIZE * CHUNK_SIZE));
      if (decoded.GetBlock(pos) != chunk->GetData()[i] ||
          decoded.GetFluidPacked(pos) != chunk->GetFluidData()[i])
        return false;
    }
  }
  return true;
}

// Automatic session enumeration only. ModifiedChunks is always included
// separately, even for an interrupted read or a column without a base.
inline bool IsSessionTerrainColumnSaveCandidate(const UWorld &world,
                                                glm::ivec3 column,
                                                int max_y, int min_y)
{
  const auto &blocks = world.GetBlockWorld();
  if (!IsTerrainColumnSaveCandidate(blocks, column, max_y, min_y))
    return false;

  // Quiescing the streamer can cancel the remaining reads of a disk column.
  // Leave its existing files intact only for a strict subset of decoded
  // slices. Other active owners, mixed generation or read faults still need the
  // regular save checks. Relocation copies the source before applying edits.
  const auto &chunks = blocks.GetChunkManager();
  const auto &folder = world.GetWorldFolderPath();
  const auto state = world.GetColumnEmergeState(column);
  if (folder.empty() || max_y < min_y ||
      (state != ColumnEmergeState::Empty && state != ColumnEmergeState::Lighting) ||
      chunks.HasUnresolvedTerrainColumnRead(column))
    return true;

  const int base = FloorDiv(min_y, CHUNK_SIZE);
  const int top = FloorDiv(max_y, CHUNK_SIZE);
  int highest = kNoTerrainChunkSlice;
  int loaded = 0;
  for (int cy = base; cy <= top; ++cy)
  {
    const glm::ivec3 slice(column.x, cy, column.z);
    if (!chunks.HasLoadedTerrainSlice(slice))
      continue;
    if (!chunks.HasDecodedTerrainSlice(slice))
      return true;
    ++loaded;
    highest = cy;
  }
  if (!loaded || loaded == top - base + 1)
    return true;

  const auto &storage = world.GetChunkStorage();
  const int disk_top = storage.GetHighestChunkSliceOnDisk(folder, column);
  if (disk_top < highest || disk_top > top || loaded >= disk_top - base + 1)
    return true;
  for (int cy = base; cy <= disk_top; ++cy)
    if (storage.IsChunkSliceAbsentOnDisk(folder, {column.x, cy, column.z}))
      return true;
  return state == ColumnEmergeState::Lighting &&
         !SessionLightingSubsetMatchesDisk(world, column, base, disk_top);
}
} // namespace cutum
