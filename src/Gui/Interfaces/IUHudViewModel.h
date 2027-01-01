#ifndef IU_HUD_VIEW_MODEL_H
#define IU_HUD_VIEW_MODEL_H

#include "Creatures/Stats/CreatureVitals.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include <array>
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

struct HudStatusEffectEntry
{
  std::array<char, 24> Id{};
  int Stacks{0};
  float RemainingSec{0.f};
  bool Harmful{true};
};

struct HudVitalsStatusSnapshot
{
  static constexpr size_t kMaxEffects = 6;
  std::array<HudStatusEffectEntry, kMaxEffects> Effects{};
  size_t EffectCount{0};
  bool WellFedRegen{false};
  std::array<char, 32> PlayerName{};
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
  virtual HudVitalsStatusSnapshot QueryHudVitalsStatus() const { return {}; }
  virtual bool IsControlledHeadSubmerged() const = 0;
  virtual HudDebugSnapshot QueryHudDebugInfo() const = 0;
  virtual HudCarryPrompt QueryHudCarryPrompt() const = 0;
  virtual const ItemDefinition *
  GetHudItemDefinition(const std::string &itemId) const = 0;
};

} // namespace cutum

#endif // IU_HUD_VIEW_MODEL_H
