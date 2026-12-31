#include "Commands/WorldCommandModules.h"

#include "Commands/WorldGenCommandParse.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Game/Survival/PlayerMovementSafety.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include "World/Diagnostics/BlockInspectDiagnostics.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContentReload.h"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace cutum
{

namespace
{

std::string JoinArgsFrom(const std::vector<std::string> &args, size_t start)
{
  std::string out;
  for (size_t i = start; i < args.size(); ++i)
  {
    if (i > start)
    {
      out.push_back(' ');
    }
    out += args[i];
  }
  return out;
}

bool ParseBoolToken(const std::string &token, bool &out)
{
  const std::string lower = commands_detail::Lower(token);
  if (lower == "true" || lower == "on" || lower == "1")
  {
    out = true;
    return true;
  }
  if (lower == "false" || lower == "off" || lower == "0")
  {
    out = false;
    return true;
  }
  return false;
}

CommandResult HandleCreatureDiagCommand(const std::shared_ptr<UWorld> &world,
                                        const std::vector<std::string> &args)
{
  if (args.size() < 2)
  {
    return {false,
            "Usage: /creature_diag on|off|clear|path|dump|flush|verbose "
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
      return {false, "Usage: /creature_diag verbose on|off"};
    }
    bool enabled = false;
    if (!ParseBoolToken(args[2], enabled))
    {
      return {false, "Usage: /creature_diag verbose on|off"};
    }
    UCreatureMovementDiagnostics::SetVerbose(enabled);
    return {true, enabled ? "creature_diag verbose on"
                          : "creature_diag verbose off"};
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
      return {false, "Usage: /creature_diag focus <id|nearest|clear>"};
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
          "Usage: /creature_diag on|off|clear|path|dump|flush|verbose "
          "on|off|focus <id|nearest|clear>"};
}

} // namespace

void RegisterWorldGenCommands(UGameSession &session, UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register(CommandSpec{
      "help",
      {"?"},
      "/help [command]",
      "List available commands or show usage for a command",
      CommandPermission::General,
      [&session, &registry](const std::vector<std::string> &args)
      {
        const auto rights = session.GetCommandCallerRights();
        if (args.size() >= 2)
        {
          return CommandResult{true, registry.FormatHelpText(rights, args[1])};
        }
        return CommandResult{true, registry.FormatHelpText(rights)};
      },
      [&session, &registry](const std::vector<std::string> &args)
      {
        if (args.size() == 2)
        {
          return registry.GetAllowedCommandNames(
              session.GetCommandCallerRights());
        }
        return std::vector<std::string>{};
      }});

  registry.Register(CommandSpec{
      "pos",
      {"coords", "where"},
      "/pos",
      "Show current coordinates, chunk, biome and game mode",
      CommandPermission::General,
      [&session](const std::vector<std::string> &) -> CommandResult
      {
        const auto active = session.GetWorld();
        if (!active)
        {
          return {false, "No active world"};
        }
        glm::vec3 pos(0.f);
        if (const UCreature *controlled = active->GetControlledCreature())
        {
          pos = controlled->GetBodyOrigin();
        }
        else if (auto cam = active->GetCurrentUserCamera())
        {
          pos = cam->GetPosition();
        }
        const int cx = static_cast<int>(std::floor(pos.x / 16.0f));
        const int cz = static_cast<int>(std::floor(pos.z / 16.0f));
        const std::string biome = active->DominantBiomeIdAt(pos);
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << "Pos: (" << pos.x << ", "
            << pos.y << ", " << pos.z << ") Chunk: (" << cx << ", " << cz
            << ") Biome: " << (biome.empty() ? "unknown" : biome)
            << " Mode: " << WorldGameModeToString(active->GetGameMode()) << " ("
            << WorldDifficultyToString(active->GetDifficulty()) << ")";
        return {true, oss.str()};
      },
      {}});

  registry.Register(CommandSpec{
      "seed",
      {},
      "/seed",
      "Show the current world seed",
      CommandPermission::General,
      [&session](const std::vector<std::string> &) -> CommandResult
      {
        const auto active = session.GetWorld();
        if (!active)
        {
          return {false, "No active world"};
        }
        return {true, "Seed: " + std::to_string(active->GetWorldSeed())};
      },
      {}});

  registry.Register(CommandSpec{
      "say",
      {},
      "/say <message>",
      "Send a chat message",
      CommandPermission::General,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: /say <message>"};
        }
        std::string speaker = "Player";
        if (const auto active = session.GetWorld();
            active && !active->GetCurrentUserName().empty())
        {
          speaker = active->GetCurrentUserName();
        }
        session.AddChatLine("<" + speaker + "> " + JoinArgsFrom(args, 1),
                            ChatLineKind::PlayerChat);
        return {true, {}};
      },
      {}});

  registry.Register(CommandSpec{
      "me",
      {},
      "/me <action>",
      "Send an action message to chat",
      CommandPermission::General,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: /me <action>"};
        }
        std::string speaker = "Player";
        if (const auto active = session.GetWorld();
            active && !active->GetCurrentUserName().empty())
        {
          speaker = active->GetCurrentUserName();
        }
        session.AddChatLine("* " + speaker + " " + JoinArgsFrom(args, 1),
                            ChatLineKind::PlayerChat);
        return {true, {}};
      },
      {}});

  registry.Register(CommandSpec{
      "clearlog",
      {"cls"},
      "/clearlog",
      "Clear the local chat/console log",
      CommandPermission::General,
      [&session](const std::vector<std::string> &) -> CommandResult
      {
        session.ClearChatLog();
        return {true, {}};
      },
      {}});

  registry.Register(CommandSpec{
      "gamerule",
      {},
      "/gamerule [keepInventory|fallDamage|sneakEdgeProtection|doDaylightCycle|"
      "doWeatherCycle] [true|false]",
      "Query or update world gameplay rules",
      CommandPermission::General,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        const auto active = session.GetWorld();
        if (!active)
        {
          return {false, "No active world"};
        }
        if (args.size() < 2)
        {
          std::ostringstream oss;
          oss << "keepInventory=" << (active->GetKeepInventory() ? "true" : "false")
              << " fallDamage="
              << (PlayerMovementSafety::Settings().FallDamage ? "true" : "false")
              << " sneakEdgeProtection="
              << (PlayerMovementSafety::Settings().SneakEdgeProtection ? "true"
                                                                       : "false")
              << " doDaylightCycle="
              << (!active->GetEnvironmentState().TimeFrozen ? "true" : "false")
              << " doWeatherCycle="
              << (active->IsWeatherAutoEnabled() ? "true" : "false");
          return {true, oss.str()};
        }
        const std::string rule = commands_detail::Lower(args[1]);
        const bool isMutate = args.size() >= 3;
        if (isMutate &&
            !session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
        {
          return {false,
                  "Changing gamerules requires Creative mode or enabled cheats"};
        }
        bool val = false;
        if (isMutate && !ParseBoolToken(args[2], val))
        {
          return {false, "Expected true or false"};
        }
        if (rule == "keepinventory")
        {
          if (!isMutate)
          {
            return {true, std::string("keepInventory = ") +
                              (active->GetKeepInventory() ? "true" : "false")};
          }
          active->SetKeepInventory(val);
          active->PersistWorldMetadata();
          return {true, std::string("keepInventory = ") +
                            (val ? "true" : "false")};
        }
        if (rule == "falldamage")
        {
          if (!isMutate)
          {
            return {true, std::string("fallDamage = ") +
                              (PlayerMovementSafety::Settings().FallDamage
                                   ? "true"
                                   : "false")};
          }
          PlayerMovementSafety::Settings().FallDamage = val;
          return {true,
                  std::string("fallDamage = ") + (val ? "true" : "false")};
        }
        if (rule == "sneakedgeprotection")
        {
          if (!isMutate)
          {
            return {true,
                    std::string("sneakEdgeProtection = ") +
                        (PlayerMovementSafety::Settings().SneakEdgeProtection
                             ? "true"
                             : "false")};
          }
          PlayerMovementSafety::Settings().SneakEdgeProtection = val;
          return {true, std::string("sneakEdgeProtection = ") +
                            (val ? "true" : "false")};
        }
        if (rule == "dodaylightcycle")
        {
          if (!isMutate)
          {
            return {true, std::string("doDaylightCycle = ") +
                              (!active->GetEnvironmentState().TimeFrozen
                                   ? "true"
                                   : "false")};
          }
          active->SetTimeFrozen(!val);
          return {true,
                  std::string("doDaylightCycle = ") + (val ? "true" : "false")};
        }
        if (rule == "doweathercycle")
        {
          if (!isMutate)
          {
            return {true, std::string("doWeatherCycle = ") +
                              (active->IsWeatherAutoEnabled() ? "true"
                                                              : "false")};
          }
          active->SetWeatherAutoEnabled(val);
          return {true,
                  std::string("doWeatherCycle = ") + (val ? "true" : "false")};
        }
        return {false, "Unknown gamerule: " + args[1]};
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
        {
          return {"keepInventory", "fallDamage", "sneakEdgeProtection",
                  "doDaylightCycle", "doWeatherCycle"};
        }
        if (args.size() == 3)
        {
          return {"true", "false"};
        }
        return {};
      }});

  registry.Register(CommandSpec{
      "worldgen",
      {},
      "/worldgen <reload|debug [on|off]>",
      "Reload worldgen packs or toggle debug overlay",
      CommandPermission::Debug,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        const WorldGenCommandAction action = ParseWorldGenCommand(args);
        if (action.Kind == WorldGenCommandKind::Usage)
        {
          return {false, "Usage: /worldgen reload | /worldgen debug [on|off]"};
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
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"reload", "debug"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "debug")
          return {"on", "off"};
        return {};
      }});

  registry.Register(CommandSpec{
      "block",
      {},
      "/block inspect [clear|path]",
      "Inspect crosshair block diagnostics",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2 || commands_detail::Lower(args[1]) != "inspect")
        {
          return {false, "Usage: /block inspect | /block inspect "
                         "clear | /block inspect path"};
        }
        const std::string sub =
            args.size() >= 3 ? commands_detail::Lower(args[2]) : std::string{};
        if (sub == "clear")
        {
          UBlockInspectDiagnostics::ClearLog();
          return {true, "block_inspect.jsonl cleared"};
        }
        if (sub == "path")
        {
          return {true, UBlockInspectDiagnostics::DefaultLogPath().string()};
        }
        if (!world)
        {
          return {false, "No world"};
        }
        const int sample =
            UBlockInspectDiagnostics::CaptureFromCrosshair(*world);
        if (sample < 0)
        {
          return {false, "No block under crosshair"};
        }
        return {true, "Block inspect logged (#" + std::to_string(sample) +
                          ") -> " +
                          UBlockInspectDiagnostics::DefaultLogPath().string()};
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"inspect"};
        if (args.size() == 3)
          return {"clear", "path"};
        return {};
      }});

  registry.Register(CommandSpec{
      "creature_diag",
      {},
      "/creature_diag <on|off|clear|path|dump|flush|verbose|focus>",
      "Creature movement diagnostics",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args)
      { return HandleCreatureDiagCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"on", "off", "clear", "path", "dump", "flush", "verbose",
                  "focus"};
        return {};
      }});
}

} // namespace cutum
