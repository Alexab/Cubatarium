#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Core/WorldGenInputState.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace
{

ObjectFeatureRule ToFeatureRule(const WorldGenObjectEntry &entry,NameStorageEnvelope *completed=nullptr)
{
  WorldGenResolvedRuleSource source;
  ObjectFeatureRule rule;
  rule.ObjectName = entry.ObjectName;
  rule.Spacing = entry.Spacing;
  rule.Weight = entry.Weight;
  rule.ChancePerColumn = entry.ChancePerColumn;
  rule.SeedOffset = entry.SeedOffset;
  rule.PlacementYOffset = entry.PlacementYOffset;
  rule.Mode = entry.Mode;
  rule.Scatter = entry.Scatter;
  rule.Surface = entry.Surface;
  rule.Tree = entry.Tree;
  rule.Shrub = entry.Shrub;
  rule.Ecology = entry.Ecology;
  rule.BiomeKeys.reserve(entry.Biomes.size());
  rule.Biomes.reserve(entry.Biomes.size());
  rule.SubBiomes.reserve(entry.SubBiomes.size());
  for (const auto &b : entry.Biomes)
  {
    rule.BiomeKeys.push_back(b);
    source.Key(rule.BiomeKeys.back());
    const BiomeId biome = BiomeIdFromString(b);
    if (biome != BiomeId::Invalid)
    {
      rule.Biomes.push_back(biome);
    }
  }
  for (const auto &s : entry.SubBiomes)
  {
    rule.SubBiomes.push_back(SubBiomeIdFromString(s));
  }
  if(completed)*completed=source.Finish(rule);
  return rule;
}

ObjectFeatureRule CopyResolvedFeatureRule(const ObjectFeatureRule &old,NameStorageEnvelope &completed)
{
  ObjectFeatureRule rule;WorldGenResolvedRuleSource source;
  rule.ObjectName=old.ObjectName;rule.Biomes=old.Biomes;rule.Spacing=old.Spacing;rule.Weight=old.Weight;
  rule.ChancePerColumn=old.ChancePerColumn;rule.SeedOffset=old.SeedOffset;rule.PlacementYOffset=old.PlacementYOffset;
  rule.SubBiomes=old.SubBiomes;rule.Mode=old.Mode;rule.Scatter=old.Scatter;rule.Surface=old.Surface;
  rule.Tree=old.Tree;rule.Shrub=old.Shrub;rule.Ecology=old.Ecology;
  rule.BiomeKeys.reserve(old.BiomeKeys.size());for(const auto &key:old.BiomeKeys){rule.BiomeKeys.push_back(key);source.Key(rule.BiomeKeys.back());}
  completed=source.Finish(rule);return rule;
}

WorldGenObjectEntry FromFeatureRule(const ObjectFeatureRule &rule,NameStorageEnvelope *completed=nullptr)
{
  WorldGenEntryRetainedSource source;
  WorldGenObjectEntry entry;
  entry.ObjectName = rule.ObjectName;
  entry.Spacing = rule.Spacing;
  entry.Weight = rule.Weight;
  entry.ChancePerColumn = rule.ChancePerColumn;
  entry.SeedOffset = rule.SeedOffset;
  entry.PlacementYOffset = rule.PlacementYOffset;
  entry.Mode = rule.Mode;
  entry.Scatter = rule.Scatter;
  entry.Surface = rule.Surface;
  entry.Tree = rule.Tree;
  entry.Shrub = rule.Shrub;
  entry.Ecology = rule.Ecology;
  if (!rule.BiomeKeys.empty())
  {
    entry.Biomes.reserve(rule.BiomeKeys.size());
    for(const auto &key:rule.BiomeKeys){entry.Biomes.push_back(key);source.Key(entry.Biomes.back());}
  }
  else
  {
    for (BiomeId b : rule.Biomes)
    {
      if (b != BiomeId::Invalid)
      {
        entry.Biomes.push_back(BiomeIdToString(b));
        source.Key(entry.Biomes.back());
      }
    }
  }
  for (SubBiomeId s : rule.SubBiomes)
  {
    entry.SubBiomes.push_back(SubBiomeIdToString(s));
    source.Key(entry.SubBiomes.back());
  }
  if(completed)*completed=source.Finish(entry);
  return entry;
}

TreeCrownShape ParseTreeCrownShape(const std::string &name)
{
  if (name == "conical")
  {
    return TreeCrownShape::Conical;
  }
  if (name == "umbrella")
  {
    return TreeCrownShape::Umbrella;
  }
  if (name == "columnar")
  {
    return TreeCrownShape::Columnar;
  }
  return TreeCrownShape::Round;
}

const char *TreeCrownShapeName(TreeCrownShape shape)
{
  switch (shape)
  {
  case TreeCrownShape::Conical:
    return "conical";
  case TreeCrownShape::Umbrella:
    return "umbrella";
  case TreeCrownShape::Columnar:
    return "columnar";
  case TreeCrownShape::Round:
  default:
    return "round";
  }
}

void ParseTreeProfile(const nlohmann::json &profile, TreeSpeciesProfile &tree)
{
  if (!profile.is_object())
  {
    return;
  }
  tree.HeightMin = std::clamp(profile.value("height_min", 5), 2, 32);
  tree.HeightMax =
      std::clamp(profile.value("height_max", 8), tree.HeightMin, 40);
  tree.CrownRadiusX = std::clamp(profile.value("crown_radius_x", 3), 1, 8);
  tree.CrownRadiusZ = std::clamp(profile.value("crown_radius_z", 3), 1, 8);
  tree.CrownHeight = std::clamp(profile.value("crown_height", 4), 2, 16);
  tree.BranchCount = std::clamp(profile.value("branch_count", 2), 0, 8);
  tree.CrownLobes = std::clamp(profile.value("crown_lobes", 2), 0, 8);
  tree.LeafDensity =
      std::clamp(profile.value("leaf_density", 0.84f), 0.2f, 1.0f);
  tree.RootChance = std::clamp(profile.value("root_chance", 0.45f), 0.0f, 1.0f);
  tree.CrownIrregularity =
      std::clamp(profile.value("crown_irregularity", 0.18f), 0.0f, 0.45f);
  tree.TrunkBlock = profile.value("trunk_block", std::string("tree_log"));
  tree.LeavesBlock = profile.value("leaves_block", std::string("tree_leaves"));
  tree.CrownShape =
      ParseTreeCrownShape(profile.value("crown_shape", std::string("round")));
}

void ParseShrubProfile(const nlohmann::json &profile,
                       ShrubSpeciesProfile &shrub)
{
  if (!profile.is_object())
  {
    return;
  }
  shrub.HeightMin = std::clamp(profile.value("height_min", 2), 1, 8);
  shrub.HeightMax =
      std::clamp(profile.value("height_max", 3), shrub.HeightMin, 10);
  shrub.RadiusX = std::clamp(profile.value("radius_x", 2), 1, 6);
  shrub.RadiusZ = std::clamp(profile.value("radius_z", 2), 1, 6);
  shrub.LobeCount = std::clamp(profile.value("lobe_count", 4), 1, 10);
  shrub.LeafDensity =
      std::clamp(profile.value("leaf_density", 0.86f), 0.2f, 1.0f);
  shrub.CrownIrregularity =
      std::clamp(profile.value("crown_irregularity", 0.22f), 0.0f, 0.5f);
  shrub.AccentChance =
      std::clamp(profile.value("accent_chance", 0.0f), 0.0f, 1.0f);
  shrub.StemBlock = profile.value("stem_block", std::string("mtg_bush_stem"));
  shrub.LeavesBlock =
      profile.value("leaves_block", std::string("mtg_bush_leaves"));
  shrub.AccentBlock = profile.value("accent_block", std::string{});
}

void ParseEcology(const nlohmann::json &item, FeatureEcologyProfile &ecology)
{
  if (!item.contains("ecology") || !item["ecology"].is_object())
  {
    return;
  }
  const auto &value = item["ecology"];
  const auto parseRange =
      [&value](const char *key, float &minimum, float &maximum, bool &enabled)
  {
    if (!value.contains(key) || !value[key].is_array() ||
        value[key].size() != 2 || !value[key][0].is_number() ||
        !value[key][1].is_number())
    {
      return;
    }
    minimum = value[key][0].get<float>();
    maximum = value[key][1].get<float>();
    enabled = std::isfinite(minimum) && std::isfinite(maximum) &&
              minimum >= 0.0f && maximum <= 1.0f && minimum < maximum;
  };
  parseRange("temperature", ecology.TemperatureMin, ecology.TemperatureMax,
             ecology.HasTemperatureRange);
  parseRange("moisture", ecology.MoistureMin, ecology.MoistureMax,
             ecology.HasMoistureRange);
  if (value.contains("elevation"))
  {
    const nlohmann::json &elevation = value["elevation"];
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
        ecology.ElevationRef = reference;
        ecology.MinElevation = minimum;
        ecology.MaxElevation = maximum;
      }
    }
  }
  if (value.contains("max_slope") && value["max_slope"].is_number())
  {
    ecology.MaxSlope = std::clamp(value["max_slope"].get<float>(), 0.0f, 64.0f);
  }
}

