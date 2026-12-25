#include "Activity/Helpers/FlightPlanner.h"
#include "Activity/Helpers/HabitatEscape.h"
#include "Creatures/Stats/CreatureExposure.h"
#include "Test/TestSupport.h"

#include <cmath>
#include <functional>
#include <iostream>

static constexpr cutum::test::FatalExpectations Expect{"creature_habitat_test"};
using namespace cutum;

namespace
{

/// Ground at y=0 (water where `water` says so), solid where `solid` says so.
class UWorldMock : public IUWorldPerception
{
public:
  std::function<bool(const glm::vec3 &)> solid = [](const glm::vec3 &)
  { return false; };
  std::function<bool(const glm::vec3 &)> water = [](const glm::vec3 &)
  { return false; };
  CreatureSurroundings around;
  std::optional<glm::vec3> refuge;

  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override { return std::nullopt; }
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &,
                                            float) const override { return {}; }
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &, float,
                                 CreatureId) const override { return {}; }
  bool CreaturesClearAt(const glm::vec3 &, const glm::vec3 &,
                        CreatureId) const override { return true; }
  std::optional<glm::vec3> GetCreatureBodyOrigin(CreatureId) const override
  { return std::nullopt; }
  bool CanCreatureOccupyAt(CreatureHabitat, const glm::vec3 &,
                           const glm::vec3 &) const override { return true; }
  bool HabitatAllowsAt(CreatureHabitat, const glm::vec3 &,
                       const glm::vec3 &) const override { return true; }
  bool HabitatAllowsMovementAt(CreatureHabitat, const glm::vec3 &,
                               const glm::vec3 &) const override { return true; }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }
  bool BlocksClearAt(const glm::vec3 &p, const glm::vec3 &) const override
  { return p.y >= 0.f && !solid(p); }
  std::optional<CreatureSurfaceBelow>
  SurfaceBelow(const glm::vec3 &p) const override
  {
    return CreatureSurfaceBelow{solid(p) ? p.y + 1.f : 0.f, water(p)};
  }
  CreatureSurroundings SampleSurroundings(const glm::vec3 &,
                                          const glm::vec3 &) const override
  { return around; }
  std::optional<glm::vec3> FindRefuge(CreatureHabitat, const glm::vec3 &,
                                      const glm::vec3 &) const override
  { return refuge; }
};

class USinkMock : public IUCreatureActivitySink
{
public:
  CreatureIntent last;
  int orders{0};
  std::optional<CreatureActivityView> GetCreatureView(CreatureId) const override
  { return std::nullopt; }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId) const override { return std::nullopt; }
  void SetIntent(CreatureId, const CreatureIntent &intent) override
  { last = intent; ++orders; }
  const UWorld &GetWorld() const override { std::abort(); }
};

/// Seconds until a creature with a full reserve is dead; -1: it lives.
float SecondsToDeath(CreatureHabitat habitat, const CreatureEcologyParams &eco,
                     const CreatureSurroundings &at)
{
  float breath = 100.f, health = 40.f;
  for (int t = 1; t <= 600; ++t)
  {
    const auto step =
        CreatureExposure::Step(habitat, eco, at, breath, 100.f, 40.f, 1.f);
    breath = step.breath;
    health -= step.damage;
    if (health <= 0.01f)
    {
      return static_cast<float>(t);
    }
  }
  return -1.f;
}

