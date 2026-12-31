#include "WorldGen/Features/ObjectFeaturePlacer.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Core/WorldGenPlacementTuning.h"
#include "WorldGen/Features/ObjectFeaturePlacerInternal.h"
#include "WorldGen/Features/ObjectPlacementConstraints.h"
#include "WorldGen/Features/WorldGenFeatureSink.h"
#include <algorithm>
#include <iostream>
#include <mutex>

namespace cutum
{

namespace
{

int ResolvePlacementYOffset(const WorldGenContext &ctx,
                            const ObjectFeatureRule &rule)
{
  if (rule.PlacementYOffset != 0)
  {
    return rule.PlacementYOffset;
  }
  if (!ctx.Objects)
  {
    return 0;
  }
  const auto prefabOwned = ctx.Objects->GetShared(rule.ObjectName);
  const WorldObjectDefinition *prefab = prefabOwned.get();
  return prefab ? prefab->PlacementYOffset : 0;
}

PlacementSurfaceInfo ResolveColumnPlacementSurface(const WorldGenContext &ctx,
                                                   int x, int z,
                                                   int heightmapSurfaceY)
{
  return ResolvePlacementSurfaceY(
      ctx.World, ctx.Registry, x, z, heightmapSurfaceY, ctx.Settings.MaxHeight,
      ctx.Settings.SeaLevel, ctx.Settings.MinHeight);
}

bool PlaceObjectAtWaterSurface(WorldGenContext &ctx,
                               const std::string &prefabName,
                               glm::ivec3 anchorWorldPos)
{
  if (!ctx.Objects)
  {
    return false;
  }
  const auto prefabOwned = ctx.Objects->GetShared(prefabName);
  const WorldObjectDefinition *prefab = prefabOwned.get();
  if (!prefab || !CanPlaceObjectAt(ctx.World, *prefab, anchorWorldPos))
  {
    return false;
  }
  UVoxelFeatureSink sink(ctx.World);
  const ObjectPlacementStats stats =
      PlaceObjectAt(ctx.World, ctx.Registry, *prefab, anchorWorldPos, false, {},
                    [&sink](glm::ivec3 position, BlockId block)
                    { sink.WriteVoxel(position, block); });
  if (stats.placedCount == 0)
  {
    return false;
  }
  ctx.AccumulateDirtyColumn(stats.minY, stats.maxY);
  return true;
}

bool HasObjectFeatureRules(const ObjectFeatureConfig &cfg)
{
  return !cfg.Vegetation.empty() || !cfg.GroundCover.empty() ||
         !cfg.Decoration.empty() || !cfg.Structures.empty() ||
         !cfg.CaveFeatures.empty();
}

class UScatterBlocksPlacementStrategy final
    : public IObjectFeaturePlacementStrategy
{
public:
  static std::optional<WorldGenWriteExtent>
  ReadInputExtent(const ObjectFeatureRule &rule)
  {
    WorldGenWriteExtent extent;
    const int radius = std::max(0, rule.Scatter.Radius);
    extent.IncludeRadius(radius, radius);
    return extent;
  }
  std::optional<WorldGenWriteExtent>
  WriteExtent(const WorldGenContext &,
              const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(rule);
  }
  std::optional<WorldGenWriteExtent>
  InputWriteExtent(const WorldGenWriteInputView &,
                   const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(rule);
  }
  bool Place(WorldGenContext &ctx, int x, int z, int surfaceY,
             const ObjectFeatureRule &rule) const override
  {
    if (!SatisfiesSurfaceConstraint(ctx, rule.Surface, rule.Scatter.BlockName,
                                    x, z, surfaceY))
    {
      return false;
    }
    return TryPlaceScatterBlocks(ctx, x, z, surfaceY, rule);
  }
};

class UProceduralTreePlacementStrategy final
    : public IObjectFeaturePlacementStrategy
{
public:
  static std::optional<WorldGenWriteExtent>
  ReadInputExtent(const ProceduralSettings &settings,
                  const ObjectFeatureRule &rule)
  {
    const auto maxRadius = [](int radius)
    { return std::clamp(static_cast<int64_t>(radius) + 1, int64_t{1}, int64_t{9}); };
    const auto x = maxRadius(rule.Tree.CrownRadiusX);
    const auto z = maxRadius(rule.Tree.CrownRadiusZ);
    WorldGenWriteExtent extent;
    if (settings.WorldGenProfileVersion >= 3)
    {
      const auto foliage =
          std::clamp(std::max(x, z) - 1, int64_t{2}, int64_t{4});
      const int64_t height = rule.Tree.HeightMax;
      const auto upperArm =
          std::max(int64_t{0}, height - std::max(int64_t{2}, height * 3 / 5));
      const auto bend = rule.Tree.CrownShape == TreeCrownShape::Umbrella
                            ? (upperArm + 1) / 2
                            : 0;
      extent.IncludeRadius(foliage + bend, foliage + bend);
    }
    else
    {
      const auto branch = std::max({int64_t{2}, x, z}) + 1;
      extent.IncludeRadius(std::max(2 * x, branch), std::max(2 * z, branch));
    }
    return extent;
  }
  std::optional<WorldGenWriteExtent>
  WriteExtent(const WorldGenContext &ctx,
              const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(ctx.Settings, rule);
  }
  std::optional<WorldGenWriteExtent>
  InputWriteExtent(const WorldGenWriteInputView &input,
                   const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(input.Settings, rule);
  }
  bool Place(WorldGenContext &ctx, int x, int z, int surfaceY,
             const ObjectFeatureRule &rule) const override
  {
    if (!SatisfiesSurfaceConstraint(ctx, rule.Surface, rule.ObjectName, x, z,
                                    surfaceY))
    {
      return false;
    }
    return TryPlaceProceduralTree(
        ctx, glm::ivec3(x, surfaceY + 1, z), rule,
        FeatureHash(x, z, ctx.Settings.Seed + rule.SeedOffset));
  }
};

class UProceduralShrubPlacementStrategy final
    : public IObjectFeaturePlacementStrategy
{
public:
  static std::optional<WorldGenWriteExtent>
  ReadInputExtent(const ObjectFeatureRule &rule)
  {
    const auto maxRadius = [](int radius)
    { return std::clamp(static_cast<int64_t>(radius) + 1, int64_t{1}, int64_t{7}); };
    WorldGenWriteExtent extent;
    extent.IncludeRadius(2 * maxRadius(rule.Shrub.RadiusX),
                         2 * maxRadius(rule.Shrub.RadiusZ));
    return extent;
  }
  std::optional<WorldGenWriteExtent>
  WriteExtent(const WorldGenContext &,
              const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(rule);
  }
  std::optional<WorldGenWriteExtent>
  InputWriteExtent(const WorldGenWriteInputView &,
                   const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(rule);
  }
  bool Place(WorldGenContext &ctx, int x, int z, int surfaceY,
             const ObjectFeatureRule &rule) const override
  {
    if (!SatisfiesSurfaceConstraint(ctx, rule.Surface, rule.ObjectName, x, z,
                                    surfaceY))
    {
      return false;
    }
    return TryPlaceProceduralShrub(
        ctx, glm::ivec3(x, surfaceY + 1, z), rule,
        FeatureHash(x, z, ctx.Settings.Seed + rule.SeedOffset));
  }
};

class UObjectPrefabPlacementStrategy final
    : public IObjectFeaturePlacementStrategy
{
public:
  static std::optional<WorldGenWriteExtent>
  ReadInputExtent(const UObjectLibrary *objects, const ObjectFeatureRule &rule)
  {
    const int search = rule.Surface.Kind == SurfaceConstraintKind::WaterSurface
                           ? rule.Surface.NearWaterRadius
                           : 0;
    return GetPrefabWriteExtent(objects, rule.ObjectName, search);
  }
  std::optional<WorldGenWriteExtent>
  WriteExtent(const WorldGenContext &ctx,
              const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(ctx.Objects, rule);
  }
  std::optional<WorldGenWriteExtent>
  InputWriteExtent(const WorldGenWriteInputView &input,
                   const ObjectFeatureRule &rule) const override
  {
    return ReadInputExtent(input.Objects, rule);
  }
  bool Place(WorldGenContext &ctx, int x, int z, int surfaceY,
             const ObjectFeatureRule &rule) const override
  {
    if (!SatisfiesSurfaceConstraint(ctx, rule.Surface, rule.ObjectName, x, z,
                                    surfaceY))
    {
      return false;
    }
    if (rule.Surface.Kind == SurfaceConstraintKind::WaterSurface)
    {
      glm::ivec3 waterAnchor;
      return FindWaterSurfaceAnchorForPlacement(ctx, x, z, waterAnchor,
                                                rule.Surface.NearWaterRadius) &&
             PlaceObjectAtWaterSurface(ctx, rule.ObjectName, waterAnchor);
    }
    if (!ctx.Objects)
    {
      return false;
    }
    const auto prefabOwned = ctx.Objects->GetShared(rule.ObjectName);
    const WorldObjectDefinition *prefab = prefabOwned.get();
    if (!prefab)
    {
      return false;
    }
    const int yOffset = ResolvePlacementYOffset(ctx, rule);
    const glm::ivec3 anchor(
        x, ResolveWorldGenAnchorY(*prefab, ctx.Registry, surfaceY, yOffset), z);
    return PlaceObjectAt(ctx, rule.ObjectName, anchor, surfaceY);
  }
};

std::optional<WorldGenWriteExtent>
ReadStrategyWriteExtent(const IObjectFeaturePlacementStrategy &strategy,
                        const WorldGenContext &ctx,
                        const ObjectFeatureRule &rule)
{
  return strategy.WriteExtent(ctx, rule);
}

std::optional<WorldGenWriteExtent>
ReadStrategyWriteExtent(const IObjectFeaturePlacementStrategy &strategy,
                        const WorldGenWriteInputView &input,
                        const ObjectFeatureRule &rule)
{
  return strategy.InputWriteExtent(input, rule);
}

template <class Input>
std::optional<WorldGenWriteExtent>
ReadFeatureWriteExtent(const Input &ctx, const ObjectFeatureConfig &config,
                       ObjectFeaturePool pool)
{
  const std::vector<ObjectFeatureRule> *rules = nullptr;
  switch (pool)
  {
  case ObjectFeaturePool::Vegetation:
    rules = &config.Vegetation;
    break;
  case ObjectFeaturePool::GroundCover:
    rules = &config.GroundCover;
    break;
  case ObjectFeaturePool::Decoration:
    rules = &config.Decoration;
    break;
  case ObjectFeaturePool::Structures:
    rules = &config.Structures;
    break;
  }
  if (!rules)
  {
    return std::nullopt;
  }
  WorldGenWriteExtent extent;
  if (rules->empty())
  {
    return extent;
  }
  EnsureBuiltinFeaturePlacementStrategies();
  for (const auto &rule : *rules)
  {
    const auto strategy =
        UObjectFeaturePlacementStrategyRegistry::Find(rule.Mode);
    if (!strategy)
    {
      continue;
    }
    const auto contribution = ReadStrategyWriteExtent(*strategy, ctx, rule);
    if (!contribution)
    {
      return std::nullopt;
    }
    extent.Include(*contribution);
  }
  return extent;
}

} // namespace

bool IsColumnReadyForPlantFeatures(const WorldGenContext &ctx, int x, int z,
                                   int heightmapSurfaceY,
                                   PlacementSurfaceInfo &outSurface)
{
  outSurface = ResolveColumnPlacementSurface(ctx, x, z, heightmapSurfaceY);
  if (outSurface.topSolidY < 0)
  {
    return false;
  }
  return IsExposedLandSurface(ctx.World, ctx.Registry, x, z,
                              outSurface.topSolidY);
}

const ObjectFeatureConfig &GetActiveObjectFeatures(const WorldGenContext &ctx)
{
  if (ctx.ObjectFeatures && HasObjectFeatureRules(*ctx.ObjectFeatures))
  {
    return *ctx.ObjectFeatures;
  }
  if (UObjectFeatureConfigStorage::IsLoaded())
  {
    return UObjectFeatureConfigStorage::Get();
  }
  static const ObjectFeatureConfig kEmpty;
  return kEmpty;
}

void EnsureBuiltinFeaturePlacementStrategies()
{
  static std::once_flag registered;
  std::call_once(registered,
                 []
                 {
                   UObjectFeaturePlacementStrategyRegistry::Register(
                       ObjectFeatureRuleMode::Object,
                       std::make_shared<UObjectPrefabPlacementStrategy>());
                   UObjectFeaturePlacementStrategyRegistry::Register(
                       ObjectFeatureRuleMode::ScatterBlocks,
                       std::make_shared<UScatterBlocksPlacementStrategy>());
                   UObjectFeaturePlacementStrategyRegistry::Register(
                       ObjectFeatureRuleMode::ProceduralTree,
                       std::make_shared<UProceduralTreePlacementStrategy>());
                   UObjectFeaturePlacementStrategyRegistry::Register(
                       ObjectFeatureRuleMode::ProceduralShrub,
                       std::make_shared<UProceduralShrubPlacementStrategy>());
                 });
}

bool TryPlaceScatterBlocks(WorldGenContext &ctx, int x, int z, int surfaceY,
                           const ObjectFeatureRule &rule)
{
  const BlockId blockId = ResolvePackScatterBlockId(
      ctx.Registry, ctx.WorldgenOwnerPackId, rule.Scatter.BlockName);
  if (blockId == BLOCK_AIR)
  {
    return false;
  }
  if (!ctx.Registry.HasRenderableTexture(blockId))
  {
    std::cerr << "Scatter: skip scatter block '" << rule.Scatter.BlockName
              << "' (id=" << static_cast<int>(blockId)
              << "): no renderable texture" << std::endl;
    return false;
  }

  const uint32_t seed = ctx.Settings.Seed;
  const int radius = std::max(0, rule.Scatter.Radius);
  const int span = radius * 2 + 1;
  int placed = 0;
  int minY = surfaceY;
  int maxY = surfaceY + 1;
  UVoxelFeatureSink sink(ctx.World);
  auto &scatterCounts = ScatterChunkCountsStorage();

  for (int attempt = 0; attempt < rule.Scatter.Attempts; ++attempt)
  {
    const uint32_t h = FeatureHash(
        x, z, seed + rule.SeedOffset + static_cast<uint32_t>(attempt * 17));
    const int ox = static_cast<int>(h % static_cast<uint32_t>(span)) - radius;
    const int oz =
        static_cast<int>((h / 31U) % static_cast<uint32_t>(span)) - radius;
    const int wx = x + ox;
    const int wz = z + oz;
    glm::ivec3 pos;
    if (rule.Surface.Kind == SurfaceConstraintKind::UnderwaterFloor)
    {
      glm::ivec3 waterAnchor;
      if (!FindUnderwaterFloorAnchorForPlacement(ctx, wx, wz, waterAnchor))
      {
        continue;
      }
      pos = waterAnchor + glm::ivec3(0, rule.Scatter.DyOffset, 0);
      const BlockId support = ctx.World.GetBlock(pos - glm::ivec3(0, 1, 0));
      if (ctx.World.GetBlock(pos) != ctx.Blocks.Water || support == BLOCK_AIR ||
          !ctx.Registry.BlocksMovement(support) ||
          ctx.Registry.IsLiquid(support))
      {
        continue;
      }
    }
    else
    {
      const int maxScanY = ComputeMaxScanY(surfaceY, ctx.Settings.SeaLevel,
                                           ctx.Settings.MaxHeight);
      const int localSurface = FindTopSolidSurfaceY(
          ctx.World, ctx.Registry, wx, wz, maxScanY, ctx.Settings.MinHeight);
      if (localSurface <
          ctx.Settings.SeaLevel + WorldGenPlacementTuning::MinLandAboveSea)
      {
        continue;
      }
      const int y = localSurface + 1 + rule.Scatter.DyOffset;
      if (y <= ctx.Settings.SeaLevel)
      {
        continue;
      }
      pos = glm::ivec3(wx, y, wz);
      if (!CanPlacePlantAt(ctx.World, ctx.Registry, pos))
      {
        continue;
      }
    }
    const glm::ivec3 chunkCoord = UChunkManager::WorldToChunk(pos);
    const uint64_t chunkKey = ChunkXZKey(chunkCoord.x, chunkCoord.z);
    if (rule.Scatter.MaxPerChunk > 0)
    {
      if (!scatterCounts)
      {
        scatterCounts.emplace();
      }
      const int chunkCount = (*scatterCounts)[chunkKey];
      if (chunkCount >= rule.Scatter.MaxPerChunk)
      {
        continue;
      }
    }
    sink.WriteVoxel(pos, blockId);
    if (rule.Scatter.MaxPerChunk > 0)
    {
      ++(*scatterCounts)[chunkKey];
    }
    ++placed;
    minY = std::min(minY, pos.y);
    maxY = std::max(maxY, pos.y);
  }

  if (placed <= 0)
  {
    return false;
  }
  ctx.AccumulateDirtyColumn(minY, maxY);
  return true;
}

WorldGenWriteExtent GetPrefabWriteExtent(const UObjectLibrary *objects,
                                         const std::string &name,
                                         int anchor_search_radius)
{
  WorldGenWriteExtent extent;
  const auto prefab = objects ? objects->GetShared(name) : nullptr;
  if (!prefab)
  {
    return extent;
  }
  const int64_t search = std::max(0, anchor_search_radius);
  for (const auto &voxel : prefab->voxels)
  {
    const auto x = static_cast<int64_t>(voxel.offset.x) - prefab->anchor.x;
    const auto z = static_cast<int64_t>(voxel.offset.z) - prefab->anchor.z;
    extent.Include({x - search, x + search, z - search, z + search});
  }
  return extent;
}

WorldGenWriteExtent GetPrefabWriteExtent(const WorldGenContext &ctx,
                                         const std::string &name, int search)
{
  return GetPrefabWriteExtent(ctx.Objects, name, search);
}

WorldGenWriteExtent GetPrefabWriteExtent(const WorldGenWriteInputView &input,
                                         const std::string &name, int search)
{
  return GetPrefabWriteExtent(input.Objects, name, search);
}

std::optional<WorldGenWriteExtent>
GetObjectFeatureWriteExtent(const WorldGenContext &ctx, ObjectFeaturePool pool)
{
  return ReadFeatureWriteExtent(ctx, GetActiveObjectFeatures(ctx), pool);
}

std::optional<WorldGenWriteExtent>
GetObjectFeatureWriteExtent(const WorldGenWriteInputView &input,
                            ObjectFeaturePool pool)
{
  return ReadFeatureWriteExtent(input, input.Features, pool);
}

void RegisterBuiltinObjectFeaturePlacementStrategies()
{
  EnsureBuiltinFeaturePlacementStrategies();
}

bool CanPlaceObjectAt(const WorldGenContext &ctx, const std::string &prefabName,
                      glm::ivec3 anchorWorldPos)
{
  if (!ctx.Objects)
  {
    return false;
  }
  const auto prefabOwned = ctx.Objects->GetShared(prefabName);
  const WorldObjectDefinition *prefab = prefabOwned.get();
  return prefab ? CanPlaceObjectAt(ctx.World, *prefab, anchorWorldPos) : false;
}

bool PlaceObjectAt(WorldGenContext &ctx, const std::string &prefabName,
                   glm::ivec3 anchorWorldPos, int surfaceY)
{
  if (!ctx.Objects)
  {
    return false;
  }
  const auto prefabOwned = ctx.Objects->GetShared(prefabName);
  const WorldObjectDefinition *prefab = prefabOwned.get();
  if (!prefab)
  {
    return false;
  }
  const int maxScanY =
      ComputeMaxScanY(surfaceY, ctx.Settings.SeaLevel, ctx.Settings.MaxHeight);
  ObjectVoxelCheckStats checkStats;
  const bool canPlace =
      surfaceY >= 0
          ? CanPlaceObjectAtForWorldGen(ctx.World, ctx.Registry, *prefab,
                                        anchorWorldPos, maxScanY,
                                        ctx.Settings.SeaLevel, &checkStats)
          : CanPlaceObjectAt(ctx.World, *prefab, anchorWorldPos);
  RecordObjectFeaturePlacementCheck(prefabName, checkStats.voxelVisits,
                                    checkStats.surfaceScans);
  if (!canPlace)
  {
    return false;
  }
  UVoxelFeatureSink sink(ctx.World);
  const ObjectPlacementStats stats = PlaceObjectAt(
      ctx.World, ctx.Registry, *prefab, anchorWorldPos, false,
      ObjectWorldGenPlacementOptions{maxScanY, ctx.Settings.SeaLevel},
      [&sink](glm::ivec3 position, BlockId block)
      { sink.WriteVoxel(position, block); });
  if (stats.placedCount == 0)
  {
    return false;
  }
  ctx.AccumulateDirtyColumn(stats.minY, stats.maxY);
  return true;
}

} // namespace cutum
