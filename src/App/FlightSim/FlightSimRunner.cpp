#include "App/Platform/AppRunner.h"
#include "App/Application.h"
#include "App/CatalogApplyEntry.h"
#include "App/Core.h"
#include "Core/Diagnostics/DiagnosticCameraStep.h"
#include "App/Diagnostics/DiagnosticFlightController.h"
#include "App/Diagnostics/DiagnosticFlightReplay.h"
#include "App/Diagnostics/DiagnosticWorldActions.h"
#include "App/FlightSim/FlightSimProbes.h"
#include "App/FlightSim/FlightSimReport.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "App/Platform/ColumnRecordWritersProbe.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "App/Platform/DesktopShutdownCheckpoint.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/FlightMenuCycles.h"
#include "App/Platform/FlightMountSupportProbe.h"
#include "App/Platform/FlightSaveProgress.h"
#include "App/Platform/FlightSimHarness.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "App/Platform/InputManager.h"
#include "App/Platform/LauncherCatalogHooks.h"
#include "Core/Platform/Log.h"
#include "App/Platform/SampleProfiler.h"
#include "App/Platform/SaveErrorUiProbe.h"
#include "App/Platform/StartupProgress.h"
#include "App/Platform/StreamingSchedulerReinitProbe.h"
#include "App/Platform/TerrainSaveFailureProbe.h"
#include "Core/Platform/WindowsMemoryCheckpoint.h"
#include "App/QA/CreatureNativeQa.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/AppState.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/NativeThreadStack.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Player/User.h"
#include "Game/CreatureVisualQaPlacement.h"
#include "Game/CreatureVisualQaSpawner.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraBasisLogic.h"
#include "Render/Camera/CameraLookSettings.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/RenderImageStorageReport.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Render/Gl/PersistentComputeStorage.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Chunks/KnownAirTerrainSlice.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "App/Diagnostics/FramePerfMonitor.h"
#include "World/Diagnostics/MeshAuditDiagnostics.h"
#include "World/Diagnostics/MovementDiagnosticsRecorder.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Raycast/BlockRaycast.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{
static float ResolveFlightCruiseEyeY(const FlightSimOptions &options, UWorld &w,
                                     const glm::vec3 &pos, float sea)
{
  constexpr float kCruiseEyeCeilSlack = 16.f;

  if (options.StrictNoRelocation)
  {
    return 0.0f;
  }
  if (options.CruiseEyeY <= 0.0f && options.MinAltitudeAboveSea <= 0.0f)
  {
    return 0.0f;
  }
  const float sea_floor = sea + options.MinAltitudeAboveSea;
  float land_y = 0.0f;
  if (options.CruiseEyeY > 0.0f)
  {
    const int wx = static_cast<int>(std::floor(pos.x));
    const int wz = static_cast<int>(std::floor(pos.z));
    if (const auto top = w.FindHighestSolidY(wx, wz))
    {
      land_y = static_cast<float>(*top) + 12.0f;
    }
    else
    {
      land_y = options.CruiseEyeY;
    }
  }
  const float y_floor =
      (std::max)(options.CruiseEyeY > 0.0f ? options.CruiseEyeY : sea_floor,
                 sea_floor);
  float target = land_y > 0.0f ? land_y : y_floor;
  target = (std::max)(target, y_floor);
  if (options.CruiseEyeY > 0.0f)
  {
    const float y_ceil = options.CruiseEyeY + kCruiseEyeCeilSlack;
    target = (std::min)(target, y_ceil);
  }
  return target;
}

static auto FlightSegmentProbe(const std::shared_ptr<UWorld> &world, bool diagnostic_walking)
{
  return [world, diagnostic_walking, capsule = PlayerCapsule::Standing(),
          known_air = std::unordered_map<glm::ivec3, bool, IVec3Hash>{}]
      (glm::vec3 from, glm::vec3 to) mutable
  {
    const float span = glm::length(to - from);
    const int count =
        std::max(1, static_cast<int>(std::ceil(span / 0.4f)));
    for (int sample = 1; sample <= count; ++sample)
    {
      const glm::vec3 at =
          from + (to - from) * (static_cast<float>(sample) /
                                static_cast<float>(count));
      if (capsule.feetY(at) <
          world->GetProceduralSettings().MinHeight)
        return DiagnosticSegmentState::Blocked;
      const glm::vec3 center = capsule.centerFromEye(at);
      const glm::ivec3 low = UChunkManager::WorldToChunk(
          glm::ivec3(glm::floor(center - capsule.halfExtents() +
                                glm::vec3(0.5001f))));
      const glm::ivec3 high = UChunkManager::WorldToChunk(
          glm::ivec3(glm::floor(center + capsule.halfExtents() +
                                glm::vec3(0.4999f))));
      for (int y = low.y; y <= high.y; ++y)
        for (int z = low.z; z <= high.z; ++z)
          for (int x = low.x; x <= high.x; ++x)
          {
            const glm::ivec3 coord(x, y, z);
            if (world->GetBlockWorld().GetChunkManager().HasChunk(
                    coord))
              continue;
            const auto [it, inserted] =
                known_air.try_emplace(coord, false);
            if (inserted)
              it->second = IsKnownAirTerrainSlice(*world, coord);
            if (!it->second)
              return DiagnosticSegmentState::Unknown;
          }
      const bool supported = world->HasGroundSupport(at, capsule);
      if (world->CheckCollision(at, capsule) ||
          (diagnostic_walking ? !supported : supported))
        return DiagnosticSegmentState::Blocked;
    }
    return DiagnosticSegmentState::Clear;
  };
}

