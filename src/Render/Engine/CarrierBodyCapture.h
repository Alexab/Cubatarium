#pragma once

#include "Creatures/Visual/CreatureDrawRequest.h"
#include "Creatures/Visual/CreatureMeshGpuHash.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include <iterator>

namespace cutum
{
inline void CaptureCarrierBodyKeys(LegacyHeldCarrierOcclusionAudit &occlusion,
                            const std::vector<CreatureDrawRequest> &requests,
                            size_t first, size_t last)
{
  if (occlusion.Refusal)
    return;
  if (!occlusion.Body.empty() || first >= last || last > requests.size())
  {
    occlusion.Refusal = "expected a single nonempty actor prefix in the current queue";
    return;
  }
  const auto count = last - first;
  // Bounds apply only to the one fixed diagnostic carrier.
  constexpr size_t maxDraws = 64, maxVertices = 8192, maxIndices = 12288;
  if (count > maxDraws)
  {
    occlusion.Refusal = "target actor has no supported bounded rigid prefix";
    return;
  }
  size_t vertices = 0, indices = 0;
  // Publish only a complete prefix. Its keys borrow the current queue.
  std::vector<LegacyHeldCarrierBodyIssue> body;
  body.reserve(count);
  for (size_t i = first; i < last; ++i)
  {
    const auto &request = requests[i];
    LegacyHeldCarrierBodyIssue draw;
    draw.QueueIndex = i;
    draw.SubmittedMvp = request.Mvp;
    draw.SubmittedTexture = request.Texture;
    if (request.Kind == CreatureDrawKind::SkeletalMesh && request.SkeletalMesh)
    {
      const auto &mesh = *request.SkeletalMesh;
      constexpr size_t stride = 5;
      if (mesh.interleavedPosUv.size() % stride != 0)
      {
        occlusion.Refusal = "target actor rigid mesh has incomplete source vertices";
        return;
      }
      draw.Mesh = &mesh;
      draw.Positions = mesh.interleavedPosUv.data();
      draw.Indices = mesh.indices.data();
      draw.PositionStride = stride;
      draw.VertexCount = mesh.interleavedPosUv.size() / stride;
      draw.IndexCount = mesh.indices.size();
    }
    else if (request.Kind == CreatureDrawKind::TexturedPart)
    {
      draw.Part = request.PartMesh;
      draw.Positions = kCreaturePartPositions;
      draw.Indices = kCreaturePartIndices;
      draw.PositionStride = 3;
      draw.VertexCount = std::size(kCreaturePartPositions) / draw.PositionStride;
      draw.IndexCount = std::size(kCreaturePartIndices);
    }
    else
    {
      occlusion.Refusal = "target actor prefix contains an unsupported nonrigid draw";
      return;
    }
    if (draw.VertexCount == 0 || draw.IndexCount == 0 || draw.IndexCount % 3 != 0 ||
        draw.VertexCount > maxVertices - vertices || draw.IndexCount > maxIndices - indices)
    {
      occlusion.Refusal = "target actor rigid geometry exceeds the diagnostic source domain";
      return;
    }
    vertices += draw.VertexCount;
    indices += draw.IndexCount;
    body.push_back(draw);
  }
  for (auto &draw : body)
    if (draw.Mesh)
      draw.MeshHash = draw.Mesh->GpuHash ? draw.Mesh->GpuHash : SkeletalMeshGpuHash(*draw.Mesh);
  occlusion.Body.swap(body);
}
} // namespace cutum
