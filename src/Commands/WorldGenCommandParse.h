#ifndef WORLDGEN_COMMAND_PARSE_H
#define WORLDGEN_COMMAND_PARSE_H

#include <string>
#include <vector>

namespace cutum
{

enum class WorldGenCommandKind
{
  Usage,
  Reload,
  Debug,
  Unknown
};

struct WorldGenCommandAction
{
  WorldGenCommandKind Kind{WorldGenCommandKind::Usage};
  bool EnableDebug{true};
};

inline WorldGenCommandAction
ParseWorldGenCommand(const std::vector<std::string> &args)
{
  // args[0] is the command token ("worldgen"); subcommand lives at args[1].
  if (args.size() < 2)
  {
    return {WorldGenCommandKind::Usage, true};
  }
  if (args[1] == "reload")
  {
    return {WorldGenCommandKind::Reload, true};
  }
  if (args[1] == "debug")
  {
    bool enable = true;
    if (args.size() >= 3)
    {
      enable = args[2] == "on" || args[2] == "1" || args[2] == "true";
    }
    return {WorldGenCommandKind::Debug, enable};
  }
  return {WorldGenCommandKind::Unknown, true};
}

} // namespace cutum

#endif
