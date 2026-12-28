#include "Render/Diagnostics/GeometryForensicProbes.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Camera/Camera.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace cutum::render_diagnostics
{
bool PixelProbeCenterEveryFrameEnabled()
{
  static const bool enabled = []()
  {
    const char *value =
        std::getenv("CUBA_VISUAL_BLACK_TRACE_CENTER_EVERY_FRAME");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

// One targeted witness on the render thread; reset on each opaque pass.


bool PixelProbeCenterSampleEnabled()
{
  return detail::CallingRenderThreadState().DiagnosticCenterPixelProbe || PixelProbeCenterEveryFrameEnabled();
}

int PixelProbeColumns()
{
  return PixelProbeCenterSampleEnabled() ? 1 : kPixelProbeGridColumns;
}

int PixelProbeSampleX(int column, int width)
{
  if (PixelProbeCenterSampleEnabled())
  {
    return std::clamp(width / 2, 0, width - 1);
  }
  const int columns = PixelProbeColumns();
  const int x0 = column * width / columns;
  const int x1 = (column + 1) * width / columns;
  return std::clamp((x0 + x1) / 2, 0, width - 1);
}

float ReadPixelProbeEnvFloat(const char *name, float fallback)
{
  const char *value = std::getenv(name);
  if (value == nullptr || value[0] == '\0')
  {
    return fallback;
  }
  char *end = nullptr;
  const float parsed = std::strtof(value, &end);
  if (end == value || *end != '\0' || !std::isfinite(parsed))
  {
    return fallback;
  }
  return parsed;
}

int PixelProbeRows()
{
  if (PixelProbeCenterSampleEnabled())
  {
    return 1;
  }
  static const int rows = []()
  {
    const char *value = std::getenv("CUBA_VISUAL_BLACK_TRACE_DENSE_PIXELS");
    return value != nullptr && value[0] != '\0' && value[0] != '0'
               ? kPixelProbeDenseRows
               : kPixelProbeDefaultRows;
  }();
  return rows;
}

bool PixelProbeOnFocusChangeEnabled()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_VISUAL_BLACK_TRACE_FOCUS_PROBES");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool PixelProbeOnStalledCensusEnabled()
{
  static const bool enabled = []()
  {
    const char *value =
        std::getenv("CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_STALLED_CENSUS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool PixelProbeOnScreenRayEnabled()
{
  static const bool enabled = []()
  {
    const char *value =
        std::getenv("CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_SCREEN_RAY");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

uint32_t PixelProbePeriodicStride(float camera_x)
{
  static const uint32_t configured_stride = []()
  {
    const float value = ReadPixelProbeEnvFloat(
        "CUBA_VISUAL_BLACK_TRACE_PIXEL_PROBE_STRIDE", 0.0f);
    if (value < 1.0f)
    {
      return 0u;
    }
    return static_cast<uint32_t>(std::clamp(std::lround(value), 1l, 120l));
  }();
  const uint32_t route_stride = ((camera_x >= -290.0f && camera_x <= -245.0f) ||
                                 (camera_x >= -210.0f && camera_x <= -120.0f))
                                    ? 60u
                                    : 120u;
  return configured_stride > 0 ? std::min(route_stride, configured_stride)
                               : route_stride;
}

int PixelProbeSampleY(int row, int height, int rows,
                      bool screen_ray_aligned_rows)
{
  if (screen_ray_aligned_rows)
  {
    // Keep the five streaming-ray rows exactly represented. Dense mode adds
    // three interleaved rows, still ordered bottom-to-top for GL readback.
    constexpr std::array<float, kScreenRayAlignedPixelRows> kScreenRows = {
        0.875f, 0.625f, 0.5625f, 0.375f, 0.125f};
    constexpr std::array<float, kPixelProbeDenseRows> kDenseScreenRows = {
        0.875f, 0.75f, 0.625f, 0.5625f, 0.5f, 0.375f, 0.25f, 0.125f};
    if (rows == kScreenRayAlignedPixelRows)
    {
      return std::clamp(
          static_cast<int>((1.0f - kScreenRows[static_cast<size_t>(row)]) *
                           static_cast<float>(height)),
          0, height - 1);
    }
    if (rows == kPixelProbeDenseRows)
    {
      return std::clamp(
          static_cast<int>((1.0f - kDenseScreenRows[static_cast<size_t>(row)]) *
                           static_cast<float>(height)),
          0, height - 1);
    }
  }
  const int y0 = row * height / rows;
  const int y1 = (row + 1) * height / rows;
  return std::clamp((y0 + y1) / 2, 0, height - 1);
}

ProbeGridScope::ProbeGridScope(bool capture, const UCamera &camera, OpaquePixelProbeCapture &probe)
{
  activeProbeGrid = nullptr;
  if (!capture) return;
  const auto *flag = std::getenv("CUBA_QHD_RAY_LIGHT");
  if (!flag || flag[0] != '1' || flag[1] || !std::getenv("CUBA_FLIGHT_QHD_REPORT")) return;
  GLint viewport[4]{};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const int w = viewport[2], h = viewport[3];
  if (w != 2560 || h != 1440 || probe.rows > kPixelProbeDenseRows) return;
  ScreenRayTransform transform{};
  if (!BuildScreenRayTransform(camera.GetViewMatrix(), camera.GetProjection(), transform))
    return;
  grid = std::make_unique<ProbeSectionGrid>();
  grid->probe = &probe;
  for (int row = 0; row < probe.rows; ++row)
    for (int col = 0; col < PixelProbeColumns(); ++col)
    {
      const auto x = PixelProbeSampleX(col, w);
      const auto y = PixelProbeSampleY(row, h, probe.rows, probe.screen_ray_aligned_rows);
      if (ScreenNdcToCameraSpaceRay(transform, (2.f*x+1)/w-1, (2.f*y+1)/h-1,
                                    grid->rays[grid->count]))
        ++grid->count;
    }
  activeProbeGrid = grid.get();
}
ProbeGridScope::~ProbeGridScope() { activeProbeGrid = previous; }

void PrepareFramePixelProbe(OpaquePixelProbeCapture &pixel_probe_capture,
                            const UCamera &camera,
                            uint64_t pixel_probe_frame_epoch)
{
  static const bool visual_trace_cpu_only = []()
  {
    const char *value = std::getenv("CUBA_VISUAL_BLACK_TRACE_CPU_ONLY");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  if (UJobStageTrace::VisualBlackTraceEnabled() && !visual_trace_cpu_only)
  {
    // Take the pre-transparent color/depth on the same render frames as the
    // post-transparent probe, so each sample is a direct before/after pair.
    static uint32_t render_probe_count = 0;
    ++render_probe_count;
    // M147/M148 dark-water samples were localized around x=-265, while M149
    // also targeted the adjacent -155 window. Sample both windows twice as
    // often so a 16-block chunk cannot fall between probes; retain the
    // lower-cost cadence everywhere else.
    const float probe_camera_x = camera.GetRenderPosition().x;
    const glm::ivec3 probe_focus = UChunkManager::WorldToChunk(
        WorldPosToBlock(camera.GetRenderPosition()));
    static bool have_last_probe_focus = false;
    static glm::ivec2 last_probe_focus(0);
    static uint64_t last_camera_band_peak_probe_epoch = 0;
    static uint64_t last_screen_ray_probe_epoch = 0;
    static uint64_t last_visual_hole_event_probe_epoch = 0;
    static uint32_t screen_ray_pixel_probe_event_count = 0;
    // Screen-ray captures read back and trace a framebuffer grid. Sample one
    // in eight source frames so the opt-in witness remains bounded over a
    // full flight while still spanning its route.
    constexpr uint32_t kScreenRayPixelProbeStride = 8;
    // Capture a bounded framebuffer sample for transient camera-band peaks
    // even when the operator's fixed X window does not include the event.
    static uint32_t camera_band_peak_pixel_probe_count = 0;
    constexpr uint32_t kMaxCameraBandPeakPixelProbes = 24;
    const bool probe_on_focus_change = PixelProbeOnFocusChangeEnabled();
    const bool probe_on_screen_ray = PixelProbeOnScreenRayEnabled();
    const bool probe_on_stalled_census = PixelProbeOnStalledCensusEnabled();
    // Optional camera-space bounds limit framebuffer readback without
    // changing the world streaming trace or its screen-ray scheduling.
    static const float pixel_probe_min_x =
        ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MIN_X",
                               -std::numeric_limits<float>::infinity());
    static const float pixel_probe_max_x =
        ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MAX_X",
                               std::numeric_limits<float>::infinity());
    const bool pixel_probe_in_x_range = probe_camera_x >= pixel_probe_min_x &&
                                        probe_camera_x <= pixel_probe_max_x;
    const uint64_t latest_visual_hole_event_epoch =
        UJobStageTrace::GetLatestVisualHoleEventFrameEpoch();
    const bool new_visual_hole_event =
        latest_visual_hole_event_epoch > last_visual_hole_event_probe_epoch &&
        latest_visual_hole_event_epoch <= pixel_probe_frame_epoch;
    // A stream update and its render can land on adjacent frame epochs.
    // Consume the marker once the renderer catches up, instead of requiring
    // exact epoch equality and silently missing the event after one update.
    if (new_visual_hole_event)
    {
      last_visual_hole_event_probe_epoch = latest_visual_hole_event_epoch;
    }
    const bool camera_band_peak_probe =
        UJobStageTrace::HasCameraBandPeakTraceForFrame(
            pixel_probe_frame_epoch) &&
        last_camera_band_peak_probe_epoch != pixel_probe_frame_epoch;
    const bool visual_hole_edge_pixel_probe = pixel_probe_in_x_range &&
                                              probe_on_screen_ray &&
                                              new_visual_hole_event;
    const bool screen_ray_probe_event =
        probe_on_screen_ray &&
        UJobStageTrace::HasScreenRayTraceForFrame(pixel_probe_frame_epoch) &&
        last_screen_ray_probe_epoch != pixel_probe_frame_epoch;
    const bool screen_ray_probe =
        screen_ray_probe_event &&
        (screen_ray_pixel_probe_event_count++ % kScreenRayPixelProbeStride ==
         0u);
    const bool focus_changed = !have_last_probe_focus ||
                               last_probe_focus.x != probe_focus.x ||
                               last_probe_focus.y != probe_focus.z;
    const uint32_t probe_stride = PixelProbePeriodicStride(probe_camera_x);
    const bool periodic_pixel_probe =
        pixel_probe_in_x_range && (PixelProbeCenterEveryFrameEnabled() ||
                                   render_probe_count % probe_stride == 0u);
    const bool focus_change_pixel_probe =
        pixel_probe_in_x_range && probe_on_focus_change && focus_changed;
    const bool screen_ray_pixel_probe =
        pixel_probe_in_x_range && screen_ray_probe;
    const bool stalled_census_pixel_probe =
        pixel_probe_in_x_range && probe_on_stalled_census &&
        UJobStageTrace::HasStalledVisualBlackTraceForFrame(
            pixel_probe_frame_epoch);
    const bool camera_band_peak_pixel_probe =
        camera_band_peak_probe &&
        camera_band_peak_pixel_probe_count < kMaxCameraBandPeakPixelProbes;
    const bool screen_ray_aligned_capture =
        (screen_ray_probe &&
         (pixel_probe_in_x_range || camera_band_peak_pixel_probe)) ||
        stalled_census_pixel_probe;
    if (periodic_pixel_probe || focus_change_pixel_probe ||
        screen_ray_pixel_probe || camera_band_peak_pixel_probe ||
        stalled_census_pixel_probe || visual_hole_edge_pixel_probe ||
        detail::CallingRenderThreadState().DiagnosticCenterPixelProbe)
    {
      pixel_probe_capture.probe_id = render_probe_count;
      pixel_probe_capture.visual_hole_event_frame_epoch =
          visual_hole_edge_pixel_probe ? latest_visual_hole_event_epoch : 0;
      pixel_probe_capture.trigger_flags = static_cast<uint8_t>(
          (periodic_pixel_probe ? 1u << 0 : 0u) |
          (focus_change_pixel_probe ? 1u << 1 : 0u) |
          (screen_ray_aligned_capture ? 1u << 2 : 0u) |
          (camera_band_peak_pixel_probe ? 1u << 3 : 0u) |
          (stalled_census_pixel_probe ? 1u << 4 : 0u) |
          (visual_hole_edge_pixel_probe ? 1u << 5 : 0u) |
          (detail::CallingRenderThreadState().DiagnosticCenterPixelProbe ? 1u << 6 : 0u));
      const bool ray_grid_row_layout =
          screen_ray_aligned_capture || visual_hole_edge_pixel_probe;
      pixel_probe_capture.rows =
          screen_ray_aligned_capture
              ? std::max(kScreenRayAlignedPixelRows, PixelProbeRows())
              : (visual_hole_edge_pixel_probe
                     ? std::max(kScreenRayAlignedPixelRows, PixelProbeRows())
                     : PixelProbeRows());
      if (detail::CallingRenderThreadState().DiagnosticCenterPixelProbe)
        pixel_probe_capture.rows = 1;
      pixel_probe_capture.screen_ray_aligned_rows = ray_grid_row_layout;
      if (camera_band_peak_pixel_probe)
      {
        last_camera_band_peak_probe_epoch = pixel_probe_frame_epoch;
        ++camera_band_peak_pixel_probe_count;
      }
      if (screen_ray_aligned_capture)
      {
        last_screen_ray_probe_epoch = pixel_probe_frame_epoch;
      }
      last_probe_focus = glm::ivec2(probe_focus.x, probe_focus.z);
      have_last_probe_focus = true;
    }
  }
}

std::unique_ptr<full_transparent_field::Paint> BeginFullTransparentField(
    UWorld &world, const glm::mat4 &view, const glm::mat4 &projection,
    glm::vec3 camera, const OpaquePixelProbeCapture &opaque)
{
  static const bool enabled = []
  {
    const auto *value = std::getenv("CUBA_FULL_TRANSPARENT_FIELD");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  if (!enabled || !opaque.probe_id ||
      glm::distance(camera, glm::vec3(18.f, -36.88f, 51.f)) > .025f)
    return nullptr;

  const auto epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  auto &run = full_transparent_field::CurrentRun();
  if (run.WorldEpoch != epoch)
    run = {epoch, 0, 0};
  if (run.ReadyFrames == 3)
    return nullptr;

  GLint viewport[4]{};
  glGetIntegerv(GL_VIEWPORT, viewport);
  if (viewport[2] <= 0 || viewport[3] <= 0)
    return nullptr; // There is no renderable probe yet.
  auto paint = std::make_unique<full_transparent_field::Paint>();
  paint->WorldEpoch = epoch;
  paint->FrameEpoch = world.GetStreamingFrameEpoch();
  paint->ProbeId = opaque.probe_id;
  paint->Camera = camera;
  paint->ViewProjection = projection * view;
  paint->Viewport = {viewport[0], viewport[1], viewport[2], viewport[3]};
  paint->Pixel = {viewport[0] + viewport[2]/2, viewport[1] + viewport[3]/2};
  paint->Physical = world.GetLightingPipeline().GetMode() == LightingMode::Full;
  ScreenRayTransform transform;
  if (!BuildScreenRayTransform(view, projection, transform) ||
      !ScreenPointToCameraSpaceRay(transform, paint->Viewport,
                                  paint->Pixel.x + .5f, paint->Pixel.y + .5f, paint->Ray) ||
      glm::distance(paint->Ray.direction, glm::vec3(-.6f, -.8f, 0.f)) > .005f)
    paint->Refusal = "authored_center_ray_mismatch";
  else if (opaque.rows != 1 || opaque.screen_ray_aligned_rows || PixelProbeColumns() != 1)
    paint->Refusal = "expected_existing_single_center_pixel_probe";
  else if (!paint->Physical)
    paint->Refusal = "expected_full_physical_lighting";
  else if (!paint->FrameEpoch || !paint->WorldEpoch)
    paint->Refusal = "bootstrap_epoch";
  return paint;
}

void FinishFullTransparentField(UWorld &world, full_transparent_field::Paint &paint,
                                 const OpaquePixelProbeCapture &opaque,
                                 const GLubyte *final_rgba, int final_stencil)
{
  using Json = nlohmann::json;
  paint.Logged = true;
  const char *reason = paint.Refusal;
  if (!reason && (!opaque.active || !final_rgba || opaque.probe_id != paint.ProbeId ||
                   world.GetStreamingFrameEpoch() != paint.FrameEpoch ||
                   world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch() != paint.WorldEpoch))
    reason = "missing_same_paint_pre_post_pixel_probe";
  if (!reason && paint.Overflow)
    reason = "actual_draw_rows_overflow";
  if (!reason && std::find(paint.Seen.begin(), paint.Seen.end(), false) != paint.Seen.end())
    reason = "missing_fixed_source_hit_from_actual_cpu_draw";
  if (!reason && !paint.FieldsCurrent)
    reason = "actual_bound_field_not_current_computed";
  if (!reason && !paint.UniformsPresent)
    reason = "actual_program_uniform_unavailable";
  auto &run = full_transparent_field::CurrentRun();
  if (!reason && paint.FrameEpoch <= run.LastReadyEpoch)
    reason = "non_distinct_ready_frame";
  if (!reason)
  {
    run.LastReadyEpoch = paint.FrameEpoch;
    ++run.ReadyFrames;
  }
  const auto &env = world.GetEnvironmentState();
  const uint32_t before = opaque.rgba[0];
  const auto &ray = paint.Ray;
  Json frame = {{"schema","full-transparent-field.v1"},{"world_epoch",paint.WorldEpoch},
                {"frame_epoch",paint.FrameEpoch},{"probe_id",paint.ProbeId},{"world_folder",world.GetWorldFolderPath()},
                {"status",reason ? "REFUSED" : "READY"},{"reason",reason ? Json(reason) : Json()},
                {"ready_frames",run.ReadyFrames},{"draw_rows_overflow",paint.Overflow},
                {"lighting_mode",paint.Physical ? "full" : "other"},{"transparent_pass_count",paint.PassIndex+1},
                {"viewport",{paint.Viewport.x,paint.Viewport.y,paint.Viewport.z,paint.Viewport.w}},
                {"pixel",{paint.Pixel.x,paint.Pixel.y}},{"camera",{paint.Camera.x,paint.Camera.y,paint.Camera.z}},
                {"view_projection",Json::array_t(glm::value_ptr(paint.ViewProjection),
                                                 glm::value_ptr(paint.ViewProjection)+16)},
                {"ray",{{"origin",{ray.origin.x,ray.origin.y,ray.origin.z}},
                         {"direction",{ray.direction.x,ray.direction.y,ray.direction.z}},{"near_distance",ray.near_distance}}},
                {"environment",{{"day_night_factor",env.DayNightFactor},{"moon_night_factor",env.MoonNightFactor},
                                {"weather_sky_attenuation",env.WeatherSkyAttenuation},
                                {"precipitation_intensity",env.PrecipitationIntensity},{"surface_wetness",env.SurfaceWetness},
                                {"min_ambient",world.GetLightingSettings().MinAmbient}}},
                {"opaque_rgba",opaque.active ? Json{(before>>24)&255u,(before>>16)&255u,(before>>8)&255u,before&255u} : Json()},
                {"opaque_depth",opaque.active ? Json(opaque.depth[0]) : Json()},
                {"final_rgba",final_rgba ? Json{final_rgba[0],final_rgba[1],final_rgba[2],final_rgba[3]} : Json()},
                {"final_stencil",final_stencil >= 0 ? Json(final_stencil) : Json()},
                {"draw_count",paint.Draws.size()},{"draws_external",false},{"draws",std::move(paint.Draws)}};
  auto text = frame.dump();
  // glog's pinned 30,000-byte line limit cannot hold the full 32-row witness.
  if (text.size() > 24 * 1024)
  {
    for (auto &draw : frame["draws"])
    {
      const Json row = {{"schema","full-transparent-field-draw.v1"},{"world_epoch",paint.WorldEpoch},
                        {"frame_epoch",paint.FrameEpoch},{"probe_id",paint.ProbeId},{"draw",std::move(draw)}};
      CubatariumLogInfo("FullTransparentFieldDraw", row.dump());
    }
    frame["draws"] = Json::array();
    frame["draws_external"] = true;
    text = frame.dump();
  }
  CubatariumLogInfo("FullTransparentField", text);
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
FragmentScope::FragmentScope(OpaquePixelProbeCapture &p, GLuint program) : probe(p)
{
  if (!activeProbeGrid || !program || !std::getenv("CUBA_QHD_FRAGMENT_LOG") ||
      p.rows<=0 || p.rows>8 || (PixelProbeColumns()==1)!=(p.rows==1)) return;
  location = glGetUniformLocation(program, "uProbeRows");
  if (location < 0) return;
  GLint vp[4]{}, fbo{}, samples{};
  glGetIntegerv(GL_VIEWPORT,vp);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
  glGetIntegerv(GL_SAMPLES,&samples);
  if (fbo || samples>1 || vp[0] || vp[1] || vp[2]!=2560 || vp[3]!=1440) return;
  auto data = std::make_unique<QhdFragments>();
  data->program = program;
  data->batchLocation = glGetUniformLocation(program, "uProbeBatch");
  if (data->batchLocation < 0) return;
  data->culling = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
  glGetIntegerv(GL_FRONT_FACE, &data->winding);
  glGetIntegerv(GL_CULL_FACE_MODE, &data->cullMode);
  glGetIntegerv(GL_PROVOKING_VERTEX, &data->provoking);
  glGetIntegerv(GL_DEPTH_FUNC, &data->depthFunc);
  glGetIntegerv(GL_MAJOR_VERSION,&data->versionMajor);
  glGetIntegerv(GL_MINOR_VERSION,&data->versionMinor);
  glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS,&data->slots);
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER,GL_DEPTH,
      GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE,&data->depthBits);
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER,GL_DEPTH,
      GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE,&data->depthType);
  for (int i=0;i<p.rows;++i)
    data->words[i] = PixelProbeSampleY(i,1440,p.rows,p.screen_ray_aligned_rows);
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
  glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,7,&indexed);
  glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,7,&start);
  glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,7,&size);
  glGenBuffers(1,&buffer);
  if (!buffer) return;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);
  glBufferData(GL_SHADER_STORAGE_BUFFER,sizeof(data->words),data->words.data(),GL_STREAM_READ);
  GLint bytes{};
  glGetBufferParameteriv(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&bytes);
  if (bytes != sizeof(data->words)) return;
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,buffer);
  GLint bound{};
  glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,7,&bound);
  if (GLuint(bound)!=buffer) return;
  GLint prior{};
  glGetIntegerv(GL_CURRENT_PROGRAM,&prior);
  glUseProgram(program);
  glUniform1i(location,p.rows);
  if (std::getenv("CUBA_QHD_OWNER_LOG"))
  {
    data->ownerLocation = glGetUniformLocation(program,"uProbeOwner");
    GLboolean mask[4]{}, write{};
    GLint readFbo{}, draw{}, read{}, pack{}, skipPixels{}, skipRows{}, swap{};
    glGetBooleanv(GL_COLOR_WRITEMASK,mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK,&write);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFbo);
    glGetIntegerv(GL_DRAW_BUFFER,&draw);
    glGetIntegerv(GL_READ_BUFFER,&read);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack);
    glGetIntegerv(GL_PACK_SKIP_PIXELS,&skipPixels);
    glGetIntegerv(GL_PACK_SKIP_ROWS,&skipRows);
    glGetIntegerv(GL_PACK_SWAP_BYTES,&swap);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER,GL_BACK_LEFT,
        GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE,&data->alphaBits);
    const auto integer = [](GLenum name) {
      GLint result{};
      glGetIntegerv(name,&result);
      return result;
    };
    const auto factors = [&]() {
      return std::array<GLint,4>{integer(GL_BLEND_SRC_RGB),integer(GL_BLEND_DST_RGB),
                                integer(GL_BLEND_SRC_ALPHA),integer(GL_BLEND_DST_ALPHA)};
    };
    const auto &f = data->factors = factors();
    const bool blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST);
    const bool logic = glIsEnabled(GL_COLOR_LOGIC_OP), stereo = integer(GL_STEREO);
    const auto secondary = glGetFragDataIndex(program,"probeSource");
    const auto equation = integer(GL_BLEND_EQUATION_ALPHA);
    const auto back = [](GLint target) { return target == GL_BACK || target == GL_BACK_LEFT; };
    data->eligibility = {{"mask",bool(mask[3])},{"write",bool(write)},{"depth",depth},
        {"logic",logic},{"stereo",stereo},{"readFbo",readFbo},{"draw",draw},{"read",read},
        {"pack",{pack,skipPixels,skipRows,swap}},{"blend",blend},{"factors",f},
        {"secondary",secondary},{"equation",equation},{"rgbEquation",integer(GL_BLEND_EQUATION_RGB)}};
    data->tagEnabled = data->ownerLocation >= 0 && data->alphaBits == 8 &&
        mask[3] && write && depth && !logic && !readFbo && !stereo && back(draw) && back(read) &&
        !pack && !skipPixels && !skipRows && !swap;
    if (data->tagEnabled && blend)
    {
      data->tagEnabled = secondary == 1 && equation == GL_FUNC_ADD &&
          f[0] == GL_SRC_ALPHA && f[1] == GL_ONE_MINUS_SRC_ALPHA;
      if (data->tagEnabled)
      {
        // Keep the original fragment alpha as the RGB weight, even on tagged pixels.
        glBlendFuncSeparate(GL_SRC1_ALPHA,GL_ONE_MINUS_SRC1_ALPHA,GL_ONE,GL_ZERO);
        data->dual = true;
        const auto active = factors();
        data->eligibility["active"] = active;
        data->tagEnabled = active == std::array<GLint,4>{GL_SRC1_ALPHA,GL_ONE_MINUS_SRC1_ALPHA,GL_ONE,GL_ZERO};
      }
    }
    if (data->tagEnabled) glUniform1i(data->ownerLocation,1);
  }
  glUseProgram(prior);
  p.fragments = std::move(data);
}
FragmentScope::~FragmentScope()
{
  if (!buffer) return;
  if (auto *data = probe.fragments.get())
  {
    GLint prior{};
    glGetIntegerv(GL_CURRENT_PROGRAM,&prior);
    glUseProgram(data->program);
    glUniform1i(location,0);
    if (data->dual)
    {
      const auto &f = data->factors;
      glBlendFuncSeparate(f[0],f[1],f[2],f[3]);
    }
    if (data->tagEnabled)
    {
      glUniform1i(data->ownerLocation,0);
      const int columns = probe.rows == 1 ? 1 : 20;
      for (int i=0;i<probe.rows*columns;++i)
      {
        const int x = columns == 1 ? 1280 : 64+128*(i%20);
        const int y = data->words[i/columns];
        GLubyte color[4]{};
        glReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,color);
        data->tags[i] = color[3];
        glReadPixels(x,y,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&data->depths[i]);
      }
    }
    glUseProgram(prior);
    GLint bound{};
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,7,&bound);
    if (GLuint(bound) != buffer)
      probe.fragments.reset();
    else
    {
      glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
      glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);
      glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(data->words),data->words.data());
    }
  }
  if (indexed && size>0) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,7,indexed,start,size);
  else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,indexed);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER,generic);
  glDeleteBuffers(1,&buffer);
}

