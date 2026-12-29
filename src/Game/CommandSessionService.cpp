#include "Game/CommandSessionService.h"

namespace cutum
{

CommandResult
UCommandSessionService::Execute(const std::vector<std::string> &args) const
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
    line += args[i];
  }
  return Registry.ExecuteLine(line);
}

void UCommandSessionService::AddChatLine(const std::string &line)
{
  ChatLog.push_back(line);
  if (ChatLog.size() > kMaxChatLogEntries)
  {
    ChatLog.erase(ChatLog.begin());
  }
}

void UCommandSessionService::InitHistory(const std::filesystem::path &filePath)
{
  History.SetFilePath(filePath);
  History.Load();
}

void UCommandSessionService::SaveHistory() const { History.Save(); }

} // namespace cutum
