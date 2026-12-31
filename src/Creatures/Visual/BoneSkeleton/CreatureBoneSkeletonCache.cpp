#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonCache.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Core/Memory/VisualCacheKeys.h"
#include "Diagnostics/MemoryAccounting/CreaturePoseStorage.h"

#include "Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.h"
#include <filesystem>

namespace cutum
{

CreatureBoneSkeletonCache &CreatureBoneSkeletonCache::Instance()
{
  static CreatureBoneSkeletonCache instance;
  return instance;
}

void CreatureBoneSkeletonCache::SetCreaturesRoot(const std::string &root)
{
  std::lock_guard<std::mutex> lock(mutex);
  creaturesRoot = root;
  // Keyed by absolute path: a new root means old entries can never be hit
  // again — drop them (aligned with CreatureGltfCache, audit V12).
  cache.clear();
  failedKeys.clear();
  revision.fetch_add(1,std::memory_order_release);
}

void CreatureBoneSkeletonCache::Clear()
{
  std::lock_guard<std::mutex> lock(mutex);
  cache.clear();failedKeys.clear();
  revision.fetch_add(1,std::memory_order_release);
}

void MeasureVisualPayload(const CreatureBoneSkeletonMeshAsset &asset, StlSourceStorage &out) noexcept
{
  MeasureSkeletonGeometry(asset.geometry, out);
  MeasureSkeletonMeshes(asset, out);
}

VisualAssetStorage CreatureBoneSkeletonCache::InspectOwnedStorage(VisualAssetCensus *census) const
{
  std::lock_guard<std::mutex> lock(mutex);
  return InspectWeakVisualAssets<CreatureBoneSkeletonMeshAsset>(sizeof(*this), creaturesRoot, cache, failedKeys,
      [census](const auto &owner, StlSourceStorage &payload)
      {
        if (census)
          census->Add(owner, VisualAssetOwner::Cache);
        MeasureVisualPayload(*owner, payload);
      });
}

std::shared_ptr<const CreatureBoneSkeletonMeshAsset>
CreatureBoneSkeletonCache::Load(const std::string &speciesId,
                              const std::string &geometryFile,
                              const std::string &geometryId,
                              const std::string &sourceDirectory)
{
  std::lock_guard<std::mutex> lock(mutex);
  const std::filesystem::path geoPath =
      (sourceDirectory.empty()?std::filesystem::path(creaturesRoot)/speciesId:
                               std::filesystem::path(sourceDirectory))/geometryFile;
  const std::string cacheKey = geoPath.lexically_normal().generic_string() + "|" + geometryId;
  if (failedKeys.count(cacheKey) != 0)
  {
    return nullptr;
  }
  if (const auto it = cache.find(cacheKey); it != cache.end())
  {
    if (auto existing = it->second.lock())
    {
      return existing;
    }
    // Drop the expired control block before reloading this key.
    cache.erase(it);
  }

  auto geometry =
      CreatureBoneSkeletonLoader::LoadFromFile(geoPath.string(), geometryId);
  if (!geometry)
  {
    visual_cache::RememberFailure(failedKeys, cacheKey);
    return nullptr;
  }
  auto asset = BoneSkeletonCubeMeshBuilder::BuildSharedMeshAsset(std::move(*geometry));
  geometry.reset();
  visual_cache::PublishWeak(cache, cacheKey, asset);
  return asset;
}

} // namespace cutum
