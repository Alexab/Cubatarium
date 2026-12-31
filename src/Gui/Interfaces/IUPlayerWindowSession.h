#ifndef IU_PLAYER_WINDOW_SESSION_H
#define IU_PLAYER_WINDOW_SESSION_H

#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include <array>
#include <cstddef>
#include <string_view>

namespace cutum
{

class IUPlayerWindowSession
{
public:
  virtual ~IUPlayerWindowSession() = default;
  virtual size_t GetActiveHotbarRow() const = 0;
  virtual std::array<HotbarSlotView, 10>
  GetBarSlots(size_t barIndex) const = 0;
  virtual void SelectSlot(size_t barIndex, size_t slotIndex) = 0;
  virtual bool ApplyPendingAssignment(size_t barIndex, size_t slotIndex) = 0;
  virtual InventoryEntryRef GetHotbarEntryRef(size_t barIndex,
                                              size_t slotIndex) const = 0;
  virtual void BeginDragFromSlot(const SlotAddress &source,
                                 const InventoryEntryRef &entry) = 0;
  virtual void OpenPlayerWindow(int section) = 0;
  virtual std::string_view GetControlledDisplayName() const = 0;
  virtual WorldGameMode GetWorldGameMode() const = 0;
};

} // namespace cutum

#endif // IU_PLAYER_WINDOW_SESSION_H
