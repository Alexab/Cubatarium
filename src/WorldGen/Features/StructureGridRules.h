#pragma once

#include <algorithm>

namespace cutum
{

/// Floor modulo in [0, divisor - 1] for any signed integer coordinate.
inline int FloorModInt(int value, int divisor) noexcept
{
  const int safeDiv = std::max(1, divisor);
  const int rem = value % safeDiv;
  return rem < 0 ? rem + safeDiv : rem;
}

/// Decides whether a structure cell `(cellX, cellZ)` is eligible for structure
/// evaluation given `spacingCells = max(1, minSpacing / cellSize)`.
/// - `gridV2 == true`: uniform 2D grid across all 4 quadrants.
/// - `gridV2 == false`: legacy diagonal band preserved for pinned fixture seeds.
inline bool ShouldEvaluateStructureCell(int cellX, int cellZ, int spacingCells,
                                        bool gridV2) noexcept
{
  const int step = std::max(1, spacingCells);
  if (gridV2)
  {
    return FloorModInt(cellX, step) == 0 && FloorModInt(cellZ, step) == 0;
  }
  return (cellX / step) == (cellZ / step);
}

} // namespace cutum
