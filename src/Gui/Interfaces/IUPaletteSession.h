#ifndef IU_PALETTE_SESSION_H
#define IU_PALETTE_SESSION_H

#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include "Gui/Interfaces/IUInventoryViewModel.h"
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace cutum
{

struct ItemDefinition;

class IUPaletteSession : public IUInventoryViewModel
{
public:
  ~IUPaletteSession() override = default;
  using IUInventoryViewModel::GetEntries;
  virtual std::vector<InventoryEntryView>
  GetEntries(ContentKind tab, const std::string &groupId,
             InventoryMode mode) const = 0;
  virtual bool HasEntries(ContentKind tab, const std::string &groupId,
                          InventoryMode mode) const = 0;
  virtual size_t GetInventorySignature() const = 0;
  virtual size_t GetActiveHotbarRow() const = 0;
  virtual std::array<HotbarSlotView, 10>
  GetBarSlots(size_t barIndex) const = 0;
  virtual size_t GetSelectedSlot(size_t barIndex) const = 0;
  virtual void SelectSlot(size_t barIndex, size_t slotIndex) = 0;
  virtual void BeginPendingAssignment(const InventoryEntryRef &entry) = 0;
  virtual bool ApplyPendingAssignment(size_t barIndex, size_t slotIndex) = 0;
  virtual void ClearPendingAssignment() = 0;
  virtual InventoryEntryRef GetHotbarEntryRef(size_t barIndex,
                                              size_t slotIndex) const = 0;
  virtual void BeginDragFromSlot(const SlotAddress &source,
                                 const InventoryEntryRef &entry) = 0;
  virtual void OpenPlayerWindow(int section) = 0;
  virtual bool CanSpawnCreatureByView(const std::string &speciesId) const = 0;
  virtual std::string
  GetCreatureSpawnBlockedHint(const std::string &speciesId) const = 0;
  virtual const ItemDefinition *
  GetPaletteItemDefinition(const std::string &itemId) const = 0;
};

} // namespace cutum

#endif // IU_PALETTE_SESSION_H
