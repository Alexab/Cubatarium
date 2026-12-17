#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "Render/Mesh/GpuMeshSlotAllocator.h"

namespace cutum
{
namespace packed_kick_detail
{
inline constexpr size_t kBlockWordCount = (CHUNK_VOLUME + 1) / 2;
inline constexpr size_t kLightWordCount = (kGpuLightPadVolume + 3) / 4;
}

struct GpuPackedKickHeap
{
  bool supported{};
  size_t scratch_retained{};
  size_t ticket_palette{};
  size_t palette_indices{};
  size_t palette_stage_peak{};
  size_t visibility_lut{};
  size_t additional_peak{};
  size_t scratch_and_kick_peak{};
};

// One Kick on a successfully initialized pipeline. The caller already owns
// its capture, catalog, staging slot and previous draw. Other tickets, the
// GL stores and the allocator's slot metadata have separate owners.
inline GpuPackedKickHeap GpuPackedKickRequestedHeap(size_t nonair_types) noexcept
{
  if (!StlSourceStorage::SupportedProfile() || nonair_types >= kGpuBlockTypePaletteCapacity)
    return {};
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using PaletteNode = std::_List_node<std::pair<const BlockId, uint16_t>, void *>;
  static_assert(sizeof(PaletteNode) < std::_Big_allocation_threshold);

  StlSourceStorage scratch, palette, indices, lut;
  scratch.Buffer(UGpuMeshSlotAllocator::kMaxQuadsPerSlot, sizeof(PackedQuad));
  scratch.Buffer(UGpuMeshSlotAllocator::kMaxQuadsPerSlot, sizeof(PackedQuad));
  scratch.Buffer(kGpuFaceVisibilityVolume, sizeof(uint32_t));
  scratch.Buffer(packed_kick_detail::kBlockWordCount, sizeof(uint32_t));
  scratch.Buffer(packed_kick_detail::kLightWordCount, sizeof(uint32_t));
  palette.Buffer(kGpuBlockTypePaletteCapacity, sizeof(BlockId));
  indices.Buffer(CHUNK_VOLUME, sizeof(uint16_t));
  lut.Buffer(kGpuFaceMaterialWordCount, sizeof(uint32_t));

  const auto hash = [](size_t nodes, size_t buckets, size_t prior_buckets = 0)
  {
    StlSourceStorage storage;
    storage.Add(nodes * sizeof(PaletteNode));
    storage.Buffer(buckets, 2 * sizeof(void *));
    storage.Buffer(prior_buckets, 2 * sizeof(void *));
    return storage.bytes.requested;
  };
  // The source reserves 64, taking the default eight buckets to 64.
  // Before a successful insertion the existing nodes and sentinel remain.
  size_t buckets = 64;
  size_t rehash = hash(1, buckets, 8);
  while (nonair_types > buckets)
  {
    const auto next = buckets * (buckets < 512 ? 8 : 2);
    rehash = std::max(rehash, hash(buckets + 2, next, buckets));
    buckets = next;
  }
  const auto palette_stage = palette.bytes.requested +
      std::max(rehash, hash(nonair_types + 1, buckets) + indices.bytes.requested);
  const auto visibility_stage = palette.bytes.requested + indices.bytes.requested + lut.bytes.requested;
  const auto peak = std::max(palette_stage, visibility_stage);
  return {true, scratch.bytes.requested, palette.bytes.requested, indices.bytes.requested,
          palette_stage, lut.bytes.requested, peak, scratch.bytes.requested + peak};
#else
  return {};
#endif
}
} // namespace cutum
