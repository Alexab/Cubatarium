#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogLoaderCalls.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "Diagnostics/MemoryAccounting/PackPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/PackRegistryRetainedSource.h"
#include "Core/Memory/GenerationString.h"
#include "Core/Memory/StbiAllocation.h"
#include "ThirdParty/stb_image.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/WorldGenContentPinTls.h"
#include "WorldGen/Core/WorldGenStageMask.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

namespace
{

std::vector<BiomeKey> BuiltinBiomeKeys()
{
  return {"plains",       "forest",       "desert",     "hills",
          "tundra",       "savanna",      "foothills",  "scrubland",
          "cold_steppe",  "ocean",        "beach",      "mountains",
          "snowy_slopes", "jagged_peaks", "lush_caves", "dripstone_caves",
          "deep_dark"};
}

} // namespace

ImmutableCatalogInputSource UWorldGenPack::ActiveSource;
NameStorageEnvelope PackPublicationHistory::ActiveRegistryBody{0,false,false};
std::mutex UWorldGenPack::ActiveSourceMutex;

std::shared_ptr<const WorldGenPack> UWorldGenPack::MakeInitial()
{
  auto pack = std::make_shared<WorldGenPack>();
  NameStorageEnvelope registry;
  pack->BiomeRegistry =
      std::make_shared<const UBiomeDefinitionRegistry>(BuiltinBiomeKeys(),&registry);
  const std::shared_ptr<const WorldGenPack> root=pack;PackRegistryRetainedSource source;
  CaptureInputSource(ActiveSource,root,source.Finish(*pack,registry));
  PackPublicationHistory::ActiveRegistryBody=registry;
  return pack;
}

std::shared_ptr<const WorldGenPack> UWorldGenPack::Active =
    UWorldGenPack::MakeInitial();
std::string UWorldGenPack::ActivePackDir;

