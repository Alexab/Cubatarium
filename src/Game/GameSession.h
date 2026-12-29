#ifndef GAME_SESSION_H
#define GAME_SESSION_H

#include "Content/ContentTypeRegistry.h"
#include "Content/IUContentCatalog.h"
#include "Game/CharacterSnapshotService.h"
#include "Game/CommandSessionService.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/InventorySessionService.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUGameCommandContext.h"
#include "Gui/Interfaces/IUGuiGameActions.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include "Gui/Interfaces/IUInventoryViewModel.h"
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
                     public IUHotbarViewModel,
                     public IUInventoryViewModel,
                     public IUGameCommandContext,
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
  size_t GetActiveHotbarRow() const;
  std::string_view GetControlledDisplayName() const;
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
                         const InventoryEntryRef &entry)
  {
    Inventory.BeginDragFromSlot(World.get(), source, entry);
  }
  bool IsDragging() const { return Inventory.IsDragging(); }
  const DragState &GetDrag() const { return Inventory.GetDrag(); }
  bool DropOnSlot(const SlotAddress &target, int units = -1);
  void InventoryClick(size_t slot, bool half, bool quick, bool collect);
  void DiscardInventory();
  void DeleteCreativeAssignment()
  {
    Inventory.DeleteCreativeAssignment(World.get());
  }
  void OpenPlayerWindow(int section);
  bool PickBlockUnderCrosshair();
  void SortInventory() { Inventory.SortInventory(World.get()); }
  void RecoverInventory(size_t index = static_cast<size_t>(-1));
  void CancelDrag() { Inventory.CancelDrag(); }
  InventoryEntryRef GetHotbarEntryRef(size_t barIndex, size_t slotIndex) const
  {
    return Inventory.GetHotbarEntryRef(World.get(), barIndex, slotIndex);
  }
  InventoryEntryRef GetArmorEntryRef(size_t armorSlot) const
  {
    return Inventory.GetArmorEntryRef(World.get(), armorSlot);
  }
  InventoryEntryRef GetOffhandEntryRef() const
  {
    return Inventory.GetOffhandEntryRef(World.get());
  }

  std::vector<InventoryGroupView> GetGroups(ContentKind tab) const override;
  std::vector<InventoryEntryView>
  GetEntries(ContentKind tab, const std::string &groupId) const override;
  std::vector<InventoryEntryView> GetEntries(ContentKind tab,
                                             const std::string &groupId,
                                             InventoryMode mode) const;
  bool HasEntries(ContentKind tab, const std::string &groupId,
                  InventoryMode mode) const;
  size_t GetInventorySignature() const override;
  bool CanAssignToHotbar(const InventoryEntryRef &entry, size_t barIndex,
                         size_t slotIndex) const override;
  bool AssignToHotbar(const InventoryEntryRef &entry, size_t barIndex,
                      size_t slotIndex) override;
  bool CanSpawnCreatureByView(const std::string &speciesId) const;
  std::string GetCreatureSpawnBlockedHint(const std::string &speciesId) const;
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
  std::optional<CreatureVitals> GetControlledVitals() const;
  bool ApplyHumanAppearance(const HumanAppearance &,
                            const std::string &) override;

  CommandResult Execute(const std::vector<std::string> &args) override
  {
    return Commands.Execute(args);
  }
  void AddChatLine(const std::string &line) override
  {
    Commands.AddChatLine(line);
  }
  const std::vector<std::string> &GetChatLog() const
  {
    return Commands.GetChatLog();
  }

  UConsoleCommandHistory &GetCommandHistory() { return Commands.GetHistory(); }
  const UConsoleCommandHistory &GetCommandHistory() const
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
