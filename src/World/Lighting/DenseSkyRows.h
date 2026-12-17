#pragma once

#include "World/Lighting/GpuLightTransport.h"
#include <cstddef>
#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif

namespace cutum
{
// Only the synchronous physics edit call opts in. Workers and manual
// player edits continue to use their selected lighting pipeline.
class ScopedPhysicsLight
{
public:
  ScopedPhysicsLight() { active = true; }
  ~ScopedPhysicsLight() { active = previous; }
  ScopedPhysicsLight(const ScopedPhysicsLight &) = delete;
  ScopedPhysicsLight &operator=(const ScopedPhysicsLight &) = delete;
  static bool Active() { return active; }

private:
  static inline thread_local bool active = false;
  bool previous{active};
};

// Exact sky-only Jacobi propagation for the X-major dense scratch domain.
// Every edge loses at least one of the 15 levels. Retaining the previous
// maximum is equivalent to reintroducing the original seeds each pass.
inline bool TryDenseSkyRows(const LightTransportInput &input, std::vector<uint8_t> &output)
{
#if defined(_M_X64) || defined(__x86_64__)
  constexpr size_t lanes = 16;
  const size_t width = input.width, height = input.height, depth = input.depth;
  const size_t plane = width * height;
  if (!width || width % lanes || !height || !depth || plane > (1u << 20) ||
      plane * depth > (1u << 20) || input.seeds.size() != plane * depth ||
      input.transmission.size() != input.seeds.size())
    return false;

  const auto load = [](const uint8_t *p)
  { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p)); };
  const auto zero = _mm_setzero_si128();
  auto invalid = zero;
  for (size_t i = 0; i < input.seeds.size(); i += lanes)
  {
    invalid = _mm_or_si128(invalid, _mm_subs_epu8(load(input.seeds.data() + i), _mm_set1_epi8(15)));
    invalid = _mm_or_si128(invalid, _mm_subs_epu8(load(input.transmission.data() + i), _mm_set1_epi8(2)));
  }
  if (_mm_movemask_epi8(_mm_cmpeq_epi8(invalid, zero)) != 0xffff)
    return false; // Any emitter requires the full two-channel calculation.

  auto current = input.seeds;
  std::vector<uint8_t> next(current.size());
  for (int pass = 0; pass < 15; ++pass)
  {
    auto changes = zero;
    for (size_t z = 0; z < depth; ++z)
      for (size_t y = 0; y < height; ++y)
      {
        const size_t row = z * plane + y * width;
        const auto *p = current.data() + row;
        // A missing neighbor cannot brighten the cell. Reusing the cell
        // itself here also keeps every load inside the current volume.
        const auto *below = y ? p - width : p;
        const auto *above = y + 1 < height ? p + width : p;
        const auto *back = z ? p - plane : p;
        const auto *front = z + 1 < depth ? p + plane : p;
        for (size_t x = 0; x < width; x += lanes)
        {
          const auto old = load(p + x);
          const auto left = x ? load(p + x - 1) : _mm_slli_si128(old, 1);
          const auto right = x + lanes < width ? load(p + x + 1) : _mm_srli_si128(old, 1);
          const auto yz = _mm_max_epu8(_mm_max_epu8(load(below + x), load(above + x)),
                                       _mm_max_epu8(load(back + x), load(front + x)));
          const auto neighbors = _mm_max_epu8(yz, _mm_max_epu8(left, right));
          const auto material = load(input.transmission.data() + row + x);
          // Opaque cells keep their seed and admit no light. Air costs
          // one level and liquid costs two.
          const auto cost = _mm_or_si128(material, _mm_cmpeq_epi8(material, zero));
          const auto value = _mm_max_epu8(old, _mm_subs_epu8(neighbors, cost));
          changes = _mm_or_si128(changes, _mm_xor_si128(value, old));
          _mm_storeu_si128(reinterpret_cast<__m128i *>(next.data() + row + x), value);
        }
      }
    current.swap(next);
    if (_mm_movemask_epi8(_mm_cmpeq_epi8(changes, zero)) == 0xffff)
      break;
  }
  output.swap(current);
  return true;
#else
  (void)input;
  (void)output;
  return false;
#endif
}
} // namespace cutum
