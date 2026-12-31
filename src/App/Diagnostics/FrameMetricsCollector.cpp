#include "App/Diagnostics/FramePerfMonitor.h"
#include "App/Diagnostics/FrameMetricsSnapshot.h"

#include "App/Core.h"
#include "Core/FrameDeadline.h"
#include "Core/Memory/ProcessMemorySampler.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Pipeline/GpuTransparentSort.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Core/WorldViewBinding.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/GpuBlocklightFlood.h"
#include "World/Lighting/GpuSkylightColumnSeed.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Physics/PhysicsTelemetry.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/UnderfeetTelemetryPolicy.h"
#include "World/Streaming/WorldStreaming.h"
#include "glog/logging.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace cutum
{
namespace perf_detail
{
namespace
{

void CollectTimingAndPhysicsMetrics(UWorld &world, const PhysicsTelemetry &phys,
                                    double swap_wait_ms, double frame_wall_ms,
                                    FrameNumbers &n)
{
  n.frame_epoch = world.GetStreamingFrameEpoch();
  n.wall_ms =
      frame_wall_ms > 0.0 ? frame_wall_ms : world.GetWallFrameDelta() * 1000.0;
  n.phys_ms = phys.PhysicsStepMs;
  n.stream_ms = phys.StreamMs;
  n.mesh_emerge_ms = phys.MeshEmergeMs;
  n.mesh_emerge_coordinator_ms = phys.MeshEmergeCoordinatorMs;
  n.mesh_emerge_post_telemetry_ms = phys.MeshEmergePostTelemetryMs;
  n.mesh_emerge_post_stage_sample_ms = phys.MeshEmergePostStageSampleMs;
  n.mesh_emerge_post_gpu_counts_ms = phys.MeshEmergePostGpuCountsMs;
  n.mesh_emerge_post_mesh_snapshot_ms = phys.MeshEmergePostMeshSnapshotMs;
  n.mesh_emerge_post_capture_store_ms = phys.MeshEmergePostCaptureStoreMs;
  n.mesh_emerge_post_tail_snapshot_ms = phys.MeshEmergePostTailSnapshotMs;
  n.mesh_emerge_post_unattributed_ms = phys.MeshEmergePostUnattributedMs;
  n.mesh_emerge_player_relight_burst_ms = phys.MeshEmergePlayerRelightBurstMs;
  n.column_emerge_stage_sample_ms = phys.ColumnEmergeStageSampleMs;
  n.column_emerge_focus_jobs_ms = phys.ColumnEmergeFocusJobsMs;
  n.column_emerge_shadow_census_ms = phys.ColumnEmergeShadowCensusMs;
  n.column_emerge_demand_breakdown_ms = phys.ColumnEmergeDemandBreakdownMs;
  n.column_emerge_demand_stop_ms = phys.ColumnEmergeDemandStopMs;
  n.chunk_demand_maintenance_ms = phys.ChunkDemandMaintenanceMs;
  n.column_emerge_stage_sample_n =
      static_cast<double>(phys.ColumnEmergeStageSampleCount);
  n.column_emerge_stage_sample_age_ms = phys.ColumnEmergeStageSampleAgeMs;
  n.scene_ms = world.GetDurationDrawSceneMks() / 1000.0;
  n.view_ms = world.GetDurationViewUpdateMks() / 1000.0;
  // Era14: DoMovement is locomotion-only; stream/emerge live in
  // TickWorldStreamingPhase (WorldStreamingPhaseMs / stream_ms+mesh_emerge_ms).
  n.do_movement_ms = phys.DoMovementMs;
  n.ensure_collision_ms = phys.EnsureCollisionMs;
  n.creature_tick_ms = phys.CreatureTickMs;
  n.camera_move_ms = phys.CameraDoMovementMs;
  n.camera_ground_support_ms = phys.CameraGroundSupportMs;
  n.camera_locomotion_ms = phys.CameraLocomotionMs;
  n.camera_horiz_move_ms = phys.CameraHorizMoveMs;
  n.camera_move_requested_xz = phys.CameraMoveRequestedXz;
  n.camera_move_applied_xz = phys.CameraMoveAppliedXz;
  n.camera_move_attempt_substeps = phys.CameraMoveAttemptSubsteps;
  n.camera_move_blocked_substeps = phys.CameraMoveBlockedSubsteps;
  n.camera_move_blocked_x_substeps = phys.CameraMoveBlockedXSubsteps;
  n.camera_move_blocked_z_substeps = phys.CameraMoveBlockedZSubsteps;
  n.camera_flight_ground_contacts = phys.CameraFlightGroundContacts;
  n.camera_free_move_share = phys.CameraFreeMoveAtStart;
  n.camera_sync_ms = phys.CameraSyncMs;
  n.environment_tick_ms = phys.EnvironmentTickMs;
  n.npc_intent_ms = phys.NpcIntentExecuteMs;
  n.controlled_influence_ms = phys.ControlledInfluenceMs;
  n.vitals_tick_ms = phys.VitalsTickMs;
  n.status_effects_tick_ms = phys.StatusEffectsTickMs;
  n.creatures_total = phys.CreaturesTotal;
  n.creatures_ai_ticked = phys.CreaturesAiTicked;
  n.world_creatures_skipped = phys.WorldCreaturesSkipped;
  n.player_locomotion_block_ms = phys.PlayerLocomotionBlockMs;
  n.world_ai_after_player_ms = phys.WorldAiAfterPlayerMs;
  n.creatures_ai_budget = phys.CreaturesAiBudget;
  n.creatures_ai_deferred = phys.CreaturesAiDeferred;
  n.stream_speed_clamp_scale = phys.StreamSpeedClampScale;
  n.world_streaming_phase_ms = phys.WorldStreamingPhaseMs;
  n.input_ms = world.GetLastInputMs();
  n.app_update_ms = world.GetLastAppUpdateMs();
  n.views_ms = phys.ViewsMs;
  n.swap_wait_ms = swap_wait_ms;
  n.block_input_ms = phys.BlockInputMs;
  n.tick_env_ms = phys.TickEnvMs;
  n.physics_block_ms = phys.BlockStepMs;
  n.physics_drain_ms = phys.DrainStepMs;
  n.physics_movement_ms = phys.MovementStepMs;
  n.physics_substeps = phys.PhysicsSubsteps;
  n.break_complete_n = phys.BreakCompleteN;
  n.break_inflight_race_n = phys.BreakInflightRaceN;
  n.break_dark_face_n = phys.BreakDarkFaceN;
  n.place_complete_n = phys.PlaceCompleteN;
  n.place_emission_n = phys.PlaceEmissionN;
  n.edit_light_emission = phys.EditLightEmission;
  n.edit_to_first_mesh_ms = (phys.BreakCompleteN > 0 || phys.PlaceCompleteN > 0)
                                ? phys.EditToFirstMeshMs
                                : 0.0;
  n.fast_relight_ms = (phys.BreakCompleteN > 0 || phys.PlaceCompleteN > 0)
                          ? phys.FastRelightMs
                          : 0.0;
  n.render_window_setup_ms = world.GetLastRenderWindowSetupMs();
  n.render_frame_setup_ms = world.GetLastRenderFrameSetupMs();
  n.render_equipment_setup_ms = world.GetLastRenderEquipmentSetupMs();
  n.geometry_paint_ms = world.GetLastGeometryPaintMs();
  n.fp_viewmodel_ms = world.GetLastFpViewmodelMs();
  n.prepare_frame_ms = world.GetLastPrepareFrameMs();
  n.post_scene_ms = world.GetLastPostSceneMs();
  n.gui_overlay_ms = world.GetLastGuiOverlayMs();
  n.autosave_ms = world.GetLastAutosaveMs();
  n.autosave_deferred_n = phys.AutosaveDeferredN;
  n.autosave_skipped_tick_n = phys.AutosaveSkippedTickN;
  n.dig_seam_pending_n = phys.DigSeamPendingN;
  n.dig_seam_remesh_n = phys.DigSeamRemeshN;
  n.stale_repair_wave_n = phys.StaleRepairWaveN;
  n.stand_rim_dirty_n = phys.StandRimDirtyN;
  n.stand_rim_imm_n = phys.StandRimImmN;
  n.render_total_ms = world.GetLastRenderTotalMs();
  const double render_phases_ms =
      n.render_window_setup_ms + n.render_frame_setup_ms + n.prepare_frame_ms +
      n.render_equipment_setup_ms + n.geometry_paint_ms + n.fp_viewmodel_ms +
      n.gui_overlay_ms;
  n.render_unattributed_ms =
      (std::max)(0.0, n.render_total_ms - render_phases_ms);
  // sim_ms = main-loop work excluding swap. Era14: do_movement is locomotion;
  // stream/emerge are in world_streaming_phase_ms (also mirrored as stream_ms /
  // mesh_emerge_ms — do not add those again).
  n.sim_ms = n.input_ms + n.app_update_ms + n.views_ms + n.do_movement_ms +
             n.world_streaming_phase_ms + n.block_input_ms + n.autosave_ms +
             n.render_total_ms;
  n.unaccounted_ms = n.wall_ms - n.sim_ms - n.swap_wait_ms;
  if (n.unaccounted_ms < 0.0 && n.unaccounted_ms > -1.0)
  {
    n.unaccounted_ms = 0.0;
  }
  n.world_extra_ms =
      (std::max)(0.0, world.GetLastWorldTickMs() - n.do_movement_ms -
                          n.world_streaming_phase_ms);
  n.residual_ms = n.unaccounted_ms - n.world_extra_ms;
  n.fluid_map_cpu_ms = world.GetLastFluidMapCpuMs();
  n.fluid_map_gpu_ms = world.GetLastFluidMapGpuMs();
  n.fluid_map_dirty = world.GetLastFluidMapDirtyChunks();
  n.fluid_map_full_rebuild = world.GetLastFluidMapFullRebuild() ? 1 : 0;
  n.commit_apply_ms = phys.CommitApplyMs;
  n.commit_seal_ms = phys.CommitSealMs;
  n.commit_physics_ms = phys.CommitPhysicsMs;
  n.streamer_update_ms = phys.StreamerUpdateMs;
  n.streamer_unload_ms = phys.StreamerUnloadMs;
  n.streamer_keep_shell_ms = phys.StreamerKeepShellMs;
  n.streamer_prefetch_ahead_ms = phys.StreamerPrefetchAheadMs;
  n.update_streaming_ms = phys.UpdateStreamingMs;
  n.update_streaming_pre_core_ms = phys.UpdateStreamingPreCoreMs;
  n.update_streaming_post_core_ms = phys.UpdateStreamingPostCoreMs;
  n.update_streaming_post_core_telemetry_ms =
      phys.UpdateStreamingPostCoreTelemetryMs;
  n.altitude_surface_query_ms = phys.AltitudeSurfaceQueryMs;
  n.visibility_debt_probe_ms = phys.VisibilityDebtProbeMs;
  n.spawn_catchup_probe_ms = phys.SpawnCatchUpProbeMs;
  n.async_chunk_systems_ms = phys.AsyncChunkSystemsMs;
  n.async_chunk_pre_scheduler_ms = phys.AsyncChunkPreSchedulerMs;
  n.async_chunk_scheduler_tick_ms = phys.AsyncChunkSchedulerTickMs;
  n.async_chunk_post_scheduler_ms = phys.AsyncChunkPostSchedulerMs;
  n.async_chunk_io_drain_ms = phys.AsyncChunkIoDrainMs;
  n.async_chunk_io_tick_wall_ms = phys.AsyncChunkIoTickWallMs;
  n.async_chunk_io_unattributed_ms = phys.AsyncChunkIoUnattributedMs;
  n.async_chunk_io_light_flags_result_drain_ms =
      phys.AsyncChunkIoLightFlagsResultDrainMs;
  n.async_chunk_io_queue_snapshot_ms = phys.AsyncChunkIoQueueSnapshotMs;
  n.async_chunk_io_light_flags_snapshot_ms =
      phys.AsyncChunkIoLightFlagsSnapshotMs;
  n.async_chunk_io_light_flags_enqueue_ms =
      phys.AsyncChunkIoLightFlagsEnqueueMs;
  n.async_chunk_io_light_flags_complete_columns_n =
      phys.AsyncChunkIoLightFlagsCompleteColumnsN;
  n.async_chunk_io_light_flags_saved_revision =
      phys.AsyncChunkIoLightFlagsSavedRevision;
  n.async_chunk_io_light_flags_last_result_revision =
      phys.AsyncChunkIoLightFlagsLastResultRevision;
  n.async_chunk_io_light_flags_last_result_success =
      phys.AsyncChunkIoLightFlagsLastResultSuccess;
  n.async_chunk_io_light_flags_worker_queue_wait_ms =
      phys.AsyncChunkIoLightFlagsWorkerQueueWaitMs;
  n.async_chunk_io_light_flags_worker_service_ms =
      phys.AsyncChunkIoLightFlagsWorkerServiceMs;
  n.async_chunk_io_discard_cancelled_ms = phys.AsyncChunkIoDiscardCancelledMs;
  n.async_chunk_io_result_selection_ms = phys.AsyncChunkIoResultSelectionMs;
  n.async_chunk_io_result_selection_mutex_wait_ms =
      phys.AsyncChunkIoResultSelectionMutexWaitMs;
  n.async_chunk_io_result_selection_mutex_held_ms =
      phys.AsyncChunkIoResultSelectionMutexHeldMs;
  n.async_chunk_io_result_processing_ms = phys.AsyncChunkIoResultProcessingMs;
  n.async_chunk_io_world_apply_ms = phys.AsyncChunkIoWorldApplyMs;
  n.async_chunk_io_column_finalize_ms = phys.AsyncChunkIoColumnFinalizeMs;
  n.async_chunk_io_result_requeue_ms = phys.AsyncChunkIoResultRequeueMs;
  n.async_chunk_io_result_requeue_mutex_wait_ms =
      phys.AsyncChunkIoResultRequeueMutexWaitMs;
  n.async_chunk_io_result_requeue_mutex_held_ms =
      phys.AsyncChunkIoResultRequeueMutexHeldMs;
  n.async_chunk_io_load_result_push_mutex_wait_ms =
      phys.AsyncChunkIoLoadResultPushMutexWaitMs;
  n.async_chunk_io_load_result_push_mutex_held_ms =
      phys.AsyncChunkIoLoadResultPushMutexHeldMs;
  n.async_chunk_io_load_result_push_mutex_wait_max_ms =
      phys.AsyncChunkIoLoadResultPushMutexWaitMaxMs;
  n.async_chunk_io_load_result_push_mutex_held_max_ms =
      phys.AsyncChunkIoLoadResultPushMutexHeldMaxMs;
  n.async_chunk_io_save_drain_ms = phys.AsyncChunkIoSaveDrainMs;
  n.async_chunk_io_light_flags_save_ms = phys.AsyncChunkIoLightFlagsSaveMs;
  n.async_chunk_io_load_result_push_n = phys.AsyncChunkIoLoadResultPushN;
  n.async_chunk_io_cancelled_discard_n = phys.AsyncChunkIoCancelledDiscardN;
  n.async_chunk_io_ready_loads_before_n = phys.AsyncChunkIoReadyLoadsBeforeN;
  n.async_chunk_io_selected_loads_n = phys.AsyncChunkIoSelectedLoadsN;
  n.async_chunk_io_processed_loads_n = phys.AsyncChunkIoProcessedLoadsN;
  n.async_chunk_io_requeued_loads_n = phys.AsyncChunkIoRequeuedLoadsN;
  n.async_chunk_io_applied_slices_n = phys.AsyncChunkIoAppliedSlicesN;
  n.async_chunk_io_saves_processed_n = phys.AsyncChunkIoSavesProcessedN;
  n.async_chunk_io_load_pending_jobs_n = phys.AsyncChunkIoLoadPendingJobsN;
  n.async_chunk_io_load_active_jobs_n = phys.AsyncChunkIoLoadActiveJobsN;
  n.async_chunk_io_load_workers_n = phys.AsyncChunkIoLoadWorkersN;
  n.async_chunk_io_background_pending_jobs_n =
      phys.AsyncChunkIoBackgroundPendingJobsN;
  n.async_chunk_io_background_active_jobs_n =
      phys.AsyncChunkIoBackgroundActiveJobsN;
  n.async_chunk_io_background_workers_n = phys.AsyncChunkIoBackgroundWorkersN;
  n.async_chunk_io_load_result_queue_depth_n =
      phys.AsyncChunkIoLoadResultQueueDepthN;
  n.async_chunk_io_save_result_queue_depth_n =
      phys.AsyncChunkIoSaveResultQueueDepthN;
  n.async_chunk_io_apply_time_budget_hit = phys.AsyncChunkIoApplyTimeBudgetHit;
  n.async_io_ms = phys.AsyncIoMs;
  n.relight_drain_ms = phys.RelightDrainMs;
  n.relight_capture_ms = phys.RelightCaptureMs;
  n.relight_capture_lock_wait_ms = phys.RelightCaptureLockWaitMs;
  n.relight_snapshot_copy_ms = phys.RelightSnapshotCopyMs;
  n.relight_dependency_stamp_ms = phys.RelightDependencyStampMs;
  n.relight_submit_setup_ms = phys.RelightSubmitSetupMs;
  n.relight_queue_submit_ms = phys.RelightQueueSubmitMs;
  n.relight_apply_ms = phys.RelightApplyMs;
  n.relight_apply_policy_ms = phys.RelightApplyPolicyMs;
  n.relight_apply_validation_ms = phys.RelightApplyValidationMs;
  n.relight_apply_light_ms = phys.RelightApplyLightMs;
  n.relight_apply_install_ms = phys.RelightApplyInstallMs;
  n.relight_drain_completed_ms = phys.RelightDrainCompletedMs;
  n.relight_merge_light_ms = phys.RelightMergeLightMs;
  n.relight_light_chunks_n = phys.RelightLightChunksN;
  n.relight_light_skip_n = phys.RelightLightSkipN;
  n.repair_reticket_deferred_n = phys.RepairReticketDeferredN;
  n.apply_binding = phys.ApplyBinding;
  n.visible_black_focus_raw_n = phys.VisibleBlackFocusRawN;
  n.relight_fifo_drop_n = phys.RelightFifoDropN;
  n.relight_fifo_overflow_drop_n = phys.RelightFifoOverflowDropN;
  n.relight_fifo_protect_block_n = phys.RelightFifoProtectBlockN;
  n.relight_fifo_pin_saved_n = phys.RelightFifoPinSavedN;
  n.mesh_sync_ms = phys.MeshSyncMs;
  n.mesh_snapshot_ms = phys.MeshSnapshotMs;
  n.mesh_immediate_ms = phys.MeshImmediateMs;
  n.mesh_immediate_count = phys.MeshImmediateCount;
  n.mesh_dirty_tick_ms = phys.MeshDirtyTickMs;
  n.mesh_dirty_pre_prune_ms = phys.MeshDirtyPrePruneMs;
  n.mesh_dirty_prune_ms = phys.MeshDirtyPruneMs;
  n.mesh_dirty_prune_n = phys.MeshDirtyPruneN;
  n.mesh_dirty_sort_ms = phys.MeshDirtySortMs;
  n.mesh_dirty_drain_ms = phys.MeshDirtyDrainMs;
  n.mesh_dirty_drain_n = phys.MeshDirtyDrainN;
  n.mesh_dirty_schedule_ms = phys.MeshDirtyScheduleMs;
  n.mesh_dependency_queued_n = phys.MeshDependencyQueuedN;
}

void CollectStreamingAndWarmupMetrics(UWorld &world,
                                      const PhysicsTelemetry &phys,
                                      FrameNumbers &n)
{
  n.mesh_dependency_applied_n = phys.MeshDependencyAppliedN;
  n.mesh_dependency_backlog_n = phys.MeshDependencyBacklogN;
  n.mesh_dirty_schedule_ok_n = phys.MeshDirtyScheduleOkN;
  n.mesh_dirty_schedule_ok_fm_n = phys.MeshDirtyScheduleOkFmN;
  n.mesh_dirty_schedule_ok_remesh_n = phys.MeshDirtyScheduleOkRemeshN;
  n.mesh_dirty_schedule_skip_n = phys.MeshDirtyScheduleSkipN;
  n.mesh_dirty_schedule_skip_pipeline_n = phys.MeshDirtyScheduleSkipPipelineN;
  n.mesh_dirty_schedule_skip_snapshot_n = phys.MeshDirtyScheduleSkipSnapshotN;
  n.mesh_snapshot_defer_time_budget_n = phys.MeshSnapshotDeferTimeBudgetN;
  n.mesh_snapshot_defer_refresh_budget_n = phys.MeshSnapshotDeferRefreshBudgetN;
  n.mesh_snapshot_budget_ms = phys.MeshSnapshotBudgetMs;
  n.capture_snapshot_cost_ema_ms = phys.CaptureSnapshotCostEmaMs;
  n.mesh_snapshot_refresh_credits_initial_n =
      phys.MeshSnapshotRefreshCreditsInitialN;
  n.mesh_snapshot_refresh_credits_remaining_n =
      phys.MeshSnapshotRefreshCreditsRemainingN;
  n.first_mesh_capture_reserve_remaining_n =
      phys.FirstMeshCaptureReserveRemainingN;
  n.light_repair_capture_reserve_remaining_n =
      phys.LightRepairCaptureReserveRemainingN;
  n.mesh_snapshot_firstmesh_refresh_defers_n =
      phys.MeshSnapshotFirstMeshRefreshDefersN;
  n.mesh_snapshot_remesh_refresh_defers_n =
      phys.MeshSnapshotRemeshRefreshDefersN;
  n.mesh_snapshot_defer_pipeline_bytes_n = phys.MeshSnapshotDeferPipelineBytesN;
  n.mesh_snapshot_defer_missing_band_n = phys.MeshSnapshotDeferMissingBandN;
  n.mesh_snapshot_defer_dependency_n = phys.MeshSnapshotDeferDependencyN;
  n.mesh_snapshot_defer_publication_n = phys.MeshSnapshotDeferPublicationN;
  n.mesh_snapshot_defer_store_commit_n = phys.MeshSnapshotDeferStoreCommitN;
  n.mesh_dirty_schedule_skip_softdefer_n = phys.MeshDirtyScheduleSkipSoftDeferN;
  n.mesh_dirty_schedule_skip_locked_n = phys.MeshDirtyScheduleSkipLockedN;
  n.mesh_dirty_schedule_skip_orphan_n = phys.MeshDirtyScheduleSkipOrphanN;
  n.mesh_dirty_schedule_skip_remesh_starve_n =
      phys.MeshDirtyScheduleSkipRemeshStarveN;
  n.mesh_dirty_schedule_skip_other_n = phys.MeshDirtyScheduleSkipOtherN;
  n.mesh_dirty_schedule_skip_outside_focus_n =
      phys.MeshDirtyScheduleSkipOutsideFocusFmN;
  n.fm_consumer_starved_active = phys.FmConsumerStarvedActive;
  n.keep_ring_shrink_n = phys.KeepRingShrinkN;
  n.freechunk_live_n = phys.FreeChunkLiveN;
  n.capture_bg_cap_n = phys.CaptureBgCapN;
  n.capture_band_cy = phys.CaptureBandCy;
  n.mesh_dirty_gpu_ms = phys.MeshDirtyGpuMs;
  n.mesh_dirty_gpu_n = phys.MeshDirtyGpuN;
  n.mesh_dirty_sync_ms = phys.MeshDirtySyncMs;
  n.mesh_dirty_sync_n = phys.MeshDirtySyncN;
  n.mesh_gpu_kick_ms = phys.MeshGpuKickMs;
  n.mesh_gpu_finish_ms = phys.MeshGpuFinishMs;
  n.mesh_async_drain_ms = phys.MeshAsyncDrainMs;
  n.mesh_capture_store_hit_n = phys.MeshCaptureStoreHitN;
  n.mesh_capture_store_miss_n = phys.MeshCaptureStoreMissN;
  n.mesh_capture_store_entries_n = phys.MeshCaptureStoreEntriesN;
  n.mesh_capture_store_stale_evictions_n = phys.MeshCaptureStoreStaleEvictionsN;
  n.mesh_capture_store_capacity_evictions_n =
      phys.MeshCaptureStoreCapacityEvictionsN;
  n.mesh_capture_store_pressure_evictions_n =
      phys.MeshCaptureStorePressureEvictionsN;
  n.mesh_snapshot_pending_bytes = phys.MeshSnapshotPendingBytes;
  n.dirty_touch_n = phys.DirtyTouchN;
  n.dirty_revisit_same_n = phys.DirtyRevisitSameN;
  n.dirty_fm_n = phys.DirtyFmN;
  n.dirty_remesh_n = phys.DirtyRemeshN;
  n.prep_unfinished_calls_n = phys.PrepUnfinishedCallsN;
  n.prep_unfinished_full_n = phys.PrepUnfinishedFullN;
  n.prep_unfinished_incremental_n = phys.PrepUnfinishedIncrementalN;
  n.unfinished_cache_hit_n = phys.UnfinishedCacheHitN;
  n.unfinished_cache_overflow_n = phys.UnfinishedCacheOverflowN;
  n.dirty_admit_budget_end = phys.DirtyAdmitBudgetEnd;
  n.first_mesh_schedule_cap = phys.FirstMeshScheduleCap;
  n.first_mesh_schedule_effective_cap = phys.FirstMeshScheduleEffectiveCap;
  n.fm_dirty_enqueue_reserve_n = phys.FmDirtyEnqueueReserveN;
  n.remesh_schedule_cap = phys.RemeshScheduleCap;
  n.schedule_lane_starve_reason = phys.ScheduleLaneStarveReason;
  n.remesh_protect_lit_settle_n = phys.RemeshProtectLitSettleN;
  n.relight_trim_far_n = phys.RelightTrimFarN;
  n.player_x = phys.PlayerX;
  n.player_y = phys.PlayerY;
  n.player_z = phys.PlayerZ;
  n.phase_budget_over = phys.PhaseBudgetOver;
  n.phase_miss_carve_out = phys.PhaseMissCarveOut;
  n.miss_reserved_ms = phys.MissReservedMs;
  n.emerge_budget_ms = phys.EmergeBudgetCapMs;
  {
    const auto &rs = world.GetRenderSettings();
    n.render_preset = static_cast<int>(rs.Preset);
    n.async_meshing = rs.AsyncMeshing ? 1 : 0;
  }
  n.mesh_emerge_prep_ms = phys.MeshEmergePrepMs;
  n.mesh_emerge_prep_missing_ms = phys.MeshEmergePrepMissingMs;
  n.mesh_emerge_prep_unfinished_ms = phys.MeshEmergePrepUnfinishedMs;
  n.mesh_emerge_prep_sticky_ms = phys.MeshEmergePrepStickyMs;
  n.mesh_emerge_prep_drop_dirty_ms = phys.MeshEmergePrepDropDirtyMs;
  n.mesh_emerge_prep_other_ms = phys.MeshEmergePrepOtherMs;
  n.prep_admission_ms = phys.PrepAdmissionMs;
  n.prep_schedule_clamp_ms = phys.PrepScheduleClampMs;
  n.prep_softdefer_policy_ms = phys.PrepSoftdeferPolicyMs;
  n.prep_isolated_miss_ms = phys.PrepIsolatedMissMs;
  n.prep_refresh_pressure_ms = phys.PrepRefreshPressureMs;
  n.prep_refresh_miss_ms = phys.PrepRefreshMissMs;
  n.prep_refresh_miss_radius_query_ms = phys.PrepRefreshMissRadiusQueryMs;
  n.prep_refresh_screen_ray_probe_ms = phys.PrepRefreshScreenRayProbeMs;
  n.prep_refresh_find_nearest_ms = phys.PrepRefreshFindNearestMs;
  n.prep_refresh_miss_other_ms = phys.PrepRefreshMissOtherMs;
  n.prep_refresh_pending_ms = phys.PrepRefreshPendingMs;
  n.prep_refresh_sticky_ms = phys.PrepRefreshStickyMs;
  n.prep_refresh_unfinished_ms = phys.PrepRefreshUnfinishedMs;
  n.prep_refresh_vb_ms = phys.PrepRefreshVbMs;
  n.prep_refresh_darkface_ms = phys.PrepRefreshDarkfaceMs;
  n.prep_refresh_facing_ms = phys.PrepRefreshFacingMs;
  n.prep_refresh_underfeet_ms = phys.PrepRefreshUnderfeetMs;
  n.prep_refresh_dirty_ms = phys.PrepRefreshDirtyMs;
  n.prep_refresh_pressure_eval_ms = phys.PrepRefreshPressureEvalMs;
  n.prep_refresh_underfeet_probe_ms = phys.PrepRefreshUnderfeetProbeMs;
  n.prep_refresh_ring_resync_ms = phys.PrepRefreshRingResyncMs;
  n.prep_refresh_vb_raw_ms = phys.PrepRefreshVbRawMs;
  n.prep_refresh_gap_ms = phys.PrepRefreshGapMs;
  n.prep_refresh_self_ms = phys.PrepRefreshSelfMs;
  n.mesh_emerge_prep_self_ms = phys.MeshEmergePrepSelfMs;
  n.scene_filter_ready_ms = phys.SceneFilterReadyMs;
  n.scene_opaque_draw_ms = phys.SceneOpaqueDrawMs;
  n.scene_opaque_refresh_ms = phys.SceneOpaqueRefreshMs;
  n.scene_opaque_cull_ms = phys.SceneOpaqueCullMs;
  n.opaque_cull_skipped = phys.OpaqueCullSkippedN;
  n.gpu_compact_fail_open_n = phys.GpuCompactFailOpenN;
  n.scene_opaque_gpu_draw_ms = phys.SceneOpaqueGpuDrawMs;
  n.scene_opaque_packed_ms = phys.SceneOpaquePackedMs;
  n.scene_opaque_cross_ms = phys.SceneOpaqueCrossMs;
  n.scene_depth_capture_ms = phys.SceneDepthCaptureMs;
  n.scene_transparent_ms = phys.SceneTransparentMs;
  n.scene_overlays_ms = phys.SceneOverlaysMs;
  n.scene_self_ms = phys.SceneSelfMs;
  n.prep_refresh_camera_complete_ms = phys.PrepRefreshCameraCompleteMs;
  n.prep_refresh_body_ms = phys.PrepRefreshBodyMs;
  n.prep_refresh_setup_ms = phys.PrepRefreshSetupMs;
  n.prep_refresh_setup_focus_ms = phys.PrepRefreshSetupFocusMs;
  n.prep_refresh_setup_ring_ms = phys.PrepRefreshSetupRingMs;
  n.prep_refresh_setup_capture_ms = phys.PrepRefreshSetupCaptureMs;
  n.prep_refresh_setup_probe_ms = phys.PrepRefreshSetupProbeMs;
  n.prep_refresh_input_fill_ms = phys.PrepRefreshInputFillMs;
  n.prep_refresh_diet_flags_ms = phys.PrepRefreshDietFlagsMs;
  n.prep_warmup_ms = phys.PrepWarmupMs;
  n.prep_softdefer_pre_ms = phys.PrepSoftdeferPreMs;
  n.prep_dirty_thrash_ms = phys.PrepDirtyThrashMs;
  n.prep_schedule_policy_ms = phys.PrepSchedulePolicyMs;
  n.prep_spawn_ring_query_ms = phys.PrepSpawnRingQueryMs;
  n.prep_drop_remesh_ms = phys.PrepDropRemeshMs;
  n.prep_cancel_async_ms = phys.PrepCancelAsyncMs;
  n.prep_post_admit_drain_ms = phys.PrepPostAdmitDrainMs;
  n.prep_hole_force_ms = phys.PrepHoleForceMs;
  n.prep_sched_other_ms = phys.PrepSchedOtherMs;
  n.prep_refresh_deadline_hit = phys.PrepRefreshDeadlineHit;
  n.prep_deadline_hit = phys.PrepDeadlineHit;
  n.prep_find_nearest_n = phys.PrepFindNearestN;
  n.prep_drain_idle_n = phys.PrepDrainIdleN;
  n.prep_drop_remesh_n = phys.PrepDropRemeshN;
  n.prep_cancel_async_n = phys.PrepCancelAsyncN;
  n.prep_heavy_walk_n = phys.PrepHeavyWalkN;
  n.focus_dirty_reconcile_delta = phys.FocusDirtyReconcileDelta;
  n.rim_witness_latched = phys.RimWitnessLatched;
  n.rim_hole_pressure = phys.RimHolePressure;
  n.rim_perf_diet = phys.RimPerfDiet;
  n.miss_witness_retarget_n = phys.MissWitnessRetargetN;
  n.stop_vb_drain_frames = phys.StopVbDrainFrames;
  n.stop_vb_budget_active = phys.StopVbBudgetActive;
  n.stop_vb_stuck_frames = phys.StopVbStuckFrames;
  n.miss_witness_age_frames = phys.MissWitnessAgeFramesReport;
  n.miss_stuck_run_frames = phys.MissStuckRunFrames;
  n.miss_witness_remesh_n = phys.MissWitnessRemeshN;
  n.miss_completion_stuck_frames = phys.MissCompletionStuckFrames;
  n.relight_apply_to_markrelit_n = phys.RelightApplyToMarkRelitN;
  n.markrelit_to_fm_dirty_n = phys.MarkRelitToFmDirtyN;
  n.fm_dirty_to_gpu_finish_n = phys.FmDirtyToGpuFinishN;
  n.fm_dirty_gpu_watch_n = phys.FmDirtyGpuWatchN;
  n.fm_dirty_gpu_watch_max_age = phys.FmDirtyGpuWatchMaxAge;
  n.fm_dirty_gpu_watch_timeout_delta = phys.FmDirtyGpuWatchTimeoutDelta;
  n.gpu_finish_watch_rim_n = phys.GpuFinishWatchRimN;
  n.ingress_debt_level = phys.IngressDebtLevel;
  n.ingress_debt_streak = phys.IngressDebtStreak;
  n.prep_column_flow_drain_ms = phys.PrepColumnFlowDrainMs;
  n.prep_sync_focus_ring_ms = phys.PrepSyncFocusRingMs;
  n.prep_recover_ms = phys.PrepRecoverMs;
  n.prep_refresh_has_missing_ms = phys.PrepRefreshHasMissingMs;
  n.markrelit_chain_progress_frames = phys.MarkRelitChainProgressFrames;
  n.miss_sla_kick_n = phys.MissSlaKickN;
  n.prep_pending_light_ms = phys.PrepPendingLightMs;
  n.prep_black_sticky_ms = phys.PrepBlackStickyMs;
  n.prep_dirty_count_ms = phys.PrepDirtyCountMs;
  n.prep_softdefer_setup_ms = phys.PrepSoftdeferSetupMs;
  n.softdefer_empty_scan_ms = phys.SoftdeferEmptyScanMs;
  n.softdefer_empty_own_ms = phys.SoftdeferEmptyOwnMs;
  n.keep_cols = phys.KeepCols;
  n.visual_cols = phys.VisualCols;
  n.idle_prefetch_ms = phys.IdlePrefetchMs;
  n.prefetch_visual_ops = phys.PrefetchVisualOps;
  n.prefetch_keep_ops = phys.PrefetchKeepOps;
  n.gen_backlog_total = phys.GenBacklogTotal;
  const auto &md = world.GetMovementDiagnostics();
  n.flat_ms = md.flatRebuildMs;
  n.gen_q = md.genQueuePending;
  n.mesh_async = md.asyncMeshInFlight;
  n.dirty = md.dirtyChunksPending;
  n.stream_loads = phys.StreamLoads;
  n.stream_async_queued = phys.StreamAsyncQueued;
  n.stream_unloads = phys.StreamUnloads;
  n.stream_saves = phys.StreamSaves;
  n.stream_unload_candidates = phys.StreamUnloadCandidates;
  n.stream_unload_vetoes = phys.StreamUnloadVetoes;
  n.stream_unload_active_work_invalidated =
      phys.StreamUnloadActiveWorkInvalidated;
  n.stream_ingress_ops = phys.StreamIngressOps;
  n.stream_disk_complete_n = phys.StreamDiskCompleteN;
  n.stream_gen_commit_n = phys.StreamGenCommitN;
  n.frontier_pressure = phys.FrontierPressure;
  n.stream_ring_blocked = phys.StreamRingBlocked;
  n.stream_near_skipped = phys.StreamNearSkipped;
  n.stream_load_candidates = phys.StreamLoadCandidates;
  n.allow_proc_fill = phys.AllowProcFill;
  n.column_absent_in_rd_n = phys.ColumnAbsentInRdN;
  n.column_loaded_no_mesh_n = phys.ColumnLoadedNoMeshN;
  n.focus_visual_terrain_incomplete_n = phys.FocusVisualTerrainIncompleteN;
  n.focus_visual_pending_light_n = phys.FocusVisualPendingLightN;
  n.focus_visual_sticky_remesh_n = phys.FocusVisualStickyRemeshN;
  n.focus_visual_stale_dark_n = phys.FocusVisualStaleDarkN;
  n.focus_visual_missing_mesh_n = phys.FocusVisualMissingMeshN;
  n.mesh_radii = phys.MeshRadii;
  n.focus_visual_gpu_in_flight_n = phys.FocusVisualGpuInFlightN;
  n.focus_visual_not_loaded_n = phys.FocusVisualNotLoadedN;
  n.focus_visual_not_ready_state_n = phys.FocusVisualNotReadyStateN;
  n.focus_visual_face_debt_n = phys.FocusVisualFaceDebtN;
  n.focus_visual_ready_n = phys.FocusVisualReadyN;
  n.focus_data_census_valid = phys.FocusDataCensusValid;
  n.focus_data_sample_age_frames = phys.FocusDataSampleAgeFrames;
  n.focus_data_solid_slice_n = phys.FocusDataSolidSliceN;
  n.focus_data_air_slice_n = phys.FocusDataAirSliceN;
  n.focus_data_absent_slice_n = phys.FocusDataAbsentSliceN;
  n.focus_data_non_air_voxel_n = phys.FocusDataNonAirVoxelN;
  n.focus_data_band_solid_slice_n = phys.FocusDataBandSolidSliceN;
  n.focus_data_band_solid_mesh_n = phys.FocusDataBandSolidMeshN;
  n.focus_data_band_solid_no_drawable_n = phys.FocusDataBandSolidNoDrawableN;
  n.focus_data_band_solid_satisfying_n = phys.FocusDataBandSolidSatisfyingN;
  n.focus_data_band_solid_accepted_empty_n =
      phys.FocusDataBandSolidAcceptedEmptyN;
  n.focus_data_band_solid_pending_mesh_n = phys.FocusDataBandSolidPendingMeshN;
  n.focus_data_band_solid_pending_work_n = phys.FocusDataBandSolidPendingWorkN;
  n.focus_data_band_solid_unowned_n = phys.FocusDataBandSolidUnownedN;
  n.focus_data_camera_band_solid_slice_n = phys.FocusDataCameraBandSolidSliceN;
  n.focus_data_camera_band_solid_no_drawable_n =
      phys.FocusDataCameraBandSolidNoDrawableN;
  n.focus_data_camera_band_solid_satisfying_n =
      phys.FocusDataCameraBandSolidSatisfyingN;
  n.focus_data_camera_band_solid_pending_work_n =
      phys.FocusDataCameraBandSolidPendingWorkN;
  n.focus_data_camera_band_solid_unowned_n =
      phys.FocusDataCameraBandSolidUnownedN;
  n.focus_data_band_solid_unresolved_no_work_n =
      phys.FocusDataBandSolidUnresolvedNoWorkN;
  n.focus_data_band_solid_draw_gate_closed_n =
      phys.FocusDataBandSolidDrawGateClosedN;
  n.focus_data_band_solid_draw_ready_n = phys.FocusDataBandSolidDrawReadyN;
  n.focus_data_band_solid_gpu_live_n = phys.FocusDataBandSolidGpuLiveN;
}

void CollectEmergeAndFocusMetrics(UWorld &world, const PhysicsTelemetry &phys,
                                  FrameNumbers &n)
{
  n.column_bump_denied = phys.ColumnBumpDenied;
  n.column_flow_upgrade_n = phys.ColumnFlowUpgradeN;
  n.column_flow_drained_n = phys.ColumnFlowDrainedN;
  n.column_flow_deferred_n = phys.ColumnFlowDeferredN;
  n.column_flow_queue_live_n = phys.ColumnFlowQueueLiveN;
  n.column_flow_queue_stale_heap_n = phys.ColumnFlowQueueStaleHeapN;
  n.column_flow_probed_n = phys.ColumnFlowProbedN;
  n.column_flow_cooldown_deferred_n = phys.ColumnFlowCooldownDeferredN;
  n.column_flow_probe_budget_hit_n = phys.ColumnFlowProbeBudgetHitN;
  n.column_flow_post_deadline_unit_ms_max =
      phys.ColumnFlowPostDeadlineUnitMsMax;
  n.column_flow_drain_request_n = phys.ColumnFlowDrainRequestN;
  n.column_flow_critical_units_at_entry_n =
      phys.ColumnFlowCriticalUnitsAtEntryN;
  n.column_flow_critical_units_at_exit_n = phys.ColumnFlowCriticalUnitsAtExitN;
  n.column_flow_live_first_mesh_n = phys.ColumnFlowLiveFirstMeshN;
  n.column_flow_live_relight_n = phys.ColumnFlowLiveRelightN;
  n.column_flow_live_seam_n = phys.ColumnFlowLiveSeamN;
  n.column_flow_live_promote_n = phys.ColumnFlowLivePromoteN;
  n.column_flow_probed_first_mesh_n = phys.ColumnFlowProbedFirstMeshN;
  n.column_flow_probed_relight_n = phys.ColumnFlowProbedRelightN;
  n.column_flow_probed_seam_n = phys.ColumnFlowProbedSeamN;
  n.column_flow_probed_promote_n = phys.ColumnFlowProbedPromoteN;
  n.column_flow_deferred_first_mesh_n = phys.ColumnFlowDeferredFirstMeshN;
  n.column_flow_deferred_relight_n = phys.ColumnFlowDeferredRelightN;
  n.column_flow_deferred_seam_n = phys.ColumnFlowDeferredSeamN;
  n.column_flow_deferred_promote_n = phys.ColumnFlowDeferredPromoteN;
  n.column_flow_dispatched_first_mesh_n = phys.ColumnFlowDispatchedFirstMeshN;
  n.column_flow_dispatched_relight_n = phys.ColumnFlowDispatchedRelightN;
  n.column_flow_dispatched_seam_n = phys.ColumnFlowDispatchedSeamN;
  n.column_flow_dispatched_promote_n = phys.ColumnFlowDispatchedPromoteN;
  n.column_flow_dispatch_first_mesh_ms_max =
      phys.ColumnFlowDispatchFirstMeshMsMax;
  n.column_flow_dispatch_relight_ms_max = phys.ColumnFlowDispatchRelightMsMax;
  n.column_flow_dispatch_seam_ms_max = phys.ColumnFlowDispatchSeamMsMax;
  n.column_flow_dispatch_promote_ms_max = phys.ColumnFlowDispatchPromoteMsMax;
  n.column_lighting_n = phys.ColumnLightingN;
  n.column_meshing_n = phys.ColumnMeshingN;
  n.column_render_ready_n = phys.ColumnRenderReadyN;
  n.emerge_fsm_meshing_n = phys.ColumnMeshingN;
  n.emerge_fsm_render_ready_n = phys.ColumnRenderReadyN;
  n.column_job_pending_light_n = phys.ColumnJobPendingLightN;
  n.column_job_meshing_n = phys.ColumnJobMeshingN;
  n.column_job_gpu_pending_n = phys.ColumnJobGpuPendingN;
  n.column_job_render_ready_n = phys.ColumnJobRenderReadyN;
  n.column_record_shadow_mismatch_n = phys.ColumnRecordShadowMismatchN;
  n.column_record_shadow_stage_disagree_n =
      phys.ColumnRecordShadowStageDisagreeN;
  n.demand_stop_converged = phys.DemandStopConverged;
  n.demand_unsat_geom = phys.DemandUnsatGeom;
  n.demand_unsat_light = phys.DemandUnsatLight;
  n.demand_unsat_face = phys.DemandUnsatFace;
  n.demand_unsat_coverage = phys.DemandUnsatCoverage;
  n.demand_unsat_retain = phys.DemandUnsatRetain;
  n.visual_obligation_shadow_sample_n = phys.VisualObligationShadowSampleN;
  n.visual_obligation_shadow_mismatch_n = phys.VisualObligationShadowMismatchN;
  // A38 R6: primary defect class from period proxies (mutually exclusive).
  {
    using cutum::ChunkDefectClass;
    using cutum::ClassifyChunkDefect;
    const bool holes = phys.NearFocusHoles > 0 || phys.VisualHoles > 0;
    const bool unfinished = phys.UnfinishedVisual > 0;
    const bool unlit = phys.PendingLightFocus > 0 || phys.LightDebt > 0;
    const bool face = phys.DemandUnsatFace > 0;
    const bool fluid_hitch = false; // stamped from heavy bucket elsewhere
    const ChunkDefectClass cls = ClassifyChunkDefect(
        /*has_voxel_input=*/unfinished || holes, /*has_published=*/!holes,
        /*cull_excluded=*/false, /*light_mismatch=*/unlit && !holes,
        /*seam_peer_debt=*/face && !holes, /*material_mismatch=*/false,
        /*precision=*/false, /*legal_dark=*/false);
    n.defect_class_primary = static_cast<int>(cls);
    (void)fluid_hitch;
  }
  n.pending_light = phys.PendingLightCount;
  n.stream_pressure = phys.StreamPressure;
  if (const auto *streaming = world.GetStreamingService())
    n.pressure_pending_light_n = streaming->GetLastPressureCaps().pending_light_pressure;
  n.pending_light_focus = phys.PendingLightFocus;
  n.focus_cx = phys.FocusChunkX;
  n.view_pose_valid = UWorldViewBinding::TryGetCurrentCameraPose(
      world, n.view_position, n.view_front);
  n.focus_cz = phys.FocusChunkZ;
  n.underfeet_need = phys.UnderfeetNeed;
  n.underfeet_draw_ok = phys.UnderfeetDrawOk;
  n.underfeet_has_mesh = phys.UnderfeetHasMesh;
  n.underfeet_sticky = phys.UnderfeetSticky;
  n.underfeet_pending_light = phys.UnderfeetPendingLight;
  n.underfeet_reason = phys.UnderfeetReason;
  n.underfeet_stage = phys.UnderfeetStage;
  n.underfeet_opaque_present_raw = phys.UnderfeetOpaquePresentRaw;
  n.underfeet_opaque_present_predicted = phys.UnderfeetOpaquePresentPredicted;
  n.underfeet_opaque_present = UnderfeetOpaquePresentForPerf(
      phys.UnderfeetDrawOk != 0, phys.UnderfeetOpaquePresentLatched != 0,
      phys.UnderfeetOpaquePresentPredicted != 0);
  n.lighting_relight_deferred = phys.LightingRelightDeferred;
  n.fog_pull_in_rd = phys.FogPullInRd;
  n.fog_pull_in_margin = phys.FogPullInMargin;
  n.fog_pull_in_start_ratio = phys.FogPullInStartRatio;
  n.fog_presented_start_blocks = phys.FogPresentedStartBlocks;
  n.fog_presented_horizon_blocks = phys.FogPresentedHorizonBlocks;
  n.fog_hole_debt = phys.FogHoleDebt;
  n.prior_lit_hold_n = phys.PriorLitHoldN;
  n.prior_lit_hold_age_max = phys.PriorLitHoldAgeMax;
  n.near_focus_holes = phys.NearFocusHoles;
  n.visual_holes = phys.VisualHoles;
  n.visual_hole_cx = phys.VisualHoleCx;
  n.visual_hole_cy = phys.VisualHoleCy;
  n.visual_hole_cz = phys.VisualHoleCz;
  n.near_mesh_repair_pressure = phys.NearMeshRepairPressure;
  n.near_focus_hole_probe_ran = phys.NearFocusHoleProbeRan;
  n.near_focus_hole_probe_result = phys.NearFocusHoleProbeResult;
  n.near_focus_hole_probe_memo_hit = phys.NearFocusHoleProbeMemoHit;
  n.near_focus_hole_probe_witness_valid = phys.NearFocusHoleProbeWitnessValid;
  n.near_focus_hole_probe_witness_cx = phys.NearFocusHoleProbeWitnessCx;
  n.near_focus_hole_probe_witness_cy = phys.NearFocusHoleProbeWitnessCy;
  n.near_focus_hole_probe_witness_cz = phys.NearFocusHoleProbeWitnessCz;
  n.near_focus_hole_probe_witness_resident =
      phys.NearFocusHoleProbeWitnessResident;
  n.near_focus_hole_probe_witness_has_mesh =
      phys.NearFocusHoleProbeWitnessHasMesh;
  n.near_focus_hole_probe_witness_drawable =
      phys.NearFocusHoleProbeWitnessDrawable;
  n.near_focus_hole_probe_witness_satisfying =
      phys.NearFocusHoleProbeWitnessSatisfying;
  n.near_focus_hole_probe_witness_dirty = phys.NearFocusHoleProbeWitnessDirty;
  n.near_focus_hole_probe_witness_build_in_flight =
      phys.NearFocusHoleProbeWitnessBuildInFlight;
  n.near_focus_hole_probe_witness_pending_gpu_apply =
      phys.NearFocusHoleProbeWitnessPendingGpuApply;
  n.near_focus_hole_probe_witness_pending_gpu_queued =
      phys.NearFocusHoleProbeWitnessPendingGpuQueued;
  n.near_focus_hole_probe_witness_soft_defer_held =
      phys.NearFocusHoleProbeWitnessSoftDeferHeld;
  n.near_focus_hole_probe_witness_geometry_debt =
      phys.NearFocusHoleProbeWitnessGeometryDebt;
  n.near_focus_hole_probe_witness_repairable_debt =
      phys.NearFocusHoleProbeWitnessRepairableDebt;
  n.near_focus_hole_probe_witness_flow_ticket_valid =
      phys.NearFocusHoleProbeWitnessFlowTicketValid;
  n.near_focus_hole_probe_witness_flow_ticket_kind =
      phys.NearFocusHoleProbeWitnessFlowTicketKind;
  n.near_focus_hole_probe_witness_flow_ticket_priority =
      phys.NearFocusHoleProbeWitnessFlowTicketPriority;
  n.near_focus_hole_probe_witness_column_job_stage =
      phys.NearFocusHoleProbeWitnessColumnJobStage;
  n.near_focus_hole_probe_witness_incarnation =
      phys.NearFocusHoleProbeWitnessIncarnation;
  n.near_focus_hole_probe_witness_content_revision =
      phys.NearFocusHoleProbeWitnessContentRevision;
  n.near_focus_hole_probe_witness_light_revision =
      phys.NearFocusHoleProbeWitnessLightRevision;
  n.near_focus_hole_probe_witness_mesh_revision =
      phys.NearFocusHoleProbeWitnessMeshRevision;
  n.near_focus_hole_probe_witness_inflight_source_revision =
      phys.NearFocusHoleProbeWitnessInflightSourceRevision;
  n.near_focus_tracked_witness_valid = phys.NearFocusTrackedWitnessValid;
  n.near_focus_tracked_witness_cx = phys.NearFocusTrackedWitnessCx;
  n.near_focus_tracked_witness_cy = phys.NearFocusTrackedWitnessCy;
  n.near_focus_tracked_witness_cz = phys.NearFocusTrackedWitnessCz;
  n.near_focus_tracked_witness_age_frames =
      phys.NearFocusTrackedWitnessAgeFrames;
  n.near_focus_tracked_witness_distance_blocks =
      phys.NearFocusTrackedWitnessDistanceBlocks;
  n.near_focus_tracked_witness_fog_horizon_blocks =
      phys.NearFocusTrackedWitnessFogHorizonBlocks;
  n.near_focus_tracked_witness_inside_fog =
      phys.NearFocusTrackedWitnessInsideFog;
  n.near_focus_tracked_witness_outcome = phys.NearFocusTrackedWitnessOutcome;
  n.near_focus_tracked_witness_resident = phys.NearFocusTrackedWitnessResident;
  n.near_focus_tracked_witness_has_mesh = phys.NearFocusTrackedWitnessHasMesh;
  n.near_focus_tracked_witness_drawable = phys.NearFocusTrackedWitnessDrawable;
  n.near_focus_tracked_witness_satisfying =
      phys.NearFocusTrackedWitnessSatisfying;
  n.near_focus_tracked_witness_dirty = phys.NearFocusTrackedWitnessDirty;
  n.near_focus_tracked_witness_build_in_flight =
      phys.NearFocusTrackedWitnessBuildInFlight;
  n.near_focus_tracked_witness_pending_gpu_apply =
      phys.NearFocusTrackedWitnessPendingGpuApply;
  n.near_focus_tracked_witness_geometry_debt =
      phys.NearFocusTrackedWitnessGeometryDebt;
  n.near_focus_tracked_witness_flow_ticket_valid =
      phys.NearFocusTrackedWitnessFlowTicketValid;
  n.near_focus_tracked_witness_column_job_stage =
      phys.NearFocusTrackedWitnessColumnJobStage;
  n.near_focus_tracked_witness_outcome_event =
      phys.NearFocusTrackedWitnessOutcomeEvent;
  n.near_focus_tracked_witness_resolved_before_fog_total =
      phys.NearFocusTrackedWitnessResolvedBeforeFogTotal;
  n.near_focus_tracked_witness_entered_fog_unready_total =
      phys.NearFocusTrackedWitnessEnteredFogUnreadyTotal;
  n.near_focus_tracked_witness_resolved_after_fog_total =
      phys.NearFocusTrackedWitnessResolvedAfterFogTotal;
  n.near_focus_tracked_witness_exited_fog_unready_total =
      phys.NearFocusTrackedWitnessExitedFogUnreadyTotal;
  n.near_focus_tracked_witness_sample_ms = phys.NearFocusTrackedWitnessSampleMs;
  n.near_focus_holes_latched = phys.NearFocusHolesLatched;
  n.unfinished_visual = phys.UnfinishedVisual;
  n.light_debt = phys.LightDebt;
  n.focus_missing_mesh = phys.FocusMissingMesh;
  n.miss_cx = phys.MissCx;
  n.miss_cy = phys.MissCy;
  n.miss_cz = phys.MissCz;
  n.miss_horiz = phys.MissHoriz;
  n.focus_miss_flow_ticket_kind = phys.FocusMissFlowTicketKind;
  n.focus_miss_flow_ticket_priority = phys.FocusMissFlowTicketPriority;
  n.focus_miss_column_job_stage = phys.FocusMissColumnJobStage;
  n.focus_miss_mesh_dirty = phys.FocusMissMeshDirty;
  n.focus_miss_build_in_flight = phys.FocusMissBuildInFlight;
  n.focus_miss_pending_gpu_apply = phys.FocusMissPendingGpuApply;
  n.focus_miss_drawable_mesh = phys.FocusMissDrawableMesh;
  n.focus_miss_satisfying_mesh = phys.FocusMissSatisfyingMesh;
  n.focus_proxy_miss_cx = phys.FocusProxyMissCx;
  n.focus_proxy_miss_cy = phys.FocusProxyMissCy;
  n.focus_proxy_miss_cz = phys.FocusProxyMissCz;
  n.focus_proxy_flow_ticket_kind = phys.FocusProxyFlowTicketKind;
  n.focus_proxy_flow_ticket_priority = phys.FocusProxyFlowTicketPriority;
  n.focus_proxy_column_job_stage = phys.FocusProxyColumnJobStage;
  n.focus_proxy_mesh_dirty = phys.FocusProxyMeshDirty;
  n.focus_proxy_build_in_flight = phys.FocusProxyBuildInFlight;
  n.focus_proxy_pending_gpu_apply = phys.FocusProxyPendingGpuApply;
  n.focus_proxy_drawable_mesh = phys.FocusProxyDrawableMesh;
  n.focus_proxy_satisfying_mesh = phys.FocusProxySatisfyingMesh;
  n.focus_proxy_geometry_debt = phys.FocusProxyGeometryDebt;
  n.focus_proxy_repairable_geometry_debt =
      phys.FocusProxyRepairableGeometryDebt;
  n.miss_screen_ray_candidate = phys.MissScreenRayCandidate;
  n.miss_screen_ray_selected_state_valid = phys.MissScreenRaySelectedStateValid;
  n.miss_screen_ray_selected_drawable = phys.MissScreenRaySelectedDrawable;
  n.miss_screen_ray_selected_satisfying = phys.MissScreenRaySelectedSatisfying;
  n.miss_screen_ray_selected_repairable_geometry_debt =
      phys.MissScreenRaySelectedRepairableGeometryDebt;
  n.focus_dark_mesh = phys.FocusDarkMesh;
  n.focus_provisional_light_preview = phys.FocusProvisionalLightPreview;
  n.focus_pending_dark = phys.FocusPendingDark;
  n.focus_sticky_remesh = phys.FocusStickyRemesh;
  n.visible_black_focus_n = phys.VisibleBlackFocusN;
  n.visible_black_no_ticket_n = phys.VisibleBlackNoTicketN;
  n.visible_black_progress_n = phys.VisibleBlackProgressN;
  n.visible_black_stalled_n = phys.VisibleBlackStalledN;
  n.visible_black_stale_lit_n = phys.VisibleBlackStaleLitN;
  n.visible_black_fully_dark_repair_n = phys.VisibleBlackFullyDarkRepairN;
  n.visible_black_fully_dark_no_ticket_n = phys.VisibleBlackFullyDarkNoTicketN;
  n.visible_black_fully_dark_stalled_n = phys.VisibleBlackFullyDarkStalledN;
  n.visible_black_legal_dark_n = phys.VisibleBlackLegalDarkN;
  n.visible_black_census_mismatch = phys.VisibleBlackCensusMismatch;
  n.draw_oracle_missing_resident_n = phys.DrawOracleMissingResidentN;
  n.draw_oracle_missing_command_n = phys.DrawOracleMissingCommandN;
  n.draw_oracle_false_neg_cull_n = phys.DrawOracleFalseNegCullN;
  n.draw_oracle_stale_vertex_light_n = phys.DrawOracleStaleVertexLightN;
  n.stale_vl_rev_n = phys.DrawOracleStaleVlRevN;
  n.fully_dark_census_n = phys.DrawOracleFullyDarkDebtN;
  n.draw_oracle_legal_dark_n = phys.DrawOracleLegalDarkN;
  n.draw_oracle_correct_lit_proxy_n = phys.DrawOracleCorrectLitProxyN;
  n.draw_oracle_fully_dark_debt_n = phys.DrawOracleFullyDarkDebtN;
  n.draw_oracle_fault_n = phys.DrawOracleFaultN;
  n.oldest_missing_resident_age_frames = phys.OldestMissingResidentAgeFrames;
  n.oldest_stale_vertex_light_age_frames = phys.OldestStaleVertexLightAgeFrames;
  n.debt_age_grew_with_schedule_n = phys.DebtAgeGrewWithScheduleN;
  n.focus_not_render_ready = phys.FocusNotRenderReady;
  n.focus_pressure = phys.FocusPressure;
}

void CollectMemoryAndRelightMetrics(UWorld &world, const PhysicsTelemetry &phys,
                                    PerfSession &s, FrameNumbers &n)
{
  n.focus_dirty_chunks = phys.FocusDirtyChunks;
  n.focus_unfinished_ahead = phys.FocusUnfinishedAhead;
  n.focus_unfinished_behind = phys.FocusUnfinishedBehind;
  n.mesh_discarded_late = phys.MeshDiscardedLate;
  n.mesh_discarded_late_epoch = phys.MeshDiscardedLateEpoch;
  n.mesh_discarded_late_job_mismatch = phys.MeshDiscardedLateJobMismatch;
  n.mesh_apply_stale = phys.MeshApplyStale;
  n.mesh_apply_stale_visual = phys.MeshApplyStaleVisual;
  n.mesh_apply_stale_geom = phys.MeshApplyStaleGeom;
  n.mesh_apply_stale_light = phys.MeshApplyStaleLight;
  n.mesh_apply_stale_catalog = phys.MeshApplyStaleCatalog;
  n.mesh_apply_stale_stamp_invalid = phys.MeshApplyStaleStampInvalid;
  n.mesh_apply_stale_rev = phys.MeshApplyStaleRev;
  n.mesh_apply_stale_geom_accepted = phys.MeshApplyStaleGeomAccepted;
  n.mesh_apply_stale_light_accepted = phys.MeshApplyStaleLightAccepted;
  n.mesh_apply_stale_accepted_refresh = phys.MeshApplyStaleAcceptedRefresh;
  n.i3t_hold_empty_spoof_n = phys.I3tHoldEmptySpoofN;
  n.mesh_apply_superseded = phys.MeshApplySuperseded;
  n.mesh_apply_drop_no_active = phys.MeshApplyDropNoActive;
  n.mesh_replace_hole_avoided = phys.MeshReplaceHoleAvoided;
  n.pub_reject_light_invalid = phys.PubRejectLightInvalid;
  n.pub_reject_source_mismatch = phys.PubRejectSourceMismatch;
  n.pub_reject_source_mismatch_delta = phys.PubRejectSourceMismatchDelta;
  n.pub_reject_other = phys.PubRejectOther;
  n.pub_accept_first_publish = phys.PubAcceptFirstPublish;
  n.pending_gpu_applies_n = phys.PendingGpuAppliesN;
  n.pending_gpu_queued_n = phys.PendingGpuQueuedN;
  n.pending_gpu_kicked_n = phys.PendingGpuKickedN;
  n.gpu_mesh_slot_max_n = phys.GpuMeshSlotMaxN;
  n.gpu_mesh_slot_free_n = phys.GpuMeshSlotFreeN;
  n.gpu_mesh_slot_bound_n = phys.GpuMeshSlotBoundN;
  n.gpu_mesh_slot_unbound_allocated_n = phys.GpuMeshSlotUnboundAllocatedN;
  n.gpu_staging_allocation_failure_n = phys.GpuStagingAllocationFailureN;
  n.gpu_staging_allocation_failure_delta =
      phys.GpuStagingAllocationFailureDelta;
  n.gpu_mesh_slot_eviction_n = phys.GpuMeshSlotEvictionN;
  n.gpu_mesh_slot_no_victim_n = phys.GpuMeshSlotNoVictimN;
  n.gpu_zero_quad_slot_release_n = phys.GpuZeroQuadSlotReleaseN;
  n.mesh_pipeline_pending_gpu_n = phys.MeshPipelinePendingGpuN;
  n.mesh_pipeline_async_inflight_n = phys.MeshPipelineAsyncInFlightN;
  n.mesh_pipeline_async_builder_inflight_n =
      phys.MeshPipelineAsyncBuilderInFlightN;
  n.mesh_pipeline_gpu_extract_inflight_n = phys.MeshPipelineGpuExtractInFlightN;
  n.mesh_pipeline_capture_pending_n = phys.MeshPipelineCapturePendingN;
  n.mesh_pipeline_completed_waiting_n = phys.MeshPipelineCompletedWaitingN;
  n.mesh_pipeline_outstanding_n = phys.MeshPipelineOutstandingN;
  n.mesh_pipeline_output_slots = phys.MeshPipelineOutputSlots;
  n.mesh_pipeline_output_headroom_n = phys.MeshPipelineOutputHeadroomN;
  n.mesh_pipeline_backpressure_active = phys.MeshPipelineBackpressureActive;
  n.mesh_pipeline_backpressure_reason = phys.MeshPipelineBackpressureReason;
  n.mesh_pipeline_schedule_requested_n = phys.MeshPipelineScheduleRequestedN;
  n.mesh_pipeline_admission_schedule_cap_n =
      phys.MeshPipelineAdmissionScheduleCapN;
  n.mesh_pipeline_available_schedule_cap_n =
      phys.MeshPipelineAvailableScheduleCapN;
  n.mesh_pipeline_schedule_after_cap_n = phys.MeshPipelineScheduleAfterCapN;
  n.mesh_pipeline_first_mesh_cap_n = phys.MeshPipelineFirstMeshCapN;
  n.mesh_pipeline_remesh_cap_n = phys.MeshPipelineRemeshCapN;
  n.gpu_kick_n = phys.GpuKickN;
  n.gpu_kick_debt_forced_n = phys.GpuKickDebtForcedN;
  n.gpu_kick_defer_reason = phys.GpuKickDeferReason;
  n.gpu_kick_post_drain_n = phys.GpuKickPostDrainN;
  n.gpu_kick_skip_no_queued_n = phys.GpuKickSkipNoQueuedN;
  n.gpu_finish_n = phys.GpuFinishN;
  n.gpu_finish_not_ready_n = phys.GpuFinishNotReadyN;
  n.mesh_schedule_final = phys.MeshScheduleFinal;
  n.mesh_drain_final = phys.MeshDrainFinal;
  n.mesh_admission_mode = phys.MeshAdmissionMode;
  n.post_load_ring_not_ready = phys.PostLoadRingNotReady;
  n.enter_game_warmup_missing_greedy = phys.EnterGameWarmupMissingGreedy;
  n.softdefer_capture_floor_hits = phys.SoftDeferCaptureFloorHits;
  n.softdefer_witness_retarget = phys.SoftDeferWitnessRetarget;
  n.softdefer_ingress_witness_n = phys.SoftDeferIngressWitnessN;
  n.softdefer_capture_retarget_n = phys.SoftDeferCaptureRetargetN;
  n.softdefer_capture_retarget_blocked_n =
      phys.SoftDeferCaptureRetargetBlockedN;
  n.fm_dirty_enqueue_n = phys.FmDirtyEnqueueN;
  n.fm_dirty_enqueue_from_markrelit_n = phys.FmDirtyEnqueueFromMarkRelitN;
  n.fm_dirty_enqueue_from_columnflow_n = phys.FmDirtyEnqueueFromColumnFlowN;
  n.admit_candidates_n = phys.AdmitCandidatesN;
  n.admit_marked_n = phys.AdmitMarkedN;
  n.mesh_pending_capture_n = phys.MeshPendingCaptureN;
  n.mesh_schedule_retry_after_capture_n = phys.MeshScheduleRetryAfterCaptureN;
  n.mesh_worker_inflight_n = phys.MeshWorkerInflightN;
  n.mesh_pending_capture_ready_n = phys.MeshPendingCaptureReadyN;
  n.mesh_pending_capture_stale_n = phys.MeshPendingCaptureStaleN;
  n.mesh_pending_capture_max_age = phys.MeshPendingCaptureMaxAge;
  n.mesh_degraded_capture_n = phys.MeshDegradedCaptureN;
  n.movement_speed = phys.MovementSpeed;
  n.fm_dirty_drain_n = phys.FmDirtyDrainN;
  n.relight_fifo_priority_insert_n = phys.RelightFifoPriorityInsertN;
  n.ticketed_vb_consume_n = phys.TicketedVbConsumeN;
  n.admission_carve_out_frames = phys.AdmissionCarveOutFrames;
  n.admission_carve_out = phys.AdmissionCarveOut;
  n.seed_at_commit_n = phys.SeedAtCommitN;
  n.backpressure_level = phys.BackpressureLevel;
  n.softdefer_witness_horiz = phys.SoftDeferWitnessHoriz;
  n.softdefer_capture_pin_age = phys.SoftDeferCapturePinAge;
  n.miss_owner_stable_frames = phys.MissOwnerStableFrames;
  n.miss_owner_hop_n = phys.MissOwnerHopN;
  n.softdefer_capture_budget = phys.SoftDeferCaptureBudget;
  n.frame_budget_ms = phys.FrameBudgetMs;
  n.capture_over_budget = phys.CaptureOverBudget;
  n.heal_deferred_for_miss = phys.HealDeferredForMiss;
  n.stage_skip_remesh_pending_light = phys.StageSkipRemeshPendingLight;
  n.softdefer_empty_placeholder_n = phys.SoftDeferEmptyPlaceholderN;
  n.softdefer_empty_stuck_n = phys.SoftDeferEmptyStuckN;
  n.softdefer_empty_stuck_cx = phys.SoftDeferEmptyStuckCx;
  n.softdefer_empty_stuck_cy = phys.SoftDeferEmptyStuckCy;
  n.softdefer_empty_stuck_cz = phys.SoftDeferEmptyStuckCz;
  n.softdefer_empty_stuck_horiz = phys.SoftDeferEmptyStuckHoriz;
  n.softdefer_empty_age_max_frames = phys.SoftDeferEmptyAgeMaxFrames;
  n.softdefer_empty_owned_n = phys.SoftDeferEmptyOwnedN;
  n.softdefer_owned_no_gpu_n = phys.SoftDeferOwnedNoGpuN;
  n.enter_settle_soft_force_with_debt = phys.EnterSettleSoftForceWithDebt;
  n.mesh_warmup_timeout_dirty_residual = phys.MeshWarmupTimeoutDirtyResidual;
  n.enter_soft_settle_blocked_dirty_residual =
      phys.EnterSoftSettleBlockedDirtyResidual;
  n.enter_mesh_dirty_residual_n = phys.EnterMeshDirtyResidualN;
  n.visibility_debt = phys.VisibilityDebt;
  n.visibility_debt_hinterland = phys.VisibilityDebtHinterland;
  n.visibility_debt_sample_valid = phys.VisibilityDebtSampleValid;
  n.visibility_debt_hinterland_sample_valid =
      phys.VisibilityDebtHinterlandSampleValid;
  n.softdefer_empty_publish_avoided = phys.SoftDeferEmptyPublishAvoided;
  n.softdefer_held_n = phys.SoftDeferHeldN;
  n.softdefer_held_age_max = phys.SoftDeferHeldAgeMax;
  n.empty_backlog_n = phys.EmptyBacklogN;
  n.phase_abort_heavy = phys.PhaseAbortHeavy;
  n.skip_empty_emerge = phys.SkipEmptyEmerge;
  n.abort_schedule_final = phys.AbortScheduleFinal;
  n.abort_drain_final = phys.AbortDrainFinal;
  n.pending_cols = phys.PendingFocusCols;
  ++s.FramesSinceMemSample;
  if (s.FramesSinceMemSample >= 30)
  {
    const ProcessMemorySample memory =
        UProcessMemorySampler::SampleAndRecordNow();
    if (memory.Observed)
    {
      s.LastRssMb = memory.WorkingSetMb;
      s.LastPrivateMb = memory.PrivateMb;
    }
    s.FramesSinceMemSample = 0;
  }
  else if (s.LastPrivateMb <= 0.0 && s.LastRssMb <= 0.0)
  {
    const double cachedPrivate = UProcessMemorySampler::GetLastPrivateMb();
    const double cachedRss = UProcessMemorySampler::GetLastRssMb();
    if (cachedPrivate > 0.0 || cachedRss > 0.0)
    {
      s.LastPrivateMb = cachedPrivate;
      s.LastRssMb = cachedRss;
    }
  }
  n.rss_mb = s.LastRssMb;
  n.private_mb = s.LastPrivateMb;
  const auto &chunks = world.GetBlockWorld().GetChunkManager();
  n.chunk_count = static_cast<int>(chunks.GetResidentChunkCount());
  n.resident_terrain_columns = chunks.GetResidentTerrainColumnCount();
  n.resident_geometry_columns = chunks.GetResidentGeometryColumnCount();
  n.streaming_column_records = world.GetColumnRecords().Size();
  n.pending_light_ranges = world.GetPendingLightBeforeMeshCount();
  n.terrain_relight_queues = world.GetTerrainRelightQueueSizes();
  n.greedy_vertices = world.GetRenderInstanceCount();
  n.mesh_completed_n = phys.MeshCompletedN;
  n.mesh_completed_cap = phys.MeshCompletedCap;
  n.mesh_completed_discarded = phys.MeshCompletedDiscarded;
  n.relight_completed_n = phys.RelightCompletedN;
  n.relight_completed_cap = phys.RelightCompletedCap;
  n.relight_completed_discarded = phys.RelightCompletedDiscarded;
  n.relight_capture_col_horiz = phys.RelightCaptureColHoriz;
  n.relight_capture_finalize = phys.RelightCaptureFinalize;
  n.relight_capture_hot_skip_draw_gate = phys.RelightCaptureHotSkipDrawGate;
  n.relight_capture_stop_reason = phys.RelightCaptureStopReason;
  n.cooperative_streaming_tick_blocked =
      world.BlocksAsyncRelightDrain() ? 1 : 0;
  n.relight_inflight_n = world.GetAsyncRelightInFlightCount();
  n.relight_capture_inflight_n = phys.RelightCaptureInFlightN;
  n.relight_capture_inflight_limit = phys.RelightCaptureInFlightLimit;
  n.relight_capture_inflight_scan_n = phys.RelightCaptureInflightScanN;
  n.relight_capture_band_cy_span = phys.RelightCaptureBandCySpan;
  n.relight_capture_full_n = phys.RelightCaptureFullN;
  n.relight_capture_neighbor_light_n = phys.RelightCaptureNeighborLightN;
  n.relight_witness_hold_n = phys.RelightWitnessHoldN;
  n.relight_apply_n = phys.RelightApplyN;
  n.relight_apply_partial_n = phys.RelightApplyPartialN;
  n.relight_apply_final_n = phys.RelightApplyFinalN;
  n.relight_deferred_far_pending = phys.RelightDeferredFarPendingN;
  n.relight_deferred_far_enqueue_n = phys.RelightDeferredFarEnqueueN;
  n.relight_deferred_far_age_admit_n = phys.RelightDeferredFarAgeAdmitN;
  n.relight_note_skipped_dup_n = phys.RelightNoteSkippedDupN;
  n.relight_finalize_dedup_n = phys.RelightFinalizeDedupN;
  n.relight_note_suppressed_plateau_n = phys.RelightNoteSuppressedPlateauN;
  n.relight_apply_plateau_boost_n = phys.RelightApplyPlateauBoostN;
  n.mark_relit_skip_already_dirty_n = phys.MarkRelitSkipAlreadyDirtyN;
  n.mark_relit_skip_already_raa_n = phys.MarkRelitSkipAlreadyRaaN;
  n.mark_relit_prefer_kick_n = static_cast<int>(phys.MarkRelitPreferKickN);
  n.mark_relit_skip_inflight_n = phys.MarkRelitSkipInflightN;
  n.mark_relit_skip_enter_lit_quiesce_n = phys.MarkRelitSkipEnterLitQuiesceN;
  n.mark_relit_schedule_n = phys.MarkRelitScheduleN;
  n.mark_relit_h2_attempt_n = phys.MarkRelitH2AttemptN;
  n.mark_relit_h2_fire_n = phys.MarkRelitH2FireN;
  n.mark_relit_h2_fail_no_ticket_n = phys.MarkRelitH2FailNoTicketN;
  n.mark_relit_h2_fail_progress_n = phys.MarkRelitH2FailProgressN;
  n.mark_relit_hit_stalled_n = phys.MarkRelitHitStalledN;
  n.mark_relit_force_stale_n = phys.MarkRelitForceStaleN;
  n.stalled_sample_n = phys.StalledSampleN;
  n.stalled_sample_has_ticket_n = phys.StalledSampleHasTicketN;
  n.stalled_sample_pending_light_n = phys.StalledSamplePendingLightN;
  n.mark_relit_enqueue_first_mesh_n = phys.MarkRelitEnqueueFirstMeshN;
  n.mark_relit_invoked_n = phys.MarkRelitInvokedN;
  n.mark_missing_primary_n = phys.MarkMissingPrimaryN;
  n.mark_relit_path_primary_consume_n = phys.MarkRelitPathPrimaryConsumeN;
  n.stale_probe_n = phys.StaleProbeCallsN;
  n.mark_relit_total_ms = phys.MarkRelitTotalMs;
  n.mark_relit_setup_ms = phys.MarkRelitSetupMs;
  n.mark_relit_primary_column_ms = phys.MarkRelitPrimaryColumnMs;
  n.mark_relit_snapshot_ms = phys.MarkRelitSnapshotMs;
  n.mark_relit_plan_ms = phys.MarkRelitPlanMs;
  n.mark_relit_exec_ms = phys.MarkRelitExecMs;
  n.mark_relit_mark_dirty_ms = phys.MarkRelitMarkDirtyMs;
  n.mark_relit_band_ms = phys.MarkRelitBandMs;
  n.mark_relit_flow_query_ms = phys.MarkRelitFlowQueryMs;
  n.mark_relit_neighbor_seam_ms = phys.MarkRelitNeighborSeamMs;
  n.mark_relit_prefetch_ms = phys.MarkRelitPrefetchMs;
  n.mark_relit_orphan_ground_ms = phys.MarkRelitOrphanGroundMs;
  n.mark_relit_empty_relit_ms = phys.MarkRelitEmptyRelitMs;
  n.mark_relit_bands_n = phys.MarkRelitBandsN;
}

void CollectGpuAndPressureMetrics(const PhysicsTelemetry &phys, FrameNumbers &n)
{
  n.mark_relit_suppress_enter_settled_n = phys.MarkRelitSuppressEnterSettledN;
  n.sticky_insert_stale_after_apply_n = phys.StickyInsertStaleAfterApplyN;
  n.sticky_insert_seam_n = phys.StickyInsertSeamN;
  n.sticky_insert_other_n = phys.StickyInsertOtherN;
  n.sticky_erase_drawable_n = phys.StickyEraseDrawableN;
  n.sticky_erase_pending_clear_n = phys.StickyErasePendingClearN;
  n.sticky_erase_pruned_far_n = phys.StickyErasePrunedFarN;
  n.sticky_erase_remesh_commit_n = phys.StickyEraseRemeshCommitN;
  n.sticky_erase_other_n = phys.StickyEraseOtherN;
  n.dirty_n = phys.DirtyN;
  n.pending_light_n = phys.PendingLightN;
  n.relight_fifo_n = phys.RelightFifoN;
  n.dirty_dropped = phys.DirtyDropped;
  n.pending_light_dropped = phys.PendingLightDropped;
  n.pending_light_trim_emerge_n = phys.PendingLightTrimEmergeN;
  n.pending_light_trim_memory_n = phys.PendingLightTrimMemoryN;
  n.relight_fifo_dropped = phys.RelightFifoDropped;
  n.relight_fifo_trim_deferred_total = phys.RelightFifoTrimDeferredTotal;
  n.relight_fifo_overflow_dropped_total = phys.RelightFifoOverflowDroppedTotal;
  n.relight_false_clear_n = phys.RelightFalseClearN;
  n.gpu_pool_used_mb = phys.GpuPoolUsedMb;
  n.gpu_pool_cap_mb = phys.GpuPoolCapMb;
  n.gpu_draw_cmds = phys.GpuDrawCmds;
  n.gpu_cull_ms = phys.GpuCullMs;
  n.gpu_cull_cpu_ms = phys.GpuCullMs;
  n.gpu_cull_submit_cpu_ms = phys.CullSubmitCpuMs;
  n.gpu_cull_exec_ms = phys.CullGpuExecMs;
  n.opaque_mdi_cull_total_ms = phys.OpaqueMdiCullTotalMs;
  n.opaque_mdi_cull_aabb_probe_ms = phys.OpaqueMdiCullAabbProbeCpuMs;
  n.opaque_mdi_cull_fallback_ms = phys.OpaqueMdiCullFallbackCpuMs;
  n.opaque_mdi_cull_setup_ms = phys.OpaqueMdiCullSetupCpuMs;
  n.opaque_mdi_cull_query_poll_ms = phys.OpaqueMdiCullQueryPollCpuMs;
  n.opaque_mdi_cull_post_submit_ms = phys.OpaqueMdiCullPostSubmitCpuMs;
  n.opaque_mdi_cull_stats_poll_ms = phys.OpaqueMdiCullStatsPollCpuMs;
  n.opaque_mdi_cull_stats_fence_poll_ms = phys.OpaqueMdiCullStatsFencePollCpuMs;
  n.opaque_mdi_cull_stats_buffer_read_ms =
      phys.OpaqueMdiCullStatsBufferReadCpuMs;
  n.opaque_mdi_cull_stats_arm_ms = phys.OpaqueMdiCullStatsArmCpuMs;
  n.opaque_mdi_cull_batch_state_ms = phys.OpaqueMdiCullBatchStateCpuMs;
  n.opaque_mdi_cull_post_submit_other_ms =
      phys.OpaqueMdiCullPostSubmitOtherCpuMs;
  n.opaque_mdi_cull_unattributed_ms = phys.OpaqueMdiCullUnattributedCpuMs;
  n.vertex_pool_fill = phys.VertexPoolFill;
  n.gpu_cull_indirect = phys.GpuCullIndirect;
  n.opaque_cmd_total = phys.OpaqueCmdTotal;
  n.opaque_cmd_on = phys.OpaqueCmdOn;
  n.opaque_gpu_packed_n = phys.OpaqueGpuPackedN;
  n.opaque_draw_n = phys.OpaqueDrawN;
  n.opaque_refs_cpu_vis = phys.OpaqueRefsCpuVis;
  n.opaque_refs_render_ready = phys.OpaqueRefsRenderReady;
  n.opaque_mdi_eligible = phys.OpaqueMdiEligible;
  n.cross_batch_count = phys.CrossBatchCount;
  n.cpu_aabb_would_on = phys.CpuAabbWouldOn;
  n.edit_immediate_n = phys.EditImmediateN;
  n.edit_dirty_n = phys.EditDirtyN;
  n.edit_neighbor_pending_frames = phys.EditNeighborPendingFrames;
  n.pool_unsync_uploads = phys.PoolUnsyncUploads;
  n.pool_fence_wait_ms = phys.PoolFenceWaitMs;
  n.pool_retired_pending_n = phys.PoolRetiredPendingN;
  n.pool_free_slot_n = phys.PoolFreeSlotN;
  n.pool_retired_reclaimed_n = phys.PoolRetiredReclaimedN;
  n.pool_fence_timeout_n = phys.PoolFenceTimeoutN;
  n.pool_reserve_bump_n = phys.PoolReserveBumpN;
  n.transparent_sort_rev_changed = phys.TransparentSortRevChanged;
  n.transparent_upload_full_n = phys.TransparentUploadFullN;
  n.transparent_cmd_reorder_n = phys.TransparentCmdReorderN;
  n.transparent_order_only_fail_reason = phys.TransparentOrderOnlyFailReason;
  n.transparent_batch_n = phys.TransparentBatchN;
  n.fluid_transparent_ref_n = phys.FluidTransparentRefN;
  n.fluid_transparent_index_n = phys.FluidTransparentIndexN;
  n.fluid_gpu_batch_n = phys.FluidGpuBatchN;
  n.fluid_gpu_index_n = phys.FluidGpuIndexN;
  n.fluid_packed_range_n = phys.FluidPackedRangeN;
  n.fluid_packed_quad_n = phys.FluidPackedQuadN;
  n.fluid_draw_call_n = phys.FluidDrawCallN;
  n.fluid_submitted_index_capacity_n = phys.FluidSubmittedIndexCapacityN;
  n.fluid_shell_depth_call_n = phys.FluidShellDepthCallN;
  n.fluid_color_pass_call_n = phys.FluidColorPassCallN;
  n.chunk_meshed_culled0 = phys.ChunkMeshedCulled0;
  n.chunk_meshed_unlit = phys.ChunkMeshedUnlit;
  n.chunk_meshed_unlit_hidden = phys.ChunkMeshedUnlitHidden;
  n.chunk_meshed_unlit_preview = phys.ChunkMeshedUnlitPreview;
  n.chunk_not_ready = phys.ChunkNotReady;
  n.dark_face_near_n = phys.DarkFaceNearN;
  n.dark_face_stale_near_n = phys.DarkFaceStaleNearN;
  n.dark_face_void_near_n = phys.DarkFaceVoidNearN;
  n.dark_face_bx = phys.DarkFaceBlockX;
  n.dark_face_by = phys.DarkFaceBlockY;
  n.dark_face_bz = phys.DarkFaceBlockZ;
  n.dark_face_cx = phys.DarkFaceChunkX;
  n.dark_face_cy = phys.DarkFaceChunkY;
  n.dark_face_cz = phys.DarkFaceChunkZ;
  n.dark_face_block_id = phys.DarkFaceBlockId;
  n.dark_face_index = phys.DarkFaceIndex;
  n.dark_face_dist = phys.DarkFaceDist;
  n.gpu_mesh_vbo_dispatch = UGpuGreedyMesher::ConsumeMeshVboDispatchCount();
  n.cpu_light_seed_apply = ConsumeCpuSkylightSeedApplyCount();
  n.gpu_mask_readback = UGpuGreedyMesher::ConsumeMaskReadbackCount();
  n.gpu_transparent_sort_readback = ConsumeGpuTransparentSortReadbackCount();
  n.gpu_cull_stats_readback = ConsumeGpuCullStatsReadbackCount();
  n.cull_stats_sync_read_n = phys.CullStatsSyncReadN;
  n.frame_deadline_remaining_ms = UFrameDeadline::Get().RemainingMs();
  n.publication_progress_unit_n = ConsumePublicationProgressUnitN();
  n.publication_incomplete_material_n = phys.PublicationIncompleteMaterialN;
  n.publication_oom_retain_n = phys.PublicationOomRetainN;
  n.publication_overload_retain_n = phys.PublicationOverloadRetainN;
  n.pubver_changed_without_fresh_n = phys.PubVerChangedWithoutFreshN;
  n.pass_mesh_rev_lag_max = phys.PassMeshRevLagMax;
  n.pass_packed_without_mdi_resident_n = phys.PassPackedWithoutMdiResidentN;
  // Compat alias for older scorecards / N04 docs.
  n.pass_mdi_stale_gpu_resident_n = n.pass_packed_without_mdi_resident_n;
  n.pass_dual_backend_same_coord_n = phys.PassDualBackendSameCoordN;
  n.publication_material_block_id_flip_n = phys.PublicationMaterialBlockIdFlipN;
  n.gpu_blocklight_flood = ConsumeGpuBlocklightFloodCount();
  n.gpu_fluid_readback = ConsumeGpuFluidReadbackCount();
  n.gpu_opaque_emit_gpu = ConsumeGpuOpaqueEmitCount();
  n.gpu_transparent_sort_gpu = ConsumeGpuTransparentSortCount();
  n.gpu_fallback = ConsumeGpuHotPathFallbackCount();
  n.gpu_fluid_scan_on = phys.GpuFluidScanOn;
  n.backend_mesher = phys.BackendMesher;
  n.backend_store = phys.BackendStore;
  n.backend_cull = phys.BackendCull;
  n.backend_fluid = phys.BackendFluid;
  n.backend_lighting_mode = phys.BackendLightingMode;
  n.caps_has_compute = phys.CapsHasCompute;
  n.caps_has_ssbo = phys.CapsHasSsbo;
  n.caps_probe_completed = phys.CapsProbeCompleted;
  n.android_gpu_user_pref = phys.AndroidGpuUserPref;
  n.android_gpu_effective = phys.AndroidGpuEffective;
  n.android_gpu_deny_reason = phys.AndroidGpuDenyReason;
  n.gl_version = phys.GlVersion;
  n.gl_renderer = phys.GlRenderer;
  n.keep_margin_eff = phys.KeepMarginEff;
  n.buffer_expand_events = phys.BufferExpandEvents;
  {
    const auto &tune = URuntimeTuning::Get();
    if (n.private_mb >= static_cast<double>(tune.MemoryBudgetMb))
    {
      n.memory_pressure = 2;
    }
    else if (n.private_mb >= static_cast<double>(tune.MemorySoftMb))
    {
      n.memory_pressure = 1;
    }
    else
    {
      n.memory_pressure = 0;
    }
    // Prefer controller-written pressure when present later.
    if (phys.MemoryPressure > n.memory_pressure)
    {
      n.memory_pressure = phys.MemoryPressure;
    }
  }
}

FrameNumbers ComputeFrameNumbers(UWorld &world, double swap_wait_ms,
                                 double frame_wall_ms, PerfSession &s)
{
  FrameNumbers n;
  const PhysicsTelemetry &phys = world.GetPhysicsTelemetry();
  CollectTimingAndPhysicsMetrics(world, phys, swap_wait_ms, frame_wall_ms, n);
  CollectStreamingAndWarmupMetrics(world, phys, n);
  CollectEmergeAndFocusMetrics(world, phys, n);
  CollectMemoryAndRelightMetrics(world, phys, s, n);
  CollectGpuAndPressureMetrics(phys, n);
  return n;
}

void ApplyPeriodCounterDeltas(const PerfSession &s, const FrameNumbers &n,
                              FrameNumbers &period)
{
  period.mesh_apply_stale_delta =
      n.mesh_apply_stale >= s.MeshApplyStaleAtPeriodStart
          ? n.mesh_apply_stale - s.MeshApplyStaleAtPeriodStart
          : 0;
  period.mesh_apply_stale_geom_delta =
      n.mesh_apply_stale_geom >= s.MeshApplyStaleGeomAtPeriodStart
          ? n.mesh_apply_stale_geom - s.MeshApplyStaleGeomAtPeriodStart
          : 0;
  period.mesh_apply_stale_light_delta =
      n.mesh_apply_stale_light >= s.MeshApplyStaleLightAtPeriodStart
          ? n.mesh_apply_stale_light - s.MeshApplyStaleLightAtPeriodStart
          : 0;
  period.mesh_apply_stale_catalog_delta =
      n.mesh_apply_stale_catalog >= s.MeshApplyStaleCatalogAtPeriodStart
          ? n.mesh_apply_stale_catalog - s.MeshApplyStaleCatalogAtPeriodStart
          : 0;
  period.mesh_apply_stale_stamp_invalid_delta =
      n.mesh_apply_stale_stamp_invalid >=
              s.MeshApplyStaleStampInvalidAtPeriodStart
          ? n.mesh_apply_stale_stamp_invalid -
                s.MeshApplyStaleStampInvalidAtPeriodStart
          : 0;
  period.mesh_apply_stale_geom_accepted_delta =
      n.mesh_apply_stale_geom_accepted >=
              s.MeshApplyStaleGeomAcceptedAtPeriodStart
          ? n.mesh_apply_stale_geom_accepted -
                s.MeshApplyStaleGeomAcceptedAtPeriodStart
          : 0;
  period.mesh_apply_stale_light_accepted_delta =
      n.mesh_apply_stale_light_accepted >=
              s.MeshApplyStaleLightAcceptedAtPeriodStart
          ? n.mesh_apply_stale_light_accepted -
                s.MeshApplyStaleLightAcceptedAtPeriodStart
          : 0;
  period.mesh_apply_stale_accepted_refresh_delta =
      n.mesh_apply_stale_accepted_refresh >=
              s.MeshApplyStaleAcceptedRefreshAtPeriodStart
          ? n.mesh_apply_stale_accepted_refresh -
                s.MeshApplyStaleAcceptedRefreshAtPeriodStart
          : 0;
  period.i3t_hold_empty_spoof_delta =
      n.i3t_hold_empty_spoof_n >= s.I3tHoldEmptySpoofAtPeriodStart
          ? n.i3t_hold_empty_spoof_n - s.I3tHoldEmptySpoofAtPeriodStart
          : 0;
  period.mesh_apply_superseded_delta =
      n.mesh_apply_superseded >= s.MeshApplySupersededAtPeriodStart
          ? n.mesh_apply_superseded - s.MeshApplySupersededAtPeriodStart
          : 0;
  period.mesh_apply_drop_no_active_delta =
      n.mesh_apply_drop_no_active >= s.MeshApplyDropNoActiveAtPeriodStart
          ? n.mesh_apply_drop_no_active - s.MeshApplyDropNoActiveAtPeriodStart
          : 0;
  period.pool_retired_reclaimed_delta =
      n.pool_retired_reclaimed_n >= s.PoolRetiredReclaimedAtPeriodStart
          ? n.pool_retired_reclaimed_n - s.PoolRetiredReclaimedAtPeriodStart
          : 0;
  period.pool_fence_timeout_delta =
      n.pool_fence_timeout_n >= s.PoolFenceTimeoutAtPeriodStart
          ? n.pool_fence_timeout_n - s.PoolFenceTimeoutAtPeriodStart
          : 0;
  period.pool_reserve_bump_delta =
      n.pool_reserve_bump_n >= s.PoolReserveBumpAtPeriodStart
          ? n.pool_reserve_bump_n - s.PoolReserveBumpAtPeriodStart
          : 0;
  period.mesh_completed_discarded_delta =
      n.mesh_completed_discarded >= s.MeshCompletedDiscardedAtPeriodStart
          ? n.mesh_completed_discarded - s.MeshCompletedDiscardedAtPeriodStart
          : 0;
  period.softdefer_capture_floor_hits_delta =
      n.softdefer_capture_floor_hits >= s.SoftDeferCaptureFloorHitsAtPeriodStart
          ? n.softdefer_capture_floor_hits -
                s.SoftDeferCaptureFloorHitsAtPeriodStart
          : 0;
  period.softdefer_witness_retarget_delta =
      n.softdefer_witness_retarget >= s.SoftDeferWitnessRetargetAtPeriodStart
          ? n.softdefer_witness_retarget -
                s.SoftDeferWitnessRetargetAtPeriodStart
          : 0;
  period.mesh_discarded_late_delta =
      n.mesh_discarded_late >= s.MeshDiscardedLateAtPeriodStart
          ? n.mesh_discarded_late - s.MeshDiscardedLateAtPeriodStart
          : 0;
}

void AdvancePeriodCounterBaselines(PerfSession &s, const FrameNumbers &n,
                                   int period_unfinished)
{
  s.LastPeriodUnfinishedVisual = period_unfinished;
  s.MeshApplyStaleAtPeriodStart = n.mesh_apply_stale;
  s.MeshApplyStaleGeomAtPeriodStart = n.mesh_apply_stale_geom;
  s.MeshApplyStaleLightAtPeriodStart = n.mesh_apply_stale_light;
  s.MeshApplyStaleCatalogAtPeriodStart = n.mesh_apply_stale_catalog;
  s.MeshApplyStaleStampInvalidAtPeriodStart = n.mesh_apply_stale_stamp_invalid;
  s.MeshApplyStaleGeomAcceptedAtPeriodStart = n.mesh_apply_stale_geom_accepted;
  s.MeshApplyStaleLightAcceptedAtPeriodStart =
      n.mesh_apply_stale_light_accepted;
  s.MeshApplyStaleAcceptedRefreshAtPeriodStart =
      n.mesh_apply_stale_accepted_refresh;
  s.I3tHoldEmptySpoofAtPeriodStart = n.i3t_hold_empty_spoof_n;
  s.MeshApplySupersededAtPeriodStart = n.mesh_apply_superseded;
  s.MeshApplyDropNoActiveAtPeriodStart = n.mesh_apply_drop_no_active;
  s.PoolRetiredReclaimedAtPeriodStart = n.pool_retired_reclaimed_n;
  s.PoolFenceTimeoutAtPeriodStart = n.pool_fence_timeout_n;
  s.PoolReserveBumpAtPeriodStart = n.pool_reserve_bump_n;
  s.MeshDiscardedLateAtPeriodStart = n.mesh_discarded_late;
  s.MeshCompletedDiscardedAtPeriodStart = n.mesh_completed_discarded;
  s.SoftDeferCaptureFloorHitsAtPeriodStart = n.softdefer_capture_floor_hits;
  s.SoftDeferWitnessRetargetAtPeriodStart = n.softdefer_witness_retarget;
}

} // namespace

PerfSession &GetPerfSession()
{
  static PerfSession s;
  return s;
}

bool IsPerfLogEnabled()
{
  // The process environment is fixed before the app starts. Cache the switch
  // so a disabled monitor avoids both getenv and the session mutex per frame.
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBATARIUM_PERF_LOG");
    if (!value || value[0] == '\0')
    {
      return false;
    }
    return std::strcmp(value, "0") != 0 && std::strcmp(value, "false") != 0 &&
           std::strcmp(value, "off") != 0 && std::strcmp(value, "no") != 0;
  }();
  return enabled;
}

void OpenPerfSessionLocked(PerfSession &s)
{
  if (s.Opened || !IsPerfLogEnabled())
  {
    return;
  }
  std::filesystem::path logs = GetExecutableDirectory() / "logs";
  if (const char *override_dir = std::getenv("CUBATARIUM_LOG_DIR");
      override_dir && override_dir[0] != '\0')
  {
    logs = std::filesystem::path(override_dir);
  }
  std::error_code ec;
  std::filesystem::create_directories(logs, ec);
  const auto now = std::chrono::system_clock::now();
  const auto t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  std::ostringstream name;
#ifdef _WIN32
  const long long pid = static_cast<long long>(GetCurrentProcessId());
#else
  const long long pid = static_cast<long long>(getpid());
#endif
  name << "perf_" << std::put_time(&tm, "%Y%m%d-%H%M%S") << "_" << pid
       << ".jsonl";
  s.Path = (logs / name.str()).string();
  s.Jsonl.open(s.Path, std::ios::out | std::ios::app);
  s.Opened = s.Jsonl.is_open();
  if (s.Opened)
  {
    UJobStageTrace::SetCullDecisionTraceEnabled(true);
    WritePerfSchemaHeader(s.Jsonl);
    s.Jsonl.flush();
    LOG(INFO) << "[Perf] session file=" << s.Path;
  }
  else
  {
    LOG(WARNING) << "[Perf] failed to open " << s.Path;
  }
}

void LogPerfLine(const FrameNumbers &n, const char *kind, int frames,
             double max_wall)
{
  std::ostringstream oss;
  oss << "[Perf] kind=" << kind << " wall_ms=" << n.wall_ms
      << " sim_ms=" << n.sim_ms << " swap_wait_ms=" << n.swap_wait_ms
      << " stream_ms=" << n.stream_ms << " phys_ms=" << n.phys_ms
      << " mesh_emerge_ms=" << n.mesh_emerge_ms << " scene_ms=" << n.scene_ms
      << " Dirty=" << n.dirty << " GenQ=" << n.gen_q
      << " MeshAsync=" << n.mesh_async
      << " ring_blocked=" << n.stream_ring_blocked
      << " near_skip=" << n.stream_near_skipped
      << " pending_light=" << n.pending_light
      << " stream_pressure=" << n.stream_pressure
      << " pending_light_focus=" << n.pending_light_focus << " focus=("
      << n.focus_cx << "," << n.focus_cz << ")"
      << " underfeet=" << n.underfeet_need << " visual_holes=" << n.visual_holes
      << " unfinished=" << n.unfinished_visual
      << " not_render_ready=" << n.focus_not_render_ready
      << " pending_dark=" << n.focus_pending_dark
      << " sticky=" << n.focus_sticky_remesh << " holes=" << n.near_focus_holes;
  if (n.dark_face_near_n > 0)
  {
    oss << " dark_face_n=" << n.dark_face_near_n << " dark_block=("
        << n.dark_face_bx << "," << n.dark_face_by << "," << n.dark_face_bz
        << ") dark_chunk=(" << n.dark_face_cx << "," << n.dark_face_cy << ","
        << n.dark_face_cz << ") dark_id=" << n.dark_face_block_id
        << " dark_face=" << n.dark_face_index
        << " dark_dist=" << n.dark_face_dist;
  }
  if (!n.pending_cols.empty())
  {
    oss << " pending_cols=" << n.pending_cols;
  }
  oss << " max_wall_ms=" << max_wall << " max_stream_ms=" << n.max_stream_ms
      << " max_ring=" << n.max_ring_blocked << " frames=" << frames
      << " perf_collect_ms=" << n.perf_collect_ms
      << " perf_emit_ms=" << n.perf_emit_ms;
  LOG(INFO) << oss.str();
}

void AccumulatePerfFrame(PerfSession &s, const FrameNumbers &n)
{
  s.AccumWallMs += n.wall_ms;
  s.AccumSimMs += n.sim_ms;
  s.AccumSwapMs += n.swap_wait_ms;
  s.AccumUnaccountedMs += n.unaccounted_ms;
  s.AccumInputMs += n.input_ms;
  s.AccumAppUpdateMs += n.app_update_ms;
  s.AccumWorldExtraMs += n.world_extra_ms;
  s.AccumPrepareMs += n.prepare_frame_ms;
  s.AccumPostSceneMs += n.post_scene_ms;
  s.AccumGuiMs += n.gui_overlay_ms;
  s.AccumRenderWindowSetupMs += n.render_window_setup_ms;
  s.AccumRenderFrameSetupMs += n.render_frame_setup_ms;
  s.AccumRenderEquipmentSetupMs += n.render_equipment_setup_ms;
  s.AccumGeometryPaintMs += n.geometry_paint_ms;
  s.AccumFpViewmodelMs += n.fp_viewmodel_ms;
  s.AccumRenderTotalMs += n.render_total_ms;
  s.AccumRenderUnattributedMs += n.render_unattributed_ms;
  s.AccumResidualMs += n.residual_ms;
  s.AccumFluidCpuMs += n.fluid_map_cpu_ms;
  s.AccumFluidGpuMs += n.fluid_map_gpu_ms;
  s.AccumStreamMs += n.stream_ms;
  s.AccumMeshEmergeMs += n.mesh_emerge_ms;
  s.AccumMeshEmergeCoordinatorMs += n.mesh_emerge_coordinator_ms;
  s.AccumMeshEmergePostTelemetryMs += n.mesh_emerge_post_telemetry_ms;
  s.AccumMeshEmergePostStageSampleMs += n.mesh_emerge_post_stage_sample_ms;
  s.AccumMeshEmergePostGpuCountsMs += n.mesh_emerge_post_gpu_counts_ms;
  s.AccumMeshEmergePostMeshSnapshotMs += n.mesh_emerge_post_mesh_snapshot_ms;
  s.AccumMeshEmergePostCaptureStoreMs += n.mesh_emerge_post_capture_store_ms;
  s.AccumMeshEmergePostTailSnapshotMs += n.mesh_emerge_post_tail_snapshot_ms;
  s.AccumMeshEmergePostUnattributedMs += n.mesh_emerge_post_unattributed_ms;
  s.AccumMeshEmergePlayerRelightBurstMs +=
      n.mesh_emerge_player_relight_burst_ms;
  s.AccumColumnEmergeStageSampleMs += n.column_emerge_stage_sample_ms;
  s.AccumColumnEmergeFocusJobsMs += n.column_emerge_focus_jobs_ms;
  s.AccumColumnEmergeShadowCensusMs += n.column_emerge_shadow_census_ms;
  s.AccumColumnEmergeDemandBreakdownMs += n.column_emerge_demand_breakdown_ms;
  s.AccumColumnEmergeDemandStopMs += n.column_emerge_demand_stop_ms;
  s.AccumChunkDemandMaintenanceMs += n.chunk_demand_maintenance_ms;
  s.AccumColumnEmergeStageSampleCount += n.column_emerge_stage_sample_n;
  s.AccumColumnEmergeStageSampleAgeMs += n.column_emerge_stage_sample_age_ms;
  s.AccumWorldStreamingPhaseMs += n.world_streaming_phase_ms;
  s.AccumUpdateStreamingMs += n.update_streaming_ms;
  s.AccumUpdateStreamingPreCoreMs += n.update_streaming_pre_core_ms;
  s.AccumUpdateStreamingPostCoreMs += n.update_streaming_post_core_ms;
  s.AccumUpdateStreamingPostCoreTelemetryMs +=
      n.update_streaming_post_core_telemetry_ms;
  s.AccumAltitudeSurfaceQueryMs += n.altitude_surface_query_ms;
  s.AccumAsyncChunkSystemsMs += n.async_chunk_systems_ms;
  s.AccumAsyncChunkPreSchedulerMs += n.async_chunk_pre_scheduler_ms;
  s.AccumAsyncChunkSchedulerTickMs += n.async_chunk_scheduler_tick_ms;
  s.AccumAsyncChunkPostSchedulerMs += n.async_chunk_post_scheduler_ms;
  s.AccumAsyncChunkIoDrainMs += n.async_chunk_io_drain_ms;
  s.AccumAsyncChunkIoLightFlagsSnapshotMs +=
      n.async_chunk_io_light_flags_snapshot_ms;
  s.AccumAsyncChunkIoLightFlagsEnqueueMs +=
      n.async_chunk_io_light_flags_enqueue_ms;
  s.AccumRelightCaptureLockWaitMs += n.relight_capture_lock_wait_ms;
  s.AccumRelightSnapshotCopyMs += n.relight_snapshot_copy_ms;
  s.AccumRelightDependencyStampMs += n.relight_dependency_stamp_ms;
  s.AccumRelightSubmitSetupMs += n.relight_submit_setup_ms;
  s.AccumRelightQueueSubmitMs += n.relight_queue_submit_ms;
  s.AccumRelightApplyPolicyMs += n.relight_apply_policy_ms;
  s.AccumRelightApplyValidationMs += n.relight_apply_validation_ms;
  s.AccumAsyncIoMs += n.async_io_ms;
  s.AccumSceneMs += n.scene_ms;
  s.AccumPhysMs += n.phys_ms;
  s.AccumPerfCollectMs += n.perf_collect_ms;
  s.AccumPerfEmitMs += n.perf_emit_ms;
  s.AccumCameraMoveRequestedXz += n.camera_move_requested_xz;
  s.AccumCameraMoveAppliedXz += n.camera_move_applied_xz;
  s.AccumCameraMoveAttemptSubsteps += n.camera_move_attempt_substeps;
  s.AccumCameraMoveBlockedSubsteps += n.camera_move_blocked_substeps;
  s.AccumCameraMoveBlockedXSubsteps += n.camera_move_blocked_x_substeps;
  s.AccumCameraMoveBlockedZSubsteps += n.camera_move_blocked_z_substeps;
  s.AccumCameraFlightGroundContacts += n.camera_flight_ground_contacts;
  s.AccumCameraFreeMoveShare += n.camera_free_move_share;
  s.AccumPrepRefreshPressureMs += n.prep_refresh_pressure_ms;
  s.AccumPrepRefreshMissMs += n.prep_refresh_miss_ms;
  s.AccumPrepRefreshMissRadiusQueryMs += n.prep_refresh_miss_radius_query_ms;
  s.AccumPrepRefreshScreenRayProbeMs += n.prep_refresh_screen_ray_probe_ms;
  s.AccumPrepRefreshFindNearestMs += n.prep_refresh_find_nearest_ms;
  s.AccumPrepRefreshMissOtherMs += n.prep_refresh_miss_other_ms;
  s.AccumPrepRefreshPendingMs += n.prep_refresh_pending_ms;
  s.AccumPrepRefreshStickyMs += n.prep_refresh_sticky_ms;
  s.AccumPrepRefreshUnfinishedMs += n.prep_refresh_unfinished_ms;
  s.AccumPrepRefreshVbMs += n.prep_refresh_vb_ms;
  s.AccumPrepRefreshDarkfaceMs += n.prep_refresh_darkface_ms;
  s.AccumPrepRefreshFacingMs += n.prep_refresh_facing_ms;
  s.AccumPrepRefreshUnderfeetMs += n.prep_refresh_underfeet_ms;
  s.AccumPrepRefreshDirtyMs += n.prep_refresh_dirty_ms;
  s.AccumPrepRefreshPressureEvalMs += n.prep_refresh_pressure_eval_ms;
  s.AccumPrepRefreshUnderfeetProbeMs += n.prep_refresh_underfeet_probe_ms;
  s.AccumPrepRefreshRingResyncMs += n.prep_refresh_ring_resync_ms;
  s.AccumPrepRefreshVbRawMs += n.prep_refresh_vb_raw_ms;
  s.AccumPrepRefreshGapMs += n.prep_refresh_gap_ms;
  s.AccumPrepRefreshSelfMs += n.prep_refresh_self_ms;
  s.AccumPrepRefreshCameraCompleteMs += n.prep_refresh_camera_complete_ms;
  s.AccumPrepRefreshBodyMs += n.prep_refresh_body_ms;
  s.AccumPrepRefreshHasMissingMs += n.prep_refresh_has_missing_ms;
  s.AccumPrepRefreshSetupMs += n.prep_refresh_setup_ms;
  s.AccumPrepRefreshInputFillMs += n.prep_refresh_input_fill_ms;
  s.AccumPrepRefreshDietFlagsMs += n.prep_refresh_diet_flags_ms;
  s.AccumMeshEmergePrepSelfMs += n.mesh_emerge_prep_self_ms;
  s.AccumSceneFilterReadyMs += n.scene_filter_ready_ms;
  s.AccumSceneOpaqueDrawMs += n.scene_opaque_draw_ms;
  s.AccumSceneOpaqueRefreshMs += n.scene_opaque_refresh_ms;
  s.AccumSceneOpaqueCullMs += n.scene_opaque_cull_ms;
  s.AccumSceneOpaqueGpuDrawMs += n.scene_opaque_gpu_draw_ms;
  s.AccumSceneOpaquePackedMs += n.scene_opaque_packed_ms;
  s.AccumSceneOpaqueCrossMs += n.scene_opaque_cross_ms;
  s.AccumSceneTransparentMs += n.scene_transparent_ms;
  s.AccumSceneDepthCaptureMs += n.scene_depth_capture_ms;
  s.AccumSceneOverlaysMs += n.scene_overlays_ms;
  s.AccumSceneSelfMs += n.scene_self_ms;
  s.AccumPrepWarmupMs += n.prep_warmup_ms;
  s.AccumPrepSoftdeferPreMs += n.prep_softdefer_pre_ms;
  s.AccumPrepDirtyThrashMs += n.prep_dirty_thrash_ms;
  s.AccumPrepSchedulePolicyMs += n.prep_schedule_policy_ms;
  s.AccumPrepSpawnRingQueryMs += n.prep_spawn_ring_query_ms;
  s.AccumPrepDropRemeshMs += n.prep_drop_remesh_ms;
  s.AccumPrepCancelAsyncMs += n.prep_cancel_async_ms;
  s.AccumPrepPostAdmitDrainMs += n.prep_post_admit_drain_ms;
  s.AccumPrepHoleForceMs += n.prep_hole_force_ms;
  s.AccumPrepSchedOtherMs += n.prep_sched_other_ms;
  s.MaxPrepRefreshPressureMs =
      (std::max)(s.MaxPrepRefreshPressureMs, n.prep_refresh_pressure_ms);
  s.MaxPrepRefreshGapMs =
      (std::max)(s.MaxPrepRefreshGapMs, n.prep_refresh_gap_ms);
  s.MaxPrepRefreshFacingMs =
      (std::max)(s.MaxPrepRefreshFacingMs, n.prep_refresh_facing_ms);
  s.MaxPrepRefreshUnfinishedMs =
      (std::max)(s.MaxPrepRefreshUnfinishedMs, n.prep_refresh_unfinished_ms);
  s.MaxPrepRefreshBodyMs =
      (std::max)(s.MaxPrepRefreshBodyMs, n.prep_refresh_body_ms);
  s.MaxWallMs = (std::max)(s.MaxWallMs, n.wall_ms);
  s.MaxStreamMs = (std::max)(s.MaxStreamMs, n.stream_ms);
  s.MaxUpdateStreamingMs =
      (std::max)(s.MaxUpdateStreamingMs, n.update_streaming_ms);
  s.MaxUpdateStreamingPreCoreMs =
      (std::max)(s.MaxUpdateStreamingPreCoreMs, n.update_streaming_pre_core_ms);
  s.MaxUpdateStreamingPostCoreMs = (std::max)(s.MaxUpdateStreamingPostCoreMs,
                                              n.update_streaming_post_core_ms);
  s.MaxAltitudeSurfaceQueryMs =
      (std::max)(s.MaxAltitudeSurfaceQueryMs, n.altitude_surface_query_ms);
  s.MaxMeshEmergeMs = (std::max)(s.MaxMeshEmergeMs, n.mesh_emerge_ms);
  s.MaxPhysMs = (std::max)(s.MaxPhysMs, n.phys_ms);
  s.MaxDirty = (std::max)(s.MaxDirty, n.dirty);
  s.MaxRingBlocked = (std::max)(s.MaxRingBlocked, n.stream_ring_blocked);
  s.MaxPendingLight = (std::max)(s.MaxPendingLight, n.pending_light);
  ++s.FrameCount;
}

FrameNumbers AverageFromPerfSession(const PerfSession &s, const FrameNumbers &last)
{
  FrameNumbers avg = last;
  const double inv = 1.0 / static_cast<double>(s.FrameCount);
  avg.wall_ms = s.AccumWallMs * inv;
  avg.sim_ms = s.AccumSimMs * inv;
  avg.swap_wait_ms = s.AccumSwapMs * inv;
  avg.unaccounted_ms = s.AccumUnaccountedMs * inv;
  avg.input_ms = s.AccumInputMs * inv;
  avg.app_update_ms = s.AccumAppUpdateMs * inv;
  avg.world_extra_ms = s.AccumWorldExtraMs * inv;
  avg.prepare_frame_ms = s.AccumPrepareMs * inv;
  avg.post_scene_ms = s.AccumPostSceneMs * inv;
  avg.gui_overlay_ms = s.AccumGuiMs * inv;
  avg.render_window_setup_ms = s.AccumRenderWindowSetupMs * inv;
  avg.render_frame_setup_ms = s.AccumRenderFrameSetupMs * inv;
  avg.render_equipment_setup_ms = s.AccumRenderEquipmentSetupMs * inv;
  avg.geometry_paint_ms = s.AccumGeometryPaintMs * inv;
  avg.fp_viewmodel_ms = s.AccumFpViewmodelMs * inv;
  avg.render_total_ms = s.AccumRenderTotalMs * inv;
  avg.render_unattributed_ms = s.AccumRenderUnattributedMs * inv;
  avg.residual_ms = s.AccumResidualMs * inv;
  avg.fluid_map_cpu_ms = s.AccumFluidCpuMs * inv;
  avg.fluid_map_gpu_ms = s.AccumFluidGpuMs * inv;
  avg.stream_ms = s.AccumStreamMs * inv;
  avg.mesh_emerge_ms = s.AccumMeshEmergeMs * inv;
  avg.mesh_emerge_coordinator_ms = s.AccumMeshEmergeCoordinatorMs * inv;
  avg.mesh_emerge_post_telemetry_ms = s.AccumMeshEmergePostTelemetryMs * inv;
  avg.mesh_emerge_post_stage_sample_ms =
      s.AccumMeshEmergePostStageSampleMs * inv;
  avg.mesh_emerge_post_gpu_counts_ms = s.AccumMeshEmergePostGpuCountsMs * inv;
  avg.mesh_emerge_post_mesh_snapshot_ms =
      s.AccumMeshEmergePostMeshSnapshotMs * inv;
  avg.mesh_emerge_post_capture_store_ms =
      s.AccumMeshEmergePostCaptureStoreMs * inv;
  avg.mesh_emerge_post_tail_snapshot_ms =
      s.AccumMeshEmergePostTailSnapshotMs * inv;
  avg.mesh_emerge_post_unattributed_ms =
      s.AccumMeshEmergePostUnattributedMs * inv;
  avg.mesh_emerge_player_relight_burst_ms =
      s.AccumMeshEmergePlayerRelightBurstMs * inv;
  avg.column_emerge_stage_sample_ms = s.AccumColumnEmergeStageSampleMs * inv;
  avg.column_emerge_focus_jobs_ms = s.AccumColumnEmergeFocusJobsMs * inv;
  avg.column_emerge_shadow_census_ms = s.AccumColumnEmergeShadowCensusMs * inv;
  avg.column_emerge_demand_breakdown_ms =
      s.AccumColumnEmergeDemandBreakdownMs * inv;
  avg.column_emerge_demand_stop_ms = s.AccumColumnEmergeDemandStopMs * inv;
  avg.chunk_demand_maintenance_ms = s.AccumChunkDemandMaintenanceMs * inv;
  avg.column_emerge_stage_sample_n = s.AccumColumnEmergeStageSampleCount * inv;
  avg.column_emerge_stage_sample_age_ms =
      s.AccumColumnEmergeStageSampleAgeMs * inv;
  avg.world_streaming_phase_ms = s.AccumWorldStreamingPhaseMs * inv;
  avg.update_streaming_ms = s.AccumUpdateStreamingMs * inv;
  avg.update_streaming_pre_core_ms = s.AccumUpdateStreamingPreCoreMs * inv;
  avg.update_streaming_post_core_ms = s.AccumUpdateStreamingPostCoreMs * inv;
  avg.update_streaming_post_core_telemetry_ms =
      s.AccumUpdateStreamingPostCoreTelemetryMs * inv;
  avg.altitude_surface_query_ms = s.AccumAltitudeSurfaceQueryMs * inv;
  avg.async_chunk_systems_ms = s.AccumAsyncChunkSystemsMs * inv;
  avg.async_chunk_pre_scheduler_ms = s.AccumAsyncChunkPreSchedulerMs * inv;
  avg.async_chunk_scheduler_tick_ms = s.AccumAsyncChunkSchedulerTickMs * inv;
  avg.async_chunk_post_scheduler_ms = s.AccumAsyncChunkPostSchedulerMs * inv;
  avg.async_chunk_io_drain_ms = s.AccumAsyncChunkIoDrainMs * inv;
  avg.async_chunk_io_light_flags_snapshot_ms =
      s.AccumAsyncChunkIoLightFlagsSnapshotMs * inv;
  avg.async_chunk_io_light_flags_enqueue_ms =
      s.AccumAsyncChunkIoLightFlagsEnqueueMs * inv;
  avg.relight_capture_lock_wait_ms = s.AccumRelightCaptureLockWaitMs * inv;
  avg.relight_snapshot_copy_ms = s.AccumRelightSnapshotCopyMs * inv;
  avg.relight_dependency_stamp_ms = s.AccumRelightDependencyStampMs * inv;
  avg.relight_submit_setup_ms = s.AccumRelightSubmitSetupMs * inv;
  avg.relight_queue_submit_ms = s.AccumRelightQueueSubmitMs * inv;
  avg.relight_apply_policy_ms = s.AccumRelightApplyPolicyMs * inv;
  avg.relight_apply_validation_ms = s.AccumRelightApplyValidationMs * inv;
  avg.async_io_ms = s.AccumAsyncIoMs * inv;
  avg.scene_ms = s.AccumSceneMs * inv;
  avg.phys_ms = s.AccumPhysMs * inv;
  avg.perf_collect_ms = s.AccumPerfCollectMs * inv;
  avg.perf_emit_ms = s.AccumPerfEmitMs * inv;
  avg.camera_move_requested_xz = s.AccumCameraMoveRequestedXz * inv;
  avg.camera_move_applied_xz = s.AccumCameraMoveAppliedXz * inv;
  avg.camera_move_attempt_substeps = s.AccumCameraMoveAttemptSubsteps * inv;
  avg.camera_move_blocked_substeps = s.AccumCameraMoveBlockedSubsteps * inv;
  avg.camera_move_blocked_x_substeps = s.AccumCameraMoveBlockedXSubsteps * inv;
  avg.camera_move_blocked_z_substeps = s.AccumCameraMoveBlockedZSubsteps * inv;
  avg.camera_flight_ground_contacts = s.AccumCameraFlightGroundContacts * inv;
  avg.camera_free_move_share = s.AccumCameraFreeMoveShare * inv;
  // R4.6.1: period avg/max for prep_refresh_* (was last-frame only → mid
  // pressure=0).
  avg.prep_refresh_pressure_ms = s.AccumPrepRefreshPressureMs * inv;
  avg.prep_refresh_miss_ms = s.AccumPrepRefreshMissMs * inv;
  avg.prep_refresh_miss_radius_query_ms =
      s.AccumPrepRefreshMissRadiusQueryMs * inv;
  avg.prep_refresh_screen_ray_probe_ms =
      s.AccumPrepRefreshScreenRayProbeMs * inv;
  avg.prep_refresh_find_nearest_ms = s.AccumPrepRefreshFindNearestMs * inv;
  avg.prep_refresh_miss_other_ms = s.AccumPrepRefreshMissOtherMs * inv;
  avg.prep_refresh_pending_ms = s.AccumPrepRefreshPendingMs * inv;
  avg.prep_refresh_sticky_ms = s.AccumPrepRefreshStickyMs * inv;
  avg.prep_refresh_unfinished_ms = s.AccumPrepRefreshUnfinishedMs * inv;
  avg.prep_refresh_vb_ms = s.AccumPrepRefreshVbMs * inv;
  avg.prep_refresh_darkface_ms = s.AccumPrepRefreshDarkfaceMs * inv;
  avg.prep_refresh_facing_ms = s.AccumPrepRefreshFacingMs * inv;
  avg.prep_refresh_underfeet_ms = s.AccumPrepRefreshUnderfeetMs * inv;
  avg.prep_refresh_dirty_ms = s.AccumPrepRefreshDirtyMs * inv;
  avg.prep_refresh_pressure_eval_ms = s.AccumPrepRefreshPressureEvalMs * inv;
  avg.prep_refresh_underfeet_probe_ms =
      s.AccumPrepRefreshUnderfeetProbeMs * inv;
  avg.prep_refresh_ring_resync_ms = s.AccumPrepRefreshRingResyncMs * inv;
  avg.prep_refresh_vb_raw_ms = s.AccumPrepRefreshVbRawMs * inv;
  avg.prep_refresh_gap_ms = s.AccumPrepRefreshGapMs * inv;
  avg.prep_refresh_self_ms = s.AccumPrepRefreshSelfMs * inv;
  avg.prep_refresh_camera_complete_ms =
      s.AccumPrepRefreshCameraCompleteMs * inv;
  avg.prep_refresh_body_ms = s.AccumPrepRefreshBodyMs * inv;
  avg.prep_refresh_has_missing_ms = s.AccumPrepRefreshHasMissingMs * inv;
  avg.prep_refresh_setup_ms = s.AccumPrepRefreshSetupMs * inv;
  avg.prep_refresh_input_fill_ms = s.AccumPrepRefreshInputFillMs * inv;
  avg.prep_refresh_diet_flags_ms = s.AccumPrepRefreshDietFlagsMs * inv;
  avg.mesh_emerge_prep_self_ms = s.AccumMeshEmergePrepSelfMs * inv;
  avg.scene_filter_ready_ms = s.AccumSceneFilterReadyMs * inv;
  avg.scene_opaque_draw_ms = s.AccumSceneOpaqueDrawMs * inv;
  avg.scene_opaque_refresh_ms = s.AccumSceneOpaqueRefreshMs * inv;
  avg.scene_opaque_cull_ms = s.AccumSceneOpaqueCullMs * inv;
  avg.scene_opaque_gpu_draw_ms = s.AccumSceneOpaqueGpuDrawMs * inv;
  avg.scene_opaque_packed_ms = s.AccumSceneOpaquePackedMs * inv;
  avg.scene_opaque_cross_ms = s.AccumSceneOpaqueCrossMs * inv;
  avg.scene_transparent_ms = s.AccumSceneTransparentMs * inv;
  avg.scene_depth_capture_ms = s.AccumSceneDepthCaptureMs * inv;
  avg.scene_overlays_ms = s.AccumSceneOverlaysMs * inv;
  avg.scene_self_ms = s.AccumSceneSelfMs * inv;
  avg.prep_warmup_ms = s.AccumPrepWarmupMs * inv;
  avg.prep_softdefer_pre_ms = s.AccumPrepSoftdeferPreMs * inv;
  avg.prep_dirty_thrash_ms = s.AccumPrepDirtyThrashMs * inv;
  avg.prep_schedule_policy_ms = s.AccumPrepSchedulePolicyMs * inv;
  avg.prep_spawn_ring_query_ms = s.AccumPrepSpawnRingQueryMs * inv;
  avg.prep_drop_remesh_ms = s.AccumPrepDropRemeshMs * inv;
  avg.prep_cancel_async_ms = s.AccumPrepCancelAsyncMs * inv;
  avg.prep_post_admit_drain_ms = s.AccumPrepPostAdmitDrainMs * inv;
  avg.prep_hole_force_ms = s.AccumPrepHoleForceMs * inv;
  avg.prep_sched_other_ms = s.AccumPrepSchedOtherMs * inv;
  avg.max_wall_ms = s.MaxWallMs;
  avg.max_stream_ms = s.MaxStreamMs;
  avg.max_update_streaming_ms = s.MaxUpdateStreamingMs;
  avg.max_update_streaming_pre_core_ms = s.MaxUpdateStreamingPreCoreMs;
  avg.max_update_streaming_post_core_ms = s.MaxUpdateStreamingPostCoreMs;
  avg.max_altitude_surface_query_ms = s.MaxAltitudeSurfaceQueryMs;
  avg.max_mesh_emerge_ms = s.MaxMeshEmergeMs;
  avg.max_phys_ms = s.MaxPhysMs;
  avg.max_dirty = s.MaxDirty;
  avg.max_ring_blocked = s.MaxRingBlocked;
  avg.max_pending_light = s.MaxPendingLight;
  avg.frames = s.FrameCount;
  avg.spikes = s.SpikesWrittenThisPeriod;
  return avg;
}

void ResetPerfAccum(PerfSession &s)
{
  s.AccumWallMs = 0.0;
  s.AccumSimMs = 0.0;
  s.AccumSwapMs = 0.0;
  s.AccumUnaccountedMs = 0.0;
  s.AccumInputMs = 0.0;
  s.AccumAppUpdateMs = 0.0;
  s.AccumWorldExtraMs = 0.0;
  s.AccumPrepareMs = 0.0;
  s.AccumPostSceneMs = 0.0;
  s.AccumGuiMs = 0.0;
  s.AccumRenderWindowSetupMs = 0.0;
  s.AccumRenderFrameSetupMs = 0.0;
  s.AccumRenderEquipmentSetupMs = 0.0;
  s.AccumGeometryPaintMs = 0.0;
  s.AccumFpViewmodelMs = 0.0;
  s.AccumRenderTotalMs = 0.0;
  s.AccumRenderUnattributedMs = 0.0;
  s.AccumResidualMs = 0.0;
  s.AccumFluidCpuMs = 0.0;
  s.AccumFluidGpuMs = 0.0;
  s.AccumStreamMs = 0.0;
  s.AccumMeshEmergeMs = 0.0;
  s.AccumMeshEmergeCoordinatorMs = 0.0;
  s.AccumMeshEmergePostTelemetryMs = 0.0;
  s.AccumMeshEmergePostStageSampleMs = 0.0;
  s.AccumMeshEmergePostGpuCountsMs = 0.0;
  s.AccumMeshEmergePostMeshSnapshotMs = 0.0;
  s.AccumMeshEmergePostCaptureStoreMs = 0.0;
  s.AccumMeshEmergePostTailSnapshotMs = 0.0;
  s.AccumMeshEmergePostUnattributedMs = 0.0;
  s.AccumMeshEmergePlayerRelightBurstMs = 0.0;
  s.AccumColumnEmergeStageSampleMs = 0.0;
  s.AccumColumnEmergeFocusJobsMs = 0.0;
  s.AccumColumnEmergeShadowCensusMs = 0.0;
  s.AccumColumnEmergeDemandBreakdownMs = 0.0;
  s.AccumColumnEmergeDemandStopMs = 0.0;
  s.AccumChunkDemandMaintenanceMs = 0.0;
  s.AccumColumnEmergeStageSampleCount = 0.0;
  s.AccumColumnEmergeStageSampleAgeMs = 0.0;
  s.AccumWorldStreamingPhaseMs = 0.0;
  s.AccumUpdateStreamingMs = 0.0;
  s.AccumUpdateStreamingPreCoreMs = 0.0;
  s.AccumUpdateStreamingPostCoreMs = 0.0;
  s.AccumUpdateStreamingPostCoreTelemetryMs = 0.0;
  s.AccumAltitudeSurfaceQueryMs = 0.0;
  s.AccumAsyncChunkSystemsMs = 0.0;
  s.AccumAsyncChunkPreSchedulerMs = 0.0;
  s.AccumAsyncChunkSchedulerTickMs = 0.0;
  s.AccumAsyncChunkPostSchedulerMs = 0.0;
  s.AccumAsyncChunkIoDrainMs = 0.0;
  s.AccumAsyncChunkIoLightFlagsSnapshotMs = 0.0;
  s.AccumAsyncChunkIoLightFlagsEnqueueMs = 0.0;
  s.AccumRelightCaptureLockWaitMs = 0.0;
  s.AccumRelightSnapshotCopyMs = 0.0;
  s.AccumRelightDependencyStampMs = 0.0;
  s.AccumRelightSubmitSetupMs = 0.0;
  s.AccumRelightQueueSubmitMs = 0.0;
  s.AccumRelightApplyPolicyMs = 0.0;
  s.AccumRelightApplyValidationMs = 0.0;
  s.AccumAsyncIoMs = 0.0;
  s.AccumSceneMs = 0.0;
  s.AccumPhysMs = 0.0;
  s.AccumPerfCollectMs = 0.0;
  s.AccumPerfEmitMs = 0.0;
  s.AccumCameraMoveRequestedXz = 0.0;
  s.AccumCameraMoveAppliedXz = 0.0;
  s.AccumCameraMoveAttemptSubsteps = 0.0;
  s.AccumCameraMoveBlockedSubsteps = 0.0;
  s.AccumCameraMoveBlockedXSubsteps = 0.0;
  s.AccumCameraMoveBlockedZSubsteps = 0.0;
  s.AccumCameraFlightGroundContacts = 0.0;
  s.AccumCameraFreeMoveShare = 0.0;
  s.AccumPrepRefreshPressureMs = 0.0;
  s.AccumPrepRefreshMissMs = 0.0;
  s.AccumPrepRefreshMissRadiusQueryMs = 0.0;
  s.AccumPrepRefreshScreenRayProbeMs = 0.0;
  s.AccumPrepRefreshFindNearestMs = 0.0;
  s.AccumPrepRefreshMissOtherMs = 0.0;
  s.AccumPrepRefreshPendingMs = 0.0;
  s.AccumPrepRefreshStickyMs = 0.0;
  s.AccumPrepRefreshUnfinishedMs = 0.0;
  s.AccumPrepRefreshVbMs = 0.0;
  s.AccumPrepRefreshDarkfaceMs = 0.0;
  s.AccumPrepRefreshFacingMs = 0.0;
  s.AccumPrepRefreshUnderfeetMs = 0.0;
  s.AccumPrepRefreshDirtyMs = 0.0;
  s.AccumPrepRefreshPressureEvalMs = 0.0;
  s.AccumPrepRefreshUnderfeetProbeMs = 0.0;
  s.AccumPrepRefreshRingResyncMs = 0.0;
  s.AccumPrepRefreshVbRawMs = 0.0;
  s.AccumPrepRefreshGapMs = 0.0;
  s.AccumPrepRefreshSelfMs = 0.0;
  s.AccumPrepRefreshCameraCompleteMs = 0.0;
  s.AccumPrepRefreshBodyMs = 0.0;
  s.AccumPrepRefreshHasMissingMs = 0.0;
  s.AccumPrepRefreshSetupMs = 0.0;
  s.AccumPrepRefreshInputFillMs = 0.0;
  s.AccumPrepRefreshDietFlagsMs = 0.0;
  s.AccumMeshEmergePrepSelfMs = 0.0;
  s.AccumSceneFilterReadyMs = 0.0;
  s.AccumSceneOpaqueDrawMs = 0.0;
  s.AccumSceneOpaqueRefreshMs = 0.0;
  s.AccumSceneOpaqueCullMs = 0.0;
  s.AccumSceneOpaqueGpuDrawMs = 0.0;
  s.AccumSceneOpaquePackedMs = 0.0;
  s.AccumSceneOpaqueCrossMs = 0.0;
  s.AccumSceneTransparentMs = 0.0;
  s.AccumSceneDepthCaptureMs = 0.0;
  s.AccumSceneOverlaysMs = 0.0;
  s.AccumSceneSelfMs = 0.0;
  s.AccumPrepWarmupMs = 0.0;
  s.AccumPrepSoftdeferPreMs = 0.0;
  s.AccumPrepDirtyThrashMs = 0.0;
  s.AccumPrepSchedulePolicyMs = 0.0;
  s.AccumPrepSpawnRingQueryMs = 0.0;
  s.AccumPrepDropRemeshMs = 0.0;
  s.AccumPrepCancelAsyncMs = 0.0;
  s.AccumPrepPostAdmitDrainMs = 0.0;
  s.AccumPrepHoleForceMs = 0.0;
  s.AccumPrepSchedOtherMs = 0.0;
  s.MaxPrepRefreshPressureMs = 0.0;
  s.MaxPrepRefreshGapMs = 0.0;
  s.MaxPrepRefreshFacingMs = 0.0;
  s.MaxPrepRefreshUnfinishedMs = 0.0;
  s.MaxPrepRefreshBodyMs = 0.0;
  s.MaxWallMs = 0.0;
  s.MaxStreamMs = 0.0;
  s.MaxUpdateStreamingMs = 0.0;
  s.MaxUpdateStreamingPreCoreMs = 0.0;
  s.MaxUpdateStreamingPostCoreMs = 0.0;
  s.MaxAltitudeSurfaceQueryMs = 0.0;
  s.MaxMeshEmergeMs = 0.0;
  s.MaxPhysMs = 0.0;
  s.MaxDirty = 0;
  s.MaxRingBlocked = 0;
  s.MaxPendingLight = 0;
  s.SpikesWrittenThisPeriod = 0;
  s.FrameCount = 0;
}

} // namespace perf_detail

