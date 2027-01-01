#include "App/WorldLifecycleFacade.h"

#include "App/Core.h"
#include "App/CoreDependencies.h"
#include "App/ResourcePackBootstrap.h"
#include "App/WorldLocationLocator.h"
#include "Core/Platform/Log.h"
#include "Creatures/Core/Creature.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Version.h"
#include "World/Core/World.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/Items/WorldItemSystem.h"
#include "WorldGen/Core/ProceduralConfigIO.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <utility>

using json = nlohmann::json;

namespace cutum
{

namespace
{

bool ParseWorldNumberSuffix(const std::string &Name, int &outNumber)
{
  constexpr const char *kPrefix = "World_";
  if (Name.size() != 9 || Name.compare(0, 6, kPrefix) != 0)
  {
    return false;
  }
  for (size_t i = 6; i < Name.size(); ++i)
  {
    if (!std::isdigit(static_cast<unsigned char>(Name[i])))
    {
      return false;
    }
  }
  outNumber = std::stoi(Name.substr(6));
  return true;
}

} // namespace

std::filesystem::path
UWorldLifecycleFacade::WorldFolderPath(const WorldLifecycleDeps &deps,
                                       const std::string &worldName) const
{
  if (worldName.empty())
  {
    return {};
  }
  try
  {
    if (const auto relocated = ReadWorldLocator(deps.ConfigFilePath, worldName))
    {
      return *relocated;
    }
    return deps.WorldPath / std::filesystem::u8path(worldName);
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("World", error.what());
    return {};
  }
}

bool UWorldLifecycleFacade::IsWorldFolderAvailable(
    const WorldLifecycleDeps &deps, const std::string &worldName) const
{
  const auto folder = WorldFolderPath(deps, worldName);
  std::error_code error;
  return !folder.empty() && std::filesystem::is_directory(folder, error);
}

void UWorldLifecycleFacade::WriteRelocatedWorldLocation(
    const WorldLifecycleDeps &deps, const std::filesystem::path &source,
    const std::filesystem::path &destination) const
{
  const auto name = source.filename().u8string();
  const auto oldLocation = ReadWorldLocator(deps.ConfigFilePath, name);
  const auto resolved =
      oldLocation ? *oldLocation : deps.WorldPath / std::filesystem::u8path(name);
  if (deps.ActiveWorldFolder != source ||
      !std::filesystem::equivalent(source, resolved))
  {
    throw std::runtime_error(
        "The active world location changed during relocation");
  }
  WriteWorldLocator(deps.ConfigFilePath, name, destination);
}

bool UWorldLifecycleFacade::ShouldCreateWorldOnStartup(
    const WorldLifecycleDeps &deps) const
{
  if (deps.Config.DefaultWorldName.empty())
  {
    return true;
  }
  try
  {
    if (ReadWorldLocator(deps.ConfigFilePath, deps.Config.DefaultWorldName))
    {
      return false;
    }
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("World", error.what());
    return false;
  }
  return !IsWorldFolderAvailable(deps, deps.Config.DefaultWorldName);
}

void UWorldLifecycleFacade::CreateNewWorldFromTemplate(
    const WorldLifecycleDeps &deps)
{
  deps.Config.WorldSeed += 1;
  deps.Config.ProceduralTemplate.Seed = deps.Config.WorldSeed;
  ResetToGeneratorDefaults(deps.Config.ProceduralTemplate);
  deps.Config.TerrainType =
      ProceduralGeneratorToString(deps.Config.ProceduralTemplate.Generator);
  ClearPendingNewWorldSettings();
  CreateNewWorldWithCurrentSettings(deps);
}

void UWorldLifecycleFacade::PrepareStartupWorldCreation(
    const WorldLifecycleDeps &deps)
{
  deps.Config.WorldSeed += 1;
  deps.Config.ProceduralTemplate.Seed = deps.Config.WorldSeed;
  ResetToGeneratorDefaults(deps.Config.ProceduralTemplate);
  deps.Config.TerrainType =
      ProceduralGeneratorToString(deps.Config.ProceduralTemplate.Generator);
  PrepareStartupCreationSelection(deps.Core.GetDefaultResourcePackSelection());
}

void UWorldLifecycleFacade::ApplyDefaultEnvironmentToWorld(
    const WorldLifecycleDeps &deps) const
{
  if (!deps.World)
  {
    return;
  }
  deps.World->ApplyEnvironmentConfig(deps.Config.DefaultEnvironmentConfig,
                                     true);
  if (!deps.Config.DefaultEnvironmentConfig.WeatherAuto.AutoChange)
  {
    deps.World->SetWeatherByName(deps.Config.DefaultWeather, 0.0f);
  }
  else
  {
    deps.World->ClearWeatherManualOverride();
  }
}

void UWorldLifecycleFacade::ApplyLoadedConfigToWorld(
    const WorldLifecycleDeps &deps, UGeometryEngine *geometryEngine,
    const std::shared_ptr<UCreatureTextureStorage> &creatureTextures) const
{
  deps.World->SetStreamingEnabled(deps.Config.StreamingEnabled);
  deps.World->SetRenderDistanceChunks(deps.Config.RenderDistanceChunks);
  deps.World->SetChunkWriteFormat(
      ChunkWriteFormatFromString(deps.Config.ChunkStorageFormat));
  deps.World->SetStepUpEnabled(deps.Config.StepUpEnabled);
  deps.World->SetFoliageClimbEnabled(deps.Config.FoliageClimbEnabled);
  deps.World->SetEntityCollisionEnabled(deps.Config.EntityCollisionEnabled);
  deps.World->SetRiderYawCarryEnabled(deps.Config.RideCarryYawEnabled);
  deps.World->SetActivityTickHz(deps.Config.ActivityTickHz);
  deps.World->SetCreatureSchedulerEnabled(deps.Config.CreatureSchedulerEnabled);
  deps.World->SetCreatureHabitatSurvivalEnabled(
      deps.Config.CreatureHabitatSurvivalEnabled);
  deps.World->SetCreatureGroupsEnabled(deps.Config.CreatureGroupsEnabled);
  deps.World->SetCreatureEcologyEnabled(deps.Config.CreatureEcologyEnabled);
  deps.World->SetCreatureBondsEnabled(deps.Config.CreatureBondsEnabled);
  deps.World->SetBotWorldEditPolicy(deps.Config.BotWorldEdits);
  UCreatureMovementDiagnostics::SetEnabled(
      deps.Config.CreatureMovementDiagEnabled);
  deps.World->SetPhysicsProfile(deps.Config.ActivePhysicsProfile);
  deps.World->SetPhysicsFeatureFlags(deps.Config.PhysicsFlags);
  deps.World->SetPhysicsBudgets(deps.Config.PhysicsBudgetsConfig);
  deps.World->SetRenderSettings(deps.Config.Render);
  ApplyDefaultEnvironmentToWorld(deps);
  deps.World->SetWeatherOverlayEnabled(true);
  deps.World->SetWeatherParticlesEnabled(true);
  deps.World->SetLightingDebugEnabled(false);
  if (geometryEngine)
  {
    geometryEngine->SetRenderSettings(deps.Config.Render);
    geometryEngine->SetCreatureTextureStorage(creatureTextures);
  }
}

void UWorldLifecycleFacade::ApplyRuntimeStreamingToWorld(
    const WorldLifecycleDeps &deps) const
{
  if (!deps.World)
  {
    return;
  }
  ProceduralSettings worldSettings = deps.World->GetProceduralSettings();
  worldSettings.AsyncChunkGeneration =
      deps.Config.ProceduralTemplate.AsyncChunkGeneration;
  worldSettings.AsyncChunkIo = deps.Config.ProceduralTemplate.AsyncChunkIo;
  worldSettings.MaxChunkCommitsPerFrame =
      deps.Config.ProceduralTemplate.MaxChunkCommitsPerFrame;
  deps.World->SetProceduralSettings(worldSettings, false);
  deps.World->SetPhysicsProfile(deps.Config.ActivePhysicsProfile);
  deps.World->SetPhysicsFeatureFlags(deps.Config.PhysicsFlags);
  deps.World->SetPhysicsBudgets(deps.Config.PhysicsBudgetsConfig);
  deps.World->SetRenderSettings(deps.Config.Render);
  deps.World->RefreshStreamerSettings();
}

WorldViewSettings UWorldLifecycleFacade::GetCurrentWorldViewSettings(
    const WorldLifecycleDeps &deps) const
{
  if (!deps.World || deps.World->GetWorldName().empty())
  {
    return WorldViewSettings{};
  }
  return deps.World->GetViewSettings();
}

bool UWorldLifecycleFacade::ApplyViewSettingsInMemory(
    const WorldLifecycleDeps &deps, const WorldViewSettings &view) const
{
  if (!deps.World || deps.World->GetWorldName().empty())
  {
    return false;
  }
  WorldViewSettings validated = view;
  validated.Validate();
  deps.World->SetViewSettings(validated);
  if (auto camera = deps.World->GetCurrentUserCamera())
  {
    camera->ApplyWorldViewSettings(validated);
  }
  return true;
}

bool UWorldLifecycleFacade::PersistWorldMetadata(
    const WorldLifecycleDeps &deps) const
{
  if (!deps.World || !deps.World->CanWriteOwnership() ||
      deps.World->GetWorldName().empty())
  {
    return false;
  }
  deps.World->PersistWorldMetadata();
  return true;
}

void UWorldLifecycleFacade::CreateWorld(const WorldLifecycleDeps &deps,
                                        const std::string &terrain_type)
{
  deps.Config.WorldSeed += 1;
  if (!terrain_type.empty())
  {
    deps.Config.TerrainType = terrain_type;
    deps.Config.ProceduralTemplate.Generator =
        ProceduralGeneratorFromString(terrain_type);
  }
  deps.Config.ProceduralTemplate.Seed = deps.Config.WorldSeed;
  ResetToGeneratorDefaults(deps.Config.ProceduralTemplate);
  deps.Config.TerrainType =
      ProceduralGeneratorToString(deps.Config.ProceduralTemplate.Generator);
  PendingNewWorldSettings.reset();
  CreateNewWorldWithCurrentSettings(deps);
}

void UWorldLifecycleFacade::CreateWorldFromProceduralConfig(
    const WorldLifecycleDeps &deps)
{
  if (!deps.ConfigFilePath.empty() &&
      std::filesystem::exists(deps.ConfigFilePath))
  {
    std::ifstream file(deps.ConfigFilePath.string());
    if (file.is_open())
    {
      std::stringstream buffer;
      buffer << file.rdbuf();
      try
      {
        const json d = json::parse(buffer.str());
        deps.Config.ProceduralTemplate = ParseProceduralTemplateFromConfig(d);
        deps.Config.WorldSeed = deps.Config.ProceduralTemplate.Seed;
      }
      catch (const json::exception &e)
      {
        std::cerr << "CreateWorldFromProceduralConfig: config parse error: "
                  << e.what() << std::endl;
      }
    }
  }

  deps.Config.WorldSeed += 1;
  deps.Config.ProceduralTemplate.Seed = deps.Config.WorldSeed;
  ResetToGeneratorDefaults(deps.Config.ProceduralTemplate);
  deps.Config.TerrainType =
      ProceduralGeneratorToString(deps.Config.ProceduralTemplate.Generator);

  std::cout << "Core::CreateWorldFromProceduralConfig: "
            << deps.Config.TerrainType
            << " (Seed=" << deps.Config.ProceduralTemplate.Seed << ")"
            << std::endl;

  PendingNewWorldSettings.reset();
  CreateNewWorldWithCurrentSettings(deps);
}

void UWorldLifecycleFacade::CreateNewWorldWithCurrentSettings(
    const WorldLifecycleDeps &deps)
{
  const auto begin = std::chrono::steady_clock::now();
  CubatariumLogInfo("World", "create begin name=(pending) seed=" +
                                 std::to_string(deps.Config.WorldSeed));
  const std::string newWorldName = SetupNewWorldForCreation(deps);
  if (newWorldName.empty())
  {
    CubatariumLogError("World",
                       "create FAILED: resource packs / setup aborted");
    std::cerr << "CreateNewWorldWithCurrentSettings: aborted (resource packs)"
              << std::endl;
    return;
  }
  CubatariumLogInfo("World", "create begin name=" + newWorldName + " seed=" +
                                 std::to_string(deps.Config.WorldSeed));
  try
  {
    deps.World->GetItemSystem().Clear();
    USurvivalSystems::Instance().Clear();
    deps.World->Create(newWorldName);
    deps.World->ApplyEnvironmentConfig(deps.Config.DefaultEnvironmentConfig,
                                       true);
    if (!deps.Config.DefaultEnvironmentConfig.WeatherAuto.AutoChange)
    {
      deps.World->SetWeatherByName(deps.Config.DefaultWeather, 0.0f);
    }
    else
    {
      deps.World->ClearWeatherManualOverride();
    }
    deps.World->GenerateUsers();
    SaveWorld(deps, newWorldName);
    LoadWorldList(deps, deps.WorldPath.string());
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - begin)
                          .count();
    CubatariumLogInfo("World", "create done name=" + newWorldName +
                                   " ms=" + std::to_string(ms));
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("World", std::string("create FAILED name=") +
                                    newWorldName + ": " + e.what());
    throw;
  }
}

