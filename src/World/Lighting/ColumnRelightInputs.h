#pragma once

#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>

namespace cutum
{
// Conservative section bounds for CaptureImpl's column_center_only request.
// The snapshot includes one section of geometry on each side and skylight
// reads up to the world top. Extra sample outputs may extend the Y band.
struct ColumnRelightInputs
{
  glm::ivec2 column;
  int bottom, top;
  bool sky;

  void IncludeSample(int cy)
  {
    bottom = std::min(bottom, cy);
    top = std::max(top, cy);
  }

  bool Contains(glm::ivec3 coord) const
  {
    const int64_t dx = int64_t(coord.x) - column.x;
    const int64_t dz = int64_t(coord.z) - column.y;
    return dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1 &&
           int64_t(coord.y) >= int64_t(bottom) - 1 &&
           (sky || int64_t(coord.y) <= int64_t(top) + 1);
  }
};
} // namespace cutum
