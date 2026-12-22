#pragma once

#include <glm/glm.hpp>

namespace cutum
{

/// Generated terrain gets the stone barriers between the sea and the dry caves
/// below it in a deferred pass over whole columns, seams included. Waking the
/// water before that pass lets the sea break into the caves, and every cell it
/// floods asks for light again. The set holds the columns (y = 0) whose pass is
/// still queued; a neighbor's pass also closes this side of the shared seam.
template <class ColumnSet>
bool ShoreSealPendingAround(const ColumnSet &queued, glm::ivec3 section)
{
  if (queued.empty())
    return false;
  for (int dz = -1; dz <= 1; ++dz)
    for (int dx = -1; dx <= 1; ++dx)
      if (queued.count(glm::ivec3(section.x + dx, 0, section.z + dz)) != 0)
        return true;
  return false;
}

} // namespace cutum
