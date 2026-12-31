#include "Commands/CommandRegistry.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace cutum
{

namespace
{

std::string AsciiLower(std::string_view input)
{
  std::string out(input);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c)
                 { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string_view TrimLeft(std::string_view s)
{
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' ||
          s.front() == '\n'))
  {
    s.remove_prefix(1);
  }
  return s;
}

bool StartsWithAsciiInsensitive(std::string_view text, std::string_view prefix)
{
  if (prefix.size() > text.size())
  {
    return false;
  }
  for (size_t i = 0; i < prefix.size(); ++i)
  {
    if (std::tolower(static_cast<unsigned char>(text[i])) !=
        std::tolower(static_cast<unsigned char>(prefix[i])))
    {
      return false;
    }
  }
  return true;
}

} // namespace

void UCommandRegistry::Register(const std::string &Name, CommandHandler handler)
{
  CommandSpec spec;
  spec.Name = AsciiLower(Name);
  spec.Usage = "/" + spec.Name;
  spec.Permission = CommandPermission::General;
  spec.Handler = std::move(handler);
  Register(std::move(spec));
}

void UCommandRegistry::Register(CommandSpec spec)
{
  spec.Name = AsciiLower(spec.Name);
  if (spec.Name.empty())
  {
    return;
  }
  for (auto &alias : spec.Aliases)
  {
    alias = AsciiLower(alias);
    if (!alias.empty() && alias != spec.Name)
    {
      AliasToName[alias] = spec.Name;
    }
  }
  Specs[spec.Name] = std::move(spec);
}

std::vector<std::string> UCommandRegistry::Tokenize(std::string_view line)
{
  std::vector<std::string> tokens;
  size_t i = 0;
  const size_t n = line.size();
  while (i < n)
  {
    while (i < n && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' ||
                     line[i] == '\n'))
    {
      ++i;
    }
    if (i >= n)
    {
      break;
    }
    std::string token;
    if (line[i] == '"')
    {
      ++i;
      while (i < n && line[i] != '"')
      {
        if (line[i] == '\\' && i + 1 < n &&
            (line[i + 1] == '"' || line[i + 1] == '\\'))
        {
          ++i;
        }
        token.push_back(line[i++]);
      }
      if (i < n && line[i] == '"')
      {
        ++i;
      }
    }
    else
    {
      while (i < n && line[i] != ' ' && line[i] != '\t' && line[i] != '\r' &&
             line[i] != '\n')
      {
        token.push_back(line[i++]);
      }
    }
    tokens.push_back(std::move(token));
  }
  return tokens;
}

const CommandSpec *
UCommandRegistry::FindSpec(const std::string &lowerName) const
{
  if (const auto it = Specs.find(lowerName); it != Specs.end())
  {
    return &it->second;
  }
  if (const auto aliasIt = AliasToName.find(lowerName);
      aliasIt != AliasToName.end())
  {
    if (const auto it = Specs.find(aliasIt->second); it != Specs.end())
    {
      return &it->second;
    }
  }
  return nullptr;
}

CommandResult UCommandRegistry::ExecuteLine(const std::string &line) const
{
  return ExecuteLine(line, CommandCallerRights{});
}

CommandResult
UCommandRegistry::ExecuteLine(const std::string &line,
                              const CommandCallerRights &rights) const
{
  std::string_view trimmed = TrimLeft(line);
  if (!trimmed.empty() && trimmed.front() == '/')
  {
    trimmed.remove_prefix(1);
  }
  auto tokens = Tokenize(trimmed);
  if (tokens.empty())
  {
    return {false, "Empty command"};
  }
  const std::string cmd = AsciiLower(tokens[0]);
  const CommandSpec *spec = FindSpec(cmd);
  if (!spec)
  {
    return {false, "Unknown command: /" + cmd};
  }
  if (!ModePolicy::AllowsCommand(rights.GameMode, rights.AllowCheats,
                                 rights.DebugTools, spec->Permission))
  {
    if (spec->Permission == CommandPermission::Debug)
    {
      return {false,
              "Command '/" + spec->Name + "' requires Creative or Debug Tools"};
    }
    return {false, "Command '/" + spec->Name +
                       "' requires Creative mode or enabled cheats"};
  }
  return spec->Handler(tokens);
}

