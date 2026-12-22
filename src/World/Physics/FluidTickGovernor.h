#ifndef FLUIDTICKGOVERNOR_H
#define FLUIDTICKGOVERNOR_H

#include <algorithm>

namespace cutum
{

/// Keeps flowing fluids from eating the frame. A fluid step costs mostly the
/// relight and remesh around its edits, 10 ms and more on a slow machine, and
/// it used to run in every frame until the flood was over. An expensive step
/// now makes the next ones smaller and is followed by a rest, so fluids take at
/// most a fifth of the time. They flow more slowly instead of stopping the
/// game. A target of zero turns the limit off: tests and replays stay exact.
class UFluidTickGovernor
{
public:
  static constexpr int kMinEvents = 8;
  /// Rest after a step, in multiples of what it cost.
  static constexpr double kRestFactor = 4.0;
  static constexpr double kMaxRestSec = 0.5;

  /// Call once per frame. False while resting.
  bool MayStep(float targetMs, double frameSec)
  {
    if (targetMs <= 0.f)
    {
      RestSec = 0.0;
      return true;
    }
    RestSec -= std::max(0.0, frameSec);
    return RestSec <= 0.0;
  }

  int EventLimit(float targetMs, int configured) const
  {
    return targetMs <= 0.f || Limit <= 0 ? configured
                                         : std::min(configured, Limit);
  }

  /// `events` processed fluid cells took `costMs` with light and meshes.
  void NoteStep(float targetMs, int configured, int events, double costMs)
  {
    if (targetMs <= 0.f || events <= 0)
    {
      return;
    }
    const int current = EventLimit(targetMs, configured);
    if (costMs > targetMs)
    {
      Limit = std::max(std::min(kMinEvents, configured),
                       static_cast<int>(current * (targetMs / costMs)));
      // The next frame time includes the step itself, so it is not rest yet.
      RestSec = std::min(kMaxRestSec, costMs * 0.001 * (kRestFactor + 1.0));
    }
    else
    {
      Limit = std::min(configured, current + std::max(1, current / 4));
    }
  }

private:
  int Limit{0};
  double RestSec{0.0};
};

} // namespace cutum

#endif