void WriteFragments(const OpaquePixelProbeCapture &p, uint64_t epoch,
                    const GreedyGpuPassCache &cache, const glm::mat4 &vp)
{
  const auto *data = p.fragments.get();
  if (!data || !p.active) return;
  std::ofstream out(std::getenv("CUBA_QHD_FRAGMENT_LOG"),std::ios::app);
  const auto &w = data->words;
  const int columns = p.rows == 1 ? 1 : 20;
  GLint previous{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
  const auto triangle = [&](const std::array<GLuint,18> &hit) -> nlohmann::json {
    const GreedyGpuBatch *batch = nullptr;
    if (hit[13])
    {
      for (const auto &candidate : cache.batches)
      {
        const auto base = candidate.vboByteOffset / sizeof(GreedyMeshVertex);
        if (!candidate.pooled || hit[2] < base || hit[2] - base >= candidate.vertexCount)
          continue;
        if (batch) return nullptr;
        batch = &candidate;
      }
    }
    else if (hit[17] < cache.batches.size())
      batch = &cache.batches[hit[17]];
    if (!batch || hit[1] >= batch->indexCount / 3) return nullptr;
    const auto vbo = batch->pooled ? cache.poolVbo : batch->vbo;
    const auto ebo = batch->pooled ? cache.poolEbo : batch->ebo;
    if (!glIsBuffer(vbo) || !glIsBuffer(ebo)) return nullptr;
    const auto fetch = [](GLuint name, size_t offset, size_t bytes, void *target) {
      glBindBuffer(GL_COPY_READ_BUFFER, name);
      GLint64 capacity{};
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &capacity);
      if (capacity <= 0 || offset > size_t(capacity) || bytes > size_t(capacity) - offset)
        return false;
      glGetBufferSubData(GL_COPY_READ_BUFFER, GLintptr(offset), GLsizeiptr(bytes), target);
      return true;
    };
    std::array<GLuint,3> indices{};
    const size_t first = batch->pooled ? batch->eboByteOffset : 0;
    const size_t base = batch->pooled ? batch->vboByteOffset : 0;
    if (!fetch(ebo, first + size_t(hit[1])*sizeof(indices), sizeof(indices), indices.data()))
      return nullptr;
    auto vertices = nlohmann::json::array();
    for (const auto index : indices)
    {
      GreedyMeshVertex v{};
      if (index >= batch->vertexCount || !fetch(vbo, base + index*sizeof(v), sizeof(v), &v))
        return nullptr;
      const auto clip = vp * glm::vec4(v.px,v.py,v.pz,1.f);
      vertices.push_back({v.px,v.py,v.pz,v.faceIndex,clip.x,clip.y,clip.w});
    }
    nlohmann::json light = nullptr;
    const auto &witnesses = detail::CallingRenderThreadState().CpuWitnesses();
    const auto found = witnesses.find({batch->chunkCoord.x,batch->chunkCoord.y,batch->chunkCoord.z,
                                       batch->batchIndex,batch->blockId});
    const auto &binding = batch->renderLightBinding;
    if (found != witnesses.end() && found->second.first == binding && found->second.second &&
        binding && binding->IsLive() && binding->LightSnapshot().Volume())
    {
      const auto &capture = *found->second.second;
      const auto &snapshot = binding->LightSnapshot();
      const auto &stamp = binding->GeometryInputs().stamps[0];
      glm::vec3 surface{};
      for (int axis=0;axis<3;++axis)
        std::memcpy(&surface[axis],&hit[8+axis],sizeof(float));
      const auto sample = capture.SampleSurface(surface,int(hit[3]));
      light = {{"valid",capture.valid && capture.captured && capture.cpu_matches},
               {"epoch",capture.frame_epoch},{"program",capture.program},{"handle",capture.handle},
               {"command",capture.geometry_command},{"mdi",capture.draw_table},
               {"world",capture.world_epoch},{"field",{capture.field_incarnation,capture.field_revision}},
               {"current",capture.world_epoch == binding->WorldEpoch() &&
                   capture.field_incarnation == snapshot.FieldIncarnation() &&
                   capture.field_revision == snapshot.FieldRevision() &&
                   capture.geometry_incarnation == stamp.incarnation &&
                   capture.geometry_content == stamp.content && capture.handle == binding->ShaderWords()},
               {"sample",sample ? int(*sample) : -1}};
    }
    return {{"light",light},{"indices",indices},{"vertices",vertices},{"base",base/sizeof(GreedyMeshVertex)},
            {"first",first/sizeof(GLuint)},{"count",batch->indexCount},{"material",uint32_t(batch->blockId)},
            {"chunk",{batch->chunkCoord.x,batch->chunkCoord.y,batch->chunkCoord.z}},
            {"batch",batch->batchIndex},{"vbo",vbo},{"ebo",ebo}};
  };
  for (int i=0;i<p.rows*columns;++i)
  {
    nlohmann::json row = {{"probe",p.probe_id},{"epoch",epoch},{"x",columns==1 ? 1280 : 64+128*(i%20)},
      {"y",w[i/columns]},{"depth",p.depth[i]},{"count",w[8+i]},{"program",data->program},
      {"raster",{data->culling,data->cullMode,data->winding,data->provoking,data->depthFunc}},
      {"gl",{data->versionMajor,data->versionMinor,data->slots,data->depthBits,data->depthType}}};
    if (data->ownerLocation >= 0)
      row["owner"] = {{"state",data->eligibility},{"enabled",data->tagEnabled},{"bits",data->alphaBits},
                      {"indexed",data->tags[i]},{"opaque",p.rgba[i]&255u},{"depth",data->depths[i]}};
    auto &hits = row["hits"] = nlohmann::json::array();
    for (unsigned j=0;j<std::min(64u,w[8+i]);++j)
    {
      std::array<GLuint,18> hit;
      std::copy_n(w.begin()+168+(i*64+j)*18,18,hit.begin());
      // Preserve the original 18-word hit schema. Zero code denotes no fetch.
      row["shader_light"].push_back(int(hit[12] >> 1u) - 1);
      hit[12] &= 1u;
      hits.push_back(hit);
      float depth{};
      std::memcpy(&depth, hit.data(), sizeof(depth));
      if (depth == p.depth[i])
        row["triangles"][std::to_string(j)] = triangle(hit);
    }
    out << row.dump() << '\n';
  }
  glBindBuffer(GL_COPY_READ_BUFFER, GLuint(previous));
}
#endif

