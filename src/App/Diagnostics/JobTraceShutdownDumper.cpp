#include "App/Diagnostics/FrameMetricsSnapshot.h"

#include <iomanip>

namespace cutum
{
namespace perf_detail
{
namespace
{

// The desktop bound probe validates uUseSurfaceSectionLight on the
// current program. Both preview branches in fshader_greedy require it off.
// Keep the independent world policy bit for mesh lifecycle diagnostics.
template <class Record>
bool PhysicalPreviewBypassed(const Record &r)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return false;
#else
  const auto &e = r.renderer_pixel_opaque_bound_field;
  return e.requested && e.captured && e.valid && e.cpu_matches &&
         e.frame_epoch == r.frame_epoch && e.world_epoch != 0 &&
         e.world_epoch == r.renderer_pixel_opaque_world_epoch &&
         e.field_incarnation && e.geometry_incarnation && e.program &&
         r.renderer_pixel_opaque_vertex_light_preview == 0;
#endif
}

const char *ResolveVisualBlackTraceKind(uint8_t sample_kind)
{
  const char *trace_kind = "visual_black_trace";
  switch (sample_kind)
  {
  case 1:
    return "focus_slice_trace";
  case 2:
    return "view_draw_gate_trace";
  case 3:
    return "draw_gate_relight_trace";
  case 4:
  case 6:
    return "mesh_schedule_trace";
  case 5:
    return "draw_gate_repair_scan_trace";
  case 7:
    return "mesh_repair_trace";
  case 8:
    return "view_frustum_coverage_trace";
  case 9:
    return "renderer_pixel_probe";
  case 10:
    return "screen_ray_candidate_trace";
  case 11:
    return "mesh_watched_schedule_trace";
  case 12:
    return "camera_band_no_drawable_peak_slice_trace";
  case 13:
    return "camera_band_unowned_peak_slice_trace";
  case 14:
    return "first_mesh_frontier_trace";
  case 15:
    return "view_frustum_probe_summary";
  case 16:
    return "camera_band_peak_render_probe";
  case 17:
    return "renderer_gpu_draw_state_probe";
  case 18:
    return "camera_band_peak_scheduler_trace";
  case 20:
    return "focus_terrain_incomplete_trace";
  case 21:
    return "first_mesh_ingress_trace";
  case 22:
    return "first_mesh_completion_trace";
  default:
    return trace_kind;
  }
}

bool TryWriteFrustumAndPeakProbes(std::ostream &out,
                                  const VisualBlackTraceRecord &r)
{
  if (r.sample_kind == 15)
  {
    // Emit a row even when the exact geometric-frustum census finds no
    // non-air chunk. Absence of candidate examples must not look like
    // absence of a probe.
    out << "{\"kind\":\"view_frustum_probe_summary\""
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"camera_x\":" << r.camera_x
           << ",\"camera_y\":" << r.camera_y
           << ",\"camera_z\":" << r.camera_z
           << ",\"resident_non_air_chunk_count\":"
           << r.renderer_cpu_index_count
           << ",\"exact_frustum_candidate_count\":"
           << r.renderer_gpu_quad_count << ",\"sampled_candidate_count\":"
           << r.renderer_mdi_command_count
           << ",\"sampled_drawable_count\":"
           << r.renderer_mdi_visible_command_count
           << ",\"camera_band_no_drawable_peak_count\":"
           << r.frustum_peak_no_drawable_slice_count
           << ",\"camera_band_no_drawable_peak_in_frustum_count\":"
           << r.frustum_peak_no_drawable_in_view_count
           << ",\"camera_band_unowned_peak_count\":"
           << r.frustum_peak_unowned_slice_count
           << ",\"camera_band_unowned_peak_in_frustum_count\":"
           << r.frustum_peak_unowned_in_view_count
           << ",\"pixel_probe_active\":"
           << ((r.flags & 1u) != 0 ? "true" : "false") << "}\n";
    return true;
  }
  if (r.sample_kind == 16)
  {
    // One compact row per retained camera-band peak slice. This joins
    // exact render submission state to a conservative projected AABB.
    out << "{\"kind\":\"camera_band_peak_render_probe\""
           << ",\"frame_epoch\":" << r.frame_epoch << ",\"peak_kind\":"
           << static_cast<int>(r.camera_band_peak_kind)
           << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
           << ",\"cz\":" << r.cz << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"camera_x\":" << r.camera_x
           << ",\"camera_y\":" << r.camera_y
           << ",\"camera_z\":" << r.camera_z << ",\"target_resident\":"
           << static_cast<int>(r.renderer_target_resident)
           << ",\"non_air_blocks\":" << r.non_air_blocks
           << ",\"chunk_content_revision\":" << r.chunk_content_revision
           << ",\"incarnation\":" << r.incarnation
           << ",\"world_epoch\":" << r.world_epoch
           << ",\"mesh_revision\":" << r.mesh_revision
           << ",\"exact_frustum_intersects\":"
           << static_cast<int>(r.renderer_exact_frustum_intersects)
           << ",\"screen_rect_valid\":"
           << static_cast<int>(r.renderer_projected_screen_rect_valid)
           << ",\"projected_corner_count\":"
           << static_cast<int>(r.renderer_projected_corner_count)
           << ",\"viewport\":[" << r.renderer_viewport_width << ','
           << r.renderer_viewport_height << ']' << ",\"screen_rect\":["
           << r.renderer_projected_screen_min_x << ','
           << r.renderer_projected_screen_min_y << ','
           << r.renderer_projected_screen_max_x << ','
           << r.renderer_projected_screen_max_y << ']'
           << ",\"renderer_state\":" << static_cast<int>(r.focus_state)
           << ",\"drawable\":" << ((r.renderer_gate_flags & 1u) ? 1 : 0)
           << ",\"mesh_satisfying\":"
           << ((r.renderer_gate_flags & (1u << 1)) ? 1 : 0)
           << ",\"live_gpu_mesh\":"
           << ((r.renderer_gate_flags & (1u << 2)) ? 1 : 0)
           << ",\"cpu_draw_ref\":"
           << ((r.renderer_gate_flags & (1u << 3)) ? 1 : 0)
           << ",\"render_ready_ref\":"
           << ((r.renderer_gate_flags & (1u << 4)) ? 1 : 0)
           << ",\"packed_draw_ref\":"
           << ((r.renderer_gate_flags & (1u << 5)) ? 1 : 0)
           << ",\"draw_gate_ready\":"
           << static_cast<int>(r.draw_gate_ready)
           << ",\"stable_published_face_debt\":"
           << static_cast<int>(r.stable_published_face_debt)
           << ",\"runtime_cull_visible\":"
           << static_cast<int>(r.renderer_runtime_cull_visible)
           << ",\"column_draw_ok\":"
           << static_cast<int>(r.renderer_column_draw_ok)
           << ",\"gpu_resident_marker\":"
           << static_cast<int>(r.renderer_gpu_resident_marker)
           << ",\"gpu_slot_quad_count\":"
           << r.renderer_gpu_slot_quad_count
           << ",\"mdi_resident_pass_flags\":"
           << static_cast<int>(r.renderer_mdi_resident_pass_flags)
           << ",\"mdi_visible_pass_flags\":"
           << static_cast<int>(r.renderer_mdi_visible_pass_flags)
           << ",\"mdi_command_count\":" << r.renderer_mdi_command_count
           << ",\"mdi_visible_command_count\":"
           << r.renderer_mdi_visible_command_count
           << ",\"mdi_index_count\":" << r.renderer_mdi_index_count
           << ",\"mdi_visible_index_count\":"
           << r.renderer_mdi_visible_index_count << "}\n";
    return true;
  }
  return false;
}

bool TryWriteDrawWitnessProbes(std::ostream &out,
                               const VisualBlackTraceRecord &r)
{
  if (r.sample_kind == 17)
  {
    out << "{\"kind\":\"renderer_gpu_draw_state_probe\""
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"camera_x\":" << r.camera_x
           << ",\"camera_y\":" << r.camera_y
           << ",\"camera_z\":" << r.camera_z << ",\"chunk\":[" << r.cx
           << ',' << r.cy << ',' << r.cz << "]"
           << ",\"block\":[" << r.renderer_pixel_voxel_hit_x << ','
           << r.renderer_pixel_voxel_hit_y << ','
           << r.renderer_pixel_voxel_hit_z << ','
           << r.renderer_pixel_voxel_hit_block_id << ']'
           << ",\"batch_index\":"
           << r.renderer_pixel_voxel_mesh_ray_gpu_batch_index
           << ",\"command_slot\":"
           << r.renderer_pixel_voxel_mesh_ray_gpu_command_slot;
    WriteGpuDrawStateJson(out, r);
    out << "}\n";
    return true;
  }
  if (r.sample_kind == 19)
  {
    out
        << "{\"kind\":\"fluid_draw_witness\""
        << ",\"frame_epoch\":" << r.frame_epoch
        << ",\"camera_x\":" << r.camera_x
        << ",\"camera_y\":" << r.camera_y
        << ",\"camera_z\":" << r.camera_z << ",\"chunk\":[" << r.cx << ','
        << r.cy << ',' << r.cz << ']' << ",\"valid\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_valid)
        << ",\"pass\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_pass)
        << ",\"pass_ordinal\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_pass_ordinal)
        << ",\"submit_path\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_submit_path)
        << ",\"use_mdi\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_use_mdi)
        << ",\"pooled\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_pooled)
        << ",\"block_id\":" << r.renderer_fluid_draw_witness_block_id
        << ",\"pool_vbo\":" << r.renderer_fluid_draw_witness_pool_vbo
        << ",\"pool_ebo\":" << r.renderer_fluid_draw_witness_pool_ebo
        << ",\"pool_live_vbo\":"
        << r.renderer_fluid_draw_witness_pool_live_vbo
        << ",\"pool_live_ebo\":"
        << r.renderer_fluid_draw_witness_pool_live_ebo
        << ",\"vbo\":" << r.renderer_fluid_draw_witness_vbo
        << ",\"ebo\":" << r.renderer_fluid_draw_witness_ebo
        << ",\"vbo_is_buffer\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_vbo_is_buffer)
        << ",\"ebo_is_buffer\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_ebo_is_buffer)
        << ",\"vbo_bytes\":" << r.renderer_fluid_draw_witness_vbo_bytes
        << ",\"ebo_bytes\":" << r.renderer_fluid_draw_witness_ebo_bytes
        << ",\"vbo_bind_error\":"
        << r.renderer_fluid_draw_witness_vbo_bind_error
        << ",\"ebo_bind_error\":"
        << r.renderer_fluid_draw_witness_ebo_bind_error
        << ",\"vbo_query_error\":"
        << r.renderer_fluid_draw_witness_vbo_query_error
        << ",\"ebo_query_error\":"
        << r.renderer_fluid_draw_witness_ebo_query_error
        << ",\"gl_error_after_submit\":"
        << r.renderer_fluid_draw_witness_gl_error_after_submit
        << ",\"vao\":" << r.renderer_fluid_draw_witness_vao
        << ",\"array_buffer\":"
        << r.renderer_fluid_draw_witness_array_buffer
        << ",\"element_buffer\":"
        << r.renderer_fluid_draw_witness_element_buffer
        << ",\"draw_framebuffer\":"
        << r.renderer_fluid_draw_witness_draw_framebuffer
        << ",\"stencil_test\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_stencil_test)
        << ",\"stencil_func\":"
        << r.renderer_fluid_draw_witness_stencil_func
        << ",\"stencil_ref\":"
        << r.renderer_fluid_draw_witness_stencil_ref
        << ",\"stencil_value_mask\":"
        << r.renderer_fluid_draw_witness_stencil_value_mask
        << ",\"stencil_write_mask\":"
        << r.renderer_fluid_draw_witness_stencil_write_mask
        << ",\"stencil_fail\":"
        << r.renderer_fluid_draw_witness_stencil_fail
        << ",\"stencil_depth_fail\":"
        << r.renderer_fluid_draw_witness_stencil_depth_fail
        << ",\"stencil_depth_pass\":"
        << r.renderer_fluid_draw_witness_stencil_depth_pass
        << ",\"depth_test\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_depth_test)
        << ",\"depth_func\":" << r.renderer_fluid_draw_witness_depth_func
        << ",\"depth_write\":"
        << static_cast<int>(r.renderer_fluid_draw_witness_depth_write)
        << ",\"color_write_mask\":"
        << static_cast<int>(
               r.renderer_fluid_draw_witness_color_write_mask)
        << "}\n";
    return true;
  }
  return false;
}

bool TryWritePeakScheduleAndFlowProbes(std::ostream &out,
                                       const VisualBlackTraceRecord &r,
                                       const char *trace_kind)
{
  if (r.sample_kind == 18)
  {
    out << "{\"kind\":\"camera_band_peak_scheduler_trace\""
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"world_epoch\":" << r.world_epoch << ",\"cx\":" << r.cx
           << ",\"cy\":" << r.cy << ",\"cz\":" << r.cz
           << ",\"peak_kind\":"
           << static_cast<int>(r.camera_band_peak_kind) << ",\"phase\":"
           << static_cast<int>(r.camera_band_peak_schedule_phase)
           << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"incarnation\":" << r.incarnation
           << ",\"non_air_blocks\":" << r.non_air_blocks
           << ",\"mesh_revision\":" << r.mesh_revision
           << ",\"published_geom_rev\":" << r.published_geom_rev
           << ",\"desired_geom_rev\":" << r.desired_geom_rev
           << ",\"attempt_id\":" << r.attempt_id
           << ",\"active_stage\":" << static_cast<int>(r.active_stage)
           << ",\"mesh_dirty_queue_kind\":"
           << static_cast<int>(r.mesh_dirty_queue_kind)
           << ",\"mesh_dirty_queue_index\":" << r.mesh_dirty_queue_index
           << ",\"mesh_dirty_queue_size\":" << r.mesh_dirty_queue_size
           << ",\"mesh_dirty_queue_age_frames\":"
           << r.mesh_dirty_queue_age_frames
           << ",\"mesh_work_owner_flags\":" << r.mesh_work_owner_flags
           << ",\"flags\":" << r.flags
           << ",\"cause\":" << static_cast<int>(r.cause)
           << ",\"mesh_snapshot_defer_reason\":"
           << static_cast<int>(r.mesh_snapshot_defer_reason)
           << ",\"mesh_enqueue_reject_reason\":"
           << static_cast<int>(r.mesh_enqueue_reject_reason)
           << ",\"frontier_horiz_distance_chunks\":"
           << r.frontier_horiz_distance_chunks
           << ",\"frontier_vertical_distance_chunks\":"
           << r.frontier_vertical_distance_chunks
           << ",\"frontier_max_schedule\":" << r.frontier_max_schedule
           << ",\"frontier_first_mesh_cap_base\":"
           << r.frontier_first_mesh_cap_base
           << ",\"frontier_first_mesh_cap\":" << r.frontier_first_mesh_cap
           << ",\"frontier_pre_first_mesh_limit\":"
           << r.frontier_pre_first_mesh_limit
           << ",\"frontier_scheduled_this_tick\":"
           << r.frontier_scheduled_this_tick
           << ",\"frontier_pipeline_inflight\":"
           << r.frontier_pipeline_inflight
           << ",\"frontier_pipeline_cap\":" << r.frontier_pipeline_cap
           << ",\"frontier_soft_defer\":" << r.frontier_soft_defer
           << ",\"frontier_snapshot_ms\":" << r.frontier_snapshot_ms
           << ",\"frontier_snapshot_budget_ms\":"
           << r.frontier_snapshot_budget_ms
           << ",\"frontier_tick_elapsed_ms\":"
           << r.frontier_tick_elapsed_ms
           << ",\"frontier_tick_budget_ms\":" << r.frontier_tick_budget_ms
           << ",\"frontier_snapshot_credits_left\":"
           << r.frontier_snapshot_credits_left
           << ",\"frontier_first_mesh_capture_reserve_left\":"
           << r.frontier_first_mesh_capture_reserve_left
           << ",\"frontier_snapshot_time_defers\":"
           << r.frontier_snapshot_time_defers
           << ",\"frontier_snapshot_refresh_defers\":"
           << r.frontier_snapshot_refresh_defers
           << ",\"frontier_snapshot_missing_band_defers\":"
           << r.frontier_snapshot_missing_band_defers
           << ",\"frontier_snapshot_dependency_defers\":"
           << r.frontier_snapshot_dependency_defers
           << ",\"frontier_snapshot_publication_defers\":"
           << r.frontier_snapshot_publication_defers
           << ",\"frontier_snapshot_store_commit_defers\":"
           << r.frontier_snapshot_store_commit_defers
           << ",\"renderer_target_resident\":"
           << static_cast<int>(r.renderer_target_resident) << "}\n";
    return true;
  }
  if (r.sample_kind == 20)
  {
    out << "{\"kind\":\"focus_terrain_incomplete_trace\""
           << ",\"cx\":" << r.cx << ",\"cz\":" << r.cz
           << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"terrain_age_frames\":" << r.mesh_dirty_queue_age_frames
           << ",\"terrain_emerge_stage\":"
           << static_cast<int>(r.column_emerge_stage)
           << ",\"terrain_desired_stage\":" << r.desired_geom_rev
           << ",\"terrain_pending_stage\":"
           << static_cast<int>(r.active_stage)
           << ",\"terrain_pending_token\":" << r.attempt_id
           << ",\"terrain_record_flags\":" << r.flags << "}\n";
    return true;
  }
  if (r.sample_kind == 21 || r.sample_kind == 22)
  {
    out << "{\"kind\":\"" << trace_kind << "\""
           << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
           << ",\"cz\":" << r.cz << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"horiz_distance_chunks\":"
           << r.frontier_horiz_distance_chunks
           << ",\"vertical_distance_chunks\":"
           << r.frontier_vertical_distance_chunks
           << ",\"queue_age_frames\":" << r.mesh_dirty_queue_age_frames
           << ",\"source_geom_rev\":" << r.desired_geom_rev
           << ",\"job_id\":" << r.attempt_id
           << ",\"latency_ms\":" << r.demand_attempt_age_ms << "}\n";
    return true;
  }
  return false;
}

bool TryWriteFrontierPeakAndScreenRayProbes(std::ostream &out,
                                            const VisualBlackTraceRecord &r,
                                            const char *trace_kind)
{
  if (r.sample_kind == 14)
  {
    // A bounded end-of-tick witness for an aged, nearby solid FirstMesh
    // ticket that still has no drawable. Keep this row compact because
    // it is emitted once per scheduler tick during opt-in flights.
    out << "{\"kind\":\"first_mesh_frontier_trace\""
           << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
           << ",\"cz\":" << r.cz << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"world_epoch\":" << r.world_epoch
           << ",\"incarnation\":" << r.incarnation
           << ",\"non_air_blocks\":" << r.non_air_blocks
           << ",\"mesh_dirty_queue_index\":" << r.mesh_dirty_queue_index
           << ",\"mesh_dirty_queue_size\":" << r.mesh_dirty_queue_size
           << ",\"mesh_dirty_queue_age_frames\":"
           << r.mesh_dirty_queue_age_frames
           << ",\"mesh_work_owner_flags\":" << r.mesh_work_owner_flags
           << ",\"mesh_revision\":" << r.mesh_revision
           << ",\"published_geom_rev\":" << r.published_geom_rev
           << ",\"published_light_rev\":" << r.published_light_rev
           << ",\"field_light_rev\":" << r.field_light_rev
           << ",\"attempt_id\":" << r.attempt_id
           << ",\"desired_geom_rev\":" << r.desired_geom_rev
           << ",\"desired_light_rev\":" << r.desired_light_rev
           << ",\"demand_published_geom_rev\":"
           << r.demand_published_geom_rev
           << ",\"demand_published_light_rev\":"
           << r.demand_published_light_rev
           << ",\"active_stage\":" << static_cast<int>(r.active_stage)
           << ",\"frontier_scan_limit\":" << r.frontier_scan_limit
           << ",\"frontier_focus_radius_chunks\":"
           << r.frontier_focus_radius_chunks
           << ",\"frontier_horiz_distance_chunks\":"
           << r.frontier_horiz_distance_chunks
           << ",\"frontier_vertical_distance_chunks\":"
           << r.frontier_vertical_distance_chunks
           << ",\"frontier_max_schedule\":" << r.frontier_max_schedule
           << ",\"frontier_first_mesh_cap_base\":"
           << r.frontier_first_mesh_cap_base
           << ",\"frontier_first_mesh_cap\":" << r.frontier_first_mesh_cap
           << ",\"frontier_pre_first_mesh_limit\":"
           << r.frontier_pre_first_mesh_limit
           << ",\"frontier_scheduled_this_tick\":"
           << r.frontier_scheduled_this_tick
           << ",\"frontier_pipeline_inflight\":"
           << r.frontier_pipeline_inflight
           << ",\"frontier_pipeline_cap\":" << r.frontier_pipeline_cap
           << ",\"frontier_soft_defer\":" << r.frontier_soft_defer
           << ",\"frontier_snapshot_ms\":" << r.frontier_snapshot_ms
           << ",\"frontier_snapshot_budget_ms\":"
           << r.frontier_snapshot_budget_ms
           << ",\"frontier_tick_elapsed_ms\":"
           << r.frontier_tick_elapsed_ms
           << ",\"frontier_tick_budget_ms\":" << r.frontier_tick_budget_ms
           << ",\"frontier_snapshot_credits_left\":"
           << r.frontier_snapshot_credits_left
           << ",\"frontier_first_mesh_capture_reserve_left\":"
           << r.frontier_first_mesh_capture_reserve_left
           << ",\"frontier_capture_credits_initial\":"
           << r.frontier_capture_credits_initial
           << ",\"frontier_snapshot_time_defers\":"
           << r.frontier_snapshot_time_defers
           << ",\"frontier_snapshot_refresh_defers\":"
           << r.frontier_snapshot_refresh_defers
           << ",\"frontier_snapshot_pipeline_bytes_defers\":"
           << r.frontier_snapshot_pipeline_bytes_defers
           << ",\"frontier_snapshot_missing_band_defers\":"
           << r.frontier_snapshot_missing_band_defers
           << ",\"frontier_snapshot_dependency_defers\":"
           << r.frontier_snapshot_dependency_defers
           << ",\"frontier_snapshot_publication_defers\":"
           << r.frontier_snapshot_publication_defers
           << ",\"frontier_snapshot_store_commit_defers\":"
           << r.frontier_snapshot_store_commit_defers << "}\n";
    return true;
  }
  if (r.sample_kind == 12 || r.sample_kind == 13)
  {
    // Peak snapshots are intentionally sparse and bounded. Emit only
    // the exact slice census and work-owner fields needed to explain the
    // high-water mark; the generic row repeats hundreds of unrelated
    // renderer fields for every slice.
    out << "{\"kind\":\"" << trace_kind << "\""
           << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
           << ",\"cz\":" << r.cz << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"camera_x\":" << r.camera_x
           << ",\"camera_y\":" << r.camera_y
           << ",\"camera_z\":" << r.camera_z
           << ",\"focus_state\":" << static_cast<int>(r.focus_state)
           << ",\"non_air_blocks\":" << r.non_air_blocks
           << ",\"camera_band_solid_no_drawable_n\":"
           << r.camera_band_solid_no_drawable_n
           << ",\"camera_band_solid_unowned_n\":"
           << r.camera_band_solid_unowned_n
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"world_epoch\":" << r.world_epoch
           << ",\"incarnation\":" << r.incarnation
           << ",\"demand_incarnation\":" << r.demand_incarnation
           << ",\"chunk_content_revision\":" << r.chunk_content_revision
           << ",\"mesh_revision\":" << r.mesh_revision
           << ",\"published_geom_rev\":" << r.published_geom_rev
           << ",\"published_light_rev\":" << r.published_light_rev
           << ",\"meshed_light_rev\":" << r.meshed_light_rev
           << ",\"field_light_rev\":" << r.field_light_rev
           << ",\"attempt_id\":" << r.attempt_id
           << ",\"active_stage\":" << static_cast<int>(r.active_stage)
           << ",\"desired_geom_rev\":" << r.desired_geom_rev
           << ",\"desired_light_rev\":" << r.desired_light_rev
           << ",\"demand_published_geom_rev\":"
           << r.demand_published_geom_rev
           << ",\"demand_published_light_rev\":"
           << r.demand_published_light_rev
           << ",\"mesh_dirty_queue_kind\":"
           << static_cast<int>(r.mesh_dirty_queue_kind)
           << ",\"mesh_dirty_queue_index\":" << r.mesh_dirty_queue_index
           << ",\"mesh_work_owner_flags\":" << r.mesh_work_owner_flags
           << ",\"relight_owner_flags\":" << r.relight_owner_flags
           << ",\"relight_queue_kind\":"
           << static_cast<int>(r.relight_queue_kind)
           << ",\"relight_queue_index\":" << r.relight_queue_index
           << ",\"column_flow_ticket_flags\":"
           << static_cast<int>(r.column_flow_ticket_flags)
           << ",\"flags\":" << r.flags << "}\n";
    return true;
  }
  if (r.sample_kind == 10)
  {
    // Screen-ray selection samples need only the ray, hit, and repair
    // decision. The generic VisualBlackTraceRecord serializer repeats
    // hundreds of unrelated renderer/light fields for each ray and
    // made a single flight trace hundreds of MiB.
    out << "{\"kind\":\"screen_ray_candidate_trace\""
           << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
           << ",\"cz\":" << r.cz << ",\"focus_cx\":" << r.focus_cx
           << ",\"focus_cz\":" << r.focus_cz
           << ",\"frame_epoch\":" << r.frame_epoch
           << ",\"screen_ray_x\":" << r.screen_ray_x
           << ",\"screen_ray_y\":" << r.screen_ray_y
           << ",\"screen_ray_origin_x\":" << r.screen_ray_origin_x
           << ",\"screen_ray_origin_y\":" << r.screen_ray_origin_y
           << ",\"screen_ray_origin_z\":" << r.screen_ray_origin_z
           << ",\"screen_ray_direction_x\":" << r.screen_ray_direction_x
           << ",\"screen_ray_direction_y\":" << r.screen_ray_direction_y
           << ",\"screen_ray_direction_z\":" << r.screen_ray_direction_z
           << ",\"screen_ray_distance\":" << r.screen_ray_distance
           << ",\"screen_ray_near_distance\":"
           << r.screen_ray_near_distance << ",\"screen_ray_perspective\":"
           << static_cast<int>(r.screen_ray_perspective)
           << ",\"screen_ray_block_x\":" << r.screen_ray_block_x
           << ",\"screen_ray_block_y\":" << r.screen_ray_block_y
           << ",\"screen_ray_block_z\":" << r.screen_ray_block_z
           << ",\"screen_ray_column\":"
           << static_cast<int>(r.screen_ray_column)
           << ",\"screen_ray_row\":" << static_cast<int>(r.screen_ray_row)
           << ",\"screen_ray_state\":"
           << static_cast<int>(r.screen_ray_state)
           << ",\"screen_ray_known_air_steps\":"
           << r.screen_ray_known_air_steps
           << ",\"screen_ray_in_focus_radius\":"
           << static_cast<int>(r.screen_ray_in_focus_radius)
           << ",\"screen_ray_in_height_band\":"
           << static_cast<int>(r.screen_ray_in_height_band)
           << ",\"screen_ray_mesh_satisfying\":"
           << static_cast<int>(r.screen_ray_mesh_satisfying)
           << ",\"screen_ray_geometry_debt\":"
           << static_cast<int>(r.screen_ray_geometry_debt)
           << ",\"screen_ray_repairable_geometry_debt\":"
           << static_cast<int>(r.screen_ray_repairable_geometry_debt)
           << ",\"screen_ray_light_debt\":"
           << static_cast<int>(r.screen_ray_light_debt)
           << ",\"screen_ray_needs_refresh\":"
           << static_cast<int>(r.screen_ray_needs_refresh)
           << ",\"screen_ray_candidate\":"
           << static_cast<int>(r.screen_ray_candidate)
           << ",\"screen_ray_selected\":"
           << static_cast<int>(r.screen_ray_selected) << "}\n";
    return true;
  }
  return false;
}

void WritePixelProbePartA(std::ostream &out, const VisualBlackTraceRecord &r)
{
  out << "{\"kind\":\"renderer_pixel_probe\""
         << ",\"renderer_pixel_light_trace_schema\":5"
         << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy
         << ",\"cz\":" << r.cz
         << ",\"sample_kind\":" << static_cast<int>(r.sample_kind)
         << ",\"focus_cx\":" << r.focus_cx
         << ",\"focus_cz\":" << r.focus_cz
         << ",\"camera_x\":" << r.camera_x
         << ",\"camera_y\":" << r.camera_y
         << ",\"camera_z\":" << r.camera_z
         << ",\"frame_epoch\":" << r.frame_epoch
         << ",\"renderer_pixel_sample_time_ms\":"
         << r.renderer_pixel_sample_time_ms
         << ",\"renderer_pixel_sample_steady_ms\":";
  const std::streamsize previous_precision = out.precision();
  out << std::setprecision(17) << r.renderer_pixel_sample_steady_ms
         << std::setprecision(previous_precision);
  out
      << ",\"world_epoch\":" << r.world_epoch
      << ",\"incarnation\":" << r.incarnation
      << ",\"renderer_pixel_probe_id\":" << r.renderer_pixel_probe_id
      << ",\"renderer_pixel_probe_trigger_flags\":"
      << static_cast<int>(r.renderer_pixel_probe_trigger_flags)
      << ",\"renderer_pixel_probe_event_frame_epoch\":"
      << r.renderer_pixel_probe_event_frame_epoch
      << ",\"renderer_pixel_x\":" << r.renderer_pixel_x
      << ",\"renderer_pixel_y\":" << r.renderer_pixel_y
      << ",\"renderer_pixel_rgba\":" << r.renderer_pixel_rgba
      << ",\"renderer_pixel_pretransparent_rgba\":"
      << r.renderer_pixel_pretransparent_rgba
      << ",\"renderer_pixel_stencil_index\":"
      << static_cast<int>(r.renderer_pixel_stencil_index)
      << ",\"renderer_pixel_pretransparent_depth\":"
      << r.renderer_pixel_pretransparent_depth
      << ",\"renderer_pixel_marker_mode\":"
      << (r.renderer_pixel_marker_visible != 2 ? "true" : "false")
      << ",\"renderer_pixel_marker_visible\":"
      << (r.renderer_pixel_marker_visible == 1 ? "true" : "false")
      << ",\"renderer_pixel_marker_coverage\":"
      << (r.renderer_pixel_marker_visible != 2
              ? static_cast<double>(r.renderer_pixel_surface_valid >>
                                    1u) /
                    127.0
              : -1.0)
      << ",\"renderer_pixel_shader_min_ambient\":"
      << r.renderer_pixel_shader_min_ambient
      << ",\"renderer_pixel_shader_day_factor\":"
      << r.renderer_pixel_shader_day_factor
      << ",\"renderer_pixel_shader_night_factor\":"
      << r.renderer_pixel_shader_night_factor
      << ",\"renderer_pixel_shader_sky_scale\":"
      << r.renderer_pixel_shader_sky_scale
      << ",\"renderer_pixel_shader_precipitation\":"
      << r.renderer_pixel_shader_precipitation
      << ",\"renderer_pixel_shader_wetness\":"
      << r.renderer_pixel_shader_wetness
      << ",\"renderer_pixel_shader_light_debug_mode\":"
      << r.renderer_pixel_shader_light_debug_mode
      << ",\"renderer_pixel_fog_state_valid\":"
      << static_cast<int>(r.renderer_pixel_fog_state_valid)
      << ",\"renderer_pixel_fog_enabled\":"
      << static_cast<int>(r.renderer_pixel_fog_enabled)
      << ",\"renderer_pixel_air_fog_enabled\":"
      << static_cast<int>(r.renderer_pixel_air_fog_enabled)
      << ",\"renderer_pixel_fog_horizontal\":"
      << static_cast<int>(r.renderer_pixel_fog_horizontal)
      << ",\"renderer_pixel_underwater_fog_enabled\":"
      << static_cast<int>(r.renderer_pixel_underwater_fog_enabled)
      << ",\"renderer_pixel_underwater_fog_submerged\":"
      << static_cast<int>(r.renderer_pixel_underwater_fog_submerged)
      << ",\"renderer_pixel_fog_submerged\":"
      << r.renderer_pixel_fog_submerged
      << ",\"renderer_pixel_fog_sy_valid\":"
      << r.renderer_pixel_fog_sy_valid
      << ",\"renderer_pixel_fog_sy\":" << r.renderer_pixel_fog_sy
      << ",\"renderer_pixel_fog_fragment_below\":"
      << r.renderer_pixel_fog_fragment_below
      << ",\"renderer_pixel_fog_factor\":"
      << r.renderer_pixel_fog_factor
      << ",\"renderer_pixel_fluid_face_neighbor_block\":"
      << r.renderer_pixel_fluid_face_neighbor_block
      << ",\"renderer_pixel_fluid_face_fluid_packed\":"
      << r.renderer_pixel_fluid_face_fluid_packed
      << ",\"renderer_pixel_camera_pos_x\":"
      << r.renderer_pixel_camera_pos_x
      << ",\"renderer_pixel_camera_pos_y\":"
      << r.renderer_pixel_camera_pos_y
      << ",\"renderer_pixel_camera_pos_z\":"
      << r.renderer_pixel_camera_pos_z
      << ",\"renderer_pixel_ray_origin_x\":"
      << r.renderer_pixel_ray_origin_x
      << ",\"renderer_pixel_ray_origin_y\":"
      << r.renderer_pixel_ray_origin_y
      << ",\"renderer_pixel_ray_origin_z\":"
      << r.renderer_pixel_ray_origin_z
      << ",\"renderer_pixel_ray_direction_x\":"
      << r.renderer_pixel_ray_direction_x
      << ",\"renderer_pixel_ray_direction_y\":"
      << r.renderer_pixel_ray_direction_y
      << ",\"renderer_pixel_ray_direction_z\":"
      << r.renderer_pixel_ray_direction_z
      << ",\"renderer_pixel_fog_start\":" << r.renderer_pixel_fog_start
      << ",\"renderer_pixel_fog_end\":" << r.renderer_pixel_fog_end
      << ",\"renderer_pixel_fog_min_blend\":"
      << r.renderer_pixel_fog_min_blend
      << ",\"renderer_pixel_fog_density\":"
      << r.renderer_pixel_fog_density
      << ",\"renderer_pixel_fog_env_multiplier\":"
      << r.renderer_pixel_fog_env_multiplier
      << ",\"renderer_pixel_fog_color_r\":"
      << r.renderer_pixel_fog_color_r
      << ",\"renderer_pixel_fog_color_g\":"
      << r.renderer_pixel_fog_color_g
      << ",\"renderer_pixel_fog_color_b\":"
      << r.renderer_pixel_fog_color_b
      << ",\"renderer_pixel_fog_target_color_r\":"
      << r.renderer_pixel_fog_target_color_r
      << ",\"renderer_pixel_fog_target_color_g\":"
      << r.renderer_pixel_fog_target_color_g
      << ",\"renderer_pixel_fog_target_color_b\":"
      << r.renderer_pixel_fog_target_color_b
      << ",\"renderer_pixel_underwater_fog_start\":"
      << r.renderer_pixel_underwater_fog_start
      << ",\"renderer_pixel_underwater_fog_end\":"
      << r.renderer_pixel_underwater_fog_end
      << ",\"renderer_pixel_underwater_fog_min_blend\":"
      << r.renderer_pixel_underwater_fog_min_blend
      << ",\"renderer_pixel_surface_valid\":"
      << static_cast<int>(r.renderer_pixel_surface_valid & 1u)
      << ",\"renderer_pixel_surface_x\":" << r.renderer_pixel_surface_x
      << ",\"renderer_pixel_surface_y\":" << r.renderer_pixel_surface_y
      << ",\"renderer_pixel_surface_z\":" << r.renderer_pixel_surface_z
      << ",\"renderer_pixel_opaque_surface_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_surface_valid)
      << ",\"renderer_pixel_opaque_surface_x\":"
      << r.renderer_pixel_opaque_surface_x
      << ",\"renderer_pixel_opaque_surface_y\":"
      << r.renderer_pixel_opaque_surface_y
      << ",\"renderer_pixel_opaque_surface_z\":"
      << r.renderer_pixel_opaque_surface_z
      << ",\"renderer_pixel_voxel_ray_state\":"
      << static_cast<int>(r.renderer_pixel_voxel_ray_state)
      << ",\"renderer_pixel_voxel_known_air_steps\":"
      << r.renderer_pixel_voxel_known_air_steps
      << ",\"renderer_pixel_voxel_ray_gap\":"
      << static_cast<int>(r.renderer_pixel_voxel_ray_gap)
      << ",\"renderer_pixel_voxel_unloaded_x\":"
      << r.renderer_pixel_voxel_unloaded_x
      << ",\"renderer_pixel_voxel_unloaded_y\":"
      << r.renderer_pixel_voxel_unloaded_y
      << ",\"renderer_pixel_voxel_unloaded_z\":"
      << r.renderer_pixel_voxel_unloaded_z
      << ",\"renderer_pixel_voxel_unloaded_chunk_x\":"
      << r.renderer_pixel_voxel_unloaded_chunk_x
      << ",\"renderer_pixel_voxel_unloaded_chunk_y\":"
      << r.renderer_pixel_voxel_unloaded_chunk_y
      << ",\"renderer_pixel_voxel_unloaded_chunk_z\":"
      << r.renderer_pixel_voxel_unloaded_chunk_z
      << ",\"renderer_pixel_voxel_unloaded_distance\":"
      << r.renderer_pixel_voxel_unloaded_distance
      << ",\"renderer_pixel_voxel_hit_x\":"
      << r.renderer_pixel_voxel_hit_x
      << ",\"renderer_pixel_voxel_hit_y\":"
      << r.renderer_pixel_voxel_hit_y
      << ",\"renderer_pixel_voxel_hit_z\":"
      << r.renderer_pixel_voxel_hit_z
      << ",\"renderer_pixel_voxel_hit_block_id\":"
      << r.renderer_pixel_voxel_hit_block_id
      << ",\"renderer_pixel_voxel_previous_block_id\":"
      << r.renderer_pixel_voxel_previous_block_id
      << ",\"renderer_pixel_voxel_entry_face\":"
      << static_cast<int>(r.renderer_pixel_voxel_entry_face)
      << ",\"renderer_pixel_voxel_hit_distance\":"
      << r.renderer_pixel_voxel_hit_distance
      << ",\"renderer_pixel_voxel_face_source_valid\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_source_valid)
      << ",\"renderer_pixel_voxel_face_source_distance\":"
      << r.renderer_pixel_voxel_face_source_distance
      << ",\"renderer_pixel_voxel_mesh_ray_intersects\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_intersects)
      << ",\"renderer_pixel_voxel_mesh_ray_interior\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_interior)
      << ",\"renderer_pixel_voxel_mesh_ray_gap\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gap)
      << ",\"renderer_pixel_voxel_mesh_ray_distance\":"
      << r.renderer_pixel_voxel_mesh_ray_distance
      << ",\"renderer_pixel_voxel_mesh_ray_projected_valid\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_projected_valid)
      << ",\"renderer_pixel_voxel_mesh_ray_projected_x\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_x
      << ",\"renderer_pixel_voxel_mesh_ray_projected_y\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_y
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_depth
      << ",\"renderer_pixel_voxel_mesh_ray_projected_delta_x\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_projected_delta_y\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_origin_projected_delta_x\":"
      << r.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_origin_projected_delta_y\":"
      << r.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_direction_projected_delta_"
         "x\":"
      << r.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_direction_projected_delta_"
         "y\":"
      << r.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth_delta\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_depth_delta
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth_would_"
         "pass\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass)
      << ",\"renderer_pixel_voxel_mesh_ray_edge_margin\":"
      << r.renderer_pixel_voxel_mesh_ray_edge_margin;
  WriteGpuDrawStateJson(out, r);
}

void WritePixelProbePartB(std::ostream &out, const VisualBlackTraceRecord &r)
{
  out
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_witness_attempted\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_batch_found\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_batch_found)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_compact_active\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_compact_active)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_command_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_command_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_indices_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_indices_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_indices_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_indices_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertices_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertices_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_vertices_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_batch_index\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_batch_index
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_slot\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_slot
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index0\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index0
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index1\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index1
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index2\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index2
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index0\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index0
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index1\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index1
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index2\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index2
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_count\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_count
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_instances\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_instances
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_first_index\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_first_index
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_"
         "delta\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta
      << ",\"renderer_pixel_voxel_face_batch_ref\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_batch_ref)
      << ",\"renderer_pixel_voxel_face_gpu_command\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_gpu_command)
      << ",\"renderer_pixel_voxel_face_gpu_pooled\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_gpu_pooled)
      << ",\"renderer_pixel_voxel_face_gpu_index_count\":"
      << r.renderer_pixel_voxel_face_gpu_index_count
      << ",\"renderer_pixel_voxel_face_gpu_instances\":"
      << r.renderer_pixel_voxel_face_gpu_instances
      << ",\"renderer_pixel_voxel_face_texture_ready\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_texture_ready)
      << ",\"renderer_pixel_voxel_face_texture_id\":"
      << r.renderer_pixel_voxel_face_texture_id
      << ",\"renderer_pixel_voxel_chunk_x\":"
      << r.renderer_pixel_voxel_chunk_x
      << ",\"renderer_pixel_voxel_chunk_y\":"
      << r.renderer_pixel_voxel_chunk_y
      << ",\"renderer_pixel_voxel_chunk_z\":"
      << r.renderer_pixel_voxel_chunk_z
      << ",\"renderer_pixel_voxel_chunk_pending_light\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_pending_light)
      << ",\"renderer_pixel_voxel_chunk_relight_queue_kind\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_relight_queue_kind)
      << ",\"renderer_pixel_voxel_chunk_flow_ticket_flags\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_flow_ticket_flags)
      << ",\"renderer_pixel_voxel_chunk_has_settled_light\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_has_settled_light)
      << ",\"renderer_pixel_voxel_chunk_settled_light_rev\":"
      << r.renderer_pixel_voxel_chunk_settled_light_rev
      << ",\"renderer_pixel_voxel_chunk_field_light_rev\":"
      << r.renderer_pixel_voxel_chunk_field_light_rev
      << ",\"renderer_pixel_voxel_chunk_nonair\":"
      << r.renderer_pixel_voxel_chunk_nonair
      << ",\"renderer_pixel_voxel_chunk_mesh_revision\":"
      << r.renderer_pixel_voxel_chunk_mesh_revision
      << ",\"renderer_pixel_voxel_chunk_published_geom_rev\":"
      << r.renderer_pixel_voxel_chunk_published_geom_rev
      << ",\"renderer_pixel_voxel_chunk_published_light_rev\":"
      << r.renderer_pixel_voxel_chunk_published_light_rev
      << ",\"renderer_pixel_voxel_chunk_render_flags\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_render_flags)
      << ",\"renderer_pixel_voxel_chunk_ref_flags\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_ref_flags)
      << ",\"renderer_pixel_voxel_chunk_mdi_command_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_command_count
      << ",\"renderer_pixel_voxel_chunk_mdi_visible_command_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_visible_command_count
      << ",\"renderer_pixel_voxel_chunk_mdi_index_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_index_count
      << ",\"renderer_pixel_voxel_chunk_mdi_visible_index_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_visible_index_count
      << ",\"renderer_pixel_voxel_chunk_gpu_slot_quad_count\":"
      << r.renderer_pixel_voxel_chunk_gpu_slot_quad_count
      << ",\"renderer_pixel_voxel_chunk_source_index_count\":"
      << r.renderer_pixel_voxel_chunk_source_index_count
      << ",\"renderer_pixel_voxel_chunk_packed_draw_selected\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_draw_selected)
      << ",\"renderer_pixel_voxel_chunk_packed_draw_path_ready\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_draw_path_ready)
      << ",\"renderer_pixel_voxel_chunk_packed_slot_present\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_slot_present)
      << ",\"renderer_pixel_voxel_chunk_packed_slice_ready\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_slice_ready)
      << ",\"renderer_pixel_voxel_chunk_packed_opaque_range_count\":"
      << r.renderer_pixel_voxel_chunk_packed_opaque_range_count
      << ",\"renderer_pixel_voxel_chunk_packed_texture_ready_range_"
         "count\":"
      << r.renderer_pixel_voxel_chunk_packed_texture_ready_range_count
      << ",\"renderer_pixel_voxel_chunk_packed_draw_call_count\":"
      << r.renderer_pixel_voxel_chunk_packed_draw_call_count
      << ",\"renderer_pixel_voxel_chunk_packed_drawn_quad_count\":"
      << r.renderer_pixel_voxel_chunk_packed_drawn_quad_count
      << ",\"renderer_pixel_voxel_chunk_packed_drawn_index_count\":"
      << r.renderer_pixel_voxel_chunk_packed_drawn_index_count
      << ",\"renderer_pixel_voxel_chunk_work_owner_flags\":"
      << r.renderer_pixel_voxel_chunk_work_owner_flags
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_kind\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_dirty_queue_kind)
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_age_frames\":"
      << r.renderer_pixel_voxel_chunk_dirty_queue_age_frames
      << ",\"renderer_pixel_voxel_chunk_demand_has_active_attempt\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_demand_has_active_attempt)
      << ",\"renderer_pixel_voxel_chunk_demand_active_stage\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_demand_active_stage)
      << ",\"renderer_pixel_voxel_chunk_demand_desired_geom_rev\":"
      << r.renderer_pixel_voxel_chunk_demand_desired_geom_rev
      << ",\"renderer_pixel_voxel_chunk_demand_desired_light_rev\":"
      << r.renderer_pixel_voxel_chunk_demand_desired_light_rev
      << ",\"renderer_pixel_fluid_triangle_match\":"
      << static_cast<int>(r.renderer_pixel_fluid_triangle_match)
      << ",\"renderer_pixel_ready_fluid_triangle_match\":"
      << static_cast<int>(r.renderer_pixel_ready_fluid_triangle_match)
      << ",\"renderer_pixel_fluid_triangle_distance\":"
      << r.renderer_pixel_fluid_triangle_distance
      << ",\"renderer_pixel_fluid_face_index\":"
      << r.renderer_pixel_fluid_face_index
      << ",\"renderer_pixel_fluid_block_id\":"
      << r.renderer_pixel_fluid_block_id
      << ",\"renderer_pixel_fluid_chunk_x\":" << r.cx
      << ",\"renderer_pixel_fluid_chunk_y\":" << r.cy
      << ",\"renderer_pixel_fluid_chunk_z\":" << r.cz
      << ",\"renderer_pixel_fluid_chunk_render_ready\":"
      << static_cast<int>(r.renderer_pixel_fluid_chunk_render_ready)
      << ",\"renderer_pixel_fluid_raw_ref_count\":"
      << r.renderer_pixel_fluid_raw_ref_count
      << ",\"renderer_pixel_fluid_ready_ref_count\":"
      << r.renderer_pixel_fluid_ready_ref_count
      << ",\"renderer_pixel_fluid_mdi_probe_checked\":"
      << static_cast<int>(r.renderer_pixel_fluid_mdi_probe_checked)
      << ",\"renderer_pixel_fluid_payload_check_attempted\":"
      << static_cast<int>(
             r.renderer_pixel_fluid_payload_check_attempted)
      << ",\"renderer_pixel_fluid_source_batch_index\":"
      << r.renderer_pixel_fluid_source_batch_index
      << ",\"renderer_pixel_fluid_gpu_batch_index\":"
      << r.renderer_pixel_fluid_gpu_batch_index
      << ",\"renderer_pixel_fluid_gpu_batch_vector_index\":"
      << r.renderer_pixel_fluid_gpu_batch_vector_index
      << ",\"renderer_pixel_fluid_gpu_compact_active\":"
      << static_cast<int>(r.renderer_pixel_fluid_gpu_compact_active)
      << ",\"renderer_pixel_fluid_gpu_vbo_byte_offset\":"
      << r.renderer_pixel_fluid_gpu_vbo_byte_offset
      << ",\"renderer_pixel_fluid_gpu_ebo_byte_offset\":"
      << r.renderer_pixel_fluid_gpu_ebo_byte_offset
      << ",\"renderer_pixel_fluid_gpu_vbo_buffer_bytes\":"
      << r.renderer_pixel_fluid_gpu_vbo_buffer_bytes
      << ",\"renderer_pixel_fluid_gpu_ebo_buffer_bytes\":"
      << r.renderer_pixel_fluid_gpu_ebo_buffer_bytes
      << ",\"renderer_pixel_fluid_source_vertex_count\":"
      << r.renderer_pixel_fluid_source_vertex_count
      << ",\"renderer_pixel_fluid_source_index_count\":"
      << r.renderer_pixel_fluid_source_index_count
      << ",\"renderer_pixel_fluid_gpu_vertex_count\":"
      << r.renderer_pixel_fluid_gpu_vertex_count
      << ",\"renderer_pixel_fluid_gpu_index_count\":"
      << r.renderer_pixel_fluid_gpu_index_count
      << ",\"renderer_pixel_fluid_gpu_index_count_gl\":"
      << r.renderer_pixel_fluid_gpu_index_count_gl
      << ",\"renderer_pixel_fluid_vertex_count_matches\":"
      << static_cast<int>(r.renderer_pixel_fluid_vertex_count_matches)
      << ",\"renderer_pixel_fluid_index_count_matches\":"
      << static_cast<int>(r.renderer_pixel_fluid_index_count_matches)
      << ",\"renderer_pixel_fluid_vertex_payload_matches\":"
      << static_cast<int>(r.renderer_pixel_fluid_vertex_payload_matches);
}

