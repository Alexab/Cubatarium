#include "Creatures/Core/CreatureInventory.h"
#include "Test/TestSupport.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include <iostream>
#include <nlohmann/json.hpp>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "world_block_state_store_test"};

int main()
{
  UWorldBlockStateStore store;
  int notifyCount = 0;
  uint64_t lastNotifiedRev = 0;
  BlockStateKind lastKind = BlockStateKind::Door;
  store.SetOnBlockStateChanged(
      [&](const glm::ivec3 &, BlockStateKind kind, uint64_t rev)
      {
        ++notifyCount;
        Expect(rev > lastNotifiedRev,
               "StateRevision must strictly increase on every mutation");
        lastNotifiedRev = rev;
        lastKind = kind;
      });

  // 1. Doors: open/close, double-tall passability, auto-close timer.
  const glm::ivec3 doorBase(10, 65, 20);
  const glm::ivec3 doorUpper(10, 66, 20);
  Expect(!store.HasOpenDoors(), "store starts with no open doors");
  Expect(!store.IsDoorOpen(doorBase), "closed door reports not open");
  Expect(!store.IsDoorOpen(doorUpper), "closed upper door reports not open");

  Expect(store.SetDoorOpen(doorBase, true, 42, 2.0f, true),
         "SetDoorOpen opens door");
  Expect(store.HasOpenDoors(), "HasOpenDoors tracks open door fast path");
  Expect(store.IsDoorOpen(doorBase), "lower door cell is open");
  Expect(store.IsDoorOpen(doorUpper), "upper half of double-tall door is open");
  Expect(lastKind == BlockStateKind::Door, "door callback fired");

  store.Tick(1.0f);
  Expect(store.IsDoorOpen(doorBase), "door stays open before auto-close expires");
  store.Tick(1.5f);
  Expect(!store.IsDoorOpen(doorBase), "door auto-closes after timer");
  Expect(!store.HasOpenDoors(), "HasOpenDoors returns to false after close");

  Expect(store.ToggleDoor(doorBase, 1, 0.f, false), "ToggleDoor opens trapdoor");
  Expect(store.IsDoorOpen(doorBase), "single-tall door open at base");
  Expect(!store.IsDoorOpen(doorUpper),
         "single-tall door does not open upper cell");
  Expect(!store.ToggleDoor(doorBase, 1, 0.f, false), "ToggleDoor closes door");

  // 2. Beds: registration, claim conflict, occupation, release.
  const glm::ivec3 bedA(12, 65, 20);
  const glm::ivec3 bedB(15, 65, 20);
  store.RegisterBed(bedA, 7);
  store.RegisterBed(bedB, 7);
  Expect(store.ClaimBed(bedA, 100), "creature 100 claims bedA");
  Expect(!store.ClaimBed(bedA, 200), "creature 200 cannot steal claimed bedA");
  Expect(store.SetBedOccupied(bedA, 100, true), "creature 100 occupies bedA");
  Expect(!store.SetBedOccupied(bedA, 200, true),
         "creature 200 cannot occupy bedA");
  const auto foundUnclaimed = store.FindUnclaimedBed(glm::vec3(12.f, 65.f, 20.f), 10.f);
  Expect(foundUnclaimed.has_value() && *foundUnclaimed == bedB,
         "FindUnclaimedBed skips claimed bedA and finds bedB");
  store.ReleaseBedsForCreature(100);
  Expect(store.GetBed(bedA)->ClaimedBy == 0 &&
             store.GetBed(bedA)->OccupiedBy == 0,
         "ReleaseBedsForCreature clears claim and occupancy");

  // 3. Chests: MP-0 #4 viewer lock, deposit/withdraw, actor<->chest transfer.
  const glm::ivec3 chestPos(14, 65, 20);
  store.EnsureChest(chestPos, 7);
  Expect(store.TryLockChest(chestPos, 100), "viewer 100 locks chest");
  Expect(store.GetChestLocker(chestPos) == 100, "chest locker matches viewer");
  Expect(!store.TryLockChest(chestPos, 200),
         "MP-0 #4: concurrent viewer 200 rejected while locked");
  Expect(store.DepositItem(chestPos, InventoryEntryKind::Item, "raw_meat", 5, 200) == 0,
         "MP-0 #4: non-locker cannot deposit into locked chest");
  Expect(store.DepositItem(chestPos, InventoryEntryKind::Item, "raw_meat", 5, 100) == 5,
         "locker deposits 5 raw_meat");
  Expect(store.CountInChest(chestPos, InventoryEntryKind::Item, "raw_meat") == 5,
         "chest count tracks deposited stack");

  UCreatureInventory inv;
  inv.SetCreative(false);
  Expect(store.TransferFromChestToActor(chestPos, inv, InventoryEntryKind::Item,
                                        "raw_meat", 3, 100),
         "transfer 3 raw_meat from chest to actor");
  Expect(inv.Count(InventoryEntryKind::Item, "raw_meat") == 3,
         "actor received 3 raw_meat");
  Expect(store.CountInChest(chestPos, InventoryEntryKind::Item, "raw_meat") == 2,
         "chest retains 2 raw_meat");
  Expect(store.TransferFromActorToChest(chestPos, inv, InventoryEntryKind::Item,
                                        "raw_meat", 2, 100),
         "transfer 2 raw_meat back to chest");
  Expect(inv.Count(InventoryEntryKind::Item, "raw_meat") == 1,
         "actor has 1 raw_meat left");
  Expect(store.CountInChest(chestPos, InventoryEntryKind::Item, "raw_meat") == 4,
         "chest now has 4 raw_meat");

  store.UnlockChest(chestPos, 200);
  Expect(store.GetChestLocker(chestPos) == 100,
         "non-locker cannot unlock another viewer's chest");
  store.UnlockChest(chestPos, 100);
  Expect(store.GetChestLocker(chestPos) == 0, "locker unlocks chest");

  // 4. Campfires: cooking raw_meat -> cooked_meat, raw_fish -> cooked_fish.
  const glm::ivec3 firePos(16, 65, 20);
  Expect(UWorldBlockStateStore::CookedResultForInput("raw_fish") == "cooked_fish",
         "raw_fish cooks into cooked_fish");
  Expect(store.StartCooking(firePos, "raw_meat"), "start cooking raw_meat");
  Expect(!store.StartCooking(firePos, "raw_fish"),
         "busy campfire rejects second input");
  store.Tick(3.0f);
  std::string cooked;
  Expect(!store.TakeCookedOutput(firePos, cooked), "not done cooking at 3s");
  store.Tick(4.0f);
  Expect(store.TakeCookedOutput(firePos, cooked) && cooked == "cooked_meat",
         "cooked_meat ready after cook duration");

  // 5. Persistence JSON round-trip (including door auto_close_sec timer).
  store.SetDoorOpen(doorBase, true, 1, 1.5f, true);
  store.ClaimBed(bedB, 300);
  nlohmann::json saved = nlohmann::json::object();
  store.Serialize(saved);

  UWorldBlockStateStore loaded;
  loaded.Deserialize(saved);
  Expect(loaded.GetStateRevision() == store.GetStateRevision(),
         "StateRevision round-trips");
  Expect(loaded.IsDoorOpen(doorBase) && loaded.IsDoorOpen(doorUpper),
         "open double-tall door round-trips");
  Expect(loaded.GetDoor(doorBase) &&
             loaded.GetDoor(doorBase)->AutoCloseTimerSec > 1.0f,
         "door auto_close_sec timer round-trips");
  loaded.Tick(2.0f);
  Expect(!loaded.IsDoorOpen(doorBase),
         "reloaded door auto-closes after saved timer expires");
  loaded.SetDoorOpen(doorBase, true, 1, 0.f, true);
  Expect(loaded.GetBed(bedB) && loaded.GetBed(bedB)->ClaimedBy == 300 &&
             loaded.GetBed(bedB)->SettlementId == 7,
         "bed claim and settlement round-trip");
  Expect(loaded.CountInChest(chestPos, InventoryEntryKind::Item, "raw_meat") == 4,
         "chest contents round-trip");
  Expect(loaded.GetCampfire(firePos) && loaded.GetCampfire(firePos)->Lit,
         "campfire state round-trips");

  // 6. Block break cleanup.
  loaded.RemoveAllAt(doorBase);
  Expect(!loaded.IsDoorOpen(doorBase) && !loaded.HasOpenDoors(),
         "RemoveAllAt removes open door and decrements OpenDoorCount");

  Expect(notifyCount >= 10, "change notifications emitted for state transitions");
  std::cout << "world_block_state_store_test: OK" << std::endl;
  return 0;
}
