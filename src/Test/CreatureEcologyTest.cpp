#include "Activity/Ecology/EcologyBrain.h"
#include "Activity/Ecology/FeedingActions.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Activity/Helpers/MeleePursuit.h"
#include "Activity/Helpers/PlayerFear.h"
#include "Creatures/Bonds/CreatureBondJson.h"
#include "Creatures/Ecology/ForageService.h"
#include "Creatures/Ecology/SpawnEcology.h"
#include "Test/TestSupport.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <tuple>

namespace cutum
{
std::filesystem::path GetExecutableDirectory()
{
  return std::filesystem::temp_directory_path();
}

/// The real chase needs a world; here it only has to be told apart.
static CreatureId gChased = 0;
void PursueAndStrike(UCreatureActivityBlackboard &, CreatureId self_id,
                     IUWorldPerception &, IUCreatureActivitySink &sink, float,
                     const CreatureActivityView &,
                     const CreatureBehaviorSnapshot &,
                     const PursuitTarget &target, float)
{
  gChased = target.id;
  CreatureIntent intent;
  intent.hunting = true;
  sink.SetIntent(self_id, intent);
}

/// So does the path to the owner.
void HeadFor(UCreatureActivityBlackboard &, const CreatureActivityView &view,
             const CreatureBehaviorSnapshot &snapshot, IUWorldPerception &,
             IUCreatureActivitySink &sink, float, const glm::vec3 &goal,
             float speed_scale)
{
  CreatureIntent intent;
  intent.moveDirWorld = glm::normalize(goal - view.bodyOrigin);
  intent.moveSpeed = snapshot.locomotion.walkSpeed * speed_scale;
  sink.SetIntent(view.Id, intent);
}
} // namespace cutum

static constexpr cutum::test::FatalExpectations Expect{"creature_ecology_test"};
using namespace cutum;

namespace
{

constexpr BlockId kDirt = 1, kGrass = 2, kFlower = 3, kBerries = 4, kBush = 5,
                  kKelp = 6, kWater = 7, kRedFlower = 8;

struct CellLess
{
  bool operator()(const glm::ivec3 &a, const glm::ivec3 &b) const
  { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); }
};

class UGarden : public IUForageGround
{
public:
  std::map<glm::ivec3, BlockId, CellLess> blocks;
  bool ready{true};
  bool inSight{false};
  int edits{0};

  BlockId BlockAt(const glm::ivec3 &cell) const override
  {
    const auto it = blocks.find(cell);
    return it != blocks.end() ? it->second : BLOCK_AIR;
  }
  bool Ready(const glm::ivec3 &) const override { return ready; }
  bool InSight(const glm::ivec3 &) const override { return inSight; }
  bool Replace(const glm::ivec3 &cell, BlockId id) override
  {
    blocks[cell] = id;
    ++edits;
    return true;
  }
  void Plant(int x, BlockId id)
  {
    blocks[{x, 0, 0}] = kDirt;
    blocks[{x, 1, 0}] = id;
  }
};

void Run(UForageService &service, UGarden &garden, float sec, bool calm = true)
{
  std::mt19937 rng(1);
  for (float t = 0.f; t < sec; t += 0.05f)
  {
    service.Tick(garden, 0.05f, calm, rng);
  }
}

