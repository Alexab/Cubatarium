#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/PackRegistryRetainedSource.h"
#include "WorldGen/Core/WorldGenPackLoaderInternal.h"
#include "WorldGen/Core/WorldGenStageMask.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

namespace
{

bool ParsePipelineStage(const std::string &stage,
                        WorldGenPackPipeline &pipeline)
{
  if (stage == "terrain")
  {
    return true;
  }
  if (stage == "fluids")
  {
    pipeline.Fluids = true;
    return true;
  }
  if (stage == "ravines")
  {
    pipeline.Ravines = true;
    return true;
  }
  if (stage == "valleys")
  {
    pipeline.Valleys = true;
    return true;
  }
  if (stage == "lakes")
  {
    pipeline.Lakes = true;
    return true;
  }
  if (stage == "ores")
  {
    pipeline.Ores = true;
    return true;
  }
  if (stage == "caves")
  {
    pipeline.Caves = true;
    return true;
  }
  if (stage == "vegetation")
  {
    pipeline.Vegetation = true;
    return true;
  }
  if (stage == "ground_cover")
  {
    pipeline.GroundCover = true;
    return true;
  }
  if (stage == "decoration")
  {
    pipeline.Decoration = true;
    return true;
  }
  if (stage == "structures")
  {
    pipeline.Structures = true;
    return true;
  }
  if (stage == "lava_pools")
  {
    pipeline.LavaPools = true;
    return true;
  }
  if (stage == "fire_patch")
  {
    pipeline.FirePatch = true;
    return true;
  }
  if (stage == "geology")
  {
    pipeline.Geology = true;
    return true;
  }
  if (stage == "aquifers")
  {
    pipeline.Aquifers = true;
    return true;
  }
  if (stage == "cave_features")
  {
    pipeline.CaveFeatures = true;
    return true;
  }
  return false;
}

void ParseHeightLayer(const nlohmann::json &layer, HeightLayerPackConfig &out)
{
  if (!layer.is_object())
  {
    return;
  }
  if (layer.contains("scale"))
  {
    out.Scale = layer["scale"].get<float>();
  }
  if (layer.contains("octaves"))
  {
    out.Octaves = layer["octaves"].get<int>();
  }
  if (layer.contains("weight"))
  {
    out.Weight = layer["weight"].get<float>();
  }
}

void ParseClimateAxis(const nlohmann::json &axis, ClimateAxisPackConfig &out)
{
  if (!axis.is_object())
  {
    return;
  }
  if (axis.contains("scale"))
  {
    out.Scale = axis["scale"].get<float>();
  }
  if (axis.contains("octaves"))
  {
    out.Octaves = axis["octaves"].get<int>();
  }
  if (axis.contains("seed_offset"))
  {
    out.SeedOffset = axis["seed_offset"].get<int>();
  }
}

void ParsePipelineStageList(const nlohmann::json &stages,
                            WorldGenPackPipeline &pipeline)
{
  pipeline = WorldGenPackPipeline{};
  pipeline.Loaded = true;
  for (const auto &stage : stages)
  {
    if (stage.is_string())
    {
      const std::string stageName = stage.get<std::string>();
      ParsePipelineStage(stageName, pipeline);
      if (const std::optional<WorldGenStageId> stageId =
              WorldGenStageIdFromPipelineString(stageName))
      {
        pipeline.StageOrder.push_back(*stageId);
      }
    }
  }
}

void ApplyHeightDocument(const nlohmann::json &json, PackHeightConfig &height)
{
  height.SchemaVersion = json.value("schema_version", 1);
  if (height.SchemaVersion < 1 || height.SchemaVersion > 2)
  {
    throw std::runtime_error("unsupported height schema_version");
  }
  if (height.SchemaVersion == 1)
  {
    height.Ocean.CoastEnd = 0.52f;
    height.Ocean.DeepOceanDepthRatio = 0.23f;
    height.Ocean.ShelfDepthRatio = 0.18f;
    height.Ocean.CoastDepthRatio = 0.14f;
  }
  if (json.contains("layers") && json["layers"].is_object())
  {
    const auto &layers = json["layers"];
    if (layers.contains("continental"))
    {
      ParseHeightLayer(layers["continental"], height.Continental);
    }
    if (layers.contains("regional"))
    {
      ParseHeightLayer(layers["regional"], height.Regional);
    }
    if (layers.contains("detail"))
    {
      ParseHeightLayer(layers["detail"], height.Detail);
    }
    if (layers.contains("rolling"))
    {
      ParseHeightLayer(layers["rolling"], height.Rolling);
    }
  }
  if (json.contains("overworld") && json["overworld"].is_object())
  {
    const auto &ow = json["overworld"];
    if (ow.contains("sea_bias"))
    {
      height.SeaBias = ow["sea_bias"].get<float>();
    }
    if (ow.contains("curve_exponent"))
    {
      height.CurveExponent = ow["curve_exponent"].get<float>();
    }
    if (ow.contains("ocean_profile") && ow["ocean_profile"].is_object())
    {
      const auto &profile = ow["ocean_profile"];
      auto readRatio = [&profile](const char *key, float fallback)
      { return profile.contains(key) ? profile[key].get<float>() : fallback; };
      height.Ocean.DeepOceanEnd =
          std::clamp(readRatio("deep_ocean_end", 0.22f), 0.05f, 0.80f);
      height.Ocean.ShelfEnd = std::clamp(
          readRatio("shelf_end", 0.38f), height.Ocean.DeepOceanEnd + 0.05f, 0.90f);
      height.Ocean.CoastEnd = std::clamp(
          readRatio("coast_end", height.Ocean.CoastEnd),
          height.Ocean.ShelfEnd + 0.05f, 0.98f);
      height.Ocean.DeepOceanDepthRatio = std::clamp(
          readRatio("deep_ocean_depth_ratio", height.Ocean.DeepOceanDepthRatio),
          0.05f, 0.90f);
      height.Ocean.ShelfDepthRatio = std::clamp(
          readRatio("shelf_depth_ratio", height.Ocean.ShelfDepthRatio), 0.02f,
          height.Ocean.DeepOceanDepthRatio);
      height.Ocean.CoastDepthRatio = std::clamp(
          readRatio("coast_depth_ratio", height.Ocean.CoastDepthRatio), 0.0f,
          height.Ocean.ShelfDepthRatio);
      height.Ocean.LowlandHeightRatio =
          std::clamp(readRatio("lowland_height_ratio", 0.03f), 0.0f, 0.15f);
      height.Ocean.HillHeightRatio = std::clamp(
          readRatio("hill_height_ratio", 0.13f), height.Ocean.LowlandHeightRatio,
          0.30f);
      height.Ocean.HighlandHeightRatio = std::clamp(
          readRatio("highland_height_ratio", 0.22f), height.Ocean.HillHeightRatio,
          0.40f);
    }
  }
  if (json.contains("jitter") && json["jitter"].is_object())
  {
    const auto &j = json["jitter"];
    if (j.contains("scale"))
    {
      height.JitterScale = j["scale"].get<float>();
    }
    if (j.contains("amplitude"))
    {
      height.JitterAmplitude = j["amplitude"].get<float>();
    }
    if (j.contains("erosion_damp"))
    {
      height.JitterErosionDamp = j["erosion_damp"].get<float>();
    }
  }
  height.Loaded = true;
}

void ApplyLakesDocument(const nlohmann::json &json, PackLakesConfig &lakes)
{
  lakes.Enabled = json.value("enabled", lakes.Enabled);
  lakes.CellSize = std::clamp(json.value("cell_size", lakes.CellSize), 48, 512);
  lakes.ChancePerCell =
      std::clamp(json.value("chance_per_cell", lakes.ChancePerCell), 1, 1000);
  lakes.RadiusMin = std::clamp(json.value("radius_min", lakes.RadiusMin), 4, 24);
  lakes.RadiusMax =
      std::clamp(json.value("radius_max", lakes.RadiusMax), lakes.RadiusMin, 24);
  lakes.MinElevationAboveSea = std::clamp(
      json.value("min_elevation_above_sea", lakes.MinElevationAboveSea), 1, 64);
  lakes.MaxElevationAboveSea = std::clamp(
      json.value("max_elevation_above_sea", lakes.MaxElevationAboveSea),
      lakes.MinElevationAboveSea, 96);
  lakes.MaxExcavationDepth = std::clamp(
      json.value("max_excavation_depth", lakes.MaxExcavationDepth), 2, 64);
  lakes.BasinDepthMin =
      std::clamp(json.value("basin_depth_min", lakes.BasinDepthMin), 1, 12);
  lakes.BasinDepthMax = std::clamp(
      json.value("basin_depth_max", lakes.BasinDepthMax), lakes.BasinDepthMin,
      12);
  lakes.MinContinentalness = std::clamp(
      json.value("min_continentalness", lakes.MinContinentalness), 0.0f, 1.0f);
  lakes.MaxContinentalness = std::clamp(
      json.value("max_continentalness", lakes.MaxContinentalness),
      lakes.MinContinentalness, 1.0f);
  lakes.MinMoisture =
      std::clamp(json.value("min_moisture", lakes.MinMoisture), 0.0f, 1.0f);
  lakes.MaxTemperature =
      std::clamp(json.value("max_temperature", lakes.MaxTemperature), 0.0f,
                 1.0f);
  lakes.Loaded = true;
}

void ApplyCavesDocument(const nlohmann::json &json, PackCavesConfig &caves)
{
  caves.MaxDepthBelowSurface =
      json.value("max_depth_below_surface", caves.MaxDepthBelowSurface);
  caves.MinDepthBelowSurface =
      json.value("min_depth_below_surface", caves.MinDepthBelowSurface);
  caves.ChunkGateThreshold =
      json.value("chunk_gate_threshold", caves.ChunkGateThreshold);
  caves.UseDensityField = json.value("use_density_field", caves.UseDensityField);
  caves.DensityCaveAmplitude =
      json.value("density_cave_amplitude", caves.DensityCaveAmplitude);
  if (json.contains("layers") && json["layers"].is_object())
  {
    const auto &layers = json["layers"];
    if (layers.contains("cheese"))
    {
      caves.CheeseScale = layers["cheese"].value("scale", caves.CheeseScale);
      caves.CheeseWeight = layers["cheese"].value("weight", caves.CheeseWeight);
    }
    if (layers.contains("spaghetti"))
    {
      caves.SpaghettiScale =
          layers["spaghetti"].value("scale", caves.SpaghettiScale);
      caves.SpaghettiWeight =
          layers["spaghetti"].value("weight", caves.SpaghettiWeight);
    }
    if (layers.contains("noodle"))
    {
      caves.NoodleScale = layers["noodle"].value("scale", caves.NoodleScale);
      caves.NoodleWeight = layers["noodle"].value("weight", caves.NoodleWeight);
    }
  }
  caves.Loaded = true;
}

void ApplyAquifersDocument(const nlohmann::json &json,
                           PackAquifersConfig &aquifers)
{
  aquifers.CellSizeX = json.value("cell_size_x", aquifers.CellSizeX);
  aquifers.CellSizeY = json.value("cell_size_y", aquifers.CellSizeY);
  aquifers.CellSizeZ = json.value("cell_size_z", aquifers.CellSizeZ);
  aquifers.CellJitter = json.value("cell_jitter", aquifers.CellJitter);
  aquifers.DryCellChance =
      json.value("dry_cell_chance", aquifers.DryCellChance);
  aquifers.WaterLevelOffset =
      json.value("water_level_offset", aquifers.WaterLevelOffset);
  aquifers.WaterLevelAmplitude =
      json.value("water_level_amplitude", aquifers.WaterLevelAmplitude);
  aquifers.BarrierBand = json.value("barrier_band", aquifers.BarrierBand);
  aquifers.BarrierNoiseThreshold =
      json.value("barrier_noise_threshold", aquifers.BarrierNoiseThreshold);
  aquifers.PressureDifferenceThreshold = json.value(
      "pressure_difference_threshold", aquifers.PressureDifferenceThreshold);
  aquifers.LavaMaxY = json.value("lava_max_y", aquifers.LavaMaxY);
  aquifers.LavaCellChance =
      json.value("lava_cell_chance", aquifers.LavaCellChance);
  aquifers.Loaded = true;
}

void LoadPackSubDocument(const std::filesystem::path &root,
                         const char *filename, WorldGenPackDocument kind,
                         WorldGenPack &pack,
                         PackRegistryRetainedSource *source = nullptr)
{
  const std::filesystem::path path = root / filename;
  if (!std::filesystem::exists(path))
  {
    return;
  }
  try
  {
    std::ifstream file(path);
    const auto json =
        ParseAndCloseCatalogFileJson(file, CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(kind, json, pack, source);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: " << filename << " parse error: " << e.what()
              << std::endl;
  }
}

} // namespace

void LoadWorldGenPackSubDocuments(const std::filesystem::path &root,
                                  WorldGenPack &pack,
                                  PackRegistryRetainedSource *source)
{
  LoadPackSubDocument(root, "pipeline.json", WorldGenPackDocument::Pipeline,
                      pack);
  LoadPackSubDocument(root, "height.json", WorldGenPackDocument::Height, pack);
  LoadPackSubDocument(root, "climate.json", WorldGenPackDocument::Climate,
                      pack);
  LoadPackSubDocument(root, "ores.json", WorldGenPackDocument::Ores, pack,
                      source);
  LoadPackSubDocument(root, "caves.json", WorldGenPackDocument::Caves, pack);
  LoadPackSubDocument(root, "aquifers.json", WorldGenPackDocument::Aquifers,
                      pack);
  LoadPackSubDocument(root, "ravines.json", WorldGenPackDocument::Ravines,
                      pack);
  LoadPackSubDocument(root, "valleys.json", WorldGenPackDocument::Valleys,
                      pack);
  LoadPackSubDocument(root, "lakes.json", WorldGenPackDocument::Lakes, pack);
}

void ApplyWorldGenPackDocument(WorldGenPackDocument kind,
                               const nlohmann::json &json, WorldGenPack &pack,
                               PackRegistryRetainedSource *source)
{
  switch (kind)
  {
  case WorldGenPackDocument::Root:
  {
    pack.Id = json.value("id", "default");
    const std::string mode = json.value("biome_mode", "procedural");
    pack.BiomeMode = mode == "image" ? WorldGenBiomeMode::Image
                                     : WorldGenBiomeMode::Procedural;
    pack.BiomeMapBlockScale =
        std::max(1, json.value("biome_map_block_scale", 4));
    if (json.contains("biome_blend_radius"))
    {
      pack.BiomeBlendRadius = json["biome_blend_radius"].get<float>();
    }
    if (json.contains("biome_map_image") && json["biome_map_image"].is_string())
    {
      pack.BiomeMapImagePath = json["biome_map_image"].get<std::string>();
    }
    if (json.contains("pipeline") && json["pipeline"].is_array())
    {
      ParsePipelineStageList(json["pipeline"], pack.Pipeline);
    }
    return;
  }
  case WorldGenPackDocument::Pipeline:
  {
    if (json.contains("stages") && json["stages"].is_array())
    {
      ParsePipelineStageList(json["stages"], pack.Pipeline);
    }
    return;
  }
  case WorldGenPackDocument::Height:
    ApplyHeightDocument(json, pack.Height);
    return;
  case WorldGenPackDocument::Climate:
  {
    if (json.contains("temperature"))
    {
      ParseClimateAxis(json["temperature"], pack.Climate.Temperature);
    }
    if (json.contains("moisture"))
    {
      ParseClimateAxis(json["moisture"], pack.Climate.Moisture);
    }
    if (json.contains("continentalness"))
    {
      ParseClimateAxis(json["continentalness"], pack.Climate.Continentalness);
    }
    if (json.contains("erosion"))
    {
      ParseClimateAxis(json["erosion"], pack.Climate.Erosion);
    }
    if (json.contains("weirdness"))
    {
      ParseClimateAxis(json["weirdness"], pack.Climate.Weirdness);
    }
    if (json.contains("ridge"))
    {
      ParseClimateAxis(json["ridge"], pack.Climate.Ridge);
    }
    pack.Climate.TemperatureLapsePerBlock = std::clamp(
        json.value("temperature_lapse_per_block",
                   pack.Climate.TemperatureLapsePerBlock),
        0.0f, 0.004f);
    pack.Climate.Loaded = true;
    return;
  }
  case WorldGenPackDocument::Ores:
  {
    if (!json.contains("ores") || !json["ores"].is_array())
    {
      return;
    }
    for (const auto &entry : json["ores"])
    {
      if (!entry.is_object() || !entry.contains("slot"))
      {
        continue;
      }
      PackOreRule rule;
      rule.Slot = entry["slot"].get<std::string>();
      rule.YPeak = std::max(1, entry.value("y_peak", rule.YPeak));
      rule.YSpread = std::max(1, entry.value("y_spread", rule.YSpread));
      rule.VeinSize =
          std::clamp(entry.value("vein_size", rule.VeinSize), 1, 32);
      rule.Rarity = std::clamp(entry.value("rarity", rule.Rarity), 0.0f, 1.0f);
      rule.MaxSurfaceOffset =
          std::max(0, entry.value("max_surface_offset", rule.MaxSurfaceOffset));
      rule.BelowSeaLevel = entry.value("below_sea_level", rule.BelowSeaLevel);
      rule.SeedModulo =
          std::max(0, entry.value("seed_modulo", rule.SeedModulo));
      pack.Ores.Rules.push_back(rule);
      if (source)
      {
        source->Ore(pack.Ores.Rules.back());
      }
    }
    pack.Ores.Loaded = !pack.Ores.Rules.empty();
    return;
  }
  case WorldGenPackDocument::Valleys:
  {
    pack.Valleys.Enabled = json.value("enabled", pack.Valleys.Enabled);
    pack.Valleys.MaxDepth = json.value("max_depth", pack.Valleys.MaxDepth);
    pack.Valleys.WidthSigma =
        json.value("width_sigma", pack.Valleys.WidthSigma);
    pack.Valleys.AquaticDepthScale =
        json.value("aquatic_depth_scale", pack.Valleys.AquaticDepthScale);
    pack.Valleys.RiverNoiseScale =
        json.value("river_noise_scale", pack.Valleys.RiverNoiseScale);
    pack.Valleys.FillWater = json.value("fill_water", pack.Valleys.FillWater);
    pack.Valleys.WaterMinStrength =
        json.value("water_min_strength", pack.Valleys.WaterMinStrength);
    pack.Valleys.WaterMinMoisture =
        json.value("water_min_moisture", pack.Valleys.WaterMinMoisture);
    pack.Valleys.WaterSurfaceDepth =
        json.value("water_surface_depth", pack.Valleys.WaterSurfaceDepth);
    pack.Valleys.WaterMaxElevationAboveSea =
        std::clamp(json.value("max_water_elevation_above_sea",
                              pack.Valleys.WaterMaxElevationAboveSea),
                   0, 256);
    pack.Valleys.Loaded = true;
    return;
  }
  case WorldGenPackDocument::Lakes:
    ApplyLakesDocument(json, pack.Lakes);
    return;
  case WorldGenPackDocument::Ravines:
  {
    pack.Ravines.Enabled = json.value("enabled", pack.Ravines.Enabled);
    pack.Ravines.Rarity = json.value("rarity", pack.Ravines.Rarity);
    pack.Ravines.MinDepth = json.value("min_depth", pack.Ravines.MinDepth);
    pack.Ravines.MaxDepth = json.value("max_depth", pack.Ravines.MaxDepth);
    pack.Ravines.AquaticMaxDepth =
        json.value("aquatic_max_depth", pack.Ravines.AquaticMaxDepth);
    pack.Ravines.FillWater = json.value("fill_water", pack.Ravines.FillWater);
    pack.Ravines.FeatherMode =
        json.value("feather_mode", pack.Ravines.FeatherMode);
    pack.Ravines.Loaded = true;
    return;
  }
  case WorldGenPackDocument::Caves:
    ApplyCavesDocument(json, pack.Caves);
    return;
  case WorldGenPackDocument::Aquifers:
    ApplyAquifersDocument(json, pack.Aquifers);
    return;
  }
}

} // namespace cutum
