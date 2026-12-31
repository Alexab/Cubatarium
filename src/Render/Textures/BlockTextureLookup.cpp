#include "Render/Textures/BlockTextureLookup.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Textures/TextureCube.h"

namespace cutum
{

namespace
{

void ForEachTextureCubeEntry(
    const UTextureCubeStorage *textures,
    void (*callback)(void *, const std::string &, BlockId), void *userData)
{
  if (!textures || !callback)
  {
    return;
  }
  for (const auto &entry : textures->GetTextures())
  {
    const auto &cube = entry.second;
    const BlockId id = static_cast<BlockId>(cube.GetTypeId());
    if (id == BLOCK_AIR)
    {
      continue;
    }
    callback(userData, cube.GetName(), id);
  }
}

BlockId LookupTextureTypeIdByName(const UTextureCubeStorage *textures,
                                  const std::string &name)
{
  if (!textures)
  {
    return BLOCK_AIR;
  }
  const size_t id = textures->GetTypeIdByName(name);
  return id != 0 ? static_cast<BlockId>(id) : BLOCK_AIR;
}

const std::string *FindTextureNameById(const UTextureCubeStorage *textures,
                                       BlockId id)
{
  if (!textures)
  {
    return nullptr;
  }
  const auto &map = textures->GetTextures();
  const auto it = map.find(static_cast<size_t>(id));
  return it != map.end() ? &it->second.GetName() : nullptr;
}

constexpr BlockTextureLookupHooks kTextureLookupHooks{
    &ForEachTextureCubeEntry,
    &LookupTextureTypeIdByName,
    &FindTextureNameById,
    &UBlockTextureLookup::GetBlockAtlasTexture,
    &UBlockTextureLookup::HasLoadedGpuTexture,
};

struct BlockTextureLookupHooksRegistrar
{
  BlockTextureLookupHooksRegistrar() noexcept
  {
    UBlockTextureLookup::InstallRegistryHooks();
  }
};

const BlockTextureLookupHooksRegistrar kAutoRegisterTextureLookupHooks{};

} // namespace

uint32_t
UBlockTextureLookup::GetBlockAtlasTexture(const UTextureCubeStorage *textures,
                                          BlockId id)
{
  if (!textures)
  {
    return 0;
  }
  const auto &map = textures->GetTextures();
  const auto it = map.find(static_cast<size_t>(id));
  if (it != map.end())
  {
    return it->second.GetTexture();
  }
  return 0;
}

bool UBlockTextureLookup::HasLoadedGpuTexture(
    const UTextureCubeStorage *textures, BlockId id)
{
  if (!textures || id == BLOCK_AIR)
  {
    return false;
  }
  const auto &map = textures->GetTextures();
  const auto it = map.find(static_cast<size_t>(id));
  return it != map.end() && it->second.GetTextureId() != 0;
}

bool UBlockTextureLookup::HasRenderableTexture(
    const UTextureCubeStorage *textures, const UBlockRegistry &registry,
    BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (textures)
  {
    return HasLoadedGpuTexture(textures, id);
  }
  return registry.HasRenderableTexture(id);
}

void UBlockTextureLookup::InstallRegistryHooks() noexcept
{
  UBlockRegistry::RegisterTextureLookupHooks(&kTextureLookupHooks);
}

} // namespace cutum