void CaptureOpaquePixelProbe(OpaquePixelProbeCapture &capture)
{
  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const int width = viewport[2];
  const int height = viewport[3];
  if (width <= 0 || height <= 0)
  {
    return;
  }
  const int rows = capture.rows > 0 ? capture.rows : PixelProbeRows();

  // Read one full-width scanline per sampled row. Normal probes use four
  // vertical bands; screen-ray-aligned probes use the exact five ray rows.
  // Dense mode adds rows where full-frame captures showed bounded
  // water-color discontinuities.
  std::vector<GLubyte> pixels(static_cast<size_t>(width) * rows * 4u);
  std::vector<GLfloat> depths(static_cast<size_t>(width) * rows);
  for (int row = 0; row < rows; ++row)
  {
    const int local_y =
        PixelProbeSampleY(row, height, rows, capture.screen_ray_aligned_rows);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 pixels.data() + static_cast<size_t>(row) * width * 4u);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1,
                 GL_DEPTH_COMPONENT, GL_FLOAT,
                 depths.data() + static_cast<size_t>(row) * width);
  }

  size_t sample = 0;
  for (int row = 0; row < rows; ++row)
  {
    const int columns = PixelProbeColumns();
    for (int column = 0; column < columns; ++column)
    {
      const int local_x = PixelProbeSampleX(column, width);
      const size_t pixel_offset =
          (static_cast<size_t>(row) * static_cast<size_t>(width) +
           static_cast<size_t>(local_x)) *
          4u;
      const uint32_t red = pixels[pixel_offset + 0];
      const uint32_t green = pixels[pixel_offset + 1];
      const uint32_t blue = pixels[pixel_offset + 2];
      const uint32_t alpha = pixels[pixel_offset + 3];
      capture.rgba[sample] =
          (red << 24u) | (green << 16u) | (blue << 8u) | alpha;
      const size_t depth_offset =
          static_cast<size_t>(row) * static_cast<size_t>(width) +
          static_cast<size_t>(local_x);
      capture.depth[sample] = depths[depth_offset];
      ++sample;
    }
  }
  capture.active = true;
}


