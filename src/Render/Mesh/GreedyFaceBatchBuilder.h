#pragma once

#include "Blocks/BlockRegistry.h"
#include "Blocks/BlockCatalogQueries.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/MeshLightSampling.h"
#include <type_traits>
#include <unordered_map>

namespace cutum
{
namespace face_batch_detail
{
struct Material
{
  size_t faces{};
  size_t indices{};
  GreedyMeshBatch geometry;
};
using Materials = std::unordered_map<BlockId, Material>;
} // namespace face_batch_detail

// Extract/decode/strict-merge callers own the input quads throughout this
// operation. Count first so each material allocates its exact two streams.
// The output is replaced only after the last potentially throwing allocation.
inline bool BuildGreedyFaceBatches(const std::vector<GreedyQuad> &quads,
                                  UBlockRegistry &registry, glm::ivec3 coord,
                                  std::vector<GreedyMeshBatch> &output,
                                  const BlockDefinitionCatalog *catalog = nullptr)
{
  if (quads.empty())
  {
    output.clear();
    return false;
  }
  face_batch_detail::Materials materials;
  for (const auto &quad : quads)
  {
    auto &material = materials.try_emplace(quad.Id).first->second;
    ++material.faces;
    material.indices += quad.FluidPacked && quad.axis == 1 ? 12 : 6;
  }
  for (auto &[id, material] : materials)
  {
    auto &batch = material.geometry;
    batch.blockId = id;
    batch.Transparent = catalog ? CatalogIsTransparent(catalog, id) : registry.IsTransparent(id);
    batch.AlphaCutout = (catalog ? CatalogGetRenderStyle(catalog, id) : registry.GetRenderStyle(id)) ==
                        BlockRenderStyle::Cutout;
    batch.vertices.reserve(4 * material.faces);
    batch.indices.reserve(material.indices);
  }
  for (const auto &quad : quads)
  {
    auto &batch = materials.find(quad.Id)->second.geometry;
    const auto first_vertex = batch.vertices.size();
    AppendGreedyQuad(quad, coord, batch.vertices, batch.indices);
    for (size_t i = first_vertex; i < batch.vertices.size(); ++i)
      ApplyVertexLight(batch.vertices[i], quad.LightPacked);
  }
  static_assert(std::is_nothrow_move_constructible_v<GreedyMeshBatch>);
  output.reserve(materials.size());
  output.clear();
  for (auto &entry : materials)
    output.push_back(std::move(entry.second.geometry));
  return true;
}
} // namespace cutum
