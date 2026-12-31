#include "App/Diagnostics/FrameMetricsSnapshot.h"
#include "Core/Memory/ProcessMemorySampler.h"
#include "World/Diagnostics/JobStageTrace.h"

#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{

using cutum::DemandTransitionKind;
using cutum::DemandTransitionSpan;
using cutum::JobStage;
using cutum::JobStageSpan;
using cutum::JobTerminalReason;
using cutum::MeshRevisionBumpReason;
using cutum::ProcessMemorySample;
using cutum::UJobStageTrace;
using cutum::UProcessMemorySampler;
using cutum::VisualBlackTraceRecord;
using nlohmann::json;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void CheckNear(double actual, double expected, double eps, const char *message)
{
  if (std::fabs(actual - expected) > eps)
  {
    std::cerr << "FAIL: " << message << " (actual=" << actual
              << ", expected=" << expected << ")\n";
    ++Failures;
  }
}

void TestSchemaHeaderGolden()
{
  std::ostringstream oss;
  cutum::perf_detail::WritePerfSchemaHeader(oss);
  const std::string line = oss.str();
  Check(!line.empty() && line.back() == '\n', "schema header ends with newline");

  const json doc = json::parse(line);
  Check(doc.value("kind", "") == "schema", "schema kind matches");
  Check(doc.value("schema", "") == "perf_jsonl.v2", "schema version is v2");
  Check(doc.contains("aggregation") &&
            doc["aggregation"].value("period", "") == "mean_over_interval" &&
            doc["aggregation"].value("spike", "") == "single_frame" &&
            doc["aggregation"].value("shutdown", "") == "session_avg",
        "schema aggregation contract preserved");
  Check(doc.contains("units") &&
            doc["units"].value("*_ms", "") == "milliseconds",
        "schema units contract preserved");
}

void TestFrameJsonlPeriodsAndSpikes()
{
  cutum::perf_detail::FrameNumbers n{};
  n.frame_epoch = 420;
  n.wall_ms = 16.5;
  n.sim_ms = 11.25;
  n.swap_wait_ms = 4.0;
  n.unaccounted_ms = 1.25;
  n.phys_ms = 2.5;
  n.stream_ms = 3.25;
  n.mesh_emerge_ms = 1.75;
  n.scene_ms = 5.5;
  n.dirty = 7;
  n.pending_light = 3;
  n.visual_holes = 0;
  n.near_focus_holes = 0;
  n.unfinished_visual = 2;
  n.focus_cx = -12;
  n.focus_cz = 34;
  n.rss_mb = 512.5;
  n.private_mb = 420.25;
  n.chunk_count = 1944;
  n.resident_terrain_columns = 81;
  n.resident_geometry_columns = 81;
  n.backend_mesher = "gpu_greedy";
  n.backend_store = "mdi_pool";
  n.backend_cull = "gpu_compute";
  n.backend_fluid = "gpu_scan";
  n.backend_lighting_mode = "section_atlas";
  n.gl_version = "4.6.0";
  n.gl_renderer = "TestGPU";
  n.max_wall_ms = 24.5;
  n.frames = 120;
  n.spikes = 1;

  // Cold period (no warm stamp)
  {
    std::ostringstream oss;
    cutum::perf_detail::WritePerfFrameJsonl(oss, n, "period", false);
    const json doc = json::parse(oss.str());
    Check(doc.value("kind", "") == "period", "period kind matches");
    Check(!doc.contains("warm"), "cold period omits warm flag");
    Check(doc.value("frame_epoch", 0ULL) == 420ULL, "frame_epoch serialized");
    CheckNear(doc.value("wall_ms", 0.0), 16.5, 1e-6, "wall_ms serialized");
    CheckNear(doc.value("sim_ms", 0.0), 11.25, 1e-6, "sim_ms serialized");
    CheckNear(doc.value("swap_wait_ms", 0.0), 4.0, 1e-6, "swap_wait_ms");
    CheckNear(doc.value("stream_ms", 0.0), 3.25, 1e-6, "stream_ms");
    CheckNear(doc.value("mesh_emerge_ms", 0.0), 1.75, 1e-6, "mesh_emerge_ms");
    CheckNear(doc.value("scene_ms", 0.0), 5.5, 1e-6, "scene_ms");
    Check(doc.value("dirty", -1) == 7, "dirty serialized");
    Check(doc.value("pending_light", -1) == 3, "pending_light serialized");
    Check(doc.value("visual_holes", -1) == 0, "visual_holes serialized");
    Check(doc.value("unfinished_visual", -1) == 2, "unfinished_visual");
    Check(doc.value("focus_cx", 0) == -12 && doc.value("focus_cz", 0) == 34,
          "focus coordinates serialized");
    CheckNear(doc.value("rss_mb", 0.0), 512.5, 1e-6, "rss_mb serialized");
    CheckNear(doc.value("private_mb", 0.0), 420.25, 1e-6, "private_mb");
    Check(doc.value("backend_mesher", "") == "gpu_greedy" &&
              doc.value("backend_store", "") == "mdi_pool" &&
              doc.value("backend_cull", "") == "gpu_compute" &&
              doc.value("backend_fluid", "") == "gpu_scan" &&
              doc.value("backend_lighting_mode", "") == "section_atlas",
          "backend identifiers serialized");
    Check(doc.value("gl_version", "") == "4.6.0" &&
              doc.value("gl_renderer", "") == "TestGPU",
          "GL strings serialized");
    Check(doc.value("frames", 0) == 120 && doc.value("spikes", 0) == 1,
          "period summary counts serialized");
  }

  // Warm period
  {
    std::ostringstream oss;
    cutum::perf_detail::WritePerfFrameJsonl(oss, n, "period", true);
    const json doc = json::parse(oss.str());
    Check(doc.value("warm", 0) == 1, "warm period includes warm=1");
  }

  // Spike, blink, shutdown kinds
  for (const char *kind : {"spike", "blink", "shutdown"})
  {
    std::ostringstream oss;
    cutum::perf_detail::WritePerfFrameJsonl(oss, n, kind, false);
    const json doc = json::parse(oss.str());
    Check(doc.value("kind", "") == kind, "event kind serialized cleanly");
  }
}

