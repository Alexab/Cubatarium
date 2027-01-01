#include "Commands/WorldCommandModules.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/NpcProfile.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Environment/CreatureSpawnPlacement.h"
#include "Creatures/Factions/FactionSystem.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Game/GameSession.h"
#include "Game/ModePolicy.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include "World/Environment/BotSpawnService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/EncounterSpawner.h"
#include "World/Poi/WorldPoiRegistry.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace cutum
{

namespace
{

bool ParseCoordinateToken(const std::string &token, float base, float &out)
{
  if (token.empty())
  {
    return false;
  }
  try
  {
    if (token[0] == '~')
    {
      const float offset =
          token.size() > 1 ? std::stof(token.substr(1)) : 0.0f;
      out = base + offset;
      return true;
    }
    out = std::stof(token);
    return true;
  }
  catch (...)
  {
    return false;
  }
}

CommandResult HandleTpCommand(const std::shared_ptr<UWorld> &world,
                              const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  auto user = world->GetCurrentUser();
  auto camera = world->GetCurrentUserCamera();
  UCreature *controlled = world->GetControlledCreature();
  if (!user || !camera)
  {
    return {false, "No user/camera"};
  }

  glm::vec3 eye = camera->GetPosition();
  if (args.size() == 2 && commands_detail::Lower(args[1]) == "spawn")
  {
    eye = user->GetPersonalSpawnPoint().value_or(world->GetSpawnPoint());
  }
  else
  {
    if (args.size() < 4)
    {
      return {false, "Usage: /tp <x|~dx> <y|~dy> <z|~dz> [yaw pitch] | /tp spawn"};
    }
    if (!ParseCoordinateToken(args[1], eye.x, eye.x) ||
        !ParseCoordinateToken(args[2], eye.y, eye.y) ||
        !ParseCoordinateToken(args[3], eye.z, eye.z))
    {
      return {false, "Invalid coordinates"};
    }
    if (args.size() >= 6)
    {
      try
      {
        const float yaw = std::stof(args[4]);
        const float pitch = std::clamp(std::stof(args[5]), -89.0f, 89.0f);
        camera->SetOrientation(yaw, pitch);
        user->SetCameraOrientation(yaw, pitch);
      }
      catch (...)
      {
        return {false, "Invalid orientation"};
      }
    }
  }

  user->SetPosition(eye);
  camera->SetPosition(eye);
  camera->ResetVerticalPhysics();
  camera->SuspendFallThroughUnloadedChunks();
  if (controlled)
  {
    controlled->SetBodyOrigin(glm::vec3(
        eye.x, FeetYFromEye(eye, controlled->GetEyeOffset().y), eye.z));
  }
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(1) << "Teleported to (" << eye.x
      << ", " << eye.y << ", " << eye.z << ")";
  return {true, oss.str()};
}

CommandResult HandleFlyCommand(const std::shared_ptr<UWorld> &world,
                               const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  CreatureHabitat habitat = CreatureHabitat::Terrestrial;
  if (UCreature *controlled = world->GetControlledCreature())
  {
    if (const CreatureDefinition *def =
            world->GetCreatureDefinition(controlled->GetTypeId()))
    {
      habitat = def->habitat;
    }
  }
  if (!ModePolicy::AllowsFlight(world->GetGameMode(), habitat) &&
      !world->GetAllowCheats())
  {
    return {false, "Flight is disabled in Survival mode without cheats"};
  }
  auto camera = world->GetCurrentUserCamera();
  if (!camera)
  {
    return {false, "No camera"};
  }
  bool enable = !camera->GetFreeMove();
  if (args.size() >= 2)
  {
    const std::string token = commands_detail::Lower(args[1]);
    enable = token == "on" || token == "1" || token == "true";
  }
  camera->SetFreeMove(enable);
  if (UCreature *c = world->GetControlledCreature())
  {
    c->GetLocomotion().SetMode(enable ? CreatureMovementMode::Flying
                                      : CreatureMovementMode::Walking);
  }
  return {true, enable ? "Flight on" : "Flight off"};
}

CommandResult HandleSpeedCommand(const std::shared_ptr<UWorld> &world,
                                 const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  auto camera = world->GetCurrentUserCamera();
  UCreature *controlled = world->GetControlledCreature();
  if (!camera && !controlled)
  {
    return {false, "No active player"};
  }
  if (args.size() < 2)
  {
    const float walk = camera ? camera->GetLocomotionController().GetWalkSpeedScale()
                              : controlled->GetLocomotion().GetWalkSpeedScale();
    const float fly = camera ? camera->GetLocomotionController().GetFlySpeedScale()
                             : controlled->GetLocomotion().GetFlySpeedScale();
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << "Speed scales: walk=" << walk
        << "x, fly=" << fly << "x";
    return {true, oss.str()};
  }

  const std::string first = commands_detail::Lower(args[1]);
  if (first == "reset")
  {
    if (camera)
      camera->GetLocomotionController().ResetSpeedScales();
    if (controlled)
      controlled->GetLocomotion().ResetSpeedScales();
    return {true, "Movement speed scales reset to 1.0x"};
  }

  bool setWalk = true;
  bool setFly = true;
  size_t valueIdx = 1;
  if (first == "walk")
  {
    setFly = false;
    valueIdx = 2;
  }
  else if (first == "fly")
  {
    setWalk = false;
    valueIdx = 2;
  }
  if (args.size() <= valueIdx)
  {
    return {false, "Usage: /speed [walk|fly] <0.25..5.0|reset>"};
  }
  float scale = 1.0f;
  if (commands_detail::Lower(args[valueIdx]) != "reset")
  {
    try
    {
      scale = std::stof(args[valueIdx]);
    }
    catch (...)
    {
      return {false, "Invalid speed multiplier"};
    }
    if (scale < 0.25f || scale > 5.0f)
    {
      return {false, "Speed multiplier must be between 0.25 and 5.0"};
    }
  }
  if (setWalk)
  {
    if (camera)
      camera->GetLocomotionController().SetWalkSpeedScale(scale);
    if (controlled)
      controlled->GetLocomotion().SetWalkSpeedScale(scale);
  }
  if (setFly)
  {
    if (camera)
      camera->GetLocomotionController().SetFlySpeedScale(scale);
    if (controlled)
      controlled->GetLocomotion().SetFlySpeedScale(scale);
  }
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(2) << "Speed set: "
      << (setWalk && setFly ? "all" : (setWalk ? "walk" : "fly")) << "="
      << scale << "x";
  return {true, oss.str()};
}

CommandResult HandleHealCommand(const std::shared_ptr<UWorld> &world,
                                const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  UCreature *controlled = world->GetControlledCreature();
  if (!controlled)
  {
    return {false, "No controlled creature"};
  }
  auto &vitals = controlled->GetVitals();
  if (args.size() >= 2)
  {
    try
    {
      const float amount = std::stof(args[1]);
      if (amount <= 0.0f)
      {
        return {false, "Heal amount must be > 0"};
      }
      vitals.health = std::min(vitals.maxHealth, vitals.health + amount);
      return {true, "Healed +" + std::to_string(static_cast<int>(amount)) +
                        " HP"};
    }
    catch (...)
    {
      return {false, "Usage: /heal [amount]"};
    }
  }
  vitals.FillFull();
  vitals.fatalWounds = 0;
  controlled->GetStatusEffects().clear();
  return {true, "Restored full health, vitals and cleared effects"};
}

CommandResult HandleFeedCommand(const std::shared_ptr<UWorld> &world)
{
  if (!world)
  {
    return {false, "No world"};
  }
  UCreature *controlled = world->GetControlledCreature();
  if (!controlled)
  {
    return {false, "No controlled creature"};
  }
  auto &vitals = controlled->GetVitals();
  vitals.satiety = vitals.maxSatiety;
  vitals.thirst = vitals.maxThirst;
  vitals.fatigue = 0.0f;
  return {true, "Restored food, water and stamina"};
}

CommandResult HandleKillCommand(const std::shared_ptr<UWorld> &world,
                                const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  const std::string target =
      args.size() >= 2 ? commands_detail::Lower(args[1]) : "self";
  if (target == "items")
  {
    world->GetItemSystem().Clear();
    return {true, "Cleared all dropped world items"};
  }
  if (target == "hostiles" || target == "mobs")
  {
    std::vector<CreatureId> ids;
    world->ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.IsPlayerCharacter() || c.IsPossessed())
            return;
          if (target == "hostiles")
          {
            const auto *def = world->GetCreatureDefinition(c.GetTypeId());
            if (!def || !HasCreatureTag(def->catalog.tags, "hostile"))
              return;
          }
          ids.push_back(c.GetId());
        });
    for (CreatureId id : ids)
    {
      world->RemoveCreature(id);
    }
    return {true, "Removed " + std::to_string(ids.size()) + " " + target};
  }
  if (target == "self" || target == "player")
  {
    UCreature *player = world->GetControlledCreature();
    if (!player)
    {
      return {false, "No controlled creature"};
    }
    CreatureVitalsSystem::ApplyDamage(
        *world, *player, player->GetVitals().maxHealth * 10.0f,
        world->GetGameMode(), "command", 0, /*forceBypassCreative=*/true);
    return {true, "Killed player"};
  }
  try
  {
    const CreatureId id = static_cast<CreatureId>(std::stoull(args[1]));
    UCreature *c = world->GetCreature(id);
    if (!c)
    {
      return {false, "Creature not found: " + args[1]};
    }
    if (c->IsPlayerCharacter())
    {
      CreatureVitalsSystem::ApplyDamage(
          *world, *c, c->GetVitals().maxHealth * 10.0f, world->GetGameMode(),
          "command", 0, /*forceBypassCreative=*/true);
    }
    else
    {
      world->RemoveCreature(id);
    }
    return {true, "Killed creature Id=" + std::to_string(id)};
  }
  catch (...)
  {
    return {false, "Usage: /kill [self|hostiles|mobs|items|<creature_id>]"};
  }
}

