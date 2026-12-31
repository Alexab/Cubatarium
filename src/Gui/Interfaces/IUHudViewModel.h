#ifndef IU_HUD_VIEW_MODEL_H
#define IU_HUD_VIEW_MODEL_H

#include "Creatures/Stats/CreatureVitals.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include <optional>
#include <string>

namespace cutum
{

struct ItemDefinition;

struct HudDebugSnapshot
{
  bool HasWorld{false};
  std::string WorldName;
  bool HasCamera{false};
  int CoordX{0};
  int CoordY{0};
  int CoordZ{0};
};

struct HudCarryPrompt
{
  enum class BondOffer
  {
    None,
    Feed,
    TellToWait,
    TellToFollow
  };

  int CarryHandCount{0};
  int ThrowChargePercent{0};
  int BowChargePercent{0};
  bool HasTarget{false};
  std::string TargetTypeId;
  int TargetHandsNeeded{0};
  BondOffer Offer{BondOffer::None};
  std::string Feedback;
};

class IUHudViewModel : public IUHotbarViewModel
{
public:
  ~IUHudViewModel() override = default;
  virtual size_t GetActiveHotbarRow() const = 0;
  virtual WorldGameMode GetWorldGameMode() const = 0;
  virtual WorldDifficulty GetWorldDifficulty() const
  {
    return WorldDifficulty::Normal;
  }
  virtual InventoryEntryRef GetHotbarEntryRef(size_t barIndex,
                                              size_t slotIndex) const = 0;
  virtual void BeginDragFromSlot(const SlotAddress &source,
                                 const InventoryEntryRef &entry) = 0;
  virtual std::optional<CreatureVitals> GetControlledVitals() const = 0;
  virtual bool IsControlledHeadSubmerged() const = 0;
  virtual HudDebugSnapshot QueryHudDebugInfo() const = 0;
  virtual HudCarryPrompt QueryHudCarryPrompt() const = 0;
  virtual const ItemDefinition *
  GetHudItemDefinition(const std::string &itemId) const = 0;
};

} // namespace cutum

#endif // IU_HUD_VIEW_MODEL_H
