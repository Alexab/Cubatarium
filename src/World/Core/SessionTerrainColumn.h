#pragma once

#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/World.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/ColumnEmergeState.h"

namespace cutum
{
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
  // slices. An active owner, mixed generation or read fault still needs the
  // regular save checks. Relocation copies the source before applying edits.
  const auto &chunks = blocks.GetChunkManager();
  const auto &folder = world.GetWorldFolderPath();
  if (folder.empty() || max_y < min_y ||
      world.GetColumnEmergeState(column) != ColumnEmergeState::Empty ||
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
  return false;
}
} // namespace cutum
