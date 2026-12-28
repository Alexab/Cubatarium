#include "App/WorldLifecycleFacade.h"

#include <algorithm>
#include <utility>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "App/Core.h"
#include "Core/Platform/Log.h"
#include "App/ResourcePackBootstrap.h"
#include "App/WorldLocationLocator.h"
#include "Creatures/Core/Creature.h"
#include "Game/Survival/SurvivalSystems.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Version.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "WorldGen/Core/ProceduralConfigIO.h"

using json = nlohmann::json;

namespace cutum
{

namespace
{

bool ParseWorldNumberSuffix(const std::string &Name, int &outNumber)
{
  constexpr const char *kPrefix = "World_";
  if (Name.size() != 9)
  {
    return false;
  }
  if (Name.compare(0, 6, kPrefix) != 0)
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

bool ResourcePackSelectionEqual(const ResourcePackSelection &a,
                                const ResourcePackSelection &b)
{
  return a.Primary == b.Primary && a.Secondary == b.Secondary &&
         a.WorldgenOwner == b.WorldgenOwner;
}

} // namespace

void UWorldLifecycleFacade::CreateWorld(UCore &core,
                                        const std::string &terrain_type)
{
  core.WorldSeed += 1;
  if (!terrain_type.empty())
  {
    core.TerrainType = terrain_type;
    core.ProceduralTemplate.Generator =
        ProceduralGeneratorFromString(terrain_type);
  }
  core.ProceduralTemplate.Seed = core.WorldSeed;
  ResetToGeneratorDefaults(core.ProceduralTemplate);
  core.TerrainType =
      ProceduralGeneratorToString(core.ProceduralTemplate.Generator);
  core.PendingNewWorldSettings.reset();
  CreateNewWorldWithCurrentSettings(core);
}

void UWorldLifecycleFacade::CreateWorldFromProceduralConfig(UCore &core)
{
  if (!core.ConfigFilePath.empty() &&
      std::filesystem::exists(core.ConfigFilePath))
  {
    std::ifstream file(core.ConfigFilePath.string());
    if (file.is_open())
    {
      std::stringstream buffer;
      buffer << file.rdbuf();
      try
      {
        const json d = json::parse(buffer.str());
        core.ProceduralTemplate = ParseProceduralTemplateFromConfig(d);
        core.WorldSeed = core.ProceduralTemplate.Seed;
      }
      catch (const json::exception &e)
      {
        std::cerr << "CreateWorldFromProceduralConfig: config parse error: "
                  << e.what() << std::endl;
      }
    }
  }

  core.WorldSeed += 1;
  core.ProceduralTemplate.Seed = core.WorldSeed;
  ResetToGeneratorDefaults(core.ProceduralTemplate);
  core.TerrainType =
      ProceduralGeneratorToString(core.ProceduralTemplate.Generator);

  std::cout << "Core::CreateWorldFromProceduralConfig: " << core.TerrainType
            << " (Seed=" << core.ProceduralTemplate.Seed << ")" << std::endl;

  core.PendingNewWorldSettings.reset();
  CreateNewWorldWithCurrentSettings(core);
}

void UWorldLifecycleFacade::CreateNewWorldWithCurrentSettings(UCore &core)
{
  const auto begin = std::chrono::steady_clock::now();
  CubatariumLogInfo("World", "create begin name=(pending) seed=" +
                                 std::to_string(core.WorldSeed));
  const std::string new_world_name = SetupNewWorldForCreation(core);
  if (new_world_name.empty())
  {
    CubatariumLogError("World",
                       "create FAILED: resource packs / setup aborted");
    std::cerr << "CreateNewWorldWithCurrentSettings: aborted (resource packs)"
              << std::endl;
    return;
  }
  CubatariumLogInfo("World", "create begin name=" + new_world_name +
                                 " seed=" + std::to_string(core.WorldSeed));
  try
  {
    UWorldItemSystem::Instance().Clear();
    USurvivalSystems::Instance().Clear();
    core.WorldInstance->Create(new_world_name);
    core.WorldInstance->ApplyEnvironmentConfig(core.DefaultEnvironmentConfig,
                                               true);
    if (!core.DefaultEnvironmentConfig.WeatherAuto.AutoChange)
    {
      core.WorldInstance->SetWeatherByName(core.DefaultWeather, 0.0f);
    }
    else
    {
      core.WorldInstance->ClearWeatherManualOverride();
    }
    core.WorldInstance->GenerateUsers();
    SaveWorld(core, new_world_name);
    LoadWorldList(core, core.WorldPath.string());
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - begin)
                          .count();
    CubatariumLogInfo("World", "create done name=" + new_world_name +
                                   " ms=" + std::to_string(ms));
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("World", std::string("create FAILED name=") +
                                    new_world_name + ": " + e.what());
    throw;
  }
}

void UWorldLifecycleFacade::LoadWorld(UCore &core,
                                      const std::string &world_name)
{
  const auto begin = std::chrono::steady_clock::now();
  CubatariumLogInfo("World", "load begin name=" + world_name);
  try
  {
    if (!core.IsWorldFolderAvailable(world_name))
      throw std::runtime_error("The saved world folder is unavailable.");
    core.ActiveWorldFolder = core.WorldFolderPath(world_name);
    // Ground drops never persist in saves; stale ones from a previous world
    // must not leak into the newly loaded one.
    UWorldItemSystem::Instance().Clear();
    USurvivalSystems::Instance().Clear();
    core.WorldInstance->Load(core.ActiveWorldFolder.string());
    core.ApplyRuntimeStreamingToWorld();
    if (!core.DefaultUserName.empty())
    {
      if (!core.WorldInstance->SetCurrentUserName(core.DefaultUserName))
      {
        std::cerr << "Core::LoadWorld: user '" << core.DefaultUserName
                  << "' not found." << std::endl;
      }
    }
    if (core.WorldInstance->GetCurrentUser() == nullptr)
    {
      core.WorldInstance->GenerateUsers();
    }
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - begin)
                          .count();
    CubatariumLogInfo("World", "load done name=" + world_name +
                                   " path=" + core.ActiveWorldFolder.string() +
                                   " ms=" + std::to_string(ms));
  }
  catch (const std::exception &e)
  {
    CubatariumLogError("World", std::string("load FAILED name=") + world_name +
                                    ": " + e.what());
    throw;
  }
}