CommandResult HandleSpawnPointCommand(const std::shared_ptr<UWorld> &world,
                                      const std::vector<std::string> &args,
                                      bool worldWide)
{
  if (!world)
  {
    return {false, "No world"};
  }
  auto user = world->GetCurrentUser();
  auto camera = world->GetCurrentUserCamera();
  glm::vec3 point = camera ? camera->GetPosition() : world->GetSpawnPoint();
  if (args.size() >= 4)
  {
    if (!ParseCoordinateToken(args[1], point.x, point.x) ||
        !ParseCoordinateToken(args[2], point.y, point.y) ||
        !ParseCoordinateToken(args[3], point.z, point.z))
    {
      return {false, "Invalid coordinates"};
    }
  }
  if (worldWide)
  {
    world->SetSpawnPoint(point);
    world->PersistWorldMetadata();
  }
  else
  {
    if (!user)
    {
      return {false, "No active user"};
    }
    user->SetPersonalSpawnPoint(point);
  }
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(1)
      << (worldWide ? "World spawn set to (" : "Personal spawn point set to (")
      << point.x << ", " << point.y << ", " << point.z << ")";
  return {true, oss.str()};
}

CommandResult HandleSpawnCommand(const std::shared_ptr<UWorld> &world,
                                 const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  if (args.size() < 2)
  {
    return {false, "Usage: /spawn <species> [skin]"};
  }
  const std::string &species = args[1];
  const CreatureDefinition *def = world->GetCreatureDefinition(species);
  if (!def)
  {
    return {false, "Unknown species: " + species};
  }
  if (!def->catalog.spawnable)
  {
    return {false, "Species is not spawnable: " + species};
  }
  const std::string skin = args.size() >= 3 ? args[2] : "";
  if (!skin.empty())
  {
    const auto &skinStorage = world->GetSkinDefinitionStorage();
    if (!skinStorage || !skinStorage->IsCompatible(skin, species))
    {
      return {false, "Skin is not compatible with species"};
    }
  }
  glm::vec3 viewerSize(0.6f, 1.8f, 0.6f);
  if (const UCreature *viewer = world->GetPlayerCreature())
  {
    viewerSize = viewer->GetCollisionSize();
  }
  const glm::vec3 bodyOrigin = ComputeSpawnBodyOriginAhead(
      *world, SpawnAheadDistance(0.5f * std::max(viewerSize.x, viewerSize.z),
                                 def->bounds.restSizeBlocks));
  const CreatureId id = world->SpawnCreature(
      species, bodyOrigin, skin,
      world->GetAllowCheats() ? CreatureSpawnSource::Kept
                              : CreatureSpawnSource::DebugCommand);
  if (id == 0)
  {
    return {false, "Spawn failed"};
  }
  return {true, "Spawned " + species + " Id=" + std::to_string(id)};
}

