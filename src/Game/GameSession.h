#ifndef GAME_SESSION_H
#define GAME_SESSION_H

#include "Commands/CommandRegistry.h"
#include "Console/ConsoleCommandHistory.h"
#include "Content/ContentTypeRegistry.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Content/IUContentCatalog.h"
#include "Gui/Interfaces/IUGameCommandContext.h"
#include "Gui/Interfaces/IUGuiGameActions.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include "Gui/Interfaces/IUInventoryViewModel.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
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

  UCommandRegistry &GetCommandRegistry() { return UCommandRegistry; }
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
  // Use immediately on the UI thread. The creature or catalog owns the text.
  std::string_view GetControlledDisplayName() const;
  size_t GetSelectedSlot(size_t barIndex) const override;
  void SelectSlot(size_t barIndex, size_t slotIndex) override;
  bool AssignSlot(size_t barIndex, size_t slotIndex,
                  const InventoryEntryRef &entry) override;
  void BeginPendingAssignment(const InventoryEntryRef &entry) override;
  bool HasPendingAssignment() const override;
  bool ApplyPendingAssignment(size_t barIndex, size_t slotIndex) override;
  void ClearPendingAssignment() override;

  bool OnPrimaryHotbarKey(int slotIndex);
  void BeginDragFromSlot(const SlotAddress &source,
                         const InventoryEntryRef &entry);
  bool IsDragging() const;
  const DragState &GetDrag() const { return Drag; }
  bool DropOnSlot(const SlotAddress &target, int units = -1);
  void InventoryClick(size_t slot, bool half, bool quick, bool collect);
  void DiscardInventory();
  void DeleteCreativeAssignment();
  void OpenPlayerWindow(int section);
  bool PickBlockUnderCrosshair();
  void SortInventory();
  void RecoverInventory(size_t index = static_cast<size_t>(-1));
  void CancelDrag();
  InventoryEntryRef GetHotbarEntryRef(size_t barIndex, size_t slotIndex) const;
  InventoryEntryRef GetArmorEntryRef(size_t armorSlot) const;
  InventoryEntryRef GetOffhandEntryRef() const;

  std::vector<InventoryGroupView> GetGroups(ContentKind tab) const override;
  std::vector<InventoryEntryView>
  GetEntries(ContentKind tab, const std::string &groupId) const override;
  std::vector<InventoryEntryView> GetEntries(ContentKind tab,
                                             const std::string &groupId,
                                             InventoryMode mode) const;
  bool HasEntries(ContentKind tab, const std::string &groupId,
                  InventoryMode mode) const;
  /// Cheap change signature of the controlled creature's storage, for
  /// per-frame UI caches (e.g. owned-group emptiness). 0 when no creature.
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
  CharacterPageSnapshot GetCharacterPageSnapshot(size_t start, size_t count) const override;
  size_t GetCharacterRecoveryCount() const override;
  std::optional<CreatureVitals> GetControlledVitals() const;
  bool ApplyHumanAppearance(const HumanAppearance &,
                            const std::string &) override;

  CommandResult Execute(const std::vector<std::string> &args) override;
  void AddChatLine(const std::string &line) override;
  const std::vector<std::string> &GetChatLog() const { return ChatLog; }

  UConsoleCommandHistory &GetCommandHistory() { return CommandHistory; }
  const UConsoleCommandHistory &GetCommandHistory() const
  {
    return CommandHistory;
  }
  void InitCommandHistory(const std::filesystem::path &filePath);
  void SaveCommandHistory();

private:
  std::vector<InventoryGroupView> GetGroups(ContentKind tab,
                                            InventoryMode mode) const;

  UApplication *Application;
  std::shared_ptr<UWorld> World;
  UCommandRegistry UCommandRegistry;
  UContentTypeRegistry ContentCatalog;
  std::vector<std::string> ChatLog;
  UConsoleCommandHistory CommandHistory;
  bool CheatCreativeInventory{false};
  WorldGameMode ActiveWorldGameMode{WorldGameMode::Creative};
  WorldDifficulty ActiveWorldDifficulty{WorldDifficulty::Normal};
  std::optional<InventoryEntryRef> PendingAssignment;
  DragState Drag;
};

} // namespace cutum

#endif
