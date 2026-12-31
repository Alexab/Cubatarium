#pragma once

#include "Activity/WorldCreatureActivitySink.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Bonds/CreatureBonds.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

namespace cutum
{

inline void RunCreatureLifeCycleFixture(const std::filesystem::path &root)
{
  using Json = nlohmann::json;
  const auto require = [](bool condition, const char *why)
  {
    if (!condition)
      throw std::runtime_error(why);
  };
  auto definitions = std::make_shared<UCreatureDefinitionStorage>();
  definitions->Load("models/creatures");
  auto blocks = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Id = 51;
  stone.Name = "stone";
  stone.Physics = BlockPhysicsProfile::Solid();
  BlockDefinition water;
  water.Id = 52;
  water.Name = "water";
  water.Physics = BlockPhysicsProfile::FromPreset("water");
  blocks->ReplaceAll({{51, stone}, {52, water}}, {{"stone", 51}, {"water", 52}});
  const auto makeWorld = [&]
  {
    auto world = std::make_unique<UWorld>(
        std::make_shared<UTextureCubeStorage>(nullptr), nullptr);
    world->SetBlockDefinitionStorage(blocks);
    world->SetCreatureDefinitionStorage(definitions);
    world->SetCreatureGroupsEnabled(true);
    world->SetCreatureBondsEnabled(true);
    world->SetCreatureEcologyEnabled(true);
    return world;
  };
  const auto dir = root / "life-cycle";
  std::filesystem::create_directories(dir);
  const auto file = dir / "creatures.json";
  const auto load = [&](Json rows)
  {
    WriteOwnershipJson(file, {{"format_version", 2}, {"creatures", rows}});
    auto world = makeWorld();
    world->LoadCreatures(file.string());
    for (const auto &row : rows)
      require(world->GetCreature(row.at("id").get<CreatureId>()) != nullptr,
              "life-cycle fixture lost an actor on load");
    return world;
  };
  // Place the model in a gap midway between the corrected support plane and
  // the old one. It must fit there, then hit the same obstacle when advanced.
  {
    auto world = makeWorld();
    world->GetBlockWorld().SetBlock({10, 10, 10}, 51);
    const auto clearance = [&](const char *name, int axis, float previous)
    {
      const auto *def = definitions->Get(name);
      require(def && def->eyeHeight <= def->bounds.restSizeBlocks.y,
              "eye outside standing body");
      const auto size = def->bounds.restSizeBlocks;
      auto old = size;
      old[axis] = previous;
      const auto reach = [&](glm::vec3 extent)
      {
        const auto box = CollisionVolumeFromBody(glm::vec3(0.f), extent);
        return box.center[axis] + box.halfExtents[axis];
      };
      glm::vec3 origin(10.f, 9.5f, 10.f);
      origin[axis] = 9.5f - .5f * (reach(size) + reach(old));
      require(!world->CheckBlockCollisionVolume(CollisionVolumeFromBody(origin, size)) &&
                  world->CheckBlockCollisionVolume(CollisionVolumeFromBody(origin, old)),
              "corrected clearance did not free the gap");
      origin[axis] = 9.5f - reach(size) + .04f;
      require(world->CheckBlockCollisionVolume(CollisionVolumeFromBody(origin, size)),
              "corrected body passed through obstacle");
    };
    clearance("badger", 1, .8f);
    clearance("lobster", 1, .35f);
    clearance("seahorse", 2, .56f);
    clearance("treeman", 0, 4.8f);
    clearance("treeman", 2, 2.75f);
    clearance("puffin", 0, .5f);
  }
  Json animals = Json::array();
  for (int id = 10; id <= 15; ++id)
  {
    animals.push_back({{"id", id}, {"type", id < 12 ? "wolf" : "sheep"},
                       {"spawn_source", "natural_population"},
                       {"group_id", id < 12 ? 3 : 4},
                       {"body_origin", {10000.f + id, 512.f, 10000.f}}});
  }
  // The youngest member has the lowest ID. Flip the wire order twice.
  {
    auto rows = animals;
    rows.at(2).erase("group_id");
    auto world = load(rows);
    require(world->GetCreatureGroups().Join(4, 12, "sheep"), "join herd");
    for (int pass = 0; pass < 2; ++pass)
    {
      world->SaveCreatures(file.string());
      rows = ReadOwnershipJson(file).at("creatures");
      require(rows.size() == animals.size(), "herd lost members on save");
      std::reverse(rows.begin(), rows.end());
      world = load(rows);
      auto *group = world->GetCreatureGroups().Find(12);
      require(group && group->members == std::vector<CreatureId>{13, 14, 15, 12},
              "round trip reordered a herd");
    }
    auto &groups = world->GetCreatureGroups();
    groups.Leave(13);
    require(groups.Find(12) && groups.Find(12)->Leader() == 14 &&
                groups.LeaderToFollow(15) == 14,
            "wrong successor after leader departed");
    std::cout << "A1 restored_order=13,14,15,12 successor=14 reloads=2\n";
    world->SetControlledCreature(10);
    auto &mate = world->GetCreature(11)->GetVitals();
    auto &hunter = world->GetCreature(10)->GetVitals();
    auto &witness = world->GetCreature(15)->GetBond();
    for (bool enabled : {false, true})
    {
      world->SetCreatureGroupsEnabled(enabled);
      mate.satiety = hunter.satiety = 0.f;
      world->NoteCreatureKilled(10, *world->GetCreature(13));
      world->NoteCreatureHurt(10, *world->GetCreature(12));
      require(hunter.satiety == hunter.maxSatiety &&
                  mate.satiety == (enabled ? mate.maxSatiety : 0.f),
              "pack feeding ignored group switch");
      require(witness.trust == (enabled ? -BondRules::kWitnessTrust : 0.f),
              "herd trust lost zero or multiple times");
      std::cout << "A2 enabled=" << enabled << " hunter=" << hunter.satiety
                << " mate=" << mate.satiety << " witness=" << witness.trust << '\n';
    }
  }
  for (bool legacy : {false, true})
  {
    auto rows = animals;
    if (legacy)
      rows.at(0).erase("spawn_source");
    auto world = load(rows);
    auto &wolf = *world->GetCreature(10);
    auto &actor = *world->GetCreature(11);
    require(CountsTowardNaturalPopulationLimit(wolf.GetSpawnSource()),
            "wild wolf missing from population");
    wolf.GetBond().trust = .95f;
    wolf.GetVitals().satiety = 0.f;
    auto &inv = actor.GetInventory();
    InventoryEntryRef meat;
    meat.empty = false;
    meat.kind = InventoryEntryKind::Item;
    meat.Id = "raw_meat";
    meat.count = 1;
    require(inv.AssignToHotbar(inv.GetActiveBarIndex(), inv.GetActiveSlotIndex(), meat),
            "feed setup failed");
    world->GetCreatureBonds().Use(*world, actor, wolf);
    require(wolf.GetBond().tame && wolf.GetSpawnSource() == CreatureSpawnSource::Kept &&
                !world->GetCreatureGroups().Find(10),
            "fed pet still occupies a wild population slot");
    world->SaveCreatures(file.string());
    rows = ReadOwnershipJson(file).at("creatures");
    require(rows.size() == animals.size(), "pet lost on save");
    for (auto &row : rows)
      if (row.at("id") == 10)
      {
        row["spawn_source"] = legacy ? "legacy_save" : "natural_population";
        row["group_id"] = 3;
      }
    world = load(rows);
    require(world->GetCreature(10)->GetSpawnSource() == CreatureSpawnSource::Kept &&
                !world->GetCreatureGroups().Find(10),
            "old tame wolf rejoined the wild population");
    std::cout << "A4 legacy=" << legacy << " fed=1 tame=1 origin=kept\n";
  }
  // Same world mode, player, spawn site, time and four sheep. Exercise final
  // admission of actual natural wolves as well as AI target selection.
  enum class Herd { Wild, Zoo, Tame, Distant };
  for (const Herd herd : {Herd::Wild, Herd::Zoo, Herd::Tame, Herd::Distant})
  {
    Json sheep = Json::array();
    for (int i = 0; i < 4; ++i)
    {
      auto row = animals.at(i + 2);
      row["body_origin"] = {14.f + i * 2.f, 8.5f, 4.f};
      if (herd == Herd::Zoo)
        row["spawn_source"] = "creative_manual";
      if (herd == Herd::Distant)
        row["body_origin"][0] = 1000.f + i * 2.f;
      sheep.push_back(row);
    }
    auto world = load(sheep);
    require(world->GetGameMode() == WorldGameMode::Creative, "zoo requires Creative");
    world->AddUser("ranger");
    require(world->GetPlayerCreature() != nullptr, "natural spawn requires a player");
    world->GetPlayerCreature()->SetBodyOrigin({10.f, 8.5f, 4.f});
    for (int x = 1; x <= 8; ++x)
      for (int z = 1; z <= 7; ++z)
        world->GetBlockWorld().SetBlock({x, 8, z}, 51);
    if (herd == Herd::Tame)
      for (int id = 12; id <= 15; ++id)
        UCreatureBonds::MakePet(*world, *world->GetCreature(id));
    const auto wolf = world->SpawnCreature("wolf", {4.f, 8.5f, 4.f}, "",
                                            CreatureSpawnSource::NaturalPopulation);
    require((wolf != 0) == (herd == Herd::Wild), "wrong natural predator admission");
    std::cout << "A5 herd=" << (herd == Herd::Wild ? "wild" :
                        herd == Herd::Zoo ? "zoo" : herd == Herd::Tame ? "tame" : "distant")
              << " natural_wolf_id=" << wolf << '\n';
    const auto observer = world->SpawnCreature("wolf", {7.f, 8.5f, 4.f}, "",
                                                CreatureSpawnSource::Qa);
    require(observer != 0, "wolf habitat control failed");
    UWorldCreatureActivitySink sink(*world);
    for (int id = 12; id <= 15; ++id)
      require(sink.IsPrey(observer, id) == (herd == Herd::Wild || herd == Herd::Distant),
              "AI prey policy differs from population");
  }
  // Repeat with the same blocks already in place on both reloads. A 0.95
  // sheep fits a one-block gap with the spawn inset, a full sheep does not.
  enum class Site { Ceiling, Wall, Slope, Pool };
  for (const Site site : {Site::Ceiling, Site::Wall, Site::Slope, Site::Pool})
  {
    const auto build = [site](UWorld &world, bool open)
    {
      auto &map = world.GetBlockWorld();
      for (int x = 1; x <= 7; ++x)
        for (int z = 1; z <= 7; ++z)
        {
          map.SetBlock({x, 8, z}, 51);
          if (site == Site::Ceiling)
            map.SetBlock({x, 10, z}, open ? 0 : 51);
          if (site == Site::Pool)
            for (int y = 9; y <= 11; ++y)
              map.SetBlock({x, y, z}, 52);
          if (x >= 5 && (site == Site::Wall || site == Site::Slope))
            for (int y = 9; y <= (site == Site::Wall ? 11 : x + 4); ++y)
              map.SetBlock({x, y, z}, 51);
        }
    };
    const bool blocked = site == Site::Ceiling;
    const bool wet = site == Site::Pool;
    const bool edge = site == Site::Wall || site == Site::Slope;
    const char *species = wet ? "trout" : "sheep";
    auto row = animals.at(4);
    row["type"] = species;
    row.erase("group_id");
    auto world = load(Json::array({row}));
    auto &juvenile = *world->GetCreature(14);
    juvenile.GetBond().growSec = 1.f;
    juvenile.SetBodyScale(*definitions->Get(species), .95f);
    const float x = edge ? 4.5f - juvenile.GetCollisionSize().x * .51f : 4.f;
    juvenile.SetBodyOrigin({x, wet ? 9.f : 8.5f, 4.f});
    build(*world, false);
    for (int pass = 0; pass <= 2; ++pass)
    {
      if (pass)
      {
        world->SaveCreatures(file.string());
        world = makeWorld();
        build(*world, false);
        world->LoadCreatures(file.string());
      }
      auto *animal = world->GetCreature(14);
      require(animal && animal->GetBodyScale() == (blocked || !pass ? .95f : 1.f),
              "growth stage changed on load");
      world->GetCreatureBonds().Tick(*world, 1.1f);
      require(animal->GetBond().IsYoung() == blocked &&
                  BondRules::MayCourt(animal->GetBond(), false) == !blocked &&
                  animal->GetBodyScale() == (blocked ? .95f : 1.f),
              "age, courtship and growth diverged");
      const auto at = animal->GetBodyOrigin();
      require((!edge || at.x < x) && (!blocked || at.y == 8.5f) &&
                  !world->CheckBlockCollisionVolume(InsetCollisionVolumeForSpawn(
                      CollisionVolumeFromBody(at, animal->GetCollisionSize()))),
              "growth or reload intersected terrain");
      if (wet)
        require(ProbeEnvironmentAt(*world, at, animal->GetCollisionSize()).inWater,
                "growth or reload left the water");
    }
    if (blocked)
    {
      build(*world, true);
      world->GetCreatureBonds().Tick(*world, 1.1f);
      auto *adult = world->GetCreature(14);
      require(adult->GetBodyScale() == 1.f &&
                  BondRules::MayCourt(adult->GetBond(), false),
              "growth did not resume after removing roof");
    }
    std::cout << "A3 site=" << (blocked ? "ceiling" : wet ? "pool" :
                                site == Site::Wall ? "wall" : "slope")
              << " delayed=" << blocked << " reloads=2 final_scale="
              << world->GetCreature(14)->GetBodyScale() << '\n';
  }
}

} // namespace cutum