void UWorldLifecycleFacade::LoadLastWorld(UCore &core)
{
  if (core.DefaultWorldName.empty())
  {
    std::cerr << "Core::LoadLastWorld: default_world is not set in config."
              << std::endl;
    return;
  }

  std::cout << "Loading last World: " << core.DefaultWorldName
            << " (user: " << core.DefaultUserName << ")" << std::endl;

  LoadWorld(core, core.DefaultWorldName);

  if (!core.DefaultUserName.empty())
  {
    if (!core.WorldInstance->SetCurrentUserName(core.DefaultUserName))
    {
      std::cerr << "Core::LoadLastWorld: user '" << core.DefaultUserName
                << "' not found, using current user." << std::endl;
    }
  }

  core.WorldInstance->FinalizePlayerAfterWorldLoad();
}

void UWorldLifecycleFacade::LoadWorldByName(UCore &core,
                                            const std::string &world_name)
{
  core.DefaultWorldName = world_name;
  LoadWorld(core, world_name);
}

void UWorldLifecycleFacade::PrepareLoadWorld(UCore &core,
                                             const std::string &world_name)
{
  core.DefaultWorldName = world_name;
  core.ActiveWorldFolder = core.WorldFolderPath(world_name);
}

void UWorldLifecycleFacade::FinalizeLoadedWorld(UCore &core)
{
  core.ApplyRuntimeStreamingToWorld();
  if (!core.DefaultUserName.empty())
  {
    if (!core.WorldInstance->SetCurrentUserName(core.DefaultUserName))
    {
      std::cerr << "Core::FinalizeLoadedWorld: user '" << core.DefaultUserName
                << "' not found." << std::endl;
    }
  }
  if (core.WorldInstance->GetCurrentUser() == nullptr)
  {
    core.WorldInstance->GenerateUsers();
  }
}