void UWorldLifecycleFacade::LoadWorld(const WorldLifecycleDeps &deps,
                                      const std::string &world_name)
{
  const auto begin = std::chrono::steady_clock::now();
  CubatariumLogInfo("World", "load begin name=" + world_name);
  try
  {
    if (!deps.Core.IsWorldFolderAvailable(world_name))
    {
      throw std::runtime_error("The saved world folder is unavailable.");
    }
    deps.ActiveWorldFolder = deps.Core.WorldFolderPath(world_name);
    deps.World->GetItemSystem().Clear();
    USurvivalSystems::Instance().Clear();
    deps.World->Load(deps.ActiveWorldFolder.string());
    deps.Core.ApplyRuntimeStreamingToWorld();
    if (!deps.Config.DefaultUserName.empty())
    {
      if (!deps.World->SetCurrentUserName(deps.Config.DefaultUserName))
      {
        std::cerr << "Core::LoadWorld: user '" << deps.Config.DefaultUserName
                  << "' not found." << std::endl;
      }
    }
    if (deps.World->GetCurrentUser() == nullptr)
    {
      deps.World->GenerateUsers();
    }
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - begin)
                          .count();
    CubatariumLogInfo("World", "load done name=" + world_name +
                                   " path=" + deps.ActiveWorldFolder.string() +
                                   " ms=" + std::to_string(ms));
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("World", std::string("load FAILED name=") + world_name +
                                    ": " + e.what());
    throw;
  }
}

