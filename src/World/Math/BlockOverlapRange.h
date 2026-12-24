#ifndef BLOCK_OVERLAP_RANGE_H
#define BLOCK_OVERLAP_RANGE_H

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace cutum
{

struct BlockOverlapRange
{
  glm::ivec3 min{0};
  glm::ivec3 max{-1};
};

/// Cells whose unit block (centred on integers) can touch the box. Callers
/// still test the exact overlap; this only replaces the cube of side
/// 2 * ceil(longest half extent) + 1 they used to walk, which for an 11 block
/// long whale was thousands of cells to find a hundred.
inline BlockOverlapRange BlocksTouchingBox(const glm::vec3 &center,
                                           const glm::vec3 &half)
{
  constexpr float kSlack = 1e-3f;
  const int radius =
      static_cast<int>(std::ceil(std::max({half.x, half.y, half.z})));
  BlockOverlapRange range;
  for (int axis = 0; axis < 3; ++axis)
  {
    const int cell = static_cast<int>(std::floor(center[axis] + 0.5f));
    const float reach = half[axis] + 0.5f + kSlack;
    range.min[axis] = std::max(
        cell - radius, static_cast<int>(std::ceil(center[axis] - reach)));
    range.max[axis] = std::min(
        cell + radius, static_cast<int>(std::floor(center[axis] + reach)));
  }
  return range;
}

} // namespace cutum

#endif
