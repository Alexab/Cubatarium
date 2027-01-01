#include "App/LegacyConfigAdapter.h"
#include "Game/Survival/PlayerMovementSafety.h"

#include "Render/Camera/CameraLookSettings.h"
#include "World/Interaction/InteractionReach.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

void ReadLegacyUiSettings(const nlohmann::json &ui, UiSettings &out)
{
  const auto language = ui.find("language");
  out.Language = language != ui.end() && language->is_string() &&
                         (*language == "ru" || *language == "RU")
                     ? UiLanguage::Russian
                     : UiLanguage::English;
  out.LegacyHud = ui.value("legacy_hud", false);
  out.ShowFps = ui.value("show_fps", true);
  out.ShowPerformance = ui.value("show_performance", false);
  out.ShowF1Hint = ui.value("show_f1_hint", true);
  out.ShowHudWorldMeta = ui.value("show_hud_world_meta", true);
  out.VitalsLayout =
      HudVitalsLayoutFromString(ui.value("hud_vitals_layout", "bottom_center"));
  out.VitalsStyle =
      HudVitalsStyleFromString(ui.value("hud_vitals_style", "segments"));
  out.PerfLogIntervalSec =
      std::clamp(ui.value("perf_log_interval_sec", 2.0f), 0.25f, 60.0f);
  out.ConsoleKey = ui.value("console_key", "grave");
  out.ChatKey = ui.value("chat_key", "t");
  out.PaletteKey = ui.value("palette_key", "b");
  out.WorldGenKey = ui.value("worldgen_key", "g");
  out.InventoryKey = ui.value("inventory_key", "e");
  out.HotbarCount = std::clamp(ui.value("hotbar_count", 1), 1, 4);
  out.CharacterKey = ui.value("character_key", "c");
  out.CraftKey = ui.value("craft_key", "k");
  out.GrabKey = ui.value("grab_key", "v");
  out.ThrowKey = ui.value("throw_key", "r");
  out.DropKey = ui.value("drop_key", "q");

  std::string schemeStr = "classic";
  if (ui.contains("control_scheme") && ui["control_scheme"].is_string())
  {
    schemeStr = ui["control_scheme"].get<std::string>();
  }
  else if (ui.contains("block_input_profile") &&
           ui["block_input_profile"].is_string())
  {
    schemeStr = ui["block_input_profile"].get<std::string>();
  }
  out.ControlScheme = ControlSchemeFromString(schemeStr);
  out.PlaceClickMaxSeconds = ui.value("place_click_max_seconds", 0.20f);
  out.BreakHoldMinSeconds = ui.value("break_hold_min_seconds", 0.50f);
  out.BreakDurationSeconds = ui.value("break_duration_seconds", 0.25f);
  out.RmbDragThresholdPx = ui.value("rmb_drag_threshold_px", 4);
  out.UiScaleUser = ui.value("ui_scale", 1.f);
  const UiSettings defaults;
  out.BlockReachSurvival =
      InteractionReach::ClampReach(ui.value("block_reach_survival",
                                            defaults.BlockReachSurvival),
                                   defaults.BlockReachSurvival);
  out.BlockReachCreative =
      InteractionReach::ClampReach(ui.value("block_reach_creative",
                                            defaults.BlockReachCreative),
                                   defaults.BlockReachCreative);
  out.IsoBlockReach = InteractionReach::ClampReach(
      ui.value("iso_block_reach", defaults.IsoBlockReach),
      defaults.IsoBlockReach);
  out.DebugTools = ui.value("debug_tools", false);
  out.FallDamage = ui.value("fall_damage", defaults.FallDamage);
  out.SneakEdgeProtection =
      ui.value("sneak_edge_protection", defaults.SneakEdgeProtection);
  CameraLookSettings look;
  look.SensitivityScale = ui.value("mouse_sensitivity", defaults.MouseSensitivity);
  look.InvertY = ui.value("invert_mouse_y", defaults.InvertMouseY);
  look.FovDegrees = ui.value("fov_degrees", defaults.FovDegrees);
  look.RawMouseInput = ui.value("raw_mouse_input", defaults.RawMouseInput);
  look = CameraLook::Sanitize(look);
  out.MouseSensitivity = look.SensitivityScale;
  out.InvertMouseY = look.InvertY;
  out.FovDegrees = look.FovDegrees;
  out.RawMouseInput = look.RawMouseInput;
}

