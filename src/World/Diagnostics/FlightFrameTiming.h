#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace cutum::flight_timing
{
// Only the flight runner opts into phase clocks. TickBlockPhysics and the
// desktop frame callback execute on the same thread. No per-frame file I/O.
inline constexpr std::array<const char *, 6> LightOriginNames{
    "near_geometry", "near_level", "ring_geometry", "ring_level", "far_geometry", "far_level"};

struct LightOrigin
{
  size_t calls{};
  double elapsed{};
};

struct BlockPhases
{
  double blocks{}, fluids{}, relight{}, visual{};
  size_t edits{}, columns{}, reused{}, sky_rows{};
  size_t physics_light_over_budget{}, sky_rows_trimmed{};
  double physics_light_capture_ms{}, physics_light_compute_ms{}, physics_light_publish_ms{};
  // The main-thread observer is thread-local. Workers do not share counters.
  double certificate_inputs_ms{}, certificate_outputs_ms{};
  size_t certificate_sections{}, certificate_hash_hits{};
  std::array<LightOrigin, LightOriginNames.size()> light_origins{};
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
