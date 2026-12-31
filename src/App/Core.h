#ifndef CORE_H
#define CORE_H

#include "App/ConfigStore.h"
#include "App/CoreDependencies.h"
#include "App/CreateWorldCli.h"
#include "App/ResourcePackBootstrap.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/UiSettings.h"
#include "App/WorldLifecycleFacade.h"
#include "Blocks/BlockDefinition.h"
#include "Core/Platform/GameDataRoot.h"
#include "Core/Settings/AudioSettings.h"
#include "Core/Settings/RenderSettings.h"
#include "Game/Interfaces/IUGameContent.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Render/Engine/RenderMeshSink.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/Physics/PhysicsProfile.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

class UWorld;
class UApplication;
class UDesktopPlatformWindow;
class UTextureBaseStorage;
class UTextureCubeStorage;
class UCreatureTextureStorage;
class UCreatureDefinitionStorage;
class UObjectLibrary;
class UItemDefinitionStorage;
class UGeometryEngine;
class UViewEngine;
class UBlockDefinitionStorage;
class UBlockMergeRegistry;
class UPlaceholderTextureCache;
class UAudioDirector;

class UCore : public IUGameContent
{
  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);

public:
  UCore(std::shared_ptr<UTextureBaseStorage> texture_base_storage,
        std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
        std::shared_ptr<UObjectLibrary> object_library,
        std::shared_ptr<UItemDefinitionStorage> item_definitions,
        std::shared_ptr<UWorld> world,
        std::shared_ptr<UGeometryEngine> geometries,
        std::shared_ptr<UViewEngine> views);
  ~UCore();

  const std::shared_ptr<UWorld> &GetWorldRootForStorage() const noexcept
  {
    return WorldInstance;
  }
  const std::shared_ptr<UGeometryEngine> &
  GetGeometryRootForStorage() const noexcept
  {
    return GeometryEngineInstance;
  }

  void LoadConfig(const std::string &config_file_name);
  void EnterGame();
  void LoadSystem(const std::string &config_file_name);
  void SaveSystem(const std::string &config_file_name);
  void SaveConfigFile();

  AppSettingsSnapshot GetAppSettings() const;
  void ApplyAppSettings(const AppSettingsSnapshot &settings);

  ProceduralSettings GetProceduralTemplate() const
  {
    return Config.ProceduralTemplate;
  }
  void SetProceduralTemplate(const ProceduralSettings &settings);

  const std::vector<std::string> &GetWorldList() const
  {
    return WorldLifecycle.GetWorldList();
  }

  const UiSettings &GetUiSettings() const { return Config.Ui; }
  RenderSettings GetRenderSettings() const { return Config.Render; }
  const AudioSettings &GetAudioSettings() const { return Config.Audio; }
  void ApplyAudioSettingsLive(const AudioSettings &settings);
  void SetAudioFocusMuted(bool muted);

  uint32_t GetWorldSeed() const { return Config.WorldSeed; }
  const ProceduralSettings &GetProceduralSettings() const
  {
    return Config.ProceduralTemplate;
  }
  bool IsStepUpEnabled() const { return Config.StepUpEnabled; }
  bool IsFoliageClimbEnabled() const { return Config.FoliageClimbEnabled; }
  bool IsEntityCollisionEnabled() const
  {
    return Config.EntityCollisionEnabled;
  }
  float GetActivityTickHz() const { return Config.ActivityTickHz; }
  bool IsCreatureMovementDiagEnabled() const
  {
    return Config.CreatureMovementDiagEnabled;
  }

  std::shared_ptr<UObjectLibrary> GetObjectLibrary() const
  {
    return ObjectLibraryInstance;
  }
  template <class Inspector> void InspectCatalogDomain(Inspector &out) const
  {
    out.BlockStorage(BlockDefinitionsInstance, "core");
    out.Merge(BlockMergeRegistryInstance);
    out.Placeholder(ResourcePackBootstrap.GetPlaceholderCache());
    out.TextureBases(TextureBaseStorageInstance);
    out.TextureCubes(TextureCubeStorageInstance);
    out.Library(ObjectLibraryInstance);
    out.World(WorldInstance.get());
    out.Geometry(GeometryEngineInstance.get());
  }
  std::shared_ptr<UItemDefinitionStorage> GetItemDefinitionStorage() const
  {
    return ItemDefinitionsInstance;
  }

  const UBlockDefinitionStorage &Blocks() const override;
  const UObjectLibrary &Objects() const override;
  const UCreatureDefinitionStorage &Creatures() const override;
  const UItemDefinitionStorage &Items() const override;
  const WorldGenPack &ActiveWorldGenPack() const override;

  std::shared_ptr<UBlockDefinitionStorage> GetBlockDefinitionStorage() const
  {
    return BlockDefinitionsInstance;
  }
  std::shared_ptr<UBlockMergeRegistry> GetBlockMergeRegistry() const
  {
    return BlockMergeRegistryInstance;
  }
  std::shared_ptr<UPlaceholderTextureCache> GetPlaceholderCache() const
  {
    return ResourcePackBootstrap.GetPlaceholderCache();
  }
  void AttachCatalogServicesForFixture(
      std::shared_ptr<UBlockDefinitionStorage> definitions,
      std::shared_ptr<UBlockMergeRegistry> merge,
      std::shared_ptr<UPlaceholderTextureCache> placeholder);

  bool RegisterRuntimeBlock(const BlockDefinition &def,
                            const std::array<std::string, 6> &textureStems)
  {
    return ResourcePackBootstrap.RegisterRuntimeBlock(MakePackBootstrapDeps(),
                                                      def, textureStems);
  }
  BlockEmissionPublication SetRuntimeBlockEmission(BlockId id, int emission);
  void BeginRuntimeBlockBatch()
  {
    ResourcePackBootstrap.BeginRuntimeBlockBatch();
  }
  void EndRuntimeBlockBatch()
  {
    ResourcePackBootstrap.EndRuntimeBlockBatch(MakePackBootstrapDeps());
  }

  std::shared_ptr<UTextureCubeStorage> GetTextureCubeStorage() const
  {
    return TextureCubeStorageInstance;
  }
  std::shared_ptr<UCreatureTextureStorage> GetCreatureTextureStorage() const
  {
    return CreatureTextureStorageInstance;
  }

  std::vector<std::string> GetDefaultEnabledResourcePacks() const
  {
    return GetDefaultResourcePackSelection().AllIds();
  }
  ResourcePackSelection GetDefaultResourcePackSelection() const
  {
    return UResourcePackBootstrap::ResolveDefaultPackSelection(
        Config.ResourcePacks);
  }
  void SetDefaultEnabledResourcePacks(const std::vector<std::string> &ids);
  void SetDefaultResourcePackSelection(const ResourcePackSelection &selection);
  std::vector<std::string> GetActiveResourcePacksEnabled() const
  {
    return ResourcePackBootstrap.GetActiveResourcePacksEnabled();
  }
  std::vector<InstalledPackInfo> ListInstalledResourcePacks() const
  {
    return UResourcePackResolver::ListInstalled(WorkDir, ExeDir);
  }
  bool ApplyResourcePacks(const std::vector<std::string> &enabledIds);
  bool ApplyResourcePacks(const ResourcePackSelection &selection);
  bool AreResourcePacksReady() const
  {
    return ResourcePackBootstrap.AreResourcePacksReady();
  }

  std::vector<std::string>
  PeekWorldResourcePacks(const std::string &world_name) const
  {
    return UResourcePackBootstrap::PeekWorldResourcePacks(
        WorldFolderPath(world_name));
  }
  ResourcePackSelection GetCurrentWorldResourcePackSelection() const
  {
    return UResourcePackBootstrap::GetCurrentWorldPackSelection(
        WorldInstance.get());
  }
  bool ApplyResourcePacksInMemory(const ResourcePackSelection &selection)
  {
    return ResourcePackBootstrap.ApplyResourcePacksInMemory(
        MakePackBootstrapDeps(), selection);
  }
  bool ApplyResourcePacksToCurrentWorld(const ResourcePackSelection &selection)
  {
    return ApplyResourcePacksInMemory(selection) && PersistWorldMetadata();
  }

  void CreateNewWorldFromTemplate()
  {
    WorldLifecycle.CreateNewWorldFromTemplate(MakeWorldLifecycleDeps());
  }
  void RefreshWorldList()
  {
    WorldLifecycle.RefreshWorldList(MakeWorldLifecycleDeps());
  }
  void LoadWorldByName(const std::string &world_name)
  {
    WorldLifecycle.LoadWorldByName(MakeWorldLifecycleDeps(), world_name);
  }
  void CreateWorld(const std::string &terrain_type = "")
  {
    WorldLifecycle.CreateWorld(MakeWorldLifecycleDeps(), terrain_type);
  }
  void CreateWorldFromProceduralConfig()
  {
    WorldLifecycle.CreateWorldFromProceduralConfig(MakeWorldLifecycleDeps());
  }
  void LoadWorld(const std::string &world_name)
  {
    WorldLifecycle.LoadWorld(MakeWorldLifecycleDeps(), world_name);
  }
  void LoadLastWorld()
  {
    WorldLifecycle.LoadLastWorld(MakeWorldLifecycleDeps());
  }
  void SaveWorld(const std::string &world_name)
  {
    WorldLifecycle.SaveWorld(MakeWorldLifecycleDeps(), world_name);
  }
  void LoadWorldList(const std::string &world_path)
  {
    WorldLifecycle.LoadWorldList(MakeWorldLifecycleDeps(), world_path);
  }
  void CreateNewWorldWithSettings(const ProceduralSettings &settings,
                                  const std::vector<std::string> &resourcePacks)
  {
    WorldLifecycle.CreateNewWorldWithSettings(MakeWorldLifecycleDeps(),
                                              settings, resourcePacks);
  }
  void CreateNewWorldWithSettings(const ProceduralSettings &settings,
                                  const ResourcePackSelection &selection)
  {
    WorldLifecycle.CreateNewWorldWithSettings(MakeWorldLifecycleDeps(),
                                              settings, selection);
  }
  bool CreateWorldHeadless(const CreateWorldCliArgs &args,
                           CreateWorldReport &report)
  {
    return WorldLifecycle.CreateWorldHeadless(MakeWorldLifecycleDeps(), args,
                                              report);
  }
  WorldViewSettings GetCurrentWorldViewSettings() const
  {
    return WorldLifecycle.GetCurrentWorldViewSettings(
        MakeWorldLifecycleDepsConst());
  }
  bool ApplyViewSettingsInMemory(const WorldViewSettings &view)
  {
    return WorldLifecycle.ApplyViewSettingsInMemory(MakeWorldLifecycleDeps(),
                                                    view);
  }
  bool ApplyViewSettingsToCurrentWorld(const WorldViewSettings &view)
  {
    return ApplyViewSettingsInMemory(view) && PersistWorldMetadata();
  }
  bool PersistWorldMetadata()
  {
    return WorldLifecycle.PersistWorldMetadata(MakeWorldLifecycleDeps());
  }

  void ApplyRuntimeStreamingToWorld()
  {
    WorldLifecycle.ApplyRuntimeStreamingToWorld(MakeWorldLifecycleDeps());
  }
  void OnAfterWorldDataLoaded()
  {
    ResourcePackBootstrap.ApplyResourcePacksAfterWorldDataLoaded(
        MakePackBootstrapDeps());
  }
  void WireRenderMeshSink();

  void PrepareEnterGameWorldList()
  {
    WorldLifecycle.PrepareEnterGameWorldList(MakeWorldLifecycleDeps());
  }
  void PrepareStartupWorldCreation()
  {
    WorldLifecycle.PrepareStartupWorldCreation(MakeWorldLifecycleDeps());
  }
  void PrepareLoadWorld(const std::string &world_name)
  {
    WorldLifecycle.PrepareLoadWorld(MakeWorldLifecycleDeps(), world_name);
  }
  void FinalizeLoadedWorld()
  {
    WorldLifecycle.FinalizeLoadedWorld(MakeWorldLifecycleDeps());
  }
  void ApplyDefaultEnvironmentToWorld()
  {
    WorldLifecycle.ApplyDefaultEnvironmentToWorld(MakeWorldLifecycleDeps());
  }
  void FinalizeEnterGameSession()
  {
    WorldLifecycle.FinalizeEnterGameSession(MakeWorldLifecycleDeps());
  }
  std::string SetupNewWorldForCreation()
  {
    return WorldLifecycle.SetupNewWorldForCreation(MakeWorldLifecycleDeps());
  }
  void ApplyNewWorldCreationRequest(
      const ProceduralSettings &settings,
      const ResourcePackSelection &selection,
      const WorldViewSettings &view = {},
      WorldGameMode gameMode = WorldGameMode::Creative,
      WorldDifficulty difficulty = WorldDifficulty::Normal,
      bool allowCheats = true)
  {
    WorldLifecycle.ApplyNewWorldCreationRequest(
        MakeWorldLifecycleDeps(), settings, selection, view, gameMode,
        difficulty, allowCheats);
  }
  bool NeedsCreateWorldOnStartup() const
  {
    return WorldLifecycle.ShouldCreateWorldOnStartup(
        MakeWorldLifecycleDepsConst());
  }
  const std::filesystem::path &GetActiveWorldFolder() const
  {
    return ActiveWorldFolder;
  }
  std::filesystem::path WorldFolderPath(const std::string &world_name) const
  {
    return WorldLifecycle.WorldFolderPath(MakeWorldLifecycleDepsConst(),
                                          world_name);
  }
  bool IsWorldFolderAvailable(const std::string &world_name) const
  {
    return WorldLifecycle.IsWorldFolderAvailable(MakeWorldLifecycleDepsConst(),
                                                 world_name);
  }
  void WriteRelocatedWorldLocation(
      const std::filesystem::path &source,
      const std::filesystem::path &destination) const
  {
    WorldLifecycle.WriteRelocatedWorldLocation(MakeWorldLifecycleDepsConst(),
                                               source, destination);
  }
  void ActivateRelocatedWorldFolder(std::filesystem::path folder) noexcept
  {
    ActiveWorldFolder = std::move(folder);
  }
  void RefreshWorldListAfterSave()
  {
    WorldLifecycle.RefreshWorldListAfterSave(MakeWorldLifecycleDeps());
  }

  ResourcePackBootstrapDeps MakePackBootstrapDeps() const;
  WorldLifecycleDeps MakeWorldLifecycleDeps();
  WorldLifecycleDeps MakeWorldLifecycleDepsConst() const;

