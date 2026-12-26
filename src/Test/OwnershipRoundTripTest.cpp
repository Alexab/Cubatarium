#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Persistence/OwnershipSnapshot.h"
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
  auto &physics = UWorldItemSystem::Instance();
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
