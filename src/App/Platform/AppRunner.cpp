#include "App/Platform/AppRunner.h"

#include "App/Application.h"
#include "App/Core.h"
#include "App/EngineBootstrap.h"
#include "App/Platform/IUPlatformWindow.h"
#include "App/Platform/StartupProgress.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Core/Platform/Log.h"
#include "Core/StallTimer.h"
#include "Gui/Core/GuiMetrics.h"

#include <exception>
#include <optional>
#include <string>

namespace cutum
{

int RunCubatarium(IUPlatformWindow &window, IUPlatformPaths &paths)
{
  try
  {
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

    EngineBootstrapOptions options;
    options.WindowWidth = initW;
    options.WindowHeight = initH;
    options.FontSizePx = 16;
    options.ProgressPolicy =
        StartupProgressPolicy::FromTextRendererThroughStartup;
    options.CatalogDomainName = "desktop";
    options.EmitStallStageMarks = true;

    EngineInstanceGraph graph;
    std::optional<StartupProgress> progress;
    std::string failedStage;
    if (!UEngineBootstrap::BuildAndStartupInteractive(
            window, paths, options, graph, &progress, &failedStage))
    {
      if (failedStage == "text_renderer")
      {
        CubatariumLogError(
            "App", "Failed to initialize text renderer (FreeType/fonts)");
      }
      else
      {
        CubatariumLogError("App",
                           "Failed to initialize geometry engine (shaders/GPU)");
      }
      return -1;
    }

    if (!graph.Application->StartupSucceeded())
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
        graph.Application->UpdateUiScale(size.x, size.y, platform);
      }
    }

    StallStageMark("Startup.tail");
    progress.reset();
    window.Run();

    try
    {
      graph.Core->SaveSystem(paths.ResolveWritable("config.json").string());
    }
    catch (const std::exception &e)
    {
      CubatariumLogError("App", std::string("SaveSystem failed: ") + e.what());
    }
    graph.Reset();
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
