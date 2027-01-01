#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenPlacementTuning.h"
#include "WorldGen/Features/ObjectFeaturePlacerInternal.h"
#include "WorldGen/Features/ObjectPlacementConstraints.h"
#include "WorldGen/Features/StructureGridRules.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <iostream>
#include <string_view>

namespace cutum
{

namespace
{

bool BiomeMatches(BiomeId biome, const ObjectFeatureRule &rule,
                  const BiomeKey &biomeKey)
{
  const std::string_view key = biomeKey.empty()
                                   ? std::string_view(BiomeIdToString(biome))
                                   : std::string_view(biomeKey);
  for (const BiomeKey &allowedKey : rule.BiomeKeys)
  {
    if (allowedKey == key)
    {
      return true;
    }
  }
  if (!biomeKey.empty())
  {
    return false;
  }
  for (BiomeId allowedBiome : rule.Biomes)
  {
    if (allowedBiome == biome)
    {
      return true;
    }
  }
  return false;
}

bool SubBiomeMatches(SubBiomeId subBiome,
                     const std::vector<SubBiomeId> &allowed)
{
  if (allowed.empty())
  {
    return true;
  }
  for (SubBiomeId allowedSub : allowed)
  {
    if (allowedSub == subBiome)
    {
      return true;
    }
  }
  return false;
}

float SubBiomePoolWeightMultiplier(const WorldGenPack &pack,
                                   SubBiomeId subBiome, BiomeId biome,
                                   ObjectFeaturePool pool)
{
  const std::string biomeId = BiomeIdToString(biome);
  const BiomePackDefinition *packDef =
      UWorldGenPack::BiomeDefinitionFor(pack, biomeId);
  if (packDef && packDef->SubBiomes.count(SubBiomeIdToString(subBiome)) > 0)
  {
    return UWorldGenPack::SubBiomePoolWeightMultiplier(pack, biomeId, subBiome,
                                                       pool);
  }
  return 1.0f;
}

int FloorDiv(int value, int divisor) noexcept
{
  int quotient = value / divisor;
  if (value % divisor < 0)
  {
    --quotient;
  }
  return quotient;
}

bool PassesNoiseDensityGate(int x, int z, uint32_t seed, int spacing,
                            float densityMultiplier, uint32_t ruleSeedOffset,
                            uint32_t poolSeedOffset)
{
  const int effectiveSpacing = EffectiveSpacing(spacing, densityMultiplier);
  if (effectiveSpacing <= 0)
  {
    return false;
  }
  const uint32_t columnHash =
      FeatureHash(x, z, seed + poolSeedOffset + ruleSeedOffset);
  if (columnHash % static_cast<uint32_t>(effectiveSpacing) != 0U)
  {
    return false;
  }
  const float noise = NormalizedFBM2D(
      static_cast<float>(x) * 0.02f, static_cast<float>(z) * 0.02f,
      seed + poolSeedOffset + ruleSeedOffset, 2, 0.5f, 2.0f);
  return (noise + 1.0f) * 0.5f > 0.28f;
}

bool PassesSpatialFloraCandidateGate(
    int x, int z, uint32_t seed, int spacing, float densityMultiplier,
    uint32_t ruleSeedOffset, uint32_t poolSeedOffset,
    const FeatureDistributionProfile &distribution)
{
  const int effectiveSpacing = EffectiveSpacing(spacing, densityMultiplier);
  if (effectiveSpacing <= 0 || effectiveSpacing == INT_MAX)
  {
    return false;
  }
  const int cellSize = std::clamp(static_cast<int>(std::floor(std::sqrt(
                                      static_cast<float>(effectiveSpacing)))),
                                  3, 16);
  const int cellX = FloorDiv(x, cellSize);
  const int cellZ = FloorDiv(z, cellSize);
  const uint32_t cellHash =
      FeatureHash(cellX, cellZ, seed + poolSeedOffset + ruleSeedOffset);
  const int candidateX =
      cellX * cellSize +
      static_cast<int>(cellHash % static_cast<uint32_t>(cellSize));
  const uint32_t zHash = FeatureHash(
      cellX, cellZ, seed + poolSeedOffset + ruleSeedOffset + 0x68bc21ebU);
  const int candidateZ =
      cellZ * cellSize +
      static_cast<int>(zHash % static_cast<uint32_t>(cellSize));
  if (x != candidateX || z != candidateZ)
  {
    return false;
  }

  const int cellArea = cellSize * cellSize;
  uint32_t acceptance = static_cast<uint32_t>(
      std::clamp(static_cast<int>((static_cast<int64_t>(cellArea) * 10000) /
                                  effectiveSpacing),
                 0, 10000));
  if (distribution.RegionalNoiseScale > 0.0f &&
      (distribution.MinDensityMultiplier != 1.0f ||
       distribution.MaxDensityMultiplier != 1.0f))
  {
    const float regionalNoise =
        NormalizedFBM2D(static_cast<float>(x) * distribution.RegionalNoiseScale,
                        static_cast<float>(z) * distribution.RegionalNoiseScale,
                        seed + poolSeedOffset + 0x4f1bbcdcU, 2, 0.5f, 2.0f);
    const float regional01 =
        Smoothstep(0.18f, 0.82f, (regionalNoise + 1.0f) * 0.5f);
    const float regionalMultiplier = distribution.MinDensityMultiplier +
                                     (distribution.MaxDensityMultiplier -
                                      distribution.MinDensityMultiplier) *
                                         regional01;
    acceptance = static_cast<uint32_t>(std::clamp(
        std::lround(static_cast<double>(acceptance) * regionalMultiplier), 0L,
        10000L));
  }
  const uint32_t acceptanceHash = FeatureHash(
      cellX, cellZ, seed + poolSeedOffset + ruleSeedOffset + 0x5bd1e995U);
  if (acceptanceHash % 10000U >= acceptance)
  {
    return false;
  }

  const float noise = NormalizedFBM2D(
      static_cast<float>(x) * 0.02f, static_cast<float>(z) * 0.02f,
      seed + poolSeedOffset + ruleSeedOffset, 2, 0.5f, 2.0f);
  return (noise + 1.0f) * 0.5f > 0.28f;
}

struct PoolCandidate
{
  const ObjectFeatureRule *Rule{nullptr};
  int Weight{0};
};

class UPoolCandidateBuffer
{
public:
  static constexpr size_t kInlineCap = 64;

