#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace cutum::flight_timing
{
// Only the flight runner opts into phase clocks. TickBlockPhysics and the
// desktop frame callback execute on the same thread. No per-frame file I/O.
struct BlockPhases
{
  double blocks{}, fluids{}, relight{}, visual{};
  size_t edits{}, columns{}, reused{};
};

inline thread_local BlockPhases *Active = nullptr;

struct Scope
{
  BlockPhases phases;
  BlockPhases *previous{Active};
  explicit Scope(bool enabled)
  {
    if (enabled)
      Active = &phases;
  }
  Scope(const Scope &) = delete;
  ~Scope() { Active = previous; }
};

inline double Milliseconds(std::chrono::steady_clock::duration elapsed)
{
  return std::chrono::duration<double, std::milli>(elapsed).count();
}
} // namespace cutum::flight_timing