void TestCatalog()
{
  const UPlantFoodCatalog::BlockNames known = {
      {"air", BLOCK_AIR},   {"grass_a", kGrass},     {"flower", kFlower},
      {"berries", kBerries}, {"bush", kBush},        {"kelp", kKelp},
      {"water", kWater},     {"cu_flower_red", kRedFlower}};
  UPlantFoodCatalog catalog;
  catalog.Load(R"({"plants": [
      {"kind": "grass", "satiety": 25, "blocks": ["grass_a", "no_such"]},
      {"kind": "flowers", "blocks": ["flower", "cu_flower_*"]},
      {"kind": "berries", "blocks": ["berries"], "leaves": "bush"},
      {"kind": "algae", "blocks": ["kelp"], "leaves": "no_such_water"},
      {"kind": "meat", "satiety": 40, "items": ["raw_meat"]}]})",
               known);
  Expect(catalog.Find(kGrass) && catalog.Find(kGrass)->satiety == 25.f,
         "grass is food");
  Expect(catalog.Find(kRedFlower) &&
             catalog.Find(kRedFlower)->kind == catalog.Find(kFlower)->kind,
         "a star stands for a whole family of blocks");
  Expect(catalog.Find(kBerries)->leaves == kBush, "berries leave the bush");
  Expect(!catalog.Find(kKelp) && !catalog.Find(kDirt),
         "a plant with an unknown rest is not eaten, soil never");
  const uint32_t sheep = catalog.MaskOf({"grass", "flowers", "nonsense"});
  Expect((sheep & catalog.Find(kFlower)->kind) != 0 &&
             (sheep & catalog.Find(kBerries)->kind) == 0,
         "a diet names kinds");
  Expect(catalog.FindItem("raw_meat") &&
             catalog.FindItem("raw_meat")->satiety == 40.f &&
             (catalog.FindItem("raw_meat")->kind & sheep) == 0 &&
             !catalog.FindItem("grass_a"),
         "items of the hand are food too, of their own kind");
  catalog.Load("{ broken", known);
  Expect(catalog.Empty(), "a broken file means no grazing, not a crash");
}

void TestForageService()
{
  UForageService service;
  UGarden garden;
  for (int x = 0; x < 6; ++x)
  {
    garden.Plant(x, kGrass);
    service.Bite({{x, 1, 0}, kGrass}, BLOCK_AIR, 2.f);
  }
  Expect(service.IsTaken({3, 1, 0}) && !service.IsTaken({9, 1, 0}),
         "a claimed plant is taken");
  Run(service, garden, 1.5f);
  Expect(garden.edits == 0, "chewing comes first");
  Run(service, garden, 10.f, false);
  Expect(garden.edits == 0, "no edits on slow frames");
  Run(service, garden, 8.f);
  Expect(garden.edits >= 3 && garden.edits <= 5,
         "at most one edit in two seconds");
  Run(service, garden, 20.f);
  Expect(garden.edits == 6 && service.EatenCount() == 6 &&
             service.PendingBites() == 0,
         "all of them in the end");

  // They come back later, but not before somebody's eyes.
  garden.inSight = true;
  Run(service, garden, 620.f);
  Expect(service.RegrownCount() == 0, "nothing pops up in sight");
  garden.inSight = false;
  garden.blocks[{0, 0, 0}] = kBush; // the soil was replaced
  garden.blocks[{1, 1, 0}] = kDirt; // built over
  Run(service, garden, 60.f);
  Expect(service.RegrownCount() == 4 && service.GetRegrowing().empty() &&
             garden.BlockAt({2, 1, 0}) == kGrass &&
             garden.BlockAt({0, 1, 0}) == BLOCK_AIR &&
             garden.BlockAt({1, 1, 0}) == kDirt,
         "plants regrow on their soil and never through a building");

  // Water plants give their cell back to the water, and take it again.
  UForageService sea;
  garden.Plant(20, kKelp);
  sea.Bite({{20, 1, 0}, kKelp}, kWater, 0.f);
  Run(sea, garden, 3.f);
  Expect(garden.BlockAt({20, 1, 0}) == kWater, "eaten kelp leaves water");
  Run(sea, garden, 620.f);
  Expect(garden.BlockAt({20, 1, 0}) == kKelp, "and grows out of it");

  UForageService patient;
  garden.Plant(30, kGrass);
  garden.ready = false;
  patient.Bite({{30, 1, 0}, kGrass}, BLOCK_AIR, 0.f);
  Run(patient, garden, 31.f);
  garden.ready = true;
  Run(patient, garden, 5.f);
  Expect(patient.PendingBites() == 0 &&
             garden.BlockAt({30, 1, 0}) == kGrass,
         "a bite that waits too long is forgotten");

  UForageService full;
  for (std::size_t n = 0; n < UForageService::kMaxRegrowing + 9; ++n)
  {
    full.RestoreRegrowth({{static_cast<int>(n), 1, 9}, kGrass, 0, kDirt, 99.f});
  }
  full.Bite({{30, 1, 0}, kGrass}, BLOCK_AIR, 0.f);
  Run(full, garden, 5.f);
  Expect(full.GetRegrowing().size() == UForageService::kMaxRegrowing &&
             garden.BlockAt({30, 1, 0}) == kGrass,
         "nothing is eaten that could not come back");
}

