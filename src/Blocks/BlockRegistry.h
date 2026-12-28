#ifndef BLOCKREGISTRY_H
#define BLOCKREGISTRY_H

#include "Blocks/BlockDefinition.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "World/Math/BlockTypes.h"
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace cutum
{

struct BlockDefinitionCatalog;
class UTextureCubeStorage;
class UBlockDefinitionStorage;
class UBlockMergeRegistry;

class UBlockRegistry
{
public:
  UBlockRegistry(
      std::shared_ptr<UTextureCubeStorage> textures,
      std::shared_ptr<UBlockDefinitionStorage> definitions = nullptr);

  void SetDefinitions(std::shared_ptr<UBlockDefinitionStorage> definitions);
  void SetMergeRegistry(std::shared_ptr<UBlockMergeRegistry> merge_registry);
  void Reload();

  const UBlockDefinitionStorage *GetDefinitions() const
  {
    return Definitions.get();
  }
  std::shared_ptr<UBlockDefinitionStorage> GetDefinitionsShared() const
  {
    return Definitions;
  }
  std::shared_ptr<const BlockDefinitionCatalog>
  GetDefinitionsCatalogSnapshot() const;

  // Opaque owner identity survives address reuse in weak caches; it owns no
  // registry data, so an idle worker never keeps a retired registry alive.
  const std::shared_ptr<const void> &GetLifetimeIdentity() const noexcept {return LifetimeIdentity;}
  struct MapSource
  {
    uint64_t revision{1};
    uintptr_t identity{};
    size_t tables{},text{},token{};
    size_t UniqueBytes() const noexcept
    {
      if (!revision || !identity || !tables || !token || tables>SIZE_MAX-text ||
          tables+text>SIZE_MAX-token || tables+text+token>SIZE_MAX-sizeof(UBlockRegistry)) return 0;
      return sizeof(UBlockRegistry)+tables+text+token;
    }
  };
  MapSource ReadMapSource() const
  {
    std::shared_lock lock(MapsMutex);
    return Maps;
  }

  BlockId GetIdByTypeName(const std::string &Name) const;
  BlockId GetPackBlockIdByTypeName(const std::string &Name) const;
  const std::string &GetTypeNameById(BlockId Id) const;
  static const std::string &GetThreadNameForCensus();
  static RuntimeTextInputSourceSnapshot GetCallingThreadNameInputSourceSnapshot() noexcept;
  static constexpr size_t ThreadNameSourceTlsInlineBytes() noexcept {return sizeof(uint64_t);}
  static constexpr size_t ThreadNameSourceGlobalInlineBytes() noexcept {return sizeof(std::atomic<uint64_t>);}
  static void ReleaseThreadName() noexcept;

  bool IsSolid(BlockId Id) const;
  bool BlocksMovement(BlockId Id) const;
  bool IsFallingBlock(BlockId Id) const;
  bool IsLiquid(BlockId Id) const;
  bool IsFloodable(BlockId Id) const;
  bool IsFluidPermeable(BlockId Id) const;
  bool IsFlammable(BlockId Id) const;
  bool IsFireBlock(BlockId Id) const;
  float GetLiquidViscosity(BlockId Id) const;
  bool IsTransparent(BlockId Id) const;
  BlockRenderStyle GetRenderStyle(BlockId Id) const;
  const FluidViewProfile *GetFluidView(BlockId Id) const;
  const BlockPhysicsProfile &Physics(BlockId Id) const;
  const BlockAnimationSpec &Animation(BlockId Id) const;
  int GetLightEmission(BlockId Id) const;
  size_t GetTextureId(BlockId Id) const;
  uint32_t GetBlockAtlasTexture(BlockId Id) const;
  /// True when the block has a merged cube descriptor and loaded GPU texture.
  bool HasRenderableTexture(BlockId Id) const;
  template<class Inspector> void InspectCatalogMembers(Inspector &out) const {
    std::shared_lock lock(MapsMutex);
    out.BlockStorage(Definitions,"registry");out.TextureCubes(Textures);out.Merge(MergeRegistry);
  }
  template<class Inspector> void InspectStorage(Inspector &out) const {
    std::shared_lock lock(MapsMutex);
    out.Map(NameToId);out.Map(IdToName);
    for(const auto &entry:NameToId) out.Text(entry.first);
    for(const auto &entry:IdToName) out.Text(entry.second);
    out.BlockStorage(Definitions);out.TextureCubes(Textures);out.Merge(MergeRegistry);
    out.RegistryIdentity(LifetimeIdentity);
  }

private:
  static std::string &ThreadNameKeep();
  const std::shared_ptr<const void> LifetimeIdentity{std::make_shared<const unsigned char>(0)};
  void RebuildMaps();
  std::shared_ptr<UTextureCubeStorage> Textures;
  std::shared_ptr<UBlockDefinitionStorage> Definitions;
  std::shared_ptr<UBlockMergeRegistry> MergeRegistry;
  std::unordered_map<std::string, BlockId> NameToId;
  std::unordered_map<BlockId, std::string> IdToName;
  mutable std::shared_mutex MapsMutex;
  MapSource Maps;
  mutable BlockPhysicsProfile SolidDefault;
  BlockAnimationSpec DefaultAnimation{};
};

} // namespace cutum

#endif
