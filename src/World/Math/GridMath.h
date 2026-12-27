#ifndef GRIDMATH_H
#define GRIDMATH_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <glm/glm.hpp>

namespace cutum
{

struct IVec2Hash
{
  std::size_t operator()(const glm::ivec2 &v) const noexcept
  {
    uint64_t h = (static_cast<uint64_t>(static_cast<uint32_t>(v.x)) << 32) |
                 static_cast<uint64_t>(static_cast<uint32_t>(v.y));
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return static_cast<std::size_t>(h);
  }
};

struct IVec3Hash
{
  std::size_t operator()(const glm::ivec3 &v) const noexcept
  {
    uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(v.x)) *
                     0x9e3779b185ebca87ULL ^
                 static_cast<uint64_t>(static_cast<uint32_t>(v.y)) *
                     0xc2b2ae3d27d4eb4fULL ^
                 static_cast<uint64_t>(static_cast<uint32_t>(v.z)) *
                     0x165667b19e3779f9ULL;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return static_cast<std::size_t>(h);
  }
};

/// Sentinel for APIs that optionally target a vertical chunk slice. Valid
/// chunk coordinates may be negative, so -1 cannot safely mean "unspecified".
inline constexpr int kNoChunkSlice = std::numeric_limits<int>::min();
inline constexpr int kWholeColumnChunkSlice = kNoChunkSlice + 1;

int FloorDiv(int a, int b);
int PositiveMod(int a, int b);

glm::vec3 BlockCenter(const glm::ivec3 &blockPos);
/// Geometric center of a unit block cell (for rendering billboards/sprites).
inline glm::vec3 BlockVisualCenter(const glm::ivec3 &blockPos)
{
  return BlockCenter(blockPos) + glm::vec3(0.5f);
}
/// World Y of the top face of a 1×1 block whose center is at integer `blockY`.
inline float BlockTopY(int blockY) { return static_cast<float>(blockY) + 0.5f; }
/// Initial upward speed for a Jump that reaches `heightBlocks` under constant
/// gravity magnitude.
inline float JumpSpeedFromHeight(float heightBlocks,
                                 float gravityMagnitude = 20.0f)
{
  const float h = heightBlocks > 0.0f ? heightBlocks : 0.0f;
  return std::sqrt(2.0f * gravityMagnitude * h);
}
glm::ivec3 WorldPosToBlock(const glm::vec3 &worldPos);
/// Block grid index for a horizontal world coordinate (matches WorldPosToBlock
/// x/z).
inline int WorldCoordToBlockIndex(float coord)
{
  return static_cast<int>(std::floor(coord + 0.5f));
}

extern const glm::ivec3 NEIGHBOR_OFFSETS[6];

} // namespace cutum

#endif
