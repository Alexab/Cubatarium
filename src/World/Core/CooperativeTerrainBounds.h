#pragma once

#include "WorldGen/Core/WorldGenWriteExtent.h"
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>

namespace cutum
{

struct TerrainColumnRectangle
{
  int64_t min_x{0}, max_x{-1}, min_z{0}, max_z{-1};

  static TerrainColumnRectangle FromBlocks(int64_t min_x, int64_t max_x,
                                           int64_t min_z, int64_t max_z)
  {
    const auto chunk = [](int64_t p) {
      return p / CHUNK_SIZE - (p % CHUNK_SIZE < 0 ? 1 : 0);
    };
    return {chunk(min_x), chunk(max_x), chunk(min_z), chunk(max_z)};
  }

  bool Contains(int64_t x, int64_t z) const
  {
    return x >= min_x && x <= max_x && z >= min_z && z <= max_z;
  }

  std::optional<uint64_t> CheckedCount() const noexcept
  {
    if (min_x > max_x || min_z > max_z)
      return 0;
    // Unsigned subtraction represents the nonnegative signed-axis distance
    // without first overflowing int64. A full2^64 axis is unrepresentable.
    const auto x=uint64_t(max_x)-uint64_t(min_x),z=uint64_t(max_z)-uint64_t(min_z);
    if(x==UINT64_MAX || z==UINT64_MAX)return std::nullopt;
    const auto width=x+1,height=z+1;
    if(width>UINT64_MAX/height)return std::nullopt;
    return width*height;
  }

  uint64_t Count() const
  {
    const auto count=CheckedCount();
    if(!count)throw std::overflow_error("Cooperative terrain rectangle cardinality overflow");
    return *count;
  }

  static std::optional<int64_t> CheckedAdd(int64_t a,int64_t b) noexcept
  {
    if((b>0 && a>INT64_MAX-b) || (b<0 && a<INT64_MIN-b))return std::nullopt;
    return a+b;
  }

  static std::optional<int64_t> CheckedChunkOrigin(int64_t column) noexcept
  {
    if(column>INT64_MAX/CHUNK_SIZE || column<INT64_MIN/CHUNK_SIZE)return std::nullopt;
    return column*CHUNK_SIZE;
  }

  // Corresponds to direct samples or whole aligned worker chunks. The real
  // terrain writer uses int block positions; extents outside that addressable
  // domain cannot supply a qualified input bound.
  static std::optional<TerrainColumnRectangle> ExpandedBlocks(
      int64_t x0,int64_t x1,int64_t z0,int64_t z1,
      const WorldGenWriteExtent &extent,bool aligned) noexcept
  {
    const int64_t minimum=(std::numeric_limits<int>::min)(),maximum=(std::numeric_limits<int>::max)();
    if(x0>x1 || z0>z1 || extent.min_x>0 || extent.max_x<0 || extent.min_z>0 || extent.max_z<0 ||
       extent.min_x<minimum || extent.min_z<minimum || extent.max_x>maximum || extent.max_z>maximum)return std::nullopt;
    if(aligned)
    {
      const auto chunks=FromBlocks(x0,x1,z0,z1);
      const auto ax=CheckedChunkOrigin(chunks.min_x),bx=CheckedChunkOrigin(chunks.max_x),
                 az=CheckedChunkOrigin(chunks.min_z),bz=CheckedChunkOrigin(chunks.max_z);
      if(!ax || !bx || !az || !bz)return std::nullopt;
      const auto ex=CheckedAdd(*bx,CHUNK_SIZE-1),ez=CheckedAdd(*bz,CHUNK_SIZE-1);
      if(!ex || !ez)return std::nullopt;
      x0=*ax;x1=*ex;z0=*az;z1=*ez;
    }
    const auto ax=CheckedAdd(x0,extent.min_x),bx=CheckedAdd(x1,extent.max_x),
               az=CheckedAdd(z0,extent.min_z),bz=CheckedAdd(z1,extent.max_z);
    if(!ax || !bx || !az || !bz || *ax<minimum || *bx>maximum || *az<minimum || *bz>maximum)return std::nullopt;
    return FromBlocks(*ax,*bx,*az,*bz);
  }

  TerrainColumnRectangle Intersect(const TerrainColumnRectangle &other) const
  {
    return {std::max(min_x, other.min_x), std::min(max_x, other.max_x),
            std::max(min_z, other.min_z), std::min(max_z, other.max_z)};
  }
};

struct CooperativeTerrainBounds
{
  // The legacy scan has no spatial restriction. Each enumerated candidate
  // can supply at most one XZ, even when several files use the same XZ.
  size_t legacy_file_candidates{0};
  TerrainColumnRectangle spatial_disk;
  bool spatial_known{true};
  std::optional<TerrainColumnRectangle> synchronous;
  std::optional<TerrainColumnRectangle> worker;

  std::optional<uint64_t> CombinedUpper(bool parallel_generation) const noexcept;
};

} // namespace cutum