void ParsePlacementMetadata(const nlohmann::json &item,
                            WorldGenObjectEntry &entry)
{
  if (item.contains("surface_constraint") &&
      item["surface_constraint"].is_string())
  {
    entry.Surface.Kind = SurfaceConstraintKindFromString(
        item["surface_constraint"].get<std::string>());
  }
  entry.Surface.NearWaterRadius =
      std::max(1, item.value("near_water_radius", 5));
  ParseEcology(item, entry.Ecology);
}

nlohmann::json WriteTreeProfile(const TreeSpeciesProfile &tree)
{
  return {{"height_min", tree.HeightMin},
          {"height_max", tree.HeightMax},
          {"crown_radius_x", tree.CrownRadiusX},
          {"crown_radius_z", tree.CrownRadiusZ},
          {"crown_height", tree.CrownHeight},
          {"branch_count", tree.BranchCount},
          {"crown_lobes", tree.CrownLobes},
          {"leaf_density", tree.LeafDensity},
          {"root_chance", tree.RootChance},
          {"crown_irregularity", tree.CrownIrregularity},
          {"crown_shape", TreeCrownShapeName(tree.CrownShape)},
          {"trunk_block", tree.TrunkBlock},
          {"leaves_block", tree.LeavesBlock}};
}

nlohmann::json WriteShrubProfile(const ShrubSpeciesProfile &shrub)
{
  nlohmann::json profile = {{"height_min", shrub.HeightMin},
                            {"height_max", shrub.HeightMax},
                            {"radius_x", shrub.RadiusX},
                            {"radius_z", shrub.RadiusZ},
                            {"lobe_count", shrub.LobeCount},
                            {"leaf_density", shrub.LeafDensity},
                            {"crown_irregularity", shrub.CrownIrregularity},
                            {"accent_chance", shrub.AccentChance},
                            {"stem_block", shrub.StemBlock},
                            {"leaves_block", shrub.LeavesBlock}};
  if (!shrub.AccentBlock.empty())
  {
    profile["accent_block"] = shrub.AccentBlock;
  }
  return profile;
}