void UWorldLifecycleFacade::LoadLastWorld(const WorldLifecycleDeps &deps)
{
  if (deps.Config.DefaultWorldName.empty())
  {
    std::cerr << "Core::LoadLastWorld: default_world is not set in config."
              << std::endl;
    return;
  }

  std::cout << "Loading last World: " << deps.Config.DefaultWorldName
            << " (user: " << deps.Config.DefaultUserName << ")" << std::endl;

  LoadWorld(deps, deps.Config.DefaultWorldName);

  if (!deps.Config.DefaultUserName.empty())
  {
    if (!deps.World->SetCurrentUserName(deps.Config.DefaultUserName))
    {
      std::cerr << "Core::LoadLastWorld: user '" << deps.Config.DefaultUserName
                << "' not found, using current user." << std::endl;
    }
  }

  deps.World->FinalizePlayerAfterWorldLoad();
}

void UWorldLifecycleFacade::LoadWorldByName(const WorldLifecycleDeps &deps,
                                            const std::string &world_name)
{
  deps.Config.DefaultWorldName = world_name;
  LoadWorld(deps, world_name);
}

void UWorldLifecycleFacade::PrepareLoadWorld(const WorldLifecycleDeps &deps,
                                             const std::string &world_name)
{
  deps.Config.DefaultWorldName = world_name;
  deps.ActiveWorldFolder = deps.Core.WorldFolderPath(world_name);
}

