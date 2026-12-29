#include "Commands/CommandRegistry.h"
#include "Commands/WorldGenCommandParse.h"
#include "Console/ConsoleCommandHistory.h"
#include "Console/ConsoleInputSanitize.h"
#include "Test/TestSupport.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

using namespace cutum;

void TestCommandRegistry(cutum::test::Expectations &expect)
{
  UCommandRegistry registry;
  std::vector<std::string> captured_args;

  registry.Register("tp",
                    [&captured_args](const std::vector<std::string> &args)
                    {
                      captured_args = args;
                      return CommandResult{true, "teleported"};
                    });
  registry.Register("help", [&registry](const std::vector<std::string> &)
                    { return CommandResult{true, registry.FormatHelpText()}; });
  registry.Register(
      "worldgen",
      [](const std::vector<std::string> &args)
      {
        const WorldGenCommandAction action = ParseWorldGenCommand(args);
        switch (action.Kind)
        {
        case WorldGenCommandKind::Usage:
          return CommandResult{false, "usage"};
        case WorldGenCommandKind::Reload:
          return CommandResult{true, "reloaded"};
        case WorldGenCommandKind::Debug:
          return CommandResult{true,
                               action.EnableDebug ? "debug:on" : "debug:off"};
        case WorldGenCommandKind::Unknown:
          return CommandResult{false, "unknown"};
        }
        return CommandResult{false, "unknown"};
      });

  const CommandResult empty_res = registry.ExecuteLine("   \t  ");
  expect(!empty_res.success, "empty command fails");

  const CommandResult unknown_res = registry.ExecuteLine("NoSuchCmd 1 2");
  expect(!unknown_res.success &&
             unknown_res.text == "Unknown command: nosuchcmd",
         "unknown command lowercases name");

  const CommandResult tp_res = registry.ExecuteLine("  TP  10 20 30 ");
  expect(tp_res.success && tp_res.text == "teleported",
         "command lookup is case-insensitive");
  expect(captured_args.size() == 4 && captured_args[0] == "TP" &&
             captured_args[1] == "10" && captured_args[2] == "20" &&
             captured_args[3] == "30",
         "ExecuteLine passes command token at args[0] and args at args[1..]");

  const std::vector<std::string> names = registry.GetCommandNames();
  expect(names.size() == 3 && names[0] == "help" && names[1] == "tp" &&
             names[2] == "worldgen",
         "GetCommandNames returns sorted command list");
  expect(registry.FormatHelpText() == "Commands: help tp worldgen",
         "FormatHelpText formats sorted commands");

  // Regression coverage for WorldCommands.cpp worldgen args[1]/args[2] fix.
  expect(!registry.ExecuteLine("worldgen").success &&
             registry.ExecuteLine("worldgen").text == "usage",
         "bare worldgen returns usage");
  expect(registry.ExecuteLine("worldgen reload").success &&
             registry.ExecuteLine("worldgen reload").text == "reloaded",
         "worldgen reload dispatches reload subcommand");
  expect(registry.ExecuteLine("worldgen debug").success &&
             registry.ExecuteLine("worldgen debug").text == "debug:on",
         "worldgen debug defaults to enabled");
  expect(registry.ExecuteLine("worldgen debug on").success &&
             registry.ExecuteLine("worldgen debug on").text == "debug:on",
         "worldgen debug on enables overlay");
  expect(registry.ExecuteLine("worldgen debug off").success &&
             registry.ExecuteLine("worldgen debug off").text == "debug:off",
         "worldgen debug off disables overlay");
  expect(registry.ExecuteLine("worldgen debug 1").text == "debug:on" &&
             registry.ExecuteLine("worldgen debug true").text == "debug:on" &&
             registry.ExecuteLine("worldgen debug 0").text == "debug:off",
         "worldgen debug parses on/1/true vs off/0");
  expect(!registry.ExecuteLine("worldgen bogus").success &&
             registry.ExecuteLine("worldgen bogus").text == "unknown",
         "unknown worldgen subcommand rejected");
}

void TestConsoleSanitize(cutum::test::Expectations &expect)
{
  expect(SanitizeConsoleLine("abc\x01\x7f\xfe"
                             "123") == "abc123",
         "control and non-ASCII bytes stripped");
  expect(SanitizeConsoleLine("\thello\t\tworld") == "hello world",
         "leading tab stripped and consecutive tabs collapse to one space");

  const std::string long_input(kConsoleMaxLineLength + 40, 'x');
  expect(SanitizeConsoleLine(long_input).size() == kConsoleMaxLineLength,
         "SanitizeConsoleLine caps length at kConsoleMaxLineLength");

  expect(SanitizeConsolePaste("abcdef", kConsoleMaxLineLength) == "",
         "SanitizeConsolePaste returns empty when line already full");
  expect(SanitizeConsolePaste("abc\ndef", 252, kConsoleMaxLineLength) == "abcd",
         "SanitizeConsolePaste trims sanitized paste to remaining room");
}

void TestConsoleHistory(cutum::test::Expectations &expect)
{
  UConsoleCommandHistory unbound;
  expect(!unbound.Load(), "Load without path returns false");
  expect(!unbound.Save(), "Save without path returns false");

  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("cubatarium_cmd_hist_test_" + std::to_string(stamp));
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const std::filesystem::path file_path = dir / "console_history.txt";

  {
    UConsoleCommandHistory history;
    history.SetFilePath(file_path);
    expect(!history.Load(), "Load of non-existent file returns false");

    history.Append("\x01\x02");
    expect(history.Size() == 0, "empty sanitized entry ignored");

    history.Append("help");
    history.Append("help");
    expect(history.Size() == 1, "consecutive duplicate skipped");
    expect(history.IsDirty(), "Append marks history dirty without sync disk IO");
    expect(!std::filesystem::exists(file_path),
           "Append defers disk write until Save or destructor");

    for (size_t i = 0; i < UConsoleCommandHistory::kMaxEntries + 15; ++i)
    {
      history.Append("cmd_" + std::to_string(i));
    }
    expect(history.Size() == UConsoleCommandHistory::kMaxEntries,
           "history caps at kMaxEntries");
    expect(history.GetFromEnd(0) ==
               "cmd_" +
                   std::to_string(UConsoleCommandHistory::kMaxEntries + 14),
           "GetFromEnd(0) returns newest command");
    expect(history.GetFromEnd(UConsoleCommandHistory::kMaxEntries).empty(),
           "GetFromEnd out of range returns empty");
  }

  expect(std::filesystem::exists(file_path),
         "destructor flushes dirty history to disk");

  {
    UConsoleCommandHistory reloaded;
    reloaded.SetFilePath(file_path);
    expect(reloaded.Load(), "Load succeeds on saved history file");
    expect(reloaded.Size() == UConsoleCommandHistory::kMaxEntries,
           "reloaded history preserves capped entry count");
    expect(reloaded.GetFromEnd(0) ==
               "cmd_" +
                   std::to_string(UConsoleCommandHistory::kMaxEntries + 14),
           "reloaded history preserves newest entry");
    expect(reloaded.GetFromEnd(UConsoleCommandHistory::kMaxEntries - 1) ==
               "cmd_15",
           "reloaded history drops oldest overflow entries in order");
  }

  std::filesystem::remove_all(dir, ec);
}

} // namespace

int main()
{
  cutum::test::Expectations expect;
  TestCommandRegistry(expect);
  TestConsoleSanitize(expect);
  TestConsoleHistory(expect);
  return expect.failures == 0 ? 0 : 1;
}
