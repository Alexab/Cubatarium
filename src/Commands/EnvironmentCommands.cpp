#include "Commands/WorldCommandModules.h"

#include "Game/GameSession.h"
#include "World/Core/World.h"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace cutum
{

namespace
{

bool ParseTimePreset(const std::string &token, float &outNormalized)
{
  const std::string lower = commands_detail::Lower(token);
  if (lower == "sunrise")
  {
    outNormalized = 0.0f;
    return true;
  }
  if (lower == "day" || lower == "morning")
  {
    outNormalized = 0.08f;
    return true;
  }
  if (lower == "noon" || lower == "midday")
  {
    outNormalized = 0.25f;
    return true;
  }
  if (lower == "sunset" || lower == "dusk")
  {
    outNormalized = 0.48f;
    return true;
  }
  if (lower == "night")
  {
    outNormalized = 0.58f;
    return true;
  }
  if (lower == "midnight")
  {
    outNormalized = 0.75f;
    return true;
  }
  return false;
}

std::string FormatWorldClock(const WorldEnvironmentState &env)
{
  // 0.0 = 06:00 sunrise, 0.25 = 12:00 noon, 0.5 = 18:00 sunset, 0.75 = 00:00 midnight.
  const float wrapped = env.TimeOfDayNormalized - std::floor(env.TimeOfDayNormalized);
  const float hoursTotal = std::fmod(wrapped * 24.0f + 6.0f, 24.0f);
  const int hh = static_cast<int>(hoursTotal);
  const int mm = static_cast<int>((hoursTotal - static_cast<float>(hh)) * 60.0f);
  std::ostringstream out;
  out << "Day " << (env.DayCount + 1) << ", " << std::setfill('0')
      << std::setw(2) << hh << ":" << std::setw(2) << mm << " (time="
      << std::fixed << std::setprecision(3) << wrapped
      << ", daylength=" << std::setprecision(1) << env.DayLengthMinutes << "m"
      << (env.TimeFrozen ? ", frozen" : "") << ")";
  return out.str();
}

CommandResult HandleTimeCommand(UGameSession &session,
                                const std::shared_ptr<UWorld> &world,
                                const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() == 1 ||
      (args.size() >= 2 && commands_detail::Lower(args[1]) == "query"))
  {
    return {true, FormatWorldClock(world->GetEnvironmentState())};
  }
  if (!session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
  {
    return {false,
            "Changing time requires Creative mode or enabled cheats"};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "set")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /time set <day|morning|noon|sunset|night|"
                     "midnight|0..1>"};
    }
    float target = 0.0f;
    if (!ParseTimePreset(args[2], target))
    {
      try
      {
        target = std::stof(args[2]);
      }
      catch (...)
      {
        return {false, "Invalid time value (expected preset or 0..1)"};
      }
    }
    world->SetTimeOfDayNormalized(target);
    return {true, "Time set: " + FormatWorldClock(world->GetEnvironmentState())};
  }
  if (cmd == "add")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /time add <delta>"};
    }
    try
    {
      world->AddTimeOfDayNormalized(std::stof(args[2]));
      return {true,
              "Time advanced: " + FormatWorldClock(world->GetEnvironmentState())};
    }
    catch (...)
    {
      return {false, "Invalid delta value"};
    }
  }
  if (cmd == "freeze")
  {
    bool freeze = !world->GetEnvironmentState().TimeFrozen;
    if (args.size() >= 3)
    {
      const std::string token = commands_detail::Lower(args[2]);
      freeze = token == "on" || token == "1" || token == "true";
    }
    world->SetTimeFrozen(freeze);
    return {true, freeze ? "Time frozen" : "Time resumed"};
  }
  if (cmd == "daylength")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /time daylength <minutes>"};
    }
    try
    {
      world->SetDayLengthMinutes(std::stof(args[2]));
      return {true, "Day length updated"};
    }
    catch (...)
    {
      return {false, "Invalid day length"};
    }
  }
  return {false, "Usage: /time [query | set <preset|0..1> | add <delta> | "
                 "freeze [on|off] | daylength <minutes>]"};
}

