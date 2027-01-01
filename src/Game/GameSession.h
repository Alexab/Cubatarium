#ifndef GAME_SESSION_H
#define GAME_SESSION_H

#include "Content/ContentTypeRegistry.h"
#include "Content/IUContentCatalog.h"
#include "Game/CharacterSnapshotService.h"
#include "Game/CommandSessionService.h"
#include "Game/GuiViewModels.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/InventorySessionService.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUConsoleSession.h"
#include "Gui/Interfaces/IUGuiGameActions.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Interfaces/IUPaletteSession.h"
#include "Gui/Interfaces/IUPlayerWindowSession.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutum
{

class UApplication;
class UWorld;
class IUGameContent;

class UGameSession : public IUGuiGameActions,
                     public IUHudViewModel,
                     public IUPaletteSession,
                     public IUPlayerWindowSession,
                     public IUConsoleSession,
                     public IUCharacterStatsViewModel
{
public:
  UGameSession(UApplication *application, std::shared_ptr<UWorld> world);

  void InitializeCatalog(const std::string &typesJsonPath,
                         const IUGameContent &content);
  void ReindexBlockCatalog(const IUGameContent &content);
  void RegisterCommands();

  UCommandRegistry &GetCommandRegistry() { return Commands.GetRegistry(); }
  std::shared_ptr<UWorld> GetWorld() const { return World; }
  UContentTypeRegistry &GetContentCatalog() { return ContentCatalog; }
  IUContentCatalog &AsContentCatalog() { return ContentCatalog; }

  void LoadLastWorld() override;
  void ResumeGame() override;
  void OpenLoadWorld() override;
  void OpenNewWorld() override;
  void QuitApplication() override;
  void OpenSettings() override;
  void OpenWorldSettings() override;
  bool HasPausedSession() const override;
  int GetHotbarCountSetting() const override;
  void SetHotbarCountSetting(int count) override;

  size_t GetBarCount() const override;
  std::array<HotbarSlotView, 10> GetBarSlots(size_t barIndex) const override;
  size_t GetActiveHotbarRow() const override;
  std::string_view GetControlledDisplayName() const override;
  size_t GetSelectedSlot(size_t barIndex) const override;
  void SelectSlot(size_t barIndex, size_t slotIndex) override;
  bool AssignSlot(size_t barIndex, size_t slotIndex,
                  const InventoryEntryRef &entry) override;
  void BeginPendingAssignment(const InventoryEntryRef &entry) override
  {
    Inventory.BeginPendingAssignment(entry);
  }
  bool HasPendingAssignment() const override
  {
    return Inventory.HasPendingAssignment();
  }
  bool ApplyPendingAssignment(size_t barIndex, size_t slotIndex) override;
  void ClearPendingAssignment() override
  {
    Inventory.ClearPendingAssignment();
  }

  bool OnPrimaryHotbarKey(int slotIndex);
  void BeginDragFromSlot(const SlotAddress &source,
                         const InventoryEntryRef &entry) override
  {
    Inventory.BeginDragFromSlot(World.get(), source, entry);
  }
  bool IsDragging() const override { return Inventory.IsDragging(); }
  const DragState &GetDrag() const { return Inventory.GetDrag(); }
  const DragState *GetActiveDrag() const override
  {
    return &Inventory.GetDrag();
  }
  bool DropOnSlot(const SlotAddress &target, int units = -1) override;
  void InventoryClick(size_t slot, bool half, bool quick,
                      bool collect) override;
  void DiscardInventory() override;
  void DeleteCreativeAssignment() override
  {
    Inventory.DeleteCreativeAssignment(World.get());
  }
  void OpenPlayerWindow(int section) override;
  bool PickBlockUnderCrosshair();
  void SortInventory() override { Inventory.SortInventory(World.get()); }
  void RecoverInventory(size_t index = static_cast<size_t>(-1)) override;
  void CancelDrag() override { Inventory.CancelDrag(); }
  InventoryEntryRef GetHotbarEntryRef(size_t barIndex,
                                      size_t slotIndex) const override
  {
    return Inventory.GetHotbarEntryRef(World.get(), barIndex, slotIndex);
  }
  InventoryEntryRef GetArmorEntryRef(size_t armorSlot) const override
  {
    return Inventory.GetArmorEntryRef(World.get(), armorSlot);
  }
  InventoryEntryRef GetOffhandEntryRef() const override
  {
    return Inventory.GetOffhandEntryRef(World.get());
  }
  InventoryEntryRef GetActiveHandEntryRef() const override
  {
    return gui_view_models::GetActiveHandEntryRef(World.get());
  }
  void ToggleInventorySlotPinned(size_t slot) override
  {
    gui_view_models::ToggleInventorySlotPinned(World.get(), slot);
  }
  CharacterHoverInfo
  QueryCharacterHoverInfo(const InventoryEntryRef &hover) const override
  {
    return gui_view_models::QueryCharacterHoverInfo(World.get(), hover);
  }
  bool QueryEquippedToolVisual(bool offhand, int &contentsUnits,
                               bool &hasWater) const override
  {
    return gui_view_models::QueryEquippedToolVisual(World.get(), offhand,
                                                    contentsUnits, hasWater);
  }
  bool PrepareActiveRowHandDragQa(size_t bar, size_t slot, size_t &oldBar,
                                  size_t &oldSlot,
                                  uint64_t &expectedInstanceId) override
  {
    return gui_view_models::PrepareActiveRowHandDragQa(
        World.get(), bar, slot, oldBar, oldSlot, expectedInstanceId);
  }
  void RestoreActiveRowHandDragQa(size_t oldBar, size_t oldSlot) override
  {
    gui_view_models::RestoreActiveRowHandDragQa(World.get(), oldBar, oldSlot);
  }
  bool SaveAndVerifyAppearanceQa(const std::string &usersJsonPath,
                                 const HumanAppearance &desired,
                                 const std::string &outfit) const override
  {
    return gui_view_models::SaveAndVerifyAppearanceQa(
        World.get(), usersJsonPath, desired, outfit);
  }

  std::vector<InventoryGroupView> GetGroups(ContentKind tab) const override;
  std::vector<InventoryEntryView>
  GetEntries(ContentKind tab, const std::string &groupId) const override;
  std::vector<InventoryEntryView> GetEntries(ContentKind tab,
                                             const std::string &groupId,
                                             InventoryMode mode) const override;
  bool HasEntries(ContentKind tab, const std::string &groupId,
                  InventoryMode mode) const override;
  size_t GetInventorySignature() const override;
  bool CanAssignToHotbar(const InventoryEntryRef &entry, size_t barIndex,
                         size_t slotIndex) const override;
  bool AssignToHotbar(const InventoryEntryRef &entry, size_t barIndex,
                      size_t slotIndex) override;
  bool CanSpawnCreatureByView(const std::string &speciesId) const override;
  std::string
  GetCreatureSpawnBlockedHint(const std::string &speciesId) const override;
  const ItemDefinition *
  GetPaletteItemDefinition(const std::string &itemId) const override
  {
    return gui_view_models::FindItemDefinition(World.get(), itemId);
  }
  InventoryMode GetInventoryMode() const override;
  void SetCheatCreativeInventory(bool enabled)
  {
    CheatCreativeInventory = enabled;
  }
  bool GetCheatCreativeInventory() const { return CheatCreativeInventory; }
  void SyncToWorldGameMode(WorldGameMode mode);
  void SyncToWorldDifficulty(WorldDifficulty difficulty);
  WorldGameMode GetWorldGameMode() const override;
  WorldDifficulty GetWorldDifficulty() const override;
  CharacterStatsSnapshot GetCharacterStatsSnapshot() const override;
  CharacterLookSnapshot GetCharacterLookSnapshot() const override;
  CharacterPageSnapshot GetCharacterPageSnapshot(size_t start,
                                                 size_t count) const override;
  size_t GetCharacterRecoveryCount() const override;
  std::optional<CreatureVitals> GetControlledVitals() const override;
  HudVitalsStatusSnapshot QueryHudVitalsStatus() const override
  {
    return gui_view_models::QueryHudVitalsStatus(World.get());
  }
  bool IsControlledHeadSubmerged() const override
  {
    return gui_view_models::IsControlledHeadSubmerged(World.get());
  }
  HudDebugSnapshot QueryHudDebugInfo() const override
  {
    return gui_view_models::QueryHudDebugInfo(World.get());
  }
  HudCarryPrompt QueryHudCarryPrompt() const override
  {
    return gui_view_models::QueryHudCarryPrompt(World.get());
  }
  const ItemDefinition *
  GetHudItemDefinition(const std::string &itemId) const override
  {
    return gui_view_models::FindItemDefinition(World.get(), itemId);
  }
  bool ApplyHumanAppearance(const HumanAppearance &,
                            const std::string &) override;

  CommandCallerRights GetCommandCallerRights() const;
  bool CanExecuteCommand(CommandPermission perm) const;

  CommandResult Execute(const std::vector<std::string> &args) override
  {
    return Commands.Execute(args, GetCommandCallerRights());
  }
  CommandResult ExecuteCommandLine(const std::string &line) override
  {
    return Commands.GetRegistry().ExecuteLine(line, GetCommandCallerRights());
  }
  void SubmitChatOrCommand(const std::string &rawLine) override;
  std::vector<std::string>
  CompleteCommand(const std::string &line) const override;
  void AddChatLine(const std::string &line) override
  {
    Commands.AddChatLine(line, ChatLineKind::System);
  }
  void AddChatLine(const std::string &line, ChatLineKind kind)
  {
    Commands.AddChatLine(line, kind);
  }
  void ClearChatLog() { Commands.ClearChatLog(); }
  const std::vector<std::string> &GetChatLog() const override
  {
    return Commands.GetChatLog();
  }
  const ChatEntryMeta *GetChatMeta() const override
  {
    return Commands.GetChatMeta();
  }
  size_t GetChatMetaCount() const override
  {
    return Commands.GetChatLog().size();
  }

  UConsoleCommandHistory &GetCommandHistory() override
  {
    return Commands.GetHistory();
  }
  const UConsoleCommandHistory &GetCommandHistory() const override
  {
    return Commands.GetHistory();
  }
  void InitCommandHistory(const std::filesystem::path &filePath)
  {
    Commands.InitHistory(filePath);
  }
  void SaveCommandHistory() { Commands.SaveHistory(); }

private:
  SessionFeedbackSink MakeFeedbackSink() const;

  UApplication *Application;
  std::shared_ptr<UWorld> World;
  UContentTypeRegistry ContentCatalog;
  UInventorySessionService Inventory;
  UCommandSessionService Commands;
  bool CheatCreativeInventory{false};
  WorldGameMode ActiveWorldGameMode{WorldGameMode::Creative};
  WorldDifficulty ActiveWorldDifficulty{WorldDifficulty::Normal};
};

} // namespace cutum

#endif
