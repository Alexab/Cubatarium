#ifndef INVENTORY_SESSION_SERVICE_H
#define INVENTORY_SESSION_SERVICE_H

#include "Content/ContentTypeRegistry.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include "Gui/Interfaces/IUInventoryViewModel.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace cutum
{

class UWorld;

struct SessionFeedbackSink
{
  void (*Show)(void *, const std::string &, float){nullptr};
  void *Context{nullptr};

  void Emit(const std::string &message, float seconds = 2.f) const
  {
    if (Show)
    {
      Show(Context, message, seconds);
    }
  }
};

/// Hotbar slots, drag/drop transfers, inventory actions, and catalog/owned
/// queries for the active controlled creature (extracted from UGameSession).
class UInventorySessionService
{
public:
  size_t GetBarCount(UWorld *world, int hotbarCountSetting) const;
  std::array<HotbarSlotView, 10> GetBarSlots(UWorld *world,
                                             size_t barIndex) const;
  size_t GetActiveHotbarRow(const UWorld *world) const;
  size_t GetSelectedSlot(const UWorld *world, size_t barIndex) const;
  void SelectSlot(UWorld *world, size_t barIndex, size_t slotIndex) const;
  bool AssignSlot(UWorld *world, int hotbarCountSetting, InventoryMode mode,
                  size_t barIndex, size_t slotIndex,
                  const InventoryEntryRef &entry,
                  const SessionFeedbackSink &feedback) const;

  void BeginPendingAssignment(const InventoryEntryRef &entry);
  bool HasPendingAssignment() const;
  bool ApplyPendingAssignment(UWorld *world, int hotbarCountSetting,
                              InventoryMode mode, WorldGameMode gameMode,
                              const UContentTypeRegistry &catalog,
                              size_t barIndex, size_t slotIndex,
                              const SessionFeedbackSink &feedback);
  void ClearPendingAssignment();

  bool OnPrimaryHotbarKey(UWorld *world, int hotbarCountSetting,
                          InventoryMode mode, WorldGameMode gameMode,
                          const UContentTypeRegistry &catalog, int slotIndex,
                          const SessionFeedbackSink &feedback);

  InventoryEntryRef GetHotbarEntryRef(const UWorld *world, size_t barIndex,
                                      size_t slotIndex) const;
  InventoryEntryRef GetArmorEntryRef(const UWorld *world,
                                     size_t armorSlot) const;
  InventoryEntryRef GetOffhandEntryRef(const UWorld *world) const;

  void BeginDragFromSlot(UWorld *world, const SlotAddress &source,
                         const InventoryEntryRef &entry);
  bool IsDragging() const noexcept { return Drag.Active; }
  const DragState &GetDrag() const noexcept { return Drag; }
  void CancelDrag() noexcept { Drag = DragState{}; }

  bool DropOnSlot(UWorld *world, const SlotAddress &target, int units,
                  const SessionFeedbackSink &feedback);
  void InventoryClick(UWorld *world, size_t slot, bool half, bool quick,
                      bool collect, const SessionFeedbackSink &feedback);
  void DeleteCreativeAssignment(UWorld *world);
  bool PickBlockUnderCrosshair(UWorld *world,
                               const SessionFeedbackSink &feedback) const;
  void DiscardInventory(UWorld *world, const SessionFeedbackSink &feedback);
  void SortInventory(UWorld *world);
  void RecoverInventory(UWorld *world, size_t index,
                        const SessionFeedbackSink &feedback);

  // Catalog queries and validation (implemented in InventoryCatalogService.cpp)
  std::vector<InventoryGroupView>
  GetGroups(const UContentTypeRegistry &catalog, ContentKind tab,
            InventoryMode mode) const;
  size_t GetInventorySignature(const UWorld *world) const;
  bool HasEntries(const UWorld *world, const UContentTypeRegistry &catalog,
                  ContentKind tab, const std::string &groupId,
                  InventoryMode mode) const;
  std::vector<InventoryEntryView>
  GetEntries(const UWorld *world, const UContentTypeRegistry &catalog,
             ContentKind tab, const std::string &groupId,
             InventoryMode mode) const;
  bool CanAssignToHotbar(const UWorld *world,
                         const UContentTypeRegistry &catalog,
                         int hotbarCountSetting, InventoryMode mode,
                         WorldGameMode gameMode,
                         const InventoryEntryRef &entry, size_t barIndex,
                         size_t slotIndex) const;

private:
  std::optional<InventoryEntryRef> PendingAssignment;
  DragState Drag;
};

} // namespace cutum

#endif // INVENTORY_SESSION_SERVICE_H
