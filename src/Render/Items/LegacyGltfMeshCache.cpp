#include "Render/Items/LegacyGltfMeshCache.h"

namespace cutum
{

LegacyVisualAssetCache<CreatureGltfMeshAsset> &SharedLegacyGltfAssets()
{
  static LegacyVisualAssetCache<CreatureGltfMeshAsset> cache;
  return cache;
}

} // namespace cutum
