#ifndef CORE_MEMORY_PROCESS_MEMORY_SAMPLER_H
#define CORE_MEMORY_PROCESS_MEMORY_SAMPLER_H

#include <cstdint>

namespace cutum
{

struct ProcessMemorySample
{
  double WorkingSetMb{0.0};
  double PrivateMb{0.0};
  bool Observed{false};
};

/// Cross-platform process memory sampler with a lock-free cached reading so
/// streaming and diagnostics share low-rate OS queries without coupling World
/// to App diagnostics.
class UProcessMemorySampler
{
public:
  /// Query the OS immediately without modifying the cached sample.
  static ProcessMemorySample SampleNow() noexcept;

  /// Query the OS immediately and publish the reading to the shared cache.
  static ProcessMemorySample SampleAndRecordNow() noexcept;

  /// Sample the OS at most once every `minIntervalFrames` frames (or when no
  /// valid reading has been cached yet) and return the latest cached sample.
  static ProcessMemorySample SampleIfDue(uint64_t frameIndex,
                                         uint64_t minIntervalFrames = 30) noexcept;

  static double GetLastPrivateMb() noexcept;
  static double GetLastRssMb() noexcept;

  /// Clear cached readings for isolated unit tests.
  static void ResetForTest() noexcept;
};

} // namespace cutum

#endif
