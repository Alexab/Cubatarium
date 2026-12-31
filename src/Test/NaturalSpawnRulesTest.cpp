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
  using Rules = CreaturePopulationRules;
  const auto add = [](CreaturePopulationCounts &c, CreatureSpawnSource source,
                      PopulationClass kind, std::size_t n)
  {
    for (std::size_t i = 0; i < n; ++i)
      Rules::Accumulate(c, source, kind, true);
  };
  const auto can = [](const CreaturePopulationCounts &c, PopulationClass kind,
                      bool separate = true)
  {
    return Rules::CanAddNaturalCreature(c, kind, WorldDifficulty::Normal,
                                        WorldGameMode::Survival, separate);
  };
  constexpr auto Natural = CreatureSpawnSource::NaturalPopulation;
  constexpr PopulationClass kinds[] = {
      PopulationClass::Land, PopulationClass::Water, PopulationClass::Air,
      PopulationClass::Predator, PopulationClass::Monster};
  for (const PopulationClass full : kinds)
  {
    CreaturePopulationCounts counts;
    add(counts, Natural, full,
        full == PopulationClass::Monster
            ? Rules::HostileLocalLimitBase
            : Rules::AnimalLocalLimits[static_cast<std::size_t>(full)]);
    for (const PopulationClass other : kinds)
    {
      Expect(can(counts, other) == (other != full),
             "a full class has no room and leaves the others theirs");
    }
  }

  // Bees that have flown out of sight do not take the cows' share.
  CreaturePopulationCounts away;
  std::size_t shares = 0;
  for (const std::size_t share : Rules::AnimalWorldLimits)
    shares += share;
  for (std::size_t i = 0; i < Rules::AnimalWorldLimits[2]; ++i)
    Rules::Accumulate(away, Natural, PopulationClass::Air, false);
  Expect(!can(away, PopulationClass::Air) && can(away, PopulationClass::Land) &&
             shares <= Rules::PassiveWorldLimit,
         "every class has its share of the whole world");

  CreaturePopulationCounts flock;
  add(flock, Natural, PopulationClass::Air, 8);
  add(flock, Natural, PopulationClass::Land, 4);
  Expect(!can(flock, PopulationClass::Land, false) &&
             can(flock, PopulationClass::Monster, false),
         "without the ecology all animals share twelve places");

  CreaturePopulationCounts pen;
  add(pen, CreatureSpawnSource::CreativeManual, PopulationClass::Land, 40);
  add(pen, CreatureSpawnSource::CreativeManual, PopulationClass::Monster, 40);
  Expect(pen.LocalAnimals() == 0 && can(pen, PopulationClass::Land) &&
             can(pen, PopulationClass::Monster),
         "hand-placed creatures take no natural room");

  CreaturePopulationCounts world;
  world.naturalWorld = Rules::PassiveWorldLimit;
  Expect(!can(world, PopulationClass::Land) &&
             can(world, PopulationClass::Monster),
         "animals far away cannot fill the monsters' share of the world");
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
