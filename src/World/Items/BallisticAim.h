#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace cutum
{

/// Computes a normalized launch direction for a ballistic projectile (e.g.
/// arrow fired via UWorldItemActions::FireArrow) to hit `targetPos` from
/// `fromEye` given initial speed and downward gravity magnitude. Picks the low
/// arc when reachable, or a 45-degree lofted aim toward the target when out of
/// flat range.
inline glm::vec3 ComputeBallisticLaunchDirection(const glm::vec3 &fromEye,
                                                 const glm::vec3 &targetPos,
                                                 float launchSpeed,
                                                 float gravity = 18.0f)
{
  const glm::vec3 delta = targetPos - fromEye;
  const float horiz = std::sqrt(delta.x * delta.x + delta.z * delta.z);
  const float len = glm::length(delta);
  if (len < 1e-4f)
  {
    return glm::vec3(0.0f, 0.0f, 1.0f);
  }
  if (horiz < 1e-3f || launchSpeed <= 1.0f || gravity <= 0.01f)
  {
    return delta / len;
  }

  const float v2 = launchSpeed * launchSpeed;
  const float v4 = v2 * v2;
  const float dy = delta.y;
  const float disc = v4 - gravity * (gravity * horiz * horiz + 2.0f * dy * v2);
  float tanTheta = 0.0f;
  if (disc >= 0.0f)
  {
    // Low-arc solution: faster flight time and less ceiling clipping.
    tanTheta = (v2 - std::sqrt(disc)) / (gravity * horiz);
  }
  else
  {
    // Out of ballistic range: aim at ~45 deg to maximize reach.
    tanTheta = 1.0f;
  }
  tanTheta = std::clamp(tanTheta, -2.5f, 2.5f);
  const glm::vec3 dir(delta.x / horiz, tanTheta, delta.z / horiz);
  return glm::normalize(dir);
}

} // namespace cutum