CommandResult HandleWeatherCommand(UGameSession &session,
                                   const std::shared_ptr<UWorld> &world,
                                   const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() == 1 ||
      (args.size() >= 2 && commands_detail::Lower(args[1]) == "query"))
  {
    return {true, "weather=" + world->GetWeatherName() + " (" +
                      world->GetWeatherAutoStatusText() + ")"};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "set")
  {
    if (!session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
    {
      return {false,
              "Changing weather requires Creative mode or enabled cheats"};
    }
    if (args.size() < 3)
    {
      return {false, "Usage: /weather set <clear|cloudy|rain|storm|snow> "
                     "[transition_sec]"};
    }
    float transitionSec = 15.0f;
    if (args.size() >= 4)
    {
      try
      {
        transitionSec = std::stof(args[3]);
      }
      catch (...)
      {
        return {false, "Invalid transition seconds"};
      }
    }
    UWorld::WeatherType weather = UWorld::WeatherType::Clear;
    if (!UWorld::WeatherTypeFromString(args[2], weather))
    {
      return {false, "Unknown weather. Expected clear|cloudy|rain|storm|snow"};
    }
    world->SetWeather(weather, transitionSec);
    return {true, "Weather transition started: " + args[2]};
  }
  if (cmd == "auto")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /weather auto <on|off|status>"};
    }
    const std::string sub = commands_detail::Lower(args[2]);
    if (sub == "status")
    {
      return {true, world->GetWeatherAutoStatusText()};
    }
    if (!session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
    {
      return {false,
              "Changing weather cycle requires Creative mode or enabled cheats"};
    }
    if (sub == "on")
    {
      world->SetWeatherAutoEnabled(true);
      return {true, "Weather auto enabled"};
    }
    if (sub == "off")
    {
      world->SetWeatherAutoEnabled(false);
      return {true, "Weather auto disabled"};
    }
    return {false, "Usage: /weather auto <on|off|status>"};
  }
  if (cmd == "overlay" || cmd == "particles" || cmd == "debug")
  {
    if (!session.CanExecuteCommand(CommandPermission::Debug))
    {
      return {false,
              "Weather debug options require Creative or Debug Tools"};
    }
  }
  if (cmd == "overlay" || cmd == "particles")
  {
    bool enabled = true;
    if (args.size() >= 3)
    {
      const std::string token = commands_detail::Lower(args[2]);
      enabled = token == "on" || token == "1" || token == "true";
    }
    if (cmd == "overlay")
    {
      world->SetWeatherOverlayEnabled(enabled);
      return {true, enabled ? "Weather overlay enabled"
                            : "Weather overlay disabled"};
    }
    world->SetWeatherParticlesEnabled(enabled);
    return {true, enabled ? "Weather particles enabled"
                          : "Weather particles disabled"};
  }
  if (cmd == "debug")
  {
    if (args.size() < 3)
    {
      return {false,
              "Usage: /weather debug <0|1|2|3> (off|solid|depth|particles)"};
    }
    try
    {
      const int mode = std::stoi(args[2]);
      if (mode < 0 || mode > 3)
      {
        return {false, "Weather debug mode must be 0-3"};
      }
      world->SetWeatherDebugMode(static_cast<uint8_t>(mode));
      return {true, "Weather debug mode set"};
    }
    catch (...)
    {
      return {false, "Invalid weather debug mode"};
    }
  }
  return {false, "Usage: /weather [query | set <type> "
                 "[transition_sec] | auto <on|off|status> | "
                 "overlay [on|off] | "
                 "particles [on|off] | debug <0-3>]"};
}

