#include "WorldGen/Sampling/BiomeSampler.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Features/RiverField.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include "WorldGen/Sampling/OverworldHeightSampler.h"
#include "WorldGen/Sampling/TerrainClimateMapper.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

namespace
{

const BiomePackDefinition *BiomeDefinitionForHandle(BiomeHandle handle)
{
  const WorldGenPack &pack = UWorldGenPack::Get();
  if (!pack.BiomeRegistry)
  {
    return nullptr;
  }
  const BiomeKey *key = pack.BiomeRegistry->Key(handle);
  if (!key)
  {
    return nullptr;
  }
  const auto it = pack.Biomes.find(*key);
  return it == pack.Biomes.end() ? nullptr : &it->second;
}

BiomeHeightProfile BiomeHeightProfileForHandle(BiomeHandle handle)
{
  if (const BiomePackDefinition *definition = BiomeDefinitionForHandle(handle))
  {
    return definition->Height;
  }
  const BiomeId builtin = BiomeIdFromString(BiomeKeyRefForHandle(handle).Get());
  if (builtin != BiomeId::Invalid)
  {
    return BiomeHeightProfileFor(builtin);
  }
  return {};
}

int LocalCoarseHeightRange(int x, int z, const CoarseHeightCallback &getCoarseY)
{
  if (!getCoarseY)
  {
    return 99;
  }
  const int center = getCoarseY(x, z);
  int minY = center;
  int maxY = center;
  constexpr int kDx[] = {-1, 1, 0, 0};
  constexpr int kDz[] = {0, 0, -1, 1};
  for (int i = 0; i < 4; ++i)
  {
    const int ny = getCoarseY(x + kDx[i], z + kDz[i]);
    minY = std::min(minY, ny);
    maxY = std::max(maxY, ny);
  }
  return maxY - minY;
}

float FlatTerrainJitterScale(int localCoarseRange, float climateErosion)
{
  float scale = 1.0f;
  if (localCoarseRange <= 2)
  {
    scale = climateErosion > 0.6f ? 0.50f : 0.70f;
  }
  else if (localCoarseRange <= 4)
  {
    scale = 0.55f;
  }
  if (climateErosion < 0.4f)
  {
    scale = std::max(scale, 0.80f);
  }
  return scale;
}

int FillMicroDepressions(int x, int z, int y, int localCoarseRange,
                         const CoarseHeightCallback &getCoarseY,
                         float climateErosion)
{
  if (!getCoarseY || localCoarseRange > 3 || climateErosion < 0.70f)
  {
    return y;
  }
  int minNeighbor = getCoarseY(x, z);
  int maxNeighbor = minNeighbor;
  for (int dz = -1; dz <= 1; ++dz)
  {
    for (int dx = -1; dx <= 1; ++dx)
    {
      if (dx == 0 && dz == 0)
      {
        continue;
      }
      const int ny = getCoarseY(x + dx, z + dz);
      minNeighbor = std::min(minNeighbor, ny);
      maxNeighbor = std::max(maxNeighbor, ny);
    }
  }
  if (y < minNeighbor)
  {
    return minNeighbor;
  }
  if (localCoarseRange <= 1 && climateErosion > 0.85f && y > maxNeighbor + 2)
  {
    return maxNeighbor + 2;
  }
  return y;
}

int ClampToFlatPlateau(int x, int z, int y, int localCoarseRange,
                       const CoarseHeightCallback &getCoarseY,
                       float climateErosion)
{
  if (!getCoarseY || localCoarseRange > 2 || climateErosion <= 0.90f)
  {
    return y;
  }
  int minY = getCoarseY(x, z);
  for (int dz = -1; dz <= 1; ++dz)
  {
    for (int dx = -1; dx <= 1; ++dx)
    {
      const int ny = getCoarseY(x + dx, z + dz);
      minY = std::min(minY, ny);
    }
  }
  if (y < minY)
  {
    return minY;
  }
  return y;
}

int ApplyRiverCarve(int x, int z, int surfaceY, const BiomeWeightSet &weights,
                    const ProceduralSettings &settings, int localCoarseRange,
                    int worldgenProfileVersion)
{
  if (worldgenProfileVersion >= 2)
  {
    if (surfaceY <= settings.SeaLevel + 2 || localCoarseRange <= 2)
    {
      return surfaceY;
    }
    const ClimateSample climate = SampleClimate(x, z, settings.Seed);
    const PackValleysConfig &valleys = UWorldGenPack::ValleysConfig();
    if (valleys.Loaded && !valleys.Enabled)
    {
      return surfaceY;
    }
    const float noiseScale = valleys.Loaded ? valleys.RiverNoiseScale : 0.008f;
    const float river = SampleRiverChannelStrength(
        x, z, settings.Seed, noiseScale, settings.Tuning.riverWidth,
        climate.erosion, climate.weirdness);
    const float wetness = Smoothstep(0.24f, 0.68f, climate.moisture);
    const float strength = river * (0.2f + wetness * 0.8f);
    const int targetY = std::max(settings.MinHeight + 2, settings.SeaLevel - 2);
    const int depth = static_cast<int>(
        std::floor(strength * static_cast<float>(surfaceY - targetY)));
    return std::max(targetY, surfaceY - depth);
  }

  const float forest = BiomeWeightFor(weights, BiomeId::Forest);
  const float plains = BiomeWeightFor(weights, BiomeId::Plains);
  const float humid = forest + plains;
  const ClimateSample climate = SampleClimate(x, z, settings.Seed);
  const float pv = PeaksAndValleys(climate.weirdness);
  const float valleyBoost = pv < 0.35f ? 1.25f : 1.0f;
  const float riverNoise = NormalizedFBM2D(static_cast<float>(x) * 0.008f,
                                           static_cast<float>(z) * 0.008f,
                                           settings.Seed + 8801, 2, 0.5f, 2.0f);
  const float riverWidth =
      settings.Tuning.riverWidth * (1.0f - climate.erosion * 0.5f);
  const float river = Smoothstep(0.50f, 0.72f, (riverNoise + 1.0f) * 0.5f) *
                      riverWidth * valleyBoost;
  if (river <= 0.0f || localCoarseRange <= 2)
  {
    return surfaceY;
  }
  if (humid < 0.35f)
  {
    const int dryDepth = static_cast<int>(river * 6.0f);
    return std::max(1, surfaceY - dryDepth);
  }
  const int targetY = std::max(1, settings.SeaLevel - 2);
  const int depth = static_cast<int>(
      std::floor(river * static_cast<float>(surfaceY - targetY)));
  return std::max(targetY, surfaceY - depth);
}

int ApplyErosionLite(int x, int z, int surfaceY, uint32_t seed,
                     const ProceduralSettings &settings,
                     const CoarseHeightCallback &getCoarseY,
                     const BiomeWeightSet &weights, float macroHeight01)
{
  (void)seed;
  if (BiomeWeightFor(weights, BiomeId::Hills) > 0.6f && macroHeight01 > 0.75f)
  {
    return surfaceY;
  }
  const float erosion = std::clamp(settings.Tuning.terrainErosion, 0.0f, 1.0f);
  const float erosionStrength =
      std::clamp(settings.Tuning.erosionStrength, 0.0f, 1.0f);
  const float blendStrength =
      std::clamp(erosion * (0.35f + erosionStrength * 0.65f), 0.0f, 1.0f);
  if (blendStrength <= 0.0f || !getCoarseY)
  {
    return surfaceY;
  }
  const float gradient = SampleCoarseHeightGradient(x, z, getCoarseY);
  if (gradient <= 1.5f + erosion * 2.0f)
  {
    return surfaceY;
  }

  float sum = static_cast<float>(surfaceY);
  float weightSum = 1.0f;
  for (int dz = -1; dz <= 1; ++dz)
  {
    for (int dx = -1; dx <= 1; ++dx)
    {
      if (dx == 0 && dz == 0)
      {
        continue;
      }
      const int neighborY = getCoarseY(x + dx, z + dz);
      const int cheb = std::max(std::abs(dx), std::abs(dz));
      const float w = cheb == 1 ? 2.0f : 1.0f;
      sum += w * static_cast<float>(neighborY);
      weightSum += w;
    }
  }
  const int neighborAvg =
      static_cast<int>(std::floor(sum / std::max(1.0f, weightSum) + 0.5f));
  const float blended = static_cast<float>(surfaceY) * (1.0f - blendStrength) +
                        static_cast<float>(neighborAvg) * blendStrength;
  return std::max(1, static_cast<int>(std::floor(blended + 0.5f)));
}

int BiomeBlendedHeightY(int coarseY, int seaLevel, int minHeight, int maxHeight,
                        const BiomeWeightSet &weights)
{
  float sum = 0.0f;
  float weightSum = 0.0f;
  for (const BiomeBlendEntry &entry : weights.entries)
  {
    const BiomeHeightProfile profile = BiomeHeightProfileForHandle(entry.biome);
    sum +=
        entry.weight * static_cast<float>(ApplyBiomeHeightProfile(
                           coarseY, seaLevel, maxHeight, profile, minHeight));
    weightSum += entry.weight;
  }
  if (weightSum <= 0.0f)
  {
    return std::clamp(coarseY, minHeight + 1, maxHeight);
  }
  return std::clamp(static_cast<int>(std::floor(sum / weightSum + 0.5f)),
                    minHeight + 1, maxHeight);
}

int BiomeBlendedBaseY(int x, int z, int coarseY, const BiomeWeightSet &weights,
                      const ProceduralSettings &settings)
{
  (void)x;
  (void)z;
  float offset = 0.0f;
  for (const BiomeBlendEntry &entry : weights.entries)
  {
    offset += entry.weight *
              BiomeHeightProfileForHandle(entry.biome).baseOffsetBlocks;
  }
  const int y = coarseY + static_cast<int>(std::floor(offset + 0.5f));
  return std::clamp(y, settings.MinHeight + 1, settings.MaxHeight);
}

int SmoothBlendedSurfaceY(int x, int z, int baseY,
                          const BiomeWeightSet &weights,
                          const ProceduralSettings &settings, uint32_t seed,
                          const WorldGenTuning &tuning,
                          const CoarseHeightCallback &getCoarseY,
                          float climateErosion)
{
  (void)seed;
  (void)climateErosion;
  if (!tuning.heightSmoothing || tuning.heightSmoothingRadius <= 0 ||
      !getCoarseY)
  {
    return baseY;
  }
  const int radius = std::clamp(tuning.heightSmoothingRadius, 1, 2);
  float sum = 0.0f;
  float wsum = 0.0f;
  for (int dz = -radius; dz <= radius; ++dz)
  {
    for (int dx = -radius; dx <= radius; ++dx)
    {
      const int cheb = std::max(std::abs(dx), std::abs(dz));
      const float w = cheb == 0 ? 4.0f : cheb == 1 ? 2.0f : 1.0f;
      sum += w * static_cast<float>(getCoarseY(x + dx, z + dz));
      wsum += w;
    }
  }
  const int smoothedCoarse =
      static_cast<int>(std::floor(sum / std::max(1.0f, wsum) + 0.5f));
  return BiomeBlendedBaseY(x, z, smoothedCoarse, weights, settings);
}

} // namespace

