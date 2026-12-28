#include "App/Platform/AppRunner.h"
#include "App/Application.h"
#include "App/CatalogApplyEntry.h"
#include "App/Core.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "App/Platform/IUPlatformWindow.h"
#include "App/Platform/LauncherCatalogHooks.h"
#include "Core/Platform/Log.h"
#include "App/Platform/StartupProgress.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/StallTimer.h"
#include "Gui/Core/GuiMetrics.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Objects/ObjectLibrary.h"
#include <exception>
#include <memory>
#include <optional>
#include <string>

namespace cutum
{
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
#endif

} // namespace cutum
