#include "World/Streaming/WorldStreaming.h"

#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/EmptyBacklogPolicy.h"
#include "World/Streaming/InputFirstPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/View/IUWorldCameraView.h"
#include <algorithm>
#include <chrono>

namespace cutum
{

namespace
{

void ResetStreamingPhaseTelemetry(PhysicsTelemetry &t)
{
  t.StreamMs = 0.0;
  t.StreamerUpdateMs = 0.0;
  t.StreamerUnloadMs = 0.0;
  t.StreamerKeepShellMs = 0.0;
  t.StreamerPrefetchAheadMs = 0.0;
  t.UpdateStreamingMs = 0.0;
  t.AsyncChunkSystemsMs = 0.0;
  t.AsyncChunkPreSchedulerMs = 0.0;
  t.AsyncChunkSchedulerTickMs = 0.0;
  t.AsyncChunkPostSchedulerMs = 0.0;
  t.AsyncChunkIoDrainMs = 0.0;
  t.AsyncChunkIoTickWallMs = 0.0;
  t.AsyncChunkIoUnattributedMs = 0.0;
  t.AsyncChunkIoLightFlagsResultDrainMs = 0.0;
  t.AsyncChunkIoQueueSnapshotMs = 0.0;
  t.AsyncChunkIoDiscardCancelledMs = 0.0;
  t.AsyncChunkIoResultSelectionMs = 0.0;
  t.AsyncChunkIoResultSelectionMutexWaitMs = 0.0;
  t.AsyncChunkIoResultSelectionMutexHeldMs = 0.0;
  t.AsyncChunkIoResultProcessingMs = 0.0;
  t.AsyncChunkIoWorldApplyMs = 0.0;
  t.AsyncChunkIoColumnFinalizeMs = 0.0;
  t.AsyncChunkIoResultRequeueMs = 0.0;
  t.AsyncChunkIoResultRequeueMutexWaitMs = 0.0;
  t.AsyncChunkIoResultRequeueMutexHeldMs = 0.0;
  t.AsyncChunkIoLoadResultPushMutexWaitMs = 0.0;
  t.AsyncChunkIoLoadResultPushMutexHeldMs = 0.0;
  t.AsyncChunkIoLoadResultPushMutexWaitMaxMs = 0.0;
  t.AsyncChunkIoLoadResultPushMutexHeldMaxMs = 0.0;
  t.AsyncChunkIoSaveDrainMs = 0.0;
  t.AsyncChunkIoLightFlagsSaveMs = 0.0;
  t.AsyncChunkIoLightFlagsSnapshotMs = 0.0;
  t.AsyncChunkIoLightFlagsEnqueueMs = 0.0;
  t.AsyncChunkIoLoadResultPushN = 0;
  t.AsyncChunkIoCancelledDiscardN = 0;
  t.AsyncChunkIoReadyLoadsBeforeN = 0;
  t.AsyncChunkIoSelectedLoadsN = 0;
  t.AsyncChunkIoProcessedLoadsN = 0;
  t.AsyncChunkIoRequeuedLoadsN = 0;
  t.AsyncChunkIoAppliedSlicesN = 0;
  t.AsyncChunkIoSavesProcessedN = 0;
  t.AsyncChunkIoLoadPendingJobsN = 0;
  t.AsyncChunkIoLoadActiveJobsN = 0;
  t.AsyncChunkIoLoadWorkersN = 0;
  t.AsyncChunkIoBackgroundPendingJobsN = 0;
  t.AsyncChunkIoBackgroundActiveJobsN = 0;
  t.AsyncChunkIoBackgroundWorkersN = 0;
  t.AsyncChunkIoLoadResultQueueDepthN = 0;
  t.AsyncChunkIoSaveResultQueueDepthN = 0;
  t.AsyncChunkIoApplyTimeBudgetHit = 0;
  t.AsyncIoMs = 0.0;

  t.RelightDrainMsPrev = t.RelightDrainMs;
  t.RelightApplyMsPrev = t.RelightApplyMs;
  t.RelightApplyLightMsPrev = t.RelightApplyLightMs;
  t.RelightApplyInstallMsPrev = t.RelightApplyInstallMs;
  t.RelightApplyNPrev = t.RelightApplyN;
  t.ApplyBindingPrev = t.ApplyBinding;
  t.RelightFifoDropNPrev = t.RelightFifoDropN;
  t.RelightFifoPinDropNPrev = t.RelightFifoPinDropN;
  t.RelightDrainMs = 0.0;
  t.RelightCaptureMs = 0.0;
  t.RelightCaptureLockWaitMs = 0.0;
  t.RelightSnapshotCopyMs = 0.0;
  t.RelightDependencyStampMs = 0.0;
  t.RelightSubmitSetupMs = 0.0;
  t.RelightQueueSubmitMs = 0.0;
  t.RelightApplyMs = 0.0;
  t.RelightApplyPolicyMs = 0.0;
  t.RelightApplyValidationMs = 0.0;
  t.RelightApplyLightMs = 0.0;
  t.RelightApplyInstallMs = 0.0;
  t.RelightDrainCompletedMs = 0.0;
  t.RelightMergeLightMs = 0.0;
  t.RelightLightChunksN = 0;
  t.RelightLightSkipN = 0;
  t.RepairReticketDeferredN = 0;
  t.ApplyBinding = 0;
  t.RelightCaptureColHoriz = -1;
  t.RelightCaptureFinalize = 0;
  t.RelightCaptureBandCySpan = 0;
  t.RelightCaptureFullN = 0;
  t.RelightCaptureNeighborLightN = 0;
  t.RelightApplyN = 0;
  t.RelightApplyPartialN = 0;
  t.RelightApplyFinalN = 0;

  t.MarkRelitSkipAlreadyDirtyN = 0;
  t.MarkRelitSkipAlreadyRaaN = 0;
  t.MarkRelitPreferKickN = 0;
  t.MarkRelitSkipInflightN = 0;
  t.MarkRelitSkipEnterLitQuiesceN = 0;
  t.MarkRelitScheduleN = 0;
  t.MarkRelitH2AttemptN = 0;
  t.MarkRelitH2FireN = 0;
  t.MarkRelitH2FailNoTicketN = 0;
  t.MarkRelitH2FailProgressN = 0;
  t.MarkRelitHitStalledN = 0;
  t.MarkRelitForceStaleN = 0;
  t.StalledSampleN = 0;
  t.StalledSampleHasTicketN = 0;
  t.StalledSamplePendingLightN = 0;
  t.MarkRelitEnqueueFirstMeshN = 0;
  t.FmDirtyEnqueueN = 0;
  t.FmDirtyEnqueueFromMarkRelitN = 0;
  t.FmDirtyEnqueueFromColumnFlowN = 0;
  t.AdmitCandidatesN = 0;
  t.AdmitMarkedN = 0;
  t.MeshPendingCaptureN = 0;
  t.MeshScheduleRetryAfterCaptureN = 0;
  t.MeshWorkerInflightN = 0;
  t.MeshPendingCaptureReadyN = 0;
  t.MeshPendingCaptureStaleN = 0;
  t.MeshPendingCaptureMaxAge = 0;
  t.MeshDegradedCaptureN = 0;
  t.FmDirtyDrainN = 0;
  t.AdmissionCarveOut = 0;
  t.SoftDeferCaptureRetargetBlockedN = 0;
  t.TicketedVbConsumeN = 0;
  t.SeedAtCommitN = 0;
  t.MarkRelitInvokedN = 0;
  t.MarkMissingPrimaryN = 0;
  t.MarkRelitPathPrimaryConsumeN = 0;
  t.StaleProbeCallsN = 0;
  t.MarkRelitTotalMs = 0.0;
  t.MarkRelitSetupMs = 0.0;
  t.MarkRelitPrimaryColumnMs = 0.0;
  t.MarkRelitSnapshotMs = 0.0;
  t.MarkRelitPlanMs = 0.0;
  t.MarkRelitExecMs = 0.0;
  t.MarkRelitMarkDirtyMs = 0.0;
  t.MarkRelitBandMs = 0.0;
  t.MarkRelitFlowQueryMs = 0.0;
  t.MarkRelitNeighborSeamMs = 0.0;
  t.MarkRelitPrefetchMs = 0.0;
  t.MarkRelitOrphanGroundMs = 0.0;
  t.MarkRelitEmptyRelitMs = 0.0;
  t.MarkRelitBandsN = 0;
  t.MarkRelitSuppressEnterSettledN = 0;
  t.StickyInsertStaleAfterApplyN = 0;
  t.StickyInsertSeamN = 0;
  t.StickyInsertOtherN = 0;
  t.StickyEraseDrawableN = 0;
  t.StickyErasePendingClearN = 0;
  t.StickyErasePrunedFarN = 0;
  t.StickyEraseRemeshCommitN = 0;
  t.StickyEraseOtherN = 0;
  t.SoftDeferHeldAgeMax = 0;
}

void ResetMeshEmergeAndSceneTelemetry(PhysicsTelemetry &t)
{
  t.MeshEmergeMs = 0.0;
  t.MeshEmergeCoordinatorMs = 0.0;
  t.MeshEmergePostTelemetryMs = 0.0;
  t.MeshEmergePostStageSampleMs = 0.0;
  t.MeshEmergePostGpuCountsMs = 0.0;
  t.MeshEmergePostMeshSnapshotMs = 0.0;
  t.MeshEmergePostCaptureStoreMs = 0.0;
  t.MeshEmergePostTailSnapshotMs = 0.0;
  t.MeshEmergePostUnattributedMs = 0.0;
  t.MeshEmergePlayerRelightBurstMs = 0.0;
  t.ColumnEmergeStageSampleMs = 0.0;
  t.ColumnEmergeFocusJobsMs = 0.0;
  t.ColumnEmergeShadowCensusMs = 0.0;
  t.ColumnEmergeDemandBreakdownMs = 0.0;
  t.ColumnEmergeDemandStopMs = 0.0;
  t.ChunkDemandMaintenanceMs = 0.0;
  t.ColumnEmergeStageSampleCount = 0;
  t.MeshEmergePrepMs = 0.0;
  t.MeshEmergePrepMissingMs = 0.0;
  t.MeshEmergePrepUnfinishedMs = 0.0;
  t.MeshEmergePrepStickyMs = 0.0;
  t.MeshEmergePrepDropDirtyMs = 0.0;
  t.MeshEmergePrepOtherMs = 0.0;
  t.PrepSyncFocusRingMs = 0.0;
  t.PrepRecoverMs = 0.0;
  t.PrepAdmissionMs = 0.0;
  t.PrepScheduleClampMs = 0.0;
  t.PrepSoftdeferPolicyMs = 0.0;
  t.PrepIsolatedMissMs = 0.0;
  t.PrepColumnFlowDrainMs = 0.0;
  t.PrepRefreshPressureMs = 0.0;
  t.PrepRefreshMissMs = 0.0;
  t.PrepRefreshPendingMs = 0.0;
  t.PrepRefreshStickyMs = 0.0;
  t.PrepRefreshUnfinishedMs = 0.0;
  t.PrepRefreshVbMs = 0.0;
  t.PrepRefreshDarkfaceMs = 0.0;
  t.PrepRefreshFacingMs = 0.0;
  t.PrepRefreshUnderfeetMs = 0.0;
  t.PrepRefreshDirtyMs = 0.0;
  t.PrepRefreshPressureEvalMs = 0.0;
  t.PrepRefreshUnderfeetProbeMs = 0.0;
  t.PrepRefreshRingResyncMs = 0.0;
  t.PrepRefreshVbRawMs = 0.0;
  t.PrepRefreshGapMs = 0.0;
  t.PrepRefreshSelfMs = 0.0;
  t.MeshEmergePrepSelfMs = 0.0;
  t.SceneFilterReadyMs = 0.0;
  t.SceneOpaqueDrawMs = 0.0;
  t.SceneOpaqueRefreshMs = 0.0;
  t.SceneOpaqueCullMs = 0.0;
  t.OpaqueCullSkippedN = 0;
  t.GpuCompactFailOpenN = 0;
  t.SceneOpaqueGpuDrawMs = 0.0;
  t.SceneOpaquePackedMs = 0.0;
  t.SceneOpaqueCrossMs = 0.0;
  t.SceneDepthCaptureMs = 0.0;
  t.SceneTransparentMs = 0.0;
  t.TransparentSortRevChanged = 0;
  t.PassPackedWithoutMdiResidentN = 0;
  t.PassDualBackendSameCoordN = 0;
  t.TransparentUploadFullN = 0;
  t.TransparentCmdReorderN = 0;
  t.TransparentOrderOnlyFailReason = 0;
  t.TransparentBatchN = 0;
  t.SceneOverlaysMs = 0.0;
  t.SceneSelfMs = 0.0;
  t.PrepRefreshHasMissingMs = 0.0;
  t.PrepRefreshCameraCompleteMs = 0.0;
  t.PrepRefreshBodyMs = 0.0;
  t.PrepRefreshSetupMs = 0.0;
  t.PrepRefreshSetupFocusMs = 0.0;
  t.PrepRefreshSetupRingMs = 0.0;
  t.PrepRefreshSetupCaptureMs = 0.0;
  t.PrepRefreshSetupProbeMs = 0.0;
  t.PrepRefreshInputFillMs = 0.0;
  t.PrepRefreshDietFlagsMs = 0.0;
  t.PrepWarmupMs = 0.0;
  t.PrepSoftdeferPreMs = 0.0;
  t.PrepDirtyThrashMs = 0.0;
  t.PrepSchedulePolicyMs = 0.0;
  t.PrepSpawnRingQueryMs = 0.0;
  t.PrepDropRemeshMs = 0.0;
  t.PrepCancelAsyncMs = 0.0;
  t.PrepPostAdmitDrainMs = 0.0;
  t.PrepHoleForceMs = 0.0;
  t.PrepSchedOtherMs = 0.0;
  t.PrepRefreshDeadlineHit = 0;
  t.PrepDeadlineHit = 0;
  t.PrepFindNearestN = 0;
  t.PrepDrainIdleN = 0;
  t.PrepDropRemeshN = 0;
  t.PrepCancelAsyncN = 0;
  t.PrepHeavyWalkN = 0;
  t.FocusDirtyReconcileDelta = 0;
  t.RimWitnessLatched = 0;
  t.RimHolePressure = 0;
  t.RimPerfDiet = 0;
  t.MissWitnessRetargetN = 0;
  t.StopVbDrainFrames = 0;
  t.StopVbBudgetActive = 0;
  t.StopVbStuckFrames = 0;
  t.MissWitnessAgeFramesReport = 0;
  t.MissStuckRunFrames = 0;
  t.MissWitnessRemeshN = 0;
  t.MissCompletionStuckFrames = 0;
  t.MissSlaKickN = 0;
  t.RelightApplyToMarkRelitN = 0;
  t.MarkRelitToFmDirtyN = 0;
  t.FmDirtyToGpuFinishN = 0;
  t.FmDirtyGpuWatchN = 0;
  t.FmDirtyGpuWatchMaxAge = 0;
  t.FmDirtyGpuWatchTimeoutDelta = 0;
  t.GpuFinishWatchRimN = 0;
  t.PostRelightApplyMeshDrainFloor = 0;
  t.MeshDirtyScheduleSkipOutsideFocusFmN = 0;
  t.FmConsumerStarvedActive = 0;
  t.PrepPendingLightMs = 0.0;
  t.PrepBlackStickyMs = 0.0;
  t.PrepDirtyCountMs = 0.0;
  t.PrepSoftdeferSetupMs = 0.0;
  t.SoftdeferEmptyScanMs = 0.0;
  t.SoftdeferEmptyOwnMs = 0.0;
  t.MeshDirtyPrePruneMs = 0.0;
  t.MeshDirtyPruneMs = 0.0;
  t.MeshDirtyPruneN = 0;
  t.MeshDirtySortMs = 0.0;
  t.MeshDirtyDrainMs = 0.0;
  t.MeshDirtyDrainN = 0;
  t.MeshDirtyScheduleMs = 0.0;
  t.MeshDirtyScheduleOkN = 0;
  t.MeshDirtyScheduleOkFmN = 0;
  t.MeshDirtyScheduleOkRemeshN = 0;
  t.MeshDirtyScheduleSkipN = 0;
  t.MeshDirtyScheduleSkipPipelineN = 0;
  t.MeshDirtyScheduleSkipSnapshotN = 0;
  t.MeshDirtyScheduleSkipSoftDeferN = 0;
  t.MeshDirtyScheduleSkipLockedN = 0;
  t.MeshDirtyScheduleSkipOrphanN = 0;
  t.MeshDirtyScheduleSkipRemeshStarveN = 0;
  t.MeshDirtyScheduleSkipOtherN = 0;
  t.KeepRingShrinkN = 0;
  t.FreeChunkLiveN = 0;
  t.MeshDirtyGpuMs = 0.0;
  t.MeshDirtyGpuN = 0;
  t.MeshDirtySyncMs = 0.0;
  t.MeshDirtySyncN = 0;
  t.DirtyTouchN = 0;
  t.DirtyRevisitSameN = 0;
  t.PrepUnfinishedCallsN = 0;
  t.PrepUnfinishedFullN = 0;
  t.PrepUnfinishedIncrementalN = 0;
  t.UnfinishedCacheHitN = 0;
  t.UnfinishedCacheOverflowN = 0;
  t.DirtyAdmitBudgetEnd = 0;
  t.FirstMeshScheduleCap = 0;
  t.FirstMeshScheduleEffectiveCap = 0;
  t.FmDirtyEnqueueReserveN = 0;
  t.RemeshScheduleCap = 0;
  t.ScheduleLaneStarveReason = 0;
  t.RemeshProtectLitSettleN = 0;
  t.RelightTrimFarN = 0;
  t.RelightFifoDropN = 0;
  t.RelightFifoOverflowDropN = 0;
  t.RelightFifoProtectBlockN = 0;
  t.RelightFifoPinSavedN = 0;
  t.RelightFifoPinDropN = 0;
  t.PendingLightTrimEmergeN = 0;
  t.PendingLightTrimMemoryN = 0;
  t.PhaseBudgetOver = 0;
  t.PhaseMissCarveOut = 0;
  t.MissReservedMs = 0.0;
  t.EmergeBudgetCapMs = 0.0;
  t.DirtyFmN = 0;
  t.DirtyRemeshN = 0;
}

void HarvestMeshPhaseTelemetry(UWorld &world, PhysicsTelemetry &t)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  t.MeshSyncMs = mesh.GetLastMeshSyncMs();
  t.MeshSnapshotMs = mesh.GetLastMeshSnapshotMs();
  t.MeshImmediateMs = mesh.GetLastMeshImmediateMs();
  t.MeshImmediateCount = mesh.GetLastMeshImmediateCount();
  t.MeshDirtyTickMs = mesh.GetLastMeshDirtyTickMs();
  t.MeshDirtyPrePruneMs = mesh.GetLastMeshDirtyPrePruneMs();
  t.MeshDirtyPruneMs = mesh.GetLastMeshDirtyPruneMs();
  t.MeshDirtyPruneN = mesh.GetLastMeshDirtyPruneN();
  t.MeshDirtySortMs = mesh.GetLastMeshDirtySortMs();
  t.MeshDirtyDrainMs = mesh.GetLastMeshDirtyDrainMs();
  t.MeshDirtyDrainN = mesh.GetLastMeshDirtyDrainN();
  t.MeshDirtyScheduleMs = mesh.GetLastMeshDirtyScheduleMs();
  t.MeshDependencyQueuedN = mesh.GetLastMeshDependencyQueuedN();
  t.MeshDependencyAppliedN = mesh.GetLastMeshDependencyAppliedN();
  t.MeshDependencyBacklogN = mesh.GetMeshDependencyInvalidationBacklogN();
  t.MeshDirtyScheduleOkN = mesh.GetLastMeshDirtyScheduleOkN();
  t.MeshDirtyScheduleOkFmN = mesh.GetLastMeshDirtyScheduleOkFmN();
  t.MeshDirtyScheduleOkRemeshN = mesh.GetLastMeshDirtyScheduleOkRemeshN();
  t.MeshDirtyScheduleSkipN = mesh.GetLastMeshDirtyScheduleSkipN();
  t.MeshDirtyScheduleSkipPipelineN =
      mesh.GetLastMeshDirtyScheduleSkipPipelineN();
  t.MeshDirtyScheduleSkipSnapshotN =
      mesh.GetLastMeshDirtyScheduleSkipSnapshotN();
  const MeshSnapshotDeferStats &snapshotDefer =
      mesh.GetLastMeshSnapshotDeferStats();
  t.MeshSnapshotDeferTimeBudgetN = snapshotDefer.ScheduleTimeBudget;
  t.MeshSnapshotDeferRefreshBudgetN = snapshotDefer.RefreshCountBudget;
  const UChunkMeshCache &meshCache = mesh.GetCache();
  t.MeshSnapshotBudgetMs = meshCache.GetMeshSnapshotBudgetMs();
  t.CaptureSnapshotCostEmaMs = meshCache.GetCaptureSnapshotCostEmaMs();
  t.MeshSnapshotRefreshCreditsInitialN =
      meshCache.GetLastMeshSnapshotRefreshCreditsInitialN();
  t.MeshSnapshotRefreshCreditsRemainingN =
      meshCache.GetCaptureRefreshBudgetLeft();
  t.FirstMeshCaptureReserveRemainingN =
      meshCache.GetFirstMeshCaptureReserveLeft();
  t.LightRepairCaptureReserveRemainingN =
      meshCache.GetLightRepairCaptureReserveLeft();
  t.MeshSnapshotFirstMeshRefreshDefersN =
      meshCache.GetLastMeshSnapshotFirstMeshRefreshDefersN();
  t.MeshSnapshotRemeshRefreshDefersN =
      meshCache.GetLastMeshSnapshotRemeshRefreshDefersN();
  t.MeshSnapshotDeferPipelineBytesN = snapshotDefer.PipelineBytes;
  t.MeshSnapshotDeferMissingBandN = snapshotDefer.MissingCaptureBand;
  t.MeshSnapshotDeferDependencyN = snapshotDefer.DependencyChanged;
  t.MeshSnapshotDeferPublicationN = snapshotDefer.PublicationRejected;
  t.MeshSnapshotDeferStoreCommitN = snapshotDefer.StoreCommitRejected;
  t.MeshDirtyScheduleSkipSoftDeferN =
      mesh.GetLastMeshDirtyScheduleSkipSoftDeferN();
  t.MeshDirtyScheduleSkipLockedN = mesh.GetLastMeshDirtyScheduleSkipLockedN();
  t.MeshDirtyScheduleSkipOrphanN = mesh.GetLastMeshDirtyScheduleSkipOrphanN();
  t.MeshDirtyScheduleSkipRemeshStarveN =
      mesh.GetLastMeshDirtyScheduleSkipRemeshStarveN();
  t.MeshDirtyScheduleSkipOtherN = mesh.GetLastMeshDirtyScheduleSkipOtherN();
  t.MeshDirtyScheduleSkipOutsideFocusFmN =
      mesh.GetLastMeshDirtyScheduleSkipOutsideFocusFmN();
  t.FmConsumerStarvedActive = mesh.GetLastFmConsumerStarvedActive();
  t.FreeChunkLiveN = mesh.GetFreeChunkLiveN();
  t.MeshDirtyGpuMs = mesh.GetLastMeshDirtyGpuMs();
  t.MeshDirtyGpuN = mesh.GetLastMeshDirtyGpuN();
  t.MeshDirtySyncMs = mesh.GetLastMeshDirtySyncMs();
  t.MeshDirtySyncN = mesh.GetLastMeshDirtySyncN();
  t.DirtyTouchN = mesh.GetLastDirtyTouchN();
  t.DirtyRevisitSameN = mesh.GetLastDirtyRevisitSameN();
  t.DirtyFmN =
      std::max(mesh.GetLastDirtyFmN(), mesh.GetLiveDirtyFirstMeshCount());
  t.MeshPendingCaptureN = mesh.GetLastMeshPendingCaptureN();
  t.MeshScheduleRetryAfterCaptureN =
      mesh.GetLastMeshScheduleRetryAfterCaptureN();
  t.MeshWorkerInflightN = mesh.GetLastMeshWorkerInflightN();
  t.MeshPendingCaptureReadyN = mesh.GetLastMeshPendingCaptureReadyN();
  t.MeshPendingCaptureStaleN = mesh.GetLastMeshPendingCaptureStaleN();
  t.MeshPendingCaptureMaxAge = mesh.GetLastMeshPendingCaptureMaxAge();
  t.MeshDegradedCaptureN = mesh.GetLastMeshDegradedCaptureN();
  if (t.FmDirtyEnqueueN > 0)
  {
    t.DirtyFmN = std::max(t.DirtyFmN, t.FmDirtyEnqueueN);
  }
  t.FmDirtyDrainN = t.FmDirtyEnqueueN > 0 ? t.MeshDirtyScheduleOkN : 0;
  t.DirtyRemeshN = mesh.GetLastDirtyRemeshN();
  t.MovementSpeed = world.GetLastMovementSpeed();
  world.HarvestUnfinishedPrepTelem(t);
}

} // namespace

