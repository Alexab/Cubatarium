#pragma once
#include <cstdint>

#include <algorithm>
#include <cmath>
#include <limits>

namespace cutum
{

/// Era38 A0: lower score = sooner (mirrors AdmitFocusVisibleMissing sort key).
inline float NearFovWorkScore(int64_t horiz, float view_dot)
{
  return static_cast<float>(horiz) - 1.5f * std::max(0.0f, view_dot);
}

/// Era38 A1: reserve ownership slots for near ring (horiz<=2) before rim.
inline int SoftDeferEmptyNearReserveSlots(int cap)
{
  return std::min(6, std::max(1, cap / 2));
}

/// Era38 A1/A3: FirstMesh ColumnFlow priority rises as horiz falls.
inline int ColumnFlowFirstMeshPriority(int base, int64_t horiz, int focus_r)
{
  const int64_t boosted=int64_t(base)+std::max<int64_t>(0,int64_t(focus_r)-horiz);
  return static_cast<int>(std::clamp<int64_t>(boosted,
      std::numeric_limits<int>::min(),std::numeric_limits<int>::max()));
}

/// Era38 A2: starve hinterland Unlit / rear slots while near SoftDefer empty
/// or pending light debt.
inline bool StarveHinterlandUnlit(int softdefer_empty_near, int pending_focus)
{
  return softdefer_empty_near > 0 || pending_focus > 15;
}

/// Era38 A3: RelightThenMesh must stay ≤99 under miss so FirstMesh wins.
inline int ColumnFlowRelightPriorityUnderMiss(int base_prio, int64_t horiz,
                                              int focus_r, bool miss)
{
  const int boosted=ColumnFlowFirstMeshPriority(base_prio,horiz,focus_r);
  if (miss)
  {
    return std::min(boosted, 99);
  }
  return boosted;
}

} // namespace cutum
