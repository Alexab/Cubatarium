#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "Diagnostics/MemoryAccounting/FeaturesRefsRetainedSource.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/GenerationQueuedInputSource.h"
#include "WorldGen/Core/WorldGenContentPinTls.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iostream>
#include <mutex>
#include <numeric>
#include <nlohmann/json.hpp>

namespace cutum
{

std::shared_ptr<const ObjectFeatureConfig> UObjectFeatureConfigStorage::Active =
    std::make_shared<ObjectFeatureConfig>();
ImmutableCatalogInputSource UObjectFeatureConfigStorage::ActiveSource=[] {
  ImmutableCatalogInputSource source;CaptureInputSource(source,Active,StlSourceStorage{}.bytes);return source;
}();
std::mutex UObjectFeatureConfigStorage::ActiveSourceMutex;

namespace
{
std::mutex DiagnosticPreparationMutex;
std::atomic<uint64_t> NextDiagnosticRevision{1};

std::unordered_map<std::string, ObjectFeatureRuleMode> &FeatureTypeMap()
{
  static std::unordered_map<std::string, ObjectFeatureRuleMode> types = {
      {"object", ObjectFeatureRuleMode::Object},
      {"scatter_blocks", ObjectFeatureRuleMode::ScatterBlocks},
      {"procedural_tree", ObjectFeatureRuleMode::ProceduralTree},
      {"procedural_shrub", ObjectFeatureRuleMode::ProceduralShrub}};
  return types;
}

std::mutex &FeatureTypeMutex()
{
  static std::mutex mutex;
  return mutex;
}

std::unordered_map<ObjectFeatureRuleMode,
                   std::shared_ptr<const IObjectFeaturePlacementStrategy>> &
PlacementStrategies()
{
  static std::unordered_map<
      ObjectFeatureRuleMode,
      std::shared_ptr<const IObjectFeaturePlacementStrategy>>
      strategies;
  return strategies;
}

std::mutex &PlacementStrategyMutex()
{
  static std::mutex mutex;
  return mutex;
}

std::unordered_map<CaveFeatureKind,
                   std::shared_ptr<const ICaveFeaturePlacementStrategy>> &
CavePlacementStrategies()
{
  static std::unordered_map<
      CaveFeatureKind, std::shared_ptr<const ICaveFeaturePlacementStrategy>>
      strategies;
  return strategies;
}

std::mutex &CavePlacementStrategyMutex()
{
  static std::mutex mutex;
  return mutex;
}

BiomeId ParseBiome(const std::string &name) { return BiomeIdFromString(name); }

void ParseBiomeArray(const nlohmann::json &item, ObjectFeatureRule &rule)
{
  if (item.contains("biomes") && item["biomes"].is_array())
  {
    for (const auto &b : item["biomes"])
    {
      if (b.is_string())
      {
        const std::string key = b.get<std::string>();
        rule.BiomeKeys.push_back(key);
        const BiomeId legacy = ParseBiome(key);
        if (legacy != BiomeId::Invalid)
        {
          rule.Biomes.push_back(legacy);
        }
      }
    }
  }
}

void ParseSubBiomeArray(const nlohmann::json &item, ObjectFeatureRule &rule)
{
  if (item.contains("sub_biomes") && item["sub_biomes"].is_array())
  {
    for (const auto &sub : item["sub_biomes"])
    {
      if (sub.is_string())
      {
        rule.SubBiomes.push_back(SubBiomeIdFromString(sub.get<std::string>()));
      }
    }
  }
}

void ParseEcologyProfile(const nlohmann::json &item, ObjectFeatureRule &rule)
{
  if (!item.contains("ecology") || !item["ecology"].is_object())
  {
    return;
  }
  const nlohmann::json &ecology = item["ecology"];
  const auto parse_axis =
      [&](const char *name, float &min_value, float &max_value, bool &enabled)
  {
    if (!ecology.contains(name))
    {
      return;
    }
    const nlohmann::json &range = ecology[name];
    if (!range.is_array() || range.size() != 2 || !range[0].is_number() ||
        !range[1].is_number())
    {
      return;
    }
    min_value = range[0].get<float>();
    max_value = range[1].get<float>();
    enabled = std::isfinite(min_value) && std::isfinite(max_value) &&
              min_value >= 0.0f && max_value <= 1.0f && min_value < max_value;
  };
  parse_axis("temperature", rule.Ecology.TemperatureMin,
             rule.Ecology.TemperatureMax, rule.Ecology.HasTemperatureRange);
  parse_axis("moisture", rule.Ecology.MoistureMin, rule.Ecology.MoistureMax,
             rule.Ecology.HasMoistureRange);
  if (ecology.contains("elevation"))
  {
    const nlohmann::json &elevation = ecology["elevation"];
    const nlohmann::json *range = &elevation;
    FeatureEcologyProfile::ElevationReference reference =
        FeatureEcologyProfile::ElevationReference::AbsoluteY;
    if (elevation.is_object() && elevation.contains("above_sea_level"))
    {
      range = &elevation["above_sea_level"];
      reference = FeatureEcologyProfile::ElevationReference::SeaLevel;
    }
    if (range->is_array() && range->size() == 2 && (*range)[0].is_number() &&
        (*range)[1].is_number())
    {
      const int minimum = (*range)[0].get<int>();
      const int maximum = (*range)[1].get<int>();
      if (minimum <= maximum)
      {
        rule.Ecology.ElevationRef = reference;
        rule.Ecology.MinElevation = minimum;
        rule.Ecology.MaxElevation = maximum;
      }
    }
  }
  if (ecology.contains("max_slope") && ecology["max_slope"].is_number())
  {
    rule.Ecology.MaxSlope =
        std::clamp(ecology["max_slope"].get<float>(), 0.0f, 64.0f);
  }
}

void ParseDistributionProfile(const nlohmann::json &root,
                              const char *profileName,
                              FeatureDistributionProfile &profile)
{
  if (!root.contains(profileName) || !root[profileName].is_object())
  {
    return;
  }
  const nlohmann::json &source = root[profileName];
  const float scale = source.value("regional_noise_scale", 0.0f);
  const float minDensity = source.value("min_density_multiplier", 1.0f);
  const float maxDensity = source.value("max_density_multiplier", 1.0f);
  if (!std::isfinite(scale) || !std::isfinite(minDensity) ||
      !std::isfinite(maxDensity))
  {
    return;
  }
  profile.RegionalNoiseScale = std::clamp(scale, 0.0f, 0.05f);
  profile.MinDensityMultiplier = std::clamp(minDensity, 0.0f, 2.0f);
  profile.MaxDensityMultiplier = std::clamp(maxDensity, 0.0f, 2.0f);
  if (profile.MinDensityMultiplier > profile.MaxDensityMultiplier)
  {
    std::swap(profile.MinDensityMultiplier, profile.MaxDensityMultiplier);
  }
}

bool ParseRuleArray(const nlohmann::json &arr,
                    std::vector<ObjectFeatureRule> &out,FeatureRulesInputSource &source)
{
  if (!arr.is_array())
  {
    return false;
  }
  for (const auto &item : arr)
  {
    if (!item.is_object())
    {
      continue;
    }
    ObjectFeatureRule rule;
    const std::string modeName = item.value("mode", "object");
    const std::optional<ObjectFeatureRuleMode> mode =
        UObjectFeatureTypeRegistry::Find(modeName);
    if (!mode)
    {
      std::cerr << "ObjectFeatureConfig: unknown feature type '" << modeName
                << "'\n";
      continue;
    }
    rule.Mode = *mode;
    if (rule.Mode == ObjectFeatureRuleMode::ScatterBlocks)
    {
      rule.Scatter.BlockName = item.value("block", "");
      rule.Scatter.Attempts = std::max(1, item.value("attempts", 4));
      rule.Scatter.Radius = std::max(0, item.value("radius", 2));
      rule.Scatter.DyOffset = item.value("dy_offset", 0);
      rule.Scatter.MaxPerChunk = std::max(0, item.value("max_per_chunk", 0));
      if (rule.Scatter.BlockName.empty())
      {
        continue;
      }
    }
    else if (rule.Mode == ObjectFeatureRuleMode::ProceduralTree)
    {
      rule.ObjectName = item.value("species", item.value("object", ""));
      if (rule.ObjectName.empty())
      {
        continue;
      }
      if (item.contains("tree_profile"))
      {
        const nlohmann::json &profile = item["tree_profile"];
        if (!profile.is_object())
        {
          continue;
        }
        rule.Tree.HeightMin = std::clamp(profile.value("height_min", 5), 2, 32);
        rule.Tree.HeightMax =
            std::clamp(profile.value("height_max", 8), rule.Tree.HeightMin, 40);
        rule.Tree.CrownRadiusX =
            std::clamp(profile.value("crown_radius_x", 3), 1, 8);
        rule.Tree.CrownRadiusZ =
            std::clamp(profile.value("crown_radius_z", 3), 1, 8);
        rule.Tree.CrownHeight =
            std::clamp(profile.value("crown_height", 4), 2, 16);
        rule.Tree.BranchCount =
            std::clamp(profile.value("branch_count", 2), 0, 8);
        rule.Tree.CrownLobes =
            std::clamp(profile.value("crown_lobes", 2), 0, 8);
        rule.Tree.LeafDensity =
            std::clamp(profile.value("leaf_density", 0.84f), 0.2f, 1.0f);
        rule.Tree.RootChance =
            std::clamp(profile.value("root_chance", 0.45f), 0.0f, 1.0f);
        rule.Tree.CrownIrregularity =
            std::clamp(profile.value("crown_irregularity", 0.18f), 0.0f, 0.45f);
        rule.Tree.TrunkBlock =
            profile.value("trunk_block", std::string("tree_log"));
        rule.Tree.LeavesBlock =
            profile.value("leaves_block", std::string("tree_leaves"));
        const std::string crown = profile.value("crown_shape", "round");
        if (crown == "conical")
        {
          rule.Tree.CrownShape = TreeCrownShape::Conical;
        }
        else if (crown == "umbrella")
        {
          rule.Tree.CrownShape = TreeCrownShape::Umbrella;
        }
        else if (crown == "columnar")
        {
          rule.Tree.CrownShape = TreeCrownShape::Columnar;
        }
        else
        {
          rule.Tree.CrownShape = TreeCrownShape::Round;
        }
      }
    }
    else if (rule.Mode == ObjectFeatureRuleMode::ProceduralShrub)
    {
      rule.ObjectName = item.value("species", item.value("object", ""));
      if (rule.ObjectName.empty())
      {
        continue;
      }
      if (item.contains("shrub_profile"))
      {
        const nlohmann::json &profile = item["shrub_profile"];
        if (!profile.is_object())
        {
          continue;
        }
        rule.Shrub.HeightMin = std::clamp(profile.value("height_min", 2), 1, 8);
        rule.Shrub.HeightMax = std::clamp(profile.value("height_max", 3),
                                          rule.Shrub.HeightMin, 10);
        rule.Shrub.RadiusX = std::clamp(profile.value("radius_x", 2), 1, 6);
        rule.Shrub.RadiusZ = std::clamp(profile.value("radius_z", 2), 1, 6);
        rule.Shrub.LobeCount =
            std::clamp(profile.value("lobe_count", 4), 1, 10);
        rule.Shrub.LeafDensity =
            std::clamp(profile.value("leaf_density", 0.86f), 0.2f, 1.0f);
        rule.Shrub.CrownIrregularity =
            std::clamp(profile.value("crown_irregularity", 0.22f), 0.0f, 0.5f);
        rule.Shrub.AccentChance =
            std::clamp(profile.value("accent_chance", 0.0f), 0.0f, 1.0f);
        rule.Shrub.StemBlock =
            profile.value("stem_block", std::string("mtg_bush_stem"));
        rule.Shrub.LeavesBlock =
            profile.value("leaves_block", std::string("mtg_bush_leaves"));
        rule.Shrub.AccentBlock = profile.value("accent_block", std::string{});
      }
    }
    else
    {
      rule.ObjectName = item.value("object", "");
      if (rule.ObjectName.empty())
      {
        continue;
      }
    }
    rule.Spacing = item.value("spacing", 0);
    rule.Weight = std::max(1, item.value("weight", 1));
    rule.ChancePerColumn = item.value("chance_per_column", 0);
    rule.SeedOffset = item.value("seed_offset", 0);
    rule.PlacementYOffset = item.value("placement_y_offset", 0);
    if (item.contains("surface_constraint") &&
        item["surface_constraint"].is_string())
    {
      rule.Surface.Kind = SurfaceConstraintKindFromString(
          item["surface_constraint"].get<std::string>());
    }
    if (item.contains("near_water_radius"))
    {
      rule.Surface.NearWaterRadius =
          std::max(1, item["near_water_radius"].get<int>());
    }
    ParseBiomeArray(item, rule);
    ParseSubBiomeArray(item, rule);
    ParseEcologyProfile(item, rule);
    if (rule.BiomeKeys.empty())
    {
      continue;
    }
    source.BeforeRule(rule); // Fresh typed children before actual adoption.
    out.push_back(std::move(rule));
  }
  return true;
}

void ParseCaveFeatureArray(const nlohmann::json &arr,
                          std::vector<CaveFeatureRule> &out,FeatureRulesInputSource &source)
{
  if (!arr.is_array())
  {
    return;
  }
  for (const auto &item : arr)
  {
    if (!item.is_object())
    {
      continue;
    }
    CaveFeatureRule rule;
    const std::string biome = item.value("biome", "");
    if (biome.empty())
    {
      continue;
    }
    rule.BiomeKeyName = biome;
    const BiomeId legacyBiome = BiomeIdFromString(biome);
    if (legacyBiome != BiomeId::Invalid)
    {
      rule.Biome = legacyBiome;
    }

    const std::string kind = item.value("kind", "");
    if (kind == "moss_patch")
    {
      rule.Kind = CaveFeatureKind::MossPatch;
      rule.BlockName = item.value("block", "moss_block");
    }
    else if (kind == "stalagmite")
    {
      rule.Kind = CaveFeatureKind::Stalagmite;
      rule.BlockName = item.value("block", "tuff");
    }
    else if (kind == "amethyst_cluster")
    {
      rule.Kind = CaveFeatureKind::AmethystCluster;
      rule.BlockName = item.value("block", "amethyst_block");
    }
    else
    {
      continue;
    }

    rule.Chance = std::max(1, item.value("chance", rule.Chance));
    rule.Radius = std::clamp(item.value("radius", rule.Radius), 0, 4);
    rule.MaxHeight = std::clamp(item.value("max_height", rule.MaxHeight), 1, 6);
    rule.SeedOffset = item.value("seed_offset", 0U);
    if (!rule.BlockName.empty())
    {
      source.BeforeCave(rule);
      out.push_back(std::move(rule));
    }
  }
}

} // namespace

bool UObjectFeatureTypeRegistry::Register(const std::string &name,
                                          ObjectFeatureRuleMode mode)
{
  if (name.empty())
  {
    return false;
  }
  std::lock_guard<std::mutex> lock(FeatureTypeMutex());
  return FeatureTypeMap().emplace(name, mode).second;
}

std::optional<ObjectFeatureRuleMode>
UObjectFeatureTypeRegistry::Find(const std::string &name)
{
  std::lock_guard<std::mutex> lock(FeatureTypeMutex());
  const auto it = FeatureTypeMap().find(name);
  return it == FeatureTypeMap().end()
             ? std::optional<ObjectFeatureRuleMode>{}
             : std::optional<ObjectFeatureRuleMode>{it->second};
}

bool UObjectFeaturePlacementStrategyRegistry::Register(
    ObjectFeatureRuleMode mode,
    std::shared_ptr<const IObjectFeaturePlacementStrategy> strategy)
{
  if (!strategy)
  {
    return false;
  }
  std::lock_guard<std::mutex> lock(PlacementStrategyMutex());
  const bool inserted=PlacementStrategies().emplace(mode, std::move(strategy)).second;
  if(inserted)AdvanceWorldGenMutableInputRevision();
  return inserted;
}

std::shared_ptr<const IObjectFeaturePlacementStrategy>
UObjectFeaturePlacementStrategyRegistry::Find(ObjectFeatureRuleMode mode)
{
  std::lock_guard<std::mutex> lock(PlacementStrategyMutex());
  const auto it = PlacementStrategies().find(mode);
  return it == PlacementStrategies().end() ? nullptr : it->second;
}

bool UCaveFeaturePlacementStrategyRegistry::Register(
    CaveFeatureKind kind,
    std::shared_ptr<const ICaveFeaturePlacementStrategy> strategy)
{
  if (!strategy)
  {
    return false;
  }
  std::lock_guard<std::mutex> lock(CavePlacementStrategyMutex());
  const bool inserted=CavePlacementStrategies().emplace(kind, std::move(strategy)).second;
  if(inserted)AdvanceWorldGenMutableInputRevision();
  return inserted;
}

std::shared_ptr<const ICaveFeaturePlacementStrategy>
UCaveFeaturePlacementStrategyRegistry::Find(CaveFeatureKind kind)
{
  std::lock_guard<std::mutex> lock(CavePlacementStrategyMutex());
  const auto it = CavePlacementStrategies().find(kind);
  return it == CavePlacementStrategies().end() ? nullptr : it->second;
}

SurfaceConstraintKind SurfaceConstraintKindFromString(const std::string &name)
{
  if (name == "grass")
  {
    return SurfaceConstraintKind::Grass;
  }
  if (name == "near_water")
  {
    return SurfaceConstraintKind::NearWater;
  }
  if (name == "water_surface")
  {
    return SurfaceConstraintKind::WaterSurface;
  }
  if (name == "underwater_floor")
  {
    return SurfaceConstraintKind::UnderwaterFloor;
  }
  return SurfaceConstraintKind::AnyLand;
}

const char *SurfaceConstraintKindToString(SurfaceConstraintKind kind)
{
  switch (kind)
  {
  case SurfaceConstraintKind::Grass:
    return "grass";
  case SurfaceConstraintKind::NearWater:
    return "near_water";
  case SurfaceConstraintKind::WaterSurface:
    return "water_surface";
  case SurfaceConstraintKind::UnderwaterFloor:
    return "underwater_floor";
  case SurfaceConstraintKind::AnyLand:
  default:
    return "any_land";
  }
}

SubBiomeId SubBiomeIdFromString(const std::string &name)
{
  if (name == "woodland")
  {
    return SubBiomeId::Woodland;
  }
  if (name == "dense_forest")
  {
    return SubBiomeId::DenseForest;
  }
  if (name == "sparse_forest")
  {
    return SubBiomeId::SparseForest;
  }
  if (name == "scrub_desert")
  {
    return SubBiomeId::ScrubDesert;
  }
  if (name == "dunes")
  {
    return SubBiomeId::Dunes;
  }
  if (name == "dry")
  {
    return SubBiomeId::SavannaDry;
  }
  if (name == "wet")
  {
    return SubBiomeId::SavannaWet;
  }
  if (name == "scrub_dry")
  {
    return SubBiomeId::ScrubDry;
  }
  if (name == "scrub_wet")
  {
    return SubBiomeId::ScrubWet;
  }
  return SubBiomeId::Default;
}

const char *SubBiomeIdToString(SubBiomeId subBiome)
{
  switch (subBiome)
  {
  case SubBiomeId::Woodland:
    return "woodland";
  case SubBiomeId::DenseForest:
    return "dense_forest";
  case SubBiomeId::SparseForest:
    return "sparse_forest";
  case SubBiomeId::ScrubDesert:
    return "scrub_desert";
  case SubBiomeId::Dunes:
    return "dunes";
  case SubBiomeId::SavannaDry:
    return "dry";
  case SubBiomeId::SavannaWet:
    return "wet";
  case SubBiomeId::ScrubDry:
    return "scrub_dry";
  case SubBiomeId::ScrubWet:
    return "scrub_wet";
  case SubBiomeId::Default:
  default:
    return "default";
  }
}

ObjectFeatureDiagnosticCatalog::ObjectFeatureDiagnosticCatalog(const std::vector<ObjectFeatureRule> &rules)
    : revision(NextDiagnosticRevision.fetch_add(1,std::memory_order_relaxed)),
      Totals(rules.size()),WarningAliases(rules.size()),Warned(rules.size())
{
  std::vector<size_t> sorted(rules.size());
  std::iota(sorted.begin(),sorted.end(),0);
  std::sort(sorted.begin(),sorted.end(),[&](size_t a,size_t b) {return rules[a].ObjectName<rules[b].ObjectName;});
  for(size_t n=0;n<sorted.size();++n)
    WarningAliases[sorted[n]]=n && rules[sorted[n]].ObjectName==rules[sorted[n-1]].ObjectName
        ? WarningAliases[sorted[n-1]] : sorted[n];
}

void ObjectFeatureDiagnosticCatalog::Accumulate(const ObjectFeatureRuleCounters *cells,size_t count) noexcept
{
  std::lock_guard<std::mutex> lock(Mutex);
  for(size_t n=0;n<std::min(count,Totals.size());++n) Totals[n].Add(cells[n]);
}
std::vector<ObjectFeatureRuleCounters> ObjectFeatureDiagnosticCatalog::CopyTotals() const
{std::lock_guard<std::mutex> lock(Mutex);return Totals;}
bool ObjectFeatureDiagnosticCatalog::MarkMissing(size_t index)
{
  std::lock_guard<std::mutex> lock(Mutex);
  auto &flag=Warned.at(WarningAliases.at(index));
  if(flag) return false;
  flag=1; return true;
}
size_t ObjectFeatureDiagnosticCatalog::WarningCount() const
{std::lock_guard<std::mutex> lock(Mutex);return std::count(Warned.begin(),Warned.end(),uint8_t{1});}
ObjectFeatureDiagnosticStorage &ObjectFeatureDiagnosticStorage::operator=(const ObjectFeatureDiagnosticStorage &other) noexcept
{
  if(this!=&other) std::atomic_store_explicit(&State,std::shared_ptr<ObjectFeatureDiagnosticCatalog>{},std::memory_order_release);
  return *this;
}
std::shared_ptr<ObjectFeatureDiagnosticCatalog> ObjectFeatureDiagnosticStorage::Get(const std::vector<ObjectFeatureRule> &rules) const
{
  auto state=std::atomic_load_explicit(&State,std::memory_order_acquire);
  if(state && state->RuleCount()==rules.size()) return state;
  std::lock_guard<std::mutex> lock(DiagnosticPreparationMutex);
  state=std::atomic_load_explicit(&State,std::memory_order_acquire);
  if(!state || state->RuleCount()!=rules.size()) {
    state=std::make_shared<ObjectFeatureDiagnosticCatalog>(rules);
    std::atomic_store_explicit(&State,state,std::memory_order_release);
  }
  return state;
}

std::shared_ptr<const ObjectFeatureConfig> CompileObjectFeatureCatalog(const nlohmann::json &root,ImmutableCatalogInputSource *completedSource)
{
  if(completedSource)*completedSource={};
  if (!root.is_object()) return {};
  FeatureRulesInputSource source;
  auto next = std::make_shared<ObjectFeatureConfig>();
  const auto parseRules = [&](const char *name, auto &rules)
  {
    const auto member = root.find(name);
    if (member != root.end())
    {
      ParseRuleArray(*member, rules,source);
    }
  };
  parseRules("vegetation", next->Vegetation);
  parseRules("ground_cover", next->GroundCover);
  parseRules("decoration", next->Decoration);
  parseRules("structures", next->Structures);
  const auto caves = root.find("cave_features");
  if (caves != root.end())
  {
    ParseCaveFeatureArray(*caves, next->CaveFeatures,source);
  }
  if (root.contains("spatial_distribution") &&
      root["spatial_distribution"].is_object())
  {
    const nlohmann::json &distribution = root["spatial_distribution"];
    ParseDistributionProfile(distribution, "vegetation",
                             next->VegetationDistribution);
    ParseDistributionProfile(distribution, "ground_cover",
                             next->GroundCoverDistribution);
  }
  if (root.contains("structure_placement") &&
      root["structure_placement"].is_object())
  {
    const auto &sp = root["structure_placement"];
    next->structureCellSize = std::max(16, sp.value("cell_size", 64));
    next->structureChancePerCell =
        std::max(1, sp.value("chance_per_cell", 12));
    next->structureMinSpacing = std::max(32, sp.value("min_spacing", 128));
  }
  (void)next->Diagnostics.Get(next->Decoration);
  if(completedSource)UObjectFeatureConfigStorage::CaptureInputSource(*completedSource,next,source.Finish(*next)); // Actual feature birth source emission.
  return next;
}

bool UObjectFeatureConfigStorage::LoadFromFile(
    const std::filesystem::path &path)
{
  const WorldGenBuildLifetime building(WorldGenBuildLifetime::Kind::Features);
  std::shared_ptr<const ObjectFeatureConfig> next;
  ImmutableCatalogInputSource nextSource;
  std::ifstream in(path);
  if (!in.is_open())
  {
    std::cerr << "ObjectFeatureConfig: could not open " << path << std::endl;
    return false;
  }
  try
  {
    const auto root = ParseAndCloseCatalogFileJson(in,CatalogJsonKind::Features);
    next = CompileObjectFeatureCatalog(root,&nextSource);
    if (!next)
    {
      std::cerr << "ObjectFeatureConfig: expected object in " << path << std::endl;
      return false;
    }
  }
  catch (const nlohmann::json::exception &e)
  {
    std::cerr << "ObjectFeatureConfig: parse error " << path << ": " << e.what()
              << std::endl;
    return false;
  }
  const size_t rule_count = next->Vegetation.size() + next->GroundCover.size() +
                            next->Decoration.size() + next->Structures.size() +
                            next->CaveFeatures.size();
  // Path formatting may allocate. Complete it before the no-throw publication
  // so callers never observe an exception after the active version changed.
  std::cout << "ObjectFeatureConfig: loaded " << rule_count << " rules from "
            << path << std::endl;
  {
    std::lock_guard<std::mutex> lock(ActiveSourceMutex);
    WorldGenPublicationHistory::Publish(Active,ActiveSource,std::move(next),nextSource,
                                        &WorldGenPublicationHistory::FeatureRows);
  }
  return true;
}

void UObjectFeatureConfigStorage::CaptureInputSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const ObjectFeatureConfig> &root,const NameStorageEnvelope &body) noexcept
{out.Declare(root,ImmutableCatalogInputSource::Kind::Features,body);}
CatalogInputSourcePublication<ObjectFeatureConfig> UObjectFeatureConfigStorage::GetInputSourceSnapshot()
{std::lock_guard<std::mutex> lock(ActiveSourceMutex);return {GetSnapshot(),ActiveSource};}
size_t UObjectFeatureConfigStorage::InputSourcePublicationInlineBytes() noexcept
{return sizeof(Active)+sizeof(ActiveSource)+sizeof(ActiveSourceMutex);}

