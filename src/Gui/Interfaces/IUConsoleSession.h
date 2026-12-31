#ifndef IU_CONSOLE_SESSION_H
#define IU_CONSOLE_SESSION_H

#include "Console/ConsoleCommandHistory.h"
#include "Gui/Interfaces/IUGameCommandContext.h"
#include <cstdint>
#include <string>
#include <vector>

namespace cutum
{

enum class ChatLineKind : uint8_t
{
  System = 0,
  PlayerChat = 1,
  CommandEcho = 2,
  CommandSuccess = 3,
  CommandError = 4,
};

struct ChatEntryMeta
{
  ChatLineKind Kind{ChatLineKind::System};
  double TimestampSec{0.0};
};

class IUConsoleSession : public IUGameCommandContext
{
public:
  ~IUConsoleSession() override = default;
  virtual const std::vector<std::string> &GetChatLog() const = 0;
  virtual UConsoleCommandHistory &GetCommandHistory() = 0;
  virtual const UConsoleCommandHistory &GetCommandHistory() const = 0;
  virtual CommandResult ExecuteCommandLine(const std::string &line) = 0;

  virtual void SubmitChatOrCommand(const std::string &rawLine)
  {
    size_t start = 0;
    while (start < rawLine.size() &&
           (rawLine[start] == ' ' || rawLine[start] == '\t' ||
            rawLine[start] == '\r' || rawLine[start] == '\n'))
    {
      ++start;
    }
    size_t end = rawLine.size();
    while (end > start &&
           (rawLine[end - 1] == ' ' || rawLine[end - 1] == '\t' ||
            rawLine[end - 1] == '\r' || rawLine[end - 1] == '\n'))
    {
      --end;
    }
    if (start >= end)
    {
      return;
    }
    const std::string trimmed = rawLine.substr(start, end - start);
    GetCommandHistory().Append(trimmed);
    if (trimmed.front() == '/')
    {
      AddChatLine(trimmed);
      const auto result = ExecuteCommandLine(trimmed);
      if (!result.text.empty())
      {
        AddChatLine(result.text);
      }
    }
    else
    {
      AddChatLine("<Player> " + trimmed);
    }
  }

  virtual std::vector<std::string>
  CompleteCommand(const std::string & /*line*/) const
  {
    return {};
  }

  virtual const ChatEntryMeta *GetChatMeta() const { return nullptr; }
  virtual size_t GetChatMetaCount() const { return 0; }
};

} // namespace cutum

#endif // IU_CONSOLE_SESSION_H