float ComputeCoastBeachStrength(int x, int z, int surface_y,
                                const ProceduralSettings &settings,
                                const CoarseHeightCallback &getCoarseY)
{
  const int sea = settings.SeaLevel;
  if (surface_y < sea - 2 || surface_y > sea + 6)
  {
    return 0.0f;
  }
  int wetNeighbors = 0;
  constexpr int kScanRadius = 4;
  for (int dz = -kScanRadius; dz <= kScanRadius; ++dz)
  {
    for (int dx = -kScanRadius; dx <= kScanRadius; ++dx)
    {
      if (dx == 0 && dz == 0)
      {
        continue;
      }
      int ny = sea;
      if (getCoarseY)
      {
        ny = getCoarseY(x + dx, z + dz);
      }
      else
      {
        const float nh = FBM2D(static_cast<float>(x + dx) * 0.01f,
                               static_cast<float>(z + dz) * 0.01f,
                               settings.Seed, 4, 0.5f, 2.0f);
        ny = sea + static_cast<int>((nh - 0.5f) * 6.0f);
      }
      if (ny <= sea - 1)
      {
        ++wetNeighbors;
      }
    }
  }

  constexpr int kMaxNeighbors =
      (kScanRadius * 2 + 1) * (kScanRadius * 2 + 1) - 1;
  const float wetFactor = Smoothstep(0.0f, static_cast<float>(kMaxNeighbors),
                                     static_cast<float>(wetNeighbors));
  const float coastProximity =
      1.0f - Smoothstep(static_cast<float>(sea + 6),
                        static_cast<float>(sea - 2),
                        static_cast<float>(surface_y));
  return wetFactor * coastProximity;
}

