#include "Core/PortableHash.h"
#include "Creatures/Bonds/CreatureBondJson.h"
#include "Creatures/Core/CreatureCapabilities.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Game/Survival/PlayerMovementSafety.h"
#include "Test/TestSupport.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include "World/Items/BallisticAim.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

static constexpr cutum::test::FatalExpectations Expect{
    "multi_actor_parity_test"};
using namespace cutum;

int main()
{
  // 1. Declarative CreatureCapabilities defaults and per-species opt-in JSON.
  {
    const auto playerCaps =
        CreatureCapabilities::DefaultsForRole(CreatureRole::ControlledDefault);
    const auto botCaps =
        CreatureCapabilities::DefaultsForRole(CreatureRole::Bot);
    const auto mobCaps =
        CreatureCapabilities::DefaultsForRole(CreatureRole::Mob);
    Expect(playerCaps.canDig && playerCaps.canPlaceBlocks &&
               playerCaps.canShootRanged && playerCaps.canCraft &&
               playerCaps.canPickupItems && playerCaps.canOpenDoors &&
               playerCaps.canFish,
           "controlled_default enables all player capabilities");
    Expect(botCaps.canDig && botCaps.canPlaceBlocks &&
               botCaps.canShootRanged && botCaps.canCraft &&
               botCaps.canPickupItems && botCaps.canOpenDoors &&
               botCaps.canFish,
           "bot role matches controlled_default capabilities");
    Expect(!mobCaps.canDig && !mobCaps.canPlaceBlocks &&
               !mobCaps.canShootRanged && !mobCaps.canCraft &&
               !mobCaps.canPickupItems,
           "default mob starts without player capabilities");

    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "cubatarium_caps_test";
    fs::create_directories(tmp / "orc_archer");
    const fs::path jsonPath = tmp / "orc_archer" / "creature.json";
    {
      std::ofstream out(jsonPath);
      out << R"({
  "id": "orc_archer",
  "display_name": "Orc Archer",
  "role": "mob",
  "capabilities": {
    "can_use_inventory": true,
    "can_shoot_ranged": true,
    "can_open_doors": true
  }
})";
    }
    UCreatureDefinitionStorage storage;
    Expect(storage.LoadFile(jsonPath.string()), "load orc_archer definition");
    const CreatureDefinition *orc = storage.Get("orc_archer");
    Expect(orc != nullptr && orc->capabilities.canUseInventory &&
               orc->capabilities.canShootRanged &&
               orc->capabilities.canOpenDoors && !orc->capabilities.canCraft &&
               !orc->capabilities.canPlaceBlocks,
           "arbitrary mob species opts into selected player capabilities");
    fs::remove_all(tmp);
  }

  // 2. BotWorldEditPolicy 3-mode gating (off / role / autonomous).
  {
    Expect(ParseBotWorldEditPolicy("off") == BotWorldEditPolicy::Off &&
               ParseBotWorldEditPolicy("role") == BotWorldEditPolicy::Role &&
               ParseBotWorldEditPolicy("autonomous") ==
                   BotWorldEditPolicy::Autonomous &&
               ParseBotWorldEditPolicy("unknown") == BotWorldEditPolicy::Role,
           "bot_world_edits string parsing");
    Expect(!AllowsBotWorldEdit(BotWorldEditPolicy::Off, false) &&
               !AllowsBotWorldEdit(BotWorldEditPolicy::Off, true),
           "Off blocks both role and autonomous world edits");
    Expect(AllowsBotWorldEdit(BotWorldEditPolicy::Role, false) &&
               !AllowsBotWorldEdit(BotWorldEditPolicy::Role, true),
           "Role permits role edits and blocks autonomous expansion");
    Expect(AllowsBotWorldEdit(BotWorldEditPolicy::Autonomous, false) &&
               AllowsBotWorldEdit(BotWorldEditPolicy::Autonomous, true),
           "Autonomous permits both role and autonomous expansion edits");
  }

  // 3. Portable Fnv1a64 and ABI-independent inventory revision.
  {
    Expect(Fnv1a64("") == 14695981039346656037ULL, "FNV-1a empty offset basis");
    Expect(Fnv1a64("cubatarium") == Fnv1a64("cubatarium") &&
               Fnv1a64("cubatarium") != Fnv1a64("cubatarium2"),
           "FNV-1a deterministic and sensitive to changes");

    UCreatureInventory inv;
    const uint64_t rev0 = inv.GetRevision();
    InventoryEntryRef stone;
    stone.empty = false;
    stone.kind = InventoryEntryKind::Block;
    stone.Id = "stone";
    stone.count = 4;
    inv.Insert(stone);
    const uint64_t rev1 = inv.GetRevision();
    Expect(rev0 != rev1, "inventory revision changes deterministically on edit");
  }

  // 4. Ballistic arrow aim solver hits target across flat and elevated shots.
  {
    constexpr float kSpeed = 34.0f;
    constexpr float kGravity = 18.0f;
    const glm::vec3 eye(0.0f, 1.62f, 0.0f);
    for (const glm::vec3 &target :
         {glm::vec3(15.0f, 1.62f, 0.0f), glm::vec3(12.0f, 5.0f, 8.0f),
          glm::vec3(-18.0f, -2.0f, 6.0f)})
    {
      const glm::vec3 dir =
          ComputeBallisticLaunchDirection(eye, target, kSpeed, kGravity);
      Expect(std::abs(glm::length(dir) - 1.0f) < 1e-4f,
             "ballistic launch direction is normalized");
      const float horiz = std::hypot(target.x - eye.x, target.z - eye.z);
      const float horizSpeed = std::hypot(dir.x, dir.z) * kSpeed;
      Expect(horizSpeed > 1.0f, "positive horizontal arrow velocity");
      const float t = horiz / horizSpeed;
      const glm::vec3 landed =
          eye + dir * (kSpeed * t) - glm::vec3(0.f, 0.5f * kGravity * t * t, 0.f);
      Expect(glm::distance(landed, target) < 0.05f,
             "ballistic arrow trajectory intersects target point");
    }
  }

  // 5. Multi-owner CreatureBond JSON round-trip & legacy fallback.
  {
    CreatureBond shepherdDog;
    shepherdDog.trust = 1.0f;
    shepherdDog.tame = true;
    shepherdDog.ownerId = 42;
    nlohmann::json saved = nlohmann::json::object();
    WriteCreatureBond(saved, shepherdDog);
    const CreatureBond loaded = ReadCreatureBond(saved);
    Expect(loaded.tame && loaded.ownerId == 42,
           "bond owner_id round-trips through JSON");

    nlohmann::json legacy = {{"bond", {{"trust", 1.0f}, {"tame", true}}}};
    const CreatureBond legacyLoaded = ReadCreatureBond(legacy);
    Expect(legacyLoaded.tame && legacyLoaded.ownerId == 0,
           "legacy bond without owner_id defaults to 0");
  }

  // 6. Shared FallTracker parity check (safe 3-block fall vs lethal cliff).
  {
    PlayerMovementSafety::FallTracker tracker;
    Expect(tracker.Step(10.f, 10.f, true, true) == 0.f, "arms on ground");
    Expect(tracker.Step(10.f, 7.f, false, true) == 0.f, "falling 3 blocks");
    Expect(tracker.Step(7.f, 7.f, true, true) == 0.f, "3-block landing safe");
    Expect(tracker.Step(10.f, 3.f, false, true) == 0.f, "falling 7 blocks");
    const float dmg = tracker.Step(3.f, 3.f, true, true);
    Expect(std::abs(dmg - 20.f) < 1e-4f, "7-block landing deals 20 HP damage");
  }

  // 7. WorldBlockStateStore player-placed protection, door defer & chest drop.
  {
    UWorldBlockStateStore bs;
    bs.MarkPlayerPlacedBlock({4, 65, 4});
    Expect(bs.IsPlayerPlacedBlock({4, 65, 4}), "player-placed block tracked");
    bs.ClearPlayerPlacedBlock({4, 65, 4});
    Expect(!bs.IsPlayerPlacedBlock({4, 65, 4}), "player-placed block cleared");

    bs.SetDoorOpen({1, 65, 1}, true, 1, 0.2f, true);
    bs.DeferDoorClose({1, 65, 1}, 1.0f);
    bs.Tick(0.5f);
    Expect(bs.IsDoorOpen({1, 65, 1}), "DeferDoorClose prevents premature shut");
    bs.Tick(0.6f);
    Expect(!bs.IsDoorOpen({1, 65, 1}), "door closes once deferred timer expires");

    bs.EnsureChest({2, 65, 2}, 10);
    InventoryEntryRef tool;
    tool.kind = InventoryEntryKind::Item;
    tool.Id = "iron_pickaxe";
    tool.count = 1;
    tool.wear = 0.4f;
    tool.instanceId = 777;
    tool.empty = false;
    Expect(bs.DepositEntry({2, 65, 2}, tool, 1), "DepositEntry preserves tool metadata");
    const auto dropped = bs.TakeAllChestItems({2, 65, 2});
    Expect(dropped.size() == 1 && dropped[0].Id == "iron_pickaxe" &&
               std::abs(dropped[0].wear - 0.4f) < 1e-4f &&
               dropped[0].instanceId == 777,
           "TakeAllChestItems extracts full item metadata for chest break drops");
  }

  std::cout << "multi_actor_parity_test: OK\n";
  return 0;
}
