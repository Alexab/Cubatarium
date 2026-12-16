#pragma once
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <limits>
#include <optional>

namespace cutum
{
inline int ApproachMeshFloor(bool moving, bool entering, bool localDebt,
                             int firstMeshes, int authorized)
{
  if (!moving || entering || localDebt || firstMeshes <= 0 || authorized <= 0)
    return 0;
  return authorized < 2 ? authorized : 2;
}

// One position per epoch on the leading edge. Return block-addressable
// columns only, including their input halo.
inline std::optional<glm::ivec2> LeadingLightColumn(
    glm::ivec3 focus, glm::vec2 direction, int radius, uint64_t epoch, int side)
{
  if (radius < 2 || side < 1 || !std::isfinite(direction.x) ||
      !std::isfinite(direction.y) ||
      (std::abs(direction.x) < 0.01f && std::abs(direction.y) < 0.01f))
    return {};
  const bool alongX = std::abs(direction.x) >= std::abs(direction.y);
  const int64_t ahead = (alongX ? direction.x : direction.y) > 0 ? radius : -radius;
  const int64_t offset = int64_t(epoch % (uint64_t(radius) * 2 - 1)) - (radius - 1);
  const int64_t x = focus.x + (alongX ? ahead : offset);
  const int64_t z = focus.z + (alongX ? offset : ahead);
  const auto fits = [side](int64_t value)
  {
    return value > std::numeric_limits<int>::min() / side &&
           value < std::numeric_limits<int>::max() / side;
  };
  if (!fits(x) || !fits(z))
    return {};
  return glm::ivec2(int(x), int(z));
}

// Admission only. The caller still enforces the first-mesh lane, dirty walk,
// capture time, light, output and pipeline limits.
inline bool CanStartLeadingMesh(bool moving, bool missing, int outsideLeft,
                                int overflowLeft, int horizontalLimit,
                                int radius, glm::ivec3 center, glm::ivec3 coord,
                                glm::vec2 direction)
{
  if (!moving || missing || outsideLeft <= 0 || radius < 1 ||
      (horizontalLimit >= 0 && int64_t(radius) + 1 > horizontalLimit &&
       overflowLeft <= 0))
    return false;
  const int64_t dx = int64_t(coord.x) - center.x, dz = int64_t(coord.z) - center.z;
  const int64_t edge = int64_t(radius) + 1;
  if (std::abs(dx) > edge || std::abs(dz) > edge ||
      !std::isfinite(direction.x) || !std::isfinite(direction.y))
    return false;
  const bool alongX = std::abs(direction.x) >= std::abs(direction.y);
  const float speed = alongX ? direction.x : direction.y;
  return std::abs(speed) >= 0.01f &&
         (alongX ? dx : dz) == (speed > 0 ? edge : -edge) &&
         std::abs(alongX ? dz : dx) <= radius;
}
// Search only a short rotating prefix. Stop even if the chosen enqueue
// later fails, so one spare admission cannot issue multiple captures.
template <class Eligible>
inline std::optional<glm::ivec2> FindLeadingLightColumn(
    glm::ivec3 focus, glm::vec2 direction, int radius, uint64_t epoch,
    int side, Eligible eligible)
{
  if (radius < 2)
    return {};
  const auto width = uint64_t(radius) * 2 - 1;
  for (uint64_t i = 0; i < 3; ++i)
  {
    auto key = LeadingLightColumn(focus, direction, radius, epoch % width + i, side);
    if (key && eligible(*key))
      return key;
  }
  return {};
}
} // namespace cutum