int ApplyCoastShelf(int x, int z, int surfaceY,
                    const ProceduralSettings &settings,
                    const CoarseHeightCallback &getCoarseY)
{
  const float beachStrength =
      ComputeCoastBeachStrength(x, z, surfaceY, settings, getCoarseY);
  if (beachStrength <= 0.001f)
  {
    return surfaceY;
  }

  const int sea = settings.SeaLevel;
  const float beachHeight = 2.0f + beachStrength * 2.0f;
  const float targetY =
      static_cast<float>(sea) + beachStrength * beachHeight;
  const float blend = beachStrength * 0.65f;
  const float blended =
      static_cast<float>(surfaceY) * (1.0f - blend) + targetY * blend;
  return std::clamp(static_cast<int>(std::floor(blended + 0.5f)),
                    settings.MinHeight + 1, settings.MaxHeight);
}

float SampleCoarseHeightGradient(int x, int z,
                                 const CoarseHeightCallback &getCoarseY)
{
  if (!getCoarseY)
  {
    return 0.0f;
  }
  const int y = getCoarseY(x, z);
  const int yx = getCoarseY(x + 1, z);
  const int yz = getCoarseY(x, z + 1);
  return static_cast<float>(std::abs(y - yx) + std::abs(y - yz));
}

BiomeHeightProfile BiomeHeightProfileFor(BiomeId biome)
{
  if (const BiomeHeightProfile *packProfile =
          UWorldGenPack::HeightProfileFor(BiomeIdToString(biome)))
  {
    return *packProfile;
  }
  BiomeHeightProfile profile;
  switch (biome)
  {
  case BiomeId::Desert:
    profile.baseOffsetBlocks = -1.f;
    profile.amplitudeMultiplier = 0.55f;
    profile.volatilityMultiplier = 0.35f;
    break;
  case BiomeId::Hills:
    profile.baseOffsetBlocks = 1.f;
    profile.amplitudeMultiplier = 1.05f;
    profile.volatilityMultiplier = 0.50f;
    break;
  case BiomeId::Savanna:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 0.9f;
    profile.volatilityMultiplier = 0.50f;
    break;
  case BiomeId::Foothills:
    profile.baseOffsetBlocks = 1.f;
    profile.amplitudeMultiplier = 1.0f;
    profile.volatilityMultiplier = 0.50f;
    break;
  case BiomeId::Scrubland:
    profile.baseOffsetBlocks = -1.f;
    profile.amplitudeMultiplier = 0.75f;
    profile.volatilityMultiplier = 0.40f;
    break;
  case BiomeId::ColdSteppe:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 0.8f;
    profile.volatilityMultiplier = 0.45f;
    break;
  case BiomeId::Ocean:
    profile.baseOffsetBlocks = -16.f;
    profile.amplitudeMultiplier = 0.9f;
    profile.volatilityMultiplier = 0.4f;
    break;
  case BiomeId::Beach:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 0.65f;
    profile.volatilityMultiplier = 0.2f;
    break;
  case BiomeId::Mountains:
    profile.baseOffsetBlocks = 9.f;
    profile.amplitudeMultiplier = 1.45f;
    profile.volatilityMultiplier = 0.95f;
    break;
  case BiomeId::SnowySlopes:
    profile.baseOffsetBlocks = 7.f;
    profile.amplitudeMultiplier = 1.35f;
    profile.volatilityMultiplier = 0.85f;
    break;
  case BiomeId::JaggedPeaks:
    profile.baseOffsetBlocks = 15.f;
    profile.amplitudeMultiplier = 1.8f;
    profile.volatilityMultiplier = 1.2f;
    break;
  case BiomeId::LushCaves:
  case BiomeId::DripstoneCaves:
  case BiomeId::DeepDark:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 1.f;
    profile.volatilityMultiplier = 0.f;
    break;
  case BiomeId::Forest:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 1.0f;
    profile.volatilityMultiplier = 0.42f;
    break;
  case BiomeId::Tundra:
    profile.baseOffsetBlocks = 1.f;
    profile.amplitudeMultiplier = 0.7f;
    profile.volatilityMultiplier = 0.50f;
    break;
  case BiomeId::Plains:
  default:
    profile.baseOffsetBlocks = 0.f;
    profile.amplitudeMultiplier = 0.85f;
    profile.volatilityMultiplier = 0.35f;
    break;
  }
  return profile;
}