void UWorldLifecycleFacade::FinalizeLoadedWorld(const WorldLifecycleDeps &deps)
{
  deps.Core.ApplyRuntimeStreamingToWorld();
  if (!deps.Config.DefaultUserName.empty())
  {
    if (!deps.World->SetCurrentUserName(deps.Config.DefaultUserName))
    {
      std::cerr << "Core::FinalizeLoadedWorld: user '"
                << deps.Config.DefaultUserName << "' not found." << std::endl;
    }
  }
  if (deps.World->GetCurrentUser() == nullptr)
  {
    deps.World->GenerateUsers();
  }
}

void UWorldLifecycleFacade::FinalizeEnterGameSession(
    const WorldLifecycleDeps &deps)
{
  if (deps.Config.DefaultUserName.empty())
  {
    deps.Config.DefaultUserName = deps.World->GetCurrentUserName();
  }
  if (deps.World->GetCurrentUser() == nullptr)
  {
    deps.World->GenerateUsers();
  }
  if (UCreature *player = deps.World->GetPlayerCreature())
  {
    if (player->GetInventory().GetActiveEntryRef() == nullptr)
    {
      player->GetInventory().SetActiveSlot(0, 1);
    }
  }
}

void UWorldLifecycleFacade::EnterGameWorld(const WorldLifecycleDeps &deps)
{
  PrepareEnterGameWorldList(deps);

  if (deps.Core.NeedsCreateWorldOnStartup())
  {
    if (!deps.Config.DefaultWorldName.empty())
    {
      std::cout << "Core::EnterGame: world '" << deps.Config.DefaultWorldName
                << "' not found, creating a new one." << std::endl;
    }
    CreateWorld(deps);
    deps.Core.SaveSystem(deps.ConfigFilePath.filename().string());
  }
  else
  {
    LoadLastWorld(deps);
  }

  FinalizeEnterGameSession(deps);
  std::cout << kCubatariumVersion << " (feet snap: BlockTopY)" << std::endl;
  deps.Core.WireRenderMeshSink();
}

