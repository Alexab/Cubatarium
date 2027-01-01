#include "Game/Crafting/WorldCraftingService.h"

#include "Creatures/Core/Creature.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include <algorithm>
#include <filesystem>

namespace cutum
{

bool UWorldCraftingService::LoadRecipes(const std::string &directory)
{
  Loaded = Recipes.LoadFromDirectory(directory);
  return Loaded;
}

bool UWorldCraftingService::EnsureLoaded()
{
  if (Loaded && !Recipes.GetRecipes().empty())
  {
    return true;
  }
  const std::filesystem::path candidates[] = {
      std::filesystem::path("content") / "recipes",
      std::filesystem::path("bin") / "content" / "recipes"};
  for (const auto &dir : candidates)
  {
    if (std::filesystem::is_directory(dir) &&
        Recipes.LoadFromDirectory(dir.string()))
    {
      Loaded = true;
      return true;
    }
  }
  return false;
}

bool UWorldCraftingService::TryCraftForCreature(UWorld &world, UCreature &actor,
                                                const std::string &recipeId,
                                                int batches,
                                                std::string *outReason)
{
  if (!actor.IsPlayerCharacter() && !actor.GetActorCapabilities().canCraft)
  {
    if (outReason)
    {
      *outReason = "creature_cannot_craft";
    }
    return false;
  }
  if (!EnsureLoaded())
  {
    if (outReason)
    {
      *outReason = "recipes_not_loaded";
    }
    return false;
  }
  const RecipeDefinition *recipe = Recipes.FindById(recipeId);
  if (!recipe)
  {
    if (outReason)
    {
      *outReason = "unknown_recipe";
    }
    return false;
  }
  const bool stationAvailable =
      recipe->Station.empty() ||
      USurvivalSystems::Instance().NearStation(world, actor.GetBodyOrigin(),
                                               recipe->Station);
  if (!stationAvailable)
  {
    if (outReason)
    {
      *outReason = "missing_station_" + recipe->Station;
    }
    return false;
  }
  actor.GetInventory().SetItemDefinitions(world.GetItemDefinitionStorage());
  return Recipes.TryCraftBatch(actor.GetInventory(), *recipe,
                               static_cast<size_t>(std::max(1, batches)),
                               stationAvailable, outReason);
}

bool UWorldCraftingService::TryRepairActiveForCreature(UWorld &world,
                                                       UCreature &actor,
                                                       std::string *outReason)
{
  if (!actor.IsPlayerCharacter() && !actor.GetActorCapabilities().canCraft)
  {
    if (outReason)
    {
      *outReason = "creature_cannot_craft";
    }
    return false;
  }
  if (!USurvivalSystems::Instance().NearStation(world, actor.GetBodyOrigin(),
                                                "anvil"))
  {
    if (outReason)
    {
      *outReason = "missing_station_anvil";
    }
    return false;
  }
  const auto *items = world.GetItemDefinitionStorage();
  if (!items)
  {
    if (outReason)
    {
      *outReason = "missing_item_definitions";
    }
    return false;
  }
  actor.GetInventory().SetItemDefinitions(items);
  std::string reason;
  const bool ok = actor.GetInventory().RepairActive(*items, reason);
  if (outReason)
  {
    *outReason = reason;
  }
  return ok;
}

} // namespace cutum
