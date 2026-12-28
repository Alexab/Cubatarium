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
  const json uiJson = {
      {"legacy_hud", true},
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
  Check(parsed.LegacyHud && parsed.ShowPerformance && parsed.DebugTools,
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

int main()
{
  TestLegacyUiSettingsAndGlobalBindings();
  TestLegacyTerrainAndPackListHelpers();
  TestRenderAndQualityProfiles();
  TestAudioAndRuntimeTuningConfig();

  if (Failures != 0)
  {
    std::cerr << "config_store_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "config_store_test: PASS\n";
  return 0;
}
