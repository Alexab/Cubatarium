#ifndef FLUIDTICKGOVERNOR_H
#define FLUIDTICKGOVERNOR_H

#include <algorithm>

namespace cutum
{

/// Keeps flowing fluids from eating the frame. A fluid step costs mostly the
/// relight and remesh around its edits, 10 ms and more on a slow machine, and
/// it used to run in every frame until the flood was over. Fluids may use the
/// time that is left up to 20 frames a second, and always the configured
/// minimum: a flood that is over soon is worth a short dip, and slowing it on
/// a machine that can take it only keeps the light around it unfinished. A step above that makes the next one smaller and is followed by a
/// rest that grows with the excess: a fast machine floods as before, a slow
/// one more slowly. A minimum of zero turns the limit off: tests and replays
/// stay exact.
class UFluidTickGovernor
{
public:
  static constexpr int kMinEvents = 8;
  /// Frame time up to which fluids are left alone.
  static constexpr double kFrameMs = 50.0;
  /// Rest after a step, in multiples of the excess.
  static constexpr double kRestFactor = 5.0;
  static constexpr double kMaxRestSec = 0.5;

  /// Time for the next step, given the last frame. 0 = unlimited.
  float TargetMs(float minimumMs, double frameSec) const
  {
    if (minimumMs <= 0.f)
    {
      return 0.f;
    }
    const double others = frameSec * 1000.0 - LastStepMs;
    return static_cast<float>(
        std::max<double>(minimumMs, kFrameMs - std::max(0.0, others)));
  }

  /// Call once per frame. False while resting.
  bool MayStep(float targetMs, double frameSec)
  {
    if (targetMs <= 0.f)
    {
      RestSec = 0.0;
      return true;
    }
    LastStepMs = 0.0;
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
    LastStepMs = costMs;
    const int current = EventLimit(targetMs, configured);
    if (costMs > targetMs)
    {
      Limit = std::max(std::min(kMinEvents, configured),
                       static_cast<int>(current * (targetMs / costMs)));
      // The next frame time includes the step itself, so it is not rest yet.
      RestSec = std::min(kMaxRestSec,
                         (costMs + (costMs - targetMs) * kRestFactor) * 0.001);
    }
    else
    {
      Limit = std::min(configured, current + std::max(1, current / 4));
    }
  }

private:
  int Limit{0};
  double RestSec{0.0};
  double LastStepMs{0.0};
};

} // namespace cutum

#endif