private:
  void ApplyLoadedConfigToWorld();
  void StartAudioDirectorIfReady();
  void UnwireRenderMeshSink();

  std::filesystem::path WorkDir;
  std::filesystem::path ExeDir;
  std::filesystem::path TextureBaseStorageFileName;
  std::filesystem::path TextureCubeStorageFileName;
  std::filesystem::path ObjectsPath;
  std::filesystem::path WorldPath;
  std::filesystem::path ActiveWorldFolder;
  std::filesystem::path ConfigFilePath;

  EngineConfigData Config;
  std::unique_ptr<UAudioDirector> AudioDirectorInstance;

  std::shared_ptr<UBlockDefinitionStorage> BlockDefinitionsInstance;
  std::shared_ptr<UBlockMergeRegistry> BlockMergeRegistryInstance;
  std::shared_ptr<UTextureBaseStorage> TextureBaseStorageInstance;
  std::shared_ptr<UTextureCubeStorage> TextureCubeStorageInstance;
  std::shared_ptr<UCreatureTextureStorage> CreatureTextureStorageInstance;
  std::shared_ptr<UObjectLibrary> ObjectLibraryInstance;
  std::shared_ptr<UItemDefinitionStorage> ItemDefinitionsInstance;
  std::shared_ptr<UGeometryEngine> GeometryEngineInstance;
  std::shared_ptr<UViewEngine> ViewEngineInstance;
  std::shared_ptr<UWorld> WorldInstance;

  URenderMeshSink RenderMeshSink;
  UWorldLifecycleFacade WorldLifecycle;
  UResourcePackBootstrap ResourcePackBootstrap;
};

} // namespace cutum
#endif // CORE_H
