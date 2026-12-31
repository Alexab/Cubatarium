#include "World/Mesh/EditMeshRemeshPolicy.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace cutum
{

namespace
{
// Offset the section, never the signed block at the edge of the world.
// A face crosses a section only at local coordinate 0 or CHUNK_SIZE-1.
template<class Visit>
void VisitEditFaces(glm::ivec3 block, Visit visit, int boundary_depth = 1)
{
  const auto center = detail::EditWorldToChunk(block);
  const auto local = block - center * CHUNK_SIZE;
  const int depth = std::max(1, boundary_depth);
  for (int axis = 0; axis < 3; ++axis)
  {
    if (local[axis] < depth)
    {
      auto peer = center;
      peer[axis] -= 1;
      if (RepairChunkBlockOrigin(peer[axis])) visit(peer);
    }
    if (local[axis] >= CHUNK_SIZE - depth)
    {
      auto peer = center;
      peer[axis] += 1;
      if (RepairChunkBlockOrigin(peer[axis])) visit(peer);
    }
  }
}
}

std::unordered_set<glm::ivec3, detail::EditIVec3Hash>
CollectEditRemeshChunkCoords(const std::vector<glm::ivec3> &block_positions,
                             bool sync_neighbor_chunks, bool sync_light_ring)
{
  std::unordered_set<glm::ivec3, detail::EditIVec3Hash> chunk_coords;
  for (const glm::ivec3 &block_pos : block_positions)
  {
    const glm::ivec3 center = detail::EditWorldToChunk(block_pos);
    chunk_coords.insert(center);
    if (sync_neighbor_chunks || sync_light_ring)
      VisitEditFaces(block_pos, [&](glm::ivec3 peer) { chunk_coords.insert(peer); });
    if (sync_light_ring)
    {
      for (int dx = -1; dx <= 1; ++dx)
      {
        for (int dy = -1; dy <= 1; ++dy)
        {
          for (int dz = -1; dz <= 1; ++dz)
          {
            const auto peer = center + glm::ivec3(dx, dy, dz);
            if (RepairChunkBlockOrigin(peer)) chunk_coords.insert(peer);
          }
        }
      }
    }
  }
  return chunk_coords;
}

std::unordered_set<glm::ivec3, detail::EditIVec3Hash>
CollectEditBoundaryNeighborChunks(
    const std::vector<glm::ivec3> &block_positions)
{
  std::unordered_set<glm::ivec3, detail::EditIVec3Hash> out;
  for (const glm::ivec3 &block_pos : block_positions)
  {
    VisitEditFaces(block_pos, [&](glm::ivec3 peer) { out.insert(peer); }, 1);
  }
  return out;
}

std::unordered_set<glm::ivec3, detail::EditIVec3Hash>
CollectEditGeometryBoundaryNeighborChunks(
    const std::vector<glm::ivec3> &block_positions)
{
  std::unordered_set<glm::ivec3, detail::EditIVec3Hash> out;
  for (const glm::ivec3 &block_pos : block_positions)
  {
    VisitEditFaces(block_pos, [&](glm::ivec3 peer) { out.insert(peer); },
                   UChunk::kGeometryBoundaryDepth);
  }
  return out;
}

EditMeshRemeshDecision
EvaluateEditMeshRemesh(const EditMeshRemeshInput &input)
{
  EditMeshRemeshDecision out;
  if (input.BlockPositions.empty())
  {
    return out;
  }

  std::unordered_set<glm::ivec3, detail::EditIVec3Hash> center_chunks;
  for (const glm::ivec3 &block_pos : input.BlockPositions)
  {
    center_chunks.insert(detail::EditWorldToChunk(block_pos));
  }

  auto chunk_coords = CollectEditRemeshChunkCoords(
      input.BlockPositions, input.SyncNeighborChunks, input.SyncLightRing);
  if (input.GeometryBoundaryDepth2 && input.SyncNeighborChunks)
  {
    const auto depth2_peers =
        CollectEditGeometryBoundaryNeighborChunks(input.BlockPositions);
    chunk_coords.insert(depth2_peers.begin(), depth2_peers.end());
  }

  // PreferGpuStorePatch: always consider face-adjacent chunk coords for
  // Immediate (seam faces), even when the edit block is interior to a chunk.
  if (input.PreferGpuStorePatch && input.SyncNeighborChunks)
  {
    static const glm::ivec3 kFaceChunkOffsets[] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
        {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const glm::ivec3 &c : center_chunks)
    {
      for (const glm::ivec3 &o : kFaceChunkOffsets)
      {
        if (RepairChunkBlockOrigin(c + o)) chunk_coords.insert(c + o);
      }
    }
  }

  if (!input.HasRegistry)
  {
    out.DirtyChunks.assign(chunk_coords.begin(), chunk_coords.end());
    return out;
  }

  const bool full_sync_rebuild =
      !input.AsyncMeshing || !input.GreedyMeshing;
  const bool hybrid_async_edit =
      input.HasRegistry && input.AsyncMeshing && input.GreedyMeshing;
  const bool sync_any = input.SyncNeighborChunks || input.SyncLightRing;
  const int cap = (std::max)(0, input.ImmediateChunkCap);

  const glm::ivec3 focus =
      detail::EditWorldToChunk(input.BlockPositions.front());
  const auto boundary_neighbors =
      input.GeometryBoundaryDepth2
          ? CollectEditGeometryBoundaryNeighborChunks(input.BlockPositions)
          : CollectEditBoundaryNeighborChunks(input.BlockPositions);
  std::vector<glm::ivec3> ordered(chunk_coords.begin(), chunk_coords.end());
  std::sort(ordered.begin(), ordered.end(),
            [&](const glm::ivec3 &a, const glm::ivec3 &b)
            {
              const int da = std::max({std::abs(a.x - focus.x),
                                       std::abs(a.y - focus.y),
                                       std::abs(a.z - focus.z)});
              const int db = std::max({std::abs(b.x - focus.x),
                                       std::abs(b.y - focus.y),
                                       std::abs(b.z - focus.z)});
              if (da != db)
              {
                return da < db;
              }
              const bool ac = center_chunks.count(a) != 0;
              const bool bc = center_chunks.count(b) != 0;
              if (ac != bc)
              {
                return ac;
              }
              const bool as = boundary_neighbors.count(a) != 0;
              const bool bs = boundary_neighbors.count(b) != 0;
              if (as != bs)
              {
                return as;
              }
              if (a.x != b.x) return a.x < b.x;
              if (a.y != b.y) return a.y < b.y;
              return a.z < b.z;
            });

  int immediate_n = 0;
  for (const glm::ivec3 &chunk_coord : ordered)
  {
    bool want_immediate = false;
    if (full_sync_rebuild)
    {
      want_immediate = true;
    }
    else if (hybrid_async_edit)
    {
      if (input.PreferGpuStorePatch)
      {
        // Center + face-adjacent Immediate (seam faces); light-ring → Dirty.
        const bool center = center_chunks.count(chunk_coord) != 0;
        const bool face_adj =
            input.SyncNeighborChunks && !center &&
            [&]()
            {
              for (const glm::ivec3 &c : center_chunks)
              {
                const int dx = std::abs(chunk_coord.x - c.x);
                const int dy = std::abs(chunk_coord.y - c.y);
                const int dz = std::abs(chunk_coord.z - c.z);
                if (dx + dy + dz == 1)
                {
                  return true;
                }
              }
              return false;
            }();
        want_immediate = (center || face_adj) && immediate_n < cap;
      }
      else
      {
        want_immediate =
            center_chunks.count(chunk_coord) != 0 ||
            (sync_any && immediate_n < cap);
      }
    }
    if (want_immediate)
    {
      out.ImmediateChunks.push_back(chunk_coord);
      ++immediate_n;
    }
    else
    {
      out.DirtyChunks.push_back(chunk_coord);
    }
  }
  return out;
}

} // namespace cutum