  void Push(const ObjectFeatureRule *rule, int weight)
  {
    if (!UseOverflow)
    {
      if (Count < kInlineCap)
      {
        Inline[Count++] = {rule, weight};
        return;
      }
      Overflow.reserve(kInlineCap * 2);
      for (size_t i = 0; i < Count; ++i)
      {
        Overflow.push_back(Inline[i]);
      }
      UseOverflow = true;
    }
    Overflow.push_back({rule, weight});
  }

  bool Empty() const noexcept
  {
    return UseOverflow ? Overflow.empty() : Count == 0;
  }

  const PoolCandidate *Data() const noexcept
  {
    return UseOverflow ? Overflow.data() : Inline.data();
  }

  size_t Size() const noexcept { return UseOverflow ? Overflow.size() : Count; }

private:
  std::array<PoolCandidate, kInlineCap> Inline{};
  size_t Count{0};
  bool UseOverflow{false};
  GenerationVector<PoolCandidate> Overflow;
};

bool EvaluateRuleCandidate(
    WorldGenContext &ctx, const WorldGenPack &pack, int x, int z, int surfaceY,
    BiomeId biome, SubBiomeId subBiome, float subMul,
    const ObjectFeatureRule &rule, size_t ruleIndex, ObjectFeaturePool pool,
    uint32_t seed, uint32_t pickSeedOffset, bool useChanceOnly,
    float densityMultiplier, const BiomeKey &biomeKey,
    const std::string &lookupBiomeKey, bool hasLandSurface,
    const PlacementSurfaceInfo &landSurface, bool v3Flora,
    bool biomeHasProceduralTree, bool v3Trees,
    const FeatureDistributionProfile &v3Distribution,
    const FeatureDistributionProfile *distribution,
    const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &diagnosticCatalog,
    UPoolCandidateBuffer &candidates)
{
  if (v3Flora && biomeHasProceduralTree &&
      rule.Mode == ObjectFeatureRuleMode::Object &&
      rule.ObjectName.rfind(v3Trees ? "tree_" : "bush_", 0) == 0)
  {
    return false;
  }
  if (ctx.Settings.WorldGenProfileVersion < 2 &&
      (rule.Surface.Kind == SurfaceConstraintKind::WaterSurface ||
       rule.Surface.Kind == SurfaceConstraintKind::UnderwaterFloor ||
       rule.Mode == ObjectFeatureRuleMode::ProceduralTree ||
       rule.Mode == ObjectFeatureRuleMode::ProceduralShrub))
  {
    return false;
  }
  if (!BiomeMatches(biome, rule, biomeKey) ||
      !SubBiomeMatches(subBiome, rule.SubBiomes))
  {
    return false;
  }

  const std::string &ruleFeatureKey =
      rule.Mode == ObjectFeatureRuleMode::ScatterBlocks ? rule.Scatter.BlockName
                                                        : rule.ObjectName;
  ObjectFeatureRuleCounters *ruleProfile =
      BeginObjectFeatureRuleEvaluation(pool, ruleIndex, diagnosticCatalog);
  UObjectFeatureEvaluationScope evaluationScope(ruleProfile);

  const uint32_t h = FeatureHash(x, z, seed + rule.SeedOffset);
  if (useChanceOnly)
  {
    const int chance = EffectiveChance(rule.ChancePerColumn, densityMultiplier);
    if (chance <= 0 || h % static_cast<uint32_t>(chance) != 0)
    {
      return false;
    }
  }
  else
  {
    const bool floraPool = ctx.Settings.WorldGenProfileVersion >= 2 &&
                           (pool == ObjectFeaturePool::Vegetation ||
                            pool == ObjectFeaturePool::GroundCover);
    const bool passes =
        floraPool ? PassesSpatialFloraCandidateGate(
                        x, z, seed, rule.Spacing, densityMultiplier,
                        rule.SeedOffset, pickSeedOffset,
                        v3Flora        ? v3Distribution
                        : distribution ? *distribution
                                       : FeatureDistributionProfile{})
                  : PassesNoiseDensityGate(x, z, seed, rule.Spacing,
                                           densityMultiplier, rule.SeedOffset,
                                           pickSeedOffset);
    if (!passes)
    {
      return false;
    }
  }

  int ecologySurfaceY = surfaceY;
  if (rule.Surface.Kind == SurfaceConstraintKind::WaterSurface)
  {
    glm::ivec3 waterAnchor;
    if (!FindWaterSurfaceAnchorForPlacement(ctx, x, z, waterAnchor,
                                            rule.Surface.NearWaterRadius))
    {
      return false;
    }
    ecologySurfaceY = waterAnchor.y - 1;
  }
  else if (rule.Surface.Kind == SurfaceConstraintKind::UnderwaterFloor)
  {
    glm::ivec3 underwaterAnchor;
    if (!FindUnderwaterFloorAnchorForPlacement(ctx, x, z, underwaterAnchor))
    {
      return false;
    }
    ecologySurfaceY = underwaterAnchor.y - 1;
  }
  else
  {
    if (!hasLandSurface)
    {
      return false;
    }
    ecologySurfaceY = landSurface.topSolidY;
    if ((pool == ObjectFeaturePool::Vegetation ||
         pool == ObjectFeaturePool::GroundCover) &&
        IsTreeVegetationBlock(ctx.Registry, ctx.World.GetBlock(glm::ivec3(
                                                x, ecologySurfaceY, z))))
    {
      return false;
    }
  }
  if (rule.Surface.Kind != SurfaceConstraintKind::WaterSurface &&
      rule.Surface.Kind != SurfaceConstraintKind::UnderwaterFloor &&
      !SatisfiesSurfaceConstraint(ctx, rule.Surface, ruleFeatureKey, x, z,
                                  ecologySurfaceY))
  {
    return false;
  }
  if (rule.Mode == ObjectFeatureRuleMode::ScatterBlocks)
  {
    if (rule.Scatter.BlockName.empty() ||
        ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                  rule.Scatter.BlockName) == BLOCK_AIR)
    {
      return false;
    }
  }
  else if (rule.Mode == ObjectFeatureRuleMode::Object &&
           (!ctx.Objects || !ctx.Objects->GetShared(rule.ObjectName)))
  {
    if (pool == ObjectFeaturePool::Decoration &&
        diagnosticCatalog->MarkMissing(ruleIndex))
    {
      std::cerr << "ObjectFeaturePlacer: missing decoration prefab '"
                << rule.ObjectName << "'" << std::endl;
    }
    return false;
  }

