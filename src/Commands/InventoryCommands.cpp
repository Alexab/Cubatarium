#include "Commands/WorldCommandModules.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/Crafting/RecipeRegistry.h"
#include "Game/GameSession.h"
#include "Game/ModePolicy.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include "World/Objects/ObjectLibrary.h"

#include <algorithm>

namespace cutum
{

namespace
{

UCreatureInventory *GetCommandInventory(const std::shared_ptr<UWorld> &world)
{
  if (!world)
  {
    return nullptr;
  }
  if (UCreature *creature = world->GetControlledCreature())
  {
    return &creature->GetInventory();
  }
  return nullptr;
}

bool ParseGameModeArg(const std::string &raw, WorldGameMode &out)
{
  const std::string lower = commands_detail::Lower(raw);
  if (lower == "creative" || lower == "c" || lower == "1")
  {
    out = WorldGameMode::Creative;
    return true;
  }
  if (lower == "survival" || lower == "s" || lower == "0")
  {
    out = WorldGameMode::Survival;
    return true;
  }
  return false;
}

} // namespace

void RegisterInventoryCommands(UGameSession &session,
                               UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register(CommandSpec{
      "gamemode",
      {"gm"},
      "/gamemode [creative|survival|c|s|0|1]",
      "Query or switch game mode",
      CommandPermission::General,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {true, std::string("Game mode: ") +
                            WorldGameModeToString(session.GetWorldGameMode())};
        }
        if (!session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
        {
          return {false,
                  "Command '/gamemode' requires Creative mode or enabled cheats"};
        }
        WorldGameMode mode = WorldGameMode::Creative;
        if (!ParseGameModeArg(args[1], mode))
        {
          return {false, "Unknown mode (creative|survival|c|s|0|1)"};
        }
        session.SyncToWorldGameMode(mode);
        return {true, std::string("Game mode: ") + WorldGameModeToString(mode)};
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
        {
          return {"creative", "survival"};
        }
        return {};
      }});