std::vector<std::string> UCommandRegistry::GetCommandNames() const
{
  std::vector<std::string> names;
  names.reserve(Specs.size());
  for (const auto &[name, spec] : Specs)
  {
    (void)spec;
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::vector<std::string> UCommandRegistry::GetAllowedCommandNames(
    const CommandCallerRights &rights) const
{
  std::vector<std::string> names;
  names.reserve(Specs.size());
  for (const auto &[name, spec] : Specs)
  {
    if (ModePolicy::AllowsCommand(rights.GameMode, rights.AllowCheats,
                                  rights.DebugTools, spec.Permission))
    {
      names.push_back(name);
    }
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::string UCommandRegistry::FormatHelpText() const
{
  return FormatHelpText(CommandCallerRights{}, {});
}

std::string
UCommandRegistry::FormatHelpText(const CommandCallerRights &rights,
                                 std::string_view commandFilter) const
{
  if (!commandFilter.empty())
  {
    std::string_view query = TrimLeft(commandFilter);
    if (!query.empty() && query.front() == '/')
    {
      query.remove_prefix(1);
    }
    const CommandSpec *spec = FindSpec(AsciiLower(query));
    if (!spec)
    {
      return "Unknown command: /" + std::string(query);
    }
    std::ostringstream oss;
    oss << (spec->Usage.empty() ? ("/" + spec->Name) : spec->Usage);
    if (!spec->Description.empty())
    {
      oss << " - " << spec->Description;
    }
    if (!spec->Aliases.empty())
    {
      oss << " (aliases:";
      for (const auto &alias : spec->Aliases)
      {
        oss << " /" << alias;
      }
      oss << ")";
    }
    if (!ModePolicy::AllowsCommand(rights.GameMode, rights.AllowCheats,
                                   rights.DebugTools, spec->Permission))
    {
      oss << " [locked in current mode]";
    }
    return oss.str();
  }

  const auto allowed = GetAllowedCommandNames(rights);
  std::ostringstream oss;
  oss << "Commands:";
  for (const std::string &name : allowed)
  {
    oss << " /" << name;
  }
  const size_t total = Specs.size();
  if (allowed.size() < total)
  {
    oss << " (" << (total - allowed.size())
        << " Creative/cheat/debug commands hidden; use /help <cmd>)";
  }
  return oss.str();
}

std::vector<std::string>
UCommandRegistry::Complete(std::string_view input,
                           const CommandCallerRights &rights) const
{
  std::string_view trimmed = TrimLeft(input);
  const bool hasSlash = !trimmed.empty() && trimmed.front() == '/';
  if (hasSlash)
  {
    trimmed.remove_prefix(1);
  }
  const bool trailingSpace =
      !trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t');
  auto tokens = Tokenize(trimmed);

  if (tokens.empty() || (tokens.size() == 1 && !trailingSpace))
  {
    const std::string prefix = tokens.empty() ? std::string{} : tokens[0];
    std::vector<std::string> matches;
    for (const std::string &name : GetAllowedCommandNames(rights))
    {
      if (StartsWithAsciiInsensitive(name, prefix))
      {
        matches.push_back("/" + name);
      }
    }
    return matches;
  }

  const CommandSpec *spec = FindSpec(AsciiLower(tokens[0]));
  if (!spec || !spec->Completer ||
      !ModePolicy::AllowsCommand(rights.GameMode, rights.AllowCheats,
                                 rights.DebugTools, spec->Permission))
  {
    return {};
  }
  if (trailingSpace)
  {
    tokens.emplace_back();
  }
  const std::string argPrefix = tokens.back();
  auto candidates = spec->Completer(tokens);
  std::vector<std::string> filtered;
  for (const auto &c : candidates)
  {
    if (StartsWithAsciiInsensitive(c, argPrefix))
    {
      filtered.push_back(c);
    }
  }
  std::sort(filtered.begin(), filtered.end());
  filtered.erase(std::unique(filtered.begin(), filtered.end()), filtered.end());

  // Reconstruct full line prefix up to the completed last token.
  std::string head = "/" + tokens[0];
  for (size_t i = 1; i + 1 < tokens.size(); ++i)
  {
    head += ' ';
    head += tokens[i];
  }
  head += ' ';
  for (auto &c : filtered)
  {
    c = head + c;
  }
  return filtered;
}

} // namespace cutum
