#include "WorldGen/Core/IUChunkPopulator.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace cutum
{

namespace
{

int FloraFeatureBlockRank(const std::string &blockName)
{
  if (blockName.find("leaves") != std::string::npos ||
      blockName.find("needles") != std::string::npos ||
      blockName.find("flower") != std::string::npos ||
      blockName.find("grass") != std::string::npos ||
      blockName.find("mushroom") != std::string::npos)
  {
    return 1;
  }
  if (blockName.find("stem") != std::string::npos ||
      blockName.find("branch") != std::string::npos)
  {
    return 2;
  }
  if (blockName.find("tree") != std::string::npos ||
      blockName.find("log") != std::string::npos ||
      blockName.find("trunk") != std::string::npos ||
      blockName.find("bark") != std::string::npos)
  {
    return 3;
  }
  return 1;
}

uint64_t HashMix64(uint64_t seed, uint64_t value) noexcept
{
  seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
  return seed;
}

uint64_t
ComputeFeaturePoolsSignature(const ObjectFeatureConfig *features) noexcept
{
  if (!features)
  {
    return 0;
  }
  uint64_t sig = ReadWorldGenMutableInputRevision();
  const auto mixVec = [&](const std::vector<ObjectFeatureRule> &vec)
  {
    sig = HashMix64(sig, reinterpret_cast<uintptr_t>(vec.data()));
    sig = HashMix64(sig, static_cast<uint64_t>(vec.size()));
  };
  mixVec(features->Vegetation);
  mixVec(features->GroundCover);
  mixVec(features->Decoration);
  mixVec(features->Structures);
  return sig;
}

} // namespace

/// Carry deterministic priorities for all flora voxels across chunk borders.
GenerationVector<std::pair<BlockId, int>>
CollectFloraFeatureBlockRanks(UBlockRegistry &registry, UObjectLibrary *objects,
                              const std::string &ownerPackId,
                              const ObjectFeatureConfig *features)
{
  GenerationVector<std::pair<BlockId, int>> ranks;
  if (!features)
  {
    return ranks;
  }
  const auto addBlock = [&](BlockId id, int rank)
  {
    if (id == BLOCK_AIR || rank <= 0)
    {
      return;
    }
    auto found = std::find_if(ranks.begin(), ranks.end(),
                              [id](const std::pair<BlockId, int> &entry)
                              { return entry.first == id; });
    if (found == ranks.end())
    {
      ranks.emplace_back(id, rank);
    }
    else
    {
      found->second = std::max(found->second, rank);
    }
  };
  const auto collectPool = [&](const std::vector<ObjectFeatureRule> &rules)
  {
    for (const ObjectFeatureRule &rule : rules)
    {
      if (rule.Mode == ObjectFeatureRuleMode::ProceduralTree)
      {
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Tree.TrunkBlock),
                 3);
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Tree.LeavesBlock),
                 1);
        continue;
      }
      if (rule.Mode == ObjectFeatureRuleMode::ProceduralShrub)
      {
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Shrub.StemBlock),
                 2);
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Shrub.LeavesBlock),
                 1);
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Shrub.AccentBlock),
                 1);
        continue;
      }
      if (rule.Mode == ObjectFeatureRuleMode::ScatterBlocks)
      {
        addBlock(ResolvePackScatterBlockId(registry, ownerPackId,
                                           rule.Scatter.BlockName),
                 1);
        continue;
      }
      if (rule.Mode != ObjectFeatureRuleMode::Object || !objects)
      {
        continue;
      }
      const auto object = objects->GetShared(rule.ObjectName);
      if (!object)
      {
        continue;
      }
      for (const ObjectVoxel &voxel : object->voxels)
      {
        const BlockId id = ResolveObjectVoxelPlacementId(voxel, registry);
        if (id == BLOCK_AIR)
        {
          continue;
        }
        addBlock(id, FloraFeatureBlockRank(registry.GetTypeNameById(id)));
      }
    }
  };
  collectPool(features->Vegetation);
  collectPool(features->GroundCover);
  // Decoration (surface logs/ruins) and Structures write through the same
  // capture buffer; without ranks their pack-specific voxels would be
  // treated as terrain by cross-chunk conflict rules.
  collectPool(features->Decoration);
  collectPool(features->Structures);
  return ranks;
}

bool UPipelineChunkPopulator::TryCopyCachedFloraRanks(
    UObjectLibrary *objects, const ObjectFeatureConfig *features,
    std::array<std::pair<BlockId, int>, FloraRankCache::kInlineCapacity>
        &outEntries,
    size_t &outCount) const
{
  const auto mapSource = Registry.ReadMapSource();
  const auto defs = Registry.GetDefinitionsCatalogSnapshot();
  const uint64_t defRevision = defs ? defs->GeometryRevision() : 0;
  const uint64_t objectsRevision =
      objects ? objects->GetInputFamilySourceSnapshot().revision : 0;
  const uint64_t featuresSig = ComputeFeaturePoolsSignature(features);

  std::lock_guard<std::mutex> lock(FloraRankCacheMutex);
  if (!CachedFloraRanks.Valid ||
      CachedFloraRanks.MapRevision != mapSource.revision ||
      CachedFloraRanks.RegistryIdentity != mapSource.identity ||
      CachedFloraRanks.DefinitionsPtr != defs.get() ||
      CachedFloraRanks.DefinitionsGeometryRevision != defRevision ||
      CachedFloraRanks.ObjectsPtr != objects ||
      CachedFloraRanks.ObjectsRevision != objectsRevision ||
      CachedFloraRanks.FeaturesPtr != features ||
      CachedFloraRanks.FeaturesSignature != featuresSig)
  {
    return false;
  }
  outCount = CachedFloraRanks.Count;
  for (size_t i = 0; i < outCount; ++i)
  {
    outEntries[i] = CachedFloraRanks.Entries[i];
  }
  return true;
}

void UPipelineChunkPopulator::StoreCachedFloraRanks(
    UObjectLibrary *objects, const ObjectFeatureConfig *features,
    const std::pair<BlockId, int> *entries, size_t count) const
{
  if (count > FloraRankCache::kInlineCapacity)
  {
    return;
  }
  const auto mapSource = Registry.ReadMapSource();
  const auto defs = Registry.GetDefinitionsCatalogSnapshot();
  const uint64_t defRevision = defs ? defs->GeometryRevision() : 0;
  const uint64_t objectsRevision =
      objects ? objects->GetInputFamilySourceSnapshot().revision : 0;
  const uint64_t featuresSig = ComputeFeaturePoolsSignature(features);

  std::lock_guard<std::mutex> lock(FloraRankCacheMutex);
  CachedFloraRanks.MapRevision = mapSource.revision;
  CachedFloraRanks.RegistryIdentity = mapSource.identity;
  CachedFloraRanks.DefinitionsPtr = defs.get();
  CachedFloraRanks.DefinitionsGeometryRevision = defRevision;
  CachedFloraRanks.ObjectsPtr = objects;
  CachedFloraRanks.ObjectsRevision = objectsRevision;
  CachedFloraRanks.FeaturesPtr = features;
  CachedFloraRanks.FeaturesSignature = featuresSig;
  CachedFloraRanks.Count = count;
  for (size_t i = 0; i < count; ++i)
  {
    CachedFloraRanks.Entries[i] = entries[i];
  }
  CachedFloraRanks.Valid = true;
}

} // namespace cutum