void UFramePerfMonitor::EnsureSession()
{
  perf_detail::PerfSession &s = perf_detail::GetPerfSession();
  std::lock_guard<std::mutex> lock(s.Mutex);
  perf_detail::OpenPerfSessionLocked(s);
}

bool UFramePerfMonitor::IsEnabled() noexcept
{
  return perf_detail::IsPerfLogEnabled();
}

void UFramePerfMonitor::OnInGameFrame(UWorld &world, double swap_wait_ms,
                                      double interval_sec, double frame_wall_ms)
{
  if (!perf_detail::IsPerfLogEnabled())
  {
    return;
  }
  perf_detail::PerfSession &s = perf_detail::GetPerfSession();
  std::lock_guard<std::mutex> lock(s.Mutex);
  perf_detail::OpenPerfSessionLocked(s);
  if (!s.Opened)
  {
    return;
  }

  const auto collect_begin = std::chrono::steady_clock::now();
  perf_detail::FrameNumbers n = perf_detail::ComputeFrameNumbers(world, swap_wait_ms, frame_wall_ms, s);
  n.perf_collect_ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - collect_begin)
                          .count();
  // Independent of the spike sampling cap and period aggregation.
  static const bool traceMissFrames = [] {
    const char *value = std::getenv("CUBA_MISS_FRAME_TRACE");
    return value && value[0] == '1' && !value[1];
  }();
  if (traceMissFrames)
  {
    s.Jsonl << "{\"kind\":\"miss_frame\""
            << ",\"frame_epoch\":" << n.frame_epoch
            << ",\"near_focus_hole_probe_ran\":" << n.near_focus_hole_probe_ran
            << ",\"near_focus_hole_probe_result\":" << n.near_focus_hole_probe_result
            << ",\"near_focus_hole_probe_memo_hit\":" << n.near_focus_hole_probe_memo_hit
            << ",\"focus_missing_mesh\":" << n.focus_missing_mesh
            << ",\"mesh_effective_rd\":" << n.mesh_radii.rd
            << ",\"focus_missing_mesh_rd\":" << n.mesh_radii.witness_rd
            << ",\"focus_missing_mesh_rd_plus_one\":" << n.mesh_radii.witness_rd_plus_one
            << ",\"focus_missing_mesh_unknown\":" << n.mesh_radii.witness_unknown
            << ",\"rim_witness_latched\":" << n.rim_witness_latched
            << ",\"visual_holes\":" << n.visual_holes
            << ",\"miss_cx\":" << n.miss_cx
            << ",\"miss_cy\":" << n.miss_cy
            << ",\"miss_cz\":" << n.miss_cz
            << ",\"focus_miss_mesh_dirty\":" << n.focus_miss_mesh_dirty
            << ",\"focus_miss_build_in_flight\":" << n.focus_miss_build_in_flight
            << ",\"focus_miss_pending_gpu_apply\":" << n.focus_miss_pending_gpu_apply
            << ",\"focus_miss_drawable_mesh\":" << n.focus_miss_drawable_mesh
            << ",\"focus_miss_satisfying_mesh\":" << n.focus_miss_satisfying_mesh
            << "}\n";
  }
  // Keep the old repair-pressure edge and its pixel probes observable even
  // when a predecessor still covers the requested slice.
  if (n.near_mesh_repair_pressure && !s.LastMeshRepairPressure)
  {
    if (!n.visual_holes || s.LastFrameVisualHoles)
      UJobStageTrace::MarkVisualHoleEventForFrame(n.frame_epoch);
    perf_detail::WritePerfFrameJsonl(s, n, "near_mesh_repair_pressure_enter", /*flush=*/false);
  }
  s.LastMeshRepairPressure = n.near_mesh_repair_pressure != 0;
  const bool frame_visual_holes = n.visual_holes != 0;
  if (frame_visual_holes && !s.LastFrameVisualHoles)
  {
    // Keep one frame-aligned lifecycle witness at each coverage gap.
    // Publish the pixel-probe marker from the same sampled edge and epoch so
    // the renderer cannot drift from the event written to the perf log.
    UJobStageTrace::MarkVisualHoleEventForFrame(n.frame_epoch);
    perf_detail::WritePerfFrameJsonl(s, n, "visual_holes_enter", /*flush=*/false);
  }
  const bool fog_trace_changed =
      !s.HasLastFogTraceState || n.fog_hole_debt != s.LastFogTraceHoleDebt ||
      n.fog_pull_in_rd != s.LastFogTraceRenderDistance ||
      n.fog_pull_in_margin != s.LastFogTraceMargin ||
      std::abs(n.fog_pull_in_start_ratio - s.LastFogTraceStartRatio) > 0.001f;
  if (fog_trace_changed)
  {
    const PhysicsTelemetry &fog_phys = world.GetPhysicsTelemetry();
    const double steady_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    s.Jsonl << "{\"kind\":\"fog_state_transition\""
            << ",\"frame_epoch\":" << n.frame_epoch
            << ",\"steady_ms\":" << std::setprecision(17) << steady_ms
            << std::setprecision(6) << ",\"fog_hole_debt\":" << n.fog_hole_debt
            << ",\"fog_pull_in_rd\":" << n.fog_pull_in_rd
            << ",\"fog_pull_in_margin\":" << n.fog_pull_in_margin
            << ",\"fog_pull_in_start_ratio\":" << n.fog_pull_in_start_ratio
            << ",\"fog_presented_start_blocks\":"
            << n.fog_presented_start_blocks
            << ",\"fog_presented_horizon_blocks\":"
            << n.fog_presented_horizon_blocks
            << ",\"latch_focus_missing_mesh\":"
            << fog_phys.FogLatchFocusMissingMesh
            << ",\"latch_miss_horiz\":" << fog_phys.FogLatchMissHoriz
            << ",\"latch_unfinished_ahead\":"
            << fog_phys.FogLatchUnfinishedAhead
            << ",\"latch_visible_black_stalled\":"
            << fog_phys.FogLatchVisibleBlackFullyDarkStalled
            << ",\"latch_visible_black_focus\":"
            << fog_phys.FogLatchVisibleBlackFocus
            << ",\"latch_now\":" << fog_phys.FogLatchNow
            << ",\"clear_conditions\":" << fog_phys.FogClearConditions
            << ",\"hold_frames\":" << fog_phys.FogHoleHoldFrames
            << ",\"debt_quiet_ms\":" << fog_phys.FogDebtQuietMs
            << ",\"visual_holes\":" << fog_phys.VisualHoles
            << ",\"pending_gpu_applies\":" << fog_phys.PendingGpuAppliesN
            << ",\"stream_pressure\":" << fog_phys.StreamPressure << "}\n";
  }
  s.HasLastFogTraceState = true;
  s.LastFogTraceHoleDebt = n.fog_hole_debt;
  s.LastFogTraceRenderDistance = n.fog_pull_in_rd;
  s.LastFogTraceMargin = n.fog_pull_in_margin;
  s.LastFogTraceStartRatio = n.fog_pull_in_start_ratio;
  switch (n.near_focus_tracked_witness_outcome_event)
  {
  case 1:
    perf_detail::WritePerfFrameJsonl(s, n, "near_focus_witness_entered_fog_unready",
               /*flush=*/false);
    break;
  case 2:
    perf_detail::WritePerfFrameJsonl(s, n, "near_focus_witness_resolved_before_fog",
               /*flush=*/false);
    break;
  case 3:
    perf_detail::WritePerfFrameJsonl(s, n, "near_focus_witness_resolved_after_fog",
               /*flush=*/false);
    break;
  case 4:
    perf_detail::WritePerfFrameJsonl(s, n, "near_focus_witness_exited_fog_unready",
               /*flush=*/false);
    break;
  default:
    break;
  }
  s.LastFrameVisualHoles = frame_visual_holes;
  perf_detail::AccumulatePerfFrame(s, n);

  // Cap spike disk writes: cheap in-memory accumulate always; at most a few
  // spike samples per period, without fflush (period flush covers durability).
  constexpr int kMaxSpikesPerPeriod = 6;
  if (n.wall_ms > 100.0 && s.SpikesWrittenThisPeriod < kMaxSpikesPerPeriod)
  {
    const auto emit_begin = std::chrono::steady_clock::now();
    perf_detail::WritePerfFrameJsonl(s, n, "spike", /*flush=*/false);
    n.perf_emit_ms = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - emit_begin)
                         .count();
    s.AccumPerfEmitMs += n.perf_emit_ms;
    ++s.SpikesWrittenThisPeriod;
    if (n.wall_ms > 250.0)
    {
      perf_detail::LogPerfLine(n, "spike", 1, n.wall_ms);
    }
  }

  if (n.underfeet_reason == 7 ||
      (n.opaque_cmd_total > 0 && n.opaque_cmd_on == 0))
  {
    LOG(INFO) << "[Perf] underfeet_diag reason=" << n.underfeet_reason
              << " stage=" << n.underfeet_stage
              << " draw_ok=" << n.underfeet_draw_ok
              << " has_mesh=" << n.underfeet_has_mesh
              << " sticky=" << n.underfeet_sticky
              << " pending_light=" << n.underfeet_pending_light
              << " lighting_deferred=" << n.lighting_relight_deferred
              << " env_ms=" << n.environment_tick_ms
              << " npc_ms=" << n.npc_intent_ms
              << " infl_ms=" << n.controlled_influence_ms
              << " vitals_ms=" << n.vitals_tick_ms
              << " creatures=" << n.creatures_total << "/"
              << n.creatures_ai_ticked
              << " world_skip=" << n.world_creatures_skipped
              << " clamp=" << n.stream_speed_clamp_scale
              << " opaque_present=" << n.underfeet_opaque_present
              << " opaque_cmd_total=" << n.opaque_cmd_total
              << " opaque_cmd_on=" << n.opaque_cmd_on
              << " opaque_packed=" << n.opaque_gpu_packed_n
              << " opaque_draw=" << n.opaque_draw_n << " focus=(" << n.focus_cx
              << "," << n.focus_cz << ")"
              << " player=(" << n.player_x << "," << n.player_y << ","
              << n.player_z << ")"
              << " chunk_count=" << n.chunk_count
              << " gpu_pool_mb=" << n.gpu_pool_used_mb;
  }

  const double interval = interval_sec > 0.05 ? interval_sec : 2.0;
  const auto now = std::chrono::steady_clock::now();
  const double elapsed =
      std::chrono::duration<double>(now - s.LastEmit).count();
  if (elapsed < interval || s.FrameCount <= 0)
  {
    return;
  }

  // Force a memory sample on period boundaries for MemoryBudget accuracy.
  s.FramesSinceMemSample = 30;

  const perf_detail::FrameNumbers avg =
      perf_detail::AverageFromPerfSession(s, n);
  perf_detail::FrameNumbers period = avg;
  perf_detail::ApplyPeriodCounterDeltas(s, n, period);
  const int period_unfinished = static_cast<int>(period.unfinished_visual);
  const bool blink_window =
      IsBlinkTransition(s.LastPeriodUnfinishedVisual, period_unfinished);
  const auto emit_begin = std::chrono::steady_clock::now();
  perf_detail::WritePerfFrameJsonl(s, period, "period", /*flush=*/true);
  if (blink_window)
  {
    perf_detail::WritePerfFrameJsonl(s, period, "blink", /*flush=*/false);
  }
  period.perf_emit_ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - emit_begin)
                            .count();
  perf_detail::LogPerfLine(period, "period", s.FrameCount, s.MaxWallMs);
  perf_detail::AdvancePeriodCounterBaselines(s, n, period_unfinished);
  // CullStats SubData only when ShowPerformance enables readback — not every
  // period (GPU sync hitch ~2s on cruise).
  perf_detail::ResetPerfAccum(s);
  s.LastEmit = now;
}