void WriteEcology(const FeatureEcologyProfile &ecology, nlohmann::json &item)
{
  nlohmann::json value = nlohmann::json::object();
  if (ecology.HasTemperatureRange)
  {
    value["temperature"] = {ecology.TemperatureMin, ecology.TemperatureMax};
  }
  if (ecology.HasMoistureRange)
  {
    value["moisture"] = {ecology.MoistureMin, ecology.MoistureMax};
  }
  if (ecology.MinElevation != std::numeric_limits<int>::min() ||
      ecology.MaxElevation != std::numeric_limits<int>::max())
  {
    const nlohmann::json elevationRange = {ecology.MinElevation,
                                           ecology.MaxElevation};
    if (ecology.ElevationRef ==
        FeatureEcologyProfile::ElevationReference::SeaLevel)
    {
      value["elevation"] = {{"above_sea_level", elevationRange}};
    }
    else
    {
      value["elevation"] = elevationRange;
    }
  }
  if (ecology.MaxSlope > 0.0f)
  {
    value["max_slope"] = ecology.MaxSlope;
  }
  if (!value.empty())
  {
    item["ecology"] = std::move(value);
  }
}

void ParseObjectPool(
    const nlohmann::json &pool,
    std::unordered_map<std::string, WorldGenObjectSection> &out,
    WorldGenSetsRetainedSource *completed=nullptr,size_t poolIndex=0)
{
  if (!pool.is_object())
  {
    return;
  }
  for (auto it = pool.begin(); it != pool.end(); ++it)
  {
    WorldGenObjectSection section;
    WorldGenSectionRetainedSource sectionSource;
    if (!it.value().contains("entries") || !it.value()["entries"].is_array())
    {
      continue;
    }
    for (const auto &item : it.value()["entries"])
    {
      WorldGenObjectEntry entry;
      WorldGenEntryRetainedSource entrySource;
      const std::string modeName = item.value("mode", "object");
      const auto mode = UObjectFeatureTypeRegistry::Find(modeName);
      if (!mode)
      {
        continue;
      }
      entry.Mode = *mode;
      if (entry.Mode == ObjectFeatureRuleMode::ScatterBlocks)
      {
        entry.Scatter.BlockName = item.value("block", "");
        entry.Scatter.Attempts = std::max(1, item.value("attempts", 4));
        entry.Scatter.Radius = std::max(0, item.value("radius", 2));
        entry.Scatter.DyOffset = item.value("dy_offset", 0);
        entry.Scatter.MaxPerChunk = std::max(0, item.value("max_per_chunk", 0));
      }
      else if (entry.Mode == ObjectFeatureRuleMode::ProceduralTree)
      {
        entry.ObjectName = item.value("species", item.value("object", ""));
        if (item.contains("tree_profile"))
        {
          ParseTreeProfile(item["tree_profile"], entry.Tree);
        }
      }
      else if (entry.Mode == ObjectFeatureRuleMode::ProceduralShrub)
      {
        entry.ObjectName = item.value("species", item.value("object", ""));
        if (item.contains("shrub_profile"))
        {
          ParseShrubProfile(item["shrub_profile"], entry.Shrub);
        }
      }
      else
      {
        entry.ObjectName = item.value("object", "");
      }
      entry.Spacing = item.value("spacing", 0);
      entry.Weight = std::max(1, item.value("weight", 1));
      entry.ChancePerColumn = item.value("chance_per_column", 0);
      entry.SeedOffset = item.value("seed_offset", 0);
      entry.PlacementYOffset = item.value("placement_y_offset", 0);
      ParsePlacementMetadata(item, entry);
      if (item.contains("biomes") && item["biomes"].is_array())
      {
        for (const auto &b : item["biomes"])
        {
          if (b.is_string())
          {
            entry.Biomes.push_back(b.get<std::string>());
            entrySource.Key(entry.Biomes.back());
          }
        }
      }
      if (item.contains("sub_biomes") && item["sub_biomes"].is_array())
      {
        for (const auto &s : item["sub_biomes"])
        {
          if (s.is_string())
          {
            entry.SubBiomes.push_back(s.get<std::string>());
            entrySource.Key(entry.SubBiomes.back());
          }
        }
      }
      if (entry.Mode == ObjectFeatureRuleMode::ScatterBlocks
              ? !entry.Scatter.BlockName.empty()
              : !entry.ObjectName.empty())
      {
        section.Entries.push_back(std::move(entry));
        sectionSource.Entry(entrySource.Finish(section.Entries.back())); // Actual successful world settings entry emission.
      }
    }
    out[it.key()] = std::move(section);
    if(completed){const auto stored=out.find(it.key());completed->Row(poolIndex,stored->first,sectionSource.Finish(stored->second));}
  }
}