void TestSpawnEcology()
{
  Expect(SpawnEcology::GrazerFactor(0, 24) == SpawnEcology::kBareGround &&
             SpawnEcology::GrazerFactor(1, 24) >
                 SpawnEcology::GrazerFactor(0, 24) &&
             SpawnEcology::GrazerFactor(12, 24) == 1.f,
         "grazers prefer meadows");
  Expect(SpawnEcology::HunterRoom(3, 0) == 0 &&
             SpawnEcology::HunterRoom(4, 0) == 2 &&
             SpawnEcology::HunterRoom(8, 0) == 3 &&
             SpawnEcology::HunterRoom(8, 3) == 0,
         "hunters need prey, a herd feeds a small pack");
  URegionDepletion region;
  const glm::vec3 here(-10.f, 60.f, 5.f), there(70.f, 60.f, 5.f);
  for (int n = 0; n < 4; ++n)
  {
    region.NoteKill(here);
  }
  Expect(std::abs(region.Factor(here) - 0.5f) < 1e-4f &&
             region.Factor(there) == 1.f,
         "half emptied here, untouched next door");
  URegionDepletion loaded;
  region.ForEach([&](const glm::ivec2 &at, float kills)
                 { loaded.Restore(at, kills); });
  Expect(std::abs(loaded.Factor(here) - 0.5f) < 1e-4f,
         "negative regions survive a save");
  region.Tick(URegionDepletion::kRecoverySec * 0.51f);
  Expect(region.Factor(here) == 1.f, "it recovers with time");
  for (int n = 0; n < 50; ++n)
  {
    region.NoteKill(here);
  }
  Expect(region.Factor(here) == 0.f, "and never goes below empty");
}

/// Open ground with a few animals and plants.
class UPasture : public IUWorldPerception, public IUCreatureActivitySink
{
public:
  struct Body
  {
    glm::vec3 pos{0.f};
    CreatureIntent intent;
    std::string type{"sheep"};
    float satiety{1.f};
    CreatureId attacker{0};
    CreatureBond bond;
    UCreatureActivityBlackboard memory;
  };
  std::map<CreatureId, Body> bodies;
  UCreatureGroupRegistry groups;
  CreatureBehaviorSnapshot species;
  std::optional<glm::ivec3> plant;
  std::set<std::string> prey{"sheep"};
  bool playerFair{true};
  bool playerSwims{false};
  PlayerGait gait{PlayerGait::Still};
  bool treatInHand{false};
  CreatureId guard{0};
  int meetings{0};
  float wallX{1000.f};
  static constexpr CreatureId kPlayer = 100;

