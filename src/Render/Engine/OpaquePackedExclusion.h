#ifndef OPAQUE_PACKED_EXCLUSION_H
#define OPAQUE_PACKED_EXCLUSION_H

#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/PackedDrawRange.h"
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

inline bool HasExecutableMdiBatchInPass(const GreedyGpuPassCache &pass,
                                        const glm::ivec3 &coord)
{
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
  if (packed_opaque_refs.empty())
  {
    return out;
  }
  out.DrawRefs.reserve(packed_opaque_refs.size());
  for (const GpuPackedChunkRef &pref : packed_opaque_refs)
  {
    if (!InPackedDrawRange(pref.chunkCoord, cam_chunk, packed_radius))
    {
      continue;
    }
    if (HasExecutableOpaqueMdiBatch(opaque_pass, cutout_pass, pref.chunkCoord))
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
    if (HasExecutableOpaqueMdiBatch(opaque_pass, cutout_pass, pref.chunkCoord))
    {
      ++out.DualBackendSameCoordCount;
    }
  }
  return out;
}

} // namespace cutum

#endif
