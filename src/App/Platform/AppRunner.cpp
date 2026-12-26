#include "App/Diagnostics/AutoloadResult.h"
#include "App/Diagnostics/DiagnosticCameraStep.h"
#include "Render/Camera/CameraLookSettings.h"
#include "App/Platform/AppRunner.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "App/CatalogApplyEntry.h"
#include "Gui/Core/GuiContext.h"
#include "App/Diagnostics/DiagnosticFlightController.h"
#include "App/Diagnostics/DiagnosticFlightReplay.h"
#include "App/Diagnostics/DiagnosticWorldActions.h"
#include "App/Platform/CreatureQaCapture.h"
#include "App/Platform/FlightSimHarness.h"
#include "App/Platform/FlightMountSupportProbe.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/FlightCaptureStorageReport.h"
#include "App/Platform/SampleProfiler.h"
#include "Core/StallTimer.h"
#include "Core/UiPump.h"
#include "Core/Memory/StlSourceStorage.h"
#include <charconv>
#include <string_view>
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Game/CreatureVisualQaSpawner.h"
#include "Game/ModePolicy.h"
#include "Render/Camera/CameraBasisLogic.h"
#include "Render/GlIncludes.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Chunks/KnownAirTerrainSlice.h"
#include "World/Diagnostics/MeshAuditDiagnostics.h"
#include <fstream>
#include <string_view>
#include <unordered_set>
#if !defined(__ANDROID__)
#include "App/Platform/HumanMotionQa.h"
#endif
#include "App/Platform/CreatureQaWorldUserProbe.h"
#include "App/Platform/SaveErrorUiProbe.h"
#include "App/Platform/TerrainSaveFailureProbe.h"
#include "App/Platform/ColumnRecordWritersProbe.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "Gui/Preview/ItemLabSceneRenderer.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "WorldGen/Core/CatalogResourceProjection.h"
#include "WorldGen/Core/CatalogMemberProjection.h"
#include "WorldGen/Core/CatalogRootSources.h"
#include "WorldGen/Core/CatalogWorkerSources.h"
#include "WorldGen/Core/WorldGenPublicationHistory.h"
#include "World/Lighting/LightFieldOwnerSource.h"
#include "App/Platform/WindowsMemoryCheckpoint.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Render/Gl/PersistentComputeStorage.h"
#include "Render/Engine/RenderImageStorageReport.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Game/CreatureVisualQaPlacement.h"

