#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/GreedyFaceBatchBuilder.h"
#include "Render/Mesh/GpuGreedyFaceStorage.h"

namespace cutum
{
struct GreedyFaceBatchHeap
{
  bool supported{};
  size_t buckets{};
  size_t metadata_steady{};
  size_t metadata_rehash_peak{};
  size_t geometry_upper{};
  size_t output_array{};
  size_t additional_peak{};
};

// Fresh per-call material table and two exact stream reservations per key.
// Caller-owned quads, old output storage/capacity and any previous published
// geometry are separate owners. This is a source domain, not an admission cap.
inline GreedyFaceBatchHeap GreedyFaceBatchRequestedHeap(
    size_t faces, size_t materials, size_t double_sided_faces = 0) noexcept
{
  if (!StlSourceStorage::SupportedProfile() || faces > kMaxExtractedFaceQuads ||
      materials > faces || double_sided_faces > faces || (!materials && faces))
    return {};
  if (!faces)
    return {true};
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using Node = std::_List_node<face_batch_detail::Materials::value_type, void *>;
  static_assert(sizeof(Node) < std::_Big_allocation_threshold);
  const auto metadata = [](size_t nodes, size_t buckets, size_t old_buckets = 0)
  {
    StlSourceStorage storage;
    storage.Add(nodes * sizeof(Node));
    storage.Buffer(buckets, 2 * sizeof(void *));
    storage.Buffer(old_buckets, 2 * sizeof(void *));
    return storage.bytes.requested;
  };
  size_t buckets = 8, rehash = metadata(1, buckets);
  while (materials > buckets)
  {
    const auto next = buckets * (buckets < 512 ? 8 : 2);
    rehash = std::max(rehash, metadata(buckets + 2, next, buckets));
    buckets = next;
  }
  const auto steady = metadata(materials + 1, buckets);
  const size_t vertex_bytes = faces * 4 * sizeof(GreedyMeshVertex);
  const size_t index_bytes = (faces + double_sided_faces) * 6 * sizeof(uint32_t);
  // A material's two exact reservations may each cross the aligned-allocation
  // threshold. The total payload bounds how many such requests can occur.
  const size_t aligned_vertices = std::min(materials, vertex_bytes / std::_Big_allocation_threshold);
  const size_t aligned_indices = std::min(materials, index_bytes / std::_Big_allocation_threshold);
  const auto geometry = vertex_bytes + index_bytes +
      (aligned_vertices + aligned_indices) * std::_Non_user_size;
  StlSourceStorage output;
  output.Buffer(materials, sizeof(GreedyMeshBatch));
  return {true, buckets, steady, rehash, geometry, output.bytes.requested,
          std::max(rehash, steady + geometry + output.bytes.requested)};
#else
  return {};
#endif
}
} // namespace cutum
