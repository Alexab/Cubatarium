#ifndef WORLD_DIAGNOSTICS_VISUAL_BLACK_COMPACT_STORAGE_H
#define WORLD_DIAGNOSTICS_VISUAL_BLACK_COMPACT_STORAGE_H

// Internal compact ring storage representations for VisualBlackTraceRecord.
// Each trace ring stores only the typed sub-record needed for its sample_kind
// group, eliminating ~75-95% of per-slot memory overhead while unpacking
// losslessly to VisualBlackTraceRecord on readback.

#include "World/Diagnostics/JobStageTrace.h"

#include <cstring>
#include <memory>

namespace cutum
{
namespace trace_compact
{

struct CompactScreenRayRecord
{
  uint64_t frame_epoch{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  float screen_ray_x{0.0f};
  float screen_ray_y{0.0f};
  float screen_ray_origin_x{0.0f};
  float screen_ray_origin_y{0.0f};
  float screen_ray_origin_z{0.0f};
  float screen_ray_direction_x{0.0f};
  float screen_ray_direction_y{0.0f};
  float screen_ray_direction_z{-1.0f};
  float screen_ray_distance{-1.0f};
  float screen_ray_near_distance{0.0f};
  int32_t screen_ray_block_x{0};
  int32_t screen_ray_block_y{0};
  int32_t screen_ray_block_z{0};
  uint32_t screen_ray_known_air_steps{0};
  uint8_t sample_kind{0};
  uint8_t screen_ray_perspective{1};
  uint8_t screen_ray_column{0};
  uint8_t screen_ray_row{0};
  uint8_t screen_ray_state{0};
  uint8_t screen_ray_in_focus_radius{0};
  uint8_t screen_ray_in_height_band{0};
  uint8_t screen_ray_mesh_satisfying{0};
  uint8_t screen_ray_geometry_debt{0};
  uint8_t screen_ray_repairable_geometry_debt{0};
  uint8_t screen_ray_light_debt{0};
  uint8_t screen_ray_needs_refresh{0};
  uint8_t screen_ray_candidate{0};
  uint8_t screen_ray_selected{0};
};

struct CompactFirstMeshFlowRecord
{
  uint64_t frame_epoch{0};
  uint64_t attempt_id{0};
  uint64_t desired_geom_rev{0};
  double demand_attempt_age_ms{0.0};
  uint64_t mesh_dirty_queue_age_frames{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  int32_t frontier_horiz_distance_chunks{0};
  int32_t frontier_vertical_distance_chunks{0};
  uint32_t flags{0};
  uint8_t sample_kind{0};
  uint8_t active_stage{0};
  uint8_t column_emerge_stage{0};
};

struct CompactFirstMeshFrontierRecord
{
  uint64_t frame_epoch{0};
  uint64_t world_epoch{0};
  uint64_t incarnation{0};
  uint64_t mesh_revision{0};
  uint64_t attempt_id{0};
  uint64_t desired_geom_rev{0};
  uint64_t desired_light_rev{0};
  uint64_t demand_published_geom_rev{0};
  uint64_t demand_published_light_rev{0};
  uint64_t published_geom_rev{0};
  uint64_t published_light_rev{0};
  uint64_t field_light_rev{0};
  uint64_t mesh_dirty_queue_age_frames{0};
  double frontier_snapshot_ms{0.0};
  double frontier_snapshot_budget_ms{0.0};
  double frontier_tick_elapsed_ms{0.0};
  double frontier_tick_budget_ms{0.0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  int32_t non_air_blocks{0};
  int32_t mesh_dirty_queue_index{-1};
  int32_t mesh_dirty_queue_size{0};
  uint32_t mesh_work_owner_flags{0};
  int32_t frontier_scan_limit{0};
  int32_t frontier_focus_radius_chunks{0};
  int32_t frontier_horiz_distance_chunks{0};
  int32_t frontier_vertical_distance_chunks{0};
  int32_t frontier_max_schedule{0};
  int32_t frontier_first_mesh_cap_base{0};
  int32_t frontier_first_mesh_cap{0};
  int32_t frontier_pre_first_mesh_limit{0};
  int32_t frontier_scheduled_this_tick{0};
  int32_t frontier_pipeline_inflight{0};
  int32_t frontier_pipeline_cap{0};
  int32_t frontier_soft_defer{0};
  int32_t frontier_snapshot_credits_left{0};
  int32_t frontier_first_mesh_capture_reserve_left{0};
  int32_t frontier_capture_credits_initial{0};
  int32_t frontier_snapshot_time_defers{0};
  int32_t frontier_snapshot_refresh_defers{0};
  int32_t frontier_snapshot_pipeline_bytes_defers{0};
  int32_t frontier_snapshot_missing_band_defers{0};
  int32_t frontier_snapshot_dependency_defers{0};
  int32_t frontier_snapshot_publication_defers{0};
  int32_t frontier_snapshot_store_commit_defers{0};
  uint32_t flags{0};
  uint8_t sample_kind{0};
  uint8_t cause{0};
  uint8_t active_stage{0};
  uint8_t mesh_snapshot_defer_reason{0};
  uint8_t mesh_enqueue_reject_reason{0};
  uint8_t camera_band_peak_kind{0};
  uint8_t camera_band_peak_schedule_phase{0};
  uint8_t renderer_target_resident{0};
  uint8_t mesh_dirty_queue_kind{0};
};

struct CompactFluidDrawWitnessRecord
{
  uint64_t frame_epoch{0};
  uint64_t renderer_fluid_draw_witness_vbo_bytes{0};
  uint64_t renderer_fluid_draw_witness_ebo_bytes{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t camera_x{0};
  int32_t camera_y{0};
  int32_t camera_z{0};
  uint32_t renderer_fluid_draw_witness_block_id{0};
  uint32_t renderer_fluid_draw_witness_pool_vbo{0};
  uint32_t renderer_fluid_draw_witness_pool_ebo{0};
  uint32_t renderer_fluid_draw_witness_pool_live_vbo{0};
  uint32_t renderer_fluid_draw_witness_pool_live_ebo{0};
  uint32_t renderer_fluid_draw_witness_vbo{0};
  uint32_t renderer_fluid_draw_witness_ebo{0};
  uint32_t renderer_fluid_draw_witness_vao{0};
  uint32_t renderer_fluid_draw_witness_array_buffer{0};
  uint32_t renderer_fluid_draw_witness_element_buffer{0};
  uint32_t renderer_fluid_draw_witness_draw_framebuffer{0};
  int32_t renderer_fluid_draw_witness_vbo_query_error{-1};
  int32_t renderer_fluid_draw_witness_ebo_query_error{-1};
  int32_t renderer_fluid_draw_witness_vbo_bind_error{-1};
  int32_t renderer_fluid_draw_witness_ebo_bind_error{-1};
  int32_t renderer_fluid_draw_witness_gl_error_after_submit{-1};
  int32_t renderer_fluid_draw_witness_stencil_func{-1};
  int32_t renderer_fluid_draw_witness_stencil_ref{-1};
  int32_t renderer_fluid_draw_witness_stencil_value_mask{-1};
  int32_t renderer_fluid_draw_witness_stencil_write_mask{-1};
  int32_t renderer_fluid_draw_witness_stencil_fail{-1};
  int32_t renderer_fluid_draw_witness_stencil_depth_fail{-1};
  int32_t renderer_fluid_draw_witness_stencil_depth_pass{-1};
  int32_t renderer_fluid_draw_witness_depth_func{-1};
  uint8_t sample_kind{0};
  uint8_t renderer_fluid_draw_witness_valid{0};
  uint8_t renderer_fluid_draw_witness_pass{255};
  uint8_t renderer_fluid_draw_witness_pass_ordinal{255};
  uint8_t renderer_fluid_draw_witness_submit_path{0};
  uint8_t renderer_fluid_draw_witness_use_mdi{0};
  uint8_t renderer_fluid_draw_witness_pooled{0};
  uint8_t renderer_fluid_draw_witness_vbo_is_buffer{0};
  uint8_t renderer_fluid_draw_witness_ebo_is_buffer{0};
  uint8_t renderer_fluid_draw_witness_stencil_test{0};
  uint8_t renderer_fluid_draw_witness_depth_test{0};
  uint8_t renderer_fluid_draw_witness_depth_write{0};
  uint8_t renderer_fluid_draw_witness_color_write_mask{0};
};

struct CompactGpuDrawStateRecord
{
  uint64_t frame_epoch{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t camera_x{0};
  int32_t camera_y{0};
  int32_t camera_z{0};
  int32_t renderer_pixel_voxel_hit_x{0};
  int32_t renderer_pixel_voxel_hit_y{0};
  int32_t renderer_pixel_voxel_hit_z{0};
  int32_t renderer_pixel_voxel_hit_block_id{-1};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_batch_index{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_slot{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[4]{};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[4]{};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_program{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture{0};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta{-1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far{1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units{0.0f};
  uint8_t sample_kind{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_path{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard{0};
};

struct PixelProbeRareExtras
{
  BoundFieldPixelEvidence renderer_pixel_opaque_bound_field{};
  uint64_t renderer_pixel_fluid_gpu_vbo_byte_offset{0};
  uint64_t renderer_pixel_fluid_gpu_ebo_byte_offset{0};
  uint64_t renderer_pixel_fluid_gpu_vbo_buffer_bytes{0};
  uint64_t renderer_pixel_fluid_gpu_ebo_buffer_bytes{0};
  int64_t renderer_pixel_fluid_index_payload_source_value{-1};
  int64_t renderer_pixel_fluid_index_payload_gpu_value{-1};
  uint64_t renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset{0};
  uint64_t renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset{0};
  uint64_t renderer_pixel_opaque_demand_desired_geom_rev{0};
  uint64_t renderer_pixel_opaque_demand_published_geom_rev{0};
  uint64_t renderer_pixel_opaque_demand_desired_light_rev{0};
  uint64_t renderer_pixel_opaque_demand_published_light_rev{0};
  uint64_t renderer_pixel_opaque_demand_settled_light_rev{0};
  double renderer_pixel_opaque_demand_attempt_age_ms{0.0};
  double renderer_pixel_opaque_demand_progress_age_ms{0.0};
  uint32_t renderer_mdi_index_count{0};
  uint32_t renderer_mdi_visible_index_count{0};
  uint32_t renderer_mdi_command_instance_count{0};
  uint32_t renderer_mdi_command_first_index{0};
  int32_t renderer_mdi_command_base_vertex{0};
  float renderer_pixel_fluid_triangle_distance{-1.0f};
  int32_t renderer_pixel_fluid_face_index{-1};
  int32_t renderer_pixel_fluid_block_id{-1};
  float renderer_pixel_fluid_sky_light{-1.0f};
  float renderer_pixel_fluid_block_light{-1.0f};
  int renderer_pixel_fluid_face_neighbor_block{-1};
  int renderer_pixel_fluid_face_fluid_packed{-1};
  uint32_t renderer_pixel_fluid_raw_ref_count{0};
  uint32_t renderer_pixel_fluid_ready_ref_count{0};
  int32_t renderer_pixel_fluid_source_batch_index{-1};
  int32_t renderer_pixel_fluid_gpu_batch_index{-1};
  int32_t renderer_pixel_fluid_gpu_batch_vector_index{-1};
  int32_t renderer_pixel_fluid_vertex_payload_first_mismatch_byte{-1};
  int32_t renderer_pixel_fluid_index_payload_first_mismatch{-1};
  uint32_t renderer_pixel_fluid_source_vertex_count{0};
  uint32_t renderer_pixel_fluid_source_index_count{0};
  uint32_t renderer_pixel_fluid_gpu_vertex_count{0};
  uint32_t renderer_pixel_fluid_gpu_index_count{0};
  uint32_t renderer_pixel_fluid_gpu_index_count_gl{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_batch_index{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_slot{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index_offset{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index0{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index1{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index2{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index0{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index1{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index2{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_count{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_instances{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_first_index{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex{0};
  float renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta{-1.0f};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport[4]{};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box[4]{};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_program{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture{0};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta{-1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far{1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units{0.0f};
  uint32_t renderer_pixel_voxel_chunk_packed_drawn_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_packed_drawn_index_count{0};
  uint16_t renderer_mdi_command_count{0};
  uint16_t renderer_mdi_visible_command_count{0};
  uint16_t renderer_mdi_first_block_id{0xffffu};
  uint16_t renderer_pixel_voxel_chunk_packed_opaque_range_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_texture_ready_range_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_draw_call_count{0};
  uint8_t renderer_mdi_resident_pass_flags{0};
  uint8_t renderer_mdi_visible_pass_flags{0};
  uint8_t renderer_mdi_payload_flags{0};
  uint8_t renderer_mdi_command_flags{0};
  uint8_t renderer_pixel_fluid_triangle_match{0};
  uint8_t renderer_pixel_fluid_chunk_render_ready{0};
  uint8_t renderer_pixel_ready_fluid_triangle_match{0};
  uint8_t renderer_pixel_fluid_mdi_probe_checked{0};
  uint8_t renderer_pixel_fluid_payload_check_attempted{0};
  uint8_t renderer_pixel_fluid_vertex_count_matches{0};
  uint8_t renderer_pixel_fluid_index_count_matches{0};
  uint8_t renderer_pixel_fluid_vertex_payload_matches{0};
  uint8_t renderer_pixel_fluid_index_payload_matches{0};
  uint8_t renderer_pixel_fluid_vertex_payload_readback_valid{0};
  uint8_t renderer_pixel_fluid_index_payload_readback_valid{0};
  uint8_t renderer_pixel_fluid_gpu_compact_active{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_witness_attempted{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_batch_found{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_compact_active{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_command_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_command_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_indices_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_indices_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_vertices_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_vertices_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_path{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard{0};
  uint8_t renderer_pixel_voxel_chunk_packed_draw_selected{0};
  uint8_t renderer_pixel_voxel_chunk_packed_draw_path_ready{0};
  uint8_t renderer_pixel_voxel_chunk_packed_slot_present{0};
  uint8_t renderer_pixel_voxel_chunk_packed_slice_ready{0};
  uint8_t renderer_pixel_opaque_demand_present{0};
  uint8_t renderer_pixel_opaque_demand_has_active_attempt{0};
  uint8_t renderer_pixel_opaque_demand_has_settled_light{0};
  uint8_t renderer_pixel_opaque_demand_active_stage{0};
};

struct CompactPixelProbeRecord
{
  uint64_t frame_epoch{0};
  uint64_t world_epoch{0};
  uint64_t incarnation{0};
  double demand_attempt_age_ms{0.0};
  double demand_progress_age_ms{0.0};
  uint64_t renderer_pixel_probe_id{0};
  double renderer_pixel_sample_time_ms{0.0};
  double renderer_pixel_sample_steady_ms{0.0};
  uint64_t renderer_pixel_probe_event_frame_epoch{0};
  uint64_t renderer_pixel_voxel_chunk_settled_light_rev{0};
  uint64_t renderer_pixel_voxel_chunk_field_light_rev{0};
  uint64_t renderer_pixel_voxel_chunk_mesh_revision{0};
  uint64_t renderer_pixel_voxel_chunk_published_geom_rev{0};
  uint64_t renderer_pixel_voxel_chunk_published_light_rev{0};
  uint64_t renderer_pixel_voxel_chunk_dirty_queue_age_frames{0};
  uint64_t renderer_pixel_voxel_chunk_demand_desired_geom_rev{0};
  uint64_t renderer_pixel_voxel_chunk_demand_desired_light_rev{0};
  uint64_t renderer_pixel_opaque_world_epoch{0};
  uint64_t renderer_pixel_opaque_incarnation{0};
  uint64_t renderer_pixel_opaque_chunk_content_revision{0};
  uint64_t renderer_pixel_opaque_mesh_revision{0};
  uint64_t renderer_pixel_opaque_published_geom_rev{0};
  uint64_t renderer_pixel_opaque_published_light_rev{0};
  uint64_t renderer_pixel_opaque_field_light_rev{0};
  uint64_t renderer_pixel_opaque_field_incarnation{0};
  uint64_t renderer_pixel_opaque_meshed_light_rev{0};
  uint64_t mesh_dirty_queue_age_frames{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  int32_t camera_x{0};
  int32_t camera_y{0};
  int32_t camera_z{0};
  uint32_t renderer_gate_flags{0};
  uint32_t renderer_gpu_slot_quad_count{0};
  uint32_t renderer_source_top_face_quads{0};
  int renderer_pixel_fog_submerged{-1};
  int renderer_pixel_fog_sy_valid{-1};
  float renderer_pixel_fog_sy{-1.0f};
  int renderer_pixel_fog_fragment_below{-1};
  float renderer_pixel_fog_factor{-1.0f};
  int32_t renderer_pixel_x{0};
  int32_t renderer_pixel_y{0};
  uint32_t renderer_pixel_rgba{0};
  uint32_t renderer_pixel_pretransparent_rgba{0};
  float renderer_pixel_pretransparent_depth{1.0f};
  float renderer_pixel_shader_min_ambient{0.12f};
  float renderer_pixel_shader_day_factor{1.0f};
  float renderer_pixel_shader_night_factor{0.0f};
  float renderer_pixel_shader_sky_scale{1.0f};
  float renderer_pixel_shader_precipitation{0.0f};
  float renderer_pixel_shader_wetness{0.0f};
  float renderer_pixel_shader_light_debug_mode{0.0f};
  float renderer_pixel_camera_pos_x{0.0f};
  float renderer_pixel_camera_pos_y{0.0f};
  float renderer_pixel_camera_pos_z{0.0f};
  float renderer_pixel_ray_origin_x{0.0f};
  float renderer_pixel_ray_origin_y{0.0f};
  float renderer_pixel_ray_origin_z{0.0f};
  float renderer_pixel_ray_direction_x{0.0f};
  float renderer_pixel_ray_direction_y{0.0f};
  float renderer_pixel_ray_direction_z{-1.0f};
  float renderer_pixel_fog_start{0.0f};
  float renderer_pixel_fog_end{1000.0f};
  float renderer_pixel_fog_min_blend{0.0f};
  float renderer_pixel_fog_density{1.0f};
  float renderer_pixel_fog_env_multiplier{1.0f};
  float renderer_pixel_fog_color_r{0.05f};
  float renderer_pixel_fog_color_g{0.15f};
  float renderer_pixel_fog_color_b{0.35f};
  float renderer_pixel_fog_target_color_r{0.05f};
  float renderer_pixel_fog_target_color_g{0.15f};
  float renderer_pixel_fog_target_color_b{0.35f};
  float renderer_pixel_underwater_fog_start{0.0f};
  float renderer_pixel_underwater_fog_end{9.0f};
  float renderer_pixel_underwater_fog_min_blend{0.5f};
  float renderer_pixel_surface_x{0.0f};
  float renderer_pixel_surface_y{0.0f};
  float renderer_pixel_surface_z{0.0f};
  float renderer_pixel_opaque_surface_x{0.0f};
  float renderer_pixel_opaque_surface_y{0.0f};
  float renderer_pixel_opaque_surface_z{0.0f};
  uint32_t renderer_pixel_voxel_known_air_steps{0};
  int32_t renderer_pixel_voxel_unloaded_x{0};
  int32_t renderer_pixel_voxel_unloaded_y{0};
  int32_t renderer_pixel_voxel_unloaded_z{0};
  int32_t renderer_pixel_voxel_unloaded_chunk_x{0};
  int32_t renderer_pixel_voxel_unloaded_chunk_y{0};
  int32_t renderer_pixel_voxel_unloaded_chunk_z{0};
  float renderer_pixel_voxel_unloaded_distance{-1.0f};
  int32_t renderer_pixel_voxel_hit_x{0};
  int32_t renderer_pixel_voxel_hit_y{0};
  int32_t renderer_pixel_voxel_hit_z{0};
  int32_t renderer_pixel_voxel_hit_block_id{-1};
  int32_t renderer_pixel_voxel_previous_block_id{-1};
  float renderer_pixel_voxel_hit_distance{-1.0f};
  float renderer_pixel_voxel_face_source_distance{-1.0f};
  float renderer_pixel_voxel_mesh_ray_distance{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_depth{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_depth_delta{-1.0f};
  float renderer_pixel_voxel_mesh_ray_origin_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_origin_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_direction_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_direction_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_edge_margin{-1.0f};
  uint32_t renderer_pixel_voxel_face_gpu_index_count{0};
  uint32_t renderer_pixel_voxel_face_gpu_instances{0};
  uint32_t renderer_pixel_voxel_face_texture_id{0};
  float renderer_pixel_opaque_hit_distance{-1.0f};
  int32_t renderer_pixel_voxel_chunk_x{0};
  int32_t renderer_pixel_voxel_chunk_y{0};
  int32_t renderer_pixel_voxel_chunk_z{0};
  uint32_t renderer_pixel_voxel_chunk_nonair{0};
  uint32_t renderer_pixel_voxel_chunk_mdi_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_mdi_visible_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_gpu_slot_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_source_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_work_owner_flags{0};
  int32_t renderer_pixel_opaque_chunk_x{0};
  int32_t renderer_pixel_opaque_chunk_y{0};
  int32_t renderer_pixel_opaque_chunk_z{0};
  uint32_t renderer_pixel_opaque_chunk_nonair{0};
  uint32_t renderer_pixel_opaque_source_index_count{0};
  uint32_t renderer_pixel_opaque_packed_light_quad_count{0};
  int32_t renderer_pixel_opaque_vertex_light_block_id{-1};
  int32_t renderer_pixel_opaque_vertex_light_face_index{-1};
  float renderer_pixel_opaque_vertex_light_distance{-1.0f};
  float renderer_pixel_opaque_vertex_sky_light{0.0f};
  float renderer_pixel_opaque_vertex_block_light{0.0f};
  float renderer_pixel_opaque_vertex_light_preview{0.0f};
  uint32_t renderer_pixel_opaque_mdi_index_count{0};
  uint32_t renderer_pixel_opaque_mdi_visible_index_count{0};
  int32_t relight_queue_index{-1};
  int32_t relight_queue_size{0};
  int32_t mesh_dirty_queue_index{-1};
  int32_t mesh_dirty_queue_size{0};
  uint32_t mesh_work_owner_flags{0};
  uint32_t relight_owner_flags{0};
  uint16_t renderer_pixel_voxel_chunk_mdi_command_count{0};
  uint16_t renderer_pixel_voxel_chunk_mdi_visible_command_count{0};
  uint16_t renderer_pixel_primary_depth_steps{65535};
  uint8_t sample_kind{0};
  uint8_t renderer_gpu_resident_marker{0};
  uint8_t renderer_texture_ready{0};
  uint8_t renderer_pixel_stencil_index{255};
  uint8_t renderer_pixel_fog_state_valid{0};
  uint8_t renderer_pixel_fog_enabled{0};
  uint8_t renderer_pixel_air_fog_enabled{0};
  uint8_t renderer_pixel_fog_horizontal{0};
  uint8_t renderer_pixel_underwater_fog_enabled{0};
  uint8_t renderer_pixel_underwater_fog_submerged{0};
  uint8_t renderer_pixel_probe_trigger_flags{0};
  uint8_t renderer_pixel_marker_visible{0};
  uint8_t renderer_pixel_surface_valid{0};
  uint8_t renderer_pixel_opaque_surface_valid{0};
  uint8_t renderer_pixel_voxel_ray_state{0};
  uint8_t renderer_pixel_voxel_ray_gap{0};
  uint8_t renderer_pixel_voxel_entry_face{0xffu};
  uint8_t renderer_pixel_voxel_face_source_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_intersects{0};
  uint8_t renderer_pixel_voxel_mesh_ray_interior{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gap{0};
  uint8_t renderer_pixel_voxel_mesh_ray_projected_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_projected_depth_would_pass{0};
  uint8_t renderer_pixel_voxel_face_batch_ref{0};
  uint8_t renderer_pixel_voxel_face_gpu_command{0};
  uint8_t renderer_pixel_voxel_face_gpu_pooled{0};
  uint8_t renderer_pixel_voxel_face_texture_ready{0};
  uint8_t renderer_pixel_voxel_chunk_pending_light{0};
  uint8_t renderer_pixel_voxel_chunk_relight_queue_kind{0};
  uint8_t renderer_pixel_voxel_chunk_flow_ticket_flags{0};
  uint8_t renderer_pixel_voxel_chunk_has_settled_light{0};
  uint8_t renderer_pixel_voxel_chunk_render_flags{0};
  uint8_t renderer_pixel_voxel_chunk_ref_flags{0};
  uint8_t renderer_pixel_voxel_chunk_dirty_queue_kind{0};
  uint8_t renderer_pixel_voxel_chunk_demand_has_active_attempt{0};
  uint8_t renderer_pixel_voxel_chunk_demand_active_stage{0};
  uint8_t renderer_pixel_opaque_light_source_kind{0};
  uint8_t renderer_pixel_primary_stages{0};
  uint8_t renderer_pixel_opaque_source_candidate_chunks{0};
  uint8_t renderer_pixel_opaque_source_neighbor_matches{0};
  uint8_t renderer_pixel_opaque_source_neighbor_recovered{0};
  uint8_t renderer_pixel_opaque_packed_light_payload_valid{0};
  uint8_t renderer_pixel_opaque_vertex_light_valid{0};
  uint8_t renderer_pixel_opaque_preview_shader_override{0};
  uint8_t renderer_pixel_opaque_live_face_light_valid{0};
  uint8_t renderer_pixel_opaque_live_face_light_packed{0};
  uint8_t renderer_pixel_opaque_live_face_light_source{2};
  uint8_t renderer_pixel_opaque_ref_flags{0};
  uint8_t renderer_pixel_opaque_drawable{0};
  uint8_t renderer_pixel_opaque_draw_ready{0};
  uint8_t renderer_pixel_opaque_live_gpu{0};
  uint8_t renderer_pixel_opaque_mdi_resident_pass_flags{0};
  uint8_t renderer_pixel_opaque_mdi_visible_pass_flags{0};
  uint8_t renderer_pixel_opaque_stale_light_remesh_pending{0};
  uint8_t relight_queue_kind{0};
  uint8_t mesh_dirty_queue_kind{0};
  uint8_t column_flow_ticket_flags{0};
  uint8_t column_emerge_stage{0};
  std::unique_ptr<PixelProbeRareExtras> RareExtras;
};

struct CompactVisualSliceRecord
{
  uint64_t frame_epoch{0};
  uint64_t world_epoch{0};
  uint64_t incarnation{0};
  uint64_t demand_incarnation{0};
  uint64_t chunk_content_revision{0};
  uint64_t mesh_revision{0};
  uint64_t attempt_id{0};
  uint64_t desired_geom_rev{0};
  uint64_t desired_light_rev{0};
  uint64_t desired_coverage_gen{0};
  uint64_t demand_published_geom_rev{0};
  uint64_t demand_published_light_rev{0};
  uint64_t demand_published_coverage_gen{0};
  uint64_t settled_light_rev{0};
  double demand_attempt_age_ms{0.0};
  double demand_progress_age_ms{0.0};
  uint64_t published_geom_rev{0};
  uint64_t published_light_rev{0};
  uint64_t meshed_light_rev{0};
  uint64_t field_light_rev{0};
  uint64_t stale_source_incarnation{0};
  uint64_t stale_source_light_rev{0};
  uint64_t face_waiting_peer_gen[6]{};
  uint64_t face_peer_effective_gen[6]{};
  uint64_t face_peer_published_geom_rev[6]{};
  uint64_t face_peer_demand_published_geom_rev[6]{};
  uint64_t face_peer_published_coverage_gen[6]{};
  uint64_t face_peer_desired_coverage_gen[6]{};
  uint64_t face_peer_incarnation[6]{};
  uint64_t mesh_dirty_queue_age_frames{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  int32_t camera_x{0};
  int32_t camera_y{0};
  int32_t camera_z{0};
  int32_t non_air_blocks{0};
  uint32_t focus_mesh_cpu_vertex_count{0};
  uint32_t focus_mesh_gpu_quad_count{0};
  int32_t stale_sample_x{0};
  int32_t stale_sample_y{0};
  int32_t stale_sample_z{0};
  int32_t stale_source_cx{0};
  int32_t stale_source_cy{0};
  int32_t stale_source_cz{0};
  uint32_t renderer_cpu_index_count{0};
  uint32_t renderer_gpu_quad_count{0};
  int32_t renderer_projected_screen_min_x{0};
  int32_t renderer_projected_screen_min_y{0};
  int32_t renderer_projected_screen_max_x{0};
  int32_t renderer_projected_screen_max_y{0};
  int32_t renderer_viewport_width{0};
  int32_t renderer_viewport_height{0};
  uint32_t renderer_gate_flags{0};
  uint32_t renderer_mdi_index_count{0};
  uint32_t renderer_mdi_visible_index_count{0};
  uint32_t renderer_gpu_slot_quad_count{0};
  uint32_t renderer_source_vertex_count{0};
  uint32_t renderer_source_index_count{0};
  uint32_t renderer_source_top_face_quads{0};
  uint32_t renderer_source_light_preview_vertices{0};
  uint32_t renderer_mdi_command_instance_count{0};
  uint32_t renderer_mdi_command_first_index{0};
  int32_t renderer_mdi_command_base_vertex{0};
  float renderer_source_sky_light_min{0.0f};
  float renderer_source_sky_light_max{0.0f};
  float renderer_source_block_light_min{0.0f};
  float renderer_source_block_light_max{0.0f};
  int32_t relight_queue_index{-1};
  int32_t relight_queue_size{0};
  int32_t mesh_dirty_queue_index{-1};
  int32_t mesh_dirty_queue_size{0};
  uint32_t mesh_work_owner_flags{0};
  uint32_t relight_owner_flags{0};
  int32_t relight_band_min_y{0};
  int32_t relight_band_max_y{-1};
  uint32_t draw_gate_scan_recent_n{0};
  uint32_t draw_gate_scan_recent_age_n{0};
  uint32_t draw_gate_scan_radius_n{0};
  uint32_t draw_gate_scan_drawable_n{0};
  uint32_t draw_gate_scan_repairable_n{0};
  uint32_t draw_gate_scan_target_n{0};
  uint32_t camera_band_solid_no_drawable_n{0};
  uint32_t camera_band_solid_unowned_n{0};
  uint32_t flags{0};
  uint16_t face_focus_boundary_non_air[6]{};
  uint16_t face_peer_boundary_non_air[6]{};
  uint16_t frustum_peak_no_drawable_slice_count{0};
  uint16_t frustum_peak_no_drawable_in_view_count{0};
  uint16_t frustum_peak_unowned_slice_count{0};
  uint16_t frustum_peak_unowned_in_view_count{0};
  uint16_t renderer_mdi_command_count{0};
  uint16_t renderer_mdi_visible_command_count{0};
  uint16_t renderer_mdi_first_block_id{0xffffu};
  uint8_t sample_kind{0};
  uint8_t focus_state{0};
  uint8_t focus_column_visual_class{0xFFu};
  uint8_t focus_column_terrain_complete{0};
  uint8_t focus_column_in_unfinished_keys{0};
  uint8_t has_settled_light{0};
  uint8_t focus_mesh_cache_entry_present{0};
  uint8_t focus_mesh_gpu_resident{0};
  uint8_t focus_mesh_boundary_overlay_mask{0};
  uint8_t cause{0};
  uint8_t active_stage{0};
  uint8_t face_debt_mask{0};
  uint8_t overlay_face_debt_mask{0};
  uint8_t peer_face_debt_mask{0};
  uint8_t stable_published_face_debt{0};
  uint8_t face_peer_loaded_mask{0};
  uint8_t face_peer_nonair_mask{0};
  uint8_t face_peer_drawable_mask{0};
  uint8_t face_peer_satisfying_mask{0};
  uint8_t mesh_snapshot_defer_reason{0};
  uint8_t mesh_enqueue_reject_reason{0};
  uint8_t draw_gate_ready{0};
  uint8_t stale_face_index{0};
  uint8_t stale_sample_light{0};
  uint8_t stale_sample_gpu_path{0};
  uint8_t stale_mesh_halo_state{0};
  uint8_t stale_mesh_cache_entry_present{0};
  uint8_t stale_mesh_halo_stamp_valid{0};
  uint8_t renderer_path{0};
  uint8_t camera_band_peak_kind{0};
  uint8_t camera_band_peak_schedule_phase{0};
  uint8_t renderer_target_resident{0};
  uint8_t renderer_exact_frustum_intersects{0};
  uint8_t renderer_projected_screen_rect_valid{0};
  uint8_t renderer_projected_corner_count{0};
  uint8_t renderer_column_reason{0};
  uint8_t renderer_column_draw_ok{0};
  uint8_t renderer_column_has_repair_ticket{0};
  uint8_t renderer_runtime_cull_visible{0};
  uint8_t renderer_mdi_resident_pass_flags{0};
  uint8_t renderer_mdi_visible_pass_flags{0};
  uint8_t renderer_gpu_resident_marker{0};
  uint8_t renderer_source_face_mask{0};
  uint8_t renderer_texture_ready{0};
  uint8_t renderer_mdi_payload_flags{0};
  uint8_t renderer_mdi_command_flags{0};
  uint8_t draw_gate_repair_mode{0};
  uint8_t relight_queue_kind{0};
  uint8_t relight_y_band_defined{0};
  uint8_t mesh_dirty_queue_kind{0};
  uint8_t column_flow_ticket_flags{0};
  uint8_t column_emerge_stage{0};
};

inline CompactScreenRayRecord PackCompactScreenRayRecord(const VisualBlackTraceRecord &src)
{
  CompactScreenRayRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.screen_ray_x = src.screen_ray_x;
  dst.screen_ray_y = src.screen_ray_y;
  dst.screen_ray_origin_x = src.screen_ray_origin_x;
  dst.screen_ray_origin_y = src.screen_ray_origin_y;
  dst.screen_ray_origin_z = src.screen_ray_origin_z;
  dst.screen_ray_direction_x = src.screen_ray_direction_x;
  dst.screen_ray_direction_y = src.screen_ray_direction_y;
  dst.screen_ray_direction_z = src.screen_ray_direction_z;
  dst.screen_ray_distance = src.screen_ray_distance;
  dst.screen_ray_near_distance = src.screen_ray_near_distance;
  dst.screen_ray_block_x = src.screen_ray_block_x;
  dst.screen_ray_block_y = src.screen_ray_block_y;
  dst.screen_ray_block_z = src.screen_ray_block_z;
  dst.screen_ray_known_air_steps = src.screen_ray_known_air_steps;
  dst.sample_kind = src.sample_kind;
  dst.screen_ray_perspective = src.screen_ray_perspective;
  dst.screen_ray_column = src.screen_ray_column;
  dst.screen_ray_row = src.screen_ray_row;
  dst.screen_ray_state = src.screen_ray_state;
  dst.screen_ray_in_focus_radius = src.screen_ray_in_focus_radius;
  dst.screen_ray_in_height_band = src.screen_ray_in_height_band;
  dst.screen_ray_mesh_satisfying = src.screen_ray_mesh_satisfying;
  dst.screen_ray_geometry_debt = src.screen_ray_geometry_debt;
  dst.screen_ray_repairable_geometry_debt = src.screen_ray_repairable_geometry_debt;
  dst.screen_ray_light_debt = src.screen_ray_light_debt;
  dst.screen_ray_needs_refresh = src.screen_ray_needs_refresh;
  dst.screen_ray_candidate = src.screen_ray_candidate;
  dst.screen_ray_selected = src.screen_ray_selected;
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactScreenRayRecord(const CompactScreenRayRecord &src)
{
  VisualBlackTraceRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.screen_ray_x = src.screen_ray_x;
  dst.screen_ray_y = src.screen_ray_y;
  dst.screen_ray_origin_x = src.screen_ray_origin_x;
  dst.screen_ray_origin_y = src.screen_ray_origin_y;
  dst.screen_ray_origin_z = src.screen_ray_origin_z;
  dst.screen_ray_direction_x = src.screen_ray_direction_x;
  dst.screen_ray_direction_y = src.screen_ray_direction_y;
  dst.screen_ray_direction_z = src.screen_ray_direction_z;
  dst.screen_ray_distance = src.screen_ray_distance;
  dst.screen_ray_near_distance = src.screen_ray_near_distance;
  dst.screen_ray_block_x = src.screen_ray_block_x;
  dst.screen_ray_block_y = src.screen_ray_block_y;
  dst.screen_ray_block_z = src.screen_ray_block_z;
  dst.screen_ray_known_air_steps = src.screen_ray_known_air_steps;
  dst.sample_kind = src.sample_kind;
  dst.screen_ray_perspective = src.screen_ray_perspective;
  dst.screen_ray_column = src.screen_ray_column;
  dst.screen_ray_row = src.screen_ray_row;
  dst.screen_ray_state = src.screen_ray_state;
  dst.screen_ray_in_focus_radius = src.screen_ray_in_focus_radius;
  dst.screen_ray_in_height_band = src.screen_ray_in_height_band;
  dst.screen_ray_mesh_satisfying = src.screen_ray_mesh_satisfying;
  dst.screen_ray_geometry_debt = src.screen_ray_geometry_debt;
  dst.screen_ray_repairable_geometry_debt = src.screen_ray_repairable_geometry_debt;
  dst.screen_ray_light_debt = src.screen_ray_light_debt;
  dst.screen_ray_needs_refresh = src.screen_ray_needs_refresh;
  dst.screen_ray_candidate = src.screen_ray_candidate;
  dst.screen_ray_selected = src.screen_ray_selected;
  return dst;
}

inline CompactFirstMeshFlowRecord PackCompactFirstMeshFlowRecord(const VisualBlackTraceRecord &src)
{
  CompactFirstMeshFlowRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.frontier_horiz_distance_chunks = src.frontier_horiz_distance_chunks;
  dst.frontier_vertical_distance_chunks = src.frontier_vertical_distance_chunks;
  dst.flags = src.flags;
  dst.sample_kind = src.sample_kind;
  dst.active_stage = src.active_stage;
  dst.column_emerge_stage = src.column_emerge_stage;
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactFirstMeshFlowRecord(const CompactFirstMeshFlowRecord &src)
{
  VisualBlackTraceRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.frontier_horiz_distance_chunks = src.frontier_horiz_distance_chunks;
  dst.frontier_vertical_distance_chunks = src.frontier_vertical_distance_chunks;
  dst.flags = src.flags;
  dst.sample_kind = src.sample_kind;
  dst.active_stage = src.active_stage;
  dst.column_emerge_stage = src.column_emerge_stage;
  return dst;
}

inline CompactFirstMeshFrontierRecord PackCompactFirstMeshFrontierRecord(const VisualBlackTraceRecord &src)
{
  CompactFirstMeshFrontierRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.mesh_revision = src.mesh_revision;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.desired_light_rev = src.desired_light_rev;
  dst.demand_published_geom_rev = src.demand_published_geom_rev;
  dst.demand_published_light_rev = src.demand_published_light_rev;
  dst.published_geom_rev = src.published_geom_rev;
  dst.published_light_rev = src.published_light_rev;
  dst.field_light_rev = src.field_light_rev;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.frontier_snapshot_ms = src.frontier_snapshot_ms;
  dst.frontier_snapshot_budget_ms = src.frontier_snapshot_budget_ms;
  dst.frontier_tick_elapsed_ms = src.frontier_tick_elapsed_ms;
  dst.frontier_tick_budget_ms = src.frontier_tick_budget_ms;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.non_air_blocks = src.non_air_blocks;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.frontier_scan_limit = src.frontier_scan_limit;
  dst.frontier_focus_radius_chunks = src.frontier_focus_radius_chunks;
  dst.frontier_horiz_distance_chunks = src.frontier_horiz_distance_chunks;
  dst.frontier_vertical_distance_chunks = src.frontier_vertical_distance_chunks;
  dst.frontier_max_schedule = src.frontier_max_schedule;
  dst.frontier_first_mesh_cap_base = src.frontier_first_mesh_cap_base;
  dst.frontier_first_mesh_cap = src.frontier_first_mesh_cap;
  dst.frontier_pre_first_mesh_limit = src.frontier_pre_first_mesh_limit;
  dst.frontier_scheduled_this_tick = src.frontier_scheduled_this_tick;
  dst.frontier_pipeline_inflight = src.frontier_pipeline_inflight;
  dst.frontier_pipeline_cap = src.frontier_pipeline_cap;
  dst.frontier_soft_defer = src.frontier_soft_defer;
  dst.frontier_snapshot_credits_left = src.frontier_snapshot_credits_left;
  dst.frontier_first_mesh_capture_reserve_left = src.frontier_first_mesh_capture_reserve_left;
  dst.frontier_capture_credits_initial = src.frontier_capture_credits_initial;
  dst.frontier_snapshot_time_defers = src.frontier_snapshot_time_defers;
  dst.frontier_snapshot_refresh_defers = src.frontier_snapshot_refresh_defers;
  dst.frontier_snapshot_pipeline_bytes_defers = src.frontier_snapshot_pipeline_bytes_defers;
  dst.frontier_snapshot_missing_band_defers = src.frontier_snapshot_missing_band_defers;
  dst.frontier_snapshot_dependency_defers = src.frontier_snapshot_dependency_defers;
  dst.frontier_snapshot_publication_defers = src.frontier_snapshot_publication_defers;
  dst.frontier_snapshot_store_commit_defers = src.frontier_snapshot_store_commit_defers;
  dst.flags = src.flags;
  dst.sample_kind = src.sample_kind;
  dst.cause = src.cause;
  dst.active_stage = src.active_stage;
  dst.mesh_snapshot_defer_reason = src.mesh_snapshot_defer_reason;
  dst.mesh_enqueue_reject_reason = src.mesh_enqueue_reject_reason;
  dst.camera_band_peak_kind = src.camera_band_peak_kind;
  dst.camera_band_peak_schedule_phase = src.camera_band_peak_schedule_phase;
  dst.renderer_target_resident = src.renderer_target_resident;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactFirstMeshFrontierRecord(const CompactFirstMeshFrontierRecord &src)
{
  VisualBlackTraceRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.mesh_revision = src.mesh_revision;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.desired_light_rev = src.desired_light_rev;
  dst.demand_published_geom_rev = src.demand_published_geom_rev;
  dst.demand_published_light_rev = src.demand_published_light_rev;
  dst.published_geom_rev = src.published_geom_rev;
  dst.published_light_rev = src.published_light_rev;
  dst.field_light_rev = src.field_light_rev;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.frontier_snapshot_ms = src.frontier_snapshot_ms;
  dst.frontier_snapshot_budget_ms = src.frontier_snapshot_budget_ms;
  dst.frontier_tick_elapsed_ms = src.frontier_tick_elapsed_ms;
  dst.frontier_tick_budget_ms = src.frontier_tick_budget_ms;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.non_air_blocks = src.non_air_blocks;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.frontier_scan_limit = src.frontier_scan_limit;
  dst.frontier_focus_radius_chunks = src.frontier_focus_radius_chunks;
  dst.frontier_horiz_distance_chunks = src.frontier_horiz_distance_chunks;
  dst.frontier_vertical_distance_chunks = src.frontier_vertical_distance_chunks;
  dst.frontier_max_schedule = src.frontier_max_schedule;
  dst.frontier_first_mesh_cap_base = src.frontier_first_mesh_cap_base;
  dst.frontier_first_mesh_cap = src.frontier_first_mesh_cap;
  dst.frontier_pre_first_mesh_limit = src.frontier_pre_first_mesh_limit;
  dst.frontier_scheduled_this_tick = src.frontier_scheduled_this_tick;
  dst.frontier_pipeline_inflight = src.frontier_pipeline_inflight;
  dst.frontier_pipeline_cap = src.frontier_pipeline_cap;
  dst.frontier_soft_defer = src.frontier_soft_defer;
  dst.frontier_snapshot_credits_left = src.frontier_snapshot_credits_left;
  dst.frontier_first_mesh_capture_reserve_left = src.frontier_first_mesh_capture_reserve_left;
  dst.frontier_capture_credits_initial = src.frontier_capture_credits_initial;
  dst.frontier_snapshot_time_defers = src.frontier_snapshot_time_defers;
  dst.frontier_snapshot_refresh_defers = src.frontier_snapshot_refresh_defers;
  dst.frontier_snapshot_pipeline_bytes_defers = src.frontier_snapshot_pipeline_bytes_defers;
  dst.frontier_snapshot_missing_band_defers = src.frontier_snapshot_missing_band_defers;
  dst.frontier_snapshot_dependency_defers = src.frontier_snapshot_dependency_defers;
  dst.frontier_snapshot_publication_defers = src.frontier_snapshot_publication_defers;
  dst.frontier_snapshot_store_commit_defers = src.frontier_snapshot_store_commit_defers;
  dst.flags = src.flags;
  dst.sample_kind = src.sample_kind;
  dst.cause = src.cause;
  dst.active_stage = src.active_stage;
  dst.mesh_snapshot_defer_reason = src.mesh_snapshot_defer_reason;
  dst.mesh_enqueue_reject_reason = src.mesh_enqueue_reject_reason;
  dst.camera_band_peak_kind = src.camera_band_peak_kind;
  dst.camera_band_peak_schedule_phase = src.camera_band_peak_schedule_phase;
  dst.renderer_target_resident = src.renderer_target_resident;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  return dst;
}

inline CompactFluidDrawWitnessRecord PackCompactFluidDrawWitnessRecord(const VisualBlackTraceRecord &src)
{
  CompactFluidDrawWitnessRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.renderer_fluid_draw_witness_vbo_bytes = src.renderer_fluid_draw_witness_vbo_bytes;
  dst.renderer_fluid_draw_witness_ebo_bytes = src.renderer_fluid_draw_witness_ebo_bytes;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_fluid_draw_witness_block_id = src.renderer_fluid_draw_witness_block_id;
  dst.renderer_fluid_draw_witness_pool_vbo = src.renderer_fluid_draw_witness_pool_vbo;
  dst.renderer_fluid_draw_witness_pool_ebo = src.renderer_fluid_draw_witness_pool_ebo;
  dst.renderer_fluid_draw_witness_pool_live_vbo = src.renderer_fluid_draw_witness_pool_live_vbo;
  dst.renderer_fluid_draw_witness_pool_live_ebo = src.renderer_fluid_draw_witness_pool_live_ebo;
  dst.renderer_fluid_draw_witness_vbo = src.renderer_fluid_draw_witness_vbo;
  dst.renderer_fluid_draw_witness_ebo = src.renderer_fluid_draw_witness_ebo;
  dst.renderer_fluid_draw_witness_vao = src.renderer_fluid_draw_witness_vao;
  dst.renderer_fluid_draw_witness_array_buffer = src.renderer_fluid_draw_witness_array_buffer;
  dst.renderer_fluid_draw_witness_element_buffer = src.renderer_fluid_draw_witness_element_buffer;
  dst.renderer_fluid_draw_witness_draw_framebuffer = src.renderer_fluid_draw_witness_draw_framebuffer;
  dst.renderer_fluid_draw_witness_vbo_query_error = src.renderer_fluid_draw_witness_vbo_query_error;
  dst.renderer_fluid_draw_witness_ebo_query_error = src.renderer_fluid_draw_witness_ebo_query_error;
  dst.renderer_fluid_draw_witness_vbo_bind_error = src.renderer_fluid_draw_witness_vbo_bind_error;
  dst.renderer_fluid_draw_witness_ebo_bind_error = src.renderer_fluid_draw_witness_ebo_bind_error;
  dst.renderer_fluid_draw_witness_gl_error_after_submit = src.renderer_fluid_draw_witness_gl_error_after_submit;
  dst.renderer_fluid_draw_witness_stencil_func = src.renderer_fluid_draw_witness_stencil_func;
  dst.renderer_fluid_draw_witness_stencil_ref = src.renderer_fluid_draw_witness_stencil_ref;
  dst.renderer_fluid_draw_witness_stencil_value_mask = src.renderer_fluid_draw_witness_stencil_value_mask;
  dst.renderer_fluid_draw_witness_stencil_write_mask = src.renderer_fluid_draw_witness_stencil_write_mask;
  dst.renderer_fluid_draw_witness_stencil_fail = src.renderer_fluid_draw_witness_stencil_fail;
  dst.renderer_fluid_draw_witness_stencil_depth_fail = src.renderer_fluid_draw_witness_stencil_depth_fail;
  dst.renderer_fluid_draw_witness_stencil_depth_pass = src.renderer_fluid_draw_witness_stencil_depth_pass;
  dst.renderer_fluid_draw_witness_depth_func = src.renderer_fluid_draw_witness_depth_func;
  dst.sample_kind = src.sample_kind;
  dst.renderer_fluid_draw_witness_valid = src.renderer_fluid_draw_witness_valid;
  dst.renderer_fluid_draw_witness_pass = src.renderer_fluid_draw_witness_pass;
  dst.renderer_fluid_draw_witness_pass_ordinal = src.renderer_fluid_draw_witness_pass_ordinal;
  dst.renderer_fluid_draw_witness_submit_path = src.renderer_fluid_draw_witness_submit_path;
  dst.renderer_fluid_draw_witness_use_mdi = src.renderer_fluid_draw_witness_use_mdi;
  dst.renderer_fluid_draw_witness_pooled = src.renderer_fluid_draw_witness_pooled;
  dst.renderer_fluid_draw_witness_vbo_is_buffer = src.renderer_fluid_draw_witness_vbo_is_buffer;
  dst.renderer_fluid_draw_witness_ebo_is_buffer = src.renderer_fluid_draw_witness_ebo_is_buffer;
  dst.renderer_fluid_draw_witness_stencil_test = src.renderer_fluid_draw_witness_stencil_test;
  dst.renderer_fluid_draw_witness_depth_test = src.renderer_fluid_draw_witness_depth_test;
  dst.renderer_fluid_draw_witness_depth_write = src.renderer_fluid_draw_witness_depth_write;
  dst.renderer_fluid_draw_witness_color_write_mask = src.renderer_fluid_draw_witness_color_write_mask;
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactFluidDrawWitnessRecord(const CompactFluidDrawWitnessRecord &src)
{
  VisualBlackTraceRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.renderer_fluid_draw_witness_vbo_bytes = src.renderer_fluid_draw_witness_vbo_bytes;
  dst.renderer_fluid_draw_witness_ebo_bytes = src.renderer_fluid_draw_witness_ebo_bytes;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_fluid_draw_witness_block_id = src.renderer_fluid_draw_witness_block_id;
  dst.renderer_fluid_draw_witness_pool_vbo = src.renderer_fluid_draw_witness_pool_vbo;
  dst.renderer_fluid_draw_witness_pool_ebo = src.renderer_fluid_draw_witness_pool_ebo;
  dst.renderer_fluid_draw_witness_pool_live_vbo = src.renderer_fluid_draw_witness_pool_live_vbo;
  dst.renderer_fluid_draw_witness_pool_live_ebo = src.renderer_fluid_draw_witness_pool_live_ebo;
  dst.renderer_fluid_draw_witness_vbo = src.renderer_fluid_draw_witness_vbo;
  dst.renderer_fluid_draw_witness_ebo = src.renderer_fluid_draw_witness_ebo;
  dst.renderer_fluid_draw_witness_vao = src.renderer_fluid_draw_witness_vao;
  dst.renderer_fluid_draw_witness_array_buffer = src.renderer_fluid_draw_witness_array_buffer;
  dst.renderer_fluid_draw_witness_element_buffer = src.renderer_fluid_draw_witness_element_buffer;
  dst.renderer_fluid_draw_witness_draw_framebuffer = src.renderer_fluid_draw_witness_draw_framebuffer;
  dst.renderer_fluid_draw_witness_vbo_query_error = src.renderer_fluid_draw_witness_vbo_query_error;
  dst.renderer_fluid_draw_witness_ebo_query_error = src.renderer_fluid_draw_witness_ebo_query_error;
  dst.renderer_fluid_draw_witness_vbo_bind_error = src.renderer_fluid_draw_witness_vbo_bind_error;
  dst.renderer_fluid_draw_witness_ebo_bind_error = src.renderer_fluid_draw_witness_ebo_bind_error;
  dst.renderer_fluid_draw_witness_gl_error_after_submit = src.renderer_fluid_draw_witness_gl_error_after_submit;
  dst.renderer_fluid_draw_witness_stencil_func = src.renderer_fluid_draw_witness_stencil_func;
  dst.renderer_fluid_draw_witness_stencil_ref = src.renderer_fluid_draw_witness_stencil_ref;
  dst.renderer_fluid_draw_witness_stencil_value_mask = src.renderer_fluid_draw_witness_stencil_value_mask;
  dst.renderer_fluid_draw_witness_stencil_write_mask = src.renderer_fluid_draw_witness_stencil_write_mask;
  dst.renderer_fluid_draw_witness_stencil_fail = src.renderer_fluid_draw_witness_stencil_fail;
  dst.renderer_fluid_draw_witness_stencil_depth_fail = src.renderer_fluid_draw_witness_stencil_depth_fail;
  dst.renderer_fluid_draw_witness_stencil_depth_pass = src.renderer_fluid_draw_witness_stencil_depth_pass;
  dst.renderer_fluid_draw_witness_depth_func = src.renderer_fluid_draw_witness_depth_func;
  dst.sample_kind = src.sample_kind;
  dst.renderer_fluid_draw_witness_valid = src.renderer_fluid_draw_witness_valid;
  dst.renderer_fluid_draw_witness_pass = src.renderer_fluid_draw_witness_pass;
  dst.renderer_fluid_draw_witness_pass_ordinal = src.renderer_fluid_draw_witness_pass_ordinal;
  dst.renderer_fluid_draw_witness_submit_path = src.renderer_fluid_draw_witness_submit_path;
  dst.renderer_fluid_draw_witness_use_mdi = src.renderer_fluid_draw_witness_use_mdi;
  dst.renderer_fluid_draw_witness_pooled = src.renderer_fluid_draw_witness_pooled;
  dst.renderer_fluid_draw_witness_vbo_is_buffer = src.renderer_fluid_draw_witness_vbo_is_buffer;
  dst.renderer_fluid_draw_witness_ebo_is_buffer = src.renderer_fluid_draw_witness_ebo_is_buffer;
  dst.renderer_fluid_draw_witness_stencil_test = src.renderer_fluid_draw_witness_stencil_test;
  dst.renderer_fluid_draw_witness_depth_test = src.renderer_fluid_draw_witness_depth_test;
  dst.renderer_fluid_draw_witness_depth_write = src.renderer_fluid_draw_witness_depth_write;
  dst.renderer_fluid_draw_witness_color_write_mask = src.renderer_fluid_draw_witness_color_write_mask;
  return dst;
}

inline CompactGpuDrawStateRecord PackCompactGpuDrawStateRecord(const VisualBlackTraceRecord &src)
{
  CompactGpuDrawStateRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_pixel_voxel_hit_x = src.renderer_pixel_voxel_hit_x;
  dst.renderer_pixel_voxel_hit_y = src.renderer_pixel_voxel_hit_y;
  dst.renderer_pixel_voxel_hit_z = src.renderer_pixel_voxel_hit_z;
  dst.renderer_pixel_voxel_hit_block_id = src.renderer_pixel_voxel_hit_block_id;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_index = src.renderer_pixel_voxel_mesh_ray_gpu_batch_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_slot = src.renderer_pixel_voxel_mesh_ray_gpu_command_slot;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face;
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport));
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box));
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units;
  dst.sample_kind = src.sample_kind;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard;
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactGpuDrawStateRecord(const CompactGpuDrawStateRecord &src)
{
  VisualBlackTraceRecord dst{};
  dst.frame_epoch = src.frame_epoch;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_pixel_voxel_hit_x = src.renderer_pixel_voxel_hit_x;
  dst.renderer_pixel_voxel_hit_y = src.renderer_pixel_voxel_hit_y;
  dst.renderer_pixel_voxel_hit_z = src.renderer_pixel_voxel_hit_z;
  dst.renderer_pixel_voxel_hit_block_id = src.renderer_pixel_voxel_hit_block_id;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_index = src.renderer_pixel_voxel_mesh_ray_gpu_batch_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_slot = src.renderer_pixel_voxel_mesh_ray_gpu_command_slot;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face;
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport));
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box));
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units;
  dst.sample_kind = src.sample_kind;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard;
  return dst;
}

inline void PackCompactVisualSliceRecordPart0(CompactVisualSliceRecord &dst, const VisualBlackTraceRecord &src)
{
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.demand_incarnation = src.demand_incarnation;
  dst.chunk_content_revision = src.chunk_content_revision;
  dst.mesh_revision = src.mesh_revision;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.desired_light_rev = src.desired_light_rev;
  dst.desired_coverage_gen = src.desired_coverage_gen;
  dst.demand_published_geom_rev = src.demand_published_geom_rev;
  dst.demand_published_light_rev = src.demand_published_light_rev;
  dst.demand_published_coverage_gen = src.demand_published_coverage_gen;
  dst.settled_light_rev = src.settled_light_rev;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.demand_progress_age_ms = src.demand_progress_age_ms;
  dst.published_geom_rev = src.published_geom_rev;
  dst.published_light_rev = src.published_light_rev;
  dst.meshed_light_rev = src.meshed_light_rev;
  dst.field_light_rev = src.field_light_rev;
  dst.stale_source_incarnation = src.stale_source_incarnation;
  dst.stale_source_light_rev = src.stale_source_light_rev;
  std::memcpy(dst.face_waiting_peer_gen, src.face_waiting_peer_gen, sizeof(dst.face_waiting_peer_gen));
  std::memcpy(dst.face_peer_effective_gen, src.face_peer_effective_gen, sizeof(dst.face_peer_effective_gen));
  std::memcpy(dst.face_peer_published_geom_rev, src.face_peer_published_geom_rev, sizeof(dst.face_peer_published_geom_rev));
  std::memcpy(dst.face_peer_demand_published_geom_rev, src.face_peer_demand_published_geom_rev, sizeof(dst.face_peer_demand_published_geom_rev));
  std::memcpy(dst.face_peer_published_coverage_gen, src.face_peer_published_coverage_gen, sizeof(dst.face_peer_published_coverage_gen));
  std::memcpy(dst.face_peer_desired_coverage_gen, src.face_peer_desired_coverage_gen, sizeof(dst.face_peer_desired_coverage_gen));
  std::memcpy(dst.face_peer_incarnation, src.face_peer_incarnation, sizeof(dst.face_peer_incarnation));
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.non_air_blocks = src.non_air_blocks;
  dst.focus_mesh_cpu_vertex_count = src.focus_mesh_cpu_vertex_count;
  dst.focus_mesh_gpu_quad_count = src.focus_mesh_gpu_quad_count;
  dst.stale_sample_x = src.stale_sample_x;
  dst.stale_sample_y = src.stale_sample_y;
  dst.stale_sample_z = src.stale_sample_z;
  dst.stale_source_cx = src.stale_source_cx;
  dst.stale_source_cy = src.stale_source_cy;
  dst.stale_source_cz = src.stale_source_cz;
  dst.renderer_cpu_index_count = src.renderer_cpu_index_count;
  dst.renderer_gpu_quad_count = src.renderer_gpu_quad_count;
  dst.renderer_projected_screen_min_x = src.renderer_projected_screen_min_x;
  dst.renderer_projected_screen_min_y = src.renderer_projected_screen_min_y;
  dst.renderer_projected_screen_max_x = src.renderer_projected_screen_max_x;
  dst.renderer_projected_screen_max_y = src.renderer_projected_screen_max_y;
  dst.renderer_viewport_width = src.renderer_viewport_width;
  dst.renderer_viewport_height = src.renderer_viewport_height;
  dst.renderer_gate_flags = src.renderer_gate_flags;
  dst.renderer_mdi_index_count = src.renderer_mdi_index_count;
  dst.renderer_mdi_visible_index_count = src.renderer_mdi_visible_index_count;
  dst.renderer_gpu_slot_quad_count = src.renderer_gpu_slot_quad_count;
  dst.renderer_source_vertex_count = src.renderer_source_vertex_count;
  dst.renderer_source_index_count = src.renderer_source_index_count;
  dst.renderer_source_top_face_quads = src.renderer_source_top_face_quads;
  dst.renderer_source_light_preview_vertices = src.renderer_source_light_preview_vertices;
  dst.renderer_mdi_command_instance_count = src.renderer_mdi_command_instance_count;
  dst.renderer_mdi_command_first_index = src.renderer_mdi_command_first_index;
  dst.renderer_mdi_command_base_vertex = src.renderer_mdi_command_base_vertex;
  dst.renderer_source_sky_light_min = src.renderer_source_sky_light_min;
  dst.renderer_source_sky_light_max = src.renderer_source_sky_light_max;
  dst.renderer_source_block_light_min = src.renderer_source_block_light_min;
  dst.renderer_source_block_light_max = src.renderer_source_block_light_max;
  dst.relight_queue_index = src.relight_queue_index;
  dst.relight_queue_size = src.relight_queue_size;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.relight_owner_flags = src.relight_owner_flags;
  dst.relight_band_min_y = src.relight_band_min_y;
  dst.relight_band_max_y = src.relight_band_max_y;
  dst.draw_gate_scan_recent_n = src.draw_gate_scan_recent_n;
  dst.draw_gate_scan_recent_age_n = src.draw_gate_scan_recent_age_n;
  dst.draw_gate_scan_radius_n = src.draw_gate_scan_radius_n;
  dst.draw_gate_scan_drawable_n = src.draw_gate_scan_drawable_n;
  dst.draw_gate_scan_repairable_n = src.draw_gate_scan_repairable_n;
  dst.draw_gate_scan_target_n = src.draw_gate_scan_target_n;
  dst.camera_band_solid_no_drawable_n = src.camera_band_solid_no_drawable_n;
  dst.camera_band_solid_unowned_n = src.camera_band_solid_unowned_n;
  dst.flags = src.flags;
  std::memcpy(dst.face_focus_boundary_non_air, src.face_focus_boundary_non_air, sizeof(dst.face_focus_boundary_non_air));
  std::memcpy(dst.face_peer_boundary_non_air, src.face_peer_boundary_non_air, sizeof(dst.face_peer_boundary_non_air));
  dst.frustum_peak_no_drawable_slice_count = src.frustum_peak_no_drawable_slice_count;
}

inline void UnpackCompactVisualSliceRecordPart0(VisualBlackTraceRecord &dst, const CompactVisualSliceRecord &src)
{
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.demand_incarnation = src.demand_incarnation;
  dst.chunk_content_revision = src.chunk_content_revision;
  dst.mesh_revision = src.mesh_revision;
  dst.attempt_id = src.attempt_id;
  dst.desired_geom_rev = src.desired_geom_rev;
  dst.desired_light_rev = src.desired_light_rev;
  dst.desired_coverage_gen = src.desired_coverage_gen;
  dst.demand_published_geom_rev = src.demand_published_geom_rev;
  dst.demand_published_light_rev = src.demand_published_light_rev;
  dst.demand_published_coverage_gen = src.demand_published_coverage_gen;
  dst.settled_light_rev = src.settled_light_rev;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.demand_progress_age_ms = src.demand_progress_age_ms;
  dst.published_geom_rev = src.published_geom_rev;
  dst.published_light_rev = src.published_light_rev;
  dst.meshed_light_rev = src.meshed_light_rev;
  dst.field_light_rev = src.field_light_rev;
  dst.stale_source_incarnation = src.stale_source_incarnation;
  dst.stale_source_light_rev = src.stale_source_light_rev;
  std::memcpy(dst.face_waiting_peer_gen, src.face_waiting_peer_gen, sizeof(dst.face_waiting_peer_gen));
  std::memcpy(dst.face_peer_effective_gen, src.face_peer_effective_gen, sizeof(dst.face_peer_effective_gen));
  std::memcpy(dst.face_peer_published_geom_rev, src.face_peer_published_geom_rev, sizeof(dst.face_peer_published_geom_rev));
  std::memcpy(dst.face_peer_demand_published_geom_rev, src.face_peer_demand_published_geom_rev, sizeof(dst.face_peer_demand_published_geom_rev));
  std::memcpy(dst.face_peer_published_coverage_gen, src.face_peer_published_coverage_gen, sizeof(dst.face_peer_published_coverage_gen));
  std::memcpy(dst.face_peer_desired_coverage_gen, src.face_peer_desired_coverage_gen, sizeof(dst.face_peer_desired_coverage_gen));
  std::memcpy(dst.face_peer_incarnation, src.face_peer_incarnation, sizeof(dst.face_peer_incarnation));
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.non_air_blocks = src.non_air_blocks;
  dst.focus_mesh_cpu_vertex_count = src.focus_mesh_cpu_vertex_count;
  dst.focus_mesh_gpu_quad_count = src.focus_mesh_gpu_quad_count;
  dst.stale_sample_x = src.stale_sample_x;
  dst.stale_sample_y = src.stale_sample_y;
  dst.stale_sample_z = src.stale_sample_z;
  dst.stale_source_cx = src.stale_source_cx;
  dst.stale_source_cy = src.stale_source_cy;
  dst.stale_source_cz = src.stale_source_cz;
  dst.renderer_cpu_index_count = src.renderer_cpu_index_count;
  dst.renderer_gpu_quad_count = src.renderer_gpu_quad_count;
  dst.renderer_projected_screen_min_x = src.renderer_projected_screen_min_x;
  dst.renderer_projected_screen_min_y = src.renderer_projected_screen_min_y;
  dst.renderer_projected_screen_max_x = src.renderer_projected_screen_max_x;
  dst.renderer_projected_screen_max_y = src.renderer_projected_screen_max_y;
  dst.renderer_viewport_width = src.renderer_viewport_width;
  dst.renderer_viewport_height = src.renderer_viewport_height;
  dst.renderer_gate_flags = src.renderer_gate_flags;
  dst.renderer_mdi_index_count = src.renderer_mdi_index_count;
  dst.renderer_mdi_visible_index_count = src.renderer_mdi_visible_index_count;
  dst.renderer_gpu_slot_quad_count = src.renderer_gpu_slot_quad_count;
  dst.renderer_source_vertex_count = src.renderer_source_vertex_count;
  dst.renderer_source_index_count = src.renderer_source_index_count;
  dst.renderer_source_top_face_quads = src.renderer_source_top_face_quads;
  dst.renderer_source_light_preview_vertices = src.renderer_source_light_preview_vertices;
  dst.renderer_mdi_command_instance_count = src.renderer_mdi_command_instance_count;
  dst.renderer_mdi_command_first_index = src.renderer_mdi_command_first_index;
  dst.renderer_mdi_command_base_vertex = src.renderer_mdi_command_base_vertex;
  dst.renderer_source_sky_light_min = src.renderer_source_sky_light_min;
  dst.renderer_source_sky_light_max = src.renderer_source_sky_light_max;
  dst.renderer_source_block_light_min = src.renderer_source_block_light_min;
  dst.renderer_source_block_light_max = src.renderer_source_block_light_max;
  dst.relight_queue_index = src.relight_queue_index;
  dst.relight_queue_size = src.relight_queue_size;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.relight_owner_flags = src.relight_owner_flags;
  dst.relight_band_min_y = src.relight_band_min_y;
  dst.relight_band_max_y = src.relight_band_max_y;
  dst.draw_gate_scan_recent_n = src.draw_gate_scan_recent_n;
  dst.draw_gate_scan_recent_age_n = src.draw_gate_scan_recent_age_n;
  dst.draw_gate_scan_radius_n = src.draw_gate_scan_radius_n;
  dst.draw_gate_scan_drawable_n = src.draw_gate_scan_drawable_n;
  dst.draw_gate_scan_repairable_n = src.draw_gate_scan_repairable_n;
  dst.draw_gate_scan_target_n = src.draw_gate_scan_target_n;
  dst.camera_band_solid_no_drawable_n = src.camera_band_solid_no_drawable_n;
  dst.camera_band_solid_unowned_n = src.camera_band_solid_unowned_n;
  dst.flags = src.flags;
  std::memcpy(dst.face_focus_boundary_non_air, src.face_focus_boundary_non_air, sizeof(dst.face_focus_boundary_non_air));
  std::memcpy(dst.face_peer_boundary_non_air, src.face_peer_boundary_non_air, sizeof(dst.face_peer_boundary_non_air));
  dst.frustum_peak_no_drawable_slice_count = src.frustum_peak_no_drawable_slice_count;
}

inline void PackCompactVisualSliceRecordPart1(CompactVisualSliceRecord &dst, const VisualBlackTraceRecord &src)
{
  dst.frustum_peak_no_drawable_in_view_count = src.frustum_peak_no_drawable_in_view_count;
  dst.frustum_peak_unowned_slice_count = src.frustum_peak_unowned_slice_count;
  dst.frustum_peak_unowned_in_view_count = src.frustum_peak_unowned_in_view_count;
  dst.renderer_mdi_command_count = src.renderer_mdi_command_count;
  dst.renderer_mdi_visible_command_count = src.renderer_mdi_visible_command_count;
  dst.renderer_mdi_first_block_id = src.renderer_mdi_first_block_id;
  dst.sample_kind = src.sample_kind;
  dst.focus_state = src.focus_state;
  dst.focus_column_visual_class = src.focus_column_visual_class;
  dst.focus_column_terrain_complete = src.focus_column_terrain_complete;
  dst.focus_column_in_unfinished_keys = src.focus_column_in_unfinished_keys;
  dst.has_settled_light = src.has_settled_light;
  dst.focus_mesh_cache_entry_present = src.focus_mesh_cache_entry_present;
  dst.focus_mesh_gpu_resident = src.focus_mesh_gpu_resident;
  dst.focus_mesh_boundary_overlay_mask = src.focus_mesh_boundary_overlay_mask;
  dst.cause = src.cause;
  dst.active_stage = src.active_stage;
  dst.face_debt_mask = src.face_debt_mask;
  dst.overlay_face_debt_mask = src.overlay_face_debt_mask;
  dst.peer_face_debt_mask = src.peer_face_debt_mask;
  dst.stable_published_face_debt = src.stable_published_face_debt;
  dst.face_peer_loaded_mask = src.face_peer_loaded_mask;
  dst.face_peer_nonair_mask = src.face_peer_nonair_mask;
  dst.face_peer_drawable_mask = src.face_peer_drawable_mask;
  dst.face_peer_satisfying_mask = src.face_peer_satisfying_mask;
  dst.mesh_snapshot_defer_reason = src.mesh_snapshot_defer_reason;
  dst.mesh_enqueue_reject_reason = src.mesh_enqueue_reject_reason;
  dst.draw_gate_ready = src.draw_gate_ready;
  dst.stale_face_index = src.stale_face_index;
  dst.stale_sample_light = src.stale_sample_light;
  dst.stale_sample_gpu_path = src.stale_sample_gpu_path;
  dst.stale_mesh_halo_state = src.stale_mesh_halo_state;
  dst.stale_mesh_cache_entry_present = src.stale_mesh_cache_entry_present;
  dst.stale_mesh_halo_stamp_valid = src.stale_mesh_halo_stamp_valid;
  dst.renderer_path = src.renderer_path;
  dst.camera_band_peak_kind = src.camera_band_peak_kind;
  dst.camera_band_peak_schedule_phase = src.camera_band_peak_schedule_phase;
  dst.renderer_target_resident = src.renderer_target_resident;
  dst.renderer_exact_frustum_intersects = src.renderer_exact_frustum_intersects;
  dst.renderer_projected_screen_rect_valid = src.renderer_projected_screen_rect_valid;
  dst.renderer_projected_corner_count = src.renderer_projected_corner_count;
  dst.renderer_column_reason = src.renderer_column_reason;
  dst.renderer_column_draw_ok = src.renderer_column_draw_ok;
  dst.renderer_column_has_repair_ticket = src.renderer_column_has_repair_ticket;
  dst.renderer_runtime_cull_visible = src.renderer_runtime_cull_visible;
  dst.renderer_mdi_resident_pass_flags = src.renderer_mdi_resident_pass_flags;
  dst.renderer_mdi_visible_pass_flags = src.renderer_mdi_visible_pass_flags;
  dst.renderer_gpu_resident_marker = src.renderer_gpu_resident_marker;
  dst.renderer_source_face_mask = src.renderer_source_face_mask;
  dst.renderer_texture_ready = src.renderer_texture_ready;
  dst.renderer_mdi_payload_flags = src.renderer_mdi_payload_flags;
  dst.renderer_mdi_command_flags = src.renderer_mdi_command_flags;
  dst.draw_gate_repair_mode = src.draw_gate_repair_mode;
  dst.relight_queue_kind = src.relight_queue_kind;
  dst.relight_y_band_defined = src.relight_y_band_defined;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  dst.column_flow_ticket_flags = src.column_flow_ticket_flags;
  dst.column_emerge_stage = src.column_emerge_stage;
}

inline void UnpackCompactVisualSliceRecordPart1(VisualBlackTraceRecord &dst, const CompactVisualSliceRecord &src)
{
  dst.frustum_peak_no_drawable_in_view_count = src.frustum_peak_no_drawable_in_view_count;
  dst.frustum_peak_unowned_slice_count = src.frustum_peak_unowned_slice_count;
  dst.frustum_peak_unowned_in_view_count = src.frustum_peak_unowned_in_view_count;
  dst.renderer_mdi_command_count = src.renderer_mdi_command_count;
  dst.renderer_mdi_visible_command_count = src.renderer_mdi_visible_command_count;
  dst.renderer_mdi_first_block_id = src.renderer_mdi_first_block_id;
  dst.sample_kind = src.sample_kind;
  dst.focus_state = src.focus_state;
  dst.focus_column_visual_class = src.focus_column_visual_class;
  dst.focus_column_terrain_complete = src.focus_column_terrain_complete;
  dst.focus_column_in_unfinished_keys = src.focus_column_in_unfinished_keys;
  dst.has_settled_light = src.has_settled_light;
  dst.focus_mesh_cache_entry_present = src.focus_mesh_cache_entry_present;
  dst.focus_mesh_gpu_resident = src.focus_mesh_gpu_resident;
  dst.focus_mesh_boundary_overlay_mask = src.focus_mesh_boundary_overlay_mask;
  dst.cause = src.cause;
  dst.active_stage = src.active_stage;
  dst.face_debt_mask = src.face_debt_mask;
  dst.overlay_face_debt_mask = src.overlay_face_debt_mask;
  dst.peer_face_debt_mask = src.peer_face_debt_mask;
  dst.stable_published_face_debt = src.stable_published_face_debt;
  dst.face_peer_loaded_mask = src.face_peer_loaded_mask;
  dst.face_peer_nonair_mask = src.face_peer_nonair_mask;
  dst.face_peer_drawable_mask = src.face_peer_drawable_mask;
  dst.face_peer_satisfying_mask = src.face_peer_satisfying_mask;
  dst.mesh_snapshot_defer_reason = src.mesh_snapshot_defer_reason;
  dst.mesh_enqueue_reject_reason = src.mesh_enqueue_reject_reason;
  dst.draw_gate_ready = src.draw_gate_ready;
  dst.stale_face_index = src.stale_face_index;
  dst.stale_sample_light = src.stale_sample_light;
  dst.stale_sample_gpu_path = src.stale_sample_gpu_path;
  dst.stale_mesh_halo_state = src.stale_mesh_halo_state;
  dst.stale_mesh_cache_entry_present = src.stale_mesh_cache_entry_present;
  dst.stale_mesh_halo_stamp_valid = src.stale_mesh_halo_stamp_valid;
  dst.renderer_path = src.renderer_path;
  dst.camera_band_peak_kind = src.camera_band_peak_kind;
  dst.camera_band_peak_schedule_phase = src.camera_band_peak_schedule_phase;
  dst.renderer_target_resident = src.renderer_target_resident;
  dst.renderer_exact_frustum_intersects = src.renderer_exact_frustum_intersects;
  dst.renderer_projected_screen_rect_valid = src.renderer_projected_screen_rect_valid;
  dst.renderer_projected_corner_count = src.renderer_projected_corner_count;
  dst.renderer_column_reason = src.renderer_column_reason;
  dst.renderer_column_draw_ok = src.renderer_column_draw_ok;
  dst.renderer_column_has_repair_ticket = src.renderer_column_has_repair_ticket;
  dst.renderer_runtime_cull_visible = src.renderer_runtime_cull_visible;
  dst.renderer_mdi_resident_pass_flags = src.renderer_mdi_resident_pass_flags;
  dst.renderer_mdi_visible_pass_flags = src.renderer_mdi_visible_pass_flags;
  dst.renderer_gpu_resident_marker = src.renderer_gpu_resident_marker;
  dst.renderer_source_face_mask = src.renderer_source_face_mask;
  dst.renderer_texture_ready = src.renderer_texture_ready;
  dst.renderer_mdi_payload_flags = src.renderer_mdi_payload_flags;
  dst.renderer_mdi_command_flags = src.renderer_mdi_command_flags;
  dst.draw_gate_repair_mode = src.draw_gate_repair_mode;
  dst.relight_queue_kind = src.relight_queue_kind;
  dst.relight_y_band_defined = src.relight_y_band_defined;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  dst.column_flow_ticket_flags = src.column_flow_ticket_flags;
  dst.column_emerge_stage = src.column_emerge_stage;
}

inline CompactVisualSliceRecord PackCompactVisualSliceRecord(const VisualBlackTraceRecord &src)
{
  CompactVisualSliceRecord dst{};
  PackCompactVisualSliceRecordPart0(dst, src);
  PackCompactVisualSliceRecordPart1(dst, src);
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactVisualSliceRecord(const CompactVisualSliceRecord &src)
{
  VisualBlackTraceRecord dst{};
  UnpackCompactVisualSliceRecordPart0(dst, src);
  UnpackCompactVisualSliceRecordPart1(dst, src);
  return dst;
}

inline void PackPixelProbeRareExtrasPart0(PixelProbeRareExtras &dst, const VisualBlackTraceRecord &src)
{
  dst.renderer_pixel_opaque_bound_field = src.renderer_pixel_opaque_bound_field;
  dst.renderer_pixel_fluid_gpu_vbo_byte_offset = src.renderer_pixel_fluid_gpu_vbo_byte_offset;
  dst.renderer_pixel_fluid_gpu_ebo_byte_offset = src.renderer_pixel_fluid_gpu_ebo_byte_offset;
  dst.renderer_pixel_fluid_gpu_vbo_buffer_bytes = src.renderer_pixel_fluid_gpu_vbo_buffer_bytes;
  dst.renderer_pixel_fluid_gpu_ebo_buffer_bytes = src.renderer_pixel_fluid_gpu_ebo_buffer_bytes;
  dst.renderer_pixel_fluid_index_payload_source_value = src.renderer_pixel_fluid_index_payload_source_value;
  dst.renderer_pixel_fluid_index_payload_gpu_value = src.renderer_pixel_fluid_index_payload_gpu_value;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset = src.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset = src.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset;
  dst.renderer_pixel_opaque_demand_desired_geom_rev = src.renderer_pixel_opaque_demand_desired_geom_rev;
  dst.renderer_pixel_opaque_demand_published_geom_rev = src.renderer_pixel_opaque_demand_published_geom_rev;
  dst.renderer_pixel_opaque_demand_desired_light_rev = src.renderer_pixel_opaque_demand_desired_light_rev;
  dst.renderer_pixel_opaque_demand_published_light_rev = src.renderer_pixel_opaque_demand_published_light_rev;
  dst.renderer_pixel_opaque_demand_settled_light_rev = src.renderer_pixel_opaque_demand_settled_light_rev;
  dst.renderer_pixel_opaque_demand_attempt_age_ms = src.renderer_pixel_opaque_demand_attempt_age_ms;
  dst.renderer_pixel_opaque_demand_progress_age_ms = src.renderer_pixel_opaque_demand_progress_age_ms;
  dst.renderer_mdi_index_count = src.renderer_mdi_index_count;
  dst.renderer_mdi_visible_index_count = src.renderer_mdi_visible_index_count;
  dst.renderer_mdi_command_instance_count = src.renderer_mdi_command_instance_count;
  dst.renderer_mdi_command_first_index = src.renderer_mdi_command_first_index;
  dst.renderer_mdi_command_base_vertex = src.renderer_mdi_command_base_vertex;
  dst.renderer_pixel_fluid_triangle_distance = src.renderer_pixel_fluid_triangle_distance;
  dst.renderer_pixel_fluid_face_index = src.renderer_pixel_fluid_face_index;
  dst.renderer_pixel_fluid_block_id = src.renderer_pixel_fluid_block_id;
  dst.renderer_pixel_fluid_sky_light = src.renderer_pixel_fluid_sky_light;
  dst.renderer_pixel_fluid_block_light = src.renderer_pixel_fluid_block_light;
  dst.renderer_pixel_fluid_face_neighbor_block = src.renderer_pixel_fluid_face_neighbor_block;
  dst.renderer_pixel_fluid_face_fluid_packed = src.renderer_pixel_fluid_face_fluid_packed;
  dst.renderer_pixel_fluid_raw_ref_count = src.renderer_pixel_fluid_raw_ref_count;
  dst.renderer_pixel_fluid_ready_ref_count = src.renderer_pixel_fluid_ready_ref_count;
  dst.renderer_pixel_fluid_source_batch_index = src.renderer_pixel_fluid_source_batch_index;
  dst.renderer_pixel_fluid_gpu_batch_index = src.renderer_pixel_fluid_gpu_batch_index;
  dst.renderer_pixel_fluid_gpu_batch_vector_index = src.renderer_pixel_fluid_gpu_batch_vector_index;
  dst.renderer_pixel_fluid_vertex_payload_first_mismatch_byte = src.renderer_pixel_fluid_vertex_payload_first_mismatch_byte;
  dst.renderer_pixel_fluid_index_payload_first_mismatch = src.renderer_pixel_fluid_index_payload_first_mismatch;
  dst.renderer_pixel_fluid_source_vertex_count = src.renderer_pixel_fluid_source_vertex_count;
  dst.renderer_pixel_fluid_source_index_count = src.renderer_pixel_fluid_source_index_count;
  dst.renderer_pixel_fluid_gpu_vertex_count = src.renderer_pixel_fluid_gpu_vertex_count;
  dst.renderer_pixel_fluid_gpu_index_count = src.renderer_pixel_fluid_gpu_index_count;
  dst.renderer_pixel_fluid_gpu_index_count_gl = src.renderer_pixel_fluid_gpu_index_count_gl;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_index = src.renderer_pixel_voxel_mesh_ray_gpu_batch_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_slot = src.renderer_pixel_voxel_mesh_ray_gpu_command_slot;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset = src.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index0 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index0;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index1 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index1;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index2 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index2;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index0 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index0;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index1 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index1;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index2 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index2;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_count = src.renderer_pixel_voxel_mesh_ray_gpu_command_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_instances = src.renderer_pixel_voxel_mesh_ray_gpu_command_instances;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_first_index = src.renderer_pixel_voxel_mesh_ray_gpu_command_first_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex = src.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face;
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport));
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box));
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor;
}

inline void UnpackPixelProbeRareExtrasPart0(VisualBlackTraceRecord &dst, const PixelProbeRareExtras &src)
{
  dst.renderer_pixel_opaque_bound_field = src.renderer_pixel_opaque_bound_field;
  dst.renderer_pixel_fluid_gpu_vbo_byte_offset = src.renderer_pixel_fluid_gpu_vbo_byte_offset;
  dst.renderer_pixel_fluid_gpu_ebo_byte_offset = src.renderer_pixel_fluid_gpu_ebo_byte_offset;
  dst.renderer_pixel_fluid_gpu_vbo_buffer_bytes = src.renderer_pixel_fluid_gpu_vbo_buffer_bytes;
  dst.renderer_pixel_fluid_gpu_ebo_buffer_bytes = src.renderer_pixel_fluid_gpu_ebo_buffer_bytes;
  dst.renderer_pixel_fluid_index_payload_source_value = src.renderer_pixel_fluid_index_payload_source_value;
  dst.renderer_pixel_fluid_index_payload_gpu_value = src.renderer_pixel_fluid_index_payload_gpu_value;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset = src.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset = src.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset;
  dst.renderer_pixel_opaque_demand_desired_geom_rev = src.renderer_pixel_opaque_demand_desired_geom_rev;
  dst.renderer_pixel_opaque_demand_published_geom_rev = src.renderer_pixel_opaque_demand_published_geom_rev;
  dst.renderer_pixel_opaque_demand_desired_light_rev = src.renderer_pixel_opaque_demand_desired_light_rev;
  dst.renderer_pixel_opaque_demand_published_light_rev = src.renderer_pixel_opaque_demand_published_light_rev;
  dst.renderer_pixel_opaque_demand_settled_light_rev = src.renderer_pixel_opaque_demand_settled_light_rev;
  dst.renderer_pixel_opaque_demand_attempt_age_ms = src.renderer_pixel_opaque_demand_attempt_age_ms;
  dst.renderer_pixel_opaque_demand_progress_age_ms = src.renderer_pixel_opaque_demand_progress_age_ms;
  dst.renderer_mdi_index_count = src.renderer_mdi_index_count;
  dst.renderer_mdi_visible_index_count = src.renderer_mdi_visible_index_count;
  dst.renderer_mdi_command_instance_count = src.renderer_mdi_command_instance_count;
  dst.renderer_mdi_command_first_index = src.renderer_mdi_command_first_index;
  dst.renderer_mdi_command_base_vertex = src.renderer_mdi_command_base_vertex;
  dst.renderer_pixel_fluid_triangle_distance = src.renderer_pixel_fluid_triangle_distance;
  dst.renderer_pixel_fluid_face_index = src.renderer_pixel_fluid_face_index;
  dst.renderer_pixel_fluid_block_id = src.renderer_pixel_fluid_block_id;
  dst.renderer_pixel_fluid_sky_light = src.renderer_pixel_fluid_sky_light;
  dst.renderer_pixel_fluid_block_light = src.renderer_pixel_fluid_block_light;
  dst.renderer_pixel_fluid_face_neighbor_block = src.renderer_pixel_fluid_face_neighbor_block;
  dst.renderer_pixel_fluid_face_fluid_packed = src.renderer_pixel_fluid_face_fluid_packed;
  dst.renderer_pixel_fluid_raw_ref_count = src.renderer_pixel_fluid_raw_ref_count;
  dst.renderer_pixel_fluid_ready_ref_count = src.renderer_pixel_fluid_ready_ref_count;
  dst.renderer_pixel_fluid_source_batch_index = src.renderer_pixel_fluid_source_batch_index;
  dst.renderer_pixel_fluid_gpu_batch_index = src.renderer_pixel_fluid_gpu_batch_index;
  dst.renderer_pixel_fluid_gpu_batch_vector_index = src.renderer_pixel_fluid_gpu_batch_vector_index;
  dst.renderer_pixel_fluid_vertex_payload_first_mismatch_byte = src.renderer_pixel_fluid_vertex_payload_first_mismatch_byte;
  dst.renderer_pixel_fluid_index_payload_first_mismatch = src.renderer_pixel_fluid_index_payload_first_mismatch;
  dst.renderer_pixel_fluid_source_vertex_count = src.renderer_pixel_fluid_source_vertex_count;
  dst.renderer_pixel_fluid_source_index_count = src.renderer_pixel_fluid_source_index_count;
  dst.renderer_pixel_fluid_gpu_vertex_count = src.renderer_pixel_fluid_gpu_vertex_count;
  dst.renderer_pixel_fluid_gpu_index_count = src.renderer_pixel_fluid_gpu_index_count;
  dst.renderer_pixel_fluid_gpu_index_count_gl = src.renderer_pixel_fluid_gpu_index_count_gl;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_index = src.renderer_pixel_voxel_mesh_ray_gpu_batch_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_slot = src.renderer_pixel_voxel_mesh_ray_gpu_command_slot;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset = src.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index0 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index0;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index1 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index1;
  dst.renderer_pixel_voxel_mesh_ray_gpu_source_index2 = src.renderer_pixel_voxel_mesh_ray_gpu_source_index2;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index0 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index0;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index1 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index1;
  dst.renderer_pixel_voxel_mesh_ray_gpu_actual_index2 = src.renderer_pixel_voxel_mesh_ray_gpu_actual_index2;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_count = src.renderer_pixel_voxel_mesh_ray_gpu_command_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_instances = src.renderer_pixel_voxel_mesh_ray_gpu_command_instances;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_first_index = src.renderer_pixel_voxel_mesh_ray_gpu_command_first_index;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex = src.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face;
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport));
  std::memcpy(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, sizeof(dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box));
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor;
}

inline void PackPixelProbeRareExtrasPart1(PixelProbeRareExtras &dst, const VisualBlackTraceRecord &src)
{
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units;
  dst.renderer_pixel_voxel_chunk_packed_drawn_quad_count = src.renderer_pixel_voxel_chunk_packed_drawn_quad_count;
  dst.renderer_pixel_voxel_chunk_packed_drawn_index_count = src.renderer_pixel_voxel_chunk_packed_drawn_index_count;
  dst.renderer_mdi_command_count = src.renderer_mdi_command_count;
  dst.renderer_mdi_visible_command_count = src.renderer_mdi_visible_command_count;
  dst.renderer_mdi_first_block_id = src.renderer_mdi_first_block_id;
  dst.renderer_pixel_voxel_chunk_packed_opaque_range_count = src.renderer_pixel_voxel_chunk_packed_opaque_range_count;
  dst.renderer_pixel_voxel_chunk_packed_texture_ready_range_count = src.renderer_pixel_voxel_chunk_packed_texture_ready_range_count;
  dst.renderer_pixel_voxel_chunk_packed_draw_call_count = src.renderer_pixel_voxel_chunk_packed_draw_call_count;
  dst.renderer_mdi_resident_pass_flags = src.renderer_mdi_resident_pass_flags;
  dst.renderer_mdi_visible_pass_flags = src.renderer_mdi_visible_pass_flags;
  dst.renderer_mdi_payload_flags = src.renderer_mdi_payload_flags;
  dst.renderer_mdi_command_flags = src.renderer_mdi_command_flags;
  dst.renderer_pixel_fluid_triangle_match = src.renderer_pixel_fluid_triangle_match;
  dst.renderer_pixel_fluid_chunk_render_ready = src.renderer_pixel_fluid_chunk_render_ready;
  dst.renderer_pixel_ready_fluid_triangle_match = src.renderer_pixel_ready_fluid_triangle_match;
  dst.renderer_pixel_fluid_mdi_probe_checked = src.renderer_pixel_fluid_mdi_probe_checked;
  dst.renderer_pixel_fluid_payload_check_attempted = src.renderer_pixel_fluid_payload_check_attempted;
  dst.renderer_pixel_fluid_vertex_count_matches = src.renderer_pixel_fluid_vertex_count_matches;
  dst.renderer_pixel_fluid_index_count_matches = src.renderer_pixel_fluid_index_count_matches;
  dst.renderer_pixel_fluid_vertex_payload_matches = src.renderer_pixel_fluid_vertex_payload_matches;
  dst.renderer_pixel_fluid_index_payload_matches = src.renderer_pixel_fluid_index_payload_matches;
  dst.renderer_pixel_fluid_vertex_payload_readback_valid = src.renderer_pixel_fluid_vertex_payload_readback_valid;
  dst.renderer_pixel_fluid_index_payload_readback_valid = src.renderer_pixel_fluid_index_payload_readback_valid;
  dst.renderer_pixel_fluid_gpu_compact_active = src.renderer_pixel_fluid_gpu_compact_active;
  dst.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted = src.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_found = src.renderer_pixel_voxel_mesh_ray_gpu_batch_found;
  dst.renderer_pixel_voxel_mesh_ray_gpu_compact_active = src.renderer_pixel_voxel_mesh_ray_gpu_compact_active;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_readable = src.renderer_pixel_voxel_mesh_ray_gpu_command_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_match = src.renderer_pixel_voxel_mesh_ray_gpu_command_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_indices_readable = src.renderer_pixel_voxel_mesh_ray_gpu_indices_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_indices_match = src.renderer_pixel_voxel_mesh_ray_gpu_indices_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable = src.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertices_match = src.renderer_pixel_voxel_mesh_ray_gpu_vertices_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard;
  dst.renderer_pixel_voxel_chunk_packed_draw_selected = src.renderer_pixel_voxel_chunk_packed_draw_selected;
  dst.renderer_pixel_voxel_chunk_packed_draw_path_ready = src.renderer_pixel_voxel_chunk_packed_draw_path_ready;
  dst.renderer_pixel_voxel_chunk_packed_slot_present = src.renderer_pixel_voxel_chunk_packed_slot_present;
  dst.renderer_pixel_voxel_chunk_packed_slice_ready = src.renderer_pixel_voxel_chunk_packed_slice_ready;
  dst.renderer_pixel_opaque_demand_present = src.renderer_pixel_opaque_demand_present;
  dst.renderer_pixel_opaque_demand_has_active_attempt = src.renderer_pixel_opaque_demand_has_active_attempt;
  dst.renderer_pixel_opaque_demand_has_settled_light = src.renderer_pixel_opaque_demand_has_settled_light;
  dst.renderer_pixel_opaque_demand_active_stage = src.renderer_pixel_opaque_demand_active_stage;
}

inline void UnpackPixelProbeRareExtrasPart1(VisualBlackTraceRecord &dst, const PixelProbeRareExtras &src)
{
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units;
  dst.renderer_pixel_voxel_chunk_packed_drawn_quad_count = src.renderer_pixel_voxel_chunk_packed_drawn_quad_count;
  dst.renderer_pixel_voxel_chunk_packed_drawn_index_count = src.renderer_pixel_voxel_chunk_packed_drawn_index_count;
  dst.renderer_mdi_command_count = src.renderer_mdi_command_count;
  dst.renderer_mdi_visible_command_count = src.renderer_mdi_visible_command_count;
  dst.renderer_mdi_first_block_id = src.renderer_mdi_first_block_id;
  dst.renderer_pixel_voxel_chunk_packed_opaque_range_count = src.renderer_pixel_voxel_chunk_packed_opaque_range_count;
  dst.renderer_pixel_voxel_chunk_packed_texture_ready_range_count = src.renderer_pixel_voxel_chunk_packed_texture_ready_range_count;
  dst.renderer_pixel_voxel_chunk_packed_draw_call_count = src.renderer_pixel_voxel_chunk_packed_draw_call_count;
  dst.renderer_mdi_resident_pass_flags = src.renderer_mdi_resident_pass_flags;
  dst.renderer_mdi_visible_pass_flags = src.renderer_mdi_visible_pass_flags;
  dst.renderer_mdi_payload_flags = src.renderer_mdi_payload_flags;
  dst.renderer_mdi_command_flags = src.renderer_mdi_command_flags;
  dst.renderer_pixel_fluid_triangle_match = src.renderer_pixel_fluid_triangle_match;
  dst.renderer_pixel_fluid_chunk_render_ready = src.renderer_pixel_fluid_chunk_render_ready;
  dst.renderer_pixel_ready_fluid_triangle_match = src.renderer_pixel_ready_fluid_triangle_match;
  dst.renderer_pixel_fluid_mdi_probe_checked = src.renderer_pixel_fluid_mdi_probe_checked;
  dst.renderer_pixel_fluid_payload_check_attempted = src.renderer_pixel_fluid_payload_check_attempted;
  dst.renderer_pixel_fluid_vertex_count_matches = src.renderer_pixel_fluid_vertex_count_matches;
  dst.renderer_pixel_fluid_index_count_matches = src.renderer_pixel_fluid_index_count_matches;
  dst.renderer_pixel_fluid_vertex_payload_matches = src.renderer_pixel_fluid_vertex_payload_matches;
  dst.renderer_pixel_fluid_index_payload_matches = src.renderer_pixel_fluid_index_payload_matches;
  dst.renderer_pixel_fluid_vertex_payload_readback_valid = src.renderer_pixel_fluid_vertex_payload_readback_valid;
  dst.renderer_pixel_fluid_index_payload_readback_valid = src.renderer_pixel_fluid_index_payload_readback_valid;
  dst.renderer_pixel_fluid_gpu_compact_active = src.renderer_pixel_fluid_gpu_compact_active;
  dst.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted = src.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_batch_found = src.renderer_pixel_voxel_mesh_ray_gpu_batch_found;
  dst.renderer_pixel_voxel_mesh_ray_gpu_compact_active = src.renderer_pixel_voxel_mesh_ray_gpu_compact_active;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_readable = src.renderer_pixel_voxel_mesh_ray_gpu_command_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_command_match = src.renderer_pixel_voxel_mesh_ray_gpu_command_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_indices_readable = src.renderer_pixel_voxel_mesh_ray_gpu_indices_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_indices_match = src.renderer_pixel_voxel_mesh_ray_gpu_indices_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable = src.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable;
  dst.renderer_pixel_voxel_mesh_ray_gpu_vertices_match = src.renderer_pixel_voxel_mesh_ray_gpu_vertices_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout;
  dst.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard = src.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard;
  dst.renderer_pixel_voxel_chunk_packed_draw_selected = src.renderer_pixel_voxel_chunk_packed_draw_selected;
  dst.renderer_pixel_voxel_chunk_packed_draw_path_ready = src.renderer_pixel_voxel_chunk_packed_draw_path_ready;
  dst.renderer_pixel_voxel_chunk_packed_slot_present = src.renderer_pixel_voxel_chunk_packed_slot_present;
  dst.renderer_pixel_voxel_chunk_packed_slice_ready = src.renderer_pixel_voxel_chunk_packed_slice_ready;
  dst.renderer_pixel_opaque_demand_present = src.renderer_pixel_opaque_demand_present;
  dst.renderer_pixel_opaque_demand_has_active_attempt = src.renderer_pixel_opaque_demand_has_active_attempt;
  dst.renderer_pixel_opaque_demand_has_settled_light = src.renderer_pixel_opaque_demand_has_settled_light;
  dst.renderer_pixel_opaque_demand_active_stage = src.renderer_pixel_opaque_demand_active_stage;
}

inline PixelProbeRareExtras PackPixelProbeRareExtras(const VisualBlackTraceRecord &src)
{
  PixelProbeRareExtras dst{};
  PackPixelProbeRareExtrasPart0(dst, src);
  PackPixelProbeRareExtrasPart1(dst, src);
  return dst;
}

inline VisualBlackTraceRecord UnpackPixelProbeRareExtras(const PixelProbeRareExtras &src)
{
  VisualBlackTraceRecord dst{};
  UnpackPixelProbeRareExtrasPart0(dst, src);
  UnpackPixelProbeRareExtrasPart1(dst, src);
  return dst;
}

inline bool HasPixelProbeRareExtrasPart0(const VisualBlackTraceRecord &r, const VisualBlackTraceRecord &def)
{
  return (r.renderer_pixel_opaque_bound_field.requested || r.renderer_pixel_opaque_bound_field.captured || r.renderer_pixel_opaque_bound_field.valid || r.renderer_pixel_opaque_bound_field.cpu_matches || r.renderer_pixel_opaque_bound_field.packed != 0 || r.renderer_pixel_opaque_bound_field.program != 0 || r.renderer_pixel_opaque_bound_field.atlas_texture != 0 || r.renderer_pixel_opaque_bound_field.table_texture != 0 || r.renderer_pixel_opaque_bound_field.frame_epoch != 0 || r.renderer_pixel_opaque_bound_field.world_epoch != 0 || r.renderer_pixel_opaque_bound_field.field_incarnation != 0 || r.renderer_pixel_opaque_bound_field.field_revision != 0 || r.renderer_pixel_opaque_bound_field.geometry_incarnation != 0 || r.renderer_pixel_opaque_bound_field.geometry_content != 0 || r.renderer_pixel_opaque_bound_field.draw_table) ||
         (r.renderer_pixel_fluid_gpu_vbo_byte_offset != def.renderer_pixel_fluid_gpu_vbo_byte_offset) ||
         (r.renderer_pixel_fluid_gpu_ebo_byte_offset != def.renderer_pixel_fluid_gpu_ebo_byte_offset) ||
         (r.renderer_pixel_fluid_gpu_vbo_buffer_bytes != def.renderer_pixel_fluid_gpu_vbo_buffer_bytes) ||
         (r.renderer_pixel_fluid_gpu_ebo_buffer_bytes != def.renderer_pixel_fluid_gpu_ebo_buffer_bytes) ||
         (r.renderer_pixel_fluid_index_payload_source_value != def.renderer_pixel_fluid_index_payload_source_value) ||
         (r.renderer_pixel_fluid_index_payload_gpu_value != def.renderer_pixel_fluid_index_payload_gpu_value) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset != def.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset != def.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset) ||
         (r.renderer_pixel_opaque_demand_desired_geom_rev != def.renderer_pixel_opaque_demand_desired_geom_rev) ||
         (r.renderer_pixel_opaque_demand_published_geom_rev != def.renderer_pixel_opaque_demand_published_geom_rev) ||
         (r.renderer_pixel_opaque_demand_desired_light_rev != def.renderer_pixel_opaque_demand_desired_light_rev) ||
         (r.renderer_pixel_opaque_demand_published_light_rev != def.renderer_pixel_opaque_demand_published_light_rev) ||
         (r.renderer_pixel_opaque_demand_settled_light_rev != def.renderer_pixel_opaque_demand_settled_light_rev) ||
         (r.renderer_pixel_opaque_demand_attempt_age_ms != def.renderer_pixel_opaque_demand_attempt_age_ms) ||
         (r.renderer_pixel_opaque_demand_progress_age_ms != def.renderer_pixel_opaque_demand_progress_age_ms) ||
         (r.renderer_mdi_index_count != def.renderer_mdi_index_count) ||
         (r.renderer_mdi_visible_index_count != def.renderer_mdi_visible_index_count) ||
         (r.renderer_mdi_command_instance_count != def.renderer_mdi_command_instance_count) ||
         (r.renderer_mdi_command_first_index != def.renderer_mdi_command_first_index) ||
         (r.renderer_mdi_command_base_vertex != def.renderer_mdi_command_base_vertex) ||
         (r.renderer_pixel_fluid_triangle_distance != def.renderer_pixel_fluid_triangle_distance) ||
         (r.renderer_pixel_fluid_face_index != def.renderer_pixel_fluid_face_index) ||
         (r.renderer_pixel_fluid_block_id != def.renderer_pixel_fluid_block_id) ||
         (r.renderer_pixel_fluid_sky_light != def.renderer_pixel_fluid_sky_light) ||
         (r.renderer_pixel_fluid_block_light != def.renderer_pixel_fluid_block_light) ||
         (r.renderer_pixel_fluid_face_neighbor_block != def.renderer_pixel_fluid_face_neighbor_block) ||
         (r.renderer_pixel_fluid_face_fluid_packed != def.renderer_pixel_fluid_face_fluid_packed) ||
         (r.renderer_pixel_fluid_raw_ref_count != def.renderer_pixel_fluid_raw_ref_count) ||
         (r.renderer_pixel_fluid_ready_ref_count != def.renderer_pixel_fluid_ready_ref_count) ||
         (r.renderer_pixel_fluid_source_batch_index != def.renderer_pixel_fluid_source_batch_index) ||
         (r.renderer_pixel_fluid_gpu_batch_index != def.renderer_pixel_fluid_gpu_batch_index) ||
         (r.renderer_pixel_fluid_gpu_batch_vector_index != def.renderer_pixel_fluid_gpu_batch_vector_index) ||
         (r.renderer_pixel_fluid_vertex_payload_first_mismatch_byte != def.renderer_pixel_fluid_vertex_payload_first_mismatch_byte) ||
         (r.renderer_pixel_fluid_index_payload_first_mismatch != def.renderer_pixel_fluid_index_payload_first_mismatch) ||
         (r.renderer_pixel_fluid_source_vertex_count != def.renderer_pixel_fluid_source_vertex_count) ||
         (r.renderer_pixel_fluid_source_index_count != def.renderer_pixel_fluid_source_index_count) ||
         (r.renderer_pixel_fluid_gpu_vertex_count != def.renderer_pixel_fluid_gpu_vertex_count) ||
         (r.renderer_pixel_fluid_gpu_index_count != def.renderer_pixel_fluid_gpu_index_count) ||
         (r.renderer_pixel_fluid_gpu_index_count_gl != def.renderer_pixel_fluid_gpu_index_count_gl) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_batch_index != def.renderer_pixel_voxel_mesh_ray_gpu_batch_index) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_slot != def.renderer_pixel_voxel_mesh_ray_gpu_command_slot) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset != def.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_source_index0 != def.renderer_pixel_voxel_mesh_ray_gpu_source_index0) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_source_index1 != def.renderer_pixel_voxel_mesh_ray_gpu_source_index1) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_source_index2 != def.renderer_pixel_voxel_mesh_ray_gpu_source_index2) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_actual_index0 != def.renderer_pixel_voxel_mesh_ray_gpu_actual_index0) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_actual_index1 != def.renderer_pixel_voxel_mesh_ray_gpu_actual_index1) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_actual_index2 != def.renderer_pixel_voxel_mesh_ray_gpu_actual_index2) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_count != def.renderer_pixel_voxel_mesh_ray_gpu_command_count) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_instances != def.renderer_pixel_voxel_mesh_ray_gpu_command_instances) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_first_index != def.renderer_pixel_voxel_mesh_ray_gpu_command_first_index) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex != def.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta != def.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face) ||
         (std::memcmp(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport, sizeof(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport)) != 0) ||
         (std::memcmp(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box, sizeof(r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box)) != 0) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer);
}

inline bool HasPixelProbeRareExtrasPart1(const VisualBlackTraceRecord &r, const VisualBlackTraceRecord &def)
{
  return (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units) ||
         (r.renderer_pixel_voxel_chunk_packed_drawn_quad_count != def.renderer_pixel_voxel_chunk_packed_drawn_quad_count) ||
         (r.renderer_pixel_voxel_chunk_packed_drawn_index_count != def.renderer_pixel_voxel_chunk_packed_drawn_index_count) ||
         (r.renderer_mdi_command_count != def.renderer_mdi_command_count) ||
         (r.renderer_mdi_visible_command_count != def.renderer_mdi_visible_command_count) ||
         (r.renderer_mdi_first_block_id != def.renderer_mdi_first_block_id) ||
         (r.renderer_pixel_voxel_chunk_packed_opaque_range_count != def.renderer_pixel_voxel_chunk_packed_opaque_range_count) ||
         (r.renderer_pixel_voxel_chunk_packed_texture_ready_range_count != def.renderer_pixel_voxel_chunk_packed_texture_ready_range_count) ||
         (r.renderer_pixel_voxel_chunk_packed_draw_call_count != def.renderer_pixel_voxel_chunk_packed_draw_call_count) ||
         (r.renderer_mdi_resident_pass_flags != def.renderer_mdi_resident_pass_flags) ||
         (r.renderer_mdi_visible_pass_flags != def.renderer_mdi_visible_pass_flags) ||
         (r.renderer_mdi_payload_flags != def.renderer_mdi_payload_flags) ||
         (r.renderer_mdi_command_flags != def.renderer_mdi_command_flags) ||
         (r.renderer_pixel_fluid_triangle_match != def.renderer_pixel_fluid_triangle_match) ||
         (r.renderer_pixel_fluid_chunk_render_ready != def.renderer_pixel_fluid_chunk_render_ready) ||
         (r.renderer_pixel_ready_fluid_triangle_match != def.renderer_pixel_ready_fluid_triangle_match) ||
         (r.renderer_pixel_fluid_mdi_probe_checked != def.renderer_pixel_fluid_mdi_probe_checked) ||
         (r.renderer_pixel_fluid_payload_check_attempted != def.renderer_pixel_fluid_payload_check_attempted) ||
         (r.renderer_pixel_fluid_vertex_count_matches != def.renderer_pixel_fluid_vertex_count_matches) ||
         (r.renderer_pixel_fluid_index_count_matches != def.renderer_pixel_fluid_index_count_matches) ||
         (r.renderer_pixel_fluid_vertex_payload_matches != def.renderer_pixel_fluid_vertex_payload_matches) ||
         (r.renderer_pixel_fluid_index_payload_matches != def.renderer_pixel_fluid_index_payload_matches) ||
         (r.renderer_pixel_fluid_vertex_payload_readback_valid != def.renderer_pixel_fluid_vertex_payload_readback_valid) ||
         (r.renderer_pixel_fluid_index_payload_readback_valid != def.renderer_pixel_fluid_index_payload_readback_valid) ||
         (r.renderer_pixel_fluid_gpu_compact_active != def.renderer_pixel_fluid_gpu_compact_active) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted != def.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_batch_found != def.renderer_pixel_voxel_mesh_ray_gpu_batch_found) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_compact_active != def.renderer_pixel_voxel_mesh_ray_gpu_compact_active) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_readable != def.renderer_pixel_voxel_mesh_ray_gpu_command_readable) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_command_match != def.renderer_pixel_voxel_mesh_ray_gpu_command_match) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_indices_readable != def.renderer_pixel_voxel_mesh_ray_gpu_indices_readable) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_indices_match != def.renderer_pixel_voxel_mesh_ray_gpu_indices_match) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable != def.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_vertices_match != def.renderer_pixel_voxel_mesh_ray_gpu_vertices_match) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write);
}

inline bool HasPixelProbeRareExtrasPart2(const VisualBlackTraceRecord &r, const VisualBlackTraceRecord &def)
{
  return (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout) ||
         (r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard != def.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard) ||
         (r.renderer_pixel_voxel_chunk_packed_draw_selected != def.renderer_pixel_voxel_chunk_packed_draw_selected) ||
         (r.renderer_pixel_voxel_chunk_packed_draw_path_ready != def.renderer_pixel_voxel_chunk_packed_draw_path_ready) ||
         (r.renderer_pixel_voxel_chunk_packed_slot_present != def.renderer_pixel_voxel_chunk_packed_slot_present) ||
         (r.renderer_pixel_voxel_chunk_packed_slice_ready != def.renderer_pixel_voxel_chunk_packed_slice_ready) ||
         (r.renderer_pixel_opaque_demand_present != def.renderer_pixel_opaque_demand_present) ||
         (r.renderer_pixel_opaque_demand_has_active_attempt != def.renderer_pixel_opaque_demand_has_active_attempt) ||
         (r.renderer_pixel_opaque_demand_has_settled_light != def.renderer_pixel_opaque_demand_has_settled_light) ||
         (r.renderer_pixel_opaque_demand_active_stage != def.renderer_pixel_opaque_demand_active_stage);
}

inline bool HasPixelProbeRareExtras(const VisualBlackTraceRecord &r)
{
  static const VisualBlackTraceRecord def{};
  return HasPixelProbeRareExtrasPart0(r, def) || HasPixelProbeRareExtrasPart1(r, def) || HasPixelProbeRareExtrasPart2(r, def);
}


inline void PackCompactPixelProbeCorePart0(CompactPixelProbeRecord &dst, const VisualBlackTraceRecord &src)
{
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.demand_progress_age_ms = src.demand_progress_age_ms;
  dst.renderer_pixel_probe_id = src.renderer_pixel_probe_id;
  dst.renderer_pixel_sample_time_ms = src.renderer_pixel_sample_time_ms;
  dst.renderer_pixel_sample_steady_ms = src.renderer_pixel_sample_steady_ms;
  dst.renderer_pixel_probe_event_frame_epoch = src.renderer_pixel_probe_event_frame_epoch;
  dst.renderer_pixel_voxel_chunk_settled_light_rev = src.renderer_pixel_voxel_chunk_settled_light_rev;
  dst.renderer_pixel_voxel_chunk_field_light_rev = src.renderer_pixel_voxel_chunk_field_light_rev;
  dst.renderer_pixel_voxel_chunk_mesh_revision = src.renderer_pixel_voxel_chunk_mesh_revision;
  dst.renderer_pixel_voxel_chunk_published_geom_rev = src.renderer_pixel_voxel_chunk_published_geom_rev;
  dst.renderer_pixel_voxel_chunk_published_light_rev = src.renderer_pixel_voxel_chunk_published_light_rev;
  dst.renderer_pixel_voxel_chunk_dirty_queue_age_frames = src.renderer_pixel_voxel_chunk_dirty_queue_age_frames;
  dst.renderer_pixel_voxel_chunk_demand_desired_geom_rev = src.renderer_pixel_voxel_chunk_demand_desired_geom_rev;
  dst.renderer_pixel_voxel_chunk_demand_desired_light_rev = src.renderer_pixel_voxel_chunk_demand_desired_light_rev;
  dst.renderer_pixel_opaque_world_epoch = src.renderer_pixel_opaque_world_epoch;
  dst.renderer_pixel_opaque_incarnation = src.renderer_pixel_opaque_incarnation;
  dst.renderer_pixel_opaque_chunk_content_revision = src.renderer_pixel_opaque_chunk_content_revision;
  dst.renderer_pixel_opaque_mesh_revision = src.renderer_pixel_opaque_mesh_revision;
  dst.renderer_pixel_opaque_published_geom_rev = src.renderer_pixel_opaque_published_geom_rev;
  dst.renderer_pixel_opaque_published_light_rev = src.renderer_pixel_opaque_published_light_rev;
  dst.renderer_pixel_opaque_field_light_rev = src.renderer_pixel_opaque_field_light_rev;
  dst.renderer_pixel_opaque_field_incarnation = src.renderer_pixel_opaque_field_incarnation;
  dst.renderer_pixel_opaque_meshed_light_rev = src.renderer_pixel_opaque_meshed_light_rev;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_gate_flags = src.renderer_gate_flags;
  dst.renderer_gpu_slot_quad_count = src.renderer_gpu_slot_quad_count;
  dst.renderer_source_top_face_quads = src.renderer_source_top_face_quads;
  dst.renderer_pixel_fog_submerged = src.renderer_pixel_fog_submerged;
  dst.renderer_pixel_fog_sy_valid = src.renderer_pixel_fog_sy_valid;
  dst.renderer_pixel_fog_sy = src.renderer_pixel_fog_sy;
  dst.renderer_pixel_fog_fragment_below = src.renderer_pixel_fog_fragment_below;
  dst.renderer_pixel_fog_factor = src.renderer_pixel_fog_factor;
  dst.renderer_pixel_x = src.renderer_pixel_x;
  dst.renderer_pixel_y = src.renderer_pixel_y;
  dst.renderer_pixel_rgba = src.renderer_pixel_rgba;
  dst.renderer_pixel_pretransparent_rgba = src.renderer_pixel_pretransparent_rgba;
  dst.renderer_pixel_pretransparent_depth = src.renderer_pixel_pretransparent_depth;
  dst.renderer_pixel_shader_min_ambient = src.renderer_pixel_shader_min_ambient;
  dst.renderer_pixel_shader_day_factor = src.renderer_pixel_shader_day_factor;
  dst.renderer_pixel_shader_night_factor = src.renderer_pixel_shader_night_factor;
  dst.renderer_pixel_shader_sky_scale = src.renderer_pixel_shader_sky_scale;
  dst.renderer_pixel_shader_precipitation = src.renderer_pixel_shader_precipitation;
  dst.renderer_pixel_shader_wetness = src.renderer_pixel_shader_wetness;
  dst.renderer_pixel_shader_light_debug_mode = src.renderer_pixel_shader_light_debug_mode;
  dst.renderer_pixel_camera_pos_x = src.renderer_pixel_camera_pos_x;
  dst.renderer_pixel_camera_pos_y = src.renderer_pixel_camera_pos_y;
  dst.renderer_pixel_camera_pos_z = src.renderer_pixel_camera_pos_z;
  dst.renderer_pixel_ray_origin_x = src.renderer_pixel_ray_origin_x;
  dst.renderer_pixel_ray_origin_y = src.renderer_pixel_ray_origin_y;
  dst.renderer_pixel_ray_origin_z = src.renderer_pixel_ray_origin_z;
  dst.renderer_pixel_ray_direction_x = src.renderer_pixel_ray_direction_x;
  dst.renderer_pixel_ray_direction_y = src.renderer_pixel_ray_direction_y;
  dst.renderer_pixel_ray_direction_z = src.renderer_pixel_ray_direction_z;
  dst.renderer_pixel_fog_start = src.renderer_pixel_fog_start;
  dst.renderer_pixel_fog_end = src.renderer_pixel_fog_end;
  dst.renderer_pixel_fog_min_blend = src.renderer_pixel_fog_min_blend;
  dst.renderer_pixel_fog_density = src.renderer_pixel_fog_density;
  dst.renderer_pixel_fog_env_multiplier = src.renderer_pixel_fog_env_multiplier;
  dst.renderer_pixel_fog_color_r = src.renderer_pixel_fog_color_r;
  dst.renderer_pixel_fog_color_g = src.renderer_pixel_fog_color_g;
  dst.renderer_pixel_fog_color_b = src.renderer_pixel_fog_color_b;
  dst.renderer_pixel_fog_target_color_r = src.renderer_pixel_fog_target_color_r;
  dst.renderer_pixel_fog_target_color_g = src.renderer_pixel_fog_target_color_g;
  dst.renderer_pixel_fog_target_color_b = src.renderer_pixel_fog_target_color_b;
  dst.renderer_pixel_underwater_fog_start = src.renderer_pixel_underwater_fog_start;
  dst.renderer_pixel_underwater_fog_end = src.renderer_pixel_underwater_fog_end;
  dst.renderer_pixel_underwater_fog_min_blend = src.renderer_pixel_underwater_fog_min_blend;
  dst.renderer_pixel_surface_x = src.renderer_pixel_surface_x;
  dst.renderer_pixel_surface_y = src.renderer_pixel_surface_y;
}

inline void UnpackCompactPixelProbeCorePart0(VisualBlackTraceRecord &dst, const CompactPixelProbeRecord &src)
{
  dst.frame_epoch = src.frame_epoch;
  dst.world_epoch = src.world_epoch;
  dst.incarnation = src.incarnation;
  dst.demand_attempt_age_ms = src.demand_attempt_age_ms;
  dst.demand_progress_age_ms = src.demand_progress_age_ms;
  dst.renderer_pixel_probe_id = src.renderer_pixel_probe_id;
  dst.renderer_pixel_sample_time_ms = src.renderer_pixel_sample_time_ms;
  dst.renderer_pixel_sample_steady_ms = src.renderer_pixel_sample_steady_ms;
  dst.renderer_pixel_probe_event_frame_epoch = src.renderer_pixel_probe_event_frame_epoch;
  dst.renderer_pixel_voxel_chunk_settled_light_rev = src.renderer_pixel_voxel_chunk_settled_light_rev;
  dst.renderer_pixel_voxel_chunk_field_light_rev = src.renderer_pixel_voxel_chunk_field_light_rev;
  dst.renderer_pixel_voxel_chunk_mesh_revision = src.renderer_pixel_voxel_chunk_mesh_revision;
  dst.renderer_pixel_voxel_chunk_published_geom_rev = src.renderer_pixel_voxel_chunk_published_geom_rev;
  dst.renderer_pixel_voxel_chunk_published_light_rev = src.renderer_pixel_voxel_chunk_published_light_rev;
  dst.renderer_pixel_voxel_chunk_dirty_queue_age_frames = src.renderer_pixel_voxel_chunk_dirty_queue_age_frames;
  dst.renderer_pixel_voxel_chunk_demand_desired_geom_rev = src.renderer_pixel_voxel_chunk_demand_desired_geom_rev;
  dst.renderer_pixel_voxel_chunk_demand_desired_light_rev = src.renderer_pixel_voxel_chunk_demand_desired_light_rev;
  dst.renderer_pixel_opaque_world_epoch = src.renderer_pixel_opaque_world_epoch;
  dst.renderer_pixel_opaque_incarnation = src.renderer_pixel_opaque_incarnation;
  dst.renderer_pixel_opaque_chunk_content_revision = src.renderer_pixel_opaque_chunk_content_revision;
  dst.renderer_pixel_opaque_mesh_revision = src.renderer_pixel_opaque_mesh_revision;
  dst.renderer_pixel_opaque_published_geom_rev = src.renderer_pixel_opaque_published_geom_rev;
  dst.renderer_pixel_opaque_published_light_rev = src.renderer_pixel_opaque_published_light_rev;
  dst.renderer_pixel_opaque_field_light_rev = src.renderer_pixel_opaque_field_light_rev;
  dst.renderer_pixel_opaque_field_incarnation = src.renderer_pixel_opaque_field_incarnation;
  dst.renderer_pixel_opaque_meshed_light_rev = src.renderer_pixel_opaque_meshed_light_rev;
  dst.mesh_dirty_queue_age_frames = src.mesh_dirty_queue_age_frames;
  dst.cx = src.cx;
  dst.cy = src.cy;
  dst.cz = src.cz;
  dst.focus_cx = src.focus_cx;
  dst.focus_cz = src.focus_cz;
  dst.camera_x = src.camera_x;
  dst.camera_y = src.camera_y;
  dst.camera_z = src.camera_z;
  dst.renderer_gate_flags = src.renderer_gate_flags;
  dst.renderer_gpu_slot_quad_count = src.renderer_gpu_slot_quad_count;
  dst.renderer_source_top_face_quads = src.renderer_source_top_face_quads;
  dst.renderer_pixel_fog_submerged = src.renderer_pixel_fog_submerged;
  dst.renderer_pixel_fog_sy_valid = src.renderer_pixel_fog_sy_valid;
  dst.renderer_pixel_fog_sy = src.renderer_pixel_fog_sy;
  dst.renderer_pixel_fog_fragment_below = src.renderer_pixel_fog_fragment_below;
  dst.renderer_pixel_fog_factor = src.renderer_pixel_fog_factor;
  dst.renderer_pixel_x = src.renderer_pixel_x;
  dst.renderer_pixel_y = src.renderer_pixel_y;
  dst.renderer_pixel_rgba = src.renderer_pixel_rgba;
  dst.renderer_pixel_pretransparent_rgba = src.renderer_pixel_pretransparent_rgba;
  dst.renderer_pixel_pretransparent_depth = src.renderer_pixel_pretransparent_depth;
  dst.renderer_pixel_shader_min_ambient = src.renderer_pixel_shader_min_ambient;
  dst.renderer_pixel_shader_day_factor = src.renderer_pixel_shader_day_factor;
  dst.renderer_pixel_shader_night_factor = src.renderer_pixel_shader_night_factor;
  dst.renderer_pixel_shader_sky_scale = src.renderer_pixel_shader_sky_scale;
  dst.renderer_pixel_shader_precipitation = src.renderer_pixel_shader_precipitation;
  dst.renderer_pixel_shader_wetness = src.renderer_pixel_shader_wetness;
  dst.renderer_pixel_shader_light_debug_mode = src.renderer_pixel_shader_light_debug_mode;
  dst.renderer_pixel_camera_pos_x = src.renderer_pixel_camera_pos_x;
  dst.renderer_pixel_camera_pos_y = src.renderer_pixel_camera_pos_y;
  dst.renderer_pixel_camera_pos_z = src.renderer_pixel_camera_pos_z;
  dst.renderer_pixel_ray_origin_x = src.renderer_pixel_ray_origin_x;
  dst.renderer_pixel_ray_origin_y = src.renderer_pixel_ray_origin_y;
  dst.renderer_pixel_ray_origin_z = src.renderer_pixel_ray_origin_z;
  dst.renderer_pixel_ray_direction_x = src.renderer_pixel_ray_direction_x;
  dst.renderer_pixel_ray_direction_y = src.renderer_pixel_ray_direction_y;
  dst.renderer_pixel_ray_direction_z = src.renderer_pixel_ray_direction_z;
  dst.renderer_pixel_fog_start = src.renderer_pixel_fog_start;
  dst.renderer_pixel_fog_end = src.renderer_pixel_fog_end;
  dst.renderer_pixel_fog_min_blend = src.renderer_pixel_fog_min_blend;
  dst.renderer_pixel_fog_density = src.renderer_pixel_fog_density;
  dst.renderer_pixel_fog_env_multiplier = src.renderer_pixel_fog_env_multiplier;
  dst.renderer_pixel_fog_color_r = src.renderer_pixel_fog_color_r;
  dst.renderer_pixel_fog_color_g = src.renderer_pixel_fog_color_g;
  dst.renderer_pixel_fog_color_b = src.renderer_pixel_fog_color_b;
  dst.renderer_pixel_fog_target_color_r = src.renderer_pixel_fog_target_color_r;
  dst.renderer_pixel_fog_target_color_g = src.renderer_pixel_fog_target_color_g;
  dst.renderer_pixel_fog_target_color_b = src.renderer_pixel_fog_target_color_b;
  dst.renderer_pixel_underwater_fog_start = src.renderer_pixel_underwater_fog_start;
  dst.renderer_pixel_underwater_fog_end = src.renderer_pixel_underwater_fog_end;
  dst.renderer_pixel_underwater_fog_min_blend = src.renderer_pixel_underwater_fog_min_blend;
  dst.renderer_pixel_surface_x = src.renderer_pixel_surface_x;
  dst.renderer_pixel_surface_y = src.renderer_pixel_surface_y;
}

inline void PackCompactPixelProbeCorePart1(CompactPixelProbeRecord &dst, const VisualBlackTraceRecord &src)
{
  dst.renderer_pixel_surface_z = src.renderer_pixel_surface_z;
  dst.renderer_pixel_opaque_surface_x = src.renderer_pixel_opaque_surface_x;
  dst.renderer_pixel_opaque_surface_y = src.renderer_pixel_opaque_surface_y;
  dst.renderer_pixel_opaque_surface_z = src.renderer_pixel_opaque_surface_z;
  dst.renderer_pixel_voxel_known_air_steps = src.renderer_pixel_voxel_known_air_steps;
  dst.renderer_pixel_voxel_unloaded_x = src.renderer_pixel_voxel_unloaded_x;
  dst.renderer_pixel_voxel_unloaded_y = src.renderer_pixel_voxel_unloaded_y;
  dst.renderer_pixel_voxel_unloaded_z = src.renderer_pixel_voxel_unloaded_z;
  dst.renderer_pixel_voxel_unloaded_chunk_x = src.renderer_pixel_voxel_unloaded_chunk_x;
  dst.renderer_pixel_voxel_unloaded_chunk_y = src.renderer_pixel_voxel_unloaded_chunk_y;
  dst.renderer_pixel_voxel_unloaded_chunk_z = src.renderer_pixel_voxel_unloaded_chunk_z;
  dst.renderer_pixel_voxel_unloaded_distance = src.renderer_pixel_voxel_unloaded_distance;
  dst.renderer_pixel_voxel_hit_x = src.renderer_pixel_voxel_hit_x;
  dst.renderer_pixel_voxel_hit_y = src.renderer_pixel_voxel_hit_y;
  dst.renderer_pixel_voxel_hit_z = src.renderer_pixel_voxel_hit_z;
  dst.renderer_pixel_voxel_hit_block_id = src.renderer_pixel_voxel_hit_block_id;
  dst.renderer_pixel_voxel_previous_block_id = src.renderer_pixel_voxel_previous_block_id;
  dst.renderer_pixel_voxel_hit_distance = src.renderer_pixel_voxel_hit_distance;
  dst.renderer_pixel_voxel_face_source_distance = src.renderer_pixel_voxel_face_source_distance;
  dst.renderer_pixel_voxel_mesh_ray_distance = src.renderer_pixel_voxel_mesh_ray_distance;
  dst.renderer_pixel_voxel_mesh_ray_projected_x = src.renderer_pixel_voxel_mesh_ray_projected_x;
  dst.renderer_pixel_voxel_mesh_ray_projected_y = src.renderer_pixel_voxel_mesh_ray_projected_y;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth = src.renderer_pixel_voxel_mesh_ray_projected_depth;
  dst.renderer_pixel_voxel_mesh_ray_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth_delta = src.renderer_pixel_voxel_mesh_ray_projected_depth_delta;
  dst.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_edge_margin = src.renderer_pixel_voxel_mesh_ray_edge_margin;
  dst.renderer_pixel_voxel_face_gpu_index_count = src.renderer_pixel_voxel_face_gpu_index_count;
  dst.renderer_pixel_voxel_face_gpu_instances = src.renderer_pixel_voxel_face_gpu_instances;
  dst.renderer_pixel_voxel_face_texture_id = src.renderer_pixel_voxel_face_texture_id;
  dst.renderer_pixel_opaque_hit_distance = src.renderer_pixel_opaque_hit_distance;
  dst.renderer_pixel_voxel_chunk_x = src.renderer_pixel_voxel_chunk_x;
  dst.renderer_pixel_voxel_chunk_y = src.renderer_pixel_voxel_chunk_y;
  dst.renderer_pixel_voxel_chunk_z = src.renderer_pixel_voxel_chunk_z;
  dst.renderer_pixel_voxel_chunk_nonair = src.renderer_pixel_voxel_chunk_nonair;
  dst.renderer_pixel_voxel_chunk_mdi_index_count = src.renderer_pixel_voxel_chunk_mdi_index_count;
  dst.renderer_pixel_voxel_chunk_mdi_visible_index_count = src.renderer_pixel_voxel_chunk_mdi_visible_index_count;
  dst.renderer_pixel_voxel_chunk_gpu_slot_quad_count = src.renderer_pixel_voxel_chunk_gpu_slot_quad_count;
  dst.renderer_pixel_voxel_chunk_source_index_count = src.renderer_pixel_voxel_chunk_source_index_count;
  dst.renderer_pixel_voxel_chunk_work_owner_flags = src.renderer_pixel_voxel_chunk_work_owner_flags;
  dst.renderer_pixel_opaque_chunk_x = src.renderer_pixel_opaque_chunk_x;
  dst.renderer_pixel_opaque_chunk_y = src.renderer_pixel_opaque_chunk_y;
  dst.renderer_pixel_opaque_chunk_z = src.renderer_pixel_opaque_chunk_z;
  dst.renderer_pixel_opaque_chunk_nonair = src.renderer_pixel_opaque_chunk_nonair;
  dst.renderer_pixel_opaque_source_index_count = src.renderer_pixel_opaque_source_index_count;
  dst.renderer_pixel_opaque_packed_light_quad_count = src.renderer_pixel_opaque_packed_light_quad_count;
  dst.renderer_pixel_opaque_vertex_light_block_id = src.renderer_pixel_opaque_vertex_light_block_id;
  dst.renderer_pixel_opaque_vertex_light_face_index = src.renderer_pixel_opaque_vertex_light_face_index;
  dst.renderer_pixel_opaque_vertex_light_distance = src.renderer_pixel_opaque_vertex_light_distance;
  dst.renderer_pixel_opaque_vertex_sky_light = src.renderer_pixel_opaque_vertex_sky_light;
  dst.renderer_pixel_opaque_vertex_block_light = src.renderer_pixel_opaque_vertex_block_light;
  dst.renderer_pixel_opaque_vertex_light_preview = src.renderer_pixel_opaque_vertex_light_preview;
  dst.renderer_pixel_opaque_mdi_index_count = src.renderer_pixel_opaque_mdi_index_count;
  dst.renderer_pixel_opaque_mdi_visible_index_count = src.renderer_pixel_opaque_mdi_visible_index_count;
  dst.relight_queue_index = src.relight_queue_index;
  dst.relight_queue_size = src.relight_queue_size;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.relight_owner_flags = src.relight_owner_flags;
  dst.renderer_pixel_voxel_chunk_mdi_command_count = src.renderer_pixel_voxel_chunk_mdi_command_count;
  dst.renderer_pixel_voxel_chunk_mdi_visible_command_count = src.renderer_pixel_voxel_chunk_mdi_visible_command_count;
  dst.renderer_pixel_primary_depth_steps = src.renderer_pixel_primary_depth_steps;
  dst.sample_kind = src.sample_kind;
  dst.renderer_gpu_resident_marker = src.renderer_gpu_resident_marker;
  dst.renderer_texture_ready = src.renderer_texture_ready;
  dst.renderer_pixel_stencil_index = src.renderer_pixel_stencil_index;
  dst.renderer_pixel_fog_state_valid = src.renderer_pixel_fog_state_valid;
  dst.renderer_pixel_fog_enabled = src.renderer_pixel_fog_enabled;
  dst.renderer_pixel_air_fog_enabled = src.renderer_pixel_air_fog_enabled;
  dst.renderer_pixel_fog_horizontal = src.renderer_pixel_fog_horizontal;
  dst.renderer_pixel_underwater_fog_enabled = src.renderer_pixel_underwater_fog_enabled;
  dst.renderer_pixel_underwater_fog_submerged = src.renderer_pixel_underwater_fog_submerged;
  dst.renderer_pixel_probe_trigger_flags = src.renderer_pixel_probe_trigger_flags;
  dst.renderer_pixel_marker_visible = src.renderer_pixel_marker_visible;
  dst.renderer_pixel_surface_valid = src.renderer_pixel_surface_valid;
}

inline void UnpackCompactPixelProbeCorePart1(VisualBlackTraceRecord &dst, const CompactPixelProbeRecord &src)
{
  dst.renderer_pixel_surface_z = src.renderer_pixel_surface_z;
  dst.renderer_pixel_opaque_surface_x = src.renderer_pixel_opaque_surface_x;
  dst.renderer_pixel_opaque_surface_y = src.renderer_pixel_opaque_surface_y;
  dst.renderer_pixel_opaque_surface_z = src.renderer_pixel_opaque_surface_z;
  dst.renderer_pixel_voxel_known_air_steps = src.renderer_pixel_voxel_known_air_steps;
  dst.renderer_pixel_voxel_unloaded_x = src.renderer_pixel_voxel_unloaded_x;
  dst.renderer_pixel_voxel_unloaded_y = src.renderer_pixel_voxel_unloaded_y;
  dst.renderer_pixel_voxel_unloaded_z = src.renderer_pixel_voxel_unloaded_z;
  dst.renderer_pixel_voxel_unloaded_chunk_x = src.renderer_pixel_voxel_unloaded_chunk_x;
  dst.renderer_pixel_voxel_unloaded_chunk_y = src.renderer_pixel_voxel_unloaded_chunk_y;
  dst.renderer_pixel_voxel_unloaded_chunk_z = src.renderer_pixel_voxel_unloaded_chunk_z;
  dst.renderer_pixel_voxel_unloaded_distance = src.renderer_pixel_voxel_unloaded_distance;
  dst.renderer_pixel_voxel_hit_x = src.renderer_pixel_voxel_hit_x;
  dst.renderer_pixel_voxel_hit_y = src.renderer_pixel_voxel_hit_y;
  dst.renderer_pixel_voxel_hit_z = src.renderer_pixel_voxel_hit_z;
  dst.renderer_pixel_voxel_hit_block_id = src.renderer_pixel_voxel_hit_block_id;
  dst.renderer_pixel_voxel_previous_block_id = src.renderer_pixel_voxel_previous_block_id;
  dst.renderer_pixel_voxel_hit_distance = src.renderer_pixel_voxel_hit_distance;
  dst.renderer_pixel_voxel_face_source_distance = src.renderer_pixel_voxel_face_source_distance;
  dst.renderer_pixel_voxel_mesh_ray_distance = src.renderer_pixel_voxel_mesh_ray_distance;
  dst.renderer_pixel_voxel_mesh_ray_projected_x = src.renderer_pixel_voxel_mesh_ray_projected_x;
  dst.renderer_pixel_voxel_mesh_ray_projected_y = src.renderer_pixel_voxel_mesh_ray_projected_y;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth = src.renderer_pixel_voxel_mesh_ray_projected_depth;
  dst.renderer_pixel_voxel_mesh_ray_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth_delta = src.renderer_pixel_voxel_mesh_ray_projected_depth_delta;
  dst.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x = src.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x;
  dst.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y = src.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y;
  dst.renderer_pixel_voxel_mesh_ray_edge_margin = src.renderer_pixel_voxel_mesh_ray_edge_margin;
  dst.renderer_pixel_voxel_face_gpu_index_count = src.renderer_pixel_voxel_face_gpu_index_count;
  dst.renderer_pixel_voxel_face_gpu_instances = src.renderer_pixel_voxel_face_gpu_instances;
  dst.renderer_pixel_voxel_face_texture_id = src.renderer_pixel_voxel_face_texture_id;
  dst.renderer_pixel_opaque_hit_distance = src.renderer_pixel_opaque_hit_distance;
  dst.renderer_pixel_voxel_chunk_x = src.renderer_pixel_voxel_chunk_x;
  dst.renderer_pixel_voxel_chunk_y = src.renderer_pixel_voxel_chunk_y;
  dst.renderer_pixel_voxel_chunk_z = src.renderer_pixel_voxel_chunk_z;
  dst.renderer_pixel_voxel_chunk_nonair = src.renderer_pixel_voxel_chunk_nonair;
  dst.renderer_pixel_voxel_chunk_mdi_index_count = src.renderer_pixel_voxel_chunk_mdi_index_count;
  dst.renderer_pixel_voxel_chunk_mdi_visible_index_count = src.renderer_pixel_voxel_chunk_mdi_visible_index_count;
  dst.renderer_pixel_voxel_chunk_gpu_slot_quad_count = src.renderer_pixel_voxel_chunk_gpu_slot_quad_count;
  dst.renderer_pixel_voxel_chunk_source_index_count = src.renderer_pixel_voxel_chunk_source_index_count;
  dst.renderer_pixel_voxel_chunk_work_owner_flags = src.renderer_pixel_voxel_chunk_work_owner_flags;
  dst.renderer_pixel_opaque_chunk_x = src.renderer_pixel_opaque_chunk_x;
  dst.renderer_pixel_opaque_chunk_y = src.renderer_pixel_opaque_chunk_y;
  dst.renderer_pixel_opaque_chunk_z = src.renderer_pixel_opaque_chunk_z;
  dst.renderer_pixel_opaque_chunk_nonair = src.renderer_pixel_opaque_chunk_nonair;
  dst.renderer_pixel_opaque_source_index_count = src.renderer_pixel_opaque_source_index_count;
  dst.renderer_pixel_opaque_packed_light_quad_count = src.renderer_pixel_opaque_packed_light_quad_count;
  dst.renderer_pixel_opaque_vertex_light_block_id = src.renderer_pixel_opaque_vertex_light_block_id;
  dst.renderer_pixel_opaque_vertex_light_face_index = src.renderer_pixel_opaque_vertex_light_face_index;
  dst.renderer_pixel_opaque_vertex_light_distance = src.renderer_pixel_opaque_vertex_light_distance;
  dst.renderer_pixel_opaque_vertex_sky_light = src.renderer_pixel_opaque_vertex_sky_light;
  dst.renderer_pixel_opaque_vertex_block_light = src.renderer_pixel_opaque_vertex_block_light;
  dst.renderer_pixel_opaque_vertex_light_preview = src.renderer_pixel_opaque_vertex_light_preview;
  dst.renderer_pixel_opaque_mdi_index_count = src.renderer_pixel_opaque_mdi_index_count;
  dst.renderer_pixel_opaque_mdi_visible_index_count = src.renderer_pixel_opaque_mdi_visible_index_count;
  dst.relight_queue_index = src.relight_queue_index;
  dst.relight_queue_size = src.relight_queue_size;
  dst.mesh_dirty_queue_index = src.mesh_dirty_queue_index;
  dst.mesh_dirty_queue_size = src.mesh_dirty_queue_size;
  dst.mesh_work_owner_flags = src.mesh_work_owner_flags;
  dst.relight_owner_flags = src.relight_owner_flags;
  dst.renderer_pixel_voxel_chunk_mdi_command_count = src.renderer_pixel_voxel_chunk_mdi_command_count;
  dst.renderer_pixel_voxel_chunk_mdi_visible_command_count = src.renderer_pixel_voxel_chunk_mdi_visible_command_count;
  dst.renderer_pixel_primary_depth_steps = src.renderer_pixel_primary_depth_steps;
  dst.sample_kind = src.sample_kind;
  dst.renderer_gpu_resident_marker = src.renderer_gpu_resident_marker;
  dst.renderer_texture_ready = src.renderer_texture_ready;
  dst.renderer_pixel_stencil_index = src.renderer_pixel_stencil_index;
  dst.renderer_pixel_fog_state_valid = src.renderer_pixel_fog_state_valid;
  dst.renderer_pixel_fog_enabled = src.renderer_pixel_fog_enabled;
  dst.renderer_pixel_air_fog_enabled = src.renderer_pixel_air_fog_enabled;
  dst.renderer_pixel_fog_horizontal = src.renderer_pixel_fog_horizontal;
  dst.renderer_pixel_underwater_fog_enabled = src.renderer_pixel_underwater_fog_enabled;
  dst.renderer_pixel_underwater_fog_submerged = src.renderer_pixel_underwater_fog_submerged;
  dst.renderer_pixel_probe_trigger_flags = src.renderer_pixel_probe_trigger_flags;
  dst.renderer_pixel_marker_visible = src.renderer_pixel_marker_visible;
  dst.renderer_pixel_surface_valid = src.renderer_pixel_surface_valid;
}

inline void PackCompactPixelProbeCorePart2(CompactPixelProbeRecord &dst, const VisualBlackTraceRecord &src)
{
  dst.renderer_pixel_opaque_surface_valid = src.renderer_pixel_opaque_surface_valid;
  dst.renderer_pixel_voxel_ray_state = src.renderer_pixel_voxel_ray_state;
  dst.renderer_pixel_voxel_ray_gap = src.renderer_pixel_voxel_ray_gap;
  dst.renderer_pixel_voxel_entry_face = src.renderer_pixel_voxel_entry_face;
  dst.renderer_pixel_voxel_face_source_valid = src.renderer_pixel_voxel_face_source_valid;
  dst.renderer_pixel_voxel_mesh_ray_intersects = src.renderer_pixel_voxel_mesh_ray_intersects;
  dst.renderer_pixel_voxel_mesh_ray_interior = src.renderer_pixel_voxel_mesh_ray_interior;
  dst.renderer_pixel_voxel_mesh_ray_gap = src.renderer_pixel_voxel_mesh_ray_gap;
  dst.renderer_pixel_voxel_mesh_ray_projected_valid = src.renderer_pixel_voxel_mesh_ray_projected_valid;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass = src.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass;
  dst.renderer_pixel_voxel_face_batch_ref = src.renderer_pixel_voxel_face_batch_ref;
  dst.renderer_pixel_voxel_face_gpu_command = src.renderer_pixel_voxel_face_gpu_command;
  dst.renderer_pixel_voxel_face_gpu_pooled = src.renderer_pixel_voxel_face_gpu_pooled;
  dst.renderer_pixel_voxel_face_texture_ready = src.renderer_pixel_voxel_face_texture_ready;
  dst.renderer_pixel_voxel_chunk_pending_light = src.renderer_pixel_voxel_chunk_pending_light;
  dst.renderer_pixel_voxel_chunk_relight_queue_kind = src.renderer_pixel_voxel_chunk_relight_queue_kind;
  dst.renderer_pixel_voxel_chunk_flow_ticket_flags = src.renderer_pixel_voxel_chunk_flow_ticket_flags;
  dst.renderer_pixel_voxel_chunk_has_settled_light = src.renderer_pixel_voxel_chunk_has_settled_light;
  dst.renderer_pixel_voxel_chunk_render_flags = src.renderer_pixel_voxel_chunk_render_flags;
  dst.renderer_pixel_voxel_chunk_ref_flags = src.renderer_pixel_voxel_chunk_ref_flags;
  dst.renderer_pixel_voxel_chunk_dirty_queue_kind = src.renderer_pixel_voxel_chunk_dirty_queue_kind;
  dst.renderer_pixel_voxel_chunk_demand_has_active_attempt = src.renderer_pixel_voxel_chunk_demand_has_active_attempt;
  dst.renderer_pixel_voxel_chunk_demand_active_stage = src.renderer_pixel_voxel_chunk_demand_active_stage;
  dst.renderer_pixel_opaque_light_source_kind = src.renderer_pixel_opaque_light_source_kind;
  dst.renderer_pixel_primary_stages = src.renderer_pixel_primary_stages;
  dst.renderer_pixel_opaque_source_candidate_chunks = src.renderer_pixel_opaque_source_candidate_chunks;
  dst.renderer_pixel_opaque_source_neighbor_matches = src.renderer_pixel_opaque_source_neighbor_matches;
  dst.renderer_pixel_opaque_source_neighbor_recovered = src.renderer_pixel_opaque_source_neighbor_recovered;
  dst.renderer_pixel_opaque_packed_light_payload_valid = src.renderer_pixel_opaque_packed_light_payload_valid;
  dst.renderer_pixel_opaque_vertex_light_valid = src.renderer_pixel_opaque_vertex_light_valid;
  dst.renderer_pixel_opaque_preview_shader_override = src.renderer_pixel_opaque_preview_shader_override;
  dst.renderer_pixel_opaque_live_face_light_valid = src.renderer_pixel_opaque_live_face_light_valid;
  dst.renderer_pixel_opaque_live_face_light_packed = src.renderer_pixel_opaque_live_face_light_packed;
  dst.renderer_pixel_opaque_live_face_light_source = src.renderer_pixel_opaque_live_face_light_source;
  dst.renderer_pixel_opaque_ref_flags = src.renderer_pixel_opaque_ref_flags;
  dst.renderer_pixel_opaque_drawable = src.renderer_pixel_opaque_drawable;
  dst.renderer_pixel_opaque_draw_ready = src.renderer_pixel_opaque_draw_ready;
  dst.renderer_pixel_opaque_live_gpu = src.renderer_pixel_opaque_live_gpu;
  dst.renderer_pixel_opaque_mdi_resident_pass_flags = src.renderer_pixel_opaque_mdi_resident_pass_flags;
  dst.renderer_pixel_opaque_mdi_visible_pass_flags = src.renderer_pixel_opaque_mdi_visible_pass_flags;
  dst.renderer_pixel_opaque_stale_light_remesh_pending = src.renderer_pixel_opaque_stale_light_remesh_pending;
  dst.relight_queue_kind = src.relight_queue_kind;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  dst.column_flow_ticket_flags = src.column_flow_ticket_flags;
  dst.column_emerge_stage = src.column_emerge_stage;
}

inline void UnpackCompactPixelProbeCorePart2(VisualBlackTraceRecord &dst, const CompactPixelProbeRecord &src)
{
  dst.renderer_pixel_opaque_surface_valid = src.renderer_pixel_opaque_surface_valid;
  dst.renderer_pixel_voxel_ray_state = src.renderer_pixel_voxel_ray_state;
  dst.renderer_pixel_voxel_ray_gap = src.renderer_pixel_voxel_ray_gap;
  dst.renderer_pixel_voxel_entry_face = src.renderer_pixel_voxel_entry_face;
  dst.renderer_pixel_voxel_face_source_valid = src.renderer_pixel_voxel_face_source_valid;
  dst.renderer_pixel_voxel_mesh_ray_intersects = src.renderer_pixel_voxel_mesh_ray_intersects;
  dst.renderer_pixel_voxel_mesh_ray_interior = src.renderer_pixel_voxel_mesh_ray_interior;
  dst.renderer_pixel_voxel_mesh_ray_gap = src.renderer_pixel_voxel_mesh_ray_gap;
  dst.renderer_pixel_voxel_mesh_ray_projected_valid = src.renderer_pixel_voxel_mesh_ray_projected_valid;
  dst.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass = src.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass;
  dst.renderer_pixel_voxel_face_batch_ref = src.renderer_pixel_voxel_face_batch_ref;
  dst.renderer_pixel_voxel_face_gpu_command = src.renderer_pixel_voxel_face_gpu_command;
  dst.renderer_pixel_voxel_face_gpu_pooled = src.renderer_pixel_voxel_face_gpu_pooled;
  dst.renderer_pixel_voxel_face_texture_ready = src.renderer_pixel_voxel_face_texture_ready;
  dst.renderer_pixel_voxel_chunk_pending_light = src.renderer_pixel_voxel_chunk_pending_light;
  dst.renderer_pixel_voxel_chunk_relight_queue_kind = src.renderer_pixel_voxel_chunk_relight_queue_kind;
  dst.renderer_pixel_voxel_chunk_flow_ticket_flags = src.renderer_pixel_voxel_chunk_flow_ticket_flags;
  dst.renderer_pixel_voxel_chunk_has_settled_light = src.renderer_pixel_voxel_chunk_has_settled_light;
  dst.renderer_pixel_voxel_chunk_render_flags = src.renderer_pixel_voxel_chunk_render_flags;
  dst.renderer_pixel_voxel_chunk_ref_flags = src.renderer_pixel_voxel_chunk_ref_flags;
  dst.renderer_pixel_voxel_chunk_dirty_queue_kind = src.renderer_pixel_voxel_chunk_dirty_queue_kind;
  dst.renderer_pixel_voxel_chunk_demand_has_active_attempt = src.renderer_pixel_voxel_chunk_demand_has_active_attempt;
  dst.renderer_pixel_voxel_chunk_demand_active_stage = src.renderer_pixel_voxel_chunk_demand_active_stage;
  dst.renderer_pixel_opaque_light_source_kind = src.renderer_pixel_opaque_light_source_kind;
  dst.renderer_pixel_primary_stages = src.renderer_pixel_primary_stages;
  dst.renderer_pixel_opaque_source_candidate_chunks = src.renderer_pixel_opaque_source_candidate_chunks;
  dst.renderer_pixel_opaque_source_neighbor_matches = src.renderer_pixel_opaque_source_neighbor_matches;
  dst.renderer_pixel_opaque_source_neighbor_recovered = src.renderer_pixel_opaque_source_neighbor_recovered;
  dst.renderer_pixel_opaque_packed_light_payload_valid = src.renderer_pixel_opaque_packed_light_payload_valid;
  dst.renderer_pixel_opaque_vertex_light_valid = src.renderer_pixel_opaque_vertex_light_valid;
  dst.renderer_pixel_opaque_preview_shader_override = src.renderer_pixel_opaque_preview_shader_override;
  dst.renderer_pixel_opaque_live_face_light_valid = src.renderer_pixel_opaque_live_face_light_valid;
  dst.renderer_pixel_opaque_live_face_light_packed = src.renderer_pixel_opaque_live_face_light_packed;
  dst.renderer_pixel_opaque_live_face_light_source = src.renderer_pixel_opaque_live_face_light_source;
  dst.renderer_pixel_opaque_ref_flags = src.renderer_pixel_opaque_ref_flags;
  dst.renderer_pixel_opaque_drawable = src.renderer_pixel_opaque_drawable;
  dst.renderer_pixel_opaque_draw_ready = src.renderer_pixel_opaque_draw_ready;
  dst.renderer_pixel_opaque_live_gpu = src.renderer_pixel_opaque_live_gpu;
  dst.renderer_pixel_opaque_mdi_resident_pass_flags = src.renderer_pixel_opaque_mdi_resident_pass_flags;
  dst.renderer_pixel_opaque_mdi_visible_pass_flags = src.renderer_pixel_opaque_mdi_visible_pass_flags;
  dst.renderer_pixel_opaque_stale_light_remesh_pending = src.renderer_pixel_opaque_stale_light_remesh_pending;
  dst.relight_queue_kind = src.relight_queue_kind;
  dst.mesh_dirty_queue_kind = src.mesh_dirty_queue_kind;
  dst.column_flow_ticket_flags = src.column_flow_ticket_flags;
  dst.column_emerge_stage = src.column_emerge_stage;
}

inline CompactPixelProbeRecord PackCompactPixelProbeRecord(
    const VisualBlackTraceRecord &src)
{
  CompactPixelProbeRecord dst{};
  PackCompactPixelProbeCorePart0(dst, src);
  PackCompactPixelProbeCorePart1(dst, src);
  PackCompactPixelProbeCorePart2(dst, src);
  if (HasPixelProbeRareExtras(src))
  {
    dst.RareExtras = std::make_unique<PixelProbeRareExtras>(
        PackPixelProbeRareExtras(src));
  }
  return dst;
}

inline VisualBlackTraceRecord UnpackCompactPixelProbeRecord(
    const CompactPixelProbeRecord &src)
{
  VisualBlackTraceRecord dst{};
  UnpackCompactPixelProbeCorePart0(dst, src);
  UnpackCompactPixelProbeCorePart1(dst, src);
  UnpackCompactPixelProbeCorePart2(dst, src);
  if (src.RareExtras)
  {
    UnpackPixelProbeRareExtrasPart0(dst, *src.RareExtras);
    UnpackPixelProbeRareExtrasPart1(dst, *src.RareExtras);
  }
  return dst;
}

template <typename T>
inline size_t ExtraAllocatedBytes(const T &) noexcept
{
  return 0;
}

inline size_t ExtraAllocatedBytes(const CompactPixelProbeRecord &r) noexcept
{
  return r.RareExtras ? sizeof(PixelProbeRareExtras) : 0;
}

} // namespace trace_compact
} // namespace cutum

#endif
