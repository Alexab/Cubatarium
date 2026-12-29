#ifndef BLOCK_TEXTURE_LOOKUP_H
#define BLOCK_TEXTURE_LOOKUP_H

#include "World/Math/BlockTypes.h"
#include <cstdint>

namespace cutum
{

class UBlockRegistry;
class UTextureCubeStorage;

class UBlockTextureLookup
{
public:
  static uint32_t GetBlockAtlasTexture(const UTextureCubeStorage *textures,
                                       BlockId id);
  static bool HasLoadedGpuTexture(const UTextureCubeStorage *textures,
                                  BlockId id);
  static bool HasRenderableTexture(const UTextureCubeStorage *textures,
                                   const UBlockRegistry &registry,
                                   BlockId id);
  static void InstallRegistryHooks() noexcept;
};

} // namespace cutum

#endif