void WritePixelProbePartC(std::ostream &out, const VisualBlackTraceRecord &r)
{
  out
      << ",\"renderer_pixel_fluid_index_payload_matches\":"
      << static_cast<int>(r.renderer_pixel_fluid_index_payload_matches)
      << ",\"renderer_pixel_fluid_vertex_payload_readback_valid\":"
      << static_cast<int>(
             r.renderer_pixel_fluid_vertex_payload_readback_valid)
      << ",\"renderer_pixel_fluid_index_payload_readback_valid\":"
      << static_cast<int>(
             r.renderer_pixel_fluid_index_payload_readback_valid)
      << ",\"renderer_pixel_fluid_vertex_payload_first_mismatch_byte\":"
      << r.renderer_pixel_fluid_vertex_payload_first_mismatch_byte
      << ",\"renderer_pixel_fluid_index_payload_first_mismatch\":"
      << r.renderer_pixel_fluid_index_payload_first_mismatch
      << ",\"renderer_pixel_fluid_index_payload_source_value\":"
      << r.renderer_pixel_fluid_index_payload_source_value
      << ",\"renderer_pixel_fluid_index_payload_gpu_value\":"
      << r.renderer_pixel_fluid_index_payload_gpu_value
      << ",\"renderer_pixel_fluid_chunk_gate_flags\":"
      << r.renderer_gate_flags
      << ",\"renderer_pixel_fluid_chunk_gpu_resident\":"
      << static_cast<int>(r.renderer_gpu_resident_marker)
      << ",\"renderer_pixel_fluid_chunk_gpu_slot_quad_count\":"
      << r.renderer_gpu_slot_quad_count
      << ",\"renderer_pixel_fluid_chunk_mdi_resident_pass_flags\":"
      << static_cast<int>(r.renderer_mdi_resident_pass_flags)
      << ",\"renderer_pixel_fluid_chunk_mdi_visible_pass_flags\":"
      << static_cast<int>(r.renderer_mdi_visible_pass_flags)
      << ",\"renderer_pixel_fluid_chunk_mdi_command_count\":"
      << r.renderer_mdi_command_count
      << ",\"renderer_pixel_fluid_chunk_mdi_visible_command_count\":"
      << r.renderer_mdi_visible_command_count
      << ",\"renderer_pixel_fluid_chunk_mdi_first_block_id\":"
      << r.renderer_mdi_first_block_id
      << ",\"renderer_pixel_fluid_chunk_mdi_index_count\":"
      << r.renderer_mdi_index_count
      << ",\"renderer_pixel_fluid_chunk_mdi_visible_index_count\":"
      << r.renderer_mdi_visible_index_count
      << ",\"renderer_pixel_fluid_chunk_source_top_face_quads\":"
      << r.renderer_source_top_face_quads
      << ",\"renderer_pixel_fluid_chunk_texture_ready\":"
      << static_cast<int>(r.renderer_texture_ready)
      << ",\"renderer_pixel_fluid_chunk_mdi_payload_flags\":"
      << static_cast<int>(r.renderer_mdi_payload_flags)
      << ",\"renderer_pixel_fluid_chunk_mdi_command_flags\":"
      << static_cast<int>(r.renderer_mdi_command_flags)
      << ",\"renderer_mdi_command_instance_count\":"
      << r.renderer_mdi_command_instance_count
      << ",\"renderer_mdi_command_first_index\":"
      << r.renderer_mdi_command_first_index
      << ",\"renderer_mdi_command_base_vertex\":"
      << r.renderer_mdi_command_base_vertex
      << ",\"renderer_pixel_fluid_sky_light\":"
      << r.renderer_pixel_fluid_sky_light
      << ",\"renderer_pixel_fluid_block_light\":"
      << r.renderer_pixel_fluid_block_light
      << ",\"renderer_pixel_opaque_hit_distance\":"
      << r.renderer_pixel_opaque_hit_distance
      << ",\"renderer_pixel_opaque_chunk_x\":"
      << r.renderer_pixel_opaque_chunk_x
      << ",\"renderer_pixel_opaque_chunk_y\":"
      << r.renderer_pixel_opaque_chunk_y
      << ",\"renderer_pixel_opaque_chunk_z\":"
      << r.renderer_pixel_opaque_chunk_z
      << ",\"renderer_pixel_opaque_world_epoch\":"
      << r.renderer_pixel_opaque_world_epoch
      << ",\"renderer_pixel_opaque_incarnation\":"
      << r.renderer_pixel_opaque_incarnation
      << ",\"renderer_pixel_opaque_chunk_nonair\":"
      << r.renderer_pixel_opaque_chunk_nonair
      << ",\"renderer_pixel_opaque_chunk_content_revision\":"
      << r.renderer_pixel_opaque_chunk_content_revision
      << ",\"renderer_pixel_opaque_mesh_revision\":"
      << r.renderer_pixel_opaque_mesh_revision
      << ",\"renderer_pixel_opaque_published_geom_rev\":"
      << r.renderer_pixel_opaque_published_geom_rev
      << ",\"renderer_pixel_opaque_published_light_rev\":"
      << r.renderer_pixel_opaque_published_light_rev
      << ",\"renderer_pixel_opaque_meshed_light_rev\":"
      << r.renderer_pixel_opaque_meshed_light_rev
      << ",\"renderer_pixel_opaque_field_light_rev\":"
      << r.renderer_pixel_opaque_field_light_rev
      << ",\"renderer_pixel_opaque_field_incarnation\":"
      << r.renderer_pixel_opaque_field_incarnation
      << ",\"renderer_pixel_opaque_source_index_count\":"
      << r.renderer_pixel_opaque_source_index_count
      << ",\"renderer_pixel_primary_stages\":" << unsigned(r.renderer_pixel_primary_stages)
      << ",\"renderer_pixel_primary_depth_steps\":" << r.renderer_pixel_primary_depth_steps
      << ",\"renderer_pixel_opaque_light_source_kind\":"
      << static_cast<int>(r.renderer_pixel_opaque_light_source_kind)
      << ",\"renderer_pixel_opaque_bound_field\":"
      << r.renderer_pixel_opaque_bound_field
      << ",\"renderer_pixel_opaque_source_candidate_chunks\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_candidate_chunks)
      << ",\"renderer_pixel_opaque_source_neighbor_matches\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_neighbor_matches)
      << ",\"renderer_pixel_opaque_source_neighbor_recovered\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_neighbor_recovered)
      << ",\"renderer_pixel_opaque_packed_light_payload_valid\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_packed_light_payload_valid)
      << ",\"renderer_pixel_opaque_packed_light_quad_count\":"
      << r.renderer_pixel_opaque_packed_light_quad_count
      << ",\"renderer_pixel_opaque_vertex_light_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_vertex_light_valid)
      << ",\"renderer_pixel_opaque_vertex_light_block_id\":"
      << r.renderer_pixel_opaque_vertex_light_block_id
      << ",\"renderer_pixel_opaque_vertex_light_face_index\":"
      << r.renderer_pixel_opaque_vertex_light_face_index
      << ",\"renderer_pixel_opaque_vertex_light_distance\":"
      << r.renderer_pixel_opaque_vertex_light_distance
      << ",\"renderer_pixel_opaque_vertex_sky_light\":"
      << r.renderer_pixel_opaque_vertex_sky_light
      << ",\"renderer_pixel_opaque_vertex_block_light\":"
      << r.renderer_pixel_opaque_vertex_block_light
      << ",\"renderer_pixel_opaque_vertex_light_preview\":"
      << r.renderer_pixel_opaque_vertex_light_preview
      << ",\"renderer_pixel_surface_preview_shader_override\":"
      << ((r.renderer_gate_flags & (1u << 22)) != 0 ? 1 : 0)
      << ",\"renderer_pixel_opaque_physical_preview_bypassed\":"
      << (PhysicalPreviewBypassed(r) ? "true" : "false")

      << ",\"renderer_pixel_opaque_preview_shader_override\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_preview_shader_override)
      << ",\"renderer_pixel_opaque_live_face_light_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_face_light_valid)
      << ",\"renderer_pixel_opaque_live_face_light_packed\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_live_face_light_packed)
      << ",\"renderer_pixel_opaque_live_face_light_source\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_live_face_light_source)
      << ",\"renderer_pixel_opaque_demand_present\":"
      << static_cast<int>(r.renderer_pixel_opaque_demand_present)
      << ",\"renderer_pixel_opaque_demand_has_active_attempt\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_demand_has_active_attempt)
      << ",\"renderer_pixel_opaque_demand_has_settled_light\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_demand_has_settled_light)
      << ",\"renderer_pixel_opaque_demand_active_stage\":"
      << static_cast<int>(r.renderer_pixel_opaque_demand_active_stage)
      << ",\"renderer_pixel_opaque_demand_desired_geom_rev\":"
      << r.renderer_pixel_opaque_demand_desired_geom_rev
      << ",\"renderer_pixel_opaque_demand_published_geom_rev\":"
      << r.renderer_pixel_opaque_demand_published_geom_rev
      << ",\"renderer_pixel_opaque_demand_desired_light_rev\":"
      << r.renderer_pixel_opaque_demand_desired_light_rev
      << ",\"renderer_pixel_opaque_demand_published_light_rev\":"
      << r.renderer_pixel_opaque_demand_published_light_rev
      << ",\"renderer_pixel_opaque_demand_settled_light_rev\":"
      << r.renderer_pixel_opaque_demand_settled_light_rev
      << ",\"renderer_pixel_surface_demand_attempt_age_ms\":"
      << r.demand_attempt_age_ms
      << ",\"renderer_pixel_surface_demand_progress_age_ms\":"
      << r.demand_progress_age_ms
      << ",\"renderer_pixel_opaque_demand_attempt_age_ms\":"
      << r.renderer_pixel_opaque_demand_attempt_age_ms
      << ",\"renderer_pixel_opaque_demand_progress_age_ms\":"
      << r.renderer_pixel_opaque_demand_progress_age_ms
      << ",\"renderer_pixel_opaque_mesh_dirty_queue_kind\":"
      << static_cast<int>(r.mesh_dirty_queue_kind)
      << ",\"renderer_pixel_opaque_mesh_dirty_queue_index\":"
      << r.mesh_dirty_queue_index
      << ",\"renderer_pixel_opaque_mesh_dirty_queue_size\":"
      << r.mesh_dirty_queue_size
      << ",\"renderer_pixel_opaque_mesh_dirty_queue_age_frames\":"
      << r.mesh_dirty_queue_age_frames
      << ",\"renderer_pixel_opaque_mesh_work_owner_flags\":"
      << r.mesh_work_owner_flags
      << ",\"renderer_pixel_opaque_relight_owner_flags\":"
      << r.relight_owner_flags
      << ",\"renderer_pixel_opaque_relight_queue_kind\":"
      << static_cast<int>(r.relight_queue_kind)
      << ",\"renderer_pixel_opaque_relight_queue_index\":"
      << r.relight_queue_index
      << ",\"renderer_pixel_opaque_relight_queue_size\":"
      << r.relight_queue_size
      << ",\"renderer_pixel_opaque_column_emerge_stage\":"
      << static_cast<int>(r.column_emerge_stage)
      << ",\"renderer_pixel_opaque_ref_flags\":"
      << static_cast<int>(r.renderer_pixel_opaque_ref_flags)
      << ",\"renderer_pixel_opaque_drawable\":"
      << static_cast<int>(r.renderer_pixel_opaque_drawable)
      << ",\"renderer_pixel_opaque_draw_ready\":"
      << static_cast<int>(r.renderer_pixel_opaque_draw_ready)
      << ",\"renderer_pixel_opaque_live_gpu\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_gpu)
      << ",\"renderer_pixel_opaque_mdi_resident_pass_flags\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_mdi_resident_pass_flags)
      << ",\"renderer_pixel_opaque_mdi_visible_pass_flags\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_mdi_visible_pass_flags)
      << ",\"renderer_pixel_opaque_mdi_index_count\":"
      << r.renderer_pixel_opaque_mdi_index_count
      << ",\"renderer_pixel_opaque_mdi_visible_index_count\":"
      << r.renderer_pixel_opaque_mdi_visible_index_count
      << ",\"renderer_pixel_opaque_column_flow_ticket_flags\":"
      << static_cast<int>(r.column_flow_ticket_flags)
      << ",\"renderer_pixel_opaque_stale_light_remesh_pending\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_stale_light_remesh_pending)
      << "}\n";
}

