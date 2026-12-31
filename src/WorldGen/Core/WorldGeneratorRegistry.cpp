#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include "WorldGen/Core/WorldGenStageMask.h"
#include "WorldGen/Pipelines/ComposableWorldGenerator.h"
#include <array>

namespace cutum
{

namespace
{

void ApplyTerrainBackend(ComposableWorldGenConfig &config,
                         const ProceduralSettings &settings)
{
  if (settings.TerrainBackendMode == TerrainBackend::Density3D &&
      config.TerrainMode == ComposableTerrainMode::NoiseHeightmap)
  {
    config.TerrainMode = ComposableTerrainMode::Density3D;
  }
}

void ApplyFlatDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::Flat;
  s.FillWater = false;
  s.FillFire = false;
  s.EnableTrees = false;
  s.EnableCaves = false;
  s.EnableOres = false;
}

void ApplyHeightmapDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::Heightmap;
  s.FillWater = false;
  s.FillFire = false;
  s.EnableTrees = false;
  s.EnableCaves = false;
  s.EnableOres = false;
}

void ApplyHillsDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::Hills;
  ApplyGeneratorTierDefaults(s);
  s.EnableTrees = false;
  s.EnableCaves = false;
  s.EnableOres = false;
}

void ApplyMountainsDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::Mountains;
  ApplyGeneratorTierDefaults(s);
  s.EnableTrees = false;
  s.EnableCaves = false;
  s.EnableOres = false;
}

void ApplyOverworldDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::Overworld;
  ApplyGeneratorTierDefaults(s);
  s.TerrainBackendMode = TerrainBackend::Density3D;
}

void ApplyBetaRetroDefaults(ProceduralSettings &s)
{
  s.Generator = ProceduralGenerator::BetaRetro;
  ApplyGeneratorTierDefaults(s);
  s.EnableTrees = true;
  s.EnableCaves = false;
  s.EnableOres = false;
  s.Tuning.biomeHillsWeight = 0.6f;
  s.Tuning.vegetationDensity = 0.85f;
  s.Tuning.decorationDensity = 0.6f;
}

std::unique_ptr<IUWorldGenPipeline> MakeComposable(WorldGenContext ctx,
                                                  ComposableWorldGenConfig config)
{
  return std::make_unique<UComposableWorldGenerator>(std::move(ctx), config);
}