  void Think(CreatureId id, const UEcologyBrain &brain, float dt)
  {
    Body &body = bodies[id];
    body.intent = {};
    gChased = 0;
    const CreatureActivityView view = *GetCreatureView(id);
    brain.Tick({view, species, body.memory, *this, *this, dt});
    body.pos += body.intent.moveDirWorld * body.intent.moveSpeed * dt;
    groups.Tick(dt);
  }

  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override
  {
    const auto it = bodies.find(kPlayer);
    if (it == bodies.end())
      return std::nullopt;
    ControlledCreatureInfo info;
    info.Id = kPlayer;
    info.bodyOrigin = it->second.pos;
    info.gait = gait;
    return info;
  }
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &,
                                            float) const override { return {}; }
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip) const override
  {
    std::vector<CreatureNeighborView> out;
    for (const auto &[id, body] : bodies)
    {
      if (id != skip && id != kPlayer &&
          glm::distance(body.pos, center) <= radius)
        out.push_back({id, body.pos});
    }
    return out;
  }
  bool CreaturesClearAt(const glm::vec3 &, const glm::vec3 &,
                        CreatureId) const override { return true; }
  std::optional<glm::vec3> GetCreatureBodyOrigin(CreatureId id) const override
  {
    const auto it = bodies.find(id);
    return it != bodies.end() ? std::optional<glm::vec3>(it->second.pos)
                              : std::nullopt;
  }
  bool CanCreatureOccupyAt(CreatureHabitat, const glm::vec3 &,
                           const glm::vec3 &) const override { return true; }
  bool HabitatAllowsAt(CreatureHabitat, const glm::vec3 &,
                       const glm::vec3 &) const override { return true; }
  bool HabitatAllowsMovementAt(CreatureHabitat, const glm::vec3 &at,
                               const glm::vec3 &) const override
  { return at.x < wallX; }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }
  CreatureSurroundings SampleSurroundings(const glm::vec3 &,
                                          const glm::vec3 &) const override
  {
    CreatureSurroundings at;
    at.inWater = playerSwims;
    return at;
  }
  std::optional<ForageSpot> FindForage(const CreatureDiet &,
                                       const glm::vec3 &pos,
                                       float radius) const override
  {
    if (plant && glm::distance(glm::vec3(*plant), pos) <= radius)
      return ForageSpot{*plant, kGrass};
    return std::nullopt;
  }

  std::optional<CreatureActivityView>
  GetCreatureView(CreatureId id) const override
  {
    const auto it = bodies.find(id);
    if (it == bodies.end())
      return std::nullopt;
    CreatureActivityView view;
    view.Id = id;
    view.bodyOrigin = it->second.pos;
    view.typeId = it->second.type;
    view.satiety = it->second.satiety;
    view.attacker = it->second.attacker;
    view.isPlayerCharacter = id == kPlayer;
    view.trust = it->second.bond.trust;
    view.tame = it->second.bond.tame;
    view.waiting = it->second.bond.waiting;
    view.courting = it->second.bond.courtSec > 0.f;
    return view;
  }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId) const override { return species; }
  void SetIntent(CreatureId id, const CreatureIntent &intent) override
  { bodies[id].intent = intent; }
  const UWorld &GetWorld() const override { std::abort(); }
  UCreatureGroupRegistry *Groups() override { return &groups; }
  bool EcologyEnabled() const override { return true; }
  bool BondsEnabled() const override { return true; }
  bool SeesTreat(CreatureId) const override { return treatInHand; }
  CreatureId GuardTarget() const override { return guard; }
  CreatureId FindMate(CreatureId self) const override
  {
    for (const auto &[id, body] : bodies)
      if (id != self && id != kPlayer && body.bond.courtSec > 0.f)
        return id;
    return 0;
  }
  void MeetMate(CreatureId, CreatureId) override { ++meetings; }
  bool EatPlant(CreatureId id, const ForageSpot &spot) override
  {
    if (!plant || *plant != spot.cell)
      return false;
    plant.reset();
    bodies[id].satiety = std::min(1.f, bodies[id].satiety + 0.25f);
    return true;
  }
  bool IsPrey(CreatureId, CreatureId other) const override
  {
    const auto it = bodies.find(other);
    return it != bodies.end() && prey.count(it->second.type) != 0;
  }
  bool MayFight(CreatureId, CreatureId other) const override
  { return other != kPlayer || playerFair; }
};

UPasture Pasture(bool hunter)
{
  UPasture pasture;
  CreatureDiet diet;
  if (hunter)
  {
    diet.prey = {"sheep"};
    pasture.species.ecology.temper = CreatureTemper::Bold;
  }
  else
  {
    diet.plants = {"grass"};
  }
  pasture.species.ecology.diet = std::make_shared<const CreatureDiet>(diet);
  pasture.species.behavior.aggroRadius = 12.f;
  pasture.species.locomotion.walkSpeed = 2.f;
  pasture.species.boundsSize = glm::vec3(0.9f, 1.1f, 1.4f);
  return pasture;
}