CommandResult HandleBotCommand(const std::shared_ptr<UWorld> &world,
                               const std::vector<std::string> &args)
{
  if (!world)
    return {false, "No world"};
  if (args.size() < 2)
  {
    return {false,
            "Usage: /bot <spawn|list|poi|dormant|policy|tp|role|skin|faction|cmd|rep> ..."};
  }
  const std::string sub = commands_detail::Lower(args[1]);
  if (sub == "spawn")
  {
    const std::string role =
        args.size() >= 3 ? commands_detail::Lower(args[2]) : "companion";
    uint64_t seed = 0;
    if (args.size() >= 4)
    {
      try
      {
        seed = std::stoull(args[3]);
      }
      catch (...)
      {
        return {false, "Invalid seed: " + args[3]};
      }
    }
    std::optional<FactionId> faction;
    if (args.size() >= 5)
      faction = ParseFactionId(commands_detail::Lower(args[4]),
                               DefaultFactionForRole(role));

    const CreatureDefinition *def = world->GetCreatureDefinition("bot");
    if (!def)
      return {false, "Bot species definition not loaded"};
    glm::vec3 viewerSize(0.6f, 1.8f, 0.6f);
    if (const UCreature *viewer = world->GetPlayerCreature())
      viewerSize = viewer->GetCollisionSize();
    const glm::vec3 bodyOrigin = ComputeSpawnBodyOriginAhead(
        *world, SpawnAheadDistance(0.5f * std::max(viewerSize.x, viewerSize.z),
                                   def->bounds.restSizeBlocks));

    BotSpawnSpec spec;
    spec.RoleId = role;
    spec.BodyOrigin = bodyOrigin;
    spec.Seed = seed;
    spec.FactionOverride = faction;
    if (role == "companion")
      spec.OwnerId = world->GetPlayerCreatureId();
    spec.Source = world->GetAllowCheats() ? CreatureSpawnSource::Kept
                                          : CreatureSpawnSource::DebugCommand;
    const CreatureId id = UBotSpawnService::SpawnRoleBot(*world, spec);
    if (id == 0)
      return {false, "Failed to spawn bot"};
    const UCreature *spawned = world->GetCreature(id);
    const std::string name =
        spawned ? spawned->GetNpcProfile().DisplayName : role;
    return {true, "Spawned bot '" + name + "' role=" + role +
                      " faction=" +
                      FactionIdToString(
                          spawned ? spawned->GetNpcProfile().Faction
                                  : DefaultFactionForRole(role)) +
                      " Id=" + std::to_string(id)};
  }

  if (sub == "list")
  {
    std::ostringstream oss;
    int count = 0;
    world->ForEachCreature(
        [&](const UCreature &c)
        {
          if (!c.IsScenarioNpc() && c.GetTypeId() != "bot")
            return;
          ++count;
          const auto &p = c.GetNpcProfile();
          const auto pos = c.GetBodyOrigin();
          oss << "#" << c.GetId() << " "
              << (p.DisplayName.empty() ? c.GetTypeId() : p.DisplayName)
              << " [" << (p.RoleId.empty() ? "bot" : p.RoleId) << "/"
              << FactionIdToString(world->ResolveCreatureFaction(c)) << "] HP="
              << static_cast<int>(c.GetVitals().health) << " ("
              << static_cast<int>(pos.x) << "," << static_cast<int>(pos.y)
              << "," << static_cast<int>(pos.z) << ")\n";
        });
    if (count == 0)
      return {true, "No active bots"};
    return {true, "Bots (" + std::to_string(count) + "):\n" + oss.str()};
  }

  if (sub == "dormant")
  {
    const auto &recs = world->GetDormantBotStore().GetRecords();
    if (recs.empty())
      return {true, "No dormant bots"};
    std::ostringstream oss;
    for (const auto &r : recs)
    {
      oss << "#" << r.OriginalId << " " << r.Profile.DisplayName << " ["
          << r.Profile.RoleId << "] (" << static_cast<int>(r.LastBodyOrigin.x)
          << "," << static_cast<int>(r.LastBodyOrigin.y) << ","
          << static_cast<int>(r.LastBodyOrigin.z) << ")\n";
    }
    return {true, "Dormant bots (" + std::to_string(recs.size()) + "):\n" +
                      oss.str()};
  }

  if (sub == "poi")
  {
    if (args.size() < 3 || commands_detail::Lower(args[2]) == "list")
    {
      const auto &pois = world->GetPoiRegistry().GetPois();
      if (pois.empty())
        return {true, "No registered POIs"};
      std::ostringstream oss;
      for (const auto &p : pois)
      {
        oss << "#" << p.Id << " " << p.Name << " [" << PoiKindToString(p.Kind)
            << "] (" << p.Anchor.x << "," << p.Anchor.y << "," << p.Anchor.z
            << ") slots=" << p.Slots.size() << (p.Built ? " built" : " planned")
            << "\n";
      }
      return {true, "POIs (" + std::to_string(pois.size()) + "):\n" + oss.str()};
    }
    const auto kind = PoiKindFromString(commands_detail::Lower(args[2]));
    if (!kind)
      return {false,
              "Usage: /bot poi <list|village|dock|hunter_lodge|lumber_camp|quarry_camp|bandit_camp>"};
    const glm::vec3 ahead = ComputeSpawnBodyOriginAhead(*world, 12.0f);
    const glm::ivec3 anchor(static_cast<int>(std::floor(ahead.x)),
                            static_cast<int>(std::floor(ahead.y)) - 1,
                            static_cast<int>(std::floor(ahead.z)));
    auto poi = UWorldPoiRegistry::CreatePoiTemplate(
        *kind, anchor, static_cast<uint64_t>(world->GetWorldSeed()) ^
                           static_cast<uint64_t>(anchor.x * 31 + anchor.z));
    UWorldPoiRegistry::BuildSettlementInWorld(*world, poi);
    const uint64_t poiId = world->GetPoiRegistry().RegisterPoi(std::move(poi));
    const int residents =
        world->GetEncounterSpawner().PopulatePoiResidents(*world, poiId);
    const auto *saved = world->GetPoiRegistry().FindPoi(poiId);
    return {true, "Built POI '" + (saved ? saved->Name : std::string{}) +
                      "' (" + PoiKindToString(*kind) + ") residents=" +
                      std::to_string(residents)};
  }

  if (sub == "policy")
  {
    if (args.size() >= 3)
    {
      const std::string val = commands_detail::Lower(args[2]);
      if (val != "off" && val != "role" && val != "autonomous")
        return {false, "Usage: /bot policy [off|role|autonomous]"};
      const BotWorldEditPolicy next = ParseBotWorldEditPolicy(val);
      world->SetBotWorldEditPolicy(next);
      return {true, std::string("Bot world edits policy = ") +
                        BotWorldEditPolicyToString(next)};
    }
    return {true, std::string("Bot world edits policy = ") +
                      BotWorldEditPolicyToString(world->GetBotWorldEditPolicy())};
  }

  if (sub == "rep")
  {
    const CreatureId playerId = world->GetPlayerCreatureId();
    if (playerId == 0)
      return {false, "No active player"};
    const FactionId faction =
        args.size() >= 3
            ? ParseFactionId(commands_detail::Lower(args[2]),
                             FactionId::Villagers)
            : FactionId::Villagers;
    if (args.size() >= 4)
    {
      try
      {
        const int delta = std::stoi(args[3]);
        const int next =
            world->GetFactionSystem().AdjustReputation(playerId, faction, delta);
        return {true, std::string("Reputation with ") +
                          FactionIdToString(faction) + " = " +
                          std::to_string(next)};
      }
      catch (...)
      {
        return {false, "Usage: /bot rep <faction> [delta]"};
      }
    }
    const int cur = world->GetFactionSystem().GetReputation(playerId, faction);
    return {true, std::string("Reputation with ") + FactionIdToString(faction) +
                      " = " + std::to_string(cur)};
  }

  if (args.size() < 3)
  {
    return {false,
            "Usage: /bot <tp|role|skin|faction|cmd> <creature_id> [value]"};
  }
  CreatureId targetId = 0;
  try
  {
    targetId = static_cast<CreatureId>(std::stoull(args[2]));
  }
  catch (...)
  {
    return {false, "Invalid creature id: " + args[2]};
  }
  UCreature *bot = world->GetCreature(targetId);
  if (!bot || bot->IsPlayerCharacter())
    return {false, "Bot not found: " + args[2]};

  if (sub == "tp")
  {
    const glm::vec3 dst = ComputeSpawnBodyOriginAhead(*world, 2.5f);
    bot->SetBodyOrigin(dst);
    bot->ResetFallTracker();
    world->Creatures().SnapCreatureFeetToGround(*bot);
    world->SyncPhysicalCreatureIndex();
    return {true, "Teleported bot Id=" + std::to_string(targetId)};
  }
  if (sub == "role")
  {
    if (args.size() < 4)
      return {false, "Usage: /bot role <id> <role>"};
    const std::string role = commands_detail::Lower(args[3]);
    UBotSpawnService::ApplyRoleToCreature(*world, *bot, role, 0, std::nullopt,
                                          true);
    return {true, "Bot Id=" + std::to_string(targetId) + " role=" + role};
  }
  if (sub == "skin")
  {
    if (args.size() < 4)
      return {false, "Usage: /bot skin <id> <skin_id|preset_role>"};
    const std::string skinArg = args[3];
    std::string err;
    if (world->TryApplySkin(targetId, skinArg, &err))
    {
      return {true, "Bot Id=" + std::to_string(targetId) + " skin=" + skinArg};
    }
    const std::string lowerRole = commands_detail::Lower(skinArg);
    const auto roles = AllRoleAppearancePresetIds();
    if (std::find(roles.begin(), roles.end(), lowerRole) != roles.end())
    {
      const uint64_t seed =
          static_cast<uint64_t>(targetId) * 0x9e3779b97f4a7c15ULL ^
          static_cast<uint64_t>(world->GetWorldSeed());
      const RoleAppearancePreset preset =
          MakeBuiltinRoleAppearancePreset(lowerRole);
      bot->SetHumanAppearance(RollAppearanceFromPreset(preset, seed));
      bot->SetSkinId(preset.BaseSkinId);
      return {true, "Bot Id=" + std::to_string(targetId) +
                        " appearance preset=" + lowerRole};
    }
    return {false, err.empty() ? ("Unknown skin or role preset: " + skinArg)
                               : err};
  }
  if (sub == "faction")
  {
    if (args.size() < 4)
      return {false, "Usage: /bot faction <id> <faction>"};
    const FactionId f = ParseFactionId(commands_detail::Lower(args[3]),
                                       FactionId::Villagers);
    bot->GetNpcProfileMutable().Faction = f;
    return {true, "Bot Id=" + std::to_string(targetId) +
                      " faction=" + FactionIdToString(f)};
  }
  if (sub == "cmd")
  {
    if (args.size() < 4)
      return {false, "Usage: /bot cmd <id> <follow|stay|patrol|guard>"};
    const CompanionOrder order =
        ParseCompanionOrder(commands_detail::Lower(args[3]));
    auto &p = bot->GetNpcProfileMutable();
    p.Order = order;
    if (order == CompanionOrder::GuardArea)
    {
      p.WorkPos = bot->GetBodyOrigin();
      p.HasWork = true;
    }
    else if (order == CompanionOrder::Stay)
    {
      p.HomePos = bot->GetBodyOrigin();
      p.HasHome = true;
    }
    if (p.OwnerId == 0)
      p.OwnerId = world->GetPlayerCreatureId();
    return {true, "Bot Id=" + std::to_string(targetId) +
                      " order=" + CompanionOrderToString(order)};
  }

  return {false, "Unknown /bot subcommand: " + sub};
}

} // namespace

