#include "WorldGen/Sampling/BiomeSampler.h"
#include "World/Math/BlockTypes.h"
#include "WorldGen/Core/ColumnHash.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include "WorldGen/Sampling/OverworldHeightSampler.h"
#include "WorldGen/Sampling/TerrainClimateMapper.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace cutum
{

namespace
{

float ClimateRangeFitness(float value, const BiomeClimateRange &range)
{
  if (!range.Enabled)
  {
    return 1.0f;
  }
  if (value < range.Min || value > range.Max)
  {
    return 0.0f;
  }
  const float middle = (range.Min + range.Max) * 0.5f;
  const float half = std::max(0.001f, (range.Max - range.Min) * 0.5f);
  return std::max(0.0f, 1.0f - std::fabs(value - middle) / half);
}

float CustomBiomeClimateFitness(const BiomeClimateProfile &profile,
                                const ClimateSample &climate)
{
  if (!profile.Enabled)
  {
    return 0.0f;
  }
  return ClimateRangeFitness(climate.temperature, profile.Temperature) *
         ClimateRangeFitness(climate.moisture, profile.Moisture) *
         ClimateRangeFitness(climate.continentalness, profile.Continentalness) *
         ClimateRangeFitness(climate.erosion, profile.Erosion) *
         ClimateRangeFitness(climate.weirdness, profile.Weirdness) *
         ClimateRangeFitness(climate.ridge, profile.Ridge) * profile.Weight;
}

uint32_t BiomePickHash(int x, int z, uint32_t seed)
{
  return ColumnHash(x, z, seed);
}

} // namespace

int BiomeIndex(BiomeId biome)
{
  switch (biome)
  {
  case BiomeId::Forest:
    return 1;
  case BiomeId::Desert:
    return 2;
  case BiomeId::Hills:
    return 3;
  case BiomeId::Tundra:
    return 4;
  case BiomeId::Savanna:
    return 5;
  case BiomeId::Foothills:
    return 6;
  case BiomeId::Scrubland:
    return 7;
  case BiomeId::ColdSteppe:
    return 8;
  case BiomeId::Ocean:
    return 9;
  case BiomeId::Beach:
    return 10;
  case BiomeId::Mountains:
    return 11;
  case BiomeId::SnowySlopes:
    return 12;
  case BiomeId::JaggedPeaks:
    return 13;
  case BiomeId::LushCaves:
  case BiomeId::DripstoneCaves:
  case BiomeId::DeepDark:
    return 0;
  case BiomeId::Plains:
  default:
    return 0;
  }
}

BiomeId BiomeFromIndex(int index)
{
  switch (index)
  {
  case 1:
    return BiomeId::Forest;
  case 2:
    return BiomeId::Desert;
  case 3:
    return BiomeId::Hills;
  case 4:
    return BiomeId::Tundra;
  case 5:
    return BiomeId::Savanna;
  case 6:
    return BiomeId::Foothills;
  case 7:
    return BiomeId::Scrubland;
  case 8:
    return BiomeId::ColdSteppe;
  case 9:
    return BiomeId::Ocean;
  case 10:
    return BiomeId::Beach;
  case 11:
    return BiomeId::Mountains;
  case 12:
    return BiomeId::SnowySlopes;
  case 13:
    return BiomeId::JaggedPeaks;
  case 0:
  default:
    return BiomeId::Plains;
  }
}

BiomeHandle BiomeHandleForId(BiomeId biome)
{
  if (biome == BiomeId::Invalid)
  {
    return {};
  }
  const WorldGenPack &pack = UWorldGenPack::Get();
  return pack.BiomeRegistry ? pack.BiomeRegistry->Find(BiomeIdToString(biome))
                            : BiomeHandle{};
}

float BiomeWeightFor(const BiomeWeightSet &weights, BiomeId biome)
{
  return weights.Weight(BiomeHandleForId(biome));
}

namespace
{

float AxisFitness(float value, float minV, float maxV)
{
  if (value < minV || value > maxV)
  {
    return 0.0f;
  }
  const float mid = (minV + maxV) * 0.5f;
  const float half = std::max(0.05f, (maxV - minV) * 0.5f);
  return 1.0f - std::fabs(value - mid) / half;
}

float BiomeClimateFitness(BiomeId biome, const ClimateSample &climate,
                          float localHeightNorm, float oceanFactor = 0.0f,
                          float beachFactor = 0.0f, float mountainFactor = 0.0f,
                          float snowySlopeFactor = 0.0f,
                          float jaggedPeakFactor = 0.0f)
{
  switch (biome)
  {
  case BiomeId::Desert:
    return AxisFitness(climate.temperature, 0.65f, 1.0f) *
           AxisFitness(climate.moisture, 0.0f, 0.35f);
  case BiomeId::Tundra:
    return AxisFitness(climate.temperature, 0.0f, 0.25f) *
           AxisFitness(climate.moisture, 0.0f, 0.6f);
  case BiomeId::Hills:
    return std::max(0.0f, (localHeightNorm - 0.55f) * 2.5f) *
           AxisFitness(climate.erosion, 0.0f, 0.45f);
  case BiomeId::Forest:
    return AxisFitness(climate.moisture, 0.55f, 1.0f) *
           std::max(0.0f, 1.0f - localHeightNorm);
  case BiomeId::Savanna:
    return AxisFitness(climate.temperature, 0.55f, 0.85f) *
           AxisFitness(climate.moisture, 0.25f, 0.5f);
  case BiomeId::Foothills:
    return AxisFitness(climate.erosion, 0.35f, 0.75f) *
           std::max(0.2f, localHeightNorm);
  case BiomeId::Scrubland:
    return AxisFitness(climate.temperature, 0.45f, 0.75f) *
           AxisFitness(climate.moisture, 0.3f, 0.55f);
  case BiomeId::ColdSteppe:
    return AxisFitness(climate.temperature, 0.2f, 0.45f) *
           AxisFitness(climate.moisture, 0.2f, 0.5f);
  case BiomeId::Ocean:
    return oceanFactor;
  case BiomeId::Beach:
    return beachFactor;
  case BiomeId::Mountains:
    return mountainFactor;
  case BiomeId::SnowySlopes:
    return snowySlopeFactor;
  case BiomeId::JaggedPeaks:
    return jaggedPeakFactor;
  case BiomeId::LushCaves:
  case BiomeId::DripstoneCaves:
  case BiomeId::DeepDark:
    return 0.0f;
  case BiomeId::Plains:
  default:
    return AxisFitness(climate.continentalness, 0.25f, 0.8f) *
           AxisFitness(climate.erosion, 0.35f, 0.75f);
  }
}

float BiomeAffinity(BiomeId biome, float temperature, float moisture,
                    float localHeightNorm)
{
  ClimateSample climate;
  climate.temperature = temperature;
  climate.moisture = moisture;
  climate.continentalness = 0.5f;
  climate.erosion = 0.5f;
  return BiomeClimateFitness(biome, climate, localHeightNorm);
}

} // namespace

void ComputeBiomeClimate(int x, int z, uint32_t seed, float &temperature,
                         float &moisture)
{
  const ClimateSample climate = SampleClimate(x, z, seed);
  temperature = climate.temperature;
  moisture = climate.moisture;
}

BiomeId ClassifyBiome(float temperature, float moisture, float localHeightNorm)
{
  if (temperature > 0.65f && moisture < 0.35f)
  {
    return BiomeId::Desert;
  }
  if (temperature < 0.25f && moisture < 0.6f)
  {
    return BiomeId::Tundra;
  }
  if (temperature >= 0.55f && temperature <= 0.85f && moisture >= 0.25f &&
      moisture <= 0.5f)
  {
    return BiomeId::Savanna;
  }
  if (temperature >= 0.2f && temperature <= 0.45f && moisture >= 0.2f &&
      moisture <= 0.5f)
  {
    return BiomeId::ColdSteppe;
  }
  if (temperature >= 0.45f && temperature <= 0.75f && moisture >= 0.3f &&
      moisture <= 0.55f)
  {
    return BiomeId::Scrubland;
  }
  if (localHeightNorm > 0.85f)
  {
    return BiomeId::Hills;
  }
  if (localHeightNorm > 0.68f && localHeightNorm <= 0.85f)
  {
    return BiomeId::Foothills;
  }
  if (moisture > 0.55f)
  {
    return BiomeId::Forest;
  }
  return BiomeId::Plains;
}

float BiomeTuningWeight(BiomeId biome, const WorldGenTuning &tuning)
{
  switch (biome)
  {
  case BiomeId::Forest:
    return tuning.biomeForestWeight;
  case BiomeId::Desert:
    return tuning.biomeDesertWeight;
  case BiomeId::Hills:
    return tuning.biomeHillsWeight;
  case BiomeId::Tundra:
    return tuning.biomeTundraWeight;
  case BiomeId::Savanna:
    return tuning.biomeSavannaWeight;
  case BiomeId::Foothills:
    return tuning.biomeFoothillsWeight;
  case BiomeId::Scrubland:
    return tuning.biomeScrublandWeight;
  case BiomeId::ColdSteppe:
    return tuning.biomeColdSteppeWeight;
  case BiomeId::Ocean:
  case BiomeId::Beach:
  case BiomeId::Mountains:
  case BiomeId::SnowySlopes:
  case BiomeId::JaggedPeaks:
    return 1.0f;
  case BiomeId::LushCaves:
  case BiomeId::DripstoneCaves:
  case BiomeId::DeepDark:
    return 0.0f;
  case BiomeId::Plains:
  default:
    return tuning.biomePlainsWeight;
  }
}

float SpawnBiomeWeightMul(BiomeId biome, int x, int z)
{
  const float dist = std::hypot(static_cast<float>(x), static_cast<float>(z));
  if (dist > 64.f)
  {
    return 1.f;
  }
  if (biome == BiomeId::Plains || biome == BiomeId::Foothills)
  {
    return 1.5f;
  }
  if (biome == BiomeId::Hills)
  {
    return 0.65f;
  }
  return 1.f;
}

BiomeWeightSet ComputeBiomeWeights(int x, int z, int coarseY, int seaLevel,
                                   int maxHeight, uint32_t seed,
                                   const WorldGenTuning &tuning,
                                   int worldgenProfileVersion)
{
  const ClimateSample climate = SampleClimate(x, z, seed);
  const float macro_h01 =
      std::clamp(OverworldMacroHeight01(x, z, seed), 0.0f, 1.0f);
  const float height_norm =
      std::clamp(static_cast<float>(coarseY - seaLevel) /
                     std::max(1.f, static_cast<float>(maxHeight - seaLevel)),
                 0.f, 1.f);
  const float localHeightNorm = macro_h01 * 0.7f + height_norm * 0.3f;
  const float seaDelta = static_cast<float>(coarseY - seaLevel);
  const float coastalBand = 1.0f - Smoothstep(3.0f, 12.0f, std::fabs(seaDelta));
  const float oceanFactor =
      (1.0f - Smoothstep(0.34f, 0.55f, climate.continentalness)) *
      (seaDelta < 0.0f ? 1.0f : 0.0f);
  const float beachFactor =
      coastalBand * Smoothstep(0.36f, 0.49f, climate.continentalness) *
      (1.0f - Smoothstep(0.58f, 0.70f, climate.continentalness));
  const float mountainFactor =
      MountainClimateWeight(climate) * Smoothstep(0.20f, 0.45f, height_norm);
  const PackClimateConfig &climateConfig = UWorldGenPack::ClimateConfig();
  const float temperatureLapse =
      climateConfig.Loaded ? climateConfig.TemperatureLapsePerBlock : 0.00135f;
  const float temperatureAtAltitude = std::clamp(
      climate.temperature - std::max(0.0f, seaDelta) * temperatureLapse, 0.0f,
      1.0f);
  const float snowShare =
      1.0f - Smoothstep(0.22f, 0.52f, temperatureAtAltitude);
  const float jaggedShare =
      Smoothstep(0.55f, 0.84f, PeaksAndValleys(climate.weirdness)) *
      Smoothstep(0.42f, 0.68f, height_norm);
  // Select one mountain surface identity while preserving the family's prior
  // total emphasis: the old overlapping mountain/snow/peak weights added these
  // factors independently. Jagged peaks take priority; otherwise cold high
  // terrain becomes snowy slopes and the remainder stays rocky mountains.
  const float mountainIdentityBoost = 1.0f + snowShare + jaggedShare;
  const float jaggedPeakFactor =
      mountainFactor * mountainIdentityBoost * jaggedShare;
  const float snowySlopeFactor =
      mountainFactor * mountainIdentityBoost * (1.0f - jaggedShare) * snowShare;
  const float mountainSurfaceFactor = mountainFactor * mountainIdentityBoost *
                                      (1.0f - jaggedShare) * (1.0f - snowShare);

  BiomeWeightSet result;
  float total = 0.0f;
  for (int i = 0; i < kBuiltinSurfaceBiomeCount; ++i)
  {
    const BiomeId biome = BiomeFromIndex(i);
    const float tuningWeight = BiomeTuningWeight(biome, tuning);
    if (tuningWeight <= 0.0f)
    {
      continue;
    }
    float w = BiomeClimateFitness(
                  biome, climate, localHeightNorm, oceanFactor, beachFactor,
                  biome == BiomeId::Mountains ? mountainSurfaceFactor
                                              : mountainFactor,
                  snowySlopeFactor, jaggedPeakFactor) *
              tuningWeight;
    w *= SpawnBiomeWeightMul(biome, x, z);
    if (w < 0.01f)
    {
      w = BiomeAffinity(biome, climate.temperature, climate.moisture,
                        localHeightNorm) *
          tuningWeight * 0.25f;
    }
    // Mountain profiles take over progressively with altitude so exposed
    // peaks do not keep the lowland biome's grass or sand palette.
    if (biome != BiomeId::Mountains && biome != BiomeId::SnowySlopes &&
        biome != BiomeId::JaggedPeaks)
    {
      w *= 1.0f - mountainFactor;
    }
    result.AddWeight(BiomeHandleForId(biome), w);
    total += w;
  }
  const WorldGenPack &pack = UWorldGenPack::Get();
  if (worldgenProfileVersion >= 2 && pack.BiomeRegistry)
  {
    for (const BiomeHandle handle : pack.SurfaceClimateBiomes)
    {
      const BiomeKey *key = pack.BiomeRegistry->Key(handle);
      if (!key)
      {
        continue;
      }
      const auto definition = pack.Biomes.find(*key);
      if (definition == pack.Biomes.end())
      {
        continue;
      }
      const float weight =
          CustomBiomeClimateFitness(definition->second.Climate, climate);
      if (handle.IsValid() && weight > 0.0f)
      {
        result.AddWeight(handle, weight);
        total += weight;
      }
    }
  }
  if (total > 0.0f)
  {
    for (BiomeBlendEntry &entry : result.entries)
    {
      entry.weight /= total;
    }
  }
  else
  {
    result.SetWeight(
        BiomeHandleForId(ClassifyBiome(climate.temperature, climate.moisture,
                                       localHeightNorm)),
        1.0f);
  }
  result.Normalize();
  return result;
}

BiomeWeightSet BlendedBiomeWeights(int x, int z, int coarseY, int seaLevel,
                                   int maxHeight, uint32_t seed,
                                   const WorldGenTuning &tuning,
                                   const CoarseHeightCallback &getCoarseY,
                                   int worldgenProfileVersion)
{
  const int radius =
      std::clamp(static_cast<int>(std::lround(tuning.biomeBlendRadius)), 0, 16);
  if (radius <= 0)
  {
    return ComputeBiomeWeights(x, z, coarseY, seaLevel, maxHeight, seed, tuning,
                               worldgenProfileVersion);
  }

  BiomeWeightSet blended;
  float totalKernel = 0.0f;
  const int step = std::max(1, radius / 3);
  for (int dx = -radius; dx <= radius; dx += step)
  {
    for (int dz = -radius; dz <= radius; dz += step)
    {
      const float dist = std::sqrt(static_cast<float>(dx * dx + dz * dz));
      if (dist > static_cast<float>(radius))
      {
        continue;
      }
      const float kernel = 1.0f - dist / static_cast<float>(radius + 1);
      const int sampleY = getCoarseY ? getCoarseY(x + dx, z + dz) : coarseY;
      const BiomeWeightSet local =
          ComputeBiomeWeights(x + dx, z + dz, sampleY, seaLevel, maxHeight,
                              seed, tuning, worldgenProfileVersion);
      for (const BiomeBlendEntry &entry : local.entries)
      {
        blended.AddWeight(entry.biome, entry.weight * kernel);
      }
      totalKernel += kernel;
    }
  }
  if (totalKernel > 0.0f)
  {
    for (BiomeBlendEntry &entry : blended.entries)
    {
      entry.weight /= totalKernel;
    }
  }
  blended.Normalize();
  return blended;
}

BiomeId DominantBiome(const BiomeWeightSet &weights)
{
  const BiomeHandle handle = DominantBiomeHandle(weights);
  return handle.IsValid() ? BiomeIdFromString(BiomeKeyRefForHandle(handle).Get())
                          : BiomeId::Invalid;
}

BiomeHandle DominantBiomeHandle(const BiomeWeightSet &weights)
{
  BiomeHandle best;
  float bestWeight = 0.0f;
  for (const BiomeBlendEntry &entry : weights.entries)
  {
    if (entry.weight > bestWeight ||
        (entry.weight == bestWeight && entry.biome.index < best.index))
    {
      best = entry.biome;
      bestWeight = entry.weight;
    }
  }
  return best;
}

BiomeHandle PickSurfaceBiomeHandle(int x, int z, const BiomeWeightSet &weights)
{
  (void)x;
  (void)z;
  return DominantBiomeHandle(weights);
}

BiomeKey BiomeKeyForHandle(BiomeHandle handle)
{return BiomeKeyRefForHandle(handle).Get();}

BiomeKeyRef BiomeKeyRefForId(BiomeId biome)
{
  static const auto keys=[] {
    std::array<BiomeKey,18> result;
    for(size_t n=0;n<17;++n) result[n]=BiomeIdToString(static_cast<BiomeId>(n));
    result[17]=BiomeIdToString(BiomeId::Invalid);
    return result;
  }();
  const auto index=static_cast<size_t>(biome);
  return BiomeKeyRef(std::shared_ptr<const BiomeKey>(std::shared_ptr<const BiomeKey>{},&keys[index<17 ? index : 17]));
}

BiomeKeyRef BiomeKeyRefForHandle(BiomeHandle handle)
{
  const WorldGenPack &pack = UWorldGenPack::Get();
  const auto registry=pack.BiomeRegistry;
  if (!registry)
  {
    return {};
  }
  const BiomeKey *key = registry->Key(handle);
  return key ? BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,key)) : BiomeKeyRef{};
}

