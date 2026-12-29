#include "WorldGen/Sampling/BiomeSampler.h"
#include "World/Math/BlockTypes.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/ColumnSample.h"
#include "WorldGen/Sampling/OverworldHeightSampler.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace cutum
{

namespace
{

BlockId ResolveSlotBlock(const WorldGenContext &ctx, const std::string &slot,
                         BlockId fallback)
{
  if (slot == "grass")
  {
    return ctx.Blocks.Grass;
  }
  if (slot == "dirt")
  {
    return ctx.Blocks.Dirt;
  }
  if (slot == "sand")
  {
    return ctx.Blocks.Sand != BLOCK_AIR ? ctx.Blocks.Sand : fallback;
  }
  if (slot == "sandstone")
  {
    return ctx.Blocks.Sandstone != BLOCK_AIR ? ctx.Blocks.Sandstone : fallback;
  }
  if (slot == "gravel")
  {
    return ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : fallback;
  }
  if (slot == "snow")
  {
    return ctx.Blocks.Snow != BLOCK_AIR ? ctx.Blocks.Snow : fallback;
  }
  if (slot == "stone")
  {
    return ctx.Blocks.Stone;
  }
  if (const WorldGenSlotSpec *spec = UWorldGenRefs::GetSlot(slot))
  {
    for (const std::string &blockName : spec->BlockNames)
    {
      const BlockId id = ResolvePackScatterBlockId(
          ctx.Registry, ctx.WorldgenOwnerPackId, blockName);
      if (id != BLOCK_AIR)
      {
        return id;
      }
    }
  }
  const BlockId resolved =
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId, slot);
  return resolved != BLOCK_AIR ? resolved : fallback;
}

BiomeSurfaceRule ApplyPackPaletteForKey(const std::string &biomeKey,
                                        BiomeSurfaceRule rule,
                                        const WorldGenContext &ctx)
{
  const BiomePackDefinition *packDef =
      UWorldGenPack::BiomeDefinitionFor(ctx.ActivePack(), biomeKey);
  if (!packDef)
  {
    return rule;
  }
  const bool v3 = ctx.Settings.WorldGenProfileVersion >= 3;
  const std::string &surfaceSlot = v3 && !packDef->SurfaceSlotV3.empty()
                                       ? packDef->SurfaceSlotV3
                                       : packDef->SurfaceSlot;
  const std::string &subsurfaceSlot = v3 && !packDef->SubsurfaceSlotV3.empty()
                                          ? packDef->SubsurfaceSlotV3
                                          : packDef->SubsurfaceSlot;
  if (!surfaceSlot.empty())
  {
    rule.surface = ResolveSlotBlock(ctx, surfaceSlot, rule.surface);
  }
  if (!subsurfaceSlot.empty())
  {
    rule.subsurface = ResolveSlotBlock(ctx, subsurfaceSlot, rule.subsurface);
  }
  return rule;
}

} // namespace

BiomeSurfaceRule UBiomeSampler::SurfaceRule(BiomeId biome,
                                            const WorldGenContext &ctx) const
{
  BiomeSurfaceRule rule;
  switch (biome)
  {
  case BiomeId::Desert:
    rule.surface = ctx.Blocks.Sand;
    rule.subsurface = ctx.Blocks.Sandstone != BLOCK_AIR ? ctx.Blocks.Sandstone
                                                        : ctx.Blocks.Sand;
    break;
  case BiomeId::Tundra:
    rule.surface =
        ctx.Blocks.Snow != BLOCK_AIR ? ctx.Blocks.Snow : ctx.Blocks.Stone;
    rule.subsurface = ctx.Blocks.Dirt;
    break;
  case BiomeId::Hills:
  case BiomeId::Savanna:
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
    break;
  case BiomeId::Foothills:
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Dirt;
    break;
  case BiomeId::Scrubland:
    rule.surface =
        ctx.Blocks.Sand != BLOCK_AIR ? ctx.Blocks.Sand : ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
    break;
  case BiomeId::ColdSteppe:
    rule.surface = ctx.Blocks.Dirt;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Dirt;
    break;
  case BiomeId::Ocean:
    rule.surface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Sand;
    rule.subsurface = ctx.Blocks.Stone;
    break;
  case BiomeId::Beach:
    rule.surface = ctx.Blocks.Sand;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Sand;
    break;
  case BiomeId::Mountains:
    rule.surface = ctx.Blocks.Stone;
    rule.subsurface = ctx.Blocks.Dirt;
    break;
  case BiomeId::SnowySlopes:
    rule.surface =
        ctx.Blocks.Snow != BLOCK_AIR ? ctx.Blocks.Snow : ctx.Blocks.Stone;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Dirt;
    break;
  case BiomeId::JaggedPeaks:
    rule.surface = ctx.Blocks.Stone;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Stone;
    break;
  case BiomeId::Forest:
  case BiomeId::Plains:
  default:
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
    break;
  }
  return ApplyPackPaletteForKey(BiomeIdToString(biome), rule, ctx);
}

