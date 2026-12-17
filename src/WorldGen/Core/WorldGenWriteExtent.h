#pragma once

#include "World/Chunks/ChunkDimensions.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>

namespace cutum
{

// Inclusive offsets covering the affected terrain columns. Writes proven to
// stay in the source chunk are covered by the origin, including terrain.
struct WorldGenWriteExtent
{
  int64_t min_x{0}, max_x{0}, min_z{0}, max_z{0};

  void Include(const WorldGenWriteExtent &other)
  {
    min_x = std::min(min_x, other.min_x);
    max_x = std::max(max_x, other.max_x);
    min_z = std::min(min_z, other.min_z);
    max_z = std::max(max_z, other.max_z);
  }

  void IncludeRadius(int64_t x, int64_t z)
  {
    Include({-x, x, -z, z});
  }

  std::optional<uint64_t> CheckedMaxSampleColumns() const noexcept
  {
    if (!ContainsOrigin())
      return std::nullopt;
    const auto span = [](int64_t lo, int64_t hi) {
      // The unsigned difference is the exact nonnegative signed-axis distance,
      // including INT64_MIN..MAX. Round without an overflowing +size-1.
      return uint64_t{1} + CeilChunks(uint64_t(hi) - uint64_t(lo));
    };
    return CheckedArea(span(min_x,max_x),span(min_z,max_z));
  }

  std::optional<uint64_t> CheckedAlignedChunkColumns() const noexcept
  {
    if (!ContainsOrigin())
      return std::nullopt;
    // The source samples occupy offsets [0, CHUNK_SIZE - 1].
    const auto span = [](int64_t lo, int64_t hi) {
      return uint64_t{1} + CeilChunks(uint64_t(hi)) +
             CeilChunks(uint64_t{0} - uint64_t(lo));
    };
    return CheckedArea(span(min_x,max_x),span(min_z,max_z));
  }

  uint64_t MaxSampleColumns() const
  {
    const auto count=CheckedMaxSampleColumns();
    if(!count)throw std::overflow_error("Unsupported worldgen sample footprint");
    return *count;
  }
  uint64_t AlignedChunkColumns() const
  {
    const auto count=CheckedAlignedChunkColumns();
    if(!count)throw std::overflow_error("Unsupported worldgen aligned footprint");
    return *count;
  }

private:
  bool ContainsOrigin() const noexcept
  {return min_x<=0&&max_x>=0&&min_z<=0&&max_z>=0;}
  static uint64_t CeilChunks(uint64_t distance) noexcept
  {return distance/CHUNK_SIZE+uint64_t(distance%CHUNK_SIZE!=0);}
  static std::optional<uint64_t> CheckedArea(uint64_t width,uint64_t height) noexcept
  {
    if(width>(std::numeric_limits<uint64_t>::max)()/height)return std::nullopt;
    return width*height;
  }
};

struct WorldGenWriteExtents
{
  WorldGenWriteExtent synchronous_sample;
  WorldGenWriteExtent worker_sample;
};

} // namespace cutum
