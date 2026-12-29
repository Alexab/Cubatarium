#ifndef PHYSICSTELEMETRY_H
#define PHYSICSTELEMETRY_H

#include "World/Diagnostics/CreatureTelemetry.h"
#include "World/Diagnostics/GpuMeshTelemetry.h"
#include "World/Diagnostics/MeshRadiusDiagnostics.h"
#include "World/Diagnostics/MeshTelemetry.h"
#include "World/Diagnostics/RelightTelemetry.h"
#include "World/Diagnostics/StreamingTelemetry.h"

#include <cstdint>
#include <string>

namespace cutum
{

struct PhysicsStepTelemetry
{
  double PhysicsStepMs{0.0};
  double MovementStepMs{0.0};
  // Entire block physics step. FlightFrameTiming measures fluid work separately.
  double BlockStepMs{0.0};
  double DrainStepMs{0.0};
  int PhysicsSubsteps{0};
  double PhysicsAccumMs{0.0};
  uint64_t BlockQueueDepth{0};
  uint64_t LiquidQueueDepth{0};
  uint64_t CollisionRebuildBacklog{0};
  uint64_t DeferredUpdates{0};
  uint64_t DroppedUpdates{0};
  uint64_t PurgedUpdates{0};
  uint64_t CollisionBroadphaseRejects{0};
  uint64_t CollisionBroadphaseFallbacks{0};
  uint64_t CollisionReadyTransitions{0};
  double CollisionReadyWaitMs{0.0};
  /// R4-H1: cruise movement speed for parity gates (blocks/s).
  float MovementSpeed{0.0f};
  /// Camera horizontal movement totals per rendered update, in blocks.
  double CameraMoveRequestedXz{0.0};
  double CameraMoveAppliedXz{0.0};
  int CameraMoveAttemptSubsteps{0};
  int CameraMoveBlockedSubsteps{0};
  int CameraMoveBlockedXSubsteps{0};
  int CameraMoveBlockedZSubsteps{0};
  int CameraFlightGroundContacts{0};
  int CameraFreeMoveAtStart{0};
  /// 1 when VB Capture/bg heal was deferred for miss/hitch (I-B1/I-B2).
  int HealDeferredForMiss{0};
  bool MeshLimitedFrame{false}, MeshPriorZero{false}, MeshAsyncDeferred{false};
  double CommitPhysicsMs{0.0};
  int RepairReticketDeferredN{0};
  /// Prior-frame main-loop sim_ms (kill-switch for Capture/Apply boost).
  double SimMsPrev{0.0};
  double DoMovementMs{0.0};
  double EnsureCollisionMs{0.0};
  double CameraDoMovementMs{0.0};
  double CameraGroundSupportMs{0.0};
  double CameraLocomotionMs{0.0};
  double CameraHorizMoveMs{0.0};
  double CameraSyncMs{0.0};
  /// TickEnvironment wall inside DoMovement (before PhysicsStep timer).
  double TickEnvMs{0.0};
  /// Autosave deferred Begin / skipped Tick while edit-hot (per-frame).
  int AutosaveDeferredN{0};
  /// R4.5.1: camera-column IsTerrainChunkComplete (Refresh).
  double PrepRefreshCameraCompleteMs{0.0};
  int FocusDataCameraBandSolidSliceN{0};
  int FocusDataCameraBandSolidSatisfyingN{0};
  int FocusDataCameraBandSolidPendingWorkN{0};
  int FocusDataCameraBandSolidUnownedN{0};
  /// Tickets requeued because their work class exceeded the frame deadline.
  int ColumnFlowDeferredN{0};
  int ColumnFlowCooldownDeferredN{0};
  int ColumnFlowDeferredFirstMeshN{0};
  int ColumnFlowDeferredSeamN{0};
  int ColumnFlowDeferredPromoteN{0};
  uint64_t DirtyDropped{0};
  /// Optional fluid-render trace: packed transparent ranges and quads.
  uint64_t FluidPackedRangeN{0};
  uint64_t FluidPackedQuadN{0};
  uint64_t FluidSubmittedIndexCapacityN{0};
  uint64_t FluidShellDepthCallN{0};
  uint64_t FluidColorPassCallN{0};
  std::string BackendFluid{"cpu_fluid_surface"};
  /// Input-first A1: player locomotion before world AI tail.
  double PlayerLocomotionBlockMs{0.0};
};

struct PhysicsTelemetry : PhysicsStepTelemetry,
                          StreamingTelemetry,
                          MeshTelemetry,
                          RelightTelemetry,
                          GpuMeshTelemetry,
                          CreatureTelemetry
{
};

} // namespace cutum

#endif // PHYSICSTELEMETRY_H
