#pragma once
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <limits>
#include <optional>

namespace cutum
{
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
} // namespace cutum
