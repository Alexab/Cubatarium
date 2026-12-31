#include "World/Diagnostics/EnterLitDiagnostics.h"

#include "Core/Platform/GameDataRoot.h"
#include "Core/Platform/Log.h"
#include "Core/Environment.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "glog/logging.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace cutum
{

namespace
{

std::mutex g_session_mutex;
std::ofstream g_jsonl;
std::string g_session_owner;
uint64_t g_session_id{0};
uint64_t g_next_session_id{1};
bool g_session_open{false};
std::chrono::steady_clock::time_point g_session_start{};
double g_last_heartbeat_elapsed_ms{-1.0};
bool g_profile_logged{false};

struct StepAccumulator
{
  int frame_count{0};
  double drain_mesh_sum{0.0};
  double gate_drain_sum{0.0};
  double lit_pass_sum{0.0};
  double relight_drain_sum{0.0};
  double mesh_emerge_sum{0.0};
  double mesh_immediate_sum{0.0};
  double drain_mesh_max{0.0};
  double gate_drain_max{0.0};
  double lit_pass_max{0.0};
  double relight_drain_max{0.0};
  double mesh_emerge_max{0.0};
  std::vector<double> wall_samples;

  void Add(const EnterWarmupStepSample &s)
  {
    ++frame_count;
    drain_mesh_sum += s.drain_mesh_ms;
    gate_drain_sum += s.gate_drain_ms;
    lit_pass_sum += s.lit_pass_ms;
    relight_drain_sum += s.relight_drain_ms;
    mesh_emerge_sum += s.mesh_emerge_ms;
    mesh_immediate_sum += s.mesh_immediate_ms;
    drain_mesh_max = std::max(drain_mesh_max, s.drain_mesh_ms);
    gate_drain_max = std::max(gate_drain_max, s.gate_drain_ms);
    lit_pass_max = std::max(lit_pass_max, s.lit_pass_ms);
    relight_drain_max = std::max(relight_drain_max, s.relight_drain_ms);
    mesh_emerge_max = std::max(mesh_emerge_max, s.mesh_emerge_ms);
    const double wall =
        s.drain_mesh_ms + s.gate_drain_ms + s.lit_pass_ms;
    wall_samples.push_back(wall);
  }

  double P95Wall() const
  {
    if (wall_samples.empty())
    {
      return 0.0;
    }
    std::vector<double> sorted = wall_samples;
    std::sort(sorted.begin(), sorted.end());
    const size_t idx =
        std::min(sorted.size() - 1,
                 static_cast<size_t>(static_cast<double>(sorted.size()) * 0.95));
    return sorted[idx];
  }
};

StepAccumulator g_steps;
bool g_gate_was_active{false};
double g_first_presentable_ms{-1.0};
double g_ttf_correct_proxy_ms{-1.0};
uint64_t g_prev_mesh_apply_stale{0};
uint64_t g_prev_mesh_discarded_late{0};

std::string MakeSessionPath()
{
  const auto now = std::chrono::system_clock::now();
  const auto t = std::chrono::system_clock::to_time_t(now);
  std::tm tm_buf{};
#ifdef _WIN32
  localtime_s(&tm_buf, &t);
#else
  localtime_r(&t, &tm_buf);
#endif
  std::ostringstream oss;
  oss << "enter_lit_" << std::put_time(&tm_buf, "%Y%m%d-%H%M%S") << ".jsonl";
  const auto logs_dir = GetExecutableDirectory() / "logs";
  return (logs_dir / oss.str()).string();
}

void WriteJsonlLine(const EnterLitSample &s, const char *kind = nullptr)
{
  if (!g_jsonl.is_open())
  {
    return;
  }
  g_jsonl << "{\"gate_id\":" << g_session_id << ",\"gate_owner\":\""
          << g_session_owner
          << "\",\"elapsed_ms\":" << s.elapsed_ms
          << ",\"snapshot_debt\":"
          << s.snapshot_debt << ",\"snapshot_size\":" << s.snapshot_size
          << ",\"pending_global\":" << s.pending_global << ",\"fifo_n\":"
          << s.fifo_n << ",\"inflight\":" << s.inflight
          << ",\"relight_fifo_n\":" << s.relight_fifo_n
          << ",\"relight_inflight_n\":" << s.relight_inflight_n
          << ",\"chunk_resident\":" << s.chunk_resident
          << ",\"streaming_frozen\":" << (s.streaming_frozen ? 1 : 0)
          << ",\"enter_lit_gate_active\":" << (s.enter_lit_gate_active ? 1 : 0)
          << ",\"settle_reason\":\"" << s.settle_reason << "\""
          << ",\"gate_elapsed_ms\":" << s.gate_elapsed_ms
          << ",\"gate_end\":" << s.gate_end
          << ",\"first_presentable_ms\":" << s.first_presentable_ms
          << ",\"ttf_correct_proxy_ms\":" << s.ttf_correct_proxy_ms
          << ",\"mesh_apply_stale_delta\":" << s.mesh_apply_stale_delta
          << ",\"mesh_discarded_late_delta\":" << s.mesh_discarded_late_delta
          << ",\"mesh_dirty\":" << (s.mesh_dirty ? 1 : 0)
          << ",\"mesh_missing_greedy\":" << (s.mesh_missing_greedy ? 1 : 0)
          << ",\"mesh_gpu_pending_near\":" << s.mesh_gpu_pending_near
          << ",\"mesh_async_pending\":" << (s.mesh_async_pending ? 1 : 0)
          << ",\"mesh_async_raw_pending_near\":"
          << (s.mesh_async_raw_pending_near ? 1 : 0)
          << ",\"mesh_async_blocker_found\":"
          << s.mesh_async_blocker_found
          << ",\"mesh_async_blocker_cx\":" << s.mesh_async_blocker_cx
          << ",\"mesh_async_blocker_cy\":" << s.mesh_async_blocker_cy
          << ",\"mesh_async_blocker_cz\":" << s.mesh_async_blocker_cz
          << ",\"mesh_async_blocker_completed\":"
          << s.mesh_async_blocker_completed
          << ",\"mesh_async_blocker_non_air_blocks\":"
          << s.mesh_async_blocker_non_air_blocks
          << ",\"mesh_async_blocker_dirty_queue_kind\":"
          << s.mesh_async_blocker_dirty_queue_kind
          << ",\"mesh_async_blocker_dirty_queue_index\":"
          << s.mesh_async_blocker_dirty_queue_index
          << ",\"mesh_async_blocker_dirty_queue_size\":"
          << s.mesh_async_blocker_dirty_queue_size
          << ",\"mesh_async_blocker_demand_active\":"
          << s.mesh_async_blocker_demand_active
          << ",\"mesh_async_blocker_demand_stage\":"
          << s.mesh_async_blocker_demand_stage
          << ",\"mesh_async_blocker_attempt_id\":"
          << s.mesh_async_blocker_attempt_id
          << ",\"mesh_async_blocker_desired_geom_rev\":"
          << s.mesh_async_blocker_desired_geom_rev
          << ",\"mesh_async_blocker_published_geom_rev\":"
          << s.mesh_async_blocker_published_geom_rev
          << ",\"mesh_visual_warmup\":" << (s.mesh_visual_warmup ? 1 : 0)
          << ",\"ring_not_ready\":" << s.ring_not_ready
          << ",\"relight_completed_n\":" << s.relight_completed_n
          << ",\"stage_skip_remesh_pending_light\":"
          << s.stage_skip_remesh_pending_light
          << ",\"relight_fifo_dropped\":" << s.relight_fifo_dropped
          << ",\"top_dirty_cx\":" << s.top_dirty_cx
          << ",\"top_dirty_cz\":" << s.top_dirty_cz
          << ",\"gate_miss_cx\":" << s.gate_miss_cx
          << ",\"gate_miss_cy\":" << s.gate_miss_cy
          << ",\"gate_miss_cz\":" << s.gate_miss_cz
          << ",\"gate_miss_found\":" << s.gate_miss_found
          << ",\"gate_miss_chunk_resident\":"
          << s.gate_miss_chunk_resident
          << ",\"gate_miss_non_air_blocks\":"
          << s.gate_miss_non_air_blocks
          << ",\"gate_miss_content_revision\":"
          << s.gate_miss_content_revision
          << ",\"gate_miss_soft_held\":" << s.gate_miss_soft_held
          << ",\"gate_miss_defer\":" << s.gate_miss_defer
          << ",\"gate_miss_inflight\":" << s.gate_miss_inflight
          << ",\"gate_miss_has_greedy\":" << s.gate_miss_has_greedy
          << ",\"gate_miss_drawable\":" << s.gate_miss_drawable
          << ",\"gate_miss_gpu_resident\":" << s.gate_miss_gpu_resident
          << ",\"gate_miss_gpu_quad\":" << s.gate_miss_gpu_quad
          << ",\"gate_miss_satisfying\":" << s.gate_miss_satisfying
          << ",\"gate_miss_dirty_queue_kind\":"
          << static_cast<int>(s.gate_miss_dirty_queue_kind)
          << ",\"gate_miss_dirty_queue_index\":"
          << s.gate_miss_dirty_queue_index
          << ",\"gate_miss_dirty_queue_size\":"
          << s.gate_miss_dirty_queue_size
          << ",\"gate_miss_dirty_age_frames\":"
          << s.gate_miss_dirty_age_frames
          << ",\"gate_miss_demand_active\":" << s.gate_miss_demand_active
          << ",\"gate_miss_demand_stage\":" << s.gate_miss_demand_stage
          << ",\"gate_miss_attempt_id\":" << s.gate_miss_attempt_id
          << ",\"gate_miss_desired_geom_rev\":"
          << s.gate_miss_desired_geom_rev
          << ",\"gate_miss_published_geom_rev\":"
          << s.gate_miss_published_geom_rev
          << ",\"gate_miss_attempt_age_ms\":"
          << s.gate_miss_attempt_age_ms
          << ",\"gate_miss_progress_age_ms\":"
          << s.gate_miss_progress_age_ms
          << ",\"remesh_after_apply_n\":" << s.remesh_after_apply_n
          << ",\"stuck_dirty_cx\":" << s.stuck_dirty_cx
          << ",\"stuck_dirty_cy\":" << s.stuck_dirty_cy
          << ",\"stuck_dirty_cz\":" << s.stuck_dirty_cz
          << ",\"stuck_dirty_found\":" << s.stuck_dirty_found
          << ",\"stuck_dirty_queue_kind\":"
          << static_cast<int>(s.stuck_dirty_queue_kind)
          << ",\"stuck_dirty_queue_index\":" << s.stuck_dirty_queue_index
          << ",\"stuck_dirty_queue_size\":" << s.stuck_dirty_queue_size
          << ",\"stuck_dirty_age_frames\":" << s.stuck_dirty_age_frames
          << ",\"stuck_demand_active\":" << s.stuck_demand_active
          << ",\"stuck_demand_stage\":" << s.stuck_demand_stage
          << ",\"stuck_attempt_id\":" << s.stuck_attempt_id
          << ",\"stuck_desired_geom_rev\":"
          << s.stuck_desired_geom_rev
          << ",\"stuck_published_geom_rev\":"
          << s.stuck_published_geom_rev
          << ",\"stuck_attempt_age_ms\":" << s.stuck_attempt_age_ms
          << ",\"stuck_progress_age_ms\":" << s.stuck_progress_age_ms
          << ",\"suppress_relight_seam\":" << (s.suppress_relight_seam ? 1 : 0)
          << ",\"mark_relit_raa_total\":" << s.mark_relit_raa_total
          << ",\"ring_blocker\":\"" << (s.ring_blocker ? s.ring_blocker : "none")
          << "\""
          << ",\"raa_commit_mark_dirty_n\":" << s.raa_commit_mark_dirty_n
          << ",\"markdirty_to_raa_n\":" << s.markdirty_to_raa_n
          << ",\"gpu_kick_n\":" << s.gpu_kick_n
          << ",\"gpu_finish_n\":" << s.gpu_finish_n
          << ",\"mark_relit_prefer_kick_n\":" << s.mark_relit_prefer_kick_n
          << ",\"dirty_schedule_skip_inflight_n\":"
          << s.dirty_schedule_skip_inflight_n
          << ",\"pending_gpu_global\":" << s.pending_gpu_global
          << ",\"enter_lit_quiesce\":" << (s.enter_lit_quiesce ? 1 : 0)
          << ",\"dirty_n\":" << s.dirty_n
          << ",\"stuck_has_chunk\":" << s.stuck_has_chunk
          << ",\"stuck_has_drawable\":" << s.stuck_has_drawable
          << ",\"visibility_debt\":" << s.visibility_debt
          << ",\"dark_face_near_n\":" << s.dark_face_near_n
          << ",\"dark_face_void_near_n\":" << s.dark_face_void_near_n
          << ",\"enter_terminal_held_n\":" << s.enter_terminal_held_n
          << ",\"gate_done_n\":" << s.gate_done_n
          << ",\"enter_phantom_dirty_pruned_n\":"
          << s.enter_phantom_dirty_pruned_n
          << ",\"underfeet_present_ready\":" << s.underfeet_present_ready
          << ",\"spawn_mesh_ring_ready\":" << s.spawn_mesh_ring_ready
          << ",\"focus_data_census_valid\":"
          << s.focus_data_census_valid
          << ",\"focus_data_resident_solid_slice_n\":"
          << s.focus_data_resident_solid_slice_n
          << ",\"focus_data_resident_air_slice_n\":"
          << s.focus_data_resident_air_slice_n
          << ",\"focus_data_absent_slice_n\":"
          << s.focus_data_absent_slice_n
          << ",\"focus_data_non_air_voxel_n\":"
          << s.focus_data_non_air_voxel_n
          << ",\"focus_data_band_solid_slice_n\":"
          << s.focus_data_band_solid_slice_n
          << ",\"focus_data_band_solid_mesh_n\":"
          << s.focus_data_band_solid_mesh_n
          << ",\"focus_data_band_solid_gpu_live_n\":"
          << s.focus_data_band_solid_gpu_live_n
          << ",\"focus_data_camera_band_solid_slice_n\":"
          << s.focus_data_camera_band_solid_slice_n
          << ",\"focus_data_camera_band_no_drawable_n\":"
          << s.focus_data_camera_band_no_drawable_n
          << ",\"focus_data_camera_band_satisfying_n\":"
          << s.focus_data_camera_band_satisfying_n
          << ",\"focus_data_camera_band_pending_work_n\":"
          << s.focus_data_camera_band_pending_work_n
          << ",\"focus_data_camera_band_unowned_n\":"
          << s.focus_data_camera_band_unowned_n
          << ",\"focus_data_camera_band_dirty_n\":"
          << s.focus_data_camera_band_dirty_n
          << ",\"focus_data_camera_band_oldest_dirty_age_frames\":"
          << s.focus_data_camera_band_oldest_dirty_age_frames
          << ",\"focus_data_camera_band_oldest_dirty_cx\":"
          << s.focus_data_camera_band_oldest_dirty_cx
          << ",\"focus_data_camera_band_oldest_dirty_cy\":"
          << s.focus_data_camera_band_oldest_dirty_cy
          << ",\"focus_data_camera_band_oldest_dirty_cz\":"
          << s.focus_data_camera_band_oldest_dirty_cz
          << ",\"focus_data_oldest_dirty_found\":"
          << s.focus_data_oldest_dirty_found
          << ",\"focus_data_oldest_dirty_queue_kind\":"
          << s.focus_data_oldest_dirty_queue_kind
          << ",\"focus_data_oldest_dirty_queue_index\":"
          << s.focus_data_oldest_dirty_queue_index
          << ",\"focus_data_oldest_dirty_queue_size\":"
          << s.focus_data_oldest_dirty_queue_size
          << ",\"focus_data_oldest_dirty_chunk_resident\":"
          << s.focus_data_oldest_dirty_chunk_resident
          << ",\"focus_data_oldest_dirty_non_air_blocks\":"
          << s.focus_data_oldest_dirty_non_air_blocks
          << ",\"focus_data_oldest_dirty_drawable\":"
          << s.focus_data_oldest_dirty_drawable
          << ",\"focus_data_oldest_dirty_satisfying\":"
          << s.focus_data_oldest_dirty_satisfying
          << ",\"focus_data_oldest_dirty_demand_active\":"
          << s.focus_data_oldest_dirty_demand_active
          << ",\"focus_data_oldest_dirty_demand_stage\":"
          << s.focus_data_oldest_dirty_demand_stage
          << ",\"focus_data_oldest_dirty_attempt_id\":"
          << s.focus_data_oldest_dirty_attempt_id
          << ",\"focus_data_oldest_dirty_desired_geom_rev\":"
          << s.focus_data_oldest_dirty_desired_geom_rev
          << ",\"focus_data_oldest_dirty_published_geom_rev\":"
          << s.focus_data_oldest_dirty_published_geom_rev
          << ",\"focus_data_oldest_dirty_attempt_age_ms\":"
          << s.focus_data_oldest_dirty_attempt_age_ms
          << ",\"focus_data_oldest_dirty_progress_age_ms\":"
          << s.focus_data_oldest_dirty_progress_age_ms
          << ",\"focus_data_band_solid_no_drawable_n\":"
          << s.focus_data_band_solid_no_drawable_n
          << ",\"focus_data_band_solid_accepted_empty_n\":"
          << s.focus_data_band_solid_accepted_empty_n
          << ",\"focus_data_band_solid_pending_mesh_n\":"
          << s.focus_data_band_solid_pending_mesh_n
          << ",\"focus_data_band_solid_pending_work_n\":"
          << s.focus_data_band_solid_pending_work_n
          << ",\"focus_data_band_solid_dirty_n\":"
          << s.focus_data_band_solid_dirty_n
          << ",\"focus_data_band_solid_unowned_n\":"
          << s.focus_data_band_solid_unowned_n
          << ",\"focus_data_band_solid_draw_ready_n\":"
          << s.focus_data_band_solid_draw_ready_n
          << ",\"focus_data_band_solid_draw_gate_closed_n\":"
          << s.focus_data_band_solid_draw_gate_closed_n;
  if (kind != nullptr)
  {
    g_jsonl << ",\"kind\":\"" << kind << "\"";
  }
  g_jsonl << "}\n";
  g_jsonl.flush();
}

void LogSampleGlog(const EnterLitSample &sample, int frame_index)
{
  LOG(INFO) << "[EnterLit] frame=" << frame_index
            << " elapsed_ms=" << sample.elapsed_ms
            << " debt=" << sample.snapshot_debt
            << " snap=" << sample.snapshot_size
            << " pending_global=" << sample.pending_global
            << " fifo=" << sample.fifo_n << " inflight=" << sample.inflight
            << " relight_fifo=" << sample.relight_fifo_n
            << " relight_inflight=" << sample.relight_inflight_n
            << " chunks=" << sample.chunk_resident
            << " frozen=" << (sample.streaming_frozen ? 1 : 0)
            << " mesh_dirty=" << (sample.mesh_dirty ? 1 : 0)
            << " mesh_missing=" << (sample.mesh_missing_greedy ? 1 : 0)
            << " gpu_pending=" << sample.mesh_gpu_pending_near
            << " mesh_async=" << (sample.mesh_async_pending ? 1 : 0)
            << " visual_warmup=" << (sample.mesh_visual_warmup ? 1 : 0)
            << " ring=" << sample.ring_not_ready
            << " relight_completed=" << sample.relight_completed_n;
  CubatariumFlushLogs();
}

} // namespace

void UEnterLitDiagnostics::BeginSession(const char *gate_owner)
{
  std::lock_guard<std::mutex> lock(g_session_mutex);
  EndSession();
  g_session_id = g_next_session_id++;
  g_session_owner = gate_owner ? gate_owner : "unspecified";
  g_session_start = std::chrono::steady_clock::now();
  g_last_heartbeat_elapsed_ms = -1.0;
  g_profile_logged = false;
  g_steps = {};
  g_gate_was_active = false;
  g_first_presentable_ms = -1.0;
  g_ttf_correct_proxy_ms = -1.0;
  g_prev_mesh_apply_stale = 0;
  g_prev_mesh_discarded_late = 0;
  std::error_code ec;
  std::filesystem::create_directories(GetExecutableDirectory() / "logs", ec);
  g_jsonl.open(MakeSessionPath(), std::ios::out | std::ios::trunc);
  g_session_open = g_jsonl.is_open();
}

void UEnterLitDiagnostics::EndSession()
{
  if (g_jsonl.is_open())
  {
    g_jsonl.close();
  }
  g_session_open = false;
  g_session_owner.clear();
  g_last_heartbeat_elapsed_ms = -1.0;
  g_profile_logged = false;
  g_steps = {};
  g_gate_was_active = false;
  g_first_presentable_ms = -1.0;
  g_ttf_correct_proxy_ms = -1.0;
  g_prev_mesh_apply_stale = 0;
  g_prev_mesh_discarded_late = 0;
}

void UEnterLitDiagnostics::Sample(UWorld &world, double elapsed_ms,
                                  EnterLitSample &out)
{
  out.elapsed_ms = elapsed_ms;
  out.snapshot_debt = world.CountEnterFovLitDebt();
  out.snapshot_size = world.GetEnterLitSnapshotSize();
  out.pending_global = static_cast<int>(world.GetPendingLightBeforeMeshCount());
  out.fifo_n = world.GetPendingTerrainRelightFifoCount();
  out.inflight = world.GetAsyncRelightInFlightCount();
  out.relight_fifo_n = out.fifo_n;
  out.relight_inflight_n = out.inflight;
  out.chunk_resident =
      static_cast<int>(world.GetBlockWorld().GetChunkManager().GetResidentChunkCount());
  out.streaming_frozen = world.IsEnterLitGateActive();
  out.enter_lit_gate_active = out.streaming_frozen;
  out.settle_reason = world.GetLastEnterSettleReason();
  out.gate_elapsed_ms = world.GetEnterLitGateElapsedMs();
  out.gate_end = 0;
  if (g_gate_was_active && !out.enter_lit_gate_active)
  {
    out.gate_end = 1;
  }
  g_gate_was_active = out.enter_lit_gate_active;
  UWorld::EnterGameMeshWarmupBlockers blockers{};
  world.SampleEnterGameMeshWarmupBlockers(blockers);
  const UWorldMeshService &mesh = world.GetMeshService();
  out.mesh_dirty = blockers.dirty;
  out.mesh_missing_greedy = blockers.missing_greedy;
  out.mesh_gpu_pending_near = blockers.gpu_pending_near;
  out.mesh_async_pending = blockers.async_mesh_pending;
  out.mesh_async_raw_pending_near = blockers.async_mesh_raw_pending_near;
  if (blockers.async_mesh_blocker_found)
  {
    const glm::ivec3 coord = blockers.async_mesh_blocker_coord;
    out.mesh_async_blocker_found = 1;
    out.mesh_async_blocker_cx = coord.x;
    out.mesh_async_blocker_cy = coord.y;
    out.mesh_async_blocker_cz = coord.z;
    out.mesh_async_blocker_completed =
        blockers.async_mesh_blocker_completed ? 1 : 0;
    const UChunk *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    if (chunk != nullptr)
    {
      out.mesh_async_blocker_non_air_blocks = chunk->GetNonAirCount();
    }
  const UChunkMeshCache &cache = mesh.GetCache();
    out.mesh_async_blocker_dirty_queue_kind = cache.GetDirtyQueueTrace(
        coord, out.mesh_async_blocker_dirty_queue_index,
        out.mesh_async_blocker_dirty_queue_size);
    if (const ChunkRenderDemandRecord *demand =
            world.GetRenderDemandStore().Find(coord))
    {
      out.mesh_async_blocker_demand_active =
          demand->has_active_attempt ? 1 : 0;
      out.mesh_async_blocker_demand_stage =
          static_cast<int>(demand->active_stage);
      out.mesh_async_blocker_attempt_id = demand->active_attempt_id;
      out.mesh_async_blocker_desired_geom_rev = demand->desired_geom_rev;
      out.mesh_async_blocker_published_geom_rev =
          demand->published_geom_rev;
    }
  }
  out.mesh_visual_warmup = blockers.visual_warmup;
  out.ring_not_ready = world.CountPostLoadRingNotReady();
  const FocusRingVisualCensus &focus_census = world.GetFocusRingVisualCensus();
  out.focus_data_census_valid = focus_census.data_mesh_valid ? 1 : 0;
  out.focus_data_resident_solid_slice_n =
      focus_census.resident_solid_slice_n;
  out.focus_data_resident_air_slice_n = focus_census.resident_air_slice_n;
  out.focus_data_absent_slice_n = focus_census.absent_slice_n;
  out.focus_data_non_air_voxel_n =
      static_cast<uint64_t>(std::max(0, focus_census.non_air_voxel_n));
  out.focus_data_band_solid_slice_n = focus_census.band_solid_slice_n;
  out.focus_data_band_solid_mesh_n = focus_census.band_solid_mesh_n;
  out.focus_data_band_solid_gpu_live_n = focus_census.band_solid_gpu_live_n;
  out.focus_data_camera_band_solid_slice_n =
      focus_census.camera_band_solid_slice_n;
  out.focus_data_camera_band_no_drawable_n =
      focus_census.camera_band_solid_no_drawable_n;
  out.focus_data_camera_band_satisfying_n =
      focus_census.camera_band_solid_satisfying_n;
  out.focus_data_camera_band_pending_work_n =
      focus_census.camera_band_solid_pending_work_n;
  out.focus_data_camera_band_unowned_n =
      focus_census.camera_band_solid_unowned_n;
  out.focus_data_camera_band_dirty_n = focus_census.camera_band_solid_dirty_n;
  out.focus_data_camera_band_oldest_dirty_age_frames =
      focus_census.camera_band_solid_oldest_dirty_age_frames;
  out.focus_data_camera_band_oldest_dirty_cx =
      focus_census.camera_band_oldest_dirty_cx;
  out.focus_data_camera_band_oldest_dirty_cy =
      focus_census.camera_band_oldest_dirty_cy;
  out.focus_data_camera_band_oldest_dirty_cz =
      focus_census.camera_band_oldest_dirty_cz;
  out.focus_data_band_solid_no_drawable_n = focus_census.band_solid_no_drawable_n;
  out.focus_data_band_solid_accepted_empty_n =
      focus_census.band_solid_accepted_empty_n;
  out.focus_data_band_solid_pending_mesh_n =
      focus_census.band_solid_pending_mesh_n;
  out.focus_data_band_solid_pending_work_n =
      focus_census.band_solid_pending_work_n;
  out.focus_data_band_solid_dirty_n = focus_census.band_solid_dirty_n;
  out.focus_data_band_solid_unowned_n = focus_census.band_solid_unowned_n;
  out.focus_data_band_solid_draw_ready_n = focus_census.band_solid_draw_ready_n;
  out.focus_data_band_solid_draw_gate_closed_n =
      focus_census.band_solid_draw_gate_closed_n;
  const auto &phys = world.GetPhysicsTelemetry();
  out.relight_completed_n = phys.RelightCompletedN;
  out.stage_skip_remesh_pending_light = phys.StageSkipRemeshPendingLight;
  out.relight_fifo_dropped = phys.RelightFifoDropped;
  out.top_dirty_cx = phys.MissCx;
  out.top_dirty_cz = phys.MissCz;
  if (focus_census.data_mesh_valid &&
      focus_census.camera_band_solid_dirty_n > 0)
  {
    out.focus_data_oldest_dirty_found = 1;
    const glm::ivec3 oldest_dirty(
        focus_census.camera_band_oldest_dirty_cx,
        focus_census.camera_band_oldest_dirty_cy,
        focus_census.camera_band_oldest_dirty_cz);
    const UChunkMeshCache &cache = mesh.GetCache();
    out.focus_data_oldest_dirty_queue_kind = cache.GetDirtyQueueTrace(
        oldest_dirty, out.focus_data_oldest_dirty_queue_index,
        out.focus_data_oldest_dirty_queue_size);
    const UChunk *chunk =
        world.GetBlockWorld().GetChunkManager().GetChunk(oldest_dirty);
    if (chunk != nullptr)
    {
      out.focus_data_oldest_dirty_chunk_resident = 1;
      out.focus_data_oldest_dirty_non_air_blocks = chunk->GetNonAirCount();
    }
    out.focus_data_oldest_dirty_drawable =
        cache.HasDrawableGreedyMesh(oldest_dirty) ? 1 : 0;
    out.focus_data_oldest_dirty_satisfying =
        cache.HasMeshSatisfyingColumnReady(oldest_dirty) ? 1 : 0;
    if (const ChunkRenderDemandRecord *demand =
            world.GetRenderDemandStore().Find(oldest_dirty))
    {
      out.focus_data_oldest_dirty_demand_active =
          demand->has_active_attempt ? 1 : 0;
      out.focus_data_oldest_dirty_demand_stage =
          static_cast<int>(demand->active_stage);
      out.focus_data_oldest_dirty_attempt_id = demand->active_attempt_id;
      out.focus_data_oldest_dirty_desired_geom_rev =
          demand->desired_geom_rev;
      out.focus_data_oldest_dirty_published_geom_rev =
          demand->published_geom_rev;
      const double now_ms = VisualObligationNowMs();
      if (demand->attempt_created_ms > 0.0)
      {
        out.focus_data_oldest_dirty_attempt_age_ms =
            std::max(0.0, now_ms - demand->attempt_created_ms);
      }
      if (demand->last_progress_ms > 0.0)
      {
        out.focus_data_oldest_dirty_progress_age_ms =
            std::max(0.0, now_ms - demand->last_progress_ms);
      }
    }
  }
  glm::ivec3 gate_miss{};
  if (world.FindFirstSpawnRingMissingGreedy(gate_miss))
  {
    out.gate_miss_found = 1;
    out.gate_miss_cx = gate_miss.x;
    out.gate_miss_cy = gate_miss.y;
    out.gate_miss_cz = gate_miss.z;
    const UChunk *gate_chunk =
        world.GetBlockWorld().GetChunkManager().GetChunk(gate_miss);
    if (gate_chunk != nullptr)
    {
      out.gate_miss_chunk_resident = 1;
      out.gate_miss_non_air_blocks = gate_chunk->GetNonAirCount();
      out.gate_miss_content_revision = gate_chunk->GetContentRevision();
    }
    out.gate_miss_soft_held = mesh.IsSoftDeferHeld(gate_miss) ? 1 : 0;
    out.gate_miss_defer =
        mesh.GetCache().IsDeferMeshUntilLit(gate_miss) ? 1 : 0;
    out.gate_miss_inflight = mesh.HasInflightMeshBuild(gate_miss) ? 1 : 0;
    out.gate_miss_has_greedy = mesh.HasGreedyMesh(gate_miss) ? 1 : 0;
    out.gate_miss_drawable = mesh.HasDrawableGreedyMesh(gate_miss) ? 1 : 0;
    const UChunkMeshCache &cache = mesh.GetCache();
    out.gate_miss_gpu_resident = cache.QueryGreedyGpuResident(gate_miss) ? 1 : 0;
    out.gate_miss_gpu_quad = cache.QueryGreedyGpuQuadCount(gate_miss);
    out.gate_miss_satisfying =
        cache.HasMeshSatisfyingColumnReady(gate_miss) ? 1 : 0;
    out.gate_miss_dirty_queue_kind = cache.GetDirtyQueueTrace(
        gate_miss, out.gate_miss_dirty_queue_index,
        out.gate_miss_dirty_queue_size);
    out.gate_miss_dirty_age_frames = cache.GetDirtyQueueAgeFrames(gate_miss);
    const ChunkRenderDemandRecord *demand =
        world.GetRenderDemandStore().Find(gate_miss);
    if (demand != nullptr)
    {
      out.gate_miss_demand_active = demand->has_active_attempt ? 1 : 0;
      out.gate_miss_demand_stage = static_cast<int>(demand->active_stage);
      out.gate_miss_attempt_id = demand->active_attempt_id;
      out.gate_miss_desired_geom_rev = demand->desired_geom_rev;
      out.gate_miss_published_geom_rev = demand->published_geom_rev;
      const double now_ms = VisualObligationNowMs();
      if (demand->attempt_created_ms > 0.0)
      {
        out.gate_miss_attempt_age_ms =
            std::max(0.0, now_ms - demand->attempt_created_ms);
      }
      if (demand->last_progress_ms > 0.0)
      {
        out.gate_miss_progress_age_ms =
            std::max(0.0, now_ms - demand->last_progress_ms);
      }
    }
  }
  out.remesh_after_apply_n = static_cast<int>(mesh.GetRemeshAfterApplyCount());
  const glm::ivec3 focus = world.GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus);
  glm::ivec3 stuck{};
  if (mesh.FindFirstDirtyInHorizontalRadius(focus_chunk, 4, stuck))
  {
    out.stuck_dirty_found = 1;
    out.stuck_dirty_cx = stuck.x;
    out.stuck_dirty_cy = stuck.y;
    out.stuck_dirty_cz = stuck.z;
    out.stuck_has_chunk =
        world.GetBlockWorld().GetChunkManager().HasChunk(stuck) ? 1 : 0;
    out.stuck_has_drawable = mesh.HasDrawableGreedyMesh(stuck) ? 1 : 0;
    const UChunkMeshCache &cache = mesh.GetCache();
    out.stuck_dirty_queue_kind = cache.GetDirtyQueueTrace(
        stuck, out.stuck_dirty_queue_index, out.stuck_dirty_queue_size);
    out.stuck_dirty_age_frames = cache.GetDirtyQueueAgeFrames(stuck);
    const ChunkRenderDemandRecord *demand =
        world.GetRenderDemandStore().Find(stuck);
    if (demand != nullptr)
    {
      out.stuck_demand_active = demand->has_active_attempt ? 1 : 0;
      out.stuck_demand_stage = static_cast<int>(demand->active_stage);
      out.stuck_attempt_id = demand->active_attempt_id;
      out.stuck_desired_geom_rev = demand->desired_geom_rev;
      out.stuck_published_geom_rev = demand->published_geom_rev;
      const double now_ms = VisualObligationNowMs();
      if (demand->attempt_created_ms > 0.0)
      {
        out.stuck_attempt_age_ms =
            std::max(0.0, now_ms - demand->attempt_created_ms);
      }
      if (demand->last_progress_ms > 0.0)
      {
        out.stuck_progress_age_ms =
            std::max(0.0, now_ms - demand->last_progress_ms);
      }
    }
  }
  out.suppress_relight_seam = world.IsSuppressRelightSeamDirty();
  out.mark_relit_raa_total = phys.MarkRelitRemeshAfterApplyN;
  out.ring_blocker = EnterWarmupRingBlockerLabel(
      out.mesh_dirty, out.mesh_gpu_pending_near, out.mesh_async_pending,
      out.mesh_missing_greedy, out.mesh_visual_warmup);
  out.raa_commit_mark_dirty_n = mesh.GetCache().GetRaaCommitMarkDirtyCount();
  out.markdirty_to_raa_n = mesh.GetCache().GetMarkDirtyToRaaCount();
  out.gpu_kick_n = mesh.GetLastGpuKickN();
  out.gpu_finish_n = mesh.GetLastGpuFinishN();
  out.mark_relit_prefer_kick_n = phys.MarkRelitPreferKickN;
  out.dirty_schedule_skip_inflight_n =
      mesh.GetCache().GetDirtyScheduleSkipInflightCount();
  out.pending_gpu_global =
      static_cast<int>(mesh.GetPendingGpuAppliesCount());
  out.enter_lit_quiesce =
      world.IsEnterLitQuiesceLatched() || mesh.IsEnterLitQuiesce();
  out.dirty_n = static_cast<int>(mesh.GetDirtyCount());
  out.visibility_debt = world.CountEnterVisibilityDebt();
  out.enter_terminal_held_n =
      static_cast<int>(mesh.GetEnterTerminalHeldCount());
  out.gate_done_n = static_cast<int>(mesh.GetEnterGateDoneColumnCount());
  out.enter_phantom_dirty_pruned_n =
      static_cast<int>(mesh.GetEnterPhantomDirtyPrunedTotal());
  out.underfeet_present_ready = world.IsEnterUnderfeetPresentReady() ? 1 : 0;
  out.spawn_mesh_ring_ready = world.IsSpawnMeshRingReady() ? 1 : 0;
  // first_presentable: underfeet presentable ∧ focus ring ready criterion.
  if (g_first_presentable_ms < 0.0 && out.underfeet_present_ready &&
      out.spawn_mesh_ring_ready)
  {
    g_first_presentable_ms = elapsed_ms;
  }
  out.first_presentable_ms = g_first_presentable_ms;
  // ttf_correct_proxy: no visibility/unfinished debt + underfeet ready.
  if (g_ttf_correct_proxy_ms < 0.0 && out.visibility_debt == 0 &&
      phys.UnfinishedVisual == 0 && out.underfeet_present_ready)
  {
    g_ttf_correct_proxy_ms = elapsed_ms;
  }
  out.ttf_correct_proxy_ms = g_ttf_correct_proxy_ms;
  {
    const uint64_t stale = mesh.GetMeshApplyStaleCount();
    const uint64_t discarded = mesh.GetMeshDiscardedLateCount();
    out.mesh_apply_stale_delta =
        stale >= g_prev_mesh_apply_stale ? stale - g_prev_mesh_apply_stale : 0;
    out.mesh_discarded_late_delta =
        discarded >= g_prev_mesh_discarded_late
            ? discarded - g_prev_mesh_discarded_late
            : 0;
    g_prev_mesh_apply_stale = stale;
    g_prev_mesh_discarded_late = discarded;
  }
  // Era48: sample void-dark during enter so IsEnterVisibilityReady sees telem.
  {
    UChunkMeshCache::DarkFaceHit hit{};
    int near_n = 0;
    int stale_n = 0;
    int void_n = 0;
    glm::vec3 cam_pos(static_cast<float>(focus.x) + 0.5f,
                      static_cast<float>(focus.y) + 1.5f,
                      static_cast<float>(focus.z) + 0.5f);
    if (const auto camera = world.GetCurrentCameraView())
    {
      cam_pos = camera->GetPosition();
    }
    if (mesh.GetCache().FindNearestDarkFaceNear(
            cam_pos, /*max_dist=*/24.0f, /*chunk_radius=*/2, hit, &near_n,
            &world.GetBlockWorld(), &stale_n, &void_n))
    {
      out.dark_face_near_n = near_n;
      out.dark_face_void_near_n = void_n;
      auto &mut = world.GetPhysicsTelemetryMutable();
      mut.DarkFaceNearN = near_n;
      mut.DarkFaceVoidNearN = void_n;
      mut.DarkFaceStaleNearN = stale_n;
    }
    else
    {
      out.dark_face_near_n = near_n;
      out.dark_face_void_near_n = void_n;
      auto &mut = world.GetPhysicsTelemetryMutable();
      mut.DarkFaceNearN = near_n;
      mut.DarkFaceVoidNearN = void_n;
      mut.DarkFaceStaleNearN = stale_n;
    }
  }
}

