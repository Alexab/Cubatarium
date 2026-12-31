#ifndef OPAQUE_PACKED_EXCLUSION_H
#define OPAQUE_PACKED_EXCLUSION_H

#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/PackedDrawRange.h"
#include <glm/glm.hpp>
#include <unordered_set>
#include <vector>

namespace cutum
{

inline bool HasExecutableMdiBatchInPass(const GreedyGpuPassCache &pass,
                                        const glm::ivec3 &coord)
{
  if (pass.IsExecutableCoordIndexFresh())
  {
    if (pass.poolVbo != 0 && pass.poolEbo != 0 &&
        pass.ExecutablePooledCoords.count(coord) > 0)
    {
      return true;
    }
    return pass.ExecutableStandaloneCoords.count(coord) > 0;
  }
  for (const GreedyGpuBatch &gpu : pass.batches)
  {
    if (gpu.chunkCoord != coord || gpu.indexCountGl <= 0)
    {
      continue;
    }
    if (gpu.pooled && pass.poolVbo != 0 && pass.poolEbo != 0)
    {
      return true;
    }
    if (!gpu.pooled && gpu.vbo != 0 && gpu.ebo != 0)
    {
      return true;
    }
  }
  return false;
}

inline bool HasExecutableOpaqueMdiBatch(const GreedyGpuPassCache &opaque_pass,
                                        const GreedyGpuPassCache &cutout_pass,
                                        const glm::ivec3 &coord)
{
  return HasExecutableMdiBatchInPass(opaque_pass, coord) ||
         HasExecutableMdiBatchInPass(cutout_pass, coord);
}

struct PackedOpaqueExclusionResult
{
  std::vector<GpuPackedChunkRef> DrawRefs;
  uint64_t WithoutMdiResidentCount{0};
  uint64_t DualBackendSameCoordCount{0};
};

namespace detail
{

inline void CollectExecutableMdiCoords(
    const GreedyGpuPassCache &pass,
    std::unordered_set<glm::ivec3, IVec3Hash> &out)
{
  const bool pool_ready = pass.poolVbo != 0 && pass.poolEbo != 0;
  for (const GreedyGpuBatch &gpu : pass.batches)
  {
    if (gpu.indexCountGl <= 0)
    {
      continue;
    }
    if ((gpu.pooled && pool_ready) ||
        (!gpu.pooled && gpu.vbo != 0 && gpu.ebo != 0))
    {
      out.insert(gpu.chunkCoord);
    }
  }
}

} // namespace detail

/// Filters packed GPU opaque fallback chunk refs into a reusable output buffer
/// so chunks already owned by an executable MDI opaque or cutout batch are
/// excluded in O(P) time (no dual-draw), while chunks lacking executable MDI
/// residency retain their packed fallback (no holes).
inline void FilterPackedOpaqueFallbackInto(
    PackedOpaqueExclusionResult &out,
    const std::vector<GpuPackedChunkRef> &packed_opaque_refs,
    const GreedyGpuPassCache &opaque_pass,
    const GreedyGpuPassCache &cutout_pass, const glm::ivec3 &cam_chunk,
    int packed_radius, bool mdi_active_with_opaque_draw)
{
  out.DrawRefs.clear();
  out.WithoutMdiResidentCount = 0;
  out.DualBackendSameCoordCount = 0;
  if (packed_opaque_refs.empty())
  {
    return;
  }

  const bool both_indexed = opaque_pass.IsExecutableCoordIndexFresh() &&
                            cutout_pass.IsExecutableCoordIndexFresh();
  std::unordered_set<glm::ivec3, IVec3Hash> fallback_coords;
  const bool use_temp_index = !both_indexed && packed_opaque_refs.size() > 8;
  if (use_temp_index)
  {
    fallback_coords.reserve(opaque_pass.batches.size() +
                            cutout_pass.batches.size());
    detail::CollectExecutableMdiCoords(opaque_pass, fallback_coords);
    detail::CollectExecutableMdiCoords(cutout_pass, fallback_coords);
  }
  const auto has_mdi = [&](const glm::ivec3 &coord) -> bool
  {
    if (use_temp_index)
    {
      return fallback_coords.count(coord) > 0;
    }
    return HasExecutableOpaqueMdiBatch(opaque_pass, cutout_pass, coord);
  };

  if (out.DrawRefs.capacity() < packed_opaque_refs.size())
  {
    out.DrawRefs.reserve(packed_opaque_refs.size());
  }
  for (const GpuPackedChunkRef &pref : packed_opaque_refs)
  {
    if (!InPackedDrawRange(pref.chunkCoord, cam_chunk, packed_radius))
    {
      continue;
    }
    if (has_mdi(pref.chunkCoord))
    {
      continue;
    }
    out.DrawRefs.push_back(pref);
    if (mdi_active_with_opaque_draw)
    {
      ++out.WithoutMdiResidentCount;
    }
  }
  for (const GpuPackedChunkRef &pref : out.DrawRefs)
  {
    if (has_mdi(pref.chunkCoord))
    {
      ++out.DualBackendSameCoordCount;
    }
  }
}

/// Filters packed GPU opaque fallback chunk refs so chunks already owned by an
/// executable MDI opaque or cutout batch are excluded (no dual-draw), while
/// chunks lacking executable MDI residency retain their packed fallback (no holes).
inline PackedOpaqueExclusionResult FilterPackedOpaqueFallback(
    const std::vector<GpuPackedChunkRef> &packed_opaque_refs,
    const GreedyGpuPassCache &opaque_pass,
    const GreedyGpuPassCache &cutout_pass, const glm::ivec3 &cam_chunk,
    int packed_radius, bool mdi_active_with_opaque_draw)
{
  PackedOpaqueExclusionResult out;
  FilterPackedOpaqueFallbackInto(out, packed_opaque_refs, opaque_pass,
                                 cutout_pass, cam_chunk, packed_radius,
                                 mdi_active_with_opaque_draw);
  return out;
}

} // namespace cutum

#endif