void UWorldLifecycleFacade::FinalizeEnterGameSession(UCore &core)
{
  if (core.DefaultUserName.empty())
  {
    core.DefaultUserName = core.WorldInstance->GetCurrentUserName();
  }
  if (core.WorldInstance->GetCurrentUser() == nullptr)
  {
    core.WorldInstance->GenerateUsers();
  }
  if (UCreature *player = core.WorldInstance->GetPlayerCreature())
  {
    if (player->GetInventory().GetActiveEntryRef() == nullptr)
    {
      player->GetInventory().SetActiveSlot(0, 1);
    }
  }
}

void UWorldLifecycleFacade::EnterGameWorld(UCore &core)
{
  PrepareEnterGameWorldList(core);

  if (core.ShouldCreateWorldOnStartup())
  {
    if (!core.DefaultWorldName.empty())
    {
      std::cout << "Core::EnterGame: world '" << core.DefaultWorldName
                << "' not found, creating a new one." << std::endl;
    }
    CreateWorld(core);
    core.SaveSystem(core.ConfigFilePath.filename().string());
  }
  else
  {
    LoadLastWorld(core);
  }

  FinalizeEnterGameSession(core);
  std::cout << kCubatariumVersion << " (feet snap: BlockTopY)" << std::endl;
  core.WireRenderMeshSink();
}

void UWorldLifecycleFacade::PrepareEnterGameWorldList(UCore &core)
{
  std::filesystem::create_directories(core.WorldPath);
  LoadWorldList(core, core.WorldPath.string());
}

void UWorldLifecycleFacade::LoadWorldList(UCore &core,
                                          const std::string &world_path)
{
  core.WorldList.clear();

  const auto add = [&](std::string name) {
    if (std::find(core.WorldList.begin(), core.WorldList.end(), name) == core.WorldList.end())
      core.WorldList.push_back(std::move(name));
  };
  try
  {
    if (std::filesystem::is_directory(world_path))
    {
      for (const auto &entry : std::filesystem::directory_iterator(world_path))
        if (entry.is_directory())
        {
          auto name = entry.path().filename().u8string();
          if (name.rfind(".cubatarium-save-", 0) != 0)
            add(std::move(name));
        }
    }
    ForEachWorldLocatorName(core.ConfigFilePath, add);
  }
  catch (const std::filesystem::filesystem_error &ex)
  {
    std::cerr << ex.what() << std::endl;
  }
}

void UWorldLifecycleFacade::RefreshWorldList(UCore &core)
{
  std::filesystem::create_directories(core.WorldPath);
  // UX U4: skip the rescan when the cached list is fresh - hundreds of
  // world folders were stat-ed on every menu open.
  const auto now = std::chrono::steady_clock::now();
  if (WorldListCachedForPath == core.WorldPath.string() &&
      now - WorldListScannedAt < WorldListTtl)
  {
    return;
  }
  LoadWorldList(core, core.WorldPath.string());
  WorldListScannedAt = now;
  WorldListCachedForPath = core.WorldPath.string();
}

