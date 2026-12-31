#ifndef INTERACTION_REACH_H
#define INTERACTION_REACH_H

#include "Game/WorldGameMode.h"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace cutum
{

/// One source of truth for how far the player can act on the world.
///
/// Every reach is measured from the player's eye to the hit point, whatever
/// the camera mode is. The aim ray itself may start elsewhere (behind the
/// player in third person, high above in isometric), so the helpers below
/// turn an eye-centred reach into a distance along that ray.
///
/// The raw 128-block break ray is untouched: the flight-sim bot and the
/// block inspector still read `UWorld::GetBreakBlockPos()` unclamped. Reach
/// only gates player input, the selection outline and `DelObjectByView`.
struct InteractionReachSettings
{
  /// Break/place/pick-block reach in survival (first person and F5).
  float BlockReachSurvival{5.0f};
  /// Break/place/pick-block reach in creative (first person and F5).
  float BlockReachCreative{6.0f};
  /// Block reach in the isometric view (cursor aim); never below the mode's
  /// own reach.
  float IsoBlockReach{8.0f};
  /// Held tools and items (hoe, bucket, shears, flint, skins, workstations).
  float ToolReach{4.5f};
  /// Grab a loose item or a creature to carry it.
  float GrabReach{3.0f};
};

/// Aim ray shared by every "act where I look" input.
struct PlayerAimRay
{
  /// Where the view ray starts (eye in first person, camera otherwise).
  glm::vec3 Origin{0.0f};
  /// Unit direction of the view ray (screen centre, or the cursor in iso).
  glm::vec3 Dir{0.0f, 0.0f, -1.0f};
  /// Player eye: every reach is measured from here.
  glm::vec3 Eye{0.0f};
};

namespace InteractionReach
{

constexpr float kMinReach = 1.0f;
constexpr float kMaxReach = 64.0f;
/// Slack for float error on block faces exactly at the reach boundary.
constexpr float kReachEpsilon = 1.0e-3f;

inline float ClampReach(float value, float fallback)
{
  if (!std::isfinite(value))
  {
    return fallback;
  }
  return std::clamp(value, kMinReach, kMaxReach);
}

inline InteractionReachSettings Sanitize(InteractionReachSettings s)
{
  const InteractionReachSettings defaults;
  s.BlockReachSurvival =
      ClampReach(s.BlockReachSurvival, defaults.BlockReachSurvival);
  s.BlockReachCreative =
      ClampReach(s.BlockReachCreative, defaults.BlockReachCreative);
  s.IsoBlockReach = ClampReach(s.IsoBlockReach, defaults.IsoBlockReach);
  s.ToolReach = ClampReach(s.ToolReach, defaults.ToolReach);
  s.GrabReach = ClampReach(s.GrabReach, defaults.GrabReach);
  return s;
}

/// Process-wide reach settings (filled from `ui.*` config keys at startup and
/// on settings apply). Defaults are used by tests and tools.
inline InteractionReachSettings &MutableSettings()
{
  static InteractionReachSettings settings;
  return settings;
}

inline const InteractionReachSettings &Settings() { return MutableSettings(); }

inline void Apply(const InteractionReachSettings &settings)
{
  MutableSettings() = Sanitize(settings);
}

inline float BlockReach(const InteractionReachSettings &s, WorldGameMode mode,
                        bool isometric)
{
  const float base = mode == WorldGameMode::Creative ? s.BlockReachCreative
                                                     : s.BlockReachSurvival;
  return isometric ? std::max(base, s.IsoBlockReach) : base;
}

inline float BlockReach(WorldGameMode mode, bool isometric)
{
  return BlockReach(Settings(), mode, isometric);
}

/// Tools and held items. The isometric view aims with the cursor from far
/// away, so tools get the same iso reach as blocks there.
inline float ToolReach(const InteractionReachSettings &s, WorldGameMode mode,
                       bool isometric)
{
  return isometric ? std::max(s.ToolReach, BlockReach(s, mode, true))
                   : s.ToolReach;
}

inline float ToolReach(WorldGameMode mode, bool isometric)
{
  return ToolReach(Settings(), mode, isometric);
}

inline float GrabReach() { return Settings().GrabReach; }

inline bool IsPointInReach(const glm::vec3 &eye, const glm::vec3 &point,
                           float reach)
{
  const glm::vec3 d = point - eye;
  return glm::dot(d, d) <= (reach + kReachEpsilon) * (reach + kReachEpsilon);
}

inline glm::vec3 PointAlong(const PlayerAimRay &ray, float t)
{
  return ray.Origin + ray.Dir * t;
}

/// Ray parameter interval [begin, end] where the aim ray is inside the
/// eye-centred reach sphere. Returns false when the ray misses the sphere.
/// `begin` is clamped to 0 (eye inside the sphere for first person).
inline bool AimRayReachInterval(const PlayerAimRay &ray, float reach,
                                float &begin, float &end)
{
  const float len = glm::length(ray.Dir);
  if (!(len > 1.0e-6f) || !(reach > 0.0f))
  {
    return false;
  }
  const glm::vec3 dir = ray.Dir / len;
  const glm::vec3 oc = ray.Origin - ray.Eye;
  const float b = glm::dot(oc, dir);
  const float c = glm::dot(oc, oc) - reach * reach;
  const float disc = b * b - c;
  if (disc < 0.0f)
  {
    return false;
  }
  const float root = std::sqrt(disc);
  end = -b + root;
  if (end < 0.0f)
  {
    return false;
  }
  begin = std::max(0.0f, -b - root);
  return true;
}

/// How far a raycast along the aim ray must look so that every point within
/// `reach` of the eye is covered. 0 when the ray never comes within reach.
inline float AimRayCastDistance(const PlayerAimRay &ray, float reach)
{
  float begin = 0.0f;
  float end = 0.0f;
  if (!AimRayReachInterval(ray, reach, begin, end))
  {
    return 0.0f;
  }
  return end + kReachEpsilon;
}

/// Third person: the camera sits behind the player, so the first stretch of
/// the view ray runs behind the player's back. Start the ray at the eye's
/// projection (minus a body-width slack) so grass or a creature behind the
/// player never becomes the target. No-op when the origin is at the eye.
inline PlayerAimRay TrimBehindEye(PlayerAimRay ray, float slack = 0.35f)
{
  const float t = glm::dot(ray.Eye - ray.Origin, ray.Dir) - slack;
  if (t > 0.0f)
  {
    ray.Origin += ray.Dir * t;
  }
  return ray;
}

/// True when the hit `t` along the aim ray lies within `reach` of the eye.
inline bool IsAimHitInReach(const PlayerAimRay &ray, float t, float reach)
{
  return IsPointInReach(ray.Eye, PointAlong(ray, t), reach);
}

} // namespace InteractionReach

} // namespace cutum

#endif