int RunFlightSim(IUPlatformPaths &paths, const FlightSimOptions &options)
{
  // Gate baselines and chunk warm-up assume FOV 90 and default look.
  CameraLook::ReferenceLock() = true;
  if (options.StrictNoRelocation && options.TeleportToCruiseStart)
  {
    std::cerr << "flight-sim: strict route cannot teleport" << std::endl;
    return 1;
  }
  DiagnosticFlightController diagnostic_bot;
  std::vector<DiagnosticWorldAction> world_actions;
  unsigned world_actions_after_waypoints = 0;
  bool startup_observation = false;
  bool diagnostic_walking = false;
  nlohmann::json diagnostic_replay_route;
  if (!options.DiagnosticRoutePath.empty())
  {
    if (!options.StrictNoRelocation || !options.Fly || options.BreakStandMode ||
        options.YawSweepMode || options.ReverseCourseAfterSec > 0.0 ||
        options.DivePhaseSec > 0.0 || !options.AssetGalleryManifest.empty())
    {
      std::cerr << "flight-sim: diagnostic routes require exclusive strict "
                   "flight control\n";
      return 1;
    }
    try
    {
      std::ifstream input(options.DiagnosticRoutePath);
      const auto route = nlohmann::json::parse(input);
      if (route.value("record_replay", false))
        diagnostic_replay_route = route;
      world_actions = ParseDiagnosticWorldActions(route, options.WorldName);
      if (!world_actions.empty())
        world_actions_after_waypoints =
            DiagnosticWorldActionAfterWaypoints(route.at("world_actions"));
      if (route.value("schema", "") != "diagnostic-flight-route.v1" ||
          !route.at("waypoints").is_array() ||
          (route.at("waypoints").empty() &&
           route.value("purpose", "") != "startup_observation") ||
          route.at("waypoints").size() > 256)
        throw std::runtime_error(
            "invalid diagnostic route schema or waypoint count");
      const auto movement_mode = route.value("movement_mode", "fly");
      if (movement_mode != "fly" && movement_mode != "walk")
        throw std::runtime_error("diagnostic movement_mode must be fly or walk");
      diagnostic_walking = movement_mode == "walk";
      startup_observation = route.value("purpose", "") == "startup_observation";
      if (startup_observation && !route.at("waypoints").empty())
        throw std::runtime_error("startup observation must have no waypoints");
      std::vector<DiagnosticFlightWaypoint> waypoints;
      for (const auto &point : route.at("waypoints"))
      {
        const auto &position = point.at("position");
        if (!position.is_array() || position.size() != 3)
          throw std::runtime_error(
              "waypoint position must have three coordinates");
        DiagnosticFlightWaypoint waypoint;
        for (int axis = 0; axis < 3; ++axis)
        {
          waypoint.position[axis] = position.at(axis).get<float>();
          if (!std::isfinite(waypoint.position[axis]))
            throw std::runtime_error("waypoint coordinates must be finite");
        }
        waypoint.inspect = point.value("inspect", true);
        if (point.contains("inspection_targets"))
        {
          const auto &targets = point.at("inspection_targets");
          if (!targets.is_array() || targets.size() > 8)
            throw std::runtime_error(
                "at most eight inspection targets allowed");
          for (const auto &target : targets)
          {
            if (!target.is_array() || target.size() != 3)
              throw std::runtime_error(
                  "inspection target must have three coordinates");
            glm::vec3 value;
            for (int axis = 0; axis < 3; ++axis)
            {
              value[axis] = target.at(axis).get<float>();
              if (!std::isfinite(value[axis]))
                throw std::runtime_error("inspection target must be finite");
            }
            waypoint.inspectionTargets.push_back(value);
          }
        }
        waypoints.push_back(waypoint);
      }
      diagnostic_bot.SetRoute(std::move(waypoints),
                              route.value("relative", false), !diagnostic_walking);
    }
    catch (const std::exception &error)
    {
      std::cerr << "flight-sim: invalid diagnostic route: " << error.what()
                << '\n';
      return 1;
    }
  }
  // Harness-only move-speed scale lives in locomotion as a plain hook; the
  // App layer owns reading the env var (audit M7).
  CreatureMoveSpeedScaleOverride() = FlightSimMoveSpeedScale();
  const double gallery_page_seconds =
      std::clamp(options.AssetGalleryPageSeconds, 3.0, 3600.0);
  std::vector<std::vector<std::string>> gallery_pages;
  if (!LoadFlightAssetGalleryPages(options, gallery_pages))
    return 1;

  double in_game_seconds = options.InGameSeconds;
  if (!gallery_pages.empty())
  {
    in_game_seconds = gallery_page_seconds * gallery_pages.size() + 2.5;
  }
  if (options.FlyStopMode)
  {
    in_game_seconds = options.IdleBeforeFlySec + options.FlyPhaseSec +
                      options.DivePhaseSec + options.StopPhaseSec;
  }
  if (options.BreakStandMode)
  {
    in_game_seconds = options.IdleBeforeFlySec + options.BreakPhaseSec;
  }
  if (options.YawSweepMode)
  {
    in_game_seconds =
        options.IdleBeforeFlySec + options.YawSweepSec * 4.0 + 2.0;
  }
  if (in_game_seconds < 5.0)
  {
    in_game_seconds = 5.0;
  }
  double safety_timeout = options.SafetyTimeoutSec;
  if (safety_timeout < in_game_seconds + 30.0)
  {
    safety_timeout = in_game_seconds + 30.0;
  }

  const bool normalShutdown = options.NormalShutdown;
  const char *fast_generation_exit_path = normalShutdown
      ? nullptr : std::getenv("CUBA_FLIGHT_QA_FAST_GENERATION_EXIT");
  std::shared_ptr<FastGenerationExitProbe> fast_generation_exit;
  std::string fast_generation_flight_run_id;
  std::optional<DesktopShutdownCheckpoint> shutdownCheckpoint;
  if (normalShutdown)
  {
    auto &checkpoint = shutdownCheckpoint.emplace();
    checkpoint.beforeWindow = ReadWindowsMemoryCheckpoint(WindowsMemoryDetail::ModuleImages, &checkpoint.tlsHistory);
  }
  UDesktopPlatformWindow window;
  const char *qhdReport = std::getenv("CUBA_FLIGHT_QHD_REPORT");
  const bool qhd = qhdReport && *qhdReport;
  const int flightWidth = qhd ? 2560 : 1280;
  const int flightHeight = qhd ? 1440 : 720;
  const bool ok = options.VisibleWindow
                      ? window.Initialize(flightWidth, flightHeight, "flight-sim")
                      : window.InitializeHidden(flightWidth, flightHeight, "flight-sim");
  if (!ok)
  {
    std::cerr << "flight-sim: failed to initialize window" << std::endl;
    return 1;
  }
  if (shutdownCheckpoint)
    shutdownCheckpoint->afterWindow = ReadWindowsMemoryCheckpoint(WindowsMemoryDetail::ModuleImages,
                                                                  &shutdownCheckpoint->tlsHistory);
  // Long loads exceed the 60s autosave interval; firing save on first InGame
  // frame starves streaming (wall≈3s) and invalidates travel/stop gates.
  window.SetAutosaveEnabled(false);

  std::filesystem::path shutdownReportPath;
  int result = 1;
  try
  {
    IUPlatformPaths::SetGlobal(
        std::shared_ptr<IUPlatformPaths>(&paths, [](IUPlatformPaths *) {}));

    auto texture_base_instance = std::make_shared<UTextureBaseStorage>();
    auto texture_cube_instance =
        std::make_shared<UTextureCubeStorage>(texture_base_instance);
    auto block_definitions = std::make_shared<UBlockDefinitionStorage>();
    auto object_library = std::make_shared<UObjectLibrary>();
    auto item_definitions = std::make_shared<UItemDefinitionStorage>();
    auto view_engine = std::make_shared<UViewEngine>();
    auto world = std::make_shared<UWorld>(texture_cube_instance, view_engine);
    auto text_renderer = std::make_shared<UTextRenderer>();
    if (!text_renderer->Initialize(16))
    {
      std::cerr << "flight-sim: text renderer init failed" << std::endl;
      return 1;
    }
    text_renderer->SetWindowSize(flightWidth, flightHeight);

    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    if (!geometry_engine->InitEngine())
    {
      std::cerr << "flight-sim: geometry engine init failed" << std::endl;
      return 1;
    }

    auto core = std::make_shared<UCore>(
        texture_base_instance, texture_cube_instance, object_library,
        item_definitions, world, geometry_engine, view_engine);
    geometry_engine->SetGameContent(core.get());
    texture_cube_instance->SetBlockDefinitions(block_definitions);
    world->SetBlockDefinitionStorage(block_definitions);

    window.SetInstances(core, world, geometry_engine, view_engine);
    window.SetTextRenderer(text_renderer);

    auto application = std::make_shared<UApplication>(
        core, world, geometry_engine, view_engine, text_renderer,
        geometry_engine->GetShaderManager(), block_definitions);
    window.SetApplication(application);

    const CatalogLauncherRootsView launcherRoots{block_definitions,texture_base_instance,texture_cube_instance,object_library,world,geometry_engine,&core,&application,&window};
    const CatalogApplyScope catalogScope(*core,&launcherRoots,ReadLauncherCatalog,LauncherResourcesCurrent);
    std::optional<StartupProgress> progress;
    if (const auto *flag=std::getenv("CUBA_STARTUP_PROGRESS"); flag && std::string_view(flag)=="1")
      progress.emplace(window,*text_renderer);
    application->Startup(paths.ResolveWritable("config.json").string());
    progress.reset();
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"flight","menu");
    // Opt-in diagnostics only. A first-frame sample misses lazily loaded models.
    const auto *visualPhases = std::getenv("CUBA_CATALOG_VISUAL_PHASES");
    const auto *domainDir = std::getenv("CUBA_CATALOG_RUNTIME_DOMAIN");
    const bool sampleVisualPhases = visualPhases && std::string_view(visualPhases) == "1" &&
                                    domainDir && *domainDir;
    if (!application->StartupSucceeded())
    {
      std::cerr << "flight-sim: startup failed" << std::endl;
      return 1;
    }
    // QA escape hatch: CUBA_FLIGHT_BENCH_OVERLAY=0 keeps the in-game HUD
    // visible so frame captures can verify on-screen debug info during
    // flight-sim runs.
    const char *bench_overlay = std::getenv("CUBA_FLIGHT_BENCH_OVERLAY");
    if (!bench_overlay || std::string(bench_overlay) != "0")
    {
      application->SetMinimalOverlayForBench(true);
    }
    if (!gallery_pages.empty())
    {
      geometry_engine->SetShowHud(false);
      geometry_engine->SetShowPerformance(false);
      geometry_engine->SetShowCrosshair(false);
    }

    if (!options.WorldName.empty())
    {
      AppSettingsSnapshot settings = core->GetAppSettings();
      settings.DefaultWorld = options.WorldName;
      core->ApplyAppSettings(settings);
    }

    UFramePerfMonitor::EnsureSession();
    application->ScheduleEnterGame();

    const auto started = std::chrono::steady_clock::now();
    auto last_clock_sample = started;
    std::chrono::steady_clock::time_point ingame_started{};
    bool ingame_clock_started = false;
    double excluded_clock_gap_sec = 0.0;
    double excluded_before_ingame_sec = 0.0;
    int excluded_clock_gap_count = 0;
    bool loading_seen = false;
    bool autopilot_armed = false;
    bool autopilot_flying = false;
    bool fly_stop_released = false;
    bool reverse_course_engaged = false;
    bool reverse_course_logged = false;
    bool dive_engaged = false;
    double last_break_request_sec = -1.0e9;
    int break_requests = 0;
    int ingame_frames_seen = 0;
    // StopPredicate runs before each update. Attribute the completed frame
    // to the input supplied at the previous callback, even when motion stalls.
    const char *timing_env = std::getenv("CUBA_FLIGHT_FRAME_TIMINGS");
    const bool record_timing = !options.DiagnosticRoutePath.empty() &&
        timing_env && timing_env[0] == '1' && timing_env[1] == '\0';
    flight_timing::Scope timing_scope(record_timing);
    std::vector<FlightInterval> intervals;
    constexpr size_t max_intervals = 65536;
    if (record_timing)
      intervals.reserve(max_intervals);
    bool previous_forward = false;
    bool previous_stop = false;
    double bot_terminal_time = -1.0;
    double bot_last_trace_time = -1.0;
    DiagnosticFlightState bot_last_trace_state = DiagnosticFlightState::Idle;
    std::ofstream bot_trace;
    std::ofstream bot_replay_output;
    std::unique_ptr<diagnostic_replay::Recorder> bot_replay;
    if (!options.DiagnosticRoutePath.empty())
    {
      const auto parent =
          std::filesystem::path(options.ReportPath).parent_path();
      bot_trace.open(parent / "diagnostic_bot.jsonl");
      if (!bot_trace)
        throw std::runtime_error("cannot open diagnostic bot trace");
      if (!diagnostic_replay_route.is_null())
      {
        bot_replay_output.open(parent / "diagnostic_bot_replay.jsonl", std::ios::binary);
        if (!bot_replay_output)
          throw std::runtime_error("cannot open diagnostic replay output");
        bot_replay = std::make_unique<diagnostic_replay::Recorder>(
            bot_replay_output, diagnostic_replay_route);
      }
    }
    std::shared_ptr<UCamera> relocation_audit_camera;
    uint64_t relocation_audit_baseline = 0;
    uint64_t rider_carry_audit_baseline = 0;
    std::unordered_set<uint64_t> initial_resident_columns;
    uint64_t outside_initial_resident_samples = 0;
    const auto column_key = [](glm::ivec3 coord)
    {
      return (static_cast<uint64_t>(static_cast<uint32_t>(coord.x)) << 32) |
             static_cast<uint32_t>(coord.z);
    };
    int start_focus_cx = 0;
    int start_focus_cz = 0;
    bool start_focus_captured = false;
    bool world_actions_started = false;
    bool world_actions_failed = false;
    nlohmann::json world_action_observations = nlohmann::json::array();
    const auto isolated_world_folder =
        paths.ResolveWritable("worlds") / options.WorldName;
    const auto observe_world_actions = [&](bool initial, glm::vec3 eye)
    {
      if (world_actions.empty())
        return;
      if (initial)
        world_actions_started = true;
      for (const auto &action : world_actions)
      {
        auto &blocks = world->GetBlockWorld();
        const auto coord = UChunkManager::WorldToChunk(action.cell);
        const auto *chunk = blocks.GetChunkManager().GetChunk(coord);
        const auto resolve = [&](const std::string &name)
        {
          return name == "air"
                     ? BLOCK_AIR
                     : world->GetBlockRegistry().GetIdByTypeName(name);
        };
        const auto expected = resolve(action.expected);
        const auto target =
            action.replacement ? resolve(*action.replacement) : expected;
        const bool known =
            (action.expected == "air" || expected != BLOCK_AIR) &&
            (!action.replacement || *action.replacement == "air" ||
             target != BLOCK_AIR);
        const auto before = blocks.GetBlock(action.cell);
        const float reach =
            glm::length(glm::vec3(action.cell) + glm::vec3(0.5f) - eye);
        bool success =
            chunk && known && before == (initial ? expected : target) &&
            DiagnosticWorldStorageMatches(world->GetWorldFolderPath(),
                                          isolated_world_folder);
        bool api_called = false;
        bool api_success = false;
        if (initial && action.replacement)
        {
          success = success && expected != target && reach <= 6.0f;
          if (success)
          {
            api_called = true;
            api_success =
                world->ReplaceBlockAt(action.cell, *action.replacement);
            success = api_success && blocks.GetBlock(action.cell) == target;
          }
        }
        world_actions_failed = world_actions_failed || !success;
        world_action_observations.push_back(
            {{"phase", initial ? "initial" : "final"},
             {"frame_epoch", world->GetStreamingFrameEpoch()},
             {"waypoints_visited", diagnostic_bot.VisitedWaypoints()},
             {"cell", {action.cell.x, action.cell.y, action.cell.z}},
             {"section", {coord.x, coord.y, coord.z}},
             {"expected_id", expected},
             {"target_id", target},
             {"before_id", before},
             {"after_id", blocks.GetBlock(action.cell)},
             {"resident", chunk != nullptr},
             {"incarnation", chunk ? chunk->GetIncarnation() : 0},
             {"reach_blocks",
              initial ? nlohmann::json(reach) : nlohmann::json(nullptr)},
             {"api_called", api_called},
             {"api_success", api_success},
             {"success", success},
             {"steady_tick_ms",
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now().time_since_epoch())
                  .count()}});
      }
    };
    const auto trace_residency_snapshot = [&](const char *phase)
    {
      const auto &profile = world->GetBlockWorld().GetVerticalProfile();
      const auto &manager = world->GetBlockWorld().GetChunkManager();
      const auto secondary = ChunkResidencyTraceSecondaryColumn();
      for (const auto column : {ChunkResidencyTraceColumn(), secondary})
      {
        if (!column)
          continue;
        for (int cy = profile.MinChunkY(CHUNK_SIZE);
             cy <= profile.MaxChunkY(CHUNK_SIZE); ++cy)
        {
          const glm::ivec3 coord(column->x, cy, column->y);
          if (const auto *chunk = manager.GetChunk(coord))
          {
            TraceChunkResidency(phase, coord, {column->x, 0, column->y},
                                chunk->GetIncarnation(), &manager);
            if (column == secondary && manager.HasDecodedTerrainSlice(coord))
              TraceChunkResidency(std::string_view(phase) == "runtime_initial"
                                      ? "runtime_decoded_initial"
                                      : "runtime_decoded_final",
                                  coord, {column->x, 0, column->y},
                                  chunk->GetIncarnation(), &manager);
          }
          else if (manager.HasLoadedAirSlice(coord))
            if (const auto field = manager.GetSectionLightField(coord))
            {
              TraceChunkResidency(std::string_view(phase) == "runtime_initial"
                                      ? "runtime_air_initial"
                                      : "runtime_air_final",
                                  coord, {column->x, 0, column->y},
                                  field->GetIncarnation(), &manager);
              // Explicit decoded terrain ownership is separate from having an
              // allocated light field, and is not a physical-light certificate.
              if (column == secondary && manager.HasDecodedTerrainSlice(coord))
                TraceChunkResidency(std::string_view(phase) == "runtime_initial"
                                        ? "runtime_air_decoded_initial"
                                        : "runtime_air_decoded_final",
                                    coord, {column->x, 0, column->y},
                                    field->GetIncarnation(), &manager);
            }
        }
      }
    };
    const bool route_line_tracking_enabled =
        options.AvoidObstacles && options.Fly && options.HoldForward &&
        !options.YawSweepMode && options.ReverseCourseAfterSec <= 0.0;
    glm::vec3 route_line_origin(0.0f);
    bool route_line_origin_captured = false;
    float max_route_lateral_deviation_blocks = 0.0f;
    float end_route_lateral_deviation_blocks = 0.0f;
    int heading_deviation_during_move_samples = 0;
    float max_heading_yaw_delta_deg = 0.0f;
    float max_heading_pitch_delta_deg = 0.0f;
    bool collision_stop_triggered = false;
    double collision_stop_elapsed_sec = 0.0;
    double blocked_move_started_ingame_sec = -1.0;
    // Land cruise: follow column top + 12 along the route (was sticky-once,
    // which pinned Y at spawn and stuck product-174657 west at focus_cx≈2).
    // Apply every frame with floor/ceiling — lift-only ratcheted Y~70 and
    // collapsed void_near (HoldSpace-blind class) on west autofly.

    enum class AvoidancePhase
    {
      None,
      MoveAside,
      PassObstacle,
      ReturnToRoute
    };
    struct AvoidanceEvent
    {
      double at_sec{0.0};
      float hazard_distance{0.0f};
      float side_offset{0.0f};
      float pass_distance{0.0f};
      int side{0}; // -1 = left, +1 = right, 0 = no clear path found.
      bool planned{false};
    };
    AvoidancePhase avoidance_phase = AvoidancePhase::None;
    glm::vec3 avoidance_side_target(0.0f);
    glm::vec3 avoidance_pass_target(0.0f);
    glm::vec3 avoidance_return_target(0.0f);
    int avoidance_side = 0;
    int preferred_avoidance_side = 1;
    int avoidance_attempts = 0;
    int avoidance_detours_started = 0;
    int avoidance_detours_completed = 0;
    int avoidance_detour_replans = 0;
    int avoidance_plan_failures = 0;
    float avoidance_total_lateral_blocks = 0.0f;
    // If no safe bypass is available yet, pause forward input while the
    // bounded planner retries. Continuing into the hazard made a failed
    // prediction indistinguishable from a collision stop.
    bool avoidance_hazard_hold = false;
    std::vector<AvoidanceEvent> avoidance_events;
    auto next_avoidance_probe = std::chrono::steady_clock::time_point{};
    auto next_detour_replan = std::chrono::steady_clock::time_point{};
    auto apply_cruise_height = [&](glm::vec3 pos)
    {
      const float sea =
          static_cast<float>(world->GetProceduralSettings().SeaLevel);
      const float target_y = ResolveFlightCruiseEyeY(options, *world, pos, sea);
      if (target_y > 0.0f)
      {
        pos.y = target_y;
      }
      return pos;
    };
    auto is_flight_hazard =
        [&](const glm::vec3 &candidate, const PlayerCapsule &capsule)
    {
      const glm::vec3 at_height = apply_cruise_height(candidate);
      return world->CheckCollision(at_height, capsule) ||
             world->HasGroundSupport(at_height, capsule);
    };
    auto segment_is_clear = [&](const glm::vec3 &from, const glm::vec3 &to,
                                const PlayerCapsule &capsule)
    {
      const glm::vec3 delta = to - from;
      const float span = glm::length(delta);
      const int samples =
          (std::max)(1, static_cast<int>(std::ceil(span / 0.4f)));
      for (int sample = 1; sample <= samples; ++sample)
      {
        const float t =
            static_cast<float>(sample) / static_cast<float>(samples);
        if (is_flight_hazard(from + delta * t, capsule))
        {
          return false;
        }
      }
      return true;
    };

    UFlightAssetGallery gallery(world, gallery_pages);
    FlightMountSupportProbe flight_mount_support;
    std::optional<FlightSaveProgress> saveProgress;
    if (const char *output = std::getenv("CUBA_FLIGHT_QA_PROGRESS"); output && *output)
    {
      if (!normalShutdown || !options.StrictNoRelocation || options.DiagnosticRoutePath.empty())
        throw std::runtime_error("progress probe requires isolated motor route and normal shutdown");
      saveProgress.emplace(output, isolated_world_folder);
    }
    std::optional<FlightMenuCycles> menuCycles;
    if (const char *output = std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES"); output && *output)
    {
      if (!startup_observation || !normalShutdown || !options.StrictNoRelocation)
        throw std::runtime_error("menu cycles require isolated startup and normal shutdown");
      menuCycles.emplace(output, options.WorldName, isolated_world_folder);
      safety_timeout += menuCycles->VisitBudgetSeconds();
    }
    const auto sampleMenuCycle = [&]()
    {
      const auto memory = ReadWindowsMemoryCheckpoint();
      const auto heap = DescribeWindowsProcessHeap();
      TerrainGpuBufferCensus buffers;
      geometry_engine->InspectTerrainGpuBuffers(buffers);
      InspectWorldPackedBuffers(*world, buffers);
      application->InspectGuiGpuBuffers(buffers);
      application->InspectPreviewGpuBuffers(buffers);
      application->InspectIconReadbackGpuBuffers(buffers);
      CreatureMeshGpuCache::Instance().InspectGpuBuffers(buffers);
      InspectCreatureBonePaletteGpu(buffers);
      geometry_engine->InspectActorGpuBuffers(buffers);
      application->InspectActorGpuBuffers(buffers);
      geometry_engine->InspectGeometryGpuBuffers(buffers);
      geometry_engine->InspectEffectsGpuBuffers(buffers);
      window.InspectFlightCaptureGpuBuffers(buffers);
      InspectPersistentComputeGpuBuffers(buffers);
      RenderImageCensus images;
      if (texture_cube_instance)
        texture_cube_instance->InspectRenderImages(images);
      if (const auto &textures = core->GetCreatureTextureStorage())
        textures->InspectRenderImages(images);
      geometry_engine->InspectRenderImages(images);
      application->InspectRenderImages(images);
      const auto &chunks = world->GetBlockWorld().GetChunkManager();
      auto imageStats = DescribeRenderImages(images.Read());
      imageStats["count"] = imageStats.at("images").size();
      imageStats.erase("images");
      return nlohmann::json{{"pid", memory.processId},
          {"process", DescribeWindowsProcessCommit(memory.before)},
          {"address_space", DescribeWindowsAddressSpace(memory.addressSpace)},
          {"process_heap", heap},
          {"gpu", DescribeWindowsGpuMemory(memory.driver)},
          {"buffers", DescribeSelectedGpuBuffers({&buffers})},
          {"images", std::move(imageStats)}, {"chunks", chunks.GetResidentChunkCount()},
          {"light_fields", chunks.GetSectionLightFieldCount()},
          {"mesh_vertices", world->GetMeshService().GetGreedyVertexCount()}};
    };

    window.SetStopPredicate(
        [&]()
        {
          const auto now = std::chrono::steady_clock::now();
          const double clock_gap_sec =
              std::chrono::duration<double>(now - last_clock_sample).count();
          last_clock_sample = now;
          // Windows' steady_clock uses QueryPerformanceCounter, which advances
          // while the machine is suspended. Exclude long frame-loop gaps from
          // route phase clocks; this also prevents a long stall from burning
          // the requested active flight duration.
          constexpr double kExcludedClockGapThresholdSec = 5.0;
          if (clock_gap_sec >= kExcludedClockGapThresholdSec)
          {
            excluded_clock_gap_sec += clock_gap_sec;
            ++excluded_clock_gap_count;
            std::cout << "flight-sim: excluded long clock gap=" << clock_gap_sec
                      << "s total=" << excluded_clock_gap_sec << "s"
                      << std::endl;
          }
          const double elapsed_sec =
              (std::max)(0.0,
                         std::chrono::duration<double>(now - started).count() -
                             excluded_clock_gap_sec);
          if (elapsed_sec > safety_timeout)
          {
            return true;
          }
          if (application->GetState() == AppState::Loading)
          {
            loading_seen = true;
          }
          if (menuCycles && !menuCycles->Done())
          {
            menuCycles->Tick(elapsed_sec, *application, *world, window, sampleMenuCycle,
                             FlightSegmentProbe(world, false));
            return false;
          }
          if (application->GetState() == AppState::InGame)
          {
            ++ingame_frames_seen;
            if(ingame_frames_seen==1)WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"flight","in-game");
            if (sampleVisualPhases && ingame_frames_seen == 60)
              WriteCatalogRuntimeDomain(*core, *application, launcherRoots, "flight", "frame-60");
            if (!ingame_clock_started)
            {
              world->GetBlockWorld().GetChunkManager().ForEachChunk(
                  [&](const UChunk &chunk)
                  {
                    initial_resident_columns.insert(
                        column_key(chunk.GetCoord()));
                  });
              if (saveProgress)
                saveProgress->Entered(*world);
              relocation_audit_camera = world->GetCurrentUserCamera();
              if (relocation_audit_camera)
              {
                relocation_audit_baseline =
                    relocation_audit_camera
                        ->GetExternalPositionAssignmentCount();
                rider_carry_audit_baseline =
                    relocation_audit_camera->GetRiderCarryPositionAssignmentCount();
              }
              ingame_started = now;
              excluded_before_ingame_sec = excluded_clock_gap_sec;
              ingame_clock_started = true;
              // Model verification (V2): CUBA_FLIGHT_QA_GRID=1 spawns every
              // species in a grid right after the world becomes playable,
              // so flight captures can review all creature models. Daylight
              // is forced and time frozen; wander is suppressed by clearing
              // intents every frame while the flag is set.
              TickFlightCreatureGrid(world, ingame_frames_seen);
            }
            // QA grid: suppress wander drift so captured frames show the
            // grid in place (agents re-set intents at tick rate; clearing
            // every frame keeps the motor wish at zero).
            if (std::getenv("CUBA_FLIGHT_QA_GRID") != nullptr && world)
            {
              const char *yawSweep = std::getenv("CUBA_FLIGHT_QA_YAW_SWEEP");
              const bool sweep = yawSweep != nullptr && yawSweep[0] != '\0' &&
                                 yawSweep[0] != '0';
              const float yaw =
                  sweep ? std::fmod(static_cast<float>(elapsed_sec) * 45.0f,
                                    360.0f)
                        : 0.0f;
              world->ForEachCreature(
                  [&](UCreature &creature)
                  {
                    creature.ClearIntent();
                    if (sweep &&
                        creature.GetSpawnSource() == CreatureSpawnSource::Qa)
                    {
                      creature.SetOrientation(yaw, 0.0f);
                    }
                  });
            }
            // One-shot relocation at frame 30: ground queries need
            // collision-ready chunks, which the first InGame frame does
            // not guarantee yet.
            if (std::getenv("CUBA_FLIGHT_QA_GRID") != nullptr && world &&
                ingame_frames_seen == 30)
            {
              // Spawning needs collision-ready water/terrain too. Doing
              // this at the first playable frame silently skipped whales.
              if (ModePolicy::AllowsQaSpawner(world->GetGameMode()))
              {
                UCreatureVisualQaSpawner spawner(*world);
                const auto result = spawner.SpawnAllInGrid();
                std::cout << "flight-sim: QA grid spawn: " << result.Message
                          << std::endl;
              }
              // Relocate every QA creature onto a flat, ground-snapped
              // grid in front of the camera: terrain slope used to
              // scatter the review set across hills and canopies.
              if (auto camera = world->GetCurrentUserCamera())
              {
                glm::vec3 forward(0.0f, 0.0f, -1.0f);
                glm::vec3 right(1.0f, 0.0f, 0.0f);
                glm::vec3 basisUp;
                ComputeFpsCameraBasis(camera->GetYaw(), camera->GetPitch(),
                                      forward, right, basisUp);
                forward.y = 0.0f;
                right.y = 0.0f;
                if (glm::length(forward) > 1e-5f)
                {
                  forward = glm::normalize(forward);
                }
                if (glm::length(right) > 1e-5f)
                {
                  right = glm::normalize(right);
                }
                const glm::vec3 base = camera->GetPosition();
                int qaCount = 0;
                world->ForEachCreature(
                    [&](const UCreature &creature)
                    {
                      if (creature.GetSpawnSource() == CreatureSpawnSource::Qa)
                      {
                        ++qaCount;
                      }
                    });
                const int kCols = std::clamp(qaCount, 1, 10);
                constexpr float kColSpacing = 2.0f;
                constexpr float kRowSpacing = 3.0f;
                size_t slot = 0;
                float gridGroundSum = 0.0f;
                int gridGroundSamples = 0;
                const bool waterReview =
                    std::getenv("CUBA_FLIGHT_QA_WATER") != nullptr;
                std::vector<glm::vec3> waterSlots;
                world->ForEachCreature(
                    [&](UCreature &creature)
                    {
                      if (creature.IsPlayerCharacter() ||
                          creature.GetSpawnSource() != CreatureSpawnSource::Qa)
                      {
                        return;
                      }
                      const int row = static_cast<int>(slot / kCols);
                      const int col = static_cast<int>(slot % kCols);
                      glm::vec3 pos =
                          base +
                          forward *
                              (4.0f + static_cast<float>(row) * kRowSpacing) +
                          right * (static_cast<float>(col - kCols / 2) *
                                   kColSpacing);
                      if (waterReview)
                      {
                        // Explicit aquatic QA: choose real loaded water,
                        // with room for the full creature below its surface.
                        // This creature already exists: relocation writes
                        // the validated free-water position directly, so
                        // do not run spawn checks against its own body.
                        const auto water = FindCreatureQaWaterPosition(
                            *world, pos, waterSlots,
                            creature.GetCollisionSize());
                        if (!water)
                          throw std::runtime_error(
                              "Aquatic QA: no loaded water with sufficient "
                              "depth");
                        pos = *water;
                        waterSlots.push_back(pos);
                        gridGroundSum += pos.y;
                        ++gridGroundSamples;
                      }
                      else if (const auto *definition =
                                   world->GetCreatureDefinitionStorage()->Get(
                                       creature.GetTypeId());
                               definition &&
                               (definition->habitat ==
                                    CreatureHabitat::Terrestrial ||
                                (definition->habitat == CreatureHabitat::Lava &&
                                 std::getenv("CUBA_FLIGHT_QA_LAVA") !=
                                     nullptr)))
                      {
                        // SpawnAllInGrid already found a valid whole-body
                        // land site. Do not move a wide treeman back into
                        // the original grid's tree trunk on this same frame.
                        pos = creature.GetBodyOrigin();
                        gridGroundSum += pos.y;
                        ++gridGroundSamples;
                      }
                      else if (const std::optional<float> ground =
                                   world->QueryGroundFeetYUnder(
                                       static_cast<int>(std::floor(pos.x)),
                                       static_cast<int>(std::floor(pos.z)),
                                       pos.y))
                      {
                        pos.y = *ground;
                        gridGroundSum += *ground;
                        ++gridGroundSamples;
                      }
                      creature.SetBodyOrigin(pos);
                      ++slot;
                    });
                // Vantage: 6 blocks behind the grid front row, above the
                // highest slot ground, level view down the rows.
                if (gridGroundSamples > 0)
                {
                  // Average ground across the grid: the terrain slopes,
                  // so max/min would aim the review camera at a hill.
                  const float gridGroundY =
                      gridGroundSum / static_cast<float>(gridGroundSamples);
                  // Float the review camera: gravity would otherwise
                  // drop it off the vantage into the grid.
                  camera->SetFreeMove(true);
                  glm::vec3 vantage =
                      base - forward * (qaCount <= 5 ? 1.f : 4.f) +
                      glm::vec3(0.0f,
                                gridGroundY - base.y +
                                    (qaCount <= 5 ? 2.5f : 10.f),
                                0.0f);
                  camera->SetPosition(vantage);
                  // Aim at the grid center (mid rows): the spawn-time
                  // yaw is arbitrary when autopilot never armed.
                  glm::vec3 center =
                      base + forward * (qaCount <= 5 ? 4.f : 11.5f) +
                      glm::vec3(0.0f, gridGroundY - base.y + 0.5f, 0.0f);
                  if (std::getenv("CUBA_FLIGHT_QA_CLOSE") != nullptr)
                  {
                    if (qaCount != 1)
                      throw std::runtime_error(
                          "Close QA requires one creature");
                  }
                  if (!waterSlots.empty())
                  {
                    center = glm::vec3(0.f);
                    for (const auto &p : waterSlots)
                    {
                      center += p;
                    }
                    center /= static_cast<float>(waterSlots.size());
                    center.y += .3f;
                    vantage = center - forward * 4.f + glm::vec3(0.f, .6f, 0.f);
                    camera->SetPosition(vantage);
                  }
                  const glm::vec3 dir = center - vantage;
                  const float horizontal =
                      std::sqrt(dir.x * dir.x + dir.z * dir.z);
                  const float yawDeg = glm::degrees(std::atan2(dir.z, dir.x));
                  const float pitchDeg = glm::degrees(
                      std::atan2(dir.y, std::max(0.5f, horizontal)));
                  camera->SetOrientation(yawDeg, pitchDeg);
                }
              }
              {
                std::ofstream dump("qa_relocation.txt");
                dump << "relocation done" << std::endl;
                world->ForEachCreature(
                    [&](const UCreature &creature)
                    {
                      const glm::vec3 p = creature.GetBodyOrigin();
                      dump << creature.GetTypeId() << " " << p.x << " " << p.y
                           << " " << p.z << " src="
                           << static_cast<int>(creature.GetSpawnSource())
                           << std::endl;
                    });
                if (auto cam = world->GetCurrentUserCamera())
                {
                  const glm::vec3 cp = cam->GetPosition();
                  dump << "camera " << cp.x << " " << cp.y << " " << cp.z
                       << std::endl;
                }
              }
            }
            // Close review follows the actual body after physics settles;
            // a one-shot camera can lose a tiny creature at sub-block range.
            TickFlightCreatureCloseReview(world, ingame_frames_seen);
            if (ingame_frames_seen == 30)
            {
              native_qa::ExportCreatureQaFrames(
                  *core, *world, geometry_engine->GetShaderManager());
              native_qa::RunCreatureQaWorldUserProbe(*core, *world);
              RunStreamingGenerationShutdownProbe(*core);
              RunColumnRecordWritersProbe(*core, *world);
              RunTerrainSaveFailureProbe(*core);
              RunSaveErrorUiProbe(*application, *core, window);
            }
            // Behavior QA: CUBA_FLIGHT_QA_BEHAVIOR=wasp,sheep,... spawns the
            // listed species in front of the camera and logs position and
            // locomotion facts to bin/qa_behavior.txt twice a second
            // (movement/animation regression check in the real frame loop).
            TickFlightCreatureBehavior(world, ingame_frames_seen);
            flight_mount_support.Tick(*world, ingame_frames_seen);
            const double ingame_sec =
                (std::max)(0.0,
                           std::chrono::duration<double>(now - ingame_started)
                                   .count() -
                               (excluded_clock_gap_sec -
                                excluded_before_ingame_sec));
            if (auto camera = world->GetCurrentUserCamera())
            {
              if (record_timing)
              {
                if (ingame_frames_seen > 1 && intervals.size() < max_intervals)
                {
                  const auto &t = world->GetPhysicsTelemetry();
                  // The Windows steady clock and Python perf_counter use QPC.
                  // Keep raw elapsed time even across gaps excluded from route time.
                  const auto steady_us = std::chrono::duration_cast<std::chrono::microseconds>(
                      now.time_since_epoch()).count();
                  int processor = -1;
                  int64_t main_cpu_us = -1;
#ifdef _WIN32
                  processor = static_cast<int>(GetCurrentProcessorNumber());
                  FILETIME creation{}, exit{}, kernel{}, user{};
                  if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user))
                  {
                    const auto ticks = [](FILETIME t) {
                      return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
                    };
                    main_cpu_us = static_cast<int64_t>((ticks(kernel) + ticks(user)) / 10);
                  }
#endif
                  intervals.push_back({
                      ingame_frames_seen, clock_gap_sec * 1000.0, ingame_sec,
                      previous_forward, previous_stop, camera->GetPosition(),
                      t.PhysicsStepMs, t.MovementStepMs, t.BlockStepMs, t.DrainStepMs,
                      t.WorldStreamingPhaseMs, t.MeshEmergeMs, world->GetLastRenderTotalMs(),
                      timing_scope.phases, t.CameraMoveBlockedSubsteps, t.FocusMissingMesh,
                      t.MissHoriz, t.VisualHoles, t.PendingLightFocus, t.UnderfeetHasMesh,
                      t.NearMeshRepairPressure, t.MeshRadii, steady_us, main_cpu_us, processor,
                      t.CommitApplyMs, t.CommitRelightMs, t.AsyncChunkIoWorldApplyMs,
                      t.AsyncChunkIoColumnFinalizeMs, t.RelightCaptureMs, t.RelightApplyMs,
                      t.RelightApplyInstallMs, world->GetLastAutosaveMs(), world->GetLastSwapWaitMs(),
                      t.PrepUnfinishedCallsN, t.PrepUnfinishedFullN, t.PrepUnfinishedIncrementalN,
                      t.UnfinishedCacheHitN, t.UnfinishedCacheOverflowN, t.PrepRefreshUnfinishedMs,
                      t.PrepRefreshPressureMs, t.MeshDirtyTickMs, t.MeshImmediateMs});
                }
                timing_scope.phases = {};
                previous_forward = false;
                previous_stop = bot_terminal_time >= 0.0;
              }
              const glm::ivec3 current_column =
                  UChunkManager::WorldToChunk(glm::ivec3(
                      glm::floor(camera->GetPosition() + glm::vec3(0.5f))));
              if (initial_resident_columns.count(column_key(current_column)) ==
                  0)
              {
                ++outside_initial_resident_samples;
              }
              if (!gallery_pages.empty())
              {
                if (!gallery.asset_gallery_initialized)
                {
                  gallery.Initialize(camera);
                }
                if (gallery.asset_gallery_initialized)
                {
                  const int desired_page =
                      (std::min)(static_cast<int>(gallery_pages.size()) - 1,
                                 (std::max)(0, static_cast<int>(
                                                   ingame_sec /
                                                   gallery_page_seconds)));
                  if (desired_page != gallery.asset_gallery_page)
                  {
                    gallery.InstallPage(desired_page);
                  }
                  world->SetTimeOfDayNormalized(0.32f);
                }
              }
              if (options.DiagnosticRoutePath.empty() && !autopilot_armed &&
                  (options.Fly || options.HoldForward ||
                   options.BreakStandMode || options.YawSweepMode))
              {
                if (options.Fly && !options.BreakStandMode &&
                    !options.YawSweepMode)
                {
                  camera->SetFreeMove(true);
                  camera->SetPlanarFreeMoveForward(options.LevelForward);
                }
                camera->SetOrientation(options.FaceYawDeg,
                                       options.FacePitchDeg);
                const float sea =
                    static_cast<float>(world->GetProceduralSettings().SeaLevel);
                glm::vec3 pos = camera->GetPosition();
                if (options.TeleportToCruiseStart)
                {
                  pos.x = options.CruiseStartChunkX *
                              static_cast<float>(CHUNK_SIZE) +
                          8.0f;
                  pos.z = options.CruiseStartChunkZ *
                              static_cast<float>(CHUNK_SIZE) +
                          8.0f;
                }
                // Diagnostics: CUBA_FLIGHT_FIND_WATER=1 drops the camera a few
                // blocks under the surface of the nearest water body (>=6 deep,
                // open sky above) so underwater/surface-underside captures are
                // reproducible without hand-picked coordinates.
                const bool placed_underwater =
                    !options.StrictNoRelocation &&
                    PlaceFlightWaterProbe(world, pos);
                if (!options.BreakStandMode && !placed_underwater)
                {
                  // Land/ocean cruise eye: set every arm (floor/ceil).
                  const float target_y =
                      ResolveFlightCruiseEyeY(options, *world, pos, sea);
                  if (target_y > 0.0f &&
                      (pos.y != target_y || options.TeleportToCruiseStart))
                  {
                    pos.y = target_y;
                  }
                }
                camera->SetPosition(pos);
                if (auto user = world->GetCurrentUser())
                {
                  user->SetPosition(pos);
                }
                autopilot_armed = true;
                std::cout << "flight-sim: autopilot armed fly="
                          << (options.Fly ? 1 : 0)
                          << " hold_forward=" << (options.HoldForward ? 1 : 0)
                          << " hold_space=" << (options.HoldSpace ? 1 : 0)
                          << " level_forward=" << (options.LevelForward ? 1 : 0)
                          << " break_stand=" << (options.BreakStandMode ? 1 : 0)
                          << " yaw_sweep=" << (options.YawSweepMode ? 1 : 0)
                          << " teleport="
                          << (options.TeleportToCruiseStart ? 1 : 0)
                          << " yaw=" << options.FaceYawDeg
                          << " pitch=" << options.FacePitchDeg
                          << " idle_s=" << options.IdleBeforeFlySec
                          << std::endl;
              }
              if (options.DiagnosticRoutePath.empty() && autopilot_armed)
              {
                if (options.Fly && !options.BreakStandMode &&
                    !options.YawSweepMode)
                {
                  camera->SetFreeMove(true);
                  camera->SetPlanarFreeMoveForward(options.LevelForward);
                }
                const double fly_end =
                    options.IdleBeforeFlySec + (options.FlyStopMode
                                                    ? options.FlyPhaseSec
                                                    : in_game_seconds);
                const double dive_end = fly_end + options.DivePhaseSec;
                const bool in_dive =
                    options.FlyStopMode && options.DivePhaseSec > 0.0 &&
                    ingame_sec >= fly_end && ingame_sec < dive_end;
                if (in_dive && !dive_engaged)
                {
                  dive_engaged = true;
                  window.SetAutopilotKey(KeyCode::Key_Space, false);
                  std::cout
                      << "flight-sim: dive phase pitch=" << options.DivePitchDeg
                      << " at t=" << ingame_sec << "s" << std::endl;
                }
                float yaw = options.FaceYawDeg;
                if (options.YawSweepMode &&
                    ingame_sec >= options.IdleBeforeFlySec)
                {
                  const double sweep_t = ingame_sec - options.IdleBeforeFlySec;
                  const int step = static_cast<int>(
                      sweep_t / (std::max)(0.1, options.YawSweepSec));
                  static const float kYaws[4] = {0.f, 90.f, 180.f, 270.f};
                  yaw = kYaws[step & 3];
                }
                const double reverse_at_sec =
                    options.IdleBeforeFlySec + options.ReverseCourseAfterSec;
                const bool reverse_course_requested =
                    options.ReverseCourseAfterSec > 0.0 &&
                    ingame_sec >= reverse_at_sec;
                const bool intentional_course_turn =
                    reverse_course_requested && !reverse_course_engaged;
                if (reverse_course_requested)
                {
                  yaw = std::remainder(yaw + 180.0f, 360.0f);
                  if (yaw < 0.0f)
                  {
                    yaw += 360.0f;
                  }
                  reverse_course_engaged = true;
                  if (!reverse_course_logged)
                  {
                    reverse_course_logged = true;
                    std::cout << "flight-sim: reversed course yaw=" << yaw
                              << " at t=" << ingame_sec << "s" << std::endl;
                  }
                  if (intentional_course_turn &&
                      avoidance_phase != AvoidancePhase::None)
                  {
                    avoidance_phase = AvoidancePhase::None;
                    window.SetAutopilotKey(KeyCode::Key_A, false);
                    window.SetAutopilotKey(KeyCode::Key_D, false);
                  }
                }
                float pitch =
                    in_dive ? options.DivePitchDeg : options.FacePitchDeg;
                if (options.BreakStandMode)
                {
                  if (const char *eye_spec =
                          std::getenv("CUBA_FLIGHT_BREAK_EYE"))
                  {
                    float eye_x = 0.0f;
                    float eye_y = 0.0f;
                    float eye_z = 0.0f;
                    std::istringstream eye_stream(eye_spec);
                    if (eye_stream >> eye_x >> eye_y >> eye_z >> yaw >> pitch)
                    {
                      camera->SetOrientation(yaw, pitch);
                    }
                  }
                }
                if (autopilot_flying && !fly_stop_released &&
                    !intentional_course_turn &&
                    camera->GetLastMoveAttemptSubsteps() > 0)
                {
                  const float yaw_delta =
                      std::abs(std::remainder(camera->GetYaw() - yaw, 360.0f));
                  const float pitch_delta =
                      std::abs(camera->GetPitch() - pitch);
                  max_heading_yaw_delta_deg =
                      (std::max)(max_heading_yaw_delta_deg, yaw_delta);
                  max_heading_pitch_delta_deg =
                      (std::max)(max_heading_pitch_delta_deg, pitch_delta);
                  constexpr float kHeadingOverrideEpsilonDeg = 0.25f;
                  if (yaw_delta > kHeadingOverrideEpsilonDeg ||
                      pitch_delta > kHeadingOverrideEpsilonDeg)
                  {
                    ++heading_deviation_during_move_samples;
                  }
                }
                camera->SetOrientation(yaw, pitch);
                if (options.AvoidObstacles && options.Fly &&
                    options.HoldForward && autopilot_flying &&
                    !fly_stop_released && !in_dive && !options.BreakStandMode &&
                    !options.YawSweepMode)
                {
                  const glm::vec3 position = camera->GetPosition();
                  const PlayerCapsule capsule = camera->GetPlayerCapsule();
                  const int move_attempt_substeps =
                      camera->GetLastMoveAttemptSubsteps();
                  const int move_blocked_substeps =
                      camera->GetLastMoveBlockedSubsteps();
                  const int flight_ground_contacts =
                      camera->GetLastFlightGroundContacts();
                  constexpr float kDegreesToRadians = 0.01745329251994329577f;
                  const float yaw_rad = yaw * kDegreesToRadians;
                  const glm::vec3 forward(std::cos(yaw_rad), 0.0f,
                                          std::sin(yaw_rad));
                  const glm::vec3 right(-std::sin(yaw_rad), 0.0f,
                                        std::cos(yaw_rad));

                  // The world may publish collision data after a bypass was
                  // planned. If the camera becomes fully blocked while
                  // following a waypoint, discard that stale plan and run
                  // the normal bounded side/clearance search from the current
                  // position. Cool down briefly to avoid processing the same
                  // movement result twice (the harness predicate runs both
                  // before and after rendering).
                  const bool bypass_fully_blocked =
                      move_attempt_substeps > 0 &&
                      move_blocked_substeps >= move_attempt_substeps;
                  const bool bypass_landed = flight_ground_contacts > 0;
                  if (avoidance_phase != AvoidancePhase::None &&
                      (bypass_fully_blocked || move_blocked_substeps > 0 ||
                       bypass_landed) &&
                      now >= next_detour_replan)
                  {
                    ++avoidance_detour_replans;
                    std::cout << "flight-sim: obstacle bypass blocked; "
                                 "replanning from current position at t="
                              << ingame_sec
                              << "s blocked=" << move_blocked_substeps << "/"
                              << move_attempt_substeps
                              << " ground_contacts=" << flight_ground_contacts
                              << std::endl;
                    avoidance_phase = AvoidancePhase::None;
                    avoidance_hazard_hold = true;
                    preferred_avoidance_side = -avoidance_side;
                    next_avoidance_probe = now;
                    next_detour_replan = now + std::chrono::milliseconds(250);
                    window.SetAutopilotKey(KeyCode::Key_A, false);
                    window.SetAutopilotKey(KeyCode::Key_D, false);
                  }

                  if (avoidance_phase != AvoidancePhase::None)
                  {
                    constexpr float kWaypointTolerance = 0.75f;
                    // Fixed movement steps can skip a small waypoint radius;
                    // detect crossing the lateral target plane as arrival.
                    if (avoidance_phase == AvoidancePhase::MoveAside &&
                        (std::abs(glm::dot(avoidance_side_target - position,
                                           right)) <= kWaypointTolerance ||
                         glm::dot(avoidance_side_target - position, right) *
                                 static_cast<float>(avoidance_side) <=
                             0.0f))
                    {
                      avoidance_phase = AvoidancePhase::PassObstacle;
                      std::cout << "flight-sim: obstacle bypass passing at t="
                                << ingame_sec << "s" << std::endl;
                    }
                    if (avoidance_phase == AvoidancePhase::PassObstacle)
                    {
                      const float remaining_forward =
                          glm::dot(avoidance_pass_target - position, forward);
                      if (remaining_forward <= kWaypointTolerance)
                      {
                        avoidance_phase = AvoidancePhase::ReturnToRoute;
                        std::cout
                            << "flight-sim: obstacle bypass rejoining at t="
                            << ingame_sec << "s" << std::endl;
                      }
                    }
                    if (avoidance_phase == AvoidancePhase::ReturnToRoute &&
                        (std::abs(glm::dot(avoidance_return_target - position,
                                           right)) <= kWaypointTolerance ||
                         glm::dot(avoidance_return_target - position, right) *
                                 static_cast<float>(-avoidance_side) <=
                             0.0f))
                    {
                      avoidance_phase = AvoidancePhase::None;
                      ++avoidance_detours_completed;
                      preferred_avoidance_side = -avoidance_side;
                      std::cout << "flight-sim: obstacle bypass complete at t="
                                << ingame_sec
                                << "s completed=" << avoidance_detours_completed
                                << std::endl;
                    }
                  }

                  if (avoidance_phase == AvoidancePhase::None &&
                      now >= next_avoidance_probe)
                  {
                    // Check far enough ahead to make a lateral lane change at
                    // the established flight speed, including tree support
                    // that would otherwise make the camera land and stop.
                    float hazard_distance = 0.0f;
                    for (float distance = 0.75f; distance <= 18.0f;
                         distance += 0.75f)
                    {
                      if (is_flight_hazard(position + forward * distance,
                                           capsule))
                      {
                        hazard_distance = distance;
                        break;
                      }
                    }

                    // The predictive sweep can miss a contact when collision
                    // geometry becomes available between probes. Treat actual
                    // blocked movement or flight-ground contact as an
                    // immediate hazard and run the same bounded bypass search.
                    if (hazard_distance <= 0.0f &&
                        (camera->GetLastMoveBlockedSubsteps() > 0 ||
                         camera->GetLastFlightGroundContacts() > 0))
                    {
                      hazard_distance = 0.75f;
                    }

                    if (hazard_distance > 0.0f)
                    {
                      ++avoidance_attempts;
                      AvoidanceEvent event;
                      event.at_sec = ingame_sec;
                      event.hazard_distance = hazard_distance;
                      bool found_plan = false;
                      float best_cost = std::numeric_limits<float>::max();
                      const float offsets[] = {3.0f,  5.0f,  7.0f,  9.0f, 12.0f,
                                               16.0f, 24.0f, 32.0f, 40.0f};
                      const float clearances[] = {5.0f,  9.0f,  13.0f, 18.0f,
                                                  24.0f, 32.0f, 48.0f};
                      const int offset_count =
                          avoidance_plan_failures > 2
                              ? 9
                              : (avoidance_plan_failures > 0 ? 6 : 4);
                      const int clearance_count =
                          avoidance_plan_failures > 2
                              ? 7
                              : (avoidance_plan_failures > 0 ? 5 : 3);
                      const int sides[] = {preferred_avoidance_side,
                                           -preferred_avoidance_side};
                      for (const int side : sides)
                      {
                        for (int offset_index = 0; offset_index < offset_count;
                             ++offset_index)
                        {
                          const float offset = offsets[offset_index];
                          for (int clearance_index = 0;
                               clearance_index < clearance_count;
                               ++clearance_index)
                          {
                            const float clearance = clearances[clearance_index];
                            const float pass_distance =
                                hazard_distance + clearance;
                            const glm::vec3 side_target =
                                position +
                                right * (static_cast<float>(side) * offset);
                            const glm::vec3 pass_target =
                                side_target + forward * pass_distance;
                            const glm::vec3 return_target =
                                position + forward * pass_distance;
                            const float cost = 2.0f * offset + pass_distance;
                            if (cost >= best_cost ||
                                !segment_is_clear(position, side_target,
                                                  capsule) ||
                                !segment_is_clear(side_target, pass_target,
                                                  capsule) ||
                                !segment_is_clear(pass_target, return_target,
                                                  capsule))
                            {
                              continue;
                            }
                            best_cost = cost;
                            found_plan = true;
                            avoidance_side = side;
                            avoidance_side_target = side_target;
                            avoidance_pass_target = pass_target;
                            avoidance_return_target = return_target;
                            event.side_offset = offset;
                            event.pass_distance = pass_distance;
                          }
                        }
                      }
                      event.planned = found_plan;
                      if (found_plan)
                      {
                        event.side = avoidance_side;
                        avoidance_phase = AvoidancePhase::MoveAside;
                        ++avoidance_detours_started;
                        avoidance_total_lateral_blocks +=
                            2.0f * event.side_offset;
                        next_avoidance_probe = now;
                        next_detour_replan =
                            now + std::chrono::milliseconds(250);
                        avoidance_hazard_hold = false;
                        std::cout
                            << "flight-sim: obstacle bypass planned at t="
                            << ingame_sec
                            << "s hazard=" << event.hazard_distance
                            << " side=" << (event.side < 0 ? "left" : "right")
                            << " offset=" << event.side_offset
                            << " pass=" << event.pass_distance
                            << " attempt=" << avoidance_attempts << std::endl;
                      }
                      else
                      {
                        ++avoidance_plan_failures;
                        avoidance_hazard_hold = true;
                        preferred_avoidance_side = -preferred_avoidance_side;
                        next_avoidance_probe =
                            now + std::chrono::milliseconds(250);
                        std::cout
                            << "flight-sim: no clear obstacle bypass at t="
                            << ingame_sec
                            << "s hazard=" << event.hazard_distance
                            << " attempt=" << avoidance_attempts << std::endl;
                      }
                      avoidance_events.push_back(event);
                    }
                    else
                    {
                      // The route has become clear (or the previous collision
                      // contact was transient); let the autopilot resume.
                      avoidance_hazard_hold = false;
                      next_avoidance_probe =
                          now + std::chrono::milliseconds(250);
                    }
                  }

                  if (autopilot_flying && !fly_stop_released)
                  {
                    const bool side_step =
                        avoidance_phase == AvoidancePhase::MoveAside ||
                        avoidance_phase == AvoidancePhase::ReturnToRoute;
                    const glm::vec3 &side_target =
                        avoidance_phase == AvoidancePhase::MoveAside
                            ? avoidance_side_target
                            : avoidance_return_target;
                    // Recompute steering from actual cross-track error so an
                    // overshoot reverses the side key instead of drifting on.
                    const float lateral_error =
                        glm::dot(side_target - position, right);
                    const bool move_right = lateral_error > 0.0f;
                    window.SetAutopilotKey(
                        KeyCode::Key_W, !side_step && !avoidance_hazard_hold);
                    window.SetAutopilotKey(KeyCode::Key_A,
                                           side_step && !move_right);
                    window.SetAutopilotKey(KeyCode::Key_D,
                                           side_step && move_right);
                  }
                }
                if (options.StopAfterBlockedSec > 0.0 && options.HoldForward &&
                    !options.BreakStandMode && !options.YawSweepMode &&
                    autopilot_flying && !fly_stop_released &&
                    ingame_sec >= options.IdleBeforeFlySec)
                {
                  const bool blocked_or_landed =
                      camera->GetLastMoveBlockedSubsteps() > 0 ||
                      camera->GetLastFlightGroundContacts() > 0;
                  if (blocked_or_landed)
                  {
                    if (blocked_move_started_ingame_sec < 0.0)
                    {
                      blocked_move_started_ingame_sec = ingame_sec;
                    }
                    collision_stop_elapsed_sec =
                        (std::max)(0.0, ingame_sec -
                                            blocked_move_started_ingame_sec);
                    if (collision_stop_elapsed_sec >=
                        options.StopAfterBlockedSec)
                    {
                      collision_stop_triggered = true;
                      std::cout << "flight-sim: sustained collision stop after "
                                << collision_stop_elapsed_sec
                                << "s at t=" << ingame_sec << "s" << std::endl;
                      return true;
                    }
                  }
                  else
                  {
                    blocked_move_started_ingame_sec = -1.0;
                    collision_stop_elapsed_sec = 0.0;
                  }
                }
                // Keep cruise altitude (manual holds Space / levels pitch).
                // Set every frame (not lift-only) so rising canopy does not
                // ratchet Y into altitude-blind void_near collapse.
                // Dive: do NOT clamp Y — allow underwater stop (SoT 210431).
                if (!options.BreakStandMode && !options.YawSweepMode &&
                    !in_dive &&
                    (options.HoldSpace || options.MinAltitudeAboveSea > 0.0f ||
                     options.CruiseEyeY > 0.0f))
                {
                  const float sea = static_cast<float>(
                      world->GetProceduralSettings().SeaLevel);
                  glm::vec3 pos = camera->GetPosition();
                  const float target_y =
                      ResolveFlightCruiseEyeY(options, *world, pos, sea);
                  if (target_y > 0.0f && pos.y != target_y)
                  {
                    pos.y = target_y;
                    camera->SetPosition(pos);
                    if (auto user = world->GetCurrentUser())
                    {
                      user->SetPosition(pos);
                    }
                  }
                }
                if (options.BreakStandMode &&
                    ingame_sec >= options.IdleBeforeFlySec)
                {
                  if (ingame_sec - last_break_request_sec >=
                      options.BreakIntervalSec)
                  {
                    last_break_request_sec = ingame_sec;
                    // Optional boundary-face witness: "x y z yaw pitch" places
                    // the eye only for this synthetic break request. The normal
                    // break-stand camera and all non-diagnostic runs are
                    // intact.
                    if (const char *eye_spec =
                            std::getenv("CUBA_FLIGHT_BREAK_EYE"))
                    {
                      float x = 0.0f;
                      float y = 0.0f;
                      float z = 0.0f;
                      float yaw = options.FaceYawDeg;
                      float pitch = options.FacePitchDeg;
                      std::istringstream eye_stream(eye_spec);
                      if (eye_stream >> x >> y >> z >> yaw >> pitch)
                      {
                        camera->SetOrientation(yaw, pitch);
                        if (auto user = world->GetCurrentUser())
                        {
                          user->SetPosition(glm::vec3(x, y, z));
                        }
                        camera->SetPosition(glm::vec3(x, y, z));
                      }
                    }
                    world->RequestFlightSimBreak();
                    ++break_requests;
                    if (break_requests == 1 || (break_requests % 5) == 0)
                    {
                      std::cout << "flight-sim: break-stand request #"
                                << break_requests << " at t=" << ingame_sec
                                << "s" << std::endl;
                    }
                  }
                }
                else if (options.HoldForward &&
                         ingame_sec >= options.IdleBeforeFlySec)
                {
                  // Stop begins after dive (or after fly when DivePhaseSec=0).
                  const double move_end =
                      options.FlyStopMode ? dive_end : in_game_seconds;
                  if (options.FlyStopMode && ingame_sec >= move_end)
                  {
                    if (!fly_stop_released)
                    {
                      fly_stop_released = true;
                      avoidance_phase = AvoidancePhase::None;
                      window.SetAutopilotKey(KeyCode::Key_W, false);
                      window.SetAutopilotKey(KeyCode::Key_A, false);
                      window.SetAutopilotKey(KeyCode::Key_D, false);
                      if (options.Sprint)
                      {
                        window.SetAutopilotKey(KeyCode::Key_Ctrl, false);
                      }
                      if (options.HoldSpace)
                      {
                        window.SetAutopilotKey(KeyCode::Key_Space, false);
                      }
                      std::cout << "flight-sim: fly-stop released W at t="
                                << ingame_sec << "s" << std::endl;
                    }
                  }
                  else if (!autopilot_flying)
                  {
                    autopilot_flying = true;
                    window.SetAutopilotKey(KeyCode::Key_W, true);
                    if (options.Sprint)
                    {
                      window.SetAutopilotKey(KeyCode::Key_Ctrl, true);
                    }
                    if (options.HoldSpace)
                    {
                      window.SetAutopilotKey(KeyCode::Key_Space, true);
                    }
                    std::cout << "flight-sim: hold-forward engaged at t="
                              << ingame_sec << "s" << std::endl;
                  }
                }
              }
              if (!options.DiagnosticRoutePath.empty() &&
                  ingame_sec >= options.IdleBeforeFlySec)
              {
                const PlayerCapsule capsule = PlayerCapsule::Standing();
                auto probe = FlightSegmentProbe(world, diagnostic_walking);
                const bool feet_anchored = camera->HasAnchoredFeet();
                const DiagnosticFlightObservation observation{
                    camera->GetPosition(),
                    camera->GetYaw(),
                    camera->GetPitch(),
                    ingame_sec,
                    world->HasGroundSupport(camera->GetPosition(), capsule),
                    camera->IsOnGround() && feet_anchored,
                    window.IsDiagnosticCaptureReady()};
                const auto action = bot_replay
                    ? bot_replay->Tick(diagnostic_bot, observation, probe)
                    : diagnostic_bot.Tick(observation, probe);
                // SetMode(Walking) resets vertical velocity. Repeating it on
                // every takeoff tick would cancel the normal jump impulse.
                if (camera->GetFreeMove() != action.flying)
                {
                  camera->SetFreeMove(action.flying);
                }
                camera->SetPlanarFreeMoveForward(true);
                camera->SetOrientation(action.yaw, action.pitch);
                if (DiagnosticSteadyViewsActive && action.atViewpoint &&
                    camera->GetPosition() != action.viewpoint)
                {
                  camera->SetPosition(action.viewpoint,
                                      PositionAssignmentAudit::Origin::InspectionViewpoint);
                }
                window.ClearAutopilotKeys();
                window.SetAutopilotKey(KeyCode::Key_W, action.forward);
                window.SetAutopilotKey(KeyCode::Key_Space, action.up);
                window.SetAutopilotKey(KeyCode::Key_Shift, action.down);
                window.SetAutopilotKey(KeyCode::Key_Ctrl,
                                       options.Sprint && action.forward);
                if (action.capture)
                {
                  window.RequestDiagnosticCapture(action.captureId);
                }
                autopilot_armed = true;
                previous_forward = action.forward;
                autopilot_flying = action.forward || action.up || action.down;
                const auto state = diagnostic_bot.State();
                if (action.capture || state != bot_last_trace_state ||
                    ingame_sec - bot_last_trace_time >= 0.5)
                {
                  const glm::vec3 pos = camera->GetPosition();
                  const auto fluid_column = world->FindFluidColumnSurface(pos);
                  bot_trace
                      << "{\"schema\":\"diagnostic-bot-trace.v1\",\"time\":"
                      << ingame_sec << ",\"steady_tick_ms\":"
                      << std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now()
                                 .time_since_epoch())
                             .count()
                      << ",\"position\":[" << pos.x << ',' << pos.y << ','
                      << pos.z << "],\"state\":\"" << diagnostic_bot.StateName()
                      << "\",\"waypoints_visited\":"
                      << diagnostic_bot.VisitedWaypoints()
                      << ",\"forward\":" << action.forward
                      << ",\"up\":" << action.up << ",\"down\":" << action.down
                      << ",\"flying\":" << camera->GetFreeMove()
                      << ",\"mount_support_id\":"
                      << camera->GetLocomotionController().GetMountSupportId()
                      << ",\"external_position_assignments\":"
                      << camera->GetExternalPositionAssignmentCount()
                      << ",\"rider_carry_position_assignments\":"
                      << camera->GetRiderCarryPositionAssignmentCount()
                      << ",\"grounded\":"
                      << (observation.grounded ? "true" : "false")
                      << ",\"feet_anchored\":"
                      << (feet_anchored ? "true" : "false")
                      << ",\"walking_ready\":"
                      << (observation.walkingReady ? "true" : "false")
                      << ",\"yaw\":" << camera->GetYaw()
                      << ",\"pitch\":" << camera->GetPitch()
                      << ",\"eye_in_fluid\":"
                      << (ContainsFluidAtHeight(fluid_column, pos.y) ? "true"
                                                                     : "false")
                      << ",\"eye_fluid_id\":" << fluid_column.fluidId
                      << ",\"eye_column_valid\":" << (fluid_column.valid ? "true" : "false")
                      << ",\"eye_surface_y\":" << fluid_column.surfaceY
                      << ",\"eye_surface_block_y\":" << fluid_column.surfaceBlockY
                      << ",\"eye_bottom_block_y\":" << fluid_column.bottomBlockY
                      << ",\"water_block_id\":" << world->GetBlockRegistry().GetIdByTypeName("water");
                  if (std::getenv("CUBA_FLIGHT_AIR_POCKET_PROBE"))
                  {
                    bot_trace << ",\"air_pocket_above_in_fluid\":"
                        << (world->IsCameraInsideFluid(pos + glm::vec3(0, 5, 0)) ? "true" : "false")
                        << ",\"air_pocket_side_in_fluid\":"
                        << (world->IsCameraInsideFluid(pos + glm::vec3(4, 0, 0)) ? "true" : "false");
                  }
                  bot_trace << ",\"capture_ready\":" << observation.captureReady
                      << ",\"capture_request\":" << action.capture
                      << ",\"capture_id\":" << action.captureId
                      << ",\"plan_expansions\":"
                      << diagnostic_bot.PlanExpansions() << ",\"reason\":\""
                      << diagnostic_bot.FailureReason() << "\"}\n";
                  bot_trace.flush();
                  bot_last_trace_state = state;
                  bot_last_trace_time = ingame_sec;
                }
                if (bot_terminal_time < 0.0 &&
                    (state == DiagnosticFlightState::Complete ||
                     state == DiagnosticFlightState::Blocked))
                  bot_terminal_time = ingame_sec;
              }
              native_qa::TickHumanMotionQa(*world, *camera, window, ingame_sec);
              if (!start_focus_captured && ingame_sec >= 2.0)
              {
                const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(
                    world->GetPreferredLoadFocusBlock());
                start_focus_cx = focus_chunk.x;
                start_focus_cz = focus_chunk.z;
                start_focus_captured = true;
                TraceChunkResidencyRuntimeOwner(
                    &world->GetBlockWorld().GetChunkManager(), focus_chunk);
                trace_residency_snapshot("runtime_initial");
                if (route_line_tracking_enabled)
                {
                  route_line_origin = camera->GetPosition();
                  route_line_origin_captured = true;
                }
              }
              if (!world_actions.empty() &&
                  DiagnosticWorldActionMayStart(
                      start_focus_captured, world_actions_started,
                      diagnostic_bot.VisitedWaypoints(),
                      world_actions_after_waypoints))
                observe_world_actions(true, camera->GetPosition());
              if (route_line_tracking_enabled && route_line_origin_captured)
              {
                constexpr float kDegreesToRadians = 0.01745329251994329577f;
                const float route_yaw_rad =
                    options.FaceYawDeg * kDegreesToRadians;
                const glm::vec3 route_right(-std::sin(route_yaw_rad), 0.0f,
                                            std::cos(route_yaw_rad));
                const glm::vec3 route_delta =
                    camera->GetPosition() - route_line_origin;
                end_route_lateral_deviation_blocks =
                    std::abs(glm::dot(route_delta, route_right));
                max_route_lateral_deviation_blocks =
                    (std::max)(max_route_lateral_deviation_blocks,
                               end_route_lateral_deviation_blocks);
              }
            }
            const bool finished = ingame_sec >= in_game_seconds ||
                                  (bot_terminal_time >= 0.0 && ingame_frames_seen >= 30 &&
                                   ingame_sec >= bot_terminal_time + options.StopPhaseSec);
            if (sampleVisualPhases && finished)
              WriteCatalogRuntimeDomain(*core, *application, launcherRoots, "flight", "terminal");
            return finished;
          }
          return false;
        });

    FlightCaptureGpuCheckpoint captureCheckpoint;
    {
      const auto *step = std::getenv("CUBA_QHD_OPTICS_CAMERA_STEP");
      const ScopedDiagnosticCameraStep optics_step(
          qhd && !options.DiagnosticRoutePath.empty() && step && step[0] == '1' && !step[1]);
      const auto *steady = std::getenv("CUBA_FLIGHT_STEADY_VIEWS");
      const ScopedDiagnosticSteadyViews steady_views(
          !options.DiagnosticRoutePath.empty() && steady && steady[0] == '1' && !steady[1]);
      window.Run(native_thread_stack_detail::Enabled() ? &captureCheckpoint : nullptr);
    }
    if (record_timing)
    {
      WriteFlightTimingCsv(std::filesystem::path(options.ReportPath).parent_path() / "flight-frames.csv",
                           intervals, ingame_frames_seen);
    }
    if (saveProgress && diagnostic_bot.State() == DiagnosticFlightState::Complete)
      saveProgress->Save(*world);
    if (menuCycles && !menuCycles->Done())
      throw std::runtime_error("incomplete menu cycles");
    if (bot_replay)
      bot_replay->Finish();
    window.ClearAutopilotKeys();

    if (!world_actions.empty())
      observe_world_actions(false, glm::vec3(0.0f));

    // Flush perf + write report BEFORE shutdown joins so hang still leaves
    // artifacts for the harness (flight-sim exit hang is a known risk).
    UFramePerfMonitor::Shutdown();

    const std::string perf_path = UFramePerfMonitor::GetLastSessionPath();
    const std::string world_name = core->GetAppSettings().DefaultWorld;
    int exit_code = !world_actions.empty() &&
                            (!world_actions_started || world_actions_failed)
                        ? 1
                        : 0;
    if (!options.DiagnosticRoutePath.empty() &&
        diagnostic_bot.State() != DiagnosticFlightState::Complete)
    {
      std::cerr << "flight-sim: diagnostic route unfinished state="
                << diagnostic_bot.StateName()
                << " reason=" << diagnostic_bot.FailureReason() << '\n';
      exit_code = 1;
    }
    if (!loading_seen)
    {
      std::cerr << "flight-sim: FAIL loading screen never shown" << std::endl;
      exit_code = 1;
    }
    else if (!ingame_clock_started || ingame_frames_seen < 30)
    {
      std::cerr << "flight-sim: FAIL insufficient in-game frames="
                << ingame_frames_seen << std::endl;
      exit_code = 1;
    }

    const glm::ivec3 end_focus_chunk =
        UChunkManager::WorldToChunk(world->GetPreferredLoadFocusBlock());
    const int end_focus_cx = end_focus_chunk.x;
    const int end_focus_cz = end_focus_chunk.z;
    const int focus_dx = end_focus_cx - start_focus_cx;
    const int focus_dz = end_focus_cz - start_focus_cz;
    const int chunks_traveled =
        start_focus_captured
            ? static_cast<int>(std::max(std::abs(focus_dx), std::abs(focus_dz)))
            : 0;
    // Startup observation is an explicitly empty route. Its movement audit
    // requires a stationary camera; frontier routes retain the travel gate.
    if (options.HoldForward && !options.BreakStandMode &&
        !startup_observation && chunks_traveled < 3)
    {
      std::cerr << "flight-sim: FAIL insufficient travel chunks="
                << chunks_traveled << " start=(" << start_focus_cx << ","
                << start_focus_cz << ") end=(" << end_focus_cx << ","
                << end_focus_cz << ")" << std::endl;
      exit_code = 1;
    }
    if (options.BreakStandMode && break_requests < 1)
    {
      std::cerr << "flight-sim: FAIL break-stand issued 0 break requests"
                << std::endl;
      exit_code = 1;
    }

    if (!options.PerfOutPath.empty() && !perf_path.empty())
    {
      std::error_code ec;
      std::filesystem::create_directories(
          std::filesystem::path(options.PerfOutPath).parent_path(), ec);
      std::filesystem::copy_file(
          perf_path, options.PerfOutPath,
          std::filesystem::copy_options::overwrite_existing, ec);
      if (ec)
      {
        std::cerr << "flight-sim: warn copy perf failed: " << ec.message()
                  << std::endl;
      }
    }

    const std::filesystem::path report_path =
        options.ReportPath.empty()
            ? (GetExecutableDirectory() / "flight_sim_report.json")
            : std::filesystem::path(options.ReportPath);
    if (!world_actions.empty())
    {
      std::filesystem::create_directories(report_path.parent_path());
      std::ofstream actions_report(report_path.parent_path() /
                                   "world-actions.json");
      actions_report
          << nlohmann::json(
                 {{"schema", "engine-world-actions-observation.v1"},
                  {"world", options.WorldName},
                  {"saved_world_label", world->GetWorldName()},
                  {"world_folder",
                   std::filesystem::absolute(world->GetWorldFolderPath())
                       .string()},
                  {"storage_matches_isolated_world",
                   DiagnosticWorldStorageMatches(world->GetWorldFolderPath(),
                                                 isolated_world_folder)},
                  {"api", "UWorld::ReplaceBlockAt"},
                  {"started", world_actions_started},
                  {"failed", world_actions_failed},
                  {"observations", world_action_observations}})
                 .dump(2)
          << '\n';
      if (!actions_report)
        exit_code = 1;
    }
    {
      std::error_code ec;
      std::filesystem::create_directories(report_path.parent_path(), ec);
      std::ofstream report(report_path);
      if (report)
      {

        const char *git_sha = std::getenv("CUBATARIUM_GIT_SHA");
        const std::string git_sha_str =
            (git_sha && git_sha[0] != '\0') ? git_sha : "unknown";
#if defined(NDEBUG)
        const char *build_type = "Release";
#else
        const char *build_type = "Debug";
#endif
        const bool teleport_cruise = options.TeleportToCruiseStart;
        const bool relocation_audit_complete =
            relocation_audit_camera &&
            relocation_audit_camera == world->GetCurrentUserCamera();
        const int64_t diagnostic_relocations =
            relocation_audit_complete
                ? static_cast<int64_t>(
                      relocation_audit_camera
                          ->GetExternalPositionAssignmentCount() -
                      relocation_audit_baseline)
                : -1;
        const int64_t rider_carry_assignments = relocation_audit_complete
            ? static_cast<int64_t>(relocation_audit_camera->GetRiderCarryPositionAssignmentCount() -
                                   rider_carry_audit_baseline)
            : -1;
        // Zero unless a gate flight asked for steady views.
        const int64_t viewpoint_settles = relocation_audit_complete
            ? static_cast<int64_t>(relocation_audit_camera->GetViewpointPositionAssignmentCount())
            : -1;
        const auto run_finished = std::chrono::steady_clock::now();
        const double wall_elapsed_sec =
            std::chrono::duration<double>(run_finished - started).count();
        const double active_elapsed_sec =
            (std::max)(0.0, wall_elapsed_sec - excluded_clock_gap_sec);
        const auto run_started = std::chrono::system_clock::now();
        const auto run_t = std::chrono::system_clock::to_time_t(run_started);
        std::tm run_tm{};
#if defined(_WIN32)
        localtime_s(&run_tm, &run_t);
#else
        localtime_r(&run_t, &run_tm);
#endif
        std::ostringstream run_id;
        run_id << world_name << '_' << std::put_time(&run_tm, "%Y%m%dT%H%M%S");
        if (fast_generation_exit_path && *fast_generation_exit_path)
          fast_generation_flight_run_id = run_id.str();
        std::string perf_jsonl = perf_path;
        for (char &c : perf_jsonl)
        {
          if (c == '\\')
          {
            c = '/';
          }
        }
        const glm::ivec2 report_resolution = window.GetFramebufferSize();
        report << "{\n";
        const auto lighting = ReadRelightTransportTotals();
        report << "  \"relight_snapshots_process_after_loop\": {\"cpu\": "
               << lighting.cpu << ", \"gpu\": " << lighting.gpu
               << ", \"cpu_fallback\": " << lighting.cpu_fallback << "},\n";
        if (native_thread_stack_detail::Enabled())
        {
          WriteFlightProcessDiagnosticsJson(
              report, *world, *core, *geometry_engine, *application, window,
              texture_cube_instance, captureCheckpoint);
        }
        report
            << "  \"exit_code\": " << exit_code << ",\n"
            << "  \"loading_seen\": " << (loading_seen ? "true" : "false")
            << ",\n"
            << "  \"ingame_frames\": " << ingame_frames_seen << ",\n"
            << "  \"ingame_seconds_requested\": " << in_game_seconds << ",\n"
            << "  \"wall_elapsed_sec\": " << wall_elapsed_sec << ",\n"
            << "  \"active_elapsed_sec\": " << active_elapsed_sec << ",\n"
            << "  \"excluded_clock_gap_sec\": " << excluded_clock_gap_sec
            << ",\n"
            << "  \"excluded_clock_gap_count\": " << excluded_clock_gap_count
            << ",\n"
            << "  \"world\": \"" << EscapeFlightReportJson(world_name)
            << "\",\n"
            << "  \"resolution\": [" << report_resolution.x << ", "
            << report_resolution.y << "],\n"
            << "  \"teleport_cruise\": " << (teleport_cruise ? "true" : "false")
            << ",\n"
            << "  \"diagnostic_viewpoint_settles\": " << viewpoint_settles << ",\n"
            << "  \"diagnostic_relocations_after_start\": "
            << diagnostic_relocations << ",\n"
            << "  \"rider_carry_assignments_after_start\": "
            << rider_carry_assignments << ",\n"
            << "  \"initial_resident_column_count\": "
            << initial_resident_columns.size() << ",\n"
            << "  \"outside_initial_resident_samples\": "
            << outside_initial_resident_samples << ",\n"
            << "  \"strict_no_relocation\": "
            << (options.StrictNoRelocation ? "true" : "false") << ",\n"
            << "  \"diagnostic_bot\": {\"enabled\":"
            << (options.DiagnosticRoutePath.empty() ? "false" : "true")
            << ",\"startup_observation\":"
            << (startup_observation ? "true" : "false") << ",\"state\":\""
            << diagnostic_bot.StateName()
            << "\",\"waypoints_visited\":" << diagnostic_bot.VisitedWaypoints()
            << ",\"plan_attempts\":" << diagnostic_bot.PlanAttempts()
            << ",\"plan_expansions\":" << diagnostic_bot.PlanExpansions()
            << ",\"inspection_capture_requested_n\":"
            << diagnostic_bot.InspectionCaptureCount()
            << ",\"inspection_capture_queued_n\":"
            << window.GetDiagnosticCapturesQueued() << ",\"reason\":\""
            << diagnostic_bot.FailureReason() << "\"},\n"
            << "  \"manifest\": {\n"
            << "    \"git_sha\": \"" << EscapeFlightReportJson(git_sha_str)
            << "\",\n"
            << "    \"build_type\": \"" << build_type << "\",\n"
            << "    \"route\": \"flight-sim\",\n"
            << "    \"config_hash\": \"\",\n"
            << "    \"frame_count\": " << ingame_frames_seen << ",\n"
            << "    \"teleport_cruise\": "
            << (teleport_cruise ? "true" : "false") << ",\n"
            << "    \"obstacle_avoidance_enabled\": "
            << (options.AvoidObstacles ? "true" : "false") << ",\n"
            << "    \"run_id\": \"" << EscapeFlightReportJson(run_id.str())
            << "\"\n"
            << "  },\n"
            << "  \"autopilot_armed\": " << (autopilot_armed ? "true" : "false")
            << ",\n"
            << "  \"autopilot_flying\": "
            << (autopilot_flying ? "true" : "false") << ",\n"
            << "  \"face_yaw_deg\": " << options.FaceYawDeg << ",\n"
            << "  \"reverse_course_after_sec\": "
            << options.ReverseCourseAfterSec << ",\n"
            << "  \"reverse_course_engaged\": "
            << (reverse_course_engaged ? "true" : "false") << ",\n"
            << "  \"face_pitch_deg\": " << options.FacePitchDeg << ",\n"
            << "  \"level_forward\": "
            << (options.LevelForward ? "true" : "false") << ",\n"
            << "  \"heading_deviation_during_move_samples\": "
            << heading_deviation_during_move_samples << ",\n"
            << "  \"max_heading_yaw_delta_deg\": " << max_heading_yaw_delta_deg
            << ",\n"
            << "  \"max_heading_pitch_delta_deg\": "
            << max_heading_pitch_delta_deg << ",\n"
            << "  \"stop_after_blocked_sec\": " << options.StopAfterBlockedSec
            << ",\n"
            << "  \"collision_stop_triggered\": "
            << (collision_stop_triggered ? "true" : "false") << ",\n"
            << "  \"collision_stop_elapsed_sec\": "
            << collision_stop_elapsed_sec << ",\n"
            << "  \"obstacle_avoidance\": {\n"
            << "    \"enabled\": "
            << (options.AvoidObstacles ? "true" : "false") << ",\n"
            << "    \"attempts\": " << avoidance_attempts << ",\n"
            << "    \"detours_started\": " << avoidance_detours_started << ",\n"
            << "    \"detours_completed\": " << avoidance_detours_completed
            << ",\n"
            << "    \"detour_replans\": " << avoidance_detour_replans << ",\n"
            << "    \"plan_failures\": " << avoidance_plan_failures << ",\n"
            << "    \"planned_lateral_blocks\": "
            << avoidance_total_lateral_blocks << ",\n"
            << "    \"events\": [\n";
        for (size_t i = 0; i < avoidance_events.size(); ++i)
        {
          const AvoidanceEvent &event = avoidance_events[i];
          report << "      {\"at_sec\": " << event.at_sec
                 << ", \"hazard_distance\": " << event.hazard_distance
                 << ", \"planned\": " << (event.planned ? "true" : "false")
                 << ", \"side\": " << event.side
                 << ", \"side_offset\": " << event.side_offset
                 << ", \"pass_distance\": " << event.pass_distance << "}"
                 << (i + 1 < avoidance_events.size() ? "," : "") << "\n";
        }
        report << "    ]\n"
               << "  },\n"
               << "  \"idle_before_fly_sec\": " << options.IdleBeforeFlySec
               << ",\n"
               << "  \"start_focus\": [" << start_focus_cx << ", "
               << start_focus_cz << "],\n"
               << "  \"end_focus\": [" << end_focus_cx << ", " << end_focus_cz
               << "],\n"
               << "  \"chunks_traveled_cheb\": " << chunks_traveled << ",\n"
               << "  \"route_line_tracking\": {\n"
               << "    \"enabled\": "
               << (route_line_tracking_enabled ? "true" : "false") << ",\n"
               << "    \"max_lateral_deviation_blocks\": "
               << max_route_lateral_deviation_blocks << ",\n"
               << "    \"end_lateral_deviation_blocks\": "
               << end_route_lateral_deviation_blocks << "\n"
               << "  },\n"
               << "  \"perf_jsonl\": \"" << EscapeFlightReportJson(perf_jsonl)
               << "\",\n"
               << "  \"analyze\": \"run tools/flight_sim_analyze.py on perf\"\n"
               << "}\n";
      }
    }

    trace_residency_snapshot("runtime_final");
    UMovementDiagnosticsRecorder::SaveToFile(
        *world,
        (report_path.parent_path() / "movement_diagnostics.json").string());
    std::cout << "flight-sim: report written path=" << report_path.string()
              << " — shutting down (" << (normalShutdown ? "normal" : "fast") << ')' << std::endl;
    if (!normalShutdown)
    {
      if (fast_generation_exit_path && *fast_generation_exit_path)
        fast_generation_exit = ArmFastGenerationExitProbe(fast_generation_exit_path, world,
            world_name, fast_generation_flight_run_id, ingame_frames_seen, exit_code);
      world->PrepareForShutdownFast(ObserveFastGenerationExit(fast_generation_exit.get()));
      if (native_thread_stack_detail::Enabled())
      {
        const auto checkpoint = ReadWindowsMemoryCheckpoint();
        std::ofstream memoryReport(report_path.parent_path() / "flight-memory-after-shutdown-request.json");
        memoryReport << nlohmann::json{{"phase", "after_fast_world_shutdown_request"},
            {"checkpoint", DescribeWindowsMemoryCheckpoint(checkpoint)},
            {"windows_gpu_memory", DescribeWindowsGpuMemory(checkpoint.driver)}}.dump(2) << '\n';
        if (!memoryReport)
          CubatariumLogError("FlightSim", "could not write the process memory checkpoint after the world shutdown request");
      }
    }
    // Persist diagnostics before shutdown joins or a fast process exit.
    FinishSampleProfiler();
    UMeshAuditDiagnostics::FinishFlickerTrace();
    FlushChunkResidencyTrace();
    CubatariumFlushLogs();

    if (fast_generation_exit)
      exit_code = RecordFastGenerationExit(*fast_generation_exit, exit_code);

    std::cout << "flight-sim: done exit=" << exit_code
              << " world=" << world_name << " frames=" << ingame_frames_seen
              << " perf=" << perf_path << " report=" << report_path.string()
              << std::endl;
    std::cout.flush();
    std::cerr.flush();
    if (!normalShutdown)
      std::_Exit(exit_code);
    shutdownReportPath = report_path.parent_path() / "desktop-normal-shutdown.json";
    result = exit_code;
  }
  catch (const std::exception &e)
  {
    if (fast_generation_exit)
      RecordFastGenerationExitFailure(*fast_generation_exit, e.what());
    CubatariumLogError("FlightSim", std::string("exception: ") + e.what());
    CubatariumFlushLogs();
    std::cerr << "flight-sim: exception: " << e.what() << std::endl;
    std::_Exit(1);
  }

  // The flight scope has released its owning references. The window now
  // performs the same teardown used when the desktop application closes.
  try
  {
    auto &checkpoint = *shutdownCheckpoint;
    window.Shutdown(checkpoint);
    std::ofstream report(shutdownReportPath);
    report << DescribeDesktopShutdown(checkpoint).dump(2) << '\n';
    report.close();
    if (!report || !checkpoint.Retired())
      return 1;
    return result;
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("FlightSim", std::string("normal shutdown observation: ") + e.what());
    return 1;
  }
}
} // namespace cutum
