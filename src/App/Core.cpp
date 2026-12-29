#include "App/Core.h"

#include "Audio/AudioDirector.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Platform/Log.h"
#include "Core/StallTimer.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "World/Core/World.h"
#include "World/Core/WorldOwnedCallbacks.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include "WorldGen/Core/WorldGenPack.h"

#include <iostream>

namespace cutum
{

const UBlockDefinitionStorage &UCore::Blocks() const
{
  static const UBlockDefinitionStorage kEmpty;
  return BlockDefinitionsInstance ? *BlockDefinitionsInstance : kEmpty;
}

const UObjectLibrary &UCore::Objects() const
{
  static const UObjectLibrary kEmpty;
  return ObjectLibraryInstance ? *ObjectLibraryInstance : kEmpty;
}

const UCreatureDefinitionStorage &UCore::Creatures() const
{
  static const UCreatureDefinitionStorage kEmpty;
  if (WorldInstance)
  {
    if (const auto &storage = WorldInstance->GetCreatureDefinitionStorage())
    {
      return *storage;
    }
  }
  return kEmpty;
}

const UItemDefinitionStorage &UCore::Items() const
{
  static const UItemDefinitionStorage kEmpty;
  return ItemDefinitionsInstance ? *ItemDefinitionsInstance : kEmpty;
}

const WorldGenPack &UCore::ActiveWorldGenPack() const
{
  return UWorldGenPack::Get();
}

UCore::UCore(std::shared_ptr<UTextureBaseStorage> textureBaseStorage,
             std::shared_ptr<UTextureCubeStorage> textureCubeStorage,
             std::shared_ptr<UObjectLibrary> objectLibrary,
             std::shared_ptr<UItemDefinitionStorage> itemDefinitions,
             std::shared_ptr<UWorld> world,
             std::shared_ptr<UGeometryEngine> geometries,
             std::shared_ptr<UViewEngine> views)
    : TextureBaseStorageInstance(std::move(textureBaseStorage)),
      TextureCubeStorageInstance(std::move(textureCubeStorage)),
      ObjectLibraryInstance(std::move(objectLibrary)),
      ItemDefinitionsInstance(std::move(itemDefinitions)),
      GeometryEngineInstance(std::move(geometries)),
      ViewEngineInstance(std::move(views)), WorldInstance(std::move(world))
{
}

UCore::~UCore()
{
  if (AudioDirectorInstance)
  {
    AudioDirectorInstance->Stop();
    AudioDirectorInstance.reset();
  }
  CreatureGltfCache::Instance().Clear();
  UnwireRenderMeshSink();
}

ResourcePackBootstrapDeps UCore::MakePackBootstrapDeps() const
{
  return ResourcePackBootstrapDeps{
      *this,
      WorkDir,
      ExeDir,
      ObjectsPath,
      Config.ResourcePacks,
      WorldLifecycle.GetPendingNewWorldResourcePacks(),
      WorldLifecycle.GetPendingNewWorldPackSelection(),
      WorldInstance,
      BlockDefinitionsInstance,
      BlockMergeRegistryInstance,
      TextureBaseStorageInstance,
      TextureCubeStorageInstance,
      CreatureTextureStorageInstance,
      ObjectLibraryInstance,
      ItemDefinitionsInstance};
}

WorldLifecycleDeps UCore::MakeWorldLifecycleDeps()
{
  return WorldLifecycleDeps{
      *this,
      Config,
      ExeDir,
      WorldPath,
      ConfigFilePath,
      ActiveWorldFolder,
      WorldInstance,
      BlockMergeRegistryInstance,
      ObjectLibraryInstance,
      ResourcePackBootstrap};
}

WorldLifecycleDeps UCore::MakeWorldLifecycleDepsConst() const
{
  auto &self = const_cast<UCore &>(*this);
  return self.MakeWorldLifecycleDeps();
}

void UCore::AttachCatalogServicesForFixture(
    std::shared_ptr<UBlockDefinitionStorage> definitions,
    std::shared_ptr<UBlockMergeRegistry> merge,
    std::shared_ptr<UPlaceholderTextureCache> placeholder)
{
  BlockDefinitionsInstance = std::move(definitions);
  BlockMergeRegistryInstance = std::move(merge);
  ResourcePackBootstrap.SetPlaceholderCache(std::move(placeholder));
  if (WorldInstance)
  {
    WorldInstance->SetBlockDefinitionStorage(BlockDefinitionsInstance);
    WorldInstance->SetBlockMergeRegistry(BlockMergeRegistryInstance);
    WorldInstance->GetBlockWorld().SetFluidDefinitions(
        BlockDefinitionsInstance.get());
  }
}

void UCore::WireRenderMeshSink()
{
  RenderMeshSink.Attach(GeometryEngineInstance.get());
  if (WorldInstance)
  {
    WorldInstance->GetMeshService().SetMeshSink(&RenderMeshSink);
  }
}

void UCore::UnwireRenderMeshSink()
{
  if (WorldInstance)
  {
    WorldInstance->GetMeshService().SetMeshSink(nullptr);
  }
  RenderMeshSink.Attach(nullptr);
}

void UCore::ApplyLoadedConfigToWorld()
{
  WorldLifecycle.ApplyLoadedConfigToWorld(
      MakeWorldLifecycleDeps(), GeometryEngineInstance.get(),
      CreatureTextureStorageInstance);
}

void UCore::LoadConfig(const std::string &configFileName)
{
  const StartupPaths startup = UConfigStore::ResolveStartupPaths(configFileName);
  WorkDir = startup.WorkDir;
  ExeDir = startup.ExeDir;
  WorldPath = startup.WorldPath;
  ConfigFilePath = startup.ConfigFilePath;

  bool configFound = false;
  std::string parseError;
  if (!UConfigStore::LoadFromFile(ConfigFilePath, Config, &configFound, true,
                                  &parseError))
  {
    std::cerr << "JSON parsing error: " << parseError << std::endl;
    CubatariumLogError("App", "LoadConfig JSON error: " + parseError);
    return;
  }
  if (!configFound)
  {
    std::cout << "Config not found, will create: " << ConfigFilePath.string()
              << std::endl;
  }

  try
  {
    TextureBaseStorageFileName = WorkDir / "textures" / "blocks";
    TextureCubeStorageFileName = WorkDir / "models" / "blocks";
    ObjectsPath = WorkDir / "objects";

    BlockDefinitionsInstance = std::make_shared<UBlockDefinitionStorage>();
    BlockMergeRegistryInstance = std::make_shared<UBlockMergeRegistry>();

    StallStageMark("LoadConfig.pre-placeholder");
    ResourcePackBootstrap.InitPlaceholderCache(MakePackBootstrapDeps());
    StallStageMark("LoadConfig.InitPlaceholderCache");

    WorldInstance->SetBlockMergeRegistry(BlockMergeRegistryInstance);
    WorldInstance->SetOnAfterWorldDataLoaded(CoreAfterWorldLoadedCallback{this});
    WorldInstance->SetBlockDefinitionStorage(BlockDefinitionsInstance);

    ResourcePackBootstrap.InitCreatureAndSkinAssets(
        MakePackBootstrapDeps(), CreatureTextureStorageInstance);

    const ResourcePackSelection defaultPacks =
        GetDefaultResourcePackSelection();
    WorldInstance->SetResourcePackSelection(defaultPacks.Primary,
                                            defaultPacks.Secondary,
                                            defaultPacks.WorldgenOwner);
    WorldInstance->SetProceduralSettings(Config.ProceduralTemplate, false);
    if (!ApplyResourcePacks(defaultPacks))
    {
      ResourcePackBootstrap.SetResourcePacksReady(false);
      std::cerr << "ERROR: failed to apply default resource packs at startup. "
                << "Fix resource_packs in config or install missing packs."
                << std::endl;
    }
    else if (auto user = WorldInstance->GetCurrentUser())
    {
      WorldInstance->EnsurePlayerHotbarCount(
          user, static_cast<size_t>(Config.Ui.HotbarCount));
    }
    StallStageMark("LoadConfig.ApplyResourcePacks");

    ApplyLoadedConfigToWorld();
    StartAudioDirectorIfReady();
  }
  catch (const std::exception &e)
  {
    std::cerr << "LoadConfig error: " << e.what() << std::endl;
    CubatariumLogError("App", std::string("LoadConfig error: ") + e.what());
  }
}

void UCore::EnterGame()
{
  try
  {
    WorldLifecycle.EnterGameWorld(MakeWorldLifecycleDeps());
  }
  catch (const std::exception &e)
  {
    std::cerr << "Core::EnterGame error: " << e.what() << std::endl;
    CreateWorld();
  }
}

void UCore::LoadSystem(const std::string &configFileName)
{
  LoadConfig(configFileName);
  EnterGame();
}

void UCore::SaveConfigFile()
{
  if (ConfigFilePath.empty())
  {
    ConfigFilePath = ExeDir / "config.json";
  }
  std::string error;
  if (!UConfigStore::SaveToFileAtomically(ConfigFilePath, Config, &error))
  {
    std::cerr << "Failed to write config: " << ConfigFilePath.string() << " ("
              << error << ")" << std::endl;
  }
}

void UCore::SaveSystem(const std::string &configFileName)
{
  if (!WorldInstance->GetWorldName().empty())
  {
    Config.DefaultWorldName = WorldInstance->GetWorldName();
  }
  if (!WorldInstance->GetCurrentUserName().empty())
  {
    Config.DefaultUserName = WorldInstance->GetCurrentUserName();
  }
  Config.WorldSeed = Config.ProceduralTemplate.Seed;
  Config.DefaultEnvironmentConfig = WorldInstance->GetEnvironmentConfig();
  Config.DefaultTimeOfDay = Config.DefaultEnvironmentConfig.TimeOfDay;
  Config.DefaultDayLengthMinutes =
      Config.DefaultEnvironmentConfig.DayLengthMinutes;
  Config.DefaultWeather = WorldInstance->GetWeatherName();
  Config.DefaultLightingMinAmbient =
      WorldInstance->GetLightingSettings().MinAmbient;

  if (ConfigFilePath.empty())
  {
    ConfigFilePath = ExeDir / configFileName;
  }

  SaveConfigFile();
  if ((!WorldInstance->GetWorldName().empty() || !ActiveWorldFolder.empty()) &&
      !WorldInstance->IsBackgroundQuiesceFinished())
  {
    SaveWorld(WorldInstance->GetWorldName());
  }
}

AppSettingsSnapshot UCore::GetAppSettings() const
{
  return UConfigStore::ToAppSettingsSnapshot(
      Config, GetDefaultResourcePackSelection());
}

void UCore::ApplyAppSettings(const AppSettingsSnapshot &settings)
{
  UConfigStore::ApplyAppSettingsSnapshot(Config, settings);
  if (AudioDirectorInstance)
  {
    AudioDirectorInstance->ApplySettings(Config.Audio);
  }
  if (!settings.DefaultResourcePacks.Primary.empty())
  {
    SetDefaultResourcePackSelection(settings.DefaultResourcePacks);
  }
  else if (!settings.DefaultResourcePacksEnabled.empty())
  {
    SetDefaultEnabledResourcePacks(settings.DefaultResourcePacksEnabled);
  }
  ApplyLoadedConfigToWorld();
}

void UCore::StartAudioDirectorIfReady()
{
  if (AudioDirectorInstance)
  {
    return;
  }
  AudioDirectorInstance = std::make_unique<UAudioDirector>();
  AudioDirectorInstance->Start(Config.Audio, WorkDir / "content" / "audio",
                               ExeDir / "audio" / "sounds",
                               ExeDir / "audio" / "music");
}

void UCore::ApplyAudioSettingsLive(const AudioSettings &settings)
{
  Config.Audio = ClampAudioSettings(settings);
  if (AudioDirectorInstance)
  {
    AudioDirectorInstance->ApplySettings(Config.Audio);
  }
}

void UCore::SetAudioFocusMuted(bool muted)
{
  if (AudioDirectorInstance)
  {
    AudioDirectorInstance->SetFocusMuted(muted);
  }
}

void UCore::SetProceduralTemplate(const ProceduralSettings &settings)
{
  Config.ProceduralTemplate.Generator = settings.Generator;
  Config.ProceduralTemplate.Seed = settings.Seed;
  Config.WorldSeed = settings.Seed;
  ResetToGeneratorDefaults(Config.ProceduralTemplate);
  Config.ProceduralTemplate.AsyncRelight = settings.AsyncRelight;
  Config.TerrainType =
      ProceduralGeneratorToString(Config.ProceduralTemplate.Generator);
}

void UCore::SetDefaultEnabledResourcePacks(const std::vector<std::string> &ids)
{
  Config.ResourcePacks.DefaultEnabled = ids;
  Config.ResourcePacks.DefaultPrimary = ids;
  Config.ResourcePacks.DefaultSecondary.clear();
}

void UCore::SetDefaultResourcePackSelection(
    const ResourcePackSelection &selection)
{
  Config.ResourcePacks.DefaultPrimary = selection.Primary;
  Config.ResourcePacks.DefaultSecondary = selection.Secondary;
  Config.ResourcePacks.DefaultEnabled = selection.AllIds();
}

bool UCore::ApplyResourcePacks(const std::vector<std::string> &enabledIds)
{
  const bool ok = ResourcePackBootstrap.ApplyResourcePacks(
      MakePackBootstrapDeps(), enabledIds);
  ResourcePackBootstrap.SetResourcePacksReady(ok);
  return ok;
}

bool UCore::ApplyResourcePacks(const ResourcePackSelection &selectionIn)
{
  const bool ok = ResourcePackBootstrap.ApplyResourcePacks(
      MakePackBootstrapDeps(), selectionIn);
  ResourcePackBootstrap.SetResourcePacksReady(ok);
  return ok;
}

BlockEmissionPublication UCore::SetRuntimeBlockEmission(BlockId id,
                                                        int emission)
{
  return ResourcePackBootstrap.SetRuntimeBlockEmission(MakePackBootstrapDeps(),
                                                       id, emission);
}

void CoreAfterWorldLoadedCallback::operator()() const
{
  owner->OnAfterWorldDataLoaded();
}

} // namespace cutum
