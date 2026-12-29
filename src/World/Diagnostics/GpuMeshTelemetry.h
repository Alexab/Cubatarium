#pragma once

#include <cstdint>
#include <string>

namespace cutum
{

struct GpuMeshTelemetry
{
  double MeshEmergePostGpuCountsMs{0.0};
  /// PERF-0.30: chunks re-dirtied after a cancelled/reminted demand attempt
  /// lost its admission owner (reclaim path from MaintainChunkRenderDemandStore).
  int ChunkDemandReclaimDirtyN{0};
  /// Deferred GPU mesh applies waiting for ProcessPendingGpuMeshes.
  int PendingGpuAppliesN{0};
  /// Queued phase only (not yet Kick).
  int PendingGpuQueuedN{0};
  /// Kicked phase (fence outstanding); capped by readback ring.
  int PendingGpuKickedN{0};
  int GpuMeshSlotMaxN{0};
  int GpuMeshSlotFreeN{0};
  int GpuMeshSlotBoundN{0};
  int GpuMeshSlotUnboundAllocatedN{0};
  uint64_t GpuStagingAllocationFailureN{0};
  uint64_t GpuStagingAllocationFailureDelta{0};
  uint64_t GpuMeshSlotEvictionN{0};
  uint64_t GpuMeshSlotNoVictimN{0};
  uint64_t GpuZeroQuadSlotReleaseN{0};
  /// Kicks issued in last RebuildDirtyChunksWithStats tick.
  int GpuKickN{0};
  int GpuKickDebtForcedN{0};
  std::string GpuKickDeferReason;
  /// Same-frame extra consume after DrainAsyncMeshResults repaired Queued timing.
  int GpuKickPostDrainN{0};
  /// Focus miss + debt but Queued still empty after DrainAsyncMeshResults.
  int GpuKickSkipNoQueuedN{0};
  /// Successful Finish+Commit in last rebuild tick.
  int GpuFinishN{0};
  /// NotReady Finish polls in last rebuild tick.
  int GpuFinishNotReadyN{0};
  /// FP-A1: FirstMesh dirty enqueue sources (per frame).
  int FmDirtyEnqueueN{0};
  int FmDirtyEnqueueFromColumnFlowN{0};
  /// FP-D1: FirstMesh dirty consumed by schedule this frame.
  int FmDirtyDrainN{0};
  /// Phase 5.5.0b: SoftDeferEmptyOwned without PendingGpu (owned-without-progress).
  int SoftDeferOwnedNoGpuN{0};
  int StandRimDirtyN{0};
  double MeshDirtyGpuMs{0.0};
  int MeshDirtyGpuN{0};
  /// M0 waterfall: GPU kick/finish wall inside ProcessPendingGpuMeshes.
  double MeshGpuKickMs{0.0};
  double MeshGpuFinishMs{0.0};
  /// Components of the final output-pool fence around mesh scheduling.
  int MeshPipelinePendingGpuN{0};
  int MeshPipelineGpuExtractInFlightN{0};
  int MeshPipelineOutputSlots{0};
  int FmDirtyEnqueueReserveN{0};
  /// Scene draw sub-timers (inside scene_ms / DrawCubeGeometry).
  double SceneFilterReadyMs{0.0};
  double SceneOpaqueSortMs{0.0};
  double SceneOpaqueDrawMs{0.0};
  /// Phase 5.2.1: opaque split (sum ≈ SceneOpaqueDrawMs minus Cross if Cross
  /// timed separately at DrawCubeGeometry).
  double SceneOpaqueRefreshMs{0.0};
  double SceneOpaqueCullMs{0.0};
  /// Phase 5.7.4: frames opaque cull reused last GPU compact (skip).
  int OpaqueCullSkippedN{0};
  /// Phase 5.7.4: CPU AABB fail-open after throttle.
  int GpuCompactFailOpenN{0};
  double SceneOpaqueGpuDrawMs{0.0};
  double SceneOpaquePackedMs{0.0};
  double SceneOpaqueCrossMs{0.0};
  double SceneDepthCaptureMs{0.0};
  double SceneTransparentMs{0.0};
  double SceneOverlaysMs{0.0};
  double SceneSelfMs{0.0};
  int FmDirtyToGpuFinishN{0};
  /// I18-A4/F1: FM dirty GPU watch chain telem.
  int FmDirtyGpuWatchN{0};
  int FmDirtyGpuWatchMaxAge{0};
  int FmDirtyGpuWatchTimeoutDelta{0};
  int GpuFinishWatchRimN{0};
  /// Era25 I-F1: disk Ensure complete this frame (honest vs stream_loads).
  int StreamDiskCompleteN{0};
  int FocusVisualGpuInFlightN{0};
  int FocusDataBandSolidNoDrawableN{0};
  int FocusDataCameraBandSolidNoDrawableN{0};
  int FocusDataBandSolidDrawGateClosedN{0};
  int FocusDataBandSolidDrawReadyN{0};
  int FocusDataBandSolidGpuLiveN{0};
  int ColumnRenderReadyN{0};
  int ColumnJobGpuPendingN{0};
  int ColumnJobRenderReadyN{0};
  /// Underfeet column SoT vs draw (invisible-ready blind spot).
  int UnderfeetDrawOk{0};
  /// 1 when underfeet xz appears in filtered opaque draw refs this frame.
  int UnderfeetOpaquePresent{0};
  /// FlickerZero V3: post-draw latch for streaming/perf SoT (prior frame).
  int UnderfeetOpaquePresentLatched{0};
  /// FZ2-R3: reconcile SoT for perf when draw_ok (streaming sample).
  int UnderfeetOpaquePresentPredicted{0};
  /// FZ2-R3: raw post-draw opaque pass witness (debug).
  int UnderfeetOpaquePresentRaw{0};
  /// FogPullIn effective state (0 = disabled / unset).
  int FogPullInRd{0};
  int FogPullInMargin{0};
  float FogPullInStartRatio{0.0f};
  int16_t NearFocusHoleProbeWitnessDrawable{-1};
  int16_t NearFocusHoleProbeWitnessPendingGpuApply{-1};
  int16_t NearFocusHoleProbeWitnessPendingGpuQueued{-1};
  int NearFocusTrackedWitnessDrawable{-1};
  int NearFocusTrackedWitnessPendingGpuApply{-1};
  int FocusMissPendingGpuApply{0};
  int FocusMissDrawableMesh{0};
  int FocusProxyPendingGpuApply{0};
  int FocusProxyDrawableMesh{0};
  int MissScreenRaySelectedDrawable{-1};
  /// G1/Q2b: DrawOracle class histogram from focus census (CPU stand-in).
  int DrawOracleMissingResidentN{0};
  int DrawOracleMissingCommandN{0};
  int DrawOracleFalseNegCullN{0};
  int DrawOracleStaleVertexLightN{0};
  /// Revision-mismatch stale only (N04 split; source=cpu_census).
  int DrawOracleStaleVlRevN{0};
  int DrawOracleLegalDarkN{0};
  int DrawOracleCorrectLitProxyN{0};
  int DrawOracleFullyDarkDebtN{0};
  int DrawOracleFaultN{0};
  /// Focus columns failing SoT unfinished visual (alias of UnfinishedVisual sample).
  /// Not pending+dirty pressure — see FocusPressure.
  int FocusNotRenderReady{0};
  int StickyEraseDrawableN{0};
  double GpuPoolUsedMb{0.0};
  double GpuPoolCapMb{0.0};
  std::string BackendCull{"cpu_frustum"};
  uint64_t GpuDrawCmds{0};
  double GpuCullMs{0.0};
  /// CPU wall around opaque compact GL command submission (not GPU execution).
  double CullSubmitCpuMs{0.0};
  /// Opaque MDI compact-cull CPU wall split into measured subphases.
  double OpaqueMdiCullTotalMs{0.0};
  double OpaqueMdiCullAabbProbeCpuMs{0.0};
  double OpaqueMdiCullFallbackCpuMs{0.0};
  double OpaqueMdiCullSetupCpuMs{0.0};
  double OpaqueMdiCullQueryPollCpuMs{0.0};
  double OpaqueMdiCullPostSubmitCpuMs{0.0};
  double OpaqueMdiCullStatsPollCpuMs{0.0};
  double OpaqueMdiCullStatsFencePollCpuMs{0.0};
  double OpaqueMdiCullStatsBufferReadCpuMs{0.0};
  double OpaqueMdiCullStatsArmCpuMs{0.0};
  double OpaqueMdiCullBatchStateCpuMs{0.0};
  double OpaqueMdiCullPostSubmitOtherCpuMs{0.0};
  double OpaqueMdiCullUnattributedCpuMs{0.0};
  /// Delayed GL_TIME_ELAPSED when available; <0 = unavailable sample.
  double CullGpuExecMs{-1.0};
  double VertexPoolFill{0.0};
  /// 1 when opaque cull used GPU compact→indirect (no flat-ref rebuild).
  double GpuCullIndirect{0.0};
  /// Visual-debug: opaque MDI cmds after compact cull.
  uint64_t OpaqueCmdTotal{0};
  uint64_t OpaqueCmdOn{0};
  /// GpuPacked opaque refs drawn this frame (separate from MDI).
  uint64_t OpaqueGpuPackedN{0};
  /// Draw SoT: OpaqueCmdOn + OpaqueGpuPackedN (honest opaque presence).
  uint64_t OpaqueDrawN{0};
  /// Stage sizes before compact cull (diag for opaque collapse).
  uint64_t OpaqueRefsCpuVis{0};
  uint64_t OpaqueRefsRenderReady{0};
  uint64_t OpaqueMdiEligible{0};
  int PoolFreeSlotN{0};
  /// N04 autopsy: packed leftovers drawn while MDI missed same coord (dual-draw).
  /// Packed draw while coord absent from MDI resident + CPU opaque_draw.
  /// Formerly misnamed PassMdiStaleGpuResidentN (audit S3).
  int PassPackedWithoutMdiResidentN{0};
  /// Q8: sync glGetBufferSubData reads of CullStatsSsbo (HUD/period only).
  uint64_t CullStatsSyncReadN{0};
  /// S1 transparent: 1 when sortRevision changed on PrepareTransparent refresh.
  int TransparentSortRevChanged{0};
  /// S1: upload_full invocations for transparent pass this frame.
  int TransparentUploadFullN{0};
  /// S1: order-only batch reorder (no VBO rewrite) this frame.
  int TransparentCmdReorderN{0};
  /// S1: TransparentOrderOnlyFailReason enum (0 ok … 8 mesh_rev_absorb).
  int TransparentOrderOnlyFailReason{0};
  /// S1: transparent GPU batch count after prepare.
  int TransparentBatchN{0};
  /// Optional fluid-render trace: CPU fluid refs/indices before GPU publication.
  uint64_t FluidTransparentRefN{0};
  uint64_t FluidTransparentIndexN{0};
  /// Optional fluid-render trace: published greedy fluid batches/indices.
  uint64_t FluidGpuBatchN{0};
  uint64_t FluidGpuIndexN{0};
  /// Optional fluid-render trace: submitted GL calls/index capacity by mode.
  uint64_t FluidDrawCallN{0};
  /// Focus column split: meshed-but-culled vs not ready / unlit preview.
  uint64_t ChunkMeshedCulled0{0};
  uint64_t GpuMeshVboDispatch{0};
  uint64_t GpuLightSeedApply{0};
  /// 1 when PreferGpu fluid column scan is active this frame.
  double GpuFluidScanOn{0.0};
  uint64_t GpuMaskReadback{0};
  uint64_t GpuBlocklightFlood{0};
  /// GPF6 Android GPU policy telemetry (0/1 doubles for analyze medians).
  double CapsHasCompute{0.0};
  double CapsHasSsbo{0.0};
  double CapsProbeCompleted{0.0};
  double AndroidGpuUserPref{1.0};
  double AndroidGpuEffective{0.0};
  std::string AndroidGpuDenyReason{"n/a"};
  std::string GlVersion;
  std::string GlRenderer;
};

} // namespace cutum