void WriteGenericVisualBlackPartA(std::ostream &out,
                                  const VisualBlackTraceRecord &r,
                                  const char *trace_kind)
{
  out << "{\"kind\":\"" << trace_kind << "\""
         << ",\"cx\":" << r.cx << ",\"cy\":" << r.cy << ",\"cz\":" << r.cz
         << ",\"sample_kind\":" << static_cast<int>(r.sample_kind)
         << ",\"focus_state\":" << static_cast<int>(r.focus_state)
         << ",\"focus_column_visual_class\":"
         << static_cast<int>(r.focus_column_visual_class)
         << ",\"focus_column_terrain_complete\":"
         << static_cast<int>(r.focus_column_terrain_complete)
         << ",\"focus_column_in_unfinished_keys\":"
         << static_cast<int>(r.focus_column_in_unfinished_keys)
         << ",\"focus_cx\":" << r.focus_cx
         << ",\"focus_cz\":" << r.focus_cz
         << ",\"camera_x\":" << r.camera_x
         << ",\"camera_y\":" << r.camera_y
         << ",\"camera_z\":" << r.camera_z
         << ",\"non_air_blocks\":" << r.non_air_blocks
         << ",\"chunk_content_revision\":" << r.chunk_content_revision
         << ",\"mesh_revision\":" << r.mesh_revision
         << ",\"draw_gate_ready\":" << static_cast<int>(r.draw_gate_ready)
         << ",\"frame_epoch\":" << r.frame_epoch
         << ",\"world_epoch\":" << r.world_epoch
         << ",\"incarnation\":" << r.incarnation
         << ",\"demand_incarnation\":" << r.demand_incarnation
         << ",\"attempt_id\":" << r.attempt_id
         << ",\"desired_geom_rev\":" << r.desired_geom_rev
         << ",\"desired_light_rev\":" << r.desired_light_rev
         << ",\"desired_coverage_gen\":" << r.desired_coverage_gen
         << ",\"demand_published_geom_rev\":"
         << r.demand_published_geom_rev
         << ",\"demand_published_light_rev\":"
         << r.demand_published_light_rev
         << ",\"demand_published_coverage_gen\":"
         << r.demand_published_coverage_gen
         << ",\"settled_light_rev\":" << r.settled_light_rev
         << ",\"has_settled_light\":"
         << static_cast<int>(r.has_settled_light)
         << ",\"demand_attempt_age_ms\":" << r.demand_attempt_age_ms
         << ",\"demand_progress_age_ms\":" << r.demand_progress_age_ms
         << ",\"published_geom_rev\":" << r.published_geom_rev
         << ",\"published_light_rev\":" << r.published_light_rev
         << ",\"meshed_light_rev\":" << r.meshed_light_rev
         << ",\"field_light_rev\":" << r.field_light_rev
         << ",\"stale_sample_x\":" << r.stale_sample_x
         << ",\"stale_sample_y\":" << r.stale_sample_y
         << ",\"stale_sample_z\":" << r.stale_sample_z
         << ",\"stale_source_cx\":" << r.stale_source_cx
         << ",\"stale_source_cy\":" << r.stale_source_cy
         << ",\"stale_source_cz\":" << r.stale_source_cz
         << ",\"stale_source_incarnation\":" << r.stale_source_incarnation
         << ",\"stale_source_light_rev\":" << r.stale_source_light_rev
         << ",\"stale_face_index\":"
         << static_cast<int>(r.stale_face_index)
         << ",\"stale_sample_light\":"
         << static_cast<int>(r.stale_sample_light)
         << ",\"stale_sample_gpu_path\":"
         << static_cast<int>(r.stale_sample_gpu_path)
         << ",\"stale_mesh_halo_state\":"
         << static_cast<int>(r.stale_mesh_halo_state)
         << ",\"stale_mesh_cache_entry_present\":"
         << static_cast<int>(r.stale_mesh_cache_entry_present)
         << ",\"stale_mesh_halo_stamp_valid\":"
         << static_cast<int>(r.stale_mesh_halo_stamp_valid)
         << ",\"renderer_path\":" << static_cast<int>(r.renderer_path)
         << ",\"renderer_cpu_index_count\":" << r.renderer_cpu_index_count
         << ",\"renderer_gpu_quad_count\":" << r.renderer_gpu_quad_count
         << ",\"renderer_gate_flags\":" << r.renderer_gate_flags
         << ",\"renderer_runtime_cull_visible\":"
         << static_cast<int>(r.renderer_runtime_cull_visible)
         << ",\"renderer_mdi_resident_pass_flags\":"
         << static_cast<int>(r.renderer_mdi_resident_pass_flags)
         << ",\"renderer_mdi_visible_pass_flags\":"
         << static_cast<int>(r.renderer_mdi_visible_pass_flags)
         << ",\"renderer_gpu_resident_marker\":"
         << static_cast<int>(r.renderer_gpu_resident_marker)
         << ",\"renderer_mdi_command_count\":"
         << r.renderer_mdi_command_count
         << ",\"renderer_mdi_visible_command_count\":"
         << r.renderer_mdi_visible_command_count
         << ",\"renderer_mdi_first_block_id\":"
         << r.renderer_mdi_first_block_id
         << ",\"renderer_mdi_index_count\":" << r.renderer_mdi_index_count
         << ",\"renderer_mdi_visible_index_count\":"
         << r.renderer_mdi_visible_index_count
         << ",\"renderer_gpu_slot_quad_count\":"
         << r.renderer_gpu_slot_quad_count
         << ",\"renderer_source_vertex_count\":"
         << r.renderer_source_vertex_count
         << ",\"renderer_source_index_count\":"
         << r.renderer_source_index_count
         << ",\"renderer_source_top_face_quads\":"
         << r.renderer_source_top_face_quads
         << ",\"renderer_source_light_preview_vertices\":"
         << r.renderer_source_light_preview_vertices
         << ",\"renderer_source_face_mask\":"
         << static_cast<int>(r.renderer_source_face_mask)
         << ",\"renderer_texture_ready\":"
         << static_cast<int>(r.renderer_texture_ready)
         << ",\"renderer_mdi_payload_flags\":"
         << static_cast<int>(r.renderer_mdi_payload_flags)
         << ",\"renderer_mdi_command_flags\":"
         << static_cast<int>(r.renderer_mdi_command_flags)
         << ",\"renderer_mdi_command_instance_count\":"
         << r.renderer_mdi_command_instance_count
         << ",\"renderer_mdi_command_first_index\":"
         << r.renderer_mdi_command_first_index
         << ",\"renderer_mdi_command_base_vertex\":"
         << r.renderer_mdi_command_base_vertex
         << ",\"renderer_source_sky_light_min\":"
         << r.renderer_source_sky_light_min
         << ",\"renderer_source_sky_light_max\":"
         << r.renderer_source_sky_light_max
         << ",\"renderer_source_block_light_min\":"
         << r.renderer_source_block_light_min
         << ",\"renderer_source_block_light_max\":"
         << r.renderer_source_block_light_max
         << ",\"renderer_pixel_fluid_triangle_match\":"
         << static_cast<int>(r.renderer_pixel_fluid_triangle_match)
         << ",\"renderer_pixel_fluid_triangle_distance\":"
         << r.renderer_pixel_fluid_triangle_distance
         << ",\"renderer_pixel_fluid_face_index\":"
         << r.renderer_pixel_fluid_face_index
         << ",\"renderer_pixel_fluid_block_id\":"
         << r.renderer_pixel_fluid_block_id
         << ",\"renderer_pixel_fluid_sky_light\":"
         << r.renderer_pixel_fluid_sky_light
         << ",\"renderer_pixel_fluid_block_light\":"
         << r.renderer_pixel_fluid_block_light
         << ",\"renderer_pixel_fluid_light_preview\":"
         << r.renderer_pixel_fluid_light_preview
         << ",\"renderer_pixel_fluid_wetness\":"
         << r.renderer_pixel_fluid_wetness
         << ",\"renderer_pixel_probe_id\":" << r.renderer_pixel_probe_id
         << ",\"renderer_pixel_sample_time_ms\":"
         << r.renderer_pixel_sample_time_ms
         << ",\"renderer_pixel_sample_steady_ms\":";
  const std::streamsize previous_precision = out.precision();
  out << std::setprecision(17) << r.renderer_pixel_sample_steady_ms
         << std::setprecision(previous_precision);
  out
      << ",\"renderer_pixel_probe_trigger_flags\":"
      << static_cast<int>(r.renderer_pixel_probe_trigger_flags)
      << ",\"renderer_pixel_probe_event_frame_epoch\":"
      << r.renderer_pixel_probe_event_frame_epoch
      << ",\"renderer_pixel_x\":" << r.renderer_pixel_x
      << ",\"renderer_pixel_y\":" << r.renderer_pixel_y
      << ",\"renderer_pixel_rgba\":" << r.renderer_pixel_rgba
      << ",\"renderer_pixel_pretransparent_rgba\":"
      << r.renderer_pixel_pretransparent_rgba
      << ",\"renderer_pixel_stencil_index\":"
      << static_cast<int>(r.renderer_pixel_stencil_index)
      << ",\"renderer_pixel_pretransparent_depth\":"
      << r.renderer_pixel_pretransparent_depth
      << ",\"renderer_pixel_shader_min_ambient\":"
      << r.renderer_pixel_shader_min_ambient
      << ",\"renderer_pixel_shader_day_factor\":"
      << r.renderer_pixel_shader_day_factor
      << ",\"renderer_pixel_shader_night_factor\":"
      << r.renderer_pixel_shader_night_factor
      << ",\"renderer_pixel_shader_sky_scale\":"
      << r.renderer_pixel_shader_sky_scale
      << ",\"renderer_pixel_shader_precipitation\":"
      << r.renderer_pixel_shader_precipitation
      << ",\"renderer_pixel_shader_wetness\":"
      << r.renderer_pixel_shader_wetness
      << ",\"renderer_pixel_shader_light_debug_mode\":"
      << r.renderer_pixel_shader_light_debug_mode
      << ",\"renderer_pixel_marker_mode\":"
      << (r.renderer_pixel_marker_visible != 2 ? "true" : "false")
      << ",\"renderer_pixel_marker_visible\":"
      << (r.renderer_pixel_marker_visible == 1 ? "true" : "false")
      << ",\"renderer_pixel_marker_coverage\":"
      << (r.renderer_pixel_marker_visible != 2
              ? static_cast<double>(r.renderer_pixel_surface_valid >>
                                    1u) /
                    127.0
              : -1.0)
      << ",\"renderer_pixel_surface_valid\":"
      << static_cast<int>(r.renderer_pixel_surface_valid & 1u)
      << ",\"renderer_pixel_surface_x\":" << r.renderer_pixel_surface_x
      << ",\"renderer_pixel_surface_y\":" << r.renderer_pixel_surface_y
      << ",\"renderer_pixel_surface_z\":" << r.renderer_pixel_surface_z
      << ",\"renderer_pixel_opaque_surface_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_surface_valid)
      << ",\"renderer_pixel_opaque_surface_x\":"
      << r.renderer_pixel_opaque_surface_x
      << ",\"renderer_pixel_opaque_surface_y\":"
      << r.renderer_pixel_opaque_surface_y
      << ",\"renderer_pixel_opaque_surface_z\":"
      << r.renderer_pixel_opaque_surface_z
      << ",\"renderer_pixel_voxel_ray_state\":"
      << static_cast<int>(r.renderer_pixel_voxel_ray_state)
      << ",\"renderer_pixel_voxel_known_air_steps\":"
      << r.renderer_pixel_voxel_known_air_steps
      << ",\"renderer_pixel_voxel_ray_gap\":"
      << static_cast<int>(r.renderer_pixel_voxel_ray_gap)
      << ",\"renderer_pixel_voxel_unloaded_x\":"
      << r.renderer_pixel_voxel_unloaded_x
      << ",\"renderer_pixel_voxel_unloaded_y\":"
      << r.renderer_pixel_voxel_unloaded_y
      << ",\"renderer_pixel_voxel_unloaded_z\":"
      << r.renderer_pixel_voxel_unloaded_z
      << ",\"renderer_pixel_voxel_unloaded_chunk_x\":"
      << r.renderer_pixel_voxel_unloaded_chunk_x
      << ",\"renderer_pixel_voxel_unloaded_chunk_y\":"
      << r.renderer_pixel_voxel_unloaded_chunk_y
      << ",\"renderer_pixel_voxel_unloaded_chunk_z\":"
      << r.renderer_pixel_voxel_unloaded_chunk_z
      << ",\"renderer_pixel_voxel_unloaded_distance\":"
      << r.renderer_pixel_voxel_unloaded_distance
      << ",\"renderer_pixel_voxel_hit_x\":"
      << r.renderer_pixel_voxel_hit_x
      << ",\"renderer_pixel_voxel_hit_y\":"
      << r.renderer_pixel_voxel_hit_y
      << ",\"renderer_pixel_voxel_hit_z\":"
      << r.renderer_pixel_voxel_hit_z
      << ",\"renderer_pixel_voxel_hit_block_id\":"
      << r.renderer_pixel_voxel_hit_block_id
      << ",\"renderer_pixel_voxel_previous_block_id\":"
      << r.renderer_pixel_voxel_previous_block_id
      << ",\"renderer_pixel_voxel_entry_face\":"
      << static_cast<int>(r.renderer_pixel_voxel_entry_face)
      << ",\"renderer_pixel_voxel_hit_distance\":"
      << r.renderer_pixel_voxel_hit_distance
      << ",\"renderer_pixel_voxel_face_source_valid\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_source_valid)
      << ",\"renderer_pixel_voxel_face_source_distance\":"
      << r.renderer_pixel_voxel_face_source_distance
      << ",\"renderer_pixel_voxel_mesh_ray_intersects\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_intersects)
      << ",\"renderer_pixel_voxel_mesh_ray_interior\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_interior)
      << ",\"renderer_pixel_voxel_mesh_ray_gap\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gap)
      << ",\"renderer_pixel_voxel_mesh_ray_distance\":"
      << r.renderer_pixel_voxel_mesh_ray_distance
      << ",\"renderer_pixel_voxel_mesh_ray_projected_valid\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_projected_valid)
      << ",\"renderer_pixel_voxel_mesh_ray_projected_x\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_x
      << ",\"renderer_pixel_voxel_mesh_ray_projected_y\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_y
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_depth
      << ",\"renderer_pixel_voxel_mesh_ray_projected_delta_x\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_projected_delta_y\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_origin_projected_delta_x\":"
      << r.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_origin_projected_delta_y\":"
      << r.renderer_pixel_voxel_mesh_ray_origin_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_direction_projected_delta_x\":"
      << r.renderer_pixel_voxel_mesh_ray_direction_projected_delta_x
      << ",\"renderer_pixel_voxel_mesh_ray_direction_projected_delta_y\":"
      << r.renderer_pixel_voxel_mesh_ray_direction_projected_delta_y
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth_delta\":"
      << r.renderer_pixel_voxel_mesh_ray_projected_depth_delta
      << ",\"renderer_pixel_voxel_mesh_ray_projected_depth_would_pass\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_projected_depth_would_pass)
      << ",\"renderer_pixel_voxel_mesh_ray_edge_margin\":"
      << r.renderer_pixel_voxel_mesh_ray_edge_margin;
  WriteGpuDrawStateJson(out, r);
}

