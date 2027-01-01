#include "App/ConfigStore.h"
#include "App/LegacyConfigAdapter.h"
#include "App/RuntimeTuningConfig.h"
#include "Core/Settings/AudioSettings.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "Core/Settings/RenderSettings.h"
#include "App/Settings/UiSettings.h"
#include "Render/Camera/CameraLookSettings.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Interaction/InteractionReach.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace
{

using cutum::ApplyInteractionReachFromUi;
using cutum::ApplyPlayerControlsFromUi;
using cutum::ApplyRuntimeTuningFromConfig;
using cutum::AudioSettings;
using cutum::ControlScheme;
using cutum::ControlSchemeFromString;
using cutum::ControlSchemeToString;
using cutum::GraphicsQualityProfile;
using cutum::LightingMode;
using cutum::ParseLegacyPackIdArray;
using cutum::PerformancePreset;
using cutum::ProceduralGenerator;
using cutum::ReadLegacyEnabledPackList;
using cutum::ReadLegacyTerrainGenerator;
using cutum::ReadLegacyUiSettings;
using cutum::ReadLegacyWorldEnabledPacks;
using cutum::RenderSettings;
using cutum::UiSettings;
using cutum::URuntimeTuning;
using cutum::WriteLegacyUiSettings;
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

void CheckNear(float actual, float expected, float eps, const char *message)
{
  if (std::fabs(actual - expected) > eps)
  {
    std::cerr << "FAIL: " << message << " (actual=" << actual
              << ", expected=" << expected << ")\n";
    ++Failures;
  }
}

void TestLegacyUiSettingsAndGlobalBindings()
{
  UiSettings defaultsOnly{};
  ReadLegacyUiSettings(json::object(), defaultsOnly);
  Check(defaultsOnly.ShowFps, "show_fps defaults to true");
  Check(!defaultsOnly.ShowPerformance, "show_performance defaults to false");

  const json uiJson = {
      {"legacy_hud", true},
      {"show_fps", false},
      {"show_performance", true},
      {"perf_log_interval_sec", 4.5},
      {"hotbar_count", 4},
      {"block_input_profile", "cubatarium"},
      {"ui_scale", 1.5},
      {"block_reach_survival", 6.5},
      {"block_reach_creative", 9.0},
      {"iso_block_reach", 12.0},
      {"mouse_sensitivity", 1.8},
      {"invert_mouse_y", true},
      {"fov_degrees", 102.0},
      {"raw_mouse_input", false},
      {"fall_damage", false},
      {"sneak_edge_protection", false},
      {"debug_tools", true},
  };

  UiSettings parsed{};
  ReadLegacyUiSettings(uiJson, parsed);
  Check(parsed.LegacyHud && !parsed.ShowFps && parsed.ShowPerformance &&
            parsed.DebugTools,
        "legacy ui booleans parsed");
  Check(parsed.HotbarCount == 4, "hotbar_count parsed");
  Check(parsed.ControlScheme == ControlScheme::Cubatarium,
        "legacy block_input_profile alias maps to ControlScheme::Cubatarium");
  CheckNear(parsed.PerfLogIntervalSec, 4.5f, 1e-4f, "perf_log_interval_sec");
  CheckNear(parsed.UiScaleUser, 1.5f, 1e-4f, "ui_scale_user");
  Check(!parsed.FallDamage && !parsed.SneakEdgeProtection,
        "survival movement flags parsed");

  // Write round-trip emits both control_scheme and block_input_profile mirror
  json written = json::object();
  WriteLegacyUiSettings(written, parsed);
  Check(written.value("block_input_profile", "") == "cubatarium" ||
            written.value("control_scheme", "") == "cubatarium",
        "WriteLegacyUiSettings writes control scheme");

  UiSettings reparsed{};
  ReadLegacyUiSettings(written, reparsed);
  Check(reparsed.HotbarCount == parsed.HotbarCount &&
            reparsed.ShowFps == parsed.ShowFps &&
            reparsed.ControlScheme == parsed.ControlScheme &&
            reparsed.InvertMouseY == parsed.InvertMouseY &&
            reparsed.RawMouseInput == parsed.RawMouseInput,
        "ReadLegacyUiSettings <-> WriteLegacyUiSettings round-trips");

  // WriteUiSettings wraps WriteLegacyUiSettings under root["ui"]
  json rootUi = json::object();
  cutum::WriteUiSettings(rootUi, parsed);
  Check(rootUi.contains("ui") && rootUi["ui"].is_object() &&
            rootUi["ui"].value("legacy_hud", false) == true &&
            rootUi["ui"].value("hotbar_count", 0) == 4,
        "WriteUiSettings writes root ui section");

  // Global reach & look settings propagation + clamping
  ApplyInteractionReachFromUi(parsed);
  const auto &reach = cutum::InteractionReach::Settings();
  CheckNear(reach.BlockReachSurvival, 6.5f, 1e-4f,
            "ApplyInteractionReachFromUi updates survival reach");
  CheckNear(reach.BlockReachCreative, 9.0f, 1e-4f,
            "ApplyInteractionReachFromUi updates creative reach");
  CheckNear(reach.IsoBlockReach, 12.0f, 1e-4f,
            "ApplyInteractionReachFromUi updates iso reach");

  ApplyPlayerControlsFromUi(parsed);
  const auto &look = cutum::CameraLook::Get();
  CheckNear(look.SensitivityScale, 1.8f, 1e-4f,
            "ApplyPlayerControlsFromUi updates sensitivity");
  Check(look.InvertY && !look.RawMouseInput,
        "ApplyPlayerControlsFromUi updates invertY and raw mouse");
  CheckNear(look.FovDegrees, 102.0f, 1e-4f,
            "ApplyPlayerControlsFromUi updates FOV");

  // Restore defaults so globals stay clean
  ApplyPlayerControlsFromUi(UiSettings{});
  Check(ControlSchemeFromString(ControlSchemeToString(ControlScheme::Classic)) ==
            ControlScheme::Classic,
        "ControlScheme string round-trip Classic");
  Check(ControlSchemeFromString(
            ControlSchemeToString(ControlScheme::Cubatarium)) ==
            ControlScheme::Cubatarium,
        "ControlScheme string round-trip Cubatarium");
}

void TestLegacyTerrainAndPackListHelpers()
{
  Check(ReadLegacyTerrainGenerator(json{{"terrain", "flat"}}) ==
            ProceduralGenerator::Flat,
        "legacy terrain=flat recognized");
  Check(ReadLegacyTerrainGenerator(json{{"terrain", "heightmap"}}) ==
            ProceduralGenerator::Heightmap,
        "legacy terrain=heightmap recognized");

  const json mixed = json::array({"pack_a", 123, nullptr, "pack_b", true});
  const auto ids = ParseLegacyPackIdArray(mixed);
  Check(ids == std::vector<std::string>({"pack_a", "pack_b"}),
        "ParseLegacyPackIdArray skips non-string elements");

  const json rpNode = {{"enabled", {"p1", "p2"}}};
  Check(ReadLegacyEnabledPackList(rpNode) ==
            std::vector<std::string>({"p1", "p2"}),
        "ReadLegacyEnabledPackList reads enabled list");

  const json wd = {{"resource_packs", {{"enabled", {"w1"}}}}};
  Check(ReadLegacyWorldEnabledPacks(wd) == std::vector<std::string>({"w1"}),
        "ReadLegacyWorldEnabledPacks reads world_data enabled packs");
  Check(ReadLegacyWorldEnabledPacks(json::object()).empty(),
        "ReadLegacyWorldEnabledPacks returns empty when absent");
}

void TestRenderAndQualityProfiles()
{
  for (PerformancePreset preset :
       {PerformancePreset::Performance, PerformancePreset::Fast,
        PerformancePreset::Balanced, PerformancePreset::Quality})
  {
    const char *cfgStr = GraphicsQualityProfile::ToConfigString(preset);
    Check(GraphicsQualityProfile::ParseConfigString(cfgStr) == preset,
          "GraphicsQualityProfile config string round-trips");
    const RenderSettings rs = RenderSettings::FromPreset(preset);
    Check(rs.Preset == preset, "RenderSettings::FromPreset stamps preset");
    Check(rs.UseFaceQuadDraw() == (rs.GreedyMeshing && rs.FaceQuads),
          "UseFaceQuadDraw matches GreedyMeshing && FaceQuads");
  }

  // Performance preset defaults to Flat lighting unless LightingModeExplicit
  RenderSettings perfRs = RenderSettings::FromPreset(PerformancePreset::Performance);
  Check(GraphicsQualityProfile::ResolveLightingMode(perfRs) == LightingMode::Flat,
        "Performance preset derives Flat lighting");
  perfRs.Lighting = LightingMode::Full;
  perfRs.LightingModeExplicit = true;
  Check(GraphicsQualityProfile::ResolveLightingMode(perfRs) == LightingMode::Full,
        "LightingModeExplicit overrides preset lighting");

  // Preset cycling wraps cleanly back to start
  PerformancePreset cur = PerformancePreset::Performance;
  for (int i = 0; i < 4; ++i)
  {
    cur = GraphicsQualityProfile::NextPreset(cur);
  }
  Check(cur == PerformancePreset::Performance, "NextPreset cycles 4 states");
}

void TestAudioAndRuntimeTuningConfig()
{
  AudioSettings audio{};
  audio.Enabled = false;
  audio.Master = 0.75f;
  audio.Music = 0.40f;
  audio.Ambient = 0.50f;
  audio.Sfx = 0.90f;
  audio.Ui = 0.65f;
  json audioJson = json::object();
  cutum::WriteAudioSettings(audioJson, audio);
  AudioSettings audioParsed{};
  cutum::ReadAudioSettings(audioJson, audioParsed);
  Check(!audioParsed.Enabled, "AudioSettings enabled round-trips");
  CheckNear(audioParsed.Master, 0.75f, 1e-4f, "AudioSettings master");
  CheckNear(audioParsed.Music, 0.40f, 1e-4f, "AudioSettings music");
  CheckNear(audioParsed.Ambient, 0.50f, 1e-4f, "AudioSettings ambient");
  CheckNear(audioParsed.Sfx, 0.90f, 1e-4f, "AudioSettings sfx");
  CheckNear(audioParsed.Ui, 0.65f, 1e-4f, "AudioSettings ui");

  AudioSettings over{};
  over.Master = 5.0f;
  over.Music = -2.0f;
  const AudioSettings clamped = cutum::ClampAudioSettings(over);
  CheckNear(clamped.Master, 1.0f, 1e-5f, "ClampAudioSettings clamps high gain");
  CheckNear(clamped.Music, 0.0f, 1e-5f, "ClampAudioSettings clamps negative gain");

  const json memoryNode = {{"budget_mb", 2048}, {"soft_mb", 1536}};
  ApplyRuntimeTuningFromConfig(nullptr, nullptr, nullptr, &memoryNode);
  const auto &tune = URuntimeTuning::Get();
  Check(tune.MemoryBudgetMb > 0 && tune.MemorySoftMb > 0,
        "ApplyRuntimeTuningFromConfig keeps valid positive memory thresholds");
}

} // namespace