#include "App/Application.h"
#include "App/Core.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Diagnostics/MovementDiagnosticsRecorder.h"
#include "World/Objects/ObjectLibrary.h"
#if !defined(__ANDROID__)
#include "App/Platform/DesktopShutdownCheckpoint.h"
#include "App/Platform/StreamingSchedulerReinitProbe.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "App/Platform/FlightMenuCycles.h"
#include "App/Platform/FlightSaveProgress.h"
#include "App/Platform/InputManager.h"
#endif
#include "App/Platform/IUPlatformPaths.h"
#include "App/Platform/IUPlatformWindow.h"
#include "App/Platform/Log.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/AppState.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "World/Math/GridMath.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Influence/InfluenceEvent.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiMetrics.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include <locale>
#include "World/Diagnostics/FramePerfMonitor.h"
#include "World/Math/BlockTypes.h"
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
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace cutum
{
static bool LauncherRowsCurrent(const CatalogLauncherRootsView &launcher,const CatalogApplyEntry &entry,
                                uint64_t *coverage=nullptr)
{
  const auto *world=launcher.world.get();
  if (!world || !entry.external.Matches(entry.live,entry.domain.escaped_root_slots,
                                        WorldGenPublicationHistory::Capacity)) return false;
  const auto workers=CatalogWorkerSources::Read(std::array<const UWorld *,1>{world});
  if (!workers || !entry.RowsMatch(*workers,coverage)) return false;
  const auto &d=entry.domain;
  LightFieldOwnerSource light;
  const auto credits=UPipelineAdmission::Get().ReadReservations();
  return light.Add(world->GetBlockWorld().GetChunkManager()) && d.installed_fields==light.fields &&
      d.no_surface_proofs==SectionNoSurfaceProof::Owners().slots &&
      d.capture_snapshots==CatalogMeshSources::Captures && d.awaiting_results==CatalogMeshSources::Awaiting &&
      d.pending_gpu==credits.gpu_pending_limit/CatalogMeshSources::PacketMinimum &&
      credits.work_slot_limit==d.shared_work_slots && credits.work_slots<=credits.work_slot_limit &&
      credits.snapshot_bytes<=credits.snapshot_limit && credits.result_bytes<=credits.result_limit &&
      credits.gpu_pending_bytes<=credits.gpu_pending_limit;
}

static bool ReadLauncherCallbacks(const CatalogLauncherRootsView &launcher,
                                  const ExecutingApplicationAction::PackSources &expected,
                                  CatalogCallbackOwners &out)
{
  if (!launcher.core || !*launcher.core || !launcher.world || !launcher.geometry ||
      !launcher.application || !*launcher.application) return false;
  const auto &app=**launcher.application;
  const auto &world=*launcher.world;
  const auto *geometry=launcher.geometry->GetWorldForStorage()==&world ? launcher.geometry.get() : nullptr;
  AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
  const auto members=world.InspectStoredMemberCallbacks(geometry,&app,phase,true);
  const auto operations=app.InspectOperationStorage(phase,true);
  const auto active=ExecutingApplicationAction::Join(app,phase,operations,members);
  const auto packs=ExecutingApplicationAction::Packs(app,operations);
  if (!active || !packs || !(*packs==expected)) return false;
  const auto ui=app.InspectWidgetCallbacks(phase);
  if (!ui.supported) return false;
  const auto owned=world.InspectOwnedGeneratorsAndCallbacks(launcher.core->get(),&app,true);
  return out.Capture(members,owned,ui,*active,&app.GetGui(),app.GetGui().GetScreen()) &&
      phase.IsOpen() && packs->Covered(out.total);
}

static bool LauncherResourcesCurrent(const void *source,const CatalogApplyEntry &entry)
{
  const auto &launcher=*static_cast<const CatalogLauncherRootsView *>(source);
  if (!launcher.world || !launcher.application || !*launcher.application ||
      (*launcher.application)->StartupSucceeded()!=(entry.source==CatalogApplyEntry::Source::Members))
    return false;
  const auto proofs=SectionNoSurfaceProof::Owners();
  CatalogCallbackOwners now;
  if (!entry.worldHistory.Same(CatalogWorldHistory::Read(*launcher.world)) ||
      !ReadLauncherCallbacks(launcher,entry.actionPacks,now) ||
      !entry.callbackOwners.Same(now) || entry.callbacks!=now.total ||
      !LauncherRowsCurrent(launcher,entry)) return false;
  const auto &p=entry.publications;
  const auto maps=launcher.world->GetBlockRegistry().ReadMapSource();
  const auto &wrappers=entry.wrappers;
  if (!wrappers.Total(entry.domain.resource_roots) || wrappers.identity!=maps.identity ||
      wrappers.revision!=maps.revision || wrappers.registry!=maps.UniqueBytes() ||
      bool(wrappers.independentBase)==p.sharedBase) return false;
  const auto library=ReadPrefabLibraryInputFamily(launcher.objects);
  const auto cpu=ReadCpuTextureInputFamily(launcher.bases);
  const auto gpu=ReadGpuPublicationInputFamily(launcher.cubes);
  if (p.identities!=std::array<uintptr_t,4>{reinterpret_cast<uintptr_t>(launcher.objects.get()),
      reinterpret_cast<uintptr_t>(launcher.bases.get()),reinterpret_cast<uintptr_t>(launcher.cubes.get()),
      gpu.Stamp().child_identity} || p.versions!=std::array<uint64_t,4>{library.Stamp().revision,
      cpu.Stamp().revision,gpu.Stamp().revision,gpu.Stamp().child_revision} ||
      p.sharedBase!=gpu.HasPeer(cpu)) return false;
  return proofs.Current() && entry.revisions==std::array<uint64_t,8>{
      ManagedCatalogDocument::ReadLive().revision,CatalogNameBuffer::Read().revision,
      CooperativeSettingsStorage::Read().revision,PrefabPublicationHistory::Read().revision,
      DefinitionPublicationStorage::Read().revision,proofs.revision,
      launcher.world->GetWorldGenInputState().SettingsRevision(),GenerationTextStorage::Read().revision};
}

static bool ReadLauncherCatalog(const void *source,CatalogApplyEntry &entry)
{
  const auto &launcher=*static_cast<const CatalogLauncherRootsView *>(source);
  if (!launcher.core || !*launcher.core || !launcher.application || !*launcher.application) return false;
  const auto &app=**launcher.application;
  CatalogResourceProjection::Stage stage{};
  const bool read=CatalogResourceProjection::WithCurrentSources(**launcher.core,app,launcher,
      [&](const CatalogMemberProjection &members,const CatalogResourceProjection &resources) {
        if (members.loaderRevision!=entry.builds.revision ||
            members.candidateRevision!=entry.builds.candidateRevision || !resources.callbacksKnown ||
            resources.observed.supplied_families!=CatalogOwnerProfileBinding::AllFamilies) return false;
        entry.slots=members.slots;
        entry.total=members.total;
        entry.domain=members.threads.domain;
        entry.threadEpoch=members.threads.epoch;
        entry.profile=resources.observed;
        entry.worldHistory=CatalogWorldHistory::Read(*launcher.world);
        const auto &stamp=resources.mergeStamp;
        entry.mergeOrigin={reinterpret_cast<uintptr_t>((*launcher.core)->GetBlockMergeRegistry().get()),
            stamp.child_identity,stamp.revision,stamp.child_revision,
            resources.publications.cacheIds,resources.publications.cacheRevisions};
        if (!ReadLauncherCallbacks(launcher,resources.actionPacks,entry.callbackOwners) ||
            entry.callbackOwners.memberBytes!=resources.callbackBytes ||
            entry.callbackOwners.actions.additional!=resources.actions.additional ||
            entry.callbackOwners.widgets.bytes!=resources.widgets.bytes) return false;
        entry.callbacks=entry.callbackOwners.total;
        entry.source=app.StartupSucceeded() ? CatalogApplyEntry::Source::Members : CatalogApplyEntry::Source::Bootstrap;
        entry.revisions={resources.documents.revision,resources.retainedNames.revision,
            resources.cooperative.revision,resources.retiredPrefabs.revision,resources.definitions.revision,
            resources.proofRevision,resources.worldRevision,resources.generationText.revision};
        entry.definitions=resources.definitions.count;
        entry.gpuDefinition=resources.currentDefinition;
        entry.otherDefinitions=resources.otherDefinitions;
        entry.separateDefinition=resources.separateDefinition;
        entry.publications={resources.publicationVersions,
            {reinterpret_cast<uintptr_t>(launcher.objects.get()),reinterpret_cast<uintptr_t>(launcher.bases.get()),
             reinterpret_cast<uintptr_t>(launcher.cubes.get()),resources.gpuChild},
            resources.bytes[1],resources.bytes[2],resources.bytes[3],resources.sharedBase};
        entry.actionPacks=resources.actionPacks;
        entry.live=resources.live;
        const auto &v=members.versions;
        entry.external={v.packs,v.features,v.refs,v.detachedRegistries,v.detachedImages,
            v.detachedDiagnostics,resources.documents.owners,v.parentAliases,v.detachedAliases};
        entry.producers={resources.generationDispatch.workers,resources.meshDispatch.workers,
            resources.captureDispatch.workers,resources.relightDispatch.workers,
            resources.ioDispatch.workers,members.threads.shells.requested_upper};
        entry.wrappers=resources.wrappers;
        return LauncherRowsCurrent(launcher,entry,&entry.checkedRows);
      },&stage);
  entry.stage=static_cast<unsigned>(stage);
  return read;
}

static std::string EscapeFlightReportJson(const std::string &s)
{

  std::string out;
  out.reserve(s.size() + 8);
  for (const char c : s)
  {
    if (c == '\\' || c == '"')
    {
      out.push_back('\\');
    }
    out.push_back(c);
  }
  return out;
}

// The launcher outlives this borrowed handler. Keep its only dynamic text
// storage stable across PollEvents, all catalog phases and texture upload.
class StartupProgress final
{
  IUPlatformWindow &window;
  UTextRenderer &renderer;
  std::string line;
  bool Paint(const char *label,float fraction)
  {
    window.PollEvents();
    const auto size=window.GetFramebufferSize();
    if (size.x<=0 || size.y<=0) return false;
    renderer.SetWindowSize(size.x,size.y);
    glViewport(0,0,size.x,size.y);
    glClearColor(0.06f,0.07f,0.09f,1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    const float h=static_cast<float>(size.y);
    renderer.RenderTextCentered("Cubatarium",h*0.58f,1.6f);
    const std::string_view text=label ? label : "Loading";
    line.assign(text.data(),(std::min)(text.size(),size_t{48}));
    if (fraction>=0)
    {
      char digits[4];
      const auto percent=static_cast<int>((std::min)(fraction,1.0f)*100.0f);
      const auto end=std::to_chars(digits,digits+sizeof(digits),percent).ptr;
      line.push_back(' ');
      line.append(digits,end);
      line.push_back('%');
    }
    renderer.RenderTextCentered(line,h*0.46f,0.8f,glm::vec3(0.7f,0.75f,0.8f));
    window.SwapBuffers();
    return true;
  }
public:
  StartupProgress(IUPlatformWindow &w,UTextRenderer &t):window(w),renderer(t)
  {
    line.reserve(64);
    StlSourceStorage storage;
    storage.Text(line);
    size_t bytes=0;
#if !defined(__ANDROID__)
    if (typeid(w)==typeid(UDesktopPlatformWindow) && storage.bytes.supported && !storage.bytes.overflow)
      bytes=storage.bytes.requested;
#endif
    UBlockingWorkPump::Attach(this,[](void *ctx,const char *label,float fraction) {
      return static_cast<StartupProgress *>(ctx)->Paint(label,fraction);
    },bytes);
    try { UBlockingWorkPump::Pump("Starting"); }
    catch (...) { UBlockingWorkPump::Clear(); throw; }
  }
  StartupProgress(const StartupProgress &)=delete;
  StartupProgress &operator=(const StartupProgress &)=delete;
  ~StartupProgress() { UBlockingWorkPump::Clear(); }
};

int RunCubatarium(IUPlatformWindow &window, IUPlatformPaths &paths)
{
  try
  {
    IUPlatformPaths::SetGlobal(
        std::shared_ptr<IUPlatformPaths>(&paths, [](IUPlatformPaths *) {}));

    const glm::ivec2 fbSize = window.GetFramebufferSize();
    const int initW = fbSize.x > 0 ? fbSize.x : 1280;
    const int initH = fbSize.y > 0 ? fbSize.y : 720;
    StallStageMark("pre-window");
    CubatariumLogInfo("App", "Initializing platform window...");
    if (!window.Initialize(initW, initH, "Cubatarium"))
    {
      CubatariumLogError("App",
                         "Failed to initialize platform window (OpenGL/GLFW)");
      return -1;
    }

    StallStageMark("window.Initialize");
    auto texture_base_instance = std::make_shared<UTextureBaseStorage>();
    auto texture_cube_instance =
        std::make_shared<UTextureCubeStorage>(texture_base_instance);
    auto block_definitions = std::make_shared<UBlockDefinitionStorage>();

    auto object_library = std::make_shared<UObjectLibrary>();
    auto item_definitions = std::make_shared<UItemDefinitionStorage>();
    auto view_engine = std::make_shared<UViewEngine>();
    auto world = std::make_shared<UWorld>(texture_cube_instance, view_engine);
    auto text_renderer = std::make_shared<UTextRenderer>();

    StallStageMark("storages+UWorld ctor");
    CubatariumLogInfo("App", "Initializing text renderer...");
    if (!text_renderer->Initialize(16))
    {
      CubatariumLogError("App",
                         "Failed to initialize text renderer (FreeType/fonts)");
      return -1;
    }

    text_renderer->SetWindowSize(initW, initH);

    StallStageMark("text_renderer.Initialize");
    // Startup does a lot of unavoidable main-thread work (pack merge, block
    // texture build). Keep the window responsive and show what is going on
    // instead of presenting a frozen blank window.
    std::optional<StartupProgress> progress;
    progress.emplace(window,*text_renderer);
    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    CubatariumLogInfo("App", "Initializing geometry engine...");
    if (!geometry_engine->InitEngine())
    {
      CubatariumLogError("App",
                         "Failed to initialize geometry engine (shaders/GPU)");
      return -1;
    }

    StallStageMark("geometry_engine.InitEngine");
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

    StallStageMark("UCore+Application ctor");
    CubatariumLogInfo("App", "Starting application...");
    const CatalogLauncherRootsView launcherRoots{block_definitions,texture_base_instance,texture_cube_instance,object_library,world,geometry_engine,&core,&application,&window};
    const CatalogApplyScope catalogScope(*core,&launcherRoots,ReadLauncherCatalog,LauncherResourcesCurrent);
    application->Startup(paths.ResolveWritable("config.json").string());
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"desktop","menu");
    if (!application->StartupSucceeded())
    {
      CubatariumLogError("App",
                         "Startup failed — staying on screen for diagnostics");
    }
    else
    {
      const glm::ivec2 size = window.GetFramebufferSize();
      if (size.x > 0 && size.y > 0)
      {
        PlatformUiMetrics platform;
        platform.ScreenWidthPx = size.x;
        platform.ScreenHeightPx = size.y;
        application->UpdateUiScale(size.x, size.y, platform);
      }
    }

    StallStageMark("Startup.tail");
    progress.reset();
    window.Run();

    try
    {
      core->SaveSystem(paths.ResolveWritable("config.json").string());
    }
    catch (const std::exception &e)
    {
      CubatariumLogError("App", std::string("SaveSystem failed: ") + e.what());
    }
    application.reset();
    text_renderer.reset();
    geometry_engine.reset();
    view_engine.reset();
    core.reset();
    world.reset();
    return 0;
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("App", std::string("Exception: ") + e.what());
    return -1;
  }
  catch (...)
  {
    CubatariumLogError("App", "Unknown exception");
    return -1;
  }
}

#if defined(__ANDROID__)
int RunEnterGameSmoke(IUPlatformPaths &, int)
{
  CubatariumLogError("App", "enter-game-smoke is desktop-only");
  return 1;
}

int RunAutoloadLastWorld(IUPlatformPaths &, const AutoloadLastWorldOptions &)
{
  CubatariumLogError("App", "autoload-last-world is desktop-only");
  return 1;
}

int RunFlightSim(IUPlatformPaths &, const FlightSimOptions &)
{
  CubatariumLogError("App", "flight-sim is desktop-only");
  return 1;
}
#else
int RunEnterGameSmoke(IUPlatformPaths &paths, int in_game_frames)
{
  if (in_game_frames < 1)
  {
    in_game_frames = 5;
  }

  UDesktopPlatformWindow window;
  if (!window.InitializeHidden(1280, 720, "enter-game-smoke"))
  {
    std::cerr << "enter-game-smoke: failed to initialize window" << std::endl;
    return 1;
  }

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
      std::cerr << "enter-game-smoke: text renderer init failed" << std::endl;
      return 1;
    }
    text_renderer->SetWindowSize(1280, 720);

    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    if (!geometry_engine->InitEngine())
    {
      std::cerr << "enter-game-smoke: geometry engine init failed" << std::endl;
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
    application->Startup(paths.ResolveWritable("config.json").string());
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"enter-game-smoke","menu");
    if (!application->StartupSucceeded())
    {
      std::cerr << "enter-game-smoke: startup failed" << std::endl;
      return 1;
    }

    application->ScheduleEnterGame();

    const auto started = std::chrono::steady_clock::now();
    int ingame_frames_seen = 0;
    bool loading_seen = false;
    window.SetStopPredicate(
        [&]()
        {
          const auto elapsed_ms =
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - started)
                  .count();
          if (elapsed_ms > 180000)
          {
            return true;
          }
          if (application->GetState() == AppState::Loading)
          {
            loading_seen = true;
          }
          if (application->GetState() == AppState::InGame)
          {
            ++ingame_frames_seen;
            if(ingame_frames_seen==1)WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"enter-game-smoke","in-game");
          }
          return ingame_frames_seen >= in_game_frames;
        });

    window.Run();

    world->PrepareForShutdown();

    LogWorldLoadDiag("enter_game_smoke_end", *world);
    WarnIfTerrainMeshesMissing(*world, "enter-game-smoke");

    const size_t blocks = world->GetBlockWorld().CountNonAir();
    const size_t cache = world->GetMeshService().GetGreedyCacheSize();
    const size_t batches =
        world->GetMeshService().GetCache().GetGreedyOpaqueCutoutRefs().size() +
        world->GetMeshService().GetCache().GetGreedyTransparentRefs().size();
    const size_t vertices = world->GetMeshService().GetGreedyVertexCount();

    int exit_code = 0;
    if (!loading_seen)
    {
      std::cerr << "enter-game-smoke: FAIL loading screen never shown"
                << std::endl;
      exit_code = 1;
    }
    else if (ingame_frames_seen < in_game_frames)
    {
      std::cerr << "enter-game-smoke: FAIL timed out before in-game (frames="
                << ingame_frames_seen << ")" << std::endl;
      exit_code = 1;
    }
    else if (blocks > 0 && cache == 0 && batches == 0)
    {
      std::cerr << "enter-game-smoke: FAIL terrain meshes missing" << std::endl;
      exit_code = 1;
    }
    else
    {
      std::cout << "enter-game-smoke: PASS blocks=" << blocks
                << " greedy_batches=" << batches << std::endl;
    }

    const std::filesystem::path report_path =
        GetExecutableDirectory() / "enter_game_smoke_report.txt";
    std::ofstream report(report_path);
    if (report)
    {
      report << "exit_code=" << exit_code << '\n'
             << "loading_seen=" << (loading_seen ? 1 : 0) << '\n'
             << "ingame_frames=" << ingame_frames_seen << '\n'
             << "default_world=" << core->GetAppSettings().DefaultWorld << '\n'
             << "blocks=" << blocks << '\n'
             << "greedy_cache=" << cache << '\n'
             << "greedy_batches=" << batches << '\n'
             << "greedy_vertices=" << vertices << '\n';
    }

    return exit_code;
  }
  catch (const std::exception &e)
  {
    std::cerr << "enter-game-smoke: exception: " << e.what() << std::endl;
    return 1;
  }
}