void WriteGenericVisualBlackPartB(std::ostream &out,
                                  const VisualBlackTraceRecord &r)
{
  out
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_witness_attempted\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_batch_found\":"
      << static_cast<int>(r.renderer_pixel_voxel_mesh_ray_gpu_batch_found)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_compact_active\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_compact_active)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_command_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_command_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_indices_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_indices_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_indices_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_indices_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertices_readable\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertices_match\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_mesh_ray_gpu_vertices_match)
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_batch_index\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_batch_index
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_slot\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_slot
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index0\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index0
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index1\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index1
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_source_index2\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_source_index2
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index0\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index0
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index1\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index1
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_actual_index2\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_actual_index2
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_count\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_count
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_instances\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_instances
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_first_index\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_first_index
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex
      << ",\"renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_"
         "delta\":"
      << r.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta
      << ",\"renderer_pixel_voxel_face_batch_ref\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_batch_ref)
      << ",\"renderer_pixel_voxel_face_gpu_command\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_gpu_command)
      << ",\"renderer_pixel_voxel_face_gpu_pooled\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_gpu_pooled)
      << ",\"renderer_pixel_voxel_face_gpu_index_count\":"
      << r.renderer_pixel_voxel_face_gpu_index_count
      << ",\"renderer_pixel_voxel_face_gpu_instances\":"
      << r.renderer_pixel_voxel_face_gpu_instances
      << ",\"renderer_pixel_voxel_face_texture_ready\":"
      << static_cast<int>(r.renderer_pixel_voxel_face_texture_ready)
      << ",\"renderer_pixel_voxel_face_texture_id\":"
      << r.renderer_pixel_voxel_face_texture_id
      << ",\"renderer_pixel_opaque_hit_distance\":"
      << r.renderer_pixel_opaque_hit_distance
      << ",\"renderer_pixel_voxel_chunk_x\":"
      << r.renderer_pixel_voxel_chunk_x
      << ",\"renderer_pixel_voxel_chunk_y\":"
      << r.renderer_pixel_voxel_chunk_y
      << ",\"renderer_pixel_voxel_chunk_z\":"
      << r.renderer_pixel_voxel_chunk_z
      << ",\"renderer_pixel_voxel_chunk_pending_light\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_pending_light)
      << ",\"renderer_pixel_voxel_chunk_async_relight_inflight\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_async_relight_inflight)
      << ",\"renderer_pixel_voxel_chunk_relight_queue_kind\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_relight_queue_kind)
      << ",\"renderer_pixel_voxel_chunk_relight_y_band_defined\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_relight_y_band_defined)
      << ",\"renderer_pixel_voxel_chunk_relight_queue_index\":"
      << r.renderer_pixel_voxel_chunk_relight_queue_index
      << ",\"renderer_pixel_voxel_chunk_relight_queue_size\":"
      << r.renderer_pixel_voxel_chunk_relight_queue_size
      << ",\"renderer_pixel_voxel_chunk_flow_ticket_flags\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_flow_ticket_flags)
      << ",\"renderer_pixel_voxel_chunk_defer_until_lit\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_defer_until_lit)
      << ",\"renderer_pixel_voxel_chunk_soft_defer_held\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_soft_defer_held)
      << ",\"renderer_pixel_voxel_chunk_has_settled_light\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_has_settled_light)
      << ",\"renderer_pixel_voxel_chunk_attempt_id\":"
      << r.renderer_pixel_voxel_chunk_attempt_id
      << ",\"renderer_pixel_voxel_chunk_settled_light_rev\":"
      << r.renderer_pixel_voxel_chunk_settled_light_rev
      << ",\"renderer_pixel_voxel_chunk_field_light_rev\":"
      << r.renderer_pixel_voxel_chunk_field_light_rev
      << ",\"renderer_pixel_voxel_chunk_nonair\":"
      << r.renderer_pixel_voxel_chunk_nonair
      << ",\"renderer_pixel_voxel_chunk_mesh_revision\":"
      << r.renderer_pixel_voxel_chunk_mesh_revision
      << ",\"renderer_pixel_voxel_chunk_published_geom_rev\":"
      << r.renderer_pixel_voxel_chunk_published_geom_rev
      << ",\"renderer_pixel_voxel_chunk_published_light_rev\":"
      << r.renderer_pixel_voxel_chunk_published_light_rev
      << ",\"renderer_pixel_voxel_chunk_render_flags\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_render_flags)
      << ",\"renderer_pixel_voxel_chunk_ref_flags\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_ref_flags)
      << ",\"renderer_pixel_voxel_chunk_column_reason\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_column_reason)
      << ",\"renderer_pixel_voxel_chunk_face_debt_mask\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_face_debt_mask)
      << ",\"renderer_pixel_voxel_chunk_mdi_command_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_command_count
      << ",\"renderer_pixel_voxel_chunk_mdi_visible_command_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_visible_command_count
      << ",\"renderer_pixel_voxel_chunk_mdi_index_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_index_count
      << ",\"renderer_pixel_voxel_chunk_mdi_visible_index_count\":"
      << r.renderer_pixel_voxel_chunk_mdi_visible_index_count
      << ",\"renderer_pixel_voxel_chunk_gpu_slot_quad_count\":"
      << r.renderer_pixel_voxel_chunk_gpu_slot_quad_count
      << ",\"renderer_pixel_voxel_chunk_source_index_count\":"
      << r.renderer_pixel_voxel_chunk_source_index_count
      << ",\"renderer_pixel_voxel_chunk_packed_draw_selected\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_draw_selected)
      << ",\"renderer_pixel_voxel_chunk_packed_draw_path_ready\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_draw_path_ready)
      << ",\"renderer_pixel_voxel_chunk_packed_slot_present\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_packed_slot_present)
      << ",\"renderer_pixel_voxel_chunk_packed_slice_ready\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_packed_slice_ready)
      << ",\"renderer_pixel_voxel_chunk_packed_opaque_range_count\":"
      << r.renderer_pixel_voxel_chunk_packed_opaque_range_count
      << ",\"renderer_pixel_voxel_chunk_packed_texture_ready_range_"
         "count\":"
      << r.renderer_pixel_voxel_chunk_packed_texture_ready_range_count
      << ",\"renderer_pixel_voxel_chunk_packed_draw_call_count\":"
      << r.renderer_pixel_voxel_chunk_packed_draw_call_count
      << ",\"renderer_pixel_voxel_chunk_packed_missing_texture_entry_"
         "count\":"
      << r.renderer_pixel_voxel_chunk_packed_missing_texture_entry_count
      << ",\"renderer_pixel_voxel_chunk_packed_zero_texture_id_range_"
         "count\":"
      << r.renderer_pixel_voxel_chunk_packed_zero_texture_id_range_count
      << ",\"renderer_pixel_voxel_chunk_packed_first_opaque_range_block_"
         "id\":"
      << r.renderer_pixel_voxel_chunk_packed_first_opaque_range_block_id
      << ",\"renderer_pixel_voxel_chunk_packed_first_missing_texture_"
         "block_id\":"
      << r.renderer_pixel_voxel_chunk_packed_first_missing_texture_block_id
      << ",\"renderer_pixel_voxel_chunk_packed_first_zero_texture_id_"
         "block_id\":"
      << r.renderer_pixel_voxel_chunk_packed_first_zero_texture_id_block_id
      << ",\"renderer_pixel_voxel_chunk_packed_slot_quad_count\":"
      << r.renderer_pixel_voxel_chunk_packed_slot_quad_count
      << ",\"renderer_pixel_voxel_chunk_packed_opaque_range_quad_count\":"
      << r.renderer_pixel_voxel_chunk_packed_opaque_range_quad_count
      << ",\"renderer_pixel_voxel_chunk_packed_drawn_quad_count\":"
      << r.renderer_pixel_voxel_chunk_packed_drawn_quad_count
      << ",\"renderer_pixel_voxel_chunk_packed_drawn_index_count\":"
      << r.renderer_pixel_voxel_chunk_packed_drawn_index_count
      << ",\"renderer_pixel_voxel_chunk_work_owner_flags\":"
      << r.renderer_pixel_voxel_chunk_work_owner_flags
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_kind\":"
      << static_cast<int>(r.renderer_pixel_voxel_chunk_dirty_queue_kind)
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_index\":"
      << r.renderer_pixel_voxel_chunk_dirty_queue_index
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_size\":"
      << r.renderer_pixel_voxel_chunk_dirty_queue_size
      << ",\"renderer_pixel_voxel_chunk_dirty_queue_age_frames\":"
      << r.renderer_pixel_voxel_chunk_dirty_queue_age_frames
      << ",\"renderer_pixel_voxel_chunk_scheduled_this_frame\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_scheduled_this_frame)
      << ",\"renderer_pixel_voxel_chunk_demand_has_active_attempt\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_demand_has_active_attempt)
      << ",\"renderer_pixel_voxel_chunk_demand_active_stage\":"
      << static_cast<int>(
             r.renderer_pixel_voxel_chunk_demand_active_stage)
      << ",\"renderer_pixel_voxel_chunk_demand_desired_geom_rev\":"
      << r.renderer_pixel_voxel_chunk_demand_desired_geom_rev
      << ",\"renderer_pixel_voxel_chunk_demand_desired_light_rev\":"
      << r.renderer_pixel_voxel_chunk_demand_desired_light_rev
      << ",\"renderer_pixel_opaque_chunk_x\":"
      << r.renderer_pixel_opaque_chunk_x
      << ",\"renderer_pixel_opaque_chunk_y\":"
      << r.renderer_pixel_opaque_chunk_y
      << ",\"renderer_pixel_opaque_chunk_z\":"
      << r.renderer_pixel_opaque_chunk_z
      << ",\"renderer_pixel_opaque_world_epoch\":"
      << r.renderer_pixel_opaque_world_epoch
      << ",\"renderer_pixel_opaque_incarnation\":"
      << r.renderer_pixel_opaque_incarnation
      << ",\"renderer_pixel_opaque_chunk_nonair\":"
      << r.renderer_pixel_opaque_chunk_nonair
      << ",\"renderer_pixel_opaque_chunk_content_revision\":"
      << r.renderer_pixel_opaque_chunk_content_revision
      << ",\"renderer_pixel_opaque_mesh_revision\":"
      << r.renderer_pixel_opaque_mesh_revision
      << ",\"renderer_pixel_opaque_published_geom_rev\":"
      << r.renderer_pixel_opaque_published_geom_rev
      << ",\"renderer_pixel_opaque_published_light_rev\":"
      << r.renderer_pixel_opaque_published_light_rev
      << ",\"renderer_pixel_opaque_meshed_light_rev\":"
      << r.renderer_pixel_opaque_meshed_light_rev
      << ",\"renderer_pixel_opaque_field_light_rev\":"
      << r.renderer_pixel_opaque_field_light_rev
      << ",\"renderer_pixel_opaque_field_incarnation\":"
      << r.renderer_pixel_opaque_field_incarnation
      << ",\"renderer_pixel_opaque_source_index_count\":"
      << r.renderer_pixel_opaque_source_index_count;
}

