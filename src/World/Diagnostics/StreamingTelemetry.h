#pragma once

#include <cstdint>
#include <string>

namespace cutum
{

struct StreamingTelemetry
{
  double StreamMs{0.0};
  double ColumnEmergeStageSampleMs{0.0};
  double ColumnEmergeFocusJobsMs{0.0};
  double ColumnEmergeShadowCensusMs{0.0};
  double ColumnEmergeDemandBreakdownMs{0.0};
  double ColumnEmergeDemandStopMs{0.0};
  int ColumnEmergeStageSampleCount{0};
  double ColumnEmergeStageSampleAgeMs{0.0};
  /// Ground columns in render ring without greedy mesh (excl. GpuExtractInFlight).
  int PostLoadRingNotReady{0};
  /// Missing greedy count when exiting EnterGame GPU warmup (diag snapshot).
  int EnterGameWarmupMissingGreedy{0};
  /// FZ2.7-P15a: ingress Site A (witness≠focus enqueue) — observe only.
  uint64_t SoftDeferIngressWitnessN{0};
  /// Capture/relight bg budget requested by SoftDefer floor this frame (0 if idle).
  int SoftDeferCaptureBudget{0};
  /// Era19 FrameStreamingBudget soft ms SoT (bad-frame threshold).
  int FrameBudgetMs{0};
  /// 1 when Capture floor would spend on an already-hot frame.
  int CaptureOverBudget{0};
  /// Phase 5.6.1: sampled CountEnterVisibilityDebt for period FPM / latch timing.
  int VisibilityDebt{0};
  /// True while VisibilityDebt contains a sample from the active enter/catch-up path.
  int VisibilityDebtSampleValid{0};
  /// Phase 5.7.3: CountUnready outside R=4 (diagnose only; does not gate clear).
  int VisibilityDebtHinterland{0};
  /// Kept invalid in the runtime streaming loop; the old R=8 diagnostic scan
  /// was an unbudgeted O(R^2) world walk on the game thread.
  int VisibilityDebtHinterlandSampleValid{0};
  /// Cost of a CountEnterVisibilityDebt sample, when the enter latch needs it.
  double VisibilityDebtProbeMs{0.0};
  /// Cost of the NeedsSpawnRingCatchUp decision (includes any readiness scan).
  double SpawnCatchUpProbeMs{0.0};
  /// Breakdown inside StreamMs (UpdateStreaming + TickAsyncChunkSystems).
  /// StreamerUpdateMs = ChunkStreamer::Update load loop only (core).
  double StreamerUpdateMs{0.0};
  double StreamerUnloadMs{0.0};
  double StreamerKeepShellMs{0.0};
  double StreamerPrefetchAheadMs{0.0};
  /// Full UpdateStreaming wall (WorldViewBinding); not an overwrite of core.
  double UpdateStreamingMs{0.0};
  /// Coarse disjoint wall partitions around Streamer::Update and its cancels.
  double UpdateStreamingPreCoreMs{0.0};
  double UpdateStreamingPostCoreMs{0.0};
  double UpdateStreamingPostCoreTelemetryMs{0.0};
  /// Main-thread duration of the full TickAsyncChunkSystems phase.
  double AsyncChunkSystemsMs{0.0};
  /// Partition of WorldStreaming::TickAsyncChunkSystems wall time.
  /// PreScheduler includes pressure refresh and policy/budget selection.
  double AsyncChunkPreSchedulerMs{0.0};
  /// Full ChunkLoadScheduler::Tick wall, including its queues.
  double AsyncChunkSchedulerTickMs{0.0};
  /// Remaining WorldStreaming async work after scheduler Tick through closeout.
  double AsyncChunkPostSchedulerMs{0.0};
  /// Main-thread time spent draining/applying completed async chunk-I/O results.
  /// This does not measure disk-worker read/write latency.
  double AsyncChunkIoDrainMs{0.0};
  /// Internal wall time and unassigned remainder of TickAsyncChunkIo.
  double AsyncChunkIoTickWallMs{0.0};
  double AsyncChunkIoUnattributedMs{0.0};
  double AsyncChunkIoLightFlagsResultDrainMs{0.0};
  double AsyncChunkIoQueueSnapshotMs{0.0};
  /// Subphases and counts from TickAsyncChunkIo; world-apply/finalize are
  /// nested inside result processing, while other phase times are sequential.
  double AsyncChunkIoDiscardCancelledMs{0.0};
  double AsyncChunkIoResultSelectionMs{0.0};
  double AsyncChunkIoResultSelectionMutexWaitMs{0.0};
  double AsyncChunkIoResultSelectionMutexHeldMs{0.0};
  double AsyncChunkIoResultProcessingMs{0.0};
  double AsyncChunkIoWorldApplyMs{0.0};
  double AsyncChunkIoColumnFinalizeMs{0.0};
  double AsyncChunkIoResultRequeueMs{0.0};
  double AsyncChunkIoResultRequeueMutexWaitMs{0.0};
  double AsyncChunkIoResultRequeueMutexHeldMs{0.0};
  /// Worker-side completed-load queue Push lock timings since the last tick.
  double AsyncChunkIoLoadResultPushMutexWaitMs{0.0};
  double AsyncChunkIoLoadResultPushMutexHeldMs{0.0};
  double AsyncChunkIoLoadResultPushMutexWaitMaxMs{0.0};
  double AsyncChunkIoLoadResultPushMutexHeldMaxMs{0.0};
  double AsyncChunkIoSaveDrainMs{0.0};
  double AsyncChunkIoLightFlagsSaveMs{0.0};
  double AsyncChunkIoLightFlagsSnapshotMs{0.0};
  double AsyncChunkIoLightFlagsEnqueueMs{0.0};
  int AsyncChunkIoLightFlagsCompleteColumnsN{0};
  uint64_t AsyncChunkIoLightFlagsSavedRevision{0};
  uint64_t AsyncChunkIoLightFlagsLastResultRevision{0};
  int AsyncChunkIoLightFlagsLastResultSuccess{-1};
  double AsyncChunkIoLightFlagsWorkerQueueWaitMs{0.0};
  double AsyncChunkIoLightFlagsWorkerServiceMs{0.0};
  int AsyncChunkIoLoadResultPushN{0};
  int AsyncChunkIoCancelledDiscardN{0};
  int AsyncChunkIoReadyLoadsBeforeN{0};
  int AsyncChunkIoSelectedLoadsN{0};
  int AsyncChunkIoProcessedLoadsN{0};
  int AsyncChunkIoRequeuedLoadsN{0};
  int AsyncChunkIoAppliedSlicesN{0};
  int AsyncChunkIoSavesProcessedN{0};
  int AsyncChunkIoLoadPendingJobsN{0};
  int AsyncChunkIoLoadActiveJobsN{0};
  int AsyncChunkIoLoadWorkersN{0};
  int AsyncChunkIoBackgroundPendingJobsN{0};
  int AsyncChunkIoBackgroundActiveJobsN{0};
  int AsyncChunkIoBackgroundWorkersN{0};
  int AsyncChunkIoLoadResultQueueDepthN{0};
  int AsyncChunkIoSaveResultQueueDepthN{0};
  int AsyncChunkIoApplyTimeBudgetHit{0};
  /// Legacy alias for AsyncChunkSystemsMs, retained for log compatibility.
  double AsyncIoMs{0.0};
  /// Era14: TickWorldStreamingPhase wall (stream+emerge); outside DoMovementMs.
  double WorldStreamingPhaseMs{0.0};
  int MeshSnapshotDeferTimeBudgetN{0};
  int MeshSnapshotDeferRefreshBudgetN{0};
  double MeshSnapshotBudgetMs{0.0};
  /// FZ2.7-P10: keep-ring shrink / FreeChunk-while-live.
  int KeepRingShrinkN{0};
  /// MeshWorkAdmission caps after Finalize (pool util SoT).
  int DirtyAdmitBudgetEnd{0};
  /// Era14.1 phase budget: stream already over budget; miss carve-out active.
  int PhaseBudgetOver{0};
  int PhaseMissCarveOut{0};
  /// Cruise wall P2: miss reserved / emerge cap from phase time-slice (ms).
  double MissReservedMs{0.0};
  double EmergeBudgetCapMs{0.0};
  /// R4.1: SyncFocusRing + recover inside emerge prep.
  double PrepSyncFocusRingMs{0.0};
  /// I10-F1: underfeet block inside RefreshStreamingPressure.
  double PrepRefreshUnderfeetMs{0.0};
  double PrepRefreshUnderfeetProbeMs{0.0};
  /// I14b-A: ring sample miss (sticky full-walk only; not unfinished).
  double PrepRefreshRingResyncMs{0.0};
  double PrepRefreshSetupRingMs{0.0};
  /// Nested inside PrepSchedulePolicyMs: spawn ring query for enter seam suppress.
  double PrepSpawnRingQueryMs{0.0};
  int StopVbBudgetActive{0};
  /// I18-F1: ingress debt governor level (0=Ok..3=ShedRim).
  int IngressDebtLevel{0};
  int IngressDebtStreak{0};
  int PrefetchVisualOps{0};
  int PrefetchKeepOps{0};
  double IdlePrefetchMs{0.0};
  /// Streaming gate diagnostics (filled each UpdateStreaming).
  int StreamLoads{0};
  int StreamAsyncQueued{0};
  int StreamUnloads{0};
  int StreamSaves{0};
  int StreamUnloadCandidates{0};
  int StreamUnloadVetoes{0};
  int StreamUnloadActiveWorkInvalidated{0};
  /// R4.6.2: loads + async_queued (honest ingress vs sync-only StreamLoads).
  int StreamIngressOps{0};
  /// Era25 I-F1: gen scheduler commits this frame.
  int StreamGenCommitN{0};
  /// Era25 I-F4: frontier_pressure predicate result (0/1).
  int FrontierPressure{0};
  int StreamRingBlocked{0};
  int StreamNearSkipped{0};
  int StreamLoadCandidates{0};
  /// Era51: procedural fill enabled (saved world + streaming).
  int AllowProcFill{0};
  /// Era51: columns in RD with terrain absent from BlockWorld (load backlog).
  int ColumnAbsentInRdN{0};
  /// Era51: columns in RD loaded but not render-ready (mesh/light debt).
  int ColumnLoadedNoMeshN{0};
  int FocusVisualNotLoadedN{0};
  int ColumnFlowProbeBudgetHitN{0};
  int UnderfeetNeed{0};
  int UnderfeetHasMesh{0};
  int UnderfeetSticky{0};
  /// ColumnRenderableState::BlockReason as int.
  int UnderfeetReason{0};
  /// ColumnEmergeState as int for underfeet column.
  int UnderfeetStage{0};
  float FogPresentedStartBlocks{-1.0f};
  float FogPresentedHorizonBlocks{-1.0f};
  int FogHoleDebt{0};
  /// Per-frame inputs and outputs for diagnosing fog pull-in latch edges.
  int FogLatchFocusMissingMesh{0};
  int FogLatchMissHoriz{0};
  int FogLatchUnfinishedAhead{0};
  int FogLatchVisibleBlackFullyDarkStalled{0};
  int FogLatchVisibleBlackFocus{0};
  int FogLatchNow{0};
  int FogClearConditions{0};
  int FogHoleHoldFrames{0};
  double FogDebtQuietMs{-1.0};
  float NearFocusTrackedWitnessFogHorizonBlocks{-1.0f};
  int NearFocusTrackedWitnessInsideFog{0};
  uint64_t NearFocusTrackedWitnessResolvedBeforeFogTotal{0};
  uint64_t NearFocusTrackedWitnessEnteredFogUnreadyTotal{0};
  uint64_t NearFocusTrackedWitnessResolvedAfterFogTotal{0};
  uint64_t NearFocusTrackedWitnessExitedFogUnreadyTotal{0};
  /// 0=Green, 1=Yellow, 2=Red (StreamingPressureLevel).
  int StreamPressure{0};
  /// P3 soft flight integrity: multiply horizontal cruise (1 = off; ~0.55–0.7).
  float StreamSpeedClampScale{1.0f};
  /// Disk lightmap trust (light_complete).
  int DiskLightTrustedN{0};
  uint64_t PoolUnsyncUploads{0};
  /// Q5: greedy whole-pass publish retained predecessor due to pool OOM.
  uint64_t PublicationOverloadRetainN{0};
};

} // namespace cutum
