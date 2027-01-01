#ifndef IU_CRAFTING_VIEW_MODEL_H
#define IU_CRAFTING_VIEW_MODEL_H

#include "Game/Crafting/RecipeRegistry.h"
#include <cstdint>
#include <string>

namespace cutum
{

class IUCraftingViewModel
{
public:
  virtual ~IUCraftingViewModel() = default;
  virtual bool HasActiveWorld() const = 0;
  virtual bool HasControlledActor() const = 0;
  virtual uint64_t GetControlledActorId() const = 0;
  virtual bool IsControlledActorCreative() const = 0;
  virtual bool IsItemId(const std::string &id) const = 0;
  virtual std::string GetDisplayName(const std::string &id) const
  {
    return id;
  }
  virtual int GetMaxCraftableBatch(const URecipeRegistry &recipes,
                                   const RecipeDefinition &recipe) const
  {
    return CanCraftBatch(recipes, recipe, 1, nullptr) ? 1 : 0;
  }
  virtual bool CanCraftBatch(const URecipeRegistry &recipes,
                             const RecipeDefinition &recipe, int batch,
                             std::string *reasonOut) const = 0;
  virtual bool TryCraftBatch(const URecipeRegistry &recipes,
                             const RecipeDefinition &recipe, int batch,
                             std::string *reasonOut) = 0;
};

} // namespace cutum

#endif // IU_CRAFTING_VIEW_MODEL_H
