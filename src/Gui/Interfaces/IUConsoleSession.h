#ifndef IU_CONSOLE_SESSION_H
#define IU_CONSOLE_SESSION_H

#include "Console/ConsoleCommandHistory.h"
#include "Gui/Interfaces/IUGameCommandContext.h"
#include <string>
#include <vector>

namespace cutum
{

class IUConsoleSession : public IUGameCommandContext
{
public:
  ~IUConsoleSession() override = default;
  virtual const std::vector<std::string> &GetChatLog() const = 0;
  virtual UConsoleCommandHistory &GetCommandHistory() = 0;
  virtual const UConsoleCommandHistory &GetCommandHistory() const = 0;
  virtual CommandResult ExecuteCommandLine(const std::string &line) = 0;
};

} // namespace cutum

#endif // IU_CONSOLE_SESSION_H
