#include "Creatures/Core/CreatureInventory.h"
#include "Game/Economy/TradeService.h"
#include "Game/Fishing/FishingService.h"
#include "Test/TestSupport.h"
#include <iostream>
#include <nlohmann/json.hpp>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "trade_and_fishing_service_test"};

int main()
{
  // 1. UTradeService catalogs & reputation pricing.
  const auto traderCatalog = UTradeService::BuildCatalogForRole("trader");
  const auto smithCatalog = UTradeService::BuildCatalogForRole("blacksmith");
  const auto fisherCatalog = UTradeService::BuildCatalogForRole("fisherman");
  Expect(!traderCatalog.empty() && !smithCatalog.empty() &&
             !fisherCatalog.empty(),
         "role trade catalogs are populated");
  Expect(UTradeService::ComputeBuyPrice(10, 50) == 8 &&
             UTradeService::ComputeBuyPrice(20, 50) == 15,
         "Allied reputation grants 25% buy discount");
  Expect(UTradeService::ComputeBuyPrice(10, 20) == 9,
         "Friendly reputation grants 10% buy discount");
  Expect(UTradeService::ComputeBuyPrice(10, -20) == 13,
         "Unfriendly reputation adds 30% markup");
  Expect(!UTradeService::CanTradeAtReputation(-35),
         "Hostile reputation blocks trading");

  // 2. Atomic Buy & Sell transactions with physical `coin` items.
  UTradeService trade;
  UCreatureInventory playerInv;
  UCreatureInventory npcInv;
  playerInv.SetCreative(false);
  npcInv.SetCreative(false);
  playerInv.Insert(InventoryEntryRef{InventoryEntryKind::Item, "coin", 20, false});

  std::string msg;
  // Offer 0 for farmer is bread (buy 2, sell 1).
  Expect(!trade.ExecuteBuy(playerInv, npcInv, 99, "farmer", 0, 1, -40, 0, msg),
         "hostile NPC refuses Buy");
  Expect(trade.ExecuteBuy(playerInv, npcInv, 99, "farmer", 0, 3, 0, 0, msg),
         "player buys 3 bread for 6 coins");
  Expect(playerInv.Count(InventoryEntryKind::Item, "coin") == 14,
         "player coins deducted cleanly");
  Expect(playerInv.Count(InventoryEntryKind::Item, "bread") == 3,
         "player received 3 bread");
  Expect(npcInv.Count(InventoryEntryKind::Item, "coin") == 6,
         "merchant received 6 coins");
  Expect(trade.GetMerchantStock(99)->Offers[0].Stock == 13,
         "merchant stock decremented by 3");

  // Daily restock refills stock on day 1.
  trade.EnsureMerchantStock(99, "farmer", 1);
  Expect(trade.GetMerchantStock(99)->Offers[0].Stock == 16,
         "daily restock restores full merchant stock");

  // Sell 2 bread back for 2 coins.
  Expect(trade.ExecuteSell(playerInv, npcInv, 99, "farmer", 0, 2, 0, 1, msg),
         "player sells 2 bread back");
  Expect(playerInv.Count(InventoryEntryKind::Item, "bread") == 1,
         "player bread reduced to 1");
  Expect(playerInv.Count(InventoryEntryKind::Item, "coin") == 16,
         "player received 2 coins from sale");

  // Insufficient coins must NOT mutate inventory.
  Expect(!trade.ExecuteBuy(playerInv, npcInv, 100, "blacksmith", 0, 2, 0, 0, msg),
         "cannot buy 2 iron swords (32 coins) with 16 coins");
  Expect(playerInv.Count(InventoryEntryKind::Item, "coin") == 16,
         "failed buy preserves player coins atomically");

  // Merchant CoinReserve check + Serialize/Deserialize persistence.
  {
    auto *stock = trade.GetMerchantStock(99);
    Expect(stock != nullptr && stock->CoinReserve > 0,
           "merchant has explicit CoinReserve");
    const int reserveBefore = stock->CoinReserve;
    nlohmann::json saved = nlohmann::json::object();
    trade.Serialize(saved);
    UTradeService reloaded;
    reloaded.Deserialize(saved);
    const auto *loadedStock = reloaded.GetMerchantStock(99);
    Expect(loadedStock != nullptr && loadedStock->CoinReserve == reserveBefore &&
               loadedStock->Offers.size() == stock->Offers.size(),
           "UTradeService merchant stocks & CoinReserve survive save/load");

    // Exhaust reserve -> Sell must refuse cleanly.
    UCreatureInventory richSeller;
    richSeller.SetCreative(false);
    richSeller.Insert(InventoryEntryRef{InventoryEntryKind::Item, "bread", 64, false});
    richSeller.Insert(InventoryEntryRef{InventoryEntryKind::Item, "bread", 64, false});
    UCreatureInventory poorMerchant;
    poorMerchant.SetCreative(false);
    Expect(!reloaded.ExecuteSell(richSeller, poorMerchant, 99, "farmer", 0, 120,
                                 0, 1, msg),
           "merchant cannot pay beyond its CoinReserve");
  }

  // 3. UFishingService: multi-actor concurrent casts (MP-0 #6), storm speed, catch table.
  UFishingService fishing;
  std::string caughtA, statusA;
  std::string caughtB, statusB;
  Expect(fishing.CastOrReel(1, {0.f, 62.f, 0.f}, "ocean", false, 12345, caughtA,
                            statusA),
         "player 1 casts fishing line");
  Expect(fishing.CastOrReel(2, {5.f, 62.f, 0.f}, "river", true, 12345, caughtB,
                            statusB),
         "fisherman bot 2 casts fishing line concurrently");
  Expect(fishing.ActiveCount() == 2,
         "MP-0 #6: concurrent player + bot fishing sessions isolated by CreatureId");
  Expect(fishing.GetSession(2)->BiteAtSec < fishing.GetSession(1)->BiteAtSec,
         "stormy weather accelerates bite timer");

  // Tick until bot 2 bites.
  const float botWait = fishing.GetSession(2)->BiteAtSec;
  fishing.Tick(botWait + 0.1f);
  Expect(fishing.IsBiting(2), "bot 2 has a bite after BiteAtSec");
  Expect(fishing.CastOrReel(2, {5.f, 62.f, 0.f}, "river", true, 12345, caughtB,
                            statusB),
         "bot 2 reels in during bite window");
  Expect(!caughtB.empty(), "reeling during bite yields a catch item");
  Expect(!fishing.IsCasting(2) && fishing.IsCasting(1),
         "reeling bot 2 leaves player 1 session untouched");

  // Early reel by player 1 yields no item.
  if (!fishing.IsBiting(1))
  {
    Expect(fishing.CastOrReel(1, {0.f, 62.f, 0.f}, "ocean", false, 12345,
                              caughtA, statusA),
           "early reel cancels session");
    Expect(caughtA.empty(), "early reel yields no catch");
  }

  // Catch distribution includes raw_fish prominently.
  int rawFishCount = 0;
  for (uint64_t s = 1; s <= 100; ++s)
  {
    if (UFishingService::RollCatchItemId(s * 7919ULL, "ocean", false) ==
        "raw_fish")
      ++rawFishCount;
  }
  Expect(rawFishCount >= 60, "fishing catch table reliably yields raw_fish");

  std::cout << "trade_and_fishing_service_test: OK" << std::endl;
  return 0;
}
