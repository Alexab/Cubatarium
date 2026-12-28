#ifndef RENDER_DIAGNOSTIC_SINK_H
#define RENDER_DIAGNOSTIC_SINK_H

#include <cstdint>

namespace cutum
{

class UWorld;

/// Unified opt-in diagnostic sink for render-side forensic probes.
/// Default implementation is a zero-cost no-op; forensic harnesses or
/// env-gated observers attach only when explicitly enabled.
class IURenderDiagnosticSink
{
public:
  virtual ~IURenderDiagnosticSink() = default;

  virtual bool IsEnabled() const noexcept { return false; }
  virtual void OnFrameBegin(const UWorld &world, uint64_t frameEpoch)
  {
    (void)world;
    (void)frameEpoch;
  }
  virtual void OnOpaquePassEnd(const UWorld &world, uint64_t frameEpoch)
  {
    (void)world;
    (void)frameEpoch;
  }
  virtual void OnTransparentPassEnd(const UWorld &world, uint64_t frameEpoch)
  {
    (void)world;
    (void)frameEpoch;
  }
};

class UNullRenderDiagnosticSink final : public IURenderDiagnosticSink
{
};

inline IURenderDiagnosticSink &GetDefaultRenderDiagnosticSink() noexcept
{
  static UNullRenderDiagnosticSink instance;
  return instance;
}

} // namespace cutum

#endif