void WriteGenericVisualBlackPartC(std::ostream &out,
                                  const VisualBlackTraceRecord &r)
{
  out
      << ",\"renderer_pixel_primary_stages\":" << unsigned(r.renderer_pixel_primary_stages)
      << ",\"renderer_pixel_primary_depth_steps\":" << r.renderer_pixel_primary_depth_steps
      << ",\"renderer_pixel_opaque_light_source_kind\":"
      << static_cast<int>(r.renderer_pixel_opaque_light_source_kind)
      << ",\"renderer_pixel_opaque_bound_field\":"
      << r.renderer_pixel_opaque_bound_field
      << ",\"renderer_pixel_opaque_source_candidate_chunks\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_candidate_chunks)
      << ",\"renderer_pixel_opaque_source_neighbor_matches\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_neighbor_matches)
      << ",\"renderer_pixel_opaque_source_neighbor_recovered\":"
      << static_cast<unsigned>(
             r.renderer_pixel_opaque_source_neighbor_recovered)
      << ",\"renderer_pixel_opaque_packed_light_payload_valid\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_packed_light_payload_valid)
      << ",\"renderer_pixel_opaque_packed_light_quad_count\":"
      << r.renderer_pixel_opaque_packed_light_quad_count
      << ",\"renderer_pixel_opaque_vertex_light_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_vertex_light_valid)
      << ",\"renderer_pixel_opaque_vertex_light_block_id\":"
      << r.renderer_pixel_opaque_vertex_light_block_id
      << ",\"renderer_pixel_opaque_vertex_light_face_index\":"
      << r.renderer_pixel_opaque_vertex_light_face_index
      << ",\"renderer_pixel_opaque_vertex_light_distance\":"
      << r.renderer_pixel_opaque_vertex_light_distance
      << ",\"renderer_pixel_opaque_vertex_sky_light\":"
      << r.renderer_pixel_opaque_vertex_sky_light
      << ",\"renderer_pixel_opaque_vertex_block_light\":"
      << r.renderer_pixel_opaque_vertex_block_light
      << ",\"renderer_pixel_opaque_vertex_light_preview\":"
      << r.renderer_pixel_opaque_vertex_light_preview
      << ",\"renderer_pixel_surface_preview_shader_override\":"
      << ((r.renderer_gate_flags & (1u << 22)) != 0 ? 1 : 0)
      << ",\"renderer_pixel_opaque_physical_preview_bypassed\":"
      << (PhysicalPreviewBypassed(r) ? "true" : "false")

      << ",\"renderer_pixel_opaque_preview_shader_override\":"
      << static_cast<int>(r.renderer_pixel_opaque_preview_shader_override)
      << ",\"renderer_pixel_opaque_live_face_light_valid\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_face_light_valid)
      << ",\"renderer_pixel_opaque_live_face_light_packed\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_face_light_packed)
      << ",\"renderer_pixel_opaque_live_face_light_source\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_face_light_source)
      << ",\"renderer_pixel_opaque_demand_present\":"
      << static_cast<int>(r.renderer_pixel_opaque_demand_present)
      << ",\"renderer_pixel_opaque_demand_has_active_attempt\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_demand_has_active_attempt)
      << ",\"renderer_pixel_opaque_demand_has_settled_light\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_demand_has_settled_light)
      << ",\"renderer_pixel_opaque_demand_active_stage\":"
      << static_cast<int>(r.renderer_pixel_opaque_demand_active_stage)
      << ",\"renderer_pixel_opaque_demand_desired_light_rev\":"
      << r.renderer_pixel_opaque_demand_desired_light_rev
      << ",\"renderer_pixel_opaque_demand_published_light_rev\":"
      << r.renderer_pixel_opaque_demand_published_light_rev
      << ",\"renderer_pixel_opaque_demand_settled_light_rev\":"
      << r.renderer_pixel_opaque_demand_settled_light_rev
      << ",\"renderer_pixel_surface_demand_attempt_age_ms\":"
      << r.demand_attempt_age_ms
      << ",\"renderer_pixel_surface_demand_progress_age_ms\":"
      << r.demand_progress_age_ms
      << ",\"renderer_pixel_opaque_demand_attempt_age_ms\":"
      << r.renderer_pixel_opaque_demand_attempt_age_ms
      << ",\"renderer_pixel_opaque_demand_progress_age_ms\":"
      << r.renderer_pixel_opaque_demand_progress_age_ms
      << ",\"renderer_pixel_opaque_ref_flags\":"
      << static_cast<int>(r.renderer_pixel_opaque_ref_flags)
      << ",\"renderer_pixel_opaque_drawable\":"
      << static_cast<int>(r.renderer_pixel_opaque_drawable)
      << ",\"renderer_pixel_opaque_draw_ready\":"
      << static_cast<int>(r.renderer_pixel_opaque_draw_ready)
      << ",\"renderer_pixel_opaque_live_gpu\":"
      << static_cast<int>(r.renderer_pixel_opaque_live_gpu)
      << ",\"renderer_pixel_opaque_mdi_resident_pass_flags\":"
      << static_cast<int>(r.renderer_pixel_opaque_mdi_resident_pass_flags)
      << ",\"renderer_pixel_opaque_mdi_visible_pass_flags\":"
      << static_cast<int>(r.renderer_pixel_opaque_mdi_visible_pass_flags)
      << ",\"renderer_pixel_opaque_mdi_index_count\":"
      << r.renderer_pixel_opaque_mdi_index_count
      << ",\"renderer_pixel_opaque_mdi_visible_index_count\":"
      << r.renderer_pixel_opaque_mdi_visible_index_count
      << ",\"renderer_pixel_opaque_column_flow_ticket_flags\":"
      << static_cast<int>(r.column_flow_ticket_flags)
      << ",\"renderer_pixel_opaque_stale_light_remesh_pending\":"
      << static_cast<int>(
             r.renderer_pixel_opaque_stale_light_remesh_pending)
      << ",\"renderer_column_reason\":"
      << static_cast<int>(r.renderer_column_reason)
      << ",\"renderer_column_draw_ok\":"
      << static_cast<int>(r.renderer_column_draw_ok)
      << ",\"renderer_column_has_repair_ticket\":"
      << static_cast<int>(r.renderer_column_has_repair_ticket)
      << ",\"draw_gate_repair_mode\":"
      << static_cast<int>(r.draw_gate_repair_mode)
      << ",\"relight_queue_kind\":"
      << static_cast<int>(r.relight_queue_kind)
      << ",\"relight_y_band_defined\":"
      << static_cast<int>(r.relight_y_band_defined)
      << ",\"relight_queue_index\":" << r.relight_queue_index
      << ",\"relight_queue_size\":" << r.relight_queue_size
      << ",\"mesh_dirty_queue_kind\":"
      << static_cast<int>(r.mesh_dirty_queue_kind)
      << ",\"mesh_dirty_queue_index\":" << r.mesh_dirty_queue_index
      << ",\"mesh_dirty_queue_size\":" << r.mesh_dirty_queue_size
      << ",\"mesh_dirty_queue_age_frames\":"
      << r.mesh_dirty_queue_age_frames
      << ",\"focus_mesh_cache_entry_present\":"
      << static_cast<int>(r.focus_mesh_cache_entry_present)
      << ",\"focus_mesh_cpu_vertex_count\":"
      << r.focus_mesh_cpu_vertex_count << ",\"focus_mesh_gpu_resident\":"
      << static_cast<int>(r.focus_mesh_gpu_resident)
      << ",\"focus_mesh_gpu_quad_count\":" << r.focus_mesh_gpu_quad_count
      << ",\"focus_mesh_boundary_overlay_mask\":"
      << static_cast<int>(r.focus_mesh_boundary_overlay_mask)
      << ",\"mesh_work_owner_flags\":" << r.mesh_work_owner_flags
      << ",\"relight_owner_flags\":" << r.relight_owner_flags
      << ",\"column_flow_ticket_flags\":"
      << static_cast<int>(r.column_flow_ticket_flags)
      << ",\"column_emerge_stage\":"
      << static_cast<int>(r.column_emerge_stage)
      << ",\"relight_band_min_y\":" << r.relight_band_min_y
      << ",\"relight_band_max_y\":" << r.relight_band_max_y
      << ",\"draw_gate_scan_recent_n\":" << r.draw_gate_scan_recent_n
      << ",\"draw_gate_scan_recent_age_n\":"
      << r.draw_gate_scan_recent_age_n
      << ",\"draw_gate_scan_radius_n\":" << r.draw_gate_scan_radius_n
      << ",\"draw_gate_scan_drawable_n\":" << r.draw_gate_scan_drawable_n
      << ",\"draw_gate_scan_repairable_n\":"
      << r.draw_gate_scan_repairable_n
      << ",\"draw_gate_scan_target_n\":" << r.draw_gate_scan_target_n
      << ",\"cause\":" << static_cast<int>(r.cause)
      << ",\"active_stage\":" << static_cast<int>(r.active_stage)
      << ",\"face_debt_mask\":" << static_cast<int>(r.face_debt_mask)
      << ",\"overlay_face_debt_mask\":"
      << static_cast<int>(r.overlay_face_debt_mask)
      << ",\"peer_face_debt_mask\":"
      << static_cast<int>(r.peer_face_debt_mask)
      << ",\"stable_published_face_debt\":"
      << static_cast<int>(r.stable_published_face_debt);
  const auto dumpFaceArray = [&](const char *name, const auto &values)
  {
    out << ",\"" << name << "\":[";
    for (size_t i = 0; i < 6; ++i)
    {
      if (i != 0)
      {
        out << ',';
      }
      out << values[i];
    }
    out << ']';
  };
  dumpFaceArray("face_waiting_peer_gen", r.face_waiting_peer_gen);
  dumpFaceArray("face_peer_effective_gen", r.face_peer_effective_gen);
  dumpFaceArray("face_peer_published_geom_rev",
                r.face_peer_published_geom_rev);
  dumpFaceArray("face_peer_demand_published_geom_rev",
                r.face_peer_demand_published_geom_rev);
  dumpFaceArray("face_peer_published_coverage_gen",
                r.face_peer_published_coverage_gen);
  dumpFaceArray("face_peer_desired_coverage_gen",
                r.face_peer_desired_coverage_gen);
  dumpFaceArray("face_peer_incarnation", r.face_peer_incarnation);
  dumpFaceArray("face_focus_boundary_non_air",
                r.face_focus_boundary_non_air);
  dumpFaceArray("face_peer_boundary_non_air",
                r.face_peer_boundary_non_air);
  out << ",\"face_peer_loaded_mask\":"
         << static_cast<int>(r.face_peer_loaded_mask)
         << ",\"face_peer_nonair_mask\":"
         << static_cast<int>(r.face_peer_nonair_mask)
         << ",\"face_peer_drawable_mask\":"
         << static_cast<int>(r.face_peer_drawable_mask)
         << ",\"face_peer_satisfying_mask\":"
         << static_cast<int>(r.face_peer_satisfying_mask)
         << ",\"mesh_snapshot_defer_reason\":"
         << static_cast<int>(r.mesh_snapshot_defer_reason)
         << ",\"mesh_enqueue_reject_reason\":"
         << static_cast<int>(r.mesh_enqueue_reject_reason)
         << ",\"flags\":" << r.flags;
  if (r.sample_kind == 10)
  {
    out << ",\"screen_ray_x\":" << r.screen_ray_x
           << ",\"screen_ray_y\":" << r.screen_ray_y
           << ",\"screen_ray_origin_x\":" << r.screen_ray_origin_x
           << ",\"screen_ray_origin_y\":" << r.screen_ray_origin_y
           << ",\"screen_ray_origin_z\":" << r.screen_ray_origin_z
           << ",\"screen_ray_direction_x\":" << r.screen_ray_direction_x
           << ",\"screen_ray_direction_y\":" << r.screen_ray_direction_y
           << ",\"screen_ray_direction_z\":" << r.screen_ray_direction_z
           << ",\"screen_ray_distance\":" << r.screen_ray_distance
           << ",\"screen_ray_near_distance\":"
           << r.screen_ray_near_distance << ",\"screen_ray_perspective\":"
           << static_cast<int>(r.screen_ray_perspective)
           << ",\"screen_ray_known_air_steps\":"
           << r.screen_ray_known_air_steps
           << ",\"screen_ray_block_x\":" << r.screen_ray_block_x
           << ",\"screen_ray_block_y\":" << r.screen_ray_block_y
           << ",\"screen_ray_block_z\":" << r.screen_ray_block_z
           << ",\"screen_ray_column\":"
           << static_cast<int>(r.screen_ray_column)
           << ",\"screen_ray_row\":" << static_cast<int>(r.screen_ray_row)
           << ",\"screen_ray_state\":"
           << static_cast<int>(r.screen_ray_state)
           << ",\"screen_ray_in_focus_radius\":"
           << static_cast<int>(r.screen_ray_in_focus_radius)
           << ",\"screen_ray_in_height_band\":"
           << static_cast<int>(r.screen_ray_in_height_band)
           << ",\"screen_ray_mesh_satisfying\":"
           << static_cast<int>(r.screen_ray_mesh_satisfying)
           << ",\"screen_ray_geometry_debt\":"
           << static_cast<int>(r.screen_ray_geometry_debt)
           << ",\"screen_ray_repairable_geometry_debt\":"
           << static_cast<int>(r.screen_ray_repairable_geometry_debt)
           << ",\"screen_ray_light_debt\":"
           << static_cast<int>(r.screen_ray_light_debt)
           << ",\"screen_ray_needs_refresh\":"
           << static_cast<int>(r.screen_ray_needs_refresh)
           << ",\"screen_ray_candidate\":"
           << static_cast<int>(r.screen_ray_candidate)
           << ",\"screen_ray_selected\":"
           << static_cast<int>(r.screen_ray_selected);
  }
  out << "}\n";
}

