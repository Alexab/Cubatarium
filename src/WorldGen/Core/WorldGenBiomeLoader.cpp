#include "Diagnostics/MemoryAccounting/PackRegistryRetainedSource.h"
#include "WorldGen/Core/WorldGenPackLoaderInternal.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

namespace
{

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
                        BiomePackDefinition &biomeDef,
                        BiomeCatalogRetainedSource *source)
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
      const bool fresh =
          biomeDef.FeatureWeights.find(prefabName) ==
          biomeDef.FeatureWeights.end();
      biomeDef.FeatureWeights[prefabName] = weightJson.get<float>();
      if (source && fresh)
      {
        source->WeightKey(biomeDef.FeatureWeights.find(prefabName)->first);
      }
    }
  }
}

void ParseSubBiomes(const nlohmann::json &subBiomes,
                    BiomePackDefinition &biomeDef,
                    BiomeCatalogRetainedSource *source)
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
    const auto previous = biomeDef.SubBiomes.find(subId);
    const bool fresh = previous == biomeDef.SubBiomes.end();
    const auto before =
        fresh ? NameStorageEnvelope{0, StlSourceStorage::SupportedProfile(),
                                    false}
              : PackSourceText(previous->second.SubsurfaceSlot);
    biomeDef.SubBiomes[subId] = rule;
    if (source)
    {
      const auto installed = biomeDef.SubBiomes.find(subId);
      if (fresh)
      {
        source->SubKey(installed->first);
      }
      source->ReplaceSubSlot(before, installed->second.SubsurfaceSlot);
    }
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

void ValidateBiomeV2Schema(const nlohmann::json &biomeJson)
{
  const auto validateMultiplier = [](const nlohmann::json &height,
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
    validateMultiplier(height, "base_offset", -64.0f, 64.0f);
    validateMultiplier(height, "amplitude_mul", 0.0f, 4.0f);
    validateMultiplier(height, "volatility_mul", 0.0f, 4.0f);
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

} // namespace

std::vector<BiomeKey> BuiltinWorldGenBiomeKeys()
{
  return {"plains",       "forest",       "desert",     "hills",
          "tundra",       "savanna",      "foothills",  "scrubland",
          "cold_steppe",  "ocean",        "beach",      "mountains",
          "snowy_slopes", "jagged_peaks", "lush_caves", "dripstone_caves",
          "deep_dark"};
}

bool IsValidWorldGenBiomeKey(const std::string &key)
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

BiomePackDefinition
CompileWorldGenBiomeCatalog(const nlohmann::json &biomeJson,
                            const std::string &biomeId,
                            NameStorageEnvelope *completedSource)
{
  if (completedSource)
  {
    *completedSource = {};
  }
  BiomeCatalogRetainedSource source;
  BiomePackDefinition biomeDef;
  biomeDef.SchemaVersion = biomeJson.value("schema_version", 1);
  if (biomeDef.SchemaVersion < 1 || biomeDef.SchemaVersion > 3)
  {
    throw std::runtime_error("unsupported biome schema_version");
  }
  const bool isBuiltin = BiomeIdFromString(biomeId) != BiomeId::Invalid;
  const bool isCaveBuiltin = biomeId == "lush_caves" ||
                             biomeId == "dripstone_caves" ||
                             biomeId == "deep_dark";
  if (biomeDef.SchemaVersion == 1 && !isBuiltin)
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
    const auto parseRange = [&](const char *key, BiomeClimateRange &out)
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
    parseRange("temperature", biomeDef.Climate.Temperature);
    parseRange("moisture", biomeDef.Climate.Moisture);
    parseRange("continentalness", biomeDef.Climate.Continentalness);
    parseRange("erosion", biomeDef.Climate.Erosion);
    parseRange("weirdness", biomeDef.Climate.Weirdness);
    parseRange("ridge", biomeDef.Climate.Ridge);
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
        isCaveBuiltin ? BiomeDomain::Cave : BiomeDomain::Surface;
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
    ParseBiomeFeatures(biomeJson["features"], biomeDef,
                       completedSource ? &source : nullptr);
  }
  if (biomeJson.contains("sub_biomes"))
  {
    ParseSubBiomes(biomeJson["sub_biomes"], biomeDef,
                   completedSource ? &source : nullptr);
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
    ValidateBiomeV2Schema(biomeJson);
  }
  if (completedSource)
  {
    *completedSource = source.Finish(biomeDef);
  }
  return biomeDef;
}

WorldGenPackBiomeIndex
CompileWorldGenPackBiomeIndex(const WorldGenPack &pack,
                              NameStorageEnvelope *registrySource)
{
  if (registrySource)
  {
    *registrySource = {};
  }
  NameStorageEnvelope registry;
  WorldGenPackBiomeIndex index;
  std::vector<BiomeKey> biomeKeys = BuiltinWorldGenBiomeKeys();
  if (pack.Biomes.size() > biomeKeys.max_size() - biomeKeys.size())
  {
    throw std::length_error("biome key capacity overflow");
  }
  biomeKeys.reserve(biomeKeys.size() + pack.Biomes.size());
  for (const auto &[key, definition] : pack.Biomes)
  {
    (void)definition;
    biomeKeys.push_back(key);
  }
  index.Registry = std::make_shared<const UBiomeDefinitionRegistry>(
      std::move(biomeKeys), registrySource ? &registry : nullptr);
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
  if (registrySource)
  {
    *registrySource = registry;
  }
  return index;
}

} // namespace cutum
