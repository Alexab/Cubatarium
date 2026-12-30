#pragma once

#include <chrono>

namespace cutum
{

class UWorld;
class UWorldStreaming;

/// Samples streaming pressure, focus/miss probes, visibility/unfinished debt,
/// dark-face census, and ring-readiness budgets on behalf of UWorldStreaming.
class UStreamingPressureSampler
{
public:
  static void Refresh(UWorldStreaming &streaming, UWorld &world,
                      std::chrono::high_resolution_clock::time_point stream_t0,
                      double stream_budget_ms);
};

} // namespace cutum