void TestExposure()
{
  using H = CreatureHabitat;
  const CreatureEcologyParams plain;
  CreatureEcologyParams crab, proof;
  crab.outOfHabitatSec = 120.f;
  proof.fireproof = true;
  const CreatureSurroundings dry{false, false, false, true};
  const CreatureSurroundings wading{true, false, false, true};
  const CreatureSurroundings swimming{true, false, false, false};
  const CreatureSurroundings under{true, true, false, false};
  const CreatureSurroundings lava{false, false, true, true};

  Expect(SecondsToDeath(H::Terrestrial, plain, dry) < 0, "cow on land lives");
  Expect(SecondsToDeath(H::Terrestrial, plain, wading) < 0, "wading is free");
  const float drown = SecondsToDeath(H::Terrestrial, plain, under);
  const float swim = SecondsToDeath(H::Terrestrial, plain, swimming);
  Expect(drown >= 22 && drown <= 27, "held under: 15 s and then ten more");
  Expect(swim >= 65 && swim <= 72, "swimming tires four times slower");
  const float fish = SecondsToDeath(H::Aquatic, plain, dry);
  Expect(fish >= 22 && fish <= 27, "a fish on land does not last");
  Expect(SecondsToDeath(H::Aquatic, plain, under) < 0, "a fish in water lives");
  Expect(SecondsToDeath(H::Aquatic, crab, dry) > 120, "a crab lasts longer");
  const float bird = SecondsToDeath(H::Aerial, plain, under);
  Expect(bird >= 16 && bird <= 19, "a bird under water: 8 s and then ten");
  Expect(SecondsToDeath(H::Amphibious, plain, under) < 0 &&
             SecondsToDeath(H::Amphibious, plain, dry) < 0,
         "seals live in both");
  Expect(SecondsToDeath(H::Terrestrial, plain, lava) == 10.f,
         "lava burns at once");
  Expect(SecondsToDeath(H::Aerial, proof, lava) < 0, "fire spirits do not burn");
  Expect(SecondsToDeath(H::Lava, plain, lava) < 0 &&
             SecondsToDeath(H::Lava, plain, dry) > 30,
         "lava dwellers cool down on land");
  const auto rest =
      CreatureExposure::Step(H::Terrestrial, plain, dry, 0.f, 100.f, 40.f, 1.f);
  Expect(rest.breath > 15.f && rest.damage == 0.f, "back home: it recovers");
}

struct FlightRun
{
  float longestStill{0.f};
  float maxY{-1e9f}, minY{1e9f};
  int landings{0};
  bool hitBlock{false};
  float perchedSec{0.f};
};

FlightRun Fly(const UWorldMock &world, const CreatureEcologyParams &eco,
              glm::vec3 pos, float seconds, unsigned seed)
{
  FlightRun run;
  FlightState state;
  std::mt19937 rng(seed);
  const float dt = 0.05f;
  const glm::vec3 size(0.5f);
  float still = 0.f;
  bool landed = false;
  for (float t = 0.f; t < seconds; t += dt)
  {
    const bool ground = pos.y <= 0.01f;
    const FlightOrder order = FlightPlanner::Step(
        state, world, pos, size, eco, ground && landed, std::nullopt, rng, dt);
    glm::vec3 next = pos;
    if (order.land)
    {
      next.y = std::max(0.f, pos.y - 4.f * dt);
    }
    else
    {
      next += order.dir * (2.2f * order.speedScale * dt);
      next.y = std::max(0.f, next.y);
    }
    if (world.solid(next))
    {
      run.hitBlock = true;
      next = pos;
    }
    run.landings += order.land && !landed;
    landed = order.land;
    run.perchedSec += order.land ? dt : 0.f;
    still = !order.land && glm::distance(next, pos) < 1e-3f ? still + dt : 0.f;
    run.longestStill = std::max(run.longestStill, still);
    pos = next;
    if (t > 10.f)
    {
      run.maxY = std::max(run.maxY, pos.y);
      run.minY = std::min(run.minY, order.land ? 1e9f : pos.y);
    }
  }
  return run;
}