void UEnterLitDiagnostics::MaybeLog(const EnterLitSample &sample,
                                    int frame_index, int every_n_frames)
{
  if (every_n_frames <= 0)
  {
    return;
  }
  const bool early_frames = frame_index <= 5;
  const bool periodic =
      frame_index == 0 || (frame_index > 0 && frame_index % every_n_frames == 0);
  if (!early_frames && !periodic)
  {
    return;
  }
  LogSampleGlog(sample, frame_index);
  std::lock_guard<std::mutex> lock(g_session_mutex);
  if (g_session_open)
  {
    WriteJsonlLine(sample);
  }
}

void UEnterLitDiagnostics::MaybeLogHeartbeat(const EnterLitSample &sample,
                                             double heartbeat_ms, UWorld *world)
{
  if (heartbeat_ms <= 0.0)
  {
    return;
  }
  if (g_last_heartbeat_elapsed_ms >= 0.0 &&
      sample.elapsed_ms - g_last_heartbeat_elapsed_ms < heartbeat_ms)
  {
    return;
  }
  g_last_heartbeat_elapsed_ms = sample.elapsed_ms;
  LOG(INFO) << "[EnterWarmup] heartbeat elapsed_ms=" << sample.elapsed_ms
            << " fifo=" << sample.fifo_n << " inflight=" << sample.inflight
            << " relight_fifo=" << sample.relight_fifo_n
            << " relight_inflight=" << sample.relight_inflight_n
            << " debt=" << sample.snapshot_debt
            << " visibility_debt=" << sample.visibility_debt
            << " mesh_dirty=" << (sample.mesh_dirty ? 1 : 0)
            << " mesh_missing=" << (sample.mesh_missing_greedy ? 1 : 0)
            << " gpu_pending=" << sample.mesh_gpu_pending_near
            << " mesh_async=" << (sample.mesh_async_pending ? 1 : 0)
            << " visual_warmup=" << (sample.mesh_visual_warmup ? 1 : 0)
            << " ring=" << sample.ring_not_ready
            << " relight_completed=" << sample.relight_completed_n
            << " stage_skip_remesh=" << sample.stage_skip_remesh_pending_light
            << " suppress_relight_seam="
            << (sample.suppress_relight_seam ? 1 : 0)
            << " remesh_after_apply_n=" << sample.remesh_after_apply_n
            << " mark_relit_raa_total=" << sample.mark_relit_raa_total
            << " ring_blocker="
            << (sample.ring_blocker ? sample.ring_blocker : "none")
            << " raa_commit_md=" << sample.raa_commit_mark_dirty_n
            << " md_to_raa=" << sample.markdirty_to_raa_n
            << " gpu_kick=" << sample.gpu_kick_n
            << " gpu_finish=" << sample.gpu_finish_n
            << " mark_relit_pk=" << sample.mark_relit_prefer_kick_n
            << " dirty_skip_inflight=" << sample.dirty_schedule_skip_inflight_n
            << " pending_gpu_global=" << sample.pending_gpu_global
            << " top_dirty=(" << sample.top_dirty_cx << ","
            << sample.top_dirty_cz << ")"
            << " stuck_dirty=(" << sample.stuck_dirty_cx << ","
            << sample.stuck_dirty_cy << "," << sample.stuck_dirty_cz << ")";
  if (world && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const auto center =
        UChunkManager::WorldToChunk(world->GetPreferredLoadFocusBlock());
    const auto &mesh = world->GetMeshService();
    const auto &cache = mesh.GetCache();
    struct BumpSample
    {
      glm::ivec3 center;
      std::unordered_map<glm::ivec3, DemandTransitionSpan, IVec3Hash> latest;
    } bumps{center, {}};
    UJobStageTrace::ForEachDemandTransitionNewest(
        UJobStageTrace::kDemandTransitionRingCapacity,
        [](const DemandTransitionSpan &span, void *context)
        {
          auto &samples = *static_cast<BumpSample *>(context);
          if (span.kind == DemandTransitionKind::MeshRevisionBumped &&
              span.cx == samples.center.x && span.cz == samples.center.z)
            samples.latest.try_emplace({span.cx, span.cy, span.cz}, span);
        },
        &bumps);
    const auto catalog =
        world->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
    const auto &blocks = world->GetBlockWorld();
    const bool underfeet_ready = world->IsEnterUnderfeetPresentReady();
    const bool focus_terrain_ready = world->IsEnterFocusTerrainReady();
    for (int cy = FloorDiv(world->GetProceduralSettings().MinHeight, CHUNK_SIZE);
         cy <= FloorDiv(world->GetProceduralSettings().MaxHeight, CHUNK_SIZE); ++cy)
    {
      const glm::ivec3 coord(center.x, cy, center.z);
      const auto *chunk = blocks.GetChunkManager().GetChunk(coord);
      if (!chunk)
        continue;
      const auto pub = cache.GetMeshPublishRevs(coord);
      const auto *demand = world->GetRenderDemandStore().Find(coord);
      nlohmann::json row = {
          {"schema", "enter-section-witness.v1"},
          {"elapsed_ms", sample.elapsed_ms},
          {"coord", {coord.x, coord.y, coord.z}},
          {"nonair", chunk->GetNonAirCount()},
          {"underfeet_ready", underfeet_ready},
          {"focus_terrain_ready", focus_terrain_ready},
          {"air_only", chunk->IsAirOnly()},
          {"fully_dark", cache.ChunkHasFullyDarkFace(coord)},
          {"lit_drawable", mesh.ChunkHasLitDrawableFace(coord)},
          {"stale_dark", mesh.ChunkHasStaleDarkFaces(coord, blocks)},
          {"light_halo_state",
           static_cast<int>(cache.GetPublishedLightHaloState(coord, blocks))},
          {"current_occluded",
           world->HasCurrentOccludedSlicePublication(coord)},
          {"provisional_preview", cache.HasProvisionalLightPreview(coord)},
          {"drawable", mesh.HasDrawableGreedyMesh(coord)},
          {"mesh_satisfies", mesh.HasMeshSatisfyingColumnReady(coord)},
          {"render_ready", world->IsChunkSliceRenderReady(coord)},
          {"light_complete",
           blocks.HasCompleteLightSamplingCalculation(coord, catalog)},
          {"light_settled", world->HasCurrentChunkSliceLightSettlement(coord)},
          {"pending_slice", world->IsPendingLightBeforeMeshSlice(coord)},
          {"dirty", mesh.IsChunkMeshDirty(coord)},
          {"soft_held", mesh.IsSoftDeferHeld(coord)},
          {"mesh_inflight", mesh.HasInflightMeshBuild(coord)},
          {"gpu_pending",
           mesh.IsPendingGpuApply(coord) || mesh.IsGpuExtractInFlight(coord)},
          {"field_light_rev", chunk->GetLightFieldRevision()},
          {"published_light_rev", pub.light_rev},
          {"meshed_light_rev", cache.GetMeshedLightRevision(coord)}};
      if (demand)
      {
        row["geom"] = {demand->desired_geom_rev, demand->published_geom_rev};
        row["light"] = {demand->desired_light_rev, demand->published_light_rev};
        row["coverage"] = {demand->desired_coverage_gen,
                           demand->published_coverage_gen};
        row["active_attempt"] = demand->has_active_attempt;
      }
      if (const auto found = bumps.latest.find(coord);
          found != bumps.latest.end())
      {
        const auto &span = found->second;
        row["last_geom_request"] = {
            {"before", span.mesh_revision_before},
            {"after", span.mesh_revision_after},
            {"reason", UJobStageTrace::MeshRevisionBumpReasonName(
                           span.mesh_revision_bump_reason)},
            {"owner_flags", span.mesh_owner_flags},
            {"event_ms", span.event_ms}};
      }
      CubatariumLogInfo("EnterSectionWitness", row.dump());
    }
    // Diagnostic sampling, not the required-ring acceptance witness. Include
    // unresolved neighboring columns so a ready focus cannot hide missing
    // halo data or a stalled owner elsewhere in the initial visible ring.
    for (int dz = -4; dz <= 4; ++dz)
      for (int dx = -4; dx <= 4; ++dx)
      {
        const glm::ivec2 col(center.x + dx, center.z + dz);
        const glm::ivec3 ground(col.x, 0, col.y);
        int resident = 0, complete = 0, absent_unknown = 0;
        nlohmann::json incomplete = nlohmann::json::array();
        for (int cy = FloorDiv(world->GetProceduralSettings().MinHeight, CHUNK_SIZE);
             cy <= FloorDiv(world->GetProceduralSettings().MaxHeight, CHUNK_SIZE); ++cy)
        {
          const glm::ivec3 coord(col.x, cy, col.y);
          if (blocks.GetChunkManager().HasChunk(coord))
          {
            ++resident;
            if (blocks.HasCompleteLightSamplingCalculation(coord, catalog))
              ++complete;
            else
              incomplete.push_back(cy);
          }
          else if (!blocks.IsKnownAbsentAirChunk(coord))
            ++absent_unknown;
        }
        nlohmann::json row = {
            {"schema", "enter-column-witness.v1"}, {"elapsed_ms", sample.elapsed_ms},
            {"column", {col.x, col.y}}, {"sample_radius", 4},
            {"terrain_complete", world->IsTerrainColumnCompleteFast(ground)},
            {"pending_light", world->IsPendingLightBeforeMesh(col)},
            {"light_ready", world->IsColumnLitReady(ground)},
            {"render_ready", world->IsColumnRenderReady(ground)},
            {"relight_queued", world->IsTerrainColumnRelightQueued(col)},
            {"relight_inflight", world->IsAsyncRelightColumnInFlight(col)},
            {"resident_sections", resident}, {"complete_sections", complete},
            {"incomplete_sections", incomplete}, {"absent_unknown_sections", absent_unknown}};
        if (const auto *record = world->GetColumnRecords().Find(col))
        {
          row["column_visual"] = static_cast<int>(record->visual);
          row["visual_obligation"] =
              static_cast<int>(record->visual_obligation);
          row["legal_dark_settled"] = record->legal_dark_settled;
        }
        CubatariumLogInfo("EnterColumnWitness", row.dump());
      }

  }
  CubatariumFlushLogs();
  std::lock_guard<std::mutex> lock(g_session_mutex);
  if (g_session_open)
  {
    WriteJsonlLine(sample, "heartbeat");
  }
}