struct JobSpanDumpCtx
{
  std::ostream *Out;
  const char *Kind;
};

struct DemandTransitionDumpCtx
{
  std::ostream *Out;
  const char *Kind;
};

void DumpJobStageSpanCallback(const JobStageSpan &sp, void *p)
{
  auto *c = static_cast<JobSpanDumpCtx *>(p);
  WriteJobStageSpanJsonl(*c->Out, sp, c->Kind);
}

void DumpDemandTransitionCallback(const DemandTransitionSpan &sp, void *p)
{
  auto *c = static_cast<DemandTransitionDumpCtx *>(p);
  WriteDemandTransitionJsonl(*c->Out, sp, c->Kind);
}

void DumpVisualBlackCallback(const VisualBlackTraceRecord &r, void *p)
{
  auto *out = static_cast<std::ostream *>(p);
  WriteVisualBlackTraceJsonl(*out, r);
}

} // namespace

void WriteJobStageSpanJsonl(std::ostream &out, const JobStageSpan &sp,
                            const char *kind)
{
  out << "{\"kind\":\"" << kind << "\""
            << ",\"cx\":" << sp.cx << ",\"cy\":" << sp.cy
            << ",\"cz\":" << sp.cz
            << ",\"frame_epoch\":" << sp.frame_epoch
            << ",\"job_id\":" << sp.job_id
            << ",\"incarnation\":" << sp.incarnation
            << ",\"attempt_id\":" << sp.attempt_id
            << ",\"desired_geom_rev\":" << sp.desired_geom_rev
            << ",\"source_geom_rev\":" << sp.source_geom_rev
            << ",\"published_geom_rev\":" << sp.published_geom_rev
            << ",\"source_light_rev\":" << sp.source_light_rev
            << ",\"desired_rev\":" << sp.desired_rev
            << ",\"source_rev\":" << sp.source_rev
            << ",\"published_rev\":" << sp.published_rev
            << ",\"world_epoch\":" << sp.world_epoch
            << ",\"desired_light_rev\":" << sp.desired_light_rev
            << ",\"published_light_rev\":" << sp.published_light_rev
            << ",\"desired_coverage_gen\":" << sp.desired_coverage_gen
            << ",\"published_coverage_gen\":" << sp.published_coverage_gen
            << ",\"face_mask\":" << static_cast<int>(sp.face_mask)
            << ",\"outcome\":" << static_cast<int>(sp.outcome)
            << ",\"cull_decision\":" << static_cast<int>(sp.cull_decision)
            << ",\"stage\":\"" << UJobStageTrace::StageName(sp.stage)
            << "\""
            << ",\"terminal_reason\":\""
            << UJobStageTrace::TerminalReasonName(sp.terminal_reason)
            << "\""
            << ",\"queue_reason\":" << static_cast<int>(sp.queue_reason)
            << ",\"created_ms\":" << sp.created_ms
            << ",\"stage_ms\":" << sp.stage_ms
            << ",\"elapsed_ms\":" << sp.elapsed_ms << "}\n";
}

