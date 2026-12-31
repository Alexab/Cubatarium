#include "App/Platform/WindowFlightDiagnostics.h"

#include "App/Application.h"
#include "App/Diagnostics/FlightCaptureService.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/QA/WindowManagerNativeQa.h"
#include "App/Settings/AppState.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Memory/ScopedPngEncoder.h"
#include "Core/Platform/GameDataRoot.h"
#include "Core/Platform/Log.h"
#include "Diagnostics/MeshAuditDiagnostics.h"
#include "Gpu/TerrainGpuBuffers.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include "World/Lighting/LightPublicationObservation.h"
#include "World/Lighting/LightUtil.h"
#include "World/Mesh/WorldMeshService.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace cutum
{

namespace
{

float ReadFlightCaptureEnvFloat(const char *name, float fallback)
{
  const char *value = std::getenv(name);
  if (!value || value[0] == '\0')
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

bool ReadFlightCaptureEnvBool(const char *name)
{
  const char *value = std::getenv(name);
  return value && value[0] == '1' && value[1] == '\0';
}

std::chrono::milliseconds ReadFlightCaptureEncodeDelay()
{
  static const auto delay = std::chrono::milliseconds(static_cast<int>(
      std::clamp(ReadFlightCaptureEnvFloat("CUBA_FLIGHT_CAPTURE_ENCODE_DELAY_MS",
                                           0.0f),
                 0.0f, 10000.0f)));
  return delay;
}

nlohmann::json PendingRouteLight(const UWorld &world)
{
  const auto focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int radius = world.GetStreamingFocusRadius();
  std::vector<glm::ivec2> columns;
  world.CollectPendingLightFocusColumns(focus, radius, columns, 128);
  const auto &blocks = world.GetBlockWorld();
  const auto &profile = blocks.GetVerticalProfile();
  const int minY = UChunkManager::WorldToChunk({0, profile.MinY, 0}).y;
  const int maxY = UChunkManager::WorldToChunk({0, profile.MaxY, 0}).y;
  const auto &mesh = world.GetMeshService();
  auto result = nlohmann::json::array();
  for (const auto &column : columns)
  {
    auto slices = nlohmann::json::array();
    for (int y = minY; y <= maxY; ++y)
    {
      const glm::ivec3 coord(column.x, y, column.y);
      const auto *chunk = blocks.GetChunkManager().GetChunk(coord);
      if (!chunk)
      {
        continue;
      }
      const bool drawable = mesh.HasDrawableGreedyMesh(coord);
      const bool dark =
          drawable && mesh.GetCache().ChunkHasFullyDarkFace(coord);
      nlohmann::json slice{
          {"y", y},
          {"incarnation", chunk->GetIncarnation()},
          {"pending", world.IsPendingLightBeforeMeshSlice(coord)},
          {"settled", world.HasCurrentChunkSliceLightSettlement(coord)},
          {"drawable", drawable},
          {"air", chunk->IsAirOnly()},
          {"field", chunk->GetLightFieldRevision()},
          {"meshed", mesh.GetCache().GetMeshedLightRevision(coord)},
          {"dark_face", dark},
          {"stale_dark",
           dark && mesh.ChunkHasStaleDarkFaces(coord, blocks)}};
      if (drawable)
      {
        int sky = 0;
        int emitted = 0;
        for (int ly = 0; ly < CHUNK_SIZE; ++ly)
        {
          for (int lz = 0; lz < CHUNK_SIZE; ++lz)
          {
            for (int lx = 0; lx < CHUNK_SIZE; ++lx)
            {
              const auto light = chunk->GetLightPackedLocal({lx, ly, lz});
              sky = std::max(sky, UnpackSky(light));
              emitted = std::max(emitted, UnpackBlock(light));
            }
          }
        }
        slice["max_sky"] = sky;
        slice["max_emitted"] = emitted;
      }
      slices.push_back(std::move(slice));
    }
    result.push_back(
        {{"x", column.x}, {"z", column.y}, {"resident", std::move(slices)}});
  }
  return {{"focus", {focus.x, focus.z}},
          {"radius", radius},
          {"count", world.CountPendingLightBeforeMeshNear(focus, radius)},
          {"columns", std::move(result)}};
}

nlohmann::json RenderCameraEvidence(const std::shared_ptr<UCamera> &camera,
                                    int width, int height)
{
  const auto vector = [](glm::vec3 v) { return nlohmann::json{v.x, v.y, v.z}; };
  const auto matrix = [](const glm::mat4 &value)
  {
    auto json = nlohmann::json::array();
    for (int col = 0; col != 4; ++col)
    {
      for (int row = 0; row != 4; ++row)
      {
        json.push_back(value[col][row]);
      }
    }
    return json;
  };
  const auto lens = camera->GetPerspectiveLens();
  return {{"position", vector(camera->GetRenderPosition())},
          {"front", vector(camera->GetFront())},
          {"world_up", vector(camera->GetWorldUp())},
          {"fov_deg", lens.VerticalFovDegrees},
          {"aspect_ratio", lens.AspectRatio},
          {"near_plane", lens.NearPlane},
          {"far_plane", lens.FarPlane},
          {"view", matrix(camera->GetViewMatrix())},
          {"projection", matrix(camera->GetProjection())},
          {"viewport", {0, 0, width, height}}};
}

std::unique_ptr<ItemSurfaceFieldObservation> ReadItemSurfaceFieldObservation()
{
  const char *path = std::getenv("CUBA_MODERN_ITEM_FIELD_OBSERVE");
  if (!path || !*path)
  {
    return {};
  }
  const char *captures = std::getenv("CUBA_FLIGHT_CAPTURE_DIR");
  if (!captures || !*captures)
  {
    throw std::runtime_error(
        "item field observation requires the flight capture directory");
  }
  std::ifstream input{std::filesystem::path(path)};
  nlohmann::json request;
  input >> request;
  auto observation = std::make_unique<ItemSurfaceFieldObservation>();
  const auto &instance = request.at("item_instance");
  const auto &cell = request.at("cell");
  if (!instance.is_number_unsigned() || instance.get<uint64_t>() == 0 ||
      !cell.is_array() || cell.size() != 3 ||
      !std::all_of(cell.begin(), cell.end(),
                   [](const auto &axis)
                   {
                     return axis.is_number_integer() &&
                            axis >= std::numeric_limits<int>::min() &&
                            axis <= std::numeric_limits<int>::max();
                   }))
  {
    throw std::runtime_error("invalid item field observation identity");
  }
  for (const auto *name : {"modern_item_pending.png", "modern_item_current.png",
                           "modern_item_field_summary.json"})
  {
    const auto output = std::filesystem::path(captures) / name;
    if (std::filesystem::exists(output) ||
        std::filesystem::exists(output.string() + ".json") ||
        std::filesystem::exists(output.string() + ".item.json"))
    {
      throw std::runtime_error(
          "item field observation output already exists");
    }
  }
  observation->ItemInstance = instance.get<uint64_t>();
  observation->Cell = {cell[0].get<int>(), cell[1].get<int>(),
                       cell[2].get<int>()};
  return observation;
}

void WriteItemSurfaceFieldObservation(ItemSurfaceFieldObservation &observation,
                                      ItemSurfaceFieldPhase phase,
                                      const std::filesystem::path &png,
                                      const FlightCaptureReceipt &receipt)
{
  const auto &frame = observation.Frame;
  if (frame.RenderedFrameSequence == 0 ||
      frame.RenderedFrameSequence != receipt.frameSequence)
  {
    throw std::runtime_error(
        "item issue and readback frame sequence mismatch");
  }
  const auto &sample = frame.OwnSample;
  const auto vector = [](const auto &value)
  {
    auto json = nlohmann::json::array();
    for (glm::length_t axis = 0; axis < value.length(); ++axis)
    {
      json.push_back(value[axis]);
    }
    return json;
  };
  const auto matrix = [](const glm::mat4 &value)
  {
    auto json = nlohmann::json::array();
    for (int col = 0; col < 4; ++col)
    {
      for (int row = 0; row < 4; ++row)
      {
        json.push_back(value[col][row]);
      }
    }
    return json;
  };
  auto draws = nlohmann::json::array();
  for (const auto &draw : frame.Draws)
  {
    draws.push_back(
        {{"primitive", draw.Primitive},
         {"node", draw.Node},
         {"material", draw.Material},
         {"index_count", draw.Indices},
         {"program", draw.Program},
         {"texture", draw.Texture},
         {"uniforms_present", draw.UniformsPresent},
         {"uModel", matrix(draw.Model)},
         {"uMvp", matrix(draw.Mvp)},
         {"uCamera", vector(draw.Camera)},
         {"uLightDirection", vector(draw.LightDirection)},
         {"uFogColor", vector(draw.FogColor)},
         {"uEmissive", vector(draw.Emissive)},
         {"uColor", vector(draw.Color)},
         {"uLightIntensity", draw.UniformGain},
         {"uAmbient", draw.Ambient},
         {"uFog", draw.Fog},
         {"uMetallic", draw.Metallic},
         {"uRoughness", draw.Roughness},
         {"uInspectionMode", draw.InspectionMode},
         {"uAlbedo", draw.AlbedoUnit},
         {"active_texture_unit", draw.ActiveTextureUnit}});
  }
  const bool pending = phase == ItemSurfaceFieldPhase::Pending;
  const nlohmann::json report = {
      {"schema", "modern-loose-item-field-frame.v1"},
      {"phase", pending ? "pending" : "current"},
      {"capture_id", receipt.captureId},
      {"rendered_frame_sequence", frame.RenderedFrameSequence},
      {"receipt_frame_sequence", receipt.frameSequence},
      {"png", png.filename().string()},
      {"source", "GL_BACK"},
      {"camera_position", receipt.position},
      {"yaw", receipt.yaw},
      {"pitch", receipt.pitch},
      {"world_epoch", frame.WorldEpoch},
      {"streaming_frame_epoch", frame.StreamingFrameEpoch},
      {"body_id", frame.BodyId},
      {"item_instance", observation.ItemInstance},
      {"on_support", frame.OnSupport},
      {"body_position", vector(frame.BodyPosition)},
      {"sample_position", vector(frame.SamplePosition)},
      {"asset_path", frame.ModelPath.generic_string()},
      {"own_sample",
       {{"cell", vector(frame.SampleCell)},
        {"physical", frame.Physical},
        {"rounded_cell_solid", frame.RoundedCellSolid},
        {"state", static_cast<int>(sample.state)},
        {"ready", sample.IsReady()},
        {"packed", sample.packed
                       ? nlohmann::json(static_cast<int>(*sample.packed))
                       : nlohmann::json{}},
        {"field_incarnation", sample.field_incarnation},
        {"field_revision", sample.field_revision}}},
      {"presentation",
       {{"source",
         frame.OwnSampleUsed ? "current_own_sample" : "provisional_queue_light"},
        {"sky_block", vector(frame.PresentationPair)},
        {"cpu_gain", frame.CpuGain}}},
      {"environment",
       {{"day_night_factor", frame.DayFactor},
        {"moon_night_factor", frame.MoonFactor},
        {"weather_sky_attenuation", frame.SkyAttenuation},
        {"precipitation_intensity", frame.Precipitation},
        {"min_ambient", frame.MinAmbient}}},
      {"render_inputs",
       {{"camera", vector(frame.ProfileCamera)},
        {"light_direction", vector(frame.ProfileLightDirection)},
        {"fog_color", vector(frame.ProfileFogColor)},
        {"ambient", frame.ProfileAmbient},
        {"fog_enabled", frame.FogEnabled},
        {"fog_horizontal", frame.FogHorizontal},
        {"fog_start", frame.FogStart},
        {"fog_end", frame.FogEnd},
        {"fog_density", frame.FogDensity}}},
      {"framebuffer_srgb", frame.FramebufferSrgb},
      {"actual_draws", std::move(draws)}};
  auto path = png;
  path += ".item.json";
  std::ofstream output(path);
  output << report.dump(2) << '\n';
  output.close();
  if (!output)
  {
    throw std::runtime_error("unable to write the item field capture witness");
  }
  (pending ? observation.PendingQueued : observation.CurrentQueued) =
      ItemSurfaceFieldObservation::CapturedIdentity{
          frame.RenderedFrameSequence, frame.WorldEpoch,
          sample.field_incarnation, frame.BodyId};
}

void WriteItemSurfaceFieldSummary(
    const ItemSurfaceFieldObservation &observation)
{
  const auto captures =
      std::filesystem::path(std::getenv("CUBA_FLIGHT_CAPTURE_DIR"));
  const auto written = [&](const char *name)
  {
    const auto png = captures / name;
    return std::filesystem::is_regular_file(png) &&
           std::filesystem::is_regular_file(png.string() + ".json") &&
           std::filesystem::is_regular_file(png.string() + ".item.json");
  };
  const bool pendingFiles = written("modern_item_pending.png");
  const bool currentFiles = written("modern_item_current.png");
  nlohmann::json summary = {
      {"schema", "modern-loose-item-field-observation.v1"},
      {"item_instance", observation.ItemInstance},
      {"cell", {observation.Cell.x, observation.Cell.y, observation.Cell.z}},
      {"pending_queued", observation.PendingQueued.has_value()},
      {"current_queued", observation.CurrentQueued.has_value()},
      {"pending_files_present", pendingFiles},
      {"current_files_present", currentFiles},
      {"storage_inline",
       {{"scope_stack", sizeof(UItemSurfaceDrawAuditScope)},
        {"scope_tls_pointer", sizeof(UItemSurfaceDrawAuditScope::Current)},
        {"observer", sizeof(ItemSurfaceFieldObservation)},
        {"frame", sizeof(ItemSurfaceFieldFrame)},
        {"primitive", sizeof(ItemSurfaceFieldPrimitive)}}}};
  if (observation.PendingQueued && observation.CurrentQueued)
  {
    const auto &pending = *observation.PendingQueued;
    const auto &current = *observation.CurrentQueued;
    const bool inOrder =
        pending.RenderedFrameSequence < current.RenderedFrameSequence;
    const bool sameBody = pending.WorldEpoch == current.WorldEpoch &&
                          pending.BodyId == current.BodyId;
    const bool sameField =
        sameBody && pending.FieldIncarnation == current.FieldIncarnation;
    summary["phase_pair"] = {
        {"pending_precedes_current", inOrder},
        {"same_world_and_body", sameBody},
        {"same_field_incarnation", sameField},
        {"status", !inOrder || !sameField ? "nontransition"
                   : pendingFiles && currentFiles
                       ? "ordered_same_field_observations"
                       : "incomplete_capture_files"}};
  }
  else
  {
    summary["phase_pair"] = {{"status", "incomplete_observation"}};
  }
  std::ofstream output(captures / "modern_item_field_summary.json");
  output << summary.dump(2) << '\n';
  output.close();
  if (!output)
  {
    throw std::runtime_error(
        "unable to write the item field observation summary");
  }
}

} // namespace

UWindowFlightDiagnostics::UWindowFlightDiagnostics() = default;
UWindowFlightDiagnostics::~UWindowFlightDiagnostics() = default;

bool UWindowFlightDiagnostics::IsDiagnosticCaptureReady()
{
  if (FlightCapture)
  {
    FlightCapture->PollCompleted();
  }
  return !PendingDiagnosticCapture &&
         (!FlightCapture || FlightCapture->CanQueueCapture());
}

bool UWindowFlightDiagnostics::RequestDiagnosticCapture(unsigned id)
{
  if (PendingDiagnosticCapture)
  {
    return false;
  }
  PendingDiagnosticCapture = id;
  return true;
}

void UWindowFlightDiagnostics::InspectFlightCaptureGpuBuffers(
    TerrainGpuBufferCensus &out) const
{
  if (FlightCapture)
  {
    FlightCapture->InspectGpuBuffers(out);
  }
}

void UWindowFlightDiagnostics::SetFlightCaptureMemoryProbe(
    PngAllocationObserver observer)
{
  if (!FlightCapture)
  {
    FlightCapture = std::make_unique<UFlightCaptureService>(
        true, observer, ReadFlightCaptureEncodeDelay());
  }
}

FlightCaptureCpuStorage
UWindowFlightDiagnostics::InspectFlightCaptureCpuStorage() const
{
  return FlightCapture ? FlightCapture->InspectCpuStorage()
                       : FlightCaptureCpuStorage{};
}

bool UWindowFlightDiagnostics::QueueFlightCapture(
    GLFWwindow *window, const std::filesystem::path &path, uint32_t index,
    float cameraX, float cameraY, GLenum source,
    std::optional<FlightCaptureReceipt> receipt)
{
  if (!window)
  {
    return false;
  }
  if (!FlightCapture)
  {
    FlightCapture = std::make_unique<UFlightCaptureService>(
        false, PngAllocationObserver{}, ReadFlightCaptureEncodeDelay());
  }
  return FlightCapture->QueueCapture(window, path, index, cameraX, cameraY,
                                     source, std::move(receipt));
}

void UWindowFlightDiagnostics::StopFlightCapture(
    FlightCaptureGpuCheckpoint *checkpoint)
{
  TerrainGpuBufferCensus names;
  if (checkpoint)
  {
    InspectFlightCaptureGpuBuffers(names);
    checkpoint->beforeShutdown = names.Read();
    checkpoint->cpuBeforeShutdown = InspectFlightCaptureCpuStorage();
  }
  if (FlightCapture)
  {
    FlightCapture->Shutdown();
    if (checkpoint)
    {
      checkpoint->cpuAfterShutdown = InspectFlightCaptureCpuStorage();
    }
  }
  FlightCapture.reset();
  if (checkpoint)
  {
    checkpoint->afterShutdown = names.Read();
  }
}

UWindowFlightSession::UWindowFlightSession(
    UWindowFlightDiagnostics &diagnostics, UWorld *world,
    FlightCaptureGpuCheckpoint *captureCheckpoint)
    : Diagnostics(diagnostics), CaptureCheckpoint(captureCheckpoint),
      ItemField(ReadItemSurfaceFieldObservation()),
      NativeQa(std::make_unique<native_qa::UWindowManagerNativeQaSession>(
          world, ItemField.get())),
      PublicationScope(std::make_unique<ULightPublicationObservationScope>(
          NativeQa->GetLightPublicationObserver()))
{
  const char *routePath = std::getenv("CUBA_FLIGHT_ROUTE_REPORT");
  ObserveRoute = routePath && *routePath;
  if (ObserveRoute)
  {
    FrameReport = std::make_unique<std::ofstream>(routePath);
  }
  else if (const char *qhdPath = std::getenv("CUBA_FLIGHT_QHD_REPORT");
           qhdPath && *qhdPath)
  {
    FrameReport = std::make_unique<std::ofstream>(qhdPath);
  }
}

UWindowFlightSession::~UWindowFlightSession() { Finalize(); }

void UWindowFlightSession::BeginFrame(UWorld *world)
{
  CaptureFrontAfterSwap = false;
  NativeQa->BeginFrame(world, RenderedFrameSequence);
}

void UWindowFlightSession::RenderFrame(
    GLFWwindow *window, UWorld *world, UApplication *application,
    const std::function<void()> &renderFn)
{
  if (ItemField && !(ItemField->PendingQueued && ItemField->CurrentQueued))
  {
    ItemField->Frame = ItemSurfaceFieldFrame{};
    UItemSurfaceDrawAuditScope observation(nullptr, nullptr, ItemField.get());
    ItemField->Frame.RenderedFrameSequence = RenderedFrameSequence + 1;
    NativeQa->PrepareRender(window, *world, *ItemField,
                            Diagnostics.PendingDiagnosticCapture,
                            Diagnostics.DiagnosticCapturesQueued,
                            RenderedFrameSequence + 1);
    renderFn();
    NativeQa->AfterRender();
  }
  else
  {
    renderFn();
  }
  ++RenderedFrameSequence;
  if (FrameReport && world && application &&
      application->GetState() == AppState::InGame)
  {
    EmitRouteReportRow(window, world);
  }
}

void UWindowFlightSession::EmitRouteReportRow(GLFWwindow *window, UWorld *world)
{
  int w = 0;
  int h = 0;
  int fw = 0;
  int fh = 0;
  float sx = 1.0f;
  float sy = 1.0f;
  GLint viewport[4]{};
  GLint target = -1;
  glfwGetWindowSize(window, &w, &h);
  glfwGetFramebufferSize(window, &fw, &fh);
  glfwGetWindowContentScale(window, &sx, &sy);
  glGetIntegerv(GL_VIEWPORT, viewport);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
  nlohmann::json row{
      {"frame", RenderedFrameSequence},
      {"client", {w, h}},
      {"framebuffer", {fw, fh}},
      {"scale", {sx, sy}},
      {"target", target},
      {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}}};
  if (const auto camera = world->GetCurrentUserCamera())
  {
    const auto eye = camera->GetPosition();
    row["eye"] = {eye.x, eye.y, eye.z};
    row["angles"] = {camera->GetYaw(), camera->GetPitch()};
    row["camera"] = RenderCameraEvidence(camera, fw, fh);
    row["streaming_frame_epoch"] = world->GetStreamingFrameEpoch();
    const auto &pt = world->GetPhysicsTelemetry();
    if (ObserveRoute)
    {
      row["route"] = {
          {"holes", pt.VisualHoles},
          {"missing", pt.FocusMissingMesh},
          {"hole_section",
           {pt.VisualHoleCx, pt.VisualHoleCy, pt.VisualHoleCz}},
          {"near_mesh_repair_pressure", pt.NearMeshRepairPressure},
          {"section", {pt.MissCx, pt.MissCy, pt.MissCz}},
          {"distance", pt.MissHoriz},
          {"stage", pt.FocusMissColumnJobStage},
          {"dirty", pt.FocusMissMeshDirty},
          {"building", pt.FocusMissBuildInFlight},
          {"pending_upload", pt.FocusMissPendingGpuApply},
          {"drawable", pt.FocusMissDrawableMesh},
          {"ready", pt.FocusMissSatisfyingMesh},
          {"blocked", pt.CameraMoveBlockedSubsteps},
          {"underfeet", pt.UnderfeetHasMesh},
          {"pending_light", pt.PendingLightFocus}};
      StationaryFrames = eye == LastRouteEye ? StationaryFrames + 1 : 0;
      LastRouteEye = eye;
      if (StationaryFrames > 0 && StationaryFrames % 16 == 0)
      {
        row["route_light"] = PendingRouteLight(*world);
      }
    }
    row["mesh"] = {
        {"abort", pt.PhaseAbortHeavy},
        {"progress", pt.MeshAbortProgressGranted},
        {"limited", pt.MeshLimitedFrame},
        {"prior_zero", pt.MeshPriorZero},
        {"critical", pt.MeshAsyncCritical},
        {"critical_ms", pt.MeshAsyncCriticalMs},
        {"exceeded", pt.MeshAsyncExceeded},
        {"post", pt.MeshAsyncBudget},
        {"consumed", pt.MeshAsyncConsumed},
        {"completed", pt.MeshAsyncCompleted},
        {"deferred", pt.MeshAsyncDeferred},
        {"schedule", pt.AbortScheduleFinal},
        {"drain", pt.AbortDrainFinal},
        {"first", pt.MeshDirtyScheduleOkFmN},
        {"remesh", pt.MeshDirtyScheduleOkRemeshN},
        {"drained", pt.MeshDirtyDrainN},
        {"pressure", pt.MeshPipelineBackpressureActive},
        {"waiting", pt.MeshPipelineCompletedWaitingN},
        {"headroom", pt.MeshPipelineOutputHeadroomN}};
    row["world_epoch"] =
        world->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  }
  *FrameReport << row.dump() << '\n';
  ++ReportFrames;
}

void UWindowFlightSession::TickTracesAndMeshAudit(UWorld *world,
                                                  UApplication *application)
{
  static const bool flickerTrace =
      std::getenv("CUBA_LIGHT_FLICKER_TRACE") != nullptr;
  if (flickerTrace && world && application &&
      application->GetState() == AppState::InGame)
  {
    UMeshAuditDiagnostics::TraceFlickerFrame(*world);
  }
  static const bool flightTelemetry =
      std::getenv("CUBA_FLIGHT_TELEMETRY") != nullptr;
  if (flightTelemetry && world && application &&
      application->GetState() == AppState::InGame)
  {
    UMeshAuditDiagnostics::TraceFlightTelemetry(*world);
  }

  static const float auditAfterSec =
      ReadFlightCaptureEnvFloat("CUBA_MESH_AUDIT_AFTER_SEC", -1.0f);
  static int auditRuns = 0;
  static std::chrono::steady_clock::time_point auditT0{};
  if (auditAfterSec >= 0.0f && auditRuns < 2 && world && application &&
      application->GetState() == AppState::InGame)
  {
    const auto auditNow = std::chrono::steady_clock::now();
    if (auditT0 == std::chrono::steady_clock::time_point{})
    {
      auditT0 = auditNow;
    }
    if (std::chrono::duration<float>(auditNow - auditT0).count() >=
        auditAfterSec + 20.0f * static_cast<float>(auditRuns))
    {
      const int audited = UMeshAuditDiagnostics::Run(
          *world, auditRuns == 0
                      ? std::filesystem::path()
                      : GetExecutableDirectory() / "mesh_audit_2.json");
      ++auditRuns;
      CubatariumLogInfo("MeshAudit",
                        "audited_chunks=" + std::to_string(audited));
    }
  }
}

void UWindowFlightSession::QueuePreSwapCaptures(GLFWwindow *window,
                                                UWorld *world,
                                                UApplication *application)
{
  static const char *flightCaptureDir = std::getenv("CUBA_FLIGHT_CAPTURE_DIR");
  static const bool flightCaptureFrontAfterSwap =
      ReadFlightCaptureEnvBool("CUBA_FLIGHT_CAPTURE_FRONT_AFTER_SWAP");
  if (flightCaptureDir && *flightCaptureDir && application &&
      application->IsLoadFailureVisible())
  {
    if (!CapturedLoadFailure)
    {
      CapturedLoadFailure = Diagnostics.QueueFlightCapture(
          window,
          std::filesystem::path(flightCaptureDir) / "load-failure.png", 0,
          0.f, 0.f, GL_BACK);
    }
    if (Diagnostics.FlightCapture)
    {
      Diagnostics.FlightCapture->PollCompleted();
    }
  }
  if (!flightCaptureDir || flightCaptureDir[0] == '\0' || !world ||
      !application || application->GetState() != AppState::InGame)
  {
    return;
  }

  if (!Diagnostics.FlightCapture)
  {
    Diagnostics.FlightCapture = std::make_unique<UFlightCaptureService>(
        CaptureCheckpoint != nullptr, PngAllocationObserver{},
        ReadFlightCaptureEncodeDelay());
  }
  Diagnostics.FlightCapture->PollCompleted();

  static const float captureIntervalSeconds = std::clamp(
      ReadFlightCaptureEnvFloat("CUBA_FLIGHT_CAPTURE_INTERVAL_SEC", 15.0f),
      0.1f, 3600.0f);
  static const float captureDelaySeconds = std::clamp(
      ReadFlightCaptureEnvFloat("CUBA_FLIGHT_CAPTURE_DELAY_SEC", 0.0f), 0.0f,
      3600.0f);
  static const float captureMinX = ReadFlightCaptureEnvFloat(
      "CUBA_FLIGHT_CAPTURE_MIN_X", -std::numeric_limits<float>::infinity());
  static const float captureMaxX = ReadFlightCaptureEnvFloat(
      "CUBA_FLIGHT_CAPTURE_MAX_X", std::numeric_limits<float>::infinity());
  static auto nextCapture = std::chrono::steady_clock::time_point{};
  static bool captureScheduleInitialized = false;
  static uint32_t captureIndex = 0;

  const auto captureNow = std::chrono::steady_clock::now();
  const auto camera = world->GetCurrentUserCamera();
  const float cameraX =
      camera ? camera->GetPosition().x : std::numeric_limits<float>::quiet_NaN();
  if (!(cameraX >= captureMinX && cameraX <= captureMaxX))
  {
    nextCapture = std::chrono::steady_clock::time_point{};
    captureScheduleInitialized = false;
    return;
  }
  if (!captureScheduleInitialized)
  {
    nextCapture =
        captureNow +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(captureDelaySeconds));
    captureScheduleInitialized = true;
  }

  std::optional<ItemSurfaceFieldPhase> itemPhase;
  if (ItemField && !Diagnostics.PendingDiagnosticCapture && camera &&
      ItemField->Frame.Admissions == 1 &&
      ItemField->Frame.MatchingRequests == 1 &&
      !ItemField->Frame.Draws.empty() &&
      ItemField->Frame.RenderedFrameSequence == RenderedFrameSequence &&
      ItemField->Frame.WorldEpoch ==
          world->GetMeshService().GetCache().GetCaptureStore().WorldEpoch() &&
      ItemField->Frame.StreamingFrameEpoch == world->GetStreamingFrameEpoch())
  {
    itemPhase =
        ItemField->Phase(ItemField->Frame.OwnSample, ItemField->Frame.SampleCell);
  }
  const bool periodic =
      captureNow >= nextCapture ||
      (ObserveRoute &&
       (world->GetPhysicsTelemetry().VisualHoles > 0 ||
        world->GetPhysicsTelemetry().NearMeshRepairPressure > 0));
  if (!Diagnostics.PendingDiagnosticCapture && !itemPhase && !periodic)
  {
    return;
  }
  if (Diagnostics.PendingDiagnosticCapture || periodic)
  {
    nextCapture =
        captureNow +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(captureIntervalSeconds));
  }

  std::ostringstream filename;
  if (Diagnostics.PendingDiagnosticCapture)
  {
    filename << "inspection_" << std::setw(4) << std::setfill('0')
             << *Diagnostics.PendingDiagnosticCapture << ".png";
  }
  else if (itemPhase)
  {
    filename << (*itemPhase == ItemSurfaceFieldPhase::Pending
                     ? "modern_item_pending.png"
                     : "modern_item_current.png");
  }
  else
  {
    filename << "frame_" << std::setw(3) << std::setfill('0') << captureIndex
             << ".png";
  }
  ++captureIndex;
  const std::filesystem::path capturePath =
      std::filesystem::path(flightCaptureDir) / filename.str();
  UFrameStageWatchdog::Scope stage("window.frame_capture");
  const uint32_t frameIndex = captureIndex - 1;
  const float cameraY =
      camera ? camera->GetPosition().y : std::numeric_limits<float>::quiet_NaN();
  std::optional<FlightCaptureReceipt> receipt;
  const char *periodicEnv = std::getenv("CUBA_FLIGHT_PERIODIC_RECEIPTS");
  const bool recordPeriodic =
      periodicEnv && periodicEnv[0] == '1' && !periodicEnv[1];
  if ((Diagnostics.PendingDiagnosticCapture || itemPhase || recordPeriodic) &&
      camera)
  {
    const auto position = camera->GetPosition();
    receipt = FlightCaptureReceipt{
        Diagnostics.PendingDiagnosticCapture.value_or(frameIndex),
        RenderedFrameSequence,
        {position.x, position.y, position.z},
        camera->GetYaw(),
        camera->GetPitch()};
  }
  const auto itemReceipt = itemPhase ? receipt : std::nullopt;
  if (!Diagnostics.QueueFlightCapture(window, capturePath, frameIndex, cameraX,
                                      cameraY, GL_BACK, std::move(receipt)))
  {
    CubatariumLogInfo("FlightCapture",
                      "Unable to queue framebuffer capture index=" +
                          std::to_string(frameIndex) + " source=GL_BACK" +
                          " camera_x=" + std::to_string(cameraX));
    return;
  }
  if (Diagnostics.PendingDiagnosticCapture)
  {
    ++Diagnostics.DiagnosticCapturesQueued;
    Diagnostics.PendingDiagnosticCapture.reset();
  }
  if (itemPhase && itemReceipt)
  {
    WriteItemSurfaceFieldObservation(*ItemField, *itemPhase, capturePath,
                                     *itemReceipt);
  }
  CubatariumLogInfo("FlightCapture",
                    "queued index=" + std::to_string(frameIndex) +
                        " source=GL_BACK" +
                        " camera_x=" + std::to_string(cameraX) +
                        " camera_y=" + std::to_string(cameraY) +
                        " path=" + capturePath.string());
  CaptureFrontAfterSwap = flightCaptureFrontAfterSwap && !itemPhase;
  if (CaptureFrontAfterSwap)
  {
    FrontCapturePath =
        capturePath.parent_path() /
        (capturePath.stem().string() + "_front" +
         capturePath.extension().string());
    FrontCaptureIndex = frameIndex;
    FrontCaptureCameraX = cameraX;
    FrontCaptureCameraY = cameraY;
  }
}

