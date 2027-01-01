#pragma once

#include "Game/Crafting/RecipeRegistry.h"
#include <string>

namespace cutum
{

class UCreature;
class UWorld;

/// World-owned crafting and workstation execution service (MP-0 #1: no global
/// singleton). Used by autonomous bots and server-side crafting actions without
/// requiring any GUI screen or ViewModel.
class UWorldCraftingService
{
public:
  bool LoadRecipes(const std::string &directory);
  bool EnsureLoaded();
  const URecipeRegistry &GetRecipes() const { return Recipes; }
  URecipeRegistry &GetRecipesMutable() { return Recipes; }

  /// Crafts `batches` of `recipeId` using `actor`'s inventory, verifying
  /// `capabilities.canCraft` and station proximity (`crafting_table`, `furnace`,
  /// `campfire`).
  bool TryCraftForCreature(UWorld &world, UCreature &actor,
                           const std::string &recipeId, int batches = 1,
                           std::string *outReason = nullptr);

  /// Repairs the active held tool/armor in `actor`'s inventory when near an
  /// anvil workstation.
  bool TryRepairActiveForCreature(UWorld &world, UCreature &actor,
                                  std::string *outReason = nullptr);

private:
  URecipeRegistry Recipes;
  bool Loaded{false};
};

} // namespace cutum