BiomeSurfaceRule EvaluateSurfaceRule(int x, int z,
                                     const ColumnSampleContext &sample,
                                     const WorldGenContext &ctx)
{
  if (sample.SpawnSurfaceOverride)
  {
    BiomeSurfaceRule rule;
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
    return rule;
  }

  const BiomeId pick = sample.SurfaceBiome;
  const BiomeId dominant = sample.DominantBiome;
  const int surfaceY = sample.SurfaceY;

  UBiomeSampler biomeLookup(ctx.Settings.Seed, ctx.Settings.Tuning);
  const bool customBiome =
      sample.SurfaceBiomeHandle.IsValid() &&
      BiomeIdFromString(sample.SurfaceBiomeKey) == BiomeId::Invalid;
  BiomeSurfaceRule rule;
  if (pick == BiomeId::Invalid)
  {
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
  }
  else
  {
    rule = biomeLookup.SurfaceRule(pick, ctx);
  }

  if (customBiome)
  {
    rule.surface = ctx.Blocks.Grass;
    rule.subsurface = ctx.Blocks.Dirt;
    rule = ApplyPackPaletteForKey(sample.SurfaceBiomeKey, rule, ctx);
  }

  if (!customBiome && (pick == BiomeId::Hills || dominant == BiomeId::Hills))
  {
    if (sample.MacroHeight01 < 0.88f)
    {
      rule.surface = ctx.Blocks.Grass;
      rule.subsurface = ctx.Blocks.Dirt;
    }
  }

  if (ctx.Settings.FillWater && surfaceY < ctx.Settings.SeaLevel)
  {
    if (rule.surface == ctx.Blocks.Grass)
    {
      rule.surface =
          ctx.Blocks.Sand != BLOCK_AIR ? ctx.Blocks.Sand : ctx.Blocks.Stone;
    }
    if (rule.subsurface == ctx.Blocks.Grass ||
        rule.subsurface == ctx.Blocks.Dirt)
    {
      rule.subsurface = ctx.Blocks.Gravel != BLOCK_AIR
                            ? ctx.Blocks.Gravel
                            : (ctx.Blocks.Sand != BLOCK_AIR ? ctx.Blocks.Sand
                                                            : ctx.Blocks.Stone);
    }
  }

  if (ctx.Settings.FillWater && surfaceY <= ctx.Settings.SeaLevel + 2 &&
      surfaceY >= ctx.Settings.SeaLevel - 1)
  {
    if (sample.CoastFactor > 0.25f)
    {
      rule.surface =
          ctx.Blocks.Sand != BLOCK_AIR ? ctx.Blocks.Sand : rule.surface;
      rule.subsurface =
          ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : rule.subsurface;
    }
  }

  const SubBiomeId sub = SubBiomeFor(x, z, pick, ctx.Settings.Seed);
  const BiomePackDefinition *packDef =
      UWorldGenPack::BiomeDefinitionFor(ctx.ActivePack(), BiomeIdToString(pick));
  if (sample.SurfaceBiomeHandle.IsValid())
  {
    // Dynamic biome sub-biomes are deliberately not cast to legacy enum IDs.
  }
  else if (packDef)
  {
    const auto subIt = packDef->SubBiomes.find(SubBiomeIdToString(sub));
    if (subIt != packDef->SubBiomes.end() &&
        !subIt->second.SubsurfaceSlot.empty())
    {
      rule.subsurface =
          ResolveSlotBlock(ctx, subIt->second.SubsurfaceSlot, rule.subsurface);
    }
  }
  else if (pick == BiomeId::Desert && sub == SubBiomeId::Dunes)
  {
    rule.subsurface = ctx.Blocks.Sandstone != BLOCK_AIR ? ctx.Blocks.Sandstone
                                                        : ctx.Blocks.Sand;
  }
  else if (pick == BiomeId::Forest && sub == SubBiomeId::DenseForest)
  {
    rule.subsurface = ctx.Blocks.Dirt;
  }

  const float erosion =
      std::clamp(ctx.Settings.Tuning.terrainErosion, 0.0f, 1.0f);
  const float spawnDist =
      std::hypot(static_cast<float>(x), static_cast<float>(z));
  if (erosion > 0.2f && sample.MacroHeight01 >= 0.75f && spawnDist > 48.f &&
      sample.SurfaceGradient > 8.0f + erosion * 4.0f)
  {
    rule.surface = ctx.Blocks.Stone;
    rule.subsurface =
        ctx.Blocks.Gravel != BLOCK_AIR ? ctx.Blocks.Gravel : ctx.Blocks.Stone;
  }

  return rule;
}

BiomeSurfaceRule
UBiomeSampler::BlendedSurfaceRule(int x, int z, const BiomeWeightSet &weights,
                                  const WorldGenContext &ctx,
                                  int surfaceY) const
{
  ColumnSampleContext sample;
  sample.SurfaceY = surfaceY;
  sample.Biomes = weights;
  sample.SurfaceBiomeHandle = PickSurfaceBiomeHandle(x, z, weights);
  sample.SurfaceBiomeKey = BiomeKeyRefForHandle(sample.SurfaceBiomeHandle);
  sample.DominantBiome = DominantBiome(weights);
  sample.SurfaceBiome = PickSurfaceBiome(x, z, weights);
  sample.MacroHeight01 =
      std::clamp(OverworldMacroHeight01(x, z, ctx.Settings.Seed), 0.0f, 1.0f);
  sample.SurfaceGradient =
      CoarseHeightFn ? SampleCoarseHeightGradient(x, z, CoarseHeightFn) : 0.0f;
  sample.SpawnSurfaceOverride = ShouldSpawnSurfaceOverride(x, z, ctx.Settings);
  return EvaluateSurfaceRule(x, z, sample, ctx);
}

} // namespace cutum