int ApplyBiomeHeightProfile(int coarseY, int seaLevel, int maxHeight,
                            const BiomeHeightProfile &profile, int minHeight)
{
  const float delta = static_cast<float>(coarseY - seaLevel);
  const float scaled =
      delta * profile.amplitudeMultiplier + profile.baseOffsetBlocks;
  const int y = seaLevel + static_cast<int>(std::lround(scaled));
  return std::clamp(y, minHeight + 1, maxHeight);
}

int RefineSurfaceYWithBiomes(int x, int z, int coarseY,
                             const ProceduralSettings &settings, uint32_t seed,
                             const WorldGenTuning &tuning,
                             const CoarseHeightCallback &getCoarseY,
                             const BiomeWeightSet *weights_override,
                             int worldgenProfileVersion)
{
  const BiomeWeightSet weights =
      weights_override
          ? *weights_override
          : BlendedBiomeWeights(x, z, coarseY, settings.SeaLevel,
                                settings.MaxHeight, seed, tuning, getCoarseY,
                                worldgenProfileVersion);
  float volatilityJitter = 0.0f;
  for (const BiomeBlendEntry &entry : weights.entries)
  {
    volatilityJitter +=
        entry.weight *
        BiomeHeightProfileForHandle(entry.biome).volatilityMultiplier;
  }

  int y = tuning.useUnifiedHeightField
              ? BiomeBlendedHeightY(coarseY, settings.SeaLevel,
                                    settings.MinHeight, settings.MaxHeight,
                                    weights)
              : BiomeBlendedBaseY(x, z, coarseY, weights, settings);
  const ClimateSample climate = SampleClimate(x, z, seed);
  y = SmoothBlendedSurfaceY(x, z, y, weights, settings, seed, tuning,
                            getCoarseY, climate.erosion);

  const int localCoarseRange = LocalCoarseHeightRange(x, z, getCoarseY);

  const PackHeightConfig &heightPack = UWorldGenPack::HeightConfig();
  const float jitterScale = heightPack.Loaded ? heightPack.JitterScale : 0.03f;
  const float jitterAmp =
      heightPack.Loaded ? heightPack.JitterAmplitude : tuning.jitterAmplitude;
  const float erosionDamp =
      heightPack.Loaded ? heightPack.JitterErosionDamp : 0.85f;
  const float jitter =
      NormalizedFBM2D(static_cast<float>(x) * jitterScale,
                      static_cast<float>(z) * jitterScale, seed + 77, 2, 0.5f,
                      2.0f) *
      volatilityJitter * jitterAmp *
      FlatTerrainJitterScale(localCoarseRange, climate.erosion) *
      (1.0f - climate.erosion * erosionDamp) * 5.0f;
  y = static_cast<int>(std::floor(static_cast<float>(y) + jitter + 0.5f));

  const float microRolling = NormalizedFBM2D(static_cast<float>(x) * 0.045f,
                                             static_cast<float>(z) * 0.045f,
                                             seed + 8801, 2, 0.5f, 2.0f) *
                             volatilityJitter * 4.2f;
  const float rollingHills = NormalizedFBM2D(static_cast<float>(x) * 0.018f,
                                             static_cast<float>(z) * 0.018f,
                                             seed + 8800, 3, 0.5f, 2.0f) *
                             (0.6f + volatilityJitter * 0.4f) * 6.5f;
  y += static_cast<int>(std::floor(microRolling + rollingHills + 0.5f));

  if (localCoarseRange <= 3 && getCoarseY)
  {
    float neighborSum = static_cast<float>(y);
    float neighborWsum = 1.0f;
    for (int dz = -1; dz <= 1; ++dz)
    {
      for (int dx = -1; dx <= 1; ++dx)
      {
        if (dx == 0 && dz == 0)
        {
          continue;
        }
        neighborSum += static_cast<float>(getCoarseY(x + dx, z + dz));
        neighborWsum += 1.0f;
      }
    }
    const int neighborAvg =
        static_cast<int>(std::floor(neighborSum / neighborWsum + 0.5f));
    y = std::clamp(y, neighborAvg - 2, neighborAvg + 2);
  }

  if (worldgenProfileVersion < 2)
  {
    y = ApplyRiverCarve(x, z, y, weights, settings, localCoarseRange,
                        worldgenProfileVersion);
  }
  y = ApplyCoastShelf(x, z, y, settings, getCoarseY);
  y = FillMicroDepressions(x, z, y, localCoarseRange, getCoarseY,
                           climate.erosion);
  y = ClampToFlatPlateau(x, z, y, localCoarseRange, getCoarseY,
                         climate.erosion);
  const float macroHeight01 =
      std::clamp(OverworldMacroHeight01(x, z, seed), 0.0f, 1.0f);
  y = ApplyErosionLite(x, z, y, seed, settings, getCoarseY, weights,
                       macroHeight01);
  if (worldgenProfileVersion >= 2)
  {
    y = ApplyRiverCarve(x, z, y, weights, settings, localCoarseRange,
                        worldgenProfileVersion);
  }
  return std::clamp(y, settings.MinHeight + 1, settings.MaxHeight);
}

} // namespace cutum
