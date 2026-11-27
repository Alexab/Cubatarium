#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include <algorithm>
#include <iostream>

namespace cutum
{

float ClampTuningValue(float value)
{
  return std::clamp(value, 0.0f, 2.0f);
}

ProceduralGenerator ProceduralGeneratorFromString(const std::string &s)
{
  if (s == "flat")
  {
    return ProceduralGenerator::Flat;
  }
  if (s == "heightmap")
  {
    return ProceduralGenerator::Heightmap;
  }
  if (s == "overworld")
  {
    return ProceduralGenerator::Overworld;
  }
  if (s == "hills")
  {
    return ProceduralGenerator::Hills;
  }
  if (s == "mountains")
  {
    return ProceduralGenerator::Mountains;
  }
  if (s == "overworld_biomes")
  {
    return ProceduralGenerator::Overworld;
  }
  if (s == "overworld_full")
  {
    return ProceduralGenerator::Overworld;
  }
  if (s == "beta_retro")
  {
    return ProceduralGenerator::BetaRetro;
  }
  if (s == "indev_retro")
  {
    std::cerr << "WARN: procedural.Generator 'indev_retro' is deprecated, "
                 "using heightmap"
              << std::endl;
    return ProceduralGenerator::Heightmap;
  }
  std::cerr << "WARN: unknown procedural.Generator '" << s
            << "', using overworld" << std::endl;
  return ProceduralGenerator::Overworld;
}

const char *ProceduralGeneratorToString(ProceduralGenerator g)
{
  switch (g)
  {
  case ProceduralGenerator::Flat:
    return "flat";
  case ProceduralGenerator::Heightmap:
    return "heightmap";
  case ProceduralGenerator::Overworld:
    return "overworld";
  case ProceduralGenerator::Hills:
    return "hills";
  case ProceduralGenerator::Mountains:
    return "mountains";
  case ProceduralGenerator::BetaRetro:
    return "beta_retro";
  default:
    return "overworld";
  }
}

CaveStyle CaveStyleFromString(const std::string &s)
{
  if (s == "worm")
  {
    return CaveStyle::Worm;
  }
  return CaveStyle::Noise;
}

const char *CaveStyleToString(CaveStyle style)
{
  return style == CaveStyle::Worm ? "worm" : "noise";
}

TerrainBackend TerrainBackendFromString(const std::string &s)
{
  if (s == "density_3d" || s == "density3d" || s == "3d")
  {
    return TerrainBackend::Density3D;
  }
  if (s != "heightmap" && !s.empty())
  {
    std::cerr << "WARN: unknown terrain_backend '" << s
              << "', using heightmap" << std::endl;
  }
  return TerrainBackend::Heightmap;
}

const char *TerrainBackendToString(TerrainBackend backend)
{
  switch (backend)
  {
  case TerrainBackend::Density3D:
    return "density_3d";
  case TerrainBackend::Heightmap:
  default:
    return "heightmap";
  }
}

namespace
{

void ClampTuning(WorldGenTuning &t)
{
  t.vegetationDensity = ClampTuningValue(t.vegetationDensity);
  t.decorationDensity = ClampTuningValue(t.decorationDensity);
  t.structureDensity = ClampTuningValue(t.structureDensity);
  t.biomePlainsWeight = ClampTuningValue(t.biomePlainsWeight);
  t.biomeForestWeight = ClampTuningValue(t.biomeForestWeight);
  t.biomeDesertWeight = ClampTuningValue(t.biomeDesertWeight);
  t.biomeHillsWeight = ClampTuningValue(t.biomeHillsWeight);
  t.biomeTundraWeight = ClampTuningValue(t.biomeTundraWeight);
  t.biomeSavannaWeight = ClampTuningValue(t.biomeSavannaWeight);
  t.biomeFoothillsWeight = ClampTuningValue(t.biomeFoothillsWeight);
  t.biomeScrublandWeight = ClampTuningValue(t.biomeScrublandWeight);
  t.biomeColdSteppeWeight = ClampTuningValue(t.biomeColdSteppeWeight);
  t.terrainRoughness = ClampTuningValue(t.terrainRoughness);
  t.biomeBlendRadius = std::clamp(t.biomeBlendRadius, 0.0f, 16.0f);
  t.oreDensity = ClampTuningValue(t.oreDensity);
  t.terrainErosion = std::clamp(t.terrainErosion, 0.0f, 1.0f);
  t.riverWidth = std::clamp(t.riverWidth, 0.5f, 1.5f);
  t.erosionStrength = std::clamp(t.erosionStrength, 0.0f, 1.0f);
  t.jitterAmplitude = std::clamp(t.jitterAmplitude, 0.0f, 2.0f);
  t.heightSmoothingRadius = std::clamp(t.heightSmoothingRadius, 0, 2);
  if (t.terrainRoughness < 0.25f)
  {
    t.terrainRoughness = 0.25f;
  }
}

void ApplyGeneratorHeightDefaults(ProceduralSettings &s)
{
  const bool compactGenerator =
      s.Generator == ProceduralGenerator::Flat ||
      s.Generator == ProceduralGenerator::Heightmap;
  if (compactGenerator)
  {
    s.MinHeight = 0;
    s.SeaLevel = 5;
    s.MaxHeight = 15;
  }
  else
  {
    // Use the Minecraft 1.18+ vertical range and sea datum for new worlds.
    s.MinHeight = -64;
    s.SeaLevel = 63;
    s.MaxHeight = 319;
  }
  s.BedrockTopY = s.MinHeight;
}

} // namespace

void ResetToGeneratorDefaults(ProceduralSettings &s)
{
  const uint32_t seed = s.Seed;
  const ProceduralGenerator generator = s.Generator;
  s = ProceduralSettings{};
  s.Generator = generator;
  s.Seed = seed;
  if (const WorldGeneratorDescriptor *descriptor =
          UWorldGeneratorRegistry::Find(generator))
  {
    if (descriptor->ApplyDefaults)
    {
      descriptor->ApplyDefaults(s);
    }
    if (descriptor->PackId && descriptor->PackId[0] != '\0')
    {
      s.WorldGenPackId = descriptor->PackId;
    }
  }
  else
  {
    ApplyGeneratorTierDefaults(s);
  }
  ApplyGeneratorHeightDefaults(s);
  if (s.Generator == ProceduralGenerator::Flat)
  {
    s.FlatSurfaceY = std::clamp(s.FlatSurfaceY > 0 ? s.FlatSurfaceY : 3, 1,
                                s.MaxHeight);
  }
  ResolveProceduralDefaults(s);
}

void ResolveProceduralDefaults(ProceduralSettings &s)
{
  const bool compactGenerator =
      s.Generator == ProceduralGenerator::Flat ||
      s.Generator == ProceduralGenerator::Heightmap;
  if (compactGenerator)
  {
    s.MinHeight = 0;
    if (s.MaxHeight <= 0 || s.MaxHeight > 15)
    {
      s.MaxHeight = (s.MaxHeight > 15) ? 15 : 15;
    }
    if (s.SeaLevel <= 0)
    {
      s.SeaLevel = 5;
    }
    s.SeaLevel = std::min(s.SeaLevel, s.MaxHeight - 2);
    s.SeaLevel = std::max(s.SeaLevel, 2);
  }
  else
  {
    s.MinHeight = std::clamp(s.MinHeight, kDefaultWorldMinY, 0);
    if (s.MaxHeight <= 0)
    {
      s.MaxHeight = kDefaultWorldMaxY;
    }
    s.MaxHeight = std::clamp(s.MaxHeight, s.MinHeight + 16, kDefaultWorldMaxY);
    if (s.SeaLevel <= 0)
    {
      s.SeaLevel = 63;
    }
    s.SeaLevel = std::clamp(s.SeaLevel, s.MinHeight + 4, s.MaxHeight - 4);
  }
  s.FlatSurfaceY = std::clamp(s.FlatSurfaceY, s.MinHeight + 1, s.MaxHeight);
  s.BedrockTopY = std::clamp(s.BedrockTopY, s.MinHeight, s.MaxHeight);
  s.Caves.minY = std::clamp(s.Caves.minY, s.MinHeight, s.MaxHeight);
  ClampTuning(s.Tuning);
}

void ApplyGeneratorTierDefaults(ProceduralSettings &s)
{
  if (s.Generator == ProceduralGenerator::Overworld ||
      s.Generator == ProceduralGenerator::Hills ||
      s.Generator == ProceduralGenerator::Mountains ||
      s.Generator == ProceduralGenerator::BetaRetro)
  {
    s.FillWater = true;
    s.FillFire = true;
  }
  if (s.Generator == ProceduralGenerator::Overworld ||
      s.Generator == ProceduralGenerator::BetaRetro)
  {
    s.EnableTrees = true;
    s.EnableGroundCover = true;
    s.FillLava = true;
  }
  if (s.Generator == ProceduralGenerator::Overworld)
  {
    s.EnableCaves = true;
    s.EnableOres = true;
    s.Caves.useDensityField = true;
    s.Caves.maxDepthBelowSurface = 48;
    s.Caves.chunkGateThreshold = 0.25f;
    s.Ravines.enabled = true;
  }
  if (s.Generator == ProceduralGenerator::BetaRetro)
  {
    s.FillWater = true;
    s.EnableTrees = true;
    s.Tuning.biomeHillsWeight = 0.6f;
    s.Tuning.vegetationDensity = 0.85f;
    s.Tuning.decorationDensity = 0.6f;
  }
}

void ApplyGeneratorDescriptorDefaults(ProceduralSettings &s)
{
  ResolveProceduralDefaults(s);
  ApplyGeneratorTierDefaults(s);
}

void ApplyWorldGenPreset(ProceduralSettings &s, const std::string &presetId)
{
  s.WorldGenPresetId = presetId.empty() ? "balanced" : presetId;
  if (presetId == "realistic")
  {
    s.Tuning.terrainRoughness = 0.7f;
    s.Tuning.terrainErosion = 0.28f;
    s.Tuning.structureDensity = 0.25f;
    s.Tuning.vegetationDensity = 0.8f;
    s.Tuning.decorationDensity = 0.8f;
    s.Tuning.biomeBlendRadius = 16.0f;
    s.Tuning.erosionStrength = 0.25f;
    s.Tuning.useAnalyticValleys = true;
    s.FillFire = false;
  }
  else if (presetId == "sparse_structures")
  {
    s.Tuning.structureDensity = 0.2f;
    s.Tuning.vegetationDensity = 0.75f;
    s.Tuning.decorationDensity = 0.75f;
    s.Tuning.useAnalyticValleys = true;
  }
  else if (presetId == "smooth")
  {
    s.WorldGenPresetId = "smooth";
    s.Tuning.terrainRoughness = 0.58f;
    s.Tuning.terrainErosion = 0.36f;
    s.Tuning.structureDensity = 0.3f;
    s.Tuning.vegetationDensity = 0.78f;
    s.Tuning.decorationDensity = 0.6f;
    s.Tuning.biomeBlendRadius = 16.0f;
    s.Tuning.erosionStrength = 0.35f;
    s.Tuning.heightSmoothing = true;
    s.Tuning.heightSmoothingRadius = 2;
    s.Tuning.useUnifiedHeightField = true;
    s.Tuning.useAnalyticValleys = true;
    s.Tuning.useMudflowErosion = true;
    s.Tuning.useDensityRefineParity = true;
    s.Ravines.enabled = false;
    s.FillFire = false;
  }
  else
  {
    s.WorldGenPresetId = "balanced";
    s.Tuning.terrainRoughness = 0.62f;
    s.Tuning.terrainErosion = 0.32f;
    s.Tuning.structureDensity = 0.35f;
    s.Tuning.vegetationDensity = 0.75f;
    s.Tuning.decorationDensity = 0.55f;
    s.Tuning.biomeBlendRadius = 14.0f;
    s.Tuning.erosionStrength = 0.25f;
    s.Tuning.useAnalyticValleys = true;
    s.Tuning.heightSmoothing = true;
    s.Tuning.heightSmoothingRadius = 2;
    s.FillFire = false;
  }
  ClampTuning(s.Tuning);
}

} // namespace cutum
