#pragma once

#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Items/LegacyVisualAssetCache.h"

namespace cutum
{

/// Single process-wide cache of legacy indexed glTF item meshes shared between
/// worn/world equipment submission and first-person held viewmodel rendering.
LegacyVisualAssetCache<CreatureGltfMeshAsset> &SharedLegacyGltfAssets();

} // namespace cutum