int RunAutoloadLastWorld(IUPlatformPaths &paths,
                         const AutoloadLastWorldOptions &options)
{
  AutoloadLastWorldOptions opt = options;
  if (opt.InGameFrames < 1)
  {
    opt.InGameFrames = 5;
  }
  if (opt.TimeoutSec <= 0.0)
  {
    opt.TimeoutSec = 600.0;
  }

  UDesktopPlatformWindow window;
  const bool window_ok =
      opt.VisibleWindow
          ? window.Initialize(1280, 720, "Cubatarium autoload")
          : window.InitializeHidden(1280, 720, "Cubatarium autoload");
  if (!window_ok)
  {
    std::cerr << "autoload-last-world: failed to initialize window"
              << std::endl;
    return 1;
  }

  std::string_view stop_reason = "unknown";
  bool saw_load_failure = false;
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
      std::cerr << "autoload-last-world: text renderer init failed"
                << std::endl;
      return 1;
    }
    text_renderer->SetWindowSize(1280, 720);

    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    if (!geometry_engine->InitEngine())
    {
      std::cerr << "autoload-last-world: geometry engine init failed"
                << std::endl;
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
    application->Startup(paths.ResolveWritable("config.json").string());
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"autoload","menu");
    if (!application->StartupSucceeded())
    {
      std::cerr << "autoload-last-world: startup failed" << std::endl;
      return 1;
    }

    if (!opt.WorldName.empty())
    {
      AppSettingsSnapshot settings = core->GetAppSettings();
      settings.DefaultWorld = opt.WorldName;
      core->ApplyAppSettings(settings);
    }

    UFramePerfMonitor::EnsureSession();
    application->ScheduleEnterGame();

    const auto started = std::chrono::steady_clock::now();
    int ingame_frames_seen = 0;
    bool loading_seen = false;
    bool drop_player_applied = false;
    glm::vec3 drop_start_position(0.0f);
    bool forced_hardcore_death_applied = false;
    window.SetStopPredicate(
        [&]()
        {
          if (opt.ForceCreatureAiTicks)
          {
            // Headless smoke rendering may exceed the production hitch
            // threshold continuously. Preserve normal simulation updates but
            // let the AI scheduler exercise the same fixed-step behavior.
            world->SetWallFrameDelta(1.0 / 60.0);
          }
          const double elapsed_sec =
              std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                            started)
                  .count();
          if (elapsed_sec >= opt.TimeoutSec)
          {
            stop_reason = "timeout";
            return true;
          }
          if (application->GetState() == AppState::Loading)
          {
            loading_seen = true;
          }
          if (application->IsLoadFailureVisible())
          {
            // Give the window a complete render cycle to record the error.
            if (saw_load_failure)
            {
              stop_reason = "load_failed";
              return true;
            }
            saw_load_failure = true;
          }
          if (application->GetState() == AppState::InGame)
          {
            if (opt.ForceHardcoreDeath && !forced_hardcore_death_applied &&
                world->GetGameMode() == WorldGameMode::Survival &&
                world->GetDifficulty() == WorldDifficulty::Hardcore)
            {
              if (UCreature *player_creature = world->GetPlayerCreature())
              {
                CreatureVitals &vitals = player_creature->GetVitals();
                vitals.fatalWounds = std::max(0, vitals.maxFatalWounds - 1);
                vitals.health = 1.0f;
                CreatureVitalsSystem::ApplyDamage(
                    *world, *player_creature, 1.0f, world->GetGameMode(), "qa");
                forced_hardcore_death_applied = true;
              }
            }
            if (!drop_player_applied && opt.DropPlayerAtY > 0.0f)
            {
              auto camera = world->GetCurrentUserCamera();
              auto user = world->GetCurrentUser();
              if (camera && user)
              {
                drop_start_position = camera->GetPosition();
                drop_start_position.y = opt.DropPlayerAtY;
                camera->SetFreeMove(false);
                camera->SetPosition(drop_start_position);
                camera->ResetVerticalPhysics();
                user->SetPosition(drop_start_position);
                if (UCreature *controlled = world->GetControlledCreature())
                {
                  controlled->SetBodyOrigin(glm::vec3(
                      drop_start_position.x,
                      drop_start_position.y - controlled->GetEyeOffset().y,
                      drop_start_position.z));
                  controlled->GetLocomotion().SetMode(
                      CreatureMovementMode::Walking);
                }
                drop_player_applied = true;
              }
            }
            ++ingame_frames_seen;
            if(ingame_frames_seen==1)WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"autoload","in-game");
            if (ingame_frames_seen >= opt.InGameFrames)
            {
              stop_reason = "ingame_ok";
              return true;
            }
          }
          return false;
        });

    window.Run();

    size_t creature_count = 0;
    size_t natural_creature_count = 0;
    size_t hostile_creature_count = 0;
    size_t natural_hostile_creature_count = 0;
    world->ForEachCreature(
        [&](const UCreature &creature)
        {
          if (creature.IsPlayerCharacter())
          {
            return;
          }
          ++creature_count;
          if (creature.GetSpawnSource() ==
              CreatureSpawnSource::NaturalPopulation)
          {
            ++natural_creature_count;
          }
          const CreatureDefinition *definition =
              world->GetCreatureDefinition(creature.GetTypeId());
          const bool hostile =
              definition &&
              std::find(definition->catalog.tags.begin(),
                        definition->catalog.tags.end(),
                        "hostile") != definition->catalog.tags.end();
          if (hostile)
          {
            ++hostile_creature_count;
            if (creature.GetSpawnSource() ==
                CreatureSpawnSource::NaturalPopulation)
            {
              ++natural_hostile_creature_count;
            }
          }
        });

    const std::filesystem::path world_folder =
        world->GetWorldFolderPath().empty()
            ? (paths.ResolveWritable("worlds") / world->GetWorldName())
            : std::filesystem::path(world->GetWorldFolderPath());
    const std::filesystem::path creature_save_path =
        world_folder / "creatures.json";
    // This diagnostic export is separate from the application's shutdown
    // save. Do not write, or credit stale files, after a failed or partial run.
    const bool export_creatures = CanExportAutoloadCreatures(
        stop_reason, ingame_frames_seen, world->CanWriteOwnership());
    std::error_code creature_save_ec;
    if (export_creatures)
    {
      std::filesystem::create_directories(creature_save_path.parent_path(),
                                          creature_save_ec);
      if (!creature_save_ec)
        world->SaveCreatures(creature_save_path.string());
    }
    size_t saved_creature_count = 0;
    bool creatures_saved = false;
    if (export_creatures && !creature_save_ec)
    {
      std::ifstream creature_save_file(creature_save_path);
      if (creature_save_file)
      {
        try
        {
          nlohmann::json saved_creatures;
          creature_save_file >> saved_creatures;
          if (saved_creatures.contains("creatures") &&
              saved_creatures["creatures"].is_array())
          {
            saved_creature_count = saved_creatures["creatures"].size();
            creatures_saved = saved_creature_count == creature_count;
          }
        }
        catch (const nlohmann::json::exception &)
        {
          creatures_saved = false;
        }
      }
    }

    const UCreature *player = world->GetPlayerCreature();
    const auto player_camera = world->GetCurrentUserCamera();
    const glm::vec3 player_position =
        player_camera ? player_camera->GetPosition() : glm::vec3(0.0f);
    const float player_health = player ? player->GetVitals().health : -1.0f;
    bool drop_test_passed = opt.DropPlayerAtY <= 0.0f;
    const bool hardcore_death_passed =
        !opt.ForceHardcoreDeath ||
        (forced_hardcore_death_applied && world->IsPlayerDead() &&
         world->IsHardcoreDead());
    if (opt.DropPlayerAtY > 0.0f && drop_player_applied && player &&
        player_camera)
    {
      const float feet_y = player_position.y - player->GetEyeOffset().y;
      const auto ground = world->QueryGroundFeetYUnder(
          static_cast<int>(std::floor(player_position.x)),
          static_cast<int>(std::floor(player_position.z)), feet_y);
      drop_test_passed = player_position.y < drop_start_position.y - 10.0f &&
                         ground && std::abs(feet_y - *ground) < 1.0f &&
                         !world->IsPlayerDead() && player_health > 0.0f;
    }

    world->PrepareForShutdown();
    LogWorldLoadDiag("autoload_last_world_end", *world);

    UWorld::EnterGameMeshWarmupBlockers blockers{};
    world->SampleEnterGameMeshWarmupBlockers(blockers);

    const bool window_closed = application->DidCompleteWindowClose();
    const auto [exit_code, exit_reason] = ResolveAutoloadResult(
        stop_reason, loading_seen, ingame_frames_seen, opt.InGameFrames,
        window_closed, drop_test_passed, hardcore_death_passed);

    const std::filesystem::path report_path =
        GetExecutableDirectory() / "logs" / "autoload_report.txt";
    std::error_code ec;
    std::filesystem::create_directories(report_path.parent_path(), ec);
    std::ofstream report(report_path);
    if (report)
    {
      const double elapsed_sec = std::chrono::duration<double>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
      report << "exit_code=" << exit_code << '\n'
             << "exit_reason=" << exit_reason << '\n'
             << "elapsed_sec=" << elapsed_sec << '\n'
             << "loading_seen=" << (loading_seen ? 1 : 0) << '\n'
             << "ingame_frames=" << ingame_frames_seen << '\n'
             << "ingame_frames_requested=" << opt.InGameFrames << '\n'
             << "window_close_completed=" << (window_closed ? 1 : 0) << '\n'
             << "default_world=" << core->GetAppSettings().DefaultWorld << '\n'
             << "loaded_world_name=" << world->GetWorldName() << '\n'
             << "world_folder=" << world_folder.string() << '\n'
             << "game_mode=" << WorldGameModeToString(world->GetGameMode())
             << '\n'
             << "difficulty=" << WorldDifficultyToString(world->GetDifficulty())
             << '\n'
             << "player_dead=" << (world->IsPlayerDead() ? 1 : 0) << '\n'
             << "hardcore_dead=" << (world->IsHardcoreDead() ? 1 : 0) << '\n'
             << "creatures=" << creature_count << '\n'
             << "natural_creatures=" << natural_creature_count << '\n'
             << "hostile_creatures=" << hostile_creature_count << '\n'
             << "natural_hostile_creatures=" << natural_hostile_creature_count
             << '\n'
             << "player_health=" << player_health << '\n'
             << "player_position=" << player_position.x << ','
             << player_position.y << ',' << player_position.z << '\n'
             << "forced_creature_ai_ticks="
             << (opt.ForceCreatureAiTicks ? 1 : 0) << '\n'
             << "drop_player_applied=" << (drop_player_applied ? 1 : 0) << '\n'
             << "drop_test_passed=" << (drop_test_passed ? 1 : 0) << '\n'
             << "drop_start_position=" << drop_start_position.x << ','
             << drop_start_position.y << ',' << drop_start_position.z << '\n'
             << "forced_hardcore_death_applied="
             << (forced_hardcore_death_applied ? 1 : 0) << '\n'
             << "hardcore_death_passed=" << (hardcore_death_passed ? 1 : 0)
             << '\n'
             << "creatures_saved=" << (creatures_saved ? 1 : 0) << '\n'
             << "saved_creatures=" << saved_creature_count << '\n'
             << "creature_save_path=" << creature_save_path.string() << '\n'
             << "mesh_dirty=" << (blockers.dirty ? 1 : 0) << '\n'
             << "mesh_missing_greedy=" << (blockers.missing_greedy ? 1 : 0)
             << '\n'
             << "mesh_gpu_pending_near=" << blockers.gpu_pending_near << '\n'
             << "mesh_async_pending=" << (blockers.async_mesh_pending ? 1 : 0)
             << '\n'
             << "mesh_visual_warmup=" << (blockers.visual_warmup ? 1 : 0)
             << '\n'
             << "ring_not_ready=" << world->CountPostLoadRingNotReady() << '\n'
             << "spawn_mesh_ring_ready="
             << (world->IsSpawnMeshRingReady() ? 1 : 0) << '\n';
    }

    if (exit_code == 0)
    {
      std::cout << "autoload-last-world: PASS ingame_frames="
                << ingame_frames_seen << " creatures=" << creature_count
                << " natural_creatures=" << natural_creature_count << std::endl;
    }
    else
    {
      std::cerr << "autoload-last-world: FAIL reason=" << exit_reason
                << " ingame_frames=" << ingame_frames_seen << std::endl;
    }

    UFramePerfMonitor::Shutdown();
    return exit_code;
  }
  catch (const std::exception &e)
  {
    std::cerr << "autoload-last-world: exception: " << e.what() << std::endl;
    return 1;
  }
}

