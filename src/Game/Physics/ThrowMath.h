#pragma once
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <optional>
namespace cutum
{
struct PhysicalProfile
{
  float mass{1.f};
  glm::vec3 size{.25f};
  float hardness{1.f};
};
struct SweepContact
{
  float time{1.f};
  glm::vec3 normal{0.f};
};
inline std::optional<SweepContact> SweepBody(glm::vec3 start, glm::vec3 delta,
                                             glm::vec3 half, glm::vec3 center,
                                             glm::vec3 otherHalf,
                                             glm::vec3 otherDelta = {})
{
  float enter = 0.f, leave = 1.f;
  glm::vec3 normal{};
  const auto origin = start - center, extent = half + otherHalf,
             movement = delta - otherDelta;
  bool overlap = true;
  for (int i = 0; i < 3; ++i)
    overlap &= std::abs(origin[i]) < extent[i] - .0001f;
  if (overlap)
  {
    int axis = 0;
    for (int i = 1; i < 3; ++i)
      if (extent[i] - std::abs(origin[i]) <
          extent[axis] - std::abs(origin[axis]))
        axis = i;
    normal[axis] = origin[axis] < 0 ? -1.f : 1.f;
    return SweepContact{0.f, normal};
  }
  for (int i = 0; i < 3; ++i)
  {
    if (std::abs(movement[i]) < 1e-8f)
    {
      if (std::abs(origin[i]) >= extent[i])
        return {};
      continue;
    }
    float a = (-extent[i] - origin[i]) / movement[i],
          b = (extent[i] - origin[i]) / movement[i];
    if (a > b)
      std::swap(a, b);
    if (a >= enter)
    {
      enter = a;
      normal = {};
      normal[i] = movement[i] > 0 ? -1.f : 1.f;
    }
    leave = std::min(leave, b);
    if (enter > leave)
      return {};
  }
  if (enter < 0 || enter > 1 || glm::dot(normal, movement) >= 0)
    return {};
  return SweepContact{enter, normal};
}
inline int CarryHands(const PhysicalProfile &p, int strength,
                      float height = 1.8f)
{
  if (!std::isfinite(height) || height <= 0 || strength <= 0 ||
      !std::isfinite(p.size.x) || !std::isfinite(p.size.y) ||
      !std::isfinite(p.size.z) ||
      glm::any(glm::lessThanEqual(p.size, glm::vec3(0))))
    return 0;
  float longest = std::max({p.size.x, p.size.y, p.size.z}),
        shortest = std::min({p.size.x, p.size.y, p.size.z});
  float cross = p.size.x + p.size.y + p.size.z - longest - shortest;
  if (!std::isfinite(p.mass) || p.mass <= 0 || p.mass > 2.f * strength ||
      longest > height * 1.2f || cross > height * .8f)
    return 0;
  return p.mass <= strength * .5f && longest <= height * .67f &&
                 cross <= height * .28f
             ? 1
             : 2;
}
/// Throw tuning (content/physics/throw.json; these defaults match the file).
/// Stage 2 usability: throws were too short (apple 2.2-6.3 blocks at eye
/// level, stone 0.7-2.0). Arrows keep their own gravity.
struct ThrowTuning
{
  /// Launch speed = (BaseSpeed + STR) / sqrt(1 + m / MassScale)
  ///              / (1 + SizePenalty * L^2) * (ChargeFloor + (1 - ChargeFloor) c)
  float BaseSpeed{12.f};
  float MassScale{8.f};
  float SizePenalty{.25f};
  float ChargeFloor{.5f};
  /// Seconds from 0 to full charge.
  float ChargeSeconds{.75f};
  /// Gravity magnitudes (blocks/s^2).
  float ItemGravity{14.f};
  float ArrowGravity{20.f};
  /// Extra upward launch angle added to the aim direction.
  float LoftDegrees{5.f};
  /// Fraction of the thrower's horizontal velocity added to the throw.
  float RunnerCarry{.5f};
  /// Impact damage uses the speed the legacy throw would have had at the same
  /// charge, so longer throws do not hit harder.
  bool NormalizeImpactDamage{true};
};
inline ThrowTuning SanitizeThrowTuning(ThrowTuning t)
{
  const ThrowTuning d;
  auto pick = [](float v, float fallback, float lo, float hi)
  { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
  t.BaseSpeed = pick(t.BaseSpeed, d.BaseSpeed, 0.f, 100.f);
  t.MassScale = pick(t.MassScale, d.MassScale, .1f, 1000.f);
  t.SizePenalty = pick(t.SizePenalty, d.SizePenalty, 0.f, 10.f);
  t.ChargeFloor = pick(t.ChargeFloor, d.ChargeFloor, 0.f, 1.f);
  t.ChargeSeconds = pick(t.ChargeSeconds, d.ChargeSeconds, .05f, 10.f);
  t.ItemGravity = pick(t.ItemGravity, d.ItemGravity, .1f, 100.f);
  t.ArrowGravity = pick(t.ArrowGravity, d.ArrowGravity, .1f, 100.f);
  t.LoftDegrees = pick(t.LoftDegrees, d.LoftDegrees, -45.f, 45.f);
  t.RunnerCarry = pick(t.RunnerCarry, d.RunnerCarry, 0.f, 2.f);
  return t;
}
inline ThrowTuning &MutableThrowTuning()
{
  static ThrowTuning tuning;
  return tuning;
}
inline const ThrowTuning &GetThrowTuning() { return MutableThrowTuning(); }
inline float ThrowSpeed(const PhysicalProfile &p, int strength, float charge,
                        float height, const ThrowTuning &t)
{
  if (!std::isfinite(charge) || !CarryHands(p, strength, height))
    return 0.f;
  float size = std::max({p.size.x, p.size.y, p.size.z});
  const float c = std::clamp(charge, 0.f, 1.f);
  return (t.BaseSpeed + strength) / std::sqrt(1.f + p.mass / t.MassScale) /
         (1.f + t.SizePenalty * size * size) *
         (t.ChargeFloor + (1.f - t.ChargeFloor) * c);
}
inline float ThrowSpeed(const PhysicalProfile &p, int strength, float charge,
                        float height = 1.8f)
{
  return ThrowSpeed(p, strength, charge, height, GetThrowTuning());
}
/// Pre-Stage-2 launch speed; the reference for impact damage normalisation.
inline float LegacyThrowSpeed(const PhysicalProfile &p, int strength,
                              float charge, float height = 1.8f)
{
  if (!std::isfinite(charge) || !CarryHands(p, strength, height))
    return 0.f;
  float size = std::max({p.size.x, p.size.y, p.size.z});
  return (12.f + strength) / std::sqrt(1.f + p.mass / 4.f) /
         (1.f + .25f * size * size) *
         (.35f + .65f * std::clamp(charge, 0.f, 1.f));
}
/// Raise `direction` by `degrees` towards world up (clamped below vertical).
inline glm::vec3 LoftThrowDirection(glm::vec3 direction, float degrees)
{
  const float len = glm::length(direction);
  if (!std::isfinite(len) || len < 1e-5f || !std::isfinite(degrees))
    return direction;
  direction /= len;
  const float horiz = std::sqrt(direction.x * direction.x +
                                direction.z * direction.z);
  if (horiz < 1e-4f)
    return direction;
  constexpr float kMaxPitch = 1.5533f; // 89 degrees
  const float pitch = std::clamp(std::atan2(direction.y, horiz) +
                                     glm::radians(degrees),
                                 -kMaxPitch, kMaxPitch);
  return glm::vec3(direction.x / horiz * std::cos(pitch), std::sin(pitch),
                   direction.z / horiz * std::cos(pitch));
}
/// Horizontal distance travelled before falling `drop` below the launch point
/// (`drop` < 0 means a target above). Used by tests and the tuning doc.
inline float BallisticRange(float speed, float pitchRadians, float gravity,
                            float drop)
{
  if (!(speed > 0.f) || !(gravity > 0.f))
    return 0.f;
  const float vx = speed * std::cos(pitchRadians);
  const float vy = speed * std::sin(pitchRadians);
  const float disc = vy * vy + 2.f * gravity * drop;
  if (disc < 0.f)
    return 0.f;
  const float t = (vy + std::sqrt(disc)) / gravity;
  return vx * t;
}
inline float ImpactDamage(float mass, float normalSpeed, float hardness = 1.f)
{
  if (!std::isfinite(mass) || mass <= 0 || !std::isfinite(normalSpeed) ||
      normalSpeed <= 3 || !std::isfinite(hardness) || hardness <= 0)
    return 0;
  return std::clamp(
      .015f * mass * std::max(0.f, normalSpeed * normalSpeed - 9.f) * hardness,
      0.f, 50.f);
}
} // namespace cutum