void UWorldLifecycleFacade::SaveWorld(UCore &core,
                                      const std::string &world_name)
{
  if (world_name.empty() && core.ActiveWorldFolder.empty())
  {
    return;
  }
  if (core.ActiveWorldFolder.empty())
  {
    core.ActiveWorldFolder = core.WorldFolderPath(world_name);
    if (core.ActiveWorldFolder.empty())
      throw std::runtime_error("The saved world folder is unavailable.");
  }
  CubatariumLogInfo("World", "save begin name=" + world_name +
                                 " path=" + core.ActiveWorldFolder.string());
  const auto begin = std::chrono::steady_clock::now();
  try
  {
    if (core.WorldInstance && core.BlockMergeRegistryInstance)
    {
      core.WorldInstance->SetCatalogFingerprint(
          core.BlockMergeRegistryInstance->ComputeCatalogFingerprint());
    }
    // Existing disk terrain is not proof that resident edits were saved.
    // Full-save callers require terrain persistence and failure propagation;
    // interactive autosave/shutdown use budgeted operations directly.
    core.WorldInstance->Save(core.ActiveWorldFolder.string());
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
    UCore &core, const ProceduralSettings &settings,
    const std::vector<std::string> &resourcePacks)
{
  ResourcePackSelection selection;
  selection.Primary = resourcePacks;
  if (!selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  CreateNewWorldWithSettings(core, settings, selection);
}

void UWorldLifecycleFacade::CreateNewWorldWithSettings(
    UCore &core, const ProceduralSettings &settings,
    const ResourcePackSelection &resourcePacks)
{
  ApplyNewWorldCreationRequest(core, settings, resourcePacks);
  CreateNewWorldWithCurrentSettings(core);
}

void UWorldLifecycleFacade::ApplyNewWorldCreationRequest(
    UCore &core, const ProceduralSettings &settings,
    const ResourcePackSelection &resourcePacks, const WorldViewSettings &view,
    WorldGameMode gameMode, WorldDifficulty difficulty)
{
  core.PendingNewWorldSettings = settings;
  // The seed from the form is used verbatim (it used to be bumped by one, so
  // typing seed N created world N+1 while the saved seed text still said N).
  core.WorldSeed = settings.Seed;
  core.PendingNewWorldSettings->Seed = core.WorldSeed;

  core.ProceduralTemplate.Generator = settings.Generator;
  core.ProceduralTemplate.Seed = core.WorldSeed;
  ResetToGeneratorDefaults(core.ProceduralTemplate);
  core.TerrainType =
      ProceduralGeneratorToString(core.ProceduralTemplate.Generator);

  core.PendingNewWorldPackSelection = resourcePacks;
  core.PendingNewWorldViewSettings = view;
  core.PendingNewWorldViewSettings.Validate();
  core.PendingNewWorldGameMode = gameMode;
  core.PendingNewWorldDifficulty = difficulty;
}

std::string
UWorldLifecycleFacade::AllocateNextWorldName(const UCore &core) const
{
  int maxNumber = 0;
  const auto consider = [&](const std::string &name) {
    int number = 0;
    if (ParseWorldNumberSuffix(name, number))
      maxNumber = std::max(maxNumber, number);
  };
  if (std::filesystem::exists(core.WorldPath) &&
      std::filesystem::is_directory(core.WorldPath))
  {
    for (const auto &entry :
         std::filesystem::directory_iterator(core.WorldPath))
    {
      if (!entry.is_directory())
      {
        continue;
      }
      consider(entry.path().filename().u8string());
    }
  }
  ForEachWorldLocatorName(core.ConfigFilePath, consider);

  char nameBuffer[16];
  std::snprintf(nameBuffer, sizeof(nameBuffer), "World_%03d", maxNumber + 1);
  return nameBuffer;
}

std::string UWorldLifecycleFacade::SetupNewWorldForCreation(UCore &core)
{
  ResourcePackSelection selection = std::exchange(core.PendingNewWorldPackSelection, {});
  if (selection.Primary.empty())
  {
    const auto legacyPacks = std::exchange(core.PendingNewWorldResourcePacks, {});
    selection.Primary =
        core.ResourcePackBootstrap.NormalizeEnabledPackIds(core, legacyPacks);
  }
  else core.PendingNewWorldResourcePacks.clear();
  if (selection.Primary.empty())
  {
    selection = core.GetDefaultResourcePackSelection();
  }
  selection.Primary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
      core, selection.Primary);
  selection.Secondary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
      core, selection.Secondary);
  if (selection.Primary.empty())
  {
    selection = core.GetDefaultResourcePackSelection();
    selection.Primary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
        core, selection.Primary);
    selection.Secondary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
        core, selection.Secondary);
  }
  if (!selection.Primary.empty() &&
      std::find(selection.Primary.begin(), selection.Primary.end(),
                selection.WorldgenOwner) == selection.Primary.end())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }

  core.WorldInstance->SetResourcePackSelection(
      selection.Primary, selection.Secondary, selection.WorldgenOwner);
  if (!core.ResourcePackBootstrap.ApplyResourcePacks(core, selection))
  {
    std::cerr << "ERROR: SetupNewWorldForCreation: failed to apply resource "
                 "packs; world creation aborted."
              << std::endl;
    return {};
  }

  const std::string new_world_name = AllocateNextWorldName(core);
  core.DefaultWorldName = new_world_name;
  core.ActiveWorldFolder = core.WorldFolderPath(new_world_name);
  std::filesystem::create_directories(core.ActiveWorldFolder / "chunks");

  std::cout << "Core::CreateWorld: new world '" << new_world_name << "' at "
            << core.ActiveWorldFolder.string() << std::endl;

  ProceduralSettings worldSettings = core.ProceduralTemplate;
  bool settingsFromNewWorldForm = false;
  if (core.PendingNewWorldSettings.has_value())
  {
    worldSettings = *core.PendingNewWorldSettings;
    core.PendingNewWorldSettings.reset();
    settingsFromNewWorldForm = true;
  }
  else
  {
    worldSettings.Seed = core.WorldSeed;
    ResetToGeneratorDefaults(worldSettings);
  }
  ResolveProceduralDefaults(worldSettings);
  if (!settingsFromNewWorldForm)
  {
    // The New World form already starts from the tier defaults. Re-applying
    // them here forced trees, caves, ores, water, lava, fire and ravines back
    // on and made those checkboxes ineffective.
    ApplyGeneratorTierDefaults(worldSettings);
  }
  worldSettings.AsyncChunkGeneration =
      core.ProceduralTemplate.AsyncChunkGeneration;
  worldSettings.AsyncChunkIo = core.ProceduralTemplate.AsyncChunkIo;
  worldSettings.MaxChunkCommitsPerFrame =
      core.ProceduralTemplate.MaxChunkCommitsPerFrame;

  core.WorldInstance->SetProceduralSettings(worldSettings);
  core.WorldInstance->SetRenderSettings(core.Render);
  core.WorldInstance->SetViewSettings(core.PendingNewWorldViewSettings);
  core.WorldInstance->SetGameMode(core.PendingNewWorldGameMode);
  core.WorldInstance->SetDifficulty(core.PendingNewWorldDifficulty);
  core.PendingNewWorldViewSettings = WorldViewSettings{};
  core.PendingNewWorldGameMode = WorldGameMode::Creative;
  core.PendingNewWorldDifficulty = WorldDifficulty::Normal;
  return new_world_name;
}