void AppendPool(
    std::vector<ObjectFeatureRule> &out,
    const std::unordered_map<std::string, WorldGenObjectSection> &sections,WorldGenResolvedRetainedSource *source)
{
  size_t count = 0;
  for (const auto &pair : sections)
  {
    for (const auto &entry : pair.second.Entries)
    {
      const bool included = entry.Mode == ObjectFeatureRuleMode::ScatterBlocks
                                ? !entry.Scatter.BlockName.empty()
                                : !entry.ObjectName.empty();
      if (included)
      {
        if (count == out.max_size())
          throw std::length_error("worldgen feature pool too large");
        ++count;
      }
    }
  }
  out.reserve(count);
  for (const auto &pair : sections)
  {
    for (const auto &entry : pair.second.Entries)
    {
      if (entry.Mode == ObjectFeatureRuleMode::ScatterBlocks)
      {
        if (!entry.Scatter.BlockName.empty())
        {
          NameStorageEnvelope body;out.push_back(ToFeatureRule(entry,&body));if(source)source->Rule(body);
        }
      }
      else if (!entry.ObjectName.empty())
      {
        NameStorageEnvelope body;out.push_back(ToFeatureRule(entry,&body));if(source)source->Rule(body);
      }
    }
  }
}

void RestoreLegacyFeatureMetadata(std::vector<ObjectFeatureRule> &rules,
                                  const std::vector<ObjectFeatureRule> &global,WorldGenResolvedRetainedSource *source)
{
  for (ObjectFeatureRule &rule : rules)
  {
    const auto authored = std::find_if(
        global.begin(), global.end(),
        [&rule](const ObjectFeatureRule &candidate)
        {
          if (rule.Mode == ObjectFeatureRuleMode::ScatterBlocks ||
              candidate.Mode == ObjectFeatureRuleMode::ScatterBlocks)
          {
            return rule.Mode == ObjectFeatureRuleMode::ScatterBlocks &&
                   candidate.Mode == ObjectFeatureRuleMode::ScatterBlocks &&
                   rule.Scatter.BlockName == candidate.Scatter.BlockName;
          }
          return rule.ObjectName == candidate.ObjectName;
        });
    if (authored == global.end())
    {
      continue;
    }

    // worldgen_sets v1 saved a feature's name and placement frequency but
    // discarded its strategy, ecology, surface rule, and species profile.
    // Recover only those authored details for profile-2 worlds; preserve all
    // per-world weights, biome selections, spacing, and seed offsets.
    if (rule.Mode == ObjectFeatureRuleMode::Object &&
        authored->Mode != ObjectFeatureRuleMode::Object)
    {
      rule.Mode = authored->Mode;
    }
    if (rule.Mode != authored->Mode)
    {
      continue;
    }
    const auto before=WorldInputProfileText(rule);
    rule.Tree = authored->Tree;
    rule.Shrub = authored->Shrub;
    rule.Ecology = authored->Ecology;
    rule.Surface = authored->Surface;
    if(source){SubtractWorldInputSource(source->children,before);AddWorldInputSource(source->children,WorldInputProfileText(rule));}
  }
}

