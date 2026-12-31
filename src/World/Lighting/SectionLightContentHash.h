#pragma once
#include "World/Lighting/SectionLightVolume.h"
#include "World/Math/BlockTypes.h"

namespace cutum
{
// Persisted FNV-1a byte order is low byte then high byte. Independent lanes
// let the CPU overlap multiplies while preserving each section's order.
template <size_t N>
inline std::array<uint64_t, N> HashSectionGeometryLanes(
    const std::array<const std::array<BlockId, CHUNK_VOLUME> *, N> &sections)
{
  std::array<uint64_t, N> sums;
  sums.fill(14695981039346656037ull);
  for (size_t i = 0; i < CHUNK_VOLUME; ++i)
    for (int shift : {0, 8})
      for (size_t j = 0; j < N; ++j)
      {
        const auto byte = static_cast<uint8_t>((*sections[j])[i] >> shift);
        sums[j] = (sums[j] ^ byte) * 1099511628211ull;
      }
  return sums;
}

inline uint64_t
HashSectionGeometryBytes(const std::array<BlockId, CHUNK_VOLUME> *data)
{
  static_assert(BLOCK_AIR == 0);
  static constexpr std::array<BlockId, CHUNK_VOLUME> empty{};
  return HashSectionGeometryLanes<1>({data ? data : &empty})[0];
}

inline uint64_t
SectionGeometryContentHash(const std::array<BlockId, CHUNK_VOLUME> *data)
{
  static const uint64_t air = HashSectionGeometryBytes(nullptr);
  return data ? HashSectionGeometryBytes(data) : air;
}
inline uint64_t SectionLightDomainHash(const SectionLightVolume &volume,
                                       int domain)
{
  const uint8_t mask = domain == 0 ? 0x0f : 0xf0;
  uint64_t hash = 14695981039346656037ull;
  for (const uint8_t cell : volume.cells)
  {
    hash ^= cell & mask;
    hash *= 1099511628211ull;
  }
  return hash;
}
} // namespace cutum