void UWorldLifecycleFacade::RefreshWorldListAfterSave(UCore &core)
{
  LoadWorldList(core, core.WorldPath.string());
}

bool UWorldLifecycleFacade::CreateWorldHeadless(UCore &core,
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

  if (!core.WorldInstance)
  {
    report.Error = "World instance is not initialized.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }

  ResourcePackSelection selection = core.GetDefaultResourcePackSelection();
  if (!args.PrimaryPacks.empty())
  {
    selection.Primary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
        core, args.PrimaryPacks);
    selection.WorldgenOwner = args.WorldgenOwnerPack.empty()
                                  ? selection.Primary.front()
                                  : args.WorldgenOwnerPack;
  }
  selection.Primary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
      core, selection.Primary);
  selection.Secondary = core.ResourcePackBootstrap.NormalizeEnabledPackIds(
      core, selection.Secondary);
  if (!core.ResourcePackBootstrap.ApplyResourcePacks(core, selection,
          {nullptr, &args.PrimaryPacks, &args.WorldgenOwnerPack}))
  {
    report.Error = "Failed to apply resource packs.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }

  ProceduralSettings settings = core.ProceduralTemplate;
  settings.Generator = args.Generator;
  settings.Seed = args.Seed;
  ResetToGeneratorDefaults(settings);
  settings.Generator = args.Generator;
  settings.Seed = args.Seed;
  ApplyWorldGenPreset(settings, args.Preset);
  settings.TerrainBackendMode = args.TerrainBackendMode;
  // CLI creation has no concurrent app-frame work to protect. Use the same
  // bounded cooperative generation pool as interactive creation; the later
  // save still restores the configured runtime policy before serialization.
  settings.AsyncChunkGeneration = core.ProceduralTemplate.AsyncChunkGeneration;
  settings.AsyncChunkIo = false;
  ResolveProceduralDefaults(settings);
  ApplyGeneratorTierDefaults(settings);

  core.RenderDistanceChunks = std::max(1, args.RadiusChunks);
  core.WorldInstance->SetRenderDistanceChunks(core.RenderDistanceChunks);
  core.WorldInstance->SetStreamingEnabled(false);

  const std::filesystem::path output_root =
      args.OutputRoot.is_absolute() ? args.OutputRoot
                                    : (core.ExeDir / args.OutputRoot);
  std::error_code ec;
  std::filesystem::create_directories(output_root, ec);
  core.ActiveWorldFolder = output_root / args.WorldName;
  std::filesystem::create_directories(core.ActiveWorldFolder, ec);
  std::filesystem::create_directories(core.ActiveWorldFolder / "chunks", ec);
  core.DefaultWorldName = args.WorldName;
  core.WorldPath = output_root;

  core.WorldInstance->SetResourcePackSelection(
      selection.Primary, selection.Secondary, selection.WorldgenOwner);
  core.WorldInstance->SetProceduralSettings(settings);
  if (!core.GetObjectLibrary())
  {
    report.Error = "Object library is not initialized.";
    CubatariumLogError("World", "create FAILED: " + report.Error);
    return false;
  }
  core.WorldInstance->SetObjectLibrary(core.GetObjectLibrary().get());
  core.WorldInstance->RebuildWorldGenPipeline();
  core.WorldInstance->SetRenderSettings(core.Render);

  try
  {
    core.WorldInstance->CreateHeadless(args.WorldName);
    core.WorldInstance->GenerateUsers();
    if (core.BlockMergeRegistryInstance)
    {
      core.WorldInstance->SetCatalogFingerprint(
          core.BlockMergeRegistryInstance->ComputeCatalogFingerprint());
    }
    // The CLI disables async terrain work while it creates the initial save.
    // Those execution-only choices must not be persisted as the runtime policy
    // for later cooperative loads. Normal loads apply this same Core policy in
    // FinalizeLoadedWorld; set it before SaveWorldData serializes the settings.
    settings.AsyncChunkGeneration =
        core.ProceduralTemplate.AsyncChunkGeneration;
    settings.AsyncChunkIo = core.ProceduralTemplate.AsyncChunkIo;
    settings.MaxChunkCommitsPerFrame =
        core.ProceduralTemplate.MaxChunkCommitsPerFrame;
    core.WorldInstance->SetProceduralSettings(settings,
                                              /*rebuildPipeline=*/false);
    core.WorldInstance->Save(core.ActiveWorldFolder.string());
  }
  catch (const std::exception &e)
  {
    report.Error = e.what();
    CubatariumLogError("World", std::string("create FAILED name=") +
                                    args.WorldName + ": " + e.what());
    return false;
  }

  const std::filesystem::path chunks_dir = core.ActiveWorldFolder / "chunks";
  int chunk_files = 0;
  if (std::filesystem::exists(chunks_dir))
  {
    for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
    {
      if (entry.path().extension() == ".cchunk")
      {
        ++chunk_files;
      }
    }
  }

  report.Success = true;
  report.WorldPath = core.ActiveWorldFolder.string();
  report.ChunkFiles = chunk_files;
  report.SpawnY = core.WorldInstance->GetSpawnPoint().y;
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - begin)
                        .count();
  CubatariumLogInfo("World", "create done name=" + args.WorldName +
                                 " ms=" + std::to_string(ms) +
                                 " chunks=" + std::to_string(chunk_files));
  return true;
}

} // namespace cutum
