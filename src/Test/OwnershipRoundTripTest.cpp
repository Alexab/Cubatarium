#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "Test/CreatureLifeCycleFixture.h"
#include <iostream>
#include "World/Items/WorldItemSystem.h"

using namespace cutum;
using Json = nlohmann::json;
namespace fs = std::filesystem;
namespace
{
void Require(bool condition, const char *why)
{
  if (!condition)
    throw std::runtime_error(why);
}

void TestWorldRoundTrip(const fs::path &root)
{
  auto defs = std::make_shared<UCreatureDefinitionStorage>();
  defs->Load("models/creatures");
  auto makeWorld = [&] {
    auto world = std::make_unique<UWorld>(std::make_shared<UTextureCubeStorage>(nullptr), nullptr);
    world->SetBlockDefinitionStorage(std::make_shared<UBlockDefinitionStorage>());
    world->SetCreatureDefinitionStorage(defs);
    return world;
  };
  UWorldItemSystem physics;
  const Json body = {{"id",16},{"kind",0},{"instance",4001},{"count",2},{"item","sand"},
                     {"position",{1,2,3}},{"velocity",{0,0,0}},{"size",{1,1,1}}};
  Json stored = {{"world_physical_v2",Json::array({body})}};
  for (int pass = 0; pass < 2; ++pass)
  {
    physics.Deserialize(stored);
    physics.Serialize(stored);
    const auto &saved = stored.at("world_physical_v2").at(0);
    Require(saved.at("id") == 16 && saved.at("instance") == 4001 && saved.at("count") == 2,
            "body ID or stack payload changed");
  }
  physics.Clear();
  const auto original = Json::array({
      {{"id", 2}, {"type","wolf"}}, {{"id", 4294967298ULL}, {"type","sheep"}},
      {{"id", 5}, {"type","wolf"}}});
  for (int bad = -1; bad < 6; ++bad)
  {
    auto folder = root / ("position-" + std::to_string(bad));
    fs::create_directories(folder);
    const auto path = folder / "creatures.json";
    WriteOwnershipJson(folder / "users.json", Json::object());
    auto rows = original;
    if (bad >= 0)
      rows.at(bad % 3)["group_id"] = bad < 3 ? Json(nullptr) : Json("lost");
    WriteOwnershipJson(path, {{"format_version",2},{"creatures",rows}});
    for (int n = 0; n < 2; ++n)
    {
      auto world = makeWorld();
      world->LoadCreatures(path.string());
      Require(world->GetCreature(2) && world->GetCreature(2)->GetTypeId()=="wolf",
              "small creature identity replaced");
      Require(world->GetCreature(4294967298ULL) && world->GetCreature(5),
              "lost a large identifier or suffix");
      world->SaveCreatures(path.string());
      SaveOwnershipBundle(folder);
      Require(LoadOwnershipBundle(folder)["creatures"]["creatures"].size()==3,
              "ownership bundle truncated");
    }
  }
  for (const Json &id : Json::array({nullptr, 2, 0, -4, 2.5, "12", UINT64_MAX - 1, UINT64_MAX}))
  {
    auto rows = original;
    rows[1]["id"] = id;
    auto world = makeWorld();
    const auto f = root / "invalid.json";
    Json input = {{"creatures",rows}};
    WriteOwnershipJson(f, input);
    bool failed = false;
    try { world->LoadCreatures(f.string()); }
    catch (const std::exception &) { failed = true; }
    Require(failed && !world->GetCreature(2), "invalid load reached the registry");
    const auto refuse = [&](auto save) {
      bool blocked = false;
      try { save(); } catch (const std::exception &) { blocked = true; }
      Require(blocked && ReadOwnershipJson(f)==input, "failed load allowed a partial save");
    };
    refuse([&] { world->SaveCreatures(f.string()); });
    Require(!world->RequestWorldMetadataSave() &&
            bool(world->TickWorldMetadataSave(std::chrono::steady_clock::now())),
            "metadata write allowed");
    refuse([&] { world->SaveSessionSnapshotMetadataOnly(root.string()); });
    refuse([&] { world->SaveSessionSnapshot(root.string(), true); });
    refuse([&] { world->Save(root.string()); });
  }

  // Bot + chest + dormant bot ownership validation round-trip & duplicate rejection.
  {
    const auto botFolder = root / "bot-ownership";
    fs::create_directories(botFolder);
    const auto botPath = botFolder / "creatures.json";
    WriteOwnershipJson(botFolder / "users.json", Json::object());
    Json doc = {
        {"format_version", 2},
        {"creatures",
         Json::array({{{"id", 200},
                       {"type", "bot"},
                       {"control_kind", "autonomous_bot"},
                       {"npc_profile",
                        {{"role_id", "farmer"},
                         {"display_name", "Alden"},
                         {"faction", "villagers"}}},
                       {"human_appearance",
                        {{"body_variant", "male"},
                         {"skin_tone_id", "warm"},
                         {"top_primary_color", "ochre"}}}},
                      {{"id", 202}, {"type", "wolf"}}})},
        {"block_states",
         {{"revision", 3},
          {"chests",
           Json::array({{{"pos", {10, 64, 10}},
                         {"settlement_id", 77},
                         {"slots",
                          Json::array({{{"slot", 0},
                                        {"kind", "item"},
                                        {"id", "coin"},
                                        {"count", 15},
                                        {"instance_id", 9001}}})}}})}}},
        {"dormant_bots",
         Json::array({{{"original_id", 201},
                       {"type", "bot"},
                       {"npc_profile",
                        {{"role_id", "guard"},
                         {"display_name", "Bram"},
                         {"faction", "villagers"}}},
                       {"pos", {200.f, 65.f, 200.f}},
                       {"health", 20.f},
                       {"max_health", 20.f},
                       {"satiety", 85.f},
                       {"thirst", 90.f},
                       {"fatigue", 5.f},
                       {"inventory", Json::object()}}})}};
    WriteOwnershipJson(botPath, doc);
    auto world = makeWorld();
    world->LoadCreatures(botPath.string());
    const UCreature *bot = world->GetCreature(200);
    Require(bot && bot->GetTypeId() == "bot" &&
                bot->GetControlKind() == ActorControlKind::AutonomousBot &&
                bot->GetNpcProfile().RoleId == "farmer" &&
                bot->GetHumanAppearance().topPrimaryColor == "ochre",
            "bot control_kind, profile, and appearance survived load");
    Require(world->GetBlockStateStore().CountInChest(
                {10, 64, 10}, InventoryEntryKind::Item, "coin") == 15,
            "chest coin stack survived ownership load");
    Require(world->GetDormantBotStore().Count() == 1 &&
                world->GetDormantBotStore().GetRecords()[0].Satiety == 85.f,
            "dormant bot record & vitals survived load");
    world->SaveCreatures(botPath.string());

    auto reloaded = makeWorld();
    reloaded->LoadCreatures(botPath.string());
    Require(reloaded->GetCreature(200) &&
                reloaded->GetCreature(200)->GetControlKind() ==
                    ActorControlKind::AutonomousBot &&
                reloaded->GetBlockStateStore().CountInChest(
                    {10, 64, 10}, InventoryEntryKind::Item, "coin") == 15,
            "bot + chest ownership survived full save/load round-trip");

    // Duplicate instance_id across chest and world physical body must fail validation.
    Json badDup = doc;
    badDup["world_physical_v2"] = Json::array(
        {{{"id", 16},
          {"kind", 0},
          {"instance", 9001},
          {"count", 1},
          {"item", "coin"},
          {"position", {1, 2, 3}},
          {"velocity", {0, 0, 0}},
          {"size", {1, 1, 1}}}});
    const auto dupPath = botFolder / "dup_instance.json";
    WriteOwnershipJson(dupPath, badDup);
    auto dupWorld = makeWorld();
    bool dupFailed = false;
    try
    {
      dupWorld->LoadCreatures(dupPath.string());
    }
    catch (const std::exception &)
    {
      dupFailed = true;
    }
    Require(dupFailed, "duplicate instance_id between chest and physical drop rejected");

    // Per-owner UCreatureBonds guard target isolation & owner remap.
    UCreatureBonds bonds;
    UCreature *reloadedBot = reloaded->GetCreature(200);
    Require(reloadedBot != nullptr && reloaded->GetCreature(202) != nullptr,
            "reloaded bot and attacker exist for bonds test");
    bonds.NoteHurt(*reloaded, 202, *reloadedBot);
    Require(bonds.GuardTargetForOwner(200) == 202,
            "per-owner pet guard target tracks hurt bot owner");
    bonds.RemapOwner(200, 420);
    Require(bonds.GuardTargetForOwner(420) == 202 &&
                bonds.GuardTargetForOwner(200) == 0,
            "RemapOwner migrates guard target cleanly");
  }
}
}

int main()
{
  const auto dir = fs::temp_directory_path() / ("ownership-roundtrip-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  try
  {
    Require(fs::create_directory(dir), "test directory exists");
    TestWorldRoundTrip(dir);
    fs::create_directory(dir/"life");
    RunCreatureLifeCycleFixture(dir/"life");
    fs::remove_all(dir);
  }
  catch (const std::exception &e)
  {
    std::cerr << e.what() << " evidence: " << dir << '\n';
    return 1;
  }
  return 0;
}
