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
} // namespace cutum
