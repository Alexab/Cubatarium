#include "Commands/CommandRegistry.h"
#include "Game/GameSession.h"
#include "Test/TestSupport.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

using namespace cutum;

void TestAllWorldCommandsRegistered(cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);
  session.RegisterCommands();

  const std::vector<std::string> expected = {
      "apply_skin",        "block",          "cheat",      "clear",
      "clearlog",          "craft",          "creature_diag", "depossess",
      "difficulty",        "feed",           "fly",        "gamemode",
      "gamerule",          "give",           "heal",       "help",
      "kill",              "light",          "me",         "pos",
      "possess",           "repair",         "say",        "seed",
      "select_appearance", "select_skin",    "setworldspawn", "sky",
      "spawn",             "spawnpoint",     "speed",      "time",
      "tp",                "weather",        "worldgen"};
  const std::vector<std::string> actual =
      session.GetCommandRegistry().GetCommandNames();
  expect(actual == expected,
         "RegisterCommands registers all 35 world commands");

  const CommandResult helpRes = session.Execute({"help"});
  expect(helpRes.success && helpRes.text.find("worldgen") != std::string::npos &&
             helpRes.text.find("gamemode") != std::string::npos,
         "help command lists registered commands");
}

void TestInventoryAndModeCommands(cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);
  session.RegisterCommands();

  const CommandResult gmQuery = session.Execute({"gamemode"});
  expect(gmQuery.success && gmQuery.text.find("creative") != std::string::npos,
         "gamemode with no argument queries current mode");
  expect(!session.Execute({"gamemode", "bogus"}).success,
         "gamemode rejects unknown mode");

  const CommandResult cheatOn =
      session.Execute({"cheat", "inventory", "creative", "on"});
  expect(cheatOn.success && session.GetCheatCreativeInventory() &&
             session.GetInventoryMode() == InventoryMode::Creative,
         "cheat inventory creative on succeeds in creative mode");
  const CommandResult cheatOff =
      session.Execute({"cheat", "inventory", "creative", "off"});
  expect(cheatOff.success && !session.GetCheatCreativeInventory(),
         "cheat inventory creative off disables cheat flag");
  expect(!session.Execute({"cheat"}).success, "cheat requires arguments");
  expect(!session.Execute({"cheat", "inventory", "bogus"}).success,
         "cheat rejects unknown subcommand");

  const CommandResult diffQuery = session.Execute({"difficulty"});
  expect(diffQuery.success &&
             diffQuery.text.find("normal") != std::string::npos,
         "difficulty with no argument queries current difficulty");
  expect(!session.Execute({"difficulty", "nightmare"}).success,
         "difficulty rejects unknown value");
  const CommandResult hardRes = session.Execute({"difficulty", "hard"});
  expect(hardRes.success &&
             session.GetWorldDifficulty() == WorldDifficulty::Hard,
         "difficulty hard updates session difficulty");

  session.SyncToWorldDifficulty(WorldDifficulty::Hardcore);
  const CommandResult lockedRes = session.Execute({"difficulty", "normal"});
  expect(!lockedRes.success &&
             session.GetWorldDifficulty() == WorldDifficulty::Hardcore,
         "difficulty command refuses to change hardcore");

  expect(!session.Execute({"give"}).success, "give requires item id");
  expect(!session.Execute({"give", "stone"}).success,
         "give without controlled creature fails cleanly");
  expect(!session.Execute({"craft"}).success, "craft requires recipe id");
  expect(!session.Execute({"craft", "planks"}).success,
         "craft without controlled creature fails cleanly");
  expect(!session.Execute({"repair"}).success,
         "repair without world fails cleanly");

  // Switching to Survival without cheats enforces permission separation.
  const CommandResult survRes = session.Execute({"gamemode", "survival"});
  expect(survRes.success &&
             session.GetWorldGameMode() == WorldGameMode::Survival,
         "gamemode survival updates session mode");
  expect(!session.Execute({"gamemode", "creative"}).success,
         "survival without cheats cannot switch back to creative");
  expect(!session.Execute({"cheat", "inventory", "creative", "on"}).success,
         "survival without cheats cannot run /cheat");
  expect(!session.Execute({"tp", "1", "2", "3"}).success,
         "survival without cheats cannot run /tp");
  expect(!session.Execute({"give", "stone"}).success,
         "survival without cheats cannot run /give");
  expect(!session.Execute({"fly", "on"}).success,
         "survival without cheats cannot run /fly");
  expect(!session.Execute({"time", "set", "day"}).success,
         "survival without cheats cannot mutate /time");
  expect(!session.Execute({"weather", "set", "rain"}).success,
         "survival without cheats cannot mutate /weather");
  expect(session.Execute({"gamemode"}).success,
         "survival without cheats can still query /gamemode");
  expect(session.Execute({"difficulty"}).success,
         "survival without cheats can still query /difficulty");
  expect(session.Execute({"say", "hello"}).success,
         "survival without cheats can run /say");
  expect(session.Execute({"me", "waves"}).success,
         "survival without cheats can run /me");
}

