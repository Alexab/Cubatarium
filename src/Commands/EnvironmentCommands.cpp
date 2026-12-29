#include "Commands/WorldCommandModules.h"

#include "Game/GameSession.h"
#include "World/Core/World.h"

#include <sstream>

namespace cutum
{

namespace
{

CommandResult HandleTimeCommand(const std::shared_ptr<UWorld> &world,
                                const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() == 1)
  {
    const float t = world->GetEnvironmentState().TimeOfDayNormalized;
    std::ostringstream out;
    out << "time=" << t;
    return {true, out.str()};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "set")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: time set <0..1>"};
    }
    try
    {
      world->SetTimeOfDayNormalized(std::stof(args[2]));
      return {true, "Time updated"};
    }
    catch (...)
    {
      return {false, "Invalid time value"};
    }
  }
  if (cmd == "add")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: time add <delta>"};
    }
    try
    {
      world->AddTimeOfDayNormalized(std::stof(args[2]));
      return {true, "Time advanced"};
    }
    catch (...)
    {
      return {false, "Invalid delta value"};
    }
  }
  if (cmd == "freeze")
  {
    bool freeze = true;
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
      return {false, "Usage: time daylength <minutes>"};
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
  return {false, "Usage: time [set <0..1> | add <delta> | "
                 "freeze [on|off] | daylength <minutes>]"};
}

CommandResult HandleWeatherCommand(const std::shared_ptr<UWorld> &world,
                                   const std::vector<std::string> &args)
{
  if (!world)
  {
    return {false, "No active world"};
  }
  if (args.size() == 1)
  {
    return {true, "weather=" + world->GetWeatherName()};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "set")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: weather set <clear|cloudy|rain|storm|snow> "
                     "[transition_sec]"};
    }
    float transitionSec = 45.0f;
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
    return {true, "Weather transition started"};
  }
  if (cmd == "auto")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: weather auto <on|off|status>"};
    }
    const std::string sub = commands_detail::Lower(args[2]);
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
    if (sub == "status")
    {
      return {true, world->GetWeatherAutoStatusText()};
    }
    return {false, "Usage: weather auto <on|off|status>"};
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
              "Usage: weather debug <0|1|2|3> (off|solid|depth|particles)"};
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
  return {false, "Usage: weather [set <type> "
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
    return {false, "Usage: sky <stars <0..1>|clouds <0..1>|reset_celestials>"};
  }
  const std::string cmd = commands_detail::Lower(args[1]);
  if (cmd == "stars")
  {
    if (args.size() < 3)
    {
      return {false, "Usage: sky stars <0..1>"};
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
      return {false, "Usage: sky clouds <0..1>"};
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
  return {false, "Usage: sky <stars <0..1>|clouds <0..1>|reset_celestials>"};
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
    return {false, "Usage: light <recalc|debug>"};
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
      return {false, "Usage: light debug <off|on|sky|block|combined>"};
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
      return {false, "Usage: light debug <off|on|sky|block|combined>"};
    }
    world->SetLightingDebugMode(mode);
    world->RebuildAllLightingDirtyMeshes();
    return {true, "Light debug: " + label};
  }
  return {false, "Usage: light <recalc|debug <off|on|sky|block|combined>>"};
}

} // namespace

void RegisterEnvironmentCommands(UGameSession &session,
                                 UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();
  registry.Register("time",
                    [world](const std::vector<std::string> &args)
                    { return HandleTimeCommand(world, args); });
  registry.Register("weather",
                    [world](const std::vector<std::string> &args)
                    { return HandleWeatherCommand(world, args); });
  registry.Register("sky",
                    [world](const std::vector<std::string> &args)
                    { return HandleSkyCommand(world, args); });
  registry.Register("light",
                    [world](const std::vector<std::string> &args)
                    { return HandleLightCommand(world, args); });
}

} // namespace cutum
