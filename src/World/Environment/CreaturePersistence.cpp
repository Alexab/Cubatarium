#include "World/Environment/CreaturePersistence.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Creatures/Bonds/CreatureBondJson.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreaturePersistenceJson.h"
#include "Creatures/Core/UCreatureFactory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Player/User.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Creatures/Stats/CreatureStatsJson.h"
#include "Game/Economy/TradeService.h"
#include "Game/ModePolicy.h"
#include "Game/Survival/SurvivalSystems.h"
#include "World/Core/World.h"
#include "World/Environment/WorldEnvironment.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

namespace cutum
{

namespace
{

/// Bumped when creatures.json layout changes; old versions keep loading via
/// the migration notes in LoadCreatures.
constexpr int kCreatureSaveFormatVersion = 2;

void RemapLegacySpeciesType(std::string &type)
{
  if (type == "test_mob" || type == "scout")
  {
    type = "sheep";
  }
  else if (type == "brute")
  {
    type = "sand_monster";
  }
  else if (type == "drifter")
  {
    type = "wolf";
  }
}

void RemapLegacySkinId(std::string &skinId)
{
  if (skinId == "scout_golden")
  {
    skinId = "sheep_wool_golden";
  }
  else if (skinId == "drifter_ice")
  {
    skinId = "wolf_snow";
  }
  else if (skinId == "brute_rust")
  {
    skinId.clear();
  }
}

} // namespace

using json = nlohmann::json;

void UCreaturePersistence::LinkUsersToPlayerCreatures(
    const UWorldEnvironment &environment,
    std::map<std::string, std::shared_ptr<UUser>> &users)
{
  const CreatureId playerId = environment.GetPlayerCreatureId();
  for (auto &entry : users)
  {
    if (entry.second && entry.second->GetPlayerCreatureId() == 0 &&
        playerId != 0)
    {
      entry.second->SetPlayerCreatureId(playerId);
    }
  }
}

void UCreaturePersistence::LoadCreatures(UWorld &owner,
                                         UWorldEnvironment &environment,
                                         const std::string &file_name,
                                         const json *staged)
{
  if (!staged && !std::filesystem::exists(file_name))
  {
    return;
  }
  try
  {
    json data = staged ? *staged : ReadOwnershipJson(file_name);
    if (!staged && ownership::Validate(data, json::object(), false))
    {
      BackupOwnership(std::filesystem::path(file_name).parent_path());
    }
    const auto &creatureDefs = environment.GetCreatureDefinitionStorage();
    if (!data.at("creatures").empty() && !creatureDefs)
    {
      throw std::runtime_error("Creature definitions unavailable");
    }
    environment.GetPopulationController().MarkLoadedFromPersisted();
    bool legacyInventory = data.contains("world_physical_v1");
    for (const auto &saved : data["creatures"])
    {
      legacyInventory |= saved.value("inventory_version", 0) < 4;
    }
    if (legacyInventory && !staged)
    {
      std::error_code backupError;
      std::filesystem::copy_file(file_name, file_name + ".inventory-pre-v4.bak",
                                 std::filesystem::copy_options::skip_existing,
                                 backupError);
      if (backupError)
      {
        throw std::runtime_error("Creature inventory backup failed: " +
                                 backupError.message());
      }
    }
    const int formatVersion = data.value("format_version", 0);
    if (formatVersion == 0)
    {
      std::cerr << "LoadCreatures: no format_version in " << file_name
                << "; loading as pre-versioning save" << std::endl;
    }
    auto &registry = environment.GetRegistry();
    auto &population = environment.GetPopulationController();
    auto &activityDirector = environment.GetActivityDirector();
    auto &groups = environment.GetCreatureGroups();
    activityDirector.Clear();
    std::vector<UCreatureGroupRegistry::SavedMember> savedMembers;
    for (const auto &c : data["creatures"])
    {
      const auto id = c.at("id").get<CreatureId>();
      ownership::Check(!registry.ContainsRaw(id),
                       "identifier belongs to an existing actor");
      std::string type = c.at("type").get<std::string>();
      RemapLegacySpeciesType(type);
      ownership::Check(type != "player", "unexpected player in creature list");
      std::string skin = c.value("skin_id", "");
      RemapLegacySkinId(skin);
      const glm::vec3 bodyOrigin = ReadCreatureBodyOrigin(c, glm::vec3(0.0f));
      const CreatureDefinition *def = creatureDefs->Get(type);
      if (!def)
      {
        throw std::runtime_error("Unknown saved creature: " + type);
      }
      CreatureBuildParams buildParams;
      buildParams.Id = id;
      buildParams.bodyOrigin = bodyOrigin;
      buildParams.Source = ReadCreatureSpawnSource(c);
      buildParams.SkinId = skin;
      buildParams.AllowFlight =
          ModePolicy::AllowsFlight(owner.GetGameMode(), def->habitat);
      buildParams.SavedState = &c;
      buildParams.AllowPlayerRole = false;
      auto creature = UCreatureFactory::Build(*def, buildParams);
      ownership::Check(creature != nullptr, "could not build a saved creature");
      if (c.contains("human_appearance"))
      {
        creature->SetHumanAppearance(
            c["human_appearance"].get<HumanAppearance>());
      }
      if (c.contains("npc_profile"))
      {
        creature->SetNpcProfile(c["npc_profile"].get<NpcProfile>());
      }
      if (c.contains("control_kind") && c["control_kind"].is_string())
      {
        const std::string ck = c["control_kind"].get<std::string>();
        if (ck == "local_player")
          creature->SetControlKind(ActorControlKind::LocalPlayer);
        else if (ck == "remote_player")
          creature->SetControlKind(ActorControlKind::RemotePlayer);
        else if (ck == "autonomous_bot")
          creature->SetControlKind(ActorControlKind::AutonomousBot);
        else
          creature->SetControlKind(ActorControlKind::Wildlife);
      }
      else if (creature->IsScenarioNpc() || creature->GetTypeId() == "bot")
      {
        creature->SetControlKind(ActorControlKind::AutonomousBot);
      }
      creature->GetBond() = ReadCreatureBond(c);
      if (creature->GetBond().tame &&
          CountsTowardNaturalPopulationLimit(creature->GetSpawnSource()))
      {
        creature->SetSpawnSource(CreatureSpawnSource::Kept);
      }
      if (const float scale = BondRules::BodyScale(creature->GetBond());
          scale != 1.f)
      {
        creature->SetBodyScale(*def, scale);
      }
      glm::vec3 loaded_origin = creature->GetBodyOrigin();
      bool safePositionResolved = false;
      if (const auto recovered =
              population.FindRecoveredOrigin(*creature, *def, loaded_origin))
      {
        loaded_origin = *recovered;
        safePositionResolved = true;
      }
      else
      {
        population.MarkAwaitingPositionCheck(id);
      }
      creature->SetBodyOrigin(loaded_origin);
      if (safePositionResolved && def->habitat == CreatureHabitat::Terrestrial)
      {
        environment.SnapCreatureFeetToGround(*creature);
      }
      creature->UpdateFootprintOrientation(owner);
      ReadCreatureEffects(c, creature->GetStatusEffects());
      creature->GetInventory().SetItemDefinitions(
          owner.GetItemDefinitionStorage());
      const bool tame = creature->GetBond().tame;
      const bool isScenarioNpc = creature->IsScenarioNpc();
      registry.Insert(id, std::move(creature));
      activityDirector.OnCreatureAdded(
          id, isScenarioNpc ? std::string("npc_role") : def->behavior.Id,
          &def->behavior);
      if (const auto group = c.value("group_id", uint64_t{0}); group && !tame)
      {
        const auto rank = c.find("group_order");
        const bool valid =
            rank != c.end() && rank->is_number_integer() &&
            (rank->is_number_unsigned() || rank->get<int64_t>() >= 0);
        savedMembers.push_back(
            {group, id, type, valid ? rank->get<uint64_t>() : UINT64_MAX});
      }
      registry.AdvanceNextCreatureId(id + 1);
    }
    groups.RestoreMembers(std::move(savedMembers));
    if (registry.GetPlayerCreatureId() != 0 &&
        registry.GetControlledCreatureId() == 0)
    {
      registry.SetControlledCreatureId(registry.GetPlayerCreatureId());
    }
    owner.GetItemSystem().Deserialize(data);
    USurvivalSystems::Instance().Deserialize(data);
    environment.GetCreatureEcology().Load(owner, data);
    environment.GetFactionSystem().Deserialize(data);
    owner.GetBlockStateStore().Deserialize(data);
    owner.GetPoiRegistry().Deserialize(data);
    owner.GetDormantBotStore().Deserialize(data);
    owner.GetTradeService().Deserialize(data);
    environment.SyncCreatureSpatialIndex();
  }
  catch (const std::exception &e)
  {
    std::cerr << "LoadCreatures: " << e.what() << std::endl;
    throw;
  }
}

void UCreaturePersistence::SaveCreatures(UWorld &owner,
                                         UWorldEnvironment &environment,
                                         const std::string &file_name)
{
  owner.RequireOwnershipWrite();
  environment.FlushPendingCreatureRemovals();
  json root;
  root["format_version"] = kCreatureSaveFormatVersion;
  json arr = json::array();
  const auto &groups = environment.GetCreatureGroups();
  environment.ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter())
        {
          return;
        }
        json item;
        item["id"] = creature.GetId();
        item["type"] = creature.GetTypeId();
        if (creature.GetTypeId() == "human" || creature.GetTypeId() == "bot")
        {
          item["human_appearance"] = creature.GetHumanAppearance();
        }
        if (creature.IsScenarioNpc())
        {
          item["npc_profile"] = creature.GetNpcProfile();
        }
        switch (creature.GetControlKind())
        {
        case ActorControlKind::LocalPlayer:
          item["control_kind"] = "local_player";
          break;
        case ActorControlKind::RemotePlayer:
          item["control_kind"] = "remote_player";
          break;
        case ActorControlKind::AutonomousBot:
          item["control_kind"] = "autonomous_bot";
          break;
        case ActorControlKind::Wildlife:
        default:
          break;
        }
        WriteCreatureSpawnSource(item, creature.GetSpawnSource());
        if (!creature.GetSkinId().empty())
        {
          item["skin_id"] = creature.GetSkinId();
        }
        WriteCreatureBodyOrigin(item, creature.GetBodyOrigin());
        item["yaw"] = creature.GetYaw();
        item["pitch"] = creature.GetPitch();
        if (creature.IsFootprintSwapped())
        {
          item["footprint_swapped"] = true;
        }
        if (const auto *group = groups.Find(creature.GetId());
            group && group->members.size() > 1)
        {
          item["group_id"] = groups.GroupOf(creature.GetId());
          item["group_order"] = groups.IndexOf(creature.GetId());
        }
        item["movement_mode"] =
            creature.GetMovementMode() == CreatureMovementMode::Flying
                ? "flying"
                : "walking";
        WriteCreatureEffects(item, creature.GetStatusEffects());
        WriteCreatureBond(item, creature.GetBond());
        creature.GetInventory().SerializeToJson(item);
        CreatureStatsJson::Write(item, creature.GetVitals(),
                                 creature.GetAttributes());
        arr.push_back(item);
      });
  root["creatures"] = arr;
  USurvivalSystems::Instance().Serialize(root);
  environment.GetCreatureEcology().Save(owner, root);
  environment.GetFactionSystem().Serialize(root);
  owner.GetBlockStateStore().Serialize(root);
  owner.GetPoiRegistry().Serialize(root);
  owner.GetDormantBotStore().Serialize(root);
  owner.GetTradeService().Serialize(root);
  owner.GetItemSystem().Serialize(root);
  ownership::Validate(root, json::object(), false);

  const auto text = root.dump(2);
  std::error_code failure;
  if (!owner.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
  {
    throw std::filesystem::filesystem_error(
        "Cannot save creature ownership snapshot", file_name, failure);
  }
}

} // namespace cutum