bool IntersectRayTriangle(const glm::vec3 &origin, const glm::vec3 &direction,
                          const glm::vec3 &a, const glm::vec3 &b,
                          const glm::vec3 &c, RayTriangleHit &hit)
{
  const glm::vec3 edge1 = b - a;
  const glm::vec3 edge2 = c - a;
  const glm::vec3 p = glm::cross(direction, edge2);
  const float determinant = glm::dot(edge1, p);
  if (std::abs(determinant) <= 1e-7f)
  {
    return false;
  }
  const float inverse_determinant = 1.0f / determinant;
  const glm::vec3 tvec = origin - a;
  const float u = glm::dot(tvec, p) * inverse_determinant;
  const glm::vec3 q = glm::cross(tvec, edge1);
  const float v = glm::dot(direction, q) * inverse_determinant;
  constexpr float kBarycentricTolerance = 1e-5f;
  if (u < -kBarycentricTolerance || v < -kBarycentricTolerance ||
      u + v > 1.0f + kBarycentricTolerance)
  {
    return false;
  }
  const float distance = glm::dot(edge2, q) * inverse_determinant;
  if (!std::isfinite(distance) || distance < 0.0f)
  {
    return false;
  }
  hit.distance = distance;
  hit.barycentric = glm::vec3(1.0f - u - v, u, v);
  return true;
}


