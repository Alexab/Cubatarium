#include "Blocks/BlockRegistry.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "WorldGen/Core/ColumnHash.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Features/ObjectFeaturePlacerInternal.h"
#include "WorldGen/Features/WorldGenFeatureSink.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>

namespace cutum
{

namespace
{

class UMossPatchCavePlacementStrategy final
    : public ICaveFeaturePlacementStrategy
{
public:
  bool WritesWithinTerrainColumn() const override { return true; }

  bool Place(WorldGenContext &ctx, const CaveFeatureRule &rule,
             glm::ivec3 floorPosition, BlockId featureBlock, uint32_t,
             glm::ivec3 chunkCoordinate,
             const std::function<bool(BlockId)> &isCaveRock) const override
  {
    const int radius = std::max(0, rule.Radius);
    bool placed = false;
    UVoxelFeatureSink sink(ctx.World);
    for (int dz = -radius; dz <= radius; ++dz)
    {
      for (int dx = -radius; dx <= radius; ++dx)
      {
        if (dx * dx + dz * dz > radius * radius)
        {
          continue;
        }
        const glm::ivec3 targetFloor(floorPosition.x + dx, floorPosition.y,
                                     floorPosition.z + dz);
        if (UChunkManager::WorldToChunk(targetFloor) != chunkCoordinate ||
            !isCaveRock(ctx.World.GetBlock(targetFloor)) ||
            !ctx.World.IsAir(targetFloor + glm::ivec3(0, 1, 0)))
        {
          continue;
        }
        sink.WriteVoxel(targetFloor, featureBlock);
        placed = true;
      }
    }
    if (placed)
    {
      ctx.AccumulateDirtyColumn(floorPosition.y, floorPosition.y + 1);
    }
    return placed;
  }
};

class UStalagmiteCavePlacementStrategy final
    : public ICaveFeaturePlacementStrategy
{
public:
  bool WritesWithinTerrainColumn() const override { return true; }

  bool Place(WorldGenContext &ctx, const CaveFeatureRule &rule,
             glm::ivec3 floorPosition, BlockId featureBlock, uint32_t hash,
             glm::ivec3, const std::function<bool(BlockId)> &) const override
  {
    const int maxHeight = std::clamp(rule.MaxHeight, 1, 64);
    const int requestedHeight =
        1 + static_cast<int>((hash >> 8U) % static_cast<uint32_t>(maxHeight));
    int height = 0;
    for (int dy = 1; dy <= requestedHeight; ++dy)
    {
      if (!ctx.World.IsAir(floorPosition + glm::ivec3(0, dy, 0)))
      {
        break;
      }
      height = dy;
    }
    if (height <= 0)
    {
      return false;
    }

    UVoxelFeatureSink sink(ctx.World);
    for (int dy = 1; dy <= height; ++dy)
    {
      sink.WriteVoxel(floorPosition + glm::ivec3(0, dy, 0), featureBlock);
    }
    ctx.AccumulateDirtyColumn(floorPosition.y, floorPosition.y + height);
    return true;
  }
};

class UAmethystClusterCavePlacementStrategy final
    : public ICaveFeaturePlacementStrategy
{
public:
  bool WritesWithinTerrainColumn() const override { return true; }

  bool Place(WorldGenContext &ctx, const CaveFeatureRule &rule,
             glm::ivec3 floorPosition, BlockId featureBlock, uint32_t hash,
             glm::ivec3 chunkCoordinate,
             const std::function<bool(BlockId)> &) const override
  {
    const glm::ivec3 center = floorPosition + glm::ivec3(0, 1, 0);
    if (!ctx.World.IsAir(center) ||
        !ctx.World.IsAir(center + glm::ivec3(0, 1, 0)))
    {
      return false;
    }

    UVoxelFeatureSink sink(ctx.World);
    sink.WriteVoxel(center, featureBlock);
    if (rule.Radius > 0 && (hash & 1U) != 0U)
    {
      const glm::ivec3 side = center + glm::ivec3(1, 0, 0);
      if (ctx.World.IsAir(side) &&
          UChunkManager::WorldToChunk(side) == chunkCoordinate)
      {
        sink.WriteVoxel(side, featureBlock);
      }
    }
    ctx.AccumulateDirtyColumn(floorPosition.y, floorPosition.y + 1);
    return true;
  }
};

void EnsureBuiltinCaveFeatureStrategies()
{
  static std::once_flag registered;
  std::call_once(
      registered,
      []
      {
        UCaveFeaturePlacementStrategyRegistry::Register(
            CaveFeatureKind::MossPatch,
            std::make_shared<UMossPatchCavePlacementStrategy>());
        UCaveFeaturePlacementStrategyRegistry::Register(
            CaveFeatureKind::Stalagmite,
            std::make_shared<UStalagmiteCavePlacementStrategy>());
        UCaveFeaturePlacementStrategyRegistry::Register(
            CaveFeatureKind::AmethystCluster,
            std::make_shared<UAmethystClusterCavePlacementStrategy>());
      });
}

bool CaveRulesWriteWithinTerrainColumn(const ObjectFeatureConfig &features)
{
  const auto &rules = features.CaveFeatures;
  if (rules.empty())
  {
    return true;
  }
  EnsureBuiltinCaveFeatureStrategies();
  for (const auto &rule : rules)
  {
    const auto strategy = UCaveFeaturePlacementStrategyRegistry::Find(rule.Kind);
    if (strategy && !strategy->WritesWithinTerrainColumn())
    {
      return false;
    }
  }
  return true;
}

template <class KeyFunction>
bool TryPlaceCaveFeaturesImpl(
    WorldGenContext &ctx, int x, int z, int surfaceY,
    const std::function<BiomeId(int, int, int, int)> &biomeAt3d,
    const KeyFunction &biomeKeyAt3d)
{
  if (!ctx.Settings.EnableCaves || !biomeAt3d ||
      surfaceY < ctx.Settings.MinHeight + 12)
  {
    return false;
  }
  const ObjectFeatureConfig &config = GetActiveObjectFeatures(ctx);
  if (config.CaveFeatures.empty())
  {
    return false;
  }
  EnsureBuiltinCaveFeatureStrategies();
  const WorldGenPack &pack = ctx.ActivePack();
  const std::array<BlockId, 7> caveRock = {
      ctx.Blocks.Stone,
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                "granite"),
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                "diorite"),
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                "andesite"),
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                "deepslate"),
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId, "tuff"),
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                "rooted_dirt")};
  const auto isCaveRock = [&caveRock](BlockId id)
  {
    return id != BLOCK_AIR &&
           std::find(caveRock.begin(), caveRock.end(), id) != caveRock.end();
  };
  const glm::ivec3 currentChunk =
      UChunkManager::WorldToChunk(glm::ivec3(x, 0, z));

  for (int floorY = ctx.Settings.MinHeight + 5; floorY < surfaceY - 4; ++floorY)
  {
    const glm::ivec3 floorPos(x, floorY, z);
    if (!isCaveRock(ctx.World.GetBlock(floorPos)))
    {
      continue;
    }
    const glm::ivec3 firstAir(x, floorY + 1, z);
    if (!ctx.World.IsAir(firstAir) ||
        ctx.Registry.IsLiquid(ctx.World.GetBlock(firstAir)))
    {
      continue;
    }

    const BiomeId caveBiome = biomeAt3d(x, floorY + 1, z, surfaceY);
    std::optional<typename KeyFunction::result_type> sampledKey;
    if (biomeKeyAt3d)
    {
      sampledKey.emplace(biomeKeyAt3d(x, floorY + 1, z, surfaceY));
    }
    const auto fallbackKey = BiomeKeyRefForId(caveBiome);
    const BiomeKey &caveKey =
        sampledKey ? static_cast<const BiomeKey &>(*sampledKey)
                   : fallbackKey.Get();
    const bool isBuiltinCave = caveBiome == BiomeId::LushCaves ||
                               caveBiome == BiomeId::DripstoneCaves ||
                               caveBiome == BiomeId::DeepDark;
    const BiomePackDefinition *caveDefinition =
        caveKey.empty() ? nullptr
                        : UWorldGenPack::BiomeDefinitionFor(pack, caveKey);
    if (!isBuiltinCave &&
        (!caveDefinition || caveDefinition->Domain != BiomeDomain::Cave))
    {
      continue;
    }
    for (const CaveFeatureRule &rule : config.CaveFeatures)
    {
      if ((!rule.BiomeKeyName.empty() && rule.BiomeKeyName != caveKey) ||
          (rule.BiomeKeyName.empty() && rule.Biome != caveBiome))
      {
        continue;
      }
      const char *featureName = "moss_patch";
      switch (rule.Kind)
      {
      case CaveFeatureKind::MossPatch:
        featureName = "moss_patch";
        break;
      case CaveFeatureKind::Stalagmite:
        featureName = "stalagmite";
        break;
      case CaveFeatureKind::AmethystCluster:
        featureName = "amethyst_cluster";
        break;
      }
      const float profileWeight =
          UWorldGenPack::FeatureWeightMultiplier(pack, caveKey, featureName);
      if (profileWeight <= 0.0f)
      {
        continue;
      }
      const int effectiveChance =
          std::max(1, static_cast<int>(std::lround(
                          static_cast<float>(rule.Chance) / profileWeight)));
      uint32_t hash = ColumnHash(x, z, ctx.Settings.Seed + rule.SeedOffset);
      hash ^= static_cast<uint32_t>(floorY) * 0x9e3779b9U;
      hash ^= hash >> 16U;
      if (hash % static_cast<uint32_t>(effectiveChance) != 0U)
      {
        continue;
      }

      const BlockId featureBlock = ResolvePackScatterBlockId(
          ctx.Registry, ctx.WorldgenOwnerPackId, rule.BlockName);
      if (featureBlock == BLOCK_AIR)
      {
        continue;
      }
      const auto strategy =
          UCaveFeaturePlacementStrategyRegistry::Find(rule.Kind);
      if (strategy && strategy->Place(ctx, rule, floorPos, featureBlock, hash,
                                      currentChunk, isCaveRock))
      {
        return true;
      }
    }
  }
  return false;
}

} // namespace