  const FeatureEcologyProfile &ecology = rule.Ecology;
  if (!ecology.AllowsElevation(ecologySurfaceY, ctx.Settings.SeaLevel))
  {
    return false;
  }
  if (ecology.HasTemperatureRange || ecology.HasMoistureRange)
  {
    const ClimateSample climate = SampleClimate(x, z, seed);
    if ((ecology.HasTemperatureRange &&
         (climate.temperature < ecology.TemperatureMin ||
          climate.temperature > ecology.TemperatureMax)) ||
        (ecology.HasMoistureRange && (climate.moisture < ecology.MoistureMin ||
                                      climate.moisture > ecology.MoistureMax)))
    {
      return false;
    }
  }
  if (ecology.MaxSlope > 0.0f)
  {
    const SurfaceConstraintKind surfaceKind = rule.Surface.Kind;
    const bool underwaterRule =
        surfaceKind == SurfaceConstraintKind::UnderwaterFloor ||
        surfaceKind == SurfaceConstraintKind::WaterSurface;
    const float gradient =
        underwaterRule
            ? SampleStructureSurfaceGradient(ctx, x, z, ecologySurfaceY)
            : SampleLandSurfaceGradient(ctx, x, z, ecologySurfaceY);
    if (gradient > ecology.MaxSlope)
    {
      return false;
    }
  }

