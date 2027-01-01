#pragma once

#include <cstdint>
#include <string_view>

namespace cutum
{

/// Deterministic 64-bit FNV-1a hash — identical across 32-bit Android
/// (armeabi-v7a) and 64-bit Desktop/ARM64 builds (never depends on std::hash or
/// size_t width).
inline uint64_t Fnv1a64(std::string_view data,
                        uint64_t seed = 14695981039346656037ULL) noexcept
{
  uint64_t hash = seed;
  for (const unsigned char ch : data)
  {
    hash ^= static_cast<uint64_t>(ch);
    hash *= 1099511628211ULL;
  }
  return hash;
}

} // namespace cutum
