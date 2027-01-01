#ifndef GUI_VIEW_MODELS_H
#define GUI_VIEW_MODELS_H

#include "Gui/Interfaces/IUAnvilViewModel.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUChestViewModel.h"
#include "Gui/Interfaces/IUCraftingViewModel.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Interfaces/IUNpcInteractionViewModel.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include <functional>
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

class UWorldNpcInteractionViewModel final : public IUNpcInteractionViewModel
{
public:
  explicit UWorldNpcInteractionViewModel(UWorld *world = nullptr)
      : World(world)
  {
  }

  void SetWorld(UWorld *world) { World = world; }
  UWorld *GetWorld() const { return World; }
  void SetSessionTargets(uint64_t playerId, uint64_t npcId)
  {
    PlayerId = playerId;
    TargetNpcId = npcId;
  }
  void ReleaseDialog();
  void SetOnRequestClose(std::function<void()> cb) { OnClose = std::move(cb); }

  bool HasActiveTarget() const override;
  NpcInteractionSnapshot QuerySnapshot() const override;
  std::string BuyOffer(size_t offerIndex, int count = 1) override;
  std::string SellOffer(size_t offerIndex, int count = 1) override;
  std::string RepairActiveItem() override;
  std::string GiveHeldGift() override;
  std::string RecruitCompanion() override;
  std::string SetCompanionOrder(CompanionOrder order) override;
  std::string ToggleCombatAssist() override;
  void RequestClose() override;

private:
  UWorld *World{nullptr};
  uint64_t PlayerId{0};
  uint64_t TargetNpcId{0};
  std::function<void()> OnClose;
};

class UWorldChestViewModel final : public IUChestViewModel
{
public:
  explicit UWorldChestViewModel(UWorld *world = nullptr) : World(world) {}

  void SetWorld(UWorld *world) { World = world; }
  UWorld *GetWorld() const { return World; }
  bool OpenSession(uint64_t playerId, const glm::ivec3 &chestPos);
  void ReleaseLock();
  void SetOnRequestClose(std::function<void()> cb) { OnClose = std::move(cb); }

  bool HasActiveChest() const override;
  ChestScreenSnapshot QuerySnapshot() const override;
  std::string TakeSlot(size_t slotIndex, int count = 64) override;
  std::string DepositHeldItem() override;
  std::string TakeAll() override;
  void RequestClose() override;

private:
  UWorld *World{nullptr};
  uint64_t PlayerId{0};
  glm::ivec3 ChestPos{0};
  bool Active{false};
  std::function<void()> OnClose;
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