glm::ivec3 GreedyFaceNormal(int face_index)
{
  switch (face_index)
  {
  case 0:
    return {0, 0, 1};
  case 1:
    return {1, 0, 0};
  case 2:
    return {0, 0, -1};
  case 3:
    return {-1, 0, 0};
  case 4:
    return {0, 1, 0};
  default:
    return {0, -1, 0};
  }
}

template<class Vec>
nlohmann::json FullTransparentVec3(const Vec &v)
{
  return {v.x, v.y, v.z};
}

void RecordFullTransparentDraw(UWorld &world, const GreedyGpuBatch &gpu,
                               size_t batch_order, bool transparent, GreedyShaderMode mode,
                               const std::array<uint32_t, 4> &issued_words, GLuint program_id,
                               GLuint expected_vbo, GLuint expected_ebo, const char *store_backend,
                               const glm::mat4 &vp,
                               std::unique_ptr<BoundSectionLightProbe> &probe)
{
  namespace qa = full_transparent_field;
  using Json = nlohmann::json;
  auto *paint = qa::Active;
  if (!paint || paint->Refusal || paint->Overflow ||
      (gpu.blockId != 376 && gpu.blockId != 560) || (gpu.blockId == 376) != transparent ||
      (gpu.chunkCoord != glm::ivec3(0,-3,3) && gpu.chunkCoord != glm::ivec3(1,-3,3)))
    return;
  if (std::strcmp(store_backend, "cpu_staging") != 0)
  {
    paint->Refusal = "expected_actual_cpu_staging_store";
    return;
  }
  const UChunkMeshCache &cache = world.GetMeshService().GetCache();
  const auto *cpu = cache.TryGetGreedyBatch({gpu.chunkCoord, gpu.batchIndex, gpu.blockId});
  const auto &binding = gpu.renderLightBinding;
  if (!cpu || !binding || cpu->renderLightBinding != binding || cpu->blockId != gpu.blockId ||
      cpu->Transparent != transparent || cpu->indices.size() != size_t(gpu.indexCountGl) ||
      cpu->vertices.size() != gpu.vertexCount)
  {
    paint->Refusal = "draw_source_owner_mismatch";
    return;
  }

  struct Hit
  {
    size_t Offset{};
    RayTriangleHit Ray;
    glm::vec3 Surface{0.f};
    bool Found{};
  };
  std::array<Hit, qa::Targets.size()> hits{};
  for (size_t offset = 0; offset + 2 < cpu->indices.size(); offset += 3)
  {
    const auto i = cpu->indices[offset], j = cpu->indices[offset+1], k = cpu->indices[offset+2];
    if (i >= cpu->vertices.size() || j >= cpu->vertices.size() || k >= cpu->vertices.size())
    {
      paint->Refusal = "draw_source_index_mismatch";
      return;
    }
    const auto &a = cpu->vertices[i], &b = cpu->vertices[j], &c = cpu->vertices[k];
    const int face = int(a.faceIndex + .5f);
    if (face < 0 || face > 5 || a.faceIndex != b.faceIndex || a.faceIndex != c.faceIndex)
      continue;
    RayTriangleHit ray_hit;
    if (!IntersectRayTriangle(paint->Ray.origin, paint->Ray.direction,
                              {a.px,a.py,a.pz}, {b.px,b.py,b.pz}, {c.px,c.py,c.pz}, ray_hit) ||
        ray_hit.distance < paint->Ray.near_distance)
      continue;
    const auto surface = paint->Ray.origin + ray_hit.distance * paint->Ray.direction;
    const auto solid = WorldPosToBlock(surface - glm::vec3(GreedyFaceNormal(face)) * .01f);
    for (size_t target = 0; target < qa::Targets.size(); ++target)
    {
      const auto &spec = qa::Targets[target];
      if (spec.Block == gpu.blockId && spec.Face == face && spec.Cell == solid &&
          (!hits[target].Found || ray_hit.distance < hits[target].Ray.distance))
        hits[target] = {offset, ray_hit, surface, true};
    }
  }
  if (std::none_of(hits.begin(), hits.end(), [](const Hit &hit) { return hit.Found; }))
    return;
  if (paint->Draws.size() >= qa::Paint::kMaxDraws)
  {
    paint->Overflow = true;
    return;
  }

  GLint program = 0, unit = 0, texture = 0, vao = 0, vbo = 0, ebo = 0, draw_fbo = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ebo);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fbo);
  void *position_offset = nullptr;
  glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &position_offset);
  Json uniforms = Json::object();
  const auto uniform = [&](const char *name, int components, bool integer)
  {
    const GLint loc = program > 0 ? glGetUniformLocation(GLuint(program), name) : -1;
    if (loc < 0)
    {
      uniforms[name] = nullptr;
      paint->UniformsPresent = false;
    }
    else if (integer)
    {
      GLint value = 0;
      glGetUniformiv(GLuint(program), loc, &value);
      uniforms[name] = value;
    }
    else
    {
      GLfloat values[16]{};
      glGetUniformfv(GLuint(program), loc, values);
      if (components == 1)
        uniforms[name] = values[0];
      else
        uniforms[name] = Json::array_t(values, values + components);
    }
  };
  for (const char *name : {"texture0", "uUseSurfaceSectionLight", "uUseSurfaceSectionLightDrawTable",
                           "uSectionLightAtlas", "uSectionLightBindings", "uAlphaCutout", "uGreedyShaderMode",
                           "uAnimFrame", "uAnimFrameCount", "uMaterialSeed", "uWaterMaterial", "uOpaqueDepthMap"})
    uniform(name, 1, true);
  for (const char *name : {"uShellAlphaThreshold", "uFluidAlpha", "uTextureVariation", "uMaterialTimePhase",
                           "uOpaqueDepthGuard", "uOpaqueDepthBias", "uFogEnabled", "uFogHorizontal",
                           "uFogStart", "uFogEnd", "uFogMinBlend", "uFogDensity", "uAirFogEnabled",
                           "uUnderwaterFogEnabled", "uUnderwaterFogSubmerged", "uEnvFogMultiplier",
                           "uEnvMinAmbient", "uEnvDayFactor", "uEnvNightFactor", "uEnvSkyLightScale",
                           "uEnvLightDebugMode", "uLightPreviewOverride", "uLightPreviewFade",
                           "uEnvPrecipIntensity", "uEnvWetness", "uDebugTransparentFragmentMarker",
                           "uDebugFluidFragmentMarker"})
    uniform(name, 1, false);
  uniform("uOpaqueDepthScreenSize", 2, false);
  uniform("uOpaqueDepthProjection", 4, false);
  uniform("uFogColor", 3, false);
  uniform("uCameraPos", 3, false);
  uniform("mvp_matrix", 16, false);

  const auto integer_state = [](GLenum name)
  {
    GLint value = 0;
    glGetIntegerv(name, &value);
    return value;
  };
  const auto enabled = [](GLenum name) { return glIsEnabled(name) == GL_TRUE; };
  GLboolean depth_write = GL_FALSE, color[4]{};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_write);
  glGetBooleanv(GL_COLOR_WRITEMASK, color);
  Json gl_state = {{"framebuffer", draw_fbo}, {"program", program}, {"vao", vao},
                   {"vbo", vbo}, {"ebo", ebo}, {"depth_test", enabled(GL_DEPTH_TEST)},
                   {"depth_write", depth_write == GL_TRUE}, {"depth_func", integer_state(GL_DEPTH_FUNC)},
                   {"color_mask",{color[0]!=0,color[1]!=0,color[2]!=0,color[3]!=0}},
                   {"stencil_test", enabled(GL_STENCIL_TEST)}, {"stencil_func", integer_state(GL_STENCIL_FUNC)},
                   {"stencil_ref", integer_state(GL_STENCIL_REF)}, {"stencil_mask", integer_state(GL_STENCIL_VALUE_MASK)},
                   {"stencil_write_mask", integer_state(GL_STENCIL_WRITEMASK)},
                   {"stencil_fail", integer_state(GL_STENCIL_FAIL)},
                   {"stencil_depth_fail", integer_state(GL_STENCIL_PASS_DEPTH_FAIL)},
                   {"stencil_depth_pass", integer_state(GL_STENCIL_PASS_DEPTH_PASS)},
                   {"blend", enabled(GL_BLEND)}, {"blend_src_rgb", integer_state(GL_BLEND_SRC_RGB)},
                   {"blend_dst_rgb", integer_state(GL_BLEND_DST_RGB)}, {"blend_src_alpha", integer_state(GL_BLEND_SRC_ALPHA)},
                   {"blend_dst_alpha", integer_state(GL_BLEND_DST_ALPHA)},
                   {"blend_equation_rgb", integer_state(GL_BLEND_EQUATION_RGB)},
                   {"blend_equation_alpha", integer_state(GL_BLEND_EQUATION_ALPHA)},
                   {"cull", enabled(GL_CULL_FACE)}, {"dither", enabled(GL_DITHER)}};
  Json texture_state = {{"id", texture}, {"active_unit", unit-GL_TEXTURE0}, {"observed", false}};
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (texture > 0 && unit == GL_TEXTURE0)
  {
    const auto texture_parameter = [](GLenum name)
    {
      GLint value = 0;
      glGetTexParameteriv(GL_TEXTURE_2D, name, &value);
      return value;
    };
    const auto tex_level = [](GLenum name)
    {
      GLint value = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, name, &value);
      return value;
    };
    texture_state.update({{"observed", true}, {"width",tex_level(GL_TEXTURE_WIDTH)},
                          {"height",tex_level(GL_TEXTURE_HEIGHT)}, {"internal_format",tex_level(GL_TEXTURE_INTERNAL_FORMAT)},
                          {"min_filter",texture_parameter(GL_TEXTURE_MIN_FILTER)},
                          {"mag_filter",texture_parameter(GL_TEXTURE_MAG_FILTER)},
                          {"wrap_s",texture_parameter(GL_TEXTURE_WRAP_S)}, {"wrap_t",texture_parameter(GL_TEXTURE_WRAP_T)},
                          {"base_level",texture_parameter(GL_TEXTURE_BASE_LEVEL)},
                          {"max_level",texture_parameter(GL_TEXTURE_MAX_LEVEL)},
                          {"sampler_binding",integer_state(GL_SAMPLER_BINDING)},
                          {"framebuffer_srgb",enabled(GL_FRAMEBUFFER_SRGB)}});
  }
