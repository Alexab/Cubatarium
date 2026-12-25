#ifndef CORE_H
#define CORE_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "App/CreateWorldCli.h"
#include "App/ResourcePackBootstrap.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/AudioSettings.h"
#include "App/Settings/RenderSettings.h"
#include "App/Settings/UiSettings.h"
#include "App/WorldLifecycleFacade.h"
#include "Render/Engine/RenderMeshSink.h"
#include "Blocks/BlockDefinition.h"
#include "Game/Interfaces/IUGameContent.h"
#include <array>
#include "World/Environment/EnvironmentConfig.h"
#include "World/Physics/PhysicsProfile.h"
#include "World/View/WorldViewSettings.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include <functional>
#include <vector>

namespace cutum
{

std::filesystem::path GetExecutableDirectory();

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
  friend struct CoreAfterWorldLoadedCallback;
  friend struct LightOnlyCatalogCutoverFixtureAccess;
  friend class UWorldLifecycleFacade;
  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);
  friend class UResourcePackBootstrap;

public:
  UCore(std::shared_ptr<UTextureBaseStorage> texture_base_storage,
        std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
        std::shared_ptr<UObjectLibrary> object_library,
        std::shared_ptr<UItemDefinitionStorage> item_definitions,
        std::shared_ptr<UWorld> world,
        std::shared_ptr<UGeometryEngine> geometries,
        std::shared_ptr<UViewEngine> views);

  ~UCore();
  const std::shared_ptr<UWorld> &GetWorldRootForStorage() const noexcept {return WorldInstance;}
  const std::shared_ptr<UGeometryEngine> &GetGeometryRootForStorage() const noexcept {return GeometryEngineInstance;}

