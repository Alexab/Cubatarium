#ifndef BLOCK_CATALOG_MERGER_H
#define BLOCK_CATALOG_MERGER_H

#include "ResourcePacks/BlockMergeRegistry.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct MergeAtlasSourceFrame;
struct MutableMergeRebuildSource;

class UBlockCatalogMerger
{
public:
  static void
  MergeBlockCatalog(UBlockMergeRegistry &registry,
                    const std::vector<ResourcePackManifest> &sorted,
                    MutableMergeRebuildSource *source,
                    const MergePendingSourceObserver *pendingObserver);

  static void
  ResolveBlockDefinitions(UBlockMergeRegistry &registry,
                          const std::vector<ResourcePackManifest> &sorted,
                          MutableMergeRebuildSource *source = nullptr);

  static void
  ApplyTextureOverrides(UBlockMergeRegistry &registry,
                        const std::vector<ResourcePackManifest> &sorted,
                        MutableMergeRebuildSource *source,
                        const MergeOverrideApplyObserver *observer);

  static void
  ResolveTextureAtlas(UBlockMergeRegistry &registry,
                      const std::vector<ResourcePackManifest> &sorted,
                      MutableMergeRebuildSource *source = nullptr);

  static std::string
  ResolveStemInPack(const UBlockMergeRegistry &registry,
                    const std::string &stem, const ResourcePackManifest &pack,
                    std::unordered_map<std::string, bool> &memo,
                    MergeAtlasSourceFrame *atlas = nullptr);

  static void AssignRuntimeIds(UBlockMergeRegistry &registry,
                               MutableMergeRebuildSource *source = nullptr);
};

} // namespace cutum

#endif