void UWindowFlightSession::AfterRenderBeforeSwap(GLFWwindow *window,
                                                 UWorld *world,
                                                 UApplication *application)
{
  TickTracesAndMeshAudit(world, application);
  QueuePreSwapCaptures(window, world, application);
}

void UWindowFlightSession::AfterSwap(GLFWwindow *window, UWorld *world)
{
  if (CaptureFrontAfterSwap && Diagnostics.FlightCapture)
  {
    UFrameStageWatchdog::Scope stage("window.frame_capture_front");
    if (!Diagnostics.QueueFlightCapture(window, FrontCapturePath,
                                        FrontCaptureIndex, FrontCaptureCameraX,
                                        FrontCaptureCameraY, GL_FRONT))
    {
      CubatariumLogInfo(
          "FlightCapture",
          "Unable to queue framebuffer capture index=" +
              std::to_string(FrontCaptureIndex) + " source=GL_FRONT" +
              " camera_x=" + std::to_string(FrontCaptureCameraX));
    }
    else
    {
      CubatariumLogInfo("FlightCapture",
                        "queued index=" + std::to_string(FrontCaptureIndex) +
                            " source=GL_FRONT" +
                            " camera_x=" + std::to_string(FrontCaptureCameraX) +
                            " camera_y=" + std::to_string(FrontCaptureCameraY) +
                            " path=" + FrontCapturePath.string());
    }
  }
  NativeQa->FinishFrame(world, RenderedFrameSequence);
}

void UWindowFlightSession::Finalize()
{
  if (Finalized)
  {
    return;
  }
  Finalized = true;
  NativeQa->DisarmFrame();
  if (FrameReport)
  {
    *FrameReport << nlohmann::json{{"frames", ReportFrames}}.dump() << '\n';
    FrameReport.reset();
  }
  Diagnostics.StopFlightCapture(CaptureCheckpoint);
  NativeQa->Finalize();
  if (ItemField)
  {
    WriteItemSurfaceFieldSummary(*ItemField);
  }
}

} // namespace cutum