void UFramePerfMonitor::Shutdown()
{
  perf_detail::PerfSession &s = perf_detail::GetPerfSession();
  std::lock_guard<std::mutex> lock(s.Mutex);
  if (s.Jsonl.is_open() && perf_detail::IsPerfLogEnabled())
  {
    if (s.FrameCount > 0)
    {
      perf_detail::FrameNumbers last{};
      const perf_detail::FrameNumbers avg =
          perf_detail::AverageFromPerfSession(s, last);
      perf_detail::WritePerfFrameJsonl(s, avg, "shutdown", /*flush=*/true);
      perf_detail::LogPerfLine(avg, "shutdown", s.FrameCount, s.MaxWallMs);
    }
    // Always dump diagnostic rings when a session exists. If the last regular
    // period ended exactly at shutdown, FrameCount is zero but those rings may
    // still contain the only renderer-coordinate evidence for the run.
    if (s.Jsonl.is_open())
    {
      perf_detail::DumpJobTracesOnShutdown(s.Jsonl);
      s.Jsonl.flush();
    }
    perf_detail::ResetPerfAccum(s);
  }
  if (s.Jsonl.is_open())
  {
    s.Jsonl.close();
  }
  s.Opened = false;
}

std::string UFramePerfMonitor::GetLastSessionPath()
{
  perf_detail::PerfSession &s = perf_detail::GetPerfSession();
  std::lock_guard<std::mutex> lock(s.Mutex);
  return perf_detail::IsPerfLogEnabled() ? s.Path : std::string{};
}

double UFramePerfMonitor::GetLastPrivateMb()
{
  return UProcessMemorySampler::GetLastPrivateMb();
}

double UFramePerfMonitor::GetLastRssMb()
{
  return UProcessMemorySampler::GetLastRssMb();
}

} // namespace cutum
