#pragma once

#include "Game/WorldGameMode.h"
#include <algorithm>
#include <cmath>
#include <glm/vec3.hpp>

namespace cutum::PlayerMovementSafety
{

struct Options
{
  bool FallDamage{true};
  bool SneakEdgeProtection{true};
};

inline Options &Settings()
{
  static Options options;
  return options;
}

inline bool ProtectEdge(WorldGameMode mode, bool crouchHeld, bool grounded,
                        bool swimming, bool riding)
{
  const bool knownMode =
      mode == WorldGameMode::Survival || mode == WorldGameMode::Creative;
  return Settings().SneakEdgeProtection && knownMode && crouchHeld &&
         grounded && !swimming && !riding;
}

// Keep the motor's collision-resolved movement on supported terrain. Allow
// sliding along a ledge when the edge blocks just one component.
template <typename Supported>
glm::vec3 KeepSupport(glm::vec3 from, glm::vec3 to, Supported supported)
{
  if (supported(to) || !supported(from))
    return to;
  const glm::vec3 x(to.x, from.y, from.z);
  const glm::vec3 z(from.x, from.y, to.z);
  if (x != from && supported(x))
    return x;
  if (z != from && supported(z))
    return z;
  return from;
}

// Sum downward travel over individual physics steps, starting only after
// verified ground contact. Initial spawn, teleports and suspended physics
// must never count as a fall. One health bar is 100 HP.
class FallTracker
{
public:
  void Reset() { *this = {}; }

  float Step(float feetBefore, float feetAfter, bool grounded, bool enabled)
  {
    if (!enabled || !std::isfinite(feetBefore) || !std::isfinite(feetAfter))
    {
      Reset();
      return 0.f;
    }
    if (Armed)
      Distance = std::max(0.f, Distance + feetBefore - feetAfter);
    if (!grounded)
      return 0.f;
    constexpr float safeBlocks = 3.f;
    constexpr float hpPerBlock = 5.f;
    const float damage = std::max(0.f, Distance - safeBlocks) * hpPerBlock;
    Distance = 0.f;
    Armed = true;
    return damage;
  }

private:
  float Distance{0.f};
  bool Armed{false};
};

} // namespace cutum::PlayerMovementSafety
