#ifndef UI_SETTINGS_H
#define UI_SETTINGS_H

#include "Core/Settings/GameplayRulesSettings.h"
#include <string>

namespace cutum
{

enum class UiLanguage : unsigned char
{
  English,
  Russian,
};

enum class ControlScheme
{
  Classic,
  Cubatarium,
};

enum class HudVitalsLayout : unsigned char
{
  BottomCenter,
  TopLeft,
  BottomDock,
};

enum class HudVitalsStyle : unsigned char
{
  Bars,
  Segments,
  UnitFrame,
  Numeric,
};

struct UiSettings
{
  bool LegacyHud{false};
  bool ShowFps{true};
  bool ShowPerformance{false};
  bool ShowF1Hint{true};
  bool ShowHudWorldMeta{true};
  HudVitalsLayout VitalsLayout{HudVitalsLayout::BottomCenter};
  HudVitalsStyle VitalsStyle{HudVitalsStyle::Segments};
  /// Seconds between periodic [Perf] / perf_*.jsonl aggregates (InGame).
  float PerfLogIntervalSec{2.0f};
  std::string ConsoleKey{"grave"};
  std::string ChatKey{"t"};
  std::string PaletteKey{"b"};   // creative palette, Blocks tab
  std::string WorldGenKey{"g"};  // world generation sets
  std::string InventoryKey{"e"}; // player window: backpack
  std::string CharacterKey{"c"}; // player window: equipment
  std::string CraftKey{"k"};
  std::string GrabKey{"v"};
  std::string ThrowKey{"r"};
  int HotbarCount{1};

  ControlScheme ControlScheme{ControlScheme::Classic};
  float PlaceClickMaxSeconds{0.20f};
  float BreakHoldMinSeconds{0.50f};
  /// Deprecated: unused by dig (ResolveDigParams / DigSession). Kept for
  /// config round-trip only; do not wire into Influence Dig.
  float BreakDurationSeconds{0.25f};
  /// Cubatarium only: RMB drag distance before treating as camera look.
  int RmbDragThresholdPx{4};
  /// User multiplier applied on top of automatic UI scale (0.5–2.0).
  float UiScaleUser{1.f};

  /// Interaction reach in blocks, eye -> hit point (InteractionReach.h).
  float BlockReachSurvival{5.0f};
  float BlockReachCreative{6.0f};
  float IsoBlockReach{8.0f};

  /// Look controls (Settings > Controls), see CameraLookSettings.h.
  float MouseSensitivity{1.f};
  bool InvertMouseY{false};
  float FovDegrees{90.f};
  bool RawMouseInput{true};

  /// Survival player movement. Creative and NPC motors are unaffected.
  bool FallDamage{true};
  bool SneakEdgeProtection{true};
  std::string DropKey{"q"};

  /// Developer shortcuts for players (off by default): Ctrl+LMB logs the
  /// crosshair block (block_inspect.jsonl; Ctrl is also sprint), and F8
  /// weather / G world generation work in survival too (always in creative).
  bool DebugTools{false};
  UiLanguage Language{UiLanguage::English};
};

ControlScheme ControlSchemeFromString(const std::string &value);
const char *ControlSchemeToString(ControlScheme scheme);
HudVitalsLayout HudVitalsLayoutFromString(const std::string &value);
const char *HudVitalsLayoutToString(HudVitalsLayout layout);
HudVitalsStyle HudVitalsStyleFromString(const std::string &value);
const char *HudVitalsStyleToString(HudVitalsStyle style);

} // namespace cutum

#endif
