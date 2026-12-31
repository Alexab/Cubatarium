#pragma once

#include "World/Core/BlockWorld.h"
#include "World/Mesh/WorldMeshService.h"
#include <algorithm>
#include <cstdlib>

namespace cutum
{
// The repair queue can be pinned to a drawable predecessor, or retained
// after its replacement arrives. Sample the live resident set, independently
// of the repair query's per-frame memo. Publication can occur between samples.
inline bool HasNearMeshGap(const UWorldMeshService &mesh,
                           const UBlockWorld &world, glm::ivec3 focus,
                           bool missing_underfeet, glm::ivec3 &witness)
{
  witness = focus;
  if (missing_underfeet)
    return true;

  // The focus comes from WorldToChunk(block), so offsets of two sections
  // fit even at the ends of the block coordinate range. The camera may
  // actually be in section y=0. Always use its three-slice band (75 lookups
  // at most), never the repair query's y=0 whole-column convention.
  const auto &chunks = world.GetChunkManager();
  for (int ring = 0; ring <= 2; ++ring)
    for (int dy : {0, -1, 1})
      for (int dz = -ring; dz <= ring; ++dz)
        for (int dx = -ring; dx <= ring; ++dx)
        {
          if (std::max(std::abs(dx), std::abs(dz)) != ring)
            continue;
          const auto coord = focus + glm::ivec3(dx, dy, dz);
          const UChunk *chunk = chunks.GetChunk(coord);
          if (chunk && !chunk->IsAirOnly() &&
              !mesh.HasMeshSatisfyingColumnReady(coord))
          {
            witness = coord;
            return true;
          }
        }
  return false;
}
} // namespace cutum