namespace
{

RavineFeatherMode ParseRavineFeatherMode(const std::string &mode)
{
  if (mode == "linear")
  {
    return RavineFeatherMode::Linear;
  }
  return RavineFeatherMode::Smoothstep;
}

BiomeId BiomeFromMapColor(uint8_t r, uint8_t g, uint8_t b)
{
  if (r == 0x2d && g == 0x8a && b == 0x3f)
  {
    return BiomeId::Forest;
  }
  if (r == 0xe8 && g == 0xd4 && b == 0x6a)
  {
    return BiomeId::Desert;
  }
  if (r == 0x7a && g == 0x7a && b == 0x7a)
  {
    return BiomeId::Hills;
  }
  if (r == 0xd8 && g == 0xe8 && b == 0xf0)
  {
    return BiomeId::Tundra;
  }
  return BiomeId::Plains;
}

std::shared_ptr<const WorldGenBiomeMapImage> LoadBiomeMapImage(const char *path)
{
  if(!path || !*path) return {};
  int width=0,height=0,comp=0;
  WorldGenBiomeMapImage::OwnedPixels data(stbi_load(path,&width,&height,&comp,3));
  size_t bytes=0;
  if (!data || width<=0 || height<=0 ||
      !CheckedBiomeMapRgbBytes(static_cast<size_t>(width),static_cast<size_t>(height),bytes))
  {
    return {};
  }
  return std::make_shared<WorldGenBiomeMapImage>(width,height,std::move(data),bytes);
}

void ParseBiomeHeight(const nlohmann::json &height, BiomeHeightProfile &out)
{
  if (!height.is_object())
  {
    return;
  }
  if (height.contains("base_offset"))
  {
    out.baseOffsetBlocks = height["base_offset"].get<float>();
  }
  if (height.contains("amplitude_mul"))
  {
    out.amplitudeMultiplier = height["amplitude_mul"].get<float>();
  }
  if (height.contains("volatility_mul"))
  {
    out.volatilityMultiplier = height["volatility_mul"].get<float>();
  }
}

void ParseBiomeFeatures(const nlohmann::json &features,
                        BiomePackDefinition &biomeDef,BiomeCatalogRetainedSource *source)
{
  if (!features.is_object())
  {
    return;
  }
  for (const auto &[poolName, poolJson] : features.items())
  {
    (void)poolName;
    if (!poolJson.is_object())
    {
      continue;
    }
    for (const auto &[prefabName, weightJson] : poolJson.items())
    {
      if (!weightJson.is_number())
      {
        continue;
      }
      const bool fresh=biomeDef.FeatureWeights.find(prefabName)==biomeDef.FeatureWeights.end();
      biomeDef.FeatureWeights[prefabName] = weightJson.get<float>();
      if(source&&fresh)source->WeightKey(biomeDef.FeatureWeights.find(prefabName)->first);
    }
  }
}

void ParseSubBiomes(const nlohmann::json &subBiomes,
                    BiomePackDefinition &biomeDef,BiomeCatalogRetainedSource *source)
{
  if (!subBiomes.is_object())
  {
    return;
  }
  for (const auto &[subId, subJson] : subBiomes.items())
  {
    if (!subJson.is_object())
    {
      continue;
    }
    BiomeSubBiomePackRule rule;
    if (subJson.contains("subsurface") && subJson["subsurface"].is_string())
    {
      rule.SubsurfaceSlot = subJson["subsurface"].get<std::string>();
    }
    if (subJson.contains("vegetation_weight_mul"))
    {
      rule.VegetationWeightMul = subJson["vegetation_weight_mul"].get<float>();
    }
    if (subJson.contains("decoration_weight_mul"))
    {
      rule.DecorationWeightMul = subJson["decoration_weight_mul"].get<float>();
    }
    if (subJson.contains("noise_threshold"))
    {
      rule.NoiseThreshold = subJson["noise_threshold"].get<float>();
    }
    const auto previous=biomeDef.SubBiomes.find(subId);const bool fresh=previous==biomeDef.SubBiomes.end();
    const auto before=fresh?NameStorageEnvelope{0,StlSourceStorage::SupportedProfile(),false}:PackSourceText(previous->second.SubsurfaceSlot);
    biomeDef.SubBiomes[subId] = rule;
    if(source){const auto installed=biomeDef.SubBiomes.find(subId);if(fresh)source->SubKey(installed->first);source->ReplaceSubSlot(before,installed->second.SubsurfaceSlot);}
  }
}

void ParsePalette(const nlohmann::json &palette, BiomePackDefinition &biomeDef)
{
  if (!palette.is_object())
  {
    return;
  }
  if (palette.contains("surface") && palette["surface"].is_string())
  {
    biomeDef.SurfaceSlot = palette["surface"].get<std::string>();
  }
  if (palette.contains("subsurface") && palette["subsurface"].is_string())
  {
    biomeDef.SubsurfaceSlot = palette["subsurface"].get<std::string>();
  }
  if (palette.contains("surface_v3") && palette["surface_v3"].is_string())
  {
    biomeDef.SurfaceSlotV3 = palette["surface_v3"].get<std::string>();
  }
  if (palette.contains("subsurface_v3") && palette["subsurface_v3"].is_string())
  {
    biomeDef.SubsurfaceSlotV3 = palette["subsurface_v3"].get<std::string>();
  }
}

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

void LoadPipelineJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path pipelineJson = root / "pipeline.json";
  if (!std::filesystem::exists(pipelineJson))
  {
    return;
  }
  try
  {
    std::ifstream file(pipelineJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Pipeline,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: pipeline.json parse error: " << e.what()
              << std::endl;
  }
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

void LoadHeightJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path heightJson = root / "height.json";
  if (!std::filesystem::exists(heightJson))
  {
    return;
  }
  try
  {
    std::ifstream file(heightJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Height,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: height.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadClimateJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path climateJson = root / "climate.json";
  if (!std::filesystem::exists(climateJson))
  {
    return;
  }
  try
  {
    std::ifstream file(climateJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Climate,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: climate.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadOresJson(const std::filesystem::path &root, WorldGenPack &pack,PackRegistryRetainedSource *source)
{
  const std::filesystem::path oresJson = root / "ores.json";
  if (!std::filesystem::exists(oresJson))
  {
    return;
  }
  try
  {
    std::ifstream file(oresJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Ores,json,pack,source);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: ores.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadValleysJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path valleys_json = root / "valleys.json";
  if (!std::filesystem::exists(valleys_json))
  {
    return;
  }
  try
  {
    std::ifstream file(valleys_json);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Valleys,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: valleys.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadLakesJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path lakes_json = root / "lakes.json";
  if (!std::filesystem::exists(lakes_json))
  {
    return;
  }
  try
  {
    std::ifstream file(lakes_json);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Lakes,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: lakes.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadRavinesJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path ravines_json = root / "ravines.json";
  if (!std::filesystem::exists(ravines_json))
  {
    return;
  }
  try
  {
    std::ifstream file(ravines_json);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Ravines,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: ravines.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadCavesJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path cavesJson = root / "caves.json";
  if (!std::filesystem::exists(cavesJson))
  {
    return;
  }
  try
  {
    std::ifstream file(cavesJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Caves,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: caves.json parse error: " << e.what()
              << std::endl;
  }
}

void LoadAquifersJson(const std::filesystem::path &root, WorldGenPack &pack)
{
  const std::filesystem::path aquifersJson = root / "aquifers.json";
  if (!std::filesystem::exists(aquifersJson))
  {
    return;
  }
  try
  {
    std::ifstream file(aquifersJson);
    const auto json = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Aquifers,json,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: aquifers.json parse error: " << e.what()
              << std::endl;
  }
}


bool IsValidBiomeKey(const std::string &key)
{
  if (key.empty() || key.size() > 64 || key.front() < 'a' || key.front() > 'z')
  {
    return false;
  }
  for (const unsigned char ch : key)
  {
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_'))
    {
      return false;
    }
  }
  return true;
}

} // namespace

void WorldGenBiomeMapImage::DecoderFree::operator()(unsigned char *pixels) const noexcept
{stbi_image_free(pixels);}

size_t WorldGenBiomeMapImage::DecodedRequestBytes() const noexcept
{return InspectStbiAllocation(Pixels.get()).request_bytes;}

std::shared_ptr<const WorldGenBiomeMapImage> DecodeWorldGenBiomeMapImage(const char *path)
{return LoadBiomeMapImage(path);}

void ApplyWorldGenPackDocument(WorldGenPackDocument kind,
    const nlohmann::json &json, WorldGenPack &pack,PackRegistryRetainedSource *source)
{
  switch(kind)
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
    if (json.contains("biome_map_image") &&
        json["biome_map_image"].is_string())
    {
      pack.BiomeMapImagePath = json["biome_map_image"].get<std::string>();
    }
    if (json.contains("pipeline") && json["pipeline"].is_array())
    {
      pack.Pipeline = WorldGenPackPipeline{};
      pack.Pipeline.Loaded = true;
      for (const auto &stage : json["pipeline"])
      {
        if (stage.is_string())
        {
          const std::string stage_name = stage.get<std::string>();
          ParsePipelineStage(stage_name, pack.Pipeline);
          if (const std::optional<WorldGenStageId> stage_id =
                  WorldGenStageIdFromPipelineString(stage_name))
          {
            pack.Pipeline.StageOrder.push_back(*stage_id);
          }
        }
      }
    }
    return;
  }
  case WorldGenPackDocument::Pipeline:
  {
    if (!json.contains("stages") || !json["stages"].is_array())
    {
      return;
    }
    pack.Pipeline = WorldGenPackPipeline{};
    pack.Pipeline.Loaded = true;
    for (const auto &stage : json["stages"])
    {
      if (stage.is_string())
      {
        const std::string stage_name = stage.get<std::string>();
        ParsePipelineStage(stage_name, pack.Pipeline);
        if (const std::optional<WorldGenStageId> stage_id =
                WorldGenStageIdFromPipelineString(stage_name))
        {
          pack.Pipeline.StageOrder.push_back(*stage_id);
        }
      }
    }
    return;
  }
  case WorldGenPackDocument::Height:
  {
    pack.Height.SchemaVersion = json.value("schema_version", 1);
    if (pack.Height.SchemaVersion < 1 || pack.Height.SchemaVersion > 2)
    {
      throw std::runtime_error("unsupported height schema_version");
    }
    if (pack.Height.SchemaVersion == 1)
    {
      // Height schema 1 scaled ocean depths from sea level toward max_height.
      // Keep that authored behavior for legacy/custom packs.
      pack.Height.Ocean.CoastEnd = 0.52f;
      pack.Height.Ocean.DeepOceanDepthRatio = 0.23f;
      pack.Height.Ocean.ShelfDepthRatio = 0.18f;
      pack.Height.Ocean.CoastDepthRatio = 0.14f;
    }
    if (json.contains("layers") && json["layers"].is_object())
    {
      const auto &layers = json["layers"];
      if (layers.contains("continental"))
      {
        ParseHeightLayer(layers["continental"], pack.Height.Continental);
      }
      if (layers.contains("regional"))
      {
        ParseHeightLayer(layers["regional"], pack.Height.Regional);
      }
      if (layers.contains("detail"))
      {
        ParseHeightLayer(layers["detail"], pack.Height.Detail);
      }
      if (layers.contains("rolling"))
      {
        ParseHeightLayer(layers["rolling"], pack.Height.Rolling);
      }
    }
    if (json.contains("overworld") && json["overworld"].is_object())
    {
      const auto &ow = json["overworld"];
      if (ow.contains("sea_bias"))
      {
        pack.Height.SeaBias = ow["sea_bias"].get<float>();
      }
      if (ow.contains("curve_exponent"))
      {
        pack.Height.CurveExponent = ow["curve_exponent"].get<float>();
      }
      if (ow.contains("ocean_profile") && ow["ocean_profile"].is_object())
      {
        const auto &profile = ow["ocean_profile"];
        auto readRatio = [&profile](const char *key, float fallback)
        {
          return profile.contains(key) ? profile[key].get<float>() : fallback;
        };
        pack.Height.Ocean.DeepOceanEnd =
            std::clamp(readRatio("deep_ocean_end", 0.22f), 0.05f, 0.80f);
        pack.Height.Ocean.ShelfEnd =
            std::clamp(readRatio("shelf_end", 0.38f),
                       pack.Height.Ocean.DeepOceanEnd + 0.05f, 0.90f);
        pack.Height.Ocean.CoastEnd =
            std::clamp(readRatio("coast_end", pack.Height.Ocean.CoastEnd),
                       pack.Height.Ocean.ShelfEnd + 0.05f, 0.98f);
        pack.Height.Ocean.DeepOceanDepthRatio =
            std::clamp(readRatio("deep_ocean_depth_ratio",
                                 pack.Height.Ocean.DeepOceanDepthRatio),
                       0.05f, 0.90f);
        pack.Height.Ocean.ShelfDepthRatio = std::clamp(
            readRatio("shelf_depth_ratio", pack.Height.Ocean.ShelfDepthRatio),
            0.02f, pack.Height.Ocean.DeepOceanDepthRatio);
        pack.Height.Ocean.CoastDepthRatio = std::clamp(
            readRatio("coast_depth_ratio", pack.Height.Ocean.CoastDepthRatio),
            0.0f, pack.Height.Ocean.ShelfDepthRatio);
        pack.Height.Ocean.LowlandHeightRatio =
            std::clamp(readRatio("lowland_height_ratio", 0.03f), 0.0f, 0.15f);
        pack.Height.Ocean.HillHeightRatio =
            std::clamp(readRatio("hill_height_ratio", 0.13f),
                       pack.Height.Ocean.LowlandHeightRatio, 0.30f);
        pack.Height.Ocean.HighlandHeightRatio =
            std::clamp(readRatio("highland_height_ratio", 0.22f),
                       pack.Height.Ocean.HillHeightRatio, 0.40f);
      }
    }
    if (json.contains("jitter") && json["jitter"].is_object())
    {
      const auto &j = json["jitter"];
      if (j.contains("scale"))
      {
        pack.Height.JitterScale = j["scale"].get<float>();
      }
      if (j.contains("amplitude"))
      {
        pack.Height.JitterAmplitude = j["amplitude"].get<float>();
      }
      if (j.contains("erosion_damp"))
      {
        pack.Height.JitterErosionDamp = j["erosion_damp"].get<float>();
      }
    }
    pack.Height.Loaded = true;
    return;
  }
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
    pack.Climate.TemperatureLapsePerBlock =
        std::clamp(json.value("temperature_lapse_per_block",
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
      if(source)source->Ore(pack.Ores.Rules.back());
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
  {
    pack.Lakes.Enabled = json.value("enabled", pack.Lakes.Enabled);
    pack.Lakes.CellSize =
        std::clamp(json.value("cell_size", pack.Lakes.CellSize), 48, 512);
    pack.Lakes.ChancePerCell = std::clamp(
        json.value("chance_per_cell", pack.Lakes.ChancePerCell), 1, 1000);
    pack.Lakes.RadiusMin =
        std::clamp(json.value("radius_min", pack.Lakes.RadiusMin), 4, 24);
    pack.Lakes.RadiusMax =
        std::clamp(json.value("radius_max", pack.Lakes.RadiusMax),
                   pack.Lakes.RadiusMin, 24);
    pack.Lakes.MinElevationAboveSea = std::clamp(
        json.value("min_elevation_above_sea", pack.Lakes.MinElevationAboveSea),
        1, 64);
    pack.Lakes.MaxElevationAboveSea = std::clamp(
        json.value("max_elevation_above_sea", pack.Lakes.MaxElevationAboveSea),
        pack.Lakes.MinElevationAboveSea, 96);
    pack.Lakes.MaxExcavationDepth = std::clamp(
        json.value("max_excavation_depth", pack.Lakes.MaxExcavationDepth), 2,
        64);
    pack.Lakes.BasinDepthMin = std::clamp(
        json.value("basin_depth_min", pack.Lakes.BasinDepthMin), 1, 12);
    pack.Lakes.BasinDepthMax =
        std::clamp(json.value("basin_depth_max", pack.Lakes.BasinDepthMax),
                   pack.Lakes.BasinDepthMin, 12);
    pack.Lakes.MinContinentalness = std::clamp(
        json.value("min_continentalness", pack.Lakes.MinContinentalness), 0.0f,
        1.0f);
    pack.Lakes.MaxContinentalness = std::clamp(
        json.value("max_continentalness", pack.Lakes.MaxContinentalness),
        pack.Lakes.MinContinentalness, 1.0f);
    pack.Lakes.MinMoisture = std::clamp(
        json.value("min_moisture", pack.Lakes.MinMoisture), 0.0f, 1.0f);
    pack.Lakes.MaxTemperature = std::clamp(
        json.value("max_temperature", pack.Lakes.MaxTemperature), 0.0f, 1.0f);
    pack.Lakes.Loaded = true;
    return;
  }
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
  {
    pack.Caves.MaxDepthBelowSurface =
        json.value("max_depth_below_surface", pack.Caves.MaxDepthBelowSurface);
    pack.Caves.MinDepthBelowSurface =
        json.value("min_depth_below_surface", pack.Caves.MinDepthBelowSurface);
    pack.Caves.ChunkGateThreshold =
        json.value("chunk_gate_threshold", pack.Caves.ChunkGateThreshold);
    pack.Caves.UseDensityField =
        json.value("use_density_field", pack.Caves.UseDensityField);
    pack.Caves.DensityCaveAmplitude =
        json.value("density_cave_amplitude", pack.Caves.DensityCaveAmplitude);
    if (json.contains("layers") && json["layers"].is_object())
    {
      const auto &layers = json["layers"];
      if (layers.contains("cheese"))
      {
        pack.Caves.CheeseScale =
            layers["cheese"].value("scale", pack.Caves.CheeseScale);
        pack.Caves.CheeseWeight =
            layers["cheese"].value("weight", pack.Caves.CheeseWeight);
      }
      if (layers.contains("spaghetti"))
      {
        pack.Caves.SpaghettiScale =
            layers["spaghetti"].value("scale", pack.Caves.SpaghettiScale);
        pack.Caves.SpaghettiWeight =
            layers["spaghetti"].value("weight", pack.Caves.SpaghettiWeight);
      }
      if (layers.contains("noodle"))
      {
        pack.Caves.NoodleScale =
            layers["noodle"].value("scale", pack.Caves.NoodleScale);
        pack.Caves.NoodleWeight =
            layers["noodle"].value("weight", pack.Caves.NoodleWeight);
      }
    }
    pack.Caves.Loaded = true;
    return;
  }
  case WorldGenPackDocument::Aquifers:
  {
    pack.Aquifers.CellSizeX =
        json.value("cell_size_x", pack.Aquifers.CellSizeX);
    pack.Aquifers.CellSizeY =
        json.value("cell_size_y", pack.Aquifers.CellSizeY);
    pack.Aquifers.CellSizeZ =
        json.value("cell_size_z", pack.Aquifers.CellSizeZ);
    pack.Aquifers.CellJitter =
        json.value("cell_jitter", pack.Aquifers.CellJitter);
    pack.Aquifers.DryCellChance =
        json.value("dry_cell_chance", pack.Aquifers.DryCellChance);
    pack.Aquifers.WaterLevelOffset =
        json.value("water_level_offset", pack.Aquifers.WaterLevelOffset);
    pack.Aquifers.WaterLevelAmplitude =
        json.value("water_level_amplitude", pack.Aquifers.WaterLevelAmplitude);
    pack.Aquifers.BarrierBand =
        json.value("barrier_band", pack.Aquifers.BarrierBand);
    pack.Aquifers.BarrierNoiseThreshold = json.value(
        "barrier_noise_threshold", pack.Aquifers.BarrierNoiseThreshold);
    pack.Aquifers.PressureDifferenceThreshold =
        json.value("pressure_difference_threshold",
                   pack.Aquifers.PressureDifferenceThreshold);
    pack.Aquifers.LavaMaxY = json.value("lava_max_y", pack.Aquifers.LavaMaxY);
    pack.Aquifers.LavaCellChance =
        json.value("lava_cell_chance", pack.Aquifers.LavaCellChance);
    pack.Aquifers.Loaded = true;
    return;
  }
  }
}

BiomePackDefinition CompileWorldGenBiomeCatalog(const nlohmann::json &biomeJson,
                                   const std::string &biomeId,NameStorageEnvelope *completedSource)
{
  if(completedSource)*completedSource={};BiomeCatalogRetainedSource source;
  BiomePackDefinition biomeDef;
  biomeDef.SchemaVersion = biomeJson.value("schema_version", 1);
  if (biomeDef.SchemaVersion < 1 || biomeDef.SchemaVersion > 3)
  {
    throw std::runtime_error("unsupported biome schema_version");
  }
  const bool is_builtin = BiomeIdFromString(biomeId) != BiomeId::Invalid;
  const bool is_cave_builtin = biomeId == "lush_caves" ||
                               biomeId == "dripstone_caves" ||
                               biomeId == "deep_dark";
  if (biomeDef.SchemaVersion == 1 && !is_builtin)
  {
    throw std::runtime_error(
        "custom biome IDs require schema_version 2 with a climate profile");
  }
  if (biomeDef.SchemaVersion >= 2)
  {
    if (!biomeJson.contains("domain") || !biomeJson["domain"].is_string())
    {
      throw std::runtime_error("schema v2 requires domain surface|cave");
    }
    const std::string domain = biomeJson["domain"].get<std::string>();
    if (domain == "surface")
    {
      biomeDef.Domain = BiomeDomain::Surface;
    }
    else if (domain == "cave")
    {
      biomeDef.Domain = BiomeDomain::Cave;
    }
    else
    {
      throw std::runtime_error("domain must be surface or cave");
    }
    if (!biomeJson.contains("climate") || !biomeJson["climate"].is_object())
    {
      throw std::runtime_error("schema v2 requires a climate object");
    }

    const nlohmann::json &climate = biomeJson["climate"];
    const auto parse_range = [&](const char *key, BiomeClimateRange &out)
    {
      if (!climate.contains(key))
      {
        return;
      }
      const nlohmann::json &range = climate[key];
      if (!range.is_array() || range.size() != 2 || !range[0].is_number() ||
          !range[1].is_number())
      {
        throw std::runtime_error(std::string("climate.") + key +
                                 " must be [min,max]");
      }
      out.Min = range[0].get<float>();
      out.Max = range[1].get<float>();
      if (!std::isfinite(out.Min) || !std::isfinite(out.Max) ||
          out.Min < 0.0f || out.Max > 1.0f || out.Min >= out.Max)
      {
        throw std::runtime_error(std::string("climate.") + key +
                                 " must satisfy 0 <= min < max <= 1");
      }
      out.Enabled = true;
      biomeDef.Climate.Enabled = true;
    };
    parse_range("temperature", biomeDef.Climate.Temperature);
    parse_range("moisture", biomeDef.Climate.Moisture);
    parse_range("continentalness", biomeDef.Climate.Continentalness);
    parse_range("erosion", biomeDef.Climate.Erosion);
    parse_range("weirdness", biomeDef.Climate.Weirdness);
    parse_range("ridge", biomeDef.Climate.Ridge);
    biomeDef.Climate.Weight = climate.value("weight", 1.0f);
    if (!biomeDef.Climate.Enabled || !std::isfinite(biomeDef.Climate.Weight) ||
        biomeDef.Climate.Weight <= 0.0f || biomeDef.Climate.Weight > 100.0f)
    {
      throw std::runtime_error(
          "climate needs at least one axis and weight in (0,100]");
    }
  }
  else
  {
    biomeDef.Domain =
        is_cave_builtin ? BiomeDomain::Cave : BiomeDomain::Surface;
  }

  if (biomeJson.contains("height"))
  {
    ParseBiomeHeight(biomeJson["height"], biomeDef.Height);
  }
  if (biomeJson.contains("palette"))
  {
    ParsePalette(biomeJson["palette"], biomeDef);
  }
  if (biomeJson.contains("features"))
  {
    ParseBiomeFeatures(biomeJson["features"], biomeDef,completedSource?&source:nullptr);
  }
  if (biomeJson.contains("sub_biomes"))
  {
    ParseSubBiomes(biomeJson["sub_biomes"], biomeDef,completedSource?&source:nullptr);
  }
  if (biomeJson.contains("weather"))
  {
    if (biomeDef.SchemaVersion < 3)
    {
      throw std::runtime_error(
          "weather requires biome schema_version 3 or newer");
    }
    const nlohmann::json &weather = biomeJson["weather"];
    if (!weather.is_object())
    {
      throw std::runtime_error("weather must be an object");
    }
    biomeDef.Weather.TemperatureOffset =
        weather.value("temperature_offset", 0.0f);
    biomeDef.Weather.PrecipitationMultiplier =
        weather.value("precipitation_multiplier", 1.0f);
    biomeDef.Weather.WindExposure = weather.value("wind_exposure", 1.0f);
    if (!std::isfinite(biomeDef.Weather.TemperatureOffset) ||
        biomeDef.Weather.TemperatureOffset < -0.5f ||
        biomeDef.Weather.TemperatureOffset > 0.5f ||
        !std::isfinite(biomeDef.Weather.PrecipitationMultiplier) ||
        biomeDef.Weather.PrecipitationMultiplier < 0.0f ||
        biomeDef.Weather.PrecipitationMultiplier > 4.0f ||
        !std::isfinite(biomeDef.Weather.WindExposure) ||
        biomeDef.Weather.WindExposure < 0.0f ||
        biomeDef.Weather.WindExposure > 2.0f)
    {
      throw std::runtime_error("weather values are outside supported ranges");
    }
    biomeDef.Weather.Defined = true;
  }
  if (biomeDef.SchemaVersion >= 2)
  {
    const auto validate_multiplier = [](const nlohmann::json &height,
                                        const char *field, float minValue,
                                        float maxValue)
    {
      if (!height.contains(field))
      {
        return;
      }
      if (!height[field].is_number())
      {
        throw std::runtime_error(std::string("height.") + field +
                                 " must be numeric");
      }
      const float value = height[field].get<float>();
      if (!std::isfinite(value) || value < minValue || value > maxValue)
      {
        throw std::runtime_error(std::string("height.") + field +
                                 " is outside the supported range");
      }
    };
    if (biomeJson.contains("height"))
    {
      if (!biomeJson["height"].is_object())
      {
        throw std::runtime_error("height must be an object");
      }
      const nlohmann::json &height = biomeJson["height"];
      validate_multiplier(height, "base_offset", -64.0f, 64.0f);
      validate_multiplier(height, "amplitude_mul", 0.0f, 4.0f);
      validate_multiplier(height, "volatility_mul", 0.0f, 4.0f);
    }
    if (biomeJson.contains("palette"))
    {
      const nlohmann::json &palette = biomeJson["palette"];
      if (!palette.is_object())
      {
        throw std::runtime_error("palette must be an object");
      }
      for (const char *slot :
           {"surface", "subsurface", "surface_v3", "subsurface_v3"})
      {
        if (palette.contains(slot) &&
            (!palette[slot].is_string() ||
             palette[slot].get<std::string>().empty()))
        {
          throw std::runtime_error(std::string("palette.") + slot +
                                   " must be a non-empty slot name");
        }
      }
    }
    if (biomeJson.contains("features"))
    {
      const nlohmann::json &features = biomeJson["features"];
      if (!features.is_object())
      {
        throw std::runtime_error("features must be an object");
      }
      for (const auto &[pool, entries] : features.items())
      {
        if (pool != "vegetation" && pool != "ground_cover" &&
            pool != "decoration" && pool != "structures" &&
            pool != "cave_features")
        {
          throw std::runtime_error("unknown feature pool '" + pool + "'");
        }
        if (!entries.is_object())
        {
          throw std::runtime_error("feature pool '" + pool +
                                   "' must be an object");
        }
        for (const auto &[feature, value] : entries.items())
        {
          if (feature.empty() || !value.is_number())
          {
            throw std::runtime_error("invalid feature weight in pool '" + pool +
                                     "'");
          }
          const float weight = value.get<float>();
          if (!std::isfinite(weight) || weight < 0.0f || weight > 100.0f)
          {
            throw std::runtime_error("feature weight is outside [0,100]");
          }
        }
      }
    }
  }
  if(completedSource)*completedSource=source.Finish(biomeDef);
  return biomeDef;
}

WorldGenPackBiomeIndex CompileWorldGenPackBiomeIndex(const WorldGenPack &pack,NameStorageEnvelope *registrySource)
{
  if(registrySource)*registrySource={};NameStorageEnvelope registry;
  WorldGenPackBiomeIndex index;
  std::vector<BiomeKey> biomeKeys = BuiltinBiomeKeys();
  if (pack.Biomes.size() > biomeKeys.max_size() - biomeKeys.size())
    throw std::length_error("biome key capacity overflow");
  biomeKeys.reserve(biomeKeys.size() + pack.Biomes.size());
  for (const auto &[key, definition] : pack.Biomes)
  {
    (void)definition;
    biomeKeys.push_back(key);
  }
  index.Registry =
      std::make_shared<const UBiomeDefinitionRegistry>(std::move(biomeKeys),registrySource?&registry:nullptr);
  for (size_t i = 0; i < index.Registry->Size(); ++i)
  {
    const BiomeHandle handle{static_cast<uint32_t>(i)};
    const BiomeKey *key = index.Registry->Key(handle);
    if (!key || BiomeIdFromString(*key) != BiomeId::Invalid)
    {
      continue;
    }
    const auto definition = pack.Biomes.find(*key);
    if (definition == pack.Biomes.end() || !definition->second.Climate.Enabled)
    {
      continue;
    }
    if (definition->second.Domain == BiomeDomain::Surface)
    {
      index.Surface.push_back(handle);
    }
    else
    {
      index.Cave.push_back(handle);
    }
  }

  if(registrySource)*registrySource=registry;
  return index;
}

bool UWorldGenPack::LoadFromDirectory(const std::string &packDir)
{
  const WorldGenBuildLifetime building(WorldGenBuildLifetime::Kind::Pack);
  WorldGenPack pack{};
  PackRegistryRetainedSource source;
  const std::filesystem::path root(packDir);
  const std::filesystem::path packJson = root / "pack.json";
  if (!std::filesystem::exists(packJson))
  {
    std::cerr << "WorldGenPack: missing " << packJson.string() << std::endl;
    return false;
  }

  try
  {
    std::ifstream file(packJson);
    const auto rootJson = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Root,rootJson,pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: parse error: " << e.what() << std::endl;
    return false;
  }

  LoadPipelineJson(root, pack);
  LoadHeightJson(root, pack);
  LoadClimateJson(root, pack);
  LoadOresJson(root, pack,&source);
  LoadCavesJson(root, pack);
  LoadAquifersJson(root, pack);
  LoadRavinesJson(root, pack);
  LoadValleysJson(root, pack);
  LoadLakesJson(root, pack);

  const std::filesystem::path biomesDir = root / "biomes";
  if (std::filesystem::exists(biomesDir))
  {
    for (const auto &entry : std::filesystem::directory_iterator(biomesDir))
    {
      if (!entry.is_regular_file() || entry.path().extension() != ".json")
      {
        continue;
      }
      try
      {
        std::ifstream biomeFile(entry.path());
        const auto biomeJson = ParseAndCloseCatalogFileJson(biomeFile,CatalogJsonKind::Pack);
        const std::string biomeId =
            biomeJson.value("id", entry.path().stem().string());
        if (!IsValidBiomeKey(biomeId))
        {
          throw std::runtime_error("invalid biome ID '" + biomeId + "'");
        }
        if (pack.Biomes.count(biomeId) != 0)
        {
          throw std::runtime_error("duplicate biome ID '" + biomeId + "'");
        }
        NameStorageEnvelope child;
        auto biome=CompileWorldGenBiomeCatalog(biomeJson,biomeId,&child);
        const auto installed=pack.Biomes.emplace(biomeId,std::move(biome));
        source.Biome(installed.first->first,child);
      }
      catch (const std::exception &e)
      {
        std::cerr << "WorldGenPack: biome parse error in "
                  << entry.path().string() << ": " << e.what() << std::endl;
        return false;
      }
    }
  }

  NameStorageEnvelope registry;
  auto biomeIndex = CompileWorldGenPackBiomeIndex(pack,&registry);
  pack.BiomeRegistry = std::move(biomeIndex.Registry);
  pack.SurfaceClimateBiomes = std::move(biomeIndex.Surface);
  pack.CaveClimateBiomes = std::move(biomeIndex.Cave);

  if (pack.BiomeMode == WorldGenBiomeMode::Image &&
      !pack.BiomeMapImagePath.empty())
  {
    const std::filesystem::path imagePath = root / pack.BiomeMapImagePath;
    pack.BiomeMapImage=DecodeWorldGenBiomeMapImage(imagePath.string().c_str());
    if (!pack.BiomeMapImage)
    {
      std::cerr << "WorldGenPack: failed to load biome map image "
                << imagePath.string() << std::endl;
      pack.BiomeMode = WorldGenBiomeMode::Procedural;
    }
  }

  std::cout << "WorldGenPack: loaded '" << pack.Id << "' with "
            << pack.Biomes.size() << " biome profile(s)"
            << (pack.Pipeline.Loaded ? " + pipeline" : "") << std::endl;
  // Prepare both owners before changing the active state. In particular,
  // copying the reload directory may throw even after the pack was built.
  std::string nextDirectory(packDir);
  auto next = std::make_shared<const WorldGenPack>(std::move(pack));
  ImmutableCatalogInputSource nextSource;
  CaptureInputSource(nextSource,next,source.Finish(*next,registry)); // Actual successful pack birth source emission.
  Publish(std::move(next),nextSource,registry);
  ActivePackDir.swap(nextDirectory);
  return true;
}

bool UWorldGenPack::LoadPackId(const std::string &packId)
{
  static const std::string defaultId = "default";
  const std::string &id = packId.empty() ? defaultId : packId;
  const UGenerationString dir({"content/worldgen_packs/", id});
  if (ActivePackDir == dir.Get() && Get().Id == id && !Get().Biomes.empty())
  {
    return true;
  }
  CatalogLoaderCalls::Begin(CatalogLoaderCalls::Source::Pipeline);
  return LoadFromDirectory(dir.Get());
}

bool UWorldGenPack::ReloadActive()
{
  if (ActivePackDir.empty())
  {
    return LoadPackId("default");
  }
  return LoadFromDirectory(ActivePackDir);
}

std::vector<std::string> UWorldGenPack::ListPackIds()
{
  std::vector<std::string> ids;
  const std::filesystem::path root("content/worldgen_packs");
  if (!std::filesystem::exists(root))
  {
    return ids;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    if (std::filesystem::exists(entry.path() / "pack.json"))
    {
      ids.push_back(entry.path().filename().string());
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

std::vector<WorldGenPackInfo> UWorldGenPack::ListPackInfos()
{
  std::vector<WorldGenPackInfo> infos;
  const std::filesystem::path root("content/worldgen_packs");
  if (!std::filesystem::exists(root))
  {
    return infos;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    const std::filesystem::path packJson = entry.path() / "pack.json";
    if (!std::filesystem::exists(packJson))
    {
      continue;
    }
    try
    {
      std::ifstream file(packJson);
      const auto rootJson = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack);
      WorldGenPackInfo info;
      info.Id = rootJson.value("id", entry.path().filename().string());
      info.Description = rootJson.value("description", std::string{});
      infos.push_back(std::move(info));
    }
    catch (const std::exception &ex)
    {
      std::cerr << "WorldGenPack: failed to read " << packJson.string() << ": "
                << ex.what() << std::endl;
    }
  }
  std::sort(infos.begin(), infos.end(),
            [](const WorldGenPackInfo &a, const WorldGenPackInfo &b)
            { return a.Id < b.Id; });
  return infos;
}

PackPublicationHistory *PackPublicationHistory::Observer=nullptr;

PackPublicationHistory::PackPublicationHistory(Entry *storage,size_t capacity)
    : Storage(storage),Capacity(capacity)
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  if (!Observer && (storage || !capacity)) Observer=this;
}

PackPublicationHistory::~PackPublicationHistory()
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  if (Observer==this) Observer=nullptr;
  while (Used) Storage[--Used]={};
}

void PackPublicationHistory::Prune() noexcept
{
  size_t live=0;
  for (size_t i=0;i<Used;++i)
    if (!Storage[i].Released())
    {
      if (live!=i) Storage[live]=std::move(Storage[i]);
      auto &entry=Storage[live];
      if (entry.pack.expired())
      {
        entry.pack.reset();
        entry.source={};
        if (entry.registry.expired()) entry.registry.reset();
        if (entry.image.expired()) entry.image.reset();
      }
      ++live;
    }
  while (Used>live) Storage[--Used]={};
}

void PackPublicationHistory::Retire(const Entry &entry) noexcept
{
  if (Lost || entry.Released()) return;
  Prune();
  if (Used==Capacity) Lost=true;
  else Storage[Used++]=entry;
}

bool PackPublicationHistory::Read(Entry *out,size_t capacity,size_t &count)
{return ReadRetained(out,capacity,count,true);}

bool PackPublicationHistory::ReadRetained(Entry *out,size_t capacity,size_t &count,bool requirePack)
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  count=0;
  if (Observer!=this || Lost) return false;
  Prune();
  if (Used>capacity || (Used && !out)) return false;
  for (size_t i=0;i<Used;++i)
    if (requirePack && Storage[i].pack.expired()) return false;
  for (size_t i=0;i<Used;++i) out[i]=Storage[i];
  count=Used;
  return true;
}

void UWorldGenPack::Publish(std::shared_ptr<const WorldGenPack> pack,const ImmutableCatalogInputSource &source,
                            const NameStorageEnvelope &registryBody)
{
  std::lock_guard<std::mutex> lock(ActiveSourceMutex);
  const auto previousRegistry=PackPublicationHistory::ActiveRegistryBody;
  PackPublicationHistory::ActiveRegistryBody=registryBody;
  if (auto *history=PackPublicationHistory::Observer)
  {
    auto old=std::atomic_exchange_explicit(&Active,std::move(pack),std::memory_order_acq_rel);
    if (old)
    {
      PackPublicationHistory::Entry entry{old,ActiveSource,old->BiomeRegistry,old->BiomeMapImage,previousRegistry};
      old.reset();
      history->Retire(entry);
    }
    ActiveSource=source;
    return;
  }
  ActiveSource=source;
  std::atomic_store_explicit(&Active, std::move(pack),
                             std::memory_order_release);
}

void UWorldGenPack::CaptureInputSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const WorldGenPack> &root,const NameStorageEnvelope &body) noexcept
{out.Declare(root,ImmutableCatalogInputSource::Kind::Pack,body);}
CatalogInputSourcePublication<WorldGenPack> UWorldGenPack::GetInputSourceSnapshot()
{std::lock_guard<std::mutex> lock(ActiveSourceMutex);return {GetSnapshot(),ActiveSource};}
size_t UWorldGenPack::InputSourcePublicationInlineBytes() noexcept
{return sizeof(Active)+sizeof(ActiveSource)+sizeof(ActiveSourceMutex);}

std::shared_ptr<const WorldGenPack> UWorldGenPack::GetSnapshot()
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

std::shared_ptr<const WorldGenPack> &UWorldGenPack::ThreadReadKeep()
{thread_local std::shared_ptr<const WorldGenPack> keep;return keep;}

std::shared_ptr<const WorldGenPack> UWorldGenPack::GetThreadReadSnapshot()
{return ThreadReadKeep();}

void UWorldGenPack::ReleaseThreadRead() noexcept
{ThreadReadKeep().reset();}

const WorldGenPack &UWorldGenPack::Get()
{
  if (const WorldGenContentSnapshot *pin = GetPinnedWorldGenContent())
  {
    if (pin->Pack)
    {
      return *pin->Pack;
    }
  }
  auto &keep=ThreadReadKeep();
  keep = GetSnapshot();
  return *keep;
}

const PackHeightConfig &UWorldGenPack::HeightConfig() { return Get().Height; }

const PackClimateConfig &UWorldGenPack::ClimateConfig()
{
  return Get().Climate;
}

const PackOresConfig &UWorldGenPack::OresConfig() { return Get().Ores; }

const PackCavesConfig &UWorldGenPack::CavesConfig() { return Get().Caves; }

const PackAquifersConfig &UWorldGenPack::AquifersConfig()
{
  return Get().Aquifers;
}

const PackRavinesConfig &UWorldGenPack::RavinesConfig()
{
  return Get().Ravines;
}

const PackValleysConfig &UWorldGenPack::ValleysConfig()
{
  return Get().Valleys;
}

const PackLakesConfig &UWorldGenPack::LakesConfig() { return Get().Lakes; }

void UWorldGenPack::ApplyPackCaveDefaults(ProceduralSettings &settings,
                                          bool preserveUserFields)
{
  const PackCavesConfig &caves = Get().Caves;
  if (!caves.Loaded)
  {
    return;
  }
  if (!preserveUserFields)
  {
    settings.Caves.maxDepthBelowSurface = caves.MaxDepthBelowSurface;
  }
  settings.Caves.minDepthBelowSurface = caves.MinDepthBelowSurface;
  settings.Caves.chunkGateThreshold = caves.ChunkGateThreshold;
  settings.Caves.useDensityField = caves.UseDensityField;
  settings.Caves.densityCaveAmplitude = caves.DensityCaveAmplitude;
  settings.Caves.cheeseScale = caves.CheeseScale;
  settings.Caves.cheeseWeight = caves.CheeseWeight;
  settings.Caves.spaghettiScale = caves.SpaghettiScale;
  settings.Caves.spaghettiWeight = caves.SpaghettiWeight;
  settings.Caves.noodleScale = caves.NoodleScale;
  settings.Caves.noodleWeight = caves.NoodleWeight;
}

void UWorldGenPack::ApplyPackRavineDefaults(ProceduralSettings &settings,
                                            bool preserveUserFields)
{
  const PackRavinesConfig &ravines = Get().Ravines;
  if (!ravines.Loaded)
  {
    return;
  }
  if (!preserveUserFields)
  {
    settings.Ravines.enabled = ravines.Enabled;
    settings.Ravines.rarity = ravines.Rarity;
    settings.Ravines.aquaticMaxDepth = ravines.AquaticMaxDepth;
    settings.Ravines.fillWater = ravines.FillWater;
  }
  settings.Ravines.minDepth = ravines.MinDepth;
  settings.Ravines.maxDepth = ravines.MaxDepth;
  settings.Ravines.featherMode = ParseRavineFeatherMode(ravines.FeatherMode);
}

const BiomeHeightProfile *
UWorldGenPack::HeightProfileFor(const std::string &biomeId)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(biomeId);
  if (!def)
  {
    return nullptr;
  }
  return &def->Height;
}

const BiomePackDefinition *
UWorldGenPack::BiomeDefinitionFor(const std::string &biomeId)
{
  const WorldGenPack &pack = Get();
  const auto it = pack.Biomes.find(biomeId);
  if (it == pack.Biomes.end())
  {
    return nullptr;
  }
  return &it->second;
}

float UWorldGenPack::FeatureWeightMultiplier(const std::string &biomeId,
                                             const std::string &prefabName)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(biomeId);
  if (!def)
  {
    return 1.0f;
  }
  const auto prefabIt = def->FeatureWeights.find(prefabName);
  if (prefabIt != def->FeatureWeights.end())
  {
    return std::max(0.0f, prefabIt->second);
  }
  const UGenerationString mapgenKey({prefabName,"_mapgen"});
  const auto mapgenIt = def->FeatureWeights.find(mapgenKey.Get());
  if (mapgenIt != def->FeatureWeights.end())
  {
    return std::max(0.0f, mapgenIt->second);
  }
  return 1.0f;
}

float UWorldGenPack::SubBiomePoolWeightMultiplier(const std::string &biomeId,
                                                  SubBiomeId subBiome,
                                                  ObjectFeaturePool pool)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(biomeId);
  if (!def)
  {
    return 1.0f;
  }
  const auto subIt = def->SubBiomes.find(SubBiomeIdToString(subBiome));
  if (subIt == def->SubBiomes.end())
  {
    return 1.0f;
  }
  if (pool == ObjectFeaturePool::Vegetation)
  {
    return std::max(0.1f, subIt->second.VegetationWeightMul);
  }
  if (pool == ObjectFeaturePool::Decoration)
  {
    return std::max(0.1f, subIt->second.DecorationWeightMul);
  }
  return 1.0f;
}

BiomeId UWorldGenPack::BiomeAtImage(int worldX, int worldZ)
{
  const auto &pack=Get();
  const auto &image=pack.BiomeMapImage;
  if (!image || !image->Data() || !image->ByteCount() || image->Width<=0 || image->Height<=0)
  {
    return BiomeId::Plains;
  }
  const int scale = std::max(1, pack.BiomeMapBlockScale);
  const auto wrap=[](int coordinate,int size) {const int remainder=coordinate%size;return remainder<0 ? remainder+size : remainder;};
  const int px = wrap(worldX/scale,image->Width);
  const int pz = wrap(worldZ/scale,image->Height);
  const size_t idx =
      (static_cast<size_t>(pz) * static_cast<size_t>(image->Width) +
       static_cast<size_t>(px)) *
      3;
  if (idx >= image->ByteCount() || image->ByteCount()-idx<3)
  {
    return BiomeId::Plains;
  }
  const auto *pixels=image->Data();
  return BiomeFromMapColor(pixels[idx],pixels[idx+1],pixels[idx+2]);
}

} // namespace cutum