void WriteDemandTransitionJsonl(std::ostream &out,
                                const DemandTransitionSpan &sp,
                                const char *kind)
{
  out
      << "{\"kind\":\"" << kind << "\""
      << ",\"event\":\"" << UJobStageTrace::DemandTransitionName(sp.kind)
      << "\""
      << ",\"cx\":" << sp.cx << ",\"cy\":" << sp.cy << ",\"cz\":" << sp.cz
      << ",\"frame_epoch\":" << sp.frame_epoch
      << ",\"world_epoch\":" << sp.world_epoch
      << ",\"incarnation\":" << sp.incarnation
      << ",\"previous_attempt_id\":" << sp.previous_attempt_id
      << ",\"attempt_id\":" << sp.attempt_id
      << ",\"previous_desired_geom_rev\":" << sp.previous_desired_geom_rev
      << ",\"desired_geom_rev\":" << sp.desired_geom_rev
      << ",\"previous_desired_light_rev\":" << sp.previous_desired_light_rev
      << ",\"desired_light_rev\":" << sp.desired_light_rev
      << ",\"previous_desired_coverage_gen\":"
      << sp.previous_desired_coverage_gen
      << ",\"desired_coverage_gen\":" << sp.desired_coverage_gen
      << ",\"previous_published_geom_rev\":" << sp.previous_published_geom_rev
      << ",\"published_geom_rev\":" << sp.published_geom_rev
      << ",\"previous_published_light_rev\":" << sp.previous_published_light_rev
      << ",\"published_light_rev\":" << sp.published_light_rev
      << ",\"settled_light_rev\":" << sp.settled_light_rev
      << ",\"has_settled_light\":" << static_cast<int>(sp.has_settled_light)
      << ",\"previous_published_coverage_gen\":"
      << sp.previous_published_coverage_gen
      << ",\"published_coverage_gen\":" << sp.published_coverage_gen
      << ",\"mesh_revision_before\":" << sp.mesh_revision_before
      << ",\"mesh_revision_after\":" << sp.mesh_revision_after
      << ",\"mesh_revision_bump_reason\":\""
      << UJobStageTrace::MeshRevisionBumpReasonName(
             sp.mesh_revision_bump_reason)
      << "\""
      << ",\"face_debt_mask\":" << static_cast<int>(sp.face_debt_mask)
      << ",\"overlay_face_debt_mask\":"
      << static_cast<int>(sp.overlay_face_debt_mask)
      << ",\"peer_face_debt_mask\":" << static_cast<int>(sp.peer_face_debt_mask)
      << ",\"mesh_owner_flags\":" << sp.mesh_owner_flags
      << ",\"mesh_dirty_queue_kind\":"
      << static_cast<int>(sp.mesh_dirty_queue_kind)
      << ",\"mesh_dirty_queue_index\":" << sp.mesh_dirty_queue_index
      << ",\"mesh_dirty_queue_size\":" << sp.mesh_dirty_queue_size
      << ",\"mesh_dirty_queue_age_frames\":" << sp.mesh_dirty_queue_age_frames
      << ",\"has_active_mesh_source_revision\":"
      << static_cast<int>(sp.has_active_mesh_source_revision)
      << ",\"active_mesh_source_revision\":" << sp.active_mesh_source_revision
      << ",\"has_pending_capture\":" << static_cast<int>(sp.has_pending_capture)
      << ",\"pending_capture_source_revision\":"
      << sp.pending_capture_source_revision << ",\"has_pending_capture_ready\":"
      << static_cast<int>(sp.has_pending_capture_ready)
      << ",\"pending_capture_ready_source_revision\":"
      << sp.pending_capture_ready_source_revision
      << ",\"async_builder_inflight\":"
      << static_cast<int>(sp.async_builder_inflight)
      << ",\"gpu_extract_inflight\":"
      << static_cast<int>(sp.gpu_extract_inflight)
      << ",\"pending_gpu_apply\":" << static_cast<int>(sp.pending_gpu_apply)
      << ",\"pending_gpu_queued\":" << static_cast<int>(sp.pending_gpu_queued)
      << ",\"pending_gpu_kicked_or_dispatched\":"
      << static_cast<int>(sp.pending_gpu_kicked_or_dispatched)
      << ",\"mesh_scheduled_this_frame\":"
      << static_cast<int>(sp.mesh_scheduled_this_frame)
      << ",\"previous_stage\":\""
      << UJobStageTrace::StageName(sp.previous_stage) << "\""
      << ",\"stage\":\"" << UJobStageTrace::StageName(sp.stage) << "\""
      << ",\"result\":" << static_cast<int>(sp.result)
      << ",\"had_active_attempt\":" << static_cast<int>(sp.had_active_attempt)
      << ",\"has_active_attempt\":" << static_cast<int>(sp.has_active_attempt)
      << ",\"retained_awaiting_successor\":"
      << static_cast<int>(sp.retained_awaiting_successor)
      << ",\"open_sky_repair_event_id\":" << sp.open_sky_repair_event_id
      << ",\"open_sky_repair_target_light_rev\":"
      << sp.open_sky_repair_target_light_rev
      << ",\"open_sky_repair_baseline_geom_rev\":"
      << sp.open_sky_repair_baseline_geom_rev
      << ",\"open_sky_repair_baseline_attempt_id\":"
      << sp.open_sky_repair_baseline_attempt_id
      << ",\"open_sky_repair_baseline_published_attempt_id\":"
      << sp.open_sky_repair_baseline_published_attempt_id
      << ",\"open_sky_repair_pending\":"
      << static_cast<int>(sp.open_sky_repair_pending)
      << ",\"open_sky_repair_published\":"
      << static_cast<int>(sp.open_sky_repair_published)
      << ",\"open_sky_repair_published_geom_rev\":"
      << sp.open_sky_repair_published_geom_rev
      << ",\"open_sky_repair_published_light_rev\":"
      << sp.open_sky_repair_published_light_rev
      << ",\"open_sky_repair_published_attempt_id\":"
      << sp.open_sky_repair_published_attempt_id << ",\"event_ms\":";
  const std::streamsize previous_precision = out.precision();
  out << std::setprecision(17) << sp.event_ms
         << std::setprecision(previous_precision) << "}\n";
}

