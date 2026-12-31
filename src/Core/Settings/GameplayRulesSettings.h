#pragma once

namespace cutum
{

/// Gameplay movement, reach and look rules shared between Core, World and App,
/// decoupled from HUD/keybinding UI preferences.
struct GameplayRulesSettings
{
  float BlockReachSurvival{5.0f};
  float BlockReachCreative{6.0f};
  float IsoBlockReach{8.0f};

  float MouseSensitivity{1.0f};
  bool InvertMouseY{false};
  float FovDegrees{90.0f};
  bool RawMouseInput{true};

  bool FallDamage{true};
  bool SneakEdgeProtection{true};
};

} // namespace cutum