void UWorldStreaming::TickStreamingPhase(UWorld &world,
                                         WorldEarlyFluidMedium fluidMedium)
{
  if (!world.BlockWorldReady || !world.GetCurrentCameraView())
  {
    return;
  }

  world.AdvanceStreamingFrameEpoch();
  UJobStageTrace::SetStreamingFrameEpoch(world.StreamingFrameEpoch);
  ResetFrameTiming();

  PhysicsTelemetry &telem = world.PhysicsTelemetryData;
  ResetStreamingPhaseTelemetry(telem);
  ResetMeshEmergeAndSceneTelemetry(telem);

  const auto tBeforeStream = std::chrono::high_resolution_clock::now();
  // R3.8: previous-frame wall SLA -> ShedFar before stream (far rim only).
  {
    const double prevWallMs = world.GetLastMovementFrameMs();
    if (IsInputFirstSlaBroken(prevWallMs, 0.0) && telem.MissHoriz >= 3 &&
        telem.NearMeshRepairPressure == 0 && telem.UnderfeetHasMesh != 0)
    {
      const bool protect = IsProtectRingFocusMiss(
          telem.FocusMissingMesh, telem.MissHoriz, /*underfeet_need=*/false);
      const int latch = static_cast<int>(protect ? IngressDebtLevel::ShedRim
                                                 : IngressDebtLevel::ShedFar);
      telem.IngressDebtLevel = std::max(telem.IngressDebtLevel, latch);
    }
  }
  const auto &tune = URuntimeTuning::Get();
  float phaseBudget = tune.StreamingPhaseBudgetMs;
  if (world.IsEnterLitGateActive() || world.IsEnterSessionActive())
  {
    phaseBudget = std::max(phaseBudget, 24.0f);
  }
  UFrameDeadline::Get().BeginFrame(static_cast<double>(phaseBudget));
  auto &meshCache = world.GetMeshService().GetCache();
  if (world.BlockRegistry &&
      (fluidMedium.Owner || meshCache.PendingCpuFluidSurfaceGround()))
  {
    if (const auto camera = world.GetCurrentCameraView())
    {
      const auto eye = camera->GetRenderPosition();
      meshCache.ResumePendingCpuFluidSurfaceScan(
          world.BlockWorld, *world.BlockRegistry, eye,
          world.StreamingFrameEpoch);
      if (fluidMedium.Owner && fluidMedium.Advance)
      {
        fluidMedium.Advance(fluidMedium.Owner, world, world.BlockWorld,
                            *world.BlockRegistry, meshCache,
                            WorldPosToBlock(eye), world.StreamingFrameEpoch);
      }
    }
  }
  const glm::ivec3 holeFocus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  world.GetMeshService().BeginHoleQueryFrame(holeFocus);
  const auto tStream0 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("streaming.update_streaming");
    world.UpdateStreaming();
  }
  const auto tStream1 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("streaming.async_chunk_systems");
    world.TickAsyncChunkSystems();
  }
  const auto tAfterStream = std::chrono::high_resolution_clock::now();
  telem.UpdateStreamingMs =
      std::chrono::duration<double, std::milli>(tStream1 - tStream0).count();
  telem.AsyncChunkSystemsMs =
      std::chrono::duration<double, std::milli>(tAfterStream - tStream1)
          .count();
  telem.AsyncIoMs = telem.AsyncChunkSystemsMs;

  const double streamElapsedMs =
      std::chrono::duration<double, std::milli>(tAfterStream - tBeforeStream)
          .count();
  const bool missCarveOut =
      (telem.FocusMissingMesh != 0 && telem.MissHoriz <= 2) ||
      telem.FocusStickyRemesh > 0 || telem.UnderfeetHasMesh == 0;
  float reserved = missCarveOut ? std::max(0.0f, tune.MissReservedMs) : 0.0f;
  if (phaseBudget > 0.0f && reserved > phaseBudget)
  {
    reserved = phaseBudget;
  }
  const float generalBudget =
      phaseBudget > 0.0f ? std::max(0.0f, phaseBudget - reserved) : 0.0f;
  const double remainGeneral =
      generalBudget > 0.0f
          ? std::max(0.0, static_cast<double>(generalBudget) - streamElapsedMs)
          : 0.0;
  double emergeCap = static_cast<double>(reserved) + remainGeneral;
  if (missCarveOut)
  {
    const float missFloor =
        std::max(reserved, std::max(0.0f, tune.MissEmergeFloorMs));
    emergeCap = std::max(emergeCap, static_cast<double>(missFloor));
  }
  telem.PhaseBudgetOver =
      (phaseBudget > 0.0f &&
       streamElapsedMs >= static_cast<double>(generalBudget))
          ? 1
          : 0;
  if (telem.PhaseBudgetOver != 0 && telem.MissHoriz >= 3 &&
      telem.NearMeshRepairPressure == 0 && telem.UnderfeetHasMesh != 0)
  {
    const float farFloor = std::max(0.0f, tune.MissEmergeFloorMs);
    emergeCap = std::max(emergeCap, static_cast<double>(farFloor));
    if (IsInputFirstSlaBroken(world.GetLastMovementFrameMs(), 0.0))
    {
      emergeCap =
          std::min(emergeCap, static_cast<double>(std::max(farFloor, 8.0f)));
    }
  }
  telem.PhaseMissCarveOut = missCarveOut ? 1 : 0;
  telem.MissReservedMs = static_cast<double>(reserved);
  telem.EmergeBudgetCapMs = emergeCap;
  if (emergeCap > 0.0)
  {
    world.GetMeshService().SetMeshEmergeTotalBudgetMs(
        static_cast<float>(emergeCap));
  }
  telem.StreamMs = streamElapsedMs;

  const EnterMeshBurstDebt burstDebt{
      telem.PostLoadRingNotReady, static_cast<int>(telem.UnfinishedVisual),
      static_cast<int>(telem.VisibilityDebt),
      static_cast<int64_t>(telem.PendingLightFocus),
      telem.FocusMissingMesh != 0};
  if (ShouldTickEnterMeshBurst(remainGeneral, missCarveOut, burstDebt))
  {
    UFrameStageWatchdog::Scope stage("streaming.enter_game_mesh_burst");
    world.TickEnterGameMeshBurst();
  }
  const bool skipEmptyEmerge =
      emergeCap <= 0.0 && !missCarveOut && telem.UnderfeetHasMesh != 0 &&
      telem.MissHoriz > 2 && !world.IsEnterLitGateActive() &&
      !world.IsEnterSessionActive() &&
      !HasVisualHolePressure(telem, telem.NearMeshRepairPressure != 0,
                             telem.FocusMissingMesh);
  telem.SkipEmptyEmerge = skipEmptyEmerge ? 1 : 0;
  telem.EmptyBacklogN = EmptyBacklogN(telem);
  if (!skipEmptyEmerge)
  {
    UFrameStageWatchdog::Scope stage("streaming.mesh_emerge");
    world.TickMeshEmerge();
  }
  const auto tAfterMesh = std::chrono::high_resolution_clock::now();
  world.BlockWorldReady = true;

  telem.StreamMs = streamElapsedMs;
  telem.MeshEmergeMs =
      std::chrono::duration<double, std::milli>(tAfterMesh - tAfterStream)
          .count();
  HarvestMeshPhaseTelemetry(world, telem);

  const double streamHitch = telem.StreamMs + telem.MeshEmergeMs;
  StreamHitchEma = StreamHitchEma <= 0.0
                       ? streamHitch
                       : (0.2 * streamHitch + 0.8 * StreamHitchEma);
  if (StreamHitchEma > world.GetLastMovementFrameMs())
  {
    world.SetLastMovementFrameMs(StreamHitchEma);
  }
}

void UWorld::TickWorldStreamingPhase(WorldEarlyFluidMedium fluidMedium)
{
  if (Streaming)
  {
    Streaming->TickStreamingPhase(*this, fluidMedium);
  }
}

} // namespace cutum