void WriteVisualBlackTraceJsonl(std::ostream &out,
                                const VisualBlackTraceRecord &r)
{
  const char *trace_kind = ResolveVisualBlackTraceKind(r.sample_kind);
  if (TryWriteFrustumAndPeakProbes(out, r) ||
      TryWriteDrawWitnessProbes(out, r) ||
      TryWritePeakScheduleAndFlowProbes(out, r, trace_kind) ||
      TryWriteFrontierPeakAndScreenRayProbes(out, r, trace_kind))
  {
    return;
  }
  if (r.sample_kind == 9)
  {
    WritePixelProbePartA(out, r);
    WritePixelProbePartB(out, r);
    WritePixelProbePartC(out, r);
    return;
  }
  WriteGenericVisualBlackPartA(out, r, trace_kind);
  WriteGenericVisualBlackPartB(out, r);
  WriteGenericVisualBlackPartC(out, r);
}

void DumpJobTracesOnShutdown(std::ostream &out)
{
  JobSpanDumpCtx jobCtx{&out, "job_trace"};
  UJobStageTrace::ForEachNewest(UJobStageTrace::kRingCapacity,
                                DumpJobStageSpanCallback, &jobCtx);
  JobSpanDumpCtx visualLifecycleCtx{&out, "visual_lifecycle_trace"};
  UJobStageTrace::ForEachWatchedNewest(
      UJobStageTrace::kVisualLifecycleRingCapacity, DumpJobStageSpanCallback,
      &visualLifecycleCtx);
  JobSpanDumpCtx openSkyLifecycleCtx{&out, "open_sky_lifecycle_trace"};
  UJobStageTrace::ForEachOpenSkyLifecycleNewest(
      UJobStageTrace::kOpenSkyLifecycleRingCapacity, DumpJobStageSpanCallback,
      &openSkyLifecycleCtx);

  DemandTransitionDumpCtx demandTransitionCtx{&out, "demand_transition_trace"};
  UJobStageTrace::ForEachDemandTransitionNewest(
      UJobStageTrace::kDemandTransitionRingCapacity,
      DumpDemandTransitionCallback, &demandTransitionCtx);
  DemandTransitionDumpCtx openSkyDemandTransitionCtx{
      &out, "open_sky_demand_transition_trace"};
  UJobStageTrace::ForEachOpenSkyDemandTransitionNewest(
      UJobStageTrace::kOpenSkyDemandTransitionRingCapacity,
      DumpDemandTransitionCallback, &openSkyDemandTransitionCtx);
  JobSpanDumpCtx cullCtx{&out, "cull_trace"};
  UJobStageTrace::ForEachCullDecisionNewest(64, DumpJobStageSpanCallback,
                                            &cullCtx);
  UJobStageTrace::ForEachVisualBlackNewest(
      UJobStageTrace::kVisualBlackTraceDumpCapacity, DumpVisualBlackCallback,
      &out);
}

} // namespace perf_detail
} // namespace cutum
