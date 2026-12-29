#ifndef CORE_DEPENDENCIES_H
#define CORE_DEPENDENCIES_H

#include "App/ConfigStore.h"
#include "ResourcePacks/ResourcePackResolver.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

class UCore;
class UWorld;
class UBlockDefinitionStorage;
class UBlockMergeRegistry;
class UTextureBaseStorage;
class UTextureCubeStorage;
class UCreatureTextureStorage;
class UObjectLibrary;
class UItemDefinitionStorage;
class UResourcePackBootstrap;

struct ResourcePackBootstrapDeps
{
  const UCore &Core;
  const std::filesystem::path &WorkDir;
  const std::filesystem::path &ExeDir;
  const std::filesystem::path &ObjectsPath;
  const ResourcePacksConfig &ResourcePacks;
  const std::vector<std::string> &PendingNewWorldResourcePacks;
  const ResourcePackSelection &PendingNewWorldPackSelection;
  const std::shared_ptr<UWorld> &World;
  const std::shared_ptr<UBlockDefinitionStorage> &BlockDefinitions;
  const std::shared_ptr<UBlockMergeRegistry> &BlockMergeRegistry;
  const std::shared_ptr<UTextureBaseStorage> &TextureBase;
  const std::shared_ptr<UTextureCubeStorage> &TextureCube;
  const std::shared_ptr<UCreatureTextureStorage> &CreatureTextures;
  const std::shared_ptr<UObjectLibrary> &ObjectLibrary;
  const std::shared_ptr<UItemDefinitionStorage> &ItemDefinitions;
};

struct WorldLifecycleDeps
{
  UCore &Core;
  EngineConfigData &Config;
  const std::filesystem::path &ExeDir;
  std::filesystem::path &WorldPath;
  const std::filesystem::path &ConfigFilePath;
  std::filesystem::path &ActiveWorldFolder;
  const std::shared_ptr<UWorld> &World;
  const std::shared_ptr<UBlockMergeRegistry> &BlockMergeRegistry;
  const std::shared_ptr<UObjectLibrary> &ObjectLibrary;
  UResourcePackBootstrap &PackBootstrap;
};

} // namespace cutum

#endif // CORE_DEPENDENCIES_H
