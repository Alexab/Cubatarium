// CPU-only oracle for the dense sky transport used by synchronous physics.
#include "World/Lighting/DenseSkyRows.h"
#include <iostream>
#include <random>
#include <vector>

namespace
{
using namespace cutum;
using Bytes = std::vector<uint8_t>;

// Propagate from individual seeds using a work queue rather than row sweeps.
Bytes Flood(const LightTransportInput &input)
{
  Bytes result = input.seeds;
  std::vector<size_t> queue;
  for (size_t i = 0; i < result.size(); ++i)
    if (result[i] > 1) queue.push_back(i);
  const size_t width = input.width, height = input.height;
  const size_t plane = width * height;
  for (size_t cursor = 0; cursor < queue.size(); ++cursor)
  {
    const size_t i = queue[cursor];
    const auto visit = [&](size_t target) {
      const auto cost = input.transmission[target];
      if (cost && result[i] > result[target] + cost)
      {
        result[target] = static_cast<uint8_t>(result[i] - cost);
        if (result[target] > 1) queue.push_back(target);
      }
    };
    if (i % width) visit(i - 1);
    if (i % width + 1 < width) visit(i + 1);
    if (i % plane >= width) visit(i - width);
    if (i % plane + width < plane) visit(i + width);
    if (i >= plane) visit(i - plane);
    if (i + plane < result.size()) visit(i + plane);
  }
  return result;
}

bool Compare(const LightTransportInput &input)
{
  const auto expected = Flood(input);
  Bytes portable{42}, native{42};
  return dense_sky::Propagate<dense_sky::Scalar>(input, portable) &&
         TryDenseSkyRows(input, native) && portable == expected && native == expected;
}

bool Rejected(const LightTransportInput &input)
{
  Bytes output{42};
  return !dense_sky::Propagate<dense_sky::Scalar>(input, output) && output == Bytes{42} &&
         !TryDenseSkyRows(input, output) && output == Bytes{42};
}
} // namespace

int main()
{
  using namespace cutum;
  std::mt19937 rng(20261219);
  int cases = 0;
  for (uint32_t width : {16u, 32u, 48u, 80u})
    for (uint32_t height : {1u, 2u, 7u, 16u})
      for (uint32_t depth : {1u, 3u, 16u})
      {
        const size_t n = width * height * depth;
        LightTransportInput input{width, height, depth, Bytes(n), Bytes(n, 1)};
        for (size_t seed : {size_t(0), size_t(15), size_t(16) % n, n - 1})
        {
          input.seeds[seed] = 15;
          if (!Compare(input)) return 1;
          input.seeds[seed] = 0;
          ++cases;
        }
        for (int repeat = 0; repeat < 6; ++repeat)
        {
          for (size_t i = 0; i < n; ++i)
          {
            input.seeds[i] = rng() % 9 == 0 ? static_cast<uint8_t>(rng() & 15) : 0;
            input.transmission[i] = static_cast<uint8_t>(rng() % 3);
          }
          if (!Compare(input)) return 2;
          ++cases;
        }
      }
  // A single bright cell initially contracts the work area to a few
  // rows. It must spread out again, including against both sweep axes
  // and across the first and last lanes of neighboring vectors.
  static constexpr uint32_t width = 48, height = 35, depth = 37;
  constexpr size_t cells = width * height * depth;
  LightTransportInput wave{width, height, depth, Bytes(cells), Bytes(cells, 1)};
  const auto index = [](size_t x, size_t y, size_t z) {
    return x + width * (y + height * z);
  };
  for (const size_t x : {0, 15, 16, 31, 32, 47})
    for (const size_t y : {0, 17, 34})
      for (const size_t z : {0, 18, 36})
      {
        const auto origin = index(x, y, z);
        wave.seeds[origin] = 15;
        if (!Compare(wave)) return 6;
        wave.seeds[origin] = 0;
        ++cases;
      }

  // Two disjoint openings at different heights through a solid wall.
  // A liquid strip attenuates only the lower path.
  for (size_t z = 0; z < depth; ++z)
    for (size_t y = 0; y < height; ++y)
      wave.transmission[index(16, y, z)] = (z == 18 && (y == 5 || y == 29)) ? 1 : 0;
  for (size_t x = 17; x < 22; ++x)
    wave.transmission[index(x, 5, 18)] = 2;
  wave.seeds[index(13, 5, 18)] = 15;
  wave.seeds[index(21, 29, 18)] = 12;
  if (!Compare(wave)) return 7;
  ++cases;

  LightTransportInput data{16, 1, 1, Bytes(16), Bytes(16, 1)};
  for (size_t lane = 0; lane < 16; ++lane)
  {
    data.seeds[lane] = 16;
    if (!Rejected(data)) return 3;
    data.seeds[lane] = 0;
    data.transmission[lane] = 3;
    if (!Rejected(data)) return 4;
    data.transmission[lane] = 1;
  }
  data.transmission.pop_back();
  if (!Rejected(data) || !Rejected({}) || !Rejected({15, 1, 1, Bytes(15), Bytes(15)}) ||
      !Rejected({16, 1, 2, Bytes(16), Bytes(16)}) ||
      !Rejected({0xfffffff0u, 0xffffffffu, 256, {}, {}})) return 5;
  std::cout << "dense sky rows: " << cases << " byte comparisons, 37 refusals, lanes="
            << dense_sky::Native::lanes << '\n';
  return 0;
}