void TestFlight()
{
  CreatureEcologyParams bird;
  CreatureEcologyParams bee;
  bee.altitudeMin = 1.f;
  bee.altitudeMax = 4.f;
  bee.perches = false;
  UWorldMock open;
  UWorldMock sea;
  sea.water = [](const glm::vec3 &) { return true; };
  UWorldMock walls;
  // A box of walls 12 wide: everywhere it goes there is a wall ahead.
  walls.solid = [](const glm::vec3 &p)
  { return std::abs(p.x) > 6.f || std::abs(p.z) > 6.f || p.y > 12.f; };
  for (unsigned seed = 1; seed <= 20; ++seed)
  {
    const FlightRun a = Fly(open, bird, {0.f, 40.f, 0.f}, 240.f, seed);
    Expect(a.longestStill < 0.2f, "a bird in the open never hangs");
    Expect(a.landings >= 2 && a.perchedSec > 10.f, "it sits down now and then");
    Expect(a.maxY < 40.f, "it comes down to its height band");
    const FlightRun b = Fly(sea, bird, {0.f, 8.f, 0.f}, 240.f, seed);
    Expect(b.landings == 0, "it does not land on water");
    Expect(b.minY > 1.f, "nor dip into it");
    const FlightRun c = Fly(open, bee, {0.f, 2.f, 0.f}, 240.f, seed);
    Expect(c.landings == 0 && c.maxY < 5.5f, "insects stay low");
    const FlightRun d = Fly(walls, bird, {0.f, 5.f, 0.f}, 240.f, seed);
    Expect(d.longestStill < 2.f, "walls all around do not stop it for long");
  }
}

void TestStartle()
{
  UWorldMock world;
  CreatureEcologyParams bird;
  std::mt19937 rng(3);
  FlightState state;
  state.started = true;
  state.phase = FlightPhase::Perched;
  state.phaseSec = 15.f;
  const glm::vec3 pos(0.f);
  const auto step = [&](std::optional<glm::vec3> player)
  {
    return FlightPlanner::Step(state, world, pos, glm::vec3(0.5f), bird, true,
                               player, rng, 0.05f);
  };
  Expect(step(glm::vec3(20.f, 0.f, 0.f)).land, "a far player is ignored");
  const FlightOrder off = step(glm::vec3(3.f, 0.f, 0.f));
  Expect(!off.land && off.dir.y > 0.f && off.dir.x < 0.f,
         "a near one sends it up and away");
}

void TestEscape()
{
  UWorldMock world;
  USinkMock sink;
  HabitatEscapeState state;
  CreatureActivityView view;
  view.Id = 5;
  CreatureBehaviorSnapshot body;
  body.locomotion.walkSpeed = 2.f;

  body.habitat = CreatureHabitat::Terrestrial;
  world.around = {false, false, false, true};
  Expect(!TryEscapeToHabitat(state, view, body, world, sink, 0.05f) &&
             sink.orders == 0,
         "at home nothing is ordered");
  world.around = {true, true, false, false};
  world.refuge = glm::vec3(5.f, 0.f, 0.f);
  Expect(TryEscapeToHabitat(state, view, body, world, sink, 0.05f) &&
             sink.last.moveDirWorld.x > 0.99f && sink.last.moveSpeed == 2.f,
         "a cow in water makes for the shore");

  // The bank cannot be climbed: the body stays where it is.
  bool aside = false, back = false;
  for (int i = 0; i < 400; ++i)
  {
    TryEscapeToHabitat(state, view, body, world, sink, 0.05f);
    const bool direct = sink.last.moveDirWorld.x > 0.99f;
    back |= aside && direct;
    aside |= !direct;
    Expect(sink.last.moveSpeed == 2.f, "it never just waits to drown");
  }
  Expect(aside && back, "it tries along the bank, then the bank again");

  state = {};
  body.habitat = CreatureHabitat::Aquatic;
  world.around = {false, false, false, true};
  world.refuge.reset();
  bool hopped = false;
  for (int i = 0; i < 40; ++i)
  {
    Expect(TryEscapeToHabitat(state, view, body, world, sink, 0.05f),
           "a fish on land has no other business");
    Expect(sink.last.moveSpeed == 0.f, "no water near: it does not walk");
    hopped |= sink.last.hopHeight > 0.f;
  }
  Expect(hopped, "but it flops");
  body.habitat = CreatureHabitat::Aerial;
  world.around = {true, true, false, false};
  Expect(TryEscapeToHabitat(state, view, body, world, sink, 0.05f) &&
             sink.last.moveDirWorld.y > 0.9f,
         "a bird under water goes up");
}

} // namespace

int main()
{
  TestExposure();
  TestFlight();
  TestStartle();
  TestEscape();
  std::cout << "creature_habitat_test: ok" << std::endl;
  return 0;
}