  registry.Register(CommandSpec{
      "cheat",
      {},
      "/cheat inventory creative [on|off]",
      "Toggle creative inventory override",
      CommandPermission::CreativeOrCheats,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 3 || commands_detail::Lower(args[1]) != "inventory")
        {
          return {false, "Usage: /cheat inventory creative <on|off>"};
        }
        if (commands_detail::Lower(args[2]) != "creative")
        {
          return {false, "Unknown cheat (inventory creative)"};
        }
        bool enable = true;
        if (args.size() >= 4)
        {
          const std::string tok = commands_detail::Lower(args[3]);
          enable = tok == "on" || tok == "1" || tok == "true";
        }
        session.SetCheatCreativeInventory(enable);
        return {true, enable ? "Creative inventory cheat ON"
                             : "Creative inventory cheat OFF"};
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"inventory"};
        if (args.size() == 3)
          return {"creative"};
        if (args.size() == 4)
          return {"on", "off"};
        return {};
      }});

  registry.Register(CommandSpec{
      "difficulty",
      {},
      "/difficulty [peaceful|easy|normal|hard]",
      "Query or change world difficulty",
      CommandPermission::General,
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {true,
                  std::string("Difficulty: ") +
                      WorldDifficultyToString(session.GetWorldDifficulty())};
        }
        if (!session.CanExecuteCommand(CommandPermission::CreativeOrCheats))
        {
          return {false,
                  "Changing difficulty requires Creative mode or enabled cheats"};
        }
        const std::string key = commands_detail::Lower(args[1]);
        if (key != "peaceful" && key != "easy" && key != "normal" &&
            key != "hard")
        {
          return {false, "Unknown difficulty (peaceful|easy|normal|hard)"};
        }
        const WorldDifficulty difficulty = WorldDifficultyFromString(key);
        if (!ModePolicy::AllowsDifficultyCommand(session.GetWorldDifficulty(),
                                                 difficulty))
        {
          return {false, "Hardcore difficulty cannot be changed"};
        }
        session.SyncToWorldDifficulty(difficulty);
        return {true, std::string("Difficulty: ") +
                          WorldDifficultyToString(difficulty)};
      },
      [](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() == 2)
          return {"peaceful", "easy", "normal", "hard"};
        return {};
      }});

  registry.Register(CommandSpec{
      "give",
      {},
      "/give <id> [count]",
      "Give items or blocks to the player inventory",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: /give <id> [count]"};
        }
        UCreatureInventory *inv = GetCommandInventory(world);
        if (!inv)
        {
          return {false, "No controlled creature"};
        }
        int count = 1;
        if (args.size() >= 3)
        {
          try
          {
            count = std::stoi(args[2]);
          }
          catch (...)
          {
            return {false, "Invalid count"};
          }
          if (count <= 0 || count > 2560)
          {
            return {false, "Count must be between 1 and 2560"};
          }
        }
        const std::string &id = args[1];
        const auto *items = world->GetItemDefinitionStorage();
        const bool isItem = items && items->Get(id) != nullptr;
        const bool isBlock =
            !isItem && world->GetBlockRegistry().GetIdByTypeName(id) != 0;
        const bool isObject =
            !isItem && !isBlock && world->GetObjectLibrary() &&
            world->GetObjectLibrary()->GetShared(id) != nullptr;
        if (!isItem && !isBlock && !isObject)
        {
          return {false, "Unknown item or block: " + id};
        }

        if (items)
        {
          inv->SetItemDefinitions(items);
        }
        InventoryEntryRef entry;
        entry.empty = false;
        entry.kind = isItem    ? InventoryEntryKind::Item
                     : isBlock ? InventoryEntryKind::Block
                               : InventoryEntryKind::Object;
        entry.Id = id;
        entry.count = count;
        entry.wear = 0.f;
        entry.broken = false;
        const auto result = inv->Insert(entry);
        if (result.transferred <= 0)
        {
          return {false, "Inventory full"};
        }
        if (result.remainder > 0)
        {
          return {true, "Gave " + std::to_string(result.transferred) + "x " +
                            id + " (" + std::to_string(result.remainder) +
                            " did not fit)"};
        }
        return {true,
                "Gave " + std::to_string(result.transferred) + "x " + id};
      },
      [world](const std::vector<std::string> &args) -> std::vector<std::string>
      {
        if (args.size() != 2 || !world)
        {
          return {};
        }
        std::vector<std::string> ids;
        if (const auto *items = world->GetItemDefinitionStorage())
        {
          auto itemIds = items->ListIds();
          ids.insert(ids.end(), itemIds.begin(), itemIds.end());
        }
        if (const auto snap =
                world->GetBlockRegistry().GetDefinitionsCatalogSnapshot())
        {
          for (const auto &[name, blockId] : snap->NameToId)
          {
            if (blockId != 0 && name != "air")
            {
              ids.push_back(name);
            }
          }
        }
        return ids;
      }});

  registry.Register(CommandSpec{
      "clear",
      {},
      "/clear [id] [count]",
      "Clear all items or specific items from inventory",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        UCreatureInventory *inv = GetCommandInventory(world);
        if (!inv)
        {
          return {false, "No controlled creature"};
        }
        if (args.size() < 2)
        {
          const int removed = inv->ClearAll();
          return {true,
                  "Cleared inventory (" + std::to_string(removed) + " items)"};
        }
        int maxCount = -1;
        if (args.size() >= 3)
        {
          try
          {
            maxCount = std::stoi(args[2]);
          }
          catch (...)
          {
            return {false, "Invalid count"};
          }
          if (maxCount < 0)
          {
            return {false, "Count must be >= 0"};
          }
        }
        const int removed = inv->ClearMatching(args[1], maxCount);
        return {true, "Removed " + std::to_string(removed) + "x " + args[1]};
      },
      {}});

  registry.Register(CommandSpec{
      "craft",
      {},
      "/craft <recipe_id>",
      "Craft a recipe (respects workstation requirement in Survival)",
      CommandPermission::General,
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: /craft <recipe_id>"};
        }
        if (!world)
        {
          return {false, "No world"};
        }
        UCreature *creature = world->GetControlledCreature();
        if (!creature)
        {
          return {false, "No controlled creature"};
        }
        URecipeRegistry recipes;
        if (!recipes.LoadFromDirectory("content/recipes"))
        {
          return {false, "No recipes loaded"};
        }
        const RecipeDefinition *recipe = recipes.FindById(args[1]);
        if (!recipe)
        {
          return {false, "Unknown recipe: " + args[1]};
        }
        if (!recipe->Station.empty() &&
            !USurvivalSystems::Instance().NearStation(
                *world, creature->GetBodyOrigin(), recipe->Station))
        {
          return {false, "Must be near " + recipe->Station + " to craft " +
                             recipe->Id};
        }
        if (!recipes.TryCraft(creature->GetInventory(), *recipe))
        {
          return {false, "Missing ingredients for " + args[1]};
        }
        return {true, "Crafted " + recipe->Output.Id};
      },
      {}});

  registry.Register(CommandSpec{
      "repair",
      {},
      "/repair",
      "Repair the currently held item",
      CommandPermission::CreativeOrCheats,
      [world](const std::vector<std::string> &) -> CommandResult
      {
        if (!world)
        {
          return {false, "No world"};
        }
        UCreature *creature = world->GetControlledCreature();
        if (!creature)
        {
          return {false, "No controlled creature"};
        }
        UItemDefinitionStorage *items = world->GetItemDefinitionStorage();
        if (!items)
        {
          return {false, "No item definitions"};
        }
        std::string reason;
        const bool ok = creature->GetInventory().RepairActive(*items, reason);
        return {ok, ok ? "Repaired" : reason};
      },
      {}});
}

} // namespace cutum
