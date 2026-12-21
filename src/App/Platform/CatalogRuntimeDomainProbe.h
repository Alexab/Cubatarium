#pragma once

#include <memory>
#include <nlohmann/json_fwd.hpp>

namespace cutum
{
class UBlockDefinitionStorage;
class UTextureBaseStorage;
class UTextureCubeStorage;
class UObjectLibrary;
class UWorld;
class UGeometryEngine;
class UCore;
class UApplication;
class IUPlatformWindow;
class TerrainGpuBufferCensus;

struct CatalogLauncherRootsView
{
  const std::shared_ptr<UBlockDefinitionStorage> &blocks;
  const std::shared_ptr<UTextureBaseStorage> &bases;
  const std::shared_ptr<UTextureCubeStorage> &cubes;
  const std::shared_ptr<UObjectLibrary> &objects;
  const std::shared_ptr<UWorld> &world;
  const std::shared_ptr<UGeometryEngine> &geometry;
  const std::shared_ptr<UCore> *core{};
  const std::shared_ptr<UApplication> *application{};
  const IUPlatformWindow *window{};
};

void InspectWorldPackedBuffers(const UWorld &world, TerrainGpuBufferCensus &out);
nlohmann::json DescribeNativeThreadStacks();
void WriteCatalogRuntimeDomain(const UCore &core, const UApplication &application,
                               CatalogLauncherRootsView launcher,
                               const char *entrypoint, const char *phase);
} // namespace cutum
