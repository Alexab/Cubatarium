#include "Commands/WorldCommandModules.h"

#include "Commands/WorldGenCommandParse.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "World/Core/World.h"
#include "World/Diagnostics/BlockInspectDiagnostics.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContentReload.h"

namespace cutum
{

namespace
{

CommandResult HandleCreatureDiagCommand(const std::shared_ptr<UWorld> &world,
                                        const std::vector<std::string> &args)
{
  if (args.size() < 2)
  {
    return {false,
            "Usage: creature_diag on|off|clear|path|dump|flush|verbose "
            "on|off|focus <id|nearest|clear>"};
  }
  const std::string sub = commands_detail::Lower(args[1]);
  if (sub == "on")
  {
    UCreatureMovementDiagnostics::SetEnabled(true);
    return {true, "creature_movement_diag on"};
  }
  if (sub == "off")
  {
    UCreatureMovementDiagnostics::SetEnabled(false);
    return {true, "creature_movement_diag off"};
  }
  if (sub == "verbose")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: creature_diag verbose on|off"};
    }
    const std::string mode = commands_detail::Lower(args[2]);
    if (mode == "on" || mode == "1" || mode == "true")
    {
      UCreatureMovementDiagnostics::SetVerbose(true);
      return {true, "creature_diag verbose on"};
    }
    if (mode == "off" || mode == "0" || mode == "false")
    {
      UCreatureMovementDiagnostics::SetVerbose(false);
      return {true, "creature_diag verbose off"};
    }
    return {false, "Usage: creature_diag verbose on|off"};
  }
  if (sub == "clear")
  {
    UCreatureMovementDiagnostics::ClearLog();
    return {true, "creature_movement_diag.jsonl cleared"};
  }
  if (sub == "flush")
  {
    UCreatureMovementDiagnostics::Flush();
    return {true, "creature_movement_diag flushed"};
  }
  if (sub == "path")
  {
    return {true, UCreatureMovementDiagnostics::DefaultLogPath().string()};
  }
  if (sub == "dump")
  {
    if (!UCreatureMovementDiagnostics::DumpRing())
    {
      return {false, "dump failed"};
    }
    return {true,
            "dumped ring (" +
                std::to_string(UCreatureMovementDiagnostics::GetRingSize()) +
                " samples)"};
  }
  if (sub == "focus")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: creature_diag focus <id|nearest|clear>"};
    }
    const std::string target = commands_detail::Lower(args[2]);
    if (target == "clear" || target == "0" || target == "all")
    {
      UCreatureMovementDiagnostics::SetFocusId(0);
      return {true, "creature_diag focus cleared (all)"};
    }
    if (target == "nearest")
    {
      if (!world)
      {
        return {false, "No world"};
      }
      const UCreature *controlled = world->GetControlledCreature();
      if (!controlled)
      {
        return {false, "No controlled creature"};
      }
      const glm::vec3 origin = controlled->GetBodyOrigin();
      CreatureId bestId = 0;
      float bestDistSq = 1.0e30f;
      world->ForEachCreature(
          [&](const UCreature &creature)
          {
            if (creature.GetId() == controlled->GetId() ||
                creature.IsPlayerCharacter())
            {
              return;
            }
            const glm::vec3 d = creature.GetBodyOrigin() - origin;
            const float distSq = glm::dot(d, d);
            if (distSq < bestDistSq)
            {
              bestDistSq = distSq;
              bestId = creature.GetId();
            }
          });
      if (bestId == 0)
      {
        return {false, "No nearby creatures"};
      }
      UCreatureMovementDiagnostics::SetFocusId(bestId);
      return {true, "creature_diag focus=" + std::to_string(bestId)};
    }
    try
    {
      const uint64_t id = static_cast<uint64_t>(std::stoull(args[2]));
      UCreatureMovementDiagnostics::SetFocusId(id);
      return {true, "creature_diag focus=" + std::to_string(id)};
    }
    catch (...)
    {
      return {false, "Invalid creature id"};
    }
  }
  return {false,
          "Usage: creature_diag on|off|clear|path|dump|flush|verbose "
          "on|off|focus <id|nearest|clear>"};
}

} // namespace

void RegisterWorldGenCommands(UGameSession &session, UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register("help", [&registry](const std::vector<std::string> &)
                    { return CommandResult{true, registry.FormatHelpText()}; });

  registry.Register(
      "worldgen",
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        const WorldGenCommandAction action = ParseWorldGenCommand(args);
        if (action.Kind == WorldGenCommandKind::Usage)
        {
          return {false, "Usage: worldgen reload | worldgen debug [on|off]"};
        }
        if (action.Kind == WorldGenCommandKind::Reload)
        {
          if (!ReloadWorldGenContent())
          {
            return {false, "Worldgen reload failed"};
          }
          return {true, "Worldgen content reloaded (affects new chunks)"};
        }
        if (action.Kind == WorldGenCommandKind::Debug)
        {
          const std::shared_ptr<UWorld> active = session.GetWorld();
          if (!active)
          {
            return {false, "No active world"};
          }
          ProceduralSettings settings = active->GetProceduralSettings();
          settings.DebugWorldGenOverlay = action.EnableDebug;
          active->SetProceduralSettings(settings);
          return {true, std::string("Worldgen debug overlay ") +
                            (action.EnableDebug ? "enabled" : "disabled")};
        }
        return {false, "Unknown worldgen subcommand"};
      });

  registry.Register(
      "block",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2 || args[1] != "inspect")
        {
          return {false, "Usage: block inspect | block inspect "
                         "clear | block inspect path"};
        }
        if (args.size() >= 3 && args[2] == "clear")
        {
          UBlockInspectDiagnostics::ClearLog();
          return {true, "block_inspect.jsonl cleared"};
        }
        if (args.size() >= 3 && args[2] == "path")
        {
          return {true, UBlockInspectDiagnostics::DefaultLogPath().string()};
        }
        if (!world)
        {
          return {false, "No world"};
        }
        const int sample =
            UBlockInspectDiagnostics::CaptureFromCrosshair(*world, nullptr);
        if (sample < 0)
        {
          return {false, "No block under crosshair"};
        }
        return {true, "Block inspect logged (#" + std::to_string(sample) +
                          ") -> " +
                          UBlockInspectDiagnostics::DefaultLogPath().string()};
      });

  registry.Register("creature_diag",
                    [world](const std::vector<std::string> &args)
                    { return HandleCreatureDiagCommand(world, args); });
}

} // namespace cutum