BiomeId PickSurfaceBiome(int x, int z, const BiomeWeightSet &weights)
{
  return BiomeIdFromString(
      BiomeKeyRefForHandle(PickSurfaceBiomeHandle(x, z, weights)).Get());
}

SubBiomeId SubBiomeFor(int x, int z, BiomeId biome, uint32_t seed)
{
  const float n =
      FBM2D(static_cast<float>(x) * 0.01f, static_cast<float>(z) * 0.01f,
            seed + 5500 + BiomeIndex(biome) * 17, 2, 0.5f, 2.0f);
  const float t = (n + 1.0f) * 0.5f;
  const BiomePackDefinition *pack_def =
      UWorldGenPack::BiomeDefinitionFor(BiomeIdToString(biome));
  if (!pack_def || pack_def->SubBiomes.empty())
  {
    return SubBiomeId::Default;
  }

  struct ThresholdEntry
  {
    float Threshold;
    SubBiomeId Id;
  };
  GenerationVector<ThresholdEntry> entries;
  entries.reserve(pack_def->SubBiomes.size());
  for (const auto &entry : pack_def->SubBiomes)
  {
    if (entry.second.NoiseThreshold < 0.0f)
    {
      continue;
    }
    entries.push_back(
        {entry.second.NoiseThreshold, SubBiomeIdFromString(entry.first)});
  }
  if (entries.empty())
  {
    return SubBiomeId::Default;
  }
  std::sort(entries.begin(), entries.end(),
            [](const ThresholdEntry &a, const ThresholdEntry &b)
            { return a.Threshold < b.Threshold; });

  if (entries.size() == 1)
  {
    return t < entries.front().Threshold ? entries.front().Id
                                         : SubBiomeId::Default;
  }
  if (entries.size() == 2)
  {
    return t < entries.front().Threshold ? entries.front().Id
                                         : entries.back().Id;
  }

  const float low = entries.front().Threshold;
  const float high = entries.back().Threshold;
  if (t < low)
  {
    return entries.front().Id;
  }
  if (t < high)
  {
    return entries[entries.size() - 2].Id;
  }
  return entries.back().Id;
}

