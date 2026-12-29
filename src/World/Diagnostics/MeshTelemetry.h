#pragma once

#include "World/Diagnostics/MeshRadiusDiagnostics.h"
#include <cstdint>
#include <string>

namespace cutum
{

struct MeshTelemetry
{
  double MeshEmergeMs{0.0};
  /// Partition of MeshEmergeMs into coordinator work, telemetry closeout,
  /// and the player-relight mesh burst.
  double MeshEmergeCoordinatorMs{0.0};
  double MeshEmergePostTelemetryMs{0.0};
  /// Subdivision of post-tick telemetry closeout. The remainder captures
  /// closeout work not assigned to one of the measured snapshot groups.
  double MeshEmergePostStageSampleMs{0.0};
  double MeshEmergePostMeshSnapshotMs{0.0};
  double MeshEmergePostCaptureStoreMs{0.0};
  double MeshEmergePostTailSnapshotMs{0.0};
  double MeshEmergePostUnattributedMs{0.0};
  double ChunkDemandMaintenanceMs{0.0};
  int SimulationStepsThisFrame{0};
  uint64_t VisualRemeshBacklog{0};
  uint64_t MeshDiscardedLate{0};
  uint64_t MeshDiscardedLateEpoch{0};
  uint64_t MeshDiscardedLateJobMismatch{0};
  /// ApplyMeshResult rejected as stale (revision mismatch) — remesh thrash signal.
  uint64_t MeshApplyStale{0};
  /// 162400: InputsStillValid / catalog / stamp mismatch subset of MeshApplyStale.
  uint64_t MeshApplyStaleVisual{0};
  /// Post-N01: reason split (sum == MeshApplyStaleVisual).
  uint64_t MeshApplyStaleGeom{0};
  uint64_t MeshApplyStaleLight{0};
  uint64_t MeshApplyStaleCatalog{0};
  uint64_t MeshApplyStaleStampInvalid{0};
  /// 162400: RemeshObsoleteTracked subset of MeshApplyStale.
  uint64_t MeshApplyStaleRev{0};
  /// N04 autopsy: accepted stale input commits (cumulative).
  uint64_t MeshApplyStaleGeomAccepted{0};
  uint64_t MeshApplyStaleLightAccepted{0};
  uint64_t MeshApplyStaleAcceptedRefresh{0};
  /// SoT 100303: I3t empty-spoof hold skipped (first-fill publish).
  uint64_t I3tHoldEmptySpoofN{0};
  /// DiscardOlderKeepActive — older async keep Active for newer in-flight.
  uint64_t MeshApplySuperseded{0};
  /// DropNoActive — apply with no Active tracking.
  uint64_t MeshApplyDropNoActive{0};
  /// Era15 TD-049: CPU replace published before FreeChunk when GPU-only drawable.
  uint64_t MeshReplaceHoleAvoided{0};
  /// A34: ArtifactManifest reject / first-accept (empty-world hot-fix).
  uint64_t PubRejectLightInvalid{0};
  uint64_t PubRejectSourceMismatch{0};
  uint64_t PubRejectSourceMismatchDelta{0};
  uint64_t PubRejectOther{0};
  uint64_t PubAcceptFirstPublish{0};
  /// Final mesh schedule/drain after TickMeshEmerge (MeshWorkAdmission SoT).
  int MeshScheduleFinal{0};
  int MeshDrainFinal{0};
  int MeshAdmissionMode{0};
  /// Frames where SoftDefer FOV+pending applied a Capture budget floor (cumulative).
  uint64_t SoftDeferCaptureFloorHits{0};
  /// SoftDefer/rim FirstMesh ticket retargeted from focus to MissCx/Cz (cumulative).
  /// Legacy total = SoftDeferIngressWitnessN + SoftDeferCaptureRetargetN.
  uint64_t SoftDeferWitnessRetarget{0};
  /// FZ2.7-P15a: Capture floor real pin retarget (Site B) — observe only.
  uint64_t SoftDeferCaptureRetargetN{0};
  /// FP-A3: Site B retarget blocked by witness pin hold (per frame).
  uint64_t SoftDeferCaptureRetargetBlockedN{0};
  /// R1-A: AdmitFocusVisibleMissing candidates vs slices marked dirty.
  int AdmitCandidatesN{0};
  int AdmitMarkedN{0};
  /// R1-B: worker capture pipeline telem.
  int MeshPendingCaptureN{0};
  int MeshScheduleRetryAfterCaptureN{0};
  int MeshWorkerInflightN{0};
  int MeshPendingCaptureReadyN{0};
  int MeshPendingCaptureStaleN{0};
  int MeshPendingCaptureMaxAge{0};
  int MeshDegradedCaptureN{0};
  /// FP-B3: ColumnFlow ticketed VB consume enqueue count.
  int TicketedVbConsumeN{0};
  /// FP-A4: frames in cruise Warm carve-out from HoleDrain starvation.
  int AdmissionCarveOutFrames{0};
  /// FP-G0: per-frame carve-out flag (0/1), not cumulative.
  int AdmissionCarveOut{0};
  /// FP-C2: skylight seed at commit count.
  int SeedAtCommitN{0};
  /// FP-C2: StreamingPressure level 0=green 1=yellow 2=red.
  int BackpressureLevel{0};
  /// Last witness MissHoriz when SoftDeferWitnessRetarget fired (0 if focus).
  int SoftDeferWitnessHoriz{0};
  /// FZ2.7-P12 C0: SoftDefer Capture pin age (frames).
  int SoftDeferCapturePinAge{0};
  /// Miss Ownership SLA P1: consecutive hold frames on same undrawn witness.
  int MissOwnerStableFrames{0};
  /// Miss Ownership SLA P1: Capture witness hop count (session).
  int MissOwnerHopN{0};
  /// Empty SoftDefer placeholders seen by undrawn heal this frame (A2 smoke).
  int SoftDeferEmptyPlaceholderN{0};
  /// Era38: SoftDefer empty coords with horiz<=2 (previous frame until scan).
  int SoftDeferEmptyNearN{0};
  /// Stuck pattern: HasGreedy && !Drawable && !Dirty && horiz>1.
  int SoftDeferEmptyStuckN{0};
  int SoftDeferEmptyStuckCx{0};
  int SoftDeferEmptyStuckCy{0};
  int SoftDeferEmptyStuckCz{0};
  int SoftDeferEmptyStuckHoriz{0};
  int SoftDeferEmptyStuckDefer{0};
  /// Era24: max SoftDefer empty age (frames) seen this tick.
  int SoftDeferEmptyAgeMaxFrames{0};
  /// Phase 5.3: empty-column backlog + abort/skip latches.
  int EmptyBacklogN{0};
  int PhaseAbortHeavy{0};
  bool MeshAbortProgressGranted{false};
  bool MeshAsyncCritical{false}, MeshAsyncExceeded{false};
  double MeshAsyncCriticalMs{0.0};
  int MeshAsyncBudget{0}, MeshAsyncConsumed{0}, MeshAsyncCompleted{0};
  int SkipEmptyEmerge{0};
  int AbortScheduleFinal{0};
  int AbortDrainFinal{0};
  /// Era24: SoftDefer empty coords with ColumnFlow FirstMesh Contains.
  int SoftDeferEmptyOwnedN{0};
  /// Phase 5.5.0b: sticky latch — soft_force settle with visibility_debt>0.
  int EnterSettleSoftForceWithDebt{0};
  /// A35 R0: MeshWarmup wall/tick timeout exited while MeshService dirty>0.
  int MeshWarmupTimeoutDirtyResidual{0};
  /// A35 R0: soft settle blocked because MeshService dirty residual high.
  int EnterSoftSettleBlockedDirtyResidual{0};
  /// A35 R0: dirty count sampled at MeshWarmup timeout / soft-settle block.
  int EnterMeshDirtyResidualN{0};
  /// Era24: SoftDefer empty publish avoided (Hide⇒Ticket), cumulative.
  uint64_t SoftDeferEmptyPublishAvoided{0};
  /// SoftDeferHeld side-set size (outside-focus !Drawable FirstMesh).
  int SoftDeferHeldN{0};
  /// R4.5.2: max SoftDeferHeldAge across Held set.
  int SoftDeferHeldAgeMax{0};
  double CommitMeshMs{0.0};
  double CommitApplyMs{0.0};
  double CommitSealMs{0.0};
  /// Time spent finding the terrain surface for altitude-adaptive fog.
  double AltitudeSurfaceQueryMs{0.0};
  /// FZ2.6-P0-A: raw VB before hysteresis publish.
  int VisibleBlackFocusRawN{0};
  double MeshSyncMs{0.0};
  double MeshSnapshotMs{0.0};
  /// Wall time spent in RebuildChunkImmediate this frame (inside MeshEmergeMs).
  double MeshImmediateMs{0.0};
  int MeshImmediateCount{0};
  /// WindowManager::Update split (outside PhysicsStepMs).
  double ViewsMs{0.0};
  double BlockInputMs{0.0};
  /// Break UX diagnostics (per-frame event counts; reset each Update).
  int BreakCompleteN{0};
  int BreakInflightRaceN{0};
  int BreakDarkFaceN{0};
  int AutosaveSkippedTickN{0};
  /// DigSeam: P2-demoted face remesh queue (per-frame after drain).
  int DigSeamPendingN{0};
  int DigSeamRemeshN{0};
  /// Stand rim heal (manual 131827): stale-wave cols / Dirty / calm Imm.
  int StaleRepairWaveN{0};
  int StandRimImmN{0};
  /// RebuildDirtyChunksWithStats wall (sync fill + schedule + apply drain).
  double MeshDirtyTickMs{0.0};
  /// Time before the policy-prune passes inside RebuildDirtyChunksWithStats.
  double MeshDirtyPrePruneMs{0.0};
  /// Cruise wall A1: time inside dirty policy-prune passes.
  double MeshDirtyPruneMs{0.0};
  int MeshDirtyPruneN{0};
  double MeshDirtySortMs{0.0};
  double MeshDirtyDrainMs{0.0};
  int MeshDirtyDrainN{0};
  double MeshDirtyScheduleMs{0.0};
  /// Published neighbor meshes awaiting/remeshed after input dependency change.
  int MeshDependencyQueuedN{0};
  int MeshDependencyAppliedN{0};
  int MeshDependencyBacklogN{0};
  int MeshDirtyScheduleOkN{0};
  int MeshDirtyScheduleOkFmN{0};
  int MeshDirtyScheduleOkRemeshN{0};
  int MeshDirtyScheduleSkipN{0};
  /// FZ2.7-P9: Dirty schedule skip breakdown (locked ≈ inflight/gpu).
  int MeshDirtyScheduleSkipPipelineN{0};
  int MeshDirtyScheduleSkipSnapshotN{0};
  double CaptureSnapshotCostEmaMs{0.0};
  int MeshSnapshotRefreshCreditsInitialN{0};
  int MeshSnapshotRefreshCreditsRemainingN{0};
  int FirstMeshCaptureReserveRemainingN{0};
  int MeshSnapshotFirstMeshRefreshDefersN{0};
  int MeshSnapshotRemeshRefreshDefersN{0};
  int MeshSnapshotDeferPipelineBytesN{0};
  int MeshSnapshotDeferMissingBandN{0};
  int MeshSnapshotDeferDependencyN{0};
  int MeshSnapshotDeferPublicationN{0};
  int MeshSnapshotDeferStoreCommitN{0};
  int MeshDirtyScheduleSkipSoftDeferN{0};
  int MeshDirtyScheduleSkipLockedN{0};
  int MeshDirtyScheduleSkipOrphanN{0};
  int MeshDirtyScheduleSkipRemeshStarveN{0};
  int MeshDirtyScheduleSkipOtherN{0};
  uint64_t FreeChunkLiveN{0};
  double MeshDirtySyncMs{0.0};
  int MeshDirtySyncN{0};
  double MeshAsyncDrainMs{0.0};
  int MeshCaptureStoreHitN{0};
  int MeshCaptureStoreMissN{0};
  int MeshCaptureStoreEntriesN{0};
  uint64_t MeshCaptureStoreStaleEvictionsN{0};
  uint64_t MeshCaptureStoreCapacityEvictionsN{0};
  uint64_t MeshCaptureStorePressureEvictionsN{0};
  uint64_t MeshSnapshotPendingBytes{0};
  int DirtyTouchN{0};
  int DirtyRevisitSameN{0};
  int DirtyFmN{0};
  int DirtyRemeshN{0};
  /// Real CountUnfinishedVisualNear invocations this frame (not prep hooks).
  int PrepUnfinishedCallsN{0};
  /// Cruise wall P3: full O(R²) unfinished rescans vs incremental hits.
  int PrepUnfinishedFullN{0};
  int PrepUnfinishedIncrementalN{0};
  /// UnfinishedVisualCache: pure hit (no dirty recheck) vs NoteDirty overflow.
  int UnfinishedCacheHitN{0};
  int UnfinishedCacheOverflowN{0};
  int FirstMeshScheduleCap{0};
  int FirstMeshScheduleEffectiveCap{0};
  /// Legacy aggregate includes GpuExtractInFlight and overlaps PendingGpuN.
  int MeshPipelineAsyncInFlightN{0};
  int MeshPipelineAsyncBuilderInFlightN{0};
  int MeshPipelineCapturePendingN{0};
  int MeshPipelineCompletedWaitingN{0};
  int MeshPipelineOutstandingN{0};
  int MeshPipelineOutputHeadroomN{0};
  int MeshPipelineBackpressureActive{0};
  /// Bit 0: near/at soft-threshold; bit 1: requested output exceeds pool.
  int MeshPipelineBackpressureReason{0};
  int MeshPipelineScheduleRequestedN{0};
  int MeshPipelineAdmissionScheduleCapN{0};
  int MeshPipelineAvailableScheduleCapN{0};
  int MeshPipelineScheduleAfterCapN{0};
  int MeshPipelineFirstMeshCapN{0};
  int MeshPipelineRemeshCapN{0};
  int RemeshScheduleCap{0};
  /// Dual-lane Cap1 starve telem (0=None,1=Cap1YieldFm,2=Cap1YieldRemesh,3=NoDemand).
  int ScheduleLaneStarveReason{0};
  /// FZ2.7-P13 R5: lit-settle remesh protect armed this frame (0/1).
  int RemeshProtectLitSettleN{0};
  /// Player block/world position for cruise SLA (perf jsonl).
  float PlayerX{0.0f};
  float PlayerY{0.0f};
  float PlayerZ{0.0f};
  /// TickMeshEmerge wall before RebuildDirtyChunksWithStats (prep/idle/cold).
  double MeshEmergePrepMs{0.0};
  /// I5 prep sub-timers (ms) inside MeshEmergePrepMs.
  double MeshEmergePrepMissingMs{0.0};
  /// Legacy bucket name: SoftDefer setup + pending/dirty/black scans in emerge.
  /// Prefer PrepPendingLightMs / PrepBlackStickyMs / PrepDirtyCountMs.
  double MeshEmergePrepUnfinishedMs{0.0};
  double MeshEmergePrepStickyMs{0.0};
  double MeshEmergePrepDropDirtyMs{0.0};
  double MeshEmergePrepOtherMs{0.0};
  /// Perf-root P1: explicit prep self (total - accounted); OtherMs aliases this.
  double MeshEmergePrepSelfMs{0.0};
  double PrepRecoverMs{0.0};
  /// Arch roadmap: emerge prep sub-timers (inside prep_other breakdown).
  double PrepAdmissionMs{0.0};
  double PrepScheduleClampMs{0.0};
  double PrepSoftdeferPolicyMs{0.0};
  double PrepIsolatedMissMs{0.0};
  double PrepRefreshPressureMs{0.0};
  /// I9-A: RefreshStreamingPressure sub-timers (sum ≈ PrepRefreshPressureMs).
  double PrepRefreshMissMs{0.0};
  /// Nested miss-path timings to attribute focus-boundary readiness spikes.
  double PrepRefreshMissRadiusQueryMs{0.0};
  double PrepRefreshScreenRayProbeMs{0.0};
  double PrepRefreshFindNearestMs{0.0};
  double PrepRefreshMissOtherMs{0.0};
  double PrepRefreshPendingMs{0.0};
  double PrepRefreshStickyMs{0.0};
  double PrepRefreshUnfinishedMs{0.0};
  double PrepRefreshVbMs{0.0};
  double PrepRefreshDarkfaceMs{0.0};
  double PrepRefreshFacingMs{0.0};
  /// I12-B1: RefreshStreamingPressure untimed sub-timers.
  double PrepRefreshDirtyMs{0.0};
  double PrepRefreshPressureEvalMs{0.0};
  /// I14b-A: CountVisibleBlackFocusMeshes full scan only.
  double PrepRefreshVbRawMs{0.0};
  /// I14b-A: PrepRefreshPressureMs minus sum(sub-timers).
  /// Deprecated alias kept for JSON compat; prefer PrepRefreshSelfMs.
  double PrepRefreshGapMs{0.0};
  /// Perf-root P1: explicit parent self-time (total - accounted children).
  double PrepRefreshSelfMs{0.0};
  /// R4.2: HasMissingGreedyMesh walks in UpdateStreaming.
  double PrepRefreshHasMissingMs{0.0};
  /// R4.5.1: Refresh body between unfinished and darkface (VB / pressure latch).
  double PrepRefreshBodyMs{0.0};
  /// Phase5 S0: untimed glue windows inside RefreshStreamingPressure.
  double PrepRefreshSetupMs{0.0};
  /// Phase5 setup micro-timers (sum ≈ PrepRefreshSetupMs).
  double PrepRefreshSetupFocusMs{0.0};
  double PrepRefreshSetupCaptureMs{0.0};
  double PrepRefreshSetupProbeMs{0.0};
  double PrepRefreshInputFillMs{0.0};
  double PrepRefreshDietFlagsMs{0.0};
  /// Phase5 S0: emerge mid-body timers (inside MeshEmergePrepMs).
  double PrepWarmupMs{0.0};
  double PrepSoftdeferPreMs{0.0};
  double PrepDirtyThrashMs{0.0};
  double PrepSchedulePolicyMs{0.0};
  /// Nested inside PrepSchedulePolicyMs: coalesced DropRemesh pass.
  double PrepDropRemeshMs{0.0};
  /// Nested inside PrepSchedulePolicyMs: CancelAsyncInFlightKeepDirty flush.
  double PrepCancelAsyncMs{0.0};
  double PrepPostAdmitDrainMs{0.0};
  double PrepHoleForceMs{0.0};
  /// Residual of PrepSchedulePolicyMs after attributed nested substages.
  double PrepSchedOtherMs{0.0};
  /// Phase5 S2/S3b: stream deadline cuts (Refresh / TickMeshEmerge prep).
  int PrepRefreshDeadlineHit{0};
  int PrepDeadlineHit{0};
  /// Phase5 S3: coalesce counters (FindNearest / DrainIdle / DropRemesh requests).
  int PrepFindNearestN{0};
  int PrepDrainIdleN{0};
  int PrepDropRemeshN{0};
  int PrepCancelAsyncN{0};
  /// 1 when cadence/force ran schedule heavy walks this frame.
  int PrepHeavyWalkN{0};
  /// I12-A7: focus dirty ring cache reconcile drift (audit).
  int FocusDirtyReconcileDelta{0};
  /// I12-A0: rim witness latched without visual holes.
  int RimWitnessLatched{0};
  /// R3.3: rim hole pressure SoT (separate from perf diet).
  int RimHolePressure{0};
  /// R3.3: rim perf diet active this frame.
  int RimPerfDiet{0};
  /// I12-D3: witness re-probe when pinned schedule stalls.
  int MissWitnessRetargetN{0};
  /// I10-A2: stop-phase VB drain telemetry.
  int StopVbDrainFrames{0};
  int StopVbStuckFrames{0};
  /// I10-C1: miss witness stuck runtime telemetry.
  int MissWitnessAgeFramesReport{0};
  int MissStuckRunFrames{0};
  /// Phase 5.7.2: Dirty/FM remesh under miss when PendingGpu empty.
  int MissWitnessRemeshN{0};
  /// I11-A2: miss stuck with schedule_ok but no drawable witness.
  int MissCompletionStuckFrames{0};
  int MissSlaKickN{0};
  /// I18-C1: ColumnFlow drain inside emerge prep.
  double PrepColumnFlowDrainMs{0.0};
  /// I10-D1: Pass1 skip outside focus FirstMesh walk.
  int MeshDirtyScheduleSkipOutsideFocusFmN{0};
  /// I10-D3: FM consumer starved soften active this frame.
  int FmConsumerStarvedActive{0};
  double PrepBlackStickyMs{0.0};
  double PrepDirtyCountMs{0.0};
  double PrepSoftdeferSetupMs{0.0};
  /// SoftDefer empty candidate collect (after prep_softdefer_setup).
  double SoftdeferEmptyScanMs{0.0};
  /// SoftDefer empty seam remesh + ownership apply.
  double SoftdeferEmptyOwnMs{0.0};
  int GenBacklogTotal{0};
  int KeepCols{0};
  int VisualCols{0};
  /// Focus-ring column census by authoritative visual-readiness reason.
  int FocusVisualTerrainIncompleteN{0};
  int FocusVisualStickyRemeshN{0};
  int FocusVisualStaleDarkN{0};
  int FocusVisualMissingMeshN{0};
  MeshRadiusDiagnostics MeshRadii;
  int FocusVisualNotReadyStateN{0};
  int FocusVisualFaceDebtN{0};
  int FocusVisualReadyN{0};
  /// Diagnostic voxel/mesh census; sampled every 24 frames with visual trace.
  int FocusDataCensusValid{0};
  uint64_t FocusDataSampleAgeFrames{0};
  int FocusDataSolidSliceN{0};
  int FocusDataAirSliceN{0};
  int FocusDataAbsentSliceN{0};
  int FocusDataNonAirVoxelN{0};
  int FocusDataBandSolidSliceN{0};
  int FocusDataBandSolidMeshN{0};
  int FocusDataBandSolidSatisfyingN{0};
  int FocusDataBandSolidAcceptedEmptyN{0};
  int FocusDataBandSolidPendingMeshN{0};
  int FocusDataBandSolidPendingWorkN{0};
  int FocusDataBandSolidUnownedN{0};
  int FocusDataBandSolidUnresolvedNoWorkN{0};
  /// Exclusive ColumnEmergeState bump denials this frame (competing producer).
  int ColumnBumpDenied{0};
  /// ColPipe P1: ColumnFlow ExclusiveRank upgrades this frame.
  int ColumnFlowUpgradeN{0};
  /// ColumnFlow tickets actually dispatched by DrainBudget this frame.
  int ColumnFlowDrainedN{0};
  /// Peak queue pressure sampled at ColumnFlow drain entry this frame.
  int ColumnFlowQueueLiveN{0};
  int ColumnFlowQueueStaleHeapN{0};
  int ColumnFlowProbedN{0};
  double ColumnFlowPostDeadlineUnitMsMax{0.0};
  int ColumnFlowDrainRequestN{0};
  int ColumnFlowCriticalUnitsAtEntryN{0};
  int ColumnFlowCriticalUnitsAtExitN{0};
  int ColumnFlowLiveFirstMeshN{0};
  int ColumnFlowLiveSeamN{0};
  int ColumnFlowLivePromoteN{0};
  int ColumnFlowProbedFirstMeshN{0};
  int ColumnFlowProbedSeamN{0};
  int ColumnFlowProbedPromoteN{0};
  int ColumnFlowDispatchedFirstMeshN{0};
  int ColumnFlowDispatchedSeamN{0};
  int ColumnFlowDispatchedPromoteN{0};
  double ColumnFlowDispatchFirstMeshMsMax{0.0};
  double ColumnFlowDispatchSeamMsMax{0.0};
  double ColumnFlowDispatchPromoteMsMax{0.0};
  int ColumnMeshingN{0};
  int ColumnJobMeshingN{0};
  /// Q6 Decide* shadow parity (cumulative) — cutover SoT, not Sync stage spam.
  int ColumnRecordShadowMismatchN{0};
  /// Q6 last focus-ring comparison (0..ring), or -1 when unmeasured.
  int ColumnRecordShadowStageDisagreeN{-1};
  /// A32 S2: UChunkRenderDemandStore::StopConverged (1=true, 0=false).
  int DemandStopConverged{0};
  /// A38 R1: unsatisfied demand class counts (last sample).
  int DemandUnsatGeom{0};
  int DemandUnsatLight{0};
  int DemandUnsatFace{0};
  int DemandUnsatCoverage{0};
  int DemandUnsatRetain{0};
  int FocusChunkX{0};
  int FocusChunkZ{0};
  /// Missing mesh in focus (alias of VisualHoles). Dark/light debt are separate.
  int NearFocusHoles{0};
  /// Missing GreedyCache in focus (visual holes only).
  int VisualHoles{0};
  int VisualHoleCx{0}, VisualHoleCy{0}, VisualHoleCz{0};
  /// Scheduler pressure includes short holds and stale, still drawable meshes.
  int NearMeshRepairPressure{0};
  /// Missing-mesh radius query was invoked this frame; it may hit a memo.
  int NearFocusHoleProbeRan{0};
  /// Query result: 1 = missing mesh, 0 = no missing mesh, -1 = not sampled.
  /// An invoked query is not guaranteed to scan current mesh state.
  int NearFocusHoleProbeResult{-1};
  /// The query returned its memoized answer (1) rather than scanning chunks.
  int NearFocusHoleProbeMemoHit{0};
  /// Coordinate returned by the same radius scan/memo as ProbeResult.
  int NearFocusHoleProbeWitnessValid{0};
  int NearFocusHoleProbeWitnessCx{-1};
  int NearFocusHoleProbeWitnessCy{-1};
  int NearFocusHoleProbeWitnessCz{-1};
  /// State sampled for the exact coordinate returned by the radius query.
  /// These eight flags only hold -1 (unsampled), 0 or 1. Keep them compact
  /// so recording a second witness does not grow the fixed world storage.
  int16_t NearFocusHoleProbeWitnessResident{-1};
  int16_t NearFocusHoleProbeWitnessHasMesh{-1};
  int16_t NearFocusHoleProbeWitnessSatisfying{-1};
  int16_t NearFocusHoleProbeWitnessDirty{-1};
  int16_t NearFocusHoleProbeWitnessBuildInFlight{-1};
  int NearFocusHoleProbeWitnessSoftDeferHeld{-1};
  int NearFocusHoleProbeWitnessGeometryDebt{-1};
  int NearFocusHoleProbeWitnessRepairableDebt{-1};
  int NearFocusHoleProbeWitnessFlowTicketValid{-1};
  int NearFocusHoleProbeWitnessFlowTicketKind{-1};
  int NearFocusHoleProbeWitnessFlowTicketPriority{-1};
  int NearFocusHoleProbeWitnessColumnJobStage{-1};
  uint64_t NearFocusHoleProbeWitnessIncarnation{0};
  uint64_t NearFocusHoleProbeWitnessContentRevision{0};
  uint64_t NearFocusHoleProbeWitnessLightRevision{0};
  uint64_t NearFocusHoleProbeWitnessMeshRevision{0};
  uint64_t NearFocusHoleProbeWitnessInflightSourceRevision{0};
  /// One raw missing-mesh witness tracked until ready or past fog range.
  int NearFocusTrackedWitnessValid{0};
  int NearFocusTrackedWitnessCx{-1};
  int NearFocusTrackedWitnessCy{-1};
  int NearFocusTrackedWitnessCz{-1};
  int NearFocusTrackedWitnessAgeFrames{0};
  float NearFocusTrackedWitnessDistanceBlocks{-1.0f};
  /// 0 inactive, 1 tracked outside fog, 2 tracked inside fog while unready.
  int NearFocusTrackedWitnessOutcome{0};
  int NearFocusTrackedWitnessResident{-1};
  int NearFocusTrackedWitnessHasMesh{-1};
  int NearFocusTrackedWitnessSatisfying{-1};
  int NearFocusTrackedWitnessDirty{-1};
  int NearFocusTrackedWitnessBuildInFlight{-1};
  int NearFocusTrackedWitnessGeometryDebt{-1};
  int NearFocusTrackedWitnessFlowTicketValid{-1};
  int NearFocusTrackedWitnessColumnJobStage{-1};
  /// Event pulse: 1 entered fog unready, 2 resolved before fog, 3 resolved
  /// after entering fog, 4 left fog unready.
  int NearFocusTrackedWitnessOutcomeEvent{0};
  double NearFocusTrackedWitnessSampleMs{0.0};
  /// NearMeshRepairPressure held without a positive raw probe this frame.
  int NearFocusHolesLatched{0};
  /// Missing mesh or dark/unlit preview in focus (render contract).
  int UnfinishedVisual{0};
  /// PendingLightBeforeMesh in focus (light debt, not visual holes).
  int LightDebt{0};
  /// Count of focus columns with missing mesh (0..N).
  int FocusMissingMesh{0};
  /// Nearest missing slice witness (valid only when FocusMissingMesh!=0).
  int MissCx{0};
  int MissCy{0};
  int MissCz{0};
  int MissHoriz{0};
  /// Exact nearest-miss column owner/state snapshot for renderer triage.
  /// Ticket kind and job stage are -1 when no focus miss was sampled.
  int FocusMissFlowTicketKind{-1};
  int FocusMissFlowTicketPriority{0};
  int FocusMissColumnJobStage{-1};
  int FocusMissMeshDirty{0};
  int FocusMissBuildInFlight{0};
  int FocusMissSatisfyingMesh{0};
  /// Same-frame focus miss lifecycle when the near-focus visual proxy is set.
  int FocusProxyMissCx{-1};
  int FocusProxyMissCy{-1};
  int FocusProxyMissCz{-1};
  int FocusProxyFlowTicketKind{-1};
  int FocusProxyFlowTicketPriority{0};
  int FocusProxyColumnJobStage{-1};
  int FocusProxyMeshDirty{0};
  int FocusProxyBuildInFlight{0};
  int FocusProxySatisfyingMesh{0};
  int FocusProxyGeometryDebt{0};
  int FocusProxyRepairableGeometryDebt{0};
  /// Current miss witness came from a camera screen-ray opaque voxel hit.
  int MissScreenRayCandidate{0};
  /// Selection-time mesh state for the exact screen-ray candidate. -1 means
  /// no candidate or inconsistent ray samples for that chunk in this frame.
  int MissScreenRaySelectedStateValid{0};
  int MissScreenRaySelectedSatisfying{-1};
  int MissScreenRaySelectedRepairableGeometryDebt{-1};
  /// Count of focus columns with mesh but no sky light sample.
  int FocusDarkMesh{0};
  /// Era39 A4: pending-dark (hidden until lit) vs sticky remesh (preview class).
  int FocusDarkMeshHidden{0};
  int FocusDarkMeshPreview{0};
  /// Drawable first meshes shown with ambient fallback while light settles.
  int FocusProvisionalLightPreview{0};
  /// Pending-light + sticky black preview columns in focus (subset of dark).
  int FocusPendingDark{0};
  int FocusStickyRemesh{0};
  /// Era16 TD-052: focus columns with drawable stale/fully-dark mesh (user black).
  int VisibleBlackFocusN{0};
  /// Subset of VisibleBlackFocusN without Flow Contains / Progress / Sticky.
  int VisibleBlackNoTicketN{0};
  /// Era17: VB with Contains ∨ Dirty/Inflight/PendingLight ∨ Sticky.
  int VisibleBlackProgressN{0};
  /// Era17: VB with Contains but no Dirty/Inflight/PendingLight (queued stall).
  int VisibleBlackStalledN{0};
  /// Q2: VB attribution — stale dark mesh with lit field (not fully-dark column).
  int VisibleBlackStaleLitN{0};
  /// Q2: fully-dark column with ticket / progress / sticky repair activity.
  int VisibleBlackFullyDarkRepairN{0};
  /// Q2: fully-dark column without ticket (includes pending-light preview).
  int VisibleBlackFullyDarkNoTicketN{0};
  /// Q2: fully-dark column with ticket but no progress / sticky yet.
  int VisibleBlackFullyDarkStalledN{0};
  /// Q2: fully-dark column with no repair path (candidate legal cave).
  int VisibleBlackLegalDarkN{0};
  /// Q2: UnfinishedVisual==0 but VisibleBlackFocusN>0 at publish (census mismatch).
  int VisibleBlackCensusMismatch{0};
  /// G1-P3 / A10: frames since MissingResident / StaleVertexLight debt last cleared.
  int OldestMissingResidentAgeFrames{0};
  int OldestStaleVertexLightAgeFrames{0};
  int DebtAgeGrewWithScheduleN{0};
  /// Pending+dirty scheduler pressure (SoftDefer Capture / ingress only).
  int FocusPressure{0};
  /// Dirty mesh chunks inside focus radius (lit-but-dirty remesh debt).
  int FocusDirtyChunks{0};
  /// Unfinished focus columns ahead of movement/view forward (dot >= 0).
  int FocusUnfinishedAhead{0};
  /// Unfinished focus columns behind movement/view forward (dot < 0).
  int FocusUnfinishedBehind{0};
  /// Comma-separated (cx,cz) for focus pending columns (telemetry only).
  std::string PendingFocusCols;
  /// Memory budget fill / pressure (Era 12).
  int MeshCompletedN{0};
  int MeshCompletedCap{0};
  uint64_t MeshCompletedDiscarded{0};
  int DirtyN{0};
  /// Cruise Capture SoT: effective bg cap / Y-band cy this DrainRelightQueues.
  int CaptureBgCapN{0};
  int CaptureBandCy{0};
  /// N04 autopsy: sample of FullyDark stalled columns (≤8) ticket/PendingLight.
  int StalledSampleN{0};
  int StalledSampleHasTicketN{0};
  /// FZ2.7-P9: one-shot MarkMissing on LitReady slim path.
  int MarkMissingPrimaryN{0};
  /// FZ2.7-B5: ChunkHasStaleDarkFaces calls during Apply (target 0).
  int StaleProbeCallsN{0};
  /// StickyRemeshAfterLight insert/erase reasons (per frame).
  int StickyInsertStaleAfterApplyN{0};
  int StickyInsertSeamN{0};
  int StickyInsertOtherN{0};
  int StickyErasePendingClearN{0};
  int StickyErasePrunedFarN{0};
  int StickyEraseRemeshCommitN{0};
  int StickyEraseOtherN{0};
  /// Era46: RAA commit scheduled MarkDirty (not PreferKick).
  uint64_t RaaCommitMarkDirtyN{0};
  /// Era46: MarkDirty mid-flight deferred into RemeshAfterApply.
  uint64_t MarkDirtyToRaaN{0};
  /// Era47 P0: Dirty schedule skipped because async InFlight (cumulative).
  uint64_t DirtyScheduleSkipInflightN{0};
  /// A21 P2: ChunkRenderDemand AlreadySatisfied skips (no false Dirty progress).
  uint64_t DemandAlreadySatisfiedSkipN{0};
  uint64_t DemandReconcileMismatchN{0};
  uint64_t DemandShadowMismatchN{0};
  uint64_t VisualObligationShadowSampleN{0};
  uint64_t VisualObligationShadowMismatchN{0};
  /// Init-bound backend names (mesher/store/cull).
  std::string BackendMesher{"cpu_greedy"};
  std::string BackendStore{"cpu_staging"};
  uint64_t CrossBatchCount{0};
  uint64_t CpuAabbWouldOn{0};
  uint64_t EditImmediateN{0};
  uint64_t EditDirtyN{0};
  uint64_t EditNeighborPendingFrames{0};
  double PoolFenceWaitMs{0.0};
  /// A01 retire queue size after poll (pending+retired awaiting reclaim).
  int PoolRetiredPendingN{0};
  /// Per-frame Consume* from vertex pools (reclaim/timeout/bump).
  uint64_t PoolRetiredReclaimedN{0};
  uint64_t PoolFenceTimeoutN{0};
  uint64_t PoolReserveBumpN{0};
  /// N01: incomplete material set on dirty publish (frustum/filtered refs class).
  uint64_t PublicationIncompleteMaterialN{0};
  /// N01: pool OOM retain (UploadBatch / group).
  uint64_t PublicationOomRetainN{0};
  /// N01 autopsy: publish table changed without any_fresh group commit.
  uint64_t PubVerChangedWithoutFreshN{0};
  /// N01 autopsy: max (mesh_revision_arg − cache.meshRevision) this frame.
  uint64_t PassMeshRevLagMax{0};
  /// Audit R03 honest: packed about to draw while MDI resident still owns coord
  /// (true dual-backend same surface). Not an alias of PassPackedWithoutMdi*.
  int PassDualBackendSameCoordN{0};
  /// Honest wrong-tex: Replace same geom size with different blockId this frame.
  int PublicationMaterialBlockIdFlipN{0};
  uint64_t ChunkMeshedUnlit{0};
  /// Era39 A4: Type A split — hidden (pending-dark) vs sticky preview.
  uint64_t ChunkMeshedUnlitHidden{0};
  uint64_t ChunkMeshedUnlitPreview{0};
  uint64_t ChunkNotReady{0};
  /// Nearest non-bottom greedy vertex with sky+block light==0 near camera (diag).
  int DarkFaceNearN{0};
  /// Subset of DarkFaceNearN: mesh dark but light-field currently lit (repairable).
  int DarkFaceStaleNearN{0};
  /// Subset: mesh dark and light-field also 0 (world edge / cave / unloaded).
  int DarkFaceVoidNearN{0};
  int DarkFaceBlockX{0};
  int DarkFaceBlockY{0};
  int DarkFaceBlockZ{0};
  int DarkFaceChunkX{0};
  int DarkFaceChunkY{0};
  int DarkFaceChunkZ{0};
  int DarkFaceBlockId{0};
  int DarkFaceIndex{0};
  double DarkFaceDist{0.0};
  int MemoryPressure{0};
  int KeepMarginEff{0};
  uint64_t BufferExpandEvents{0};
};

} // namespace cutum