bool CaveFeaturesWriteWithinTerrainColumn(const WorldGenContext &ctx)
{
  return CaveRulesWriteWithinTerrainColumn(GetActiveObjectFeatures(ctx));
}

bool CaveFeaturesWriteWithinTerrainColumn(const WorldGenWriteInputView &input)
{
  return CaveRulesWriteWithinTerrainColumn(input.Features);
}

bool TryPlaceCaveFeatures(
    WorldGenContext &ctx, int x, int z, int surfaceY,
    const std::function<BiomeId(int, int, int, int)> &biome_at_3d,
    const std::function<BiomeKey(int, int, int, int)> &biome_key_at_3d)
{
  return TryPlaceCaveFeaturesImpl(ctx, x, z, surfaceY, biome_at_3d,
                                  biome_key_at_3d);
}

bool TryPlaceCaveFeaturesRef(
    WorldGenContext &ctx, int x, int z, int surfaceY,
    const std::function<BiomeId(int, int, int, int)> &biome_at_3d,
    const std::function<BiomeKeyRef(int, int, int, int)> &biome_key_at_3d)
{
  return TryPlaceCaveFeaturesImpl(ctx, x, z, surfaceY, biome_at_3d,
                                  biome_key_at_3d);
}

bool TryPlaceLavaPool(WorldGenContext &ctx, int x, int z, int surfaceY,
                      BiomeId biome)
{
  if (!ctx.Settings.FillLava || ctx.Blocks.Lava == BLOCK_AIR ||
      biome != BiomeId::Hills)
  {
    return false;
  }
  if (surfaceY <= ctx.Settings.SeaLevel + 2)
  {
    return false;
  }
  for (int dx = -2; dx <= 2; ++dx)
  {
    for (int dz = -2; dz <= 2; ++dz)
    {
      for (int y = ctx.Settings.SeaLevel; y <= surfaceY + 2; ++y)
      {
        const glm::ivec3 pos(x + dx, y, z + dz);
        const BlockId id = ctx.World.GetBlock(pos);
        if (id == ctx.Blocks.Water)
        {
          return false;
        }
        if (ctx.Registry.IsFluidPermeable(id) &&
            PackFluidCellState(ctx.World.GetFluidState(pos)) != 0)
        {
          return false;
        }
      }
    }
  }
  if (FeatureHash(x, z, ctx.Settings.Seed + 9001) % 400 != 0)
  {
    return false;
  }
  for (int dx = -1; dx <= 1; ++dx)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      const glm::ivec3 pos(x + dx, surfaceY + 1, z + dz);
      const BlockId below =
          ctx.World.GetBlock(glm::ivec3(x + dx, surfaceY, z + dz));
      if (below != ctx.Blocks.Stone && below != ctx.Blocks.Gravel)
      {
        return false;
      }
      if (!ctx.World.IsAir(pos))
      {
        return false;
      }
      ctx.World.SetBlock(pos, ctx.Blocks.Lava);
    }
  }
  ctx.AccumulateDirtyColumn(surfaceY, surfaceY + 2);
  return true;
}

bool TryPlaceFirePatch(WorldGenContext &ctx, int x, int z, int surfaceY,
                       BiomeId biome, BlockId grassId)
{
  (void)biome;
  if (!ctx.Settings.FillFire || ctx.Blocks.Fire == BLOCK_AIR)
  {
    return false;
  }
  const BlockId surface = ctx.World.GetBlock(glm::ivec3(x, surfaceY, z));
  if (surface != grassId)
  {
    return false;
  }
  const glm::ivec3 firePos(x, surfaceY + 1, z);
  if (!ctx.World.IsAir(firePos))
  {
    return false;
  }
  if (FeatureHash(x, z, ctx.Settings.Seed + 12007) % 4096 != 0)
  {
    return false;
  }
  ctx.World.SetBlock(firePos, ctx.Blocks.Fire);
  ctx.AccumulateDirtyColumn(surfaceY, surfaceY + 2);
  return true;
}

} // namespace cutum
