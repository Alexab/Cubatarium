#pragma once

#include <cstdint>
#include <string>

namespace cutum
{

struct RelightTelemetry
{
  double MeshEmergePlayerRelightBurstMs{0.0};
  double FastRelightMs{0.0};
  double FullRelightMs{0.0};
  double EditToFirstMeshMs{0.0};
  uint64_t PendingBackgroundRelights{0};
  uint64_t AsyncRelightInflight{0};
  uint64_t RelightDiscardedLate{0};
  /// Prior-lit hold: dark commit retained prior (not Completed publish).
  uint64_t PriorLitHoldN{0};
  /// Sysreset I3t: max PriorLit hold age observed (frames).
  int PriorLitHoldAgeMax{0};
  int FmDirtyEnqueueFromMarkRelitN{0};
  /// FP-B2: nh≤2 priority front-insert into relight FIFO.
  int RelightFifoPriorityInsertN{0};
  /// Era19 P2: Remesh skipped because column is in PendingLight stage.
  uint64_t StageSkipRemeshPendingLight{0};
  double RelightCompletedPerSec{0.0};
  double CommitRelightMs{0.0};
  double RelightDrainMs{0.0};
  /// P2: Capture (DrainRelightQueues) vs Apply (DrainAsyncRelightResults).
  double RelightCaptureMs{0.0};
  /// Synchronous enqueue work split into global-lock wait, snapshot copy,
  /// dependency stamps, and submission/handoff.
  double RelightCaptureLockWaitMs{0.0};
  double RelightSnapshotCopyMs{0.0};
  double RelightDependencyStampMs{0.0};
  double RelightSubmitSetupMs{0.0};
  double RelightQueueSubmitMs{0.0};
  double RelightApplyMs{0.0};
  /// Apply-side pre-loop policy and input-validation work.
  double RelightApplyPolicyMs{0.0};
  double RelightApplyValidationMs{0.0};
  /// FZ2.6-Perf0: light merge only (telem for budget math).
  double RelightApplyLightMs{0.0};
  /// FZ2.6-Perf0: MarkRelit+Dirty within same atomic iteration.
  double RelightApplyInstallMs{0.0};
  double RelightApplyLightMsPrev{0.0};
  double RelightApplyInstallMsPrev{0.0};
  /// FZ2.7-B: DrainCompleted pop vs light merge (not billed as one light unit).
  double RelightDrainCompletedMs{0.0};
  double RelightMergeLightMs{0.0};
  int RelightLightChunksN{0};
  int RelightLightSkipN{0};
  /// FZ2.7-A: smoothed cap_unit (not reset per frame).
  double RelightCapUnitEma{0.0};
  int RelightThroughputHoldN{0};
  /// Previous frame (P2 apply budget / P5 dynamic bg_cap).
  double RelightDrainMsPrev{0.0};
  double RelightApplyMsPrev{0.0};
  /// Previous-frame Apply count (unit-cost estimator for cruise Apply budget).
  int RelightApplyNPrev{0};
  /// FZ2.6-Perf0: binding constraint driver (ApplyBinding enum).
  int ApplyBinding{0};
  int ApplyBindingPrev{0};
  /// Place UX diagnostics (per-frame; reset each Update).
  int PlaceCompleteN{0};
  int PlaceEmissionN{0};
  /// Max light emission among blocks edited this frame (0 if none).
  int EditLightEmission{0};
  int LightRepairCaptureReserveRemainingN{0};
  /// Per-frame TrimFarRelightFifo drops (not cumulative RelightFifoDropped).
  int RelightTrimFarN{0};
  /// P1: per-frame FIFO drops (overflow + trim) and pin keys skipped.
  int RelightFifoDropN{0};
  int RelightFifoOverflowDropN{0};
  int RelightFifoProtectBlockN{0};
  int RelightFifoPinSavedN{0};
  int RelightFifoDropNPrev{0};
  int RelightFifoPinDropNPrev{0};
  /// I11-B1: relight→mesh completion chain (per-frame).
  int RelightApplyToMarkRelitN{0};
  int MarkRelitToFmDirtyN{0};
  /// I11-B3: EMA frames with MarkRelit→FM progress (for FIFO trim guard).
  int MarkRelitChainProgressFrames{0};
  /// I11-B2: post-apply mesh_drain floor for next emerge tick.
  int PostRelightApplyMeshDrainFloor{0};
  /// Closeout Phase A: split of former MeshEmergePrepUnfinishedMs.
  double PrepPendingLightMs{0.0};
  int FocusVisualPendingLightN{0};
  int ColumnFlowLiveRelightN{0};
  int ColumnFlowProbedRelightN{0};
  int ColumnFlowDeferredRelightN{0};
  int ColumnFlowDispatchedRelightN{0};
  double ColumnFlowDispatchRelightMsMax{0.0};
  /// Live ColumnEmergeState counts (Lighting / Meshing / RenderReady).
  /// Alias docs: emerge_fsm_* — not ColumnJobGraph stages.
  int ColumnLightingN{0};
  /// Focus-ring ColumnJobGraph census (pending light / meshing / gpu / ready).
  int ColumnJobPendingLightN{0};
  int PendingLightCount{0};
  int UnderfeetPendingLight{0};
  /// 1 if world LightingRelightDeferred is enabled this frame.
  int LightingRelightDeferred{0};
  /// PendingLightBeforeMesh count inside focus radius (vs global PendingLightCount).
  int PendingLightFocus{0};
  int RelightCompletedN{0};
  int RelightCompletedCap{0};
  uint64_t RelightCompletedDiscarded{0};
  /// P0: last DrainRelightQueues Capture (horiz of drained column, 0/1 finalize,
  /// Y-span in chunk layers). RelightApplyN = DrainCompleted count this frame
  /// (throughput; RelightCompletedN is ring occupancy at sample).
  int RelightCaptureColHoriz{-1};
  int RelightCaptureFinalize{0};
  /// One async capture admitted despite hot-frame skip for draw-gated light debt.
  int RelightCaptureHotSkipDrawGate{0};
  /// Last DrainRelightQueues stop: 0=unset, 1=world gate, 2=no budget,
  /// 3=column cap, 4=wall budget, 5=hot frame, 6=sync hot frame,
  /// 7=async inflight ceiling, 8=empty FIFO, 9=duplicate inflight scan,
  /// 10=admitted (overwritten by the loop's terminal reason if another pass ran).
  int RelightCaptureStopReason{0};
  int RelightCaptureInFlightN{0};
  int RelightCaptureInFlightLimit{0};
  int RelightCaptureInflightScanN{0};
  int RelightCaptureBandCySpan{0};
  int RelightCaptureFullN{0};
  int RelightCaptureNeighborLightN{0};
  int RelightWitnessHoldN{0};
  int RelightApplyN{0};
  /// Apply with finalize_pending_gate=false (partial Y-band; pending kept).
  int RelightApplyPartialN{0};
  /// Apply with finalize_pending_gate=true (pending gate may clear).
  int RelightApplyFinalN{0};
  int PendingLightN{0};
  /// Era37 P1c: underground relight skip / false-clear counters.
  uint64_t RelightSkippedUndergroundN{0};
  uint64_t RelightFalseClearN{0};
  uint64_t RelightSkippedNoOpEnqueueN{0};
  uint64_t RelightDeferredFarEnqueueN{0};
  uint64_t RelightDeferredFarAgeAdmitN{0};
  int RelightDeferredFarPendingN{0};
  /// FZ2.2-O1: NotePendingLight skipped (inflight or already pending).
  uint64_t RelightNoteSkippedDupN{0};
  /// FZ2.3-O2: Capture finalize skipped (same-column epoch dedup).
  uint64_t RelightFinalizeDedupN{0};
  /// FZ2.4-P0a: TryNote suppressed under PL plateau after nt=0.
  uint64_t RelightNoteSuppressedPlateauN{0};
  /// FZ2.4-P0b: Apply drain boosted under PL plateau after nt=0.
  uint64_t RelightApplyPlateauBoostN{0};
  int DiskLightRepairedN{0};
  int RelightFifoN{0};
  /// Era45: MarkRelit RequestRemeshAfterApply calls (cumulative).
  uint64_t MarkRelitRemeshAfterApplyN{0};
  /// Era47 P0: MarkRelit PreferKickGpu decisions (cumulative).
  uint64_t MarkRelitPreferKickN{0};
  /// Era22 sticky-settle: per-frame MarkRelit ClassifyRemeshAfterLitApply decisions.
  int MarkRelitSkipAlreadyDirtyN{0};
  int MarkRelitSkipAlreadyRaaN{0};
  int MarkRelitSkipInflightN{0};
  int MarkRelitSkipEnterLitQuiesceN{0};
  int MarkRelitScheduleN{0};
  /// N04 autopsy I1: H2 ShouldRemeshTicketedFullyDarkStalled predicates.
  int MarkRelitH2AttemptN{0};
  int MarkRelitH2FireN{0};
  int MarkRelitH2FailNoTicketN{0};
  int MarkRelitH2FailProgressN{0};
  int MarkRelitHitStalledN{0};
  int MarkRelitForceStaleN{0};
  int StalledSamplePendingLightN{0};
  /// FZ2.7-P12 A1: ColumnFlow FirstMesh enqueue from LitApply plan.
  int MarkRelitEnqueueFirstMeshN{0};
  /// FZ2.7-P9: MarkRelitChunksForMesh entered (vs schedule Dirty count).
  int MarkRelitInvokedN{0};
  /// FZ2.7-B5: PrimaryConsume path frames (MarkRelit refactor).
  int MarkRelitPathPrimaryConsumeN{0};
  /// FZ2.7-B1b: MarkRelit install sub-breakdown (spike telem).
  double MarkRelitTotalMs{0.0};
  double MarkRelitSetupMs{0.0};
  double MarkRelitPrimaryColumnMs{0.0};
  double MarkRelitSnapshotMs{0.0};
  double MarkRelitPlanMs{0.0};
  double MarkRelitExecMs{0.0};
  double MarkRelitMarkDirtyMs{0.0};
  double MarkRelitBandMs{0.0};
  double MarkRelitFlowQueryMs{0.0};
  double MarkRelitNeighborSeamMs{0.0};
  double MarkRelitPrefetchMs{0.0};
  double MarkRelitOrphanGroundMs{0.0};
  double MarkRelitEmptyRelitMs{0.0};
  int MarkRelitBandsN{0};
  /// Schedule path suppressed by enter-settled gate (still classified Schedule).
  int MarkRelitSuppressEnterSettledN{0};
  uint64_t PendingLightDropped{0};
  /// FZ2.7-P12 B0: PendingLight trim source breakdown (per-frame).
  int PendingLightTrimEmergeN{0};
  int PendingLightTrimMemoryN{0};
  uint64_t RelightFifoDropped{0};
  /// Cumulative pressure trims moved into deferred-far storage.
  uint64_t RelightFifoTrimDeferredTotal{0};
  /// Cumulative relight FIFO capacity-overflow evictions.
  uint64_t RelightFifoOverflowDroppedTotal{0};
  /// P1: pin-key drops this frame (gate: stay 0).
  int RelightFifoPinDropN{0};
  /// "flat" | "full" | "gpu_full" — active lighting pipeline mode.
  std::string BackendLightingMode{"full"};
};

} // namespace cutum