void UpgradeLegacyFeatureMetadata(
    std::unordered_map<std::string, WorldGenObjectSection> &sections,
    const std::vector<ObjectFeatureRule> &global,WorldGenSetsRetainedSource *source=nullptr)
{
  for (auto &sectionPair : sections)
  {
    for (WorldGenObjectEntry &entry : sectionPair.second.Entries)
    {
      const auto authored =
          std::find_if(global.begin(), global.end(),
                       [&entry](const ObjectFeatureRule &candidate)
                       { return candidate.ObjectName == entry.ObjectName; });
      if (authored == global.end())
      {
        continue;
      }
      if (entry.Mode == ObjectFeatureRuleMode::Object &&
          authored->Mode != ObjectFeatureRuleMode::Object)
      {
        entry.Mode = authored->Mode;
      }
      if (entry.Mode != authored->Mode)
      {
        continue;
      }
      const auto before=WorldInputProfileText(entry);
      entry.Tree = authored->Tree;
      entry.Shrub = authored->Shrub;
      entry.Ecology = authored->Ecology;
      entry.Surface = authored->Surface;
      if(source){SubtractWorldInputSource(source->children,before);AddWorldInputSource(source->children,WorldInputProfileText(entry));}
    }
  }
}

} // namespace

static bool ParseWorldGenSetsImpl(const nlohmann::json &root, WorldGenSets &out,
                       std::string &error,WorldGenSetsRetainedSource *source)
{
  out = WorldGenSets{};
  if (!root.is_object())
  {
    error = "worldgen_sets must be an object";
    return false;
  }
  out.SchemaVersion = root.value("schema_version", 0);
  if (out.SchemaVersion < 1 || out.SchemaVersion > 3)
  {
    error = "unsupported worldgen_sets schema_version";
    return false;
  }
  if (root.contains("objects") && root["objects"].is_object())
  {
    const auto &objects = root["objects"];
    const auto parsePool = [&](const char *name, auto &sections,size_t index)
    {
      const auto member = objects.find(name);
      if (member != objects.end())
      {
        ParseObjectPool(*member, sections,source,index);
      }
    };
    parsePool("vegetation", out.VegetationSections,0);
    parsePool("ground_cover", out.GroundCoverSections,1);
    parsePool("decoration", out.DecorationSections,2);
    parsePool("structures", out.StructureSections,3);
  }
  if (root.contains("terrain") && root["terrain"].is_object())
  {
    for (auto it = root["terrain"].begin(); it != root["terrain"].end(); ++it)
    {
      WorldGenTerrainSlot slot;
      slot.Block = it.value().value("block", "");
      out.Terrain[it.key()] = slot;
      if(source){const auto stored=out.Terrain.find(it.key());StlSourceStorage s;s.Text(stored->second.Block);source->Row(4,stored->first,s.bytes);}
    }
  }
  if (root.contains("ores") && root["ores"].is_object())
  {
    for (auto it = root["ores"].begin(); it != root["ores"].end(); ++it)
    {
      WorldGenOreSlot slot;
      slot.Enabled = it.value().value("enabled", true);
      slot.DensityMultiplier = it.value().value("density_multiplier", 1.0f);
      out.Ores[it.key()] = slot;
      if(source){const auto stored=out.Ores.find(it.key());source->Row(5,stored->first,{0,StlSourceStorage::SupportedProfile(),false});}
    }
  }
  return true;
}

bool ParseWorldGenSets(const nlohmann::json &root,WorldGenSets &out,std::string &error)
{return ParseWorldGenSetsImpl(root,out,error,nullptr);}

