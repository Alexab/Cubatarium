#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <unordered_set>

namespace cutum::visual_cache
{
inline constexpr std::size_t DirtyLimit = 96;

// A change one column beyond the cached square can affect its outside face.
// More distant changes cannot affect this cache before its focus changes.
inline bool TouchesRing(int x, int z, int focus_x, int focus_z, int radius)
{
  const auto reach = int64_t{radius} + 1;
  return std::abs(int64_t{x} - focus_x) <= reach &&
         std::abs(int64_t{z} - focus_z) <= reach;
}

// A mesh can finish while the ordinary ring scan is on cooldown. Revisit
// only previous MissingMesh entries inside RD. An entry can change class
// or leave the unfinished set, but this pass never adds work or consumes
// queued invalidations for other columns.
template <class Cache, class Visual, class Classify, class IsUnfinished>
std::size_t RecheckInnerMissing(Cache &cache, int x, int z, int radius,
                                Visual missing, Classify classify, IsUnfinished unfinished)
{
  if (!cache.valid || cache.focus.x != x || cache.focus.z != z ||
      cache.radius != radius || radius < 1)
    return 0;
  auto &counts = cache.readiness.counts;
  auto &missing_count = counts[static_cast<std::size_t>(missing)];
  if (missing_count == 0)
    return 0;
  std::size_t checked = 0;
  for (auto it = cache.unfinished_keys.begin(); it != cache.unfinished_keys.end();)
  {
    const auto current = it++;
    const auto dx = int64_t{static_cast<int32_t>(*current >> 32)} - x;
    const auto dz = int64_t{static_cast<int32_t>(*current)} - z;
    if (std::abs(dx) >= radius || std::abs(dz) >= radius)
      continue;
    const auto entry = cache.readiness_by_column.find(*current);
    if (entry == cache.readiness_by_column.end() || entry->second != missing)
      continue;
    ++checked;
    const auto live = classify(static_cast<int>(dx), static_cast<int>(dz));
    if (live == missing)
      continue;
    --missing_count;
    ++counts[static_cast<std::size_t>(live)];
    entry->second = live;
    if (!unfinished(live))
    {
      cache.unfinished_keys.erase(current);
      --cache.count;
    }
  }
  return checked;
}

// Visit each affected column once, with offsets relative to the cached focus.
// Saturation means there may be earlier unrecorded changes. Reclassify the
// existing entries in place, keeping the ring and its storage intact.
template <class Columns, class Visit>
std::size_t VisitChanges(const Columns &dirty, int focus_x, int focus_z,
                         int radius, Visit visit)
{
  std::size_t count = 0;
  if (dirty.size() >= DirtyLimit)
  {
    for (int dz = -radius; dz <= radius; ++dz)
      for (int dx = -radius; dx <= radius; ++dx)
      {
        visit(dx, dz);
        ++count;
      }
    return count;
  }

  // Common PC radii fit in a word per row, without a hash allocation for
  // each neighbor. Keep sparse work for larger custom render distances.
  std::array<uint64_t, 63> rows{};
  std::optional<std::unordered_set<uint64_t>> wide;
  if (radius > 31)
    wide.emplace();
  for (const auto &column : dirty)
  {
    const auto x = int64_t{column.x} - focus_x;
    const auto z = int64_t{column.y} - focus_z;
    for (auto dz = std::max(-int64_t{radius}, z - 1); dz <= std::min(int64_t{radius}, z + 1); ++dz)
      for (auto dx = std::max(-int64_t{radius}, x - 1); dx <= std::min(int64_t{radius}, x + 1); ++dx)
      {
        if (radius <= 31)
        {
          auto &row = rows[static_cast<std::size_t>(dz + radius)];
          const auto bit = uint64_t{1} << (dx + radius);
          if (row & bit)
            continue;
          row |= bit;
        }
        else
        {
          const auto key = (uint64_t{static_cast<uint32_t>(dx)} << 32) |
                           static_cast<uint32_t>(dz);
          if (!wide->insert(key).second)
            continue;
        }
        visit(static_cast<int>(dx), static_cast<int>(dz));
        ++count;
      }
  }
  return count;
}
} // namespace cutum::visual_cache
