#pragma once

#include "Items/ItemRenderAsset.h"
#include <limits>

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
    std::vector<float> vertices;
    vertices.reserve(plan.components);
    for (const auto &p : asset.Primitives)
      vertices.insert(vertices.end(), p.Vertices.begin(), p.Vertices.end());
    if (!uploadVertices(vertices))
      return false;
  }
  // glBufferData has consumed the vertex data before index staging begins.
  {
    std::vector<unsigned> indices;
    indices.reserve(plan.indices);
    unsigned base = 0;
    for (const auto &p : asset.Primitives)
    {
      positions.push_back(indices.size() * sizeof(unsigned));
      for (unsigned index : p.Indices)
        indices.push_back(base + index);
      base += static_cast<unsigned>(p.Vertices.size() / 8);
    }
    if (!uploadIndices(indices))
      return false;
  }
  offsets.swap(positions);
  return true;
}
} // namespace cutum