#endif
  const auto &snapshot = binding->LightSnapshot();
  BoundSectionLightCapture local_bound;
  const BoundSectionLightCapture *bound = &local_bound;
  if (!transparent)
  {
    const auto &opaque = detail::CallingRenderThreadState().CpuWitnesses();
    const auto observed = opaque.find({gpu.chunkCoord.x, gpu.chunkCoord.y, gpu.chunkCoord.z,
                                      gpu.batchIndex, gpu.blockId});
    if (observed != opaque.end() && observed->second.first == binding && observed->second.second &&
        observed->second.second->valid && observed->second.second->frame_epoch == paint->FrameEpoch &&
        observed->second.second->world_epoch == paint->WorldEpoch && observed->second.second->handle == issued_words &&
        observed->second.second->field_incarnation == snapshot.FieldIncarnation() &&
        observed->second.second->field_revision == snapshot.FieldRevision())
      bound = observed->second.second.get();
  }
  if (bound == &local_bound && binding->IsLive() && snapshot.Volume() && program > 0 && GLuint(program) == program_id)
  {
    if (!probe)
      probe = std::make_unique<BoundSectionLightProbe>();
    local_bound = probe->Capture(program_id, issued_words, gpu.chunkCoord * CHUNK_SIZE, *snapshot.Volume());
  }
  const auto &geometry = binding->GeometryInputs();
  const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(gpu.chunkCoord);
  const bool render_ready = world.IsChunkSliceRenderReady(gpu.chunkCoord);
  Json source_hits = Json::array();
  for (size_t target = 0; target < hits.size(); ++target)
  {
    const auto &hit = hits[target];
    const auto &spec = qa::Targets[target];
    if (!hit.Found)
      continue;
    paint->Seen[target] = true;
    const auto sample_cell = spec.Cell + GreedyFaceNormal(spec.Face);
    const auto sample = world.GetBlockWorld().SampleSceneLight(sample_cell, SceneLightPolicy::Physical);
    const auto rendered = bound->SampleSurface(hit.Surface, spec.Face);
    const bool current = render_ready && binding->WorldEpoch() == paint->WorldEpoch &&
        geometry.coord == gpu.chunkCoord && chunk &&
        chunk->GetIncarnation() == geometry.stamps[0].incarnation &&
        chunk->GetContentRevision() == geometry.stamps[0].content &&
        sample.state == SceneLightState::Computed && sample.IsReady() &&
        sample.field_incarnation > 0 && sample.field_revision > 0 &&
        sample.field_incarnation == snapshot.FieldIncarnation() && sample.field_revision == snapshot.FieldRevision() &&
        rendered && sample.packed == rendered && bound->captured && bound->valid && bound->cpu_matches;
    paint->FieldsCurrent &= current;
    Json indices = Json::array(), positions = Json::array(), uvs = Json::array();
    for (size_t offset = 0; offset < 3; ++offset)
    {
      const auto index = cpu->indices[hit.Offset+offset];
      const auto &vertex = cpu->vertices[index];
      indices.push_back(index);
      positions.push_back({vertex.px,vertex.py,vertex.pz});
      uvs.push_back({vertex.u,vertex.v});
    }
    const auto clip = vp * glm::vec4(hit.Surface, 1.f);
    source_hits.push_back(
        {{"role",spec.Role}, {"cell", FullTransparentVec3(spec.Cell)}, {"face",spec.Face},
         {"sample_cell",FullTransparentVec3(sample_cell)}, {"surface",FullTransparentVec3(hit.Surface)},
         {"ray_distance",hit.Ray.distance}, {"projected_depth",clip.w != 0.f ? Json((clip.z/clip.w+1.f)*.5f) : Json()},
         {"triangle",{{"offset",hit.Offset},{"indices",indices},{"positions",positions},{"uvs",uvs},
                       {"barycentric",FullTransparentVec3(hit.Ray.barycentric)}}},
         {"field",{{"current",current},{"render_ready",render_ready},{"state",static_cast<int>(sample.state)},
                    {"ready",sample.IsReady()},{"packed",sample.packed ? Json(*sample.packed) : Json()},
                    {"field_incarnation",sample.field_incarnation},{"field_revision",sample.field_revision},
                    {"bound_packed",rendered ? Json(*rendered) : Json()},{"bound_valid",bound->valid},
                    {"bound_captured",bound->captured},{"bound_cpu_equal",bound->cpu_matches},
                    {"bound_world_epoch",binding->WorldEpoch()},{"bound_field_incarnation",snapshot.FieldIncarnation()},
                    {"bound_field_revision",snapshot.FieldRevision()},{"geometry_incarnation",geometry.stamps[0].incarnation},
                    {"geometry_content",geometry.stamps[0].content},
                    {"live_geometry_incarnation",chunk ? Json(chunk->GetIncarnation()) : Json()},
                    {"live_geometry_content",chunk ? Json(chunk->GetContentRevision()) : Json()},
                    {"bound_program",bound->program},{"atlas_texture",bound->atlas_texture},
                    {"table_texture",bound->table_texture},{"issued_words",issued_words},{"bound_words",bound->handle}}}});
  }
  paint->Draws.push_back({{"order",paint->Draws.size()}, {"pass_index",transparent ? paint->PassIndex : -1},
                          {"mode",GreedyShaderModeToUniform(mode)}, {"block_id",gpu.blockId},
                          {"chunk",FullTransparentVec3(gpu.chunkCoord)}, {"batch_index",gpu.batchIndex},
                          {"draw_batch_order",batch_order},{"index_count",gpu.indexCountGl},
                          {"expected_vbo",expected_vbo},{"expected_ebo",expected_ebo},
                          {"pooled",gpu.pooled},{"vbo_byte_offset",gpu.pooled ? gpu.vboByteOffset : 0},
                          {"ebo_byte_offset",gpu.pooled ? gpu.eboByteOffset : 0},
                          {"position_attribute_byte_offset",reinterpret_cast<uintptr_t>(position_offset)},
                          {"submit_path","cpu_staging_direct"},{"backend_store",store_backend},
                          {"texture",std::move(texture_state)}, {"uniforms",std::move(uniforms)},
                          {"gl",std::move(gl_state)}, {"hits",std::move(source_hits)}});
}

