#pragma once

#include "World/Lighting/GpuLightTransport.h"
#include <cstddef>
#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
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

namespace dense_sky
{
struct Scalar
{
  static constexpr size_t lanes = 1;
  static uint8_t Zero() { return 0; }
  static uint8_t Load(const uint8_t *p) { return *p; }
  static void Store(uint8_t *p, uint8_t v) { *p = v; }
  static uint8_t Left(uint8_t) { return 0; }
  static uint8_t Right(uint8_t) { return 0; }
  static uint8_t Max(uint8_t a, uint8_t b) { return a > b ? a : b; }
  static uint8_t Attenuate(uint8_t light, uint8_t material)
  {
    return material && light > material ? static_cast<uint8_t>(light - material) : 0;
  }
  static uint8_t Changed(uint8_t changes, uint8_t a, uint8_t b)
  { return changes || a != b; }
  static bool Any(uint8_t value) { return value != 0; }
  static uint8_t Invalid(uint8_t invalid, uint8_t seed, uint8_t material)
  { return invalid || seed > 15 || material > 2; }
};

#if defined(_M_X64) || defined(__x86_64__)
struct Native
{
  using V = __m128i;
  static constexpr size_t lanes = 16;
  static V Zero() { return _mm_setzero_si128(); }
  static V Load(const uint8_t *p) { return _mm_loadu_si128(reinterpret_cast<const V *>(p)); }
  static void Store(uint8_t *p, V v) { _mm_storeu_si128(reinterpret_cast<V *>(p), v); }
  static V Left(V v) { return _mm_slli_si128(v, 1); }
  static V Right(V v) { return _mm_srli_si128(v, 1); }
  static V Max(V a, V b) { return _mm_max_epu8(a, b); }
  static V Attenuate(V light, V material)
  {
    const auto cost = _mm_or_si128(material, _mm_cmpeq_epi8(material, Zero()));
    return _mm_subs_epu8(light, cost);
  }
  static V Changed(V changes, V a, V b) { return _mm_or_si128(changes, _mm_xor_si128(a, b)); }
  static bool Any(V value) { return _mm_movemask_epi8(_mm_cmpeq_epi8(value, Zero())) != 0xffff; }
  static V Invalid(V invalid, V seed, V material)
  {
    invalid = _mm_or_si128(invalid, _mm_subs_epu8(seed, _mm_set1_epi8(15)));
    return _mm_or_si128(invalid, _mm_subs_epu8(material, _mm_set1_epi8(2)));
  }
};
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
struct Native
{
  using V = uint8x16_t;
  static constexpr size_t lanes = 16;
  static V Zero() { return vdupq_n_u8(0); }
  static V Load(const uint8_t *p) { return vld1q_u8(p); }
  static void Store(uint8_t *p, V v) { vst1q_u8(p, v); }
  static V Left(V v) { return vextq_u8(Zero(), v, 15); }
  static V Right(V v) { return vextq_u8(v, Zero(), 1); }
  static V Max(V a, V b) { return vmaxq_u8(a, b); }
  static V Attenuate(V light, V material)
  {
    const auto cost = vorrq_u8(material, vceqq_u8(material, Zero()));
    return vqsubq_u8(light, cost);
  }
  static V Changed(V changes, V a, V b) { return vorrq_u8(changes, veorq_u8(a, b)); }
  static bool Any(V value)
  {
    const auto bits = vreinterpretq_u64_u8(value);
    return (vgetq_lane_u64(bits, 0) | vgetq_lane_u64(bits, 1)) != 0;
  }
  static V Invalid(V invalid, V seed, V material)
  {
    invalid = vorrq_u8(invalid, vcgtq_u8(seed, vdupq_n_u8(15)));
    return vorrq_u8(invalid, vcgtq_u8(material, vdupq_n_u8(2)));
  }
};
#else
using Native = Scalar;
#endif

// Exact sky-only Jacobi propagation for the X-major dense scratch domain.
// Every edge loses at least one of the 15 levels. Retaining the previous
// maximum is equivalent to reintroducing the original seeds each pass.
template <class Rows>
bool Propagate(const LightTransportInput &input, std::vector<uint8_t> &output)
{
  constexpr size_t lanes = Rows::lanes;
  constexpr size_t max_cells = 1u << 20;
  const size_t width = input.width, height = input.height, depth = input.depth;
  if (!width || width % 16 || !height || !depth || width > max_cells / height)
    return false;
  const size_t plane = width * height;
  if (plane > max_cells / depth || input.seeds.size() != plane * depth ||
      input.transmission.size() != input.seeds.size())
    return false;
  auto invalid = Rows::Zero();
  for (size_t i = 0; i < input.seeds.size(); i += lanes)
    invalid = Rows::Invalid(invalid, Rows::Load(input.seeds.data() + i),
                            Rows::Load(input.transmission.data() + i));
  if (Rows::Any(invalid))
    return false; // Any emitter requires the full two-channel calculation.

  auto current = input.seeds;
  std::vector<uint8_t> next(current.size());
  for (int pass = 0; pass < 15; ++pass)
  {
    auto changes = Rows::Zero();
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
          const auto old = Rows::Load(p + x);
          const auto left = x ? Rows::Load(p + x - 1) : Rows::Left(old);
          const auto right = x + lanes < width ? Rows::Load(p + x + 1) : Rows::Right(old);
          const auto yz = Rows::Max(
              Rows::Max(Rows::Load(below + x), Rows::Load(above + x)),
              Rows::Max(Rows::Load(back + x), Rows::Load(front + x)));
          const auto neighbors = Rows::Max(yz, Rows::Max(left, right));
          const auto material = Rows::Load(input.transmission.data() + row + x);
          // Opaque cells keep their seed and admit no light. Air costs
          // one level and liquid costs two.
          const auto value = Rows::Max(old, Rows::Attenuate(neighbors, material));
          changes = Rows::Changed(changes, value, old);
          Rows::Store(next.data() + row + x, value);
        }
      }
    current.swap(next);
    if (!Rows::Any(changes))
      break;
  }
  output.swap(current);
  return true;
}
} // namespace dense_sky

inline bool TryDenseSkyRows(const LightTransportInput &input, std::vector<uint8_t> &output)
{
  return dense_sky::Propagate<dense_sky::Native>(input, output);
}
} // namespace cutum
