#ifndef ENGINE_BOOTSTRAP_H
#define ENGINE_BOOTSTRAP_H

#include "App/Platform/CatalogRuntimeDomainProbe.h"

#include <memory>
#include <optional>
#include <string>

namespace cutum
{

class IUPlatformWindow;
class IUPlatformPaths;
class StartupProgress;
class UTextureBaseStorage;
class UTextureCubeStorage;
class UBlockDefinitionStorage;
class UObjectLibrary;
class UItemDefinitionStorage;
class UViewEngine;
class UWorld;
class UTextRenderer;
class UGeometryEngine;
class UCore;
class UApplication;

struct EngineInstanceGraph
{
  std::shared_ptr<UTextureBaseStorage> TextureBase;
  std::shared_ptr<UTextureCubeStorage> TextureCube;
  std::shared_ptr<UBlockDefinitionStorage> BlockDefinitions;
  std::shared_ptr<UObjectLibrary> ObjectLibrary;
  std::shared_ptr<UItemDefinitionStorage> ItemDefinitions;
  std::shared_ptr<UViewEngine> ViewEngine;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UTextRenderer> TextRenderer;
  std::shared_ptr<UGeometryEngine> GeometryEngine;
  std::shared_ptr<UCore> Core;
  std::shared_ptr<UApplication> Application;

  CatalogLauncherRootsView MakeCatalogRootsView(IUPlatformWindow *window) const;
  void Reset();
};

enum class StartupProgressPolicy
{
  None,
  DuringStartupOnly,
  FromTextRendererThroughStartup
};

struct EngineBootstrapOptions
{
  int WindowWidth{1280};
  int WindowHeight{720};
  int FontSizePx{16};
  StartupProgressPolicy ProgressPolicy{StartupProgressPolicy::None};
  const char *CatalogDomainName{"desktop"};
  bool EmitStallStageMarks{false};
};

class UEngineBootstrap
{
public:
  static EngineInstanceGraph
  CreateHeadlessCore(bool loadDefaultBlockDefinitions = false);

  static bool BuildAndStartupInteractive(
      IUPlatformWindow &window, IUPlatformPaths &paths,
      const EngineBootstrapOptions &options, EngineInstanceGraph &out,
      std::optional<StartupProgress> *retainedProgress = nullptr,
      std::string *outFailedStage = nullptr);
};

} // namespace cutum

#endif // ENGINE_BOOTSTRAP_H