void UWorldLifecycleFacade::PrepareEnterGameWorldList(
    const WorldLifecycleDeps &deps)
{
  std::filesystem::create_directories(deps.WorldPath);
  LoadWorldList(deps, deps.WorldPath.string());
}

void UWorldLifecycleFacade::LoadWorldList(const WorldLifecycleDeps &deps,
                                          const std::string &world_path)
{
  WorldList.clear();

  const auto add = [&](std::string name)
  {
    if (std::find(WorldList.begin(), WorldList.end(), name) == WorldList.end())
    {
      WorldList.push_back(std::move(name));
    }
  };
  try
  {
    if (std::filesystem::is_directory(world_path))
    {
      for (const auto &entry : std::filesystem::directory_iterator(world_path))
      {
        if (entry.is_directory())
        {
          auto name = entry.path().filename().u8string();
          if (name.rfind(".cubatarium-save-", 0) != 0)
          {
            add(std::move(name));
          }
        }
      }
    }
    ForEachWorldLocatorName(deps.ConfigFilePath, add);
  }
  catch (const std::filesystem::filesystem_error &ex)
  {
    std::cerr << ex.what() << std::endl;
  }
}

void UWorldLifecycleFacade::RefreshWorldList(const WorldLifecycleDeps &deps)
{
  std::filesystem::create_directories(deps.WorldPath);
  const auto now = std::chrono::steady_clock::now();
  if (WorldListCachedForPath == deps.WorldPath.string() &&
      now - WorldListScannedAt < WorldListTtl)
  {
    return;
  }
  LoadWorldList(deps, deps.WorldPath.string());
  WorldListScannedAt = now;
  WorldListCachedForPath = deps.WorldPath.string();
}

void UWorldLifecycleFacade::SaveWorld(const WorldLifecycleDeps &deps,
                                      const std::string &world_name)
{
  if (world_name.empty() && deps.ActiveWorldFolder.empty())
  {
    return;
  }
  if (deps.ActiveWorldFolder.empty())
  {
    deps.ActiveWorldFolder = deps.Core.WorldFolderPath(world_name);
    if (deps.ActiveWorldFolder.empty())
    {
      throw std::runtime_error("The saved world folder is unavailable.");
    }
  }
  CubatariumLogInfo("World", "save begin name=" + world_name +
                                 " path=" + deps.ActiveWorldFolder.string());
  const auto begin = std::chrono::steady_clock::now();
  try
  {
    if (deps.World && deps.BlockMergeRegistry)
    {
      deps.World->SetCatalogFingerprint(
          deps.BlockMergeRegistry->ComputeCatalogFingerprint());
    }
    deps.World->Save(deps.ActiveWorldFolder.string());
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - begin)
                          .count();
    CubatariumLogInfo("World", "save done name=" + world_name +
                                   " ms=" + std::to_string(ms));
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("World", std::string("save FAILED name=") + world_name +
                                    ": " + e.what());
    throw;
  }
}