void WriteWorldGenSets(nlohmann::json &root, const WorldGenSets &sets)
{
  nlohmann::json wg;
  wg["schema_version"] = sets.SchemaVersion;
  const int schemaVersion = sets.SchemaVersion;
  auto writePool =
      [schemaVersion](const std::unordered_map<std::string,
                                               WorldGenObjectSection> &sections)
  {
    nlohmann::json pool = nlohmann::json::object();
    for (const auto &pair : sections)
    {
      nlohmann::json section;
      nlohmann::json entries = nlohmann::json::array();
      for (const auto &entry : pair.second.Entries)
      {
        nlohmann::json item;
        if (entry.Mode == ObjectFeatureRuleMode::ScatterBlocks)
        {
          item["mode"] = "scatter_blocks";
          item["block"] = entry.Scatter.BlockName;
          item["attempts"] = entry.Scatter.Attempts;
          item["radius"] = entry.Scatter.Radius;
        }
        else if (schemaVersion >= 2 &&
                 entry.Mode == ObjectFeatureRuleMode::ProceduralTree)
        {
          item["mode"] = "procedural_tree";
          item["species"] = entry.ObjectName;
          item["tree_profile"] = WriteTreeProfile(entry.Tree);
        }
        else if (schemaVersion >= 2 &&
                 entry.Mode == ObjectFeatureRuleMode::ProceduralShrub)
        {
          item["mode"] = "procedural_shrub";
          item["species"] = entry.ObjectName;
          item["shrub_profile"] = WriteShrubProfile(entry.Shrub);
        }
        else
        {
          item["object"] = entry.ObjectName;
        }
        item["weight"] = entry.Weight;
        item["spacing"] = entry.Spacing;
        item["seed_offset"] = entry.SeedOffset;
        item["placement_y_offset"] = entry.PlacementYOffset;
        item["biomes"] = entry.Biomes;
        if (schemaVersion >= 2)
        {
          if (entry.Surface.Kind != SurfaceConstraintKind::AnyLand)
          {
            item["surface_constraint"] =
                SurfaceConstraintKindToString(entry.Surface.Kind);
          }
          if (entry.Surface.Kind == SurfaceConstraintKind::NearWater ||
              entry.Surface.Kind == SurfaceConstraintKind::WaterSurface)
          {
            item["near_water_radius"] = entry.Surface.NearWaterRadius;
          }
          WriteEcology(entry.Ecology, item);
        }
        if (!entry.SubBiomes.empty())
        {
          item["sub_biomes"] = entry.SubBiomes;
        }
        entries.push_back(std::move(item));
      }
      section["entries"] = std::move(entries);
      pool[pair.first] = std::move(section);
    }
    return pool;
  };
  wg["objects"] = {{"vegetation", writePool(sets.VegetationSections)},
                   {"ground_cover", writePool(sets.GroundCoverSections)},
                   {"decoration", writePool(sets.DecorationSections)},
                   {"structures", writePool(sets.StructureSections)}};
  nlohmann::json terrain = nlohmann::json::object();
  for (const auto &pair : sets.Terrain)
  {
    terrain[pair.first] = {{"block", pair.second.Block}};
  }
  wg["terrain"] = std::move(terrain);
  nlohmann::json ores = nlohmann::json::object();
  for (const auto &pair : sets.Ores)
  {
    ores[pair.first] = {{"enabled", pair.second.Enabled},
                        {"density_multiplier", pair.second.DensityMultiplier}};
  }
  wg["ores"] = std::move(ores);
  root["worldgen_sets"] = std::move(wg);
}

static WorldGenSets BuildDefaultWorldGenSetsImpl(WorldGenSetsRetainedSource *source)
{
  WorldGenSets sets;
  sets.SchemaVersion = 3;
  if (!UObjectFeatureConfigStorage::IsLoaded())
  {
    return sets;
  }
  const ObjectFeatureConfig &cfg = UObjectFeatureConfigStorage::Get();
  auto bucket = [](const std::vector<ObjectFeatureRule> &rules,WorldGenSectionRetainedSource &ledger)
  {
    WorldGenObjectSection section;
    for (const auto &rule : rules)
    {
      NameStorageEnvelope body;
      section.Entries.push_back(FromFeatureRule(rule,&body));
      ledger.Entry(body);
    }
    return section;
  };
  const auto install=[&](auto &table,const auto &rules,size_t index){WorldGenSectionRetainedSource ledger;
    table["default"]=bucket(rules,ledger);if(source){const auto stored=table.find("default");source->Row(index,stored->first,ledger.Finish(stored->second));}};
  install(sets.VegetationSections,cfg.Vegetation,0);install(sets.GroundCoverSections,cfg.GroundCover,1);
  install(sets.DecorationSections,cfg.Decoration,2);install(sets.StructureSections,cfg.Structures,3);
  return sets;
}

WorldGenSets BuildDefaultWorldGenSets(){return BuildDefaultWorldGenSetsImpl(nullptr);}