void TestGrazing()
{
  ActivitySteeringRng().seed(3);
  const UEcologyBrain brain;
  UPasture pasture = Pasture(false);
  pasture.bodies[1].satiety = 0.8f;
  pasture.plant = glm::ivec3(6, 0, 0);
  for (int i = 0; i < 200; ++i)
    pasture.Think(1, brain, 0.05f);
  Expect(pasture.plant && glm::length(pasture.bodies[1].pos) == 0.f,
         "a full sheep leaves the grass alone");

  pasture.bodies[1].satiety = 0.4f;
  float chewed = 0.f;
  for (int i = 0; i < 400; ++i)
  {
    pasture.Think(1, brain, 0.05f);
    chewed += pasture.bodies[1].intent.lookAtWeight > 0.f ? 0.05f : 0.f;
  }
  Expect(!pasture.plant && pasture.bodies[1].satiety > 0.6f &&
             pasture.bodies[1].pos.x > 3.f,
         "a hungry one walks over and eats it");
  Expect(chewed >= 2.4f && chewed <= 4.2f, "with its head down for a while");
  Expect(pasture.bodies[1].memory.ecology.feeding,
         "it goes on until it is nearly full");

  // The plant disappears on the way: no standing around at an empty place.
  UPasture race = Pasture(false);
  race.bodies[1].satiety = 0.4f;
  race.plant = glm::ivec3(6, 0, 0);
  for (int i = 0; i < 100 && !race.bodies[1].memory.ecology.spot; ++i)
    race.Think(1, brain, 0.05f);
  Expect(race.bodies[1].memory.ecology.spot.has_value(), "it has a goal");
  race.plant.reset();
  for (int i = 0; i < 200; ++i)
    race.Think(1, brain, 0.05f);
  Expect(!race.bodies[1].memory.ecology.spot &&
             race.bodies[1].satiety == 0.4f,
         "somebody was faster");

  // Something stands between it and the plant: it does not dance in front.
  UPasture blocked = Pasture(false);
  blocked.bodies[1].satiety = 0.4f;
  blocked.plant = glm::ivec3(6, 0, 0);
  blocked.wallX = 3.f;
  int turns = 0;
  float before = 0.f;
  for (int i = 0; i < 400; ++i)
  {
    blocked.Think(1, brain, 0.05f);
    const float x = blocked.bodies[1].intent.moveDirWorld.x;
    turns += x * before < 0.f ? 1 : 0;
    before = x != 0.f ? x : before;
  }
  Expect(turns <= 2, "no turning to and fro at an obstacle");

  // Starving without food in reach: away in long legs, followers with the herd.
  UPasture desert = Pasture(false);
  desert.bodies[1].satiety = 0.1f;
  desert.bodies[2].satiety = 0.1f;
  desert.groups.Join(desert.groups.Create(1, "sheep"), 2, "sheep");
  for (int i = 0; i < 400; ++i)
  {
    desert.Think(1, brain, 0.05f);
    desert.Think(2, brain, 0.05f);
  }
  Expect(glm::length(desert.bodies[1].pos) > 8.f &&
             glm::length(desert.bodies[2].pos) == 0.f,
         "the leader treks, a follower leaves the choice to it");
}