bool LoadFlightAssetGalleryPages(
    const FlightSimOptions &options,
    std::vector<std::vector<std::string>> &gallery_pages)
{
  if (!options.AssetGalleryManifest.empty())
  {
    std::ifstream manifest_stream(options.AssetGalleryManifest);
    if (!manifest_stream)
    {
      std::cerr << "flight-sim: could not read asset gallery manifest: "
                << options.AssetGalleryManifest << std::endl;
      return false;
    }
    try
    {
      const nlohmann::json manifest = nlohmann::json::parse(manifest_stream);
      std::map<int, std::vector<std::pair<int, std::string>>> indexed_pages;
      for (const auto &entry :
           manifest.value("blocks", nlohmann::json::array()))
      {
        if (!entry.is_object() || !entry.contains("name") ||
            !entry["name"].is_string())
        {
          continue;
        }
        const int page = entry.value("page", 0);
        const int slot = entry.value("slot", 0);
        if (page > 0)
        {
          indexed_pages[page].emplace_back(slot,
                                           entry["name"].get<std::string>());
        }
      }
      for (auto &[page_number, entries] : indexed_pages)
      {
        (void)page_number;
        std::sort(entries.begin(), entries.end());
        auto &page = gallery_pages.emplace_back();
        for (const auto &[slot, name] : entries)
        {
          (void)slot;
          page.push_back(name);
        }
      }
    }
    catch (const std::exception &error)
    {
      std::cerr << "flight-sim: invalid asset gallery manifest: "
                << error.what() << std::endl;
      return false;
    }
    if (gallery_pages.empty())
    {
      std::cerr << "flight-sim: asset gallery manifest contains no block pages"
                << std::endl;
      return false;
    }
  }
  return true;
}

void TickFlightCreatureGrid(const std::shared_ptr<UWorld> &world,
                            int ingame_frames_seen)
{
  if (std::getenv("CUBA_FLIGHT_QA_GRID") != nullptr && world)
  {
    world->SetTimeOfDayNormalized(0.35f);
    world->SetTimeFrozen(true);
  }
}

void TickFlightCreatureCloseReview(const std::shared_ptr<UWorld> &world,
                                   int ingame_frames_seen)
{
  if (ingame_frames_seen >= 30 &&
      std::getenv("CUBA_FLIGHT_QA_CLOSE") != nullptr)
  {
    if (auto camera = world->GetCurrentUserCamera())
    {
      world->ForEachCreature(
          [&](const UCreature &creature)
          {
            if (creature.GetSpawnSource() != CreatureSpawnSource::Qa ||
                creature.IsPlayerCharacter())
              return;
            const auto size = creature.GetCollisionSize();
            const float distance =
                std::max(.7f, std::max({size.x, size.y, size.z}) * 1.5f);
            const auto center =
                creature.GetBodyOrigin() + glm::vec3(0.f, size.y * .5f, 0.f);
            const bool waterClose =
                std::getenv("CUBA_FLIGHT_QA_WATER") != nullptr;
            auto offset =
                glm::vec3(.6f, waterClose ? .08f : .4f, -1.f) * distance;
            if (std::getenv("CUBA_FLIGHT_QA_LAVA") != nullptr)
            {
              const float yaw = glm::radians(creature.GetYaw());
              offset = glm::vec3(.6f * std::cos(yaw) + std::sin(yaw), .65f,
                                 -.6f * std::sin(yaw) + std::cos(yaw)) *
                       distance;
            }
            // Keep a review camera out of terrain; looking through a
            // shore bank is not evidence that the model rendered well.
            if (waterClose)
            {
              const auto &blocks = world->GetBlockWorld();
              auto &registry = world->GetBlockRegistry();
              for (int turn = 0; turn < 8; ++turn)
              {
                const float angle = glm::radians(45.f * turn);
                const auto candidate = glm::vec3(
                    offset.x * std::cos(angle) - offset.z * std::sin(angle),
                    offset.y,
                    offset.x * std::sin(angle) + offset.z * std::cos(angle));
                bool clear = true;
                for (int step = 1; step <= 32; ++step)
                {
                  const auto point =
                      center + candidate * (static_cast<float>(step) / 32.f);
                  // The collision/render grid is centred on integers.
                  // floor(point) can report water while the ray is
                  // already inside the neighbouring shore block.
                  const auto block = blocks.GetBlock(
                      glm::ivec3(glm::floor(point + glm::vec3(.5f))));
                  if (block != BLOCK_AIR && !registry.IsLiquid(block))
                  {
                    clear = false;
                    break;
                  }
                }
                if (clear)
                {
                  offset = candidate;
                  break;
                }
              }
            }
            const auto position = center + offset;
            const auto direction = center - position;
            camera->SetFreeMove(true);
            camera->SetPosition(position);
            camera->SetOrientation(
                glm::degrees(std::atan2(direction.z, direction.x)),
                glm::degrees(std::atan2(direction.y,
                                        std::hypot(direction.x, direction.z))));
          });
    }
  }
}

void TickFlightCreatureLifecycleProbes(const std::shared_ptr<UWorld> &world,
                                       int ingame_frames_seen,
                                       int qaBehaviorFrame,
                                       std::ofstream &qaBehaviorLog)
{
  // Kill QA (CUBA_FLIGHT_QA_KILL=1): at frame 300, inside a world
  // creature loop, each visited QA creature removes the next QA
  // creature and then itself (a kill plus a death in the same
  // visit). Logs what lookups and the map report during and
  // after the loop.
  if (qaBehaviorFrame == 300 && std::getenv("CUBA_FLIGHT_QA_KILL") != nullptr)
  {
    std::vector<CreatureId> qaIds;
    world->ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.GetSpawnSource() == CreatureSpawnSource::Qa)
          {
            qaIds.push_back(c.GetId());
          }
        });
    int visited = 0;
    int stillAliveInLoop = 0;
    int lookupsHidden = 0;
    world->ForEachCreature(
        [&](UCreature &c)
        {
          if (c.GetSpawnSource() != CreatureSpawnSource::Qa)
          {
            return;
          }
          ++visited;
          const auto it = std::find(qaIds.begin(), qaIds.end(), c.GetId());
          const CreatureId victim =
              qaIds[(static_cast<size_t>(it - qaIds.begin()) + 1) %
                    qaIds.size()];
          world->RemoveCreature(victim);
          lookupsHidden += world->GetCreature(victim) == nullptr;
          world->RemoveCreature(c.GetId());
          // The visited body must still be intact here.
          stillAliveInLoop +=
              c.GetId() != 0 && c.GetBounds().profile.restSizeBlocks.y > 0.0f;
        });
    int remaining = 0;
    world->ForEachCreature(
        [&](const UCreature &c)
        { remaining += c.GetSpawnSource() == CreatureSpawnSource::Qa; });
    qaBehaviorLog << "kill qa=" << qaIds.size() << " visited=" << visited
                  << " aliveInLoop=" << stillAliveInLoop
                  << " lookupsHidden=" << lookupsHidden
                  << " remainingAfter=" << remaining << std::endl;
    if (auto camera = world->GetCurrentUserCamera())
    {
      glm::vec3 pos = camera->GetPosition();
      pos.x += 4.0f;
      qaBehaviorLog << "respawn id="
                    << world->SpawnCreature("pig", pos, "",
                                            CreatureSpawnSource::Qa)
                    << std::endl;
    }
  }
  // View-spawn QA (CUBA_FLIGHT_QA_VIEWSPAWN=ogre,whale,...): try
  // the creative "spawn by view" for each species facing four
  // directions, log the outcome (or the blocked hint) and the
  // distance from the player, then remove the spawned creature.
  if (const char *qaViewSpawn = std::getenv("CUBA_FLIGHT_QA_VIEWSPAWN");
      qaViewSpawn != nullptr && qaBehaviorFrame == 90 &&
      ingame_frames_seen >= 60)
  {
    if (auto camera = world->GetCurrentUserCamera())
    {
      std::string list(qaViewSpawn);
      size_t start = 0;
      while (start <= list.size())
      {
        const size_t comma = list.find(',', start);
        const std::string species =
            list.substr(start, comma == std::string::npos ? std::string::npos
                                                          : comma - start);
        start = comma == std::string::npos ? list.size() + 1 : comma + 1;
        if (species.empty())
        {
          continue;
        }
        for (const float yaw : {0.0f, 90.0f, 180.0f, 270.0f})
        {
          camera->SetOrientation(yaw, -30.0f);
          CreatureId maxId = 0;
          world->ForEachCreature([&](const UCreature &c)
                                 { maxId = std::max(maxId, c.GetId()); });
          const bool ok = world->SpawnCreatureByView(species);
          qaBehaviorLog << "viewspawn " << species << " yaw=" << yaw
                        << " ok=" << ok;
          CreatureId newId = 0;
          world->ForEachCreature(
              [&](const UCreature &c)
              {
                if (c.GetId() > maxId)
                {
                  newId = c.GetId();
                }
              });
          if (const UCreature *spawned = world->GetCreature(newId))
          {
            const glm::vec3 p = spawned->GetBodyOrigin();
            const glm::vec3 cp = camera->GetPosition();
            qaBehaviorLog << " pos=" << p.x << "," << p.y << "," << p.z
                          << " distXZ=" << std::hypot(p.x - cp.x, p.z - cp.z)
                          << " inBlock="
                          << world->CheckBlockCollisionVolume(
                                 spawned->GetCollisionVolume());
            world->RemoveCreature(newId);
          }
          else
          {
            qaBehaviorLog << " hint="
                          << world->GetCreatureSpawnBlockedHint(species);
          }
          qaBehaviorLog << std::endl;
        }
      }
    }
  }
  // Melee QA (CUBA_FLIGHT_QA_MELEE=1): log every attack event of
  // a QA creature with its outcome and whether the straight ray
  // from the attacker's eye to the target's center crosses blocks.
  if (qaBehaviorFrame == 1 && std::getenv("CUBA_FLIGHT_QA_MELEE") != nullptr)
  {
    struct QaMeleeSink final : IUInfluenceEventSink
    {
      UWorld *World{nullptr};
      std::ofstream *Log{nullptr};
      void OnInfluenceEvent(const InfluenceEvent &ev) override
      {
        if (ev.Channel != InfluenceChannel::Melee ||
            ev.Kind == InfluenceEventKind::DigProgress)
        {
          return;
        }
        const UCreature *src = World->GetCreature(ev.SourceId);
        if (!src || src->GetSpawnSource() != CreatureSpawnSource::Qa)
        {
          return;
        }
        *Log << "melee src=" << src->GetTypeId() << "#" << ev.SourceId
             << " kind="
             << (ev.Kind == InfluenceEventKind::Applied ? "applied"
                                                        : "cancelled")
             << " reason=" << ev.CancelReason;
        const CreatureId tid = ev.TargetIds.empty()
                                   ? World->GetControlledCreatureId()
                                   : ev.TargetIds.front();
        if (const UCreature *tgt = World->GetCreature(tid))
        {
          const glm::vec3 eye = src->GetEyePosition();
          const glm::vec3 center =
              tgt->GetBodyOrigin() +
              glm::vec3(0.0f, 0.5f * tgt->GetBounds().profile.restSizeBlocks.y,
                        0.0f);
          const glm::vec3 d = center - eye;
          const bool blocked = glm::length(d) > 1e-4f &&
                               RaycastSolidBlocks(World->GetBlockWorld(),
                                                  World->GetBlockRegistry(),
                                                  eye, d, glm::length(d))
                                   .has_value();
          *Log << " tgt=" << tid << " centerRayBlocked=" << blocked;
        }
        *Log << std::endl;
      }
    };
    static QaMeleeSink qaMeleeSink;
    qaMeleeSink.World = world.get();
    qaMeleeSink.Log = &qaBehaviorLog;
    InfluenceEvents::AddSink(&qaMeleeSink);
  }
}