std::shared_ptr<const ObjectFeatureConfig>
UObjectFeatureConfigStorage::GetSnapshot()
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

std::shared_ptr<const ObjectFeatureConfig> &UObjectFeatureConfigStorage::ThreadReadKeep()
{thread_local std::shared_ptr<const ObjectFeatureConfig> keep;return keep;}

std::shared_ptr<const ObjectFeatureConfig> UObjectFeatureConfigStorage::GetThreadReadSnapshot()
{return ThreadReadKeep();}

void UObjectFeatureConfigStorage::ReleaseThreadRead() noexcept
{ThreadReadKeep().reset();}

const ObjectFeatureConfig &UObjectFeatureConfigStorage::Get()
{
  if (const WorldGenContentSnapshot *pin = GetPinnedWorldGenContent())
  {
    if (pin->Features)
    {
      return *pin->Features;
    }
  }
  auto &keep=ThreadReadKeep();
  keep = GetSnapshot();
  return *keep;
}

bool UObjectFeatureConfigStorage::IsLoaded()
{
  const auto snap = GetSnapshot();
  if (!snap)
  {
    return false;
  }
  return !(snap->Vegetation.empty() && snap->GroundCover.empty() &&
           snap->Decoration.empty() && snap->Structures.empty() &&
           snap->CaveFeatures.empty());
}

} // namespace cutum