void TestHunting()
{
  ActivitySteeringRng().seed(4);
  const UEcologyBrain brain;
  // Bodies stay where they are: a starving wolf would trek out of sight.
  const auto chased = [&](UPasture &pasture, CreatureId id, float sec)
  {
    CreatureId target = 0;
    const glm::vec3 pos = pasture.bodies[id].pos;
    for (float t = 0.f; t < sec; t += 0.05f)
    {
      pasture.Think(id, brain, 0.05f);
      pasture.bodies[id].pos = pos;
      target = gChased ? gChased : target;
    }
    return target;
  };

  UPasture field = Pasture(true);
  field.bodies[1].type = "wolf";
  field.bodies[2].pos = glm::vec3(8.f, 0.f, 0.f);
  field.bodies[3].pos = glm::vec3(5.f, 0.f, 0.f);
  field.bodies[3].type = "golem";
  Expect(chased(field, 1, 5.f) == 0, "a full wolf lets sheep be");
  field.bodies[1].satiety = 0.4f;
  Expect(chased(field, 1, 5.f) == 2, "a hungry one hunts food, not golems");
  Expect(chased(field, 1, 30.f) == 2 && gChased == 0,
         "and gives up a chase that leads nowhere");
  field.bodies[1].satiety = 1.f;
  Expect(chased(field, 1, 60.f) == 0, "a fed wolf stops hunting");

  // One finds the prey, the pack comes along; prey notices them.
  UPasture pack = Pasture(true);
  for (const CreatureId id : {1, 2})
  {
    pack.bodies[id].type = "wolf";
    pack.bodies[id].satiety = id == 1 ? 0.3f : 0.7f;
  }
  pack.bodies[3].pos = glm::vec3(5.f, 0.f, 0.f);
  pack.groups.Join(pack.groups.Create(1, "wolf"), 2, "wolf");
  Expect(chased(pack, 1, 3.f) == 3, "the hungry one starts");
  Expect(chased(pack, 2, 0.1f) == 3, "the pack joins in");
  Expect(pack.groups.Find(3) && pack.groups.Find(3)->alarmBy != 0,
         "a sheep sees the wolves coming");
  pack.bodies.erase(3);
  pack.bodies[1].satiety = pack.bodies[2].satiety = 1.f;
  Expect(chased(pack, 1, 6.f) == 0 && chased(pack, 2, 6.f) == 0,
         "after the kill the hunt is over");

  // The player.
  UPasture meeting = Pasture(true);
  meeting.prey.clear();
  meeting.bodies[UPasture::kPlayer].pos = glm::vec3(6.f, 0.f, 0.f);
  meeting.bodies[1].type = "wolf";
  meeting.bodies[1].satiety = 0.4f;
  Expect(chased(meeting, 1, 5.f) == 0, "a hungry wolf ignores the player");
  meeting.bodies[1].satiety = 0.1f;
  Expect(chased(meeting, 1, 5.f) == 0, "and so does a starving lone one");
  meeting.bodies[2].type = "wolf";
  meeting.groups.Join(meeting.groups.Create(1, "wolf"), 2, "wolf");
  Expect(chased(meeting, 1, 5.f) == UPasture::kPlayer,
         "a starving pack attacks");
  Expect(chased(meeting, 2, 0.1f) == UPasture::kPlayer, "all of it");
  meeting.playerFair = false;
  Expect(chased(meeting, 1, 5.f) == 0, "but never a creative or dead player");

  UPasture sea = Pasture(true);
  sea.prey.clear();
  sea.species.habitat = CreatureHabitat::Aquatic;
  sea.bodies[1].type = "shark";
  sea.bodies[1].satiety = 0.1f;
  sea.bodies[UPasture::kPlayer].pos = glm::vec3(6.f, 0.f, 0.f);
  Expect(chased(sea, 1, 5.f) == 0, "a shark does not mind a player on shore");
  sea.playerSwims = true;
  Expect(chased(sea, 1, 5.f) == UPasture::kPlayer,
         "in the water it does when starving");
}

void TestDefence()
{
  ActivitySteeringRng().seed(5);
  const UEcologyBrain brain;
  UPasture field = Pasture(true);
  field.bodies[UPasture::kPlayer].pos = glm::vec3(2.f, 0.f, 0.f);
  field.bodies[UPasture::kPlayer].type = "human";
  for (const CreatureId id : {1, 2})
    field.bodies[id].type = "wolf";
  field.groups.Join(field.groups.Create(1, "wolf"), 2, "wolf");
  field.bodies[1].attacker = UPasture::kPlayer;
  Expect(UEcologyBrain::StandsUp(*field.GetCreatureView(1), field.species,
                                 field),
         "a wolf stands up to its attacker");
  field.Think(1, brain, 0.05f);
  Expect(gChased == UPasture::kPlayer, "it goes for the player who hit it");
  field.Think(2, brain, 0.05f);
  Expect(gChased == UPasture::kPlayer, "and its pack helps");
  // Hungry with prey in sight, it still deals with the attacker first.
  field.bodies[1].satiety = 0.3f;
  field.bodies[5].pos = glm::vec3(3.f, 0.f, 0.f);
  for (int i = 0; i < 60; ++i)
  {
    field.Think(1, brain, 0.05f);
    Expect(gChased == UPasture::kPlayer, "a sheep nearby does not distract it");
  }
  field.bodies.erase(5);
  field.bodies[1].satiety = 1.f;
  field.bodies[1].attacker = 0;
  CreatureId last = 0;
  for (int i = 0; i < 200; ++i)
  {
    field.Think(1, brain, 0.05f);
    last = gChased;
    field.Think(2, brain, 0.05f);
    last = last ? last : gChased;
  }
  Expect(last == 0, "helpers do not keep the quarrel going for ever");

  field.playerFair = false;
  field.bodies[1].attacker = UPasture::kPlayer;
  Expect(!UEcologyBrain::StandsUp(*field.GetCreatureView(1), field.species,
                                  field),
         "nobody fights a creative player: run");
  UPasture sheep = Pasture(false);
  sheep.bodies[1].attacker = 7;
  Expect(!UEcologyBrain::StandsUp(*sheep.GetCreatureView(1), sheep.species,
                                  sheep),
         "a sheep always runs");
}