BiomeId PickWeightedBiome(int x, int z, uint32_t seed, float temperature,
                          float moisture, float localHeightNorm,
                          const WorldGenTuning &tuning)
{
  const BiomeId primary = ClassifyBiome(temperature, moisture, localHeightNorm);
  constexpr std::array<BiomeId, kBuiltinSurfaceBiomeCount> kBiomes = {
      BiomeId::Plains,      BiomeId::Forest,     BiomeId::Desert,
      BiomeId::Hills,       BiomeId::Tundra,     BiomeId::Savanna,
      BiomeId::Foothills,   BiomeId::Scrubland,  BiomeId::ColdSteppe,
      BiomeId::Ocean,       BiomeId::Beach,      BiomeId::Mountains,
      BiomeId::SnowySlopes, BiomeId::JaggedPeaks};

  float total = 0.0f;
  std::array<float, kBuiltinSurfaceBiomeCount> weights{};
  for (size_t i = 0; i < kBiomes.size(); ++i)
  {
    const float tuningWeight = BiomeTuningWeight(kBiomes[i], tuning);
    if (tuningWeight <= 0.0f)
    {
      weights[i] = 0.0f;
      continue;
    }
    float w =
        BiomeAffinity(kBiomes[i], temperature, moisture, localHeightNorm) *
        tuningWeight;
    if (kBiomes[i] == primary)
    {
      w *= 2.0f;
    }
    weights[i] = w;
    total += w;
  }

  if (total <= 0.0f)
  {
    return primary;
  }

  const uint32_t pick = BiomePickHash(x, z, seed + 3301) %
                        static_cast<uint32_t>(std::max(1.0f, total * 1000.0f));
  float cursor = static_cast<float>(pick) / 1000.0f;
  for (size_t i = 0; i < kBiomes.size(); ++i)
  {
    if (weights[i] <= 0.0f)
    {
      continue;
    }
    cursor -= weights[i];
    if (cursor <= 0.0f)
    {
      return kBiomes[i];
    }
  }
  return primary;
}