void TestConfigStoreAtomicRoundTrip()
{
  using cutum::EngineConfigData;
  using cutum::UConfigStore;

  EngineConfigData defaults;
  UConfigStore::ApplyDefaults(defaults);
  Check(defaults.DefaultUserName == "Username", "ApplyDefaults sets Username");
  Check(defaults.RenderDistanceChunks == 4 && defaults.StreamingEnabled,
        "ApplyDefaults sets streaming and render distance");
  Check(!defaults.ResourcePacks.DefaultPrimary.empty(),
        "ApplyDefaults populates default primary resource packs");

  EngineConfigData cfg = defaults;
  cfg.DefaultWorldName = "AtomicConfigWorld";
  cfg.DefaultUserName = "Builder42";
  cfg.WorldSeed = 777123u;
  cfg.ProceduralTemplate.Seed = 777123u;
  cfg.RenderDistanceChunks = 7;
  cfg.StreamingEnabled = false;
  cfg.ChunkStorageFormat = "json";
  cfg.StepUpEnabled = false;
  cfg.FoliageClimbEnabled = false;
  cfg.ActivityTickHz = 15.0f;
  cfg.Render.Preset = PerformancePreset::Fast;
  cfg.Render.Lighting = LightingMode::Flat;
  cfg.Render.LightingModeExplicit = true;
  cfg.Render.VSync = true;
  cfg.Render.MsaaSamples = 4;
  cfg.Ui.HotbarCount = 3;
  cfg.Ui.ShowPerformance = true;
  cfg.Audio.Enabled = false;
  cfg.Audio.Master = 0.55f;

  const auto tmpDir = std::filesystem::temp_directory_path() /
                      "cubatarium_config_store_unit_test";
  std::error_code ec;
  std::filesystem::remove_all(tmpDir, ec);
  std::filesystem::create_directories(tmpDir, ec);
  const auto cfgPath = tmpDir / "config.json";

  std::string err;
  Check(UConfigStore::SaveToFileAtomically(cfgPath, cfg, &err),
        "SaveToFileAtomically succeeds");
  Check(std::filesystem::exists(cfgPath), "atomic config file exists on disk");

  EngineConfigData reloaded;
  bool found = false;
  Check(UConfigStore::LoadFromFile(cfgPath, reloaded, &found,
                                   /*applyGlobalSideEffects=*/false, &err),
        "LoadFromFile succeeds on saved config");
  Check(found, "LoadFromFile reports file found");
  Check(reloaded.DefaultWorldName == "AtomicConfigWorld",
        "reloaded DefaultWorldName matches");
  Check(reloaded.DefaultUserName == "Builder42",
        "reloaded DefaultUserName matches");
  Check(reloaded.WorldSeed == 777123u, "reloaded WorldSeed matches");
  Check(reloaded.RenderDistanceChunks == 7 && !reloaded.StreamingEnabled,
        "reloaded streaming settings match");
  Check(reloaded.ChunkStorageFormat == "json",
        "reloaded chunk_storage matches");
  Check(!reloaded.StepUpEnabled && !reloaded.FoliageClimbEnabled,
        "reloaded gameplay flags match");
  CheckNear(reloaded.ActivityTickHz, 15.0f, 1e-4f,
            "reloaded activity_tick_hz matches");
  Check(reloaded.Render.Preset == PerformancePreset::Fast &&
            reloaded.Render.Lighting == LightingMode::Flat &&
            reloaded.Render.VSync && reloaded.Render.MsaaSamples == 4,
        "reloaded render section matches");
  Check(reloaded.Ui.HotbarCount == 3 && reloaded.Ui.ShowPerformance,
        "reloaded ui section matches");
  Check(!reloaded.Audio.Enabled, "reloaded audio enabled matches");
  CheckNear(reloaded.Audio.Master, 0.55f, 1e-4f,
            "reloaded audio master matches");

  EngineConfigData missing;
  bool missingFound = true;
  Check(UConfigStore::LoadFromFile(tmpDir / "nonexistent.json", missing,
                                   &missingFound, false, &err),
        "LoadFromFile on missing file applies defaults");
  Check(!missingFound && missing.DefaultUserName == "Username",
        "missing config file reports not found and sets defaults");

  std::filesystem::remove_all(tmpDir, ec);
}

int main()
{
  TestLegacyUiSettingsAndGlobalBindings();
  TestLegacyTerrainAndPackListHelpers();
  TestRenderAndQualityProfiles();
  TestAudioAndRuntimeTuningConfig();
  TestConfigStoreAtomicRoundTrip();

  if (Failures != 0)
  {
    std::cerr << "config_store_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "config_store_test: PASS\n";
  return 0;
}