static ObjectFeatureConfig ResolveObjectFeaturesImpl(const WorldGenSets &sets,
                                          const ObjectFeatureConfig &global,
                                          int worldgenProfileVersion,WorldGenResolvedRetainedSource *source)
{
  // Select each source before copying: an overridden global pool must never
  // be built and discarded. Diagnostics on a copied builder start fresh.
  ObjectFeatureConfig resolved;
  resolved.CaveFeatures.reserve(global.CaveFeatures.size());
  for(const auto &rule:global.CaveFeatures){resolved.CaveFeatures.push_back(rule);if(source)source->Cave(resolved.CaveFeatures.back());}
  resolved.VegetationDistribution = global.VegetationDistribution;
  resolved.GroundCoverDistribution = global.GroundCoverDistribution;
  resolved.structureCellSize = global.structureCellSize;
  resolved.structureChancePerCell = global.structureChancePerCell;
  resolved.structureMinSpacing = global.structureMinSpacing;
  const auto resolvePool = [source](auto &target, const auto &sections, const auto &fallback)
  {
    if (sections.empty()) {target.reserve(fallback.size());for(const auto &old:fallback){NameStorageEnvelope body;
      target.push_back(CopyResolvedFeatureRule(old,body));if(source)source->Rule(body);}}
    else AppendPool(target, sections,source);
  };
  resolvePool(resolved.Vegetation, sets.VegetationSections, global.Vegetation);
  resolvePool(resolved.GroundCover, sets.GroundCoverSections, global.GroundCover);
  resolvePool(resolved.Decoration, sets.DecorationSections, global.Decoration);
  resolvePool(resolved.Structures, sets.StructureSections, global.Structures);
  if (sets.SchemaVersion == 1 && worldgenProfileVersion >= 2)
  {
    RestoreLegacyFeatureMetadata(resolved.Vegetation, global.Vegetation,source);
    RestoreLegacyFeatureMetadata(resolved.GroundCover, global.GroundCover,source);
    RestoreLegacyFeatureMetadata(resolved.Decoration, global.Decoration,source);
    RestoreLegacyFeatureMetadata(resolved.Structures, global.Structures,source);
  }
  return resolved;
}

ObjectFeatureConfig ResolveObjectFeatures(const WorldGenSets &sets,const ObjectFeatureConfig &global,int profile)
{return ResolveObjectFeaturesImpl(sets,global,profile,nullptr);}

static void UpgradeLegacyWorldGenSetMetadataImpl(WorldGenSets &sets,
                                      const ObjectFeatureConfig &global,
                                      int worldgenProfileVersion,WorldGenSetsRetainedSource *source)
{
  if (worldgenProfileVersion < 2 || sets.SchemaVersion >= 3)
  {
    return;
  }
  if (sets.SchemaVersion == 1)
  {
    UpgradeLegacyFeatureMetadata(sets.VegetationSections, global.Vegetation,source);
    UpgradeLegacyFeatureMetadata(sets.GroundCoverSections, global.GroundCover,source);
    UpgradeLegacyFeatureMetadata(sets.DecorationSections, global.Decoration,source);
    UpgradeLegacyFeatureMetadata(sets.StructureSections, global.Structures,source);
  }
  // Schema 3 stores sea-relative elevation ranges explicitly. Earlier arrays
  // remain absolute Y values when their original reference cannot be known.
  sets.SchemaVersion = 3;
}

void UpgradeLegacyWorldGenSetMetadata(WorldGenSets &sets,const ObjectFeatureConfig &global,int profile)
{UpgradeLegacyWorldGenSetMetadataImpl(sets,global,profile,nullptr);}

