#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"

#include "WorldGen/Sampling/BiomeSampler.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include "WorldGen/Sampling/OverworldHeightSampler.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include <cmath>

namespace cutum
{

class IWorldGenBiomeSource;
class UOverworldHeightSampler;
class UBiomeSampler;

struct ColumnSampleContext
{
  ClimateSample Climate{};
  float MacroHeight01{0.f};
  float HeightNorm{0.f};
  int PreliminarySurfaceY{0};
  int RawSurfaceY{0};
  int SurfaceY{0};
  float SurfaceGradient{0.f};
  BiomeWeightSet Biomes{};
  BiomeHandle SurfaceBiomeHandle{};
  BiomeKeyRef SurfaceBiomeKey;
  BiomeId DominantBiome{BiomeId::Plains};
  BiomeId SurfaceBiome{BiomeId::Plains};
  bool SpawnSurfaceOverride{false};
  float CoastFactor{0.f};
};

class UColumnSampleBuilder
{
public:
  UColumnSampleBuilder(const UOverworldHeightSampler *height_sampler,
                       const UBiomeSampler *biome_sampler,
                       const ProceduralSettings &settings,
                       const IWorldGenBiomeSource *biome_source = nullptr);

  ColumnSampleContext Build(int world_x, int world_z) const;
  size_t GetRetainedSeedTextCapacityBytes() const;
  size_t GetRetainedSettingsTextCapacityBytes() const;
  size_t GetRetainedSettingsAlignmentSlack() const noexcept;
  RuntimeTextInputSourceSnapshot GetRuntimeTextInputSourceSnapshot() const noexcept
  {return ReadRuntimeTextInputSource(Settings);}

private:
  const UOverworldHeightSampler *HeightSampler;
  const UBiomeSampler *BiomeSampler;
  ProceduralSettings Settings;
  const IWorldGenBiomeSource *BiomeSource;
};

bool ShouldSpawnSurfaceOverride(int world_x, int world_z,
                                const ProceduralSettings &settings,
                                int center_x = 0, int center_z = 0);

} // namespace cutum
