#include "Render/Pipeline/GreedyTransparentSort.h"

#include "Blocks/BlockRegistry.h"
#include "Blocks/BlockCatalogQueries.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

namespace cutum
{

uint64_t GreedyTransparentSortRevision(const glm::vec3 &cameraPos)
{
  const int qx = static_cast<int>(std::floor(cameraPos.x * 4.0f));
  const int qy = static_cast<int>(std::floor(cameraPos.y * 4.0f));
  const int qz = static_cast<int>(std::floor(cameraPos.z * 4.0f));
  return (static_cast<uint64_t>(static_cast<uint32_t>(qx)) << 42) ^
         (static_cast<uint64_t>(static_cast<uint32_t>(qy)) << 21) ^
         static_cast<uint64_t>(static_cast<uint32_t>(qz));
}

/// View distance via AABB center (cullSphere-compatible key for GPU sort).
float GreedyBatchViewDistance(const GreedyMeshBatch &batch,
                              const glm::vec3 &cameraPos)
{
  if (batch.vertices.empty())
  {
    return 0.0f;
  }
  // Fast path: average of first/last vertex approximates AABB center well
  // enough for back-to-front order (quarter-block distance bands).
  const GreedyMeshVertex &a = batch.vertices.front();
  const GreedyMeshVertex &b = batch.vertices.back();
  const glm::vec3 center(0.5f * (a.px + b.px), 0.5f * (a.py + b.py),
                         0.5f * (a.pz + b.pz));
  return glm::length(center - cameraPos);
}

int TransparentBatchLayer(BlockRenderStyle Style)
{
  switch (Style)
  {
  case BlockRenderStyle::Fluid:
    return 0;
  case BlockRenderStyle::Cross:
    return 2;
  default:
    return 1;
  }
}

namespace
{
struct SortKey
{
  float dist;
  int layer;
  BlockId id;
  size_t index;
};

// A pairwise epsilon is not transitive. Assign a band to each batch
// independently so material priority cannot reverse a chain of distances.
auto SortOrder(const SortKey &key)
{
  const float distance = std::isfinite(key.dist) ? key.dist : -1.0f;
  return std::make_tuple(-std::floor(distance * 4.0f), key.layer, key.id,
                         -distance);
}
} // namespace

void SortTransparentGreedyBatches(std::vector<GreedyMeshBatch> &batches,
                                  const glm::vec3 &cameraPos,
                                  const UBlockRegistry &registry)
{
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  std::vector<SortKey> keys;
  keys.reserve(batches.size());
  for (size_t i = 0; i < batches.size(); ++i)
  {
    const GreedyMeshBatch &batch = batches[i];
    keys.push_back(
        SortKey{GreedyBatchViewDistance(batch, cameraPos),
                TransparentBatchLayer(CatalogGetRenderStyle(catalog.get(), batch.blockId)),
                batch.blockId, i});
  }
  std::sort(keys.begin(), keys.end(), [](const SortKey &a, const SortKey &b)
  {
    const auto left = SortOrder(a);
    const auto right = SortOrder(b);
    return left != right ? left < right : a.index < b.index;
  });
  std::vector<GreedyMeshBatch> ordered;
  ordered.reserve(batches.size());
  for (const SortKey &k : keys)
  {
    ordered.push_back(std::move(batches[k.index]));
  }
  batches = std::move(ordered);
}

void SortTransparentGreedyBatches(
    std::vector<GreedyBatchRef> &refs,
    const UChunkMeshCache &cache, const glm::vec3 &cameraPos,
    const BlockDefinitionCatalog *catalog)
{
  // P1a: CPU sort on hot path. GPU bitonic+SubData (TryGpuSort*) stays compiled
  // for future D-TRANSP-GPU zero-readback reorder; do not call here.
  std::vector<SortKey> keys;
  keys.reserve(refs.size());
  for (size_t i = 0; i < refs.size(); ++i)
  {
    const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(refs[i]);
    if (!batch)
    {
      keys.push_back(SortKey{-1.0f, 99, 0, i});
      continue;
    }
    keys.push_back(SortKey{
        GreedyBatchViewDistance(*batch, cameraPos),
        TransparentBatchLayer(CatalogGetRenderStyle(catalog, batch->blockId)),
        batch->blockId, i});
  }
  std::sort(keys.begin(), keys.end(), [&refs](const SortKey &a, const SortKey &b)
  {
    const auto left = SortOrder(a);
    const auto right = SortOrder(b);
    if (left != right)
      return left < right;
    // Publication order can differ between worker completions.
    const auto &x = refs[a.index];
    const auto &y = refs[b.index];
    return std::tie(x.chunkCoord.x, x.chunkCoord.y, x.chunkCoord.z, x.batchIndex) <
           std::tie(y.chunkCoord.x, y.chunkCoord.y, y.chunkCoord.z, y.batchIndex);
  });
  std::vector<GreedyBatchRef> ordered;
  ordered.reserve(refs.size());
  for (const SortKey &k : keys)
  {
    ordered.push_back(refs[k.index]);
  }
  refs = std::move(ordered);
}

} // namespace cutum
