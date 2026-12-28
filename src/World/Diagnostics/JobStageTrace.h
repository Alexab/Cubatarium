#ifndef JOB_STAGE_TRACE_H
#define JOB_STAGE_TRACE_H

#include "World/Diagnostics/BoundFieldPixelEvidence.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace cutum
{

/// A21 P0.3: compact per-chunk job stage span for emergency dump / JSONL.
/// Does not log the full world each frame — fixed ring buffer only.
enum class JobStage : uint8_t
{
  Created = 0,
  Admitted,
  Started,
  Built,
  Uploaded,
  Published,
  Retired,
  Cancelled,
  GpuQueued,
  GpuKicked,
  GpuCountersReady,
  GpuReady,
  AwaitingLight,
  Count
};

/// Why a built mesh result stopped progressing through its job lifecycle.
/// Kept separately from outcome, which describes install/render-demand state.
enum class JobTerminalReason : uint8_t
{
  None = 0,
  StaleInputStamp,
  StaleCatalog,
  StaleGeometryInput,
  StaleLightInput,
  ChunkNotResident,
  NoActiveOwner,
  SupersededByNewerRevision,
  CurrentRevisionAdvanced,
  DarkMeshRejected,
  GpuAdmissionDeferred,
  PublicationRejected,
  SoftDeferPriorGpuRetained,
  SoftDeferPriorMeshRetained,
  SoftDeferRetryRequired,
  SoftDeferFirstMeshHeld,
  ResultMemoryBudgetRejected,
  CompletedQueueOverflow,
  CompletedQueueCapacityReduced,
  SubmissionEpochChanged,
  JobIdentityReplaced,
  WorkerPoolRejected,
  GpuPipelineFailed
};

struct JobStageSpan
{
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  /// Streaming frame active when this worker/GPU lifecycle event was recorded.
  uint64_t frame_epoch{0};
  /// Internal async mesh job identity, distinct from render-demand attempt ID.
  uint64_t job_id{0};
  uint64_t incarnation{0};
  uint64_t attempt_id{0};
  /// Typed render stamps; legacy desired_rev/source_rev/published_rev remain
  /// for existing consumers and may belong to different revision domains.
  uint64_t desired_geom_rev{0};
  uint64_t source_geom_rev{0};
  uint64_t published_geom_rev{0};
  uint64_t source_light_rev{0};
  uint64_t desired_rev{0};
  uint64_t source_rev{0};
  uint64_t published_rev{0};
  uint64_t world_epoch{0};
  uint64_t desired_light_rev{0};
  uint64_t published_light_rev{0};
  uint64_t desired_coverage_gen{0};
  uint64_t published_coverage_gen{0};
  uint8_t face_mask{0};
  uint8_t outcome{0};
  uint8_t cull_decision{0};
  JobStage stage{JobStage::Created};
  JobTerminalReason terminal_reason{JobTerminalReason::None};
  uint8_t queue_reason{0};
  double created_ms{0.0};
  double stage_ms{0.0};
  /// Milliseconds from mesh-job creation to this event, when available.
  double elapsed_ms{0.0};
};

/// State transitions for the per-slice render-demand owner. JobStageSpan is
/// worker/GPU centric; this trace records the target revision and attempt
/// lifetime that those jobs are meant to satisfy.
enum class DemandTransitionKind : uint8_t
{
  AttemptCreated = 0,
  TargetAdvanced,
  StageAdvanced,
  InstallPublished,
  InstallRetained,
  InstallRejected,
  InstallCancelled,
  StaleInstallIgnored,
  PublishedRevisionAdvanced,
  AttemptReminted,
  MeshRevisionBumped,
  IdentityReset,
  LightCalculationSettled,
  StaleLightRemeshQueued,
  StaleLightRemeshDirtyAdmitted,
  OpenSkyRepairPublished
};

enum class MeshRevisionBumpReason : uint8_t
{
  Unknown = 0,
  MarkDirtyEnqueued,
  PriorityEnterSoftDefer,
  PriorityEnterFirstMesh,
  PriorityFullyDarkRemesh,
  PriorityDirtyEnqueued,
  InvalidatedInFlight,
  MissingHoleSeamNeighbor,
  MarkRelitInstall,
  FaceDebtCallback,
  SoftDeferVisibilitySeam,
  SettledDrawGateRepair,
  VisualRebuildQueue,
  FluidWorldGeometry,
  TerrainColumnInvalidation,
  TerrainChunkEmergence,
  BlockRegistryInvalidation,
  PostLightMeshFinalize,
  WorldStreamingColumnCommit,
  WorldStreamingLitFinalize,
  RelitOrphanGround,
  FirstDrawableSeaSeam,
  SurfaceDarkRepairSeam,
  PersistenceTerrainLoad,
  StreamerCommitSeaSeam,
  PendingLightColumnRecovery,
  NeighborBecamePopulated,
  PriorityWorldStreamingRepair,
  PriorityChunkEmergeRepair,
  PriorityWorldCoreRepair,
  PriorityRelitInstallRepair,
  PriorityWorldStreamingCommit,
  PriorityWorldCoreCommit,
  FaceDebtMaterialRetry,
  PriorityLightDependencyRepair,
  InvalidatePublishedLightRetry,
  InvalidateOrphanedBuild,
  InvalidateImmediateRebuild,
  InvalidateDeferredEdit,
  InvalidateImmediateEdit,
  InvalidateSynchronousBuild,
  InvalidateEditNeighborhood,
};

struct DemandTransitionSpan
{
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  /// Streaming frame that was active when this lifecycle event was recorded.
  /// This is separate from world_epoch, which identifies a world generation.
  uint64_t frame_epoch{0};
  uint64_t world_epoch{0};
  uint64_t incarnation{0};
  uint64_t previous_attempt_id{0};
  uint64_t attempt_id{0};
  uint64_t previous_desired_geom_rev{0};
  uint64_t desired_geom_rev{0};
  uint64_t previous_desired_light_rev{0};
  uint64_t desired_light_rev{0};
  uint64_t previous_desired_coverage_gen{0};
  uint64_t desired_coverage_gen{0};
  uint64_t previous_published_geom_rev{0};
  uint64_t published_geom_rev{0};
  uint64_t previous_published_light_rev{0};
  uint64_t published_light_rev{0};
  uint64_t settled_light_rev{0};
  uint8_t has_settled_light{0};
  uint64_t previous_published_coverage_gen{0};
  uint64_t published_coverage_gen{0};
  uint64_t open_sky_repair_event_id{0};
  uint64_t open_sky_repair_target_light_rev{0};
  uint64_t open_sky_repair_baseline_geom_rev{0};
  uint64_t open_sky_repair_baseline_attempt_id{0};
  uint64_t open_sky_repair_baseline_published_attempt_id{0};
  uint64_t open_sky_repair_published_geom_rev{0};
  uint64_t open_sky_repair_published_light_rev{0};
  uint64_t open_sky_repair_published_attempt_id{0};
  uint8_t open_sky_repair_pending{0};
  uint8_t open_sky_repair_published{0};
  uint64_t mesh_revision_before{0};
  uint64_t mesh_revision_after{0};
  uint8_t face_debt_mask{0};
  uint8_t overlay_face_debt_mask{0};
  uint8_t peer_face_debt_mask{0};
  uint32_t mesh_owner_flags{0};
  uint64_t mesh_dirty_queue_age_frames{0};
  uint64_t active_mesh_source_revision{0};
  uint64_t pending_capture_source_revision{0};
  uint64_t pending_capture_ready_source_revision{0};
  int32_t mesh_dirty_queue_index{-1};
  int32_t mesh_dirty_queue_size{0};
  uint8_t mesh_dirty_queue_kind{0};
  uint8_t has_active_mesh_source_revision{0};
  uint8_t has_pending_capture{0};
  uint8_t has_pending_capture_ready{0};
  uint8_t async_builder_inflight{0};
  uint8_t gpu_extract_inflight{0};
  uint8_t pending_gpu_apply{0};
  uint8_t pending_gpu_queued{0};
  uint8_t pending_gpu_kicked_or_dispatched{0};
  uint8_t mesh_scheduled_this_frame{0};
  JobStage previous_stage{JobStage::Created};
  JobStage stage{JobStage::Created};
  DemandTransitionKind kind{DemandTransitionKind::AttemptCreated};
  MeshRevisionBumpReason mesh_revision_bump_reason{
      MeshRevisionBumpReason::Unknown};
  uint8_t result{0};
  uint8_t had_active_attempt{0};
  uint8_t has_active_attempt{0};
  uint8_t retained_awaiting_successor{0};
  double event_ms{0.0};
};

/// Bounded, opt-in sample of a chunk counted by the visible-black census.
/// Captures both column-level ownership flags and the exact slice's mesh/demand
/// stamps so aggregate census counts can be traced to their real work owner.
struct VisualBlackTraceRecord
{
  /// 0=black-attribution, 1=focus slice, 2=renderer draw-gate candidate,
  /// 3=visible relight-queue admission, 4=ordinary focus remesh attempt,
  /// 5=draw-gate relight scan counts, 6=near-focus FirstMesh attempt,
  /// 7=priority-remesh scheduling attempt, 8=frustum candidate, 9=screen pixel
  /// sampled after transparent pass (normal RGBA or diagnostic marker), joined
  /// to lifecycle/source-mesh state of the exact ray-mapped chunk slice,
  /// 10=CPU screen ray tested by the streaming miss selector,
  /// 11=watched mesh schedule, 12=camera-band no-drawable peak slice,
  /// 13=camera-band unowned peak slice, 14=surviving near-focus FirstMesh
  /// queue frontier with scheduler/capture budgets at the end of the tick,
  /// 15=frustum probe summary, 16=peak-slice render and screen-projection
  /// witness, 17=targeted opaque GPU draw-state snapshot.
  uint8_t sample_kind{0};
  uint8_t focus_state{0};
  /// sample_kind=1: FocusColumnVisualClass ordinal, 255 when outside cache.
  uint8_t focus_column_visual_class{0xFFu};
  uint8_t focus_column_terrain_complete{0};
  uint8_t focus_column_in_unfinished_keys{0};
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};
  int32_t focus_cx{0};
  int32_t focus_cz{0};
  int32_t camera_x{0};
  int32_t camera_y{0};
  int32_t camera_z{0};
  int32_t non_air_blocks{0};
  uint64_t frame_epoch{0};
  uint64_t world_epoch{0};
  /// Incarnation of the resident voxel chunk (never overwritten by demand).
  uint64_t incarnation{0};
  /// Incarnation recorded by the demand store; diagnose stale coordinate reuse.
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
  uint8_t has_settled_light{0};
  double demand_attempt_age_ms{0.0};
  double demand_progress_age_ms{0.0};
  uint64_t published_geom_rev{0};
  uint64_t published_light_rev{0};
  uint64_t meshed_light_rev{0};
  uint64_t field_light_rev{0};
  /// sample_kind=1: distinguish absent, zero-quad, and non-drawable cache data.
  uint8_t focus_mesh_cache_entry_present{0};
  uint8_t focus_mesh_gpu_resident{0};
  uint8_t focus_mesh_boundary_overlay_mask{0};
  uint32_t focus_mesh_cpu_vertex_count{0};
  uint32_t focus_mesh_gpu_quad_count{0};
  int32_t stale_sample_x{0};
  int32_t stale_sample_y{0};
  int32_t stale_sample_z{0};
  int32_t stale_source_cx{0};
  int32_t stale_source_cy{0};
  int32_t stale_source_cz{0};
  uint64_t stale_source_incarnation{0};
  uint64_t stale_source_light_rev{0};
  /// VisibleBlackCause ordinal from VisibleBlackAttribution.h.
  uint8_t cause{0};
  uint8_t active_stage{0};
  uint8_t face_debt_mask{0};
  uint8_t overlay_face_debt_mask{0};
  uint8_t peer_face_debt_mask{0};
  /// sample_kind=1/8/16: current published mesh whose only unsettled state is
  /// face debt.
  uint8_t stable_published_face_debt{0};
  /// sample_kind=1: per-face debt requirements and six-face neighbor census.
  /// Face order matches ChunkMeshSnapshot: -X, +X, -Y, +Y, -Z, +Z.
  uint64_t face_waiting_peer_gen[6]{};
  uint64_t face_peer_effective_gen[6]{};
  uint64_t face_peer_published_geom_rev[6]{};
  uint64_t face_peer_demand_published_geom_rev[6]{};
  uint64_t face_peer_published_coverage_gen[6]{};
  uint64_t face_peer_desired_coverage_gen[6]{};
  uint64_t face_peer_incarnation[6]{};
  uint8_t face_peer_loaded_mask{0};
  uint8_t face_peer_nonair_mask{0};
  uint8_t face_peer_drawable_mask{0};
  uint8_t face_peer_satisfying_mask{0};
  uint16_t face_focus_boundary_non_air[6]{};
  uint16_t face_peer_boundary_non_air[6]{};
  /// sample_kind 4/6/7: SnapshotAcquireDeferReason, set when cause=13.
  uint8_t mesh_snapshot_defer_reason{0};
  /// sample_kind 4/6/7: MeshEnqueueResult, set when cause=14.
  uint8_t mesh_enqueue_reject_reason{0};
  uint8_t draw_gate_ready{0};
  uint8_t stale_face_index{0};
  uint8_t stale_sample_light{0};
  uint8_t stale_sample_gpu_path{0};
  /// 0=unavailable, 1=published light halo still matches world, 2=changed.
  uint8_t stale_mesh_halo_state{0};
  /// Split unavailable halo state into absent cache vs absent signature.
  uint8_t stale_mesh_cache_entry_present{0};
  uint8_t stale_mesh_halo_stamp_valid{0};
  /// sample_kind=2: 1=CPU opaque, 2=CPU transparent, 3=packed opaque,
  /// 4=packed transparent.
  uint8_t renderer_path{0};
  /// sample_kind=15 aliases: resident non-air chunks scanned, exact-frustum
  /// candidates, quota-selected samples, and selected samples with drawable.
  uint32_t renderer_cpu_index_count{0};
  uint32_t renderer_gpu_quad_count{0};
  /// sample_kind=15: camera-band peak slice counts, split by no-drawable /
  /// unowned and exact-geometric-frustum intersection.
  uint16_t frustum_peak_no_drawable_slice_count{0};
  uint16_t frustum_peak_no_drawable_in_view_count{0};
  uint16_t frustum_peak_unowned_slice_count{0};
  uint16_t frustum_peak_unowned_in_view_count{0};
  /// sample_kind=16: bounded target-specific camera projection witness.
  uint8_t camera_band_peak_kind{0};
  /// sample_kind=18: 0=end-of-tick target snapshot, 1=try_schedule outcome.
  uint8_t camera_band_peak_schedule_phase{0};
  /// sample_kind=18: renderer_target_resident reports whether the chunk is
  /// loaded; flags bit 14 marks target admission during this scheduler tick.
  uint8_t renderer_target_resident{0};
  uint8_t renderer_exact_frustum_intersects{0};
  uint8_t renderer_projected_screen_rect_valid{0};
  uint8_t renderer_projected_corner_count{0};
  int32_t renderer_projected_screen_min_x{0};
  int32_t renderer_projected_screen_min_y{0};
  int32_t renderer_projected_screen_max_x{0};
  int32_t renderer_projected_screen_max_y{0};
  int32_t renderer_viewport_width{0};
  int32_t renderer_viewport_height{0};
  /// sample_kind=2 flags 0..17; sample_kind=9 uses the same flags for the
  /// exact ray-mapped pixel chunk: drawable, satisfying, live GPU, fully dark,
  /// lit drawable, stale dark, dirty, mesh in-flight, GPU pending, extract
  /// in-flight, queued/kicked GPU apply, pending light, async relight, sticky
  /// remesh, repair progress, and column draw-ready/repair-ticket.
  /// Bits 18..21: settlement exists, matches current field revision, demand
  /// light is current, and the exact dark drawable satisfies its draw gate.
  /// Bit 22: this drawable is temporarily shown with the ambient preview floor.
  uint32_t renderer_gate_flags{0};
  /// sample_kind=8 bits 0..5: drawable, satisfying, live GPU draw, prepared
  /// CPU renderer ref, passed the render-ready gate, and prepared GPU-packed
  /// ref. `focus_state`: 1=no drawable, 2=drawable missing from CPU/packed
  /// snapshot, 3=CPU/packed ref rejected by render-ready gate, 4=ready CPU/
  /// packed ref sampled to inspect its actual post-cull GPU command.
  /// GPU MDI ownership is reported separately below; absence from CPU/packed
  /// refs does not imply absence from an MDI pass.
  uint8_t renderer_column_reason{0};
  uint8_t renderer_column_draw_ok{0};
  uint8_t renderer_column_has_repair_ticket{0};
  /// sample_kind=8: runtime frustum + configured draw-horizon result.
  uint8_t renderer_runtime_cull_visible{0};
  /// MDI pass bits: opaque, cutout, transparent (bits 0..2), separately for
  /// a resident command with indices and one whose post-cull instance count
  /// is non-zero.
  uint8_t renderer_mdi_resident_pass_flags{0};
  uint8_t renderer_mdi_visible_pass_flags{0};
  uint8_t renderer_gpu_resident_marker{0};
  uint16_t renderer_mdi_command_count{0};
  uint16_t renderer_mdi_visible_command_count{0};
  uint16_t renderer_mdi_first_block_id{0xffffu};
  uint32_t renderer_mdi_index_count{0};
  uint32_t renderer_mdi_visible_index_count{0};
  uint32_t renderer_gpu_slot_quad_count{0};
  /// sample_kind=8 CPU source-mesh cross-check for the first MDI material:
  /// counts verify face coverage while light extrema expose dark vertex data.
  uint32_t renderer_source_vertex_count{0};
  uint32_t renderer_source_index_count{0};
  uint32_t renderer_source_top_face_quads{0};
  uint32_t renderer_source_light_preview_vertices{0};
  uint8_t renderer_source_face_mask{0};
  uint8_t renderer_texture_ready{0};
  /// Opt-in payload verification: bits 0=batch, 1=pooled, 2=CPU source,
  /// 3=VBO bytes match, 4=EBO bytes match. Command bits: 0=read, 1=static
  /// fields match, 2=post-cull instanceCount matches the visibility SSBO.
  uint8_t renderer_mdi_payload_flags{0};
  uint8_t renderer_mdi_command_flags{0};
  uint32_t renderer_mdi_command_instance_count{0};
  uint32_t renderer_mdi_command_first_index{0};
  int32_t renderer_mdi_command_base_vertex{0};
  float renderer_source_sky_light_min{0.0f};
  float renderer_source_sky_light_max{0.0f};
  float renderer_source_block_light_min{0.0f};
  float renderer_source_block_light_max{0.0f};
  uint8_t renderer_pixel_fluid_triangle_match{0};
  float renderer_pixel_fluid_triangle_distance{-1.0f};
  int32_t renderer_pixel_fluid_face_index{-1};
  int32_t renderer_pixel_fluid_block_id{-1};
  float renderer_pixel_fluid_sky_light{-1.0f};
  float renderer_pixel_fluid_block_light{-1.0f};
  float renderer_pixel_fluid_light_preview{-1.0f};
  float renderer_pixel_fluid_wetness{-1.0f};
  /// PERF holes: CPU recomputation of the shader's underwater fog inputs at
  /// the voxel hit position (attribution of the underwater fog inversion).
  int renderer_pixel_fog_submerged{-1};
  int renderer_pixel_fog_sy_valid{-1};
  float renderer_pixel_fog_sy{-1.0f};
  int renderer_pixel_fog_fragment_below{-1};
  float renderer_pixel_fog_factor{-1.0f};
  /// PERF holes: the cell a fluid face is drawn against (the disagreement
  /// between the mesher's fluid resolution and the voxel world).
  int renderer_pixel_fluid_face_neighbor_block{-1};
  int renderer_pixel_fluid_face_fluid_packed{-1};
  /// sample_kind=9 distinguishes CPU fluid geometry in the raw mesh snapshot
  /// from the ready transparent refs and resident/visible transparent MDI
  /// command for the exact sea-plane surface chunk.
  uint32_t renderer_pixel_fluid_raw_ref_count{0};
  uint32_t renderer_pixel_fluid_ready_ref_count{0};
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
  int32_t renderer_pixel_fluid_source_batch_index{-1};
  int32_t renderer_pixel_fluid_gpu_batch_index{-1};
  int32_t renderer_pixel_fluid_gpu_batch_vector_index{-1};
  uint64_t renderer_pixel_fluid_gpu_vbo_byte_offset{0};
  uint64_t renderer_pixel_fluid_gpu_ebo_byte_offset{0};
  uint64_t renderer_pixel_fluid_gpu_vbo_buffer_bytes{0};
  uint64_t renderer_pixel_fluid_gpu_ebo_buffer_bytes{0};
  /// sample_kind=19: state at a successful fluid draw submission in a
  /// transparent pass. The pass/path identify the actual GL submission path;
  /// names, object validity, and sizes distinguish live pool storage from a
  /// stale/empty backing buffer.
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
  uint64_t renderer_fluid_draw_witness_vbo_bytes{0};
  uint64_t renderer_fluid_draw_witness_ebo_bytes{0};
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
  int32_t renderer_pixel_fluid_vertex_payload_first_mismatch_byte{-1};
  int32_t renderer_pixel_fluid_index_payload_first_mismatch{-1};
  int64_t renderer_pixel_fluid_index_payload_source_value{-1};
  int64_t renderer_pixel_fluid_index_payload_gpu_value{-1};
  uint32_t renderer_pixel_fluid_source_vertex_count{0};
  uint32_t renderer_pixel_fluid_source_index_count{0};
  uint32_t renderer_pixel_fluid_gpu_vertex_count{0};
  uint32_t renderer_pixel_fluid_gpu_index_count{0};
  uint32_t renderer_pixel_fluid_gpu_index_count_gl{0};
  uint64_t renderer_pixel_probe_id{0};
  /// Process-local monotonic time when the framebuffer pixel was sampled.
  double renderer_pixel_sample_time_ms{0.0};
  /// Absolute steady-clock milliseconds, aligned with event_ms lifecycle traces.
  double renderer_pixel_sample_steady_ms{0.0};
  /// sample_kind=10: exact streaming screen-ray sample and selector decision.
  /// Screen coordinates use top-left pixel space. Columns map to the
  /// renderer's 20-tile X centers; row is an index in the selector's ordered
  /// vertical sample list (row 0 is topmost). Use screen_ray_y to join rows.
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
  uint8_t screen_ray_perspective{1};
  int32_t screen_ray_block_x{0};
  int32_t screen_ray_block_y{0};
  int32_t screen_ray_block_z{0};
  uint8_t screen_ray_column{0};
  uint8_t screen_ray_row{0};
  /// Opaque voxel DDA state: 0=not sampled, 1=opaque hit, 2=unloaded,
  /// 3=no opaque hit in range.
  uint8_t screen_ray_state{0};
  uint32_t screen_ray_known_air_steps{0};
  uint8_t screen_ray_in_focus_radius{0};
  uint8_t screen_ray_in_height_band{0};
  uint8_t screen_ray_mesh_satisfying{0};
  uint8_t screen_ray_geometry_debt{0};
  uint8_t screen_ray_repairable_geometry_debt{0};
  uint8_t screen_ray_light_debt{0};
  uint8_t screen_ray_needs_refresh{0};
  uint8_t screen_ray_candidate{0};
  uint8_t screen_ray_selected{0};
  int32_t renderer_pixel_x{0};
  int32_t renderer_pixel_y{0};
  uint32_t renderer_pixel_rgba{0};
  uint32_t renderer_pixel_pretransparent_rgba{0};
  /// sample_kind=9: stencil value left at this pixel by the transparent path.
  /// 255 is reserved for a probe path that did not capture stencil.
  uint8_t renderer_pixel_stencil_index{255};
  float renderer_pixel_pretransparent_depth{1.0f};
  float renderer_pixel_shader_min_ambient{0.12f};
  float renderer_pixel_shader_day_factor{1.0f};
  float renderer_pixel_shader_night_factor{0.0f};
  float renderer_pixel_shader_sky_scale{1.0f};
  float renderer_pixel_shader_precipitation{0.0f};
  float renderer_pixel_shader_wetness{0.0f};
  float renderer_pixel_shader_light_debug_mode{0.0f};
  uint8_t renderer_pixel_fog_state_valid{0};
  uint8_t renderer_pixel_fog_enabled{0};
  uint8_t renderer_pixel_air_fog_enabled{0};
  uint8_t renderer_pixel_fog_horizontal{0};
  uint8_t renderer_pixel_underwater_fog_enabled{0};
  uint8_t renderer_pixel_underwater_fog_submerged{0};
  float renderer_pixel_camera_pos_x{0.0f};
  float renderer_pixel_camera_pos_y{0.0f};
  float renderer_pixel_camera_pos_z{0.0f};
  /// sample_kind=9: bit 0=periodic, bit 1=focus change, bit 2=screen ray,
  /// bit 3=camera-band peak, bit 4=stalled census, bit 5=visual-hole edge.
  uint8_t renderer_pixel_probe_trigger_flags{0};
  /// Source epoch for a visual-hole edge probe; frame_epoch is the render
  /// epoch whose framebuffer was actually sampled.
  uint64_t renderer_pixel_probe_event_frame_epoch{0};
  /// sample_kind=9: origin and direction of the renderer's exact DDA ray.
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
  uint8_t renderer_pixel_marker_visible{0};
  /// Valid bit plus seven-bit marker occupancy on the sampled scanline.
  uint8_t renderer_pixel_surface_valid{0};
  float renderer_pixel_surface_x{0.0f};
  float renderer_pixel_surface_y{0.0f};
  float renderer_pixel_surface_z{0.0f};
  /// Exact opaque hit reconstructed from the sampled pre-transparent depth.
  /// The existing `renderer_pixel_surface_*` fields remain the sea-plane ray
  /// intersection used to identify fluid sources.
  uint8_t renderer_pixel_opaque_surface_valid{0};
  float renderer_pixel_opaque_surface_x{0.0f};
  float renderer_pixel_opaque_surface_y{0.0f};
  float renderer_pixel_opaque_surface_z{0.0f};
  /// Optional CPU voxel-ray witness for the same screen pixel. State is
  /// 0=not sampled, 1=opaque cube hit, 2=unloaded chunk before hit,
  /// 3=no opaque cube within the renderer horizon.
  uint8_t renderer_pixel_voxel_ray_state{0};
  uint8_t renderer_pixel_voxel_ray_gap{0};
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
  uint8_t renderer_pixel_voxel_entry_face{0xffu};
  float renderer_pixel_voxel_hit_distance{-1.0f};
  /// Exact expected entry-face coverage for the voxel-ray hit, checked against
  /// the CPU greedy source and its current opaque GPU command/material.
  uint8_t renderer_pixel_voxel_face_source_valid{0};
  float renderer_pixel_voxel_face_source_distance{-1.0f};
  /// Exact ray/triangle witness for the same exposed face. A mesh-ray gap is
  /// only raised when the screen ray crosses the triangle interior but the
  /// sampled opaque depth is behind it (or absent).
  uint8_t renderer_pixel_voxel_mesh_ray_intersects{0};
  uint8_t renderer_pixel_voxel_mesh_ray_interior{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gap{0};
  float renderer_pixel_voxel_mesh_ray_distance{-1.0f};
  uint8_t renderer_pixel_voxel_mesh_ray_projected_valid{0};
  float renderer_pixel_voxel_mesh_ray_projected_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_depth{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_projected_depth_delta{-1.0f};
  uint8_t renderer_pixel_voxel_mesh_ray_projected_depth_would_pass{0};
  float renderer_pixel_voxel_mesh_ray_origin_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_origin_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_direction_projected_delta_x{-1.0f};
  float renderer_pixel_voxel_mesh_ray_direction_projected_delta_y{-1.0f};
  float renderer_pixel_voxel_mesh_ray_edge_margin{-1.0f};
  /// Optional, gap-only readback validating the exact source triangle against
  /// the pooled GPU bytes and authoritative indirect command slot.
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_witness_attempted{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_batch_found{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_compact_active{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_command_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_command_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_indices_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_indices_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_vertices_readable{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_vertices_match{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_batch_index{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_slot{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index_offset{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index0{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index1{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_source_index2{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index0{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index1{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_actual_index2{0};
  uint64_t renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset{0};
  uint64_t renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_count{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_instances{0};
  uint32_t renderer_pixel_voxel_mesh_ray_gpu_command_first_index{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex{0};
  float renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta{-1.0f};
  /// Opt-in snapshot of the opaque draw state for the exact M483 ray/triangle
  /// witness. draw_path: 1=GPU-resident MDI, 2=CPU-built MDI,
  /// 3=glDrawElementsBaseVertex fallback, 4=direct glDrawElements fallback.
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
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout{0};
  uint8_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count{0};
  int32_t renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture{0};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta{-1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far{1.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor{0.0f};
  float renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units{0.0f};
  uint8_t renderer_pixel_voxel_face_batch_ref{0};
  uint8_t renderer_pixel_voxel_face_gpu_command{0};
  uint8_t renderer_pixel_voxel_face_gpu_pooled{0};
  uint32_t renderer_pixel_voxel_face_gpu_index_count{0};
  uint32_t renderer_pixel_voxel_face_gpu_instances{0};
  uint8_t renderer_pixel_voxel_face_texture_ready{0};
  uint32_t renderer_pixel_voxel_face_texture_id{0};
  float renderer_pixel_opaque_hit_distance{-1.0f};
  int32_t renderer_pixel_voxel_chunk_x{0};
  int32_t renderer_pixel_voxel_chunk_y{0};
  int32_t renderer_pixel_voxel_chunk_z{0};
  /// Exact ownership state for the column containing the voxel-ray hit.
  /// Queue kind follows relight_queue_kind (0 none, 1 priority, 2 far,
  /// 3 keyed/no deque, 6 deferred visible, 7 deferred far).
  uint8_t renderer_pixel_voxel_chunk_pending_light{0};
  uint8_t renderer_pixel_voxel_chunk_async_relight_inflight{0};
  uint8_t renderer_pixel_voxel_chunk_relight_queue_kind{0};
  uint8_t renderer_pixel_voxel_chunk_relight_y_band_defined{0};
  int32_t renderer_pixel_voxel_chunk_relight_queue_index{-1};
  int32_t renderer_pixel_voxel_chunk_relight_queue_size{0};
  uint8_t renderer_pixel_voxel_chunk_flow_ticket_flags{0};
  uint8_t renderer_pixel_voxel_chunk_defer_until_lit{0};
  uint8_t renderer_pixel_voxel_chunk_soft_defer_held{0};
  uint8_t renderer_pixel_voxel_chunk_has_settled_light{0};
  uint64_t renderer_pixel_voxel_chunk_attempt_id{0};
  uint64_t renderer_pixel_voxel_chunk_settled_light_rev{0};
  uint64_t renderer_pixel_voxel_chunk_field_light_rev{0};
  uint32_t renderer_pixel_voxel_chunk_nonair{0};
  uint64_t renderer_pixel_voxel_chunk_mesh_revision{0};
  uint64_t renderer_pixel_voxel_chunk_published_geom_rev{0};
  uint64_t renderer_pixel_voxel_chunk_published_light_rev{0};
  /// Bits: drawable mesh, satisfying mesh, draw-ready slice, live GPU draw.
  uint8_t renderer_pixel_voxel_chunk_render_flags{0};
  /// CPU opaque, CPU transparent, packed opaque, packed transparent refs.
  uint8_t renderer_pixel_voxel_chunk_ref_flags{0};
  uint8_t renderer_pixel_voxel_chunk_column_reason{0};
  uint8_t renderer_pixel_voxel_chunk_face_debt_mask{0};
  uint16_t renderer_pixel_voxel_chunk_mdi_command_count{0};
  uint16_t renderer_pixel_voxel_chunk_mdi_visible_command_count{0};
  uint32_t renderer_pixel_voxel_chunk_mdi_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_mdi_visible_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_gpu_slot_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_source_index_count{0};
  /// Packed fallback status for the pixel-hit chunk: selected into the opaque
  /// fallback list, slot present, slice gate open, usable ranges/textures, and
  /// glDrawArrays calls actually issued by that list.
  uint8_t renderer_pixel_voxel_chunk_packed_draw_selected{0};
  uint8_t renderer_pixel_voxel_chunk_packed_draw_path_ready{0};
  uint8_t renderer_pixel_voxel_chunk_packed_slot_present{0};
  uint8_t renderer_pixel_voxel_chunk_packed_slice_ready{0};
  uint16_t renderer_pixel_voxel_chunk_packed_opaque_range_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_texture_ready_range_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_draw_call_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_missing_texture_entry_count{0};
  uint16_t renderer_pixel_voxel_chunk_packed_zero_texture_id_range_count{0};
  int32_t renderer_pixel_voxel_chunk_packed_first_opaque_range_block_id{-1};
  int32_t renderer_pixel_voxel_chunk_packed_first_missing_texture_block_id{-1};
  int32_t renderer_pixel_voxel_chunk_packed_first_zero_texture_id_block_id{-1};
  uint32_t renderer_pixel_voxel_chunk_packed_slot_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_packed_opaque_range_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_packed_drawn_quad_count{0};
  uint32_t renderer_pixel_voxel_chunk_packed_drawn_index_count{0};
  uint32_t renderer_pixel_voxel_chunk_work_owner_flags{0};
  uint8_t renderer_pixel_voxel_chunk_dirty_queue_kind{0};
  int32_t renderer_pixel_voxel_chunk_dirty_queue_index{-1};
  int32_t renderer_pixel_voxel_chunk_dirty_queue_size{0};
  uint64_t renderer_pixel_voxel_chunk_dirty_queue_age_frames{0};
  uint8_t renderer_pixel_voxel_chunk_scheduled_this_frame{0};
  uint8_t renderer_pixel_voxel_chunk_demand_has_active_attempt{0};
  uint8_t renderer_pixel_voxel_chunk_demand_active_stage{0};
  uint64_t renderer_pixel_voxel_chunk_demand_desired_geom_rev{0};
  uint64_t renderer_pixel_voxel_chunk_demand_desired_light_rev{0};
  int32_t renderer_pixel_opaque_chunk_x{0};
  int32_t renderer_pixel_opaque_chunk_y{0};
  int32_t renderer_pixel_opaque_chunk_z{0};
  /// Lifecycle identity for the opaque depth-hit chunk. The generic
  /// world_epoch/incarnation fields may describe the sea-plane sample.
  uint64_t renderer_pixel_opaque_world_epoch{0};
  uint64_t renderer_pixel_opaque_incarnation{0};
  uint32_t renderer_pixel_opaque_chunk_nonair{0};
  uint64_t renderer_pixel_opaque_chunk_content_revision{0};
  uint64_t renderer_pixel_opaque_mesh_revision{0};
  uint64_t renderer_pixel_opaque_published_geom_rev{0};
  uint64_t renderer_pixel_opaque_published_light_rev{0};
  uint64_t renderer_pixel_opaque_field_light_rev{0};
  uint64_t renderer_pixel_opaque_field_incarnation{0};
  uint32_t renderer_pixel_opaque_source_index_count{0};
  /// Closest CPU mesh triangle or actual packed draw-SSBO quad light at the
  /// opaque depth hit; source kind and payload validity disambiguate paths.
  /// 0=unobserved,1=CPU published vertices,2=actual packed draw SSBO words.
  uint8_t renderer_pixel_opaque_light_source_kind{0};
  // Primary CPU batch, witness, binding, eligible, ray, proximity, plane, frame cap.
  uint8_t renderer_pixel_primary_stages{0};
  uint16_t renderer_pixel_primary_depth_steps{65535};
  BoundFieldPixelEvidence renderer_pixel_opaque_bound_field;
  uint8_t renderer_pixel_opaque_source_candidate_chunks{0};
  uint8_t renderer_pixel_opaque_source_neighbor_matches{0};
  uint8_t renderer_pixel_opaque_source_neighbor_recovered{0};
  uint8_t renderer_pixel_opaque_packed_light_payload_valid{0};
  uint32_t renderer_pixel_opaque_packed_light_quad_count{0};
  uint8_t renderer_pixel_opaque_vertex_light_valid{0};
  int32_t renderer_pixel_opaque_vertex_light_block_id{-1};
  int32_t renderer_pixel_opaque_vertex_light_face_index{-1};
  float renderer_pixel_opaque_vertex_light_distance{-1.0f};
  float renderer_pixel_opaque_vertex_sky_light{0.0f};
  float renderer_pixel_opaque_vertex_block_light{0.0f};
  float renderer_pixel_opaque_vertex_light_preview{0.0f};
  /// Exact depth-hit chunk's mesh-gate preview, separate from the sea-plane
  /// sample stored in renderer_gate_flags bit 22.
  uint8_t renderer_pixel_opaque_preview_shader_override{0};
  uint64_t renderer_pixel_opaque_meshed_light_rev{0};
  uint8_t renderer_pixel_opaque_live_face_light_valid{0};
  uint8_t renderer_pixel_opaque_live_face_light_packed{0};
  uint8_t renderer_pixel_opaque_live_face_light_source{2};
  uint8_t renderer_pixel_opaque_demand_present{0};
  uint8_t renderer_pixel_opaque_demand_has_active_attempt{0};
  uint8_t renderer_pixel_opaque_demand_has_settled_light{0};
  uint8_t renderer_pixel_opaque_demand_active_stage{0};
  uint64_t renderer_pixel_opaque_demand_desired_geom_rev{0};
  uint64_t renderer_pixel_opaque_demand_published_geom_rev{0};
  uint64_t renderer_pixel_opaque_demand_desired_light_rev{0};
  uint64_t renderer_pixel_opaque_demand_published_light_rev{0};
  uint64_t renderer_pixel_opaque_demand_settled_light_rev{0};
  double renderer_pixel_opaque_demand_attempt_age_ms{0.0};
  double renderer_pixel_opaque_demand_progress_age_ms{0.0};
  /// Ref bits: opaque CPU, transparent CPU, packed opaque, packed transparent.
  uint8_t renderer_pixel_opaque_ref_flags{0};
  uint8_t renderer_pixel_opaque_drawable{0};
  uint8_t renderer_pixel_opaque_draw_ready{0};
  uint8_t renderer_pixel_opaque_live_gpu{0};
  /// MDI pass bits 0..2: opaque, cutout, transparent; resident vs visible.
  uint8_t renderer_pixel_opaque_mdi_resident_pass_flags{0};
  uint8_t renderer_pixel_opaque_mdi_visible_pass_flags{0};
  uint32_t renderer_pixel_opaque_mdi_index_count{0};
  uint32_t renderer_pixel_opaque_mdi_visible_index_count{0};
  uint8_t renderer_pixel_opaque_stale_light_remesh_pending{0};
  /// sample_kind=3: 1=settled field needs mesh-only repair; 0=relight target.
  uint8_t draw_gate_repair_mode{0};
  /// Persistence relight queue location/band for renderer, focus, and
  /// draw-gate samples. sample_kind=2 and 8 populate exact FIFO position/band;
  /// kind 3 also emits the capture-target scan that selected the queue entry.
  /// 0=not keyed, 1=priority deque, 2=far deque, 3=keyed but absent from deque,
  /// 6=bounded exact visible target awaiting capture-dequeue promotion,
  /// 7=durable far relight awaiting FIFO admission.
  /// Other trace kinds may reuse this byte for their own queue classification.
  uint8_t relight_queue_kind{0};
  uint8_t relight_y_band_defined{0};
  int32_t relight_queue_index{-1};
  int32_t relight_queue_size{0};
  /// Focus sample queue ownership: 0=not dirty, 1=first mesh, 2=priority
  /// remesh, 3=ordinary remesh.
  uint8_t mesh_dirty_queue_kind{0};
  int32_t mesh_dirty_queue_index{-1};
  int32_t mesh_dirty_queue_size{0};
  uint64_t mesh_dirty_queue_age_frames{0};
  /// sample_kind=3/7 bits: dirty, async build, remesh-after-apply, GPU apply,
  /// GPU queued, GPU kicked/dispatched, and GPU extract owner.
  uint32_t mesh_work_owner_flags{0};
  /// sample_kind=8, 2, and 0 bitset: PendingLight map, persistence FIFO key,
  /// async relight in flight, defer-until-lit, SoftDeferHeld, column LitReady,
  /// lit gate required, ColumnFlow repair ticket (bits 0..7), and durable far
  /// relight awaiting FIFO admission (bit 8).
  uint32_t relight_owner_flags{0};
  /// ColumnFlowScheduler ticket kinds: RelightThenMesh, FirstMesh,
  /// RemeshSeam, PromoteRelight (bits 0..3).
  uint8_t column_flow_ticket_flags{0};
  uint8_t column_emerge_stage{0};
  int32_t relight_band_min_y{0};
  int32_t relight_band_max_y{-1};
  /// sample_kind=5: counts through CollectDrawGateRelightTargets filters.
  uint32_t draw_gate_scan_recent_n{0};
  uint32_t draw_gate_scan_recent_age_n{0};
  uint32_t draw_gate_scan_radius_n{0};
  uint32_t draw_gate_scan_drawable_n{0};
  uint32_t draw_gate_scan_repairable_n{0};
  uint32_t draw_gate_scan_target_n{0};
  /// sample_kind=12/13: camera-band census totals captured at a new high-water
  /// mark; 12 is no-drawable, 13 is unowned.
  uint32_t camera_band_solid_no_drawable_n{0};
  uint32_t camera_band_solid_unowned_n{0};
  /// sample_kind=14: bounded FirstMesh survivor frontier snapshot. Queue scan
  /// is limited to the first 64 items and emits at most one aged solid slice
  /// per scheduling tick while opt-in visual tracing is enabled.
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
  double frontier_snapshot_ms{0.0};
  double frontier_snapshot_budget_ms{0.0};
  double frontier_tick_elapsed_ms{0.0};
  double frontier_tick_budget_ms{0.0};
  /// sample_kind=0 bits: ticket, progress, sticky, pending_replace,
  /// column_light_revs_match, drawable, any_dark_face, dirty,
  /// remesh_after_apply, gpu_pending, inflight, column_has_stale_dark,
  /// gpu_resident, slice_stale_dark, lit_drawable, active_attempt.
  /// sample_kind=1 bits 0..8: drawable, satisfying, dirty, inflight,
  /// gpu_pending, gpu_extract, live_gpu, draw_gate_ready, remesh_after_apply.
  /// Bits 9..15 classify dark/light/column readiness. Bits 16..22 identify
  /// repair, relight, dependency queue ownership, and legal-dark settlement.
  /// Bits 23..25 identify OpenSky, LightRepair, and true-dark state.
  /// Bits 26..27 split GPU apply into queued and kicked/dispatched phases.
  /// Bits 28..31 identify live ColumnFlow tickets by work kind.
  /// sample_kind=6: bit 14 marks a FirstMesh candidate attempted by the
  /// forward-facing mid-range schedule reservation.
  /// sample_kind=4/6/7/11: bit 15 marks a queued ScreenRay remesh pin and bit
  /// 16 marks a candidate admitted through the bounded over-budget reserve.
  uint32_t flags{0};
};

struct VisibilityLatencyMetric
{
  uint64_t count{0};
  double totalMs{0.0};
  double medianMs{0.0};
  double p95Ms{0.0};
  double maxMs{0.0};
};

/// Opt-in, process-local timing from a request to its actual publication.
/// Unlike EditToFirstMeshMs, editToPublish includes asynchronous completion.
struct VisibilityLatencySummary
{
  VisibilityLatencyMetric demandToPublish;
  VisibilityLatencyMetric demandToLightSettled;
  VisibilityLatencyMetric lightSettledToPublish;
  VisibilityLatencyMetric editToPublish;
  VisibilityLatencyMetric meshCreatedToAdmitted;
  VisibilityLatencyMetric meshCreatedToStarted;
  VisibilityLatencyMetric meshBuild;
  VisibilityLatencyMetric meshBuiltToPublish;
  VisibilityLatencyMetric meshCreatedToPublish;
  uint64_t attemptsCreated{0};
  uint64_t attemptsTerminalWithoutPublish{0};
  uint64_t attemptsRetained{0};
  uint64_t attemptsRejected{0};
  uint64_t attemptsCancelled{0};
  uint64_t attemptsOrphanCancelled{0};
  uint64_t attemptsSupersededCancelled{0};
  uint64_t attemptsReminted{0};
  uint64_t meshJobsTerminalWithoutPublish{0};
  uint64_t relightSoftCapDeferred{0};
  uint64_t relightVisibleReplacementDeferred{0};
  uint64_t relightFarthestTrimDeferred{0};
  uint64_t relightOtherDeferred{0};
  uint64_t relightUniqueDeferredColumns{0};
  uint64_t pendingAttempts{0};
  uint64_t pendingEdits{0};
};

enum class RelightDeferralReason : uint8_t
{
  SoftCapOverflow = 0,
  VisibleExactReplacement,
  FarthestTrim,
  Other
};

class UJobStageTrace
{
public:
  static constexpr size_t kRingCapacity = 256;
  static constexpr size_t kLatencyAccumulatorWindowCapacity = 16384;
  /// Bounded worker/GPU lifecycle history retained for sampled visible slices.
  static constexpr size_t kVisualLifecycleRingCapacity = 8192;
  /// Bounded demand-owner transitions for slices sampled by the renderer trace.
  static constexpr size_t kDemandTransitionRingCapacity = 16384;
  /// Independent retention for open-sky inputs/dependents across startup.
  static constexpr size_t kOpenSkyLifecycleRingCapacity = 8192;
  static constexpr size_t kOpenSkyDemandTransitionRingCapacity = 8192;
  static constexpr size_t kCullDecisionRingCapacity = 64;
  static constexpr size_t kVisualBlackTraceRingCapacity = 1024;
  /// Keep the narrow opt-in M483 draw-state window independently bounded.
  static constexpr size_t kGpuDrawStateTraceRingCapacity = 512;
  /// Preserve fluid draw witnesses independently from high-rate census rows.
  static constexpr size_t kFluidDrawWitnessTraceRingCapacity = 256;
  // M466 filled 65,536 pixel rows and retained only the last ~40.8k frame
  // epochs. Keep room for the full M335 route's synchronized 5x20 samples and
  // its periodic 4x20 probes, with headroom for focus/peak captures.
  static constexpr size_t kVisualPixelTraceRingCapacity = 196608;
  /// Retain a full opt-in history of bounded streaming screen-ray probes.
  // M466 filled 8,192 rows at focus -550..-836, covering only about a third
  // of M335. Four times that observed history covers a complete route pass.
  static constexpr size_t kScreenRayTraceRingCapacity = 32768;
  static constexpr size_t kRendererGateTraceRingCapacity = 4096;
  static constexpr size_t kFrustumCoverageTraceRingCapacity = 256;
  /// Preserve each sparse per-frame geometric-frustum census independently
  /// from high-rate generic visual traces.
  static constexpr size_t kFrustumProbeSummaryTraceRingCapacity = 1024;
  /// Preserve projected renderer-state witnesses for every retained
  /// camera-band peak slice independently from per-frame candidate samples.
  static constexpr size_t kCameraBandPeakRenderProbeTraceRingCapacity = 256;
  static constexpr size_t kVisualBlackAttributionTraceRingCapacity = 1024;
  static constexpr size_t kVisualRepairTraceRingCapacity = 2048;
  static constexpr size_t kMeshScheduleTraceRingCapacity = 1024;
  static constexpr size_t kPriorityRemeshTraceRingCapacity = 2048;
  static constexpr size_t kWatchedMeshScheduleTraceRingCapacity = 512;
  /// Preserve exact slice ownership only for the latest no-drawable/unowned
  /// camera-band high-water snapshots; the rings are cleared on each new peak.
  static constexpr size_t kCameraBandPeakTraceRingCapacity = 256;
  /// Retain enough opt-in frontier samples to cover a complete M335 route.
  static constexpr size_t kFirstMeshFrontierTraceRingCapacity = 4096;
  static constexpr size_t kFirstMeshFlowTraceRingCapacity = 8192;
  /// Targeted scheduler history for active camera-band high-water slices.
  static constexpr size_t kCameraBandPeakScheduleTraceRingCapacity = 4096;
  static constexpr size_t kVisualBlackTraceDumpCapacity =
      kVisualBlackTraceRingCapacity +
      kRendererGateTraceRingCapacity +
      kFrustumCoverageTraceRingCapacity +
      kFrustumProbeSummaryTraceRingCapacity +
      kCameraBandPeakRenderProbeTraceRingCapacity +
      kVisualBlackAttributionTraceRingCapacity +
      kVisualRepairTraceRingCapacity + kMeshScheduleTraceRingCapacity +
      kPriorityRemeshTraceRingCapacity +
      kWatchedMeshScheduleTraceRingCapacity + kVisualPixelTraceRingCapacity +
      kScreenRayTraceRingCapacity + 2 * kCameraBandPeakTraceRingCapacity +
      kFirstMeshFrontierTraceRingCapacity + kFirstMeshFlowTraceRingCapacity +
      kCameraBandPeakScheduleTraceRingCapacity +
      kGpuDrawStateTraceRingCapacity + kFluidDrawWitnessTraceRingCapacity;

  static void Note(const JobStageSpan &span);
  /// Toggle general job-ring recording (default true; relaxed-atomic fast path).
  static void SetJobTraceEnabled(bool enabled) noexcept;
  static bool IsJobTraceEnabled() noexcept;
  /// Toggle cull-decision ring recording (default follows VisualBlackTraceEnabled
  /// until explicitly enabled by FramePerfMonitor or tests).
  static void SetCullDecisionTraceEnabled(bool enabled) noexcept;
  static bool IsCullDecisionTraceEnabled() noexcept;
  /// Test-only overrides (-1 = env default, 0 = disabled, 1 = enabled).
  static void SetVisibilityLatencyEnabledForTest(int8_t mode) noexcept;
  static void SetVisualBlackTraceEnabledForTest(int8_t mode) noexcept;
  /// Current heap bytes allocated across visual-black and watched trace rings.
  static size_t GetEstimatedTraceRingBytes() noexcept;
  /// Clear trace rings and reset overrides for isolated unit tests.
  static void ResetForTest();
  /// Record the final retirement/cancellation reason and elapsed job age.
  static void NoteTerminal(JobStageSpan span, JobStage terminal_stage,
                           JobTerminalReason reason);
  /// Retain lifecycle events for a chunk selected by the opt-in frustum trace.
  static void WatchVisualChunk(int32_t cx, int32_t cy, int32_t cz);
  /// Pin open-sky source/dependent coordinates in a bounded diagnostic set.
  static void WatchOpenSkyLifecycleChunk(int32_t cx, int32_t cy, int32_t cz);
  static bool IsVisualChunkWatched(int32_t cx, int32_t cy, int32_t cz);
  /// Retain peak chunks as scheduler targets for a bounded frame window.
  static void WatchCameraBandPeakChunk(int32_t cx, int32_t cy, int32_t cz,
                                       uint64_t frame_epoch,
                                       uint8_t peak_kind);
  static bool IsCameraBandPeakChunkWatched(int32_t cx, int32_t cy, int32_t cz,
                                           uint64_t frame_epoch,
                                           uint8_t *peak_kind = nullptr);
  static void ForEachCameraBandPeakChunkWatched(
      uint64_t frame_epoch,
      void (*fn)(int32_t, int32_t, int32_t, uint8_t, void *), void *ctx);
  static void ForEachWatchedNewest(
      size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx);
  static void ForEachOpenSkyLifecycleNewest(
      size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx);
  /// Publish the world's current streaming frame for asynchronous demand traces.
  static void SetStreamingFrameEpoch(uint64_t frame_epoch);
  /// Read the current streaming frame for coordinate-scoped diagnostic events.
  static uint64_t GetStreamingFrameEpoch();
  static void NoteDemandTransition(const DemandTransitionSpan &span);
  static void NoteBlockEdit(int32_t cx, int32_t cy, int32_t cz,
                            double event_ms = 0.0);
  static void NoteRelightDeferred(int32_t cx, int32_t cz,
                                  RelightDeferralReason reason);
  static VisibilityLatencySummary GetVisibilityLatencySummary();
  static void ResetVisibilityLatencySummary();
  static void NoteMeshRevisionBump(DemandTransitionSpan span,
                                   uint64_t revision_before,
                                   uint64_t revision_after,
                                   MeshRevisionBumpReason reason,
                                   uint32_t owner_flags);
  static void ForEachDemandTransitionNewest(
      size_t max_n, void (*fn)(const DemandTransitionSpan &, void *),
      void *ctx);
  static void ForEachOpenSkyDemandTransitionNewest(
      size_t max_n, void (*fn)(const DemandTransitionSpan &, void *),
      void *ctx);
  static size_t Size();
  static bool Get(size_t newest_index, JobStageSpan &out);
  /// Emit compact JSONL lines (kind=job_trace) into an open ostream-like sink
  /// via callback; used by FramePerfMonitor emergency dump.
  static void ForEachNewest(size_t max_n,
                            void (*fn)(const JobStageSpan &, void *), void *ctx);
  /// Cull decisions are high volume and must not evict lifecycle transitions.
  static void ForEachCullDecisionNewest(
      size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx);
  static bool VisualBlackTraceEnabled();
  static void NoteVisualBlack(const VisualBlackTraceRecord &record);
  static void NoteCameraBandPeakSchedule(
      const VisualBlackTraceRecord &record);
  /// True when a camera-band peak was recorded during this render epoch.
  /// Lets the renderer take one synchronized sparse pixel/depth sample.
  static bool HasCameraBandPeakTraceForFrame(uint64_t frame_epoch);
  /// True when the streaming screen-ray grid was recorded during this render
  /// epoch. Lets an opt-in diagnostic pixel probe sample the same coordinates.
  static bool HasScreenRayTraceForFrame(uint64_t frame_epoch);
  /// Mark a near-focus visual-hole rising edge. The renderer may observe it
  /// after the streaming frame advances, so keep the source epoch available
  /// until its next pixel-probe decision.
  static void MarkVisualHoleEventForFrame(uint64_t frame_epoch);
  static uint64_t GetLatestVisualHoleEventFrameEpoch();
  /// True when the focus census found a FullyDarkStalledTicket slice during
  /// this render epoch. Lets an opt-in pixel probe capture that exact frame.
  static bool HasStalledVisualBlackTraceForFrame(uint64_t frame_epoch);
  static void ForEachCameraBandPeakTraceForFrame(
      uint64_t frame_epoch,
      void (*fn)(const VisualBlackTraceRecord &, void *), void *ctx);
  /// Clear the latest high-water snapshot ring for sample_kind 12 or 13.
  static void ResetCameraBandPeakTrace(uint8_t sample_kind);
  /// Dump each trace class from its own bounded ring. max_n is applied per
  /// class so high-rate view samples cannot evict repair/schedule evidence.
  static void ForEachVisualBlackNewest(
      size_t max_n, void (*fn)(const VisualBlackTraceRecord &, void *),
      void *ctx);
  static const char *StageName(JobStage s);
  static const char *DemandTransitionName(DemandTransitionKind kind);
  static const char *MeshRevisionBumpReasonName(
      MeshRevisionBumpReason reason);
  static const char *TerminalReasonName(JobTerminalReason reason);
  /// A36 S1: note cull exclusion for a tracked chunk (bounded ring).
  static void NoteCullDecision(int32_t cx, int32_t cy, int32_t cz,
                               uint8_t cull_decision, uint64_t attempt_id = 0,
                               uint64_t published_rev = 0);
};

} // namespace cutum

#endif