CurrentFaceLightSample SampleCurrentFaceLight(const UBlockWorld &world,
                                              const glm::ivec3 &solid,
                                              int face_index)
{
  const glm::ivec3 normal = GreedyFaceNormal(face_index);
  const glm::ivec3 face_air = solid + normal;
  bool any_loaded = false;
  auto sample = [&](const glm::ivec3 &position)
  {
    const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(position);
    const UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    if (!chunk)
    {
      return uint8_t{0};
    }
    any_loaded = true;
    return chunk->GetLightPackedLocal(UChunkManager::WorldToLocal(position));
  };

  const uint8_t face_light = sample(face_air);
  if (face_light != 0)
  {
    return {any_loaded, face_light, 0};
  }

  static constexpr glm::ivec3 kHorizontalOffsets[] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  uint8_t best_light = 0;
  int best_sum = 0;
  for (const glm::ivec3 &offset : kHorizontalOffsets)
  {
    const uint8_t packed = sample(face_air + offset);
    const int sum = UnpackSky(packed) + UnpackBlock(packed);
    if (sum > best_sum)
    {
      best_sum = sum;
      best_light = packed;
    }
  }
  if (best_light != 0)
  {
    return {any_loaded, best_light, 1};
  }
  return {any_loaded, sample(solid), 2};
}


ClosestTrianglePoint ClosestPointOnTriangle(const glm::vec3 &p,
                                            const glm::vec3 &a,
                                            const glm::vec3 &b,
                                            const glm::vec3 &c)
{
  const glm::vec3 ab = b - a;
  const glm::vec3 ac = c - a;
  const glm::vec3 ap = p - a;
  const float d1 = glm::dot(ab, ap);
  const float d2 = glm::dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
  {
    return {a, glm::vec3(1.0f, 0.0f, 0.0f)};
  }

  const glm::vec3 bp = p - b;
  const float d3 = glm::dot(ab, bp);
  const float d4 = glm::dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3)
  {
    return {b, glm::vec3(0.0f, 1.0f, 0.0f)};
  }

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
  {
    const float v = d1 / (d1 - d3);
    return {a + v * ab, glm::vec3(1.0f - v, v, 0.0f)};
  }

  const glm::vec3 cp = p - c;
  const float d5 = glm::dot(ab, cp);
  const float d6 = glm::dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6)
  {
    return {c, glm::vec3(0.0f, 0.0f, 1.0f)};
  }

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
  {
    const float w = d2 / (d2 - d6);
    return {a + w * ac, glm::vec3(1.0f - w, 0.0f, w)};
  }

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
  {
    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return {b + w * (c - b), glm::vec3(0.0f, 1.0f - w, w)};
  }

  const float inverse_sum = 1.0f / (va + vb + vc);
  const float v = vb * inverse_sum;
  const float w = vc * inverse_sum;
  return {a + ab * v + ac * w, glm::vec3(1.0f - v - w, v, w)};
}

void ConsiderGreedyVertexLightTriangle(const glm::vec3 &surface,
                                       const GreedyMeshBatch &batch,
                                       const GreedyMeshVertex &a,
                                       const GreedyMeshVertex &b,
                                       const GreedyMeshVertex &c,
                                       GreedyVertexLightMatch &best,
                                       int required_face_index)
{
  const int face_index = static_cast<int>(a.faceIndex + 0.5f);
  if (face_index < 0 || face_index >= 6 ||
      static_cast<int>(b.faceIndex + 0.5f) != face_index ||
      static_cast<int>(c.faceIndex + 0.5f) != face_index ||
      (required_face_index >= 0 && face_index != required_face_index))
  {
    return;
  }

  const glm::vec3 pa(a.px, a.py, a.pz);
  const glm::vec3 pb(b.px, b.py, b.pz);
  const glm::vec3 pc(c.px, c.py, c.pz);
  const ClosestTrianglePoint closest =
      ClosestPointOnTriangle(surface, pa, pb, pc);
  const float distance = glm::length(surface - closest.point);
  if (!std::isfinite(distance) || distance >= best.distance)
  {
    return;
  }

  best.distance = distance;
  best.surface = closest.point;
  best.sky = a.skyLight * closest.barycentric.x +
             b.skyLight * closest.barycentric.y +
             c.skyLight * closest.barycentric.z;
  best.block = a.blockLight * closest.barycentric.x +
               b.blockLight * closest.barycentric.y +
               c.blockLight * closest.barycentric.z;
  best.preview = a.lightPreview * closest.barycentric.x +
                 b.lightPreview * closest.barycentric.y +
                 c.lightPreview * closest.barycentric.z;
  best.wetness = a.wetness * closest.barycentric.x +
                 b.wetness * closest.barycentric.y +
                 c.wetness * closest.barycentric.z;
  best.face_index = face_index;
  best.block_id = batch.blockId;
  best.valid = distance <= kOpaqueVertexLightMatchDistance;
}


