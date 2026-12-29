#ifndef RESOURCEPACKBOOTSTRAP_H
#define RESOURCEPACKBOOTSTRAP_H

#include "Blocks/BlockDefinition.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

class UCreatureTextureStorage;
class UPlaceholderTextureCache;
class UWorld;
struct ResourcePackBootstrapDeps;

// Additional caller-owned values that stay live across a synchronous apply.
struct ForwardedPackInputs
{
  const ResourcePackSelection *selection{};
  const std::vector<std::string> *ids{};
  const std::string *text{};
};

/// Resource-pack application and runtime block overlay (extracted from UCore).
class UResourcePackBootstrap
{
public:
  void InitPlaceholderCache(const ResourcePackBootstrapDeps &deps);
  void InitCreatureAndSkinAssets(
      const ResourcePackBootstrapDeps &deps,
      std::shared_ptr<UCreatureTextureStorage> &creatureTextures) const;

  bool ApplyResourcePacks(const ResourcePackBootstrapDeps &deps,
                          const std::vector<std::string> &enabledIds);
  bool ApplyResourcePacks(const ResourcePackBootstrapDeps &deps,
                          const ResourcePackSelection &selection,
                          ForwardedPackInputs outer = {});
  void ApplyResourcePacksAfterWorldDataLoaded(
      const ResourcePackBootstrapDeps &deps);
  void ReloadCreatureCatalog(const ResourcePackBootstrapDeps &deps,
                             const std::vector<ResourcePackManifest> &packs);
  void RebuildBlockTexturesFromMergeRegistry(
      const ResourcePackBootstrapDeps &deps);
  void PatchRuntimeBlockTextures(const ResourcePackBootstrapDeps &deps,
                                 const RuntimeOverlayFlushResult &flush);

  bool RegisterRuntimeBlock(const ResourcePackBootstrapDeps &deps,
                            const BlockDefinition &def,
                            const std::array<std::string, 6> &textureStems);
  BlockEmissionPublication
  SetRuntimeBlockEmission(const ResourcePackBootstrapDeps &deps, BlockId id,
                          int emission);
  void BeginRuntimeBlockBatch();
  void EndRuntimeBlockBatch(const ResourcePackBootstrapDeps &deps);
  void FlushRuntimeBlockOverlay(const ResourcePackBootstrapDeps &deps);

  std::vector<std::string>
  NormalizeEnabledPackIds(const ResourcePackBootstrapDeps &deps,
                          const std::vector<std::string> &requested) const;
  static ResourcePackSelection
  ResolveDefaultPackSelection(const ResourcePacksConfig &packs);
  static std::vector<std::string>
  PeekWorldResourcePacks(const std::filesystem::path &worldFolder);
  static ResourcePackSelection
  GetCurrentWorldPackSelection(const UWorld *world);
  bool ApplyResourcePacksInMemory(const ResourcePackBootstrapDeps &deps,
                                  const ResourcePackSelection &selectionIn);

  const std::shared_ptr<UPlaceholderTextureCache> &GetPlaceholderCache() const
  {
    return PlaceholderCache;
  }
  void SetPlaceholderCache(std::shared_ptr<UPlaceholderTextureCache> cache)
  {
    PlaceholderCache = std::move(cache);
  }
  const std::vector<std::string> &GetActiveResourcePacksEnabled() const
  {
    return ActiveResourcePacksEnabled;
  }
  const ResourcePackSelection &GetActivePackSelection() const
  {
    return ActivePackSelection;
  }
  bool AreResourcePacksReady() const { return ResourcePacksReady; }
  void SetResourcePacksReady(bool ready) { ResourcePacksReady = ready; }

private:
  std::shared_ptr<UPlaceholderTextureCache> PlaceholderCache;
  std::vector<std::string> ActiveResourcePacksEnabled;
  ResourcePackSelection ActivePackSelection;
  bool ResourcePacksReady{false};
  int RuntimeBlockBatchDepth{0};
  bool RuntimeBlockFlushPending{false};

  /// Identity of the pack set last applied in full (selection + resolved pack
  /// roots + manifest/dir timestamps). Re-applying the same set is a no-op, so
  /// creating or loading a world with unchanged packs does not rebuild the
  /// whole block catalog and every block texture again. Set
  /// CUBA_PACK_REAPPLY=1 to force a full rebuild (editing pack files live).
  std::string LastAppliedKey;
  std::string LastAppliedFingerprint;
};

} // namespace cutum

#endif
