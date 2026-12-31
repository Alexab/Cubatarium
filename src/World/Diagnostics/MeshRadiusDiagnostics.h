#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace cutum
{
// The held repair witness and the full readiness census answer different
// questions. Neither of these diagnostic partitions drives scheduling.
struct MeshRadiusDiagnostics
{
  int rd{0};
  int witness_rd{0}, witness_rd_plus_one{0}, witness_unknown{0};
  int census_valid{0};
  int missing_rd{0}, missing_rd_plus_one{0};
  int unfinished_rd{0}, unfinished_rd_plus_one{0};

  void SetWitness(bool active, bool selected, int distance)
  {
    witness_rd = active && selected && distance >= 0 && distance <= rd;
    witness_rd_plus_one = active && selected && distance == rd + 1;
    witness_unknown = active && !witness_rd && !witness_rd_plus_one;
  }

  // Use exactly the cached classifications behind the aggregate. A cache
  // from a different focus or a shorter startup scan cannot certify zero.
  template<class Cache, class VisualClass>
  void Count(const Cache &cache, int x, int z, VisualClass missing, int total)
  {
    census_valid = 0;
    missing_rd = missing_rd_plus_one = 0;
    unfinished_rd = unfinished_rd_plus_one = 0;
    if (!cache.valid || cache.focus.x != x || cache.focus.z != z ||
        cache.radius != rd + 1)
      return;
    for (const uint64_t key : cache.unfinished_keys)
    {
      const auto it = cache.readiness_by_column.find(key);
      if (it == cache.readiness_by_column.end())
        return;
      const int64_t cx = static_cast<int32_t>(key >> 32);
      const int64_t cz = static_cast<int32_t>(key);
      const auto distance = std::max(std::abs(cx - x), std::abs(cz - z));
      if (distance > cache.radius)
        return;
      const bool inner = distance <= rd;
      ++(inner ? unfinished_rd : unfinished_rd_plus_one);
      if (it->second == missing)
        ++(inner ? missing_rd : missing_rd_plus_one);
    }
    census_valid = missing_rd + missing_rd_plus_one == total &&
                   unfinished_rd + unfinished_rd_plus_one == cache.count;
  }
};
} // namespace cutum
