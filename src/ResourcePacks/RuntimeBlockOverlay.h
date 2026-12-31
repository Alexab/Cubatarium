#ifndef RUNTIME_BLOCK_OVERLAY_H
#define RUNTIME_BLOCK_OVERLAY_H

#include "ResourcePacks/BlockMergeRegistry.h"
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct MutableMergeRebuildSource;

class URuntimeBlockOverlay
{
public:
  static BlockId
  NextRuntimeBlockId(const std::vector<MergedCubeDesc> &descriptors) noexcept;

  static BlockId RegisterRuntimeBlock(UBlockMergeRegistry &registry,
                                      const BlockDefinition &def,
                                      const std::array<std::string, 6> &stems);

  static RuntimeOverlayFlushResult
  FlushRuntimeOverlay(UBlockMergeRegistry &registry);

  static BlockEmissionPublication
  UpdateCommittedRuntimeEmission(UBlockMergeRegistry &registry,
                                 UBlockDefinitionStorage &storage, BlockId id,
                                 int emission);

  static void UnregisterRuntimeBlock(UBlockMergeRegistry &registry,
                                     const std::string &name);

  static BlockId CreateSyntheticBlock(UBlockMergeRegistry &registry,
                                      const std::string &name);

  static void ApplyOverlayEntriesForRebuild(
      UBlockMergeRegistry &registry,
      const std::vector<ResourcePackManifest> &sorted,
      MutableMergeRebuildSource &source);
};

} // namespace cutum

#endif
