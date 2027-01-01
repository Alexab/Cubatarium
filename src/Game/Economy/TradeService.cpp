#include "Game/Economy/TradeService.h"
#include "Creatures/Core/CreatureInventory.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace cutum
{

std::vector<TradeOffer>
UTradeService::BuildCatalogForRole(const std::string &roleId)
{
  auto item = [](const char *id, int buy, int sell, int stock) -> TradeOffer
  { return TradeOffer{id, InventoryEntryKind::Item, buy, sell, stock, stock}; };
  auto blk = [](const char *id, int buy, int sell, int stock) -> TradeOffer
  { return TradeOffer{id, InventoryEntryKind::Block, buy, sell, stock, stock}; };

  if (roleId == "wandering_trader")
  {
    return {
        item("iron_sword", 18, 9, 2),
        item("wood_bow", 12, 6, 2),
        item("arrow", 1, 1, 32),
        item("fishing_rod", 10, 5, 3),
        item("cooked_fish", 4, 2, 8),
        item("leather_chest", 14, 7, 2),
    };
  }
  if (roleId == "trader")
  {
    return {
        item("bread", 3, 1, 12),
        item("cooked_meat", 5, 2, 8),
        item("cooked_fish", 4, 2, 8),
        item("fishing_rod", 9, 4, 3),
        item("wood_torch", 2, 1, 16),
        item("cord", 3, 1, 12),
    };
  }
  if (roleId == "farmer")
  {
    return {
        item("bread", 2, 1, 16),
        item("grain", 2, 1, 20),
        item("seeds", 1, 1, 24),
        item("apple", 2, 1, 12),
    };
  }
  if (roleId == "shepherd")
  {
    return {
        item("wool", 3, 2, 16),
        item("raw_meat", 3, 2, 10),
        item("cord", 3, 1, 10),
        item("shears", 8, 4, 2),
    };
  }
  if (roleId == "blacksmith")
  {
    return {
        item("iron_sword", 16, 8, 3),
        item("iron_pickaxe", 15, 7, 3),
        item("iron_axe", 14, 7, 3),
        item("iron_shield", 16, 8, 2),
        item("iron_ingot", 6, 3, 12),
    };
  }
  if (roleId == "fisherman")
  {
    return {
        item("raw_fish", 3, 2, 14),
        item("cooked_fish", 5, 3, 10),
        item("fishing_rod", 8, 4, 3),
        item("cord", 3, 1, 10),
    };
  }
  if (roleId == "hunter")
  {
    return {
        item("raw_meat", 3, 2, 12),
        item("cooked_meat", 5, 3, 8),
        item("leather", 4, 2, 10),
        item("arrow", 1, 1, 24),
    };
  }
  if (roleId == "woodcutter")
  {
    return {
        blk("wood", 2, 1, 32),
        item("stick", 1, 1, 32),
        item("charcoal", 3, 1, 16),
        item("stone_axe", 7, 3, 3),
    };
  }
  if (roleId == "miner")
  {
    return {
        blk("stone", 2, 1, 32),
        item("coal", 3, 1, 20),
        item("iron_ingot", 6, 3, 10),
        item("stone_pickaxe", 7, 3, 3),
    };
  }
  return {
      item("bread", 3, 1, 8),
      item("apple", 2, 1, 8),
      item("wood_torch", 2, 1, 12),
  };
}

int UTradeService::ComputeBuyPrice(int basePrice, int reputation) noexcept
{
  float mult = 1.0f;
  if (reputation >= 50)
    mult = 0.75f;
  else if (reputation >= 15)
    mult = 0.90f;
  else if (reputation <= -15)
    mult = 1.30f;
  return std::max(1, static_cast<int>(std::lround(basePrice * mult)));
}

int UTradeService::ComputeSellPrice(int basePrice, int reputation) noexcept
{
  float mult = 1.0f;
  if (reputation >= 50)
    mult = 1.15f;
  else if (reputation >= 15)
    mult = 1.05f;
  else if (reputation <= -15)
    mult = 0.75f;
  return std::max(1, static_cast<int>(std::lround(basePrice * mult)));
}

MerchantStockState &
UTradeService::EnsureMerchantStock(CreatureId npcId, const std::string &roleId,
                                   int currentDay)
{
  auto [it, inserted] = Merchants.try_emplace(npcId);
  auto &state = it->second;
  if (inserted || state.RoleId != roleId || state.Offers.empty())
  {
    state.RoleId = roleId;
    state.Offers = BuildCatalogForRole(roleId);
    state.LastRestockDay = currentDay;
    state.CoinReserve = (roleId == "trader" || roleId == "wandering_trader" ||
                         roleId == "blacksmith")
                            ? 80
                            : 40;
  }
  else if (currentDay > state.LastRestockDay)
  {
    for (auto &offer : state.Offers)
      offer.Stock = offer.MaxStock;
    const int minReserve =
        (roleId == "trader" || roleId == "wandering_trader" ||
         roleId == "blacksmith")
            ? 80
            : 40;
    state.CoinReserve = std::max(state.CoinReserve, minReserve);
    state.LastRestockDay = currentDay;
  }
  return state;
}

const MerchantStockState *
UTradeService::GetMerchantStock(CreatureId npcId) const noexcept
{
  const auto it = Merchants.find(npcId);
  return it == Merchants.end() ? nullptr : &it->second;
}

bool UTradeService::ExecuteBuy(UCreatureInventory &playerInv,
                               UCreatureInventory &npcInv, CreatureId npcId,
                               const std::string &roleId, size_t offerIndex,
                               int count, int reputation, int currentDay,
                               std::string &outMessage)
{
  if (!CanTradeAtReputation(reputation))
  {
    outMessage = "Refuses to trade (hostile)";
    return false;
  }
  if (count <= 0)
  {
    outMessage = "Invalid trade quantity";
    return false;
  }
  auto &stock = EnsureMerchantStock(npcId, roleId, currentDay);
  if (offerIndex >= stock.Offers.size())
  {
    outMessage = "Offer unavailable";
    return false;
  }
  auto &offer = stock.Offers[offerIndex];
  if (offer.Stock < count)
  {
    outMessage = "Out of stock";
    return false;
  }
  const int unitPrice = ComputeBuyPrice(offer.BaseBuyPrice, reputation);
  const int totalCost = unitPrice * count;
  if (playerInv.Count(InventoryEntryKind::Item, kCurrencyItemId) < totalCost)
  {
    outMessage = "Not enough coins";
    return false;
  }

  // Atomic trial copy so inventory overflow never loses coins.
  UCreatureInventory playerTrial = playerInv;
  if (!playerTrial.Consume(InventoryEntryKind::Item, kCurrencyItemId, totalCost))
  {
    outMessage = "Not enough coins";
    return false;
  }
  InventoryEntryRef bought;
  bought.kind = offer.Kind;
  bought.Id = offer.ItemId;
  bought.count = count;
  bought.empty = false;
  const auto res = playerTrial.Insert(bought);
  if (res.remainder > 0)
  {
    outMessage = "Inventory full";
    return false;
  }

  playerInv = std::move(playerTrial);
  InventoryEntryRef coins;
  coins.kind = InventoryEntryKind::Item;
  coins.Id = kCurrencyItemId;
  coins.count = totalCost;
  coins.empty = false;
  npcInv.Insert(coins);
  stock.CoinReserve += totalCost;
  offer.Stock -= count;
  outMessage = "Bought " + std::to_string(count) + "x " + offer.ItemId +
               " for " + std::to_string(totalCost) + " coin";
  return true;
}

bool UTradeService::ExecuteSell(UCreatureInventory &playerInv,
                                UCreatureInventory &npcInv, CreatureId npcId,
                                const std::string &roleId, size_t offerIndex,
                                int count, int reputation, int currentDay,
                                std::string &outMessage)
{
  if (!CanTradeAtReputation(reputation))
  {
    outMessage = "Refuses to trade (hostile)";
    return false;
  }
  if (count <= 0)
  {
    outMessage = "Invalid trade quantity";
    return false;
  }
  auto &stock = EnsureMerchantStock(npcId, roleId, currentDay);
  if (offerIndex >= stock.Offers.size())
  {
    outMessage = "Offer unavailable";
    return false;
  }
  auto &offer = stock.Offers[offerIndex];
  if (playerInv.Count(offer.Kind, offer.ItemId) < count)
  {
    outMessage = "Not enough items to sell";
    return false;
  }
  const int unitPrice = ComputeSellPrice(offer.BaseSellPrice, reputation);
  const int totalGain = unitPrice * count;
  const int npcHeldCoins =
      npcInv.Count(InventoryEntryKind::Item, kCurrencyItemId);
  if (npcHeldCoins + stock.CoinReserve < totalGain)
  {
    outMessage = "Merchant has not enough coins";
    return false;
  }

  UCreatureInventory playerTrial = playerInv;
  if (!playerTrial.Consume(offer.Kind, offer.ItemId, count))
  {
    outMessage = "Not enough items to sell";
    return false;
  }
  InventoryEntryRef payout;
  payout.kind = InventoryEntryKind::Item;
  payout.Id = kCurrencyItemId;
  payout.count = totalGain;
  payout.empty = false;
  const auto res = playerTrial.Insert(payout);
  if (res.remainder > 0)
  {
    outMessage = "Inventory full";
    return false;
  }

  const int fromNpcInv = std::min(npcHeldCoins, totalGain);
  if (fromNpcInv > 0)
    npcInv.Consume(InventoryEntryKind::Item, kCurrencyItemId, fromNpcInv);
  stock.CoinReserve = std::max(0, stock.CoinReserve - (totalGain - fromNpcInv));

  playerInv = std::move(playerTrial);
  InventoryEntryRef received;
  received.kind = offer.Kind;
  received.Id = offer.ItemId;
  received.count = count;
  received.empty = false;
  npcInv.Insert(received);
  offer.Stock = std::min(offer.MaxStock * 2, offer.Stock + count);
  outMessage = "Sold " + std::to_string(count) + "x " + offer.ItemId + " for " +
               std::to_string(totalGain) + " coin";
  return true;
}

void UTradeService::Serialize(nlohmann::json &root) const
{
  if (Merchants.empty())
    return;
  nlohmann::json arr = nlohmann::json::array();
  for (const auto &[npcId, st] : Merchants)
  {
    nlohmann::json offers = nlohmann::json::array();
    for (const auto &o : st.Offers)
    {
      offers.push_back({{"id", o.ItemId},
                        {"kind", o.Kind == InventoryEntryKind::Block ? "block"
                                                                     : "item"},
                        {"buy", o.BaseBuyPrice},
                        {"sell", o.BaseSellPrice},
                        {"stock", o.Stock},
                        {"max_stock", o.MaxStock}});
    }
    arr.push_back({{"npc_id", npcId},
                   {"role_id", st.RoleId},
                   {"last_restock_day", st.LastRestockDay},
                   {"coin_reserve", st.CoinReserve},
                   {"offers", std::move(offers)}});
  }
  root["merchant_stocks"] = std::move(arr);
}

void UTradeService::Deserialize(const nlohmann::json &root)
{
  Merchants.clear();
  const auto it = root.find("merchant_stocks");
  if (it == root.end() || !it->is_array())
    return;
  for (const auto &row : *it)
  {
    if (!row.is_object())
      continue;
    const CreatureId npcId = row.value("npc_id", CreatureId{0});
    if (npcId == 0)
      continue;
    MerchantStockState st;
    st.RoleId = row.value("role_id", std::string{});
    st.LastRestockDay = row.value("last_restock_day", -1);
    st.CoinReserve = row.value("coin_reserve", 40);
    if (row.contains("offers") && row["offers"].is_array())
    {
      for (const auto &oj : row["offers"])
      {
        if (!oj.is_object())
          continue;
        TradeOffer o;
        o.ItemId = oj.value("id", std::string{});
        o.Kind = oj.value("kind", std::string{"item"}) == "block"
                     ? InventoryEntryKind::Block
                     : InventoryEntryKind::Item;
        o.BaseBuyPrice = oj.value("buy", 4);
        o.BaseSellPrice = oj.value("sell", 2);
        o.Stock = oj.value("stock", 0);
        o.MaxStock = oj.value("max_stock", std::max(1, o.Stock));
        if (!o.ItemId.empty())
          st.Offers.push_back(std::move(o));
      }
    }
    if (!st.Offers.empty())
      Merchants[npcId] = std::move(st);
  }
}

} // namespace cutum
