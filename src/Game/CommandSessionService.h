#ifndef COMMAND_SESSION_SERVICE_H
#define COMMAND_SESSION_SERVICE_H

#include "Commands/CommandRegistry.h"
#include "Console/ConsoleCommandHistory.h"
#include "Gui/Interfaces/IUConsoleSession.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace cutum
{

/// Owns the session's command registry, chat log, and command history
/// (extracted from UGameSession).
class UCommandSessionService
{
public:
  static constexpr size_t kMaxChatLogEntries = 200;

  UCommandRegistry &GetRegistry() noexcept { return Registry; }
  const UCommandRegistry &GetRegistry() const noexcept { return Registry; }

  CommandResult Execute(const std::vector<std::string> &args) const;
  CommandResult Execute(const std::vector<std::string> &args,
                        const CommandCallerRights &rights) const;

  void AddChatLine(const std::string &line,
                   ChatLineKind kind = ChatLineKind::System);
  void ClearChatLog();
  const std::vector<std::string> &GetChatLog() const noexcept
  {
    return ChatLog;
  }
  const ChatEntryMeta *GetChatMeta() const noexcept { return ChatMeta.data(); }

  UConsoleCommandHistory &GetHistory() noexcept { return History; }
  const UConsoleCommandHistory &GetHistory() const noexcept { return History; }
  void InitHistory(const std::filesystem::path &filePath);
  void SaveHistory() const;

  static double SteadyNowSeconds() noexcept;

private:
  UCommandRegistry Registry;
  std::vector<std::string> ChatLog;
  // Inline fixed-size metadata array keeps ChatLog heap accounting exact
  // (zero extra allocations in ConsoleStorageFixture).
  std::array<ChatEntryMeta, kMaxChatLogEntries> ChatMeta{};
  UConsoleCommandHistory History;
};

} // namespace cutum

#endif // COMMAND_SESSION_SERVICE_H
