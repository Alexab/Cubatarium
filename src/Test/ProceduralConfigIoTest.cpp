#include "App/Settings/UiSettings.h"
#include "WorldGen/Core/ProceduralConfigIO.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldSeedParser.h"

#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

namespace
{

using cutum::ControlScheme;
using cutum::ParseProceduralSettings;
using cutum::ParseProceduralTemplateFromConfig;
using cutum::ProceduralGenerator;
using cutum::ProceduralSettings;
using cutum::UiSettings;
using cutum::WriteProceduralSettings;
using cutum::WriteProceduralTemplateConfig;
using cutum::WriteUiSettings;
using nlohmann::json;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void TestFullProceduralSettingsRoundTrip()
{
  // Overworld enforces tier defaults (caves=true, ores=true, ravines=true,
  // trees=true, fill_water=true) while preserving vertical bounds & structures.
  {
    ProceduralSettings original{};
    original.Generator = ProceduralGenerator::Overworld;
    original.Seed = 133742u;
    original.MinHeight = -64;
    original.SeaLevel = 63;
    original.MaxHeight = 255;
    original.EnableCaves = true;
    original.EnableTrees = true;
    original.EnableOres = true;
    original.EnableStructures = false;
    original.FillWater = true;

    json root = json::object();
    WriteProceduralSettings(root, original);
    Check(root.contains("procedural") && root["procedural"].is_object(),
          "WriteProceduralSettings populates procedural section");

    const ProceduralSettings parsed = ParseProceduralSettings(root);
    Check(parsed.Generator == original.Generator, "generator round-trips");
    Check(parsed.Seed == original.Seed, "seed round-trips");
    Check(parsed.MinHeight == original.MinHeight &&
              parsed.SeaLevel == original.SeaLevel &&
              parsed.MaxHeight == original.MaxHeight,
          "vertical bounds round-trip");
    Check(parsed.EnableCaves && parsed.Ravines.enabled && parsed.EnableTrees &&
              parsed.EnableOres && !parsed.EnableStructures,
          "Overworld tier defaults and custom structure toggle round-trip");
  }

  // Hills preserves explicit cave & ravine opt-outs
  {
    ProceduralSettings hills{};
    hills.Generator = ProceduralGenerator::Hills;
    hills.Seed = 54321u;
    hills.EnableCaves = false;
    hills.Ravines.enabled = false;
    hills.EnableStructures = false;
    hills.EnableDecoration = false;

    json root = json::object();
    WriteProceduralSettings(root, hills);
    const ProceduralSettings parsed = ParseProceduralSettings(root);
    Check(parsed.Generator == ProceduralGenerator::Hills &&
              parsed.Seed == 54321u && !parsed.EnableCaves &&
              !parsed.Ravines.enabled && !parsed.EnableStructures &&
              !parsed.EnableDecoration,
          "Hills custom feature toggles round-trip cleanly");
  }
}

void TestProceduralTemplateConfig()
{
  ProceduralSettings tpl{};
  tpl.Generator = ProceduralGenerator::Hills;
  tpl.Seed = 998877u;
  tpl.SeaLevel = 99; // template config only persists generator + seed

  json root = json::object();
  WriteProceduralTemplateConfig(root, tpl);
  const ProceduralSettings parsed = ParseProceduralTemplateFromConfig(root);
  Check(parsed.Generator == ProceduralGenerator::Hills,
        "template config preserves generator");
  Check(parsed.Seed == 998877u, "template config preserves seed");
  Check(parsed.SeaLevel != 99,
        "template config resets tuning/heights to generator defaults");
}

void TestLegacyVerticalModesAndGenerators()
{
  // Legacy vertical: "compact" -> 0..15 sea 5 (clamped to min+16=16 for non-compact generators)
  {
    const json legacyCompactHeightmap = {
        {"procedural",
         {{"generator", "heightmap"}, {"seed", 42}, {"vertical", "compact"}}}};
    const ProceduralSettings s = ParseProceduralSettings(legacyCompactHeightmap);
    Check(s.MinHeight == 0 && s.SeaLevel == 5 && s.MaxHeight == 15,
          "legacy vertical=compact maps heightmap to [0..15] sea=5");
  }
  {
    const json legacyCompactOverworld = {
        {"procedural",
         {{"generator", "overworld"}, {"seed", 42}, {"vertical", "compact"}}}};
    const ProceduralSettings s = ParseProceduralSettings(legacyCompactOverworld);
    Check(s.MinHeight == 0 && s.SeaLevel == 5 && s.MaxHeight == 16,
          "legacy vertical=compact clamps overworld max_height to min+16");
  }

  // Legacy vertical: "extended" -> -64..319, sea 63
  {
    const json legacyExtended = {
        {"procedural",
         {{"generator", "overworld"}, {"seed", 42}, {"vertical", "extended"}}}};
    const ProceduralSettings s = ParseProceduralSettings(legacyExtended);
    Check(s.MinHeight == -64 && s.SeaLevel == 63 && s.MaxHeight == 319,
          "legacy vertical=extended maps to [-64..319] sea=63");
  }

  // Explicit sea_level/max_height override vertical mode
  {
    const json explicitOverride = {
        {"procedural",
         {{"generator", "overworld"},
          {"seed", 42},
          {"vertical", "compact"},
          {"sea_level", 70},
          {"max_height", 200}}}};
    const ProceduralSettings s = ParseProceduralSettings(explicitOverride);
    Check(s.SeaLevel == 70 && s.MaxHeight == 200,
          "explicit sea_level/max_height override legacy vertical preset");
  }

  // Legacy generator aliases: overworld_biomes, indev_retro, root terrain=flat
  {
    const json legacyBiomes = {
        {"procedural",
         {{"generator", "overworld_biomes"}, {"structures", false}}}};
    const ProceduralSettings s = ParseProceduralSettings(legacyBiomes);
    Check(s.Generator == ProceduralGenerator::Overworld && s.EnableTrees &&
              s.EnableCaves && !s.EnableStructures,
          "legacy overworld_biomes maps to Overworld with tier defaults");
  }
  {
    const json legacyRetro = {{"procedural", {{"generator", "indev_retro"}}}};
    const ProceduralSettings s = ParseProceduralSettings(legacyRetro);
    Check(s.Generator == ProceduralGenerator::Heightmap,
          "legacy indev_retro maps to Heightmap generator");
  }
  {
    const json legacyFlat = {{"terrain", "flat"}};
    const ProceduralSettings s = ParseProceduralSettings(legacyFlat);
    Check(s.Generator == ProceduralGenerator::Flat,
          "legacy root terrain=flat maps to Flat generator");
  }
}

void TestWriteUiSettings()
{
  UiSettings ui{};
  ui.LegacyHud = true;
  ui.ShowPerformance = true;
  ui.HotbarCount = 3;
  ui.ControlScheme = ControlScheme::Cubatarium;
  ui.FovDegrees = 95.0f;

  json root = json::object();
  WriteUiSettings(root, ui);
  Check(root.contains("ui") && root["ui"].is_object(),
        "WriteUiSettings writes ui object");
  Check(root["ui"].value("legacy_hud", false) == true &&
            root["ui"].value("show_performance", false) == true &&
            root["ui"].value("hotbar_count", 0) == 3,
        "WriteUiSettings persists core ui fields");
}

} // namespace

int main()
{
  TestFullProceduralSettingsRoundTrip();
  TestProceduralTemplateConfig();
  TestLegacyVerticalModesAndGenerators();
  TestWriteUiSettings();

  if (Failures != 0)
  {
    std::cerr << "procedural_config_io_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "procedural_config_io_test: PASS\n";
  return 0;
}
