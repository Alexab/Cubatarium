#ifndef GUI_VIEW_MODELS_H
#define GUI_VIEW_MODELS_H

#include "Gui/Interfaces/IUAnvilViewModel.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUCraftingViewModel.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include <string>

namespace cutum
{

class UWorld;

class UWorldAnvilViewModel final : public IUAnvilViewModel
{
public:
  explicit UWorldAnvilViewModel(UWorld *world = nullptr) : World(world) {}

  void SetWorld(UWorld *world) { World = world; }
  UWorld *GetWorld() const { return World; }

  bool HasActiveWorld() const override { return World != nullptr; }
  AnvilActiveItemSnapshot QueryActiveItem() const override;
  AnvilRepairTarget CaptureRepairTarget() const override;
  std::string ExecuteRepair(const AnvilRepairTarget &target) override;

private:
  UWorld *World{nullptr};
};

class UWorldCraftingViewModel final : public IUCraftingViewModel
{
public:
  explicit UWorldCraftingViewModel(UWorld *world = nullptr) : World(world) {}

  void SetWorld(UWorld *world) { World = world; }
  UWorld *GetWorld() const { return World; }

  bool HasActiveWorld() const override { return World != nullptr; }
  bool HasControlledActor() const override;
  uint64_t GetControlledActorId() const override;
  bool IsControlledActorCreative() const override;
  bool IsItemId(const std::string &id) const override;
  std::string GetDisplayName(const std::string &id) const override;
  int GetMaxCraftableBatch(const URecipeRegistry &recipes,
                           const RecipeDefinition &recipe) const override;
  bool CanCraftBatch(const URecipeRegistry &recipes,
                     const RecipeDefinition &recipe, int batch,
                     std::string *reasonOut) const override;
  bool TryCraftBatch(const URecipeRegistry &recipes,
                     const RecipeDefinition &recipe, int batch,
                     std::string *reasonOut) override;

private:
  UWorld *World{nullptr};
};

class UWorldGenPaletteViewModel final : public IUWorldGenPaletteViewModel
{
public:
  explicit UWorldGenPaletteViewModel(UWorld *world = nullptr) : World(world) {}

  void SetWorld(UWorld *world) { World = world; }
  UWorld *GetWorld() const { return World; }

  bool HasWorld() const override { return World != nullptr; }
  const WorldGenSets &GetWorldGenSets() const override;
  WorldGenSets &GetWorldGenSetsMutable() override;
  void SetWorldGenSets(WorldGenSets sets) override;
  void SaveWorldGenSetsToDisk() override;

private:
  UWorld *World{nullptr};
};

namespace gui_view_models
{

bool IsControlledHeadSubmerged(const UWorld *world);
HudVitalsStatusSnapshot QueryHudVitalsStatus(const UWorld *world);
HudDebugSnapshot QueryHudDebugInfo(const UWorld *world);
HudCarryPrompt QueryHudCarryPrompt(UWorld *world);
const ItemDefinition *FindItemDefinition(const UWorld *world,
                                         const std::string &itemId);
InventoryEntryRef GetActiveHandEntryRef(const UWorld *world);
void ToggleInventorySlotPinned(UWorld *world, size_t slot);
CharacterHoverInfo QueryCharacterHoverInfo(UWorld *world,
                                           const InventoryEntryRef &hover);
bool QueryEquippedToolVisual(const UWorld *world, bool offhand,
                             int &contentsUnits, bool &hasWater);
bool PrepareActiveRowHandDragQa(UWorld *world, size_t bar, size_t slot,
                                size_t &oldBar, size_t &oldSlot,
                                uint64_t &expectedInstanceId);
void RestoreActiveRowHandDragQa(UWorld *world, size_t oldBar, size_t oldSlot);
bool SaveAndVerifyAppearanceQa(UWorld *world, const std::string &usersJsonPath,
                               const HumanAppearance &desired,
                               const std::string &outfit);

} // namespace gui_view_models

} // namespace cutum

#endif // GUI_VIEW_MODELS_H
