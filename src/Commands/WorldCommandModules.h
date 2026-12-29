#ifndef WORLD_COMMAND_MODULES_H
#define WORLD_COMMAND_MODULES_H

#include "Commands/CommandRegistry.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace cutum
{

class UGameSession;

namespace commands_detail
{

inline std::string Lower(std::string value)
{
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch)
                 { return static_cast<char>(std::tolower(ch)); });
  return value;
}

} // namespace commands_detail

void RegisterEnvironmentCommands(UGameSession &session,
                                 UCommandRegistry &registry);
void RegisterCreatureCommands(UGameSession &session,
                              UCommandRegistry &registry);
void RegisterInventoryCommands(UGameSession &session,
                               UCommandRegistry &registry);
void RegisterWorldGenCommands(UGameSession &session,
                              UCommandRegistry &registry);

} // namespace cutum

#endif // WORLD_COMMAND_MODULES_H