UBiomeSampler::UBiomeSampler(uint32_t Seed, const WorldGenTuning &tuning,
                             int worldgenProfileVersion)
    : Seed(Seed), Tuning(tuning), ProfileVersion(worldgenProfileVersion)
{
}

void UBiomeSampler::SetCoarseHeightCallback(CoarseHeightCallback callback)
{
  CoarseHeightFn = std::move(callback);
}

int UBiomeSampler::CoarseYAt(int x, int z, int fallback_y) const
{
  if (CoarseHeightFn)
  {
    return CoarseHeightFn(x, z);
  }
  return fallback_y;
}

BiomeId UBiomeSampler::At(int x, int z, int surfaceY, int SeaLevel,
                          int MaxHeight) const
{
  return DominantBiome(WeightsAt(x, z, surfaceY, SeaLevel, MaxHeight));
}

BiomeId UBiomeSampler::At3D(int x, int y, int z, int surfaceY, int SeaLevel,
                            int MaxHeight) const
{
  if (y >= surfaceY - 2)
  {
    return At(x, z, surfaceY, SeaLevel, MaxHeight);
  }

  const int depth = surfaceY - y;
  const ClimateSample climate = SampleClimate(x, z, Seed);
  const float cavePatch =
      FBM3D(static_cast<float>(x) * 0.035f, static_cast<float>(y) * 0.042f,
            static_cast<float>(z) * 0.035f, Seed + 7721, 3, 0.5f, 2.0f);
  if (y <= 16 && depth >= 24 && cavePatch > -0.05f)
  {
    return BiomeId::DeepDark;
  }

  if (depth < 5)
  {
    return At(x, z, surfaceY, SeaLevel, MaxHeight);
  }
  if (climate.moisture > 0.56f && climate.temperature > 0.34f &&
      cavePatch > -0.28f)
  {
    return BiomeId::LushCaves;
  }
  return BiomeId::DripstoneCaves;
}