/// Motion of the QA creatures on a wall clock (four times a second) and how
/// many frames ran creature brains. The per-30-frames lines below carry no
/// time, so a body that hangs could not be told from a slow frame rate.
void RecordFlightCreatureMotion(const UWorld &world, bool spawned,
                                std::ostream &log)
{
  using clock_t = std::chrono::steady_clock;
  static clock_t::time_point start{};
  static double nextSampleSec = 0.0;
  static int frames = 0;
  static int brainFrames = 0;
  static int brainsTicked = 0;
  static double creatureMs = 0.0;
  static double brainMs = 0.0;
  static double brainMsMax = 0.0;
  if (!spawned)
  {
    return;
  }
  const auto now = clock_t::now();
  if (start == clock_t::time_point{})
  {
    start = now;
  }
  const PhysicsTelemetry &telemetry = world.GetPhysicsTelemetry();
  ++frames;
  brainFrames += telemetry.CreaturesAiBudget > 0 ? 1 : 0;
  brainsTicked += telemetry.CreaturesAiBudget;
  creatureMs += telemetry.CreatureTickMs;
  brainMs += telemetry.EnvironmentTickMs;
  brainMsMax = std::max(brainMsMax, telemetry.EnvironmentTickMs);
  const double t = std::chrono::duration<double>(now - start).count();
  // What a plant eaten or grown back costs: the frame of the edit and the
  // longest of the ten after it.
  {
    static std::size_t edits = 0;
    static int framesAfter = -1;
    static double editMs = 0.0;
    static double maxMs = 0.0;
    const UForageService &forage = world.GetCreatureEcology().GetForage();
    const double frameMs = world.GetWallFrameDelta() * 1000.0;
    if (framesAfter >= 0)
    {
      // This frame's delta is the length of the frame before.
      (framesAfter == 0 ? editMs : maxMs) =
          framesAfter == 0 ? frameMs : std::max(maxMs, frameMs);
      if (++framesAfter > 10)
      {
        log << "edit t=" << t << " frame=" << editMs << " next10=" << maxMs
            << '\n';
        framesAfter = -1;
      }
    }
    if (const std::size_t n = forage.EatenCount() + forage.RegrownCount();
        n != edits)
    {
      edits = n;
      framesAfter = 0;
      editMs = maxMs = 0.0;
    }
  }
  if (t < nextSampleSec)
  {
    return;
  }
  nextSampleSec = t + 0.25;
  log << "clock t=" << t << " frames=" << frames
      << " brainFrames=" << brainFrames << " brains=" << brainsTicked
      << " creatures=" << telemetry.CreaturesTotal
      << " creatureMs=" << creatureMs << " brainMs=" << brainMs
      << " brainMsMax=" << brainMsMax
      << " groups=" << world.GetCreatureGroups().GroupCount()
      << " companions=" << world.GetCreatureGroups().CompanionCount();
  int hunting = 0;
  world.ForEachCreature([&](const UCreature &creature)
                        { hunting += creature.GetIntent().hunting ? 1 : 0; });
  const UCreatureEcology &ecology = world.GetCreatureEcology();
  log << " hunting=" << hunting
      << " eaten=" << ecology.GetForage().EatenCount()
      << " regrown=" << ecology.GetForage().RegrownCount()
      << " kills=" << ecology.KillsByHunters()
      << " born=" << world.GetCreatureBonds().BornCount();
  if (const UCreature *player = world.GetControlledCreature())
  {
    const glm::vec3 p = player->GetBodyOrigin();
    log << " px=" << p.x << " py=" << p.y << " pz=" << p.z;
  }
  log << '\n';
  world.ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter())
        {
          return;
        }
        const glm::vec3 p = creature.GetBodyOrigin();
        log << "m t=" << t << ' ' << creature.GetTypeId() << '#'
            << creature.GetId() << ' ' << p.x << ' ' << p.y << ' ' << p.z
            << " state="
            << static_cast<int>(creature.GetLocomotionFacts().state)
            << " wish=" << creature.GetIntent().moveSpeed << '\n';
        const CreatureVitals &vitals = creature.GetVitals();
        log << "e t=" << t << ' ' << creature.GetTypeId() << '#'
            << creature.GetId() << " food="
            << vitals.satiety / std::max(1.f, vitals.maxSatiety)
            << " health=" << vitals.health
            << " hunting=" << creature.GetIntent().hunting
            << " trust=" << creature.GetBond().trust
            << " tame=" << creature.GetBond().tame
            << " grow=" << creature.GetBond().growSec
            << " size=" << creature.GetCollisionSize().y << '\n';
      });
}

/// CUBA_FLIGHT_QA_EXPOSE=1: stone rooms beside the camera, each with one
/// creature put into the wrong (or right) element. The outcome of every room
/// goes to qa_behavior.txt as "expose ..." lines.
void TickFlightExposureProbe(UWorld &world, int frame, std::ostream &log)
{
  struct Room
  {
    const char *species;
    /// 'l' dry land, 'w' water under a lid, 'p' open pool level with its rim,
    /// 'n' dry land beside a pool, 'v' lava.
    char kind;
    CreatureId id;
    bool gone;
  };
  static Room rooms[] = {{"trout", 'l', 0, false},  {"trout", 'n', 0, false},
                         {"cow", 'w', 0, false},    {"cow", 'p', 0, false},
                         {"owl", 'w', 0, false},    {"cow", 'v', 0, false},
                         {"lobster", 'l', 0, false}, {"trout", 'w', 0, false},
                         {"dolphin", 'l', 0, false}, {"fire_spirit", 'v', 0, false}};
  static glm::ivec3 origin(0);
  static std::chrono::steady_clock::time_point start;
  constexpr int kRooms = static_cast<int>(sizeof(rooms) / sizeof(rooms[0]));
  constexpr int kPitch = 11;
  if (std::getenv("CUBA_FLIGHT_QA_EXPOSE") == nullptr || frame < 61)
  {
    return;
  }
  const auto corner = [&](int n)
  { return origin + glm::ivec3((n % 5) * kPitch, 0, (n / 5) * kPitch); };
  const int step = frame - 61;
  if (step == 0)
  {
    const auto camera = world.GetCurrentUserCamera();
    if (!camera)
    {
      throw std::runtime_error("Exposure QA requires a camera");
    }
    // Keep the rooms clear of the terrain underneath the camera.
    origin = WorldPosToBlock(camera->GetPosition()) + glm::ivec3(6, 4, -10);
    start = std::chrono::steady_clock::now();
  }
  if (step <= kRooms)
  {
    // Build an empty nursery separate from the test subjects. Its dry half
    // supports the entire cow footprint and its pool stays free for swimmers.
    const Room nursery = {"", 'p', 0, false};
    const Room &room = step == kRooms ? nursery : rooms[step];
    const glm::ivec3 c = corner(step);
    const bool pool = room.kind == 'p' || room.kind == 'n';
    for (int x = 0; x < 9; ++x)
      for (int z = 0; z < 9; ++z)
        for (int y = 0; y < 4; ++y)
        {
          const bool inner = x >= 2 && x <= 6 && z >= 2 && z <= 6;
          const bool basin = pool ? inner && x >= 4 : inner;
          const char *block = "air";
          if (y == 0 || (y < 3 && !basin && (pool || !inner)))
            block = "stone";
          else if (y == 3 && (room.kind == 'w' || room.kind == 'l') )
            block = "stone";
          else if (y < 3 && basin && (room.kind == 'w' || pool))
            block = "water";
          else if (y == 1 && basin && room.kind == 'v')
            block = "lava";
          if (!world.ReplaceBlockAt(c + glm::ivec3(x, y, z), block))
          {
            throw std::runtime_error("Exposure QA failed to place " +
                                     std::string(block) + " in room " +
                                     std::to_string(step));
          }
        }
    return;
  }
  // Ten frames apart: the nursery must be seen as empty again.
  constexpr int kFirstSpawn = kRooms + 20, kSpawnGap = 10;
  if (step >= kFirstSpawn && step < kFirstSpawn + kRooms * kSpawnGap &&
      (step - kFirstSpawn) % kSpawnGap == 0)
  {
    const auto def = [&](const Room &room)
    { return world.GetCreatureDefinition(room.species); };
    const int n = (step - kFirstSpawn) / kSpawnGap;
    {
      Room &room = rooms[n];
      // Spawning checks the habitat, so spawn where it is right and move.
      const bool aquatic = def(room) && def(room)->habitat == CreatureHabitat::Aquatic;
      const bool aerial = def(room) && def(room)->habitat == CreatureHabitat::Aerial;
      const glm::vec3 nursery =
          aquatic ? glm::vec3(corner(kRooms) + glm::ivec3(5, 2, 4))
                  : glm::vec3(corner(kRooms) + glm::ivec3(2, aerial ? 6 : 3, 4)) -
                        glm::vec3(0.f, 0.5f, 0.f);
      room.id = world.SpawnCreature(room.species, nursery, "",
                                    CreatureSpawnSource::Qa);
      UCreature *creature = world.GetCreature(room.id);
      log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
          << " id=" << room.id << '\n';
      if (!room.id || !creature)
      {
        log.flush();
        throw std::runtime_error("Exposure QA failed to spawn " +
                                 std::string(room.species) + " in room " +
                                 std::to_string(n));
      }
      const bool top = room.kind == 'p' || room.kind == 'n';
      const glm::ivec3 cell = room.kind == 'n' ? glm::ivec3(2, 3, 4)
                              : top            ? glm::ivec3(5, 2, 4)
                                               : glm::ivec3(4, 1, 4);
      creature->SetBodyOrigin(glm::vec3(corner(n) + cell) -
                              glm::vec3(0.f, 0.49f, 0.f));
      creature->GetLocomotion().Reset();
    }
    start = std::chrono::steady_clock::now();
  }
  if (step < kFirstSpawn + 1 || step % 15 != 0)
  {
    return;
  }
  const double t = std::chrono::duration<double>(
                       std::chrono::steady_clock::now() - start)
                       .count();
  for (int n = 0; n < kRooms; ++n)
  {
    Room &room = rooms[n];
    if (room.id == 0 || room.gone)
    {
      continue;
    }
    const UCreature *creature = world.GetCreature(room.id);
    if (!creature)
    {
      room.gone = true;
      log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
          << " DIED t=" << t << '\n';
      continue;
    }
    const glm::vec3 p = creature->GetBodyOrigin() - glm::vec3(corner(n));
    const CreatureSurroundings at = world.SampleSurroundings(
        creature->GetBodyOrigin(), creature->GetCollisionSize());
    log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
        << " t=" << t << " breath=" << creature->GetVitals().breath
        << " hp=" << creature->GetVitals().health << " at=" << p.x << ','
        << p.y << ',' << p.z << " water=" << at.inWater
        << " head=" << at.headInWater << " lava=" << at.inLava
        << " ground=" << at.onGround << '\n';
  }
}

