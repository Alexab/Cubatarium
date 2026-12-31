#pragma once

#include <cmath>
#include <cstdint>

namespace cutum
{

// Keep viscosity phases on consecutive simulation ticks, independent of
// presentation FPS. Retain the fraction but never run a burst after a stall.
struct FluidStepClock
{
  static constexpr double Interval = 1.0 / 20.0;
  double remainder{0.0};
  uint64_t tick{0};

  bool Advance(double frame_seconds)
  {
    // Explicit simulation stepping without a window supplies no wall clock.
    if (frame_seconds > 0.0 && std::isfinite(frame_seconds))
    {
      remainder += frame_seconds;
      if (remainder + 1e-10 < Interval)
        return false;
      remainder = std::fmod(remainder + 1e-10, Interval) - 1e-10;
      if (remainder < 0.0)
        remainder = 0.0;
    }
    ++tick;
    return true;
  }
};

} // namespace cutum
