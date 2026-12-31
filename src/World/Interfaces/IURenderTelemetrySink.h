#ifndef IU_RENDER_TELEMETRY_SINK_H
#define IU_RENDER_TELEMETRY_SINK_H

#include "World/Physics/PhysicsTelemetry.h"
#include <cstdint>

namespace cutum
{

/// Narrow write-only telemetry contract for Render passes to publish render
/// timings and draw counters without mutating UWorld directly.
class IURenderTelemetrySink
{
public:
  virtual ~IURenderTelemetrySink() = default;

  virtual void ResetGpuDrawFrameCounters() = 0;
  virtual void RecordUnderfeetOpaquePresent(bool present) = 0;
  virtual void RecordFluidMapStats(double cpu_ms, double gpu_ms,
                                   int dirty_chunks_pending,
                                   bool full_rebuild) = 0;
  virtual void RecordPostSceneMs(double ms) = 0;
  virtual void UpdateFrameHitchDiagnostics(uint64_t draw_scene_mks,
                                           double view_duration_ms) = 0;
  /// Direct mutable reference to the active frame's render/physics telemetry
  /// counters so hot draw loops pay zero virtual dispatch per counter write.
  virtual PhysicsTelemetry &GetRenderFrameTelemetrySink() = 0;
};

} // namespace cutum

#endif