void TestShutdownDumpCoversAllTraceKinds()
{
  UJobStageTrace::ResetForTest();
  UJobStageTrace::SetVisualBlackTraceEnabledForTest(1);
  UJobStageTrace::SetCullDecisionTraceEnabled(true);
  UJobStageTrace::SetStreamingFrameEpoch(77);

  UJobStageTrace::WatchVisualChunk(3, 4, 5);
  UJobStageTrace::WatchOpenSkyLifecycleChunk(3, 4, 5);

  JobStageSpan job{};
  job.cx = 3;
  job.cy = 4;
  job.cz = 5;
  job.job_id = 9001;
  job.stage = JobStage::Published;
  job.terminal_reason = JobTerminalReason::None;
  UJobStageTrace::Note(job);
  UJobStageTrace::NoteCullDecision(3, 4, 5, 1, 9001, 12);

  DemandTransitionSpan dt{};
  dt.cx = 3;
  dt.cy = 4;
  dt.cz = 5;
  dt.attempt_id = 123;
  dt.kind = DemandTransitionKind::InstallPublished;
  dt.mesh_revision_bump_reason = MeshRevisionBumpReason::MarkDirtyEnqueued;
  UJobStageTrace::NoteDemandTransition(dt);

  // Push one record for every sample_kind (0..22), including pixel probe with
  // rare extras (kind 9) and bare pixel probe (kind 9).
  for (uint8_t kind = 0; kind <= 22; ++kind)
  {
    VisualBlackTraceRecord r{};
    r.sample_kind = kind;
    r.cx = 10 + kind;
    r.cy = 2;
    r.cz = -5;
    r.focus_cx = 10;
    r.focus_cz = -5;
    r.frame_epoch = 77;
    r.attempt_id = 1000 + kind;
    r.desired_geom_rev = 55;
    r.flags = 0x5u;
    if (kind == 9)
    {
      // Bare pixel probe (no rare extras)
      r.renderer_pixel_x = 640;
      r.renderer_pixel_y = 360;
      r.renderer_pixel_rgba = 0x112233FFu;
      UJobStageTrace::NoteVisualBlack(r);

      // Rich pixel probe (with rare GPU draw state + fluid + bound field)
      r.renderer_pixel_x = 641;
      r.renderer_pixel_fluid_triangle_match = 1;
      r.renderer_pixel_fluid_block_id = 9;
      r.renderer_pixel_opaque_bound_field.requested = true;
      r.renderer_pixel_opaque_bound_field.captured = true;
      r.renderer_pixel_opaque_bound_field.valid = true;
      r.renderer_pixel_opaque_bound_field.program = 7;
      r.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted = 1;
      r.renderer_pixel_voxel_mesh_ray_gpu_batch_index = 42;
      r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = 1;
      r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
      r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = 7;
    }
    else if (kind == 10)
    {
      r.screen_ray_x = 320.0f;
      r.screen_ray_y = 180.0f;
      r.screen_ray_selected = 1;
    }
    else if (kind == 14 || kind == 18)
    {
      r.frontier_max_schedule = 16;
      r.frontier_scheduled_this_tick = 4;
      r.renderer_target_resident = 1;
    }
    else if (kind == 17)
    {
      r.renderer_pixel_voxel_hit_block_id = 3;
      r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid = 1;
      r.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = 11;
    }
    else if (kind == 19)
    {
      r.renderer_fluid_draw_witness_valid = 1;
      r.renderer_fluid_draw_witness_block_id = 9;
    }
    UJobStageTrace::NoteVisualBlack(r);
  }

  std::ostringstream oss;
  cutum::perf_detail::DumpJobTracesOnShutdown(oss);

  std::istringstream iss(oss.str());
  std::string line;
  std::unordered_set<std::string> seenKinds;
  int pixelRows = 0;
  bool sawRichPixelRow = false;
  int lineCount = 0;
  while (std::getline(iss, line))
  {
    if (line.empty())
    {
      continue;
    }
    ++lineCount;
    const json doc = json::parse(line);
    const std::string k = doc.value("kind", "");
    Check(!k.empty(), "every shutdown trace line has non-empty kind");
    seenKinds.insert(k);
    if (k == "renderer_pixel_probe")
    {
      ++pixelRows;
      if (doc.value("renderer_pixel_x", 0) == 641)
      {
        sawRichPixelRow =
            doc.value("renderer_pixel_fluid_triangle_match", 0) == 1 &&
            doc.contains("renderer_pixel_voxel_mesh_ray_gpu_draw_state") &&
            doc["renderer_pixel_voxel_mesh_ray_gpu_draw_state"].is_object() &&
            doc["renderer_pixel_voxel_mesh_ray_gpu_draw_state"].value(
                "program", 0) == 7;
      }
    }
  }

  Check(lineCount >= 28, "all pushed job, demand, cull, and visual traces dumped");
  Check(pixelRows == 2, "both bare and rich pixel probe rows dumped");
  Check(sawRichPixelRow,
        "rich pixel probe rare extras survived compact storage round-trip");
  for (const char *expectedKind : {
           "job_trace",
           "visual_lifecycle_trace",
           "open_sky_lifecycle_trace",
           "demand_transition_trace",
           "open_sky_demand_transition_trace",
           "cull_trace",
           "visual_black_trace",
           "focus_slice_trace",
           "view_draw_gate_trace",
           "draw_gate_relight_trace",
           "mesh_schedule_trace",
           "draw_gate_repair_scan_trace",
           "mesh_repair_trace",
           "view_frustum_coverage_trace",
           "renderer_pixel_probe",
           "screen_ray_candidate_trace",
           "mesh_watched_schedule_trace",
           "camera_band_no_drawable_peak_slice_trace",
           "camera_band_unowned_peak_slice_trace",
           "first_mesh_frontier_trace",
           "view_frustum_probe_summary",
           "camera_band_peak_render_probe",
           "renderer_gpu_draw_state_probe",
           "camera_band_peak_scheduler_trace",
           "focus_terrain_incomplete_trace",
           "first_mesh_ingress_trace",
           "first_mesh_completion_trace",
       })
  {
    if (seenKinds.count(expectedKind) == 0)
    {
      std::cerr << "FAIL: missing shutdown trace kind: " << expectedKind << "\n";
      ++Failures;
    }
  }

  UJobStageTrace::ResetForTest();
}