  const float packMul =
      UWorldGenPack::FeatureWeightMultiplier(pack, lookupBiomeKey, ruleFeatureKey);
  if (packMul <= 0.0f)
  {
    return false;
  }
  const int weight = std::max(
      1, static_cast<int>(static_cast<float>(std::max(1, rule.Weight)) *
                          subMul * packMul));
  candidates.Push(&rule, weight);
  if (ruleProfile)
  {
    ++ruleProfile->candidates;
  }
  return true;
}

bool TryPlaceObjectPool(
    WorldGenContext &ctx, const ObjectFeatureConfig &catalog, int x, int z,
    int surfaceY, BiomeId biome, const std::vector<ObjectFeatureRule> &rules,
    ObjectFeaturePool pool, uint32_t pickSeedOffset, bool useChanceOnly,
    bool requireTreesEnabled, float densityMultiplier, const BiomeKey &biomeKey,
    const FeatureDistributionProfile *distribution = nullptr)
{
  if ((requireTreesEnabled && !ctx.Settings.EnableTrees) || rules.empty())
  {
    return false;
  }
  const WorldGenPack &pack = ctx.ActivePack();
  const auto diagnosticCatalog =
      pool == ObjectFeaturePool::Decoration
          ? catalog.Diagnostics.Get(catalog.Decoration)
          : nullptr;

  UPoolCandidateBuffer candidates;
  const uint32_t seed = ctx.Settings.Seed;
  const SubBiomeId subBiome = SubBiomeFor(x, z, biome, seed);
  const float subMul =
      biomeKey.empty()
          ? SubBiomePoolWeightMultiplier(pack, subBiome, biome, pool)
          : 1.0f;
  std::string legacyBiomeKey;
  if (biomeKey.empty())
  {
    legacyBiomeKey = BiomeIdToString(biome);
  }
  const std::string &lookupBiomeKey =
      biomeKey.empty() ? legacyBiomeKey : biomeKey;

  PlacementSurfaceInfo landSurface;
  const bool hasLandSurface =
      IsColumnReadyForPlantFeatures(ctx, x, z, surfaceY, landSurface);

  const bool v3Trees = ctx.Settings.WorldGenProfileVersion >= 3 &&
                       pool == ObjectFeaturePool::Vegetation;
  const bool v3Shrubs = ctx.Settings.WorldGenProfileVersion >= 3 &&
                        pool == ObjectFeaturePool::GroundCover;
  const bool v3Flora = v3Trees || v3Shrubs;
  bool biomeHasProceduralTree = false;
  FeatureDistributionProfile v3Distribution;
  if (v3Flora)
  {
    const ObjectFeatureRuleMode procedural =
        v3Trees ? ObjectFeatureRuleMode::ProceduralTree
                : ObjectFeatureRuleMode::ProceduralShrub;
    for (const ObjectFeatureRule &r : rules)
    {
      if (r.Mode == procedural && BiomeMatches(biome, r, biomeKey))
      {
        biomeHasProceduralTree = true;
        break;
      }
    }
    if (distribution)
    {
      v3Distribution = *distribution;
    }
    if (v3Trees)
    {
      v3Distribution.RegionalNoiseScale = 0.0045f;
      v3Distribution.MinDensityMultiplier = 0.10f;
      v3Distribution.MaxDensityMultiplier = 2.4f;
    }
    else
    {
      v3Distribution.RegionalNoiseScale = 0.011f;
      v3Distribution.MinDensityMultiplier = 0.04f;
      v3Distribution.MaxDensityMultiplier = 3.0f;
    }
  }

  for (size_t ruleIndex = 0; ruleIndex < rules.size(); ++ruleIndex)
  {
    EvaluateRuleCandidate(ctx, pack, x, z, surfaceY, biome, subBiome, subMul,
                          rules[ruleIndex], ruleIndex, pool, seed,
                          pickSeedOffset, useChanceOnly, densityMultiplier,
                          biomeKey, lookupBiomeKey, hasLandSurface, landSurface,
                          v3Flora, biomeHasProceduralTree, v3Trees,
                          v3Distribution, distribution, diagnosticCatalog,
                          candidates);
  }

  if (candidates.Empty())
  {
    return false;
  }

  int totalWeight = 0;
  const PoolCandidate *candData = candidates.Data();
  const size_t candCount = candidates.Size();
  for (size_t i = 0; i < candCount; ++i)
  {
    totalWeight += candData[i].Weight;
  }
  int pick = static_cast<int>(FeatureHash(x, z, seed + pickSeedOffset) %
                              static_cast<uint32_t>(totalWeight));
  const ObjectFeatureRule *chosen = candData[0].Rule;
  for (size_t i = 0; i < candCount; ++i)
  {
    pick -= candData[i].Weight;
    if (pick < 0)
    {
      chosen = candData[i].Rule;
      break;
    }
  }

  int strategySurfaceY = surfaceY;
  if (chosen->Surface.Kind == SurfaceConstraintKind::WaterSurface)
  {
    glm::ivec3 anchor;
    if (!FindWaterSurfaceAnchorForPlacement(ctx, x, z, anchor,
                                            chosen->Surface.NearWaterRadius))
    {
      return false;
    }
    strategySurfaceY = anchor.y - 1;
  }
  else if (chosen->Surface.Kind == SurfaceConstraintKind::UnderwaterFloor)
  {
    glm::ivec3 anchor;
    if (!FindUnderwaterFloorAnchorForPlacement(ctx, x, z, anchor))
    {
      return false;
    }
    strategySurfaceY = anchor.y - 1;
  }
  else
  {
    if (!hasLandSurface)
    {
      return false;
    }
    strategySurfaceY = landSurface.topSolidY;
  }

  EnsureBuiltinFeaturePlacementStrategies();
  const auto strategy =
      UObjectFeaturePlacementStrategyRegistry::Find(chosen->Mode);
  if (!IsObjectFeatureDiagnosticsEnabled() ||
      pool != ObjectFeaturePool::Decoration)
  {
    return strategy && strategy->Place(ctx, x, z, strategySurfaceY, *chosen);
  }
  const size_t chosenIndex = static_cast<size_t>(chosen - rules.data());
  const std::string &chosenKey =
      chosen->Mode == ObjectFeatureRuleMode::ScatterBlocks
          ? chosen->Scatter.BlockName
          : chosen->ObjectName;
  auto &profile =
      *BindObjectFeatureDiagnosticRule(diagnosticCatalog, chosenIndex);
  ++profile.placementAttempts;
  USelectedFeatureProfileScope selected(&profile, chosenKey);
  const auto placementStart = std::chrono::steady_clock::now();
  const bool placed =
      strategy && strategy->Place(ctx, x, z, strategySurfaceY, *chosen);
  profile.placementMs += std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - placementStart)
                             .count();
  if (placed)
  {
    ++profile.placed;
  }
  return placed;
}

} // namespace

