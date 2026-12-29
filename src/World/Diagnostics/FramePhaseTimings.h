#pragma once

#include <cstdint>

namespace cutum
{

/// Per-frame wall-clock phase timings (ms/us) and fluid-map diagnostics shared
/// across the frame loop, renderer, and FramePerfMonitor / MovementDiagnostics.
struct FramePhaseTimings
{
  uint64_t DurationDoMovementMks{0};
  uint64_t DurationDrawSceneMks{0};
  uint64_t DurationViewUpdateMks{0};
  double LastMovementFrameMs{0.0};
  double LastSwapWaitMs{0.0};
  double LastInputMs{0.0};
  double LastAppUpdateMs{0.0};
  double LastWorldTickMs{0.0};
  double LastPrepareFrameMs{0.0};
  double LastRenderWindowSetupMs{0.0};
  double LastRenderFrameSetupMs{0.0};
  double LastRenderEquipmentSetupMs{0.0};
  double LastGeometryPaintMs{0.0};
  double LastFpViewmodelMs{0.0};
  double LastPostSceneMs{0.0};
  double LastGuiOverlayMs{0.0};
  double LastAutosaveMs{0.0};
  double LastRenderTotalMs{0.0};
  double LastFluidMapCpuMs{0.0};
  double LastFluidMapGpuMs{0.0};
  int LastFluidMapDirtyChunks{0};
  bool LastFluidMapFullRebuild{false};
};

} // namespace cutum