void WriteLegacyUiSettings(nlohmann::json &ui, const UiSettings &settings)
{
  ui["language"] = settings.Language == UiLanguage::Russian ? "ru" : "en";
  ui["legacy_hud"] = settings.LegacyHud;
  ui["show_fps"] = settings.ShowFps;
  ui["show_performance"] = settings.ShowPerformance;
  ui["show_f1_hint"] = settings.ShowF1Hint;
  ui["show_hud_world_meta"] = settings.ShowHudWorldMeta;
  ui["hud_vitals_layout"] = HudVitalsLayoutToString(settings.VitalsLayout);
  ui["hud_vitals_style"] = HudVitalsStyleToString(settings.VitalsStyle);
  ui["perf_log_interval_sec"] = settings.PerfLogIntervalSec;
  ui["console_key"] = settings.ConsoleKey;
  ui["chat_key"] = settings.ChatKey;
  ui["palette_key"] = settings.PaletteKey;
  ui["worldgen_key"] = settings.WorldGenKey;
  ui["inventory_key"] = settings.InventoryKey;
  ui["character_key"] = settings.CharacterKey;
  ui["craft_key"] = settings.CraftKey;
  ui["grab_key"] = settings.GrabKey;
  ui["throw_key"] = settings.ThrowKey;
  ui["drop_key"] = settings.DropKey;
  ui["hotbar_count"] = settings.HotbarCount;
  const std::string scheme = ControlSchemeToString(settings.ControlScheme);
  ui["control_scheme"] = scheme;
  ui["block_input_profile"] = scheme;
  ui["place_click_max_seconds"] = settings.PlaceClickMaxSeconds;
  ui["break_hold_min_seconds"] = settings.BreakHoldMinSeconds;
  ui["break_duration_seconds"] = settings.BreakDurationSeconds;
  ui["rmb_drag_threshold_px"] = settings.RmbDragThresholdPx;
  ui["ui_scale"] = settings.UiScaleUser;
  ui["block_reach_survival"] = settings.BlockReachSurvival;
  ui["block_reach_creative"] = settings.BlockReachCreative;
  ui["iso_block_reach"] = settings.IsoBlockReach;
  ui["debug_tools"] = settings.DebugTools;
  ui["fall_damage"] = settings.FallDamage;
  ui["sneak_edge_protection"] = settings.SneakEdgeProtection;
  ui["mouse_sensitivity"] = settings.MouseSensitivity;
  ui["invert_mouse_y"] = settings.InvertMouseY;
  ui["fov_degrees"] = settings.FovDegrees;
  ui["raw_mouse_input"] = settings.RawMouseInput;
}

void WriteUiSettings(nlohmann::json &root, const UiSettings &settings)
{
  nlohmann::json ui;
  WriteLegacyUiSettings(ui, settings);
  root["ui"] = ui;
}

void ApplyInteractionReachFromUi(const UiSettings &settings)
{
  InteractionReachSettings reach = InteractionReach::Settings();
  reach.BlockReachSurvival = settings.BlockReachSurvival;
  reach.BlockReachCreative = settings.BlockReachCreative;
  reach.IsoBlockReach = settings.IsoBlockReach;
  InteractionReach::Apply(reach);
}

void ApplyPlayerControlsFromUi(const UiSettings &settings)
{
  ApplyInteractionReachFromUi(settings);
  PlayerMovementSafety::Settings() =
      {settings.FallDamage, settings.SneakEdgeProtection};
  CameraLookSettings look;
  look.SensitivityScale = settings.MouseSensitivity;
  look.InvertY = settings.InvertMouseY;
  look.FovDegrees = settings.FovDegrees;
  look.RawMouseInput = settings.RawMouseInput;
  CameraLook::Apply(look);
}

ProceduralGenerator ReadLegacyTerrainGenerator(const nlohmann::json &root)
{
  if (!root.contains("terrain") || !root["terrain"].is_string())
  {
    return ProceduralGenerator::Heightmap;
  }
  const std::string terrain = root["terrain"].get<std::string>();
  if (terrain == "flat")
  {
    return ProceduralGenerator::Flat;
  }
  return ProceduralGeneratorFromString(terrain);
}

void WarnIfLegacyTerrainOverridden(const nlohmann::json &root,
                                   const ProceduralSettings &settings,
                                   bool hasProcedural)
{
  if (!hasProcedural || !root.contains("terrain") ||
      !root["terrain"].is_string())
  {
    return;
  }
  const std::string legacy = root["terrain"].get<std::string>();
  const std::string fromProc = ProceduralGeneratorToString(settings.Generator);
  if (legacy != fromProc)
  {
    std::cerr << "WARN: procedural.Generator (" << fromProc
              << ") overrides legacy terrain (" << legacy << ")" << std::endl;
  }
}

std::vector<std::string> ParseLegacyPackIdArray(const nlohmann::json &arr)
{
  std::vector<std::string> result;
  if (!arr.is_array())
  {
    return result;
  }
  result.reserve(arr.size());
  for (const auto &id : arr)
  {
    if (id.is_string())
    {
      result.push_back(id.get<std::string>());
    }
  }
  return result;
}

std::vector<std::string>
ReadLegacyEnabledPackList(const nlohmann::json &resourcePacksNode)
{
  if (!resourcePacksNode.is_object() ||
      !resourcePacksNode.contains("enabled") ||
      !resourcePacksNode["enabled"].is_array())
  {
    return {};
  }
  return ParseLegacyPackIdArray(resourcePacksNode["enabled"]);
}

std::vector<std::string>
ReadLegacyWorldEnabledPacks(const nlohmann::json &worldDataRoot)
{
  if (!worldDataRoot.contains("resource_packs") ||
      !worldDataRoot["resource_packs"].is_object())
  {
    return {};
  }
  return ReadLegacyEnabledPackList(worldDataRoot["resource_packs"]);
}

} // namespace cutum