public:
  void LoadConfig(const std::string &config_file_name);
  void EnterGame();
  void LoadSystem(const std::string &config_file_name);
  void SaveSystem(const std::string &config_file_name);
  void SaveConfigFile();

  AppSettingsSnapshot GetAppSettings() const;
  void ApplyAppSettings(const AppSettingsSnapshot &settings);

  ProceduralSettings GetProceduralTemplate() const
  {
    return ProceduralTemplate;
  }
  void SetProceduralTemplate(const ProceduralSettings &settings);

  void CreateNewWorldFromTemplate();

  const std::vector<std::string> &GetWorldList() const { return WorldList; }
  void RefreshWorldList();
  void LoadWorldByName(const std::string &world_name);

  const UiSettings &GetUiSettings() const { return Ui; }
  RenderSettings GetRenderSettings() const { return Render; }
  const AudioSettings &GetAudioSettings() const { return Audio; }
  /// Live audio-settings path from the settings GUI (no config write).
  void ApplyAudioSettingsLive(const AudioSettings &settings);
  /// Window focus loss mutes everything (no config change).
  void SetAudioFocusMuted(bool muted);

  void CreateWorld(const std::string &terrain_type = "");
  void CreateWorldFromProceduralConfig();
  void LoadWorld(const std::string &world_name);
  void LoadLastWorld();
  void SaveWorld(const std::string &world_name);

  void LoadWorldList(const std::string &world_path);

  uint32_t GetWorldSeed() const { return WorldSeed; }
  const ProceduralSettings &GetProceduralSettings() const
  {
    return ProceduralTemplate;
  }
  bool IsStepUpEnabled() const { return StepUpEnabled; }
  bool IsFoliageClimbEnabled() const { return FoliageClimbEnabled; }
  bool IsEntityCollisionEnabled() const { return EntityCollisionEnabled; }
  float GetActivityTickHz() const { return ActivityTickHz; }
  bool IsCreatureMovementDiagEnabled() const
  {
    return CreatureMovementDiagEnabled;
  }
  std::shared_ptr<UObjectLibrary> GetObjectLibrary() const
  {
    return ObjectLibraryInstance;
  }
  template<class Inspector> void InspectCatalogDomain(Inspector &out) const {
    out.BlockStorage(BlockDefinitionsInstance,"core");out.Merge(BlockMergeRegistryInstance);
    out.Placeholder(PlaceholderCacheInstance);out.TextureBases(TextureBaseStorageInstance);
    out.TextureCubes(TextureCubeStorageInstance);out.Library(ObjectLibraryInstance);
    out.World(WorldInstance.get());out.Geometry(GeometryEngineInstance.get());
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
  bool RegisterRuntimeBlock(const BlockDefinition &def,
                            const std::array<std::string, 6> &textureStems);
  BlockEmissionPublication SetRuntimeBlockEmission(BlockId id, int emission);
  void BeginRuntimeBlockBatch();
  void EndRuntimeBlockBatch();
  std::shared_ptr<UTextureCubeStorage> GetTextureCubeStorage() const
  {
    return TextureCubeStorageInstance;
  }
  std::shared_ptr<UCreatureTextureStorage> GetCreatureTextureStorage() const
  {
    return CreatureTextureStorageInstance;
  }

  std::vector<std::string> GetDefaultEnabledResourcePacks() const;
  ResourcePackSelection GetDefaultResourcePackSelection() const;
  void SetDefaultEnabledResourcePacks(const std::vector<std::string> &ids);
  void SetDefaultResourcePackSelection(const ResourcePackSelection &selection);
  std::vector<std::string> GetActiveResourcePacksEnabled() const
  {
    return ActiveResourcePacksEnabled;
  }
  std::vector<InstalledPackInfo> ListInstalledResourcePacks() const;
  bool ApplyResourcePacks(const std::vector<std::string> &enabledIds);
  bool ApplyResourcePacks(const ResourcePackSelection &selection);
  bool AreResourcePacksReady() const
  {
    return ResourcePacksReady;
  }
  void CreateNewWorldWithSettings(const ProceduralSettings &settings,
                                  const std::vector<std::string> &resourcePacks);
  void CreateNewWorldWithSettings(const ProceduralSettings &settings,
                                  const ResourcePackSelection &selection);
  bool CreateWorldHeadless(const CreateWorldCliArgs &args,
                           CreateWorldReport &report);
  std::vector<std::string>
  PeekWorldResourcePacks(const std::string &world_name) const;
  ResourcePackSelection GetCurrentWorldResourcePackSelection() const;
  bool ApplyResourcePacksToCurrentWorld(const ResourcePackSelection &selection);
  bool ApplyResourcePacksInMemory(const ResourcePackSelection &selection);
  WorldViewSettings GetCurrentWorldViewSettings() const;
  bool ApplyViewSettingsToCurrentWorld(const WorldViewSettings &view);
  bool ApplyViewSettingsInMemory(const WorldViewSettings &view);
  /// Persist world_data.json only (view, packs metadata) — no terrain snapshot.
  bool PersistWorldMetadata();

  void ApplyRuntimeStreamingToWorld();

  void PrepareEnterGameWorldList();
  void PrepareStartupWorldCreation();
  void PrepareLoadWorld(const std::string &world_name);
  void FinalizeLoadedWorld();
  void ApplyDefaultEnvironmentToWorld();
  void FinalizeEnterGameSession();
  std::string SetupNewWorldForCreation();
  void ApplyNewWorldCreationRequest(const ProceduralSettings &settings,
                                    const ResourcePackSelection &selection,
                                    const WorldViewSettings &view = {},
                                    WorldGameMode gameMode =
                                        WorldGameMode::Creative,
                                    WorldDifficulty difficulty =
                                        WorldDifficulty::Normal);
  bool NeedsCreateWorldOnStartup() const;
  const std::filesystem::path &GetActiveWorldFolder() const
  {
    return ActiveWorldFolder;
  }
  std::filesystem::path WorldFolderPath(const std::string &world_name) const;
  bool IsWorldFolderAvailable(const std::string &world_name) const;
  void WriteRelocatedWorldLocation(const std::filesystem::path &source,
                                   const std::filesystem::path &destination) const;
  void ActivateRelocatedWorldFolder(std::filesystem::path folder) noexcept;
  void RefreshWorldListAfterSave();

private:
  std::vector<std::string> WorldList;

  std::filesystem::path WorkDir;
  std::filesystem::path ExeDir;

  std::filesystem::path TextureBaseStorageFileName;
  std::filesystem::path TextureCubeStorageFileName;
  std::filesystem::path ObjectsPath;
  std::filesystem::path WorldPath;
  std::filesystem::path ActiveWorldFolder;
  std::filesystem::path ConfigFilePath;

  std::string DefaultWorldName;
  std::string DefaultUserName;

  uint32_t WorldSeed{12345};
  std::string TerrainType{"heightmap"};
  ProceduralSettings ProceduralTemplate;
  int RenderDistanceChunks{4};
  bool StreamingEnabled{true};
  std::string ChunkStorageFormat{"binary"};
  bool StepUpEnabled{true};
  bool FoliageClimbEnabled{true};
  bool EntityCollisionEnabled{true};
  bool RideCarryYawEnabled{false};
  float ActivityTickHz{20.0f};
  bool CreatureSchedulerEnabled{true};
  bool CreatureHabitatSurvivalEnabled{true};
  bool CreatureGroupsEnabled{true};
  bool CreatureEcologyEnabled{true};
  bool CreatureBondsEnabled{true};
  bool CreatureMovementDiagEnabled{false};
  float DefaultTimeOfDay{0.35f};
  float DefaultDayLengthMinutes{10.0f};
  std::string DefaultWeather{"clear"};
  float DefaultLightingMinAmbient{0.12f};
  EnvironmentConfig DefaultEnvironmentConfig{};
  PhysicsProfile ActivePhysicsProfile{PhysicsProfile::Standard};
  PhysicsFeatureFlags PhysicsFlags;
  PhysicsBudgets PhysicsBudgetsConfig = MakeGamePhysicsBudgets();
  RenderSettings Render;
  UiSettings Ui;
  AudioSettings Audio;
  std::unique_ptr<UAudioDirector> AudioDirectorInstance;
  void StartAudioDirectorIfReady();
  ResourcePacksConfig ResourcePacks;
  std::vector<std::string> ActiveResourcePacksEnabled;
  std::vector<std::string> PendingNewWorldResourcePacks;
  ResourcePackSelection PendingNewWorldPackSelection;
  std::optional<ProceduralSettings> PendingNewWorldSettings;
  WorldViewSettings PendingNewWorldViewSettings;
  WorldGameMode PendingNewWorldGameMode{WorldGameMode::Creative};
  WorldDifficulty PendingNewWorldDifficulty{WorldDifficulty::Normal};
  ResourcePackSelection ActivePackSelection;
  bool ResourcePacksReady{false};

  std::shared_ptr<UBlockDefinitionStorage> BlockDefinitionsInstance;
  std::shared_ptr<UBlockMergeRegistry> BlockMergeRegistryInstance;
  std::shared_ptr<UPlaceholderTextureCache> PlaceholderCacheInstance;
  std::shared_ptr<UTextureBaseStorage> TextureBaseStorageInstance;
  std::shared_ptr<UTextureCubeStorage> TextureCubeStorageInstance;
  std::shared_ptr<UCreatureTextureStorage> CreatureTextureStorageInstance;
  std::shared_ptr<UObjectLibrary> ObjectLibraryInstance;
  std::shared_ptr<UItemDefinitionStorage> ItemDefinitionsInstance;
  std::shared_ptr<UGeometryEngine> GeometryEngineInstance;
  std::shared_ptr<UViewEngine> ViewEngineInstance;
  std::shared_ptr<UWorld> WorldInstance;

  URenderMeshSink RenderMeshSink;
  void WireRenderMeshSink();
  void UnwireRenderMeshSink();

  bool ShouldCreateWorldOnStartup() const;
  int RuntimeBlockBatchDepth{0};
  bool RuntimeBlockFlushPending{false};

  UWorldLifecycleFacade WorldLifecycle;
  UResourcePackBootstrap ResourcePackBootstrap;
};

} // namespace cutum
#endif // CORE_H
