#pragma once

#include "Creatures/Core/NpcProfile.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cutum
{

struct NpcTradeOfferView
{
  size_t Index{0};
  std::string ItemId;
  std::string DisplayName;
  int BuyPrice{0};
  int SellPrice{0};
  int Stock{0};
  int PlayerOwned{0};
};

struct NpcInteractionSnapshot
{
  bool Valid{false};
  uint64_t NpcId{0};
  std::string DisplayName;
  std::string RoleId;
  std::string FactionName;
  int Reputation{0};
  std::string GreetingAndRumor;
  int PlayerCoins{0};
  bool CanTrade{false};
  bool CanRepair{false};
  int RepairCostCoins{0};
  bool IsPlayerCompanion{false};
  bool CanRecruit{false};
  CompanionOrder CurrentOrder{CompanionOrder::Follow};
  bool CombatAssist{true};
  std::vector<NpcTradeOfferView> Offers;
};

/// Decoupled ViewModel for UNpcInteractionScreen (MP-0 #6: zero World.h in Gui).
class IUNpcInteractionViewModel
{
public:
  virtual ~IUNpcInteractionViewModel() = default;
  virtual bool HasActiveTarget() const = 0;
  virtual NpcInteractionSnapshot QuerySnapshot() const = 0;
  virtual std::string BuyOffer(size_t offerIndex, int count = 1) = 0;
  virtual std::string SellOffer(size_t offerIndex, int count = 1) = 0;
  virtual std::string RepairActiveItem() { return "Unavailable"; }
  virtual std::string GiveHeldGift() = 0;
  virtual std::string RecruitCompanion() = 0;
  virtual std::string SetCompanionOrder(CompanionOrder order) = 0;
  virtual std::string ToggleCombatAssist() = 0;
  virtual void RequestClose() = 0;
};

} // namespace cutum