void TestProcessMemorySampler()
{
  UProcessMemorySampler::ResetForTest();
  Check(UProcessMemorySampler::GetLastPrivateMb() == 0.0 &&
            UProcessMemorySampler::GetLastRssMb() == 0.0,
        "sampler starts zeroed after ResetForTest");

  const ProcessMemorySample first = UProcessMemorySampler::SampleIfDue(1, 30);
#if defined(_WIN32) || defined(__linux__) || defined(__ANDROID__)
  Check(first.Observed, "process memory sample observed on supported OS");
  Check(first.WorkingSetMb > 0.0 && first.PrivateMb > 0.0,
        "process memory sample reports positive MB");
  CheckNear(UProcessMemorySampler::GetLastPrivateMb(), first.PrivateMb, 1e-9,
            "cached private MB matches sample");
  CheckNear(UProcessMemorySampler::GetLastRssMb(), first.WorkingSetMb, 1e-9,
            "cached RSS MB matches sample");

  const ProcessMemorySample cached = UProcessMemorySampler::SampleIfDue(10, 30);
  Check(cached.Observed && cached.PrivateMb == first.PrivateMb,
        "SampleIfDue returns cached value within interval");
#else
  (void)first;
#endif
}

} // namespace

int main()
{
  TestSchemaHeaderGolden();
  TestFrameJsonlPeriodsAndSpikes();
  TestShutdownDumpCoversAllTraceKinds();
  TestProcessMemorySampler();

  if (Failures != 0)
  {
    std::cerr << "frame_perf_monitor_jsonl_test: " << Failures
              << " failure(s)\n";
    return 1;
  }
  std::cout << "frame_perf_monitor_jsonl_test: PASS\n";
  return 0;
}
