#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"

namespace cutum
{
// One immutable mesh generation. UpdatePose resets all scratch on reload.
// Include one current pose plus each distinct older pose still queued.
inline NameStorageEnvelope GltfPaletteStorage(const CreatureGltfMeshAsset &asset,
                                             size_t predecessors) noexcept
{
  StlSourceStorage scratch, pose;
  scratch.Buffer(asset.nodes.size(), sizeof(glm::mat4));
  scratch.Buffer(asset.nodes.size(), sizeof(glm::mat4));
  scratch.Buffer(asset.nodes.size(), sizeof(unsigned char));
  pose.SharedObject<std::vector<glm::mat4>>();
  pose.Buffer(asset.skin.jointNodes.size(), sizeof(glm::mat4));
  if (!pose.bytes.supported)
    return pose.bytes;
  if (predecessors == SIZE_MAX || pose.bytes.requested > SIZE_MAX / (predecessors + 1))
    return {SIZE_MAX, false, true};
  scratch.Add(pose.bytes.requested * (predecessors + 1));
  return scratch.bytes;
}
} // namespace cutum