void UEnterLitDiagnostics::RecordFrameSteps(const EnterWarmupStepSample &steps)
{
  std::lock_guard<std::mutex> lock(g_session_mutex);
  g_steps.Add(steps);
}

void UEnterLitDiagnostics::MaybeLogProfileSummary(const EnterLitSample &sample)
{
  std::lock_guard<std::mutex> lock(g_session_mutex);
  if (g_profile_logged || g_steps.frame_count <= 0)
  {
    return;
  }
  g_profile_logged = true;
  const int n = g_steps.frame_count;
  const double avg_drain = g_steps.drain_mesh_sum / n;
  const double avg_gate = g_steps.gate_drain_sum / n;
  const double avg_lit = g_steps.lit_pass_sum / n;
  const double avg_relight = g_steps.relight_drain_sum / n;
  const double avg_emerge = g_steps.mesh_emerge_sum / n;
  const double wall_avg =
      (g_steps.drain_mesh_sum + g_steps.gate_drain_sum + g_steps.lit_pass_sum) /
      n;
  const double p95 = g_steps.P95Wall();
  double dominant = avg_gate;
  const char *dominant_name = "gate_drain";
  if (avg_drain > dominant)
  {
    dominant = avg_drain;
    dominant_name = "drain_mesh";
  }
  if (avg_lit > dominant)
  {
    dominant = avg_lit;
    dominant_name = "lit_pass";
  }
  const double dominant_pct =
      wall_avg > 0.0 ? (dominant / wall_avg) * 100.0 : 0.0;
  LOG(INFO) << "[EnterWarmup] profile frames=" << n
            << " elapsed_ms=" << sample.elapsed_ms
            << " drain_mesh_avg=" << avg_drain << " max=" << g_steps.drain_mesh_max
            << " gate_drain_avg=" << avg_gate << " max=" << g_steps.gate_drain_max
            << " lit_pass_avg=" << avg_lit << " max=" << g_steps.lit_pass_max
            << " relight_drain_avg=" << avg_relight
            << " max=" << g_steps.relight_drain_max
            << " mesh_emerge_avg=" << avg_emerge
            << " max=" << g_steps.mesh_emerge_max
            << " wall_avg=" << wall_avg << " wall_p95=" << p95
            << " dominant=" << dominant_name << " pct=" << dominant_pct
            << " fifo=" << sample.fifo_n << " gpu_pending="
            << sample.mesh_gpu_pending_near << " ring=" << sample.ring_not_ready;
  CubatariumFlushLogs();
  if (g_session_open)
  {
    WriteJsonlLine(sample, "profile");
  }
}

} // namespace cutum