int EffectiveSpacing(int spacing, float density) noexcept
{
  if (density <= 0.0f)
  {
    return INT_MAX;
  }
  if (spacing <= 0)
  {
    return spacing;
  }
  const float multiplier = std::max(0.25f, 2.0f - density);
  return std::max(1,
                  static_cast<int>(static_cast<float>(spacing) * multiplier));
}

int EffectiveChance(int chancePerColumn, float density) noexcept
{
  if (density <= 0.0f)
  {
    return INT_MAX;
  }
  if (chancePerColumn <= 0)
  {
    return chancePerColumn;
  }
  const float multiplier = std::max(0.25f, 2.0f - density);
  return std::max(
      1, static_cast<int>(static_cast<float>(chancePerColumn) * multiplier));
}

bool TryPlaceVegetationFeatures(WorldGenContext &ctx, int x, int z,
                                int surfaceY, BiomeId biome,
                                const BiomeKey &biomeKey)
{
  if (!UObjectFeatureConfigStorage::IsLoaded())
  {
    static bool warnedMissingFeatures = false;
    if (!warnedMissingFeatures)
    {
      std::cerr << "object_features missing, vegetation disabled" << std::endl;
      warnedMissingFeatures = true;
    }
    return false;
  }
  if (!ctx.Settings.EnableTrees)
  {
    return false;
  }
  PlacementSurfaceInfo placementSurface;
  if (!IsColumnReadyForPlantFeatures(ctx, x, z, surfaceY, placementSurface))
  {
    return false;
  }
  if (biome == BiomeId::Hills &&
      !HillsVegetationAllowed(placementSurface.topSolidY, ctx.Settings.SeaLevel,
                              ctx.Settings.MaxHeight))
  {
    return false;
  }
  const auto &cfg = GetActiveObjectFeatures(ctx);
  return TryPlaceObjectPool(ctx, cfg, x, z, surfaceY, biome, cfg.Vegetation,
                            ObjectFeaturePool::Vegetation, 5000, false, true,
                            ctx.Settings.Tuning.vegetationDensity, biomeKey,
                            &cfg.VegetationDistribution);
}