BiomeKey UBiomeSampler::At3DKey(int x, int y, int z, int surfaceY, int SeaLevel,
                                int MaxHeight) const
{return At3DKeyRef(x,y,z,surfaceY,SeaLevel,MaxHeight).Get();}

BiomeKeyRef UBiomeSampler::At3DKeyRef(int x,int y,int z,int surfaceY,int SeaLevel,int MaxHeight) const
{
  const BiomeId legacy = At3D(x, y, z, surfaceY, SeaLevel, MaxHeight);
  const auto legacyKey = BiomeKeyRefForId(legacy);
  if (ProfileVersion < 2 || y >= surfaceY - 2 || surfaceY - y < 5)
  {
    return legacyKey;
  }

  const WorldGenPack &pack = UWorldGenPack::Get();
  const auto registry=pack.BiomeRegistry;
  if (!pack.BiomeRegistry || pack.CaveClimateBiomes.empty())
  {
    return legacyKey;
  }

  const ClimateSample climate = SampleClimate(x, z, Seed);
  GenerationVector<BiomeBlendEntry> candidates;
  float total = 0.0f;
  for (const BiomeHandle handle : pack.CaveClimateBiomes)
  {
    const BiomeKey *key = pack.BiomeRegistry->Key(handle);
    if (!key)
    {
      continue;
    }
    const auto definition = pack.Biomes.find(*key);
    if (definition == pack.Biomes.end())
    {
      continue;
    }
    const float weight =
        CustomBiomeClimateFitness(definition->second.Climate, climate);
    if (weight > 0.0f)
    {
      candidates.push_back({handle, weight});
      total += weight;
    }
  }
  if (total <= 0.0f)
  {
    return legacyKey;
  }

  const uint32_t hash = ColumnHash(x, z, Seed + 0x6ca7e5d1U) ^
                        (static_cast<uint32_t>(y) * 0x9e3779b9U);
  float pick = static_cast<float>(hash % 100000U) / 100000.0f;
  if (pick >= std::min(1.0f, total))
  {
    return legacyKey;
  }
  for (const BiomeBlendEntry &entry : candidates)
  {
    pick -= entry.weight / std::max(1.0f, total);
    if (pick < 0.0f)
    {
      const BiomeKey *key = pack.BiomeRegistry->Key(entry.biome);
      return key ? BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,key)) : legacyKey;
    }
  }
  const BiomeKey *key = pack.BiomeRegistry->Key(candidates.back().biome);
  return key ? BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,key)) : legacyKey;
}

BiomeWeightSet UBiomeSampler::WeightsAt(int x, int z, int surfaceY,
                                        int SeaLevel, int MaxHeight) const
{
  return BlendedBiomeWeights(x, z, surfaceY, SeaLevel, MaxHeight, Seed, Tuning,
                             CoarseHeightFn, ProfileVersion);
}

int UBiomeSampler::RefineSurfaceY(int x, int z, int coarseY,
                                  const ProceduralSettings &settings) const
{
  return RefineSurfaceYWithBiomes(x, z, coarseY, settings, Seed, Tuning,
                                  CoarseHeightFn, nullptr, ProfileVersion);
}

int UBiomeSampler::RefineSurfaceY(int x, int z, int coarseY,
                                  const ProceduralSettings &settings,
                                  const BiomeWeightSet &weights) const
{
  return RefineSurfaceYWithBiomes(x, z, coarseY, settings, Seed, Tuning,
                                  CoarseHeightFn, &weights, ProfileVersion);
}

} // namespace cutum
