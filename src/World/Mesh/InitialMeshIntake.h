#pragma once
#include "World/Chunks/ChunkManager.h"
#include "World/Mesh/WorldMeshService.h"

namespace cutum
{
// The post-load pass visits each resident chunk once. Read the input
// after materialization, before invoking the first mesh callback.
struct InitialMeshIntake
{
  static size_t Enqueue(const UChunkManager &chunks, UWorldMeshService &mesh)
  {
    const auto count = chunks.GetResidentChunkCount();
    chunks.ForEachChunk([&mesh](const UChunk &chunk) { mesh.MarkDirty(chunk.GetCoord()); });
    return count;
  }
};
}