ComposableWorldGenConfig ConfigFlat([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::Flat;
  config.Fluids = false;
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateFlat(WorldGenContext ctx)
{
  const auto config=ConfigFlat(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

ComposableWorldGenConfig ConfigHeightmap([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::LegacyHash;
  config.Fluids = settings.FillWater;
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateHeightmap(WorldGenContext ctx)
{
  const auto config=ConfigHeightmap(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

ComposableWorldGenConfig ConfigHills([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::NoiseHeightmap;
  config.HeightPreset = HeightPreset::Hills;
  config.Fluids = true;
  ApplyTerrainBackend(config, settings);
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateHills(WorldGenContext ctx)
{
  const auto config=ConfigHills(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

ComposableWorldGenConfig ConfigMountains([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::NoiseHeightmap;
  config.HeightPreset = HeightPreset::Mountains;
  config.Fluids = true;
  ApplyTerrainBackend(config, settings);
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateMountains(WorldGenContext ctx)
{
  const auto config=ConfigMountains(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

ComposableWorldGenConfig ConfigOverworld([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::NoiseHeightmap;
  config.HeightPreset = HeightPreset::Overworld;
  config.UseBiomeSurface = true;
  config.Fluids = settings.FillWater;
  config.Caves = settings.EnableCaves;
  config.Ores = settings.EnableOres;
  config.Ravines = settings.Ravines.enabled;
  config.Valleys = true;
  config.Lakes = true;
  config.Vegetation = settings.EnableTrees;
  config.GroundCover = settings.EnableGroundCover;
  config.Decoration = settings.EnableDecoration;
  config.Structures = settings.EnableStructures;
  config.LavaPools = settings.FillLava;
  config.FirePatch = settings.FillFire;
  config.Geology = true;
  config.Aquifers = settings.EnableCaves;
  config.CaveFeatures = settings.EnableCaves;
  ApplyTerrainBackend(config, settings);
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateOverworld(WorldGenContext ctx)
{
  const auto config=ConfigOverworld(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

ComposableWorldGenConfig ConfigBetaRetro([[maybe_unused]] const ProceduralSettings &settings)
{
  ComposableWorldGenConfig config;
  config.TerrainMode = ComposableTerrainMode::NoiseHeightmap;
  config.HeightPreset = HeightPreset::BetaRetro;
  config.UseBiomeSurface = true;
  config.Fluids = true;
  config.Vegetation = true;
  config.Decoration = true;
  config.Structures = true;
  config.LavaPools = true;
  config.FirePatch = true;
  ApplyTerrainBackend(config, settings);
  return config;
}

std::unique_ptr<IUWorldGenPipeline> CreateBetaRetro(WorldGenContext ctx)
{
  const auto config=ConfigBetaRetro(ctx.Settings);
  return MakeComposable(std::move(ctx),config);
}

constexpr WorldGeneratorDescriptor kDescriptors[] = {
    {ProceduralGenerator::Flat,
     "Flat",
     "Flat grass platform for creative builds.",
     "default",
     kFeatureFlatSurfaceY,
     ApplyFlatDefaults,
     CreateFlat},
    {ProceduralGenerator::Heightmap,
     "Heightmap",
     "Legacy hash hills with optional water.",
     "default",
     kFeatureFluids,
     ApplyHeightmapDefaults,
     CreateHeightmap},
    {ProceduralGenerator::Hills,
     "Hills",
     "Rolling hills with stronger height variation.",
     "default",
     kFeatureFluids | kFeatureTuning,
     ApplyHillsDefaults,
     CreateHills},
    {ProceduralGenerator::Mountains,
     "Mountains",
     "Taller peaks with stone caps at high elevation.",
     "default",
     kFeatureFluids | kFeatureTuning,
     ApplyMountainsDefaults,
     CreateMountains},
    {ProceduralGenerator::Overworld,
     "Overworld",
     "Biome world with stage toggles (default: full preset).",
     "default",
     kFeatureBiomes | kFeatureTrees | kFeatureStructures | kFeatureCaves |
         kFeatureOres | kFeatureFluids | kFeatureTuning,
     ApplyOverworldDefaults,
     CreateOverworld},
    {ProceduralGenerator::BetaRetro,
     "Overworld (BetaRetro)",
     "Classic beta-style cliffs with biomes and sparse decor.",
     "default",
     kFeatureBiomes | kFeatureTrees | kFeatureStructures | kFeatureFluids |
         kFeatureTuning,
     ApplyBetaRetroDefaults,
     CreateBetaRetro},
};

} // namespace

size_t UWorldGeneratorRegistry::Count()
{
  return std::size(kDescriptors);
}

const WorldGeneratorDescriptor &UWorldGeneratorRegistry::Get(size_t index)
{
  return kDescriptors[index];
}

const WorldGeneratorDescriptor *UWorldGeneratorRegistry::Find(
    ProceduralGenerator id)
{
  for (const WorldGeneratorDescriptor &descriptor : kDescriptors)
  {
    if (descriptor.Id == id)
    {
      return &descriptor;
    }
  }
  return nullptr;
}

int UWorldGeneratorRegistry::IndexOf(ProceduralGenerator id)
{
  for (size_t i = 0; i < std::size(kDescriptors); ++i)
  {
    if (kDescriptors[i].Id == id)
    {
      return static_cast<int>(i);
    }
  }
  for (size_t i = 0; i < std::size(kDescriptors); ++i)
  {
    if (kDescriptors[i].Id == ProceduralGenerator::Overworld)
    {
      return static_cast<int>(i);
    }
  }
  return 0;
}

bool UWorldGeneratorRegistry::ReadComposableConfiguration(
    const ProceduralSettings &settings,ComposableWorldGenConfig &out) noexcept
{
  const auto *descriptor=Find(settings.Generator);
  if(!descriptor)return false;
  if(descriptor->Create==CreateFlat){out=ConfigFlat(settings);return true;}
  if(descriptor->Create==CreateHeightmap){out=ConfigHeightmap(settings);return true;}
  if(descriptor->Create==CreateHills){out=ConfigHills(settings);return true;}
  if(descriptor->Create==CreateMountains){out=ConfigMountains(settings);return true;}
  if(descriptor->Create==CreateOverworld){out=ConfigOverworld(settings);return true;}
  if(descriptor->Create==CreateBetaRetro){out=ConfigBetaRetro(settings);return true;}
  return false;
}

std::unique_ptr<IUWorldGenPipeline> UWorldGeneratorRegistry::Create(
    WorldGenContext ctx)
{
  const WorldGeneratorDescriptor *descriptor = Find(ctx.Settings.Generator);
  if (!descriptor)
  {
    descriptor = Find(ProceduralGenerator::Overworld);
    if (!descriptor)
    {
      descriptor = &kDescriptors[0];
    }
  }
  return descriptor->Create(std::move(ctx));
}

} // namespace cutum
