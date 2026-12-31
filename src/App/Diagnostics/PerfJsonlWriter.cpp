#include "App/Diagnostics/FrameMetricsSnapshot.h"

#include <cstdlib>
#include <cstring>

namespace cutum
{
namespace perf_detail
{
namespace
{

void WriteFrameTimingAndRenderJson(std::ostream &out, const FrameNumbers &n,
                                   const char *kind, bool warm_stamp)
{
  out
      << "{\"kind\":\"" << kind << "\""
      << ",\"frame_epoch\":" << n.frame_epoch
      << (warm_stamp ? ",\"warm\":1" : "") << ",\"wall_ms\":" << n.wall_ms
      << ",\"sim_ms\":" << n.sim_ms << ",\"swap_wait_ms\":" << n.swap_wait_ms
      << ",\"unaccounted_ms\":" << n.unaccounted_ms
      << ",\"input_ms\":" << n.input_ms
      << ",\"app_update_ms\":" << n.app_update_ms
      << ",\"world_extra_ms\":" << n.world_extra_ms
      << ",\"views_ms\":" << n.views_ms
      << ",\"do_movement_ms\":" << n.do_movement_ms
      << ",\"ensure_collision_ms\":" << n.ensure_collision_ms
      << ",\"creature_tick_ms\":" << n.creature_tick_ms
      << ",\"camera_move_ms\":" << n.camera_move_ms
      << ",\"camera_ground_support_ms\":" << n.camera_ground_support_ms
      << ",\"camera_locomotion_ms\":" << n.camera_locomotion_ms
      << ",\"camera_horiz_move_ms\":" << n.camera_horiz_move_ms
      << ",\"camera_move_requested_xz\":" << n.camera_move_requested_xz
      << ",\"camera_move_applied_xz\":" << n.camera_move_applied_xz
      << ",\"camera_move_attempt_substeps\":" << n.camera_move_attempt_substeps
      << ",\"camera_move_blocked_substeps\":" << n.camera_move_blocked_substeps
      << ",\"camera_move_blocked_x_substeps\":"
      << n.camera_move_blocked_x_substeps
      << ",\"camera_move_blocked_z_substeps\":"
      << n.camera_move_blocked_z_substeps
      << ",\"camera_flight_ground_contacts\":"
      << n.camera_flight_ground_contacts
      << ",\"camera_free_move_share\":" << n.camera_free_move_share
      << ",\"camera_sync_ms\":" << n.camera_sync_ms
      << ",\"environment_tick_ms\":" << n.environment_tick_ms
      << ",\"npc_intent_ms\":" << n.npc_intent_ms
      << ",\"controlled_influence_ms\":" << n.controlled_influence_ms
      << ",\"vitals_tick_ms\":" << n.vitals_tick_ms
      << ",\"status_effects_tick_ms\":" << n.status_effects_tick_ms
      << ",\"creatures_total\":" << n.creatures_total
      << ",\"creatures_ai_ticked\":" << n.creatures_ai_ticked
      << ",\"world_creatures_skipped\":" << n.world_creatures_skipped
      << ",\"player_locomotion_block_ms\":" << n.player_locomotion_block_ms
      << ",\"world_ai_after_player_ms\":" << n.world_ai_after_player_ms
      << ",\"creatures_ai_budget\":" << n.creatures_ai_budget
      << ",\"creatures_ai_deferred\":" << n.creatures_ai_deferred
      << ",\"stream_speed_clamp_scale\":" << n.stream_speed_clamp_scale
      << ",\"world_streaming_phase_ms\":" << n.world_streaming_phase_ms
      << ",\"altitude_surface_query_ms\":" << n.altitude_surface_query_ms
      << ",\"block_input_ms\":" << n.block_input_ms
      << ",\"tick_env_ms\":" << n.tick_env_ms
      << ",\"physics_block_ms\":" << n.physics_block_ms
      << ",\"physics_drain_ms\":" << n.physics_drain_ms
      << ",\"physics_movement_ms\":" << n.physics_movement_ms
      << ",\"physics_substeps\":" << n.physics_substeps
      << ",\"break_complete_n\":" << n.break_complete_n
      << ",\"break_inflight_race_n\":" << n.break_inflight_race_n
      << ",\"break_dark_face_n\":" << n.break_dark_face_n
      << ",\"place_complete_n\":" << n.place_complete_n
      << ",\"place_emission_n\":" << n.place_emission_n
      << ",\"edit_light_emission\":" << n.edit_light_emission
      << ",\"edit_to_first_mesh_ms\":" << n.edit_to_first_mesh_ms
      << ",\"fast_relight_ms\":" << n.fast_relight_ms
      << ",\"render_window_setup_ms\":" << n.render_window_setup_ms
      << ",\"render_frame_setup_ms\":" << n.render_frame_setup_ms
      << ",\"render_equipment_setup_ms\":" << n.render_equipment_setup_ms
      << ",\"geometry_paint_ms\":" << n.geometry_paint_ms
      << ",\"fp_viewmodel_ms\":" << n.fp_viewmodel_ms
      << ",\"prepare_frame_ms\":" << n.prepare_frame_ms
      << ",\"post_scene_ms\":" << n.post_scene_ms
      << ",\"gui_overlay_ms\":" << n.gui_overlay_ms
      << ",\"autosave_ms\":" << n.autosave_ms
      << ",\"autosave_deferred_n\":" << n.autosave_deferred_n
      << ",\"autosave_skipped_tick_n\":" << n.autosave_skipped_tick_n
      << ",\"dig_seam_pending_n\":" << n.dig_seam_pending_n
      << ",\"dig_seam_remesh_n\":" << n.dig_seam_remesh_n
      << ",\"stale_repair_wave_n\":" << n.stale_repair_wave_n
      << ",\"stand_rim_dirty_n\":" << n.stand_rim_dirty_n
      << ",\"stand_rim_imm_n\":" << n.stand_rim_imm_n
      << ",\"render_total_ms\":" << n.render_total_ms
      << ",\"render_unattributed_ms\":" << n.render_unattributed_ms
      << ",\"residual_ms\":" << n.residual_ms
      << ",\"perf_collect_ms\":" << n.perf_collect_ms
      << ",\"perf_emit_ms\":" << n.perf_emit_ms
      << ",\"fluid_map_cpu_ms\":" << n.fluid_map_cpu_ms
      << ",\"fluid_map_gpu_ms\":" << n.fluid_map_gpu_ms
      << ",\"fluid_map_dirty\":" << n.fluid_map_dirty
      << ",\"fluid_map_full_rebuild\":" << n.fluid_map_full_rebuild
      << ",\"commit_apply_ms\":" << n.commit_apply_ms
      << ",\"commit_seal_ms\":" << n.commit_seal_ms
      << ",\"commit_physics_ms\":" << n.commit_physics_ms
      << ",\"streamer_update_ms\":" << n.streamer_update_ms
      << ",\"streamer_core_ms\":" << n.streamer_update_ms
      << ",\"streamer_unload_ms\":" << n.streamer_unload_ms
      << ",\"streamer_keep_shell_ms\":" << n.streamer_keep_shell_ms
      << ",\"streamer_prefetch_ahead_ms\":" << n.streamer_prefetch_ahead_ms
      << ",\"update_streaming_ms\":" << n.update_streaming_ms
      << ",\"update_streaming_pre_core_ms\":" << n.update_streaming_pre_core_ms
      << ",\"update_streaming_post_core_ms\":"
      << n.update_streaming_post_core_ms
      << ",\"update_streaming_post_core_telemetry_ms\":"
      << n.update_streaming_post_core_telemetry_ms
      << ",\"visibility_debt_probe_ms\":" << n.visibility_debt_probe_ms
      << ",\"spawn_catchup_probe_ms\":" << n.spawn_catchup_probe_ms
      << ",\"async_chunk_systems_ms\":" << n.async_chunk_systems_ms
      << ",\"async_chunk_pre_scheduler_ms\":" << n.async_chunk_pre_scheduler_ms
      << ",\"async_chunk_scheduler_tick_ms\":"
      << n.async_chunk_scheduler_tick_ms
      << ",\"async_chunk_post_scheduler_ms\":"
      << n.async_chunk_post_scheduler_ms
      << ",\"async_chunk_io_drain_ms\":" << n.async_chunk_io_drain_ms
      << ",\"async_chunk_io_tick_wall_ms\":" << n.async_chunk_io_tick_wall_ms
      << ",\"async_chunk_io_unattributed_ms\":"
      << n.async_chunk_io_unattributed_ms
      << ",\"async_chunk_io_light_flags_result_drain_ms\":"
      << n.async_chunk_io_light_flags_result_drain_ms
      << ",\"async_chunk_io_queue_snapshot_ms\":"
      << n.async_chunk_io_queue_snapshot_ms
      << ",\"async_chunk_io_light_flags_snapshot_ms\":"
      << n.async_chunk_io_light_flags_snapshot_ms
      << ",\"async_chunk_io_light_flags_enqueue_ms\":"
      << n.async_chunk_io_light_flags_enqueue_ms
      << ",\"async_chunk_io_light_flags_complete_columns_n\":"
      << n.async_chunk_io_light_flags_complete_columns_n
      << ",\"async_chunk_io_light_flags_saved_revision\":"
      << n.async_chunk_io_light_flags_saved_revision
      << ",\"async_chunk_io_light_flags_last_result_revision\":"
      << n.async_chunk_io_light_flags_last_result_revision
      << ",\"async_chunk_io_light_flags_last_result_success\":"
      << n.async_chunk_io_light_flags_last_result_success
      << ",\"async_chunk_io_light_flags_last_result_worker_queue_wait_ms\":"
      << n.async_chunk_io_light_flags_worker_queue_wait_ms
      << ",\"async_chunk_io_light_flags_last_result_worker_service_ms\":"
      << n.async_chunk_io_light_flags_worker_service_ms
      << ",\"async_chunk_io_discard_cancelled_ms\":"
      << n.async_chunk_io_discard_cancelled_ms
      << ",\"async_chunk_io_result_selection_ms\":"
      << n.async_chunk_io_result_selection_ms
      << ",\"async_chunk_io_result_selection_mutex_wait_ms\":"
      << n.async_chunk_io_result_selection_mutex_wait_ms
      << ",\"async_chunk_io_result_selection_mutex_held_ms\":"
      << n.async_chunk_io_result_selection_mutex_held_ms
      << ",\"async_chunk_io_result_processing_ms\":"
      << n.async_chunk_io_result_processing_ms
      << ",\"async_chunk_io_world_apply_ms\":"
      << n.async_chunk_io_world_apply_ms
      << ",\"async_chunk_io_column_finalize_ms\":"
      << n.async_chunk_io_column_finalize_ms
      << ",\"async_chunk_io_result_requeue_ms\":"
      << n.async_chunk_io_result_requeue_ms
      << ",\"async_chunk_io_result_requeue_mutex_wait_ms\":"
      << n.async_chunk_io_result_requeue_mutex_wait_ms
      << ",\"async_chunk_io_result_requeue_mutex_held_ms\":"
      << n.async_chunk_io_result_requeue_mutex_held_ms
      << ",\"async_chunk_io_load_result_push_mutex_wait_ms\":"
      << n.async_chunk_io_load_result_push_mutex_wait_ms
      << ",\"async_chunk_io_load_result_push_mutex_held_ms\":"
      << n.async_chunk_io_load_result_push_mutex_held_ms
      << ",\"async_chunk_io_load_result_push_mutex_wait_max_ms\":"
      << n.async_chunk_io_load_result_push_mutex_wait_max_ms
      << ",\"async_chunk_io_load_result_push_mutex_held_max_ms\":"
      << n.async_chunk_io_load_result_push_mutex_held_max_ms
      << ",\"async_chunk_io_save_drain_ms\":" << n.async_chunk_io_save_drain_ms
      << ",\"async_chunk_io_light_flags_save_ms\":"
      << n.async_chunk_io_light_flags_save_ms
      << ",\"async_chunk_io_load_result_push_n\":"
      << n.async_chunk_io_load_result_push_n
      << ",\"async_chunk_io_cancelled_discard_n\":"
      << n.async_chunk_io_cancelled_discard_n
      << ",\"async_chunk_io_ready_loads_before_n\":"
      << n.async_chunk_io_ready_loads_before_n
      << ",\"async_chunk_io_selected_loads_n\":"
      << n.async_chunk_io_selected_loads_n
      << ",\"async_chunk_io_processed_loads_n\":"
      << n.async_chunk_io_processed_loads_n
      << ",\"async_chunk_io_requeued_loads_n\":"
      << n.async_chunk_io_requeued_loads_n
      << ",\"async_chunk_io_applied_slices_n\":"
      << n.async_chunk_io_applied_slices_n
      << ",\"async_chunk_io_saves_processed_n\":"
      << n.async_chunk_io_saves_processed_n
      << ",\"async_chunk_io_load_pending_jobs_n\":"
      << n.async_chunk_io_load_pending_jobs_n
      << ",\"async_chunk_io_load_active_jobs_n\":"
      << n.async_chunk_io_load_active_jobs_n
      << ",\"async_chunk_io_load_workers_n\":"
      << n.async_chunk_io_load_workers_n
      << ",\"async_chunk_io_background_pending_jobs_n\":"
      << n.async_chunk_io_background_pending_jobs_n
      << ",\"async_chunk_io_background_active_jobs_n\":"
      << n.async_chunk_io_background_active_jobs_n
      << ",\"async_chunk_io_background_workers_n\":"
      << n.async_chunk_io_background_workers_n
      << ",\"async_chunk_io_load_result_queue_depth_n\":"
      << n.async_chunk_io_load_result_queue_depth_n
      << ",\"async_chunk_io_save_result_queue_depth_n\":"
      << n.async_chunk_io_save_result_queue_depth_n
      << ",\"async_chunk_io_apply_time_budget_hit\":"
      << n.async_chunk_io_apply_time_budget_hit
      << ",\"async_io_ms\":" << n.async_io_ms
      << ",\"relight_drain_ms\":" << n.relight_drain_ms
      << ",\"relight_capture_ms\":" << n.relight_capture_ms
      << ",\"relight_capture_lock_wait_ms\":" << n.relight_capture_lock_wait_ms
      << ",\"relight_snapshot_copy_ms\":" << n.relight_snapshot_copy_ms
      << ",\"relight_dependency_stamp_ms\":" << n.relight_dependency_stamp_ms
      << ",\"relight_submit_setup_ms\":" << n.relight_submit_setup_ms
      << ",\"relight_queue_submit_ms\":" << n.relight_queue_submit_ms
      << ",\"relight_apply_ms\":" << n.relight_apply_ms
      << ",\"relight_apply_policy_ms\":" << n.relight_apply_policy_ms
      << ",\"relight_apply_validation_ms\":" << n.relight_apply_validation_ms
      << ",\"relight_apply_light_ms\":" << n.relight_apply_light_ms
      << ",\"relight_apply_install_ms\":" << n.relight_apply_install_ms
      << ",\"relight_drain_completed_ms\":" << n.relight_drain_completed_ms
      << ",\"relight_merge_light_ms\":" << n.relight_merge_light_ms
      << ",\"relight_light_chunks_n\":" << n.relight_light_chunks_n
      << ",\"relight_light_skip_n\":" << n.relight_light_skip_n
      << ",\"repair_reticket_deferred_n\":" << n.repair_reticket_deferred_n
      << ",\"apply_binding\":" << n.apply_binding
      << ",\"visible_black_focus_raw_n\":" << n.visible_black_focus_raw_n
      << ",\"relight_fifo_drop_n\":" << n.relight_fifo_drop_n
      << ",\"relight_fifo_overflow_drop_n\":" << n.relight_fifo_overflow_drop_n
      << ",\"relight_fifo_protect_block_n\":" << n.relight_fifo_protect_block_n
      << ",\"relight_fifo_pin_saved_n\":" << n.relight_fifo_pin_saved_n
      << ",\"mesh_sync_ms\":" << n.mesh_sync_ms
      << ",\"mesh_snapshot_ms\":" << n.mesh_snapshot_ms
      << ",\"mesh_immediate_ms\":" << n.mesh_immediate_ms
      << ",\"mesh_immediate_count\":" << n.mesh_immediate_count
      << ",\"mesh_dirty_tick_ms\":" << n.mesh_dirty_tick_ms
      << ",\"mesh_dirty_pre_prune_ms\":" << n.mesh_dirty_pre_prune_ms
      << ",\"mesh_dirty_prune_ms\":" << n.mesh_dirty_prune_ms
      << ",\"mesh_dirty_prune_n\":" << n.mesh_dirty_prune_n
      << ",\"mesh_dirty_sort_ms\":" << n.mesh_dirty_sort_ms
      << ",\"mesh_dirty_drain_ms\":" << n.mesh_dirty_drain_ms;
}

void WriteStreamingAndEmergeJson(std::ostream &out, const FrameNumbers &n)
{
  out
      << ",\"mesh_dirty_drain_n\":" << n.mesh_dirty_drain_n
      << ",\"mesh_dirty_schedule_ms\":" << n.mesh_dirty_schedule_ms
      << ",\"mesh_dependency_queued_n\":" << n.mesh_dependency_queued_n
      << ",\"mesh_dependency_applied_n\":" << n.mesh_dependency_applied_n
      << ",\"mesh_dependency_backlog_n\":" << n.mesh_dependency_backlog_n
      << ",\"mesh_dirty_schedule_ok_n\":" << n.mesh_dirty_schedule_ok_n
      << ",\"mesh_dirty_schedule_ok_fm_n\":" << n.mesh_dirty_schedule_ok_fm_n
      << ",\"mesh_dirty_schedule_ok_remesh_n\":"
      << n.mesh_dirty_schedule_ok_remesh_n
      << ",\"mesh_dirty_schedule_skip_n\":" << n.mesh_dirty_schedule_skip_n
      << ",\"mesh_dirty_schedule_skip_pipeline_n\":"
      << n.mesh_dirty_schedule_skip_pipeline_n
      << ",\"mesh_dirty_schedule_skip_snapshot_n\":"
      << n.mesh_dirty_schedule_skip_snapshot_n
      << ",\"mesh_snapshot_defer_time_budget_n\":"
      << n.mesh_snapshot_defer_time_budget_n
      << ",\"mesh_snapshot_defer_refresh_budget_n\":"
      << n.mesh_snapshot_defer_refresh_budget_n
      << ",\"mesh_snapshot_budget_ms\":" << n.mesh_snapshot_budget_ms
      << ",\"capture_snapshot_cost_ema_ms\":" << n.capture_snapshot_cost_ema_ms
      << ",\"mesh_snapshot_refresh_credits_initial_n\":"
      << n.mesh_snapshot_refresh_credits_initial_n
      << ",\"mesh_snapshot_refresh_credits_remaining_n\":"
      << n.mesh_snapshot_refresh_credits_remaining_n
      << ",\"first_mesh_capture_reserve_remaining_n\":"
      << n.first_mesh_capture_reserve_remaining_n
      << ",\"light_repair_capture_reserve_remaining_n\":"
      << n.light_repair_capture_reserve_remaining_n
      << ",\"mesh_snapshot_firstmesh_refresh_defers_n\":"
      << n.mesh_snapshot_firstmesh_refresh_defers_n
      << ",\"mesh_snapshot_remesh_refresh_defers_n\":"
      << n.mesh_snapshot_remesh_refresh_defers_n
      << ",\"mesh_snapshot_defer_pipeline_bytes_n\":"
      << n.mesh_snapshot_defer_pipeline_bytes_n
      << ",\"mesh_snapshot_defer_missing_band_n\":"
      << n.mesh_snapshot_defer_missing_band_n
      << ",\"mesh_snapshot_defer_dependency_n\":"
      << n.mesh_snapshot_defer_dependency_n
      << ",\"mesh_snapshot_defer_publication_n\":"
      << n.mesh_snapshot_defer_publication_n
      << ",\"mesh_snapshot_defer_store_commit_n\":"
      << n.mesh_snapshot_defer_store_commit_n
      << ",\"mesh_dirty_schedule_skip_softdefer_n\":"
      << n.mesh_dirty_schedule_skip_softdefer_n
      << ",\"mesh_dirty_schedule_skip_locked_n\":"
      << n.mesh_dirty_schedule_skip_locked_n
      << ",\"mesh_dirty_schedule_skip_orphan_n\":"
      << n.mesh_dirty_schedule_skip_orphan_n
      << ",\"mesh_dirty_schedule_skip_remesh_starve_n\":"
      << n.mesh_dirty_schedule_skip_remesh_starve_n
      << ",\"mesh_dirty_schedule_skip_other_n\":"
      << n.mesh_dirty_schedule_skip_other_n
      << ",\"mesh_dirty_schedule_skip_outside_focus_n\":"
      << n.mesh_dirty_schedule_skip_outside_focus_n
      << ",\"fm_consumer_starved_active\":" << n.fm_consumer_starved_active
      << ",\"keep_ring_shrink_n\":" << n.keep_ring_shrink_n
      << ",\"freechunk_live_n\":" << n.freechunk_live_n
      << ",\"capture_bg_cap_n\":" << n.capture_bg_cap_n
      << ",\"capture_band_cy\":" << n.capture_band_cy
      << ",\"mesh_dirty_gpu_ms\":" << n.mesh_dirty_gpu_ms
      << ",\"mesh_dirty_gpu_n\":" << n.mesh_dirty_gpu_n
      << ",\"mesh_dirty_sync_ms\":" << n.mesh_dirty_sync_ms
      << ",\"mesh_dirty_sync_n\":" << n.mesh_dirty_sync_n
      << ",\"mesh_gpu_kick_ms\":" << n.mesh_gpu_kick_ms
      << ",\"mesh_gpu_finish_ms\":" << n.mesh_gpu_finish_ms
      << ",\"mesh_async_drain_ms\":" << n.mesh_async_drain_ms
      << ",\"mesh_capture_store_hit_n\":" << n.mesh_capture_store_hit_n
      << ",\"mesh_capture_store_miss_n\":" << n.mesh_capture_store_miss_n
      << ",\"mesh_capture_store_entries_n\":" << n.mesh_capture_store_entries_n
      << ",\"mesh_capture_store_stale_evictions_n\":"
      << n.mesh_capture_store_stale_evictions_n
      << ",\"mesh_capture_store_capacity_evictions_n\":"
      << n.mesh_capture_store_capacity_evictions_n
      << ",\"mesh_capture_store_pressure_evictions_n\":"
      << n.mesh_capture_store_pressure_evictions_n
      << ",\"mesh_snapshot_pending_bytes\":" << n.mesh_snapshot_pending_bytes
      << ",\"dirty_touch_n\":" << n.dirty_touch_n
      << ",\"dirty_revisit_same_n\":" << n.dirty_revisit_same_n
      << ",\"dirty_fm_n\":" << n.dirty_fm_n
      << ",\"dirty_remesh_n\":" << n.dirty_remesh_n
      << ",\"prep_unfinished_calls_n\":" << n.prep_unfinished_calls_n
      << ",\"prep_unfinished_full_n\":" << n.prep_unfinished_full_n
      << ",\"prep_unfinished_incremental_n\":"
      << n.prep_unfinished_incremental_n
      << ",\"unfinished_cache_hit_n\":" << n.unfinished_cache_hit_n
      << ",\"unfinished_cache_overflow_n\":" << n.unfinished_cache_overflow_n
      << ",\"dirty_admit_budget_end\":" << n.dirty_admit_budget_end
      << ",\"first_mesh_schedule_cap\":" << n.first_mesh_schedule_cap
      << ",\"first_mesh_schedule_effective_cap\":"
      << n.first_mesh_schedule_effective_cap
      << ",\"fm_dirty_enqueue_reserve_n\":" << n.fm_dirty_enqueue_reserve_n
      << ",\"remesh_schedule_cap\":" << n.remesh_schedule_cap
      << ",\"schedule_lane_starve_reason\":" << n.schedule_lane_starve_reason
      << ",\"remesh_protect_lit_settle_n\":" << n.remesh_protect_lit_settle_n
      << ",\"relight_trim_far_n\":" << n.relight_trim_far_n
      << ",\"player_x\":" << n.player_x << ",\"player_y\":" << n.player_y
      << ",\"player_z\":" << n.player_z
      << ",\"phase_budget_over\":" << n.phase_budget_over
      << ",\"phase_miss_carve_out\":" << n.phase_miss_carve_out
      << ",\"miss_reserved_ms\":" << n.miss_reserved_ms
      << ",\"emerge_budget_ms\":" << n.emerge_budget_ms
      << ",\"render_preset\":" << n.render_preset
      << ",\"async_meshing\":" << n.async_meshing
      << ",\"mesh_emerge_prep_ms\":" << n.mesh_emerge_prep_ms
      << ",\"mesh_emerge_prep_missing_ms\":" << n.mesh_emerge_prep_missing_ms
      << ",\"mesh_emerge_prep_unfinished_ms\":"
      << n.mesh_emerge_prep_unfinished_ms
      << ",\"mesh_emerge_prep_sticky_ms\":" << n.mesh_emerge_prep_sticky_ms
      << ",\"mesh_emerge_prep_drop_dirty_ms\":"
      << n.mesh_emerge_prep_drop_dirty_ms
      << ",\"mesh_emerge_prep_other_ms\":" << n.mesh_emerge_prep_other_ms
      << ",\"prep_admission_ms\":" << n.prep_admission_ms
      << ",\"prep_schedule_clamp_ms\":" << n.prep_schedule_clamp_ms
      << ",\"prep_softdefer_policy_ms\":" << n.prep_softdefer_policy_ms
      << ",\"prep_isolated_miss_ms\":" << n.prep_isolated_miss_ms
      << ",\"prep_refresh_pressure_ms\":" << n.prep_refresh_pressure_ms
      << ",\"prep_refresh_miss_ms\":" << n.prep_refresh_miss_ms
      << ",\"prep_refresh_miss_radius_query_ms\":"
      << n.prep_refresh_miss_radius_query_ms
      << ",\"prep_refresh_screen_ray_probe_ms\":"
      << n.prep_refresh_screen_ray_probe_ms
      << ",\"prep_refresh_find_nearest_ms\":" << n.prep_refresh_find_nearest_ms
      << ",\"prep_refresh_miss_other_ms\":" << n.prep_refresh_miss_other_ms
      << ",\"prep_refresh_pending_ms\":" << n.prep_refresh_pending_ms
      << ",\"prep_refresh_sticky_ms\":" << n.prep_refresh_sticky_ms
      << ",\"prep_refresh_unfinished_ms\":" << n.prep_refresh_unfinished_ms
      << ",\"prep_refresh_vb_ms\":" << n.prep_refresh_vb_ms
      << ",\"prep_refresh_darkface_ms\":" << n.prep_refresh_darkface_ms
      << ",\"prep_refresh_facing_ms\":" << n.prep_refresh_facing_ms
      << ",\"prep_refresh_underfeet_ms\":" << n.prep_refresh_underfeet_ms
      << ",\"prep_refresh_dirty_ms\":" << n.prep_refresh_dirty_ms
      << ",\"prep_refresh_pressure_eval_ms\":"
      << n.prep_refresh_pressure_eval_ms
      << ",\"prep_refresh_underfeet_probe_ms\":"
      << n.prep_refresh_underfeet_probe_ms
      << ",\"prep_refresh_ring_resync_ms\":" << n.prep_refresh_ring_resync_ms
      << ",\"prep_refresh_vb_raw_ms\":" << n.prep_refresh_vb_raw_ms
      << ",\"prep_refresh_gap_ms\":" << n.prep_refresh_gap_ms
      << ",\"prep_refresh_self_ms\":" << n.prep_refresh_self_ms
      << ",\"mesh_emerge_prep_self_ms\":" << n.mesh_emerge_prep_self_ms
      << ",\"scene_filter_ready_ms\":" << n.scene_filter_ready_ms
      << ",\"scene_opaque_draw_ms\":" << n.scene_opaque_draw_ms
      << ",\"scene_opaque_refresh_ms\":" << n.scene_opaque_refresh_ms
      << ",\"scene_opaque_cull_ms\":" << n.scene_opaque_cull_ms
      << ",\"opaque_cull_skipped\":" << n.opaque_cull_skipped
      << ",\"gpu_compact_fail_open_n\":" << n.gpu_compact_fail_open_n
      << ",\"scene_opaque_gpu_draw_ms\":" << n.scene_opaque_gpu_draw_ms
      << ",\"scene_opaque_packed_ms\":" << n.scene_opaque_packed_ms
      << ",\"scene_opaque_cross_ms\":" << n.scene_opaque_cross_ms
      << ",\"scene_depth_capture_ms\":" << n.scene_depth_capture_ms
      << ",\"scene_transparent_ms\":" << n.scene_transparent_ms
      << ",\"scene_overlays_ms\":" << n.scene_overlays_ms
      << ",\"scene_self_ms\":" << n.scene_self_ms
      << ",\"prep_refresh_camera_complete_ms\":"
      << n.prep_refresh_camera_complete_ms
      << ",\"prep_refresh_body_ms\":" << n.prep_refresh_body_ms
      << ",\"prep_refresh_setup_ms\":" << n.prep_refresh_setup_ms
      << ",\"prep_refresh_setup_focus_ms\":" << n.prep_refresh_setup_focus_ms
      << ",\"prep_refresh_setup_ring_ms\":" << n.prep_refresh_setup_ring_ms
      << ",\"prep_refresh_setup_capture_ms\":"
      << n.prep_refresh_setup_capture_ms
      << ",\"prep_refresh_setup_probe_ms\":" << n.prep_refresh_setup_probe_ms
      << ",\"prep_refresh_input_fill_ms\":" << n.prep_refresh_input_fill_ms
      << ",\"prep_refresh_diet_flags_ms\":" << n.prep_refresh_diet_flags_ms
      << ",\"prep_warmup_ms\":" << n.prep_warmup_ms
      << ",\"prep_softdefer_pre_ms\":" << n.prep_softdefer_pre_ms
      << ",\"prep_dirty_thrash_ms\":" << n.prep_dirty_thrash_ms
      << ",\"prep_schedule_policy_ms\":" << n.prep_schedule_policy_ms
      << ",\"prep_spawn_ring_query_ms\":" << n.prep_spawn_ring_query_ms
      << ",\"prep_drop_remesh_ms\":" << n.prep_drop_remesh_ms
      << ",\"prep_cancel_async_ms\":" << n.prep_cancel_async_ms
      << ",\"prep_post_admit_drain_ms\":" << n.prep_post_admit_drain_ms
      << ",\"prep_hole_force_ms\":" << n.prep_hole_force_ms
      << ",\"prep_sched_other_ms\":" << n.prep_sched_other_ms
      << ",\"prep_refresh_deadline_hit\":" << n.prep_refresh_deadline_hit
      << ",\"prep_deadline_hit\":" << n.prep_deadline_hit
      << ",\"prep_find_nearest_n\":" << n.prep_find_nearest_n
      << ",\"prep_drain_idle_n\":" << n.prep_drain_idle_n
      << ",\"prep_drop_remesh_n\":" << n.prep_drop_remesh_n
      << ",\"prep_cancel_async_n\":" << n.prep_cancel_async_n
      << ",\"prep_heavy_walk_n\":" << n.prep_heavy_walk_n
      << ",\"focus_dirty_reconcile_delta\":" << n.focus_dirty_reconcile_delta
      << ",\"rim_witness_latched\":" << n.rim_witness_latched
      << ",\"rim_hole_pressure\":" << n.rim_hole_pressure
      << ",\"rim_perf_diet\":" << n.rim_perf_diet
      << ",\"miss_witness_retarget_n\":" << n.miss_witness_retarget_n
      << ",\"stop_vb_drain_frames\":" << n.stop_vb_drain_frames
      << ",\"stop_vb_budget_active\":" << n.stop_vb_budget_active
      << ",\"stop_vb_stuck_frames\":" << n.stop_vb_stuck_frames
      << ",\"miss_witness_age_frames\":" << n.miss_witness_age_frames
      << ",\"miss_stuck_run_frames\":" << n.miss_stuck_run_frames
      << ",\"miss_witness_remesh_n\":" << n.miss_witness_remesh_n
      << ",\"miss_completion_stuck_frames\":" << n.miss_completion_stuck_frames
      << ",\"relight_apply_to_markrelit_n\":" << n.relight_apply_to_markrelit_n
      << ",\"markrelit_to_fm_dirty_n\":" << n.markrelit_to_fm_dirty_n
      << ",\"fm_dirty_to_gpu_finish_n\":" << n.fm_dirty_to_gpu_finish_n
      << ",\"fm_dirty_gpu_watch_n\":" << n.fm_dirty_gpu_watch_n
      << ",\"fm_dirty_gpu_watch_max_age\":" << n.fm_dirty_gpu_watch_max_age
      << ",\"fm_dirty_gpu_watch_timeout_delta\":"
      << n.fm_dirty_gpu_watch_timeout_delta
      << ",\"gpu_finish_watch_rim_n\":" << n.gpu_finish_watch_rim_n
      << ",\"ingress_debt_level\":" << n.ingress_debt_level
      << ",\"ingress_debt_streak\":" << n.ingress_debt_streak
      << ",\"prep_column_flow_drain_ms\":" << n.prep_column_flow_drain_ms
      << ",\"prep_sync_focus_ring_ms\":" << n.prep_sync_focus_ring_ms
      << ",\"prep_recover_ms\":" << n.prep_recover_ms
      << ",\"prep_refresh_has_missing_ms\":" << n.prep_refresh_has_missing_ms
      << ",\"markrelit_chain_progress_frames\":"
      << n.markrelit_chain_progress_frames
      << ",\"miss_sla_kick_n\":" << n.miss_sla_kick_n
      << ",\"prep_pending_light_ms\":" << n.prep_pending_light_ms
      << ",\"prep_black_sticky_ms\":" << n.prep_black_sticky_ms
      << ",\"prep_dirty_count_ms\":" << n.prep_dirty_count_ms
      << ",\"prep_softdefer_setup_ms\":" << n.prep_softdefer_setup_ms
      << ",\"softdefer_empty_scan_ms\":" << n.softdefer_empty_scan_ms
      << ",\"softdefer_empty_own_ms\":" << n.softdefer_empty_own_ms
      << ",\"keep_cols\":" << n.keep_cols
      << ",\"visual_cols\":" << n.visual_cols
      << ",\"idle_prefetch_ms\":" << n.idle_prefetch_ms
      << ",\"prefetch_visual_ops\":" << n.prefetch_visual_ops
      << ",\"prefetch_keep_ops\":" << n.prefetch_keep_ops
      << ",\"gen_backlog_total\":" << n.gen_backlog_total
      << ",\"phys_ms\":" << n.phys_ms << ",\"stream_ms\":" << n.stream_ms
      << ",\"mesh_emerge_ms\":" << n.mesh_emerge_ms
      << ",\"mesh_emerge_coordinator_ms\":" << n.mesh_emerge_coordinator_ms
      << ",\"mesh_emerge_post_telemetry_ms\":"
      << n.mesh_emerge_post_telemetry_ms
      << ",\"mesh_emerge_post_stage_sample_ms\":"
      << n.mesh_emerge_post_stage_sample_ms
      << ",\"mesh_emerge_post_gpu_counts_ms\":"
      << n.mesh_emerge_post_gpu_counts_ms
      << ",\"mesh_emerge_post_mesh_snapshot_ms\":"
      << n.mesh_emerge_post_mesh_snapshot_ms
      << ",\"mesh_emerge_post_capture_store_ms\":"
      << n.mesh_emerge_post_capture_store_ms
      << ",\"mesh_emerge_post_tail_snapshot_ms\":"
      << n.mesh_emerge_post_tail_snapshot_ms
      << ",\"mesh_emerge_post_unattributed_ms\":"
      << n.mesh_emerge_post_unattributed_ms
      << ",\"mesh_emerge_player_relight_burst_ms\":"
      << n.mesh_emerge_player_relight_burst_ms
      << ",\"column_emerge_stage_sample_ms\":"
      << n.column_emerge_stage_sample_ms
      << ",\"column_emerge_focus_jobs_ms\":" << n.column_emerge_focus_jobs_ms
      << ",\"column_emerge_shadow_census_ms\":"
      << n.column_emerge_shadow_census_ms
      << ",\"column_emerge_demand_breakdown_ms\":"
      << n.column_emerge_demand_breakdown_ms
      << ",\"column_emerge_demand_stop_ms\":" << n.column_emerge_demand_stop_ms
      << ",\"chunk_demand_maintenance_ms\":" << n.chunk_demand_maintenance_ms;
}

void WriteColumnEmergeAndFocusJson(std::ostream &out, const FrameNumbers &n)
{
  out
      << ",\"column_emerge_stage_sample_n\":" << n.column_emerge_stage_sample_n
      << ",\"column_emerge_stage_sample_age_ms\":"
      << n.column_emerge_stage_sample_age_ms << ",\"scene_ms\":" << n.scene_ms
      << ",\"view_ms\":" << n.view_ms << ",\"flat_ms\":" << n.flat_ms
      << ",\"gen_q\":" << n.gen_q << ",\"mesh_async\":" << n.mesh_async
      << ",\"dirty\":" << n.dirty << ",\"stream_loads\":" << n.stream_loads
      << ",\"stream_async_queued\":" << n.stream_async_queued
      << ",\"stream_unloads\":" << n.stream_unloads
      << ",\"stream_saves\":" << n.stream_saves
      << ",\"stream_unload_candidates\":" << n.stream_unload_candidates
      << ",\"stream_unload_vetoes\":" << n.stream_unload_vetoes
      << ",\"stream_unload_active_work_invalidated\":"
      << n.stream_unload_active_work_invalidated
      << ",\"stream_ingress_ops\":" << n.stream_ingress_ops
      << ",\"stream_disk_complete_n\":" << n.stream_disk_complete_n
      << ",\"stream_gen_commit_n\":" << n.stream_gen_commit_n
      << ",\"frontier_pressure\":" << n.frontier_pressure
      << ",\"stream_ring_blocked\":" << n.stream_ring_blocked
      << ",\"stream_near_skipped\":" << n.stream_near_skipped
      << ",\"stream_load_candidates\":" << n.stream_load_candidates
      << ",\"allow_proc_fill\":" << n.allow_proc_fill
      << ",\"column_absent_in_rd_n\":" << n.column_absent_in_rd_n
      << ",\"column_loaded_no_mesh_n\":" << n.column_loaded_no_mesh_n
      << ",\"focus_visual_terrain_incomplete_n\":"
      << n.focus_visual_terrain_incomplete_n
      << ",\"focus_visual_pending_light_n\":" << n.focus_visual_pending_light_n
      << ",\"focus_visual_sticky_remesh_n\":" << n.focus_visual_sticky_remesh_n
      << ",\"focus_visual_stale_dark_n\":" << n.focus_visual_stale_dark_n
      << ",\"focus_visual_missing_mesh_n\":" << n.focus_visual_missing_mesh_n
      << ",\"mesh_effective_rd\":" << n.mesh_radii.rd
      << ",\"mesh_radius_census_valid\":" << n.mesh_radii.census_valid
      << ",\"focus_visual_missing_mesh_rd_n\":" << n.mesh_radii.missing_rd
      << ",\"focus_visual_missing_mesh_rd_plus_one_n\":" << n.mesh_radii.missing_rd_plus_one
      << ",\"unfinished_visual_rd_n\":" << n.mesh_radii.unfinished_rd
      << ",\"unfinished_visual_rd_plus_one_n\":" << n.mesh_radii.unfinished_rd_plus_one
      << ",\"focus_visual_gpu_in_flight_n\":" << n.focus_visual_gpu_in_flight_n
      << ",\"focus_visual_not_loaded_n\":" << n.focus_visual_not_loaded_n
      << ",\"focus_visual_not_ready_state_n\":"
      << n.focus_visual_not_ready_state_n
      << ",\"focus_visual_face_debt_n\":" << n.focus_visual_face_debt_n
      << ",\"focus_visual_ready_n\":" << n.focus_visual_ready_n
      << ",\"focus_data_census_valid\":" << n.focus_data_census_valid
      << ",\"focus_data_sample_age_frames\":" << n.focus_data_sample_age_frames
      << ",\"focus_data_solid_slice_n\":" << n.focus_data_solid_slice_n
      << ",\"focus_data_air_slice_n\":" << n.focus_data_air_slice_n
      << ",\"focus_data_absent_slice_n\":" << n.focus_data_absent_slice_n
      << ",\"focus_data_non_air_voxel_n\":" << n.focus_data_non_air_voxel_n
      << ",\"focus_data_band_solid_slice_n\":"
      << n.focus_data_band_solid_slice_n
      << ",\"focus_data_band_solid_mesh_n\":" << n.focus_data_band_solid_mesh_n
      << ",\"focus_data_band_solid_no_drawable_n\":"
      << n.focus_data_band_solid_no_drawable_n
      << ",\"focus_data_band_solid_satisfying_n\":"
      << n.focus_data_band_solid_satisfying_n
      << ",\"focus_data_band_solid_accepted_empty_n\":"
      << n.focus_data_band_solid_accepted_empty_n
      << ",\"focus_data_band_solid_pending_mesh_n\":"
      << n.focus_data_band_solid_pending_mesh_n
      << ",\"focus_data_band_solid_pending_work_n\":"
      << n.focus_data_band_solid_pending_work_n
      << ",\"focus_data_band_solid_unowned_n\":"
      << n.focus_data_band_solid_unowned_n
      << ",\"focus_data_camera_band_solid_slice_n\":"
      << n.focus_data_camera_band_solid_slice_n
      << ",\"focus_data_camera_band_solid_no_drawable_n\":"
      << n.focus_data_camera_band_solid_no_drawable_n
      << ",\"focus_data_camera_band_solid_satisfying_n\":"
      << n.focus_data_camera_band_solid_satisfying_n
      << ",\"focus_data_camera_band_solid_pending_work_n\":"
      << n.focus_data_camera_band_solid_pending_work_n
      << ",\"focus_data_camera_band_solid_unowned_n\":"
      << n.focus_data_camera_band_solid_unowned_n
      << ",\"focus_data_band_solid_unresolved_no_work_n\":"
      << n.focus_data_band_solid_unresolved_no_work_n
      << ",\"focus_data_band_solid_draw_gate_closed_n\":"
      << n.focus_data_band_solid_draw_gate_closed_n
      << ",\"focus_data_band_solid_draw_ready_n\":"
      << n.focus_data_band_solid_draw_ready_n
      << ",\"focus_data_band_solid_gpu_live_n\":"
      << n.focus_data_band_solid_gpu_live_n
      << ",\"column_bump_denied\":" << n.column_bump_denied
      << ",\"column_flow_upgrade_n\":" << n.column_flow_upgrade_n
      << ",\"column_flow_drained_n\":" << n.column_flow_drained_n
      << ",\"column_flow_deferred_n\":" << n.column_flow_deferred_n
      << ",\"column_flow_queue_live_n\":" << n.column_flow_queue_live_n
      << ",\"column_flow_queue_stale_heap_n\":"
      << n.column_flow_queue_stale_heap_n
      << ",\"column_flow_probed_n\":" << n.column_flow_probed_n
      << ",\"column_flow_cooldown_deferred_n\":"
      << n.column_flow_cooldown_deferred_n
      << ",\"column_flow_probe_budget_hit_n\":"
      << n.column_flow_probe_budget_hit_n
      << ",\"column_flow_post_deadline_unit_ms_max\":"
      << n.column_flow_post_deadline_unit_ms_max
      << ",\"column_flow_drain_request_n\":" << n.column_flow_drain_request_n
      << ",\"column_flow_critical_units_at_entry_n\":"
      << n.column_flow_critical_units_at_entry_n
      << ",\"column_flow_critical_units_at_exit_n\":"
      << n.column_flow_critical_units_at_exit_n
      << ",\"column_flow_live_first_mesh_n\":"
      << n.column_flow_live_first_mesh_n
      << ",\"column_flow_live_relight_n\":" << n.column_flow_live_relight_n
      << ",\"column_flow_live_seam_n\":" << n.column_flow_live_seam_n
      << ",\"column_flow_live_promote_n\":" << n.column_flow_live_promote_n
      << ",\"column_flow_probed_first_mesh_n\":"
      << n.column_flow_probed_first_mesh_n
      << ",\"column_flow_probed_relight_n\":" << n.column_flow_probed_relight_n
      << ",\"column_flow_probed_seam_n\":" << n.column_flow_probed_seam_n
      << ",\"column_flow_probed_promote_n\":" << n.column_flow_probed_promote_n
      << ",\"column_flow_deferred_first_mesh_n\":"
      << n.column_flow_deferred_first_mesh_n
      << ",\"column_flow_deferred_relight_n\":"
      << n.column_flow_deferred_relight_n
      << ",\"column_flow_deferred_seam_n\":" << n.column_flow_deferred_seam_n
      << ",\"column_flow_deferred_promote_n\":"
      << n.column_flow_deferred_promote_n
      << ",\"column_flow_dispatched_first_mesh_n\":"
      << n.column_flow_dispatched_first_mesh_n
      << ",\"column_flow_dispatched_relight_n\":"
      << n.column_flow_dispatched_relight_n
      << ",\"column_flow_dispatched_seam_n\":"
      << n.column_flow_dispatched_seam_n
      << ",\"column_flow_dispatched_promote_n\":"
      << n.column_flow_dispatched_promote_n
      << ",\"column_flow_dispatch_first_mesh_ms_max\":"
      << n.column_flow_dispatch_first_mesh_ms_max
      << ",\"column_flow_dispatch_relight_ms_max\":"
      << n.column_flow_dispatch_relight_ms_max
      << ",\"column_flow_dispatch_seam_ms_max\":"
      << n.column_flow_dispatch_seam_ms_max
      << ",\"column_flow_dispatch_promote_ms_max\":"
      << n.column_flow_dispatch_promote_ms_max
      << ",\"column_lighting_n\":" << n.column_lighting_n
      << ",\"column_meshing_n\":" << n.column_meshing_n
      << ",\"column_render_ready_n\":" << n.column_render_ready_n
      << ",\"emerge_fsm_meshing_n\":" << n.emerge_fsm_meshing_n
      << ",\"emerge_fsm_render_ready_n\":" << n.emerge_fsm_render_ready_n
      << ",\"column_job_pending_light_n\":" << n.column_job_pending_light_n
      << ",\"column_job_meshing_n\":" << n.column_job_meshing_n
      << ",\"column_job_gpu_pending_n\":" << n.column_job_gpu_pending_n
      << ",\"column_job_render_ready_n\":" << n.column_job_render_ready_n
      << ",\"column_record_shadow_mismatch_n\":"
      << n.column_record_shadow_mismatch_n
      << ",\"column_record_shadow_stage_disagree_n\":"
      << n.column_record_shadow_stage_disagree_n
      << ",\"demand_stop_converged\":" << n.demand_stop_converged
      << ",\"demand_unsat_geom\":" << n.demand_unsat_geom
      << ",\"demand_unsat_light\":" << n.demand_unsat_light
      << ",\"demand_unsat_face\":" << n.demand_unsat_face
      << ",\"demand_unsat_coverage\":" << n.demand_unsat_coverage
      << ",\"demand_unsat_retain\":" << n.demand_unsat_retain
      << ",\"visual_obligation_shadow_sample_n\":"
      << n.visual_obligation_shadow_sample_n
      << ",\"visual_obligation_shadow_mismatch_n\":"
      << n.visual_obligation_shadow_mismatch_n
      << ",\"defect_class_primary\":" << n.defect_class_primary
      << ",\"pending_light\":" << n.pending_light
      << ",\"stream_pressure\":" << n.stream_pressure
      << ",\"pressure_pending_light_n\":" << n.pressure_pending_light_n
      << ",\"pending_light_focus\":" << n.pending_light_focus
      << ",\"pending_light_focus_n\":" << n.pending_light_focus
      << ",\"focus_cx\":" << n.focus_cx << ",\"focus_cz\":" << n.focus_cz
      << ",\"view_pose\":";
  if (n.view_pose_valid)
    out << '[' << n.view_position.x << ',' << n.view_position.y << ','
        << n.view_position.z << ',' << n.view_front.x << ',' << n.view_front.y
        << ',' << n.view_front.z << ']';
  else
    out << "null";
  out
      << ",\"underfeet_need\":" << n.underfeet_need
      << ",\"underfeet_draw_ok\":" << n.underfeet_draw_ok
      << ",\"underfeet_has_mesh\":" << n.underfeet_has_mesh
      << ",\"underfeet_sticky\":" << n.underfeet_sticky
      << ",\"underfeet_pending_light\":" << n.underfeet_pending_light
      << ",\"underfeet_reason\":" << n.underfeet_reason
      << ",\"underfeet_stage\":" << n.underfeet_stage
      << ",\"underfeet_opaque_present\":" << n.underfeet_opaque_present
      << ",\"underfeet_opaque_present_raw\":" << n.underfeet_opaque_present_raw
      << ",\"underfeet_opaque_present_predicted\":"
      << n.underfeet_opaque_present_predicted
      << ",\"lighting_relight_deferred\":" << n.lighting_relight_deferred
      << ",\"fog_pull_in_rd\":" << n.fog_pull_in_rd
      << ",\"fog_pull_in_margin\":" << n.fog_pull_in_margin
      << ",\"fog_pull_in_start_ratio\":" << n.fog_pull_in_start_ratio
      << ",\"fog_presented_start_blocks\":" << n.fog_presented_start_blocks
      << ",\"fog_presented_horizon_blocks\":" << n.fog_presented_horizon_blocks
      << ",\"fog_hole_debt\":" << n.fog_hole_debt
      << ",\"prior_lit_hold_n\":" << n.prior_lit_hold_n
      << ",\"prior_lit_hold_age_max\":" << n.prior_lit_hold_age_max
      << ",\"near_focus_holes\":" << n.near_focus_holes
      << ",\"visual_holes\":" << n.visual_holes
      << ",\"visual_hole_cx\":" << n.visual_hole_cx
      << ",\"visual_hole_cy\":" << n.visual_hole_cy
      << ",\"visual_hole_cz\":" << n.visual_hole_cz
      << ",\"near_mesh_repair_pressure\":" << n.near_mesh_repair_pressure
      << ",\"near_focus_hole_probe_ran\":" << n.near_focus_hole_probe_ran
      << ",\"near_focus_hole_probe_result\":" << n.near_focus_hole_probe_result
      << ",\"near_focus_hole_probe_memo_hit\":"
      << n.near_focus_hole_probe_memo_hit
      << ",\"near_focus_hole_probe_witness_valid\":"
      << n.near_focus_hole_probe_witness_valid
      << ",\"near_focus_hole_probe_witness_cx\":"
      << n.near_focus_hole_probe_witness_cx
      << ",\"near_focus_hole_probe_witness_cy\":"
      << n.near_focus_hole_probe_witness_cy
      << ",\"near_focus_hole_probe_witness_cz\":"
      << n.near_focus_hole_probe_witness_cz
      << ",\"near_focus_hole_probe_witness_resident\":"
      << n.near_focus_hole_probe_witness_resident
      << ",\"near_focus_hole_probe_witness_has_mesh\":"
      << n.near_focus_hole_probe_witness_has_mesh
      << ",\"near_focus_hole_probe_witness_drawable\":"
      << n.near_focus_hole_probe_witness_drawable
      << ",\"near_focus_hole_probe_witness_satisfying\":"
      << n.near_focus_hole_probe_witness_satisfying
      << ",\"near_focus_hole_probe_witness_dirty\":"
      << n.near_focus_hole_probe_witness_dirty
      << ",\"near_focus_hole_probe_witness_build_in_flight\":"
      << n.near_focus_hole_probe_witness_build_in_flight
      << ",\"near_focus_hole_probe_witness_pending_gpu_apply\":"
      << n.near_focus_hole_probe_witness_pending_gpu_apply
      << ",\"near_focus_hole_probe_witness_pending_gpu_queued\":"
      << n.near_focus_hole_probe_witness_pending_gpu_queued
      << ",\"near_focus_hole_probe_witness_soft_defer_held\":"
      << n.near_focus_hole_probe_witness_soft_defer_held
      << ",\"near_focus_hole_probe_witness_geometry_debt\":"
      << n.near_focus_hole_probe_witness_geometry_debt
      << ",\"near_focus_hole_probe_witness_repairable_debt\":"
      << n.near_focus_hole_probe_witness_repairable_debt
      << ",\"near_focus_hole_probe_witness_flow_ticket_valid\":"
      << n.near_focus_hole_probe_witness_flow_ticket_valid
      << ",\"near_focus_hole_probe_witness_flow_ticket_kind\":"
      << n.near_focus_hole_probe_witness_flow_ticket_kind
      << ",\"near_focus_hole_probe_witness_flow_ticket_priority\":"
      << n.near_focus_hole_probe_witness_flow_ticket_priority
      << ",\"near_focus_hole_probe_witness_column_job_stage\":"
      << n.near_focus_hole_probe_witness_column_job_stage
      << ",\"near_focus_hole_probe_witness_incarnation\":"
      << n.near_focus_hole_probe_witness_incarnation
      << ",\"near_focus_hole_probe_witness_content_revision\":"
      << n.near_focus_hole_probe_witness_content_revision
      << ",\"near_focus_hole_probe_witness_light_revision\":"
      << n.near_focus_hole_probe_witness_light_revision
      << ",\"near_focus_hole_probe_witness_mesh_revision\":"
      << n.near_focus_hole_probe_witness_mesh_revision
      << ",\"near_focus_hole_probe_witness_inflight_source_revision\":"
      << n.near_focus_hole_probe_witness_inflight_source_revision
      << ",\"near_focus_tracked_witness_valid\":"
      << n.near_focus_tracked_witness_valid;
}

void WriteWitnessAndPipelineJson(std::ostream &out, const FrameNumbers &n)
{
  out
      << ",\"near_focus_tracked_witness_cx\":"
      << n.near_focus_tracked_witness_cx
      << ",\"near_focus_tracked_witness_cy\":"
      << n.near_focus_tracked_witness_cy
      << ",\"near_focus_tracked_witness_cz\":"
      << n.near_focus_tracked_witness_cz
      << ",\"near_focus_tracked_witness_age_frames\":"
      << n.near_focus_tracked_witness_age_frames
      << ",\"near_focus_tracked_witness_distance_blocks\":"
      << n.near_focus_tracked_witness_distance_blocks
      << ",\"near_focus_tracked_witness_fog_horizon_blocks\":"
      << n.near_focus_tracked_witness_fog_horizon_blocks
      << ",\"near_focus_tracked_witness_inside_fog\":"
      << n.near_focus_tracked_witness_inside_fog
      << ",\"near_focus_tracked_witness_outcome\":"
      << n.near_focus_tracked_witness_outcome
      << ",\"near_focus_tracked_witness_resident\":"
      << n.near_focus_tracked_witness_resident
      << ",\"near_focus_tracked_witness_has_mesh\":"
      << n.near_focus_tracked_witness_has_mesh
      << ",\"near_focus_tracked_witness_drawable\":"
      << n.near_focus_tracked_witness_drawable
      << ",\"near_focus_tracked_witness_satisfying\":"
      << n.near_focus_tracked_witness_satisfying
      << ",\"near_focus_tracked_witness_dirty\":"
      << n.near_focus_tracked_witness_dirty
      << ",\"near_focus_tracked_witness_build_in_flight\":"
      << n.near_focus_tracked_witness_build_in_flight
      << ",\"near_focus_tracked_witness_pending_gpu_apply\":"
      << n.near_focus_tracked_witness_pending_gpu_apply
      << ",\"near_focus_tracked_witness_geometry_debt\":"
      << n.near_focus_tracked_witness_geometry_debt
      << ",\"near_focus_tracked_witness_flow_ticket_valid\":"
      << n.near_focus_tracked_witness_flow_ticket_valid
      << ",\"near_focus_tracked_witness_column_job_stage\":"
      << n.near_focus_tracked_witness_column_job_stage
      << ",\"near_focus_tracked_witness_outcome_event\":"
      << n.near_focus_tracked_witness_outcome_event
      << ",\"near_focus_tracked_witness_resolved_before_fog_total\":"
      << n.near_focus_tracked_witness_resolved_before_fog_total
      << ",\"near_focus_tracked_witness_entered_fog_unready_total\":"
      << n.near_focus_tracked_witness_entered_fog_unready_total
      << ",\"near_focus_tracked_witness_resolved_after_fog_total\":"
      << n.near_focus_tracked_witness_resolved_after_fog_total
      << ",\"near_focus_tracked_witness_exited_fog_unready_total\":"
      << n.near_focus_tracked_witness_exited_fog_unready_total
      << ",\"near_focus_tracked_witness_sample_ms\":"
      << n.near_focus_tracked_witness_sample_ms
      << ",\"near_focus_holes_latched\":" << n.near_focus_holes_latched
      << ",\"unfinished_visual\":" << n.unfinished_visual
      << ",\"light_debt\":" << n.light_debt
      << ",\"focus_missing_mesh\":" << n.focus_missing_mesh
      << ",\"focus_missing_mesh_rd\":" << n.mesh_radii.witness_rd
      << ",\"focus_missing_mesh_rd_plus_one\":" << n.mesh_radii.witness_rd_plus_one
      << ",\"focus_missing_mesh_unknown\":" << n.mesh_radii.witness_unknown
      << ",\"miss_cx\":" << n.miss_cx << ",\"miss_cy\":" << n.miss_cy
      << ",\"miss_cz\":" << n.miss_cz << ",\"miss_horiz\":" << n.miss_horiz
      << ",\"focus_miss_flow_ticket_kind\":" << n.focus_miss_flow_ticket_kind
      << ",\"focus_miss_flow_ticket_priority\":"
      << n.focus_miss_flow_ticket_priority
      << ",\"focus_miss_column_job_stage\":" << n.focus_miss_column_job_stage
      << ",\"focus_miss_mesh_dirty\":" << n.focus_miss_mesh_dirty
      << ",\"focus_miss_build_in_flight\":" << n.focus_miss_build_in_flight
      << ",\"focus_miss_pending_gpu_apply\":" << n.focus_miss_pending_gpu_apply
      << ",\"focus_miss_drawable_mesh\":" << n.focus_miss_drawable_mesh
      << ",\"focus_miss_satisfying_mesh\":" << n.focus_miss_satisfying_mesh
      << ",\"focus_proxy_miss_cx\":" << n.focus_proxy_miss_cx
      << ",\"focus_proxy_miss_cy\":" << n.focus_proxy_miss_cy
      << ",\"focus_proxy_miss_cz\":" << n.focus_proxy_miss_cz
      << ",\"focus_proxy_flow_ticket_kind\":" << n.focus_proxy_flow_ticket_kind
      << ",\"focus_proxy_flow_ticket_priority\":"
      << n.focus_proxy_flow_ticket_priority
      << ",\"focus_proxy_column_job_stage\":" << n.focus_proxy_column_job_stage
      << ",\"focus_proxy_mesh_dirty\":" << n.focus_proxy_mesh_dirty
      << ",\"focus_proxy_build_in_flight\":" << n.focus_proxy_build_in_flight
      << ",\"focus_proxy_pending_gpu_apply\":"
      << n.focus_proxy_pending_gpu_apply
      << ",\"focus_proxy_drawable_mesh\":" << n.focus_proxy_drawable_mesh
      << ",\"focus_proxy_satisfying_mesh\":" << n.focus_proxy_satisfying_mesh
      << ",\"focus_proxy_geometry_debt\":" << n.focus_proxy_geometry_debt
      << ",\"focus_proxy_repairable_geometry_debt\":"
      << n.focus_proxy_repairable_geometry_debt
      << ",\"miss_screen_ray_candidate\":" << n.miss_screen_ray_candidate
      << ",\"miss_screen_ray_selected_state_valid\":"
      << n.miss_screen_ray_selected_state_valid
      << ",\"miss_screen_ray_selected_drawable\":"
      << n.miss_screen_ray_selected_drawable
      << ",\"miss_screen_ray_selected_satisfying\":"
      << n.miss_screen_ray_selected_satisfying
      << ",\"miss_screen_ray_selected_repairable_geometry_debt\":"
      << n.miss_screen_ray_selected_repairable_geometry_debt
      << ",\"focus_dark_mesh\":" << n.focus_dark_mesh
      << ",\"focus_provisional_light_preview\":"
      << n.focus_provisional_light_preview
      << ",\"focus_pending_dark\":" << n.focus_pending_dark
      << ",\"focus_sticky_remesh\":" << n.focus_sticky_remesh
      << ",\"visible_black_focus_n\":" << n.visible_black_focus_n
      << ",\"visible_black_no_ticket_n\":" << n.visible_black_no_ticket_n
      << ",\"visible_black_progress_n\":" << n.visible_black_progress_n
      << ",\"visible_black_stalled_n\":" << n.visible_black_stalled_n
      << ",\"visible_black_stale_lit_n\":" << n.visible_black_stale_lit_n
      << ",\"visible_black_fully_dark_repair_n\":"
      << n.visible_black_fully_dark_repair_n
      << ",\"visible_black_fully_dark_no_ticket_n\":"
      << n.visible_black_fully_dark_no_ticket_n
      << ",\"visible_black_fully_dark_stalled_n\":"
      << n.visible_black_fully_dark_stalled_n
      << ",\"visible_black_legal_dark_n\":" << n.visible_black_legal_dark_n
      << ",\"visible_black_census_mismatch\":"
      << n.visible_black_census_mismatch
      << ",\"draw_oracle_missing_resident_n\":"
      << n.draw_oracle_missing_resident_n
      << ",\"draw_oracle_missing_command_n\":"
      << n.draw_oracle_missing_command_n
      << ",\"draw_oracle_false_neg_cull_n\":" << n.draw_oracle_false_neg_cull_n
      << ",\"draw_oracle_stale_vertex_light_n\":"
      << n.draw_oracle_stale_vertex_light_n
      << ",\"stale_vl_rev_n\":" << n.stale_vl_rev_n
      << ",\"fully_dark_census_n\":" << n.fully_dark_census_n
      << ",\"draw_oracle_legal_dark_n\":" << n.draw_oracle_legal_dark_n
      << ",\"draw_oracle_correct_lit_proxy_n\":"
      << n.draw_oracle_correct_lit_proxy_n
      << ",\"draw_oracle_fully_dark_debt_n\":"
      << n.draw_oracle_fully_dark_debt_n
      << ",\"draw_oracle_fault_n\":" << n.draw_oracle_fault_n
      << ",\"oldest_missing_resident_age_frames\":"
      << n.oldest_missing_resident_age_frames
      << ",\"oldest_stale_vertex_light_age_frames\":"
      << n.oldest_stale_vertex_light_age_frames
      << ",\"debt_age_grew_with_schedule_n\":"
      << n.debt_age_grew_with_schedule_n
      << ",\"focus_not_render_ready\":" << n.focus_not_render_ready
      << ",\"focus_pressure\":" << n.focus_pressure
      << ",\"focus_dirty_chunks\":" << n.focus_dirty_chunks
      << ",\"focus_unfinished_ahead\":" << n.focus_unfinished_ahead
      << ",\"focus_unfinished_behind\":" << n.focus_unfinished_behind
      << ",\"mesh_discarded_late\":" << n.mesh_discarded_late
      << ",\"mesh_discarded_late_epoch\":" << n.mesh_discarded_late_epoch
      << ",\"mesh_discarded_late_job_mismatch\":"
      << n.mesh_discarded_late_job_mismatch
      << ",\"mesh_discarded_late_delta\":" << n.mesh_discarded_late_delta
      << ",\"mesh_apply_stale\":" << n.mesh_apply_stale
      << ",\"mesh_apply_stale_delta\":" << n.mesh_apply_stale_delta
      << ",\"mesh_apply_stale_visual\":" << n.mesh_apply_stale_visual
      << ",\"mesh_apply_stale_geom\":" << n.mesh_apply_stale_geom
      << ",\"mesh_apply_stale_light\":" << n.mesh_apply_stale_light
      << ",\"mesh_apply_stale_catalog\":" << n.mesh_apply_stale_catalog
      << ",\"mesh_apply_stale_stamp_invalid\":"
      << n.mesh_apply_stale_stamp_invalid
      << ",\"mesh_apply_stale_geom_delta\":" << n.mesh_apply_stale_geom_delta
      << ",\"mesh_apply_stale_light_delta\":" << n.mesh_apply_stale_light_delta
      << ",\"mesh_apply_stale_catalog_delta\":"
      << n.mesh_apply_stale_catalog_delta
      << ",\"mesh_apply_stale_stamp_invalid_delta\":"
      << n.mesh_apply_stale_stamp_invalid_delta
      << ",\"mesh_apply_stale_rev\":" << n.mesh_apply_stale_rev
      << ",\"mesh_apply_stale_geom_accepted\":"
      << n.mesh_apply_stale_geom_accepted
      << ",\"mesh_apply_stale_light_accepted\":"
      << n.mesh_apply_stale_light_accepted
      << ",\"mesh_apply_stale_accepted_refresh\":"
      << n.mesh_apply_stale_accepted_refresh
      << ",\"i3t_hold_empty_spoof_n\":" << n.i3t_hold_empty_spoof_n
      << ",\"mesh_apply_stale_geom_accepted_delta\":"
      << n.mesh_apply_stale_geom_accepted_delta
      << ",\"mesh_apply_stale_light_accepted_delta\":"
      << n.mesh_apply_stale_light_accepted_delta
      << ",\"mesh_apply_stale_accepted_refresh_delta\":"
      << n.mesh_apply_stale_accepted_refresh_delta
      << ",\"i3t_hold_empty_spoof_delta\":" << n.i3t_hold_empty_spoof_delta
      << ",\"mesh_apply_superseded\":" << n.mesh_apply_superseded
      << ",\"mesh_apply_superseded_delta\":" << n.mesh_apply_superseded_delta
      << ",\"mesh_apply_drop_no_active\":" << n.mesh_apply_drop_no_active
      << ",\"mesh_apply_drop_no_active_delta\":"
      << n.mesh_apply_drop_no_active_delta
      << ",\"mesh_replace_hole_avoided\":" << n.mesh_replace_hole_avoided
      << ",\"pub_reject_light_invalid\":" << n.pub_reject_light_invalid
      << ",\"pub_reject_source_mismatch\":" << n.pub_reject_source_mismatch
      << ",\"pub_reject_source_mismatch_delta\":"
      << n.pub_reject_source_mismatch_delta
      << ",\"pub_reject_other\":" << n.pub_reject_other
      << ",\"pub_accept_first_publish\":" << n.pub_accept_first_publish
      << ",\"pending_gpu_applies_n\":" << n.pending_gpu_applies_n
      << ",\"pending_gpu_queued_n\":" << n.pending_gpu_queued_n
      << ",\"pending_gpu_kicked_n\":" << n.pending_gpu_kicked_n
      << ",\"gpu_mesh_slot_max_n\":" << n.gpu_mesh_slot_max_n
      << ",\"gpu_mesh_slot_free_n\":" << n.gpu_mesh_slot_free_n
      << ",\"gpu_mesh_slot_bound_n\":" << n.gpu_mesh_slot_bound_n
      << ",\"gpu_mesh_slot_unbound_allocated_n\":"
      << n.gpu_mesh_slot_unbound_allocated_n
      << ",\"gpu_staging_allocation_failure_n\":"
      << n.gpu_staging_allocation_failure_n
      << ",\"gpu_staging_allocation_failure_delta\":"
      << n.gpu_staging_allocation_failure_delta
      << ",\"gpu_mesh_slot_eviction_n\":" << n.gpu_mesh_slot_eviction_n
      << ",\"gpu_mesh_slot_no_victim_n\":" << n.gpu_mesh_slot_no_victim_n
      << ",\"gpu_zero_quad_slot_release_n\":" << n.gpu_zero_quad_slot_release_n
      << ",\"mesh_pipeline_pending_gpu_n\":" << n.mesh_pipeline_pending_gpu_n
      << ",\"mesh_pipeline_async_inflight_n\":"
      << n.mesh_pipeline_async_inflight_n
      << ",\"mesh_pipeline_async_builder_inflight_n\":"
      << n.mesh_pipeline_async_builder_inflight_n
      << ",\"mesh_pipeline_gpu_extract_inflight_n\":"
      << n.mesh_pipeline_gpu_extract_inflight_n
      << ",\"mesh_pipeline_capture_pending_n\":"
      << n.mesh_pipeline_capture_pending_n
      << ",\"mesh_pipeline_completed_waiting_n\":"
      << n.mesh_pipeline_completed_waiting_n
      << ",\"mesh_pipeline_outstanding_n\":" << n.mesh_pipeline_outstanding_n
      << ",\"mesh_pipeline_output_slots\":" << n.mesh_pipeline_output_slots
      << ",\"mesh_pipeline_output_headroom_n\":"
      << n.mesh_pipeline_output_headroom_n
      << ",\"mesh_pipeline_backpressure_active\":"
      << n.mesh_pipeline_backpressure_active
      << ",\"mesh_pipeline_backpressure_reason\":"
      << n.mesh_pipeline_backpressure_reason
      << ",\"mesh_pipeline_schedule_requested_n\":"
      << n.mesh_pipeline_schedule_requested_n
      << ",\"mesh_pipeline_admission_schedule_cap_n\":"
      << n.mesh_pipeline_admission_schedule_cap_n
      << ",\"mesh_pipeline_available_schedule_cap_n\":"
      << n.mesh_pipeline_available_schedule_cap_n
      << ",\"mesh_pipeline_schedule_after_cap_n\":"
      << n.mesh_pipeline_schedule_after_cap_n
      << ",\"mesh_pipeline_first_mesh_cap_n\":"
      << n.mesh_pipeline_first_mesh_cap_n
      << ",\"mesh_pipeline_remesh_cap_n\":" << n.mesh_pipeline_remesh_cap_n
      << ",\"gpu_kick_n\":" << n.gpu_kick_n
      << ",\"gpu_kick_debt_forced_n\":" << n.gpu_kick_debt_forced_n
      << ",\"gpu_kick_defer_reason\":\"" << n.gpu_kick_defer_reason << "\""
      << ",\"gpu_kick_post_drain_n\":" << n.gpu_kick_post_drain_n
      << ",\"gpu_kick_skip_no_queued_n\":" << n.gpu_kick_skip_no_queued_n
      << ",\"gpu_finish_n\":" << n.gpu_finish_n
      << ",\"gpu_finish_not_ready_n\":" << n.gpu_finish_not_ready_n
      << ",\"mesh_schedule_final\":" << n.mesh_schedule_final
      << ",\"mesh_drain_final\":" << n.mesh_drain_final
      << ",\"mesh_admission_mode\":" << n.mesh_admission_mode
      << ",\"post_load_ring_not_ready\":" << n.post_load_ring_not_ready
      << ",\"enter_game_warmup_missing_greedy\":"
      << n.enter_game_warmup_missing_greedy
      << ",\"softdefer_capture_floor_hits\":" << n.softdefer_capture_floor_hits
      << ",\"softdefer_capture_floor_hits_delta\":"
      << n.softdefer_capture_floor_hits_delta
      << ",\"softdefer_witness_retarget\":" << n.softdefer_witness_retarget
      << ",\"softdefer_witness_retarget_delta\":"
      << n.softdefer_witness_retarget_delta
      << ",\"softdefer_ingress_witness_n\":" << n.softdefer_ingress_witness_n
      << ",\"softdefer_capture_retarget_n\":" << n.softdefer_capture_retarget_n
      << ",\"softdefer_capture_retarget_blocked_n\":"
      << n.softdefer_capture_retarget_blocked_n;
}

void WriteRelightAndQueueJson(std::ostream &out, const FrameNumbers &n)
{
  out
      << ",\"fm_dirty_enqueue_n\":" << n.fm_dirty_enqueue_n
      << ",\"fm_dirty_enqueue_from_markrelit_n\":"
      << n.fm_dirty_enqueue_from_markrelit_n
      << ",\"fm_dirty_enqueue_from_columnflow_n\":"
      << n.fm_dirty_enqueue_from_columnflow_n
      << ",\"admit_candidates_n\":" << n.admit_candidates_n
      << ",\"admit_marked_n\":" << n.admit_marked_n
      << ",\"mesh_pending_capture_n\":" << n.mesh_pending_capture_n
      << ",\"mesh_schedule_retry_after_capture_n\":"
      << n.mesh_schedule_retry_after_capture_n
      << ",\"mesh_worker_inflight_n\":" << n.mesh_worker_inflight_n
      << ",\"mesh_pending_capture_ready_n\":" << n.mesh_pending_capture_ready_n
      << ",\"mesh_pending_capture_stale_n\":" << n.mesh_pending_capture_stale_n
      << ",\"mesh_pending_capture_max_age\":" << n.mesh_pending_capture_max_age
      << ",\"mesh_degraded_capture_n\":" << n.mesh_degraded_capture_n
      << ",\"movement_speed\":" << n.movement_speed
      << ",\"fm_dirty_drain_n\":" << n.fm_dirty_drain_n
      << ",\"relight_fifo_priority_insert_n\":"
      << n.relight_fifo_priority_insert_n
      << ",\"ticketed_vb_consume_n\":" << n.ticketed_vb_consume_n
      << ",\"admission_carve_out_frames\":" << n.admission_carve_out_frames
      << ",\"admission_carve_out\":" << n.admission_carve_out
      << ",\"seed_at_commit_n\":" << n.seed_at_commit_n
      << ",\"backpressure_level\":" << n.backpressure_level
      << ",\"softdefer_witness_horiz\":" << n.softdefer_witness_horiz
      << ",\"softdefer_capture_pin_age\":" << n.softdefer_capture_pin_age
      << ",\"miss_owner_stable_frames\":" << n.miss_owner_stable_frames
      << ",\"miss_owner_hop_n\":" << n.miss_owner_hop_n
      << ",\"softdefer_capture_budget\":" << n.softdefer_capture_budget
      << ",\"frame_budget_ms\":" << n.frame_budget_ms
      << ",\"capture_over_budget\":" << n.capture_over_budget
      << ",\"heal_deferred_for_miss\":" << n.heal_deferred_for_miss
      << ",\"stage_skip_remesh_pending_light\":"
      << n.stage_skip_remesh_pending_light
      << ",\"softdefer_empty_placeholder_n\":"
      << n.softdefer_empty_placeholder_n
      << ",\"softdefer_empty_stuck_n\":" << n.softdefer_empty_stuck_n
      << ",\"softdefer_empty_stuck_cx\":" << n.softdefer_empty_stuck_cx
      << ",\"softdefer_empty_stuck_cy\":" << n.softdefer_empty_stuck_cy
      << ",\"softdefer_empty_stuck_cz\":" << n.softdefer_empty_stuck_cz
      << ",\"softdefer_empty_stuck_horiz\":" << n.softdefer_empty_stuck_horiz
      << ",\"softdefer_empty_age_max_frames\":"
      << n.softdefer_empty_age_max_frames
      << ",\"softdefer_empty_owned_n\":" << n.softdefer_empty_owned_n
      << ",\"softdefer_owned_no_gpu_n\":" << n.softdefer_owned_no_gpu_n
      << ",\"enter_settle_soft_force_with_debt\":"
      << n.enter_settle_soft_force_with_debt
      << ",\"mesh_warmup_timeout_dirty_residual\":"
      << n.mesh_warmup_timeout_dirty_residual
      << ",\"enter_soft_settle_blocked_dirty_residual\":"
      << n.enter_soft_settle_blocked_dirty_residual
      << ",\"enter_mesh_dirty_residual_n\":" << n.enter_mesh_dirty_residual_n
      << ",\"visibility_debt\":" << n.visibility_debt
      << ",\"visibility_debt_hinterland\":" << n.visibility_debt_hinterland
      << ",\"visibility_debt_sample_valid\":" << n.visibility_debt_sample_valid
      << ",\"visibility_debt_hinterland_sample_valid\":"
      << n.visibility_debt_hinterland_sample_valid
      << ",\"softdefer_empty_publish_avoided\":"
      << n.softdefer_empty_publish_avoided
      << ",\"softdefer_held_n\":" << n.softdefer_held_n
      << ",\"softdefer_held_age_max\":" << n.softdefer_held_age_max
      << ",\"empty_backlog_n\":" << n.empty_backlog_n
      << ",\"phase_abort_heavy\":" << n.phase_abort_heavy
      << ",\"skip_empty_emerge\":" << n.skip_empty_emerge
      << ",\"abort_schedule_final\":" << n.abort_schedule_final
      << ",\"abort_drain_final\":" << n.abort_drain_final
      << ",\"rss_mb\":" << n.rss_mb << ",\"private_mb\":" << n.private_mb
      << ",\"chunk_count\":" << n.chunk_count
      << ",\"relight_owner_counts\":{\"resident_terrain_columns\":" << n.resident_terrain_columns
      << ",\"resident_geometry_columns\":" << n.resident_geometry_columns
      << ",\"column_records\":" << n.streaming_column_records
      << ",\"pending_light_ranges\":" << n.pending_light_ranges
      << ",\"fifo_entries\":" << n.terrain_relight_queues.fifo_entries
      << ",\"fifo_keys\":" << n.terrain_relight_queues.fifo_keys
      << ",\"deferred_columns\":" << n.terrain_relight_queues.deferred_columns
      << ",\"visible_reservations\":" << n.terrain_relight_queues.visible_reservations
      << ",\"marker_entries\":" << n.terrain_relight_queues.marker_entries
      << ",\"marker_columns\":" << n.terrain_relight_queues.marker_columns
      << ",\"marker_requested_bytes\":" << n.terrain_relight_queues.marker_requested_bytes
      << ",\"player_requests\":0}" // Existing diagnostics schema.
      << ",\"greedy_vertices\":" << n.greedy_vertices
      << ",\"mesh_completed_n\":" << n.mesh_completed_n
      << ",\"mesh_completed_cap\":" << n.mesh_completed_cap
      << ",\"mesh_completed_discarded\":" << n.mesh_completed_discarded
      << ",\"mesh_completed_discarded_delta\":"
      << n.mesh_completed_discarded_delta
      << ",\"relight_completed_n\":" << n.relight_completed_n
      << ",\"relight_completed_cap\":" << n.relight_completed_cap
      << ",\"relight_completed_discarded\":" << n.relight_completed_discarded
      << ",\"relight_capture_col_horiz\":" << n.relight_capture_col_horiz
      << ",\"relight_capture_finalize\":" << n.relight_capture_finalize
      << ",\"relight_capture_hot_skip_draw_gate\":"
      << n.relight_capture_hot_skip_draw_gate
      << ",\"relight_capture_stop_reason\":" << n.relight_capture_stop_reason
      << ",\"cooperative_streaming_tick_blocked\":"
      << n.cooperative_streaming_tick_blocked
      << ",\"relight_inflight_n\":" << n.relight_inflight_n
      << ",\"relight_capture_inflight_n\":" << n.relight_capture_inflight_n
      << ",\"relight_capture_inflight_limit\":"
      << n.relight_capture_inflight_limit
      << ",\"relight_capture_inflight_scan_n\":"
      << n.relight_capture_inflight_scan_n
      << ",\"relight_capture_band_cy_span\":" << n.relight_capture_band_cy_span
      << ",\"relight_capture_full_n\":" << n.relight_capture_full_n
      << ",\"relight_capture_neighbor_light_n\":"
      << n.relight_capture_neighbor_light_n
      << ",\"relight_witness_hold_n\":" << n.relight_witness_hold_n
      << ",\"relight_apply_n\":" << n.relight_apply_n
      << ",\"relight_apply_partial_n\":" << n.relight_apply_partial_n
      << ",\"relight_apply_final_n\":" << n.relight_apply_final_n
      << ",\"relight_deferred_far_pending\":" << n.relight_deferred_far_pending
      << ",\"relight_deferred_far_enqueue_n\":"
      << n.relight_deferred_far_enqueue_n
      << ",\"relight_deferred_far_age_admit_n\":"
      << n.relight_deferred_far_age_admit_n
      << ",\"relight_note_skipped_dup_n\":" << n.relight_note_skipped_dup_n
      << ",\"relight_finalize_dedup_n\":" << n.relight_finalize_dedup_n
      << ",\"relight_note_suppressed_plateau_n\":"
      << n.relight_note_suppressed_plateau_n
      << ",\"relight_apply_plateau_boost_n\":"
      << n.relight_apply_plateau_boost_n
      << ",\"mark_relit_skip_already_dirty_n\":"
      << n.mark_relit_skip_already_dirty_n
      << ",\"mark_relit_skip_already_raa_n\":"
      << n.mark_relit_skip_already_raa_n
      << ",\"mark_relit_prefer_kick_n\":" << n.mark_relit_prefer_kick_n
      << ",\"mark_relit_skip_inflight_n\":" << n.mark_relit_skip_inflight_n
      << ",\"mark_relit_skip_enter_lit_quiesce_n\":"
      << n.mark_relit_skip_enter_lit_quiesce_n
      << ",\"mark_relit_schedule_n\":" << n.mark_relit_schedule_n
      << ",\"mark_relit_h2_attempt_n\":" << n.mark_relit_h2_attempt_n
      << ",\"mark_relit_h2_fire_n\":" << n.mark_relit_h2_fire_n
      << ",\"mark_relit_h2_fail_no_ticket_n\":"
      << n.mark_relit_h2_fail_no_ticket_n
      << ",\"mark_relit_h2_fail_progress_n\":"
      << n.mark_relit_h2_fail_progress_n
      << ",\"mark_relit_hit_stalled_n\":" << n.mark_relit_hit_stalled_n
      << ",\"mark_relit_force_stale_n\":" << n.mark_relit_force_stale_n
      << ",\"stalled_sample_n\":" << n.stalled_sample_n
      << ",\"stalled_sample_has_ticket_n\":" << n.stalled_sample_has_ticket_n
      << ",\"stalled_sample_pending_light_n\":"
      << n.stalled_sample_pending_light_n
      << ",\"mark_relit_enqueue_first_mesh_n\":"
      << n.mark_relit_enqueue_first_mesh_n
      << ",\"mark_relit_invoked_n\":" << n.mark_relit_invoked_n
      << ",\"mark_missing_primary_n\":" << n.mark_missing_primary_n
      << ",\"mark_relit_path_primary_consume_n\":"
      << n.mark_relit_path_primary_consume_n
      << ",\"stale_probe_n\":" << n.stale_probe_n
      << ",\"mark_relit_total_ms\":" << n.mark_relit_total_ms
      << ",\"mark_relit_setup_ms\":" << n.mark_relit_setup_ms
      << ",\"mark_relit_primary_column_ms\":" << n.mark_relit_primary_column_ms
      << ",\"mark_relit_snapshot_ms\":" << n.mark_relit_snapshot_ms
      << ",\"mark_relit_plan_ms\":" << n.mark_relit_plan_ms
      << ",\"mark_relit_exec_ms\":" << n.mark_relit_exec_ms
      << ",\"mark_relit_mark_dirty_ms\":" << n.mark_relit_mark_dirty_ms
      << ",\"mark_relit_band_ms\":" << n.mark_relit_band_ms
      << ",\"mark_relit_flow_query_ms\":" << n.mark_relit_flow_query_ms
      << ",\"mark_relit_neighbor_seam_ms\":" << n.mark_relit_neighbor_seam_ms
      << ",\"mark_relit_prefetch_ms\":" << n.mark_relit_prefetch_ms
      << ",\"mark_relit_orphan_ground_ms\":" << n.mark_relit_orphan_ground_ms
      << ",\"mark_relit_empty_relit_ms\":" << n.mark_relit_empty_relit_ms
      << ",\"mark_relit_bands_n\":" << n.mark_relit_bands_n
      << ",\"mark_relit_suppress_enter_settled_n\":"
      << n.mark_relit_suppress_enter_settled_n
      << ",\"sticky_insert_stale_after_apply_n\":"
      << n.sticky_insert_stale_after_apply_n
      << ",\"sticky_insert_seam_n\":" << n.sticky_insert_seam_n
      << ",\"sticky_insert_other_n\":" << n.sticky_insert_other_n
      << ",\"sticky_erase_drawable_n\":" << n.sticky_erase_drawable_n
      << ",\"sticky_erase_pending_clear_n\":" << n.sticky_erase_pending_clear_n
      << ",\"sticky_erase_pruned_far_n\":" << n.sticky_erase_pruned_far_n
      << ",\"sticky_erase_remesh_commit_n\":" << n.sticky_erase_remesh_commit_n
      << ",\"sticky_erase_other_n\":" << n.sticky_erase_other_n
      << ",\"dirty_n\":" << n.dirty_n
      << ",\"pending_light_n\":" << n.pending_light_n
      << ",\"relight_fifo_n\":" << n.relight_fifo_n
      << ",\"dirty_dropped\":" << n.dirty_dropped
      << ",\"pending_light_dropped\":" << n.pending_light_dropped
      << ",\"pending_light_trim_emerge_n\":" << n.pending_light_trim_emerge_n
      << ",\"pending_light_trim_memory_n\":" << n.pending_light_trim_memory_n
      << ",\"relight_fifo_dropped\":" << n.relight_fifo_dropped
      << ",\"relight_fifo_trim_deferred_total\":"
      << n.relight_fifo_trim_deferred_total
      << ",\"relight_fifo_overflow_evicted_total\":"
      << n.relight_fifo_overflow_dropped_total
      << ",\"relight_false_clear_n\":" << n.relight_false_clear_n
      << ",\"gpu_pool_used_mb\":" << n.gpu_pool_used_mb
      << ",\"gpu_pool_cap_mb\":" << n.gpu_pool_cap_mb
      << ",\"gpu_draw_cmds\":" << n.gpu_draw_cmds
      << ",\"gpu_cull_ms\":" << n.gpu_cull_ms
      << ",\"gpu_cull_cpu_ms\":" << n.gpu_cull_cpu_ms
      << ",\"gpu_cull_submit_cpu_ms\":" << n.gpu_cull_submit_cpu_ms
      << ",\"gpu_cull_exec_ms\":" << n.gpu_cull_exec_ms
      << ",\"opaque_mdi_cull_total_ms\":" << n.opaque_mdi_cull_total_ms
      << ",\"opaque_mdi_cull_aabb_probe_ms\":"
      << n.opaque_mdi_cull_aabb_probe_ms
      << ",\"opaque_mdi_cull_fallback_ms\":" << n.opaque_mdi_cull_fallback_ms
      << ",\"opaque_mdi_cull_setup_ms\":" << n.opaque_mdi_cull_setup_ms
      << ",\"opaque_mdi_cull_query_poll_ms\":"
      << n.opaque_mdi_cull_query_poll_ms
      << ",\"opaque_mdi_cull_post_submit_ms\":"
      << n.opaque_mdi_cull_post_submit_ms
      << ",\"opaque_mdi_cull_stats_poll_ms\":"
      << n.opaque_mdi_cull_stats_poll_ms
      << ",\"opaque_mdi_cull_stats_fence_poll_ms\":"
      << n.opaque_mdi_cull_stats_fence_poll_ms
      << ",\"opaque_mdi_cull_stats_buffer_read_ms\":"
      << n.opaque_mdi_cull_stats_buffer_read_ms
      << ",\"opaque_mdi_cull_stats_arm_ms\":" << n.opaque_mdi_cull_stats_arm_ms
      << ",\"opaque_mdi_cull_batch_state_ms\":"
      << n.opaque_mdi_cull_batch_state_ms
      << ",\"opaque_mdi_cull_post_submit_other_ms\":"
      << n.opaque_mdi_cull_post_submit_other_ms
      << ",\"opaque_mdi_cull_unattributed_ms\":"
      << n.opaque_mdi_cull_unattributed_ms
      << ",\"vertex_pool_fill\":" << n.vertex_pool_fill
      << ",\"gpu_cull_indirect\":" << n.gpu_cull_indirect
      << ",\"opaque_cmd_total\":" << n.opaque_cmd_total
      << ",\"opaque_cmd_on\":" << n.opaque_cmd_on;
}

void WriteGpuAndSummaryJson(std::ostream &out, const FrameNumbers &n)
{
  out
      << ",\"opaque_gpu_packed_n\":" << n.opaque_gpu_packed_n
      << ",\"opaque_draw_n\":" << n.opaque_draw_n
      << ",\"opaque_refs_cpu_vis\":" << n.opaque_refs_cpu_vis
      << ",\"opaque_refs_render_ready\":" << n.opaque_refs_render_ready
      << ",\"opaque_mdi_eligible\":" << n.opaque_mdi_eligible
      << ",\"cross_batch_count\":" << n.cross_batch_count
      << ",\"cpu_aabb_would_on\":" << n.cpu_aabb_would_on
      << ",\"edit_immediate_n\":" << n.edit_immediate_n
      << ",\"edit_dirty_n\":" << n.edit_dirty_n
      << ",\"edit_neighbor_pending_frames\":" << n.edit_neighbor_pending_frames
      << ",\"pool_unsync_uploads\":" << n.pool_unsync_uploads
      << ",\"pool_fence_wait_ms\":" << n.pool_fence_wait_ms
      << ",\"pool_retired_pending_n\":" << n.pool_retired_pending_n
      << ",\"pool_free_slot_n\":" << n.pool_free_slot_n
      << ",\"pool_retired_reclaimed_n\":" << n.pool_retired_reclaimed_n
      << ",\"pool_retired_reclaimed_delta\":" << n.pool_retired_reclaimed_delta
      << ",\"pool_fence_timeout_n\":" << n.pool_fence_timeout_n
      << ",\"pool_fence_timeout_delta\":" << n.pool_fence_timeout_delta
      << ",\"pool_reserve_bump_n\":" << n.pool_reserve_bump_n
      << ",\"pool_reserve_bump_delta\":" << n.pool_reserve_bump_delta
      << ",\"transparent_sort_rev_changed\":" << n.transparent_sort_rev_changed
      << ",\"transparent_upload_full_n\":" << n.transparent_upload_full_n
      << ",\"transparent_cmd_reorder_n\":" << n.transparent_cmd_reorder_n
      << ",\"transparent_order_only_fail_reason\":"
      << n.transparent_order_only_fail_reason
      << ",\"transparent_batch_n\":" << n.transparent_batch_n
      << ",\"fluid_transparent_ref_n\":" << n.fluid_transparent_ref_n
      << ",\"fluid_transparent_index_n\":" << n.fluid_transparent_index_n
      << ",\"fluid_gpu_batch_n\":" << n.fluid_gpu_batch_n
      << ",\"fluid_gpu_index_n\":" << n.fluid_gpu_index_n
      << ",\"fluid_packed_range_n\":" << n.fluid_packed_range_n
      << ",\"fluid_packed_quad_n\":" << n.fluid_packed_quad_n
      << ",\"fluid_draw_call_n\":" << n.fluid_draw_call_n
      << ",\"fluid_submitted_index_capacity_n\":"
      << n.fluid_submitted_index_capacity_n
      << ",\"fluid_shell_depth_call_n\":" << n.fluid_shell_depth_call_n
      << ",\"fluid_color_pass_call_n\":" << n.fluid_color_pass_call_n
      << ",\"chunk_meshed_culled0\":" << n.chunk_meshed_culled0
      << ",\"chunk_meshed_unlit\":" << n.chunk_meshed_unlit
      << ",\"chunk_meshed_unlit_hidden\":" << n.chunk_meshed_unlit_hidden
      << ",\"chunk_meshed_unlit_preview\":" << n.chunk_meshed_unlit_preview
      << ",\"chunk_not_ready\":" << n.chunk_not_ready
      << ",\"dark_face_near_n\":" << n.dark_face_near_n
      << ",\"dark_face_stale_near_n\":" << n.dark_face_stale_near_n
      << ",\"dark_face_void_near_n\":" << n.dark_face_void_near_n
      << ",\"dark_face_bx\":" << n.dark_face_bx
      << ",\"dark_face_by\":" << n.dark_face_by
      << ",\"dark_face_bz\":" << n.dark_face_bz
      << ",\"dark_face_cx\":" << n.dark_face_cx
      << ",\"dark_face_cy\":" << n.dark_face_cy
      << ",\"dark_face_cz\":" << n.dark_face_cz
      << ",\"dark_face_block_id\":" << n.dark_face_block_id
      << ",\"dark_face_index\":" << n.dark_face_index
      << ",\"dark_face_dist\":" << n.dark_face_dist
      << ",\"gpu_mesh_vbo_dispatch\":" << n.gpu_mesh_vbo_dispatch
      // Preserve the perf_jsonl.v2 keys. Provisional sky seeds only run on CPU.
      << ",\"gpu_light_seed_apply\":0"
      << ",\"cpu_light_seed_apply\":" << n.cpu_light_seed_apply
      << ",\"gpu_mask_readback\":" << n.gpu_mask_readback
      << ",\"gpu_transparent_sort_readback\":"
      << n.gpu_transparent_sort_readback
      << ",\"gpu_cull_stats_readback\":" << n.gpu_cull_stats_readback
      << ",\"cull_stats_sync_read_n\":" << n.cull_stats_sync_read_n
      << ",\"frame_deadline_remaining_ms\":" << n.frame_deadline_remaining_ms
      << ",\"publication_progress_unit_n\":" << n.publication_progress_unit_n
      << ",\"publication_overload_retain_n\":"
      << n.publication_overload_retain_n
      << ",\"publication_incomplete_material_n\":"
      << n.publication_incomplete_material_n
      << ",\"publication_oom_retain_n\":" << n.publication_oom_retain_n
      << ",\"pubver_changed_without_fresh_n\":"
      << n.pubver_changed_without_fresh_n
      << ",\"pass_mesh_rev_lag_max\":" << n.pass_mesh_rev_lag_max
      << ",\"pass_packed_without_mdi_resident_n\":"
      << n.pass_packed_without_mdi_resident_n
      << ",\"pass_mdi_stale_gpu_resident_n\":"
      << n.pass_mdi_stale_gpu_resident_n
      << ",\"pass_dual_backend_same_coord_n\":"
      << n.pass_dual_backend_same_coord_n
      << ",\"publication_material_block_id_flip_n\":"
      << n.publication_material_block_id_flip_n
      << ",\"gpu_blocklight_flood\":" << n.gpu_blocklight_flood
      << ",\"gpu_fluid_readback\":" << n.gpu_fluid_readback
      << ",\"gpu_light_readback\":0"
      << ",\"gpu_opaque_emit_gpu\":" << n.gpu_opaque_emit_gpu
      << ",\"gpu_transparent_sort_gpu\":" << n.gpu_transparent_sort_gpu
      << ",\"gpu_fallback\":" << n.gpu_fallback
      << ",\"gpu_fluid_scan_on\":" << n.gpu_fluid_scan_on
      << ",\"backend_mesher\":\"" << n.backend_mesher << "\""
      << ",\"backend_store\":\"" << n.backend_store << "\""
      << ",\"backend_cull\":\"" << n.backend_cull << "\""
      << ",\"backend_fluid\":\"" << n.backend_fluid << "\""
      << ",\"backend_lighting_mode\":\"" << n.backend_lighting_mode << "\""
      << ",\"caps_has_compute\":" << n.caps_has_compute
      << ",\"caps_has_ssbo\":" << n.caps_has_ssbo
      << ",\"caps_probe_completed\":" << n.caps_probe_completed
      << ",\"android_gpu_user_pref\":" << n.android_gpu_user_pref
      << ",\"android_gpu_effective\":" << n.android_gpu_effective
      << ",\"android_gpu_deny_reason\":\"" << n.android_gpu_deny_reason << "\""
      << ",\"gl_version\":\"" << n.gl_version << "\""
      << ",\"gl_renderer\":\"" << n.gl_renderer << "\""
      << ",\"memory_pressure\":" << n.memory_pressure
      << ",\"keep_margin_eff\":" << n.keep_margin_eff
      << ",\"buffer_expand_events\":" << n.buffer_expand_events
      << ",\"black_sticky\":" << n.focus_sticky_remesh
      << ",\"visible_black_focus_n\":" << n.visible_black_focus_n
      << ",\"visible_black_no_ticket_n\":" << n.visible_black_no_ticket_n
      << ",\"visible_black_progress_n\":" << n.visible_black_progress_n
      << ",\"visible_black_stalled_n\":" << n.visible_black_stalled_n
      << ",\"visible_black_stale_lit_n\":" << n.visible_black_stale_lit_n
      << ",\"visible_black_fully_dark_repair_n\":"
      << n.visible_black_fully_dark_repair_n
      << ",\"visible_black_fully_dark_no_ticket_n\":"
      << n.visible_black_fully_dark_no_ticket_n
      << ",\"visible_black_fully_dark_stalled_n\":"
      << n.visible_black_fully_dark_stalled_n
      << ",\"visible_black_legal_dark_n\":" << n.visible_black_legal_dark_n
      << ",\"visible_black_census_mismatch\":"
      << n.visible_black_census_mismatch
      << ",\"draw_oracle_missing_resident_n\":"
      << n.draw_oracle_missing_resident_n
      << ",\"draw_oracle_missing_command_n\":"
      << n.draw_oracle_missing_command_n
      << ",\"draw_oracle_false_neg_cull_n\":" << n.draw_oracle_false_neg_cull_n
      << ",\"draw_oracle_stale_vertex_light_n\":"
      << n.draw_oracle_stale_vertex_light_n
      << ",\"stale_vl_rev_n\":" << n.stale_vl_rev_n
      << ",\"fully_dark_census_n\":" << n.fully_dark_census_n
      << ",\"draw_oracle_legal_dark_n\":" << n.draw_oracle_legal_dark_n
      << ",\"draw_oracle_correct_lit_proxy_n\":"
      << n.draw_oracle_correct_lit_proxy_n
      << ",\"draw_oracle_fully_dark_debt_n\":"
      << n.draw_oracle_fully_dark_debt_n
      << ",\"draw_oracle_fault_n\":" << n.draw_oracle_fault_n
      << ",\"oldest_missing_resident_age_frames\":"
      << n.oldest_missing_resident_age_frames
      << ",\"oldest_stale_vertex_light_age_frames\":"
      << n.oldest_stale_vertex_light_age_frames
      << ",\"debt_age_grew_with_schedule_n\":"
      << n.debt_age_grew_with_schedule_n << ",\"pending_cols\":\""
      << n.pending_cols << "\""
      << ",\"max_wall_ms\":" << n.max_wall_ms
      << ",\"max_stream_ms\":" << n.max_stream_ms
      << ",\"max_update_streaming_ms\":" << n.max_update_streaming_ms
      << ",\"max_update_streaming_pre_core_ms\":"
      << n.max_update_streaming_pre_core_ms
      << ",\"max_update_streaming_post_core_ms\":"
      << n.max_update_streaming_post_core_ms
      << ",\"max_altitude_surface_query_ms\":"
      << n.max_altitude_surface_query_ms
      << ",\"max_mesh_emerge_ms\":" << n.max_mesh_emerge_ms
      << ",\"max_phys_ms\":" << n.max_phys_ms
      << ",\"max_dirty\":" << n.max_dirty
      << ",\"max_ring_blocked\":" << n.max_ring_blocked
      << ",\"max_pending_light\":" << n.max_pending_light
      << ",\"frames\":" << n.frames << ",\"spikes\":" << n.spikes << "}\n";
}

} // namespace

void WritePerfSchemaHeader(std::ostream &out)
{
  // A21 P0.2: versioned schema — frame timings vs period aggregates are
  // distinct kinds. Do not compute P99 from period means.
  out << "{\"kind\":\"schema\",\"schema\":\"perf_jsonl.v2\","
         "\"aggregation\":{\"period\":\"mean_over_interval\","
         "\"spike\":\"single_frame\",\"blink\":\"event\","
         "\"shutdown\":\"session_avg\",\"job_trace\":\"ring_span\"},"
         "\"units\":{\"*_ms\":\"milliseconds\",\"*_n\":\"count\","
         "\"camera_move_*_xz\":\"blocks per rendered update\","
         "\"census\":\"point_in_time\"},"
         "\"note\":\"period.wall_ms is interval mean; use spike/frame "
         "for per-frame percentiles\"}\n";
}

void WritePerfFrameJsonl(std::ostream &out, const FrameNumbers &n,
                         const char *kind, bool warm_stamp)
{
  WriteFrameTimingAndRenderJson(out, n, kind, warm_stamp);
  WriteStreamingAndEmergeJson(out, n);
  WriteColumnEmergeAndFocusJson(out, n);
  WriteWitnessAndPipelineJson(out, n);
  WriteRelightAndQueueJson(out, n);
  WriteGpuAndSummaryJson(out, n);
}

void WritePerfFrameJsonl(PerfSession &s, const FrameNumbers &n,
                         const char *kind, bool flush)
{
  if (!s.Jsonl.is_open())
  {
    return;
  }
  // A37 H0: warm protocol stamp so AF adequacy cache_mode can be warm honestly.
  const bool warm_stamp = (std::strcmp(kind, "period") == 0) && []()
  {
    if (const char *env = std::getenv("CUBA_FLIGHT_WARM"))
    {
      return env[0] == '1' || env[0] == 't' || env[0] == 'T';
    }
    return false;
  }();
  WritePerfFrameJsonl(s.Jsonl, n, kind, warm_stamp);
  if (flush)
  {
    s.Jsonl.flush();
  }
}

void WriteGpuDrawStateJson(std::ostream &out, const VisualBlackTraceRecord &r)
{
  if (!r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid)
  {
    out << ",\"renderer_pixel_voxel_mesh_ray_gpu_draw_state\":null";
    return;
  }
  out << ",\"renderer_pixel_voxel_mesh_ray_gpu_draw_state\":{"
      << "\"matched\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match)
      << ",\"submitted\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted)
      << ",\"path\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path)
      << ",\"depth_test\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test)
      << ",\"depth_write\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write)
      << ",\"depth_func\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func
      << ",\"cull\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull)
      << ",\"cull_mode\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode
      << ",\"front_face\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face
      << ",\"scissor\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor)
      << ",\"stencil\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil)
      << ",\"stencil_func\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func
      << ",\"stencil_ref\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref
      << ",\"stencil_value_mask\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask
      << ",\"stencil_write_mask\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask
      << ",\"rasterizer_discard\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard)
      << ",\"polygon_offset\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset)
      << ",\"polygon_offset_factor\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor
      << ",\"polygon_offset_units\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units
      << ",\"blend\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend)
      << ",\"color_mask\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask)
      << ",\"depth_range\":["
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far
      << "],\"viewport\":["
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[0] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[1] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[2] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[3]
      << "],\"scissor_box\":["
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[0] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[1] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[2] << ','
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[3]
      << "],\"framebuffer\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer
      << ",\"program\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program
      << ",\"vao\":" << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao
      << ",\"array_buffer\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer
      << ",\"element_buffer\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer
      << ",\"texture_2d\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d
      << ",\"active_texture\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture
      << ",\"alpha_cutout\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout)
      << ",\"opaque_depth_guard\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard)
      << ",\"greedy_mode\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode
      << ",\"anim_frame\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame
      << ",\"anim_frame_count\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count
      << ",\"vertex_layout_checked\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked)
      << ",\"vertex_layout_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match)
      << ",\"mvp_matrix_valid\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid)
      << ",\"mvp_matrix_max_delta\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta
      << ",\"texture_alpha_valid\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid)
      << ",\"texture_alpha_min\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min)
      << ",\"texture_alpha_max\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max)
      << ",\"indirect_buffer\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer
      << ",\"polygon_mode\":["
      << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front
      << ',' << r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back
      << "]}";
}

} // namespace perf_detail
} // namespace cutum
