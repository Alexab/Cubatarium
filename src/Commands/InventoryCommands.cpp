#include "Commands/WorldCommandModules.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/Crafting/RecipeRegistry.h"
#include "Game/GameSession.h"
#include "Game/ModePolicy.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"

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

} // namespace

void RegisterInventoryCommands(UGameSession &session,
                               UCommandRegistry &registry)
{
  const std::shared_ptr<UWorld> world = session.GetWorld();

  registry.Register(
      "gamemode",
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: gamemode <creative|survival>"};
        }
        const WorldGameMode mode = WorldGameModeFromString(args[1]);
        if (args[1] != "creative" && args[1] != "survival")
        {
          return {false, "Unknown mode (creative|survival)"};
        }
        session.SyncToWorldGameMode(mode);
        return {true, std::string("Game mode: ") + WorldGameModeToString(mode)};
      });

  registry.Register(
      "cheat",
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 3 || args[1] != "inventory")
        {
          return {false, "Usage: cheat inventory creative <on|off>"};
        }
        if (args[2] != "creative")
        {
          return {false, "Unknown cheat (inventory creative)"};
        }
        bool enable = true;
        if (args.size() >= 4)
        {
          enable = args[3] == "on" || args[3] == "1" || args[3] == "true";
        }
        session.SetCheatCreativeInventory(enable);
        return {true, enable ? "Creative inventory cheat ON"
                             : "Creative inventory cheat OFF"};
      });

  registry.Register(
      "difficulty",
      [&session](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: difficulty <peaceful|easy|normal|hard>"};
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
      });

  registry.Register(
      "give",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: give <id>"};
        }
        if (UCreatureInventory *inv = GetCommandInventory(world))
        {
          const std::string &id = args[1];
          if (world->GetItemDefinitionStorage() &&
              world->GetItemDefinitionStorage()->Get(id))
          {
            inv->SetItemDefinitions(world->GetItemDefinitionStorage());
            inv->AddToInventory(id);
            InventoryEntryRef entry;
            entry.empty = false;
            entry.kind = InventoryEntryKind::Item;
            entry.Id = id;
            entry.count = 1;
            entry.wear = 0.f;
            entry.broken = false;
            const size_t bar = inv->GetActiveBarIndex();
            const size_t slot = inv->GetActiveSlotIndex();
            if (inv->IsCreative())
            {
              inv->AssignToHotbar(bar, slot, entry);
            }
            else
            {
              inv->AssignOwned(bar, slot, entry);
            }
            return {true, "Gave tool " + id};
          }
          inv->AddToInventory(id);
        }
        else
        {
          return {false, "No controlled creature"};
        }
        return {true, "Added " + args[1]};
      });

  registry.Register(
      "craft",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        if (args.size() < 2)
        {
          return {false, "Usage: craft <recipe_id>"};
        }
        UCreatureInventory *inv = GetCommandInventory(world);
        if (!inv)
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
        if (!recipes.TryCraft(*inv, *recipe))
        {
          return {false, "Missing ingredients for " + args[1]};
        }
        return {true, "Crafted " + recipe->Output.Id};
      });

  registry.Register(
      "repair",
      [world](const std::vector<std::string> &args) -> CommandResult
      {
        (void)args;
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
      });
}

} // namespace cutum
