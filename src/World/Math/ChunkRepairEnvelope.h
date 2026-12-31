#pragma once
#include "World/Chunks/ChunkDimensions.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>

namespace cutum
{
struct RepairFocusEnvelope
{
  int radius;
  int diameter;
  int cells;
  size_t prefetch_columns;
};

inline std::optional<RepairFocusEnvelope> TryRepairFocusEnvelope(
    int effective_render_distance, glm::ivec3 focus)
{
  const int64_t radius = std::max<int64_t>(1, effective_render_distance) + 1;
  const int64_t diameter = radius * 2 + 1;
  // The existing scan uses a signed-int linear cell index. Test capacity
  // before multiplication; an unrepresentable request is never clamped.
  if (diameter > std::numeric_limits<int>::max() / diameter)
    return std::nullopt;
  const int64_t extent = std::max<int64_t>(4, radius);
  for (const int axis : {focus.x, focus.z})
    if (int64_t(axis) - extent < std::numeric_limits<int>::min() ||
        int64_t(axis) + extent > std::numeric_limits<int>::max())
      return std::nullopt;
  return RepairFocusEnvelope{
      static_cast<int>(radius), static_cast<int>(diameter),
      static_cast<int>(diameter * diameter),
      static_cast<size_t>((radius + 1) * (radius + 1))};
}

inline int RepairQueueAttemptCount(size_t queued, int budget)
{
  if (budget <= 0)
    return 0;
  return static_cast<int>(std::min(queued, static_cast<size_t>(budget)));
}

inline std::optional<int> RepairChunkAxisFromPosition(float position)
{
  const double block = std::floor(static_cast<double>(position));
  if (!std::isfinite(block) || block < std::numeric_limits<int>::min() ||
      block > std::numeric_limits<int>::max())
    return std::nullopt;
  return FloorDiv(static_cast<int>(block), CHUNK_SIZE);
}

// The whole fixed-size chunk must fit the signed block-coordinate domain.
inline std::optional<int> RepairChunkBlockOrigin(int chunk_axis)
{
  const int64_t first = int64_t(chunk_axis) * CHUNK_SIZE;
  const int64_t last = first + CHUNK_SIZE - 1;
  if (first < std::numeric_limits<int>::min() ||
      last > std::numeric_limits<int>::max())
    return std::nullopt;
  return static_cast<int>(first);
}

inline std::optional<glm::ivec3> RepairChunkBlockOrigin(glm::ivec3 coord)
{
  const auto x = RepairChunkBlockOrigin(coord.x);
  const auto y = RepairChunkBlockOrigin(coord.y);
  const auto z = RepairChunkBlockOrigin(coord.z);
  if (!x || !y || !z)
    return std::nullopt;
  return glm::ivec3(*x, *y, *z);
}

template<class Visitor>
void ForEachChunkRepairSlice(int first, int last, Visitor &&visit)
{
  for (int64_t cy = first; cy <= int64_t(last); ++cy)
    visit(static_cast<int>(cy));
}

inline int64_t ChunkRepairAxisDistance(int first,int second)
{
  const int64_t delta=int64_t(first)-second;
  return delta<0?-delta:delta;
}
inline int64_t ChunkRepairHorizontalDistance(glm::ivec2 first,glm::ivec2 second)
{
  return std::max(ChunkRepairAxisDistance(first.x,second.x),
                  ChunkRepairAxisDistance(first.y,second.y));
}

inline bool RepairSliceInPreferredBand(int slice, int preferred)
{
  return int64_t(slice) >= int64_t(preferred) - 2 &&
         int64_t(slice) <= int64_t(preferred) + 1;
}

inline auto RepairDependencyOrderKey(glm::ivec3 coord, glm::ivec3 focus,
                                     bool focus_valid)
{
  const int64_t horizontal = focus_valid
      ? ChunkRepairHorizontalDistance({coord.x, coord.z}, {focus.x, focus.z}) : 0;
  const int64_t vertical = focus_valid ? ChunkRepairAxisDistance(coord.y, focus.y) : 0;
  return std::tuple<int64_t, int64_t, int, int, int>{
      horizontal, vertical, coord.x, coord.y, coord.z};
}

inline int RepairDependencyEnqueueBudget(int max_schedule_per_frame)
{
  return std::clamp(max_schedule_per_frame, 2, 8) * 2;
}

// Expand toward the world bound in wide arithmetic. The bound and the
// expansion direction guarantee the result is representable before narrowing.
inline int RepairBlockBandLower(int boundary,int padding,int world_min)
{
  return int(std::max<int64_t>(world_min,int64_t(boundary)-std::max(0,padding)));
}
inline int RepairBlockBandUpper(int boundary,int padding,int world_max)
{
  return int(std::min<int64_t>(world_max,int64_t(boundary)+std::max(0,padding)));
}

// Chunk keys use signed int components. Widen before adding: an out-of-domain
// neighbor has no representable key and must never wrap onto another chunk.
inline std::optional<glm::ivec3> OffsetChunkForRepair(glm::ivec3 coord,
                                                       glm::ivec3 offset)
{
  const int64_t x=int64_t(coord.x)+offset.x;
  const int64_t y=int64_t(coord.y)+offset.y;
  const int64_t z=int64_t(coord.z)+offset.z;
  constexpr auto low=std::numeric_limits<int>::min();
  constexpr auto high=std::numeric_limits<int>::max();
  if(x<low||x>high||y<low||y>high||z<low||z>high)return std::nullopt;
  return glm::ivec3(int(x),int(y),int(z));
}

inline std::optional<glm::ivec3> MeshRepairNeighborOffset(glm::ivec3 dependent,
                                                           glm::ivec3 changed)
{
  const int64_t x=int64_t(changed.x)-dependent.x;
  const int64_t y=int64_t(changed.y)-dependent.y;
  const int64_t z=int64_t(changed.z)-dependent.z;
  if(x<-1||x>1||y<-1||y>1||z<-1||z>1||(x==0&&y==0&&z==0))return std::nullopt;
  return glm::ivec3(int(x),int(y),int(z));
}

template<class Visitor>
void ForEachHorizontalRepairColumn(glm::ivec3 center,bool include_neighbors,
                                  Visitor &&visit)
{
  const int radius=include_neighbors?1:0;
  for(int dx=-radius;dx<=radius;++dx)
    for(int dz=-radius;dz<=radius;++dz)
      if(const auto coord=OffsetChunkForRepair({center.x,0,center.z},{dx,0,dz}))
        visit(*coord);
}

template<class Visitor>
void ForEachSeamedRepairSlice(glm::ivec3 center,int min_y,int max_y,
                             bool include_neighbors,Visitor &&visit)
{
  if(min_y>max_y)return;
  const int first=FloorDiv(min_y,CHUNK_SIZE),last=FloorDiv(max_y,CHUNK_SIZE);
  ForEachHorizontalRepairColumn(center,include_neighbors,[&](glm::ivec3 ground)
  {
    for(int64_t cy=first;cy<=last;++cy)
      visit(glm::ivec3(ground.x,int(cy),ground.z));
  });
}
}
