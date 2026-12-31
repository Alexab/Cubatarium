#pragma once
#include <algorithm>
#include <cstdint>

namespace cutum
{
// One streaming invocation. A deadline may remove a suffix of rounds.
// The mesh and lighting queues can change between any two callbacks.
struct ColumnStreamingDriver
{
  static constexpr int CooperativeApply = 48;
  static constexpr int TickApply = 20;
  static constexpr int EntryPasses = 2;

  static constexpr int BaseApply(int pending, int inflight)
  {
    return int(std::clamp<int64_t>(4 + (int64_t(pending) + inflight) / 4, 4, 16));
  }
  static constexpr bool HasGpuWork(uint64_t applying, uint64_t queued)
  {
    return applying != 0 || queued != 0;
  }
  static constexpr int Rounds(int requested) { return std::max(1, requested); }

  struct Work
  {
    uint64_t rounds{}, mesh_ticks{}, light_drains{}, light_attempts{};
  };
  // Optional paired FOV pass runs outside the warmup loop. Moving can
  // raise a low apply request to three. Products fit for signed int inputs.
  static constexpr Work Upper(int iterations, bool fov, int apply)
  {
    const uint64_t n = Rounds(iterations);
    const uint64_t extra = fov ? EntryPasses : 0;
    return {n, n, n + extra, n * TickApply + extra * std::max(3, apply)};
  }

  template<class Deadline, class Prepare, class Async, class Mesh>
  static int Run(int requested, Deadline expired, Prepare prepare, Async async, Mesh mesh)
  {
    const int count = Rounds(requested);
    for (int i = 0; i < count; ++i)
    {
      if (i && expired()) return i;
      prepare();
      async();
      mesh();
    }
    return count;
  }
};
}
