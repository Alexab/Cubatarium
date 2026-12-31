#include "Game/CommandSessionService.h"

#include <algorithm>
#include <chrono>

namespace cutum
{

double UCommandSessionService::SteadyNowSeconds() noexcept
{
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

CommandResult
UCommandSessionService::Execute(const std::vector<std::string> &args) const
{
  return Execute(args, CommandCallerRights{});
}

CommandResult
UCommandSessionService::Execute(const std::vector<std::string> &args,
                                const CommandCallerRights &rights) const
{
  if (args.empty())
  {
    return {false, "Empty"};
  }
  std::string line;
  for (size_t i = 0; i < args.size(); ++i)
  {
    if (i > 0)
    {
      line += ' ';
    }
    const bool needsQuotes = args[i].find(' ') != std::string::npos ||
                             args[i].find('\t') != std::string::npos;
    if (needsQuotes)
    {
      line.push_back('"');
      line += args[i];
      line.push_back('"');
    }
    else
    {
      line += args[i];
    }
  }
  return Registry.ExecuteLine(line, rights);
}

void UCommandSessionService::AddChatLine(const std::string &line,
                                         ChatLineKind kind)
{
  const double now = SteadyNowSeconds();
  if (ChatLog.size() >= kMaxChatLogEntries)
  {
    ChatLog.erase(ChatLog.begin());
    std::move(ChatMeta.begin() + 1, ChatMeta.end(), ChatMeta.begin());
    ChatLog.push_back(line);
    ChatMeta[kMaxChatLogEntries - 1] = {kind, now};
    return;
  }
  const size_t idx = ChatLog.size();
  ChatLog.push_back(line);
  ChatMeta[idx] = {kind, now};
}

void UCommandSessionService::ClearChatLog() { ChatLog.clear(); }

void UCommandSessionService::InitHistory(const std::filesystem::path &filePath)
{
  History.SetFilePath(filePath);
  History.Load();
}

void UCommandSessionService::SaveHistory() const { History.Save(); }

} // namespace cutum
