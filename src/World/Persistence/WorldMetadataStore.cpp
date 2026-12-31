#include "World/Persistence/WorldMetadataStore.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Platform/Log.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Core/CreaturePersistenceJson.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Player/Player.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureStatsJson.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Game/ModePolicy.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Game/WorldMetadataJson.h"
#include "World/Core/World.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/BlockIdTable.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include "World/Persistence/SaveFailurePolicy.h"
#include "World/View/IUWorldCameraView.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/ProceduralConfigIO.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenSets.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>

namespace cutum
{

using json = nlohmann::json;

namespace
{

std::vector<std::pair<BlockId, std::string>> RuntimeBlockNames(
    const UBlockRegistry &registry)
{
  std::vector<std::pair<BlockId, std::string>> names;
  if (const auto catalog = registry.GetDefinitionsCatalogSnapshot())
  {
    names.reserve(catalog->ById.size());
    for (const auto &[id, definition] : catalog->ById)
      if (id != BLOCK_AIR && !definition.Name.empty())
        names.emplace_back(id, definition.Name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::error_code WriteBlockIdTable(const std::string &folder,
                                  const BlockIdTable &table)
{
  const auto text = table.ToJson();
  // Chunk files written after this point use these disk ids: flush first.
  return WriteWorldFileBytesAtomically(
      std::filesystem::path(folder) / BlockIdTable::kFileName, text.data(),
      text.size(), WorldFileDurability::Flushed);
}

void RestoreUserCreatureInventoryAndStats(UWorld &world,
                                          UCreature &player_creature,
                                          const json &user_data, float yaw,
                                          float pitch, const UUser &user)
{
  const size_t hotbar_count = 2;
  UCreatureInventory &inv = player_creature.GetInventory();
  const bool had_hotbars =
      user_data.contains("hotbars") && user_data["hotbars"].is_array();
  inv.SetItemDefinitions(world.GetItemDefinitionStorage());
  inv.DeserializeFromJson(user_data, hotbar_count);
  inv.SetCreative(world.GetGameMode() == WorldGameMode::Creative);
  if (inv.GetStorage().empty() &&
      ModePolicy::ShouldInitCreativeDefaults(world.GetGameMode()))
  {
    inv.InitCreativeDefaults();
  }
  if (user_data.value("inventory_version", 0) < 3 &&
      (!had_hotbars || inv.IsPrimaryHotbarEmpty()))
  {
    inv.EnsureDefaultHotbar();
  }
  if (const CreatureDefinition *def =
          world.GetCreatureDefinition(player_creature.GetTypeId()))
  {
    player_creature.ApplyStatsFromDefinition(*def);
  }
  if (CreatureStatsJson::Read(user_data, player_creature.GetVitals(),
                              player_creature.GetAttributes()))
  {
    player_creature.GetAttributes().ClampAll();
    player_creature.GetVitals().ClampCurrents();
  }
  ReadCreatureEffects(user_data, player_creature.GetStatusEffects());
  player_creature.SetOrientation(ModelYawFromCameraYaw(yaw), pitch);
  player_creature.SetHumanAppearance(user.GetHumanAppearance());
  if (!user.GetSelectedSkinId().empty())
  {
    player_creature.SetSkinId(user.GetSelectedSkinId());
    if (const CreatureDefinition *def =
            world.GetCreatureDefinition(player_creature.GetTypeId()))
    {
      player_creature.SetVisual(CreateCreatureVisual(*def));
    }
  }
}

} // namespace

void UWorldMetadataStore::ParseResourcePackLists(const json &d, UWorld &world)
{
  world.ResourcePacksEnabled.clear();
  world.ResourcePacksPrimary.clear();
  world.ResourcePacksSecondary.clear();
  world.WorldgenOwnerPackId.clear();
  if (!d.contains("resource_packs") || !d["resource_packs"].is_object())
    return;
  const auto &rp = d["resource_packs"];
  auto parse_ids = [](const json &arr, std::vector<std::string> &out)
  {
    if (!arr.is_array())
      return;
    out.reserve(arr.size());
    for (const auto &id : arr)
      if (id.is_string())
        out.push_back(id.get<std::string>());
  };
  if (rp.contains("primary") && rp["primary"].is_array())
    parse_ids(rp["primary"], world.ResourcePacksPrimary);
  if (rp.contains("secondary") && rp["secondary"].is_array())
    parse_ids(rp["secondary"], world.ResourcePacksSecondary);
  if (world.ResourcePacksPrimary.empty() && rp.contains("enabled") &&
      rp["enabled"].is_array())
    parse_ids(rp["enabled"], world.ResourcePacksPrimary);
  if (rp.contains("worldgen_owner") && rp["worldgen_owner"].is_string())
    world.WorldgenOwnerPackId = rp["worldgen_owner"].get<std::string>();
  world.ResourcePacksEnabled = world.ResourcePacksPrimary;
  world.ResourcePacksEnabled.insert(world.ResourcePacksEnabled.end(),
                                    world.ResourcePacksSecondary.begin(),
                                    world.ResourcePacksSecondary.end());
}

void UWorldMetadataStore::ApplyLoadedEnvironmentJson(const json &env,
                                                     UWorld &world)
{
  EnvironmentConfig config = EnvironmentConfig::FromJson(env);
  world.ApplyEnvironmentConfig(config, false);
  world.SetTimeFrozen(env.value("time_frozen", false));
  if (env.contains("weather") && env["weather"].is_string())
  {
    UWorld::WeatherType weather = UWorld::WeatherType::Clear;
    if (UWorld::WeatherTypeFromString(env["weather"].get<std::string>(),
                                      weather))
    {
      world.SetWeatherInternal(weather, config.WeatherAuto.TransitionSeconds,
                               config.WeatherRuntime.ManualOverride);
    }
  }
  if (env.contains("weather_target") && env["weather_target"].is_string())
  {
    UWorld::WeatherType target = UWorld::WeatherType::Clear;
    if (UWorld::WeatherTypeFromString(env["weather_target"].get<std::string>(),
                                      target))
    {
      world.SetWeatherInternal(target, config.WeatherAuto.TransitionSeconds,
                               config.WeatherRuntime.ManualOverride);
    }
  }
  if (env.contains("lighting") && env["lighting"].is_object())
  {
    const json &lighting = env["lighting"];
    world.SetLightingDebugEnabled(lighting.value("debug", false));
    world.SetWeatherOverlayEnabled(lighting.value("weather_overlay", true));
    world.SetWeatherParticlesEnabled(lighting.value("weather_particles", true));
  }
  auto &state = world.GetAtmosphere().GetStateMutable();
  state.DayCount = env.value("day_count", uint64_t{0});
  if (env.contains("star_visibility"))
    state.StarVisibility =
        std::clamp(env.value("star_visibility", 0.0f), 0.0f, 1.0f);
  if (env.contains("cloud_coverage"))
    state.CloudCoverage =
        std::clamp(env.value("cloud_coverage", 0.2f), 0.0f, 1.0f);
  if (env.contains("star_visibility_override"))
    state.StarVisibilityOverride =
        std::clamp(env.value("star_visibility_override", -1.0f), -1.0f, 1.0f);
  if (env.contains("cloud_coverage_override"))
    state.CloudCoverageOverride =
        std::clamp(env.value("cloud_coverage_override", -1.0f), -1.0f, 1.0f);
  world.EnsureDefaultCelestialBodies();
  world.GetAtmosphere().RefreshSkyVisualStateForRender();
}

void UWorldMetadataStore::LoadUsers(UWorld &world, const std::string &file_name,
                                    const json *staged)
{
  if (!staged && !std::filesystem::exists(file_name))
    return;
  try
  {
    auto d = staged ? *staged : ReadOwnershipJson(file_name);
    if (!staged)
    {
      json empty = {{"creatures", json::array()}};
      ownership::Validate(empty, d);
    }
    bool legacyInventory = false;
    for (const auto &saved : d)
      legacyInventory |=
          saved.is_object() && saved.value("inventory_version", 0) < 4;
    if (legacyInventory && !staged)
    {
      std::error_code backupError;
      std::filesystem::copy_file(file_name, file_name + ".inventory-pre-v4.bak",
                                 std::filesystem::copy_options::skip_existing,
                                 backupError);
      if (backupError)
        throw std::runtime_error("Inventory backup failed: " +
                                 backupError.message());
    }
    world.Users.clear();
    for (auto i = d.begin(); i != d.end(); ++i)
    {
      const auto user_name = i.key();
      const auto user_data = i.value();

      world.AddUser(user_name,
                    user_data.value("player_creature_id", CreatureId{0}));
      auto user = world.GetUser(user_name);
      ownership::Check(user != nullptr, "missing user");
      const auto requiredId =
          user_data.value("player_creature_id", CreatureId{0});
      ownership::Check(!requiredId || user->GetPlayerCreatureId() == requiredId,
                       "could not restore player identity");
      glm::vec3 position = world.SpawnPoint;
      const auto position_value = user_data.value("position", json::array());
      if (position_value.is_array() && position_value.size() == 3)
      {
        position = glm::vec3(position_value[0].get<float>(),
                             position_value[1].get<float>(),
                             position_value[2].get<float>());
      }
      user->SetPosition(position);
      world.SanitizeUserPosition(user);

      if (user_data.contains("player_creature_id"))
      {
        const CreatureId saved_id =
            user_data["player_creature_id"].get<CreatureId>();
        if (world.GetCreature(saved_id))
        {
          user->SetPlayerCreatureId(saved_id);
          world.Environment.SetPlayerCreatureId(saved_id);
        }
      }
      if (user_data.contains("human_appearance"))
        user->SetHumanAppearance(
            user_data["human_appearance"].get<HumanAppearance>());
      if (user_data.contains("personal_spawn_point") &&
          user_data["personal_spawn_point"].is_array() &&
          user_data["personal_spawn_point"].size() == 3)
      {
        const auto &sp = user_data["personal_spawn_point"];
        user->SetPersonalSpawnPoint(
            glm::vec3(sp[0].get<float>(), sp[1].get<float>(),
                      sp[2].get<float>()));
      }
      else
      {
        user->ClearPersonalSpawnPoint();
      }
      if (user_data.contains("selected_skin_id"))
      {
        user->SetSelectedSkinId(
            user_data["selected_skin_id"].get<std::string>());
      }
      else if (user_data.contains("selected_appearance_type"))
      {
        user->SetSelectedAppearanceTypeId(
            user_data["selected_appearance_type"].get<std::string>());
        user->SetSelectedSkinId(
            user_data["selected_appearance_type"].get<std::string>());
      }
      UCreature *player_creature =
          world.GetCreature(user->GetPlayerCreatureId());
      if (!player_creature && world.Environment.GetPlayerCreatureId() != 0)
      {
        user->SetPlayerCreatureId(world.Environment.GetPlayerCreatureId());
        player_creature =
            world.GetCreature(world.Environment.GetPlayerCreatureId());
      }
      if (!player_creature)
      {
        std::string species_id = "human";
        if (const auto &creature_definitions =
                world.GetCreatureDefinitionStorage())
        {
          const std::string controlled =
              creature_definitions->GetControlledDefaultSpeciesId();
          if (!controlled.empty())
            species_id = controlled;
        }
        const glm::vec3 eye_offset = world.ResolveControlledDefaultEyeOffset();
        const glm::vec3 body_origin = BodyOriginFromEye(position, eye_offset);
        const CreatureId pid = world.SpawnCreature(species_id, body_origin);
        if (pid != 0)
        {
          user->SetPlayerCreatureId(pid);
          world.Environment.SetPlayerCreatureId(pid);
          if (world.Users.size() == 1)
            world.Environment.SetControlledCreatureId(pid);
          if (UPlayer *player = dynamic_cast<UPlayer *>(world.GetCreature(pid)))
            player->BindUser(user);
          player_creature = world.GetCreature(pid);
        }
      }
      if (player_creature)
      {
        const glm::vec3 eye_offset = player_creature->GetEyeOffset();
        player_creature->SetBodyOrigin(
            BodyOriginFromEye(user->GetPosition(), eye_offset));
      }

      float yaw = -90.0f;
      float pitch = 0.0f;
      if (user_data.contains("yaw"))
        yaw = user_data["yaw"].get<float>();
      if (user_data.contains("pitch"))
        pitch = user_data["pitch"].get<float>();
      user->SetCameraOrientation(yaw, pitch);

      if (player_creature)
      {
        RestoreUserCreatureInventoryAndStats(world, *player_creature, user_data,
                                             yaw, pitch, *user);
      }

      if (auto camera = world.GetUserCameraView(user_name))
      {
        camera->SetPositionFromWorld(position);
        camera->SetOrientation(yaw, pitch);
      }
    }
  }
  catch (const json::exception &e)
  {
    std::cerr << "JSON parsing error in LoadUsers: " << e.what() << std::endl;
    throw;
  }
}

void UWorldMetadataStore::SaveUsers(UWorld &world, const std::string &file_name)
{
  world.RequireOwnershipWrite();
  json objects;

  for (auto i = world.Users.begin(); i != world.Users.end(); ++i)
  {
    const auto &user_name = i->first;
    auto user = i->second;

    glm::vec3 position = user->GetPosition();
    float yaw = user->GetCameraYaw();
    float pitch = user->GetCameraPitch();
    if (user_name == world.CurrentUserName)
    {
      if (auto camera = world.GetUserCameraView(user_name))
      {
        position = camera->GetPosition();
        yaw = camera->GetYaw();
        pitch = camera->GetPitch();
        user->SetPosition(position);
        user->SetCameraOrientation(yaw, pitch);
      }
    }

    json user_json;
    user_json["position"] = json::array({position.x, position.y, position.z});
    user_json["yaw"] = yaw;
    user_json["pitch"] = pitch;
    user_json["player_creature_id"] = user->GetPlayerCreatureId();
    user_json["human_appearance"] = user->GetHumanAppearance();
    if (const auto &sp = user->GetPersonalSpawnPoint())
    {
      user_json["personal_spawn_point"] = json::array({sp->x, sp->y, sp->z});
    }
    if (!user->GetSelectedSkinId().empty())
    {
      user_json["selected_skin_id"] = user->GetSelectedSkinId();
    }
    else if (!user->GetSelectedAppearanceTypeId().empty())
    {
      user_json["selected_appearance_type"] =
          user->GetSelectedAppearanceTypeId();
    }

    if (UCreature *player_creature =
            world.GetCreature(user->GetPlayerCreatureId()))
    {
      WriteCreatureEffects(user_json, player_creature->GetStatusEffects());
      player_creature->GetInventory().SerializeToJson(user_json);
      CreatureStatsJson::Write(user_json, player_creature->GetVitals(),
                               player_creature->GetAttributes());
    }

    objects[user_name] = user_json;
  }

  const auto text = objects.dump(4);
  std::error_code failure;
  if (!world.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
    throw std::filesystem::filesystem_error(
        "Cannot save user ownership snapshot", file_name, failure);
}

void UWorldMetadataStore::LoadWorldData(UWorld &world,
                                        const std::string &file_name)
{
  world.SetPlayerDead(false);
  world.SetHardcoreDead(false);
  std::string val;
  std::ifstream file(file_name);
  if (file.is_open())
  {
    std::stringstream buffer;
    buffer << file.rdbuf();
    val = buffer.str();
    file.close();
  }
  else
  {
    std::cerr << "Failed to open world data file: " << file_name << std::endl;
    return;
  }

  try
  {
    json d = json::parse(val);
    std::string world_name_value = d.value("world_name", "");
    json spawn_point_value = d.value("spawn_point", json::array());

    if (world_name_value.empty() || !spawn_point_value.is_array() ||
        spawn_point_value.size() != 3)
      return;

    world.WorldName = world_name_value;
    world.SpawnPoint = glm::vec3(spawn_point_value[0].get<float>(),
                                 spawn_point_value[1].get<float>(),
                                 spawn_point_value[2].get<float>());

    if (d.contains("terrain") && d["terrain"].is_string())
      world.TerrainType = d["terrain"].get<std::string>();
    if (d.contains("world_seed"))
      world.WorldSeed = d["world_seed"].get<uint32_t>();
    if (d.contains("procedural") && d["procedural"].is_object())
    {
      world.ProceduralTemplate = ParseProceduralSettings(d);
      world.TerrainType =
          ProceduralGeneratorToString(world.ProceduralTemplate.Generator);
      world.WorldSeed = world.ProceduralTemplate.Seed;
    }
    else
    {
      world.ProceduralTemplate.Seed = world.WorldSeed;
      world.ProceduralTemplate.Generator =
          ProceduralGeneratorFromString(world.TerrainType);
      ResolveProceduralDefaults(world.ProceduralTemplate);
      ApplyGeneratorTierDefaults(world.ProceduralTemplate);
    }

    ParseResourcePackLists(d, world);

    if (d.contains("catalog_fingerprint") &&
        d["catalog_fingerprint"].is_string())
      world.CatalogFingerprint = d["catalog_fingerprint"].get<std::string>();
    else
      world.CatalogFingerprint.clear();

    if (d.contains("worldgen_sets") && d["worldgen_sets"].is_object())
    {
      std::string wg_error;
      if (!world.WorldGenInputs.ParseSettings(d["worldgen_sets"], wg_error))
      {
        std::cerr << "LoadWorldData: worldgen_sets error: " << wg_error
                  << std::endl;
      }
      else
      {
        std::string val_error;
        if (!ValidateWorldGenSets(world.WorldGenInputs.Settings(), val_error))
        {
          std::cerr << "LoadWorldData: worldgen_sets validation: " << val_error
                    << std::endl;
        }
        world.RebuildResolvedObjectFeatures();
      }
    }
    else
    {
      std::cerr << "LoadWorldData: missing required worldgen_sets" << std::endl;
    }

    if (d.contains("view") && d["view"].is_object())
      world.SetViewSettings(WorldViewSettings::FromJson(d["view"]));
    else
      world.SetViewSettings(WorldViewSettings{});

    world.SetThrowSettings(d.value("throw_settings", ThrowSettings{}));
    if (d.contains("game_mode") && d["game_mode"].is_string())
      world.SetGameMode(
          WorldGameModeFromString(d["game_mode"].get<std::string>()));
    else
      world.SetGameMode(WorldGameMode::Creative);

    world.SetDifficulty(ReadWorldDifficulty(d));
    world.SetAllowCheats(ReadAllowCheats(d, world.GetGameMode()));
    world.SetKeepInventory(ReadKeepInventory(d));
    const WorldDeathState deathState = ReadWorldDeathState(d);
    world.SetHardcoreDead(deathState.HardcoreCompleted);
    world.SetPlayerDead(deathState.PlayerDead);

    if (d.contains("environment") && d["environment"].is_object())
      ApplyLoadedEnvironmentJson(d["environment"], world);
  }
  catch (const json::exception &e)
  {
    std::cerr << "JSON parsing error in LoadWorldData: " << e.what()
              << std::endl;
  }
}

void UWorldMetadataStore::SaveWorldData(UWorld &world,
                                        const std::string &file_name,
                                        const std::string &world_folder_path)
{
  world.RequireOwnershipWrite();
  const bool acknowledges_current_metadata =
      WorldMetadataRetryAt != std::chrono::steady_clock::time_point{} &&
      file_name == world_folder_path + "/world_data.json";
  json world_data;

  world_data["world_name"] = world.WorldName;
  world_data["terrain"] = world.TerrainType;
  world_data["world_seed"] = world.WorldSeed;
  WriteProceduralSettings(world_data, world.ProceduralTemplate);

  world_data["spawn_point"] =
      json::array({world.SpawnPoint.x, world.SpawnPoint.y, world.SpawnPoint.z});

  if (!world.ResourcePacksPrimary.empty() ||
      !world.ResourcePacksSecondary.empty())
  {
    auto &rp = world_data["resource_packs"];
    if (!world.ResourcePacksPrimary.empty())
      rp["primary"] = world.ResourcePacksPrimary;
    if (!world.ResourcePacksSecondary.empty())
      rp["secondary"] = world.ResourcePacksSecondary;
    if (!world.WorldgenOwnerPackId.empty())
      rp["worldgen_owner"] = world.WorldgenOwnerPackId;
  }
  else if (!world.ResourcePacksEnabled.empty())
  {
    world_data["resource_packs"]["primary"] = world.ResourcePacksEnabled;
  }

  if (!world.CatalogFingerprint.empty())
    world_data["catalog_fingerprint"] = world.CatalogFingerprint;

  WriteWorldGenSets(world_data, world.WorldGenInputs.Settings());
  if (auto camera = world.GetCurrentCameraView())
    world.SetViewSettings(camera->CaptureWorldViewSettings());

  world.GetAtmosphere().SyncDefaultCelestialBodiesToConfig();
  EnvironmentConfig config = world.GetEnvironmentConfig();
  config.TimeOfDay = world.GetEnvironmentState().TimeOfDayNormalized;
  config.DayLengthMinutes = world.GetEnvironmentState().DayLengthMinutes;
  json env = config.ToJson();
  env["day_count"] = world.GetEnvironmentState().DayCount;
  env["time_frozen"] = world.GetEnvironmentState().TimeFrozen;
  env["weather"] =
      UWorld::WeatherTypeToString(world.GetEnvironmentState().Weather);
  env["weather_target"] =
      UWorld::WeatherTypeToString(world.GetEnvironmentState().TargetWeather);
  json weather_auto;
  config.WriteWeatherAutoToJson(weather_auto);
  env["weather_auto"] = weather_auto;
  env["lighting_version"] = 1;
  env["lighting"]["debug"] = world.GetLightingSettings().DebugEnabled;
  env["lighting"]["weather_overlay"] =
      world.GetLightingSettings().WeatherOverlayEnabled;
  env["lighting"]["weather_particles"] =
      world.GetLightingSettings().WeatherParticlesEnabled;
  env["star_visibility"] = world.GetEnvironmentState().StarVisibility;
  env["cloud_coverage"] = world.GetEnvironmentState().CloudCoverage;
  env["star_visibility_override"] =
      world.GetEnvironmentState().StarVisibilityOverride;
  env["cloud_coverage_override"] =
      world.GetEnvironmentState().CloudCoverageOverride;
  world_data["environment"] = env;
  world_data["view"] = world.GetViewSettings().ToJson();
  world_data["throw_settings"] = world.GetThrowSettings();
  world_data["game_mode"] = WorldGameModeToString(world.GetGameMode());
  WriteWorldDifficulty(world_data, world.GetDifficulty());
  WriteAllowCheats(world_data, world.GetAllowCheats());
  WriteKeepInventory(world_data, world.GetKeepInventory());
  WriteHardcoreWorldCompleted(world_data, world.IsHardcoreDead());
  WritePlayerDeadState(world_data, world.IsPlayerDead());

  const auto text = world_data.dump(4);
  std::error_code failure;
  if (!world.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
    throw std::filesystem::filesystem_error("Cannot save world metadata",
                                            file_name, failure);
  if (acknowledges_current_metadata)
    WorldMetadataRetryAt = {};
}

void UWorldMetadataStore::RequestWorldMetadataSave() noexcept
{
  if (WorldMetadataRetryAt == std::chrono::steady_clock::time_point{} ||
      WorldMetadataRetryAt == std::chrono::steady_clock::time_point::max())
    WorldMetadataRetryAt = std::chrono::steady_clock::now();
}

std::error_code UWorldMetadataStore::TickWorldMetadataSave(
    UWorld &world, const std::string &world_folder_path,
    std::chrono::steady_clock::time_point now)
{
  if (!world.CanWriteOwnership())
    return std::make_error_code(std::errc::operation_not_permitted);
  if (WorldMetadataRetryAt == std::chrono::steady_clock::time_point{} ||
      now < WorldMetadataRetryAt)
    return {};
  WorldMetadataRetryAt = now + kSaveRetryDelay;
  try
  {
    SaveWorldData(world, world_folder_path + "/world_data.json",
                  world_folder_path);
    return {};
  }
  catch (const std::system_error &error)
  {
    CubatariumLogError("SaveMetadata", error.what());
    return error.code();
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("SaveMetadata", error.what());
    return std::make_error_code(std::errc::io_error);
  }
}

void UWorldMetadataStore::SuspendWorldMetadataSave() noexcept
{
  WorldMetadataRetryAt = std::chrono::steady_clock::time_point::max();
}

void UWorldMetadataStore::ResetForFolderChange() noexcept
{
  BoundBlockCatalog.reset();
  WorldMetadataRetryAt = {};
}

void UWorldMetadataStore::OnRelocatedFolder() noexcept
{
  WorldMetadataRetryAt = {};
}

void UWorldMetadataStore::ResetBlockIdTable(UChunkStorageService *storage)
{
  BoundBlockCatalog.reset();
  if (!storage || !storage->GetSettings().blockIdRemap)
    return;
  auto settings = storage->GetSettings();
  settings.blockIdRemap.reset();
  storage->SetSettings(settings);
}

void UWorldMetadataStore::ApplyBlockIdTable(
    UWorld &world, UChunkStorageService *storage,
    const std::string &world_folder_path)
{
  BindBlockIdTable(world, storage, world_folder_path, world_folder_path, false);
}

void UWorldMetadataStore::PrepareBlockIdTableForSave(
    UWorld &world, UChunkStorageService *storage, const std::string &folder,
    const std::string &world_folder_path)
{
  BindBlockIdTable(world, storage, folder, world_folder_path, true);
}

bool UWorldMetadataStore::PrepareStreamingBlockTable(
    UWorld &world, UChunkStorageService *storage,
    const std::string &world_folder_path, glm::ivec3 column)
{
  try
  {
    PrepareBlockIdTableForSave(world, storage, world_folder_path,
                               world_folder_path);
    return true;
  }
  catch (const std::runtime_error &error)
  {
    CubatariumLogError("WorldColumnSave",
                       "outcome=blocked_block_table column=(" +
                           std::to_string(column.x) + "," +
                           std::to_string(column.z) +
                           ") error=" + std::string(error.what()));
    return false;
  }
}

void UWorldMetadataStore::BindBlockIdTable(
    UWorld &world, UChunkStorageService *storage, const std::string &folder,
    const std::string &world_folder_path, bool saving)
{
  if (!storage || !world.BlockRegistry || folder.empty())
    return;
  const auto path = std::filesystem::path(folder) / BlockIdTable::kFileName;
  const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
  std::optional<BlockIdTable> stored;
  std::error_code ec;
  if (std::filesystem::exists(path, ec))
  {
    if (saving && folder == world_folder_path && catalog &&
        BoundBlockCatalog.lock() == catalog)
      return;
    std::ifstream input(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    stored = BlockIdTable::FromJson(text);
    if (!stored)
      throw BlockIdTableError("Cannot read the world's block ID table. "
                              "Check block_ids.json or restore a backup.");
  }
  else if (ec)
    throw std::filesystem::filesystem_error("Cannot check the world block table",
                                            path, ec);
  else if (saving && storage->GetSettings().blockIdRemap)
    throw BlockIdTableError(
        "The world block ID table disappeared during this session.");

  UBlockRegistry &registry = *world.BlockRegistry;
  const auto resolution = ResolveBlockIdTable(
      stored, RuntimeBlockNames(registry), [&registry](const std::string &name)
      { return registry.GetIdByTypeName(name); });
  if ((stored || saving) && resolution.table_changed)
    if (const auto error = WriteBlockIdTable(folder, resolution.table))
      throw std::filesystem::filesystem_error(
          "Cannot update the world block table", path, error);
  auto settings = storage->GetSettings();
  if (settings.blockIdRemap != resolution.remap)
  {
    settings.blockIdRemap = resolution.remap;
    storage->SetSettings(settings);
  }
  if (folder == world_folder_path)
    BoundBlockCatalog = catalog;
  if (resolution.remap)
  {
    CubatariumLogInfo("BlockIds",
                      "block catalog differs from the world's block table: "
                      "remapped=" +
                          std::to_string(resolution.remapped_ids) +
                          " placeholders=" +
                          std::to_string(resolution.placeholder_ids) +
                          " added=" + std::to_string(resolution.added_ids));
  }
}

} // namespace cutum