void UWorldLifecycleFacade::CreateNewWorldWithSettings(
    const WorldLifecycleDeps &deps, const ProceduralSettings &settings,
    const std::vector<std::string> &resourcePacks)
{
  ResourcePackSelection selection;
  selection.Primary = resourcePacks;
  if (!selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  CreateNewWorldWithSettings(deps, settings, selection);
}

void UWorldLifecycleFacade::CreateNewWorldWithSettings(
    const WorldLifecycleDeps &deps, const ProceduralSettings &settings,
    const ResourcePackSelection &resourcePacks)
{
  ApplyNewWorldCreationRequest(deps, settings, resourcePacks);
  CreateNewWorldWithCurrentSettings(deps);
}

void UWorldLifecycleFacade::ApplyNewWorldCreationRequest(
    const WorldLifecycleDeps &deps, const ProceduralSettings &settings,
    const ResourcePackSelection &resourcePacks, const WorldViewSettings &view,
    WorldGameMode gameMode, WorldDifficulty difficulty, bool allowCheats)
{
  PendingNewWorldSettings = settings;
  deps.Config.WorldSeed = settings.Seed;
  PendingNewWorldSettings->Seed = deps.Config.WorldSeed;

  deps.Config.ProceduralTemplate.Generator = settings.Generator;
  deps.Config.ProceduralTemplate.Seed = deps.Config.WorldSeed;
  ResetToGeneratorDefaults(deps.Config.ProceduralTemplate);
  deps.Config.TerrainType =
      ProceduralGeneratorToString(deps.Config.ProceduralTemplate.Generator);

  PendingNewWorldPackSelection = resourcePacks;
  PendingNewWorldViewSettings = view;
  PendingNewWorldViewSettings.Validate();
  PendingNewWorldGameMode = gameMode;
  PendingNewWorldDifficulty =
      gameMode == WorldGameMode::Creative ? WorldDifficulty::Peaceful
                                          : difficulty;
  PendingNewWorldAllowCheats =
      gameMode == WorldGameMode::Creative ? true : allowCheats;
}

std::string
UWorldLifecycleFacade::AllocateNextWorldName(const WorldLifecycleDeps &deps) const
{
  int maxNumber = 0;
  const auto consider = [&](const std::string &name)
  {
    int number = 0;
    if (ParseWorldNumberSuffix(name, number))
    {
      maxNumber = std::max(maxNumber, number);
    }
  };
  if (std::filesystem::exists(deps.WorldPath) &&
      std::filesystem::is_directory(deps.WorldPath))
  {
    for (const auto &entry :
         std::filesystem::directory_iterator(deps.WorldPath))
    {
      if (entry.is_directory())
      {
        consider(entry.path().filename().u8string());
      }
    }
  }
  ForEachWorldLocatorName(deps.ConfigFilePath, consider);

  char nameBuffer[16];
  std::snprintf(nameBuffer, sizeof(nameBuffer), "World_%03d", maxNumber + 1);
  return nameBuffer;
}

std::string
UWorldLifecycleFacade::SetupNewWorldForCreation(const WorldLifecycleDeps &deps)
{
  const ResourcePackBootstrapDeps packDeps = deps.Core.MakePackBootstrapDeps();
  ResourcePackSelection selection =
      std::exchange(PendingNewWorldPackSelection, {});
  if (selection.Primary.empty())
  {
    const auto legacyPacks = std::exchange(PendingNewWorldResourcePacks, {});
    selection.Primary =
        deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, legacyPacks);
  }
  else
  {
    PendingNewWorldResourcePacks.clear();
  }
  if (selection.Primary.empty())
  {
    selection = deps.Core.GetDefaultResourcePackSelection();
  }
  selection.Primary =
      deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, selection.Primary);
  selection.Secondary =
      deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, selection.Secondary);
  if (selection.Primary.empty())
  {
    selection = deps.Core.GetDefaultResourcePackSelection();
    selection.Primary =
        deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, selection.Primary);
    selection.Secondary = deps.PackBootstrap.NormalizeEnabledPackIds(
        packDeps, selection.Secondary);
  }
  if (!selection.Primary.empty() &&
      std::find(selection.Primary.begin(), selection.Primary.end(),
                selection.WorldgenOwner) == selection.Primary.end())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }

  deps.World->SetResourcePackSelection(selection.Primary, selection.Secondary,
                                       selection.WorldgenOwner);
  if (!deps.PackBootstrap.ApplyResourcePacks(packDeps, selection))
  {
    std::cerr << "ERROR: SetupNewWorldForCreation: failed to apply resource "
                 "packs; world creation aborted."
              << std::endl;
    return {};
  }

  const std::string newWorldName = AllocateNextWorldName(deps);
  deps.Config.DefaultWorldName = newWorldName;
  deps.ActiveWorldFolder = deps.Core.WorldFolderPath(newWorldName);
  std::filesystem::create_directories(deps.ActiveWorldFolder / "chunks");

  std::cout << "Core::CreateWorld: new world '" << newWorldName << "' at "
            << deps.ActiveWorldFolder.string() << std::endl;

  ProceduralSettings worldSettings = deps.Config.ProceduralTemplate;
  bool settingsFromNewWorldForm = false;
  if (PendingNewWorldSettings.has_value())
  {
    worldSettings = *PendingNewWorldSettings;
    PendingNewWorldSettings.reset();
    settingsFromNewWorldForm = true;
  }
  else
  {
    worldSettings.Seed = deps.Config.WorldSeed;
    ResetToGeneratorDefaults(worldSettings);
  }
  ResolveProceduralDefaults(worldSettings);
  if (!settingsFromNewWorldForm)
  {
    ApplyGeneratorTierDefaults(worldSettings);
  }
  worldSettings.AsyncChunkGeneration =
      deps.Config.ProceduralTemplate.AsyncChunkGeneration;
  worldSettings.AsyncChunkIo = deps.Config.ProceduralTemplate.AsyncChunkIo;
  worldSettings.MaxChunkCommitsPerFrame =
      deps.Config.ProceduralTemplate.MaxChunkCommitsPerFrame;

  deps.World->SetProceduralSettings(worldSettings);
  deps.World->SetRenderSettings(deps.Config.Render);
  deps.World->SetViewSettings(PendingNewWorldViewSettings);
  deps.World->SetGameMode(PendingNewWorldGameMode);
  deps.World->SetDifficulty(PendingNewWorldDifficulty);
  deps.World->SetAllowCheats(PendingNewWorldAllowCheats);
  deps.World->SetKeepInventory(true);
  PendingNewWorldViewSettings = WorldViewSettings{};
  PendingNewWorldGameMode = WorldGameMode::Creative;
  PendingNewWorldDifficulty = WorldDifficulty::Normal;
  PendingNewWorldAllowCheats = true;
  return newWorldName;
}

