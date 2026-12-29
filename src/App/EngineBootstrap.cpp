#include "App/EngineBootstrap.h"

#include "App/Application.h"
#include "App/CatalogApplyEntry.h"
#include "App/Core.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "App/Platform/IUPlatformWindow.h"
#include "App/Platform/LauncherCatalogHooks.h"
#include "App/Platform/StartupProgress.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Core/Platform/Log.h"
#include "Core/StallTimer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Objects/ObjectLibrary.h"

namespace cutum
{

CatalogLauncherRootsView
EngineInstanceGraph::MakeCatalogRootsView(IUPlatformWindow *window) const
{
  return CatalogLauncherRootsView{BlockDefinitions,
                                  TextureBase,
                                  TextureCube,
                                  ObjectLibrary,
                                  World,
                                  GeometryEngine,
                                  &Core,
                                  &Application,
                                  window};
}

void EngineInstanceGraph::Reset()
{
  Application.reset();
  TextRenderer.reset();
  GeometryEngine.reset();
  ViewEngine.reset();
  Core.reset();
  World.reset();
  ItemDefinitions.reset();
  ObjectLibrary.reset();
  BlockDefinitions.reset();
  TextureCube.reset();
  TextureBase.reset();
}

EngineInstanceGraph
UEngineBootstrap::CreateHeadlessCore(bool loadDefaultBlockDefinitions)
{
  EngineInstanceGraph graph;
  graph.TextureBase = std::make_shared<UTextureBaseStorage>();
  graph.TextureCube =
      std::make_shared<UTextureCubeStorage>(graph.TextureBase);
  graph.BlockDefinitions = std::make_shared<UBlockDefinitionStorage>();
  graph.ObjectLibrary = std::make_shared<UObjectLibrary>();
  graph.ItemDefinitions = std::make_shared<UItemDefinitionStorage>();
  graph.ViewEngine = std::make_shared<UViewEngine>();
  graph.World =
      std::make_shared<UWorld>(graph.TextureCube, graph.ViewEngine);
  graph.Core = std::make_shared<UCore>(
      graph.TextureBase, graph.TextureCube, graph.ObjectLibrary,
      graph.ItemDefinitions, graph.World, nullptr, graph.ViewEngine);

  if (loadDefaultBlockDefinitions)
  {
    graph.BlockDefinitions->Load("models/blocks");
  }
  graph.TextureCube->SetBlockDefinitions(graph.BlockDefinitions);
  graph.World->SetBlockDefinitionStorage(graph.BlockDefinitions);
  return graph;
}

bool UEngineBootstrap::BuildAndStartupInteractive(
    IUPlatformWindow &window, IUPlatformPaths &paths,
    const EngineBootstrapOptions &options, EngineInstanceGraph &out,
    std::optional<StartupProgress> *retainedProgress,
    std::string *outFailedStage)
{
  IUPlatformPaths::SetGlobal(
      std::shared_ptr<IUPlatformPaths>(&paths, [](IUPlatformPaths *) {}));

  out.TextureBase = std::make_shared<UTextureBaseStorage>();
  out.TextureCube = std::make_shared<UTextureCubeStorage>(out.TextureBase);
  out.BlockDefinitions = std::make_shared<UBlockDefinitionStorage>();
  out.ObjectLibrary = std::make_shared<UObjectLibrary>();
  out.ItemDefinitions = std::make_shared<UItemDefinitionStorage>();
  out.ViewEngine = std::make_shared<UViewEngine>();
  out.World = std::make_shared<UWorld>(out.TextureCube, out.ViewEngine);
  out.TextRenderer = std::make_shared<UTextRenderer>();

  if (options.EmitStallStageMarks)
  {
    StallStageMark("storages+UWorld ctor");
    CubatariumLogInfo("App", "Initializing text renderer...");
  }
  if (!out.TextRenderer->Initialize(options.FontSizePx))
  {
    if (outFailedStage)
    {
      *outFailedStage = "text_renderer";
    }
    return false;
  }
  out.TextRenderer->SetWindowSize(options.WindowWidth, options.WindowHeight);
  if (options.EmitStallStageMarks)
  {
    StallStageMark("text_renderer.Initialize");
  }

  std::optional<StartupProgress> localProgress;
  std::optional<StartupProgress> *activeProgress =
      retainedProgress ? retainedProgress : &localProgress;
  if (options.ProgressPolicy ==
      StartupProgressPolicy::FromTextRendererThroughStartup)
  {
    activeProgress->emplace(window, *out.TextRenderer);
  }

  out.GeometryEngine = std::make_shared<UGeometryEngine>(
      out.World, out.TextureBase, out.TextureCube, out.TextRenderer);
  if (options.EmitStallStageMarks)
  {
    CubatariumLogInfo("App", "Initializing geometry engine...");
  }
  if (!out.GeometryEngine->InitEngine())
  {
    activeProgress->reset();
    if (outFailedStage)
    {
      *outFailedStage = "geometry_engine";
    }
    return false;
  }
  if (options.EmitStallStageMarks)
  {
    StallStageMark("geometry_engine.InitEngine");
  }

  out.Core = std::make_shared<UCore>(
      out.TextureBase, out.TextureCube, out.ObjectLibrary,
      out.ItemDefinitions, out.World, out.GeometryEngine, out.ViewEngine);
  out.GeometryEngine->SetGameContent(out.Core.get());
  out.TextureCube->SetBlockDefinitions(out.BlockDefinitions);
  out.World->SetBlockDefinitionStorage(out.BlockDefinitions);

  window.SetInstances(out.Core, out.World, out.GeometryEngine, out.ViewEngine);
  window.SetTextRenderer(out.TextRenderer);

  out.Application = std::make_shared<UApplication>(
      out.Core, out.World, out.GeometryEngine, out.ViewEngine,
      out.TextRenderer, out.GeometryEngine->GetShaderManager(),
      out.BlockDefinitions);
  window.SetApplication(out.Application);

  if (options.EmitStallStageMarks)
  {
    StallStageMark("UCore+Application ctor");
    CubatariumLogInfo("App", "Starting application...");
  }

  const CatalogLauncherRootsView launcherRoots =
      out.MakeCatalogRootsView(&window);
  const CatalogApplyScope catalogScope(*out.Core, &launcherRoots,
                                       ReadLauncherCatalog,
                                       LauncherResourcesCurrent);
  if (options.ProgressPolicy == StartupProgressPolicy::DuringStartupOnly)
  {
    localProgress.emplace(window, *out.TextRenderer);
  }
  out.Application->Startup(paths.ResolveWritable("config.json").string());
  if (options.ProgressPolicy == StartupProgressPolicy::DuringStartupOnly)
  {
    localProgress.reset();
  }
  if (options.CatalogDomainName)
  {
    WriteCatalogRuntimeDomain(*out.Core, *out.Application, launcherRoots,
                              options.CatalogDomainName, "menu");
  }
  return true;
}

} // namespace cutum
