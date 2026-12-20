#include "App/Diagnostics/DiagnosticCameraStep.h"
#include "Render/Engine/RenderStoredCallbacks.h"
#include "Core/Memory/RootStorageSource.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/RenderThreadState.h"
#include <map>
#include <tuple>
#include <fstream>
#include "App/Platform/Log.h"
#include "App/Settings/GraphicsQualityProfile.h"
#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Player/User.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/CreatureVisibility.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Pose/CreaturePoseParams.h"
#include "Pose/IUCreaturePosePresenter.h"
#include "Render/Backend/AndroidGpuPolicy.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Camera/Frustum.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Render/Effects/InfluenceFxSystem.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/FluidUnderwaterFogLogic.h"
#include "Render/Engine/FullTransparentFieldAudit.h"
#include "Render/Engine/WestWetPacketObservation.h"
#include "Render/Engine/WestTransparentPacketObservation.h"
#include "Render/Engine/FramebufferSurfaceCell.h"
#include "Render/Engine/PixelProbeSection.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/HorizonFogColor.h"
#include "Render/Engine/IUFluidSurfaceProvider.h"
#include "Render/Engine/IUMeshGpuStore.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/RgbReferenceMaterialCapture.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/GlIncludes.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GpuMeshSlotAllocator.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Mesh/IUChunkCull.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/PackedQuadGeometry.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Pipeline/GlVertexBufferScope.h"
#include "Render/Pipeline/GreedyDrawCategory.h"
#include "Render/Pipeline/GreedyTransparentPipeline.h"
#include "Render/Pipeline/GreedyTransparentSort.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Diagnostics/ScopedPhase.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Physics/LiquidDebugTrace.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/View/DistanceFog.h"
#include "World/View/ViewRayMath.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

namespace
{
// PERF holes: the fluid surface map reference for the probe diagnostics.
// Set once per frame by the engine before the probe capture walks.
const UFluidSurfaceMap *g_probe_fluid_map = nullptr;

constexpr int kPackedNearHoriz = 4;

bool FluidRenderDiagnosticWindowContains(const glm::vec3 &camera_position);

bool DebugTransparentFragmentMarkerEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_DEBUG_MARK_TRANSPARENT_FRAGMENTS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

constexpr int kPixelProbeGridColumns = 20;
constexpr int kPixelProbeDefaultRows = 4;
constexpr int kPixelProbeDenseRows = 8;
constexpr int kScreenRayAlignedPixelRows = 5;
constexpr size_t kPixelProbeSampleCount =
    static_cast<size_t>(kPixelProbeGridColumns * kPixelProbeDenseRows);
constexpr float kOpaqueVertexLightMatchDistance = 0.25f;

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
                      bool screen_ray_aligned_rows = false)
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

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
struct QhdFragments
{
  std::array<GLuint,168 + 160*64*18> words{};
  GLint ownerLocation{-1}, alphaBits{};
  bool tagEnabled{}, dual{};
  std::array<GLint,4> factors{};
  nlohmann::json eligibility;
  std::array<GLubyte,160> tags{};
  std::array<float,160> depths{};
  GLint batchLocation{-1}, winding{}, cullMode{}, provoking{}, depthFunc{};
  bool culling{};
  GLint versionMajor{}, versionMinor{}, slots{}, depthBits{}, depthType{};
  GLuint program{};
};
#endif

struct OpaquePixelProbeCapture
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  std::unique_ptr<QhdFragments> fragments;
#endif
  bool light_cap_reached{false};
  bool active{false};
  uint64_t probe_id{0};
  uint64_t visual_hole_event_frame_epoch{0};
  int rows{0};
  bool screen_ray_aligned_rows{false};
  uint8_t trigger_flags{0};
  std::array<uint32_t, kPixelProbeSampleCount> rgba{};
  std::array<float, kPixelProbeSampleCount> depth{};
};

struct ProbeSectionGrid
{
  OpaquePixelProbeCapture *probe{};
  std::array<CameraSpaceRay, kPixelProbeSampleCount> rays;
  size_t count{0};
  bool Includes(glm::vec3 origin) const
  {
    for (size_t i = 0; i < count; ++i)
    {
      const auto &r = rays[i];
      if (PixelRayIntersectsSection(r.origin, r.direction,
                                    r.near_distance + r.segment_distance, origin))
        return true;
    }
    return false;
  }
};

thread_local const ProbeSectionGrid *activeProbeGrid = nullptr;

struct ProbeGridScope
{
  const ProbeSectionGrid *previous{activeProbeGrid};
  std::unique_ptr<ProbeSectionGrid> grid;
  ProbeGridScope(bool capture, const UCamera &camera, OpaquePixelProbeCapture &probe)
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
  ~ProbeGridScope() { activeProbeGrid = previous; }
};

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
                                 const GLubyte *final_rgba = nullptr, int final_stencil = -1)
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
// This is an unordered candidate set. A shader invocation may still fail depth.
struct FragmentScope
{
  OpaquePixelProbeCapture &probe;
  GLuint buffer{};
  GLint generic{}, indexed{}, location{-1};
  GLint64 start{}, size{};
  FragmentScope(OpaquePixelProbeCapture &p, GLuint program) : probe(p)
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
  ~FragmentScope()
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
};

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

struct GreedyVertexLightMatch
{
  int64_t primitive{-1};
  std::array<uint32_t,3> indices{};
  std::array<std::array<float,3>,3> points{};
  bool valid{false};
  float distance{std::numeric_limits<float>::infinity()};
  glm::vec3 surface{0.0f};
  float sky{0.0f};
  float block{0.0f};
  float preview{0.0f};
  float wetness{0.0f};
  int face_index{-1};
  BlockId block_id{BLOCK_AIR};
  std::shared_ptr<const BoundSectionLightCapture> bound_light;
};


struct ClosestTrianglePoint
{
  glm::vec3 point{0.0f};
  glm::vec3 barycentric{0.0f};
};

struct RayTriangleHit
{
  float distance{std::numeric_limits<float>::infinity()};
  glm::vec3 barycentric{0.0f};
};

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

bool PixelProbeGpuRangeWitnessEnabled()
{
  static const bool enabled = []()
  {
    const char *value =
        std::getenv("CUBA_VISUAL_BLACK_TRACE_GPU_RANGE_WITNESS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool PixelProbeGpuDrawStateWindowContains(const glm::vec3 &camera_position)
{
  if (!PixelProbeGpuRangeWitnessEnabled())
  {
    return false;
  }
  static const float min_x =
      ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MIN_X",
                             -std::numeric_limits<float>::infinity());
  static const float max_x =
      ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MAX_X",
                             std::numeric_limits<float>::infinity());
  return std::isfinite(min_x) && std::isfinite(max_x) && min_x <= max_x &&
         camera_position.x >= min_x && camera_position.x <= max_x;
}


using GpuOpaqueDrawStateWitness=detail::GpuOpaqueDrawStateWitness;

void CopyGpuOpaqueDrawStateWitness(const GpuOpaqueDrawStateWitness &witness,
                                   VisualBlackTraceRecord &record);

bool IsM483DrawStateTarget(const GreedyGpuBatch &batch, size_t command_slot,
                           const glm::vec3 &camera_position)
{
  if (!PixelProbeGpuRangeWitnessEnabled() || batch.chunkCoord.x != -169 ||
      batch.chunkCoord.y != 3 || batch.chunkCoord.z != 4 ||
      static_cast<int32_t>(batch.blockId) != 573 || batch.batchIndex != 3 ||
      command_slot != 281u)
  {
    return false;
  }
  const glm::vec3 delta =
      camera_position - glm::vec3(-2693.6f, 70.0f, 55.9646f);
  return glm::dot(delta, delta) <= 64.0f;
}

void CaptureGpuOpaqueDrawState(const GreedyGpuPassCache &pass,
                               size_t batch_index, uint8_t path,
                               const glm::mat4 &expected_mvp)
{
  if (batch_index >= pass.batches.size())
  {
    return;
  }
  GpuOpaqueDrawStateWitness witness{};
  const GreedyGpuBatch &batch = pass.batches[batch_index];
  witness.valid = true;
  witness.path = path;
  witness.chunk_coord = batch.chunkCoord;
  witness.block_id = static_cast<int32_t>(batch.blockId);
  witness.batch_index = batch.batchIndex;
  witness.command_slot = static_cast<uint32_t>(batch_index);
  witness.indirect_buffer = pass.IndirectCmdsBuffer;

  GLboolean enabled = GL_FALSE;
  glGetBooleanv(GL_DEPTH_TEST, &enabled);
  witness.depth_test = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &enabled);
  witness.depth_write = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_CULL_FACE, &enabled);
  witness.cull = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_SCISSOR_TEST, &enabled);
  witness.scissor = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_STENCIL_TEST, &enabled);
  witness.stencil = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_RASTERIZER_DISCARD, &enabled);
  witness.rasterizer_discard = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_POLYGON_OFFSET_FILL, &enabled);
  witness.polygon_offset = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_BLEND, &enabled);
  witness.blend = enabled == GL_TRUE ? 1u : 0u;

  GLboolean color_mask[4] = {GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE};
  glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
  witness.color_mask = (color_mask[0] == GL_TRUE ? 1u : 0u) |
                       (color_mask[1] == GL_TRUE ? 2u : 0u) |
                       (color_mask[2] == GL_TRUE ? 4u : 0u) |
                       (color_mask[3] == GL_TRUE ? 8u : 0u);

  GLint value = 0;
  glGetIntegerv(GL_DEPTH_FUNC, &value);
  witness.depth_func = value;
  glGetIntegerv(GL_CULL_FACE_MODE, &value);
  witness.cull_mode = value;
  glGetIntegerv(GL_FRONT_FACE, &value);
  witness.front_face = value;
  glGetIntegerv(GL_VIEWPORT, witness.viewport.data());
  glGetIntegerv(GL_SCISSOR_BOX, witness.scissor_box.data());
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &witness.framebuffer);
  glGetIntegerv(GL_CURRENT_PROGRAM, &witness.program);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &witness.vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &witness.array_buffer);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &witness.element_buffer);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &witness.texture_2d);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &witness.active_texture);
  glGetIntegerv(GL_STENCIL_FUNC, &witness.stencil_func);
  glGetIntegerv(GL_STENCIL_REF, &witness.stencil_ref);
  glGetIntegerv(GL_STENCIL_VALUE_MASK, &witness.stencil_value_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK, &witness.stencil_write_mask);
  GLdouble depth_range[2] = {0.0, 1.0};
  glGetDoublev(GL_DEPTH_RANGE, depth_range);
  witness.depth_range_near = static_cast<float>(depth_range[0]);
  witness.depth_range_far = static_cast<float>(depth_range[1]);
  glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &witness.polygon_offset_factor);
  glGetFloatv(GL_POLYGON_OFFSET_UNITS, &witness.polygon_offset_units);
  const GLint mvp_location =
      glGetUniformLocation(static_cast<GLuint>(witness.program), "mvp_matrix");
  if (mvp_location >= 0)
  {
    GLfloat actual_mvp[16]{};
    glGetUniformfv(static_cast<GLuint>(witness.program), mvp_location,
                   actual_mvp);
    const GLfloat *expected = glm::value_ptr(expected_mvp);
    float max_delta = 0.0f;
    for (size_t index = 0; index < 16u; ++index)
    {
      max_delta =
          std::max(max_delta, std::abs(actual_mvp[index] - expected[index]));
    }
    witness.mvp_matrix_valid = 1u;
    witness.mvp_matrix_max_delta = max_delta;
  }
  const auto get_uniform_int = [&](const char *name, int32_t &value)
  {
    const GLint location =
        glGetUniformLocation(static_cast<GLuint>(witness.program), name);
    if (location >= 0)
    {
      glGetUniformiv(static_cast<GLuint>(witness.program), location, &value);
    }
  };
  int32_t alpha_cutout_uniform = 0;
  get_uniform_int("uAlphaCutout", alpha_cutout_uniform);
  witness.alpha_cutout = alpha_cutout_uniform != 0 ? 1u : 0u;
  const GLint opaque_depth_guard_location = glGetUniformLocation(
      static_cast<GLuint>(witness.program), "uOpaqueDepthGuard");
  if (opaque_depth_guard_location >= 0)
  {
    GLfloat opaque_depth_guard_uniform = 0.0f;
    glGetUniformfv(static_cast<GLuint>(witness.program),
                   opaque_depth_guard_location, &opaque_depth_guard_uniform);
    witness.opaque_depth_guard = opaque_depth_guard_uniform > 0.5f ? 1u : 0u;
  }
  get_uniform_int("uGreedyShaderMode", witness.greedy_mode);
  get_uniform_int("uAnimFrame", witness.anim_frame);
  get_uniform_int("uAnimFrameCount", witness.anim_frame_count);

  if (path == 1u || path == 2u)
  {
    witness.vertex_layout_checked = 1u;
    witness.vertex_layout_match = 1u;
    constexpr std::array<GLint, 7> expected_sizes = {3, 1, 2, 1, 1, 1, 1};
    constexpr std::array<size_t, 7> expected_offsets = {
        0u,
        offsetof(GreedyMeshVertex, faceIndex),
        offsetof(GreedyMeshVertex, u),
        offsetof(GreedyMeshVertex, skyLight),
        offsetof(GreedyMeshVertex, blockLight),
        offsetof(GreedyMeshVertex, wetness),
        offsetof(GreedyMeshVertex, lightPreview)};
    const GLint expected_stride = static_cast<GLint>(sizeof(GreedyMeshVertex));
    const GLint expected_buffer = static_cast<GLint>(pass.poolVbo);
    for (GLuint location = 0; location < expected_sizes.size(); ++location)
    {
      GLint enabled_attrib = 0;
      GLint size = 0;
      GLint type = 0;
      GLint normalized = 0;
      GLint stride = 0;
      GLint buffer = 0;
      GLint integer = 0;
      GLint divisor = 0;
      void *pointer = nullptr;
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_ENABLED,
                          &enabled_attrib);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,
                          &normalized);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,
                          &buffer);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
      glGetVertexAttribPointerv(location, GL_VERTEX_ATTRIB_ARRAY_POINTER,
                                &pointer);
      const std::uintptr_t actual_offset =
          reinterpret_cast<std::uintptr_t>(pointer);
      const bool matches =
          enabled_attrib == GL_TRUE && size == expected_sizes[location] &&
          type == GL_FLOAT && normalized == GL_FALSE &&
          stride == expected_stride && buffer == expected_buffer &&
          integer == GL_FALSE && divisor == 0 &&
          actual_offset == expected_offsets[location];
      if (!matches)
      {
        witness.vertex_layout_match = 0u;
        break;
      }
    }
  }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (witness.texture_2d != 0 && witness.active_texture == GL_TEXTURE0)
  {
    GLint texture_width = 0;
    GLint texture_height = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH,
                             &texture_width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT,
                             &texture_height);
    const uint64_t texel_count = texture_width > 0 && texture_height > 0
                                     ? static_cast<uint64_t>(texture_width) *
                                           static_cast<uint64_t>(texture_height)
                                     : 0u;
    if (texel_count > 0u && texel_count <= 4u * 1024u * 1024u)
    {
      std::vector<GLubyte> texture_rgba(static_cast<size_t>(texel_count) * 4u);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                    texture_rgba.data());
      uint8_t min_alpha = 255u;
      uint8_t max_alpha = 0u;
      for (size_t offset = 3u; offset < texture_rgba.size(); offset += 4u)
      {
        min_alpha = std::min(min_alpha, texture_rgba[offset]);
        max_alpha = std::max(max_alpha, texture_rgba[offset]);
      }
      witness.texture_alpha_valid = 1u;
      witness.texture_alpha_min = min_alpha;
      witness.texture_alpha_max = max_alpha;
    }
  }
#endif
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  GLint polygon_mode[2] = {0, 0};
  glGetIntegerv(GL_POLYGON_MODE, polygon_mode);
  witness.polygon_mode_front = polygon_mode[0];
  witness.polygon_mode_back = polygon_mode[1];
#endif
  detail::CallingRenderThreadState().GpuCurrent = witness;
}

void AppendGpuOpaqueDrawStateRangeWitness(
    const GpuOpaqueDrawStateWitness &state, const GreedyGpuPassCache &pass,
    size_t begin, size_t end, uint64_t frame_epoch, uint8_t path,
    bool submitted)
{
  if (!state.valid || begin >= end || end > pass.batches.size())
  {
    return;
  }
  for (size_t index = begin; index < end; ++index)
  {
    const GreedyGpuBatch &batch = pass.batches[index];
    if (batch.blockId != static_cast<BlockId>(573) || batch.indexCountGl <= 0 ||
        batch.drawInstanceCount == 0 ||
        detail::CallingRenderThreadState().GpuFrames.size() >= 8192u)
    {
      continue;
    }
    GpuOpaqueDrawStateWitness witness = state;
    witness.submitted = submitted;
    witness.frame_epoch = frame_epoch;
    witness.path = path;
    witness.chunk_coord = batch.chunkCoord;
    witness.block_id = static_cast<int32_t>(batch.blockId);
    witness.batch_index = batch.batchIndex;
    witness.command_slot = static_cast<uint32_t>(index);
    detail::CallingRenderThreadState().GpuFrames.push_back(witness);
  }
}

void CopyMatchingGpuOpaqueDrawStateWitness(uint64_t frame_epoch,
                                           const glm::ivec3 &chunk_coord,
                                           BlockId block_id,
                                           uint16_t batch_index,
                                           VisualBlackTraceRecord &record)
{
  const auto it = std::find_if(detail::CallingRenderThreadState().GpuFrames.begin(),
                               detail::CallingRenderThreadState().GpuFrames.end(),
                               [&](const GpuOpaqueDrawStateWitness &witness)
                               {
                                 return witness.frame_epoch == frame_epoch &&
                                        witness.chunk_coord == chunk_coord &&
                                        witness.block_id ==
                                            static_cast<int32_t>(block_id) &&
                                        witness.batch_index == batch_index;
                               });
  if (it == detail::CallingRenderThreadState().GpuFrames.end())
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
  CopyGpuOpaqueDrawStateWitness(*it, record);
}

void CopyGpuOpaqueDrawStateWitness(const GpuOpaqueDrawStateWitness &witness,
                                   VisualBlackTraceRecord &record)
{
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid =
      witness.valid ? 1u : 0u;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted =
      witness.submitted ? 1u : 0u;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = witness.path;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test =
      witness.depth_test;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write =
      witness.depth_write;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = witness.cull;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = witness.scissor;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = witness.stencil;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard =
      witness.rasterizer_discard;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset =
      witness.polygon_offset;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = witness.blend;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask =
      witness.color_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func =
      witness.depth_func;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode =
      witness.cull_mode;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face =
      witness.front_face;
  std::copy(witness.viewport.begin(), witness.viewport.end(),
            record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport);
  std::copy(witness.scissor_box.begin(), witness.scissor_box.end(),
            record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box);
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer =
      witness.framebuffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = witness.program;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = witness.vao;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer =
      witness.array_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer =
      witness.element_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d =
      witness.texture_2d;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked =
      witness.vertex_layout_checked;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match =
      witness.vertex_layout_match;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid =
      witness.mvp_matrix_valid;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid =
      witness.texture_alpha_valid;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min =
      witness.texture_alpha_min;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max =
      witness.texture_alpha_max;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout =
      witness.alpha_cutout;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard =
      witness.opaque_depth_guard;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode =
      witness.greedy_mode;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame =
      witness.anim_frame;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count =
      witness.anim_frame_count;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture =
      witness.active_texture;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta =
      witness.mvp_matrix_max_delta;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func =
      witness.stencil_func;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref =
      witness.stencil_ref;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask =
      witness.stencil_value_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask =
      witness.stencil_write_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front =
      witness.polygon_mode_front;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back =
      witness.polygon_mode_back;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer =
      witness.indirect_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near =
      witness.depth_range_near;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far =
      witness.depth_range_far;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor =
      witness.polygon_offset_factor;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units =
      witness.polygon_offset_units;
}

void CaptureGpuRangeWitness(const GreedyGpuPassCache &pass,
                            const glm::ivec3 &chunk_coord, BlockId block_id,
                            uint16_t batch_index, const GreedyMeshBatch &source,
                            size_t triangle_index_offset,
                            const std::array<uint32_t, 3> &source_indices,
                            VisualBlackTraceRecord &record)
{
  record.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted = 1;
  record.renderer_pixel_voxel_mesh_ray_gpu_batch_index = batch_index;
  record.renderer_pixel_voxel_mesh_ray_gpu_compact_active =
      pass.GpuCompactActive ? 1u : 0u;
  if (triangle_index_offset > std::numeric_limits<uint32_t>::max())
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset =
      static_cast<uint32_t>(triangle_index_offset);
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index0 = source_indices[0];
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index1 = source_indices[1];
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index2 = source_indices[2];

  const std::array<uint32_t, 3> expected_m483_indices = {56u, 59u, 58u};
  const bool exact_m483_gap =
      chunk_coord == glm::ivec3(-169, 3, 4) &&
      static_cast<int32_t>(block_id) == 573 && batch_index == 3 &&
      triangle_index_offset == 84u && source_indices == expected_m483_indices &&
      record.renderer_pixel_voxel_hit_x == -2701 &&
      record.renderer_pixel_voxel_hit_y == 52 &&
      record.renderer_pixel_voxel_hit_z == 75;

  const GpuOpaqueDrawStateWitness &draw_state = detail::CallingRenderThreadState().GpuCurrent;
  if (exact_m483_gap && draw_state.valid &&
      draw_state.chunk_coord == chunk_coord &&
      draw_state.block_id == static_cast<int32_t>(block_id) &&
      draw_state.batch_index == batch_index && draw_state.command_slot == 281u)
  {
    record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
    CopyGpuOpaqueDrawStateWitness(draw_state, record);
  }

  size_t command_slot = pass.batches.size();
  const GreedyGpuBatch *gpu_batch = nullptr;
  for (size_t index = 0; index < pass.batches.size(); ++index)
  {
    const GreedyGpuBatch &candidate = pass.batches[index];
    if (candidate.chunkCoord == chunk_coord &&
        candidate.batchIndex == batch_index && candidate.blockId == block_id)
    {
      command_slot = index;
      gpu_batch = &candidate;
      break;
    }
  }
  if (!gpu_batch)
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_batch_found = 1;
  record.renderer_pixel_voxel_mesh_ray_gpu_command_slot =
      static_cast<uint32_t>(command_slot);
  record.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset =
      static_cast<uint64_t>(gpu_batch->vboByteOffset);
  record.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset =
      static_cast<uint64_t>(gpu_batch->eboByteOffset);

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)source;
  (void)source_indices;
  (void)pass;
  return;
#else
  if (!gpu_batch->pooled || pass.poolVbo == 0 || pass.poolEbo == 0)
  {
    return;
  }

  GLint previous_copy_read_buffer = 0;
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous_copy_read_buffer);
  const auto buffer_contains =
      [](GLuint buffer, uint64_t offset, size_t byte_count)
  {
    GLint64 size_bytes = 0;
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size_bytes);
    return size_bytes >= 0 && offset <= static_cast<uint64_t>(size_bytes) &&
           byte_count <= static_cast<uint64_t>(size_bytes) - offset;
  };

  const uint64_t ebo_triangle_offset =
      static_cast<uint64_t>(gpu_batch->eboByteOffset) +
      static_cast<uint64_t>(triangle_index_offset) * sizeof(uint32_t);
  std::array<uint32_t, 3> gpu_indices{};
  if (buffer_contains(pass.poolEbo, ebo_triangle_offset, sizeof(gpu_indices)))
  {
    glGetBufferSubData(
        GL_COPY_READ_BUFFER, static_cast<GLintptr>(ebo_triangle_offset),
        static_cast<GLsizeiptr>(sizeof(gpu_indices)), gpu_indices.data());
    record.renderer_pixel_voxel_mesh_ray_gpu_indices_readable = 1;
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index0 = gpu_indices[0];
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index1 = gpu_indices[1];
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index2 = gpu_indices[2];
    record.renderer_pixel_voxel_mesh_ray_gpu_indices_match =
        gpu_indices == source_indices ? 1u : 0u;
  }

  bool vertex_ranges_readable = true;
  bool vertices_match = true;
  float max_position_delta = 0.0f;
  for (size_t vertex = 0; vertex < source_indices.size(); ++vertex)
  {
    const uint32_t source_index = source_indices[vertex];
    if (source_index >= source.vertices.size())
    {
      vertex_ranges_readable = false;
      vertices_match = false;
      break;
    }
    const uint64_t vbo_vertex_offset =
        static_cast<uint64_t>(gpu_batch->vboByteOffset) +
        static_cast<uint64_t>(source_index) * sizeof(GreedyMeshVertex);
    GreedyMeshVertex gpu_vertex{};
    if (!buffer_contains(pass.poolVbo, vbo_vertex_offset,
                         sizeof(GreedyMeshVertex)))
    {
      vertex_ranges_readable = false;
      vertices_match = false;
      break;
    }
    glGetBufferSubData(
        GL_COPY_READ_BUFFER, static_cast<GLintptr>(vbo_vertex_offset),
        static_cast<GLsizeiptr>(sizeof(GreedyMeshVertex)), &gpu_vertex);
    const GreedyMeshVertex &source_vertex = source.vertices[source_index];
    max_position_delta = std::max(
        max_position_delta,
        std::max(std::abs(gpu_vertex.px - source_vertex.px),
                 std::max(std::abs(gpu_vertex.py - source_vertex.py),
                          std::abs(gpu_vertex.pz - source_vertex.pz))));
    vertices_match =
        vertices_match &&
        std::memcmp(&gpu_vertex, &source_vertex, sizeof(GreedyMeshVertex)) == 0;
  }
  if (vertex_ranges_readable)
  {
    record.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable = 1;
    record.renderer_pixel_voxel_mesh_ray_gpu_vertices_match =
        vertices_match ? 1u : 0u;
    record.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta =
        max_position_delta;
  }

  if (pass.GpuCompactActive && pass.IndirectCmdsBuffer != 0 &&
      command_slot <= std::numeric_limits<uint32_t>::max())
  {
    const uint64_t command_offset = static_cast<uint64_t>(command_slot) *
                                    sizeof(DrawElementsIndirectCommand);
    DrawElementsIndirectCommand gpu_command{};
    if (buffer_contains(pass.IndirectCmdsBuffer, command_offset,
                        sizeof(gpu_command)))
    {
      glGetBufferSubData(
          GL_COPY_READ_BUFFER, static_cast<GLintptr>(command_offset),
          static_cast<GLsizeiptr>(sizeof(gpu_command)), &gpu_command);
      record.renderer_pixel_voxel_mesh_ray_gpu_command_readable = 1;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_count =
          gpu_command.count;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_instances =
          gpu_command.instanceCount;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_first_index =
          gpu_command.firstIndex;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex =
          gpu_command.baseVertex;
      const bool command_matches =
          gpu_command.count ==
              static_cast<uint32_t>(std::max(0, gpu_batch->indexCountGl)) &&
          gpu_command.instanceCount == gpu_batch->drawInstanceCount &&
          gpu_command.firstIndex ==
              gpu_batch->eboByteOffset / sizeof(uint32_t) &&
          gpu_command.baseVertex ==
              static_cast<int32_t>(gpu_batch->vboByteOffset /
                                   sizeof(GreedyMeshVertex)) &&
          gpu_command.baseInstance ==
              (pass.IndirectUsesLightRows ? command_slot : 0);
      record.renderer_pixel_voxel_mesh_ray_gpu_command_match =
          command_matches ? 1u : 0u;
    }
  }
  glBindBuffer(GL_COPY_READ_BUFFER,
               static_cast<GLuint>(previous_copy_read_buffer));
#endif
}

struct CurrentFaceLightSample
{
  bool valid{false};
  uint8_t packed{0};
  /// 0=face air, 1=horizontal fallback, 2=solid fallback.
  uint8_t source{2};
};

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
                           "uAnimFrame", "uAnimFrameCount", "uMaterialSeed", "uOpaqueDepthMap"})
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
                                       int required_face_index = -1)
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

float EnvironmentSkyLightScale(const UWorld::EnvironmentState &env)
{
  return SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                                  env.PrecipitationIntensity);
}

/// Per-chunk eased exit from the provisional light preview. The preview shows
/// dark/unsettled meshes at an ambient floor; snapping from that floor to the
/// real baked light read as a brightness blink on whole groups of blocks. The
/// returned fade is 1 right after the chunk leaves preview and eases to 0.
struct LightPreviewUniforms
{
  float override_value{0.0f};
  float fade{0.0f};
};

long long gLightPreviewRawToggles = 0;
long long gLightPreviewShownToggles = 0;

LightPreviewUniforms ComputeLightPreviewUniforms(const UWorld *world,
                                                 glm::ivec3 coord)
{
  using State=detail::LightPreviewState;
  auto &states=detail::CallingRenderThreadState().PreviewStates();
  auto &last_epoch=detail::CallingRenderThreadState().PreviewEpoch;
  LightPreviewUniforms out;
  if (!world)
  {
    return out;
  }
  static const auto t0 = std::chrono::steady_clock::now();
  const double now =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
          .count();
  const bool raw = world->ShouldDrawProvisionalLightPreview(coord);
  const auto found = states.find(coord);
  if (!raw && found == states.end())
  {
    return out; // never previewed: nothing to ease
  }
  if (states.size() > 8192)
  {
    states.clear();
  }
  const bool first_sight = states.find(coord) == states.end();
  State &state = states[coord];
  if (first_sight)
  {
    state.shown = raw;
    state.raw = raw;
    state.last_change = now;
  }
  // The preview policy follows repair ownership, which flips on and off while
  // light/mesh work is scheduled around a chunk. Showing every flip makes the
  // dark faces of the chunk (the only ones the preview changes) blink between
  // their real level and the ambient floor. Debounce: a change must persist
  // before it is applied and may not follow the previous change too quickly.
  // A chunk that was never drawn before takes the raw value immediately.
  if (raw != state.raw)
  {
    ++gLightPreviewRawToggles;
    state.raw = raw;
  }
  if (raw == state.shown)
  {
    state.pending_since = -1.0;
  }
  else
  {
    if (state.pending_since < 0.0)
    {
      state.pending_since = now;
    }
    constexpr double kPersistSeconds = 0.5;
    constexpr double kMinDwellSeconds = 0.75;
    if (now - state.pending_since >= kPersistSeconds &&
        now - state.last_change >= kMinDwellSeconds)
    {
      state.shown = raw;
      state.last_change = now;
      state.pending_since = -1.0;
      ++gLightPreviewShownToggles;
      state.fade_start = raw ? -1.0 : now;
    }
  }
  const bool preview = state.shown;
  out.override_value = preview ? 1.0f : 0.0f;
  constexpr double kFadeSeconds = 0.6;
  if (!preview && state.fade_start >= 0.0)
  {
    const double t = (now - state.fade_start) / kFadeSeconds;
    out.fade = t >= 1.0 ? 0.0f : static_cast<float>(1.0 - t);
  }
  static const bool no_fade = std::getenv("CUBA_NO_PREVIEW_FADE") != nullptr;
  if (no_fade)
  {
    out.fade = 0.0f;
  }
  (void)last_epoch;
  return out;
}

void SetLightPreviewUniforms(const std::shared_ptr<UShaderProgram> &shader,
                             const UWorld *world, glm::ivec3 coord)
{
  const LightPreviewUniforms u = ComputeLightPreviewUniforms(world, coord);
  shader->SetFloat("uLightPreviewOverride", u.override_value);
  shader->SetFloat("uLightPreviewFade", u.fade);
}

void ApplyGreedyEnvironmentUniformsToShader(
    const std::shared_ptr<UShaderProgram> &shader,
    const UWorld::EnvironmentState *env,
    const UWorld::LightingSettings *lighting)
{
  static constexpr const char *kNames[9] = {
      "uEnvFogMultiplier",  "uEnvMinAmbient",      "uEnvDayFactor",
      "uEnvNightFactor",    "uEnvSkyLightScale",   "uEnvLightDebug",
      "uEnvLightDebugMode", "uEnvPrecipIntensity", "uEnvWetness"};
  float values[9];
  if (env && lighting)
  {
    values[0] = env->WeatherFogMultiplier;
    values[1] = lighting->MinAmbient;
    values[2] = env->DayNightFactor;
    values[3] = env->MoonNightFactor;
    values[4] = EnvironmentSkyLightScale(*env);
    values[5] = lighting->DebugEnabled ? 1.0f : 0.0f;
    values[6] = static_cast<float>(lighting->DebugMode);
    values[7] = std::clamp(env->PrecipitationIntensity, 0.0f, 1.0f);
    values[8] = std::clamp(env->SurfaceWetness, 0.0f, 1.0f);
  }
  else
  {
    const float defaults[9] = {1.0f, 0.12f, 1.0f, 0.0f, 1.0f,
                               0.0f, 0.0f,  0.0f, 0.0f};
    std::copy(defaults, defaults + 9, values);
  }
  // This runs once per drawn chunk, but only the weather values vary between
  // chunks (and often not at all). Every SetFloat builds a std::string and
  // hashes it (profile: ~8% of the main thread), so only upload values that
  // changed since this program last received them. These uniforms are written
  // nowhere else.
  struct Cached
  {
    GLuint program{0};
    const UShaderProgram *owner{nullptr};
    bool valid[9]{};
    float value[9]{};
  };
  static Cached cache[8];
  const GLuint program = shader->GetProgramID();
  Cached *slot = nullptr;
  for (Cached &entry : cache)
  {
    if (entry.owner == shader.get() && entry.program == program)
    {
      slot = &entry;
      break;
    }
  }
  if (!slot)
  {
    static size_t next_slot = 0;
    slot = &cache[next_slot++ % 8];
    *slot = Cached{};
    slot->owner = shader.get();
    slot->program = program;
  }
  for (int i = 0; i < 9; ++i)
  {
    if (!slot->valid[i] || slot->value[i] != values[i])
    {
      shader->SetFloat(kNames[i], values[i]);
      slot->valid[i] = true;
      slot->value[i] = values[i];
    }
  }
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

void CaptureTransparentPixelProbe(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UFluidSurfaceMap &fluid_map, const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    const GreedyGpuPassCache &mdi_opaque_pass,
    const GreedyGpuPassCache &mdi_cutout_pass,
    const GreedyGpuPassCache &mdi_transparent_pass,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const glm::vec3 &camera_position,
    uint64_t frame_epoch, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace)
{
  CaptureRgbReferenceMaterials(world, textures, frame_epoch);
  const bool marker_mode =
      DebugTransparentFragmentMarkerEnabled(camera_position);

  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const int width = viewport[2];
  const int height = viewport[3];
  if (width <= 0 || height <= 0)
  {
    return;
  }
  const int rows =
      opaque_capture.rows > 0 ? opaque_capture.rows : PixelProbeRows();
  const bool screen_ray_aligned_rows = opaque_capture.screen_ray_aligned_rows;

  // Match the opaque-depth probe's active scanlines across the view.
  std::vector<GLubyte> pixels(static_cast<size_t>(width) * rows * 4u);
  std::vector<GLubyte> stencil_values(static_cast<size_t>(width) * rows, 255u);
  for (int row = 0; row < rows; ++row)
  {
    const int local_y =
        PixelProbeSampleY(row, height, rows, screen_ray_aligned_rows);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 pixels.data() + static_cast<size_t>(row) * width * 4u);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1, GL_STENCIL_INDEX,
                 GL_UNSIGNED_BYTE,
                 stencil_values.data() + static_cast<size_t>(row) * width);
  }
  if (auto *paint = full_transparent_field::Active; paint && !paint->Logged &&
      rows == 1 && PixelProbeColumns() == 1 && paint->ProbeId == opaque_capture.probe_id &&
      paint->Viewport == glm::ivec4(viewport[0],viewport[1],width,height))
  {
    const int center = PixelProbeSampleX(0, width);
    FinishFullTransparentField(world, *paint, opaque_capture, pixels.data()+4*center,
                               stencil_values[center]);
  }
  ScreenRayTransform ray_transform{};
  if (!BuildScreenRayTransform(view, projection, ray_transform))
  {
    return;
  }
  // An isolated cave can have a local water surface below the ocean.
  // Only steer the diagnostic ray. Do not substitute a nominal height
  // when the requested liquid interval is absent.
  static const float probe_layer = ReadPixelProbeEnvFloat(
      "CUBA_VISUAL_BLACK_TRACE_WATER_LAYER", std::numeric_limits<float>::quiet_NaN());
  float probe_plane_y = static_cast<float>(world.GetProceduralSettings().SeaLevel) + 0.5f;
  if (std::isfinite(probe_layer))
  {
    probe_plane_y = std::numeric_limits<float>::quiet_NaN();
    const auto &profile = world.GetBlockWorld().GetVerticalProfile();
    if (probe_layer >= profile.MinY && probe_layer <= profile.MaxY)
    {
      const auto column = world.FindFluidColumnSurface(
          glm::vec3(camera_position.x, probe_layer, camera_position.z));
      if (column.valid)
        probe_plane_y = column.surfaceY;
    }
  }
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const auto &voxel_chunks = world.GetBlockWorld().GetChunkManager();
  // This is an opt-in forensic probe. Limit GPU payload readbacks to three
  // unique ray-mapped fluid chunks per capture; selection is based on CPU fluid
  // surface geometry, not framebuffer color. The explicit checked bit is
  // required because zero MDI fields on an unselected row mean "not sampled",
  // not "no command".
  std::unordered_set<glm::ivec3, IVec3Hash> payload_checked_chunks;
  payload_checked_chunks.reserve(12);
  std::unordered_set<glm::ivec3, IVec3Hash> opaque_ref_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> transparent_ref_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> packed_opaque_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> packed_transparent_chunks;
  opaque_ref_chunks.reserve(opaque_refs.size());
  transparent_ref_chunks.reserve(transparent_refs.size());
  for (const GreedyBatchRef &ref : opaque_refs)
  {
    opaque_ref_chunks.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : transparent_refs)
  {
    transparent_ref_chunks.insert(ref.chunkCoord);
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedOpaqueRefs())
  {
    packed_opaque_chunks.insert(ref.chunkCoord);
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedTransparentRefs())
  {
    packed_transparent_chunks.insert(ref.chunkCoord);
  }

  struct PackedLightPayload
  {
    struct Quad
    {
      PackedQuad value;
      BlockId material;
      std::shared_ptr<const BoundSectionLightCapture> bound_light;
    };
    std::vector<Quad> quads;
    bool readable{false};
  };
  std::unordered_map<glm::ivec3, PackedLightPayload, IVec3Hash>
      packed_light_payloads;
  constexpr size_t kMaxPackedLightReadbackChunks = 16;
  const auto packed_light_payload =
      [&](glm::ivec3 coord) -> const PackedLightPayload *
  {
    if (const auto found = packed_light_payloads.find(coord);
        found != packed_light_payloads.end())
      return &found->second;
    if (packed_light_payloads.size() >= kMaxPackedLightReadbackChunks)
      return nullptr;
    auto &out = packed_light_payloads[coord];
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    const auto *pipeline = cache.GetGpuMeshPipeline();
    const auto *slot =
        pipeline ? pipeline->GetAllocator().GetSlot(coord) : nullptr;
    const auto trace =
        std::find_if(packed_draw_trace.begin(), packed_draw_trace.end(),
                     [&](const auto &t) { return t.coord == coord; });
    if (!slot || trace == packed_draw_trace.end() || !trace->slice_ready ||
        trace->drawn_ranges.empty() ||
        slot->QuadCount > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
      return &out;
    GLint previous = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
    bool valid = true;
    size_t total = 0;
    for (const auto &range : trace->drawn_ranges)
    {
      const uint64_t slot_end =
          static_cast<uint64_t>(slot->OffsetQuads) + slot->QuadCount;
      if (!range.quad_buffer || range.slot_generation != slot->generation ||
          range.first_quad < slot->OffsetQuads || range.first_quad > slot_end ||
          range.quad_count > slot_end - range.first_quad ||
          total + range.quad_count > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
      {
        valid = false;
        break;
      }
      glBindBuffer(GL_COPY_READ_BUFFER, range.quad_buffer);
      GLint64 bytes = 0;
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &bytes);
      const uint64_t offset = range.first_quad * sizeof(PackedQuad);
      const uint64_t count =
          static_cast<uint64_t>(range.quad_count) * sizeof(PackedQuad);
      if (bytes < 0 || offset > static_cast<uint64_t>(bytes) ||
          count > static_cast<uint64_t>(bytes) - offset)
      {
        valid = false;
        break;
      }
      std::vector<PackedQuad> data(range.quad_count);
      glGetBufferSubData(GL_COPY_READ_BUFFER, static_cast<GLintptr>(offset),
                         static_cast<GLsizeiptr>(count), data.data());
      for (const auto &q : data)
        out.quads.push_back(
            {q, static_cast<BlockId>(range.material_id), range.bound_light});
      total += range.quad_count;
    }
    glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previous));
    out.readable = valid && total > 0;
    if (!out.readable)
      out.quads.clear();
#else
    (void)coord;
#endif
    return &out;
  };

  struct PackedSurfaceSource
  {
    GreedyVertexLightMatch match;
    const PackedLightPayload *payload{nullptr};
  };
  const auto packed_surface_source =
      [&](glm::ivec3 coord, glm::vec3 surface, glm::vec3 ray_origin,
          glm::vec3 ray_direction, bool require_ray_hit)
  {
    PackedSurfaceSource source;
    if (!packed_opaque_chunks.count(coord))
      return source;
    source.payload = packed_light_payload(coord);
    const auto *payload = source.payload;
    if (!payload || !payload->readable)
      return source;
    for (const auto &[q, material, bound_light] : payload->quads)
    {
      std::array<glm::vec3, 4> corners;
      if (!DecodePackedQuadCorners(q, coord * CHUNK_SIZE, corners))
        continue;
      for (const auto tri :
           {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{0, 2, 3}})
      {
        glm::vec3 ray_hit_point{};
        if (require_ray_hit)
        {
          RayTriangleHit hit;
          if (!IntersectRayTriangle(ray_origin, ray_direction, corners[tri[0]],
                                    corners[tri[1]], corners[tri[2]], hit))
            continue;
          ray_hit_point = ray_origin + ray_direction * hit.distance;
          const auto delta = ray_hit_point - surface;
          const auto normal = glm::vec3(GreedyFaceNormal(q.Face()));
          if (glm::length(delta) > kOpaqueVertexLightMatchDistance ||
              std::abs(glm::dot(delta, normal)) > 0.002f)
            continue;
        }
        const auto point = ClosestPointOnTriangle(
            surface, corners[tri[0]], corners[tri[1]], corners[tri[2]]);
        const float distance = glm::length(surface - point.point);
        if (!std::isfinite(distance) || distance >= source.match.distance)
          continue;
        source.match.distance = distance;
        source.match.surface = require_ray_hit ? ray_hit_point : point.point;
        source.match.sky = q.SkyLight() / 15.0f;
        source.match.block = q.BlockLight() / 15.0f;
        source.match.preview =
            (q.word1 & kPackedQuadFlagLightPreview) ? 1.0f : 0.0f;
        source.match.face_index = q.Face();
        source.match.block_id = material;
        source.match.bound_light = bound_light;
        source.match.valid = distance <= kOpaqueVertexLightMatchDistance;
      }
    }
    return source;
  };

  struct CpuSurfaceSource
  {
    uint8_t stages{};
    uint16_t depth_steps{65535};
    GreedyVertexLightMatch match;
    uint32_t index_count{0};
  };
  const auto cpu_surface_source =
      [&](glm::ivec3 coord, glm::vec3 surface, glm::vec3 ray_origin,
          glm::vec3 ray_direction, bool require_drawn_ray_hit, float sampled_depth)
  {
    CpuSurfaceSource source;
    if (opaque_capture.light_cap_reached)
      source.stages |= 128;
    const auto collect = [&](const std::vector<GreedyBatchRef> &refs)
    {
      for (const auto &ref : refs)
      {
        if (ref.chunkCoord != coord)
          continue;
        const auto *batch = cache.TryGetGreedyBatch(ref);
        if (!batch)
          continue;
        source.stages |= 1;
        const auto captured = detail::CallingRenderThreadState().CpuWitnesses().find(
            {coord.x, coord.y, coord.z, ref.batchIndex, batch->blockId});
        const auto bound =
            captured != detail::CallingRenderThreadState().CpuWitnesses().end() &&
                    captured->second.first == batch->renderLightBinding
                ? captured->second.second
                : nullptr;
        if (captured != detail::CallingRenderThreadState().CpuWitnesses().end())
          source.stages |= 2;
        if (bound)
          source.stages |= 4;
        // Recovery needs an actual same-frame submitted draw, not merely a
        // resident CPU batch near a voxel guessed from framebuffer depth.
        if (require_drawn_ray_hit &&
            (!bound || !bound->captured || !bound->valid ||
             !bound->cpu_matches || bound->frame_epoch != frame_epoch ||
             bound->world_epoch != cache.GetCaptureStore().WorldEpoch()))
          continue;
        source.stages |= 8;
        source.index_count += static_cast<uint32_t>(batch->indices.size());
        for (size_t i = 0; i + 2 < batch->indices.size(); i += 3)
        {
          const auto ia = batch->indices[i], ib = batch->indices[i + 1],
                     ic = batch->indices[i + 2];
          if (ia >= batch->vertices.size() || ib >= batch->vertices.size() ||
              ic >= batch->vertices.size())
            continue;
          const auto &a = batch->vertices[ia], &b = batch->vertices[ib],
                     &c = batch->vertices[ic];
          glm::vec3 ray_point{};
          if (require_drawn_ray_hit)
          {
            RayTriangleHit hit;
            if (!IntersectRayTriangle(ray_origin, ray_direction,
                                      {a.px, a.py, a.pz}, {b.px, b.py, b.pz},
                                      {c.px, c.py, c.pz}, hit))
              continue;
            ray_point = ray_origin + ray_direction * hit.distance;
            const auto normal = glm::vec3(
                GreedyFaceNormal(static_cast<int>(a.faceIndex + .5f)));
            source.stages |= 16;
            if (glm::length(ray_point - surface) > kOpaqueVertexLightMatchDistance)
              continue;
            source.stages |= 32;
            // Diagnostic only. Project the actual intersection back through
            // the draw matrix, independently of the face-plane acceptance.
            const auto clip = view_projection * glm::vec4(ray_point, 1.f);
            if (clip.w > 0.f)
            {
              const double z = .5 * (double(clip.z) / clip.w + 1.);
              const double steps = std::abs(z - sampled_depth) * 16777215.;
              if (steps < 65534.5)
                source.depth_steps = std::min(source.depth_steps,
                    static_cast<uint16_t>(steps + .5));
            }
            if (std::abs(glm::dot(ray_point - surface, normal)) > .002f)
              continue;
            source.stages |= 64;
          }
          const auto previous = source.match.distance;
          ConsiderGreedyVertexLightTriangle(surface, *batch, a, b, c,
                                            source.match);
          if (source.match.distance < previous)
          {
            source.match.primitive = i/3;
            source.match.indices = {ia,ib,ic};
            source.match.points = {{{a.px,a.py,a.pz},{b.px,b.py,b.pz},{c.px,c.py,c.pz}}};
            source.match.bound_light = bound;
            if (require_drawn_ray_hit)
              source.match.surface = ray_point;
          }
        }
      }
    };
    collect(opaque_refs);
    collect(transparent_refs);
    return source;
  };
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  std::ofstream ownerLog;
  if (opaque_capture.fragments)
    if (const auto *path = std::getenv("CUBA_QHD_OWNER_LOG"))
      ownerLog.open(path,std::ios::app);
#endif

  for (int row = 0; row < rows; ++row)
  {
    const int local_y =
        PixelProbeSampleY(row, height, rows, screen_ray_aligned_rows);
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

      VisualBlackTraceRecord record{};
      record.sample_kind = 9;
      record.renderer_pixel_opaque_bound_field.requested =
          BoundSectionLightProbeRequested();
      record.frame_epoch = frame_epoch;
      record.renderer_pixel_sample_time_ms = VisualObligationNowMs();
      record.renderer_pixel_sample_steady_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count();
      record.renderer_pixel_probe_id = opaque_capture.probe_id;
      record.renderer_pixel_probe_trigger_flags = opaque_capture.trigger_flags;
      record.renderer_pixel_probe_event_frame_epoch =
          opaque_capture.visual_hole_event_frame_epoch;
      record.renderer_pixel_x = viewport[0] + local_x;
      record.renderer_pixel_y = viewport[1] + local_y;
      record.renderer_pixel_rgba =
          (red << 24u) | (green << 16u) | (blue << 8u) | alpha;
      const size_t sample = static_cast<size_t>(row * columns + column);
      record.renderer_pixel_pretransparent_rgba = opaque_capture.rgba[sample];
      record.renderer_pixel_pretransparent_depth = opaque_capture.depth[sample];
      record.renderer_pixel_stencil_index =
          stencil_values[static_cast<size_t>(row) * static_cast<size_t>(width) +
                         static_cast<size_t>(local_x)];
      const bool center_marker_visible =
          red >= 240u && green <= 15u && blue >= 240u && alpha >= 240u;
      // 2 is an internal sentinel for the normal-color sample: zero and one
      // retain their meaning as marker miss/hit when diagnostic mode is on.
      record.renderer_pixel_marker_visible =
          marker_mode ? (center_marker_visible ? 1u : 0u) : 2u;

      uint32_t tile_marker_pixels = 0;
      uint32_t tile_pixel_count = 0;
      const size_t scanline_offset =
          static_cast<size_t>(row) * static_cast<size_t>(width) * 4u;
      const int x0 =
          PixelProbeCenterSampleEnabled() ? local_x : column * width / columns;
      const int x1 = PixelProbeCenterSampleEnabled()
                         ? local_x + 1
                         : (column + 1) * width / columns;
      for (int px = x0; px < x1; ++px)
      {
        const size_t offset = scanline_offset + static_cast<size_t>(px) * 4u;
        const uint8_t pr = pixels[offset + 0];
        const uint8_t pg = pixels[offset + 1];
        const uint8_t pb = pixels[offset + 2];
        const uint8_t pa = pixels[offset + 3];
        if (pr >= 240u && pg <= 15u && pb >= 240u && pa >= 240u)
        {
          ++tile_marker_pixels;
        }
        ++tile_pixel_count;
      }
      const float tile_coverage = tile_pixel_count > 0
                                      ? static_cast<float>(tile_marker_pixels) /
                                            static_cast<float>(tile_pixel_count)
                                      : 0.0f;
      const uint8_t coverage7 = static_cast<uint8_t>(
          std::lround(std::clamp(tile_coverage, 0.0f, 1.0f) * 127.0f));
      record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
      record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
      record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
      record.focus_cx = focus_chunk.x;
      record.focus_cz = focus_chunk.z;
      const UWorld::EnvironmentState &shader_env = world.GetEnvironmentState();
      const UWorld::LightingSettings &shader_lighting =
          world.GetLightingSettings();
      record.renderer_pixel_shader_min_ambient = shader_lighting.MinAmbient;
      record.renderer_pixel_shader_day_factor = shader_env.DayNightFactor;
      record.renderer_pixel_shader_night_factor = shader_env.MoonNightFactor;
      record.renderer_pixel_shader_sky_scale =
          EnvironmentSkyLightScale(shader_env);
      record.renderer_pixel_shader_precipitation =
          shader_env.PrecipitationIntensity;
      record.renderer_pixel_shader_wetness = shader_env.SurfaceWetness;
      record.renderer_pixel_shader_light_debug_mode = shader_lighting.DebugMode;
      const glm::vec3 &pixel_fog_color = fog_pass.GetFogColor();
      record.renderer_pixel_fog_state_valid = 1;
      record.renderer_pixel_fog_enabled =
          fog_pass.GetFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_air_fog_enabled =
          fog_pass.GetAirFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_fog_horizontal =
          fog_pass.GetFogHorizontal() > 0.5f ? 1u : 0u;
      record.renderer_pixel_underwater_fog_enabled =
          fog_pass.GetUnderwaterFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_underwater_fog_submerged =
          fog_pass.GetUnderwaterFogSubmerged() > 0.5f ? 1u : 0u;

      record.renderer_pixel_camera_pos_x = camera_position.x;
      record.renderer_pixel_camera_pos_y = camera_position.y;
      record.renderer_pixel_camera_pos_z = camera_position.z;
      record.renderer_pixel_fog_start = fog_pass.GetFogStart();
      record.renderer_pixel_fog_end = fog_pass.GetFogEnd();
      record.renderer_pixel_fog_min_blend = fog_pass.GetFogMinBlend();
      record.renderer_pixel_fog_density = fog_pass.GetFogDensity();
      record.renderer_pixel_fog_env_multiplier =
          shader_env.WeatherFogMultiplier;
      record.renderer_pixel_fog_color_r = pixel_fog_color.r;
      record.renderer_pixel_fog_color_g = pixel_fog_color.g;
      record.renderer_pixel_fog_color_b = pixel_fog_color.b;
      const glm::vec3 &pixel_fog_target_color = fog_pass.GetTargetFogColor();
      record.renderer_pixel_fog_target_color_r = pixel_fog_target_color.r;
      record.renderer_pixel_fog_target_color_g = pixel_fog_target_color.g;
      record.renderer_pixel_fog_target_color_b = pixel_fog_target_color.b;
      record.renderer_pixel_underwater_fog_start =
          fog_pass.GetUnderwaterFogStart();
      record.renderer_pixel_underwater_fog_end = fog_pass.GetUnderwaterFogEnd();
      record.renderer_pixel_underwater_fog_min_blend =
          fog_pass.GetUnderwaterFogMinBlend();

      const float ndc_x = (static_cast<float>(local_x) + 0.5f) /
                              static_cast<float>(width) * 2.0f -
                          1.0f;
      const float ndc_y = (static_cast<float>(local_y) + 0.5f) /
                              static_cast<float>(height) * 2.0f -
                          1.0f;
      CameraSpaceRay camera_ray{};
      if (!ScreenNdcToCameraSpaceRay(ray_transform, ndc_x, ndc_y, camera_ray))
      {
        continue;
      }
      const glm::vec3 voxel_ray_origin = camera_ray.origin;
      const glm::vec3 voxel_ray_direction = camera_ray.direction;
      record.renderer_pixel_ray_origin_x = voxel_ray_origin.x;
      record.renderer_pixel_ray_origin_y = voxel_ray_origin.y;
      record.renderer_pixel_ray_origin_z = voxel_ray_origin.z;
      record.renderer_pixel_ray_direction_x = voxel_ray_direction.x;
      record.renderer_pixel_ray_direction_y = voxel_ray_direction.y;
      record.renderer_pixel_ray_direction_z = voxel_ray_direction.z;
      const float voxel_ray_near_distance = camera_ray.near_distance;
      const float opaque_depth = opaque_capture.depth[sample];
      float opaque_hit_distance = -1.0f;
      if (std::isfinite(opaque_depth) && opaque_depth >= 0.0f &&
          opaque_depth < 0.999999f)
      {
        glm::vec3 opaque_view_point{};
        glm::vec3 opaque_point{};
        if (ScreenNdcDepthToCameraSpacePoint(ray_transform, ndc_x, ndc_y,
                                             opaque_depth, opaque_view_point,
                                             opaque_point))
        {
          opaque_hit_distance =
              camera_ray.perspective
                  ? glm::length(opaque_view_point)
                  : glm::dot(opaque_view_point - camera_ray.view_near,
                             camera_ray.view_direction);
          record.renderer_pixel_opaque_hit_distance = opaque_hit_distance;
          const auto opaque_cells = FramebufferSurfaceCandidateCells(
              opaque_point, voxel_ray_direction);
          glm::ivec3 opaque_chunk =
              UChunkManager::WorldToChunk(opaque_cells.cells[0]);
          auto packed_source = packed_surface_source(
              opaque_chunk, opaque_point, voxel_ray_origin, voxel_ray_direction,
              false);
          const auto primary_cpu = cpu_surface_source(
              opaque_chunk, opaque_point, voxel_ray_origin, voxel_ray_direction,
              BoundSectionLightProbeRequested(), opaque_depth);
          record.renderer_pixel_primary_stages = primary_cpu.stages;
          record.renderer_pixel_primary_depth_steps = primary_cpu.depth_steps;
          std::optional<CpuSurfaceSource> recovered_cpu;
          size_t tried_count = 1;
          // Recover a missing packed source or a primary CPU source whose
          // nearby triangle is not hit by the original ray. Ownership needs
          // an actual same-frame drawn triangle
          // intersected by the original ray, not a voxel/material guess.
          if (!packed_source.match.valid && !primary_cpu.match.valid)
          {
            PackedSurfaceSource recovered;
            std::optional<CpuSurfaceSource> cpu;
            const auto recovery = RecoverFramebufferSurfaceSource(
                opaque_cells,
                [&](glm::ivec3 candidate)
                {
                  auto alternative = packed_surface_source(
                      candidate, opaque_point, voxel_ray_origin,
                      voxel_ray_direction, true);
                  auto vertices = cpu_surface_source(candidate, opaque_point,
                                                     voxel_ray_origin,
                                                     voxel_ray_direction, true, opaque_depth);
                  const size_t matches = size_t(alternative.match.valid) +
                                         size_t(vertices.match.valid);
                  if (matches)
                  {
                    recovered = std::move(alternative);
                    cpu = vertices.match.valid
                              ? std::make_optional(std::move(vertices))
                              : std::nullopt;
                  }
                  return matches;
                });
            tried_count = recovery.tried;
            record.renderer_pixel_opaque_source_neighbor_matches =
                static_cast<uint8_t>(recovery.matches);
            // Multiple plausible owners are not a certificate of this pixel.
            if (recovery.Unique())
            {
              packed_source = std::move(recovered);
              recovered_cpu = std::move(cpu);
              opaque_chunk = recovery.coord;
              record.renderer_pixel_opaque_source_neighbor_recovered = 1;
            }
          }
          record.renderer_pixel_opaque_source_candidate_chunks =
              static_cast<uint8_t>(tried_count);
          record.renderer_pixel_opaque_surface_valid = 1;
          record.renderer_pixel_opaque_surface_x = opaque_point.x;
          record.renderer_pixel_opaque_surface_y = opaque_point.y;
          record.renderer_pixel_opaque_surface_z = opaque_point.z;
          record.renderer_pixel_opaque_chunk_x = opaque_chunk.x;
          record.renderer_pixel_opaque_chunk_y = opaque_chunk.y;
          record.renderer_pixel_opaque_chunk_z = opaque_chunk.z;
          record.renderer_pixel_opaque_ref_flags =
              (opaque_ref_chunks.count(opaque_chunk) != 0 ? 1u << 0 : 0u) |
              (transparent_ref_chunks.count(opaque_chunk) != 0 ? 1u << 1 : 0u) |
              (packed_opaque_chunks.count(opaque_chunk) != 0 ? 1u << 2 : 0u) |
              (packed_transparent_chunks.count(opaque_chunk) != 0 ? 1u << 3
                                                                  : 0u);
          record.renderer_pixel_opaque_drawable =
              cache.HasDrawableGreedyMesh(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_draw_ready =
              world.IsChunkSliceRenderReady(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_live_gpu =
              cache.HasLiveGpuDraw(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_stale_light_remesh_pending =
              cache.HasPendingStaleLightRemesh(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_mesh_revision =
              cache.GetChunkMeshRevision(opaque_chunk);
          const MeshPublishRevs opaque_published =
              cache.GetMeshPublishRevs(opaque_chunk);
          record.renderer_pixel_opaque_published_geom_rev =
              opaque_published.geom_rev;
          record.renderer_pixel_opaque_published_light_rev =
              opaque_published.light_rev;
          record.renderer_pixel_opaque_meshed_light_rev =
              cache.GetMeshedLightRevision(opaque_chunk);
          record.renderer_pixel_opaque_preview_shader_override =
              world.ShouldDrawProvisionalLightPreview(opaque_chunk) ? 1u : 0u;
          if (const UChunk *opaque_chunk_data =
                  world.GetBlockWorld().GetChunkManager().GetChunk(
                      opaque_chunk))
          {
            record.renderer_pixel_opaque_incarnation =
                opaque_chunk_data->GetIncarnation();
            record.renderer_pixel_opaque_chunk_nonair =
                opaque_chunk_data->GetNonAirCount();
            record.renderer_pixel_opaque_chunk_content_revision =
                opaque_chunk_data->GetContentRevision();
            record.renderer_pixel_opaque_field_light_rev =
                opaque_chunk_data->GetLightFieldRevision();
            record.renderer_pixel_opaque_field_incarnation =
                opaque_chunk_data->GetSectionLightField().GetIncarnation();
          }

          const auto cpu_source = recovered_cpu ? *recovered_cpu : primary_cpu;
          auto opaque_vertex_light = cpu_source.match;
          record.renderer_pixel_opaque_source_index_count =
              cpu_source.index_count;
          if (opaque_vertex_light.valid)
            record.renderer_pixel_opaque_light_source_kind = 1;
          if (packed_opaque_chunks.count(opaque_chunk))
          {
            opaque_vertex_light = {};
            record.renderer_pixel_opaque_light_source_kind = 0;
            if (const auto *payload = packed_source.payload;
                payload && payload->readable)
            {
              record.renderer_pixel_opaque_packed_light_payload_valid = 1;
              record.renderer_pixel_opaque_packed_light_quad_count =
                  static_cast<uint32_t>(payload->quads.size());
              opaque_vertex_light = packed_source.match;
              if (opaque_vertex_light.valid)
                record.renderer_pixel_opaque_light_source_kind = 2;
            }
          }
          if (std::isfinite(opaque_vertex_light.distance))
          {
            record.renderer_pixel_opaque_vertex_light_distance =
                opaque_vertex_light.distance;
          }
          if (opaque_vertex_light.valid)
          {
            record.renderer_pixel_opaque_vertex_light_valid = 1;
            record.renderer_pixel_opaque_vertex_light_block_id =
                static_cast<int32_t>(opaque_vertex_light.block_id);
            record.renderer_pixel_opaque_vertex_light_face_index =
                opaque_vertex_light.face_index;
            record.renderer_pixel_opaque_vertex_sky_light =
                opaque_vertex_light.sky;
            record.renderer_pixel_opaque_vertex_block_light =
                opaque_vertex_light.block;
            record.renderer_pixel_opaque_vertex_light_preview =
                opaque_vertex_light.preview;
            if (const auto &bound = opaque_vertex_light.bound_light)
            {
              auto &e = record.renderer_pixel_opaque_bound_field;
              e.captured = bound->captured;
              e.cpu_matches = bound->cpu_matches;
              e.program = bound->program;
              e.atlas_texture = bound->atlas_texture;
              e.table_texture = bound->table_texture;
              e.handle = bound->handle;
              e.frame_epoch = bound->frame_epoch;
              e.world_epoch = bound->world_epoch;
              e.field_incarnation = bound->field_incarnation;
              e.field_revision = bound->field_revision;
              e.geometry_incarnation = bound->geometry_incarnation;
              e.geometry_content = bound->geometry_content;
              e.draw_table = bound->draw_table;
              e.draw_table_buffer = bound->draw_table_buffer;
              e.draw_table_row = bound->draw_table_row;
              e.indirect_buffer = bound->indirect_buffer;
              e.indirect_command = bound->indirect_command;
              e.geometry_command = bound->geometry_command;
              if (const auto value =
                      bound->SampleSurface(opaque_vertex_light.surface,
                                           opaque_vertex_light.face_index))
              {
                e.valid = bound->valid;
                e.packed = *value;
              }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
              if (ownerLog.is_open())
              {
                const auto &m = opaque_vertex_light;
                ownerLog << nlohmann::json{{"probe",opaque_capture.probe_id},{"epoch",frame_epoch},
                    {"x",local_x},{"y",local_y},{"primitive",m.primitive},{"indices",m.indices},
                    {"points",m.points},{"face",m.face_index},{"material",uint32_t(m.block_id)},
                    {"surface",{m.surface.x,m.surface.y,m.surface.z}},{"handle",e.handle},
                    {"valid",e.valid},{"sample",e.packed},{"captured",e.captured},
                    {"matches",e.cpu_matches},{"program",e.program}}.dump() << '\n';
              }
#endif
            }
            const glm::ivec3 face_normal =
                GreedyFaceNormal(opaque_vertex_light.face_index);
            // Voxel centers are integer coordinates. Move just inside the
            // sampled face, then use the world's center-based block mapping;
            // floor() alone assigns positive-normal faces to the previous cell.
            const glm::vec3 face_interior =
                opaque_vertex_light.surface - glm::vec3(face_normal) * 0.501f;
            const glm::ivec3 face_solid = WorldPosToBlock(face_interior);
            const CurrentFaceLightSample live_face_light =
                SampleCurrentFaceLight(world.GetBlockWorld(), face_solid,
                                       opaque_vertex_light.face_index);
            record.renderer_pixel_opaque_live_face_light_valid =
                live_face_light.valid ? 1u : 0u;
            record.renderer_pixel_opaque_live_face_light_packed =
                live_face_light.packed;
            record.renderer_pixel_opaque_live_face_light_source =
                live_face_light.source;
          }
          if (const ChunkRenderDemandRecord *opaque_demand =
                  world.GetRenderDemandStore().Find(opaque_chunk))
          {
            record.renderer_pixel_opaque_world_epoch =
                opaque_demand->world_epoch;
            record.renderer_pixel_opaque_incarnation =
                opaque_demand->incarnation;
            record.renderer_pixel_opaque_demand_present = 1;
            record.renderer_pixel_opaque_demand_has_active_attempt =
                opaque_demand->has_active_attempt ? 1u : 0u;
            record.renderer_pixel_opaque_demand_has_settled_light =
                opaque_demand->has_settled_light ? 1u : 0u;
            record.renderer_pixel_opaque_demand_active_stage =
                static_cast<uint8_t>(opaque_demand->active_stage);
            record.renderer_pixel_opaque_demand_desired_geom_rev =
                opaque_demand->desired_geom_rev;
            record.renderer_pixel_opaque_demand_published_geom_rev =
                opaque_demand->published_geom_rev;
            record.renderer_pixel_opaque_demand_desired_light_rev =
                opaque_demand->desired_light_rev;
            record.renderer_pixel_opaque_demand_published_light_rev =
                opaque_demand->published_light_rev;
            record.renderer_pixel_opaque_demand_settled_light_rev =
                opaque_demand->settled_light_rev;
            const double demand_now_ms = VisualObligationNowMs();
            if (opaque_demand->has_active_attempt &&
                opaque_demand->attempt_created_ms > 0.0)
            {
              record.renderer_pixel_opaque_demand_attempt_age_ms = std::max(
                  0.0, demand_now_ms - opaque_demand->attempt_created_ms);
            }
            if (opaque_demand->has_active_attempt &&
                opaque_demand->last_progress_ms > 0.0)
            {
              record.renderer_pixel_opaque_demand_progress_age_ms = std::max(
                  0.0, demand_now_ms - opaque_demand->last_progress_ms);
            }
          }

          // Reuse the renderer-owner fields for the exact opaque depth-hit
          // slice. Pixel kind 9 also samples the sea plane, so keep
          // renderer_gate_flags reserved for its established sea-plane
          // semantics and put opaque ownership only in these generic fields.
          record.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
              opaque_chunk, record.mesh_dirty_queue_index,
              record.mesh_dirty_queue_size);
          record.mesh_dirty_queue_age_frames =
              cache.GetDirtyQueueAgeFrames(opaque_chunk);
          const glm::ivec2 opaque_column(opaque_chunk.x, opaque_chunk.z);
          const bool opaque_dirty = cache.IsChunkMeshDirty(opaque_chunk);
          const bool opaque_mesh_inflight =
              cache.HasInflightMeshBuild(opaque_chunk);
          const bool opaque_gpu_pending = cache.IsPendingGpuApply(opaque_chunk);
          const bool opaque_gpu_queued = cache.IsPendingGpuQueued(opaque_chunk);
          const bool opaque_gpu_kicked =
              cache.IsPendingGpuKickedOrDispatched(opaque_chunk);
          const bool opaque_gpu_extract =
              cache.IsGpuExtractInFlight(opaque_chunk);
          record.mesh_work_owner_flags =
              (opaque_dirty ? 1u << 0 : 0u) |
              (opaque_mesh_inflight ? 1u << 1 : 0u) |
              (cache.IsRemeshAfterApplyPending(opaque_chunk) ? 1u << 2 : 0u) |
              (opaque_gpu_pending ? 1u << 3 : 0u) |
              (opaque_gpu_queued ? 1u << 4 : 0u) |
              (opaque_gpu_kicked ? 1u << 5 : 0u) |
              (opaque_gpu_extract ? 1u << 6 : 0u) |
              (cache.HasPendingCaptureWork(opaque_chunk) ? 1u << 7 : 0u) |
              (cache.IsGeometryAwaitingLight(opaque_chunk) ? 1u << 12 : 0u) |
              (cache.IsPublishedLightRefreshPending(opaque_chunk) ? 1u << 13
                                                                  : 0u);
          const bool opaque_pending_light =
              world.IsPendingLightBeforeMesh(opaque_column);
          const bool opaque_async_relight =
              world.IsAsyncRelightColumnInFlight(opaque_column);
          const ColumnRenderableState opaque_column_state =
              world.GetColumnRenderableState(opaque_column);
          const bool opaque_relight_queued =
              world.IsTerrainColumnRelightQueued(opaque_column);
          const bool opaque_lit_ready = world.IsColumnLitReady(
              glm::ivec3(opaque_column.x, 0, opaque_column.y));
          const bool opaque_lit_gate_required = world.RequiresLightingLitGate();
          record.relight_owner_flags =
              (opaque_pending_light ? 1u << 0 : 0u) |
              (opaque_relight_queued ? 1u << 1 : 0u) |
              (opaque_async_relight ? 1u << 2 : 0u) |
              (cache.IsDeferMeshUntilLit(opaque_chunk) ? 1u << 3 : 0u) |
              (cache.IsSoftDeferHeld(opaque_chunk) ? 1u << 4 : 0u) |
              (opaque_lit_ready ? 1u << 5 : 0u) |
              (opaque_lit_gate_required ? 1u << 6 : 0u) |
              (opaque_column_state.has_repair_ticket ? 1u << 7 : 0u);
          world.PopulateRendererRelightQueueTrace(opaque_column, record);
          record.column_emerge_stage =
              static_cast<uint8_t>(opaque_column_state.stage);

          const auto collect_depth_mdi_state =
              [&](const GreedyGpuPassCache &pass, uint8_t pass_bit)
          {
            for (const GreedyGpuBatch &batch : pass.batches)
            {
              if (batch.chunkCoord != opaque_chunk || batch.indexCountGl <= 0)
              {
                continue;
              }
              record.renderer_pixel_opaque_mdi_resident_pass_flags |= pass_bit;
              record.renderer_pixel_opaque_mdi_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
              if (batch.drawInstanceCount == 0)
              {
                continue;
              }
              record.renderer_pixel_opaque_mdi_visible_pass_flags |= pass_bit;
              record.renderer_pixel_opaque_mdi_visible_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
            }
          };
          collect_depth_mdi_state(mdi_opaque_pass, 1u << 0);
          collect_depth_mdi_state(mdi_cutout_pass, 1u << 1);
          collect_depth_mdi_state(mdi_transparent_pass, 1u << 2);
        }
      }
      if (glm::length(voxel_ray_direction) > 1e-6f)
      {
        const OpaqueVoxelRayWitness voxel_witness =
            TraceOpaqueVoxelRay(world, voxel_ray_origin, voxel_ray_direction,
                                cache.MaxCullDistance());
        record.renderer_pixel_voxel_ray_state = voxel_witness.state;
        record.renderer_pixel_voxel_known_air_steps =
            voxel_witness.known_air_unloaded_steps;
        if (voxel_witness.state == 2)
        {
          record.renderer_pixel_voxel_unloaded_x =
              voxel_witness.unloaded_cell.x;
          record.renderer_pixel_voxel_unloaded_y =
              voxel_witness.unloaded_cell.y;
          record.renderer_pixel_voxel_unloaded_z =
              voxel_witness.unloaded_cell.z;
          const glm::ivec3 unloaded_chunk =
              UChunkManager::WorldToChunk(voxel_witness.unloaded_cell);
          record.renderer_pixel_voxel_unloaded_chunk_x = unloaded_chunk.x;
          record.renderer_pixel_voxel_unloaded_chunk_y = unloaded_chunk.y;
          record.renderer_pixel_voxel_unloaded_chunk_z = unloaded_chunk.z;
          record.renderer_pixel_voxel_unloaded_distance =
              voxel_witness.distance;
        }
        if (voxel_witness.state == 1)
        {
          record.renderer_pixel_voxel_hit_x = voxel_witness.block.x;
          record.renderer_pixel_voxel_hit_y = voxel_witness.block.y;
          record.renderer_pixel_voxel_hit_z = voxel_witness.block.z;

          record.renderer_pixel_voxel_hit_block_id =
              static_cast<int32_t>(voxel_witness.block_id);
          record.renderer_pixel_voxel_previous_block_id =
              static_cast<int32_t>(voxel_witness.previous_block_id);
          record.renderer_pixel_voxel_entry_face = voxel_witness.entry_face;
          record.renderer_pixel_voxel_hit_distance = voxel_witness.distance;
          // PERF holes: CPU recomputation of the shader's underwater fog inputs
          // at the voxel hit position — attribution of the fog inversion.
          if (const glm::vec3 hit_pos =
                  glm::vec3(record.renderer_pixel_voxel_hit_x,
                            record.renderer_pixel_voxel_hit_y,
                            record.renderer_pixel_voxel_hit_z);
              record.renderer_pixel_voxel_hit_block_id > 0 &&
              std::isfinite(hit_pos.x))
          {
            const float uw_start = fog_pass.GetUnderwaterFogStart();
            const float uw_end = fog_pass.GetUnderwaterFogEnd();
            const float uw_min_blend = fog_pass.GetUnderwaterFogMinBlend();
            const bool submerged = fog_pass.GetUnderwaterFogSubmerged() > 0.5f;
            record.renderer_pixel_fog_submerged = submerged ? 1 : 0;
            const auto &fluid_surface = *g_probe_fluid_map;
            const int sx = static_cast<int>(std::floor(hit_pos.x));
            const int sz = static_cast<int>(std::floor(hit_pos.z));
            float sy = 1e9f;
            bool sy_valid = false;
            if (fluid_surface.SampleSurfaceWorld(glm::ivec2(sx, sz), sy))
            {
              sy_valid = sy < 1e8f;
            }
            record.renderer_pixel_fog_sy_valid = sy_valid ? 1 : 0;
            record.renderer_pixel_fog_sy = sy_valid ? sy : -1.0f;
            const bool below = sy_valid && hit_pos.y < sy;
            record.renderer_pixel_fog_fragment_below = below ? 1 : 0;
            float factor = 0.0f;
            if (below || submerged)
            {
              const float dist =
                  submerged
                      ? glm::length(hit_pos - camera_position)
                      : (sy - hit_pos.y) /
                            std::max(std::abs(glm::normalize(hit_pos -
                                                             camera_position)
                                                  .y),
                                     0.001f);
              factor = glm::clamp((dist - uw_start) /
                                      std::max(uw_end - uw_start, 0.001f),
                                  0.0f, 1.0f);
              factor = std::max(factor, uw_min_blend);
            }
            record.renderer_pixel_fog_factor = factor;
          }
          const glm::ivec3 voxel_chunk =
              UChunkManager::WorldToChunk(voxel_witness.block);
          if (voxel_witness.entry_face < 6u)
          {
            const glm::vec3 expected_face_point =
                glm::vec3(voxel_witness.block) +
                glm::vec3(GreedyFaceNormal(voxel_witness.entry_face)) * 0.5f;
            GreedyVertexLightMatch voxel_face_source{};
            int matched_batch_index = -1;
            float voxel_mesh_ray_distance =
                std::numeric_limits<float>::infinity();
            float voxel_mesh_ray_edge_margin = -1.0f;
            size_t voxel_mesh_ray_index_offset =
                std::numeric_limits<size_t>::max();
            uint16_t voxel_mesh_ray_batch_index = 0;
            const GreedyMeshBatch *voxel_mesh_ray_source_batch = nullptr;
            std::array<uint32_t, 3> voxel_mesh_ray_source_indices{};
            for (const GreedyBatchRef &ref : opaque_refs)
            {
              if (ref.chunkCoord != voxel_chunk ||
                  ref.blockId != voxel_witness.block_id)
              {
                continue;
              }
              record.renderer_pixel_voxel_face_batch_ref = 1;
              const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
              if (!batch || batch->blockId != voxel_witness.block_id)
              {
                continue;
              }
              GreedyVertexLightMatch candidate{};
              for (size_t index = 0; index + 2u < batch->indices.size();
                   index += 3u)
              {
                const uint32_t ia = batch->indices[index];
                const uint32_t ib = batch->indices[index + 1u];
                const uint32_t ic = batch->indices[index + 2u];
                if (ia >= batch->vertices.size() ||
                    ib >= batch->vertices.size() ||
                    ic >= batch->vertices.size())
                {
                  continue;
                }
                const GreedyMeshVertex &vertex_a = batch->vertices[ia];
                const GreedyMeshVertex &vertex_b = batch->vertices[ib];
                const GreedyMeshVertex &vertex_c = batch->vertices[ic];
                const int triangle_face = static_cast<int>(
                    std::lround((vertex_a.faceIndex + vertex_b.faceIndex +
                                 vertex_c.faceIndex) /
                                3.0f));
                if (triangle_face == static_cast<int>(voxel_witness.entry_face))
                {
                  RayTriangleHit ray_hit{};
                  if (IntersectRayTriangle(
                          voxel_ray_origin, voxel_ray_direction,
                          glm::vec3(vertex_a.px, vertex_a.py, vertex_a.pz),
                          glm::vec3(vertex_b.px, vertex_b.py, vertex_b.pz),
                          glm::vec3(vertex_c.px, vertex_c.py, vertex_c.pz),
                          ray_hit) &&
                      std::abs(ray_hit.distance - voxel_witness.distance) <=
                          0.05f &&
                      ray_hit.distance < voxel_mesh_ray_distance)
                  {
                    voxel_mesh_ray_distance = ray_hit.distance;
                    voxel_mesh_ray_edge_margin = std::min(
                        ray_hit.barycentric.x,
                        std::min(ray_hit.barycentric.y, ray_hit.barycentric.z));
                    voxel_mesh_ray_index_offset = index;
                    voxel_mesh_ray_batch_index = ref.batchIndex;
                    voxel_mesh_ray_source_batch = batch;
                    voxel_mesh_ray_source_indices = {ia, ib, ic};
                  }
                }
                ConsiderGreedyVertexLightTriangle(
                    expected_face_point, *batch, batch->vertices[ia],
                    batch->vertices[ib], batch->vertices[ic], candidate,
                    voxel_witness.entry_face);
              }
              if (candidate.distance < voxel_face_source.distance)
              {
                voxel_face_source = candidate;
                matched_batch_index = static_cast<int>(ref.batchIndex);
              }
            }
            if (std::isfinite(voxel_face_source.distance))
            {
              record.renderer_pixel_voxel_face_source_distance =
                  voxel_face_source.distance;
              record.renderer_pixel_voxel_face_source_valid =
                  voxel_face_source.valid ? 1u : 0u;
            }
            const auto texture =
                textures.find(static_cast<size_t>(voxel_witness.block_id));
            if (texture != textures.end())
            {
              record.renderer_pixel_voxel_face_texture_id =
                  texture->second.GetTextureId();
              record.renderer_pixel_voxel_face_texture_ready =
                  record.renderer_pixel_voxel_face_texture_id != 0 ? 1u : 0u;
            }
            if (matched_batch_index >= 0)
            {
              for (const GreedyGpuBatch &gpu : mdi_opaque_pass.batches)
              {
                if (gpu.chunkCoord != voxel_chunk ||
                    gpu.blockId != voxel_witness.block_id ||
                    gpu.batchIndex !=
                        static_cast<uint16_t>(matched_batch_index))
                {
                  continue;
                }
                record.renderer_pixel_voxel_face_gpu_command =
                    gpu.indexCountGl > 0 ? 1u : 0u;
                record.renderer_pixel_voxel_face_gpu_pooled =
                    gpu.pooled ? 1u : 0u;
                record.renderer_pixel_voxel_face_gpu_index_count =
                    static_cast<uint32_t>(std::max(0, gpu.indexCountGl));
                record.renderer_pixel_voxel_face_gpu_instances =
                    gpu.drawInstanceCount;
                break;
              }
            }
            if (std::isfinite(voxel_mesh_ray_distance))
            {
              record.renderer_pixel_voxel_mesh_ray_intersects = 1;
              record.renderer_pixel_voxel_mesh_ray_distance =
                  voxel_mesh_ray_distance;
              const float sample_x =
                  static_cast<float>(viewport[0] + local_x) + 0.5f;
              const float sample_y =
                  static_cast<float>(viewport[1] + local_y) + 0.5f;
              const auto record_ray_projection_delta =
                  [&](const glm::vec3 &point, float &delta_x, float &delta_y)
              {
                const glm::vec4 clip = view_projection * glm::vec4(point, 1.0f);
                if (std::abs(clip.w) <= 1e-6f)
                {
                  return;
                }
                const float inverse_w = 1.0f / clip.w;
                const float projected_ndc_x = clip.x * inverse_w;
                const float projected_ndc_y = clip.y * inverse_w;
                const float projected_x =
                    static_cast<float>(viewport[0]) +
                    (projected_ndc_x + 1.0f) * static_cast<float>(width) * 0.5f;
                const float projected_y = static_cast<float>(viewport[1]) +
                                          (projected_ndc_y + 1.0f) *
                                              static_cast<float>(height) * 0.5f;
                delta_x = projected_x - sample_x;
                delta_y = projected_y - sample_y;
              };
              record_ray_projection_delta(
                  voxel_ray_origin +
                      voxel_ray_direction * voxel_ray_near_distance,
                  record.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x,
                  record
                      .renderer_pixel_voxel_mesh_ray_origin_projected_delta_y);
              record_ray_projection_delta(
                  voxel_ray_origin +
                      voxel_ray_direction * (voxel_ray_near_distance + 1.0f),
                  record
                      .renderer_pixel_voxel_mesh_ray_direction_projected_delta_x,
                  record
                      .renderer_pixel_voxel_mesh_ray_direction_projected_delta_y);
              const glm::vec3 mesh_ray_hit_point =
                  voxel_ray_origin +
                  voxel_ray_direction * voxel_mesh_ray_distance;
              const glm::vec4 projected_hit =
                  view_projection * glm::vec4(mesh_ray_hit_point, 1.0f);
              if (std::abs(projected_hit.w) > 1e-6f)
              {
                const float inverse_w = 1.0f / projected_hit.w;
                const float projected_ndc_x = projected_hit.x * inverse_w;
                const float projected_ndc_y = projected_hit.y * inverse_w;
                const float projected_ndc_z = projected_hit.z * inverse_w;
                const float projected_x =
                    static_cast<float>(viewport[0]) +
                    (projected_ndc_x + 1.0f) * static_cast<float>(width) * 0.5f;
                const float projected_y = static_cast<float>(viewport[1]) +
                                          (projected_ndc_y + 1.0f) *
                                              static_cast<float>(height) * 0.5f;
                const float projected_depth = projected_ndc_z * 0.5f + 0.5f;
                record.renderer_pixel_voxel_mesh_ray_projected_valid = 1u;
                record.renderer_pixel_voxel_mesh_ray_projected_x = projected_x;
                record.renderer_pixel_voxel_mesh_ray_projected_y = projected_y;
                record.renderer_pixel_voxel_mesh_ray_projected_depth =
                    projected_depth;
                record.renderer_pixel_voxel_mesh_ray_projected_delta_x =
                    projected_x -
                    (static_cast<float>(viewport[0] + local_x) + 0.5f);
                record.renderer_pixel_voxel_mesh_ray_projected_delta_y =
                    projected_y -
                    (static_cast<float>(viewport[1] + local_y) + 0.5f);
                if (std::isfinite(opaque_depth))
                {
                  record.renderer_pixel_voxel_mesh_ray_projected_depth_delta =
                      projected_depth - opaque_depth;
                  record
                      .renderer_pixel_voxel_mesh_ray_projected_depth_would_pass =
                      projected_depth < opaque_depth ? 1u : 0u;
                }
              }
              record.renderer_pixel_voxel_mesh_ray_edge_margin =
                  voxel_mesh_ray_edge_margin;
              const glm::ivec3 face_normal =
                  GreedyFaceNormal(voxel_witness.entry_face);
              const bool camera_facing =
                  glm::dot(voxel_ray_direction, glm::vec3(face_normal)) <
                  -1e-5f;
              record.renderer_pixel_voxel_mesh_ray_interior =
                  camera_facing && voxel_mesh_ray_edge_margin >= 0.02f;
              record.renderer_pixel_voxel_mesh_ray_gap =
                  record.renderer_pixel_voxel_mesh_ray_interior &&
                          (opaque_hit_distance < 0.0f ||
                           opaque_hit_distance >
                               voxel_mesh_ray_distance + 0.75f)
                      ? 1u
                      : 0u;
              if (record.renderer_pixel_voxel_mesh_ray_gap &&
                  PixelProbeGpuRangeWitnessEnabled() &&
                  voxel_mesh_ray_source_batch &&
                  voxel_mesh_ray_index_offset !=
                      std::numeric_limits<size_t>::max())
              {
                CaptureGpuRangeWitness(
                    mdi_opaque_pass, voxel_chunk, voxel_witness.block_id,
                    voxel_mesh_ray_batch_index, *voxel_mesh_ray_source_batch,
                    voxel_mesh_ray_index_offset, voxel_mesh_ray_source_indices,
                    record);
                CopyMatchingGpuOpaqueDrawStateWitness(
                    frame_epoch, voxel_chunk, voxel_witness.block_id,
                    voxel_mesh_ray_batch_index, record);
              }
            }
          }
          record.renderer_pixel_voxel_chunk_x = voxel_chunk.x;
          record.renderer_pixel_voxel_chunk_y = voxel_chunk.y;
          record.renderer_pixel_voxel_chunk_z = voxel_chunk.z;
          const bool voxel_drawable = cache.HasDrawableGreedyMesh(voxel_chunk);
          const bool voxel_satisfying =
              cache.HasMeshSatisfyingColumnReady(voxel_chunk);
          const bool voxel_draw_ready =
              world.IsChunkSliceRenderReady(voxel_chunk);
          const bool voxel_live_gpu = cache.HasLiveGpuDraw(voxel_chunk);
          record.renderer_pixel_voxel_chunk_render_flags =
              (voxel_drawable ? 1u : 0u) | (voxel_satisfying ? 1u << 1 : 0u) |
              (voxel_draw_ready ? 1u << 2 : 0u) |
              (voxel_live_gpu ? 1u << 3 : 0u);
          record.renderer_pixel_voxel_chunk_ref_flags =
              (opaque_ref_chunks.count(voxel_chunk) != 0 ? 1u << 0 : 0u) |
              (transparent_ref_chunks.count(voxel_chunk) != 0 ? 1u << 1 : 0u) |
              (packed_opaque_chunks.count(voxel_chunk) != 0 ? 1u << 2 : 0u) |
              (packed_transparent_chunks.count(voxel_chunk) != 0 ? 1u << 3
                                                                 : 0u);
          record.renderer_pixel_voxel_chunk_gpu_slot_quad_count =
              static_cast<uint32_t>(
                  std::max(0, cache.QueryGreedyGpuQuadCount(voxel_chunk)));
          record.renderer_pixel_voxel_chunk_mesh_revision =
              cache.GetChunkMeshRevision(voxel_chunk);
          const MeshPublishRevs voxel_published =
              cache.GetMeshPublishRevs(voxel_chunk);
          record.renderer_pixel_voxel_chunk_published_geom_rev =
              voxel_published.geom_rev;
          record.renderer_pixel_voxel_chunk_published_light_rev =
              voxel_published.light_rev;
          const UChunk *voxel_chunk_data = voxel_chunks.GetChunk(voxel_chunk);
          if (voxel_chunk_data)
          {
            record.renderer_pixel_voxel_chunk_nonair =
                static_cast<uint32_t>(voxel_chunk_data->GetNonAirCount());
            record.renderer_pixel_voxel_chunk_field_light_rev =
                voxel_chunk_data->GetLightFieldRevision();
          }
          UJobStageTrace::WatchVisualChunk(voxel_chunk.x, voxel_chunk.y,
                                           voxel_chunk.z);
          const glm::ivec2 voxel_column(voxel_chunk.x, voxel_chunk.z);
          record.renderer_pixel_voxel_chunk_pending_light =
              world.IsPendingLightBeforeMesh(voxel_column) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_async_relight_inflight =
              world.IsAsyncRelightColumnInFlight(voxel_column) ? 1u : 0u;
          VisualBlackTraceRecord voxel_relight_trace{};
          world.PopulateRendererRelightQueueTrace(voxel_column,
                                                  voxel_relight_trace);
          record.renderer_pixel_voxel_chunk_relight_queue_kind =
              voxel_relight_trace.relight_queue_kind;
          record.renderer_pixel_voxel_chunk_relight_y_band_defined =
              voxel_relight_trace.relight_y_band_defined;
          record.renderer_pixel_voxel_chunk_relight_queue_index =
              voxel_relight_trace.relight_queue_index;
          record.renderer_pixel_voxel_chunk_relight_queue_size =
              voxel_relight_trace.relight_queue_size;
          record.renderer_pixel_voxel_chunk_flow_ticket_flags =
              voxel_relight_trace.column_flow_ticket_flags;
          const ColumnRenderableState voxel_column_state =
              world.GetColumnRenderableState(voxel_column);
          record.renderer_pixel_voxel_chunk_column_reason =
              static_cast<uint8_t>(voxel_column_state.reason);
          int voxel_dirty_queue_index = -1;
          int voxel_dirty_queue_size = 0;
          record.renderer_pixel_voxel_chunk_dirty_queue_kind =
              cache.GetDirtyQueueTrace(voxel_chunk, voxel_dirty_queue_index,
                                       voxel_dirty_queue_size);
          record.renderer_pixel_voxel_chunk_dirty_queue_index =
              voxel_dirty_queue_index;
          record.renderer_pixel_voxel_chunk_dirty_queue_size =
              voxel_dirty_queue_size;
          record.renderer_pixel_voxel_chunk_dirty_queue_age_frames =
              cache.GetDirtyQueueAgeFrames(voxel_chunk);
          record.renderer_pixel_voxel_chunk_scheduled_this_frame =
              cache.WasScheduledThisFrame(voxel_chunk) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_work_owner_flags =
              (cache.IsChunkMeshDirty(voxel_chunk) ? 1u : 0u) |
              (cache.HasInflightMeshBuild(voxel_chunk) ? 1u << 1 : 0u) |
              (cache.IsRemeshAfterApplyPending(voxel_chunk) ? 1u << 2 : 0u) |
              (cache.IsPendingGpuApply(voxel_chunk) ? 1u << 3 : 0u) |
              (cache.IsPendingGpuQueued(voxel_chunk) ? 1u << 4 : 0u) |
              (cache.IsPendingGpuKickedOrDispatched(voxel_chunk) ? 1u << 5
                                                                 : 0u) |
              (cache.IsGpuExtractInFlight(voxel_chunk) ? 1u << 6 : 0u) |
              (cache.HasPendingCaptureWork(voxel_chunk) ? 1u << 7 : 0u) |
              (cache.IsGeometryAwaitingLight(voxel_chunk) ? 1u << 12 : 0u) |
              (cache.IsPublishedLightRefreshPending(voxel_chunk) ? 1u << 13
                                                                 : 0u);
          auto add_voxel_source_indices =
              [&](const std::vector<GreedyBatchRef> &refs)
          {
            for (const GreedyBatchRef &ref : refs)
            {
              if (ref.chunkCoord != voxel_chunk)
              {
                continue;
              }
              if (const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref))
              {
                record.renderer_pixel_voxel_chunk_source_index_count +=
                    static_cast<uint32_t>(batch->indices.size());
              }
            }
          };
          add_voxel_source_indices(opaque_refs);
          add_voxel_source_indices(transparent_refs);
          auto collect_voxel_mdi_state = [&](const GreedyGpuPassCache &pass)
          {
            for (const GreedyGpuBatch &batch : pass.batches)
            {
              if (batch.chunkCoord != voxel_chunk || batch.indexCountGl <= 0)
              {
                continue;
              }
              ++record.renderer_pixel_voxel_chunk_mdi_command_count;
              record.renderer_pixel_voxel_chunk_mdi_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
              if (batch.drawInstanceCount != 0)
              {
                ++record.renderer_pixel_voxel_chunk_mdi_visible_command_count;
                record.renderer_pixel_voxel_chunk_mdi_visible_index_count +=
                    static_cast<uint32_t>(batch.indexCountGl);
              }
            }
          };
          collect_voxel_mdi_state(mdi_opaque_pass);
          collect_voxel_mdi_state(mdi_cutout_pass);
          collect_voxel_mdi_state(mdi_transparent_pass);
          const auto packed_draw =
              std::find_if(packed_draw_trace.begin(), packed_draw_trace.end(),
                           [&](const PackedOpaqueDrawTrace &entry)
                           { return entry.coord == voxel_chunk; });
          if (packed_draw != packed_draw_trace.end())
          {
            record.renderer_pixel_voxel_chunk_packed_draw_selected =
                packed_draw->selected;
            record.renderer_pixel_voxel_chunk_packed_draw_path_ready =
                packed_draw->draw_path_ready;
            record.renderer_pixel_voxel_chunk_packed_slot_present =
                packed_draw->slot_present;
            record.renderer_pixel_voxel_chunk_packed_slice_ready =
                packed_draw->slice_ready;
            record.renderer_pixel_voxel_chunk_packed_opaque_range_count =
                packed_draw->opaque_range_count;
            record.renderer_pixel_voxel_chunk_packed_texture_ready_range_count =
                packed_draw->texture_ready_range_count;
            record.renderer_pixel_voxel_chunk_packed_draw_call_count =
                packed_draw->draw_call_count;
            record
                .renderer_pixel_voxel_chunk_packed_missing_texture_entry_count =
                packed_draw->missing_texture_entry_count;
            record
                .renderer_pixel_voxel_chunk_packed_zero_texture_id_range_count =
                packed_draw->zero_texture_id_range_count;
            record
                .renderer_pixel_voxel_chunk_packed_first_opaque_range_block_id =
                packed_draw->first_opaque_range_block_id;
            record
                .renderer_pixel_voxel_chunk_packed_first_missing_texture_block_id =
                packed_draw->first_missing_texture_block_id;
            record
                .renderer_pixel_voxel_chunk_packed_first_zero_texture_id_block_id =
                packed_draw->first_zero_texture_id_block_id;
            record.renderer_pixel_voxel_chunk_packed_slot_quad_count =
                packed_draw->slot_quad_count;
            record.renderer_pixel_voxel_chunk_packed_opaque_range_quad_count =
                packed_draw->opaque_range_quad_count;
            record.renderer_pixel_voxel_chunk_packed_drawn_quad_count =
                packed_draw->drawn_quad_count;
            record.renderer_pixel_voxel_chunk_packed_drawn_index_count =
                packed_draw->drawn_index_count;
          }
          if (const ChunkRenderDemandRecord *voxel_demand =
                  world.GetRenderDemandStore().Find(voxel_chunk);
              voxel_demand && voxel_chunk_data &&
              voxel_demand->incarnation == voxel_chunk_data->GetIncarnation())
          {
            record.renderer_pixel_voxel_chunk_face_debt_mask =
                voxel_demand->face_debt_mask;
            record.renderer_pixel_voxel_chunk_demand_has_active_attempt =
                voxel_demand->has_active_attempt ? 1u : 0u;
            record.renderer_pixel_voxel_chunk_demand_active_stage =
                static_cast<uint8_t>(voxel_demand->active_stage);
            record.renderer_pixel_voxel_chunk_demand_desired_geom_rev =
                voxel_demand->desired_geom_rev;
            record.renderer_pixel_voxel_chunk_demand_desired_light_rev =
                voxel_demand->desired_light_rev;
            record.renderer_pixel_voxel_chunk_attempt_id =
                voxel_demand->has_active_attempt
                    ? voxel_demand->active_attempt_id
                    : 0;
            record.renderer_pixel_voxel_chunk_has_settled_light =
                voxel_demand->has_settled_light ? 1u : 0u;
            record.renderer_pixel_voxel_chunk_settled_light_rev =
                voxel_demand->settled_light_rev;
          }
          record.renderer_pixel_voxel_chunk_defer_until_lit =
              cache.IsDeferMeshUntilLit(voxel_chunk) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_soft_defer_held =
              cache.IsSoftDeferHeld(voxel_chunk) ? 1u : 0u;
          // Compare the voxel witness against the opaque depth snapshot only.
          // Transparent surfaces are drawn after that snapshot and may cover
          // the pixel without appearing in opaque_hit_distance, so this flag
          // is only an opaque-depth mismatch candidate until transparent
          // coverage (or another nearer surface) has been ruled out.
          record.renderer_pixel_voxel_ray_gap =
              opaque_hit_distance < 0.0f ||
                      opaque_hit_distance > voxel_witness.distance + 0.75f
                  ? 1u
                  : 0u;
        }
      }
      if (camera_ray.segment_distance > 0.0f)
      {
        const glm::vec3 near_point = camera_ray.near_origin;
        const glm::vec3 ray =
            camera_ray.direction * camera_ray.segment_distance;
        if (std::abs(ray.y) > 1e-6f)
        {
          const float t = (probe_plane_y - near_point.y) / ray.y;
          if (t >= 0.0f && t <= 1.0f)
          {
            const glm::vec3 surface_point = near_point + ray * t;
            record.renderer_pixel_surface_valid = 1;
            record.renderer_pixel_surface_x = surface_point.x;
            record.renderer_pixel_surface_y = surface_point.y;
            record.renderer_pixel_surface_z = surface_point.z;
            const glm::ivec3 surface_cell(
                static_cast<int>(std::floor(surface_point.x)),
                static_cast<int>(std::floor(surface_point.y)),
                static_cast<int>(std::floor(surface_point.z)));
            const glm::ivec3 surface_chunk =
                UChunkManager::WorldToChunk(surface_cell);
            record.cx = surface_chunk.x;
            record.cy = surface_chunk.y;
            record.cz = surface_chunk.z;
            record.renderer_pixel_fluid_chunk_render_ready =
                world.IsChunkSliceRenderReady(surface_chunk) ? 1u : 0u;

            // Snapshot the exact ray-mapped slice lifecycle beside its pixel
            // color. This makes a transient dark sample useful: it can be
            // joined to the source chunk's current mesh/light/demand versions
            // without borrowing state from a neighboring MDI candidate.
            const UChunk *surface_chunk_data =
                world.GetBlockWorld().GetChunkManager().GetChunk(surface_chunk);
            if (surface_chunk_data)
            {
              record.non_air_blocks = surface_chunk_data->GetNonAirCount();
              record.incarnation = surface_chunk_data->GetIncarnation();
              record.chunk_content_revision =
                  surface_chunk_data->GetContentRevision();
              record.field_light_rev =
                  surface_chunk_data->GetLightFieldRevision();
            }
            record.mesh_revision = cache.GetChunkMeshRevision(surface_chunk);
            const MeshPublishRevs pixel_published =
                cache.GetMeshPublishRevs(surface_chunk);
            record.published_geom_rev = pixel_published.geom_rev;
            record.published_light_rev = pixel_published.light_rev;
            record.meshed_light_rev =
                cache.GetMeshedLightRevision(surface_chunk);
            record.draw_gate_ready =
                world.IsChunkSliceRenderReady(surface_chunk) ? 1u : 0u;
            const bool pixel_drawable =
                cache.HasDrawableGreedyMesh(surface_chunk);
            const bool pixel_satisfying =
                cache.HasMeshSatisfyingColumnReady(surface_chunk);
            const bool pixel_live_gpu = cache.HasLiveGpuDraw(surface_chunk);
            const bool pixel_fully_dark =
                cache.ChunkHasFullyDarkFace(surface_chunk);
            const bool pixel_lit_drawable =
                cache.ChunkHasLitDrawableFace(surface_chunk);
            const bool pixel_stale_dark =
                pixel_fully_dark && !pixel_lit_drawable &&
                cache.ChunkHasStaleDarkFaces(surface_chunk,
                                             world.GetBlockWorld());
            const bool pixel_dirty = cache.IsChunkMeshDirty(surface_chunk);
            const bool pixel_mesh_inflight =
                cache.HasInflightMeshBuild(surface_chunk);
            const bool pixel_gpu_pending =
                cache.IsPendingGpuApply(surface_chunk);
            const bool pixel_gpu_extract =
                cache.IsGpuExtractInFlight(surface_chunk);
            const bool pixel_gpu_queued =
                cache.IsPendingGpuQueued(surface_chunk);
            const bool pixel_gpu_kicked =
                cache.IsPendingGpuKickedOrDispatched(surface_chunk);
            const glm::ivec2 surface_column(surface_chunk.x, surface_chunk.z);
            const bool pixel_pending_light =
                world.IsPendingLightBeforeMesh(surface_column);
            const bool pixel_async_relight =
                world.IsAsyncRelightColumnInFlight(surface_column);
            const bool pixel_sticky_remesh =
                world.IsColumnStickyRemesh(surface_column);
            const bool pixel_repair_progress =
                world.ColumnHasRepairProgress(surface_column);
            const ColumnRenderableState pixel_column_state =
                world.GetColumnRenderableState(surface_column);
            record.renderer_gate_flags =
                (pixel_drawable ? (1u << 0) : 0u) |
                (pixel_satisfying ? (1u << 1) : 0u) |
                (pixel_live_gpu ? (1u << 2) : 0u) |
                (pixel_fully_dark ? (1u << 3) : 0u) |
                (pixel_lit_drawable ? (1u << 4) : 0u) |
                (pixel_stale_dark ? (1u << 5) : 0u) |
                (pixel_dirty ? (1u << 6) : 0u) |
                (pixel_mesh_inflight ? (1u << 7) : 0u) |
                (pixel_gpu_pending ? (1u << 8) : 0u) |
                (pixel_gpu_extract ? (1u << 9) : 0u) |
                (pixel_gpu_queued ? (1u << 10) : 0u) |
                (pixel_gpu_kicked ? (1u << 11) : 0u) |
                (pixel_pending_light ? (1u << 12) : 0u) |
                (pixel_async_relight ? (1u << 13) : 0u) |
                (pixel_sticky_remesh ? (1u << 14) : 0u) |
                (pixel_repair_progress ? (1u << 15) : 0u) |
                (pixel_column_state.draw_ok ? (1u << 16) : 0u) |
                (pixel_column_state.has_repair_ticket ? (1u << 17) : 0u);
            const ChunkRenderDemandRecord *pixel_demand =
                world.GetRenderDemandStore().Find(surface_chunk);
            const bool pixel_demand_identity_current =
                pixel_demand && surface_chunk_data &&
                pixel_demand->incarnation ==
                    surface_chunk_data->GetIncarnation();
            const uint64_t pixel_field_light_rev =
                surface_chunk_data ? surface_chunk_data->GetLightFieldRevision()
                                   : 0;
            const bool pixel_demand_light_current =
                !pixel_demand || (pixel_demand_identity_current &&
                                  pixel_demand->desired_light_rev <=
                                      pixel_demand->published_light_rev);
            const bool pixel_settled_light_current =
                pixel_demand_identity_current &&
                world.HasCurrentChunkSliceLightSettlement(surface_chunk);
            const bool pixel_current_dark_image = CurrentDarkSliceImageMayDraw(
                pixel_fully_dark, pixel_settled_light_current, pixel_stale_dark,
                pixel_demand_light_current, pixel_field_light_rev,
                pixel_published.light_rev, record.meshed_light_rev);
            record.renderer_gate_flags |=
                (pixel_demand && pixel_demand->has_settled_light ? (1u << 18)
                                                                 : 0u) |
                (pixel_settled_light_current ? (1u << 19) : 0u) |
                (pixel_demand_light_current ? (1u << 20) : 0u) |
                (pixel_current_dark_image ? (1u << 21) : 0u) |
                (world.ShouldDrawProvisionalLightPreview(surface_chunk)
                     ? (1u << 22)
                     : 0u);
            if (pixel_demand)
            {
              record.world_epoch = pixel_demand->world_epoch;
              record.demand_incarnation = pixel_demand->incarnation;
              record.attempt_id = pixel_demand->has_active_attempt
                                      ? pixel_demand->active_attempt_id
                                      : 0;
              record.desired_geom_rev = pixel_demand->desired_geom_rev;
              record.desired_light_rev = pixel_demand->desired_light_rev;
              record.desired_coverage_gen = pixel_demand->desired_coverage_gen;
              record.demand_published_geom_rev =
                  pixel_demand->published_geom_rev;
              record.demand_published_light_rev =
                  pixel_demand->published_light_rev;
              record.demand_published_coverage_gen =
                  pixel_demand->published_coverage_gen;
              record.settled_light_rev = pixel_demand->settled_light_rev;
              record.has_settled_light =
                  pixel_demand->has_settled_light ? 1u : 0u;
              record.active_stage =
                  static_cast<uint8_t>(pixel_demand->active_stage);
              const double demand_now_ms = VisualObligationNowMs();
              if (pixel_demand->has_active_attempt &&
                  pixel_demand->attempt_created_ms > 0.0)
              {
                record.demand_attempt_age_ms = std::max(
                    0.0, demand_now_ms - pixel_demand->attempt_created_ms);
              }
              if (pixel_demand->has_active_attempt &&
                  pixel_demand->last_progress_ms > 0.0)
              {
                record.demand_progress_age_ms = std::max(
                    0.0, demand_now_ms - pixel_demand->last_progress_ms);
              }
            }
            record.renderer_gpu_resident_marker =
                cache.QueryGreedyGpuResident(surface_chunk) ? 1u : 0u;
            record.renderer_gpu_slot_quad_count = static_cast<uint32_t>(
                std::max(0, cache.QueryGreedyGpuQuadCount(surface_chunk)));

            // Tie the sampled screen ray to the CPU source vertices for the
            // exact fluid chunk slice under that ray. This distinguishes
            // chunk-local vertex-light/material differences from missing
            // transparent fragments in neighboring chunks.
            float source_sky_min = std::numeric_limits<float>::infinity();
            float source_sky_max = -std::numeric_limits<float>::infinity();
            float source_block_min = std::numeric_limits<float>::infinity();
            float source_block_max = -std::numeric_limits<float>::infinity();
            GreedyVertexLightMatch fluid_vertex_light{};
            for (const GreedyBatchRef &ref : transparent_refs)
            {
              if (ref.chunkCoord != surface_chunk ||
                  world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                      BlockRenderStyle::Fluid)
              {
                continue;
              }
              ++record.renderer_pixel_fluid_raw_ref_count;
              const GreedyMeshBatch *source = cache.TryGetGreedyBatch(ref);
              if (!source)
              {
                continue;
              }
              for (size_t index = 0; index + 2u < source->indices.size();
                   index += 3u)
              {
                const uint32_t ia = source->indices[index];
                const uint32_t ib = source->indices[index + 1u];
                const uint32_t ic = source->indices[index + 2u];
                if (ia >= source->vertices.size() ||
                    ib >= source->vertices.size() ||
                    ic >= source->vertices.size())
                {
                  continue;
                }
                const float prior_triangle_distance =
                    fluid_vertex_light.distance;
                ConsiderGreedyVertexLightTriangle(
                    surface_point, *source, source->vertices[ia],
                    source->vertices[ib], source->vertices[ic],
                    fluid_vertex_light, /*required_face_index=*/-1);
                if (fluid_vertex_light.distance < prior_triangle_distance)
                {
                  record.renderer_pixel_fluid_source_batch_index =
                      static_cast<int32_t>(ref.batchIndex);
                }
              }
              const auto texture_it =
                  textures.find(static_cast<size_t>(source->blockId));
              if (record.renderer_mdi_first_block_id == 0xffffu)
              {
                record.renderer_mdi_first_block_id =
                    static_cast<uint16_t>(source->blockId);
                record.renderer_texture_ready =
                    texture_it != textures.end() &&
                            texture_it->second.GetTextureId() != 0
                        ? 1u
                        : 0u;
              }
              for (const GreedyMeshVertex &vertex : source->vertices)
              {
                const int face = static_cast<int>(vertex.faceIndex + 0.5f);
                if (face < 0 || face >= 6)
                {
                  continue;
                }
                record.renderer_source_face_mask |=
                    static_cast<uint8_t>(1u << face);
                if (face != 4)
                {
                  continue;
                }
                ++record.renderer_source_vertex_count;
                if (vertex.lightPreview > 0.5f)
                {
                  ++record.renderer_source_light_preview_vertices;
                }
                source_sky_min = std::min(source_sky_min, vertex.skyLight);
                source_sky_max = std::max(source_sky_max, vertex.skyLight);
                source_block_min =
                    std::min(source_block_min, vertex.blockLight);
                source_block_max =
                    std::max(source_block_max, vertex.blockLight);
              }
            }
            for (const GreedyBatchRef &ref : ready_transparent_refs)
            {
              if (ref.chunkCoord != surface_chunk ||
                  world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                      BlockRenderStyle::Fluid)
              {
                continue;
              }
              ++record.renderer_pixel_fluid_ready_ref_count;
              if (fluid_vertex_light.valid &&
                  ref.blockId == fluid_vertex_light.block_id)
              {
                record.renderer_pixel_ready_fluid_triangle_match = 1;
              }
            }
            if (record.renderer_source_vertex_count > 0)
            {
              record.renderer_source_top_face_quads =
                  record.renderer_source_vertex_count / 4u;
              record.renderer_source_index_count =
                  record.renderer_source_top_face_quads * 6u;
              record.renderer_source_sky_light_min = source_sky_min;
              record.renderer_source_sky_light_max = source_sky_max;
              record.renderer_source_block_light_min = source_block_min;
              record.renderer_source_block_light_max = source_block_max;
            }
            if (std::isfinite(fluid_vertex_light.distance))
            {
              record.renderer_pixel_fluid_triangle_match =
                  fluid_vertex_light.valid ? 1u : 0u;
              record.renderer_pixel_fluid_triangle_distance =
                  fluid_vertex_light.distance;
              record.renderer_pixel_fluid_face_index =
                  fluid_vertex_light.face_index;
              record.renderer_pixel_fluid_block_id =
                  static_cast<int32_t>(fluid_vertex_light.block_id);
              record.renderer_pixel_fluid_sky_light = fluid_vertex_light.sky;
              record.renderer_pixel_fluid_block_light =
                  fluid_vertex_light.block;
              record.renderer_pixel_fluid_light_preview =
                  fluid_vertex_light.preview;
              record.renderer_pixel_fluid_wetness = fluid_vertex_light.wetness;
              // PERF holes: record the cell the fluid face is drawn against
              // (one step out of the water along the face normal) — the
              // mesher-vs-voxel-world resolution disagreement attribution.
              if (fluid_vertex_light.face_index >= 0 &&
                  fluid_vertex_light.face_index < 6)
              {
                const glm::vec3 face_normal = glm::vec3(
                    ChunkMeshFaceNeighborDelta(fluid_vertex_light.face_index));
                const glm::vec3 neighbor_pos =
                    fluid_vertex_light.surface + face_normal * 0.5f;
                const glm::ivec3 neighbor_cell = UChunkManager::WorldToChunk(
                    glm::ivec3(glm::floor(neighbor_pos)));
                if (const UChunk *neighbor_chunk =
                        world.GetBlockWorld().GetChunkManager().GetChunk(
                            neighbor_cell))
                {
                  const glm::ivec3 neighbor_local = UChunkManager::WorldToLocal(
                      glm::ivec3(glm::floor(neighbor_pos)));
                  record.renderer_pixel_fluid_face_neighbor_block =
                      static_cast<int32_t>(
                          neighbor_chunk->GetBlockLocal(neighbor_local));
                  record.renderer_pixel_fluid_face_fluid_packed =
                      static_cast<int32_t>(PackFluidCellState(
                          neighbor_chunk->GetFluidLocal(neighbor_local)));
                }
              }
            }

            const uint32_t pretransparent_rgba =
                record.renderer_pixel_pretransparent_rgba;
            const uint32_t pretransparent_red =
                (pretransparent_rgba >> 24u) & 0xffu;
            const uint32_t pretransparent_green =
                (pretransparent_rgba >> 16u) & 0xffu;
            const uint32_t pretransparent_blue =
                (pretransparent_rgba >> 8u) & 0xffu;
            const bool transparent_pass_changed_pixel =
                red != pretransparent_red || green != pretransparent_green ||
                blue != pretransparent_blue;
            const bool mapped_fluid_surface_candidate =
                record.renderer_source_top_face_quads > 0u ||
                transparent_pass_changed_pixel;
            if (mapped_fluid_surface_candidate &&
                record.renderer_mdi_first_block_id != 0xffffu &&
                payload_checked_chunks.size() < 3u &&
                payload_checked_chunks.insert(surface_chunk).second)
            {
              record.renderer_pixel_fluid_mdi_probe_checked = 1;
              const BlockId source_block =
                  record.renderer_pixel_fluid_block_id >= 0
                      ? static_cast<BlockId>(
                            record.renderer_pixel_fluid_block_id)
                      : static_cast<BlockId>(
                            record.renderer_mdi_first_block_id);
              const GreedyMeshBatch *source_batch = nullptr;
              const GreedyGpuBatch *gpu_batch = nullptr;
              size_t gpu_batch_index = 0;
              const GreedyGpuBatch *fallback_gpu_batch = nullptr;
              size_t fallback_gpu_batch_index = 0;
              for (size_t i = 0; i < mdi_transparent_pass.batches.size(); ++i)
              {
                const GreedyGpuBatch &candidate =
                    mdi_transparent_pass.batches[i];
                if (candidate.chunkCoord != surface_chunk ||
                    candidate.blockId != source_block ||
                    candidate.indexCountGl <= 0)
                {
                  continue;
                }
                if (fallback_gpu_batch == nullptr)
                {
                  fallback_gpu_batch = &candidate;
                  fallback_gpu_batch_index = i;
                }
                for (const GreedyBatchRef &ref : transparent_refs)
                {
                  if (ref.chunkCoord != surface_chunk ||
                      ref.batchIndex != candidate.batchIndex ||
                      ref.blockId != source_block ||
                      world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                          BlockRenderStyle::Fluid)
                  {
                    continue;
                  }
                  source_batch = cache.TryGetGreedyBatch(ref);
                  if (!source_batch)
                  {
                    continue;
                  }
                  record.renderer_pixel_fluid_source_batch_index =
                      static_cast<int32_t>(ref.batchIndex);
                  gpu_batch = &candidate;
                  gpu_batch_index = i;
                  break;
                }
                if (gpu_batch != nullptr)
                {
                  break;
                }
              }
              if (gpu_batch == nullptr && fallback_gpu_batch != nullptr)
              {
                gpu_batch = fallback_gpu_batch;
                gpu_batch_index = fallback_gpu_batch_index;
              }
              if (source_batch)
              {
                record.renderer_pixel_fluid_source_vertex_count =
                    static_cast<uint32_t>(source_batch->vertices.size());
                record.renderer_pixel_fluid_source_index_count =
                    static_cast<uint32_t>(source_batch->indices.size());
              }

              if (gpu_batch)
              {
                record.renderer_pixel_fluid_gpu_vertex_count =
                    gpu_batch->vertexCount;
                record.renderer_pixel_fluid_gpu_index_count =
                    gpu_batch->indexCount;
                record.renderer_pixel_fluid_gpu_index_count_gl =
                    static_cast<uint32_t>(std::max(gpu_batch->indexCountGl, 0));
                record.renderer_pixel_fluid_gpu_batch_index =
                    static_cast<int32_t>(gpu_batch->batchIndex);
                record.renderer_pixel_fluid_gpu_batch_vector_index =
                    static_cast<int32_t>(gpu_batch_index);
                record.renderer_pixel_fluid_gpu_vbo_byte_offset =
                    static_cast<uint64_t>(gpu_batch->vboByteOffset);
                record.renderer_pixel_fluid_gpu_ebo_byte_offset =
                    static_cast<uint64_t>(gpu_batch->eboByteOffset);
                record.renderer_pixel_fluid_gpu_compact_active =
                    mdi_transparent_pass.GpuCompactActive ? 1u : 0u;
                record.renderer_mdi_resident_pass_flags |= 1u << 2;
                record.renderer_mdi_command_count = 1;
                record.renderer_mdi_index_count =
                    static_cast<uint32_t>(gpu_batch->indexCountGl);
                if (gpu_batch->drawInstanceCount > 0)
                {
                  record.renderer_mdi_visible_pass_flags |= 1u << 2;
                  record.renderer_mdi_visible_command_count = 1;
                  record.renderer_mdi_visible_index_count =
                      static_cast<uint32_t>(gpu_batch->indexCountGl);
                }
                record.renderer_mdi_first_block_id =
                    static_cast<uint16_t>(gpu_batch->blockId);
                record.renderer_mdi_payload_flags |= 1u << 0;
                if (gpu_batch->pooled)
                {
                  record.renderer_mdi_payload_flags |= 1u << 1;
                }
                if (source_batch)
                {
                  record.renderer_pixel_fluid_payload_check_attempted = 1;
                  record.renderer_mdi_payload_flags |= 1u << 2;
                  const bool vertex_count_matches =
                      gpu_batch->vertexCount == source_batch->vertices.size();
                  const bool index_count_matches =
                      gpu_batch->indexCount == source_batch->indices.size() &&
                      gpu_batch->indexCountGl ==
                          static_cast<GLsizei>(source_batch->indices.size());
                  record.renderer_pixel_fluid_vertex_count_matches =
                      vertex_count_matches ? 1u : 0u;
                  record.renderer_pixel_fluid_index_count_matches =
                      index_count_matches ? 1u : 0u;
                  const GLuint vertex_buffer =
                      gpu_batch->pooled ? mdi_transparent_pass.poolVbo
                                        : gpu_batch->vbo;
                  const GLuint index_buffer = gpu_batch->pooled
                                                  ? mdi_transparent_pass.poolEbo
                                                  : gpu_batch->ebo;
                  GLint old_copy_read_buffer = 0;
                  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,
                                &old_copy_read_buffer);
                  if (vertex_count_matches && vertex_buffer != 0 &&
                      !source_batch->vertices.empty())
                  {
                    std::vector<GreedyMeshVertex> gpu_vertices(
                        source_batch->vertices.size());
                    const GLintptr vertex_offset =
                        gpu_batch->pooled
                            ? static_cast<GLintptr>(gpu_batch->vboByteOffset)
                            : 0;
                    glBindBuffer(GL_COPY_READ_BUFFER, vertex_buffer);
                    GLint64 vertex_buffer_size = 0;
                    glGetBufferParameteri64v(GL_COPY_READ_BUFFER,
                                             GL_BUFFER_SIZE,
                                             &vertex_buffer_size);
                    record.renderer_pixel_fluid_gpu_vbo_buffer_bytes =
                        static_cast<uint64_t>(
                            std::max<GLint64>(vertex_buffer_size, 0));
                    const size_t vertex_read_bytes =
                        gpu_vertices.size() * sizeof(GreedyMeshVertex);
                    const bool vertex_readback_in_bounds =
                        vertex_offset >= 0 && vertex_buffer_size >= 0 &&
                        static_cast<uint64_t>(vertex_offset) <=
                            static_cast<uint64_t>(vertex_buffer_size) &&
                        vertex_read_bytes <=
                            static_cast<uint64_t>(vertex_buffer_size) -
                                static_cast<uint64_t>(vertex_offset);
                    if (vertex_readback_in_bounds)
                    {
                      glGetBufferSubData(
                          GL_COPY_READ_BUFFER, vertex_offset,
                          static_cast<GLsizeiptr>(vertex_read_bytes),
                          gpu_vertices.data());
                      record
                          .renderer_pixel_fluid_vertex_payload_readback_valid =
                          1;
                      if (std::memcmp(gpu_vertices.data(),
                                      source_batch->vertices.data(),
                                      vertex_read_bytes) == 0)
                      {
                        record.renderer_pixel_fluid_vertex_payload_matches = 1;
                        record.renderer_mdi_payload_flags |= 1u << 3;
                      }
                      else
                      {
                        const auto *gpu_bytes =
                            reinterpret_cast<const unsigned char *>(
                                gpu_vertices.data());
                        const auto *source_bytes =
                            reinterpret_cast<const unsigned char *>(
                                source_batch->vertices.data());
                        for (size_t byte = 0; byte < vertex_read_bytes; ++byte)
                        {
                          if (gpu_bytes[byte] != source_bytes[byte])
                          {
                            record
                                .renderer_pixel_fluid_vertex_payload_first_mismatch_byte =
                                static_cast<int32_t>(byte);
                            break;
                          }
                        }
                      }
                    }
                  }
                  if (index_count_matches && index_buffer != 0 &&
                      !source_batch->indices.empty())
                  {
                    std::vector<uint32_t> gpu_indices(
                        source_batch->indices.size());
                    const GLintptr index_offset =
                        gpu_batch->pooled
                            ? static_cast<GLintptr>(gpu_batch->eboByteOffset)
                            : 0;
                    glBindBuffer(GL_COPY_READ_BUFFER, index_buffer);
                    GLint64 index_buffer_size = 0;
                    glGetBufferParameteri64v(GL_COPY_READ_BUFFER,
                                             GL_BUFFER_SIZE,
                                             &index_buffer_size);
                    record.renderer_pixel_fluid_gpu_ebo_buffer_bytes =
                        static_cast<uint64_t>(
                            std::max<GLint64>(index_buffer_size, 0));
                    const size_t index_read_bytes =
                        gpu_indices.size() * sizeof(uint32_t);
                    const bool index_readback_in_bounds =
                        index_offset >= 0 && index_buffer_size >= 0 &&
                        static_cast<uint64_t>(index_offset) <=
                            static_cast<uint64_t>(index_buffer_size) &&
                        index_read_bytes <=
                            static_cast<uint64_t>(index_buffer_size) -
                                static_cast<uint64_t>(index_offset);
                    if (index_readback_in_bounds)
                    {
                      glGetBufferSubData(
                          GL_COPY_READ_BUFFER, index_offset,
                          static_cast<GLsizeiptr>(index_read_bytes),
                          gpu_indices.data());
                      record.renderer_pixel_fluid_index_payload_readback_valid =
                          1;
                      if (std::memcmp(gpu_indices.data(),
                                      source_batch->indices.data(),
                                      index_read_bytes) == 0)
                      {
                        record.renderer_pixel_fluid_index_payload_matches = 1;
                        record.renderer_mdi_payload_flags |= 1u << 4;
                      }
                      else
                      {
                        for (size_t index = 0; index < gpu_indices.size();
                             ++index)
                        {
                          if (gpu_indices[index] !=
                              source_batch->indices[index])
                          {
                            record
                                .renderer_pixel_fluid_index_payload_first_mismatch =
                                static_cast<int32_t>(index);
                            record
                                .renderer_pixel_fluid_index_payload_source_value =
                                source_batch->indices[index];
                            record
                                .renderer_pixel_fluid_index_payload_gpu_value =
                                gpu_indices[index];
                            break;
                          }
                        }
                      }
                    }
                  }
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               static_cast<GLuint>(old_copy_read_buffer));
                }

                if (gpu_batch->pooled &&
                    mdi_transparent_pass.GpuCompactActive &&
                    mdi_transparent_pass.IndirectCmdsBuffer != 0)
                {
                  DrawElementsIndirectCommand command{};
                  GLint old_copy_read_buffer = 0;
                  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,
                                &old_copy_read_buffer);
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               mdi_transparent_pass.IndirectCmdsBuffer);
                  glGetBufferSubData(
                      GL_COPY_READ_BUFFER,
                      static_cast<GLintptr>(gpu_batch_index * sizeof(command)),
                      static_cast<GLsizeiptr>(sizeof(command)), &command);
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               static_cast<GLuint>(old_copy_read_buffer));
                  record.renderer_mdi_command_flags |= 1u << 0;
                  record.renderer_mdi_command_instance_count =
                      command.instanceCount;
                  record.renderer_mdi_command_first_index = command.firstIndex;
                  record.renderer_mdi_command_base_vertex = command.baseVertex;
                  const uint32_t expected_first_index = static_cast<uint32_t>(
                      gpu_batch->eboByteOffset / sizeof(uint32_t));
                  const int32_t expected_base_vertex = static_cast<int32_t>(
                      gpu_batch->vboByteOffset / sizeof(GreedyMeshVertex));
                  if (command.count ==
                          static_cast<uint32_t>(gpu_batch->indexCountGl) &&
                      command.firstIndex == expected_first_index &&
                      command.baseVertex == expected_base_vertex &&
                      command.baseInstance ==
                          (mdi_transparent_pass.IndirectUsesLightRows
                               ? gpu_batch_index
                               : 0))
                  {
                    record.renderer_mdi_command_flags |= 1u << 1;
                  }
                  if (command.instanceCount == gpu_batch->drawInstanceCount)
                  {
                    record.renderer_mdi_command_flags |= 1u << 2;
                  }
                }
              }
            }
          }
        }
      }
      // Preserve the valid bit and pack seven bits of tile coverage in the
      // upper bits; FramePerfMonitor emits both as separate JSON fields.
      const uint8_t surface_valid =
          record.renderer_pixel_surface_valid != 0 ? 1u : 0u;
      record.renderer_pixel_surface_valid =
          static_cast<uint8_t>(surface_valid | (coverage7 << 1u));
      UJobStageTrace::NoteVisualBlack(record);
    }
  }
}

void NoteFrustumCoverageGaps(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UChunkMeshCache &cache, const Frustum &frustum,
    const glm::vec3 &camera_position,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_opaque_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    GreedyGpuPassCache &mdi_opaque_pass, GreedyGpuPassCache &mdi_cutout_pass,
    GreedyGpuPassCache &mdi_transparent_pass, UMdiVertexPoolStore *mdi_store,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace)
{
  if (!UJobStageTrace::VisualBlackTraceEnabled() || !opaque_capture.active)
  {
    return;
  }
  const uint64_t frame_epoch = world.GetStreamingFrameEpoch();
  // GPU compact culling keeps the SSBO result on-device and leaves the CPU
  // mirror stale. On this opt-in diagnostic sample only, read back visibility
  // so the trace reports the command that was actually submitted this frame.
  if (mdi_store)
  {
    mdi_store->SyncCompactVisToCpu(mdi_opaque_pass);
    mdi_store->SyncCompactVisToCpu(mdi_cutout_pass);
    mdi_store->SyncCompactVisToCpu(mdi_transparent_pass);
  }
  CaptureTransparentPixelProbe(
      world, fog_pass, *g_probe_fluid_map, cache, opaque_refs, transparent_refs,
      ready_transparent_refs, mdi_opaque_pass, mdi_cutout_pass,
      mdi_transparent_pass, textures, view_projection, view, projection,
      camera_position, frame_epoch, opaque_capture, packed_draw_trace);

  std::unordered_set<glm::ivec3, IVec3Hash> draw_refs;
  draw_refs.reserve(opaque_refs.size() + transparent_refs.size() +
                    cache.GetGpuPackedOpaqueRefs().size() +
                    cache.GetGpuPackedTransparentRefs().size());
  std::unordered_set<glm::ivec3, IVec3Hash> cpu_refs;
  cpu_refs.reserve(opaque_refs.size() + transparent_refs.size());
  for (const GreedyBatchRef &ref : opaque_refs)
  {
    draw_refs.insert(ref.chunkCoord);
    cpu_refs.insert(ref.chunkCoord);
  }
  std::unordered_set<glm::ivec3, IVec3Hash> ready_refs;
  ready_refs.reserve(ready_opaque_refs.size() + ready_transparent_refs.size());
  for (const GreedyBatchRef &ref : ready_opaque_refs)
  {
    ready_refs.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : ready_transparent_refs)
  {
    ready_refs.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : transparent_refs)
  {
    draw_refs.insert(ref.chunkCoord);
    cpu_refs.insert(ref.chunkCoord);
  }
  std::unordered_set<glm::ivec3, IVec3Hash> packed_refs;
  packed_refs.reserve(cache.GetGpuPackedOpaqueRefs().size() +
                      cache.GetGpuPackedTransparentRefs().size());
  const glm::ivec3 camera_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(camera_position.x)),
                 static_cast<int>(std::floor(camera_position.y)),
                 static_cast<int>(std::floor(camera_position.z))));
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedOpaqueRefs())
  {
    if (std::max(std::abs(ref.chunkCoord.x - camera_chunk.x),
                 std::abs(ref.chunkCoord.z - camera_chunk.z)) >
        kPackedNearHoriz)
    {
      continue;
    }
    draw_refs.insert(ref.chunkCoord);
    packed_refs.insert(ref.chunkCoord);
    if (world.IsChunkSliceRenderReady(ref.chunkCoord))
    {
      ready_refs.insert(ref.chunkCoord);
    }
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedTransparentRefs())
  {
    draw_refs.insert(ref.chunkCoord);
    packed_refs.insert(ref.chunkCoord);
    if (world.IsChunkSliceRenderReady(ref.chunkCoord))
    {
      ready_refs.insert(ref.chunkCoord);
    }
  }

  struct PeakTarget
  {
    glm::ivec3 coord{0};
    uint8_t sample_kind{0};
  };
  struct Candidate
  {
    glm::ivec3 coord{0};
    // 1=no drawable mesh, 2=drawable mesh missing from CPU/packed refs,
    // 3=CPU/packed ref rejected by render-ready gate, 4=ready ref sampled to
    // inspect its actual MDI command after culling.
    uint8_t state{0};
    uint8_t peak_kind{0};
    bool drawable{false};
    bool exact_frustum{false};
    bool resident{true};
    float distance_sq{0.0f};
  };
  std::vector<Candidate> candidates;
  candidates.reserve(64);
  auto &chunks = world.GetBlockWorld().GetChunkManager();
  uint32_t resident_non_air_chunk_count = 0;
  uint32_t exact_frustum_candidate_count = 0;

  struct PeakFrustumSummary
  {
    const Frustum *frustum{nullptr};
    const glm::vec3 *camera_position{nullptr};
    std::vector<PeakTarget> targets;
    uint16_t no_drawable_count{0};
    uint16_t no_drawable_in_view_count{0};
    uint16_t unowned_count{0};
    uint16_t unowned_in_view_count{0};
  } peak_frustum_summary{&frustum, &camera_position};
  const auto count_peak_frustum_membership =
      [](const VisualBlackTraceRecord &peak, void *opaque)
  {
    auto *summary = static_cast<PeakFrustumSummary *>(opaque);
    if (!summary || !summary->frustum || !summary->camera_position)
    {
      return;
    }
    const glm::ivec3 coord(peak.cx, peak.cy, peak.cz);
    const bool in_exact_frustum = summary->frustum->IntersectsAABB(
        ChunkAABBMin(coord), ChunkAABBMax(coord), *summary->camera_position);
    if (peak.sample_kind == 12)
    {
      ++summary->no_drawable_count;
      summary->no_drawable_in_view_count += in_exact_frustum;
    }
    else if (peak.sample_kind == 13)
    {
      ++summary->unowned_count;
      summary->unowned_in_view_count += in_exact_frustum;
    }
    const auto existing = std::find_if(
        summary->targets.begin(), summary->targets.end(),
        [&](const PeakTarget &target) { return target.coord == coord; });
    if (existing == summary->targets.end())
    {
      summary->targets.push_back({coord, peak.sample_kind});
    }
    else if (existing->sample_kind != 12 && peak.sample_kind == 12)
    {
      existing->sample_kind = peak.sample_kind;
    }
  };
  UJobStageTrace::ForEachCameraBandPeakTraceForFrame(
      frame_epoch, count_peak_frustum_membership, &peak_frustum_summary);

  chunks.ForEachChunk(
      [&](const UChunk &chunk)
      {
        if (chunk.IsAirOnly() || chunk.GetNonAirCount() == 0)
        {
          return;
        }
        ++resident_non_air_chunk_count;
        const glm::ivec3 coord = chunk.GetCoord();
        // This probe answers whether geometry is actually inside the camera
        // clip volume. The runtime chunk culler intentionally skips
        // near/top/bottom planes and may admit by distance, which is useful for
        // avoiding false negatives in draw submission but too permissive for a
        // visual-gap census.
        const bool exact_frustum = frustum.IntersectsAABB(
            ChunkAABBMin(coord), ChunkAABBMax(coord), camera_position);
        const auto peak_target = std::find_if(
            peak_frustum_summary.targets.begin(),
            peak_frustum_summary.targets.end(),
            [&](const PeakTarget &target) { return target.coord == coord; });
        const uint8_t peak_kind =
            peak_target == peak_frustum_summary.targets.end()
                ? 0u
                : peak_target->sample_kind;
        if (!exact_frustum && peak_kind == 0)
        {
          return;
        }
        if (exact_frustum)
        {
          ++exact_frustum_candidate_count;
        }
        const bool drawable = cache.HasDrawableGreedyMesh(coord);
        const glm::vec3 center =
            (ChunkAABBMin(coord) + ChunkAABBMax(coord)) * 0.5f;
        const bool in_draw_refs = draw_refs.count(coord) != 0;
        const bool in_ready_refs = ready_refs.count(coord) != 0;
        const uint8_t state = in_ready_refs  ? 4u
                              : in_draw_refs ? 3u
                              : drawable     ? 2u
                                             : 1u;
        candidates.push_back(
            {coord, state, peak_kind, drawable, exact_frustum, true,
             glm::dot(center - camera_position, center - camera_position)});
      });
  for (const PeakTarget &target : peak_frustum_summary.targets)
  {
    const bool already_added = std::any_of(
        candidates.begin(), candidates.end(), [&](const Candidate &candidate)
        { return candidate.coord == target.coord; });
    if (already_added)
    {
      continue;
    }
    const glm::vec3 center =
        (ChunkAABBMin(target.coord) + ChunkAABBMax(target.coord)) * 0.5f;
    candidates.push_back(
        {target.coord, 0u, target.sample_kind, false,
         frustum.IntersectsAABB(ChunkAABBMin(target.coord),
                                ChunkAABBMax(target.coord), camera_position),
         false, glm::dot(center - camera_position, center - camera_position)});
  }

  constexpr size_t kMaxFrustumCoverageTraces = 12;
  constexpr size_t kMaxFrustumCoverageTracesPerState = 3;
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            { return a.distance_sq < b.distance_sq; });
  // Keep nearest examples from each pipeline failure stage. Without this
  // quota, many draw-list gate rejects could starve samples where non-air
  // voxel data has no drawable mesh at all.
  std::array<size_t, 5> sampled_per_state{};
  std::vector<Candidate> sampled_candidates;
  sampled_candidates.reserve(kMaxFrustumCoverageTraces +
                             peak_frustum_summary.targets.size());
  size_t sampled_peak_target_count = 0;
  for (const Candidate &candidate : candidates)
  {
    if (candidate.peak_kind == 0)
    {
      continue;
    }
    sampled_candidates.push_back(candidate);
    ++sampled_peak_target_count;
  }
  for (const Candidate &candidate : candidates)
  {
    if (candidate.peak_kind != 0)
    {
      continue;
    }
    if (candidate.state == 0 || candidate.state >= sampled_per_state.size())
    {
      continue;
    }
    size_t &state_count = sampled_per_state[candidate.state];
    if (state_count >= kMaxFrustumCoverageTracesPerState)
    {
      continue;
    }
    ++state_count;
    sampled_candidates.push_back(candidate);
    if (sampled_candidates.size() - sampled_peak_target_count >=
        kMaxFrustumCoverageTraces)
    {
      break;
    }
  }
  const size_t sampled_generic_candidate_count =
      sampled_candidates.size() - sampled_peak_target_count;
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());

  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const auto fill_projected_screen_rect =
      [&](const glm::ivec3 &coord, VisualBlackTraceRecord &record)
  {
    record.renderer_viewport_width = viewport[2];
    record.renderer_viewport_height = viewport[3];
    const glm::vec3 aabb_min = ChunkAABBMin(coord);
    const glm::vec3 aabb_max = ChunkAABBMax(coord);
    float min_ndc_x = std::numeric_limits<float>::max();
    float min_ndc_y = std::numeric_limits<float>::max();
    float max_ndc_x = std::numeric_limits<float>::lowest();
    float max_ndc_y = std::numeric_limits<float>::lowest();
    for (int corner = 0; corner < 8; ++corner)
    {
      const glm::vec3 point((corner & 1) ? aabb_max.x : aabb_min.x,
                            (corner & 2) ? aabb_max.y : aabb_min.y,
                            (corner & 4) ? aabb_max.z : aabb_min.z);
      const glm::vec4 clip = view_projection * glm::vec4(point, 1.0f);
      if (!(clip.w > 1.0e-5f))
      {
        continue;
      }
      const float ndc_x = clip.x / clip.w;
      const float ndc_y = clip.y / clip.w;
      if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y))
      {
        continue;
      }
      ++record.renderer_projected_corner_count;
      min_ndc_x = std::min(min_ndc_x, ndc_x);
      min_ndc_y = std::min(min_ndc_y, ndc_y);
      max_ndc_x = std::max(max_ndc_x, ndc_x);
      max_ndc_y = std::max(max_ndc_y, ndc_y);
    }
    if (record.renderer_projected_corner_count == 0 || viewport[2] <= 0 ||
        viewport[3] <= 0 || max_ndc_x < -1.0f || min_ndc_x > 1.0f ||
        max_ndc_y < -1.0f || min_ndc_y > 1.0f)
    {
      return;
    }
    min_ndc_x = std::clamp(min_ndc_x, -1.0f, 1.0f);
    max_ndc_x = std::clamp(max_ndc_x, -1.0f, 1.0f);
    min_ndc_y = std::clamp(min_ndc_y, -1.0f, 1.0f);
    max_ndc_y = std::clamp(max_ndc_y, -1.0f, 1.0f);
    record.renderer_projected_screen_min_x =
        viewport[0] +
        static_cast<int>(std::floor((min_ndc_x * 0.5f + 0.5f) * viewport[2]));
    record.renderer_projected_screen_max_x =
        viewport[0] +
        static_cast<int>(std::ceil((max_ndc_x * 0.5f + 0.5f) * viewport[2]));
    // Captured PNG coordinates use a top-left origin.
    record.renderer_projected_screen_min_y =
        viewport[1] + static_cast<int>(std::floor(
                          (1.0f - (max_ndc_y * 0.5f + 0.5f)) * viewport[3]));
    record.renderer_projected_screen_max_y =
        viewport[1] + static_cast<int>(std::ceil(
                          (1.0f - (min_ndc_y * 0.5f + 0.5f)) * viewport[3]));
    record.renderer_projected_screen_rect_valid = 1u;
  };

  VisualBlackTraceRecord summary{};
  summary.sample_kind = 15;
  summary.focus_cx = focus.x;
  summary.focus_cz = focus.z;
  summary.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
  summary.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
  summary.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
  summary.frame_epoch = frame_epoch;
  summary.renderer_cpu_index_count = resident_non_air_chunk_count;
  summary.renderer_gpu_quad_count = exact_frustum_candidate_count;
  summary.renderer_mdi_command_count = static_cast<uint16_t>(
      std::min<size_t>(sampled_generic_candidate_count, 0xffffu));
  summary.renderer_mdi_visible_command_count =
      static_cast<uint16_t>(std::count_if(
          sampled_candidates.begin(), sampled_candidates.end(),
          [](const Candidate &candidate)
          { return candidate.peak_kind == 0 && candidate.drawable; }));
  summary.frustum_peak_no_drawable_slice_count =
      peak_frustum_summary.no_drawable_count;
  summary.frustum_peak_no_drawable_in_view_count =
      peak_frustum_summary.no_drawable_in_view_count;
  summary.frustum_peak_unowned_slice_count = peak_frustum_summary.unowned_count;
  summary.frustum_peak_unowned_in_view_count =
      peak_frustum_summary.unowned_in_view_count;
  summary.flags = opaque_capture.active ? 1u : 0u;
  UJobStageTrace::NoteVisualBlack(summary);

  for (const Candidate &candidate : sampled_candidates)
  {
    const glm::ivec3 coord = candidate.coord;
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      if (candidate.peak_kind != 0)
      {
        VisualBlackTraceRecord record{};
        record.sample_kind = 16;
        record.focus_state = candidate.state;
        record.camera_band_peak_kind = candidate.peak_kind;
        record.cx = coord.x;
        record.cy = coord.y;
        record.cz = coord.z;
        record.focus_cx = focus.x;
        record.focus_cz = focus.z;
        record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
        record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
        record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
        record.frame_epoch = frame_epoch;
        record.renderer_target_resident = 0u;
        record.renderer_exact_frustum_intersects =
            candidate.exact_frustum ? 1u : 0u;
        fill_projected_screen_rect(coord, record);
        UJobStageTrace::NoteVisualBlack(record);
      }
      continue;
    }
    const glm::ivec2 column(coord.x, coord.z);
    const bool in_draw_refs = draw_refs.count(coord) != 0;
    const bool in_cpu_refs = cpu_refs.count(coord) != 0;
    const bool in_packed_refs = packed_refs.count(coord) != 0;
    const bool satisfying = cache.HasMeshSatisfyingColumnReady(coord);
    const bool draw_ready = ready_refs.count(coord) != 0;
    const ColumnRenderableState column_state =
        world.GetColumnRenderableState(column);

    VisualBlackTraceRecord record{};
    record.sample_kind = candidate.peak_kind == 0 ? 8u : 16u;
    record.focus_state = candidate.state;
    record.camera_band_peak_kind = candidate.peak_kind;
    record.renderer_target_resident = 1u;
    record.renderer_exact_frustum_intersects =
        candidate.exact_frustum ? 1u : 0u;
    record.cx = coord.x;
    record.cy = coord.y;
    record.cz = coord.z;
    record.focus_cx = focus.x;
    record.focus_cz = focus.z;
    record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
    record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
    record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
    record.frame_epoch = frame_epoch;
    record.stable_published_face_debt =
        world.HasStablePublishedFaceDebt(coord) ? 1u : 0u;
    if (candidate.peak_kind != 0)
    {
      fill_projected_screen_rect(coord, record);
    }
    record.non_air_blocks = chunk->GetNonAirCount();
    record.chunk_content_revision = chunk->GetContentRevision();
    record.incarnation = chunk->GetIncarnation();
    record.mesh_revision = cache.GetChunkMeshRevision(coord);
    record.draw_gate_ready = draw_ready ? 1u : 0u;
    // Bit 0=drawable mesh, 1=column-satisfying mesh, 2=live GPU mesh,
    // 3=prepared CPU ref, 4=passed the render-ready gate, 5=GPU-packed ref.
    record.renderer_gate_flags =
        (candidate.drawable ? 1u : 0u) | (satisfying ? 1u << 1 : 0u) |
        (cache.HasLiveGpuDraw(coord) ? 1u << 2 : 0u) |
        (in_cpu_refs ? 1u << 3 : 0u) | (draw_ready ? 1u << 4 : 0u) |
        (in_packed_refs ? 1u << 5 : 0u);
    record.renderer_runtime_cull_visible =
        frustum.IntersectsChunkAABB(ChunkAABBMin(coord), ChunkAABBMax(coord),
                                    camera_position, cache.MaxCullDistance(),
                                    cache.UseHorizontalCullDistance())
            ? 1u
            : 0u;
    record.renderer_gpu_resident_marker =
        cache.QueryGreedyGpuResident(coord) ? 1u : 0u;
    record.renderer_gpu_slot_quad_count = static_cast<uint32_t>(
        std::max(0, cache.QueryGreedyGpuQuadCount(coord)));
    auto collect_mdi_state =
        [&](const GreedyGpuPassCache &pass, uint8_t pass_bit)
    {
      for (const GreedyGpuBatch &batch : pass.batches)
      {
        if (batch.chunkCoord != coord || batch.indexCountGl <= 0)
        {
          continue;
        }
        record.renderer_mdi_resident_pass_flags |= pass_bit;
        ++record.renderer_mdi_command_count;
        record.renderer_mdi_index_count +=
            static_cast<uint32_t>(batch.indexCountGl);
        if (record.renderer_mdi_first_block_id == 0xffffu)
        {
          record.renderer_mdi_first_block_id =
              static_cast<uint16_t>(batch.blockId);
        }
        if (batch.drawInstanceCount == 0)
        {
          continue;
        }
        record.renderer_mdi_visible_pass_flags |= pass_bit;
        ++record.renderer_mdi_visible_command_count;
        record.renderer_mdi_visible_index_count +=
            static_cast<uint32_t>(batch.indexCountGl);
      }
    };
    collect_mdi_state(mdi_opaque_pass, 1u << 0);
    collect_mdi_state(mdi_cutout_pass, 1u << 1);
    collect_mdi_state(mdi_transparent_pass, 1u << 2);
    if (candidate.peak_kind == 0 &&
        record.renderer_mdi_first_block_id != 0xffffu)
    {
      const auto texture_it = textures.find(
          static_cast<size_t>(record.renderer_mdi_first_block_id));
      record.renderer_texture_ready =
          texture_it != textures.end() && texture_it->second.GetTextureId() != 0
              ? 1u
              : 0u;

      bool has_source_vertex = false;
      const GreedyMeshBatch *source_batch = nullptr;
      auto collect_source_light = [&](const std::vector<GreedyBatchRef> &refs)
      {
        for (const GreedyBatchRef &ref : refs)
        {
          if (ref.chunkCoord != coord)
          {
            continue;
          }
          const GreedyMeshBatch *source = cache.TryGetGreedyBatch(ref);
          if (!source ||
              source->blockId !=
                  static_cast<BlockId>(record.renderer_mdi_first_block_id))
          {
            continue;
          }
          if (!source_batch)
          {
            source_batch = source;
          }
          record.renderer_source_index_count +=
              static_cast<uint32_t>(source->indices.size());
          record.renderer_source_vertex_count +=
              static_cast<uint32_t>(source->vertices.size());
          for (const GreedyMeshVertex &vertex : source->vertices)
          {
            const int face = static_cast<int>(vertex.faceIndex + 0.5f);
            if (face >= 0 && face < 6)
            {
              record.renderer_source_face_mask |=
                  static_cast<uint8_t>(1u << face);
              if (face == 4)
              {
                ++record.renderer_source_top_face_quads;
              }
            }
            if (vertex.lightPreview > 0.5f)
            {
              ++record.renderer_source_light_preview_vertices;
            }
            if (!has_source_vertex)
            {
              record.renderer_source_sky_light_min = vertex.skyLight;
              record.renderer_source_sky_light_max = vertex.skyLight;
              record.renderer_source_block_light_min = vertex.blockLight;
              record.renderer_source_block_light_max = vertex.blockLight;
              has_source_vertex = true;
            }
            else
            {
              record.renderer_source_sky_light_min = std::min(
                  record.renderer_source_sky_light_min, vertex.skyLight);
              record.renderer_source_sky_light_max = std::max(
                  record.renderer_source_sky_light_max, vertex.skyLight);
              record.renderer_source_block_light_min = std::min(
                  record.renderer_source_block_light_min, vertex.blockLight);
              record.renderer_source_block_light_max = std::max(
                  record.renderer_source_block_light_max, vertex.blockLight);
            }
          }
        }
      };
      collect_source_light(opaque_refs);
      collect_source_light(transparent_refs);
      // In GreedyMesher's convention face 4 is +Y and face 5 is -Y. Each
      // top-face quad contributes four source vertices. Store the actual
      // quad count rather than vertex count so the JSON is easy to compare.
      record.renderer_source_top_face_quads /= 4u;

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      const GreedyGpuPassCache *payload_pass = nullptr;
      const GreedyGpuBatch *payload_batch = nullptr;
      size_t payload_index = 0;
      auto find_payload_batch = [&](const GreedyGpuPassCache &pass)
      {
        for (size_t i = 0; i < pass.batches.size(); ++i)
        {
          const GreedyGpuBatch &batch = pass.batches[i];
          if (batch.chunkCoord == coord && batch.indexCountGl > 0 &&
              batch.blockId ==
                  static_cast<BlockId>(record.renderer_mdi_first_block_id))
          {
            payload_pass = &pass;
            payload_batch = &batch;
            payload_index = i;
            return true;
          }
        }
        return false;
      };
      find_payload_batch(mdi_opaque_pass) ||
          find_payload_batch(mdi_cutout_pass) ||
          find_payload_batch(mdi_transparent_pass);
      if (payload_pass && payload_batch)
      {
        record.renderer_mdi_payload_flags |= 1u << 0;
        if (payload_batch->pooled)
        {
          record.renderer_mdi_payload_flags |= 1u << 1;
        }
        if (source_batch)
        {
          record.renderer_mdi_payload_flags |= 1u << 2;
          const bool vertex_count_matches =
              payload_batch->vertexCount == source_batch->vertices.size();
          const bool index_count_matches =
              payload_batch->indexCount == source_batch->indices.size() &&
              payload_batch->indexCountGl ==
                  static_cast<GLsizei>(source_batch->indices.size());
          const GLuint vertex_buffer = payload_batch->pooled
                                           ? payload_pass->poolVbo
                                           : payload_batch->vbo;
          const GLuint index_buffer = payload_batch->pooled
                                          ? payload_pass->poolEbo
                                          : payload_batch->ebo;
          if (vertex_count_matches && vertex_buffer != 0 &&
              !source_batch->vertices.empty())
          {
            std::vector<GreedyMeshVertex> gpu_vertices(
                source_batch->vertices.size());
            const GLintptr vertex_offset =
                payload_batch->pooled
                    ? static_cast<GLintptr>(payload_batch->vboByteOffset)
                    : 0;
            GLint old_copy_read_buffer = 0;
            glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
            glBindBuffer(GL_COPY_READ_BUFFER, vertex_buffer);
            glGetBufferSubData(
                GL_COPY_READ_BUFFER, vertex_offset,
                static_cast<GLsizeiptr>(gpu_vertices.size() *
                                        sizeof(GreedyMeshVertex)),
                gpu_vertices.data());
            glBindBuffer(GL_COPY_READ_BUFFER,
                         static_cast<GLuint>(old_copy_read_buffer));
            if (std::memcmp(gpu_vertices.data(), source_batch->vertices.data(),
                            gpu_vertices.size() * sizeof(GreedyMeshVertex)) ==
                0)
            {
              record.renderer_mdi_payload_flags |= 1u << 3;
            }
          }
          if (index_count_matches && index_buffer != 0 &&
              !source_batch->indices.empty())
          {
            std::vector<uint32_t> gpu_indices(source_batch->indices.size());
            const GLintptr index_offset =
                payload_batch->pooled
                    ? static_cast<GLintptr>(payload_batch->eboByteOffset)
                    : 0;
            GLint old_copy_read_buffer = 0;
            glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
            glBindBuffer(GL_COPY_READ_BUFFER, index_buffer);
            glGetBufferSubData(
                GL_COPY_READ_BUFFER, index_offset,
                static_cast<GLsizeiptr>(gpu_indices.size() * sizeof(uint32_t)),
                gpu_indices.data());
            glBindBuffer(GL_COPY_READ_BUFFER,
                         static_cast<GLuint>(old_copy_read_buffer));
            if (std::memcmp(gpu_indices.data(), source_batch->indices.data(),
                            gpu_indices.size() * sizeof(uint32_t)) == 0)
            {
              record.renderer_mdi_payload_flags |= 1u << 4;
            }
          }
        }

        if (payload_batch->pooled && payload_pass->GpuCompactActive &&
            payload_pass->IndirectCmdsBuffer != 0)
        {
          DrawElementsIndirectCommand command{};
          GLint old_copy_read_buffer = 0;
          glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
          glBindBuffer(GL_COPY_READ_BUFFER, payload_pass->IndirectCmdsBuffer);
          glGetBufferSubData(
              GL_COPY_READ_BUFFER,
              static_cast<GLintptr>(payload_index * sizeof(command)),
              static_cast<GLsizeiptr>(sizeof(command)), &command);
          glBindBuffer(GL_COPY_READ_BUFFER,
                       static_cast<GLuint>(old_copy_read_buffer));
          record.renderer_mdi_command_flags |= 1u << 0;
          record.renderer_mdi_command_instance_count = command.instanceCount;
          record.renderer_mdi_command_first_index = command.firstIndex;
          record.renderer_mdi_command_base_vertex = command.baseVertex;
          const uint32_t expected_first_index = static_cast<uint32_t>(
              payload_batch->eboByteOffset / sizeof(uint32_t));
          const int32_t expected_base_vertex = static_cast<int32_t>(
              payload_batch->vboByteOffset / sizeof(GreedyMeshVertex));
          if (command.count ==
                  static_cast<uint32_t>(payload_batch->indexCountGl) &&
              command.firstIndex == expected_first_index &&
              command.baseVertex == expected_base_vertex &&
              command.baseInstance ==
                  (payload_pass->IndirectUsesLightRows ? payload_index : 0))
          {
            record.renderer_mdi_command_flags |= 1u << 1;
          }
          if (command.instanceCount == payload_batch->drawInstanceCount)
          {
            record.renderer_mdi_command_flags |= 1u << 2;
          }
        }
      }
#endif
    }
    record.renderer_column_reason = static_cast<uint8_t>(column_state.reason);
    record.renderer_column_draw_ok = column_state.draw_ok ? 1u : 0u;
    record.renderer_column_has_repair_ticket =
        column_state.has_repair_ticket ? 1u : 0u;
    const bool pending_light = world.IsPendingLightBeforeMesh(column);
    const bool relight_queued = world.IsTerrainColumnRelightQueued(column);
    const bool relight_inflight = world.IsAsyncRelightColumnInFlight(column);
    const bool defer_until_lit = cache.IsDeferMeshUntilLit(coord);
    const bool soft_defer_held = cache.IsSoftDeferHeld(coord);
    const bool column_lit_ready =
        world.IsColumnLitReady(glm::ivec3(column.x, 0, column.y));
    const bool lit_gate_required = world.RequiresLightingLitGate();
    record.relight_owner_flags =
        (pending_light ? 1u << 0 : 0u) | (relight_queued ? 1u << 1 : 0u) |
        (relight_inflight ? 1u << 2 : 0u) | (defer_until_lit ? 1u << 3 : 0u) |
        (soft_defer_held ? 1u << 4 : 0u) | (column_lit_ready ? 1u << 5 : 0u) |
        (lit_gate_required ? 1u << 6 : 0u) |
        (column_state.has_repair_ticket ? 1u << 7 : 0u);
    const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
    record.column_flow_ticket_flags =
        (flow_scheduler.Contains(column, ColumnWorkKind::RelightThenMesh)
             ? 1u << 0
             : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh) ? 1u << 1
                                                                    : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::RemeshSeam) ? 1u << 2
                                                                     : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight)
             ? 1u << 3
             : 0u);
    record.column_emerge_stage = static_cast<uint8_t>(column_state.stage);
    const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
    record.published_geom_rev = published.geom_rev;
    record.published_light_rev = published.light_rev;
    record.meshed_light_rev = cache.GetMeshedLightRevision(coord);
    record.field_light_rev = chunk->GetLightFieldRevision();
    record.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
        coord, record.mesh_dirty_queue_index, record.mesh_dirty_queue_size);
    record.mesh_dirty_queue_age_frames = cache.GetDirtyQueueAgeFrames(coord);
    const double demand_sample_now_ms = VisualObligationNowMs();
    if (const ChunkRenderDemandRecord *demand =
            cache.GetRenderDemandStore().Find(coord))
    {
      record.world_epoch = demand->world_epoch;
      record.demand_incarnation = demand->incarnation;
      record.attempt_id =
          demand->has_active_attempt ? demand->active_attempt_id : 0;
      record.desired_geom_rev = demand->desired_geom_rev;
      record.desired_light_rev = demand->desired_light_rev;
      record.active_stage = static_cast<uint8_t>(demand->active_stage);
      const bool has_attempt_timestamp =
          demand->has_active_attempt && demand->attempt_created_ms > 0.0;
      record.demand_attempt_age_ms =
          has_attempt_timestamp
              ? std::max(0.0, demand_sample_now_ms - demand->attempt_created_ms)
              : 0.0;
      record.demand_progress_age_ms =
          demand->last_progress_ms > 0.0
              ? std::max(0.0, demand_sample_now_ms - demand->last_progress_ms)
              : 0.0;
    }
    UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
    UJobStageTrace::NoteVisualBlack(record);
  }
}

} // namespace

void UGeometryEngine::ApplyGreedyEnvironmentUniforms(
    const std::shared_ptr<UShaderProgram> &shader)
{
  if (WorldInstance)
  {
    UWorld::EnvironmentState local_env = WorldInstance->GetEnvironmentState();
    if (const auto camera = WorldInstance->GetCurrentUserCamera())
    {
      const WeatherSample local_weather =
          WorldInstance->SampleWeatherAt(camera->GetRenderPosition());
      local_env.Cloudiness = local_weather.CloudCoverage;
      local_env.CloudCoverage = local_weather.CloudCoverage;
      local_env.PrecipitationIntensity = local_weather.PrecipitationIntensity;
      local_env.WindStrength = local_weather.WindStrength;
      local_env.WindDirection = local_weather.WindDirection;
      local_env.WeatherFogMultiplier = local_weather.FogFactor;
      local_env.WeatherSkyAttenuation = local_weather.SkyLightAttenuation;
      local_env.SurfaceWetness = local_weather.SurfaceWetness;
    }
    ApplyGreedyEnvironmentUniformsToShader(
        shader, &local_env, &WorldInstance->GetLightingSettings());
    return;
  }
  ApplyGreedyEnvironmentUniformsToShader(shader, nullptr, nullptr);
}

void UGeometryEngine::ApplyGreedyChunkWeatherUniforms(
    const std::shared_ptr<UShaderProgram> &shader, glm::ivec3 chunk_coord)
{
  if (!shader || !WorldInstance)
  {
    return;
  }
  const uint64_t epoch = WorldInstance->GetStreamingFrameEpoch();
  // Weather varies smoothly: resample each chunk every 8 streaming epochs
  // instead of every frame (SampleWeatherAt + state update were ~6% of the
  // main thread with ~1000 chunks drawn).
  const uint64_t frame = epoch >> 3;
  if (!ChunkWeatherFrameValid || CachedChunkWeatherFrame != frame)
  {
    ChunkWeatherSamplesForFrame.clear();
    CachedChunkWeatherFrame = frame;
    ChunkWeatherFrameValid = true;
  }
  auto weather_it = ChunkWeatherSamplesForFrame.find(chunk_coord);
  if (weather_it == ChunkWeatherSamplesForFrame.end())
  {
    const glm::vec3 sample_position =
        glm::vec3(chunk_coord * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE / 2));
    const WeatherSample weather =
        WorldInstance->SampleWeatherAt(sample_position);
    WorldInstance->UpdateChunkWeatherState(chunk_coord, weather);
    weather_it =
        ChunkWeatherSamplesForFrame.emplace(chunk_coord, weather).first;
  }
  const WeatherSample &weather = weather_it->second;

  // The base environment is copied once per streaming epoch into a scratch
  // object; only the weather fields below differ per chunk. Copying the whole
  // (string/vector holding) state for every drawn chunk allocated each time.
  auto &local_env=detail::CallingRenderThreadState().Environment();
  auto &scratch_epoch=detail::CallingRenderThreadState().EnvironmentEpoch;
  auto &scratch_owner=detail::CallingRenderThreadState().EnvironmentOwner;
  if (scratch_epoch != epoch || scratch_owner != WorldInstance.get())
  {
    local_env = WorldInstance->GetEnvironmentState();
    scratch_epoch = epoch;
    scratch_owner = WorldInstance.get();
  }
  local_env.Cloudiness = weather.CloudCoverage;
  local_env.CloudCoverage = weather.CloudCoverage;
  local_env.PrecipitationIntensity = weather.PrecipitationIntensity;
  local_env.WindStrength = weather.WindStrength;
  local_env.WindDirection = weather.WindDirection;
  local_env.WeatherFogMultiplier = weather.FogFactor;
  local_env.WeatherSkyAttenuation = weather.SkyLightAttenuation;
  local_env.SurfaceWetness = weather.SurfaceWetness;
  if (const UChunk *chunk =
          WorldInstance->GetBlockWorld().GetChunkManager().GetChunk(
              chunk_coord))
  {
    local_env.SurfaceWetness = chunk->GetSurfaceWetness();
  }
  ApplyGreedyEnvironmentUniformsToShader(shader, &local_env,
                                         &WorldInstance->GetLightingSettings());
}

UGeometryEngine::UGeometryEngine(
    std::shared_ptr<UWorld> world,
    std::shared_ptr<UTextureBaseStorage> texture_base_storage,
    std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
    std::shared_ptr<UTextRenderer> text_renderer)
    : WorldInstance(world),
      WorldRenderReadModel(std::make_unique<UWorldRenderReadAdapter>(world)),
      TextureBaseStorageInstance(texture_base_storage),
      TextureCubeStorageInstance(texture_cube_storage),
      textRenderer(text_renderer), skyColor(0.5f, 0.7f, 1.0f, 1.0f),
      BaseSkyColor(0.5f, 0.7f, 1.0f), useGradientSky(true)
{
  GreedyGpuOpaque.passId = GreedyGpuPassId::Opaque;
  GreedyGpuCutout.passId = GreedyGpuPassId::Cutout;
  GreedyGpuTransparent.passId = GreedyGpuPassId::Transparent;
}

UGeometryEngine::~UGeometryEngine()
{
  if (WorldInstance && PhysicalLightPublicationBound_)
    WorldInstance->GetMeshService().GetCache().SetPrepareRenderLightFn({});
  DestroyCubeBuffers();
  DestroyFaceQuadBuffers();
  DestroyGreedyMeshBuffers();
  if (SectionLightOwner)
    SectionLightOwner->Reset();
  detail::CallingRenderThreadState().CpuWitnesses().clear();
  BoundLightProbe_.reset();
  FluidMap().DestroyGpuResources();
  OpaqueDepthCapture.DestroyGpuResources();
  WeatherPass.DestroyGpuResources();
  BlockCrackPass.DestroyGpuResources();
  BlockBreakFx.DestroyGpuResources();
  InfluenceFx.DestroyGpuResources();
  DestroyPreviewBuffers();
  DestroyOutlineBuffers();
  DestroyOutlineHaloBuffers();
  if (crosshairVAO)
    glDeleteVertexArrays(1, &crosshairVAO);
  if (crosshairVBO)
    glDeleteBuffers(1, &crosshairVBO);
  if (chargeBarVAO)
    glDeleteVertexArrays(1, &chargeBarVAO);
  if (chargeBarVBO)
    glDeleteBuffers(1, &chargeBarVBO);
  chargeBarVAO = chargeBarVBO = 0;
  CreatureDraw_.DestroyBuffers();
  CreatureMeshGpuCache::Instance().DestroyAll();
  OverlayQuad.Reset();
  SkyGradientPass_.InvalidateGpuResources();
}

void UGeometryEngine::SetCreatureTextureStorage(
    std::shared_ptr<UCreatureTextureStorage> storage)
{
  CreatureTextureStorage = std::move(storage);
}

std::shared_ptr<SectionRenderLightBinding> RenderPrepareLightCallback::operator()(uint64_t epoch,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light)const {
  const auto live=owner.lock();return live?live->PrepareForWorld(epoch,geometry,light):nullptr;
}
auto UGeometryEngine::MakeStoredPackedSwitchCallback()
{
  return [this](glm::ivec3 coord)
          {
            MeshStore().RemoveCoord(GreedyGpuOpaque, coord);
            MeshStore().RemoveCoord(GreedyGpuCutout, coord);
            MeshStore().RemoveCoord(GreedyGpuTransparent, coord);
          };
}

void UGeometryEngine::EnsureRenderBackendsBound()
{
  if (!URenderBackendFactory::IsBound(RenderBackends))
  {
    RenderBackendCaps caps = GetActiveRenderBackendCaps();
    if (!caps.ProbeCompleted)
    {
      // Bind before GL probe (tests / early init): keep platform defaults.
      caps = DetectRenderBackendCaps();
    }
    AndroidGpuAllowlistConfig allowlist =
        LoadAndroidGpuAllowlist("assets/config/android_gpu.json");
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    // Prefer APK-extracted assets root when present.
    {
      const AndroidGpuAllowlistConfig from_assets =
          LoadAndroidGpuAllowlist("config/android_gpu.json");
      if (!from_assets.AllowRenderers.empty())
      {
        allowlist = from_assets;
      }
    }
#endif
    ApplyAndroidGpuPolicy(caps, Render.AndroidGpuEnabled, &allowlist);
    SetActiveRenderBackendCaps(caps);
    URenderBackendFactory::BindOnce(RenderBackends, caps);
  }
  if (!FluidSurfaceProvider)
  {
    FluidSurfaceProvider =
        CreateFluidSurfaceProvider(GetActiveRenderBackendCaps());
  }
  if (WorldInstance && RenderBackends.Store)
  {
    bool prefer_patch = RenderBackends.Store->SupportsMultiDrawIndirect();
    static const char *const prefer_patch_env =
        std::getenv("CUBATARIUM_PREFER_GPU_STORE_PATCH");
    if (const char *env = prefer_patch_env)
    {
      if (env[0] == '0')
      {
        prefer_patch = false;
      }
      else if (env[0] == '1')
      {
        prefer_patch = true;
      }
    }
    WorldInstance->GetMeshService().SetPreferGpuStorePatch(prefer_patch);
  }
  if (WorldInstance)
  {
    auto &mesh = WorldInstance->GetMeshService();
    mesh.SetCullBackend(RenderBackends.Cull.get());
    mesh.SetMesherBackend(RenderBackends.Mesher.get());
    if (GetActiveRenderBackendCaps().ProbeCompleted)
    {
      const bool physical =
          WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
      if (physical && !PhysicalLightPublicationBound_)
      {
        SectionLightOwner = std::make_shared<SectionRenderLightBindings>();
        const std::weak_ptr<SectionRenderLightBindings> owner =
            SectionLightOwner;
        mesh.GetCache().SetPrepareRenderLightFn(
            RenderPrepareLightCallback{owner});
        PhysicalLightPublicationBound_ = true;
      }
      else if (!physical && PhysicalLightPublicationBound_)
      {
        mesh.GetCache().SetPrepareRenderLightFn({});
        SectionLightOwner->Reset();
        PhysicalLightPublicationBound_ = false;
      }
    }
    // R03: bind before first packed CommitGpuMeshResult (not only first draw).
    if (!PackedRepresentationSwitchBound_ && RenderBackends.Store)
    {
      mesh.GetCache().SetOnPackedRepresentationSwitchFn(
          MakeStoredPackedSwitchCallback());
      PackedRepresentationSwitchBound_ = true;
    }
  }
}

IUMeshGpuStore &UGeometryEngine::MeshStore()
{
  EnsureRenderBackendsBound();
  return *RenderBackends.Store;
}

void UGeometryEngine::InspectTerrainGpuBuffers(TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::TerrainScratch, greedyMeshVBO);
  out.Add(TerrainGpuBufferRole::TerrainScratch, greedyMeshEBO);
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.VertexBuffer());
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.IndexBuffer());
  GreedyGpuOpaque.InspectGpuBuffers(out);
  GreedyGpuCutout.InspectGpuBuffers(out);
  GreedyGpuTransparent.InspectGpuBuffers(out);
  CrossGpuBackend.InspectGpuBuffers(CrossGpuPass, out);
  if (const auto *greedy = dynamic_cast<const UGpuGreedyMesher *>(RenderBackends.Mesher.get()))
    greedy->InspectGpuBuffers(out);
  if (const auto *mdi = dynamic_cast<const UMdiVertexPoolStore *>(RenderBackends.Store.get()))
    mdi->InspectGpuBuffers(out);
}

void UGeometryEngine::InspectGeometryGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GeometryCubeVertices, cubeVBO);
  out.Add(Role::GeometryCubeIndices, cubeEBO);
  out.Add(Role::GeometryCubeInstances, instanceVBO);
  out.Add(Role::GeometryFaceVertices, faceVBO);
  out.Add(Role::GeometryFaceIndices, faceEBO);
  out.Add(Role::GeometryFaceInstances, instanceBlockVBO);
  out.Add(Role::GeometryPreviewVertices, previewVBO);
  out.Add(Role::GeometryPreviewIndices, previewEBO);
  out.Add(Role::GeometryOutlineVertices, outlineVBO);
  out.Add(Role::GeometryOutlineIndices, outlineEBO);
  out.Add(Role::GeometryOutlineVertices, outlineHaloVBO);
  out.Add(Role::GeometryOutlineIndices, outlineHaloEBO);
  out.Add(Role::GeometryCrosshairVertices, crosshairVBO);
  out.Add(Role::GeometryChargeVertices, chargeBarVBO);
}

void UGeometryEngine::InspectEffectsGpuBuffers(TerrainGpuBufferCensus &out) const
{
  SkyGradientPass_.InspectGpuBuffers(out);
  BlockCrackPass.InspectGpuBuffers(out);
  BlockBreakFx.InspectGpuBuffers(out);
  InfluenceFx.InspectGpuBuffers(out);
  WeatherPass.InspectGpuBuffers(out);
}

void UGeometryEngine::InspectRenderImages(RenderImageCensus &out) const
{
  if (TextureCubeStorageInstance)
    TextureCubeStorageInstance->InspectRenderImages(out);
  if (CreatureTextureStorage)
    CreatureTextureStorage->InspectRenderImages(out);
  if (SectionLightOwner)
    SectionLightOwner->InspectRenderImages(out);
  OpaqueDepthCapture.InspectRenderImages(out);
  WeatherPass.InspectRenderImages(out);
  SkyGradientPass_.InspectRenderImages(out);
  if (FluidSurfaceProvider)
    FluidSurfaceProvider->Map().InspectRenderImages(out);
}

bool UGeometryEngine::InitEngine()
{
  EnsureRenderBackendsBound();
  if (WorldInstance && !PackedRepresentationSwitchBound_)
  {
    WorldInstance->GetMeshService()
        .GetCache()
        .SetOnPackedRepresentationSwitchFn(
            MakeStoredPackedSwitchCallback());
    PackedRepresentationSwitchBound_ = true;
  }

  // Initialize UShaderManager
  shaderManager = std::make_shared<UShaderManager>();
  if (!shaderManager->Initialize())
  {
    std::cerr << "Failed to initialize UShaderManager" << std::endl;
    return false;
  }

  if (!InitShaders())
    return false;

  // Initialize static cube buffers
  if (!InitCubeBuffers())
  {
    std::cerr << "Failed to initialize cube buffers" << std::endl;
    return false;
  }

  BlockBatchesValid = false;

  InitPreviewBuffers();

  if (!CreatureDraw_.InitBuffers(*shaderManager))
  {
    std::cerr << "Failed to initialize creature draw pass" << std::endl;
    return false;
  }

  if (!InitOutlineBuffers())
  {
    std::cerr << "Failed to initialize outline buffers" << std::endl;
    return false;
  }

  return true;
}

bool UGeometryEngine::InitShaders()
{
  // Create shaders through UShaderManager
  defaultShader = shaderManager->CreateShader("default", "shaders/vshader.glsl",
                                              "shaders/fshader.glsl");
  if (!defaultShader || !defaultShader->IsValid())
  {
    std::cerr << "Failed to create default shader" << std::endl;
    return false;
  }

  skyShader = shaderManager->CreateShader("sky", "shaders/vshader.glsl",
                                          "shaders/fshader_sky.glsl");
  if (!skyShader || !skyShader->IsValid())
  {
    std::cerr << "Failed to create sky shader" << std::endl;
    return false;
  }

  uiShader = shaderManager->CreateShader("ui", "shaders/vshader_2d.glsl",
                                         "shaders/fshader_2d.glsl");
  if (!uiShader || !uiShader->IsValid())
  {
    std::cerr << "Failed to create UI shader" << std::endl;
    return false;
  }

  TextShader = shaderManager->CreateShader("text", "shaders/vshader_text.glsl",
                                           "shaders/fshader_text.glsl");
  if (!TextShader || !TextShader->IsValid())
  {
    std::cerr << "Failed to create text shader" << std::endl;
    return false;
  }

  // Instanced cube shader (legacy block path — passthrough UV from cube VAO)
  instancedShader = shaderManager->CreateShader(
      "instanced", "shaders/vshader_instanced.glsl", "shaders/fshader.glsl");
  if (!instancedShader || !instancedShader->IsValid())
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    std::cerr
        << "Failed to create instanced shader from files, trying inline sources"
        << std::endl;
    const char *instancedVS = R"(
 #version 330 core
 layout (location = 0) in vec3 aPos;
 layout (location = 1) in vec2 aTexCoord;
 layout (location = 2) in mat4 instanceMVP;
 out vec2 TexCoord;
 void main()
 {
     gl_Position = instanceMVP * vec4(aPos, 1.0);
     TexCoord = aTexCoord;
 }
 )";
    const char *commonFS = R"(
 #version 330 core
 in vec2 TexCoord;
 out vec4 FragColor;
 uniform sampler2D texture0;
 void main()
 {
     FragColor = texture(texture0, TexCoord);
 }
 )";
    instancedShader = shaderManager->CreateShaderFromStrings(
        "instanced", instancedVS, commonFS);
    if (!instancedShader || !instancedShader->IsValid())
    {
      std::cerr << "Failed to create instanced shader" << std::endl;
      return false;
    }
#endif
  }

  if (!instancedShader || !instancedShader->IsValid())
  {
    std::cerr << "Failed to create instanced shader" << std::endl;
    return false;
  }

  instancedFaceShader = shaderManager->CreateShader(
      "instanced_face", "shaders/vshader_instanced_face.glsl",
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
      "shaders/fshader_instanced_face.glsl");
#else
      "shaders/fshader.glsl");
#endif
  if (!instancedFaceShader || !instancedFaceShader->IsValid())
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    std::cerr << "Failed to create instanced face shader from files, trying "
                 "inline sources"
              << std::endl;
    const char *instancedFaceVS = R"(
 #version 330 core
 layout (location = 0) in vec3 aPos;
 layout (location = 1) in vec2 aTexCoord;
 layout (location = 2) in mat4 instanceModel;
 layout (location = 6) in float instanceFaceIndex;
 uniform mat4 uVP;
uniform sampler2D texture0;
 out vec2 TexCoord;
 float voxelTile(float w) { return w - floor(w - 0.5) - 0.5; }
vec2 atlasHalfTexelInset() {
    ivec2 atlasSize = textureSize(texture0, 0);
    vec2 safeSize = vec2(max(atlasSize.x, 1), max(atlasSize.y, 1));
    return 0.5 / safeSize;
}
float insetMix(float a, float b, float t, float inset) {
    float span = b - a;
    float dir = sign(span);
    float safeInset = min(inset, abs(span) * 0.25);
    return mix(a + dir * safeInset, b - dir * safeInset, t);
}
 vec2 atlasUVFromWorldPos(int face, vec3 wp) {
     float cubeShift = 1.0 / 6.0;
     float u0 = float(face) * cubeShift;
     float u1 = float(face + 1) * cubeShift;
    vec2 inset = atlasHalfTexelInset();
     float tx = voxelTile(wp.x);
     float ty = voxelTile(wp.y);
     float tz = voxelTile(wp.z);
    if (face == 0) return vec2(insetMix(u0, u1, tx, inset.X), insetMix(1.0, 0.0, ty, inset.Y));
    if (face == 1) return vec2(insetMix(u0, u1, 1.0 - tz, inset.X), insetMix(1.0, 0.0, ty, inset.Y));
    if (face == 2) return vec2(insetMix(u0, u1, 1.0 - tx, inset.X), insetMix(1.0, 0.0, ty, inset.Y));
    if (face == 3) return vec2(insetMix(u0, u1, tz, inset.X), insetMix(1.0, 0.0, ty, inset.Y));
    if (face == 4) return vec2(insetMix(u0, u1, tx, inset.X), insetMix(0.0, 1.0, 1.0 - tz, inset.Y));
    return vec2(insetMix(u0, u1, tx, inset.X), insetMix(0.0, 1.0, tz, inset.Y));
 }
 void main() {
     vec4 worldPos = instanceModel * vec4(aPos, 1.0);
     gl_Position = uVP * worldPos;
     int face = int(instanceFaceIndex + 0.5);
     TexCoord = atlasUVFromWorldPos(face, worldPos.xyz);
 }
 )";
    const char *commonFS = R"(
 #version 330 core
 in vec2 TexCoord;
 out vec4 FragColor;
 uniform sampler2D texture0;
 void main()
 {
     FragColor = texture(texture0, TexCoord);
 }
 )";
    instancedFaceShader = shaderManager->CreateShaderFromStrings(
        "instanced_face", instancedFaceVS, commonFS);
    if (!instancedFaceShader || !instancedFaceShader->IsValid())
    {
      std::cerr << "Failed to create instanced face shader" << std::endl;
      return false;
    }
#endif
  }

  if (!instancedFaceShader || !instancedFaceShader->IsValid())
  {
    std::cerr << "Failed to create instanced face shader" << std::endl;
    return false;
  }

  greedyShader = shaderManager->CreateShader(
      "greedy", "shaders/vshader_greedy.glsl", "shaders/fshader_greedy.glsl");
  if (!greedyShader || !greedyShader->IsValid())
  {
    std::cerr << "Failed to create greedy mesh shader" << std::endl;
    return false;
  }

  // Packed vertex pulling is the desktop compute/SSBO path. CPU GL3.3 and
  // GLES must not require its desktop430 shader (nor a missing GLES asset).
  packedGreedyShader.reset();
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  const auto packed_caps = GetActiveRenderBackendCaps();
  if (packed_caps.HasCompute && packed_caps.HasSsbo &&
      !packed_caps.ForceCpuBackends)
  {
    packedGreedyShader = shaderManager->CreateShader(
        "packed_greedy", "shaders/vshader_packed_greedy.glsl",
        "shaders/fshader_greedy.glsl");
    if (!packedGreedyShader || !packedGreedyShader->IsValid())
    {
      std::cerr << "Failed to create packed greedy mesh shader" << std::endl;
      return false;
    }
  }
#endif

  crossInstancedShader = shaderManager->CreateShader(
      "cross_instanced", "shaders/vshader_cross_instanced.glsl",
      "shaders/fshader_greedy.glsl");
  if (!crossInstancedShader || !crossInstancedShader->IsValid())
  {
    std::cerr << "Failed to create cross instanced shader" << std::endl;
    return false;
  }

  outlineShader = shaderManager->CreateShader("outline", "shaders/vshader.glsl",
                                              "shaders/fshader_2d.glsl");
  if (!outlineShader || !outlineShader->IsValid())
  {
    std::cerr << "Failed to create outline shader" << std::endl;
    return false;
  }

  overlayShader =
      shaderManager->CreateShader("overlay", "shaders/vshader_overlay.glsl",
                                  "shaders/fshader_overlay.glsl");
  if (!overlayShader || !overlayShader->IsValid())
  {
    std::cerr << "Failed to create overlay shader" << std::endl;
    return false;
  }

  if (!WeatherPass.InitShaders(shaderManager))
  {
    return false;
  }

  // Cosmetic pass: crack falls back to wireframe when the shader is absent.
  if (!BlockCrackPass.InitShader(shaderManager))
  {
    std::cerr << "Textured block crack disabled (shader load failed)"
              << std::endl;
  }
  if (!BlockBreakFx.InitShaders(shaderManager))
  {
    std::cerr << "Block break debris disabled (shader load failed)"
              << std::endl;
  }
  if (!InfluenceFx.InitShaders(shaderManager))
  {
    std::cerr << "Influence FX disabled (shader load failed)" << std::endl;
  }

  return true;
}

void UGeometryEngine::Paint(int width_size, int height_size,
                            double view_duration)
{
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().GpuDrawCmds = 0;
    WorldInstance->GetPhysicsTelemetryMutable().GpuCullIndirect = 0.0;
    WorldInstance->GetPhysicsTelemetryMutable().GpuMeshVboDispatch = 0;
  }
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    camera->ResolveRenderCamera(*WorldInstance,
                                static_cast<float>(camera->GetDeltaTime()));
    AnimationClock.Tick(static_cast<float>(camera->GetDeltaTime()));
  }
  if (DiagnosticAnimationSeconds >= 0.0f)
    CubatariumLogInfo("OpticsSample", "animation_seconds=" +
        std::to_string(SampleAnimationSeconds(AnimationClock.ElapsedSeconds())) +
        " epoch=" + std::to_string(WorldInstance->GetStreamingFrameEpoch()));
  (void)view_duration;
  DrawCubeGeometry();
  if (WorldInstance)
  {
    WorldInstance->UpdateFrameHitchDiagnostics(DurationDrawSceneMks,
                                               view_duration);
  }
  const auto post_begin = std::chrono::high_resolution_clock::now();
  if (OverlayTintAlpha > 0.01f)
  {
    RenderFluidOverlay(width_size, height_size);
  }
  RenderWeatherOverlay(width_size, height_size);
  if (ShowCrosshair && DiagnosticAnimationSeconds < 0.0f)
  {
    bool drawCrosshair = true;
    if (WorldInstance)
    {
      if (auto camera = WorldInstance->GetCurrentUserCamera())
      {
        // Isometric aims with the OS cursor; center crosshair is misleading.
        drawCrosshair = !camera->IsIsometricProjection();
      }
    }
    if (drawCrosshair)
    {
      RenderCrosshair(width_size, height_size);
    }
  }
  // Render simple text
  if (ShowHud)
  {
    RenderSimpleText(width_size, height_size);
    RenderActiveObjectPreview(width_size, height_size);
    RenderHotbarLabels(width_size, height_size);
  }

  // Disable performance UI text rendering
  if (ShowPerformance && DiagnosticAnimationSeconds < 0.0f)
  {
    RenderPerformanceText(width_size, height_size, view_duration);
  }
  if (WorldInstance)
  {
    WorldInstance->SetLastPostSceneMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - post_begin)
            .count());
  }
}

static void ResetOpaqueDrawWitness()
{
  // This frame-local handoff joins an opaque draw snapshot to a later
  // post-transparent pixel/ray trace. Both the legacy M483 exact-target
  // witness and the bounded per-frame pixel-probe witness use this handoff.
  detail::CallingRenderThreadState().GpuCurrent = {};
  detail::CallingRenderThreadState().GpuFrames.clear();
  detail::CallingRenderThreadState().CaptureGpu = false;
  detail::CallingRenderThreadState().CaptureFluid = false;
}

void UGeometryEngine::DrawCubeGeometry()
{
  CUBA_ZONE("DrawCubeGeometry");
  detail::CallingRenderThreadState().DiagnosticCenterPixelProbe = DiagnosticPixelProbePending_;
  DiagnosticPixelProbePending_ = false;
  ResetOpaqueDrawWitness();
  auto t_begin = std::chrono::high_resolution_clock::now();
  double filter_ms = 0.0;
  double opaque_ms = 0.0;
  double depth_ms = 0.0;
  double transparent_ms = 0.0;
  double overlays_ms = 0.0;

  auto camera = WorldRenderReadModel
                    ? WorldRenderReadModel->GetCurrentUserCamera()
                    : WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  // IsChunkSliceRenderReady is also sampled during the world streaming tick.
  // That tick can publish a relight or mesh after the first sample, so the
  // tick-scoped memo must not carry a stale rejection into this render frame.
  if (WorldInstance)
  {
    WorldInstance->InvalidateChunkSliceRenderReadyMemo();
  }

  UGlStateScope glGuard(kGlMaskDrawCubeRestore);

  // Ensure instanced resources are ready
  if (cubeVAO == 0)
  {
    if (!InitCubeBuffers())
    {
      std::cerr << "DrawCubeGeometry: cube buffers not initialized"
                << std::endl;
      return;
    }
  }

  const auto &textures = TextureCubeStorageInstance->GetTextures();
  UWorldMeshService *mesh_service =
      WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService()
                           : &WorldInstance->GetMeshService();
  if (!mesh_service)
  {
    return;
  }
  if (WorldInstance && UJobStageTrace::VisualBlackTraceEnabled())
  {
    const auto cell = WorldPosToBlock(camera->GetRenderPosition());
    const auto coord = UChunkManager::WorldToChunk(cell);
    const auto local = UChunkManager::WorldToLocal(cell);
    auto &world = WorldInstance->GetBlockWorld();
    const auto volume = world.GetCurrentLightSamplingVolume(coord);
    const auto field = world.GetChunkManager().GetSectionLightField(coord);
    const uint8_t packed =
        volume
            ? volume
                  ->cells[SectionLightVolume::Index(local.x, local.y, local.z)]
            : 0;
    CubatariumLogInfo(
        "CameraLightSample",
        "world_epoch=" +
            std::to_string(
                mesh_service->GetCache().GetCaptureStore().WorldEpoch()) +
            " frame_epoch=" +
            std::to_string(WorldInstance->GetStreamingFrameEpoch()) +
            " cell=(" + std::to_string(cell.x) + "," + std::to_string(cell.y) +
            "," + std::to_string(cell.z) + ")" + " coord=(" +
            std::to_string(coord.x) + "," + std::to_string(coord.y) + "," +
            std::to_string(coord.z) + ")" + " physical=" +
            std::to_string(WorldInstance->RequiresLightingLitGate() ? 1 : 0) +
            " resident=" +
            std::to_string(world.GetChunkManager().HasChunk(coord) ? 1 : 0) +
            " ready=" + std::to_string(volume ? 1 : 0) +
            " sky=" + std::to_string(UnpackSky(packed)) + " block_light=" +
            std::to_string(UnpackBlock(packed)) + " field_incarnation=" +
            std::to_string(field ? field->GetIncarnation() : 0));
    if (!volume && WorldInstance->RequiresLightingLitGate())
      for (const auto domain : {LightDomain::Sky, LightDomain::Block})
      {
        const auto context = world.GetRecordedLightInputContext(coord, domain);
        const ChunkInputStamp *stale = nullptr;
        const auto validation =
            context
                ? ValidateRelightInputs(*context, world,
                                        WorldInstance->GetBlockRegistry()
                                            .GetDefinitionsCatalogSnapshot(),
                                        true, &stale)
                : RelightInputValidation::MissingContext;
        const auto stamp_words = [](const ChunkInputStamp &stamp)
        {
          return std::to_string(stamp.incarnation) + ":" +
                 std::to_string(stamp.content) + ":" +
                 std::to_string(static_cast<int>(stamp.missingEvidence));
        };
        CubatariumLogInfo(
            "CameraLightInputFailure",
            "frame_epoch=" +
                std::to_string(WorldInstance->GetStreamingFrameEpoch()) +
                " coord=(" + std::to_string(coord.x) + "," +
                std::to_string(coord.y) + "," + std::to_string(coord.z) +
                ") domain=" +
                std::to_string(domain == LightDomain::Sky ? 0 : 1) +
                " validation=" + std::to_string(static_cast<int>(validation)) +
                " unknown_inputs=" +
                std::to_string(context ? context->unknown_input_chunks : 0) +
                " stale_coord=(" + std::to_string(stale ? stale->coord.x : 0) +
                "," + std::to_string(stale ? stale->coord.y : 0) + "," +
                std::to_string(stale ? stale->coord.z : 0) + ") captured=" +
                (stale ? stamp_words(*stale) : "none") + " current=" +
                (stale ? stamp_words(world.CaptureInputStamp(
                             stale->coord, stale->readsLight,
                             stale->readsContent))
                       : "none"));
      }
  }
  static bool logged_first_paint_diag = false;
  if (!logged_first_paint_diag && WorldInstance)
  {
    logged_first_paint_diag = true;
    LogWorldLoadDiag("first_paint", *WorldInstance,
                     camera->GetRenderPosition());
  }
  const uint64_t meshRevision = mesh_service->GetMeshRevision();
  const bool useGreedyMesh = Render.UseFaceQuadDraw();
  const bool useBatchCache = Render.BatchCache && !useGreedyMesh;

  if (useGreedyMesh)
  {
    // Shared ready memo across opaque+transparent (World also memos per frame).
    UChunkMeshCache &mesh_cache = mesh_service->GetCache();
    mesh_cache.BeginGpuPassDirtyFrame();
    std::unordered_map<int64_t, bool> ready_cache;
    auto filter_render_ready_refs =
        [&](const std::vector<GreedyBatchRef> &in, uint8_t renderer_path)
    {
      std::vector<GreedyBatchRef> out;
      out.reserve(in.size());
      for (const GreedyBatchRef &ref : in)
      {
        // P2: per-cy slice key (not column xz alone).
        const int64_t key =
            (static_cast<int64_t>(ref.chunkCoord.x) << 42) ^
            ((static_cast<int64_t>(ref.chunkCoord.y) & 0x3ffll) << 32) ^
            (static_cast<int64_t>(ref.chunkCoord.z) & 0xffffffffll);
        auto it = ready_cache.find(key);
        bool ready = false;
        if (it != ready_cache.end())
        {
          ready = it->second;
        }
        else
        {
          ready = WorldInstance->IsChunkSliceRenderReady(ref.chunkCoord);
          ready_cache.emplace(key, ready);
          const GreedyMeshBatch *batch = mesh_cache.TryGetGreedyBatch(ref);
          const uint32_t index_count =
              batch ? static_cast<uint32_t>(batch->indices.size()) : 0u;
          NoteRendererGateCandidate(*WorldInstance, mesh_cache, ref.chunkCoord,
                                    camera->GetRenderPosition(), renderer_path,
                                    index_count, 0u, ready);
        }
        if (ready)
        {
          out.push_back(ref);
        }
      }
      return out;
    };
    const UWorldMeshService::GreedyDrawSnapshot draw =
        mesh_service->PrepareGreedyDraw(WorldInstance->GetBlockWorld(),
                                        WorldInstance->GetBlockRegistry(),
                                        camera);
    std::vector<GreedyBatchRef> filtered_opaque;
    std::vector<GreedyBatchRef> filtered_transparent;
    {
      UScopedPhase filter_phase(&filter_ms);
      CUBA_ZONE("Scene.FilterReady");
      filtered_opaque = filter_render_ready_refs(draw.opaqueCutoutRefs, 1u);
      filtered_transparent = filter_render_ready_refs(draw.transparentRefs, 2u);
    }
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.OpaqueRefsCpuVis =
          static_cast<uint64_t>(draw.opaqueCutoutRefs.size());
      phys.OpaqueRefsRenderReady =
          static_cast<uint64_t>(filtered_opaque.size());
    }
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs = filtered_opaque;
    if (!useBatchCache || !BlockBatchesValid ||
        opaqueCutoutRefs.size() != CachedInstanceCount ||
        draw.meshRevision != CachedMeshRevision)
    {
      CachedInstanceCount = opaqueCutoutRefs.size();
      CachedMeshRevision = draw.meshRevision;
      BlockBatchesValid = true;
    }
    const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();
    OpaquePixelProbeCapture pixel_probe_capture{};
    const uint64_t pixel_probe_frame_epoch =
        WorldInstance->GetStreamingFrameEpoch();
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
      const float probe_camera_x = camera->GetRenderPosition().x;
      const glm::ivec3 probe_focus = UChunkManager::WorldToChunk(
          WorldPosToBlock(camera->GetRenderPosition()));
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
    auto full_transparency = BeginFullTransparentField(
        *WorldInstance, camera->GetViewMatrix(), camera->GetProjection(),
        camera->GetRenderPosition(), pixel_probe_capture);
    const full_transparent_field::Scope full_transparency_scope(full_transparency.get());
    auto west_wet_packet_frame = west_wet_packet::Enabled()
        ? west_wet_packet::Begin(
              *WorldInstance, FluidSurfaceProvider ? &FluidSurfaceProvider->Map() : nullptr,
              FluidSurfaceProvider ? FluidSurfaceProvider->BackendName() : "absent",
              *camera, pixel_probe_capture.probe_id,
              WorldInstance->GetLightingPipeline().GetMode()==LightingMode::Flat)
        : std::unique_ptr<west_wet_packet::Frame>{};
    west_wet_packet::Scope west_wet_packet_scope(west_wet_packet_frame.get());
    {
      UScopedPhase opaque_phase(&opaque_ms);
      CUBA_ZONE("Scene.OpaqueDraw");
      detail::CallingRenderThreadState().CaptureGpu =
          pixel_probe_capture.probe_id != 0 &&
          PixelProbeGpuDrawStateWindowContains(camera->GetRenderPosition());
      CaptureBoundLight_ = pixel_probe_capture.probe_id != 0 &&
                           BoundSectionLightProbeRequested();
      BoundLightCaptures_ = 0;
      ProbeGridScope gridScope(CaptureBoundLight_, *camera, pixel_probe_capture);
      detail::CallingRenderThreadState().CpuWitnesses().clear();
      DrawGreedyOpaqueBatches(draw.cache, opaqueCutoutRefs, vp,
                              camera->GetRenderPosition(), textures,
                              draw.meshRevision, draw.cullRevision);
      detail::CallingRenderThreadState().CaptureGpu = false;
      pixel_probe_capture.light_cap_reached = BoundLightCaptures_ >= 512;
      CaptureBoundLight_ = false;
      {
        double cross_ms = 0.0;
        UScopedPhase cross_phase(&cross_ms);
        DrawCrossInstancedBatches(draw.crossBatches, vp, textures,
                                  draw.meshRevision, draw.cullRevision);
        if (WorldInstance)
        {
          WorldInstance->GetPhysicsTelemetryMutable().SceneOpaqueCrossMs =
              cross_ms;
        }
      }
    }
    if (pixel_probe_capture.probe_id != 0)
    {
      CaptureOpaquePixelProbe(pixel_probe_capture);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      WriteFragments(pixel_probe_capture,WorldInstance->GetStreamingFrameEpoch(), GreedyGpuOpaque,
                     camera->GetProjection() * camera->GetViewMatrix());
#endif
    }
    west_wet_packet_scope.AfterOpaque();
    west_transparent_packet::Scope west_transparent_packet_scope;
    // Skip full-FB depth copy when nothing transparent needs soft particles.
    if (!filtered_transparent.empty())
    {
      UScopedPhase depth_phase(&depth_ms);
      CUBA_ZONE("Scene.DepthCapture");
      OpaqueDepthCapture.CaptureFromDefaultFramebuffer();
    }
    GLboolean blendWasEnabled;
    glGetBooleanv(GL_BLEND, &blendWasEnabled);
    GLboolean cullWasEnabled;
    glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
    {
      UScopedPhase transparent_phase(&transparent_ms);
      CUBA_ZONE("Scene.Transparent");
      GreedyTransparentDrawContext tctx{draw.cache,
                                        filtered_transparent,
                                        vp,
                                        draw.meshRevision,
                                        draw.cullRevision,
                                        camera->GetRenderPosition(),
                                        WorldInstance->GetBlockRegistry(),
                                        textures};
      detail::CallingRenderThreadState().CaptureFluid =
          pixel_probe_capture.probe_id != 0;
      UGreedyTransparentPipeline::Draw(*this, tctx);
      detail::CallingRenderThreadState().CaptureFluid = false;
    }
    if (UJobStageTrace::VisualBlackTraceEnabled())
    {
      const glm::mat4 coverage_view = camera->GetViewMatrix();
      const glm::mat4 coverage_projection = camera->GetProjection();
      const glm::mat4 coverage_vp = coverage_projection * coverage_view;
      NoteFrustumCoverageGaps(
          *WorldInstance, UnderwaterFogPass_, draw.cache,
          Frustum::FromViewProjection(coverage_vp), camera->GetRenderPosition(),
          draw.opaqueCutoutRefs, draw.transparentRefs, filtered_opaque,
          filtered_transparent, GreedyGpuOpaque, GreedyGpuCutout,
          GreedyGpuTransparent,
          dynamic_cast<UMdiVertexPoolStore *>(&MeshStore()), textures,
          coverage_vp, coverage_view, coverage_projection, pixel_probe_capture,
          LastOpaquePackedDrawTrace);
    }
    west_transparent_packet_scope.Finish();
    west_wet_packet_scope.Finish();
    if (full_transparency && !full_transparency->Logged)
      FinishFullTransparentField(*WorldInstance, *full_transparency, pixel_probe_capture);
    if (cullWasEnabled)
    {
      glEnable(GL_CULL_FACE);
    }
    else
    {
      glDisable(GL_CULL_FACE);
    }
    if (!blendWasEnabled)
    {
      glDisable(GL_BLEND);
    }
  }
  else
  {
    const auto &blockInstances = mesh_service->PrepareFaceInstances(
        WorldInstance->GetBlockWorld(), WorldInstance->GetBlockRegistry(), camera);
    // Borrow only for this call. Batches retain values, never cache pointers.
    std::vector<const BlockInstance *> ready;
    ready.reserve(blockInstances.size());
    for (const auto &instance : blockInstances)
    {
      const glm::vec3 pos(instance.model[3]);
      const auto chunk = UChunkManager::WorldToChunk(glm::ivec3(glm::floor(pos)));
      if (WorldInstance->GetColumnRenderableState({chunk.x, chunk.z}).draw_ok)
        ready.push_back(&instance);
    }
    PrepareRenderBatchesFromBlocks(ready, textures, meshRevision, useBatchCache);
    glm::mat4 dummy_mvp = camera->GetMvpMatrix();
    RenderBatches(dummy_mvp);
  }

  {
    UScopedPhase overlays_phase(&overlays_ms);
    CUBA_ZONE("Scene.Overlays");
    RenderSelectionOutline();
    RenderBlockCrackOverlay();
    if (WorldInstance)
    {
      if (auto break_camera = WorldInstance->GetCurrentUserCamera())
      {
        const glm::mat4 view = break_camera->GetViewMatrix();
        const glm::mat4 proj = break_camera->GetProjection();
        const glm::mat4 view_inv = glm::inverse(view);
        const glm::vec3 camera_right = glm::normalize(glm::vec3(view_inv[0]));
        const glm::vec3 camera_up = glm::normalize(glm::vec3(view_inv[1]));
        const float dt = static_cast<float>(break_camera->GetDeltaTime());
        BlockBreakFx.UpdateAndRender(*WorldInstance, dt, proj * view,
                                     camera_right, camera_up);
      }
    }
    RenderBiomeDebugOverlay();
    if (WorldInstance)
    {
      CreatureDraw_.Render(*WorldInstance, *this, Render);
      SetInfluenceFxWorld(WorldInstance.get());
      UInfluenceFxSystem::Get().RegisterSink();
      if (auto camera = WorldInstance->GetCurrentUserCamera())
      {
        const glm::mat4 view_proj =
            camera->GetProjection() * camera->GetViewMatrix();
        InfluenceFx.UpdateAndRender(view_proj,
                                    static_cast<float>(camera->GetDeltaTime()));
      }
    }
  }

  // Active object preview disabled to avoid per-frame resource churn

  auto t_end = std::chrono::high_resolution_clock::now();
  DurationDrawSceneMks =
      std::chrono::duration<double, std::micro>(t_end - t_begin).count();
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.SceneFilterReadyMs = filter_ms;
    phys.SceneOpaqueDrawMs = opaque_ms;
    phys.SceneDepthCaptureMs = depth_ms;
    phys.SceneTransparentMs = transparent_ms;
    phys.SceneOverlaysMs = overlays_ms;
    const double total_ms = DurationDrawSceneMks / 1000.0;
    const double accounted =
        filter_ms + opaque_ms + depth_ms + transparent_ms + overlays_ms;
    phys.SceneSelfMs = std::max(0.0, total_ms - accounted);
  }
}

void UGeometryEngine::ShowTransientMessage(const std::string &msg,
                                           double seconds)
{
  TransientMessage = msg;
  TransientMessageUntil =
      std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count() +
      seconds;
}

GLuint UGeometryEngine::InspectBlockGpuTexture(BlockId block_id,
                                               bool *map_has_entry) const
{
  if (!TextureCubeStorageInstance)
  {
    if (map_has_entry)
    {
      *map_has_entry = false;
    }
    return 0;
  }
  const auto &textures = TextureCubeStorageInstance->GetTextures();
  const auto it = textures.find(static_cast<size_t>(block_id));
  if (it == textures.end())
  {
    if (map_has_entry)
    {
      *map_has_entry = false;
    }
    return 0;
  }
  if (map_has_entry)
  {
    *map_has_entry = true;
  }
  return it->second.GetTextureId();
}

void UGeometryEngine::SetRenderSettings(const RenderSettings &settings)
{
  Render = settings;
  SetGradientSky(Render.GradientSky);
  BlockBatchesValid = false;
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  DestroyFaceQuadBuffers();
}

bool UGeometryEngine::PrepareRenderBatchesFromBlocks(
    const std::vector<const BlockInstance *> &instances,
    const std::map<size_t, UTextureCube> &textures, uint64_t revision, bool allowReuse)
{
  // Culling and column readiness may change independently of mesh revision.
  if (allowReuse && BlockBatchesValid && CachedInstanceCount == instances.size() &&
      CachedMeshRevision == revision)
  {
    struct Cursor
    {
      const RenderBatch *batch;
      size_t next{};
    };
    std::unordered_map<size_t, Cursor> cursors;
    for (const auto &batch : renderBatches)
      cursors.emplace(batch.blockTypeId, Cursor{&batch});
    const auto matches = [&](const BlockInstance *instance) {
      const auto id = static_cast<size_t>(instance->Id);
      const auto found = cursors.find(id);
      if (found == cursors.end())
        return false;
      auto &cursor = found->second;
      const auto &batch = *cursor.batch;
      const auto i = cursor.next++;
      if (i == 0)
      {
        const auto texture = textures.find(id);
        if (texture == textures.end() || texture->second.GetTextureId() != batch.textureID)
          return false;
      }
      return i < batch.ModelMatrices.size() && batch.ModelMatrices[i] == instance->model &&
             batch.faceIndices[i] == static_cast<float>(instance->faceIndex) &&
             batch.quadSizes[i] == instance->quadSize;
    };
    if (std::all_of(instances.begin(), instances.end(), matches) &&
        std::all_of(cursors.begin(), cursors.end(), [](const auto &entry) {
          return entry.second.next == entry.second.batch->ModelMatrices.size();
        }))
      return false;
  }

  BlockBatchesValid = false;
  renderBatches.clear();
  std::unordered_map<size_t, RenderBatch> batchMap;
  size_t retained = 0;
  for (const auto *instance : instances)
  {
    const auto id = static_cast<size_t>(instance->Id);
    auto &batch = batchMap[id];
    if (batch.ModelMatrices.empty())
    {
      const auto texture = textures.find(id);
      if (texture == textures.end())
        continue;
      batch.blockTypeId = id;
      batch.textureID = texture->second.GetTextureId();
    }
    batch.ModelMatrices.push_back(instance->model);
    batch.faceIndices.push_back(static_cast<float>(instance->faceIndex));
    batch.quadSizes.push_back(instance->quadSize);
    ++retained;
  }
  for (auto &pair : batchMap)
    if (!pair.second.ModelMatrices.empty())
      renderBatches.push_back(std::move(pair.second));
  CachedInstanceCount = retained;
  CachedMeshRevision = revision;
  BlockBatchesValid = true;
  return true;
}

void UGeometryEngine::RenderBatches(const glm::mat4 &mvp_matrix)
{
  for (const auto &batch : renderBatches)
  {
    DrawBatch(batch, mvp_matrix);
  }
}

void UGeometryEngine::DrawBatch(const RenderBatch &batch,
                                const glm::mat4 &mvp_matrix)
{
  if (batch.ModelMatrices.empty())
  {
    if (VerboseLogging)
      std::cout << "DrawBatch: Empty batch, skipping" << std::endl;
    return;
  }

  if (VerboseLogging)
    std::cout << "DrawBatch: Drawing " << batch.ModelMatrices.size()
              << " instances" << std::endl;

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
    return;

  struct BlockDrawInstance
  {
    glm::mat4 model;
    float faceIndex;
    float pad[3];
  };
  static_assert(sizeof(BlockDrawInstance) == sizeof(glm::mat4) + 4 * sizeof(float));
  const auto count = batch.ModelMatrices.size();
  const bool drawFaceQuads = Render.UseFaceQuadDraw() && batch.faceIndices.size() == count;
  const auto stride = drawFaceQuads ? sizeof(BlockDrawInstance) : sizeof(glm::mat4);
  if (count > static_cast<size_t>(std::numeric_limits<GLsizei>::max()) ||
      count > static_cast<size_t>(std::numeric_limits<GLsizeiptr>::max()) / stride)
    return;
  const GLsizei indexCount = drawFaceQuads ? 6 : 36;
  GLuint vao = drawFaceQuads ? faceVAO : cubeVAO;

  std::shared_ptr<UShaderProgram> activeShader = instancedShader;
  if (drawFaceQuads)
  {
    if (faceVAO == 0 && !InitFaceQuadBuffers())
    {
      return;
    }
    vao = faceVAO;
    activeShader = instancedFaceShader;
  }
  else if (!instancedShader)
  {
    return;
  }

  if (!activeShader || !activeShader->IsValid())
  {
    return;
  }

  const GlVertexBufferScope restore;
  glBindTexture(GL_TEXTURE_2D, batch.textureID);
  activeShader->Use();
  activeShader->SetInt("texture0", 0);
  if (drawFaceQuads && batch.blockTypeId != 0 && TextureCubeStorageInstance)
  {
    SetBlockAnimUniforms(activeShader, static_cast<BlockId>(batch.blockTypeId),
                         TextureCubeStorageInstance->GetTextures());
  }

  const auto vp = camera->GetProjection() * camera->GetViewMatrix();
  const auto bytes = static_cast<GLsizeiptr>(count * stride);
  // Stream directly into the new store. Never issue a draw against an
  // earlier store after a failed allocation, or a partially written batch.
  glBindBuffer(GL_ARRAY_BUFFER, drawFaceQuads ? instanceBlockVBO : instanceVBO);
  glBufferData(GL_ARRAY_BUFFER, bytes, nullptr, GL_DYNAMIC_DRAW);
  if (glGetError() != GL_NO_ERROR)
  {
    activeShader->Unuse();
    return;
  }
  // The replacement store exists even if mapping or drawing later fails.
  (drawFaceQuads ? FaceStoreCount : CubeStoreCount) = count;
  auto *output = static_cast<unsigned char *>(
      glMapBufferRange(GL_ARRAY_BUFFER, 0, bytes, GL_MAP_WRITE_BIT));
  if (!output)
  {
    glGetError();
    activeShader->Unuse();
    return;
  }
  if (drawFaceQuads)
  {
    for (size_t i = 0; i < count; ++i)
    {
      const BlockDrawInstance instance{batch.ModelMatrices[i], batch.faceIndices[i], {}};
      std::memcpy(output + i * stride, &instance, sizeof(instance));
    }
  }
  else
  {
    for (size_t i = 0; i < count; ++i)
    {
      const auto mvp = vp * batch.ModelMatrices[i];
      std::memcpy(output + i * stride, &mvp, sizeof(mvp));
    }
  }

  const bool ready = glUnmapBuffer(GL_ARRAY_BUFFER) == GL_TRUE;
  if (drawFaceQuads && ready)
    activeShader->SetMat4("uVP", vp);
  if (glGetError() == GL_NO_ERROR && ready)
  {
    glBindVertexArray(vao);
    glDrawElementsInstanced(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, 0,
                            static_cast<GLsizei>(count));
  }

  activeShader->Unuse();
}

void UGeometryEngine::SetBlockAnimUniforms(
    const std::shared_ptr<UShaderProgram> &shader, BlockId blockId,
    const std::map<size_t, UTextureCube> &textures)
{
  int FrameCount = 1;
  const auto texIt = textures.find(static_cast<size_t>(blockId));
  if (texIt != textures.end())
  {
    FrameCount = static_cast<int>(texIt->second.GetNumTextureFrames());
  }
  if (FrameCount < 1)
  {
    FrameCount = 1;
  }

  const float materialTimeSec = SampleAnimationSeconds(AnimationClock.ElapsedSeconds());
  const float materialTimePhase = std::fmod(materialTimeSec, 100.0f) / 100.0f;
  int frame = 0;
  if (FrameCount > 1 && WorldInstance)
  {
    const BlockAnimationSpec &anim =
        WorldInstance->GetBlockRegistry().Animation(blockId);
    const int frametimeTicks = std::max(1, anim.FrametimeTicks);
    const float frameDuration = static_cast<float>(frametimeTicks) / 20.0f;
    if (frameDuration > 0.0f)
    {
      frame = static_cast<int>(materialTimeSec / frameDuration) % FrameCount;
      if (frame < 0)
      {
        frame = 0;
      }
    }
  }

  shader->SetInt("uAnimFrame", frame);
  shader->SetInt("uAnimFrameCount", FrameCount);
  shader->SetInt("uMaterialSeed", static_cast<int>(blockId));
  shader->SetFloat("uMaterialTimePhase", materialTimePhase);
  float textureVariation = 0.0f;
  if (WorldInstance)
  {
    const auto catalog =
        WorldInstance->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
    if (const BlockDefinition *definition =
            FindCatalogDefinition(catalog.get(), blockId))
    {
      textureVariation = definition->Render.TextureVariation;
    }
  }
  shader->SetFloat("uTextureVariation", textureVariation);
}

UFluidSurfaceMap *UGeometryEngine::BorrowFluidMediumForStreaming(const UWorld *world)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)world;
  return nullptr;
#else
  if (WorldInstance.get() != world || !FluidSurfaceProvider || !RenderBackends.Store ||
      std::strcmp(RenderBackends.Store->BackendName(), "cpu_staging") != 0 ||
      std::strcmp(FluidSurfaceProvider->BackendName(), "cpu_fluid_surface") != 0)
    return nullptr;
  return &FluidSurfaceProvider->Map();
#endif
}

void UGeometryEngine::PrepareFrameRendering()
{
  if (!WorldInstance)
  {
    return;
  }
  WorldInstance->EnsureDefaultCelestialBodies();
  if (const auto camera = WorldInstance->GetCurrentUserCamera())
    WorldInstance->RefreshSceneLightSampleBeforePaint(
        WorldPosToBlock(camera->GetRenderPosition()));
  WorldInstance->RefreshSkyVisualStateForRender();
  glm::mat3 inv_view_rot(1.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    inv_view_rot = glm::transpose(glm::mat3(camera->GetViewMatrix()));
  }
  FluidMap().ClearLastFrameStats();
  WeatherSample camera_weather;
  const auto weather_camera = WorldInstance->GetCurrentUserCamera();
  if (weather_camera)
  {
    camera_weather =
        WorldInstance->SampleWeatherAt(weather_camera->GetRenderPosition());
  }
  g_probe_fluid_map = &FluidMap();
  UnderwaterFogPass_.Update(*WorldInstance, Render, FluidMap(), BaseSkyColor,
                            inv_view_rot, &camera_weather,
                            BorrowFluidMediumForStreaming(WorldInstance.get()) != nullptr);
  skyColor = glm::vec4(UnderwaterFogPass_.GetSkyTint(), 1.0f);
  OverlayTintColor = UnderwaterFogPass_.GetOverlayTintColor();
  OverlayTintAlpha = UnderwaterFogPass_.GetOverlayTintAlpha();
  OverlayBlockId = UnderwaterFogPass_.GetOverlayBlockId();
  const FluidSurfaceMapFrameStats &fluid_stats = FluidMap().GetLastFrameStats();
  WorldInstance->SetLastFluidMapCpuMs(fluid_stats.CpuMs);
  WorldInstance->SetLastFluidMapGpuMs(fluid_stats.GpuMs);
  WorldInstance->SetLastFluidMapDirtyChunks(fluid_stats.DirtyChunksPending);
  WorldInstance->SetLastFluidMapFullRebuild(fluid_stats.FullRebuild);
}

PerformancePreset UGeometryEngine::EffectiveWeatherPreset() const
{
  if (!WorldInstance)
  {
    return Render.Preset;
  }
  // When SwapBuffers stalls (Wall ≪ Sim), cut weather/sky GPU cost.
  if (WorldInstance->GetLastSwapWaitMs() > 40.0 ||
      WorldInstance->GetWallFrameDelta() * 1000.0 > 50.0)
  {
    return PerformancePreset::Fast;
  }
  return Render.Preset;
}

void UGeometryEngine::ApplyFogUniforms(
    const std::shared_ptr<UShaderProgram> &shader, const glm::vec3 &cameraPos,
    bool applyBelowSurfaceFog)
{
  UnderwaterFogPass_.ApplyUniforms(shader, cameraPos, FluidMap(),
                                   applyBelowSurfaceFog,
                                   WorldInstance.get());
}

void UGeometryEngine::SetGreedyShaderMode(
    const std::shared_ptr<UShaderProgram> &shader, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, float shellAlphaThreshold)
{
  shader->SetInt("uAlphaCutout", alphaCutout ? 1 : 0);
  if (transparentPass)
  {
    shader->SetInt("uGreedyShaderMode", GreedyShaderModeToUniform(mode));
    shader->SetFloat("uShellAlphaThreshold", shellAlphaThreshold);
  }
  else
  {
    shader->SetInt("uGreedyShaderMode", 0);
    shader->SetFloat("uShellAlphaThreshold", 0.0f);
  }
}

namespace
{

bool DebugDisableOpaqueDepthGuard()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_DEBUG_DISABLE_OPAQUE_DEPTH_GUARD");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool EnvironmentFlagEnabled(const char *name)
{
  // Process-lifetime cache: getenv scans (and locks) the whole environment
  // block and this is polled from per-frame draw paths.
  static std::mutex cache_mutex;
  static std::unordered_map<std::string, bool> cache;
  std::lock_guard<std::mutex> lock(cache_mutex);
  const auto it = cache.find(name);
  if (it != cache.end())
  {
    return it->second;
  }
  const char *value = std::getenv(name);
  const bool enabled = value != nullptr && value[0] != '\0' && value[0] != '0';
  cache.emplace(name, enabled);
  return enabled;
}

struct FluidRenderDiagnosticWindow
{
  bool enabled = false;
  bool valid = true;
  float min_x = -std::numeric_limits<float>::infinity();
  float max_x = std::numeric_limits<float>::infinity();
};

const FluidRenderDiagnosticWindow &GetFluidRenderDiagnosticWindow()
{
  static const FluidRenderDiagnosticWindow window = []
  {
    FluidRenderDiagnosticWindow result{};
    const auto read_bound = [&](const char *name, float &bound)
    {
      const char *value = std::getenv(name);
      if (value == nullptr || value[0] == '\0')
      {
        return false;
      }
      char *end = nullptr;
      bound = std::strtof(value, &end);
      if (end == value || *end != '\0' || !std::isfinite(bound))
      {
        result.valid = false;
      }
      return true;
    };
    const bool has_min = read_bound("CUBA_FLUID_RENDER_MIN_X", result.min_x);
    const bool has_max = read_bound("CUBA_FLUID_RENDER_MAX_X", result.max_x);
    result.enabled = has_min || has_max;
    if (result.min_x > result.max_x)
    {
      result.valid = false;
    }
    return result;
  }();
  return window;
}

bool FluidRenderDiagnosticWindowContains(const glm::vec3 &camera_position)
{
  const FluidRenderDiagnosticWindow &window = GetFluidRenderDiagnosticWindow();
  if (!window.enabled)
  {
    return true;
  }
  return window.valid && std::isfinite(camera_position.x) &&
         camera_position.x >= window.min_x && camera_position.x <= window.max_x;
}

bool FluidRenderTraceEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled =
      EnvironmentFlagEnabled("CUBA_FLUID_RENDER_TRACE") ||
      EnvironmentFlagEnabled("CUBA_DEBUG_FLUID_FRAGMENT_MARKER");
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

bool DebugFluidFragmentMarkerEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled =
      EnvironmentFlagEnabled("CUBA_DEBUG_FLUID_FRAGMENT_MARKER");
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

void NoteFluidGpuDrawWitness(const GreedyGpuPassCache &cache,
                             const GreedyGpuBatch &batch,
                             const glm::vec3 &camera_position,
                             uint64_t frame_epoch, GreedyShaderMode mode,
                             uint8_t pass_ordinal, uint8_t submit_path,
                             bool mdi_eligible)
{
  if (!detail::CallingRenderThreadState().CaptureFluid ||
      !UJobStageTrace::VisualBlackTraceEnabled() ||
      !FluidRenderDiagnosticWindowContains(camera_position) ||
      pass_ordinal > 2 ||
      (pass_ordinal == 0 && mode != GreedyShaderMode::ShellDepthPrepass) ||
      (pass_ordinal > 0 && mode != GreedyShaderMode::TransparentColor))
  {
    return;
  }

  auto &last_epoch=detail::CallingRenderThreadState().FluidEpochs;
  const size_t pass_slot = pass_ordinal;
  if (last_epoch[pass_slot] == frame_epoch)
  {
    return;
  }
  last_epoch[pass_slot] = frame_epoch;

  VisualBlackTraceRecord record{};
  record.sample_kind = 19;
  record.frame_epoch = frame_epoch;
  record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
  record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
  record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
  record.cx = batch.chunkCoord.x;
  record.cy = batch.chunkCoord.y;
  record.cz = batch.chunkCoord.z;
  record.renderer_fluid_draw_witness_valid = 1;
  record.renderer_fluid_draw_witness_pass = static_cast<uint8_t>(mode);
  record.renderer_fluid_draw_witness_pass_ordinal = pass_ordinal;
  record.renderer_fluid_draw_witness_submit_path = submit_path;
  record.renderer_fluid_draw_witness_use_mdi = mdi_eligible ? 1u : 0u;
  record.renderer_fluid_draw_witness_pooled = batch.pooled ? 1u : 0u;
  record.renderer_fluid_draw_witness_block_id = batch.blockId;
  record.renderer_fluid_draw_witness_pool_vbo = cache.poolVbo;
  record.renderer_fluid_draw_witness_pool_ebo = cache.poolEbo;
  record.renderer_fluid_draw_witness_pool_live_vbo =
      cache.VertexPool.VertexBuffer();
  record.renderer_fluid_draw_witness_pool_live_ebo =
      cache.VertexPool.IndexBuffer();
  const GLuint vertex_buffer = batch.pooled ? cache.poolVbo : batch.vbo;
  const GLuint index_buffer = batch.pooled ? cache.poolEbo : batch.ebo;
  record.renderer_fluid_draw_witness_vbo = vertex_buffer;
  record.renderer_fluid_draw_witness_ebo = index_buffer;
  record.renderer_fluid_draw_witness_vbo_is_buffer =
      vertex_buffer != 0 && glIsBuffer(vertex_buffer) == GL_TRUE ? 1u : 0u;
  record.renderer_fluid_draw_witness_ebo_is_buffer =
      index_buffer != 0 && glIsBuffer(index_buffer) == GL_TRUE ? 1u : 0u;
  record.renderer_fluid_draw_witness_gl_error_after_submit =
      static_cast<int32_t>(glGetError());

  GLboolean enabled = GL_FALSE;
  glGetBooleanv(GL_STENCIL_TEST, &enabled);
  record.renderer_fluid_draw_witness_stencil_test =
      enabled == GL_TRUE ? 1u : 0u;
  glGetIntegerv(GL_STENCIL_FUNC,
                &record.renderer_fluid_draw_witness_stencil_func);
  glGetIntegerv(GL_STENCIL_REF,
                &record.renderer_fluid_draw_witness_stencil_ref);
  glGetIntegerv(GL_STENCIL_VALUE_MASK,
                &record.renderer_fluid_draw_witness_stencil_value_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK,
                &record.renderer_fluid_draw_witness_stencil_write_mask);
  glGetIntegerv(GL_STENCIL_FAIL,
                &record.renderer_fluid_draw_witness_stencil_fail);
  glGetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL,
                &record.renderer_fluid_draw_witness_stencil_depth_fail);
  glGetIntegerv(GL_STENCIL_PASS_DEPTH_PASS,
                &record.renderer_fluid_draw_witness_stencil_depth_pass);
  glGetBooleanv(GL_DEPTH_TEST, &enabled);
  record.renderer_fluid_draw_witness_depth_test = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &enabled);
  record.renderer_fluid_draw_witness_depth_write = enabled == GL_TRUE ? 1u : 0u;
  glGetIntegerv(GL_DEPTH_FUNC, &record.renderer_fluid_draw_witness_depth_func);
  GLboolean color_mask[4] = {GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE};
  glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
  for (size_t channel = 0; channel < 4; ++channel)
  {
    if (color_mask[channel] == GL_TRUE)
    {
      record.renderer_fluid_draw_witness_color_write_mask |=
          static_cast<uint8_t>(1u << channel);
    }
  }
  GLint state_value = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state_value);
  record.renderer_fluid_draw_witness_vao =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_array_buffer =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_element_buffer =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_draw_framebuffer =
      static_cast<uint32_t>(std::max(state_value, 0));

  GLint old_copy_read_buffer = 0;
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
  const auto query_buffer = [&](GLuint buffer, uint64_t &size_out,
                                int32_t &bind_error_out,
                                int32_t &query_error_out)
  {
    if (buffer == 0)
    {
      return;
    }
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    bind_error_out = static_cast<int32_t>(glGetError());
    GLint64 size = 0;
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
    query_error_out = static_cast<int32_t>(glGetError());
    size_out = static_cast<uint64_t>(std::max<GLint64>(size, 0));
  };
  query_buffer(vertex_buffer, record.renderer_fluid_draw_witness_vbo_bytes,
               record.renderer_fluid_draw_witness_vbo_bind_error,
               record.renderer_fluid_draw_witness_vbo_query_error);
  query_buffer(index_buffer, record.renderer_fluid_draw_witness_ebo_bytes,
               record.renderer_fluid_draw_witness_ebo_bind_error,
               record.renderer_fluid_draw_witness_ebo_query_error);
  glBindBuffer(GL_COPY_READ_BUFFER,
               static_cast<GLuint>(std::max(old_copy_read_buffer, 0)));
  UJobStageTrace::NoteVisualBlack(record);
}

} // namespace

namespace
{
void TraceSurfaceDrawState(const std::shared_ptr<UShaderProgram> &shader,
                          const GreedyGpuPassCache &cache, size_t row,
                          uint64_t frame, unsigned path,
                          const UChunkMeshCache *source)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  static unsigned writes = 0;
  static const bool enabled = [] {
    const auto *value = std::getenv("CUBA_SURFACE_LIGHT_DIAGNOSTICS");
    return value && value[0] == '1';
  }();
  if (!enabled || frame < 1 || frame > 5 ||
      writes >= 10 || row >= cache.batches.size())
    return;
  const auto &batch = cache.batches[row];
  if (batch.chunkCoord != glm::ivec3(1, -3, 3))
    return;
  ++writes;
  std::ostringstream out;
  out << "frame=" << frame << " path=" << path << " row=" << row
      << " block=" << batch.blockId << " old_error=" << glGetError();
  GLint active_program = 0, active_texture = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &active_program);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
  out << " program=" << active_program << " expected_program=" << shader->GetProgramID();
  const auto uniform = [&](const char *name)
  {
    GLint value = -1;
    const auto at = shader->GetUniformLocation(name);
    if (at >= 0) glGetUniformiv(shader->GetProgramID(), at, &value);
    out << ' ' << name << '=' << value;
    return value;
  };
  uniform("uUseSurfaceSectionLight");
  uniform("uUseSurfaceSectionLightDrawTable");
  const GLint atlas_unit = uniform("uSectionLightAtlas");
  const GLint table_unit = uniform("uSectionLightBindings");
  const auto words = batch.renderLightBinding ? batch.renderLightBinding->ShaderWords()
                                             : SectionLightDrawTable::Words{};
  out << " lease=" << bool(batch.renderLightBinding);
  if (source)
  {
    const GreedyBatchRef ref{batch.chunkCoord, batch.batchIndex, batch.blockId};
    const auto *cpu = source->TryGetGreedyBatch(ref);
    out << " cpu_batch=" << bool(cpu)
        << " cpu_lease=" << (cpu && bool(cpu->renderLightBinding))
        << " section_lease=" << bool(source->GetPublishedRenderLightBinding(batch.chunkCoord))
        << " published_geom=" << source->GetChunkMeshRevision(batch.chunkCoord);
  }
  for (auto word : words) out << " expected_word=" << word;
  std::array<GLuint, 4> incarnation{};
  const auto inc_at = shader->GetUniformLocation("uSectionLightTableIncarnation");
  if (inc_at >= 0) glGetUniformuiv(shader->GetProgramID(), inc_at, incarnation.data());
  out << " shader_inc=" << incarnation[0] << ',' << incarnation[1];
  GLint attrib_buffer = 0, divisor = 0, stride = 0, array_enabled = 0;
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &attrib_buffer);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &array_enabled);
  out << " attribute=" << array_enabled << ',' << attrib_buffer << ',' << divisor << ',' << stride;
  if (attrib_buffer && array_enabled)
  {
    void *offset = nullptr;
    glGetVertexAttribPointerv(7, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
    GLint old_copy = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy);
    glBindBuffer(GL_COPY_READ_BUFFER, attrib_buffer);
    SectionLightDrawTable::Words actual{};
    glGetBufferSubData(GL_COPY_READ_BUFFER,
        static_cast<GLintptr>(reinterpret_cast<uintptr_t>(offset) + row * stride),
        sizeof(actual), actual.data());
    glBindBuffer(GL_COPY_READ_BUFFER, old_copy);
    for (auto word : actual) out << " actual_word=" << word;
  }
  for (const auto unit : {atlas_unit, table_unit})
  {
    if (unit < 0 || unit >= 16) continue;
    glActiveTexture(GL_TEXTURE0 + unit);
    GLint texture = 0, width = 0, format = 0;
    const GLenum target = unit == atlas_unit ? GL_TEXTURE_3D : GL_TEXTURE_2D;
    glGetIntegerv(unit == atlas_unit ? GL_TEXTURE_BINDING_3D : GL_TEXTURE_BINDING_2D, &texture);
    if (texture)
    {
      glGetTexLevelParameteriv(target, 0, GL_TEXTURE_WIDTH, &width);
      glGetTexLevelParameteriv(target, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    }
    out << " texture=" << unit << ',' << texture << ',' << width << ',' << format;
  }
  glActiveTexture(active_texture);
  glValidateProgram(shader->GetProgramID());
  GLint valid = 0;
  glGetProgramiv(shader->GetProgramID(), GL_VALIDATE_STATUS, &valid);
  char log[512]{};
  if (!valid) glGetProgramInfoLog(shader->GetProgramID(), sizeof(log), nullptr, log);
  out << " valid=" << valid << " error=" << glGetError() << " log=" << log;
  CubatariumLogInfo("SurfaceLightDrawState", out.str());
#endif
}
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
void BindGreedySurfacePoint(UShaderProgram &shader, const glm::mat4 &vp,
                            bool enrolled)
{
  static const bool disabled = []
  {
    const auto *value = std::getenv("CUBA_DISABLE_GREEDY_SURFACE_RESOLVER");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  if (!enrolled || disabled)
  {
    shader.SetInt("uSurfacePointMode", 0);
    return;
  }
  shader.SetInt("uSurfacePointMode", 2);
  std::array<GLint, 4> viewport{};
  std::array<GLfloat, 2> depth{};
  GLint samples{}, clipOrigin{GL_LOWER_LEFT}, clipDepth{GL_NEGATIVE_ONE_TO_ONE};
  glGetIntegerv(GL_VIEWPORT, viewport.data());
  glGetFloatv(GL_DEPTH_RANGE, depth.data());
  glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
  if (GLEW_VERSION_4_5 || GLEW_ARB_clip_control)
  {
    glGetIntegerv(GL_CLIP_ORIGIN, &clipOrigin);
    glGetIntegerv(GL_CLIP_DEPTH_MODE, &clipDepth);
  }
  if (viewport[2] <= 0 || viewport[3] <= 0 || samples ||
      clipOrigin != GL_LOWER_LEFT || clipDepth != GL_NEGATIVE_ONE_TO_ONE ||
      glIsEnabled(GL_DEPTH_CLAMP) || glIsEnabled(GL_POLYGON_OFFSET_FILL) ||
      !std::isfinite(depth[0]) || !std::isfinite(depth[1]) || depth[0] == depth[1])
    return;
  const glm::dmat4 exactInput(vp);
  const double determinant = glm::determinant(exactInput);
  if (!std::isfinite(determinant) || determinant == 0.0)
    return;
  const glm::mat4 inverse(glm::inverse(exactInput));
  for (int col = 0; col != 4; ++col)
    for (int row = 0; row != 4; ++row)
      if (!std::isfinite(inverse[col][row]))
        return;
  shader.SetVec4("uSurfaceViewport", glm::vec4(viewport[0], viewport[1], viewport[2], viewport[3]));
  shader.SetVec2("uSurfaceDepthRange", glm::vec2(depth[0], depth[1]));
  shader.SetMat4("uSurfaceInverseMvp", inverse);
  shader.SetInt("uSurfacePointMode", 1);
}
#endif
} // namespace

void UGeometryEngine::DrawGreedyGpuBatches(
    GreedyGpuPassCache &cache, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, float shellAlphaThreshold)
{
  if (cache.batches.empty())
  {
    return;
  }
  if (greedyMeshVAO == 0 && !InitGreedyMeshBuffers())
  {
    return;
  }
  if (!greedyShader || !greedyShader->IsValid())
  {
    return;
  }

  glm::vec3 camera_position(0.0f);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
    }
  }
  if(!west_transparent_guard::AllowProgramUse(greedyShader->GetProgramID()))return;
  greedyShader->Use();
  greedyShader->SetMat4("mvp_matrix", vp);
  greedyShader->SetInt("texture0", 0);
  SetGreedyShaderMode(greedyShader, transparentPass ? alphaCutout : false,
                      transparentPass, mode, shellAlphaThreshold);
  const auto set_alpha_cutout_for_batch = [&](bool material_alpha_cutout)
  {
    const bool enabled = ShouldUseGreedyAlphaCutout(
        transparentPass, alphaCutout, material_alpha_cutout);
    greedyShader->SetInt("uAlphaCutout", enabled ? 1 : 0);
  };
  greedyShader->SetFloat(
      "uDebugTransparentFragmentMarker",
      transparentPass && mode == GreedyShaderMode::TransparentColor &&
              DebugTransparentFragmentMarkerEnabled(camera_position)
          ? 1.0f
          : 0.0f);
  greedyShader->SetFloat("uDebugFluidFragmentMarker", 0.0f);
  const bool opaqueDepthGuard = transparentPass &&
                                mode != GreedyShaderMode::ShellDepthPrepass &&
                                !DebugDisableOpaqueDepthGuard();
  if (opaqueDepthGuard)
  {
    OpaqueDepthCapture.Bind();
  }
  greedyShader->SetFloat("uLightPreviewOverride", 0.0f);
  greedyShader->SetFloat("uLightPreviewFade", 0.0f);
  OpaqueDepthCapture.ApplyShaderUniforms(greedyShader, opaqueDepthGuard);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    camera_position = camera->GetRenderPosition();
    // alphaCutout here is shader discard mode (GPF5 merges solid+cutout), not
    // a dedicated cutout-only pass — still apply underwater fog to opaque.
    // Submerged camera: the transparent (fluid) pass needs the underwater fog
    // uniforms as well, or the water plane stays raw above a fogged floor.
    ApplyFogUniforms(
        greedyShader, camera_position,
        cutum::ShouldApplyBelowSurfaceFogToPass(
            transparentPass, /*alpha_cutout=*/false,
            UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
  }
  ApplyGreedyEnvironmentUniforms(greedyShader);
  glActiveTexture(GL_TEXTURE0);

  glBindVertexArray(greedyMeshVAO);
  const GLsizei kStride = static_cast<GLsizei>(sizeof(GreedyMeshVertex));
  uint64_t draw_cmds = 0;
  uint64_t fluid_draw_calls = 0;
  uint64_t fluid_draw_indices = 0;
  const bool fluid_trace = transparentPass &&
                           FluidRenderTraceEnabled(camera_position) &&
                           WorldInstance != nullptr;
  const bool fluid_marker = transparentPass &&
                            mode == GreedyShaderMode::TransparentColor &&
                            DebugFluidFragmentMarkerEnabled(camera_position) &&
                            WorldInstance != nullptr;
  IUMeshGpuStore &store = MeshStore();
  const bool use_mdi = store.SupportsMultiDrawIndirect() &&
                       cache.usesVertexPool && cache.poolVbo != 0 &&
                       cache.poolEbo != 0;
  west_transparent_packet::Backend(transparentPass,store.BackendName(),use_mdi);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  BindGreedySurfacePoint(*greedyShader, vp,
      !use_mdi && WorldInstance && RenderBackends.Mesher &&
      std::strcmp(store.BackendName(), "cpu_staging") == 0 &&
      std::strcmp(RenderBackends.Mesher->BackendName(), "cpu_greedy") == 0);
#endif
  const bool physical_light =
      WorldInstance &&
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  greedyShader->SetBool("uUseSurfaceSectionLight", physical_light);
  greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
  SectionLightDrawTable::DisableAttribute();
  if (physical_light)
  {
    if (!SectionLightOwner || !SectionLightOwner->Bind(7, 8))
    {
      glBindVertexArray(0);
      glActiveTexture(GL_TEXTURE0);
      greedyShader->Unuse();
      return;
    }
    SectionLightOwner->CollectRetired();
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(
        greedyShader->GetUniformLocation("uSectionLightTableIncarnation"), 1,
        incarnation.data());
    glActiveTexture(GL_TEXTURE0);
  }
  std::unordered_set<const SectionRenderLightBinding *> refreshed_light;
  const auto refresh_surface_light =
      [&](const std::shared_ptr<SectionRenderLightBinding> &binding)
  {
    if (!binding || !binding->IsLive())
      return false;
    if (refreshed_light.insert(binding.get()).second)
    {
      const auto field =
          WorldInstance->GetBlockWorld().GetChunkManager().GetSectionLightField(
              binding->GeometryInputs().coord);
      const auto &previous = binding->LightSnapshot();
      if (field && (field->GetIncarnation() != previous.FieldIncarnation() ||
                    field->GetRevision() != previous.FieldRevision()))
      {
        const auto current =
            WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
                binding->GeometryInputs().coord);
        if (current && current->MatchesGeometry(binding->GeometryInputs()))
          (void)SectionLightOwner->Refresh(binding, binding->WorldEpoch(),
                                           *current);
      }
    }
    return true;
  };
  const auto prepare_direct_surface_light = [&](const GreedyGpuBatch &batch,
                                                 std::array<uint32_t, 4> *observe_words = nullptr)
  {
    greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!transparentPass && activeProbeGrid && activeProbeGrid->probe->fragments)
      glUniform1ui(activeProbeGrid->probe->fragments->batchLocation,
                   GLuint(&batch - cache.batches.data()));
#endif
    if (!physical_light)
      return true;
    if (!refresh_surface_light(batch.renderLightBinding))
      return false;
    const auto words = SectionLightOwner->PrepareDraw(batch.renderLightBinding);
    if (!words)
      return false;
    if (observe_words)
      *observe_words = *words;
    glUniform4uiv(
        greedyShader->GetUniformLocation("uSurfaceSectionLightHandle"), 1,
        words->data());
    glActiveTexture(GL_TEXTURE0);
    return true;
  };
  std::vector<SectionLightDrawTable::Words> light_rows;
  std::vector<uint8_t> resident_light_rows;
  if (physical_light && use_mdi && store.SupportsDrawLightRows() &&
      cache.batches.size() <= SectionLightDrawTable::MaxRows)
  {
    light_rows.resize(cache.batches.size());
    resident_light_rows.resize(cache.batches.size());
    for (size_t n = 0; n < cache.batches.size(); ++n)
    {
      const auto &binding = cache.batches[n].renderLightBinding;
      if (refresh_surface_light(binding) &&
          SectionLightOwner->IsResident(binding))
      {
        light_rows[n] = binding->ShaderWords();
        resident_light_rows[n] = 1;
      }
    }
  }
  bool light_draw_table_bound = false;
  const auto note_surface_submit =
      [&](unsigned path, const GreedyGpuBatch &batch)
  {
    if (physical_light && ++SurfacePhysicalDrawCounts_[path] == 1)
      CubatariumLogInfo(
          "SectionLightSurface",
          "first_physical_cpu_submit path=" + std::to_string(path) +
              " coord=(" + std::to_string(batch.chunkCoord.x) + "," +
              std::to_string(batch.chunkCoord.y) + "," +
              std::to_string(batch.chunkCoord.z) + ")");
  };
  const auto capture_cpu_light = [&](const GreedyGpuBatch &batch,
                                     std::optional<uint32_t> row,
                                     uint32_t command_buffer = 0)
  {
    if (!CaptureBoundLight_ || !physical_light || BoundLightCaptures_ >= 512)
      return;
    const auto origin = batch.chunkCoord * CHUNK_SIZE;
    const auto delta = glm::max(
        glm::max(glm::vec3(origin) - glm::vec3(.5f) - camera_position,
                 camera_position - (glm::vec3(origin) + glm::vec3(15.5f))),
        glm::vec3(0.0f));
    if (activeProbeGrid ? !activeProbeGrid->Includes(glm::vec3(origin))
                        : ((batch.blockId != 560 && batch.blockId != 376) ||
                           glm::dot(delta, delta) > 32.0f * 32.0f))
      return;
    const auto &binding = batch.renderLightBinding;
    if (!binding || !binding->IsLive() || !binding->LightSnapshot().Volume())
      return;
    std::array<uint32_t, 5> command{};
    if (row)
    {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      if (!command_buffer)
        return;
      GLint previous = 0;
      glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
      glBindBuffer(GL_COPY_READ_BUFFER, command_buffer);
      GLint64 size = 0;
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
      const auto offset = GLintptr(*row) * sizeof(command);
      if (size >= offset + sizeof(command))
        glGetBufferSubData(GL_COPY_READ_BUFFER, offset, sizeof(command),
                           command.data());
      glBindBuffer(GL_COPY_READ_BUFFER, GLuint(previous));
      // Match the GPU-consumed command to this exact indexed geometry and
      // its instanced handle row. Culled commands cannot manufacture a draw.
      if (size < offset + sizeof(command) ||
          command[0] != uint32_t(batch.indexCountGl) || command[1] != 1 ||
          command[2] != batch.eboByteOffset / sizeof(uint32_t) ||
          command[3] != batch.vboByteOffset / sizeof(GreedyMeshVertex) ||
          command[4] != *row)
        return;
#else
      return;
#endif
    }
    ++BoundLightCaptures_;
    if (!BoundLightProbe_)
      BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
    const auto &snapshot = binding->LightSnapshot();
    auto capture =
        std::make_shared<BoundSectionLightCapture>(BoundLightProbe_->Capture(
            greedyShader->GetProgramID(), binding->ShaderWords(), origin,
            *snapshot.Volume(), row));
    capture->frame_epoch = WorldInstance->GetStreamingFrameEpoch();
    capture->world_epoch = binding->WorldEpoch();
    capture->field_incarnation = snapshot.FieldIncarnation();
    capture->field_revision = snapshot.FieldRevision();
    capture->geometry_incarnation =
        binding->GeometryInputs().stamps[0].incarnation;
    capture->geometry_content = binding->GeometryInputs().stamps[0].content;
    capture->indirect_buffer = command_buffer;
    capture->indirect_command = command;
    capture->geometry_command = {
        uint32_t(batch.indexCountGl),
        uint32_t(batch.eboByteOffset / sizeof(uint32_t)),
        uint32_t(batch.vboByteOffset / sizeof(GreedyMeshVertex))};
    detail::CallingRenderThreadState().CpuWitnesses()[{batch.chunkCoord.x, batch.chunkCoord.y,
                                 batch.chunkCoord.z, batch.batchIndex,
                                 batch.blockId}] = {binding, capture};
  };
  const bool regional_weather =
      WorldInstance && WorldInstance->HasRegionalWeather();
  const auto is_fluid_block = [&](BlockId block_id)
  {
    return fluid_trace && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              block_id) == BlockRenderStyle::Fluid;
  };
  const auto note_fluid_single_submit =
      [&](const GreedyGpuBatch &batch, uint8_t submit_path)
  {
    if (!is_fluid_block(batch.blockId))
    {
      return;
    }
    ++fluid_draw_calls;
    fluid_draw_indices +=
        static_cast<uint64_t>(std::max(batch.indexCountGl, 0));
    if (WorldInstance)
    {
      NoteFluidGpuDrawWitness(cache, batch, camera_position,
                              WorldInstance->GetStreamingFrameEpoch(), mode,
                              detail::CallingRenderThreadState().FluidPassOrdinal, submit_path,
                              use_mdi);
    }
  };
  const auto note_fluid_group_submit =
      [&](BlockId block_id, size_t begin, size_t end, uint8_t submit_path)
  {
    if (!is_fluid_block(block_id))
    {
      return;
    }
    ++fluid_draw_calls;
    for (size_t index = begin; index < end; ++index)
    {
      fluid_draw_indices +=
          static_cast<uint64_t>(std::max(cache.batches[index].indexCountGl, 0));
    }
    if (WorldInstance)
    {
      for (size_t index = begin; index < end; ++index)
      {
        const GreedyGpuBatch &batch = cache.batches[index];
        if (!is_fluid_block(batch.blockId))
        {
          continue;
        }
        NoteFluidGpuDrawWitness(cache, batch, camera_position,
                                WorldInstance->GetStreamingFrameEpoch(), mode,
                                detail::CallingRenderThreadState().FluidPassOrdinal, submit_path,
                                use_mdi);
        break;
      }
    }
  };
  const bool generic_gpu_draw_state_window =
      !transparentPass && mode == GreedyShaderMode::TransparentColor &&
      detail::CallingRenderThreadState().CaptureGpu && WorldInstance != nullptr;
  glm::vec3 draw_witness_camera_position(0.0f);
  bool gpu_draw_witness_window = !transparentPass &&
                                 mode == GreedyShaderMode::TransparentColor &&
                                 PixelProbeGpuRangeWitnessEnabled();
  if (gpu_draw_witness_window && WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      draw_witness_camera_position = camera->GetRenderPosition();
    }
    else
    {
      gpu_draw_witness_window = false;
    }
  }
  else
  {
    gpu_draw_witness_window = false;
  }
  if (gpu_draw_witness_window)
  {
    const glm::vec3 delta =
        draw_witness_camera_position - glm::vec3(-2693.6f, 70.0f, 55.9646f);
    gpu_draw_witness_window = glm::dot(delta, delta) <= 64.0f;
  }
  const auto is_m483_draw_witness_batch = [&](size_t batch_index)
  {
    return gpu_draw_witness_window && batch_index < cache.batches.size() &&
           IsM483DrawStateTarget(cache.batches[batch_index], batch_index,
                                 draw_witness_camera_position);
  };
  const auto note_m483_draw_state = [&]()
  {
    if (!detail::CallingRenderThreadState().GpuCurrent.valid ||
        !UJobStageTrace::VisualBlackTraceEnabled() || !WorldInstance)
    {
      return;
    }
    VisualBlackTraceRecord trace{};
    trace.sample_kind = 17;
    trace.frame_epoch = WorldInstance->GetStreamingFrameEpoch();
    trace.cx = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.x;
    trace.cy = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.y;
    trace.cz = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.z;
    trace.camera_x =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.x));
    trace.camera_y =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.y));
    trace.camera_z =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.z));
    trace.renderer_pixel_voxel_hit_x = -2701;
    trace.renderer_pixel_voxel_hit_y = 52;
    trace.renderer_pixel_voxel_hit_z = 75;
    trace.renderer_pixel_voxel_hit_block_id = 573;
    trace.renderer_pixel_voxel_mesh_ray_gpu_batch_index =
        detail::CallingRenderThreadState().GpuCurrent.batch_index;
    trace.renderer_pixel_voxel_mesh_ray_gpu_command_slot =
        detail::CallingRenderThreadState().GpuCurrent.command_slot;
    trace.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
    CopyGpuOpaqueDrawStateWitness(detail::CallingRenderThreadState().GpuCurrent, trace);
    UJobStageTrace::NoteVisualBlack(trace);
  };
  if (use_mdi)
  {
    // Local indices + baseVertex: attribs at buffer origin once.
    glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cache.poolEbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, nullptr);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(
        1, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, faceIndex)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(
        2, 2, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, u)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(
        3, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, skyLight)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(
        4, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, blockLight)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(
        5, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, wetness)));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(
        6, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, lightPreview)));
    glEnableVertexAttribArray(6);

    if (!light_rows.empty() && cache.LightDrawTable.Prepare(light_rows))
      light_draw_table_bound = cache.LightDrawTable.BindAttribute();
    if (!light_draw_table_bound)
      SectionLightDrawTable::DisableAttribute();
    glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);

    std::vector<DrawElementsIndirectCommand> cmds;
    size_t i = 0;
    while (i < cache.batches.size())
    {
      const GreedyGpuBatch &head = cache.batches[i];
      if (!head.pooled || head.indexCountGl <= 0)
      {
        ++i;
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(head.blockId));
      if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
      {
        ++i;
        continue;
      }

      const LightPreviewUniforms light_preview =
          ComputeLightPreviewUniforms(WorldInstance.get(), head.chunkCoord);
      size_t j = i + 1;
      const bool table_light =
          physical_light && light_draw_table_bound && resident_light_rows[i];
      while ((!physical_light || table_light) && j < cache.batches.size() &&
             cache.batches[j].pooled &&
             (!physical_light || resident_light_rows[j]) &&
             cache.batches[j].indexCountGl > 0 &&
             cache.batches[j].blockId == head.blockId &&
             cache.batches[j].AlphaCutout == head.AlphaCutout &&
             (!regional_weather ||
              cache.batches[j].chunkCoord == head.chunkCoord) &&
             (!WorldInstance ||
              [&]
              {
                const LightPreviewUniforms other = ComputeLightPreviewUniforms(
                    WorldInstance.get(), cache.batches[j].chunkCoord);
                return other.override_value == light_preview.override_value &&
                       std::abs(other.fade - light_preview.fade) < 1e-3f;
              }()))
      {
        ++j;
      }

      if (physical_light && !table_light && !prepare_direct_surface_light(head))
      {
        TraceSurfaceDrawState(greedyShader, cache, i,
            WorldInstance->GetStreamingFrameEpoch(), 4,
            &WorldInstance->GetMeshService().GetCache());
        i = j;
        continue;
      }
      greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", table_light);

      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, head.chunkCoord);
      }
      SetBlockAnimUniforms(greedyShader, head.blockId, textures);
      set_alpha_cutout_for_batch(head.AlphaCutout);
      const bool head_is_fluid =
          WorldInstance->GetBlockRegistry().GetRenderStyle(head.blockId) ==
          BlockRenderStyle::Fluid;
      greedyShader->SetFloat("uDebugFluidFragmentMarker",
                             fluid_marker && head_is_fluid ? 1.0f : 0.0f);
      // The active water texture (mt_water, id 575) already carries its own
      // alpha (0.42) — the earlier 0.75 multiplier stacked on it and made
      // the water nearly invisible. Keep fluid batches at native alpha.
      greedyShader->SetFloat("uFluidAlpha", 1.0f);
      greedyShader->SetFloat("uLightPreviewOverride",
                             light_preview.override_value);
      greedyShader->SetFloat("uLightPreviewFade", light_preview.fade);
      glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
      // P2: prefer GPU-resident 1:1 cmd table (instanceCount from compact).
      size_t witness_batch_index = cache.batches.size();
      if (gpu_draw_witness_window)
      {
        for (size_t k = i; k < j; ++k)
        {
          if (is_m483_draw_witness_batch(k))
          {
            witness_batch_index = k;
            break;
          }
        }
      }
      const bool has_draw_witness_batch =
          witness_batch_index < cache.batches.size();
      if (has_draw_witness_batch)
      {
        CaptureGpuOpaqueDrawState(cache, witness_batch_index, 1, vp);
      }
      const bool capture_generic_draw_state =
          generic_gpu_draw_state_window &&
          head.blockId == static_cast<BlockId>(573);
      GpuOpaqueDrawStateWitness generic_draw_state{};
      if (capture_generic_draw_state)
      {
        CaptureGpuOpaqueDrawState(cache, i, 1, vp);
        generic_draw_state = detail::CallingRenderThreadState().GpuCurrent;
      }
      const bool gpu_range_submitted =
          [&] {
            for (size_t n = i; n < j; ++n)
              TraceSurfaceDrawState(greedyShader, cache, n,
                  WorldInstance ? WorldInstance->GetStreamingFrameEpoch() : 0, 0,
                  WorldInstance ? &WorldInstance->GetMeshService().GetCache() : nullptr);
            return store.SubmitIndirectCommandsGpuRange(cache, i, j);
          }();
      if (has_draw_witness_batch)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = gpu_range_submitted;
      }
      if (gpu_range_submitted)
      {
        if (table_light)
          for (size_t n = i; n < j; ++n)
            capture_cpu_light(cache.batches[n], uint32_t(n),
                              cache.IndirectCmdsBuffer);
        note_surface_submit(table_light ? 0u : 1u, head);
        if (capture_generic_draw_state)
        {
          AppendGpuOpaqueDrawStateRangeWitness(
              generic_draw_state, cache, i, j,
              WorldInstance->GetStreamingFrameEpoch(), 1, true);
        }
        ++draw_cmds;
        note_fluid_group_submit(head.blockId, i, j, 1u);
      }
      else
      {
        const size_t cpu_command_count =
            store.BuildIndirectCommandsRange(cache, i, j, cmds);
        bool cpu_range_submitted = false;
        if (cpu_command_count > 0)
        {
          if (has_draw_witness_batch)
          {
            CaptureGpuOpaqueDrawState(cache, witness_batch_index, 2, vp);
          }
          if (capture_generic_draw_state)
          {
            CaptureGpuOpaqueDrawState(cache, i, 2, vp);
            generic_draw_state = detail::CallingRenderThreadState().GpuCurrent;
          }
          cpu_range_submitted = store.SubmitIndirectCommands(cmds);
          if (has_draw_witness_batch)
          {
            detail::CallingRenderThreadState().GpuCurrent.submitted = cpu_range_submitted;
          }
        }
        if (cpu_command_count > 0 && cpu_range_submitted)
        {
          note_surface_submit(table_light ? 0u : 1u, head);
          if (capture_generic_draw_state)
          {
            AppendGpuOpaqueDrawStateRangeWitness(
                generic_draw_state, cache, i, j,
                WorldInstance->GetStreamingFrameEpoch(), 2, true);
          }
          NoteGpuHotPathFallback();
          ++draw_cmds;
          note_fluid_group_submit(head.blockId, i, j, 2u);
        }
        else
        {
          NoteGpuHotPathFallback();
          for (size_t k = i; k < j; ++k)
          {
            const GreedyGpuBatch &gpu = cache.batches[k];
            if (gpu.drawInstanceCount == 0)
            {
              continue;
            }
            if (!prepare_direct_surface_light(gpu))
              continue;
            set_alpha_cutout_for_batch(gpu.AlphaCutout);
            const GLint base_vertex = static_cast<GLint>(
                gpu.vboByteOffset / sizeof(GreedyMeshVertex));
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
            // GLES 3.1 core has no glDrawElementsBaseVertex (desktop MDI
            // fallback only). Staging store avoids this path at runtime.
            (void)base_vertex;
            continue;
#else
            if (has_draw_witness_batch && k == witness_batch_index)
            {
              CaptureGpuOpaqueDrawState(cache, k, 3, vp);
            }
            GpuOpaqueDrawStateWitness single_draw_state{};
            if (capture_generic_draw_state)
            {
              CaptureGpuOpaqueDrawState(cache, k, 3, vp);
              single_draw_state = detail::CallingRenderThreadState().GpuCurrent;
            }
            glDrawElementsBaseVertex(
                GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
                reinterpret_cast<void *>(gpu.eboByteOffset), base_vertex);
            capture_cpu_light(gpu, std::nullopt);
            note_surface_submit(2, gpu);
            if (capture_generic_draw_state)
            {
              AppendGpuOpaqueDrawStateRangeWitness(
                  single_draw_state, cache, k, k + 1u,
                  WorldInstance->GetStreamingFrameEpoch(), 3, true);
            }
            note_fluid_single_submit(gpu, 3u);
            if (has_draw_witness_batch && k == witness_batch_index)
            {
              detail::CallingRenderThreadState().GpuCurrent.submitted = true;
            }
            ++draw_cmds;
#endif
          }
        }
      }
      if (has_draw_witness_batch)
      {
        note_m483_draw_state();
      }
      i = j;
    }

    // Non-pooled leftovers (should be rare when usesVertexPool).
    for (size_t gpu_index = 0; gpu_index < cache.batches.size(); ++gpu_index)
    {
      const GreedyGpuBatch &gpu = cache.batches[gpu_index];
      if (gpu.pooled || gpu.indexCountGl <= 0)
      {
        continue;
      }
      if (gpu.vbo == 0 || gpu.ebo == 0)
      {
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
      if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
      {
        continue;
      }
      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, gpu.chunkCoord);
      }
      SetLightPreviewUniforms(greedyShader, WorldInstance.get(),
                              gpu.chunkCoord);
      SetBlockAnimUniforms(greedyShader, gpu.blockId, textures);
      set_alpha_cutout_for_batch(gpu.AlphaCutout);
      greedyShader->SetFloat(
          "uDebugFluidFragmentMarker",
          fluid_marker && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              gpu.blockId) == BlockRenderStyle::Fluid
              ? 1.0f
              : 0.0f);
      glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
      glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.ebo);
      glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, nullptr);
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(
          1, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, faceIndex)));
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(
          2, 2, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, u)));
      glEnableVertexAttribArray(2);
      glVertexAttribPointer(
          3, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, skyLight)));
      glEnableVertexAttribArray(3);
      glVertexAttribPointer(
          4, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, blockLight)));
      glEnableVertexAttribArray(4);
      glVertexAttribPointer(
          5, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, wetness)));
      glEnableVertexAttribArray(5);
      glVertexAttribPointer(
          6, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, lightPreview)));
      glEnableVertexAttribArray(6);
      const bool witness_target = is_m483_draw_witness_batch(gpu_index);
      if (witness_target)
      {
        CaptureGpuOpaqueDrawState(cache, gpu_index, 4, vp);
      }
      if (!prepare_direct_surface_light(gpu))
        continue;
      west_transparent_packet::Draw transparent_packet_draw(gpu.blockId,gpu.chunkCoord,gpu.batchIndex,transparentPass,greedyShader->GetProgramID(),gpu.vbo,gpu.ebo,0,0,gpu.indexCountGl,store.BackendName(),gpu.renderLightBinding.get());
      if(!transparent_packet_draw.SafeForDraw()){transparent_packet_draw.Refuse();continue;}
      glDrawElements(GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT, nullptr);
      transparent_packet_draw.Finish();
      capture_cpu_light(gpu, std::nullopt);
      note_surface_submit(2, gpu);
      note_fluid_single_submit(gpu, 4u);
      if (witness_target)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = true;
        note_m483_draw_state();
      }
      NoteGpuHotPathFallback();
      ++draw_cmds;
    }
  }
  else
  {
    for (size_t gpu_index = 0; gpu_index < cache.batches.size(); ++gpu_index)
    {
      const GreedyGpuBatch &gpu = cache.batches[gpu_index];
      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, gpu.chunkCoord);
      }
      SetBlockAnimUniforms(greedyShader, gpu.blockId, textures);
      set_alpha_cutout_for_batch(gpu.AlphaCutout);
      greedyShader->SetFloat(
          "uDebugFluidFragmentMarker",
          fluid_marker && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              gpu.blockId) == BlockRenderStyle::Fluid
              ? 1.0f
              : 0.0f);
      if (gpu.indexCountGl <= 0)
      {
        continue;
      }
      const GLuint vbo = gpu.pooled ? cache.poolVbo : gpu.vbo;
      const GLuint ebo = gpu.pooled ? cache.poolEbo : gpu.ebo;
      if (vbo == 0 || ebo == 0)
      {
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
      if (texIt == textures.end())
      {
        continue;
      }
      const GLuint textureId = texIt->second.GetTextureId();
      if (textureId == 0)
      {
        continue;
      }
      SetLightPreviewUniforms(greedyShader, WorldInstance.get(),
                              gpu.chunkCoord);
      glBindTexture(GL_TEXTURE_2D, textureId);
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
      glVertexAttribPointer(
          0, 3, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(gpu.pooled ? gpu.vboByteOffset : 0));
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(
          1, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, faceIndex)));
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(
          2, 2, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, u)));
      glEnableVertexAttribArray(2);
      glVertexAttribPointer(
          3, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, skyLight)));
      glEnableVertexAttribArray(3);
      glVertexAttribPointer(
          4, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, blockLight)));
      glEnableVertexAttribArray(4);
      glVertexAttribPointer(
          5, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, wetness)));
      glEnableVertexAttribArray(5);
      glVertexAttribPointer(
          6, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, lightPreview)));
      glEnableVertexAttribArray(6);
      const bool witness_target = is_m483_draw_witness_batch(gpu_index);
      if (witness_target)
      {
        CaptureGpuOpaqueDrawState(cache, gpu_index, 4, vp);
      }
      std::array<uint32_t, 4> observed_words{};
      auto *field_witness = full_transparent_field::Active ? &observed_words : nullptr;
      if (!prepare_direct_surface_light(gpu, field_witness))
        continue;
      west_wet_packet::Draw west_wet_draw(
          gpu.blockId, gpu.chunkCoord, transparentPass, greedyShader->GetProgramID(),
          vbo, ebo, gpu.pooled ? gpu.vboByteOffset : 0,
          gpu.pooled ? gpu.eboByteOffset : 0, gpu.indexCountGl, store.BackendName());
      west_transparent_packet::Draw transparent_packet_draw(gpu.blockId,gpu.chunkCoord,gpu.batchIndex,transparentPass,greedyShader->GetProgramID(),vbo,ebo,gpu.pooled?gpu.vboByteOffset:0,gpu.pooled?gpu.eboByteOffset:0,gpu.indexCountGl,store.BackendName(),gpu.renderLightBinding.get());
      if(!transparent_packet_draw.SafeForDraw()){transparent_packet_draw.Refuse();continue;}
      glDrawElements(
          GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
          reinterpret_cast<void *>(gpu.pooled ? gpu.eboByteOffset : 0));
      transparent_packet_draw.Finish();
      west_wet_draw.Finish();
      capture_cpu_light(gpu, std::nullopt);
      if (field_witness)
        RecordFullTransparentDraw(*WorldInstance, gpu, gpu_index, transparentPass, mode,
                                  observed_words, greedyShader->GetProgramID(), vbo, ebo,
                                  store.BackendName(), vp, BoundLightProbe_);
      note_surface_submit(2, gpu);
      note_fluid_single_submit(gpu, 5u);
      if (witness_target)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = true;
        note_m483_draw_state();
      }
      NoteGpuHotPathFallback();
      ++draw_cmds;
    }
  }

  if (cache.usesVertexPool)
  {
    cache.VertexPool.SignalDrawComplete();
  }
  if (light_draw_table_bound)
    cache.LightDrawTable.SignalDrawComplete();
  SectionLightDrawTable::DisableAttribute();

  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.GpuDrawCmds += draw_cmds;
    if (fluid_trace)
    {
      phys.FluidDrawCallN += fluid_draw_calls;
      phys.FluidSubmittedIndexCapacityN += fluid_draw_indices;
      if (mode == GreedyShaderMode::ShellDepthPrepass)
      {
        phys.FluidShellDepthCallN += fluid_draw_calls;
      }
      else if (mode == GreedyShaderMode::TransparentColor)
      {
        phys.FluidColorPassCallN += fluid_draw_calls;
      }
    }
    phys.GpuCullMs = WorldInstance->GetMeshService().GetLastGpuCullMs();
    if (RenderBackends.Mesher)
    {
      phys.BackendMesher = RenderBackends.Mesher->BackendName();
    }
    if (RenderBackends.Store)
    {
      phys.BackendStore = RenderBackends.Store->BackendName();
    }
    if (RenderBackends.Cull)
    {
      phys.BackendCull = RenderBackends.Cull->BackendName();
    }
    if (FluidSurfaceProvider)
    {
      phys.BackendFluid = FluidSurfaceProvider->BackendName();
      phys.GpuFluidScanOn = PreferGpuFluidColumnScan() ? 1.0 : 0.0;
    }
    {
      const LightingMode mode = WorldInstance->GetLightingPipeline().GetMode();
      phys.BackendLightingMode =
          mode == LightingMode::Flat
              ? "flat"
              : ((phys.BackendMesher.find("gpu_") != std::string::npos ||
                  phys.BackendMesher.find("android_gpu") == 0)
                     ? "gpu_full"
                     : "full");
    }
    {
      const RenderBackendCaps &caps = GetActiveRenderBackendCaps();
      phys.CapsHasCompute = caps.HasCompute ? 1.0 : 0.0;
      phys.CapsHasSsbo = caps.HasSsbo ? 1.0 : 0.0;
      phys.CapsProbeCompleted = caps.ProbeCompleted ? 1.0 : 0.0;
      phys.AndroidGpuUserPref = Render.AndroidGpuEnabled ? 1.0 : 0.0;
      phys.AndroidGpuEffective = caps.AllowAndroidGpu ? 1.0 : 0.0;
      phys.AndroidGpuDenyReason = caps.AndroidGpuDenyReason;
      phys.GlVersion = caps.GlVersion;
      phys.GlRenderer = caps.GlRenderer;
    }
  }

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  if (opaqueDepthGuard)
  {
    glActiveTexture(GL_TEXTURE0);
  }
  greedyShader->Unuse();
}

void UGeometryEngine::ResetWorldRenderState()
{
  FluidMap().DestroyGpuResources();
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  BlockBatchesValid = false;
  CachedMeshRevision = 0;
  CachedInstanceCount = 0;
  PreparedTransparentTextures = nullptr;
  glm::vec3 sky_tint = BaseSkyColor;
  glm::vec3 fog_color(0.05f, 0.15f, 0.35f);
  if (WorldInstance)
  {
    WorldInstance->RefreshSkyVisualStateForRender();
    const UWorld::EnvironmentState &env = WorldInstance->GetEnvironmentState();
    HorizonFogColorInput color_in;
    color_in.base_sky = BaseSkyColor;
    color_in.day = env.DayNightFactor;
    color_in.moon = env.MoonNightFactor;
    color_in.weather_atten = env.WeatherSkyAttenuation;
    color_in.cloudiness = env.Cloudiness;
    color_in.precip = env.PrecipitationIntensity;
    color_in.celestial_bodies = &env.CelestialBodies;
    const AtmosphericSkyColors atmospheric =
        ComputeAtmosphericSkyColors(color_in);
    sky_tint = atmospheric.sky_tint;
    fog_color = atmospheric.fog_color;
    if (Render.DistanceFog)
    {
      const DistanceFogParams distance_fog = ComputeDistanceFog(
          WorldInstance->GetEffectiveFogRenderDistance(), atmospheric.fog_color,
          Render.DistanceFogStartRatio,
          WorldInstance->GetEffectiveFogStartRatio(), Render.DistanceFogDensity,
          WorldInstance->GetEffectiveFogEndMarginBlocks(
              Render.DistanceFogEndMarginBlocks),
          WorldInstance->GetPresentedFogHorizonBlocks(),
          WorldInstance->GetPresentedFogStartBlocks());
      fog_color = distance_fog.Color;
    }
  }
  UnderwaterFogPass_.ResetAtmosphericColors(sky_tint, fog_color);
}

void UGeometryEngine::WarmupGreedyGpuFromWorld()
{
  if (!WorldInstance || !TextureCubeStorageInstance ||
      !Render.UseFaceQuadDraw())
  {
    return;
  }
  auto camera = WorldRenderReadModel
                    ? WorldRenderReadModel->GetCurrentUserCamera()
                    : WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  UWorldMeshService *mesh_service =
      WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService()
                           : &WorldInstance->GetMeshService();
  if (!mesh_service)
  {
    return;
  }
  const UWorldMeshService::GreedyDrawSnapshot draw =
      mesh_service->PrepareGreedyDraw(WorldInstance->GetBlockWorld(),
                                      WorldInstance->GetBlockRegistry(),
                                      camera);
  auto filter_render_ready_refs = [&](const std::vector<GreedyBatchRef> &in)
  {
    std::unordered_map<int64_t, bool> ready_cache;
    std::vector<GreedyBatchRef> out;
    out.reserve(in.size());
    for (const GreedyBatchRef &ref : in)
    {
      const int64_t key =
          (static_cast<int64_t>(ref.chunkCoord.x) << 42) ^
          ((static_cast<int64_t>(ref.chunkCoord.y) & 0x3ffll) << 32) ^
          (static_cast<int64_t>(ref.chunkCoord.z) & 0xffffffffll);
      auto it = ready_cache.find(key);
      bool ready = false;
      if (it != ready_cache.end())
      {
        ready = it->second;
      }
      else
      {
        ready = WorldInstance->IsChunkSliceRenderReady(ref.chunkCoord);
        ready_cache.emplace(key, ready);
      }
      if (ready)
      {
        out.push_back(ref);
      }
    }
    return out;
  };
  const std::vector<GreedyBatchRef> filtered_opaque =
      filter_render_ready_refs(draw.opaqueCutoutRefs);
  const std::vector<GreedyBatchRef> filtered_transparent =
      filter_render_ready_refs(draw.transparentRefs);
  const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();
  const auto &textures = TextureCubeStorageInstance->GetTextures();

  DrawGreedyOpaqueBatches(draw.cache, filtered_opaque, vp,
                          camera->GetRenderPosition(), textures,
                          draw.meshRevision, draw.cullRevision);
  DrawCrossInstancedBatches(draw.crossBatches, vp, textures, draw.meshRevision,
                            draw.cullRevision);

  GreedyTransparentDrawContext tctx{draw.cache,
                                    filtered_transparent,
                                    vp,
                                    draw.meshRevision,
                                    draw.cullRevision,
                                    camera->GetRenderPosition(),
                                    WorldInstance->GetBlockRegistry(),
                                    textures};
  PrepareTransparent(tctx);

  CachedInstanceCount = filtered_opaque.size();
  CachedMeshRevision = draw.meshRevision;
  BlockBatchesValid = true;
}

void UGeometryEngine::DrawCrossInstancedBatches(
    const std::vector<CrossInstanceBatch> &batches, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
    uint64_t cullRevision)
{
  if (batches.empty())
  {
    CrossGpuBackend.DestroyPass(CrossGpuPass);
    return;
  }
  if (!crossInstancedShader || !crossInstancedShader->IsValid())
  {
    return;
  }

  std::unordered_map<glm::ivec3, bool, IVec3Hash> render_ready_cache;
  auto is_slice_render_ready = [&](glm::ivec3 chunk) -> bool
  {
    const auto it = render_ready_cache.find(chunk);
    if (it != render_ready_cache.end())
    {
      return it->second;
    }
    const bool ready = WorldInstance->IsChunkSliceRenderReady(chunk);
    render_ready_cache.emplace(chunk, ready);
    return ready;
  };
  std::vector<CrossInstanceBatch> filtered_batches;
  filtered_batches.reserve(batches.size());
  std::vector<uint8_t> instance_selection;
  const auto block_catalog =
      WorldInstance->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  for (const CrossInstanceBatch &batch : batches)
  {
    auto fb = FilterCrossInstances(
        batch,
        [&](const CrossInstanceGpu &inst)
        {
          const glm::ivec3 chunk = UChunkManager::WorldToChunk(
              glm::ivec3(static_cast<int>(std::floor(inst.center.x)),
                         static_cast<int>(std::floor(inst.center.y)),
                         static_cast<int>(std::floor(inst.center.z))));
          const bool ready = is_slice_render_ready(chunk);
          instance_selection.push_back(ready ? 1 : 0);
          return ready;
        });
    if (const BlockDefinition *definition =
            FindCatalogDefinition(block_catalog.get(), batch.blockId))
      fb.shape = definition->Render.DecorShape;
    if (!fb.instances.empty())
    {
      filtered_batches.push_back(std::move(fb));
    }
  }
  if (filtered_batches.empty())
  {
    CrossGpuBackend.DestroyPass(CrossGpuPass);
    return;
  }
  if (!CrossGpuBackend.RefreshPass(CrossGpuPass, filtered_batches,
                                   /*candidate*/ meshRevision, cullRevision,
                                   /*expected live desire*/ meshRevision,
                                   cullRevision, instance_selection))
    return; // Retain buffers for retry, but do not draw an obsolete selection.
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().CrossBatchCount =
        CrossGpuPass.batches.size();
  }
  if (CrossGpuPass.batches.empty())
  {
    return;
  }

  GLboolean cullWasEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
  glDisable(GL_CULL_FACE);

  crossInstancedShader->Use();
  crossInstancedShader->SetMat4("mvp_matrix", vp);
  crossInstancedShader->SetInt("texture0", 0);
  SetGreedyShaderMode(crossInstancedShader, true, false,
                      GreedyShaderMode::TransparentColor, 0.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    // Submerged camera: underwater plants fog with the scene (W3.2) — the
    // shader still excludes cross quads while the camera is above water.
    ApplyFogUniforms(
        crossInstancedShader, camera->GetRenderPosition(),
        cutum::ShouldApplyBelowSurfaceFogToPass(
            /*transparent_pass=*/false, /*alpha_cutout=*/false,
            UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
  }
  ApplyGreedyEnvironmentUniforms(crossInstancedShader);
  const bool physical_light =
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  crossInstancedShader->SetBool("uUseSectionLight", physical_light);
  crossInstancedShader->SetBool("uOverrideSectionLightHandle", physical_light);
  // Sampler types must use distinct units even when the physical branch is
  // disabled by Flat policy; GL validates active sampler aliases at draw.
  crossInstancedShader->SetInt("uSectionLightAtlas", 7);
  crossInstancedShader->SetInt("uSectionLightBindings", 8);
  bool physical_bound = false;
  if (physical_light && SectionLightOwner)
  {
    SectionLightOwner->CollectRetired();
    physical_bound = SectionLightOwner->Bind(7, 8);
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(crossInstancedShader->GetUniformLocation(
                      "uSectionLightTableIncarnation"),
                  1, incarnation.data());
  }
  glActiveTexture(GL_TEXTURE0);

  for (const CrossGpuBatch &gpu : CrossGpuPass.batches)
  {
    if (gpu.instanceCount == 0 || gpu.instanceVbo == 0 || gpu.vao == 0)
    {
      continue;
    }
    const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
    if (texIt == textures.end())
    {
      continue;
    }
    const GLuint textureId = texIt->second.GetTextureId();
    if (textureId == 0)
    {
      continue;
    }
    glBindTexture(GL_TEXTURE_2D, textureId);
    SetBlockAnimUniforms(crossInstancedShader, gpu.blockId, textures);
    crossInstancedShader->SetInt("uDecorShape", static_cast<int>(gpu.shape));
    if (physical_light)
    {
      if (!physical_bound)
        continue;
      for (const auto &range : gpu.lightRanges)
      {
        if (!range.binding || !range.binding->IsLive())
          continue;
        const auto current =
            WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
                range.binding->GeometryInputs().coord);
        if (!current ||
            !SectionLightOwner->Refresh(range.binding,
                                        range.binding->WorldEpoch(), *current))
          continue;
        const auto words = SectionLightOwner->PrepareDraw(range.binding);
        if (!words)
          continue;
        glUniform4uiv(
            crossInstancedShader->GetUniformLocation("uSectionLightHandle"), 1,
            words->data());
        // The fallback page is transient. Draw this artifact before preparing
        // another range; never persist its handle in the instance VBO.
        if (CrossGpuBackend.DrawRange(gpu, range.first, range.count) &&
            ++CrossPhysicalDrawCount_ == 1)
        {
          const auto coord = range.binding->GeometryInputs().coord;
          CubatariumLogInfo(
              "SectionLightCross",
              "first_physical_draw coord=(" + std::to_string(coord.x) + "," +
                  std::to_string(coord.y) + "," + std::to_string(coord.z) +
                  ") count=" + std::to_string(range.count) +
                  " revision=" + std::to_string(current->FieldRevision()));
        }
      }
    }
    else
      CrossGpuBackend.DrawRange(gpu, 0, gpu.instanceCount);
  }
  glBindVertexArray(0);
  crossInstancedShader->Unuse();

  if (cullWasEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
}

void UGeometryEngine::DrawGreedyOpaqueBatches(
    const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, const std::map<size_t, UTextureCube> &textures,
    uint64_t meshRevision, uint64_t cullRevision)
{
  LastOpaquePackedDrawTrace.clear();
  if (WorldInstance && !PackedRepresentationSwitchBound_)
  {
    WorldInstance->GetMeshService()
        .GetCache()
        .SetOnPackedRepresentationSwitchFn(
            MakeStoredPackedSwitchCallback());
    PackedRepresentationSwitchBound_ = true;
  }
  IUMeshGpuStore &store = MeshStore();
  const bool mdi_indirect_cull = store.SupportsMultiDrawIndirect();

  // V2 / Closeout D hard lock: always use caller-filtered slice-ready refs.
  // CollectAll must not bypass IsChunkSliceRenderReady. Opaque must NEVER
  // gate on ColumnEmergeState::RenderReady (settle telem ≠ draw residency).
  // Empty refs means nothing ready — do not re-expand from the pool.
  // Frustum cull still runs via ApplyGpuCompactCull on this gated set.
  std::vector<GreedyBatchRef> upload_refs = opaqueCutoutRefs;

  if (WorldInstance)
  {
    const glm::ivec3 focus_block = WorldInstance->GetPreferredLoadFocusBlock();
    const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus_block);
    bool underfeet_in_draw = false;
    for (const GreedyBatchRef &ref : upload_refs)
    {
      if (ref.chunkCoord.x == focus_chunk.x &&
          ref.chunkCoord.z == focus_chunk.z)
      {
        underfeet_in_draw = true;
        break;
      }
    }
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresent =
        underfeet_in_draw ? 1 : 0;
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresentRaw =
        underfeet_in_draw ? 1 : 0;
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresentLatched =
        underfeet_in_draw ? 1 : 0;
    // Post-draw reconcile: streaming sampled underfeet before opaque pass.
    if (underfeet_in_draw)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.UnderfeetHasMesh = 1;
      if (phys.UnderfeetReason ==
              static_cast<int>(
                  ColumnRenderableState::BlockReason::NotReadyState) ||
          phys.UnderfeetReason ==
              static_cast<int>(ColumnRenderableState::BlockReason::NotLoaded))
      {
        phys.UnderfeetReason =
            static_cast<int>(ColumnRenderableState::BlockReason::None);
      }
    }
  }

  std::vector<GreedyBatchRef> solid;
  std::vector<GreedyBatchRef> cutout;
  solid.reserve(upload_refs.size());
  cutout.reserve(upload_refs.size());
  for (const GreedyBatchRef &ref : upload_refs)
  {
    const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    if (batch->AlphaCutout)
    {
      cutout.push_back(ref);
    }
    else
    {
      solid.push_back(ref);
    }
  }
  // GPF5: one opaque MDI pass for solid+cutout (alphaCutout shader path).
  std::vector<GreedyBatchRef> opaque_draw;
  opaque_draw.reserve(solid.size() + cutout.size());
  opaque_draw.insert(opaque_draw.end(), solid.begin(), solid.end());
  opaque_draw.insert(opaque_draw.end(), cutout.begin(), cutout.end());
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().OpaqueMdiEligible =
        static_cast<uint64_t>(opaque_draw.size());
  }
  // Sort by blockId so MDI can MultiDraw contiguous same-texture runs.
  // sort_revision=1 invalidates pre-sort pool layouts (was always 0).
  // Phase 5.1 T4: skip std::sort when opaque_draw fingerprint unchanged.
  constexpr uint64_t kBlockIdSortRev = 1;
  auto by_block_id = [](const GreedyBatchRef &ra, const GreedyBatchRef &rb)
  {
    // Perf-root P2: blockId cached on ref — no GreedyCache.find per compare.
    return ra.blockId < rb.blockId;
  };
  auto opaque_draw_fingerprint = [](const std::vector<GreedyBatchRef> &refs)
  {
    uint64_t h = refs.size();
    for (const GreedyBatchRef &r : refs)
    {
      h ^=
          (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
          (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
          static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z));
      h ^= static_cast<uint64_t>(r.batchIndex) * 0x9e3779b97f4a7c15ull;
      h ^= static_cast<uint64_t>(r.blockId) * 0xbf58476d1ce4e5b9ull;
    }
    return h;
  };

  auto *mdi =
      mdi_indirect_cull ? dynamic_cast<UMdiVertexPoolStore *>(&store) : nullptr;
  const Frustum frustum = Frustum::FromViewProjection(vp);
  // Must match ChunkMeshCache::RebuildVisible (distance admit). 0 = plane-only
  // and false-negatives hide terrain while cross (built with MaxCullDistance)
  // remains.
  const float max_cull_distance = cache.MaxCullDistance();
  const bool horizontal_cull = cache.UseHorizontalCullDistance();

  if (!opaque_draw.empty())
  {
    // Phase 5.2.1: Begin only on opaque here. Transparent Begin moves to
    // PrepareTransparent; cutout pass is destroyed below. RefreshPassRefs
    // MeshRevAbsorb early-out skips upload — Begin is a counter reset only.
    // Phase 5.4.4 EnterUnsyncDiet: soft cap while lit-gate. Cap 32 (8 starved
    // soft_force enter → holes_rate regress on fly).
    {
      const bool enter_diet =
          WorldInstance && WorldInstance->IsEnterLitGateActive();
      const char *pool_sync = std::getenv("CUBATARIUM_POOL_SYNC");
      const bool sync_only_enter = pool_sync && pool_sync[0] == '1';
      GreedyGpuOpaque.VertexPool.SetMaxUnsyncUploadsPerFrame(
          enter_diet ? (sync_only_enter ? 0 : 32) : 64);
    }
    GreedyGpuOpaque.VertexPool.BeginUploadFrame();
    const uint64_t draw_fp = opaque_draw_fingerprint(opaque_draw);
    const bool draw_set_stable =
        draw_fp == CachedOpaqueDrawFingerprint &&
        !CachedOpaqueSortedRefs.empty() &&
        CachedOpaqueSortedRefs.size() == opaque_draw.size();
    if (draw_set_stable)
    {
      opaque_draw = CachedOpaqueSortedRefs;
    }
    else
    {
      std::sort(opaque_draw.begin(), opaque_draw.end(), by_block_id);
      CachedOpaqueSortedRefs = opaque_draw;
      CachedOpaqueDrawFingerprint = draw_fp;
      CachedOpaqueCullInputKey = {};
      CachedOpaqueCullFocusValid = false;
      CachedOpaqueCmdOnValid = false;
      CachedOpaqueCullVbValid = false;
      CachedOpaqueCullVbDeltaStreak = 0;
    }
    GLboolean cullWasEnabled = GL_TRUE;
    if (!cutout.empty())
    {
      glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
      glDisable(GL_CULL_FACE);
    }
    double refresh_ms = 0.0;
    double cull_ms = 0.0;
    double gpu_draw_ms = 0.0;
    {
      UScopedPhase refresh_phase(&refresh_ms);
      store.RefreshPassRefs(GreedyGpuOpaque, cache, opaque_draw, meshRevision,
                            cullRevision, kBlockIdSortRev);
    }
    if (mdi)
    {
      UScopedPhase cull_phase(&cull_ms);
      // Keep exact GPU CullStats reads out of the frame path. The fence is
      // polled with timeout=0, but glGetBufferSubData can still stall the CPU.
      // LastCullOpaqueOn falls back to the CPU AABB estimate for reuse policy;
      // exact readback remains available through the explicit one-shot request.
      mdi->SetCullStatsReadbackEnabled(false);
      // Phase 5.3.4 / audit M06: CullInputKey-gated skip + light-cruise +
      // reuse.
      float move_spd = 0.0f;
      bool focus_missing = false;
      bool vb_edge = false;
      int miss_horiz = 0;
      int vb_focus_n = 0;
      int vb_stalled_n = 0;
      int vb_no_ticket_n = 0;
      glm::ivec2 focus_xz(0);
      if (WorldInstance)
      {
        const auto &pt = WorldInstance->GetPhysicsTelemetry();
        move_spd = pt.MovementSpeed;
        focus_missing = pt.FocusMissingMesh != 0;
        miss_horiz = pt.MissHoriz;
        vb_focus_n = pt.VisibleBlackFocusN;
        vb_stalled_n = pt.VisibleBlackStalledN;
        vb_no_ticket_n = pt.VisibleBlackNoTicketN;
        // Phase 5.7R5: ΔVB hysteresis (|Δ|≥4 or streak≥2) — not micro flicker.
        if (CachedOpaqueCullVbValid && vb_focus_n != CachedOpaqueCullVbFocusN)
        {
          ++CachedOpaqueCullVbDeltaStreak;
        }
        else if (CachedOpaqueCullVbValid)
        {
          CachedOpaqueCullVbDeltaStreak = 0;
        }
        vb_edge = OpaqueCullVbEdgeBlocks(
            vb_focus_n, CachedOpaqueCullVbFocusN, vb_stalled_n,
            CachedOpaqueCullVbStalledN, vb_no_ticket_n, miss_horiz,
            CachedOpaqueCullVbValid, CachedOpaqueCullVbDeltaStreak);
        focus_xz = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
      }
      CachedOpaqueCullVbFocusN = vb_focus_n;
      CachedOpaqueCullVbStalledN = vb_stalled_n;
      CachedOpaqueCullVbValid = WorldInstance != nullptr;
      const uint64_t opaque_cmd_on =
          CachedOpaqueCmdOnValid ? CachedOpaqueCmdOn : 0;
      const uint64_t opaque_cmd_on_prev =
          CachedOpaqueCmdOnValid ? CachedOpaqueCmdOnPrev : 1;
      const bool focus_unchanged =
          CachedOpaqueCullFocusValid && focus_xz == CachedOpaqueCullFocusXZ;
      const CullInputKey opaque_cull_key =
          MakeCullInputKey(CullPassId::OpaqueGpuCompact, meshRevision,
                           cullRevision, cameraPos, vp, max_cull_distance,
                           horizontal_cull, GreedyGpuOpaque.GpuCompactActive);
      const bool light_cruise_skip =
          focus_unchanged &&
          ShouldSkipOpaqueCullLightCruise(
              draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
              GreedyGpuOpaque.IndirectCullReady,
              GreedyGpuOpaque.GpuCompactActive, move_spd, focus_missing,
              vb_edge, miss_horiz);
      const uint32_t cull_parity = OpaqueCullFrameParity++;
      const bool compact_reuse = ShouldReuseOpaqueCullCompact(
          draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
          GreedyGpuOpaque.GpuCompactActive, focus_unchanged, focus_missing,
          vb_edge, opaque_cmd_on, opaque_cmd_on_prev, cull_parity, miss_horiz);
      const bool stable_skip = ShouldSkipOpaqueCullStable(
          draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
          GreedyGpuOpaque.IndirectCullReady, GreedyGpuOpaque.GpuCompactActive,
          focus_missing, vb_edge, miss_horiz);
      const bool do_skip =
          stable_skip || light_cruise_skip || compact_reuse ||
          ShouldDeferOpaqueCompactCullForDeadline(
              UFrameDeadline::Get().RemainingMs(),
              GreedyGpuOpaque.GpuCompactActive, focus_missing, vb_edge,
              CullInputKeyAllowsCacheReuse(CachedOpaqueCullInputKey,
                                           opaque_cull_key),
              miss_horiz);
      if (!do_skip)
      {
        // Phase 5.7R7.2: cruise spd>1.5 → probe period 10; underfeet/VB force.
        const bool force_aabb_probe =
            OpaqueCullUnderfeetMissBlocks(focus_missing, miss_horiz) || vb_edge;
        const int aabb_probe_period =
            (move_spd > 1.5f && !force_aabb_probe) ? 10 : 3;
        const bool ok = mdi->ApplyGpuCompactCull(
            GreedyGpuOpaque, frustum, cameraPos, max_cull_distance,
            horizontal_cull, aabb_probe_period, force_aabb_probe);
        if (!ok && WorldInstance)
        {
          WorldInstance->GetPhysicsTelemetryMutable().GpuCompactFailOpenN++;
        }
        CachedOpaqueCullInputKey = opaque_cull_key;
        CachedOpaqueCullInputKey.resultValid = GreedyGpuOpaque.GpuCompactActive;
        CachedOpaqueCullFocusXZ = focus_xz;
        CachedOpaqueCullFocusValid = true;
        const uint64_t cmd_on = mdi->LastCullOpaqueOn();
        CachedOpaqueCmdOnPrev =
            CachedOpaqueCmdOnValid ? CachedOpaqueCmdOn : cmd_on;
        CachedOpaqueCmdOn = cmd_on;
        CachedOpaqueCmdOnValid = true;
      }
      else if (WorldInstance)
      {
        WorldInstance->GetPhysicsTelemetryMutable().OpaqueCullSkippedN++;
      }
    }
    {
      UScopedPhase gpu_draw_phase(&gpu_draw_ms);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      std::optional<FragmentScope> fragments;
      if (activeProbeGrid && greedyShader && greedyShader->IsValid())
        fragments.emplace(*activeProbeGrid->probe, greedyShader->GetProgramID());
#endif
      DrawGreedyGpuBatches(GreedyGpuOpaque, vp, textures, true, false,
                           GreedyShaderMode::TransparentColor, 0.0f);
    }
    if (!cutout.empty() && cullWasEnabled)
    {
      glEnable(GL_CULL_FACE);
    }
    if (WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.SceneOpaqueRefreshMs = refresh_ms;
      phys.SceneOpaqueCullMs = cull_ms;
      phys.SceneOpaqueGpuDrawMs = gpu_draw_ms;
    }
  }
  else
  {
    CachedOpaqueSortedRefs.clear();
    CachedOpaqueDrawFingerprint = 0;
    CachedOpaqueCullInputKey = {};
    CachedOpaqueCullFocusValid = false;
    CachedOpaqueCmdOnValid = false;
    CachedOpaqueCullVbValid = false;
    CachedOpaqueCullVbDeltaStreak = 0;
  }
  if (!cutout.empty())
  {
    MeshStore().DestroyPass(GreedyGpuCutout);
  }
  if (WorldInstance)
  {
    const size_t used = GreedyGpuOpaque.VertexPool.UsedBytes() +
                        GreedyGpuCutout.VertexPool.UsedBytes() +
                        GreedyGpuTransparent.VertexPool.UsedBytes();
    const size_t cap = GreedyGpuOpaque.VertexPool.CapacityBytes() +
                       GreedyGpuCutout.VertexPool.CapacityBytes() +
                       GreedyGpuTransparent.VertexPool.CapacityBytes();
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.CullSubmitCpuMs = 0.0;
    phys.CullGpuExecMs = -1.0;
    phys.OpaqueMdiCullTotalMs = 0.0;
    phys.OpaqueMdiCullAabbProbeCpuMs = 0.0;
    phys.OpaqueMdiCullFallbackCpuMs = 0.0;
    phys.OpaqueMdiCullSetupCpuMs = 0.0;
    phys.OpaqueMdiCullQueryPollCpuMs = 0.0;
    phys.OpaqueMdiCullPostSubmitCpuMs = 0.0;
    phys.OpaqueMdiCullStatsPollCpuMs = 0.0;
    phys.OpaqueMdiCullStatsFencePollCpuMs = 0.0;
    phys.OpaqueMdiCullStatsBufferReadCpuMs = 0.0;
    phys.OpaqueMdiCullStatsArmCpuMs = 0.0;
    phys.OpaqueMdiCullBatchStateCpuMs = 0.0;
    phys.OpaqueMdiCullPostSubmitOtherCpuMs = 0.0;
    phys.OpaqueMdiCullUnattributedCpuMs = 0.0;
    phys.GpuPoolUsedMb = static_cast<double>(used) / (1024.0 * 1024.0);
    phys.GpuPoolCapMb = static_cast<double>(cap) / (1024.0 * 1024.0);
    phys.VertexPoolFill =
        cap > 0 ? static_cast<double>(used) / static_cast<double>(cap) : 0.0;
    phys.PoolUnsyncUploads =
        GreedyGpuOpaque.VertexPool.ConsumeUnsyncUploads() +
        GreedyGpuCutout.VertexPool.ConsumeUnsyncUploads() +
        GreedyGpuTransparent.VertexPool.ConsumeUnsyncUploads();
    phys.PoolFenceWaitMs = GreedyGpuOpaque.VertexPool.ConsumeFenceWaitMs() +
                           GreedyGpuCutout.VertexPool.ConsumeFenceWaitMs() +
                           GreedyGpuTransparent.VertexPool.ConsumeFenceWaitMs();
    phys.PoolRetiredReclaimedN =
        GreedyGpuOpaque.VertexPool.ConsumeRetiredReclaimedN() +
        GreedyGpuCutout.VertexPool.ConsumeRetiredReclaimedN() +
        GreedyGpuTransparent.VertexPool.ConsumeRetiredReclaimedN();
    phys.PoolFenceTimeoutN =
        GreedyGpuOpaque.VertexPool.ConsumeFenceTimeoutN() +
        GreedyGpuCutout.VertexPool.ConsumeFenceTimeoutN() +
        GreedyGpuTransparent.VertexPool.ConsumeFenceTimeoutN();
    phys.PoolReserveBumpN =
        GreedyGpuOpaque.VertexPool.ConsumeReserveBumpN() +
        GreedyGpuCutout.VertexPool.ConsumeReserveBumpN() +
        GreedyGpuTransparent.VertexPool.ConsumeReserveBumpN();
    phys.PublicationIncompleteMaterialN =
        ConsumePublicationIncompleteMaterialN();
    phys.PublicationOomRetainN = ConsumePublicationOomRetainN();
    phys.PublicationMaterialBlockIdFlipN =
        static_cast<int>(ConsumePublicationMaterialBlockIdFlipN());
    phys.PublicationOverloadRetainN =
        phys.PublicationIncompleteMaterialN + phys.PublicationOomRetainN;
    phys.PubVerChangedWithoutFreshN = ConsumePubVerChangedWithoutFreshN();
    phys.PassMeshRevLagMax = ConsumePassMeshRevLagMax();
    phys.CullStatsSyncReadN = ConsumeCullStatsSyncReadN();
    phys.PoolRetiredPendingN =
        static_cast<int>(GreedyGpuOpaque.VertexPool.RetiredSlotCount() +
                         GreedyGpuOpaque.VertexPool.PendingRetireCount() +
                         GreedyGpuCutout.VertexPool.RetiredSlotCount() +
                         GreedyGpuCutout.VertexPool.PendingRetireCount() +
                         GreedyGpuTransparent.VertexPool.RetiredSlotCount() +
                         GreedyGpuTransparent.VertexPool.PendingRetireCount());
    phys.PoolFreeSlotN =
        static_cast<int>(GreedyGpuOpaque.VertexPool.FreeSlotCount() +
                         GreedyGpuCutout.VertexPool.FreeSlotCount() +
                         GreedyGpuTransparent.VertexPool.FreeSlotCount());
    if (mdi)
    {
      phys.OpaqueCmdTotal = mdi->LastCullOpaqueTotal();
      phys.OpaqueCmdOn = mdi->LastCullOpaqueOn();
      phys.CpuAabbWouldOn = mdi->LastCpuAabbWouldOn();
      phys.ChunkMeshedCulled0 = phys.OpaqueCmdTotal > phys.OpaqueCmdOn
                                    ? phys.OpaqueCmdTotal - phys.OpaqueCmdOn
                                    : 0;
      // A36 S1: one bounded cull span per frame when opaque cull excludes
      // draws.
      if (phys.ChunkMeshedCulled0 > 0)
      {
        const glm::ivec3 fc = UChunkManager::WorldToChunk(
            glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                       static_cast<int>(std::floor(cameraPos.y)),
                       static_cast<int>(std::floor(cameraPos.z))));
        UJobStageTrace::NoteCullDecision(fc.x, fc.y, fc.z,
                                         /*cull_decision=*/1);
      }
      phys.GpuCullIndirect = 1.0;
      phys.CullSubmitCpuMs = mdi->LastCullSubmitCpuMs();
      phys.OpaqueMdiCullTotalMs = mdi->LastCullTotalMs();
      phys.OpaqueMdiCullAabbProbeCpuMs = mdi->LastCullAabbProbeCpuMs();
      phys.OpaqueMdiCullFallbackCpuMs = mdi->LastCullFallbackCpuMs();
      phys.OpaqueMdiCullSetupCpuMs = mdi->LastCullSetupCpuMs();
      phys.OpaqueMdiCullQueryPollCpuMs = mdi->LastCullQueryPollCpuMs();
      phys.OpaqueMdiCullPostSubmitCpuMs = mdi->LastCullPostSubmitCpuMs();
      phys.OpaqueMdiCullStatsPollCpuMs = mdi->LastCullStatsPollCpuMs();
      phys.OpaqueMdiCullStatsFencePollCpuMs =
          mdi->LastCullStatsFencePollCpuMs();
      phys.OpaqueMdiCullStatsBufferReadCpuMs =
          mdi->LastCullStatsBufferReadCpuMs();
      phys.OpaqueMdiCullStatsArmCpuMs = mdi->LastCullStatsArmCpuMs();
      phys.OpaqueMdiCullBatchStateCpuMs = mdi->LastCullBatchStateCpuMs();
      phys.OpaqueMdiCullPostSubmitOtherCpuMs =
          mdi->LastCullPostSubmitOtherCpuMs();
      const double mdi_cull_attributed =
          phys.OpaqueMdiCullAabbProbeCpuMs + phys.OpaqueMdiCullFallbackCpuMs +
          phys.OpaqueMdiCullSetupCpuMs + phys.OpaqueMdiCullQueryPollCpuMs +
          phys.CullSubmitCpuMs + phys.OpaqueMdiCullPostSubmitCpuMs;
      phys.OpaqueMdiCullUnattributedCpuMs =
          (std::max)(0.0, phys.OpaqueMdiCullTotalMs - mdi_cull_attributed);
      if (mdi->CullGpuTimingAvailable())
      {
        phys.CullGpuExecMs = mdi->LastCullGpuExecMs();
      }
    }
  }

  // Phase 5.1 T4 / 5.2.1: leftovers-only packed; near/underfeet radius only
  // (full leftover dual-path still too hot on fly-heavy). Never skip-all.
  const auto &packed_opaque_refs = cache.GetGpuPackedOpaqueRefs();
  std::vector<GpuPackedChunkRef> packed_opaque_draw;
  const std::vector<GpuPackedChunkRef> *packed_to_draw = &packed_opaque_refs;
  const glm::ivec3 cam_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                 static_cast<int>(std::floor(cameraPos.y)),
                 static_cast<int>(std::floor(cameraPos.z))));
  auto packed_near = [&](const glm::ivec3 &coord)
  {
    return std::max(std::abs(coord.x - cam_chunk.x),
                    std::abs(coord.z - cam_chunk.z)) <= kPackedNearHoriz;
  };
  auto mdi_has_drawable_batch = [&](const glm::ivec3 &coord) -> bool
  {
    const auto has_executable_batch = [&](const GreedyGpuPassCache &pass)
    {
      for (const GreedyGpuBatch &gpu : pass.batches)
      {
        if (gpu.chunkCoord != coord || gpu.indexCountGl <= 0)
        {
          continue;
        }
        if (gpu.pooled && pass.poolVbo != 0 && pass.poolEbo != 0)
        {
          return true;
        }
        if (!gpu.pooled && gpu.vbo != 0 && gpu.ebo != 0)
        {
          return true;
        }
      }
      return false;
    };
    return has_executable_batch(GreedyGpuOpaque) ||
           has_executable_batch(GreedyGpuCutout);
  };
  auto note_dual_if_packed_and_mdi = [&](const glm::ivec3 &coord)
  {
    if (!WorldInstance || !mdi_has_drawable_batch(coord))
    {
      return;
    }
    ++WorldInstance->GetPhysicsTelemetryMutable().PassDualBackendSameCoordN;
  };
  if (mdi && store.SupportsMultiDrawIndirect() && !opaque_draw.empty() &&
      !packed_opaque_refs.empty())
  {
    packed_opaque_draw.reserve(packed_opaque_refs.size());
    for (const GpuPackedChunkRef &pref : packed_opaque_refs)
    {
      if (!packed_near(pref.chunkCoord))
      {
        continue;
      }
      bool found = false;
      // CPU refs are not proof that the current mesh is resident on the GPU.
      // Keep the packed predecessor visible until an executable MDI batch has
      // actually been published for this chunk.
      found = mdi_has_drawable_batch(pref.chunkCoord);
      if (!found)
      {
        packed_opaque_draw.push_back(pref);
        // Renamed meaning (audit S3): packed drawn while absent from MDI
        // resident and CPU opaque_draw — not proof of stale dual-draw.
        if (WorldInstance)
        {
          ++WorldInstance->GetPhysicsTelemetryMutable()
                .PassPackedWithoutMdiResidentN;
        }
      }
    }
    packed_to_draw = &packed_opaque_draw;
  }
  else if (!packed_opaque_refs.empty())
  {
    // Apply the same representation check when the MDI draw path is inactive.
    // Merely retaining a stale batch record cannot suppress packed fallback.
    packed_opaque_draw.reserve(packed_opaque_refs.size());
    for (const GpuPackedChunkRef &pref : packed_opaque_refs)
    {
      if (!packed_near(pref.chunkCoord))
      {
        continue;
      }
      if (mdi_has_drawable_batch(pref.chunkCoord))
      {
        continue;
      }
      packed_opaque_draw.push_back(pref);
    }
    packed_to_draw = &packed_opaque_draw;
  }
  // Honest dual-draw: any packed we still schedule while MDI resident owns it.
  for (const GpuPackedChunkRef &pref : *packed_to_draw)
  {
    note_dual_if_packed_and_mdi(pref.chunkCoord);
  }
  size_t packed_opaque_drawn = 0;
  double packed_ms = 0.0;
  {
    UScopedPhase packed_phase(&packed_ms);
    if (!packed_to_draw->empty())
    {
      packed_opaque_drawn =
          DrawPackedGpuMeshes(cache, *packed_to_draw, vp, textures, false,
                              GreedyShaderMode::TransparentColor, 0.0f);
    }
  }
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.SceneOpaquePackedMs = packed_ms;
    phys.OpaqueGpuPackedN = static_cast<uint64_t>(packed_opaque_drawn);
    phys.OpaqueDrawN = phys.OpaqueCmdOn + phys.OpaqueGpuPackedN;
  }
}

size_t UGeometryEngine::DrawPackedGpuMeshes(
    const UChunkMeshCache &cache,
    const std::vector<GpuPackedChunkRef> &chunk_refs, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool transparent_pass,
    GreedyShaderMode mode, float shell_alpha)
{
  const bool capture_opaque_packed_trace =
      !transparent_pass && UJobStageTrace::VisualBlackTraceEnabled();
  const auto get_opaque_trace = [&](glm::ivec3 coord) -> PackedOpaqueDrawTrace *
  {
    if (!capture_opaque_packed_trace)
    {
      return nullptr;
    }
    const auto it = std::find_if(LastOpaquePackedDrawTrace.begin(),
                                 LastOpaquePackedDrawTrace.end(),
                                 [&](const PackedOpaqueDrawTrace &entry)
                                 { return entry.coord == coord; });
    if (it != LastOpaquePackedDrawTrace.end())
    {
      return &*it;
    }
    PackedOpaqueDrawTrace trace{};
    trace.coord = coord;
    trace.selected = 1;
    LastOpaquePackedDrawTrace.push_back(trace);
    return &LastOpaquePackedDrawTrace.back();
  };
  if (capture_opaque_packed_trace)
  {
    for (const GpuPackedChunkRef &chunk : chunk_refs)
    {
      (void)get_opaque_trace(chunk.chunkCoord);
    }
  }
  const UGpuMeshPipeline *pipeline = cache.GetGpuMeshPipeline();
  if (pipeline && pipeline->IsReady() && !chunk_refs.empty())
    west_transparent_packet::Unsupported(transparent_pass,"unsupported_packed_renderer_scope");
  if (!pipeline || !pipeline->IsReady() || chunk_refs.empty())
  {
    return 0;
  }
  if (!packedGreedyShader || !packedGreedyShader->IsValid())
  {
    return 0;
  }
  if (greedyMeshVAO == 0 && !InitGreedyMeshBuffers())
  {
    return 0;
  }
  if (capture_opaque_packed_trace)
  {
    for (PackedOpaqueDrawTrace &trace : LastOpaquePackedDrawTrace)
    {
      trace.draw_path_ready = 1;
    }
  }

  glm::vec3 camera_position(0.0f);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
    }
  }
  packedGreedyShader->Use();
  packedGreedyShader->SetMat4("mvp_matrix", vp);
  packedGreedyShader->SetInt("texture0", 0);
  SetGreedyShaderMode(packedGreedyShader, false, transparent_pass, mode,
                      shell_alpha);
  packedGreedyShader->SetFloat(
      "uDebugTransparentFragmentMarker",
      transparent_pass && mode == GreedyShaderMode::TransparentColor &&
              DebugTransparentFragmentMarkerEnabled(camera_position)
          ? 1.0f
          : 0.0f);
  packedGreedyShader->SetFloat("uDebugFluidFragmentMarker", 0.0f);
  const bool opaque_depth_guard = transparent_pass &&
                                  mode != GreedyShaderMode::ShellDepthPrepass &&
                                  !DebugDisableOpaqueDepthGuard();
  if (opaque_depth_guard)
  {
    OpaqueDepthCapture.Bind();
  }
  OpaqueDepthCapture.ApplyShaderUniforms(packedGreedyShader,
                                         opaque_depth_guard);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
      ApplyFogUniforms(
          packedGreedyShader, camera_position,
          cutum::ShouldApplyBelowSurfaceFogToPass(
              transparent_pass, false,
              UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
    }
    ApplyGreedyEnvironmentUniforms(packedGreedyShader);
  }
  packedGreedyShader->SetFloat("uLightPreviewOverride", 0.0f);
  packedGreedyShader->SetFloat("uLightPreviewFade", 0.0f);
  const bool physical_light =
      WorldInstance &&
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  packedGreedyShader->SetBool("uUseSurfaceSectionLight", physical_light);
  if (physical_light)
  {
    if (!SectionLightOwner)
    {
      packedGreedyShader->Unuse();
      glActiveTexture(GL_TEXTURE0);
      return 0;
    }
    SectionLightOwner->CollectRetired();
    if (!SectionLightOwner->Bind(7, 8))
    {
      packedGreedyShader->Unuse();
      glActiveTexture(GL_TEXTURE0);
      return 0;
    }
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(
        packedGreedyShader->GetUniformLocation("uSectionLightTableIncarnation"),
        1, incarnation.data());
  }
  glActiveTexture(GL_TEXTURE0);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0,
                   pipeline->GetAllocator().GetQuadSsbo());
  glBindVertexArray(greedyMeshVAO);

  size_t packed_draw_chunks = 0;
  uint64_t fluid_draw_calls = 0;
  uint64_t fluid_draw_indices = 0;
  const bool fluid_trace = transparent_pass &&
                           FluidRenderTraceEnabled(camera_position) &&
                           WorldInstance != nullptr;
  const bool fluid_marker = transparent_pass &&
                            mode == GreedyShaderMode::TransparentColor &&
                            DebugFluidFragmentMarkerEnabled(camera_position) &&
                            WorldInstance != nullptr;
  for (const GpuPackedChunkRef &chunk : chunk_refs)
  {
    PackedOpaqueDrawTrace *trace = capture_opaque_packed_trace
                                       ? get_opaque_trace(chunk.chunkCoord)
                                       : nullptr;
    const GpuMeshSlot *slot =
        pipeline->GetAllocator().GetSlot(chunk.chunkCoord);
    if (!slot || slot->QuadCount == 0)
    {
      continue;
    }
    if (trace)
    {
      trace->slot_present = 1;
      trace->slot_quad_count = slot->QuadCount;
    }
    if (WorldInstance &&
        !WorldInstance->IsChunkSliceRenderReady(chunk.chunkCoord))
    {
      NoteRendererGateCandidate(
          *WorldInstance, cache, chunk.chunkCoord,
          WorldInstance->GetCurrentUserCamera()
              ? WorldInstance->GetCurrentUserCamera()->GetRenderPosition()
              : glm::vec3(0.0f),
          transparent_pass ? 4u : 3u, 0u, slot->QuadCount, false);
      continue;
    }
    if (trace)
    {
      trace->slice_ready = 1;
    }
    if (WorldInstance && WorldInstance->HasRegionalWeather())
    {
      ApplyGreedyChunkWeatherUniforms(packedGreedyShader, chunk.chunkCoord);
    }
    if (WorldInstance)
    {
      NoteRendererGateCandidate(
          *WorldInstance, cache, chunk.chunkCoord,
          WorldInstance->GetCurrentUserCamera()
              ? WorldInstance->GetCurrentUserCamera()->GetRenderPosition()
              : glm::vec3(0.0f),
          transparent_pass ? 4u : 3u, 0u, slot->QuadCount, true);
    }
    std::optional<std::array<uint32_t, 4>> direct_light_words;
    if (physical_light)
    {
      const auto &binding = chunk.renderLightBinding;
      if (!binding || !binding->IsLive())
        continue;
      const auto current =
          WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
              binding->GeometryInputs().coord);
      // A retained predecessor keeps its own compatible field when geometry
      // has changed or a replacement field cannot be uploaded yet.
      if (current && current->MatchesGeometry(binding->GeometryInputs()))
        (void)SectionLightOwner->Refresh(binding, binding->WorldEpoch(),
                                         *current);
      const auto words = SectionLightOwner->PrepareDraw(binding);
      if (!words)
        continue;
      direct_light_words = words;
      glUniform4uiv(
          packedGreedyShader->GetUniformLocation("uSurfaceSectionLightHandle"),
          1, words->data());
      // Ordered fallback is transient. Submit all this artifact's ranges
      // before preparing a different chunk's physical field.
      glActiveTexture(GL_TEXTURE0);
    }
    ++packed_draw_chunks;
    const glm::ivec3 origin = chunk.chunkCoord * CHUNK_SIZE;
    packedGreedyShader->SetIVec3("chunkOrigin", origin);
    SetLightPreviewUniforms(packedGreedyShader, WorldInstance.get(),
                            chunk.chunkCoord);
    for (const GpuBlockDrawRange &range : chunk.blockRanges)
    {
      if (range.Transparent != transparent_pass)
      {
        continue;
      }
      if (trace)
      {
        ++trace->opaque_range_count;
        trace->opaque_range_quad_count += range.quadCount;
        if (trace->first_opaque_range_block_id < 0)
        {
          trace->first_opaque_range_block_id = range.blockId;
        }
      }
      const auto texIt = textures.find(static_cast<size_t>(range.blockId));
      if (texIt == textures.end())
      {
        if (trace)
        {
          ++trace->missing_texture_entry_count;
          if (trace->first_missing_texture_block_id < 0)
          {
            trace->first_missing_texture_block_id = range.blockId;
          }
        }
        continue;
      }
      const GLuint texture_id = texIt->second.GetTextureId();
      if (texture_id == 0)
      {
        if (trace)
        {
          ++trace->zero_texture_id_range_count;
          if (trace->first_zero_texture_id_block_id < 0)
          {
            trace->first_zero_texture_id_block_id = range.blockId;
          }
        }
        continue;
      }
      if (trace)
      {
        ++trace->texture_ready_range_count;
      }
      SetBlockAnimUniforms(packedGreedyShader, range.blockId, textures);
      const bool fluid_range = (fluid_trace || fluid_marker) && WorldInstance &&
                               WorldInstance->GetBlockRegistry().GetRenderStyle(
                                   range.blockId) == BlockRenderStyle::Fluid;
      packedGreedyShader->SetFloat("uDebugFluidFragmentMarker",
                                   fluid_marker && fluid_range ? 1.0f : 0.0f);
      glBindTexture(GL_TEXTURE_2D, texture_id);
      const GLint first =
          static_cast<GLint>((slot->OffsetQuads + range.quadOffset) * 6u);
      const GLsizei count = static_cast<GLsizei>(range.quadCount * 6u);
      if (count <= 0)
      {
        continue;
      }
      packedGreedyShader->SetInt(
          "uAlphaCutout",
          ShouldUseGreedyAlphaCutout(transparent_pass, false, range.AlphaCutout)
              ? 1
              : 0);
      GLint drawn_quad_buffer = 0;
      if (trace)
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0,
                        &drawn_quad_buffer);
      std::shared_ptr<BoundSectionLightCapture> bound_capture;
      // The independent floor reference has a32-block ray domain. Its AABB
      // can intersect at most6^3sections and two declared materials: a fixed
      // 512range cap bounds retained bytes below4.1MiB plus one32KiB transfer.
      const auto delta = glm::max(
          glm::max(glm::vec3(origin) - glm::vec3(.5f) - camera_position,
                   camera_position - (glm::vec3(origin) + glm::vec3(15.5f))),
          glm::vec3(0.0f));
      if (CaptureBoundLight_ && trace && direct_light_words &&
          BoundLightCaptures_ < 512 &&
          (activeProbeGrid ? activeProbeGrid->Includes(glm::vec3(origin))
                           : ((range.blockId == 560 || range.blockId == 376) &&
                              glm::dot(delta, delta) <= 32.0f * 32.0f)))
      {
        ++BoundLightCaptures_;
        if (!BoundLightProbe_)
          BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
        const auto &binding = chunk.renderLightBinding;
        const auto &snapshot = binding->LightSnapshot();
        bound_capture = std::make_shared<BoundSectionLightCapture>(
            BoundLightProbe_->Capture(packedGreedyShader->GetProgramID(),
                                      *direct_light_words, origin,
                                      *snapshot.Volume()));
        bound_capture->frame_epoch = WorldInstance->GetStreamingFrameEpoch();
        bound_capture->world_epoch = binding->WorldEpoch();
        bound_capture->field_incarnation = snapshot.FieldIncarnation();
        bound_capture->field_revision = snapshot.FieldRevision();
        bound_capture->geometry_incarnation =
            binding->GeometryInputs().stamps[0].incarnation;
        bound_capture->geometry_content =
            binding->GeometryInputs().stamps[0].content;
      }
      glDrawArrays(GL_TRIANGLES, first, count);
      if (physical_light && ++PackedPhysicalDrawCount_ == 1)
        CubatariumLogInfo("SectionLightSurface",
                          "first_physical_packed_draw coord=(" +
                              std::to_string(chunk.chunkCoord.x) + "," +
                              std::to_string(chunk.chunkCoord.y) + "," +
                              std::to_string(chunk.chunkCoord.z) + ")");
      if (trace && drawn_quad_buffer > 0)
        trace->drawn_ranges.push_back(
            {static_cast<uint32_t>(drawn_quad_buffer),
             static_cast<uint64_t>(slot->OffsetQuads) + range.quadOffset,
             range.quadCount, static_cast<int32_t>(range.blockId),
             slot->generation, bound_capture});
      if (fluid_trace && fluid_range)
      {
        ++fluid_draw_calls;
        fluid_draw_indices += static_cast<uint64_t>(count);
      }
      if (trace)
      {
        ++trace->draw_call_count;
        trace->drawn_quad_count += range.quadCount;
        trace->drawn_index_count += static_cast<uint32_t>(count);
      }
    }
  }

  glBindVertexArray(0);
  packedGreedyShader->Unuse();
  if (fluid_trace)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.FluidDrawCallN += fluid_draw_calls;
    phys.FluidSubmittedIndexCapacityN += fluid_draw_indices;
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      phys.FluidShellDepthCallN += fluid_draw_calls;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      phys.FluidColorPassCallN += fluid_draw_calls;
    }
  }
  if (auto *paint = full_transparent_field::Active; paint && packed_draw_chunks && !paint->Refusal)
    paint->Refusal = "packed_draw_in_fixed_cpu_staging_profile";
  return packed_draw_chunks;
}

namespace
{

uint64_t TransparentRefListFingerprint(const std::vector<GreedyBatchRef> &refs)
{
  uint64_t h = refs.size();
  for (const GreedyBatchRef &r : refs)
  {
    h ^= (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
         (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
         static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z));
    h ^= static_cast<uint64_t>(r.batchIndex) * 0x9e3779b97f4a7c15ull;
  }
  return h;
}

} // namespace

void UGeometryEngine::PrepareTransparent(
    const GreedyTransparentDrawContext &ctx)
{
  PreparedTransparentCache = &ctx.cache;
  const bool fluid_trace = FluidRenderTraceEnabled(ctx.cameraPos);
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.FluidTransparentRefN = 0;
    phys.FluidTransparentIndexN = 0;
    phys.FluidGpuBatchN = 0;
    phys.FluidGpuIndexN = 0;
    phys.FluidPackedRangeN = 0;
    phys.FluidPackedQuadN = 0;
    phys.FluidDrawCallN = 0;
    phys.FluidSubmittedIndexCapacityN = 0;
    phys.FluidShellDepthCallN = 0;
    phys.FluidColorPassCallN = 0;
  }
  std::vector<GreedyBatchRef> filtered;
  filtered.reserve(ctx.transparentRefs.size());
  for (const GreedyBatchRef &ref : ctx.transparentRefs)
  {
    const GreedyMeshBatch *batch = ctx.cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    if (ctx.blockRegistry.GetRenderStyle(batch->blockId) ==
        BlockRenderStyle::Cross)
    {
      continue;
    }
    if (fluid_trace &&
        ctx.blockRegistry.GetRenderStyle(batch->blockId) ==
            BlockRenderStyle::Fluid &&
        WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      ++phys.FluidTransparentRefN;
      phys.FluidTransparentIndexN += batch->indices.size();
    }
    filtered.push_back(ref);
  }
  if (filtered.empty())
  {
    MeshStore().DestroyPass(GreedyGpuTransparent);
    PreparedTransparentTextures = nullptr;
    CachedTransparentSortedRefs.clear();
    CachedTransparentSortRevision = 0;
    CachedTransparentMeshRevision = 0;
    CachedTransparentRefFingerprint = 0;
    CachedTransparentCullFocusValid = false;
    CachedTransparentCullInputKey = {};
    CachedTransparentCmdOnValid = false;
    if (WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.TransparentSortRevChanged = 0;
      phys.TransparentUploadFullN = 0;
      phys.TransparentCmdReorderN = 0;
      phys.TransparentOrderOnlyFailReason = 0;
      phys.TransparentBatchN = 0;
    }
    return;
  }
  const uint64_t sortRevision = GreedyTransparentSortRevision(ctx.cameraPos);
  const uint64_t refFingerprint = TransparentRefListFingerprint(filtered);
  const bool mesh_and_refs_stable =
      ctx.meshRevision == CachedTransparentMeshRevision &&
      refFingerprint == CachedTransparentRefFingerprint;
  const bool sort_inputs_unchanged =
      sortRevision == CachedTransparentSortRevision && mesh_and_refs_stable &&
      !CachedTransparentSortedRefs.empty();
  const bool skip_full_resort = ShouldSkipTransparentFullResort(
      mesh_and_refs_stable, !CachedTransparentSortedRefs.empty(),
      CachedTransparentPrevCmdReorderN,
      sortRevision == CachedTransparentSortRevision);
  if ((sort_inputs_unchanged || skip_full_resort) &&
      !CachedTransparentSortedRefs.empty())
  {
    filtered = CachedTransparentSortedRefs;
  }
  else
  {
    SortTransparentGreedyBatches(filtered, ctx.cache, ctx.cameraPos,
                                 ctx.blockRegistry);
    CachedTransparentSortedRefs = filtered;
    CachedTransparentSortRevision = sortRevision;
    CachedTransparentMeshRevision = ctx.meshRevision;
    CachedTransparentRefFingerprint = refFingerprint;
  }
  GreedyGpuRefreshTelem refresh_telem;
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.TransparentSortRevChanged =
        sortRevision != GreedyGpuTransparent.sortRevision ? 1 : 0;
  }
  UGreedyGpuBackend::BindRefreshTelem(&refresh_telem);
  // Phase 5.2.1: opaque path no longer Begins transparent pool.
  // Phase 5.4.4 EnterUnsyncDiet for transparent pool (see opaque Begin).
  {
    const bool enter_diet =
        WorldInstance && WorldInstance->IsEnterLitGateActive();
    const char *pool_sync = std::getenv("CUBATARIUM_POOL_SYNC");
    const bool sync_only_enter = pool_sync && pool_sync[0] == '1';
    GreedyGpuTransparent.VertexPool.SetMaxUnsyncUploadsPerFrame(
        enter_diet ? (sync_only_enter ? 0 : 32) : 64);
  }
  GreedyGpuTransparent.VertexPool.BeginUploadFrame();
  MeshStore().RefreshPassRefs(GreedyGpuTransparent, ctx.cache, filtered,
                              ctx.meshRevision, ctx.cullRevision, sortRevision,
                              /*consume_dirty=*/false);
  UGreedyGpuBackend::BindRefreshTelem(nullptr);
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.TransparentUploadFullN = refresh_telem.UploadFullN;
    phys.TransparentCmdReorderN = refresh_telem.CmdReorderN;
    phys.TransparentOrderOnlyFailReason = refresh_telem.OrderOnlyFailReason;
    phys.TransparentBatchN =
        static_cast<int>(GreedyGpuTransparent.batches.size());
    CachedTransparentPrevCmdReorderN = refresh_telem.CmdReorderN;
    if (fluid_trace)
    {
      for (const GreedyGpuBatch &batch : GreedyGpuTransparent.batches)
      {
        if (ctx.blockRegistry.GetRenderStyle(batch.blockId) !=
            BlockRenderStyle::Fluid)
        {
          continue;
        }
        ++phys.FluidGpuBatchN;
        phys.FluidGpuIndexN +=
            static_cast<uint64_t>(std::max(batch.indexCountGl, 0));
      }
      for (const GpuPackedChunkRef &chunk :
           ctx.cache.GetGpuPackedTransparentRefs())
      {
        for (const GpuBlockDrawRange &range : chunk.blockRanges)
        {
          if (!range.Transparent ||
              ctx.blockRegistry.GetRenderStyle(range.blockId) !=
                  BlockRenderStyle::Fluid)
          {
            continue;
          }
          ++phys.FluidPackedRangeN;
          phys.FluidPackedQuadN += range.quadCount;
        }
      }
    }
  }
  if (auto *mdi = dynamic_cast<UMdiVertexPoolStore *>(&MeshStore()))
  {
    const Frustum frustum = Frustum::FromViewProjection(ctx.viewProjection);
    // Phase 5.7R7.2 / audit M06: transparent compact reuse via CullInputKey.
    float move_spd = 0.0f;
    bool focus_missing = false;
    bool vb_edge = false;
    int miss_horiz = 0;
    glm::ivec2 focus_xz(0);
    if (WorldInstance)
    {
      const auto &pt = WorldInstance->GetPhysicsTelemetry();
      move_spd = pt.MovementSpeed;
      focus_missing = pt.FocusMissingMesh != 0;
      miss_horiz = pt.MissHoriz;
      vb_edge = OpaqueCullVbEdgeBlocks(
          pt.VisibleBlackFocusN, CachedOpaqueCullVbFocusN,
          pt.VisibleBlackStalledN, CachedOpaqueCullVbStalledN,
          pt.VisibleBlackNoTicketN, miss_horiz, CachedOpaqueCullVbValid,
          CachedOpaqueCullVbDeltaStreak);
      focus_xz = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
    }
    const uint64_t transp_cmd_on =
        CachedTransparentCmdOnValid ? CachedTransparentCmdOn : 0;
    const uint64_t transp_cmd_on_prev =
        CachedTransparentCmdOnValid ? CachedTransparentCmdOnPrev : 1;
    const bool focus_unchanged = CachedTransparentCullFocusValid &&
                                 focus_xz == CachedTransparentCullFocusXZ;
    const bool draw_set_stable =
        sort_inputs_unchanged && !CachedTransparentSortedRefs.empty();
    const CullInputKey transparent_cull_key = MakeCullInputKey(
        CullPassId::TransparentGpuCompact, ctx.meshRevision, ctx.cullRevision,
        ctx.cameraPos, ctx.viewProjection, ctx.cache.MaxCullDistance(),
        ctx.cache.UseHorizontalCullDistance(),
        GreedyGpuTransparent.GpuCompactActive);
    const uint32_t transp_parity = TransparentCullFrameParity++;
    const bool transp_reuse = ShouldReuseOpaqueCullCompact(
        draw_set_stable, CachedTransparentCullInputKey, transparent_cull_key,
        GreedyGpuTransparent.GpuCompactActive, focus_unchanged, focus_missing,
        vb_edge, transp_cmd_on, transp_cmd_on_prev, transp_parity, miss_horiz);
    if (!transp_reuse)
    {
      const bool force_aabb_probe =
          OpaqueCullUnderfeetMissBlocks(focus_missing, miss_horiz) || vb_edge;
      const int aabb_probe_period =
          (move_spd > 1.5f && !force_aabb_probe) ? 10 : 3;
      mdi->ApplyGpuCompactCull(GreedyGpuTransparent, frustum, ctx.cameraPos,
                               ctx.cache.MaxCullDistance(),
                               ctx.cache.UseHorizontalCullDistance(),
                               aabb_probe_period, force_aabb_probe);
      CachedTransparentCullInputKey = transparent_cull_key;
      CachedTransparentCullInputKey.resultValid =
          GreedyGpuTransparent.GpuCompactActive;
      CachedTransparentCullFocusXZ = focus_xz;
      CachedTransparentCullFocusValid = true;
      const uint64_t cmd_on = mdi->LastCullOpaqueOn();
      CachedTransparentCmdOnPrev =
          CachedTransparentCmdOnValid ? CachedTransparentCmdOn : cmd_on;
      CachedTransparentCmdOn = cmd_on;
      CachedTransparentCmdOnValid = true;
      if (WorldInstance)
      {
        WorldInstance->GetPhysicsTelemetryMutable().CullSubmitCpuMs +=
            mdi->LastCullSubmitCpuMs();
      }
    }
  }
  PreparedTransparentVp = ctx.viewProjection;
  PreparedTransparentTextures = &ctx.textures;
}

void UGeometryEngine::DrawPreparedTransparent(GreedyShaderMode mode,
                                              float shellAlpha)
{
  west_transparent_packet::Pass(mode,shellAlpha);
  if (auto *paint = full_transparent_field::Active)
    ++paint->PassIndex;
  if (!PreparedTransparentTextures || GreedyGpuTransparent.batches.empty())
  {
    return;
  }
  const uint8_t previous_witness_pass_ordinal =
      detail::CallingRenderThreadState().FluidPassOrdinal;
  if (detail::CallingRenderThreadState().CaptureFluid && WorldInstance)
  {
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 0;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      auto &last_witness_frame_epoch=detail::CallingRenderThreadState().TransparentEpoch;
      auto &color_pass_ordinal=detail::CallingRenderThreadState().TransparentOrdinal;
      const uint64_t frame_epoch = WorldInstance->GetStreamingFrameEpoch();
      if (last_witness_frame_epoch != frame_epoch)
      {
        last_witness_frame_epoch = frame_epoch;
        color_pass_ordinal = 0;
      }
      color_pass_ordinal = static_cast<uint8_t>(
          std::min<unsigned int>(color_pass_ordinal + 1u, 2u));
      detail::CallingRenderThreadState().FluidPassOrdinal = color_pass_ordinal;
    }
    else
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 255;
    }
  }
  const bool kAlphaCutout =
      !GetActiveRenderBackendCaps().PreferSinglePassTransparent;
  DrawGreedyGpuBatches(GreedyGpuTransparent, PreparedTransparentVp,
                       *PreparedTransparentTextures, kAlphaCutout, true, mode,
                       shellAlpha);
  detail::CallingRenderThreadState().FluidPassOrdinal = previous_witness_pass_ordinal;
  if (PreparedTransparentCache)
  {
    DrawPackedGpuMeshes(*PreparedTransparentCache,
                        PreparedTransparentCache->GetGpuPackedTransparentRefs(),
                        PreparedTransparentVp, *PreparedTransparentTextures,
                        true, mode, shellAlpha);
  }
}

bool UGeometryEngine::InitGreedyMeshBuffers()
{
  if (greedyMeshVAO != 0)
  {
    return true;
  }

  glGenVertexArrays(1, &greedyMeshVAO);
  glGenBuffers(1, &greedyMeshVBO);
  glGenBuffers(1, &greedyMeshEBO);

  glBindVertexArray(greedyMeshVAO);
  glBindBuffer(GL_ARRAY_BUFFER, greedyMeshVBO);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, greedyMeshEBO);

  constexpr GLsizei kStride = static_cast<GLsizei>(sizeof(GreedyMeshVertex));
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, faceIndex)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, u)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, skyLight)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, blockLight)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, wetness)));
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, lightPreview)));
  glEnableVertexAttribArray(6);
  glBindVertexArray(0);
  return greedyMeshVAO != 0;
}

void UGeometryEngine::DestroyGreedyMeshBuffers()
{
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  CrossGpuBackend.DestroyAll(CrossGpuPass);
  if (greedyMeshEBO)
  {
    glDeleteBuffers(1, &greedyMeshEBO);
    greedyMeshEBO = 0;
  }
  if (greedyMeshVBO)
  {
    glDeleteBuffers(1, &greedyMeshVBO);
    greedyMeshVBO = 0;
  }
  if (greedyMeshVAO)
  {
    glDeleteVertexArrays(1, &greedyMeshVAO);
    greedyMeshVAO = 0;
  }
}

void UGeometryEngine::DrawCube(std::shared_ptr<UCube> icube, GLuint texture)
{
  auto cube = std::dynamic_pointer_cast<UCubeGL>(icube);
  if (!cube)
  {
    std::cout << "DrawCube: Failed to cast to UCubeGL" << std::endl;
    return;
  }

  // debug removed

  glBindTexture(GL_TEXTURE_2D, texture);
  defaultShader->Use();
  defaultShader->SetInt("texture0", 0);

  // Tell OpenGL which VBOs to use
  if (cubeDrawVAO == 0)
  {
    glGenVertexArrays(1, &cubeDrawVAO);
  }
  glBindVertexArray(cubeDrawVAO);
  glBindBuffer(GL_ARRAY_BUFFER, cube->GetArrayBuf());
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cube->GetIndexBuf());

  // Offset for position
  size_t offset = 0;

  // Tell OpenGL programmable pipeline how to locate vertex position data
  int vertexLocation =
      glGetAttribLocation(defaultShader->GetProgramID(), "aPos");
  if (vertexLocation >= 0)
  {
    glEnableVertexAttribArray(vertexLocation);
    glVertexAttribPointer(vertexLocation, 3, GL_FLOAT, GL_FALSE,
                          sizeof(VertexData), (void *)offset);
  }
  else
  {
    defaultShader->Unuse();
    glBindVertexArray(0);
    return;
  }

  // Offset for texture coordinate
  offset += sizeof(glm::vec3);

  // Tell OpenGL programmable pipeline how to locate vertex texture coordinate
  // data
  int texcoordLocation =
      glGetAttribLocation(defaultShader->GetProgramID(), "aTexCoord");
  if (texcoordLocation >= 0)
  {
    glEnableVertexAttribArray(texcoordLocation);
    glVertexAttribPointer(texcoordLocation, 2, GL_FLOAT, GL_FALSE,
                          sizeof(VertexData), (void *)offset);
  }
  else
  {
    // still draw without UVs would be pointless; abort safe
    defaultShader->Unuse();
    glBindVertexArray(0);
    return;
  }

  // Draw cube geometry using indices from VBO 1
  glDrawElements(
      GL_TRIANGLE_STRIP,
      int(std::dynamic_pointer_cast<UCubeGL>(cube)->GetIndices().size()),
      GL_UNSIGNED_SHORT, nullptr);

  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  glBindVertexArray(0);

  defaultShader->Unuse();
}

void UGeometryEngine::DrawSkyGradient()
{
  if (!WorldInstance)
  {
    return;
  }

  WorldInstance->EnsureDefaultCelestialBodies();
  WorldInstance->RefreshSkyVisualStateForRender();

  float horizon_boost = 0.0f;
  UWorld::EnvironmentState env = WorldInstance->GetEnvironmentState();

  glm::mat3 inv_view_rot(1.0f);
  glm::mat4 inv_projection(1.0f);
  glm::vec3 camera_pos(0.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    const glm::mat3 view_rot = glm::mat3(camera->GetViewMatrix());
    inv_view_rot = glm::transpose(view_rot);
    camera_pos = camera->GetRenderPosition();
    inv_projection = glm::inverse(camera->GetProjection());
  }
  const WeatherSample sky_weather = WorldInstance->SampleWeatherAt(camera_pos);
  env.CloudCoverage = sky_weather.CloudCoverage;
  env.Cloudiness = sky_weather.CloudCoverage;
  env.PrecipitationIntensity = sky_weather.PrecipitationIntensity;
  env.WindStrength = sky_weather.WindStrength;
  env.WindDirection = sky_weather.WindDirection;
  horizon_boost = std::clamp(
      env.Cloudiness * 0.14f + env.PrecipitationIntensity * 0.1f, 0.0f, 0.35f);
  if (Render.AltitudeAdaptiveFog)
  {
    const float altitude = WorldInstance->GetAltitudeAboveTerrain();
    const float threshold =
        static_cast<float>(std::max(1, Render.AltitudeFogThresholdBlocks));
    horizon_boost += std::clamp(altitude / (threshold * 2.0f), 0.0f, 0.25f);
  }

  SkyGradientPass_.Draw(skyShader, skyColor, *WorldInstance, UnderwaterFogPass_,
                        env, Render, EffectiveWeatherPreset(),
                        SampleAnimationSeconds(AnimationClock.ElapsedSeconds()), inv_view_rot,
                        camera_pos, inv_projection, horizon_boost);
  DurationSkyGradientMks = SkyGradientPass_.GetLastDrawMs();
}

void UGeometryEngine::DrawSkyGradientSimple() { DrawSkyGradient(); }

void UGeometryEngine::RenderFluidOverlay(int width, int height)
{
  (void)width;
  (void)height;
  if (!overlayShader || OverlayBlockId == BLOCK_AIR ||
      !TextureCubeStorageInstance)
  {
    return;
  }
  if (!OverlayQuad.Initialize())
  {
    return;
  }
  const auto &textures = TextureCubeStorageInstance->GetTextures();
  const auto texIt = textures.find(static_cast<size_t>(OverlayBlockId));
  if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  overlayShader->Use();
  overlayShader->SetInt("texture0", 0);
  SetBlockAnimUniforms(overlayShader, OverlayBlockId, textures);
  overlayShader->SetVec3("uTintColor", OverlayTintColor);
  overlayShader->SetFloat("uTintAlpha", OverlayTintAlpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
  glBindVertexArray(OverlayQuad.VertexArray());
  glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
  overlayShader->Unuse();
}

void UGeometryEngine::RenderWeatherOverlay(int width, int height)
{
  if (!WorldInstance || width <= 0 || height <= 0 || !OverlayQuad.Initialize())
  {
    return;
  }

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  const glm::mat4 view = camera->GetViewMatrix();
  const glm::mat4 proj = camera->GetProjection();
  const glm::mat4 view_proj = proj * view;
  const glm::mat3 view_rot = glm::mat3(view);
  const glm::vec3 camera_right = glm::normalize(glm::vec3(view_rot[0]));
  const glm::vec3 camera_up = glm::normalize(glm::vec3(view_rot[1]));

  WeatherRenderContext ctx;
  ctx.Width = width;
  ctx.Height = height;
  ctx.OverlayVao = OverlayQuad.VertexArray();
  ctx.ViewProj = view_proj;
  ctx.CameraPos = camera->GetRenderPosition();
  ctx.CameraRight = camera_right;
  ctx.CameraUp = camera_up;
  ctx.ElapsedSec = SampleAnimationSeconds(AnimationClock.ElapsedSeconds());
  ctx.DeltaSec = static_cast<float>(camera->GetDeltaTime());
  ctx.Preset = EffectiveWeatherPreset();

  WeatherPass.Render(ctx, *WorldInstance);
  DurationWeatherStreakMks = WeatherPass.GetLastStreakMs();
  DurationWeatherParticleMks = WeatherPass.GetLastParticleMs();
}

// Methods for sky color management
void UGeometryEngine::SetSkyColor(float r, float g, float b, float a)
{
  BaseSkyColor = glm::vec3(r, g, b);
  UnderwaterFogPass_.ResetSkyTint(BaseSkyColor);
  skyColor = glm::vec4(r, g, b, a);
}

void UGeometryEngine::SetSkyColor(const glm::vec4 &color)
{
  BaseSkyColor = glm::vec3(color);
  UnderwaterFogPass_.ResetSkyTint(BaseSkyColor);
  skyColor = color;
}

glm::vec4 UGeometryEngine::GetSkyColor() const { return skyColor; }

void UGeometryEngine::SetGradientSky(bool useGradient)
{
  useGradientSky = useGradient;
}

bool UGeometryEngine::IsGradientSky() const { return useGradientSky; }

void UGeometryEngine::SetOverlayMargins(int left, int right, int top)
{
  OverlayMarginLeft = std::max(10, left);
  OverlayMarginRight = std::max(10, right);
  OverlayMarginTop = std::max(30, top);
}

namespace
{

struct OverlaySection
{
  const char *Title{nullptr};
  std::vector<std::string> Lines;
};

size_t OverlaySectionLineCount(const OverlaySection &section)
{
  if (section.Lines.empty())
  {
    return 0;
  }
  return 1 + section.Lines.size();
}

void AppendOverlaySection(std::vector<std::string> &out,
                          const OverlaySection &section)
{
  if (section.Lines.empty())
  {
    return;
  }
  out.emplace_back(section.Title);
  out.insert(out.end(), section.Lines.begin(), section.Lines.end());
}

size_t CountOverlayLines(const std::vector<OverlaySection> &sections)
{
  size_t total = 0;
  for (const OverlaySection &section : sections)
  {
    total += OverlaySectionLineCount(section);
  }
  return total;
}

} // namespace

void UGeometryEngine::RenderPerformanceText(int width_size, int height_size,
                                            double view_duration)
{
  if (!textRenderer)
  {
    return;
  }

  textRenderer->SetWindowSize(width_size, height_size);

  constexpr float kScale = 0.7f;
  constexpr float kLineHeight = 18.0f;
  const glm::vec3 textColor(1.0f, 1.0f, 0.0f);

  const PhysicsTelemetry &phys = WorldInstance->GetPhysicsTelemetry();
  const double sim_ms = phys.PhysicsStepMs + (view_duration / 1000.0) +
                        (DurationDrawSceneMks / 1000.0);
  const double wall_ms = WorldInstance->GetWallFrameDelta() * 1000.0;
  const double sim_fps = sim_ms > 0.0 ? 1000.0 / sim_ms : 0.0;
  const double wall_fps = wall_ms > 0.0 ? 1000.0 / wall_ms : sim_fps;

  const size_t blockCount = WorldInstance->GetCachedBlockCount();
  const size_t drawCount = WorldInstance->GetRenderInstanceCount();
  const auto &md = WorldInstance->GetMovementDiagnostics();

  OverlaySection frame{
      "Frame:",
      {"Wall FPS: " + std::to_string(wall_fps).substr(0, 6),
       "Sim FPS: " + std::to_string(sim_fps).substr(0, 6),
       "Swap: " +
           std::to_string(WorldInstance->GetLastSwapWaitMs()).substr(0, 6) +
           " ms",
       "Blocks: " + std::to_string(blockCount) +
           " draw: " + std::to_string(drawCount)}};

  OverlaySection timing{
      "Timing:",
      {"Phys: " + std::to_string(phys.PhysicsStepMs).substr(0, 6) + " ms" +
           " steps: " + std::to_string(phys.SimulationStepsThisFrame),
       "Move: " + std::to_string(phys.MovementStepMs).substr(0, 6) + " ms" +
           " Block: " + std::to_string(phys.BlockStepMs).substr(0, 6) + " ms" +
           " Drain: " + std::to_string(phys.DrainStepMs).substr(0, 6) + " ms",
       "Scene: " + std::to_string(DurationDrawSceneMks / 1000.0).substr(0, 6) +
           " ms" + " View: " +
           std::to_string(view_duration / 1000.0).substr(0, 6) + " ms",
       "Weather: streak " +
           std::to_string(DurationWeatherStreakMks).substr(0, 5) + " ms" +
           " particle " +
           std::to_string(DurationWeatherParticleMks).substr(0, 5) + " ms" +
           " sky " + std::to_string(DurationSkyGradientMks).substr(0, 5) +
           " ms" +
           " n=" + std::to_string(WeatherPass.GetActiveParticleCount())}};

  OverlaySection streaming{"Streaming:", {}};
  streaming.Lines.push_back(
      "Flat: " + std::to_string(md.flatRebuildMs).substr(0, 5) + " ms" +
      " Greedy: " + std::to_string(md.greedyCacheEntries) +
      " Dirty: " + std::to_string(md.dirtyChunksPending) +
      " MeshAsync: " + std::to_string(md.asyncMeshInFlight) +
      " GenQ: " + std::to_string(md.genQueuePending) + "/" +
      std::to_string(md.genInFlight));
  streaming.Lines.push_back(
      "Populate: " + std::to_string(md.populateMsLast).substr(0, 5) + " ms" +
      " ema " + std::to_string(md.populateMsEma).substr(0, 5) + " (t " +
      std::to_string(md.populateTerrainMs).substr(0, 4) + " c " +
      std::to_string(md.populateCarveMs).substr(0, 4) + " p " +
      std::to_string(md.populatePostMs).substr(0, 4) + ")");
  streaming.Lines.push_back(
      "Relight: bg=" + std::to_string(md.pendingBgRelights) +
      " inflight=" + std::to_string(md.asyncRelightInflight) +
      " late=" + std::to_string(md.relightDiscardedLate));
  streaming.Lines.push_back(
      "rebuilt: " + std::to_string(md.meshRebuildsThisFrame) +
      " hitch: " + (md.hitchDetected ? "yes" : "no"));
  if (md.streamingGenMs > 0.01 || md.meshRebuildMs > 0.01 ||
      md.streamingIoMs > 0.01)
  {
    streaming.Lines.push_back(
        "Gen: " + std::to_string(md.streamingGenMs).substr(0, 5) + " ms" +
        " Mesh: " + std::to_string(md.meshRebuildMs).substr(0, 5) + " ms" +
        " IO: " + std::to_string(md.streamingIoMs).substr(0, 5) + " ms");
  }

  OverlaySection physics{"Physics:", {}};
  {
    const bool collision_ready =
        md.feetChunkLoaded && !md.feetInUnloadList && !md.fallThroughSuspected;
    physics.Lines.push_back(
        std::string("Phys: ") +
        cutum::ToString(WorldInstance->GetPhysicsProfile()) +
        " CollReady: " + (collision_ready ? "yes" : "no"));
    physics.Lines.push_back(
        "BlockQ: " + std::to_string(md.physicsBlockQueueDepth) +
        " LiqQ: " + std::to_string(md.physicsLiquidQueueDepth) +
        " Purged: " + std::to_string(md.physicsPurgedUpdates));
    physics.Lines.push_back(
        "RemeshQ: " + std::to_string(md.physicsVisualRemeshBacklog) +
        " CollQ: " + std::to_string(md.physicsCollisionRebuildBacklog));
    physics.Lines.push_back(
        "BP rej: " + std::to_string(md.physicsCollisionBroadphaseRejects) +
        " fb: " + std::to_string(md.physicsCollisionBroadphaseFallbacks) +
        " wait: " +
        std::to_string(md.physicsCollisionReadyWaitMs).substr(0, 6) + "ms");
    if (WorldInstance->GetPhysicsFeatureFlags().LiquidDebugTrace)
    {
      std::vector<cutum::LiquidDebugEntry> liquid_trace;
      cutum::ULiquidDebugTrace::Instance().CopyRecent(liquid_trace);
      const size_t start =
          liquid_trace.size() > 3 ? liquid_trace.size() - 3 : 0;
      for (size_t i = start; i < liquid_trace.size(); ++i)
      {
        const cutum::LiquidDebugEntry &entry = liquid_trace[i];
        physics.Lines.push_back(
            "Liq " + std::string(entry.Reason) + " (" +
            std::to_string(entry.From.x) + "," + std::to_string(entry.From.y) +
            "," + std::to_string(entry.From.z) + ")->(" +
            std::to_string(entry.To.x) + "," + std::to_string(entry.To.y) +
            "," + std::to_string(entry.To.z) + ")");
      }
    }
  }

  OverlaySection world{"World:", {}};
  world.Lines.push_back("Weather: " + WorldInstance->GetWeatherName());
  {
    // Camera block + chunk coordinates on the debug overlay: user bug
    // reports reference screen positions, so the position must be visible
    // in every captured frame (water audit follow-up request).
    const glm::vec3 camera_pos = [&]()
    {
      if (auto camera = WorldInstance->GetCurrentUserCamera())
      {
        return camera->GetRenderPosition();
      }
      return glm::vec3(0.0f);
    }();
    const glm::ivec3 eye_block(WorldCoordToBlockIndex(camera_pos.x),
                               WorldCoordToBlockIndex(camera_pos.y),
                               WorldCoordToBlockIndex(camera_pos.z));
    const glm::ivec3 eye_chunk = UChunkManager::WorldToChunk(eye_block);
    world.Lines.push_back(
        "Pos: (" + std::to_string(eye_block.x) + "," +
        std::to_string(eye_block.y) + "," + std::to_string(eye_block.z) +
        ") chunk (" + std::to_string(eye_chunk.x) + "," +
        std::to_string(eye_chunk.y) + "," + std::to_string(eye_chunk.z) + ")");
  }
  {
    float temperature = 0.0f;
    float moisture = 0.0f;
    const ProceduralSettings settings = WorldInstance->GetProceduralSettings();
    ComputeBiomeClimate(md.feetBlock.x, md.feetBlock.z, settings.Seed,
                        temperature, moisture);
    const float localHeightNorm =
        std::clamp(static_cast<float>(md.feetBlock.y - settings.SeaLevel) /
                       static_cast<float>(
                           std::max(1, settings.MaxHeight - settings.SeaLevel)),
                   0.0f, 1.0f);
    const BiomeId biome = ClassifyBiome(temperature, moisture, localHeightNorm);
    world.Lines.push_back(std::string("Biome: ") + BiomeIdToString(biome) +
                          " T:" + std::to_string(temperature).substr(0, 4) +
                          " M:" + std::to_string(moisture).substr(0, 4));
  }

  OverlaySection creatures{
      "Creatures:",
      {"Creatures: " + std::to_string(CreatureDraw_.GetStats().CreaturesDrawn) +
       "/" + std::to_string(CreatureDraw_.GetStats().CreaturesConsidered) +
       " culled: " + std::to_string(CreatureDraw_.GetStats().CreaturesCulled) +
       " draws: " + std::to_string(CreatureDraw_.GetStats().CreatureDrawCalls) +
       " bone uploads: " +
       std::to_string(CreatureDraw_.GetStats().CreatureBoneMatrixUploads)}};

  OverlaySection safety{"Safety:", {}};
  if (md.fallThroughSuspected || md.feetInUnloadList)
  {
    safety.Lines.push_back(
        "Dt: " + std::to_string(md.deltaTime).substr(0, 5) +
        " yDrop: " + std::to_string(md.playerYDrop).substr(0, 5));
    safety.Lines.push_back(std::string("Feet chunk: ") +
                           (md.feetChunkLoaded ? "OK" : "MISSING") +
                           (md.feetIsAir ? " AIR" : " SOLID") +
                           " unloads: " + std::to_string(md.streamingUnloads));
    if (md.fallThroughSuspected)
    {
      safety.Lines.emplace_back("!! fall-through suspected !!");
    }
  }

  std::vector<OverlaySection> rightSections = {
      std::move(frame), std::move(timing), std::move(streaming)};
  std::vector<OverlaySection> leftSections = {
      std::move(physics), std::move(world), std::move(creatures),
      std::move(safety)};

  const float availH = static_cast<float>(height_size) -
                       static_cast<float>(OverlayMarginTop) -
                       static_cast<float>(OverlayMarginBottom);
  const size_t maxLines =
      availH > 0.0f ? static_cast<size_t>(availH / kLineHeight) : 0;
  const size_t totalLines =
      CountOverlayLines(rightSections) + CountOverlayLines(leftSections);
  const bool useDualColumn = totalLines > maxLines && maxLines > 0;

  if (!useDualColumn)
  {
    leftSections.insert(leftSections.begin(),
                        std::make_move_iterator(rightSections.begin()),
                        std::make_move_iterator(rightSections.end()));
    rightSections.clear();
    rightSections.swap(leftSections);
  }
  else
  {
    while (CountOverlayLines(rightSections) > maxLines &&
           rightSections.size() > 1)
    {
      leftSections.insert(leftSections.begin(),
                          std::move(rightSections.back()));
      rightSections.pop_back();
    }
  }

  auto renderColumn =
      [&](const std::vector<OverlaySection> &sections, bool rightAlign)
  {
    std::vector<std::string> lines;
    for (const OverlaySection &section : sections)
    {
      AppendOverlaySection(lines, section);
    }
    if (maxLines > 0 && lines.size() > maxLines)
    {
      lines.resize(maxLines);
    }

    float y =
        static_cast<float>(height_size) - static_cast<float>(OverlayMarginTop);
    for (const std::string &line : lines)
    {
      const glm::vec2 textSize = textRenderer->GetTextSize(line, kScale);
      const float x = rightAlign ? static_cast<float>(width_size) - textSize.x -
                                       static_cast<float>(OverlayMarginRight)
                                 : static_cast<float>(OverlayMarginLeft);
      textRenderer->RenderText(line, x, y, kScale, textColor);
      y -= kLineHeight;
    }
  };

  if (useDualColumn)
  {
    renderColumn(leftSections, false);
  }
  renderColumn(rightSections, true);
}

void UGeometryEngine::RenderCrosshair(int width_size, int height_size)
{
  if (!uiShader || !uiShader->IsValid())
  {
    std::cerr << "UI shader is not valid" << std::endl;
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  // Используем UI шейдер
  uiShader->Use();

  // Set screen size
  uiShader->SetVec2("screenSize", glm::vec2(width_size, height_size));

  // Inverted-colour crosshair: white with ONE_MINUS_DST_COLOR reads on both
  // bright sky and dark caves (the old fixed yellow vanished on sand/snow).
  uiShader->SetVec4("color", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ZERO);
  struct RestoreBlendFunc
  {
    const GLint *Saved;
    ~RestoreBlendFunc()
    {
      glBlendFuncSeparate(Saved[0], Saved[1], Saved[2], Saved[3]);
    }
  } restoreBlendFunc{savedBlend};

  // Size follows the GUI scale (auto * user), rounded to whole pixels.
  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  const float centerX = std::floor(static_cast<float>(width_size) * 0.5f);
  const float centerY = std::floor(static_cast<float>(height_size) * 0.5f);
  const float crosshairSize = std::round(10.0f * scale);
  const float lineThickness = std::max(2.0f, std::round(2.0f * scale));
  const float halfThick = lineThickness * 0.5f;

  // Inverting the same pixel twice restores the background. Split the
  // vertical strip at the horizontal one so the center stays visible.
  const float vertices[] = {
      centerX - crosshairSize, centerY - halfThick,     centerX + crosshairSize,
      centerY - halfThick,     centerX - crosshairSize, centerY + halfThick,
      centerX + crosshairSize, centerY + halfThick,
      centerX - halfThick,     centerY - crosshairSize, centerX + halfThick,
      centerY - crosshairSize, centerX - halfThick,     centerY - halfThick,
      centerX + halfThick,     centerY - halfThick,
      centerX - halfThick,     centerY + halfThick,     centerX + halfThick,
      centerY + halfThick,     centerX - halfThick,     centerY + crosshairSize,
      centerX + halfThick,     centerY + crosshairSize,
  };

  const GlVertexBufferScope restore;
  if (!crosshairVAO)
  {
    glGenVertexArrays(1, &crosshairVAO);
    glGenBuffers(1, &crosshairVBO);
    if (crosshairVAO && crosshairVBO)
    {
      glBindVertexArray(crosshairVAO);
      glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
      glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
      glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
      glEnableVertexAttribArray(0);
    }
    const auto error = glGetError();
    if (!crosshairVAO || !crosshairVBO || error != GL_NO_ERROR)
    {
      glDeleteVertexArrays(1, &crosshairVAO);
      glDeleteBuffers(1, &crosshairVBO);
      crosshairVAO = crosshairVBO = 0;
      uiShader->Unuse();
      return;
    }
  }
  else
  {
    glBindVertexArray(crosshairVAO);
    glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    if (glGetError() != GL_NO_ERROR)
    {
      uiShader->Unuse();
      return;
    }
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);

  // Отключаем шейдер
  uiShader->Unuse();
}

void UGeometryEngine::RenderSimpleText(int width_size, int height_size)
{
  if (!textRenderer || !WorldInstance)
  {
    if (!textRenderer)
    {
      std::cerr << "TextRenderer is not available" << std::endl;
    }
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(width_size, height_size);

  const float scale = 0.8f;
  const glm::vec3 helpColor(1.0f, 1.0f, 1.0f);
  const glm::vec3 headerColor(0.0f, 1.0f, 1.0f);

  const std::string header = WorldInstance->GetCurrentUserName() + " [" +
                             WorldInstance->GetWorldName() + "]";
  textRenderer->RenderTextCentered(
      header, static_cast<float>(height_size) - 28.0f, scale, headerColor);

  const std::vector<std::string> helpLines = {
      "WASD - Movement",
      "Ctrl - Sprint (hold)",
      "Space - Jump / Fly up",
      "Shift - Crouch / Fly down",
      "2xSpace - Toggle flight",
      "0-9 / mouse wheel - Active hotbar; Alt - Free cursor",
      "Classic: mouse look, hold LMB break, RMB place/use slot",
      "Cubatarium: RMB drag look, LMB tap place/use slot / hold break",
      "Creative: Delete - Instant break, F8 - Weather",
  };

  constexpr float helpX = 20.0f;
  float y = 20.0f;
  for (const std::string &line : helpLines)
  {
    textRenderer->RenderText(line, helpX, y, scale, helpColor);
    y += 20.0f;
  }

  const UWorld::EnvironmentState &env = WorldInstance->GetEnvironmentState();
  std::vector<std::string> weatherLines;
  weatherLines.push_back(
      "Weather: " + UWorld::WeatherTypeToString(env.Weather) + " -> " +
      UWorld::WeatherTypeToString(env.TargetWeather));
  weatherLines.push_back(
      "Precip: " + std::to_string(env.PrecipitationIntensity).substr(0, 4) +
      " Overlay: " +
      (WorldInstance->GetLightingSettings().WeatherOverlayEnabled ? "on"
                                                                  : "off") +
      " Particles: " +
      (WorldInstance->GetLightingSettings().WeatherParticlesEnabled ? "on"
                                                                    : "off"));
  float weatherY = static_cast<float>(height_size) - 52.0f;
  for (const std::string &line : weatherLines)
  {
    const glm::vec2 textSize = textRenderer->GetTextSize(line, 0.75f);
    const float weatherX = static_cast<float>(width_size) - textSize.x - 16.0f;
    textRenderer->RenderText(line, weatherX, weatherY, 0.75f,
                             glm::vec3(0.9f, 0.95f, 1.0f));
    weatherY -= 18.0f;
  }
}

void UGeometryEngine::RenderGameplayFeedback(int width, int height)
{
  // ShowHud controls the legacy help panel. The current HUD is independent
  // of that switch and is explicitly hidden in benchmark captures.
  if (DiagnosticAnimationSeconds >= 0.0f)
    return;
  RenderChargeBar(width, height);
  const double now = std::chrono::duration<double>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
  if (textRenderer && !TransientMessage.empty() && now < TransientMessageUntil)
  {
    UGlStateScope glGuard(kGlMaskOverlay2D);
    glDisable(GL_DEPTH_TEST);
    textRenderer->SetWindowSize(width, height);
    const glm::vec3 statusColor(1.0f, 0.85f, 0.2f);
    const float uiScale = std::clamp(OverlayUiScale, .5f, 4.f);
    textRenderer->RenderTextCentered(TransientMessage, 8.f * uiScale,
                                     uiScale, statusColor);
  }
}

void UGeometryEngine::RenderHotbarLabels(int width_size, int height_size)
{
  if (!textRenderer || !WorldInstance)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(width_size, height_size);
  auto user = WorldInstance->GetCurrentUser();
  if (!user)
  {
    return;
  }

  constexpr int kPreviewSize = 80;
  constexpr int kPreviewMargin = 10;
  const float labelX = static_cast<float>(kPreviewMargin + kPreviewSize + 8);
  const float previewBottom =
      static_cast<float>(height_size - kPreviewSize - kPreviewMargin);
  const float labelScale = 0.75f;

  const float blockY =
      previewBottom + static_cast<float>(kPreviewSize) * 0.5f - 6.0f;
  std::string activeBlock;
  if (UCreature *controlled = WorldInstance->GetControlledCreature())
  {
    activeBlock = controlled->GetInventory().GetActiveBlockTypeName();
  }
  textRenderer->RenderText(activeBlock, labelX, blockY, labelScale,
                           glm::vec3(1.0f, 1.0f, 1.0f));

  std::string prefabName;
  if (UCreature *controlled = WorldInstance->GetControlledCreature())
  {
    prefabName = controlled->GetInventory().GetActiveObjectName();
  }
  if (!prefabName.empty())
  {
    textRenderer->RenderText(
        "UObject: " + prefabName, static_cast<float>(kPreviewMargin),
        previewBottom - 18.0f, labelScale, glm::vec3(0.85f, 1.0f, 0.85f));
  }
}

bool UGeometryEngine::InitPreviewBuffers()
{
  if (previewVAO)
    return true;
  const GlVertexBufferScope restore;
  // Create a simple cube for preview (smaller scale)
  float scale = 0.3f; // Smaller cube for preview
  float cube_shift = 1.0f / 6.0f;
  float vertices[] = {
      // positions                   // texture coordinates
      // Face 0 (NEAR) - coordinates 0.0 - 1/6, V flipped for sides
      -scale, -scale, scale, 0.0f, 1.0f, scale, -scale, scale,
      cube_shift * 1.0f, 1.0f, -scale, scale, scale, 0.0f, 0.0f, scale, scale,
      scale, cube_shift * 1.0f, 0.0f,

      // Face 1 (RIGHT) - coordinates 1/6 - 2/6
      scale, -scale, scale, cube_shift * 1.0f, 1.0f, scale, -scale, -scale,
      cube_shift * 2.0f, 1.0f, scale, scale, scale, cube_shift * 1.0f, 0.0f,
      scale, scale, -scale, cube_shift * 2.0f, 0.0f,

      // Face 2 (FAR) - coordinates 2/6 - 3/6
      scale, -scale, -scale, cube_shift * 2.0f, 1.0f, -scale, -scale, -scale,
      cube_shift * 3.0f, 1.0f, scale, scale, -scale, cube_shift * 2.0f, 0.0f,
      -scale, scale, -scale, cube_shift * 3.0f, 0.0f,

      // Face 3 (LEFT) - coordinates 3/6 - 4/6
      -scale, -scale, -scale, cube_shift * 3.0f, 1.0f, -scale, -scale, scale,
      cube_shift * 4.0f, 1.0f, -scale, scale, -scale, cube_shift * 3.0f, 0.0f,
      -scale, scale, scale, cube_shift * 4.0f, 0.0f,

      // Face 4 (TOP) - coordinates 4/6 - 5/6
      -scale, scale, scale, cube_shift * 4.0f, 0.0f, scale, scale, scale,
      cube_shift * 5.0f, 0.0f, -scale, scale, -scale, cube_shift * 4.0f, 1.0f,
      scale, scale, -scale, cube_shift * 5.0f, 1.0f,

      // Face 5 (BOTTOM) - coordinates 5/6 - 1.0
      -scale, -scale, -scale, cube_shift * 5.0f, 0.0f, scale, -scale, -scale,
      1.0f, 0.0f, -scale, -scale, scale, cube_shift * 5.0f, 1.0f, scale, -scale,
      scale, 1.0f, 1.0f};

  unsigned int indices[] = {0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,
                            8,  9,  10, 10, 9,  11, 12, 13, 14, 14, 13, 15,
                            16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23};

  glGenVertexArrays(1, &previewVAO);
  glGenBuffers(1, &previewVBO);
  glGenBuffers(1, &previewEBO);
  if (!previewVAO || !previewVBO || !previewEBO)
  {
    DestroyPreviewBuffers();
    return false;
  }

  glBindVertexArray(previewVAO);
  glBindBuffer(GL_ARRAY_BUFFER, previewVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, previewEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  // Vertex attributes
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyPreviewBuffers();
    return false;
  }

  // Load a default texture for preview (prefer "stone", else first available)
  if (TextureCubeStorageInstance)
  {
    const auto &texMap = TextureCubeStorageInstance->GetTextures();
    GLuint texId = 0;
    for (const auto &kv : texMap)
    {
      const UTextureCube &tc = kv.second;
      if (tc.GetName() == std::string("stone"))
      {
        texId = tc.GetTexture();
        break;
      }
    }
    if (texId == 0 && !texMap.empty())
    {
      texId = texMap.begin()->second.GetTexture();
    }
    previewTexture = texId;
  }
  return true;
}

void UGeometryEngine::DestroyPreviewBuffers()
{
  if (previewVAO)
  {
    glDeleteVertexArrays(1, &previewVAO);
    previewVAO = 0;
  }
  if (previewVBO)
  {
    glDeleteBuffers(1, &previewVBO);
    previewVBO = 0;
  }
  if (previewEBO)
  {
    glDeleteBuffers(1, &previewEBO);
    previewEBO = 0;
  }
  // Note: previewTexture is managed by UTextureCubeStorage, don't delete it
}

void UGeometryEngine::RenderActiveObjectPreview(int width_size, int height_size)
{
  if (!defaultShader || !defaultShader->IsValid() || !InitPreviewBuffers())
    return;

  // Save current state
  GLint prevViewport[4];
  glGetIntegerv(GL_VIEWPORT, prevViewport);

  // Set viewport for preview (top-right corner)
  int previewSize = 80; // 80x80 pixels
  int x = 10;
  int y = height_size - previewSize - 10;
  glViewport(x, y, previewSize, previewSize);

  // Enable depth testing for 3D effect
  glEnable(GL_DEPTH_TEST);

  // Create orthographic projection for preview
  glm::mat4 projection = glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);

  // Create view matrix (look at cube from slightly above and to the side)
  glm::mat4 view = glm::lookAt(glm::vec3(2.0f, 2.0f, 2.0f), // eye position
                               glm::vec3(0.0f, 0.0f, 0.0f), // center
                               glm::vec3(0.0f, 1.0f, 0.0f)  // up
  );

  // Model matrix (identity for centered cube)
  glm::mat4 model = glm::mat4(1.0f);

  // Combine matrices
  glm::mat4 mvp = projection * view * model;

  // Use shader
  defaultShader->Use();
  defaultShader->SetMat4("mvp_matrix", mvp);
  defaultShader->SetInt("texture0", 0);

  // Pick texture by Active block Name if available
  GLuint texId = previewTexture;
  if (WorldInstance && TextureCubeStorageInstance)
  {
    std::string activeName;
    if (UCreature *controlled = WorldInstance->GetControlledCreature())
    {
      activeName = controlled->GetInventory().GetActiveBlockTypeName();
    }
    if (!activeName.empty())
    {
      const auto &texMap = TextureCubeStorageInstance->GetTextures();
      for (const auto &kv : texMap)
      {
        const UTextureCube &tc = kv.second;
        if (tc.GetName() == activeName)
        {
          texId = tc.GetTexture();
          break;
        }
      }
    }
  }

  // Bind chosen texture (fallback to previewTexture if not found)
  if (texId)
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texId);
  }

  // Draw preview cube
  glBindVertexArray(previewVAO);
  glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, 0);
  glBindVertexArray(0);

  // Restore viewport
  glViewport(prevViewport[0], prevViewport[1], prevViewport[2],
             prevViewport[3]);
  glDisable(GL_DEPTH_TEST);

  defaultShader->Unuse();
}

// Initialize static cube geometry buffers
bool UGeometryEngine::InitCubeBuffers()
{
  if (cubeVAO != 0)
    return true;
  const GlVertexBufferScope restore;

  float cube_shift = 1.0f / 6.0f;
  const float vertices[] = {
      // positions              // texcoords
      // Face 0 (NEAR) — V flipped for side faces (Y maps to texture V)
      -0.5f, -0.5f, 0.5f, 0.0f, 1.0f, 0.5f, -0.5f, 0.5f, cube_shift * 1.0f,
      1.0f, -0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f, cube_shift * 1.0f,
      0.0f,

      // Face 1 (RIGHT)
      0.5f, -0.5f, 0.5f, cube_shift * 1.0f, 1.0f, 0.5f, -0.5f, -0.5f,
      cube_shift * 2.0f, 1.0f, 0.5f, 0.5f, 0.5f, cube_shift * 1.0f, 0.0f, 0.5f,
      0.5f, -0.5f, cube_shift * 2.0f, 0.0f,

      // Face 2 (FAR)
      0.5f, -0.5f, -0.5f, cube_shift * 2.0f, 1.0f, -0.5f, -0.5f, -0.5f,
      cube_shift * 3.0f, 1.0f, 0.5f, 0.5f, -0.5f, cube_shift * 2.0f, 0.0f,
      -0.5f, 0.5f, -0.5f, cube_shift * 3.0f, 0.0f,

      // Face 3 (LEFT)
      -0.5f, -0.5f, -0.5f, cube_shift * 3.0f, 1.0f, -0.5f, -0.5f, 0.5f,
      cube_shift * 4.0f, 1.0f, -0.5f, 0.5f, -0.5f, cube_shift * 3.0f, 0.0f,
      -0.5f, 0.5f, 0.5f, cube_shift * 4.0f, 0.0f,

      // Face 4 (TOP)
      -0.5f, 0.5f, 0.5f, cube_shift * 4.0f, 0.0f, 0.5f, 0.5f, 0.5f,
      cube_shift * 5.0f, 0.0f, -0.5f, 0.5f, -0.5f, cube_shift * 4.0f, 1.0f,
      0.5f, 0.5f, -0.5f, cube_shift * 5.0f, 1.0f,

      // Face 5 (BOTTOM)
      -0.5f, -0.5f, -0.5f, cube_shift * 5.0f, 0.0f, 0.5f, -0.5f, -0.5f, 1.0f,
      0.0f, -0.5f, -0.5f, 0.5f, cube_shift * 5.0f, 1.0f, 0.5f, -0.5f, 0.5f,
      1.0f, 1.0f};

  const unsigned int indices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,  8,  9,  10, 10, 9,  11,
      12, 13, 14, 14, 13, 15, 16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23};

  glGenVertexArrays(1, &cubeVAO);
  glGenBuffers(1, &cubeVBO);
  glGenBuffers(1, &cubeEBO);
  glGenBuffers(1, &instanceVBO);
  if (!cubeVAO || !cubeVBO || !cubeEBO || !instanceVBO)
  {
    DestroyCubeBuffers();
    return false;
  }

  glBindVertexArray(cubeVAO);
  glBindBuffer(GL_ARRAY_BUFFER, cubeVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubeEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  // Attributes: position (0), texcoord (1)
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  // Instance attribute: mat4 (locations 2,3,4,5)
  glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, sizeof(glm::mat4),
                          (void *)(i * vec4Size));
    glEnableVertexAttribArray(2 + i);
    glVertexAttribDivisor(2 + i, 1);
  }

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyCubeBuffers();
    return false;
  }
  return true;
}

bool UGeometryEngine::InitFaceQuadBuffers()
{
  if (faceVAO != 0)
    return true;
  const GlVertexBufferScope restore;

  const float vertices[] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f,
  };
  const unsigned int indices[] = {0, 1, 2, 0, 2, 3};

  glGenVertexArrays(1, &faceVAO);
  glGenBuffers(1, &faceVBO);
  glGenBuffers(1, &faceEBO);
  glGenBuffers(1, &instanceBlockVBO);
  if (!faceVAO || !faceVBO || !faceEBO || !instanceBlockVBO)
  {
    DestroyFaceQuadBuffers();
    return false;
  }

  glBindVertexArray(faceVAO);
  glBindBuffer(GL_ARRAY_BUFFER, faceVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, faceEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  constexpr std::size_t kStride = sizeof(glm::mat4) + sizeof(float) * 4;
  glBindBuffer(GL_ARRAY_BUFFER, instanceBlockVBO);
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kStride,
                          (void *)(i * vec4Size));
    glEnableVertexAttribArray(2 + i);
    glVertexAttribDivisor(2 + i, 1);
  }
  glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)sizeof(glm::mat4));
  glEnableVertexAttribArray(6);
  glVertexAttribDivisor(6, 1);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyFaceQuadBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyFaceQuadBuffers()
{
  if (instanceBlockVBO)
  {
    glDeleteBuffers(1, &instanceBlockVBO);
    instanceBlockVBO = 0;
    FaceStoreCount = 0;
  }
  if (faceEBO)
  {
    glDeleteBuffers(1, &faceEBO);
    faceEBO = 0;
  }
  if (faceVBO)
  {
    glDeleteBuffers(1, &faceVBO);
    faceVBO = 0;
  }
  if (faceVAO)
  {
    glDeleteVertexArrays(1, &faceVAO);
    faceVAO = 0;
  }
}

void UGeometryEngine::DestroyCubeBuffers()
{
  if (cubeEBO)
  {
    glDeleteBuffers(1, &cubeEBO);
    cubeEBO = 0;
  }
  if (cubeVBO)
  {
    glDeleteBuffers(1, &cubeVBO);
    cubeVBO = 0;
  }
  if (instanceVBO)
  {
    glDeleteBuffers(1, &instanceVBO);
    instanceVBO = 0;
    CubeStoreCount = 0;
  }
  if (cubeVAO)
  {
    glDeleteVertexArrays(1, &cubeVAO);
    cubeVAO = 0;
  }
  if (cubeDrawVAO)
  {
    glDeleteVertexArrays(1, &cubeDrawVAO);
    cubeDrawVAO = 0;
  }
}

namespace
{
constexpr float kOutlineHalf = 0.5f + 0.005f;
constexpr float kOutlineVertices[] = {
  -kOutlineHalf, -kOutlineHalf,  kOutlineHalf,  kOutlineHalf, -kOutlineHalf,  kOutlineHalf,
  -kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,
  -kOutlineHalf, -kOutlineHalf, -kOutlineHalf,  kOutlineHalf, -kOutlineHalf, -kOutlineHalf,
  -kOutlineHalf,  kOutlineHalf, -kOutlineHalf,  kOutlineHalf,  kOutlineHalf, -kOutlineHalf,
};
constexpr unsigned kOutlineIndices[] = {
    0, 1, 1, 3, 3, 2, 2, 0, 4, 5, 5, 7, 7, 6, 6, 4, 0, 4, 1, 5, 2, 6, 3, 7,
};
} // namespace

bool UGeometryEngine::InitOutlineBuffers()
{
  if (outlineVAO != 0)
  {
    return true;
  }
  const GlVertexBufferScope restore;

  glGenVertexArrays(1, &outlineVAO);
  glGenBuffers(1, &outlineVBO);
  glGenBuffers(1, &outlineEBO);
  if (!outlineVAO || !outlineVBO || !outlineEBO)
  {
    DestroyOutlineBuffers();
    return false;
  }

  glBindVertexArray(outlineVAO);
  glBindBuffer(GL_ARRAY_BUFFER, outlineVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kOutlineVertices), kOutlineVertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kOutlineIndices), kOutlineIndices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyOutlineBuffers()
{
  if (outlineEBO)
  {
    glDeleteBuffers(1, &outlineEBO);
    outlineEBO = 0;
  }
  if (outlineVBO)
  {
    glDeleteBuffers(1, &outlineVBO);
    outlineVBO = 0;
  }
  if (outlineVAO)
  {
    glDeleteVertexArrays(1, &outlineVAO);
    outlineVAO = 0;
  }
}

void UGeometryEngine::DrawBoxWireframe(const glm::mat4 &mvp,
                                       const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid())
  {
    if (!InitOutlineBuffers())
    {
      return;
    }
  }
  if (outlineVAO == 0 && !InitOutlineBuffers())
  {
    return;
  }

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  glLineWidth(2.5f);

  outlineShader->Use();
  outlineShader->SetMat4("mvp_matrix", mvp);
  outlineShader->SetVec4("color", color);

  glBindVertexArray(outlineVAO);
  glDrawElements(GL_LINES, 24, GL_UNSIGNED_INT, 0);
  glBindVertexArray(0);

  outlineShader->Unuse();

  glLineWidth(previousLineWidth);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{

void DrawBlockOutline(UShaderProgram *shader, GLuint vao, const glm::mat4 &mvp,
                      const glm::vec4 &color,
                      NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *issue = nullptr)
{
  if (!shader || !shader->IsValid() || vao == 0)
  {
    return;
  }
  shader->Use();
  shader->SetMat4("mvp_matrix", mvp);
  shader->SetVec4("color", color);
  glBindVertexArray(vao);
  constexpr GLenum drawMode = GL_LINES;
  constexpr auto indexCount = std::size(kOutlineIndices);
  glDrawElements(drawMode, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT, 0);
  if (issue)
  {
    ++issue->Issues;
    issue->DrawMode = drawMode;
    issue->IndexCount = indexCount;
    GLint program = 0, vertexArray = 0, elementBuffer = 0, depthFunc = 0;
    GLboolean depthWrite = GL_FALSE;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elementBuffer);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    glGetFloatv(GL_LINE_WIDTH, &issue->LineWidth);
    issue->Program = static_cast<GLuint>(program);
    issue->VertexArray = static_cast<GLuint>(vertexArray);
    issue->ElementBuffer = static_cast<GLuint>(elementBuffer);
    issue->DepthFunc = static_cast<GLenum>(depthFunc);
    issue->DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    issue->DepthWrite = depthWrite == GL_TRUE;
    if (issue->Program == shader->GetProgramID())
    {
      const GLint mvpLocation = glGetUniformLocation(issue->Program, "mvp_matrix");
      const GLint colorLocation = glGetUniformLocation(issue->Program, "color");
      issue->UniformsPresent = mvpLocation >= 0 && colorLocation >= 0;
      if (issue->UniformsPresent)
      {
        glGetUniformfv(issue->Program, mvpLocation, glm::value_ptr(issue->BoundMvp));
        glGetUniformfv(issue->Program, colorLocation, glm::value_ptr(issue->BoundColor));
      }
    }
  }
  glBindVertexArray(0);
  shader->Unuse();
}

} // namespace

void UGeometryEngine::RenderBlockCrackOverlay()
{
  if (!WorldInstance || !WorldInstance->HasBreakSession())
  {
    return;
  }
  const std::optional<glm::ivec3> blockPos =
      WorldInstance->GetBreakSessionBlockPos();
  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!blockPos || !camera)
  {
    return;
  }

  const glm::mat4 view = camera->GetViewMatrix();
  const glm::mat4 proj = camera->GetProjection();
  BlockCrackOverlayRequest crack_request;
  crack_request.ViewProj = proj * view;
  crack_request.BlockPos = *blockPos;
  crack_request.Progress = WorldInstance->GetBreakProgress();
  if (BlockCrackPass.Render(crack_request))
  {
    return;
  }

  // TD-BB-004: wireframe stand-in while destroy_stage textures are unavailable.
  if (!outlineShader || !outlineShader->IsValid() || outlineVAO == 0)
  {
    return;
  }

  const float progress = WorldInstance->GetBreakProgress();
  const glm::mat4 viewProj = proj * view;
  const glm::mat4 mvp =
      viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos));

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glLineWidth(1.5f + progress * 4.0f);

  const float alpha = 0.35f + progress * 0.55f;
  DrawBlockOutline(outlineShader.get(), outlineVAO, mvp,
                   glm::vec4(0.25f, 0.25f, 0.25f, alpha));

  if (progress > 0.35f)
  {
    const glm::mat4 inset =
        viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.92f));
    DrawBlockOutline(outlineShader.get(), outlineVAO, inset,
                     glm::vec4(0.1f, 0.1f, 0.1f, alpha * 0.85f));
  }

  glLineWidth(previousLineWidth);
  glDisable(GL_BLEND);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{
// Twelve cube edges as index pairs into kOutlineVertices.
constexpr int kHaloEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0},
                                   {4, 5}, {5, 7}, {7, 6}, {6, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
constexpr size_t kHaloVertexFloats = 12 * 8 * 3;
constexpr size_t kHaloIndexCount = 12 * 36;
} // namespace

bool UGeometryEngine::InitOutlineHaloBuffers()
{
  if (outlineHaloVAO != 0)
  {
    return true;
  }
  const GlVertexBufferScope restore;
  glGenVertexArrays(1, &outlineHaloVAO);
  glGenBuffers(1, &outlineHaloVBO);
  glGenBuffers(1, &outlineHaloEBO);
  if (!outlineHaloVAO || !outlineHaloVBO || !outlineHaloEBO)
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  // Box topology per edge prism (8 corners -> 12 triangles).
  static constexpr unsigned kBox[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5,
                                        0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6,
                                        0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
  unsigned indices[kHaloIndexCount];
  for (unsigned e = 0; e < 12; ++e)
  {
    for (unsigned i = 0; i < 36; ++i)
    {
      indices[e * 36 + i] = e * 8 + kBox[i];
    }
  }
  glBindVertexArray(outlineHaloVAO);
  glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO);
  glBufferData(GL_ARRAY_BUFFER, kHaloVertexFloats * sizeof(float), nullptr,
               GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineHaloEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyOutlineHaloBuffers()
{
  if (outlineHaloEBO)
  {
    glDeleteBuffers(1, &outlineHaloEBO);
  }
  if (outlineHaloVBO)
  {
    glDeleteBuffers(1, &outlineHaloVBO);
  }
  if (outlineHaloVAO)
  {
    glDeleteVertexArrays(1, &outlineHaloVAO);
  }
  outlineHaloVAO = outlineHaloVBO = outlineHaloEBO = 0;
}

void UGeometryEngine::DrawOutlineHalo(const glm::mat4 &viewProj,
                                      const glm::ivec3 &cell, float widthPx,
                                      const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid() || !InitOutlineHaloBuffers())
  {
    return;
  }
  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  if (viewport[2] <= 0 || viewport[3] <= 0)
  {
    return;
  }
  // World units per pixel at the block: project a unit step along the
  // camera's screen-right axis (works for perspective and isometric).
  const glm::vec3 center = BlockCenter(cell);
  const glm::vec3 right =
      glm::normalize(glm::vec3(viewProj[0][0], viewProj[1][0], viewProj[2][0]));
  const glm::vec4 a = viewProj * glm::vec4(center, 1.0f);
  const glm::vec4 b = viewProj * glm::vec4(center + right, 1.0f);
  if (a.w <= 1e-4f || b.w <= 1e-4f)
  {
    return;
  }
  const glm::vec2 ndc =
      glm::vec2(b) / b.w - glm::vec2(a) / a.w;
  const float pixelsPerUnit =
      glm::length(ndc * glm::vec2(viewport[2], viewport[3]) * 0.5f);
  if (!(pixelsPerUnit > 1e-3f) || !std::isfinite(pixelsPerUnit))
  {
    return;
  }
  const float half =
      std::clamp(widthPx * 0.5f / pixelsPerUnit, 0.008f, 0.08f);

  float vertices[kHaloVertexFloats];
  for (int e = 0; e < 12; ++e)
  {
    const glm::vec3 p0(kOutlineVertices[kHaloEdges[e][0] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 2]);
    const glm::vec3 p1(kOutlineVertices[kHaloEdges[e][1] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 2]);
    // Axis-aligned prism around the edge, extended at the ends so corners
    // close.
    const glm::vec3 lo = glm::min(p0, p1) - glm::vec3(half);
    const glm::vec3 hi = glm::max(p0, p1) + glm::vec3(half);
    for (int c = 0; c < 8; ++c)
    {
      const glm::vec3 v((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y,
                        (c & 4) ? hi.z : lo.z);
      float *out = vertices + (e * 8 + c) * 3;
      out[0] = v.x;
      out[1] = v.y;
      out[2] = v.z;
    }
  }

  GLboolean depthMask = GL_TRUE;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
  const GLboolean blend = glIsEnabled(GL_BLEND);
  const GLboolean offset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
  GLfloat offsetFactor = 0.f, offsetUnits = 0.f;
  glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &offsetFactor);
  glGetFloatv(GL_POLYGON_OFFSET_UNITS, &offsetUnits);
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);

  {
    const GlVertexBufferScope restore;
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -1.0f);
    outlineShader->Use();
    outlineShader->SetMat4("mvp_matrix",
                           viewProj * glm::translate(glm::mat4(1.0f), center));
    outlineShader->SetVec4("color", color);
    glBindVertexArray(outlineHaloVAO);
    glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(kHaloIndexCount),
                   GL_UNSIGNED_INT, nullptr);
    if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
      ++audit->Outline.HaloDraws;
  }

  glPolygonOffset(offsetFactor, offsetUnits);
  if (!offset)
  {
    glDisable(GL_POLYGON_OFFSET_FILL);
  }
  glBlendFuncSeparate(savedBlend[0], savedBlend[1], savedBlend[2],
                      savedBlend[3]);
  if (!blend)
  {
    glDisable(GL_BLEND);
  }
  glDepthMask(depthMask);
}

void UGeometryEngine::RenderChargeBar(int width_size, int height_size)
{
  if (!WorldInstance || !uiShader || !uiShader->IsValid())
  {
    return;
  }
  const UCreature *actor = WorldInstance->GetControlledCreature();
  if (!actor)
  {
    return;
  }
  const bool throwing = actor->CarryHandCount > 0 && actor->ThrowCharge > 0.f;
  const bool bow = actor->BowCharge > 0.f;
  if (!throwing && !bow)
  {
    return;
  }
  const float charge =
      std::clamp(throwing ? actor->ThrowCharge : actor->BowCharge, 0.f, 1.f);

  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  float cx = std::floor(static_cast<float>(width_size) * 0.5f);
  float cy = std::floor(static_cast<float>(height_size) * 0.5f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    // Isometric aims with the cursor: keep the bar next to it.
    if (camera->IsIsometricProjection() && camera->HasPointerScreenPos())
    {
      cx = std::floor(camera->GetPointerScreenX());
      cy = std::floor(static_cast<float>(height_size) -
                      camera->GetPointerScreenY());
    }
  }
  const float w = std::round(56.0f * scale);
  const float h = std::max(3.0f, std::round(5.0f * scale));
  const float x0 = cx - w * 0.5f;
  const float y1 = cy - std::round(20.0f * scale); // below the crosshair
  const float y0 = y1 - h;
  const float fill = x0 + 1.0f + (w - 2.0f) * charge;
  // Two strips: track, then fill (inset by one pixel).
  const float vertices[] = {x0,          y0,        x0 + w,     y0,
                            x0,          y1,        x0 + w,     y1,
                            x0 + 1.0f,   y0 + 1.0f, fill,       y0 + 1.0f,
                            x0 + 1.0f,   y1 - 1.0f, fill,       y1 - 1.0f};

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  const GlVertexBufferScope restore;
  if (!chargeBarVAO)
  {
    glGenVertexArrays(1, &chargeBarVAO);
    glGenBuffers(1, &chargeBarVBO);
    if (!chargeBarVAO || !chargeBarVBO)
    {
      if (chargeBarVAO)
        glDeleteVertexArrays(1, &chargeBarVAO);
      if (chargeBarVBO)
        glDeleteBuffers(1, &chargeBarVBO);
      chargeBarVAO = chargeBarVBO = 0;
      return;
    }
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glEnableVertexAttribArray(0);
  }
  else
  {
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
  }
  if (glGetError() != GL_NO_ERROR)
  {
    return;
  }
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  uiShader->Use();
  uiShader->SetVec2("screenSize", glm::vec2(width_size, height_size));
  uiShader->SetVec4("color", glm::vec4(0.0f, 0.0f, 0.0f, 0.55f));
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  // Full charge turns from white to warm yellow.
  const glm::vec4 fillColor =
      charge >= 0.999f ? glm::vec4(1.0f, 0.85f, 0.2f, 0.95f)
                       : glm::vec4(1.0f, 1.0f, 1.0f, 0.9f);
  uiShader->SetVec4("color", fillColor);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  uiShader->Unuse();
  glBlendFuncSeparate(savedBlend[0], savedBlend[1], savedBlend[2],
                      savedBlend[3]);
}

void UGeometryEngine::RenderSelectionOutline()
{
  if (!outlineShader || !outlineShader->IsValid() || outlineVAO == 0)
  {
    return;
  }

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  const glm::mat4 viewProj = camera->GetProjection() * camera->GetViewMatrix();
  auto *audit = UNaturalWornBodyFieldAuditScope::Current;
  if (audit)
  {
    auto &outline = audit->Outline;
    ++outline.Passes;
    outline.WorldEpoch = WorldInstance->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    outline.FrameEpoch = WorldInstance->GetStreamingFrameEpoch();
    outline.SourceVertexArray = outlineVAO;
    outline.SourceElementBuffer = outlineEBO;
    std::copy_n(kOutlineVertices, std::size(kOutlineVertices), outline.Positions.begin());
    std::copy_n(kOutlineIndices, std::size(kOutlineIndices), outline.Indices.begin());
  }

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  glLineWidth(2.0f);

  const auto draw = [&](const glm::ivec3 &cell, const glm::vec4 &color, bool breakTarget)
  {
    const auto center = BlockCenter(cell);
    const auto mvp = viewProj * glm::translate(glm::mat4(1.0f), center);
    NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *issue = nullptr;
    if (audit)
    {
      auto &outline = audit->Outline;
      if (breakTarget)
        outline.BreakTarget = true;
      else
        outline.PlaceTarget = true;
      const size_t order = outline.IssueCount++;
      if (order < outline.Issues.size())
      {
        issue = &outline.Issues[order];
        issue->Order = order;
        issue->BreakTarget = breakTarget;
        issue->Cell = cell;
        issue->Block = WorldInstance->GetBlockWorld().GetBlock(cell);
        issue->Low = center - glm::vec3(kOutlineHalf);
        issue->High = center + glm::vec3(kOutlineHalf);
        issue->SubmittedMvp = mvp;
        issue->SubmittedColor = color;
        issue->BeforeBody = audit->Torso.Admissions == 0 && audit->Worn.Admissions == 0 &&
                            audit->LegacyWorn.Admissions == 0 &&
                            audit->BodyPrefix.Body.empty();
      }
    }
    DrawBlockOutline(outlineShader.get(), outlineVAO, mvp, color, issue);
  };
  // Only what the player can act on: the break target within reach, and the
  // green placement cell only while a placeable block is in hand.
  const bool showBreak = WorldInstance->IsBreakTargetInReach();
  const bool hasPlaceCell = WorldInstance->HasPlaceTarget();
  const bool holdingBlock = WorldInstance->IsHoldingPlaceableBlock();
  const bool showPlace = hasPlaceCell && holdingBlock;
  if (audit)
  {
    audit->Outline.BreakInReach = showBreak;
    audit->Outline.HasPlaceCell = hasPlaceCell;
    audit->Outline.HoldingBlock = holdingBlock;
  }
  // Contrast halo (light rim + dark band) drawn as geometry: glLineWidth is
  // ignored by core profiles, so the 1px line alone was hard to see. Depth
  // writes stay off so the audited line pass below keeps its depth.
  const float haloScale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  if (showBreak)
  {
    DrawOutlineHalo(viewProj, WorldInstance->GetBreakBlockPos(),
                    5.0f * haloScale, glm::vec4(1.0f, 1.0f, 1.0f, 0.35f));
    DrawOutlineHalo(viewProj, WorldInstance->GetBreakBlockPos(),
                    2.5f * haloScale, glm::vec4(0.0f, 0.0f, 0.0f, 0.85f));
  }
  if (showPlace)
  {
    DrawOutlineHalo(viewProj, WorldInstance->GetPlaceBlockPos(),
                    2.5f * haloScale, glm::vec4(0.2f, 0.8f, 0.2f, 0.6f));
  }
  if (showBreak)
  {
    draw(WorldInstance->GetBreakBlockPos(), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), true);
  }

  if (showPlace)
  {
    draw(WorldInstance->GetPlaceBlockPos(), glm::vec4(0.2f, 0.8f, 0.2f, 1.0f), false);
  }

  glLineWidth(previousLineWidth);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{

glm::vec4 BiomeDebugColor(BiomeId biome)
{
  const float hue = static_cast<float>(BiomeIndex(biome)) * 0.618033988f;
  return glm::vec4(0.45f + 0.45f * std::sin(hue),
                   0.45f + 0.45f * std::sin(hue + 2.094f),
                   0.45f + 0.45f * std::sin(hue + 4.188f), 0.55f);
}

} // namespace

void UGeometryEngine::RenderBiomeDebugOverlay()
{
  if (!WorldInstance)
  {
    return;
  }
  const ProceduralSettings settings = WorldInstance->GetProceduralSettings();
  if (!settings.DebugWorldGenOverlay)
  {
    return;
  }
  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }
  const glm::vec3 camPos = camera->GetRenderPosition();
  const int centerX = static_cast<int>(std::floor(camPos.x));
  const int centerZ = static_cast<int>(std::floor(camPos.z));
  constexpr int kRadius = 12;
  constexpr int kStep = 2;
  const glm::mat4 mvp = camera->GetMvpMatrix();

  for (int dx = -kRadius; dx <= kRadius; dx += kStep)
  {
    for (int dz = -kRadius; dz <= kRadius; dz += kStep)
    {
      const int worldX = centerX + dx;
      const int worldZ = centerZ + dz;
      const std::optional<int> surfaceY =
          WorldInstance->FindHighestSolidY(worldX, worldZ);
      if (!surfaceY)
      {
        continue;
      }
      float temperature = 0.0f;
      float moisture = 0.0f;
      ComputeBiomeClimate(worldX, worldZ, settings.Seed, temperature, moisture);
      const float localHeightNorm =
          std::clamp(static_cast<float>(*surfaceY - settings.SeaLevel) /
                         static_cast<float>(std::max(1, settings.MaxHeight -
                                                            settings.SeaLevel)),
                     0.0f, 1.0f);
      const BiomeId biome =
          ClassifyBiome(temperature, moisture, localHeightNorm);
      const glm::vec4 color = BiomeDebugColor(biome);
      glm::mat4 model(1.0f);
      model =
          glm::translate(model, glm::vec3(static_cast<float>(worldX) + 0.5f,
                                          static_cast<float>(*surfaceY) + 0.08f,
                                          static_cast<float>(worldZ) + 0.5f));
      model = glm::scale(model, glm::vec3(0.92f, 0.04f, 0.92f));
      DrawBoxWireframe(mvp * model, color);
    }
  }
}

void GetLightPreviewDebounceCounters(long long &raw_toggles,
                                     long long &shown_toggles)
{
  raw_toggles = gLightPreviewRawToggles;
  shown_toggles = gLightPreviewShownToggles;
}

MemberCallbackStorageSnapshot UGeometryEngine::InspectStoredLightCallbacks(UWorld &world,const AllocatorSourcePhase &phase,bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UGeometryEngine*>(this);known=known && WorldInstance.get()==&world;
  const auto &cache=world.GetMeshService().GetCache();const auto &fn=cache.PrepareRenderLight;
  CallbackStorageSnapshot prepare;prepare.cell=reinterpret_cast<uintptr_t>(&fn);prepare.capture_inline=sizeof(RenderPrepareLightCallback);prepare.present=bool(fn);prepare.supported=known;
  if(fn){const auto *target=fn.target<RenderPrepareLightCallback>();
    if(!target || !SectionLightOwner || target->owner.owner_before(SectionLightOwner) || SectionLightOwner.owner_before(target->owner))prepare.supported=false;
    else {prepare.requests=KnownCallbackRequestBytes<RenderPrepareLightCallback>(fn);prepare.owner=reinterpret_cast<uintptr_t>(SectionLightOwner.get());
      const auto address=reinterpret_cast<uintptr_t>(target),cell=reinterpret_cast<uintptr_t>(&fn);
      if((address>=cell && address-cell<sizeof(fn))!=(prepare.requests==0))prepare.supported=false;
      out.held_root=CaptureWeakRootStorage(target->owner,phase,known);prepare.supported=prepare.supported && out.held_root.supported;}
  }
  out.Set(MemberCallbackCell::PrepareLight,prepare);
  SetReferenceMemberCallback(out,MemberCallbackCell::PackedSwitch,&cache.OnPackedRepresentationSwitch,self.MakeStoredPackedSwitchCallback(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