/// Bond QA. CUBA_FLIGHT_QA_HOLD=<item>: keeps it in the player's hand.
/// CUBA_FLIGHT_QA_FEED=<sec>: from that time on uses it, twice a second, on
/// every animal within six blocks that takes it.
/// CUBA_FLIGHT_QA_PET_ORDER=<sec>: tells the pets to wait at that time and to
/// follow ten seconds later. CUBA_FLIGHT_QA_GROW=<sec>: the young grow up in
/// that time. CUBA_FLIGHT_QA_WALK=<blocks/s>: from the eighth to
/// the 28th second the player goes along +X with the eyes above the ground.
void TickFlightBondProbe(UWorld &world, std::ostream &log)
{
  static const auto since = std::chrono::steady_clock::now();
  const float t =
      std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
          .count();
  UCreature *player = world.GetControlledCreature();
  if (!player)
  {
    return;
  }
  static float before = t;
  const float dt = t - std::exchange(before, t);
  const auto camera = world.GetCurrentUserCamera();
  if (const char *walk = std::getenv("CUBA_FLIGHT_QA_WALK");
      walk && camera && t >= 8.f && t < 28.f)
  {
    glm::vec3 eye = camera->GetPosition();
    eye.x += std::strtof(walk, nullptr) * dt;
    const auto feet = world.QueryGroundFeetYColumn(
        WorldCoordToBlockIndex(eye.x), WorldCoordToBlockIndex(eye.z));
    eye.y = feet ? *feet + player->GetEyeOffset().y : eye.y;
    camera->SetPosition(eye);
  }
  UCreatureInventory &inventory = player->GetInventory();
  if (const char *hold = std::getenv("CUBA_FLIGHT_QA_HOLD"))
  {
    const InventoryEntryRef *active = inventory.GetActiveEntryRef();
    if (!active || active->Id != hold)
    {
      InventoryEntryRef item;
      item.empty = false;
      item.kind = InventoryEntryKind::Item;
      item.Id = hold;
      item.count = 1; // Creative does not use it up
      inventory.AssignToHotbar(inventory.GetActiveBarIndex(),
                               inventory.GetActiveSlotIndex(), item);
    }
  }
  const auto use = [&](const char *what, float reach, bool orders)
  {
    std::vector<CreatureId> targets;
    world.ForEachCreature(
        [&](const UCreature &creature)
        {
          const auto offer =
              world.GetCreatureBonds().WhatUseDoes(world, *player, creature);
          if (offer != UCreatureBonds::Offer::None &&
              (offer != UCreatureBonds::Offer::Feed) == orders &&
              glm::distance(creature.GetBodyOrigin(),
                            player->GetBodyOrigin()) <= reach)
          {
            targets.push_back(creature.GetId());
          }
        });
    for (const CreatureId id : targets)
    {
      UCreature &target = *world.GetCreature(id);
      const std::string answer =
          world.GetCreatureBonds().Use(world, *player, target);
      log << "bond t=" << t << ' ' << what << ' ' << target.GetTypeId() << '#'
          << id << " trust=" << target.GetBond().trust << " \"" << answer
          << "\"" << std::endl;
    }
  };
  static float nextFeed = 0.f;
  if (const char *feed = std::getenv("CUBA_FLIGHT_QA_FEED");
      feed && t >= std::strtof(feed, nullptr) && t >= nextFeed)
  {
    nextFeed = t + 0.5f;
    use("feed", 6.f, false);
  }
  static int orders = 0;
  if (const char *order = std::getenv("CUBA_FLIGHT_QA_PET_ORDER");
      order && orders < 2 &&
      t >= std::strtof(order, nullptr) + 10.f * static_cast<float>(orders))
  {
    ++orders;
    use("order", 200.f, true);
  }
  if (const char *grow = std::getenv("CUBA_FLIGHT_QA_GROW"))
  {
    const float seconds = std::strtof(grow, nullptr);
    if (seconds <= 0.f || !std::isfinite(seconds))
    {
      throw std::runtime_error("CUBA_FLIGHT_QA_GROW requires positive seconds");
    }
    world.ForEachCreature(
        [&](UCreature &creature)
        {
          UCreatureBonds::AdvanceGrowth(world, creature,
                                        dt * BondRules::kGrowSec / seconds);
        });
  }
}

void TickFlightCreatureBehavior(const std::shared_ptr<UWorld> &world,
                                int ingame_frames_seen)
{
  if (const char *qaBehavior = std::getenv("CUBA_FLIGHT_QA_BEHAVIOR");
      qaBehavior != nullptr && world)
  {
    static bool qaBehaviorSpawned = false;
    static int qaBehaviorFrame = 0;
    static std::ofstream qaBehaviorLog("qa_behavior.txt");
    ++qaBehaviorFrame;
    RecordFlightCreatureMotion(*world, qaBehaviorSpawned, qaBehaviorLog);
    TickFlightExposureProbe(*world, qaBehaviorSpawned ? ingame_frames_seen : 0,
                            qaBehaviorLog);
    TickFlightCreatureLifecycleProbes(world, ingame_frames_seen,
                                      qaBehaviorFrame, qaBehaviorLog);
    if (qaBehaviorSpawned)
    {
      TickFlightBondProbe(*world, qaBehaviorLog);
    }
    // Save QA (CUBA_FLIGHT_QA_SAVE_AT=<sec>): write creatures.json of the
    // running world the way the game does; a later run loads it.
    if (const char *saveAt = std::getenv("CUBA_FLIGHT_QA_SAVE_AT");
        saveAt != nullptr && qaBehaviorSpawned)
    {
      static const auto since = std::chrono::steady_clock::now();
      static bool saved = false;
      if (!saved &&
          std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
                  .count() >= std::strtof(saveAt, nullptr))
      {
        saved = true;
        world->SaveCreatures(world->GetWorldFolderPath() + "/creatures.json");
        qaBehaviorLog << "saved groups="
                      << world->GetCreatureGroups().GroupCount()
                      << " companions="
                      << world->GetCreatureGroups().CompanionCount()
                      << std::endl;
      }
    }
    // Fright QA (CUBA_FLIGHT_QA_SCARE=<sec>): one point of damage from the
    // player to the first QA creature; its group should run with it.
    if (const char *scare = std::getenv("CUBA_FLIGHT_QA_SCARE");
        scare != nullptr && qaBehaviorSpawned)
    {
      static const auto since = std::chrono::steady_clock::now();
      static bool scared = false;
      if (!scared &&
          std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
                  .count() >= std::strtof(scare, nullptr))
      {
        scared = true;
        CreatureId first = 0;
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                  (first == 0 || creature.GetId() < first))
              {
                first = creature.GetId();
              }
            });
        if (UCreature *creature = world->GetCreature(first))
        {
          CreatureVitalsSystem::ApplyDamage(*world, *creature, 1.0f,
                                            world->GetGameMode(), "qa",
                                            world->GetControlledCreatureId());
          qaBehaviorLog << "scare " << creature->GetTypeId() << '#' << first
                        << std::endl;
        }
      }
    }
    // Survival allows no hand-made creatures: log what the save brought.
    if (!qaBehaviorSpawned && ingame_frames_seen >= 60 &&
        !ModePolicy::AllowsQaSpawner(world->GetGameMode()))
    {
      qaBehaviorSpawned = true;
    }
    if (!qaBehaviorSpawned && ingame_frames_seen >= 60 &&
        ModePolicy::AllowsQaSpawner(world->GetGameMode()))
    {
      if (auto camera = world->GetCurrentUserCamera())
      {
        qaBehaviorSpawned = true;
        // Face the spawn group (+X) so captures show the mobs.
        camera->SetOrientation(0.0f, -30.0f);
        std::string list(qaBehavior);
        size_t start = 0;
        int slot = 0;
        while (start <= list.size())
        {
          const size_t comma = list.find(',', start);
          const std::string species =
              list.substr(start, comma == std::string::npos ? std::string::npos
                                                            : comma - start);
          start = comma == std::string::npos ? list.size() + 1 : comma + 1;
          if (species.empty())
          {
            continue;
          }
          glm::vec3 pos = camera->GetPosition();
          pos.x += 4.0f + 1.5f * static_cast<float>(slot % 4);
          pos.z += 2.0f * static_cast<float>(slot / 4) - 1.0f;
          ++slot;
          const CreatureId id =
              world->SpawnCreature(species, pos, "", CreatureSpawnSource::Qa);
          // CUBA_FLIGHT_QA_TAME=1: those that can be pets are.
          const CreatureDefinition *kind = world->GetCreatureDefinition(species);
          if (UCreature *pet = world->GetCreature(id);
              pet && kind && kind->ecology.tameable &&
              std::getenv("CUBA_FLIGHT_QA_TAME") != nullptr)
          {
            UCreatureBonds::MakePet(*world, *pet);
          }
          qaBehaviorLog << "spawn " << species << " id=" << id << std::endl;
        }
      }
    }
    // Ride QA (CUBA_FLIGHT_QA_RIDE=1): drop the player onto the
    // first QA creature from 8 blocks and log rider vs back height.
    if (qaBehaviorSpawned && std::getenv("CUBA_FLIGHT_QA_RIDE") != nullptr)
    {
      static CreatureId rideId = 0;
      if (qaBehaviorFrame >= 60 && rideId == 0)
      {
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              // CUBA_FLIGHT_QA_RIDE_SPECIES picks the mount by
              // species (default: first QA creature).
              const char *rideSpecies =
                  std::getenv("CUBA_FLIGHT_QA_RIDE_SPECIES");
              if (rideId == 0 &&
                  creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                  (rideSpecies == nullptr ||
                   creature.GetTypeId() == rideSpecies))
              {
                rideId = creature.GetId();
              }
            });
      }
      if (qaBehaviorFrame == 90)
      {
        if (UCreature *target = world->GetCreature(rideId))
        {
          if (auto camera = world->GetCurrentUserCamera())
          {
            const glm::vec3 p = target->GetBodyOrigin();
            const float top = p.y + target->GetCollisionSize().y;
            camera->SetFreeMove(false);
            const char *dropEnv = std::getenv("CUBA_FLIGHT_QA_RIDE");
            const float drop = std::max(0.3f, std::strtof(dropEnv, nullptr));
            camera->SetPosition(glm::vec3(p.x, top + drop + 1.6f, p.z));
            camera->ResetVerticalPhysics();
          }
        }
      }
      // Hold the mount still while the rider lands (frames 60-170);
      // afterwards it wanders so carrying can be observed.
      if (rideId != 0 && qaBehaviorFrame >= 60 && qaBehaviorFrame < 170)
      {
        if (UCreature *target = world->GetCreature(rideId))
        {
          target->ClearIntent();
        }
      }
      if (rideId != 0 && qaBehaviorFrame >= 90 && qaBehaviorFrame < 900)
      {
        const UCreature *target = world->GetCreature(rideId);
        const UCreature *rider = world->GetControlledCreature();
        if (target && rider)
        {
          const glm::vec3 t = target->GetBodyOrigin();
          const glm::vec3 r = rider->GetBodyOrigin();
          qaBehaviorLog << "ride f=" << qaBehaviorFrame << " rider=" << r.x
                        << "," << r.y << "," << r.z
                        << " mobTop=" << t.y + target->GetCollisionSize().y
                        << " mob=" << t.x << "," << t.z
                        << " dxz=" << std::hypot(r.x - t.x, r.z - t.z);
          const CollisionVolume rv = rider->GetCollisionVolume();
          const auto mount =
              world->FindMountCreatureUnder(r, rv.halfExtents, rider->GetId());
          qaBehaviorLog << " mountFound=" << (mount ? 1 : 0) << " riderInBlock="
                        << world->CheckBlockCollisionVolume(rv);
          if (mount)
          {
            qaBehaviorLog << " backY=" << mount->second;
          }
          const CollisionVolume tv = target->GetCollisionVolume();
          qaBehaviorLog << " volTop=" << tv.center.y + tv.halfExtents.y
                        << " vy="
                        << rider->GetLocomotion().GetVerticalVelocity()
                        << " onGround=" << rider->GetLocomotion().IsOnGround()
                        << " feetY=" << rider->GetLocomotion().GetFeetY()
                        << " anch=" << rider->GetLocomotion().IsFeetAnchored();
          if (auto cam = world->GetCurrentUserCamera())
          {
            qaBehaviorLog << " camY=" << cam->GetPosition().y
                          << " stance=" << cam->GetStanceBlend() << " mountId="
                          << cam->GetLocomotionController().GetMountSupportId();
          }
          qaBehaviorLog << std::endl;
        }
      }
    }
    // Follow-cam on the first QA creature (CUBA_FLIGHT_QA_FOLLOW=1)
    // so captures show limb motion at readable size.
    if (const char *follow = std::getenv("CUBA_FLIGHT_QA_FOLLOW");
        qaBehaviorSpawned && follow != nullptr)
    {
      if (auto camera = world->GetCurrentUserCamera())
      {
        static CreatureId followId = 0;
        // CUBA_FLIGHT_QA_FOLLOW_SITTING=1: rests are random, so go to whichever
        // flyer sits right now and stay until it leaves.
        const UCreature *followed = world->GetCreature(followId);
        if (std::getenv("CUBA_FLIGHT_QA_FOLLOW_SITTING") != nullptr &&
            !(followed && followed->GetIntent().land))
        {
          world->ForEachCreature(
              [&](const UCreature &creature)
              {
                if (creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                    creature.GetIntent().land &&
                    creature.GetLocomotionFacts().onGround)
                {
                  followId = creature.GetId();
                }
              });
        }
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
              {
                return;
              }
              if (followId == 0)
              {
                followId = creature.GetId();
              }
              if (creature.GetId() != followId)
              {
                return;
              }
              const glm::vec3 p = creature.GetBodyOrigin();
              camera->SetFreeMove(true);
              // CUBA_FLIGHT_QA_FOLLOW above 1 is the distance in blocks: a
              // bird does not sit down with the player next to it.
              const float back = std::max(3.0f, std::strtof(follow, nullptr));
              camera->SetPosition(p + glm::vec3(-back, 1.4f, 0.0f));
              camera->SetOrientation(0.0f, back > 3.0f ? 0.0f : -8.0f);
            });
      }
    }
    // Pick QA (CUBA_FLIGHT_QA_PICK=1): aim at each QA creature from
    // the player's eye and log what the view pick returns (it used
    // to return the viewer itself).
    if (qaBehaviorSpawned && qaBehaviorFrame % 30 == 15 &&
        std::getenv("CUBA_FLIGHT_QA_PICK") != nullptr)
    {
      if (auto cam = world->GetCurrentUserCamera())
      {
        const glm::vec3 eye = cam->GetPosition();
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
              {
                return;
              }
              const glm::vec3 size =
                  creature.GetBounds().profile.restSizeBlocks;
              const glm::vec3 aim = creature.GetBodyOrigin() +
                                    glm::vec3(0.0f, size.y * 0.5f, 0.0f) - eye;
              const auto picked = world->PickCreatureByView(eye, aim, 64.0f);
              qaBehaviorLog << "pick f=" << qaBehaviorFrame
                            << " target=" << creature.GetTypeId() << "#"
                            << creature.GetId()
                            << " got=" << (picked ? *picked : 0)
                            << " self=" << world->GetControlledCreatureId()
                            << " dist=" << glm::length(aim) << std::endl;
            });
      }
    }
    if (qaBehaviorSpawned && qaBehaviorFrame % 30 == 0)
    {
      world->ForEachCreature(
          [&](const UCreature &creature)
          {
            if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
            {
              return;
            }
            const glm::vec3 p = creature.GetBodyOrigin();
            const CreatureLocomotionFacts &f = creature.GetLocomotionFacts();
            qaBehaviorLog << "f=" << qaBehaviorFrame << " "
                          << creature.GetTypeId() << "#" << creature.GetId()
                          << " pos=" << p.x << "," << p.y << "," << p.z
                          << " state=" << static_cast<int>(f.state)
                          << " speed=" << f.horizontalSpeed
                          << " phase=" << f.animPhase
                          << " ground=" << f.onGround
                          << " yaw=" << creature.GetYaw() << " box="
                          << creature.GetBounds().profile.restSizeBlocks.x
                          << "x"
                          << creature.GetBounds().profile.restSizeBlocks.z;
            if (auto cam = world->GetCurrentUserCamera())
            {
              const glm::vec3 cp = cam->GetPosition();
              qaBehaviorLog << " cam=" << cp.x << "," << cp.y << "," << cp.z;
            }
            qaBehaviorLog << " blockBelow="
                          << static_cast<int>(
                                 world->GetBlockWorld().GetBlock(glm::ivec3(
                                     static_cast<int>(std::floor(p.x)),
                                     static_cast<int>(std::floor(p.y)) - 1,
                                     static_cast<int>(std::floor(p.z)))))
                          << std::endl;
          });
    }
  }
}