CommandResult HandleSkyCommand(const std::shared_ptr<UWorld> &world,
                               const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() < 2)
  {
    return {false, "Usage: /sky <stars <0..1>|clouds <0..1>|reset_celestials>"};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "stars")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /sky stars <0..1>"};
    }
    try
    {
      world->SetStarVisibility(std::stof(args[2]));
      return {true, "Sky stars visibility updated"};
    }
    catch (...)
    {
      return {false, "Invalid stars value"};
    }
  }
  if (cmd == "clouds")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /sky clouds <0..1>"};
    }
    try
    {
      world->SetCloudCoverage(std::stof(args[2]));
      return {true, "Sky cloud coverage updated"};
    }
    catch (...)
    {
      return {false, "Invalid clouds value"};
    }
  }
  if (cmd == "reset_celestials")
  {
    world->ResetCelestialBodies();
    return {true, "Sky celestial bodies reset"};
  }
  return {false, "Usage: /sky <stars <0..1>|clouds <0..1>|reset_celestials>"};
}

CommandResult HandleLightCommand(const std::shared_ptr<UWorld> &world,
                                 const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() < 2)
  {
    return {false, "Usage: /light <recalc|debug>"};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "recalc")
  {
    world->RebuildAllLightingDirtyMeshes();
    return {true, "Scheduled full light mesh refresh"};
  }
  if (cmd == "debug")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: /light debug <off|on|sky|block|combined>"};
    }
    const std::string token = commands_detail::Lower(args[2]);
    if (token == "off" || token == "0" || token == "false")
    {
      world->SetLightingDebugMode(0);
      world->RebuildAllLightingDirtyMeshes();
      return {true, "Light debug disabled"};
    }
    uint8_t mode = 1;
    std::string label = "combined";
    if (token == "sky")
    {
      mode = 2;
      label = "sky";
    }
    else if (token == "block")
    {
      mode = 3;
      label = "block";
    }
    else if (token != "combined" && token != "on" && token != "1" &&
             token != "true")
    {
      return {false, "Usage: /light debug <off|on|sky|block|combined>"};
    }
    world->SetLightingDebugMode(mode);
    world->RebuildAllLightingDirtyMeshes();
    return {true, "Light debug: " + label};
  }
  return {false, "Usage: /light <recalc|debug <off|on|sky|block|combined>>"};
}

} // namespace

void RegisterEnvironmentCommands(UGameSession &session,
                                 UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();
  registry.Register(CommandSpec{
      "time",
      {},
      "/time [query|set <day|noon|sunset|night|midnight|0..1>|add <delta>|"
      "freeze [on|off]|daylength <min>]",
      "Query or control world time of day",
      CommandPermission::General,
      [&session, world](const std::vector<std::string> &args)
      { return HandleTimeCommand(session, world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"query", "set", "add", "freeze", "daylength"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "set")
          return {"sunrise", "day", "morning", "noon", "sunset", "night",
                  "midnight"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "freeze")
          return {"on", "off"};
        return {};
      }});

  registry.Register(CommandSpec{
      "weather",
      {},
      "/weather [query|set <clear|cloudy|rain|storm|snow> [sec]|auto "
      "<on|off|status>]",
      "Query or control world weather",
      CommandPermission::General,
      [&session, world](const std::vector<std::string> &args)
      { return HandleWeatherCommand(session, world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"query", "set", "auto", "overlay", "particles", "debug"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "set")
          return {"clear", "cloudy", "rain", "storm", "snow"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "auto")
          return {"on", "off", "status"};
        return {};
      }});

  registry.Register(CommandSpec{
      "sky",
      {},
      "/sky <stars <0..1>|clouds <0..1>|reset_celestials>",
      "Debug overrides for sky visuals",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args)
      { return HandleSkyCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"stars", "clouds", "reset_celestials"};
        return {};
      }});

  registry.Register(CommandSpec{
      "light",
      {},
      "/light <recalc|debug <off|on|sky|block|combined>>",
      "Rebuild lighting or toggle light debug view",
      CommandPermission::Debug,
      [world](const std::vector<std::string> &args)
      { return HandleLightCommand(world, args); },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"recalc", "debug"};
        if (args.size() == 3 && commands_detail::Lower(args[1]) == "debug")
          return {"off", "on", "sky", "block", "combined"};
        return {};
      }});
}

} // namespace cutum