void TestBondRules()
{
  using R = BondRules;
  Expect(R::FearRadius(5.f, 0.f, PlayerGait::Crouch) <
                 R::FearRadius(5.f, 0.f, PlayerGait::Still) &&
             R::FearRadius(5.f, 0.f, PlayerGait::Still) <
                 R::FearRadius(5.f, 0.f, PlayerGait::Walk) &&
             R::FearRadius(5.f, 0.f, PlayerGait::Walk) <
                 R::FearRadius(5.f, 0.f, PlayerGait::Sprint),
         "a quiet player gets closer");
  Expect(R::FearRadius(5.f, 1.f, PlayerGait::Sprint) == 0.f &&
             R::FearRadius(5.f, -0.5f, PlayerGait::Walk) >
                 R::FearRadius(5.f, 0.f, PlayerGait::Walk) &&
             R::FearRadius(0.f, 0.f, PlayerGait::Sprint) == 0.f &&
             R::FearRadius(0.f, -0.5f, PlayerGait::Walk) > 3.f,
         "trust takes the fear away, a hit brings it even to a calm species");

  CreatureBond wolf;
  int meals = 0;
  while (!wolf.tame && ++meals < 20)
  {
    const auto fed = R::Feed(wolf, false, true);
    Expect(fed == (wolf.tame ? R::Fed::Tamed : R::Fed::Eaten) &&
               wolf.courtSec == 0.f,
           "a wild wolf is not courting");
  }
  Expect(meals == 4, "four meals tame it");
  R::Hurt(wolf, R::kHurtTrust);
  Expect(wolf.trust == 1.f, "a pet forgives its owner");
  Expect(R::Feed(wolf, false, true) == R::Fed::Courting, "a pet may court");
  Expect(R::Feed(wolf, false, true) == R::Fed::Refused, "once is enough");
  Expect(R::Feed(wolf, true, true) == R::Fed::Eaten, "a hungry one eats");

  CreatureBond sheep;
  Expect(R::Feed(sheep, false, false) == R::Fed::Courting && !sheep.tame,
         "a sheep courts after the first meal and is nobody's pet");
  sheep.courtSec = 0.f;
  sheep.restSec = R::kRestSec;
  Expect(!R::MayCourt(sheep, false), "it rests after having young");
  R::Tick(sheep, R::kRestSec);
  Expect(R::MayCourt(sheep, false), "and may again later");
  sheep.growSec = R::kGrowSec;
  Expect(std::abs(R::BodyScale(sheep) - 0.5f) < 1e-5f,
         "born half the size of the parents");
  sheep.growSec = R::kGrowSec * 0.45f;
  Expect(std::abs(R::BodyScale(sheep) - 0.75f) < 1e-5f, "grows in steps");
  Expect(R::BodyScale(CreatureBond{}) == 1.f, "exactly full size in the end");
  sheep.growSec = 10.f;
  Expect(!R::MayCourt(sheep, false), "the young do not court");
  R::Tick(sheep, 10.f);
  Expect(!sheep.IsYoung(), "they grow up");
  sheep.trust = 0.f;
  for (int n = 0; n < 5; ++n)
    R::Hurt(sheep, R::kHurtTrust);
  Expect(sheep.trust == -1.f, "distrust has a bottom");
  R::Tick(sheep, R::kForgiveSec + 1.f);
  Expect(sheep.trust == 0.f, "and passes with time");

  nlohmann::json saved;
  WriteCreatureBond(saved, CreatureBond{});
  Expect(saved.is_null() && ReadCreatureBond(nlohmann::json::object()).IsPlain(),
         "a wild animal takes no room in the save, an old save reads");
  wolf.waiting = true;
  wolf.growSec = 77.f;
  WriteCreatureBond(saved, wolf);
  const CreatureBond read = ReadCreatureBond(saved);
  Expect(read.tame && read.waiting && read.trust == 1.f &&
             read.growSec == 77.f && read.courtSec == wolf.courtSec,
         "a pet survives a save");
  saved["bond"]["trust"] = "much";
  Expect(ReadCreatureBond(saved).IsPlain(), "a broken bond is no bond");
}