bool PlaceFlightWaterProbe(const std::shared_ptr<UWorld> &world, glm::vec3 &pos)
{
  bool placed_underwater = false;
  if (const char *find_water = std::getenv("CUBA_FLIGHT_FIND_WATER");
      find_water && find_water[0] == '1')
  {
    const UBlockWorld &bw = world->GetBlockWorld();
    UBlockRegistry &reg = world->GetBlockRegistry();
    const int sea_i = world->GetProceduralSettings().SeaLevel;
    const int origin_x = static_cast<int>(std::floor(pos.x));
    const int origin_z = static_cast<int>(std::floor(pos.z));
    float depth_under = 2.5f;
    if (const char *du = std::getenv("CUBA_FLIGHT_WATER_UNDER"))
    {
      depth_under = std::strtof(du, nullptr);
    }
    int best_d2 = 1 << 30;
    glm::ivec3 best(0);
    for (int dz = -64; dz <= 64; dz += 3)
    {
      for (int dx = -64; dx <= 64; dx += 3)
      {
        const int x = origin_x + dx;
        const int z = origin_z + dz;
        int top = -1;
        for (int y = sea_i + 2; y >= sea_i - 40; --y)
        {
          const BlockId id = bw.GetBlock(glm::ivec3(x, y, z));
          if (id == BLOCK_AIR)
          {
            continue;
          }
          if (reg.IsLiquid(id))
          {
            top = y;
          }
          break;
        }
        if (top < 0)
        {
          continue;
        }
        int depth = 0;
        for (int y = top; y > top - 12; --y)
        {
          if (!reg.IsLiquid(bw.GetBlock(glm::ivec3(x, y, z))))
          {
            break;
          }
          ++depth;
        }
        const int d2 = dx * dx + dz * dz;
        if (depth >= 6 && d2 < best_d2)
        {
          best_d2 = d2;
          best = glm::ivec3(x, top, z);
        }
      }
    }
    if (best_d2 < (1 << 30))
    {
      pos =
          glm::vec3(best.x + 0.5f, static_cast<float>(best.y + 1) - depth_under,
                    best.z + 0.5f);
      placed_underwater = true;
      std::cout << "flight-sim: underwater probe at " << best.x << "," << best.y
                << "," << best.z << std::endl;
    }
    else
    {
      std::cout << "flight-sim: underwater probe found no water" << std::endl;
    }
  }
  return placed_underwater;
}

