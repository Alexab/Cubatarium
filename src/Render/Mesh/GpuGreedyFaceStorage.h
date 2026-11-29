#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"

namespace cutum
{
inline constexpr size_t kMaxExtractedFaceQuads = 6 * size_t{CHUNK_VOLUME};

struct GpuFaceExtractHeap
{
  bool supported{};
  size_t capacity{};
  size_t retained_quads{};
  size_t growth_peak{};
  size_t extraction_peak{};
};

struct GpuFaceMergeHeap
{
  bool supported{};
  size_t final_buckets{};
  size_t table_steady{};
  size_t table_rehash_peak{};
  size_t output_quads{};
  size_t additional_peak{};
};

struct GpuFaceLegacyHeap
{
  bool supported{};
  size_t mask_input{};
  size_t visibility_input{};
  size_t material_lookup{};
  size_t upload_staging_peak{};
  size_t desktop_mask_pipeline_peak{};
  size_t cpu_pipeline_with_merge_peak{};
  size_t snapshot_inline_bytes{sizeof(ChunkMeshSnapshot)};
  // The caller supplies snapshot heap owners and the pinned catalog separately.
};

inline GpuFaceExtractHeap GpuFaceExtractRequestedHeap(size_t faces, bool cpu)
{
  if (!StlSourceStorage::SupportedProfile() || faces > kMaxExtractedFaceQuads)
    return {};
  const auto request = [](size_t count)
  {
    StlSourceStorage storage;
    storage.Buffer(count, sizeof(GreedyQuad));
    return storage.bytes.requested;
  };
  size_t capacity = cpu ? kCpuInitialFaceQuadCapacity : 0;
  size_t peak = request(capacity);
  while (faces > capacity)
  {
    // _Calculate_growth with push-back of one new trivially movable quad.
    const size_t next = std::max(capacity + capacity / 2, capacity + 1);
    peak = std::max(peak, request(capacity) + request(next));
    capacity = next;
  }
  if (!cpu)
    return {true, capacity, request(capacity), peak, peak};
  StlSourceStorage visibility, material;
  visibility.Buffer(kGpuFaceVisibilityVolume, sizeof(uint32_t));
  material.Buffer(kGpuFaceMaterialWordCount, sizeof(uint32_t));
  const size_t prepare = request(kCpuInitialFaceQuadCapacity) +
                         material.bytes.requested;
  return {true, capacity, request(capacity), peak,
          visibility.bytes.requested + std::max(peak, prepare)};
}

inline GpuFaceMergeHeap GpuFaceMergeRequestedHeap(size_t faces, size_t distinct_planes)
{
  if (!StlSourceStorage::SupportedProfile() ||
      faces > kMaxExtractedFaceQuads || distinct_planes > faces)
    return {};
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using Node = std::_List_node<gpu_face_detail::PlaneMap::value_type, void *>;
  const auto table_storage = [](size_t nodes, size_t buckets, size_t old_buckets = 0)
  {
    StlSourceStorage storage;
    storage.Add(nodes * sizeof(Node));
    storage.Buffer(buckets, 2 * sizeof(void *));
    storage.Buffer(old_buckets, 2 * sizeof(void *));
    return storage.bytes.requested;
  };
  size_t buckets = 8;
  size_t rehash = table_storage(1, buckets);
  while (distinct_planes > buckets)
  {
    // _Desired_grow_bucket_count, then _Forced_rehash rounds to a power of two.
    const size_t next = buckets * (buckets < 512 ? 8 : 2);
    // The next plane node is allocated before rehash. Repeated keys update
    // their grid after find(), so they never enter emplace().
    rehash = std::max(rehash, table_storage(buckets + 2, next, buckets));
    buckets = next;
  }
  const size_t steady = table_storage(distinct_planes + 1, buckets);
  StlSourceStorage output;
  output.Buffer(faces, sizeof(GreedyQuad)); // exact reserve after all insertions
  return {true, buckets, steady, rehash, output.bytes.requested,
          std::max(rehash, steady + output.bytes.requested)};
#else
  return {};
#endif
}

inline GpuFaceLegacyHeap GpuFaceLegacyRequestedHeap(size_t faces, size_t distinct_planes)
{
  const auto decoded = GpuFaceExtractRequestedHeap(faces, false);
  const auto cpu = GpuFaceExtractRequestedHeap(faces, true);
  const auto merged = GpuFaceMergeRequestedHeap(faces, distinct_planes);
  if (!decoded.supported || !cpu.supported || !merged.supported)
    return {};
  StlSourceStorage mask, visibility, material;
  mask.Buffer(CHUNK_VOLUME, sizeof(uint32_t));
  visibility.Buffer(kGpuFaceVisibilityVolume, sizeof(uint32_t));
  material.Buffer(kGpuFaceMaterialWordCount, sizeof(uint32_t));
  const size_t upload = mask.bytes.requested + visibility.bytes.requested +
                        material.bytes.requested;
  // Desktop retires visibility after upload and masks before strict merge.
  const size_t desktop_peak =
      std::max({upload, mask.bytes.requested + decoded.extraction_peak,
                decoded.retained_quads + merged.additional_peak});
  return {true, mask.bytes.requested, visibility.bytes.requested,
          material.bytes.requested, upload, desktop_peak,
          std::max(cpu.extraction_peak, cpu.retained_quads + merged.additional_peak)};
}

// Fixed FaceMaskComputeSource recipe. During a define append, the accumulator
// can own old and new buffers while the string expression holds temporaries.
// During final assembly the version, visibility source and concatenation
// operands (and their old/new storage) also overlap. Charge eight buffers at
// the full source length plus MSVC string growth and its allocation mask.
inline NameStorageEnvelope GpuFaceMaskSourceRequestedHeap(size_t source_length)
{
  StlSourceStorage storage;
  if (!source_length || source_length > (SIZE_MAX - 32) / 2)
    return {0, false, source_length != 0};
  const size_t capacity = source_length * 2 + 32;
  for (int i = 0; i < 8; ++i)
    storage.Buffer(capacity, sizeof(char));
  return storage.bytes;
}
} // namespace cutum