void NoteRendererGateCandidate(UWorld &world, const UChunkMeshCache &cache,
                               glm::ivec3 coord,
                               const glm::vec3 &camera_position,
                               uint8_t renderer_path, uint32_t cpu_index_count,
                               uint32_t gpu_quad_count, bool draw_gate_ready)
{
  if (!draw_gate_ready)
  {
    world.NoteRendererDrawGateRejection(coord);
  }
  if (!UJobStageTrace::VisualBlackTraceEnabled())
  {
    return;
  }

  static uint64_t traced_epoch = UINT64_MAX;
  static uint64_t last_sampled_epoch = 0;
  static bool has_sampled_epoch = false;
  static bool capture_this_epoch = false;
  static int traced_ready_this_frame = 0;
  static int traced_rejected_this_frame = 0;
  const uint64_t frame_epoch = world.GetStreamingFrameEpoch();
  if (traced_epoch != frame_epoch)
  {
    traced_epoch = frame_epoch;
    traced_ready_this_frame = 0;
    traced_rejected_this_frame = 0;
    // Sample every few render epochs rather than tracing every frame. The
    // trace is opt-in and intended to cover a complete flight; an unsampled
    // full-rate ring otherwise contains only the final seconds of the route.
    constexpr uint64_t kRendererGateSampleStrideEpochs = 4;
    capture_this_epoch =
        !has_sampled_epoch ||
        frame_epoch >= last_sampled_epoch + kRendererGateSampleStrideEpochs;
    if (capture_this_epoch)
    {
      last_sampled_epoch = frame_epoch;
      has_sampled_epoch = true;
    }
  }
  if (!capture_this_epoch)
  {
    return;
  }
  constexpr int kMaxRendererGateTracesPerOutcomePerFrame = 4;
  int &outcome_count =
      draw_gate_ready ? traced_ready_this_frame : traced_rejected_this_frame;
  if (outcome_count >= kMaxRendererGateTracesPerOutcomePerFrame)
  {
    return;
  }
  ++outcome_count;

  VisualBlackTraceRecord record{};
  record.sample_kind = 2;
  record.cx = coord.x;
  record.cy = coord.y;
  record.cz = coord.z;
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  record.focus_cx = focus_chunk.x;
  record.focus_cz = focus_chunk.z;
  record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
  record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
  record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
  record.frame_epoch = frame_epoch;
  record.renderer_path = renderer_path;
  record.renderer_cpu_index_count = cpu_index_count;
  record.renderer_gpu_quad_count = gpu_quad_count;
  record.mesh_revision = cache.GetChunkMeshRevision(coord);
  record.draw_gate_ready = draw_gate_ready ? 1u : 0u;
  record.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
      coord, record.mesh_dirty_queue_index, record.mesh_dirty_queue_size);
  record.mesh_dirty_queue_age_frames = cache.GetDirtyQueueAgeFrames(coord);
  const double demand_sample_now_ms = VisualObligationNowMs();
  const glm::ivec2 column_coord(coord.x, coord.z);
  const bool drawable = cache.HasDrawableGreedyMesh(coord);
  const bool satisfying = cache.HasMeshSatisfyingColumnReady(coord);
  const bool live_gpu = cache.HasLiveGpuDraw(coord);
  const bool fully_dark = cache.ChunkHasFullyDarkFace(coord);
  const bool lit_drawable = cache.ChunkHasLitDrawableFace(coord);
  const bool stale_dark =
      fully_dark && !lit_drawable &&
      cache.ChunkHasStaleDarkFaces(coord, world.GetBlockWorld());
  const bool dirty = cache.IsChunkMeshDirty(coord);
  const bool mesh_inflight = cache.HasInflightMeshBuild(coord);
  const bool gpu_pending = cache.IsPendingGpuApply(coord);
  const bool gpu_extract = cache.IsGpuExtractInFlight(coord);
  const bool gpu_queued = cache.IsPendingGpuQueued(coord);
  const bool gpu_kicked = cache.IsPendingGpuKickedOrDispatched(coord);
  const bool pending_light = world.IsPendingLightBeforeMesh(column_coord);
  const bool async_relight = world.IsAsyncRelightColumnInFlight(column_coord);
  const bool sticky_remesh = world.IsColumnStickyRemesh(column_coord);
  const bool repair_progress = world.ColumnHasRepairProgress(column_coord);
  const ColumnRenderableState column_state =
      world.GetColumnRenderableState(column_coord);
  record.renderer_gate_flags =
      (drawable ? (1u << 0) : 0u) | (satisfying ? (1u << 1) : 0u) |
      (live_gpu ? (1u << 2) : 0u) | (fully_dark ? (1u << 3) : 0u) |
      (lit_drawable ? (1u << 4) : 0u) | (stale_dark ? (1u << 5) : 0u) |
      (dirty ? (1u << 6) : 0u) | (mesh_inflight ? (1u << 7) : 0u) |
      (gpu_pending ? (1u << 8) : 0u) | (gpu_extract ? (1u << 9) : 0u) |
      (gpu_queued ? (1u << 10) : 0u) | (gpu_kicked ? (1u << 11) : 0u) |
      (pending_light ? (1u << 12) : 0u) | (async_relight ? (1u << 13) : 0u) |
      (sticky_remesh ? (1u << 14) : 0u) | (repair_progress ? (1u << 15) : 0u) |
      (column_state.draw_ok ? (1u << 16) : 0u) |
      (column_state.has_repair_ticket ? (1u << 17) : 0u);
  record.renderer_column_reason = static_cast<uint8_t>(column_state.reason);
  record.renderer_column_draw_ok = column_state.draw_ok ? 1u : 0u;
  record.renderer_column_has_repair_ticket =
      column_state.has_repair_ticket ? 1u : 0u;
  const bool relight_queued = world.IsTerrainColumnRelightQueued(column_coord);
  const bool column_lit_ready =
      world.IsColumnLitReady(glm::ivec3(column_coord.x, 0, column_coord.y));
  const bool lit_gate_required = world.RequiresLightingLitGate();
  record.relight_owner_flags =
      (pending_light ? 1u << 0 : 0u) | (relight_queued ? 1u << 1 : 0u) |
      (async_relight ? 1u << 2 : 0u) |
      (cache.IsDeferMeshUntilLit(coord) ? 1u << 3 : 0u) |
      (cache.IsSoftDeferHeld(coord) ? 1u << 4 : 0u) |
      (column_lit_ready ? 1u << 5 : 0u) | (lit_gate_required ? 1u << 6 : 0u) |
      (column_state.has_repair_ticket ? 1u << 7 : 0u);
  world.PopulateRendererRelightQueueTrace(column_coord, record);
  record.column_emerge_stage = static_cast<uint8_t>(column_state.stage);
  record.mesh_work_owner_flags =
      (dirty ? 1u << 0 : 0u) | (mesh_inflight ? 1u << 1 : 0u) |
      (cache.IsRemeshAfterApplyPending(coord) ? 1u << 2 : 0u) |
      (gpu_pending ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
      (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
      (cache.HasPendingCaptureWork(coord) ? 1u << 7 : 0u) |
      (cache.IsGeometryAwaitingLight(coord) ? 1u << 12 : 0u) |
      (cache.IsPublishedLightRefreshPending(coord) ? 1u << 13 : 0u);
  const UChunk *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
  const ChunkRenderDemandRecord *slice_demand =
      world.GetRenderDemandStore().Find(coord);
  if (chunk)
  {
    record.non_air_blocks = chunk->GetNonAirCount();
    record.incarnation = chunk->GetIncarnation();
    record.chunk_content_revision = chunk->GetContentRevision();
    record.field_light_rev = chunk->GetLightFieldRevision();
  }
  const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
  record.published_geom_rev = published.geom_rev;
  record.published_light_rev = published.light_rev;
  record.meshed_light_rev = cache.GetMeshedLightRevision(coord);
  const uint64_t field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
  const bool demand_identity_current =
      slice_demand && chunk &&
      slice_demand->incarnation == chunk->GetIncarnation();
  const bool demand_light_current =
      !slice_demand ||
      (demand_identity_current &&
       slice_demand->desired_light_rev <= slice_demand->published_light_rev);
  const bool settled_light_current =
      demand_identity_current &&
      world.HasCurrentChunkSliceLightSettlement(coord);
  const bool provisional_preview =
      world.ShouldDrawProvisionalLightPreview(coord);
  const bool current_dark_image = CurrentDarkSliceImageMayDraw(
      fully_dark, settled_light_current, stale_dark, demand_light_current,
      field_light_rev, published.light_rev, record.meshed_light_rev);
  record.renderer_gate_flags |=
      (slice_demand && slice_demand->has_settled_light ? (1u << 18) : 0u) |
      (settled_light_current ? (1u << 19) : 0u) |
      (demand_light_current ? (1u << 20) : 0u) |
      (current_dark_image ? (1u << 21) : 0u) |
      (provisional_preview ? (1u << 22) : 0u);
  if (slice_demand)
  {
    record.world_epoch = slice_demand->world_epoch;
    record.demand_incarnation = slice_demand->incarnation;
    record.attempt_id =
        slice_demand->has_active_attempt ? slice_demand->active_attempt_id : 0;
    record.desired_geom_rev = slice_demand->desired_geom_rev;
    record.desired_light_rev = slice_demand->desired_light_rev;
    record.demand_published_geom_rev = slice_demand->published_geom_rev;
    record.demand_published_light_rev = slice_demand->published_light_rev;
    record.settled_light_rev = slice_demand->settled_light_rev;
    record.has_settled_light = slice_demand->has_settled_light ? 1u : 0u;
    record.active_stage = static_cast<uint8_t>(slice_demand->active_stage);
    const bool has_attempt_timestamp = slice_demand->has_active_attempt &&
                                       slice_demand->attempt_created_ms > 0.0;
    record.demand_attempt_age_ms =
        has_attempt_timestamp
            ? std::max(0.0,
                       demand_sample_now_ms - slice_demand->attempt_created_ms)
            : 0.0;
    record.demand_progress_age_ms =
        slice_demand->last_progress_ms > 0.0
            ? std::max(0.0,
                       demand_sample_now_ms - slice_demand->last_progress_ms)
            : 0.0;
  }
  record.flags = 1u; // candidate was in the renderer's frustum list pre-gate.
  UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
  UJobStageTrace::NoteVisualBlack(record);
}

} // namespace cutum::render_diagnostics