class UFlightAssetGallery
{
public:
  UFlightAssetGallery(std::shared_ptr<UWorld> world_,
                      const std::vector<std::vector<std::string>> &pages)
      : world(std::move(world_)), gallery_pages(pages)
  {
  }
  bool asset_gallery_initialized = false;
  int asset_gallery_page = -1;
  int asset_gallery_floor_y = 0;
  int asset_gallery_start_x = 0;
  int asset_gallery_start_z = 0;
  static constexpr int kAssetGalleryCols = 8;
  static constexpr int kAssetGalleryRows = 5;
  static constexpr int kAssetGallerySpacing = 2;
  std::vector<glm::ivec3> asset_gallery_sample_positions;
  void InstallPage(int page_index)
  {
    if (page_index < 0 || page_index >= static_cast<int>(gallery_pages.size()))
    {
      return;
    }
    UBlockWorld &block_world = world->GetBlockWorld();
    UBlockRegistry &registry = world->GetBlockRegistry();
    std::vector<glm::ivec3> changed;
    changed.reserve(asset_gallery_sample_positions.size() +
                    gallery_pages[page_index].size());
    for (const glm::ivec3 &pos : asset_gallery_sample_positions)
    {
      block_world.SetBlock(pos, BLOCK_AIR);
      changed.push_back(pos);
    }
    asset_gallery_sample_positions.clear();
    const auto &names = gallery_pages[page_index];
    for (size_t slot = 0;
         slot < static_cast<size_t>(kAssetGalleryCols * kAssetGalleryRows);
         ++slot)
    {
      const int x =
          asset_gallery_start_x +
          static_cast<int>(slot % kAssetGalleryCols) * kAssetGallerySpacing;
      const int z =
          asset_gallery_start_z +
          static_cast<int>(slot / kAssetGalleryCols) * kAssetGallerySpacing;
      const glm::ivec3 pos(x, asset_gallery_floor_y + 1, z);
      if (slot >= names.size())
      {
        block_world.SetBlock(pos, BLOCK_AIR);
        changed.push_back(pos);
        continue;
      }
      const BlockId id = registry.GetIdByTypeName(names[slot]);
      if (id == BLOCK_AIR)
      {
        CubatariumLogInfo("AssetGallery",
                          "skipping unresolved block=" + names[slot]);
        block_world.SetBlock(pos, BLOCK_AIR);
      }
      else
      {
        block_world.SetBlock(pos, id);
        asset_gallery_sample_positions.push_back(pos);
      }
      changed.push_back(pos);
    }
    std::unordered_set<glm::ivec3, IVec3Hash> modified_chunks;
    world->GetMeshService().MarkBlocksChunkDirtyBatchFromEdit(
        block_world, &registry, changed, modified_chunks, true, false);
    asset_gallery_page = page_index;
    CubatariumLogInfo("AssetGallery",
                      "page=" + std::to_string(page_index + 1) + "/" +
                          std::to_string(gallery_pages.size()) +
                          " blocks=" + std::to_string(names.size()));
  }
  void Initialize(const std::shared_ptr<UCamera> &camera)
  {
    if (!camera || gallery_pages.empty())
    {
      return;
    }
    camera->SetFreeMove(true);
    const glm::vec3 spawn = camera->GetPosition();
    const int center_x = static_cast<int>(std::floor(spawn.x));
    const int center_z = static_cast<int>(std::floor(spawn.z));
    asset_gallery_start_x =
        center_x - (kAssetGalleryCols - 1) * kAssetGallerySpacing / 2;
    asset_gallery_start_z =
        center_z - (kAssetGalleryRows - 1) * kAssetGallerySpacing / 2;
    asset_gallery_floor_y = static_cast<int>(std::floor(spawn.y)) - 2;
    for (int z = 0; z < kAssetGalleryRows * kAssetGallerySpacing; ++z)
    {
      for (int x = 0; x < kAssetGalleryCols * kAssetGallerySpacing; ++x)
      {
        if (const auto top = world->FindHighestSolidY(
                asset_gallery_start_x + x, asset_gallery_start_z + z))
        {
          asset_gallery_floor_y = (std::max)(asset_gallery_floor_y, *top);
        }
      }
    }
    BlockId floor_id = world->GetBlockRegistry().GetIdByTypeName("stone");
    if (floor_id == BLOCK_AIR)
    {
      floor_id = world->GetBlockRegistry().GetIdByTypeName("dirt");
    }
    if (floor_id == BLOCK_AIR)
    {
      CubatariumLogError("AssetGallery",
                         "no stone or dirt floor block available");
      return;
    }
    UBlockWorld &block_world = world->GetBlockWorld();
    std::vector<glm::ivec3> changed;
    changed.reserve(kAssetGalleryCols * kAssetGalleryRows *
                    kAssetGallerySpacing * kAssetGallerySpacing * 8);
    for (int z = 0; z < kAssetGalleryRows * kAssetGallerySpacing; ++z)
    {
      for (int x = 0; x < kAssetGalleryCols * kAssetGallerySpacing; ++x)
      {
        for (int dy = 1; dy <= 7; ++dy)
        {
          const glm::ivec3 clear_pos(asset_gallery_start_x + x,
                                     asset_gallery_floor_y + dy,
                                     asset_gallery_start_z + z);
          block_world.SetBlock(clear_pos, BLOCK_AIR);
          changed.push_back(clear_pos);
        }
        const glm::ivec3 floor_pos(asset_gallery_start_x + x,
                                   asset_gallery_floor_y,
                                   asset_gallery_start_z + z);
        block_world.SetBlock(floor_pos, floor_id);
        changed.push_back(floor_pos);
      }
    }
    std::unordered_set<glm::ivec3, IVec3Hash> modified_chunks;
    world->GetMeshService().MarkBlocksChunkDirtyBatchFromEdit(
        block_world, &world->GetBlockRegistry(), changed, modified_chunks, true,
        false);
    const glm::vec3 camera_pos(static_cast<float>(center_x) + 0.5f,
                               static_cast<float>(asset_gallery_floor_y) + 9.5f,
                               static_cast<float>(center_z) + 13.5f);
    camera->SetPosition(camera_pos);
    camera->SetOrientation(-90.0f, -32.0f);
    if (auto user = world->GetCurrentUser())
    {
      user->SetPosition(camera_pos);
      user->SetCameraOrientation(-90.0f, -32.0f);
    }
    world->SetWeatherAutoEnabled(false);
    world->SetWeather(UWorld::WeatherType::Clear, 0.0f);
    world->SetWeatherParticlesEnabled(false);
    world->SetWeatherOverlayEnabled(false);
    asset_gallery_initialized = true;
    InstallPage(0);
    CubatariumLogInfo(
        "AssetGallery",
        "initialized floor_y=" + std::to_string(asset_gallery_floor_y) +
            " origin=" + std::to_string(asset_gallery_start_x) + "," +
            std::to_string(asset_gallery_start_z));
  }

private:
  std::shared_ptr<UWorld> world;
  const std::vector<std::vector<std::string>> &gallery_pages;
};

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
    struct FlightInterval
    {
      int frame;
      double wall, time;
      bool forward, stopped;
      glm::vec3 eye;
      double physics, move, block, drain, stream, mesh, render;
      flight_timing::BlockPhases phases;
      int blocked, missing, distance, holes, pending, underfeet, repair_pressure;
      MeshRadiusDiagnostics mesh_radii;
      int64_t steady_us, main_cpu_us;
      int processor;
      double commit_apply, commit_light, io_apply, io_finalize;
      double light_capture, light_apply, light_install, autosave, swap;
      // The visual census can span several frames. Keep the actual refresh
      // counts beside the held values, including pressure from evicted edits.
      int census_calls, census_full, census_incremental, census_hits, census_overflow;
      double refresh_unfinished, refresh_pressure, mesh_dirty, mesh_immediate;
    };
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
              ExportCreatureQaFrames(*core, *world,
                                     geometry_engine->GetShaderManager());
              RunCreatureQaWorldUserProbe(*core, *world);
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
              TickHumanMotionQa(*world, *camera, window, ingame_sec);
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
      const auto path = std::filesystem::path(options.ReportPath).parent_path() /
                        "flight-frames.csv";
      std::ofstream out(path);
      out.imbue(std::locale::classic());
      out.precision(12);
      out << "frame,wall_ms,time_s,forward,stopped,x,y,z,physics_ms,move_ms,block_ms,"
             "drain_ms,stream_ms,mesh_ms,render_ms,blocks_ms,fluids_ms,relight_ms,"
             "visual_ms,edits,columns,reused,sky_rows,blocked,missing,distance,holes,pending,underfeet";
      for (const auto name : flight_timing::LightOriginNames)
        out << ",light_" << name << "_calls,light_" << name << "_ms";
      out << ",near_mesh_repair_pressure,mesh_effective_rd,mesh_radius_census_valid"
             ",focus_missing_mesh_rd,focus_missing_mesh_rd_plus_one,focus_missing_mesh_unknown"
             ",focus_visual_missing_mesh_rd_n,focus_visual_missing_mesh_rd_plus_one_n"
             ",unfinished_visual_rd_n,unfinished_visual_rd_plus_one_n"
             ",steady_us,main_cpu_us,processor,commit_apply_ms,commit_light_ms"
             ",io_apply_ms,io_finalize_ms,light_capture_ms,light_apply_ms,light_install_ms"
             ",autosave_ms,swap_ms,certificate_inputs_ms,certificate_outputs_ms,certificate_sections,certificate_hash_hits"
             ",census_calls,census_full,census_incremental,census_hits,census_overflow"
             ",refresh_unfinished_ms,refresh_pressure_ms,mesh_dirty_ms,mesh_immediate_ms"
             ",physics_light_over_budget,sky_rows_trimmed,physics_light_capture_ms"
             ",physics_light_compute_ms,physics_light_publish_ms";
      out << '\n';
      for (const auto &f : intervals)
      {
        const auto &p = f.phases;
        out << f.frame << ',' << f.wall << ',' << f.time << ',' << f.forward << ','
            << f.stopped << ',' << f.eye.x << ',' << f.eye.y << ',' << f.eye.z << ','
            << f.physics << ',' << f.move << ',' << f.block << ',' << f.drain << ','
            << f.stream << ',' << f.mesh << ',' << f.render << ',' << p.blocks << ','
            << p.fluids << ',' << p.relight << ',' << p.visual << ',' << p.edits << ','
            << p.columns << ',' << p.reused << ',' << p.sky_rows << ','
            << f.blocked << ',' << f.missing << ','
            << f.distance << ',' << f.holes << ',' << f.pending << ',' << f.underfeet;
        for (const auto &origin : p.light_origins)
          out << ',' << origin.calls << ',' << origin.elapsed;
        const auto &bands = f.mesh_radii;
        out << ',' << f.repair_pressure << ',' << bands.rd << ',' << bands.census_valid
            << ',' << bands.witness_rd << ',' << bands.witness_rd_plus_one
            << ',' << bands.witness_unknown << ',' << bands.missing_rd
            << ',' << bands.missing_rd_plus_one << ',' << bands.unfinished_rd
            << ',' << bands.unfinished_rd_plus_one
            << ',' << f.steady_us << ',' << f.main_cpu_us << ',' << f.processor
            << ',' << f.commit_apply << ',' << f.commit_light << ',' << f.io_apply
            << ',' << f.io_finalize << ',' << f.light_capture << ',' << f.light_apply
            << ',' << f.light_install << ',' << f.autosave << ',' << f.swap
            << ',' << p.certificate_inputs_ms << ',' << p.certificate_outputs_ms
            << ',' << p.certificate_sections
            << ',' << p.certificate_hash_hits
            << ',' << f.census_calls << ',' << f.census_full << ',' << f.census_incremental
            << ',' << f.census_hits << ',' << f.census_overflow
            << ',' << f.refresh_unfinished << ',' << f.refresh_pressure
            << ',' << f.mesh_dirty << ',' << f.mesh_immediate
            << ',' << p.physics_light_over_budget << ',' << p.sky_rows_trimmed
            << ',' << p.physics_light_capture_ms << ',' << p.physics_light_compute_ms
            << ',' << p.physics_light_publish_ms;
        out << '\n';
      }
      out.close();
      if (!out || intervals.size() + 1 != static_cast<size_t>(ingame_frames_seen))
        std::cerr << "flight timing data incomplete\n";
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
          report << "  \"native_thread_stacks_after_loop\": " << DescribeNativeThreadStacks().dump() << ",\n";
          TerrainGpuBufferCensus terrainBuffers;
          geometry_engine->InspectTerrainGpuBuffers(terrainBuffers);
          InspectWorldPackedBuffers(*world, terrainBuffers);
          report << "  \"terrain_gpu_buffers_after_loop\": "
                 << DescribeTerrainGpuBuffers(terrainBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus guiBuffers;
          application->InspectGuiGpuBuffers(guiBuffers);
          report << "  \"gui_gpu_buffers_after_loop\": "
                 << DescribeGuiGpuBuffers(guiBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus previewBuffers;
          application->InspectPreviewGpuBuffers(previewBuffers);
          report << "  \"preview_gpu_buffers_after_loop\": "
                 << DescribePreviewGpuBuffers(previewBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus iconReadbacks;
          application->InspectIconReadbackGpuBuffers(iconReadbacks);
          report << "  \"icon_readback_gpu_buffers_after_loop\": "
                 << DescribeIconReadbackGpuBuffers(iconReadbacks.Read()).dump() << ",\n";
          TerrainGpuBufferCensus actorBuffers;
          CreatureMeshGpuCache::Instance().InspectGpuBuffers(actorBuffers);
          InspectCreatureBonePaletteGpu(actorBuffers);
          geometry_engine->InspectActorGpuBuffers(actorBuffers);
          application->InspectActorGpuBuffers(actorBuffers);
          report << "  \"actor_gpu_buffers_after_loop\": "
                 << DescribeActorGpuBuffers(actorBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus geometryBuffers;
          geometry_engine->InspectGeometryGpuBuffers(geometryBuffers);
          report << "  \"geometry_gpu_buffers_after_loop\": "
                 << DescribeGeometryGpuBuffers(geometryBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus effectsBuffers;
          geometry_engine->InspectEffectsGpuBuffers(effectsBuffers);
          window.InspectFlightCaptureGpuBuffers(effectsBuffers);
          report << "  \"effects_gpu_buffers_after_loop\": "
                 << DescribeEffectsGpuBuffers(effectsBuffers.Read()).dump() << ",\n";
          report << "  \"window_capture_gpu_lifetime\": " << nlohmann::json{
              {"before_shutdown", DescribeEffectsGpuBuffers(captureCheckpoint.beforeShutdown)},
              {"after_shutdown", DescribeEffectsGpuBuffers(captureCheckpoint.afterShutdown)}}.dump() << ",\n";
          report << "  \"window_capture_cpu_storage\": " << nlohmann::json{
              {"before_shutdown", DescribeFlightCaptureCpuStorage(captureCheckpoint.cpuBeforeShutdown)},
              {"after_shutdown", DescribeFlightCaptureCpuStorage(captureCheckpoint.cpuAfterShutdown)}}.dump() << ",\n";
          TerrainGpuBufferCensus computeBuffers;
          InspectPersistentComputeGpuBuffers(computeBuffers);
          report << "  \"compute_gpu_buffers_after_loop\": "
                 << DescribeComputeGpuBuffers(computeBuffers.Read()).dump() << ",\n";
          report << "  \"selected_gpu_buffers_after_loop\": " << DescribeSelectedGpuBuffers(
              {&terrainBuffers, &guiBuffers, &previewBuffers, &iconReadbacks, &actorBuffers, &geometryBuffers, &effectsBuffers, &computeBuffers}).dump() << ",\n";
          RenderImageCensus renderImages;
          if (texture_cube_instance)
            texture_cube_instance->InspectRenderImages(renderImages);
          if (const auto &textures = core->GetCreatureTextureStorage())
            textures->InspectRenderImages(renderImages);
          geometry_engine->InspectRenderImages(renderImages);
          application->InspectRenderImages(renderImages);
          report << "  \"render_images_after_loop\": " << DescribeRenderImages(renderImages.Read()).dump() << ",\n";
          const auto checkpoint = ReadWindowsMemoryCheckpoint();
          const auto &process = checkpoint.before;
          report << "  \"windows_gpu_memory_after_loop\": " << DescribeWindowsGpuMemory(checkpoint.driver).dump() << ",\n";
          report << "  \"windows_memory_checkpoint_after_loop\": "
                 << DescribeWindowsMemoryCheckpoint(checkpoint).dump() << ",\n";
          report << "  \"windows_process_memory_after_loop\": " << nlohmann::json{
              {"observed", process.observed}, {"working_set_bytes", process.workingSet},
              {"peak_working_set_bytes", process.peakWorkingSet}, {"private_commit_bytes", process.privateCommit},
              {"peak_private_commit_bytes", process.peakPrivateCommit}}.dump() << ",\n";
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
#endif // !__ANDROID__

} // namespace cutum
