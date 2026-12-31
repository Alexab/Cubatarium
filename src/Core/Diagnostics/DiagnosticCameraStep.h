#pragma once

namespace cutum
{
// Reproducible optical captures only. The world, deadlines and performance
// counters continue to use elapsed wall time.
inline thread_local bool DiagnosticCameraStepActive = false;

class ScopedDiagnosticCameraStep
{
public:
  explicit ScopedDiagnosticCameraStep(bool enabled)
      : previous_(DiagnosticCameraStepActive)
  {
    DiagnosticCameraStepActive = enabled;
  }
  ~ScopedDiagnosticCameraStep() { DiagnosticCameraStepActive = previous_; }
  ScopedDiagnosticCameraStep(const ScopedDiagnosticCameraStep &) = delete;
  ScopedDiagnosticCameraStep &operator=(const ScopedDiagnosticCameraStep &) = delete;

private:
  bool previous_;
};
// Gate flights compare the pictures of separate runs. Inspections then use the
// exact waypoint and a fixed animation phase, and creatures do not appear on
// their own. Movement between the waypoints is unchanged.
inline thread_local bool DiagnosticSteadyViewsActive = false;

class ScopedDiagnosticSteadyViews
{
public:
  explicit ScopedDiagnosticSteadyViews(bool enabled)
      : previous_(DiagnosticSteadyViewsActive)
  {
    DiagnosticSteadyViewsActive = enabled;
  }
  ~ScopedDiagnosticSteadyViews() { DiagnosticSteadyViewsActive = previous_; }
  ScopedDiagnosticSteadyViews(const ScopedDiagnosticSteadyViews &) = delete;
  ScopedDiagnosticSteadyViews &operator=(const ScopedDiagnosticSteadyViews &) = delete;

private:
  bool previous_;
};

// Set only for a diagnostic inspection draw. Do not rewind the real
// animation clock or change the timestamps of subsequent frames.
inline thread_local float DiagnosticAnimationSeconds = -1.0f;

class ScopedDiagnosticAnimation
{
public:
  ScopedDiagnosticAnimation(bool requested, unsigned capture)
      : previous_(DiagnosticAnimationSeconds)
  {
    DiagnosticAnimationSeconds = requested && (DiagnosticCameraStepActive ||
                                               DiagnosticSteadyViewsActive)
                                     ? 1.0f + static_cast<float>(capture) * 0.5f
                                     : -1.0f;
  }
  ~ScopedDiagnosticAnimation() { DiagnosticAnimationSeconds = previous_; }
  ScopedDiagnosticAnimation(const ScopedDiagnosticAnimation &) = delete;
  ScopedDiagnosticAnimation &operator=(const ScopedDiagnosticAnimation &) = delete;

private:
  float previous_;
};

inline float SampleAnimationSeconds(float elapsed)
{
  return DiagnosticAnimationSeconds >= 0.0f ? DiagnosticAnimationSeconds : elapsed;
}
} // namespace cutum
