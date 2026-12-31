#ifndef COMMAND_REGISTRY_H
#define COMMAND_REGISTRY_H

#include "Game/ModePolicy.h"
#include "Gui/Interfaces/IUGameCommandContext.h"
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct CommandCallerRights
{
  WorldGameMode GameMode{WorldGameMode::Creative};
  bool AllowCheats{true};
  bool DebugTools{true};
};

struct CommandSpec
{
  using CommandHandler =
      std::function<CommandResult(const std::vector<std::string> &)>;
  using CompletionHandler =
      std::function<std::vector<std::string>(const std::vector<std::string> &)>;

  std::string Name;
  std::vector<std::string> Aliases;
  std::string Usage;
  std::string Description;
  CommandPermission Permission{CommandPermission::CreativeOrCheats};
  CommandHandler Handler;
  CompletionHandler Completer;
};

class UCommandRegistry
{
public:
  using CommandHandler = CommandSpec::CommandHandler;
  using CompletionHandler = CommandSpec::CompletionHandler;

  void Register(const std::string &Name, CommandHandler handler);
  void Register(CommandSpec spec);

  CommandResult ExecuteLine(const std::string &line) const;
  CommandResult ExecuteLine(const std::string &line,
                            const CommandCallerRights &rights) const;

  std::vector<std::string> GetCommandNames() const;
  std::vector<std::string>
  GetAllowedCommandNames(const CommandCallerRights &rights) const;
  std::string FormatHelpText() const;
  std::string FormatHelpText(const CommandCallerRights &rights,
                             std::string_view commandFilter = {}) const;

  /// Returns candidate completions for a command line (with or without leading '/').
  std::vector<std::string> Complete(std::string_view input,
                                    const CommandCallerRights &rights) const;

  static std::vector<std::string> Tokenize(std::string_view line);

private:
  const CommandSpec *FindSpec(const std::string &lowerName) const;

  std::unordered_map<std::string, CommandSpec> Specs;
  std::unordered_map<std::string, std::string> AliasToName;
};

} // namespace cutum

#endif