void RegisterCreatureCommands(UGameSession &session, UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register(CommandSpec{
      "tp",
      {"teleport"},
      "/tp <x|~dx> <y|~dy> <z|~dz> [yaw pitch] | /tp spawn",
      "Teleport the player to coordinates or spawn",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleTpCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"spawn", "~"};
        return {};
      }});

  registry.Register(CommandSpec{
      "fly",
      {},
      "/fly [on|off]",
      "Toggle or set flight mode",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleFlyCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"on", "off"};
        return {};
      }});

  registry.Register(CommandSpec{
      "speed",
      {},
      "/speed [walk|fly] <0.25..5.0|reset>",
      "Query or set player walk/fly speed multiplier",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleSpeedCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"walk", "fly", "reset"};
        if (args.size() == 3)
          return {"1.0", "1.5", "2.0", "reset"};
        return {};
      }});

  registry.Register(CommandSpec{
      "heal",
      {},
      "/heal [amount]",
      "Restore health (and all vitals/effects when amount omitted)",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleHealCommand(world, args); },
      {}});

  registry.Register(CommandSpec{
      "feed",
      {},
      "/feed",
      "Restore food, water and stamina",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &)
      { return HandleFeedCommand(world); },
      {}});

  registry.Register(CommandSpec{
      "kill",
      {},
      "/kill [self|hostiles|mobs|items|<creature_id>]",
      "Kill player/creature or clear hostiles/mobs/dropped items",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleKillCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"self", "hostiles", "mobs", "items"};
        return {};
      }});

  registry.Register(CommandSpec{
      "spawnpoint",
      {},
      "/spawnpoint [x y z]",
      "Set personal respawn point",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleSpawnPointCommand(world, args, false); },
      {}});

  registry.Register(CommandSpec{
      "setworldspawn",
      {},
      "/setworldspawn [x y z]",
      "Set world spawn point",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleSpawnPointCommand(world, args, true); },
      {}});

  registry.Register(CommandSpec{
      "spawn",
      {},
      "/spawn <species> [skin]",
      "Spawn a creature in front of the player",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleSpawnCommand(world, args); },
      [world](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2 && world && world->GetCreatureDefinitionStorage())
        {
          return world->GetCreatureDefinitionStorage()->ListAllIds();
        }
        return {};
      }});

  registry.Register(CommandSpec{
      "select_skin",
      {},
      "/select_skin <skin_id>",
      "Apply a skin to the controlled creature",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false, "Usage: /select_skin <skin_id>"};
        }
        auto user = world->GetCurrentUser();
        UCreature *controlled = world->GetControlledCreature();
        if (!user || !controlled)
        {
          return {false, "No controlled creature"};
        }
        std::string error;
        if (!world->TryApplySkin(controlled->GetId(), args[1], &error))
        {
          return {false, error};
        }
        user->SetSelectedSkinId(args[1]);
        return {true, "Skin set to " + args[1]};
      },
      {}});

  registry.Register(CommandSpec{
      "apply_skin",
      {},
      "/apply_skin <skin_id>",
      "Apply a skin to the creature under crosshair",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false, "Usage: /apply_skin <skin_id>"};
        }
        auto camera = world->GetCurrentUserCamera();
        if (!camera)
        {
          return {false, "No camera"};
        }
        const auto target = world->PickCreatureByView(camera->GetPosition(),
                                                      camera->GetFront(), 8.0f);
        if (!target)
        {
          return {false, "No creature in view"};
        }
        std::string error;
        if (!world->TryApplySkin(*target, args[1], &error))
        {
          return {false, error};
        }
        return {true, "Applied skin " + args[1]};
      },
      {}});

  registry.Register(CommandSpec{
      "possess",
      {},
      "/possess [creature_id]",
      "Take control of a creature",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        CreatureId target = 0;
        if (args.size() >= 2)
        {
          try
          {
            target = static_cast<CreatureId>(std::stoull(args[1]));
          }
          catch (...)
          {
            return {false, "Invalid creature Id"};
          }
        }
        else
        {
          world->ForEachCreature(
              [&](UCreature &c)
              {
                if (target == 0 && !c.IsPlayerCharacter())
                {
                  target = c.GetId();
                }
              });
        }
        if (target == 0 || !world->SetControlledCreature(target))
        {
          return {false, "Cannot possess"};
        }
        if (auto cam = world->GetCurrentUserCamera())
        {
          if (UCreature *c = world->GetCreature(target))
          {
            cam->SetPosition(c->GetEyePosition());
            cam->SetOrientation(CameraYawFromModelYaw(c->GetYaw()),
                                c->GetPitch());
          }
        }
        return {true, "Possessing Id=" + std::to_string(target)};
      },
      {}});

  registry.Register(CommandSpec{
      "depossess",
      {},
      "/depossess",
      "Return control to the player creature",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        const CreatureId playerId = world->GetPlayerCreatureId();
        if (playerId == 0 || !world->SetControlledCreature(playerId))
        {
          return {false, "No player creature"};
        }
        if (auto cam = world->GetCurrentUserCamera())
        {
          if (UCreature *c = world->GetPlayerCreature())
          {
            cam->SetPosition(c->GetEyePosition());
            cam->SetOrientation(CameraYawFromModelYaw(c->GetYaw()),
                                c->GetPitch());
          }
        }
        return {true, "Returned to player"};
      },
      {}});

  registry.Register(CommandSpec{
      "bot",
      {},
      "/bot <spawn|list|poi|dormant|policy|tp|role|skin|faction|cmd|rep> ...",
      "Spawn, inspect, and command scenario NPC bots",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args)
      { return HandleBotCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"spawn", "list", "poi", "dormant", "policy",
                  "tp",    "role", "skin", "faction", "cmd", "rep"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "spawn")
          return AllRoleAppearancePresetIds();
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "poi")
          return {"list",        "village",     "fishing_dock",
                  "hunter_lodge","lumber_camp", "quarry_camp", "bandit_camp"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "policy")
          return {"off", "role", "autonomous"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "rep")
          return {"villagers", "traders", "bandits", "player"};
        if (args.size() == 4 && (commands_detail::Lower(args[1]) == "role" ||
                                 commands_detail::Lower(args[1]) == "skin"))
          return AllRoleAppearancePresetIds();
        if (args.size() == 4 && commands_detail::Lower(args[1]) == "faction")
          return {"player", "villagers", "traders", "bandits", "wildlife", "monsters"};
        if (args.size() == 4 && commands_detail::Lower(args[1]) == "cmd")
          return {"follow", "stay", "patrol", "guard"};
        return {};
      }});

  registry.Register(CommandSpec{
      "select_appearance",
      {},
      "/select_appearance <skin_id>",
      "Apply appearance/skin to controlled creature",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false,
                  "Usage: /select_appearance <skin_id> (alias: /select_skin)"};
        }
        auto user = world->GetCurrentUser();
        UCreature *controlled = world->GetControlledCreature();
        if (!user || !controlled)
        {
          return {false, "No controlled creature"};
        }
        std::string error;
        if (!world->TryApplySkin(controlled->GetId(), args[1], &error))
        {
          return {false, error};
        }
        user->SetSelectedSkinId(args[1]);
        user->SetSelectedAppearanceTypeId("");
        return {true, "Appearance set to " + args[1]};
      },
      {}});
}

} // namespace cutum