bool TryPlaceGroundCoverFeatures(WorldGenContext &ctx, int x, int z,
                                 int surfaceY, BiomeId biome,
                                 bool skipIfTreeNearby,
                                 const BiomeKey &biomeKey)
{
  if (skipIfTreeNearby && ctx.Settings.WorldGenProfileVersion < 2)
  {
    return false;
  }
  if (!UObjectFeatureConfigStorage::IsLoaded() ||
      !ctx.Settings.EnableGroundCover)
  {
    return false;
  }
  const auto &cfg = GetActiveObjectFeatures(ctx);
  return TryPlaceObjectPool(
      ctx, cfg, x, z, surfaceY, biome, cfg.GroundCover,
      ObjectFeaturePool::GroundCover, 5500, false, true,
      ctx.Settings.Tuning.vegetationDensity * 0.85f, biomeKey,
      &cfg.GroundCoverDistribution);
}

bool TryPlaceDecorationFeatures(WorldGenContext &ctx, int x, int z,
                                int surfaceY, BiomeId biome,
                                const BiomeKey &biomeKey)
{
  if (!UObjectFeatureConfigStorage::IsLoaded() ||
      !ctx.Settings.EnableDecoration)
  {
    return false;
  }
  const auto &cfg = GetActiveObjectFeatures(ctx);
  return TryPlaceObjectPool(ctx, cfg, x, z, surfaceY, biome, cfg.Decoration,
                            ObjectFeaturePool::Decoration, 6000, false, false,
                            ctx.Settings.Tuning.decorationDensity, biomeKey);
}

bool TryPlaceStructureFeatures(WorldGenContext &ctx, int x, int z, int surfaceY,
                               BiomeId biome, const BiomeKey &biomeKey)
{
  if (!UObjectFeatureConfigStorage::IsLoaded() ||
      !ctx.Settings.EnableStructures)
  {
    return false;
  }

  const ObjectFeatureConfig &cfg = GetActiveObjectFeatures(ctx);
  const int cellSize = std::max(16, cfg.structureCellSize);
  const int cellX = (x >= 0 ? x : x - cellSize + 1) / cellSize;
  const int cellZ = (z >= 0 ? z : z - cellSize + 1) / cellSize;
  const int anchorX = cellX * cellSize + cellSize / 2;
  const int anchorZ = cellZ * cellSize + cellSize / 2;
  if (x != anchorX || z != anchorZ)
  {
    return false;
  }

  const int spacingCells =
      std::max(1, cfg.structureMinSpacing / std::max(1, cellSize));
  if (!ShouldEvaluateStructureCell(cellX, cellZ, spacingCells,
                                   ctx.Settings.StructureGridV2))
  {
    return false;
  }

  const int chance = EffectiveChance(cfg.structureChancePerCell,
                                     ctx.Settings.Tuning.structureDensity);
  const uint32_t h = FeatureHash(cellX, cellZ, ctx.Settings.Seed + 7000);
  if (chance <= 0 || h % static_cast<uint32_t>(chance) != 0)
  {
    return false;
  }

  constexpr float kMaxStructureSurfaceGradient = 5.5f;
  if (SampleStructureSurfaceGradient(ctx, x, z, surfaceY) >
      kMaxStructureSurfaceGradient)
  {
    return false;
  }

  return TryPlaceObjectPool(ctx, cfg, x, z, surfaceY, biome, cfg.Structures,
                            ObjectFeaturePool::Structures, 7001, true, false,
                            ctx.Settings.Tuning.structureDensity, biomeKey);
}

} // namespace cutum