void TestChatAndSlashSubmit(cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);
  session.RegisterCommands();

  const std::string russianChat =
      "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82, "
      "\xD0\xBC\xD0\xB8\xD1\x80!"; // Привет, мир!
  session.SubmitChatOrCommand(russianChat);
  expect(session.GetChatLog().size() == 1 &&
             session.GetChatLog().back() == "<Player> " + russianChat,
         "plain UTF-8 text submits as player chat");
  expect(session.GetChatMetaCount() == 1 &&
             session.GetChatMeta()[0].Kind == ChatLineKind::PlayerChat,
         "player chat records PlayerChat metadata");

  session.SubmitChatOrCommand("/help");
  expect(session.GetChatLog().size() >= 2 &&
             session.GetChatLog()[1] == "/help",
         "slash input dispatches as command");

  const auto completions = session.CompleteCommand("/game");
  expect(completions.size() == 2 && completions[0] == "/gamemode" &&
             completions[1] == "/gamerule",
         "CompleteCommand suggests matching slash commands");

  session.SubmitChatOrCommand("/clearlog");
  expect(session.GetChatLog().empty(),
         "/clearlog clears the chat log");
}

void TestWorldGenAndDiagnosticsCommands(cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);
  session.RegisterCommands();

  expect(!session.Execute({"worldgen"}).success,
         "worldgen without subcommand returns usage");
  expect(!session.Execute({"worldgen", "bogus"}).success,
         "worldgen rejects unknown subcommand");
  const CommandResult wgDebug = session.Execute({"worldgen", "debug", "on"});
  expect(!wgDebug.success && wgDebug.text == "No active world",
         "worldgen debug checks active world");

  expect(!session.Execute({"block"}).success, "block requires inspect");
  const CommandResult blockPath = session.Execute({"block", "inspect", "path"});
  expect(blockPath.success && !blockPath.text.empty(),
         "block inspect path returns log path");
  expect(!session.Execute({"block", "inspect"}).success,
         "block inspect without world fails cleanly");

  expect(!session.Execute({"creature_diag"}).success,
         "creature_diag requires subcommand");
  expect(session.Execute({"creature_diag", "off"}).success,
         "creature_diag off succeeds");
  expect(session.Execute({"creature_diag", "verbose", "off"}).success,
         "creature_diag verbose off succeeds");
  expect(!session.Execute({"creature_diag", "verbose", "maybe"}).success,
         "creature_diag verbose rejects invalid flag");
  const CommandResult diagPath = session.Execute({"creature_diag", "path"});
  expect(diagPath.success && !diagPath.text.empty(),
         "creature_diag path returns path");
  expect(session.Execute({"creature_diag", "focus", "clear"}).success,
         "creature_diag focus clear succeeds");
  expect(!session.Execute({"creature_diag", "focus", "not_a_number"}).success,
         "creature_diag focus rejects non-numeric id");
  expect(!session.Execute({"creature_diag", "focus", "nearest"}).success,
         "creature_diag focus nearest without world fails cleanly");
}

