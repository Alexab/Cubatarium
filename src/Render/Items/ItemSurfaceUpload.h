#pragma once

#include "Items/ItemRenderAsset.h"
#include <limits>
#include <algorithm>

namespace cutum
{
// Counts are in float components and index elements. Each draw uses the
// original primitive's indices relative to its own vertex span.
struct ItemSurfaceUploadPlan
{
  size_t components{}, indices{};

  bool Add(size_t floats, size_t count, size_t maxBytes) noexcept
  {
    const auto maxFloats = maxBytes / sizeof(float);
    const auto maxIndices = maxBytes / sizeof(unsigned);
    if (floats % 8 || count > size_t(std::numeric_limits<int>::max()) ||
        components > maxFloats || floats > maxFloats - components ||
        indices > maxIndices || count > maxIndices - indices ||
        (components + floats) / 8 > std::numeric_limits<unsigned>::max())
      return false;
    components += floats;
    indices += count;
    return true;
  }
};

inline constexpr size_t ItemUploadChunkBytes = 1024 * 1024;

// Submit a contiguous stream with one reusable scratch allocation.
template<class T, class Upload>
class ItemUploadStream
{
public:
  ItemUploadStream(size_t count, Upload &upload)
      : Total(count * sizeof(T)), Submit(upload)
  {
    Data.reserve(std::min(count, ItemUploadChunkBytes / sizeof(T)));
  }

  bool Push(T value)
  {
    Data.push_back(value);
    return Data.size() < ItemUploadChunkBytes / sizeof(T) || Flush();
  }

  bool Flush()
  {
    if (Sent == Total && Total)
      return true;
    if (!Submit(Data, Sent, Total))
      return false;
    Sent += Data.size() * sizeof(T);
    Data.clear();
    return true;
  }

private:
  std::vector<T> Data;
  size_t Sent{}, Total;
  Upload &Submit;
};

template<class UploadVertices, class UploadIndices>
bool StageItemSurface(const ItemRenderAsset &asset, size_t maxBytes,
                      std::vector<size_t> &offsets,
                      UploadVertices uploadVertices, UploadIndices uploadIndices)
{
  ItemSurfaceUploadPlan plan;
  for (const auto &primitive : asset.Primitives)
  {
    if (!plan.Add(primitive.Vertices.size(), primitive.Indices.size(), maxBytes))
      return false;
    for (unsigned index : primitive.Indices)
      if (index >= primitive.Vertices.size() / 8)
        return false;
  }
  std::vector<size_t> positions;
  if (asset.Primitives.size() > positions.max_size() ||
      plan.components > std::vector<float>().max_size() ||
      plan.indices > std::vector<unsigned>().max_size())
    return false;
  positions.reserve(asset.Primitives.size());
  {
    ItemUploadStream<float, UploadVertices> vertices(plan.components, uploadVertices);
    for (const auto &p : asset.Primitives)
      for (float value : p.Vertices)
        if (!vertices.Push(value))
          return false;
    if (!vertices.Flush())
      return false;
  }
  {
    ItemUploadStream<unsigned, UploadIndices> indices(plan.indices, uploadIndices);
    unsigned base = 0;
    size_t indexBytes = 0;
    for (const auto &p : asset.Primitives)
    {
      positions.push_back(indexBytes);
      indexBytes += p.Indices.size() * sizeof(unsigned);
      for (unsigned index : p.Indices)
        if (!indices.Push(base + index))
          return false;
      base += static_cast<unsigned>(p.Vertices.size() / 8);
    }
    if (!indices.Flush())
      return false;
  }
  offsets.swap(positions);
  return true;
}
} // namespace cutum