void TestBonds()
{
  ActivitySteeringRng().seed(6);
  const UEcologyBrain brain;
  constexpr CreatureId kPlayer = UPasture::kPlayer;
  const auto away = [&](UPasture &field, CreatureId id)
  { return glm::distance(field.bodies[id].pos, field.bodies[kPlayer].pos); };
  const auto run = [&](UPasture &field, CreatureId id, float sec)
  {
    CreatureId chased = 0;
    for (float t = 0.f; t < sec; t += 0.05f)
    {
      field.Think(id, brain, 0.05f);
      chased = gChased ? gChased : chased;
    }
    return chased;
  };

  UPasture field = Pasture(false);
  field.species.ecology.wariness = 5.f;
  field.bodies[kPlayer].pos = glm::vec3(9.f, 0.f, 0.f);
  run(field, 1, 5.f);
  Expect(away(field, 1) > 8.f, "a sheep has no business with the player");
  const auto fear = [&](PlayerGait gait)
  {
    field.gait = gait;
    return PlayerFearRadius(*field.GetCreatureView(1), field.species,
                            *field.QueryControlledCreatureInfo(), field);
  };
  Expect(fear(PlayerGait::Walk) == 5.f, "it keeps its distance");
  field.treatInHand = true;
  Expect(fear(PlayerGait::Walk) == 0.f && fear(PlayerGait::Sprint) == 8.f,
         "food calms it, unless the player comes running");
  field.gait = PlayerGait::Still;
  run(field, 1, 8.f);
  Expect(away(field, 1) < 2.6f && away(field, 1) > 1.2f,
         "it comes for the food and stops in reach");
  field.bodies[1].bond.trust = -0.5f;
  field.bodies[1].pos = glm::vec3(0.f);
  run(field, 1, 5.f);
  Expect(away(field, 1) > 8.f && fear(PlayerGait::Walk) > 5.f,
         "a beaten one does not");

  UPasture pair = Pasture(false);
  pair.bodies[2].pos = glm::vec3(7.f, 0.f, 0.f);
  pair.bodies[1].bond.courtSec = 60.f;
  run(pair, 1, 5.f);
  Expect(pair.meetings == 0 && pair.bodies[1].pos.x < 1.f,
         "one alone has nobody to go to");
  pair.bodies[2].bond.courtSec = 60.f;
  for (int i = 0; i < 100; ++i)
  {
    pair.Think(1, brain, 0.05f);
    pair.Think(2, brain, 0.05f);
  }
  Expect(pair.meetings > 0 &&
             glm::distance(pair.bodies[1].pos, pair.bodies[2].pos) < 2.4f,
         "two find each other");

  UPasture home = Pasture(true);
  home.species.ecology.guards = true;
  home.bodies[1].type = "wolf";
  home.bodies[1].bond.tame = true;
  home.bodies[1].bond.trust = 1.f;
  home.bodies[1].satiety = 0.1f;
  home.bodies[2].pos = glm::vec3(3.f, 0.f, 0.f);
  home.bodies[kPlayer].pos = glm::vec3(15.f, 0.f, 0.f);
  Expect(run(home, 1, 8.f) == 0 && away(home, 1) < 5.f,
         "a hungry pet passes the sheep and follows its owner");
  const glm::vec3 here = home.bodies[1].pos;
  home.bodies[1].bond.waiting = true;
  home.bodies[kPlayer].pos = glm::vec3(40.f, 0.f, 0.f);
  run(home, 1, 5.f);
  Expect(home.bodies[1].pos == here, "told to wait, it waits");
  home.bodies[7].pos = here + glm::vec3(6.f, 0.f, 0.f);
  home.bodies[7].type = "zombie";
  home.guard = 7;
  Expect(run(home, 1, 1.f) == 0, "a waiting pet stays out of it");
  home.bodies[1].bond.waiting = false;
  home.bodies[kPlayer].pos = here;
  Expect(run(home, 1, 1.f) == 7, "a guard goes for the owner's enemy");
  home.species.ecology.guards = false;
  Expect(run(home, 1, 1.f) == 0, "a kitten does not");
}

} // namespace

int main()
{
  TestCatalog();
  TestForageService();
  TestSpawnEcology();
  TestGrazing();
  TestHunting();
  TestDefence();
  TestBondRules();
  TestBonds();
  std::cout << "creature_ecology_test: OK\n";
  return 0;
}
