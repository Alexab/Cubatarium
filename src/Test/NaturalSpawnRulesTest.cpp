#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Creatures/Spawning/NaturalSpawnRules.h"

#include <iostream>
#include <set>

namespace
{

int gFailures = 0;

void Expect(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "natural_spawn_rules_test: " << message << '\n';
    ++gFailures;
  }
}

using cutum::NaturalSpawnRules;

void TestFloorSearch()
{
  // Ground up to y 60 with a cave at 50..52.
  const auto solid = [](int y) { return y <= 60 && (y < 50 || y > 52); };
  Expect(NaturalSpawnRules::FindFloorNear(65, 2, solid) == 60,
         "a candidate in the air lands on the ground");
  Expect(NaturalSpawnRules::FindFloorNear(57, 2, solid) == 60,
         "a candidate just under the grass comes up to the surface");
  Expect(NaturalSpawnRules::FindFloorNear(51, 2, solid) == 49,
         "a candidate inside a cave uses the cave floor");
  Expect(NaturalSpawnRules::FindFloorNear(46, 2, solid) == 49,
         "a candidate in the rock below a cave comes up to its floor");
  Expect(!NaturalSpawnRules::FindFloorNear(51, 4, solid),
         "a cave too low for the body is rejected");
  Expect(!NaturalSpawnRules::FindFloorNear(30, 2, solid),
         "solid rock has no floor");
  Expect(!NaturalSpawnRules::FindFloorNear(80, 2, solid),
         "open air far above the ground has no floor");
  Expect(NaturalSpawnRules::IsUnderground(50.f, 60.5f) &&
             !NaturalSpawnRules::IsUnderground(57.f, 60.5f),
         "a cave is underground, a shallow pit is not");
}

void TestHostileLight()
{
  using Light = NaturalSpawnRules::CellLight;
  Expect(!NaturalSpawnRules::HostileLightAllows(std::nullopt, true),
         "unfinished light is not darkness");
  Expect(NaturalSpawnRules::HostileLightAllows(Light{0, 15}, true),
         "the open surface is dark at night");
  Expect(!NaturalSpawnRules::HostileLightAllows(Light{0, 15}, false),
         "the open surface is bright by day");
  Expect(NaturalSpawnRules::HostileLightAllows(Light{0, 0}, false),
         "a cave is dark by day");
  Expect(!NaturalSpawnRules::HostileLightAllows(Light{8, 0}, true) &&
             NaturalSpawnRules::HostileLightAllows(Light{7, 0}, true),
         "torch light keeps hostiles out");
}

void TestVisibilityAndDaylight()
{
  const glm::vec3 eye(0.f, 64.f, 0.f);
  const glm::vec3 front(1.f, 0.f, 0.f);
  Expect(NaturalSpawnRules::IsInViewCone(eye, front, {30.f, 64.f, 10.f}) &&
             !NaturalSpawnRules::IsInViewCone(eye, front, {-30.f, 64.f, 0.f}) &&
             !NaturalSpawnRules::IsInViewCone(eye, front, {0.f, 64.f, 30.f}),
         "the view cone covers ahead, not beside or behind");
  const auto despawn = NaturalSpawnRules::ShouldDespawnInDaylight;
  Expect(despawn(true, false, false, false, 30.f, false),
         "a night hostile leaves the daylight unseen");
  Expect(!despawn(true, true, false, false, 30.f, false), "not at night");
  Expect(!despawn(true, false, true, false, 30.f, false), "not in a cave");
  Expect(!despawn(true, false, false, true, 30.f, false), "not in a hunt");
  Expect(!despawn(true, false, false, false, 20.f, false), "not nearby");
  Expect(!despawn(true, false, false, false, 30.f, true), "not on screen");
  Expect(!despawn(false, false, false, false, 30.f, false),
         "daytime species stay");
}

void TestSeparateLimits()
{
  using namespace cutum;
  const auto add = [](CreaturePopulationCounts &c, CreatureSpawnSource source,
                      bool hostile, int n)
  {
    for (int i = 0; i < n; ++i)
      CreaturePopulationRules::Accumulate(c, source, hostile, true);
  };
  const auto can = [](const CreaturePopulationCounts &c, bool hostile)
  {
    return CreaturePopulationRules::CanAddNaturalCreature(
        c, hostile, WorldDifficulty::Normal);
  };

  CreaturePopulationCounts flock;
  add(flock, CreatureSpawnSource::NaturalPopulation, false,
      static_cast<int>(CreaturePopulationRules::PassiveLocalLimit));
  Expect(!can(flock, false) && can(flock, true),
         "a full passive population leaves room for hostiles");

  CreaturePopulationCounts pen;
  add(pen, CreatureSpawnSource::CreativeManual, false, 40);
  add(pen, CreatureSpawnSource::CreativeManual, true, 40);
  Expect(pen.local == 0 && can(pen, false) && can(pen, true),
         "hand-placed creatures take no natural room");

  CreaturePopulationCounts pack;
  add(pack, CreatureSpawnSource::NaturalPopulation, true,
      static_cast<int>(CreaturePopulationRules::HostileLocalLimitBase));
  Expect(can(pack, false) && !can(pack, true),
         "a full hostile population leaves room for passives");

  CreaturePopulationCounts world;
  world.naturalWorld = CreaturePopulationRules::PassiveWorldLimit;
  Expect(!can(world, false) && can(world, true),
         "passives far away cannot fill the hostile share of the world");
}

} // namespace

int main()
{
  TestFloorSearch();
  TestHostileLight();
  TestVisibilityAndDaylight();
  TestSeparateLimits();
  if (gFailures == 0)
  {
    std::cout << "natural_spawn_rules_test: PASS\n";
  }
  return gFailures == 0 ? 0 : 1;
}