static WorldGenSets CopyWorldGenSetsInput(const WorldGenSets &input,WorldGenSetsRetainedSource &source)
{
  WorldGenSets out;out.SchemaVersion=input.SchemaVersion;
  const auto pool=[&](auto &destination,const auto &original,size_t index){
    destination.max_load_factor(original.max_load_factor());destination.rehash(original.bucket_count());
    for(const auto &pair:original){WorldGenObjectSection section;WorldGenSectionRetainedSource sectionSource;
      section.Entries.reserve(pair.second.Entries.size());
      for(const auto &old:pair.second.Entries){WorldGenObjectEntry entry;WorldGenEntryRetainedSource child;
        entry.ObjectName=old.ObjectName;entry.Spacing=old.Spacing;entry.Weight=old.Weight;
        entry.ChancePerColumn=old.ChancePerColumn;entry.SeedOffset=old.SeedOffset;entry.PlacementYOffset=old.PlacementYOffset;
        entry.Mode=old.Mode;entry.Scatter=old.Scatter;entry.Surface=old.Surface;entry.Tree=old.Tree;entry.Shrub=old.Shrub;entry.Ecology=old.Ecology;
        entry.Biomes.reserve(old.Biomes.size());for(const auto &key:old.Biomes){entry.Biomes.push_back(key);child.Key(entry.Biomes.back());}
        entry.SubBiomes.reserve(old.SubBiomes.size());for(const auto &key:old.SubBiomes){entry.SubBiomes.push_back(key);child.Key(entry.SubBiomes.back());}
        section.Entries.push_back(std::move(entry));sectionSource.Entry(child.Finish(section.Entries.back()));
      }
      const auto stored=destination.emplace(pair.first,std::move(section));
      source.Row(index,stored.first->first,sectionSource.Finish(stored.first->second));
    }
  };
  pool(out.VegetationSections,input.VegetationSections,0);pool(out.GroundCoverSections,input.GroundCoverSections,1);
  pool(out.DecorationSections,input.DecorationSections,2);pool(out.StructureSections,input.StructureSections,3);
  out.Terrain.max_load_factor(input.Terrain.max_load_factor());out.Terrain.rehash(input.Terrain.bucket_count());
  for(const auto &pair:input.Terrain){const auto stored=out.Terrain.emplace(pair.first,pair.second);StlSourceStorage s;
    s.Text(stored.first->second.Block);source.Row(4,stored.first->first,s.bytes);}
  out.Ores.max_load_factor(input.Ores.max_load_factor());out.Ores.rehash(input.Ores.bucket_count());
  for(const auto &pair:input.Ores){const auto stored=out.Ores.emplace(pair.first,pair.second);source.Row(5,stored.first->first,{0,StlSourceStorage::SupportedProfile(),false});}
  return out;
}

void WorldGenInputState::AdvanceSourceRevision() noexcept
{
  NameStorageEnvelope clock{0,true,RevisionOverflow};AdvanceWorldInputRevision(Revision,clock);
  RevisionOverflow=clock.overflow;
}
void WorldGenInputState::BeginSettingsMutation() noexcept
{AdvanceSourceRevision();SetsSource.children.supported=false;}
void WorldGenInputState::InstallSettings(WorldGenSets &&sets,const WorldGenSetsRetainedSource &source)
{
  BeginSettingsMutation();Sets=std::move(sets);SetsSource=source;
}
WorldGenSets &WorldGenInputState::EditSettings() noexcept
{Exposed=true;BeginSettingsMutation();return Sets;}
bool WorldGenInputState::ParseSettings(const nlohmann::json &root,std::string &error)
{
  BeginSettingsMutation();WorldGenSetsRetainedSource next;
  const bool completed=ParseWorldGenSetsImpl(root,Sets,error,&next);if(completed)SetsSource=next;return completed;
}
void WorldGenInputState::AssignDefaults()
{WorldGenSetsRetainedSource source;auto next=BuildDefaultWorldGenSetsImpl(&source);InstallSettings(std::move(next),source);}
void WorldGenInputState::AssignCopy(const WorldGenSets &input)
{WorldGenSetsRetainedSource source;auto next=CopyWorldGenSetsInput(input,source);InstallSettings(std::move(next),source);}
void WorldGenInputState::MoveSettingsFrom(WorldGenInputState &&input)
{
  if(this==&input)return;auto source=input.SetsSource;const bool exposed=input.Exposed;
  input.BeginSettingsMutation();Exposed=Exposed||exposed;RevisionOverflow=RevisionOverflow||input.RevisionOverflow;InstallSettings(std::move(input.Sets),source);
}
void WorldGenInputState::UpgradeSettings(const ObjectFeatureConfig &global,int profile)
{
  if(profile<2||Sets.SchemaVersion>=3)return;
  auto source=SetsSource;BeginSettingsMutation();UpgradeLegacyWorldGenSetMetadataImpl(Sets,global,profile,&source);SetsSource=source;
}
void WorldGenInputState::RebuildResolved(const ObjectFeatureConfig &global,int profile)
{
  WorldGenResolvedRetainedSource source;auto next=ResolveObjectFeaturesImpl(Sets,global,profile,&source);
  static_assert(std::is_nothrow_move_assignable_v<ObjectFeatureConfig>);
  AdvanceSourceRevision();Resolved=std::move(next);ResolvedSource=source;
}

bool ValidateWorldGenSets(const WorldGenSets &sets, std::string &error)
{
  if (sets.SchemaVersion < 1 || sets.SchemaVersion > 3)
  {
    error = "worldgen_sets schema_version must be 1, 2, or 3";
    return false;
  }
  (void)sets;
  return true;
}

} // namespace cutum
