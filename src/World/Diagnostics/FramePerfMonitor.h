#ifndef FRAME_PERF_MONITOR_H
#define FRAME_PERF_MONITOR_H

#include <string>

namespace cutum
{

class UWorld;

/// Optional periodic InGame performance logging to glog +
/// bin/logs/perf_*.jsonl. Enable with CUBATARIUM_PERF_LOG=1. Does not require
/// saving the world.
class UFramePerfMonitor
{
public:
  /// Call once after logging is initialized (optional; opens on first frame).
  static void EnsureSession();

  /// True when CUBATARIUM_PERF_LOG is enabled for this process.
  static bool IsEnabled() noexcept;

  /// Record one InGame frame. `swap_wait_ms` is wall time spent in SwapBuffers.
  /// `frame_wall_ms` is same-frame wall (begin→after swap); does not mutate
  /// World wall delta used for gameplay timing.
  /// `interval_sec` comes from UiSettings::PerfLogIntervalSec (default 2).
  static void OnInGameFrame(UWorld &world, double swap_wait_ms,
                            double interval_sec, double frame_wall_ms);

  static void Shutdown();

  /// Absolute path of the current/last perf_*.jsonl session (empty if none).
  static std::string GetLastSessionPath();

  /// Last sampled process memory (updated every ~30 InGame frames). 0 until
  /// first sample — MemoryBudget should fall back to a one-shot query.
  static double GetLastPrivateMb();
  static double GetLastRssMb();
};

} // namespace cutum

#endif
