#include "Commands/WorldCommandModules.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Environment/CreatureSpawnPlacement.h"
#include "Creatures/Player/User.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Game/GameSession.h"
#include "Game/ModePolicy.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"

#include <algorithm>

namespace cutum
{

namespace
{

CommandResult HandleTpCommand(const std::shared_ptr<UWorld> &world,
                              const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No world"};
  }
  if (args.size() < 4)
  {
    return {false, "Usage: tp <x> <y> <z>"};
  }
  auto user = world->GetCurrentUser();
  auto camera = world->GetCurrentUserCamera();
  UCreature *controlled = world->GetControlledCreature();
  if (!user || !camera)
  {
    return {false, "No user/camera"};
  }
  try
  {
    const glm::vec3 eye{std::stof(args[1]), std::stof(args[2]),
                        std::stof(args[3])};
    user->SetPosition(eye);
    camera->SetPosition(eye);
    if (controlled)
    {
      controlled->SetBodyOrigin(glm::vec3(
          eye.x, FeetYFromEye(eye, controlled->GetEyeOffset().y), eye.z));
    }
    return {true, "Teleported"};
  }
  catch (...)
  {
    return {false, "Invalid coordinates"};
  }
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
  if (!ModePolicy::AllowsFlight(world->GetGameMode(), habitat))
  {
    return {false, "Creative fly disabled in Survival mode"};
  }
  auto camera = world->GetCurrentUserCamera();
  if (!camera)
  {
    return {false, "No camera"};
  }
  bool enable = true;
  if (args.size() >= 2)
  {
    enable = args[1] == "on" || args[1] == "1" || args[1] == "true";
  }
  camera->SetFreeMove(enable);
  if (UCreature *c = world->GetControlledCreature())
  {
    c->GetLocomotion().SetMode(enable ? CreatureMovementMode::Flying
                                      : CreatureMovementMode::Walking);
  }
  return {true, enable ? "Flight on" : "Flight off"};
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
    return {false, "Usage: spawn <species> [skin]"};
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
      species, bodyOrigin, skin, CreatureSpawnSource::DebugCommand);
  if (id == 0)
  {
    return {false, "Spawn failed"};
  }
  return {true, "Spawned " + species + " Id=" + std::to_string(id)};
}

} // namespace

void RegisterCreatureCommands(UGameSession &session, UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register("tp",
                    [world](const std::vector<std::string> &args)
                    { return HandleTpCommand(world, args); });
  registry.Register("fly",
                    [world](const std::vector<std::string> &args)
                    { return HandleFlyCommand(world, args); });
  registry.Register("spawn",
                    [world](const std::vector<std::string> &args)
                    { return HandleSpawnCommand(world, args); });

  registry.Register(
      "select_skin",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false, "Usage: select_skin <skin_id>"};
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
      });

  registry.Register(
      "apply_skin",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false, "Usage: apply_skin <skin_id>"};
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
      });

  registry.Register(
      "possess",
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
      });

  registry.Register(
      "depossess",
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
      });

  registry.Register(
      "select_appearance",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        if (args.size() < 2)
        {
          return {false,
                  "Usage: select_appearance <skin_id> (alias: select_skin)"};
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
        user->SetSelectedAppearanceTypeId(args[1]);
        return {true, "Appearance set to " + args[1]};
      });
}

} // namespace cutum