void UWorldLifecycleFacade::RefreshWorldListAfterSave(
    const WorldLifecycleDeps &deps)
{
  LoadWorldList(deps, deps.WorldPath.string());
}

bool UWorldLifecycleFacade::CreateWorldHeadless(const WorldLifecycleDeps &deps,
                                                const CreateWorldCliArgs &args,
                                                CreateWorldReport &report)
{
  report = CreateWorldReport{};
  report.WorldName = args.WorldName;
  report.Seed = args.Seed;
  report.Generator = ProceduralGeneratorToString(args.Generator);
  report.Preset = args.Preset;
  report.RadiusChunks = args.RadiusChunks;

  CubatariumLogInfo("World",
                    "create begin name=" + args.WorldName +
                        " seed=" + std::to_string(args.Seed) +
                        " radius=" + std::to_string(args.RadiusChunks));
  const auto begin = std::chrono::steady_clock::now();

  if (!deps.World)
  {
    report.Error = "World instance is not initialized.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }

  const ResourcePackBootstrapDeps packDeps = deps.Core.MakePackBootstrapDeps();
  ResourcePackSelection selection = deps.Core.GetDefaultResourcePackSelection();
  if (!args.PrimaryPacks.empty())
  {
    selection.Primary =
        deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, args.PrimaryPacks);
    selection.WorldgenOwner = args.WorldgenOwnerPack.empty()
                                  ? selection.Primary.front()
                                  : args.WorldgenOwnerPack;
  }
  selection.Primary =
      deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, selection.Primary);
  selection.Secondary =
      deps.PackBootstrap.NormalizeEnabledPackIds(packDeps, selection.Secondary);
  if (!deps.PackBootstrap.ApplyResourcePacks(
          packDeps, selection,
          {nullptr, &args.PrimaryPacks, &args.WorldgenOwnerPack}))
  {
    report.Error = "Failed to apply resource packs.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }

  ProceduralSettings settings = deps.Config.ProceduralTemplate;
  settings.Generator = args.Generator;
  settings.Seed = args.Seed;
  ResetToGeneratorDefaults(settings);
  settings.Generator = args.Generator;
  settings.Seed = args.Seed;
  ApplyWorldGenPreset(settings, args.Preset);
  settings.TerrainBackendMode = args.TerrainBackendMode;
  settings.AsyncChunkGeneration =
      deps.Config.ProceduralTemplate.AsyncChunkGeneration;
  settings.AsyncChunkIo = false;
  ResolveProceduralDefaults(settings);
  ApplyGeneratorTierDefaults(settings);
  settings.EnableSettlements = args.EnableSettlements;
  settings.StructureGridV2 = args.StructureGridV2;

  deps.Config.RenderDistanceChunks = std::max(1, args.RadiusChunks);
  deps.World->SetRenderDistanceChunks(deps.Config.RenderDistanceChunks);
  deps.World->SetStreamingEnabled(false);

  const std::filesystem::path outputRoot =
      args.OutputRoot.is_absolute() ? args.OutputRoot
                                    : (deps.ExeDir / args.OutputRoot);
  std::error_code ec;
  std::filesystem::create_directories(outputRoot, ec);
  deps.ActiveWorldFolder = outputRoot / std::filesystem::u8path(args.WorldName);
  std::filesystem::create_directories(deps.ActiveWorldFolder, ec);
  std::filesystem::create_directories(deps.ActiveWorldFolder / "chunks", ec);
  deps.Config.DefaultWorldName = args.WorldName;
  deps.WorldPath = outputRoot;

  deps.World->SetResourcePackSelection(selection.Primary, selection.Secondary,
                                       selection.WorldgenOwner);
  deps.World->SetProceduralSettings(settings);
  if (!deps.ObjectLibrary)
  {
    report.Error = "Object library is not initialized.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }
  deps.World->SetObjectLibrary(deps.ObjectLibrary.get());
  deps.World->RebuildWorldGenPipeline();
  deps.World->SetRenderSettings(deps.Config.Render);

  try
  {
    deps.World->CreateHeadless(args.WorldName);
    deps.World->GenerateUsers();
    if (deps.BlockMergeRegistry)
    {
      deps.World->SetCatalogFingerprint(
          deps.BlockMergeRegistry->ComputeCatalogFingerprint());
    }
    settings.AsyncChunkGeneration =
        deps.Config.ProceduralTemplate.AsyncChunkGeneration;
    settings.AsyncChunkIo = deps.Config.ProceduralTemplate.AsyncChunkIo;
    settings.MaxChunkCommitsPerFrame =
        deps.Config.ProceduralTemplate.MaxChunkCommitsPerFrame;
    deps.World->SetProceduralSettings(settings, /*rebuildPipeline=*/false);
    deps.World->Save(deps.ActiveWorldFolder.string());
  }
  catch (const std::exception &e)
  {
    report.Error = e.what();
    CubatariumLogError("World", std::string("create FAILED name=") +
                                    args.WorldName + ": " + e.what());
    return false;
  }

  const std::filesystem::path chunksDir = deps.ActiveWorldFolder / "chunks";
  int chunkFiles = 0;
  if (std::filesystem::exists(chunksDir))
  {
    for (const auto &entry : std::filesystem::directory_iterator(chunksDir))
    {
      if (entry.path().extension() == ".cchunk")
      {
        ++chunkFiles;
      }
    }
  }

  report.Success = true;
  report.WorldPath = deps.ActiveWorldFolder.string();
  report.ChunkFiles = chunkFiles;
  report.SpawnY = deps.World->GetSpawnPoint().y;
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - begin)
                        .count();
  CubatariumLogInfo("World", "create done name=" + args.WorldName +
                                 " ms=" + std::to_string(ms) +
                                 " chunks=" + std::to_string(chunkFiles));
  return true;
}

} // namespace cutum
