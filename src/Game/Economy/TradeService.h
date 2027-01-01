#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Game/Inventory/InventoryTypes.h"
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UCreatureInventory;
class UWorld;

struct TradeOffer
{
  std::string ItemId;
  InventoryEntryKind Kind{InventoryEntryKind::Item};
  int BaseBuyPrice{4};  // coins player pays to buy 1 from NPC
  int BaseSellPrice{2}; // coins NPC pays player for 1
  int Stock{8};
  int MaxStock{8};
};

struct MerchantStockState
{
  std::string RoleId;
  int LastRestockDay{-1};
  int CoinReserve{40};
  std::vector<TradeOffer> Offers;
};

/// World-owned NPC trading & economy service (MP-0 #1 & #6).
/// Uses explicit `(playerId, npcId)` transactions and physical `coin` items.
class UTradeService
{
public:
  static constexpr const char *kCurrencyItemId = "coin";

  /// Builds default trade catalog offers for an NPC role.
  static std::vector<TradeOffer> BuildCatalogForRole(const std::string &roleId);

  /// Computes effective buy price (player buying from NPC) adjusted by faction
  /// reputation (`[-100..+100]`).
  static int ComputeBuyPrice(int basePrice, int reputation) noexcept;

  /// Computes effective sell price (player selling to NPC) adjusted by faction
  /// reputation (`[-100..+100]`).
  static int ComputeSellPrice(int basePrice, int reputation) noexcept;

  /// Returns false when reputation is hostile (`<= -30`).
  static bool CanTradeAtReputation(int reputation) noexcept
  {
    return reputation > -30;
  }

  /// Ensures merchant stock exists and applies daily restock when `currentDay`
  /// advances past `LastRestockDay`.
  MerchantStockState &EnsureMerchantStock(CreatureId npcId,
                                          const std::string &roleId,
                                          int currentDay = 0);

  const MerchantStockState *GetMerchantStock(CreatureId npcId) const noexcept;

  /// Atomic inventory-level Buy transaction (player pays `coin`, receives item).
  bool ExecuteBuy(UCreatureInventory &playerInv, UCreatureInventory &npcInv,
                  CreatureId npcId, const std::string &roleId,
                  size_t offerIndex, int count, int reputation, int currentDay,
                  std::string &outMessage);

  /// Atomic inventory-level Sell transaction (player gives item, receives `coin`).
  bool ExecuteSell(UCreatureInventory &playerInv, UCreatureInventory &npcInv,
                   CreatureId npcId, const std::string &roleId,
                   size_t offerIndex, int count, int reputation, int currentDay,
                   std::string &outMessage);

  /// World-level MP-0 #6 explicit `(playerId, npcId)` trade wrappers.
  bool ExecuteBuyInWorld(UWorld &world, CreatureId playerId, CreatureId npcId,
                         size_t offerIndex, int count, std::string &outMessage);
  bool ExecuteSellInWorld(UWorld &world, CreatureId playerId, CreatureId npcId,
                          size_t offerIndex, int count, std::string &outMessage);
  /// Blacksmith service: repairs the player's active worn item/tool for coin.
  bool RepairActiveItemInWorld(UWorld &world, CreatureId playerId,
                               CreatureId npcId, std::string &outMessage);

  void Clear() { Merchants.clear(); }
  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

private:
  std::unordered_map<CreatureId, MerchantStockState> Merchants;
};

} // namespace cutum