void TestEnvironmentAndCreatureNullWorldGuards(
    cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);
  session.RegisterCommands();

  const std::vector<std::vector<std::string>> nullWorldCommands = {
      {"time"},
      {"weather"},
      {"sky"},
      {"light"},
      {"tp", "1", "2", "3"},
      {"fly", "on"},
      {"spawn", "sheep"},
      {"select_skin", "default"},
      {"apply_skin", "default"},
      {"possess", "nearest"},
      {"depossess"},
      {"select_appearance", "default"},
  };
  for (const auto &cmd : nullWorldCommands)
  {
    const CommandResult res = session.Execute(cmd);
    const std::string label =
        "command " + cmd[0] + " fails cleanly without active world";
    expect(!res.success && !res.text.empty(), label.c_str());
  }
}

void TestSessionServiceDelegation(cutum::test::Expectations &expect)
{
  UGameSession session(nullptr, nullptr);

  // CommandSessionService: chat log cap & deferred history flush.
  for (int i = 0; i < 215; ++i)
  {
    session.AddChatLine("line_" + std::to_string(i));
  }
  expect(session.GetChatLog().size() == 200 &&
             session.GetChatLog().front() == "line_15" &&
             session.GetChatLog().back() == "line_214",
         "CommandSessionService caps chat log at 200 lines");

  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("cubatarium_session_hist_" + std::to_string(stamp));
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const std::filesystem::path historyPath = dir / "history.txt";

  session.InitCommandHistory(historyPath);
  session.GetCommandHistory().Append("help");
  expect(session.GetCommandHistory().IsDirty() &&
             !std::filesystem::exists(historyPath),
         "session history defers flush until SaveCommandHistory");
  session.SaveCommandHistory();
  expect(!session.GetCommandHistory().IsDirty() &&
             std::filesystem::exists(historyPath),
         "SaveCommandHistory flushes dirty history to disk");
  std::filesystem::remove_all(dir, ec);

  // InventorySessionService: pending assignment, drag state, safe defaults.
  InventoryEntryRef ref;
  ref.empty = false;
  ref.kind = InventoryEntryKind::Block;
  ref.Id = "stone";
  ref.count = 1;
  session.BeginPendingAssignment(ref);
  expect(session.HasPendingAssignment(), "BeginPendingAssignment sets pending");
  session.ClearPendingAssignment();
  expect(!session.HasPendingAssignment(),
         "ClearPendingAssignment clears pending");

  SlotAddress src;
  src.surface = SlotSurface::Hotbar;
  src.bar = 0;
  src.slot = 0;
  session.BeginDragFromSlot(src, ref);
  expect(session.IsDragging() && session.GetDrag().entry.Id == "stone",
         "BeginDragFromSlot starts drag");
  session.CancelDrag();
  expect(!session.IsDragging(), "CancelDrag stops drag");
  expect(session.GetBarCount() == 0 && session.GetBarSlots(0).size() == 10,
         "null-world hotbar query returns safe defaults");

  // CharacterSnapshotService: safe defaults without active world.
  const CharacterStatsSnapshot stats = session.GetCharacterStatsSnapshot();
  expect(!stats.valid, "null-world character stats marked unavailable");
  const CharacterLookSnapshot look = session.GetCharacterLookSnapshot();
  expect(!look.valid, "null-world character look marked unavailable");
  const CharacterPageSnapshot page = session.GetCharacterPageSnapshot(0, 10);
  expect(page.recoveryCount == 0 && page.slots.size() == 40,
         "null-world character page returns empty padded slots");
  expect(session.GetCharacterRecoveryCount() == 0 &&
             !session.GetControlledVitals().has_value(),
         "null-world recovery count and vitals are empty");
}

} // namespace

int main()
{
  cutum::test::Expectations expect;
  TestAllWorldCommandsRegistered(expect);
  TestInventoryAndModeCommands(expect);
  TestChatAndSlashSubmit(expect);
  TestWorldGenAndDiagnosticsCommands(expect);
  TestEnvironmentAndCreatureNullWorldGuards(expect);
  TestSessionServiceDelegation(expect);
  return expect.failures == 0 ? 0 : 1;
}
