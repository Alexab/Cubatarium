#include "Activity/Agents/WanderActivityAgent.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Groups/GroupMembership.h"
#include "Activity/Groups/GroupSteering.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Test/TestSupport.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>

namespace cutum
{
std::filesystem::path GetExecutableDirectory()
{
  return std::filesystem::temp_directory_path();
}
} // namespace cutum

static constexpr cutum::test::FatalExpectations Expect{"creature_group_test"};
using namespace cutum;

namespace
{

/// Flat open ground (or open water / air) with bodies that do as told.
class UMeadow : public IUWorldPerception, public IUCreatureActivitySink
{
public:
  struct Body
  {
    glm::vec3 pos{0.f};
    CreatureIntent intent;
    std::string type{"sheep"};
    bool carried{false};
  };
  std::map<CreatureId, Body> bodies;
  UCreatureGroupRegistry groups;
  bool groupsOn{true};
  CreatureBehaviorSnapshot species;
  /// A wall at x 8 to 9, this far to both sides of z 0.
  float wallHalf{0.f};
  /// Bodies ahead at x 5 to 7 and on the left from z 1 on: only the right side
  /// is open, further off.
  bool corner{false};
  bool InWall(const glm::vec3 &p) const
  { return p.x > 7.5f && p.x < 9.5f && std::abs(p.z) < wallHalf; }

  void Step(float dt)
  {
    for (auto &[id, body] : bodies)
    {
      const glm::vec3 next =
          body.pos + body.intent.moveDirWorld * body.intent.moveSpeed * dt;
      // Slide along the wall, as the motor does.
      const glm::vec3 along(body.pos.x, next.y, next.z);
      body.pos = !InWall(next) ? next : !InWall(along) ? along : body.pos;
      if (body.intent.land)
      {
        body.pos.y = std::max(0.f, body.pos.y - 4.f * dt);
      }
      body.pos.y = std::max(0.f, body.pos.y);
    }
    groups.Tick(dt);
  }
  /// Mean distance of the bodies from their common centre.
  float Spread() const
  {
    glm::vec3 center(0.f);
    for (const auto &[id, body] : bodies)
    {
      center += body.pos / static_cast<float>(bodies.size());
    }
    float sum = 0.f;
    for (const auto &[id, body] : bodies)
    {
      sum += glm::distance(body.pos, center);
    }
    return sum / static_cast<float>(bodies.size());
  }

  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override { return std::nullopt; }
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &,
                                            float) const override { return {}; }
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip) const override
  {
    std::vector<CreatureNeighborView> out;
    for (const auto &[id, body] : bodies)
    {
      if (id != skip && glm::distance(body.pos, center) <= radius)
      {
        out.push_back({id, body.pos});
      }
    }
    return out;
  }
  bool CreaturesClearAt(const glm::vec3 &at, const glm::vec3 &,
                        CreatureId) const override
  {
    return !corner || !((at.x > 5.f && at.x < 7.f && at.z > -3.f) ||
                        (at.x > 2.f && at.x < 7.f && at.z > 1.f));
  }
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
  { return !InWall(at); }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }
  std::optional<CreatureSurfaceBelow>
  SurfaceBelow(const glm::vec3 &) const override
  { return CreatureSurfaceBelow{0.f, false}; }

  std::optional<CreatureActivityView> GetCreatureView(CreatureId id) const override
  {
    const auto it = bodies.find(id);
    if (it == bodies.end())
    {
      return std::nullopt;
    }
    CreatureActivityView view;
    view.Id = id;
    view.bodyOrigin = it->second.pos;
    view.typeId = it->second.type;
    view.onGround = it->second.pos.y <= 0.01f;
    return view;
  }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId) const override { return species; }
  void SetIntent(CreatureId id, const CreatureIntent &intent) override
  {
    bodies[id].intent = intent;
    if (groupsOn)
    {
      groups.PublishCourse(id, {intent.moveDirWorld, intent.moveSpeed > 0.f,
                                intent.land});
    }
  }
  const UWorld &GetWorld() const override { std::abort(); }
  UCreatureGroupRegistry *Groups() override
  { return groupsOn ? &groups : nullptr; }
  std::optional<glm::vec3> LeaderOrigin(CreatureId id) const override
  {
    const auto it = bodies.find(id);
    return it != bodies.end() && !it->second.carried
               ? std::optional<glm::vec3>(it->second.pos)
               : std::nullopt;
  }
};

void TestRegistry()
{
  UCreatureGroupRegistry groups;
  const auto herd = groups.Create(1, "sheep");
  Expect(groups.Join(herd, 2, "sheep") && groups.Join(herd, 3, "sheep"),
         "sheep join sheep");
  Expect(!groups.Join(herd, 4, "cow"), "a cow does not");
  Expect(groups.LeaderToFollow(1) == 0 && groups.LeaderToFollow(3) == 1 &&
             groups.LeaderToFollow(99) == 0,
         "everyone but the leader and loners follows");
  Expect(groups.IndexOf(1) == 0 && groups.IndexOf(3) == 2, "places by joining");

  groups.PublishCourse(1, {glm::vec3(1, 0, 0), true, false});
  groups.PublishCourse(2, {glm::vec3(0, 0, 1), true, false});
  Expect(groups.Find(3)->course.dir.x == 1.f, "only the leader sets the course");

  groups.RaiseAlarm(3, 77, glm::vec3(5, 0, 0), 5.f);
  groups.RaiseAlarm(2, 77, glm::vec3(6, 0, 0), 2.f);
  Expect(groups.Find(1)->alarmSec == 5.f && groups.Find(1)->alarmAt.x == 6.f,
         "a later alarm moves the threat and does not shorten the fright");
  groups.ShareTarget(2, 50, 1.f);
  groups.Tick(2.f);
  Expect(groups.Find(1)->alarmSec == 3.f && groups.Find(1)->target == 0,
         "alarm and target run out");

  groups.Leave(1);
  Expect(groups.LeaderToFollow(3) == 2 && !groups.Find(3)->course.moving,
         "the next in line leads and the old course is forgotten");
  groups.Leave(2);
  groups.Leave(3);
  Expect(groups.GroupCount() == 0 && groups.GroupOf(3) == 0,
         "an empty group is gone");
  Expect(!groups.Join(herd, 5, "sheep"), "and cannot be joined");

  UCreatureGroupRegistry loaded;
  loaded.Restore(9, 21, "wolf");
  loaded.Restore(9, 22, "wolf");
  loaded.Restore(0, 23, "wolf");
  Expect(loaded.CompanionCount() == 2 && loaded.GroupOf(23) == 0,
         "saved groups come back, creatures saved without one stay loners");
  Expect(loaded.Create(30, "cow") == 10, "new numbers do not hit saved ones");

  UCreatureGroupRegistry restored;
  restored.RestoreMembers({{3, 5, "wolf", 2}, {3, 7, "wolf", 0},
                           {3, 8, "wolf", 1}, {3, 4, "wolf", 2},
                           {4, 9, "cow"}, {4, 6, "cow"}});
  Expect(restored.Find(5) && restored.Find(5)->Leader() == 7 &&
             restored.Find(9) && restored.Find(9)->Leader() == 6,
         "saved order wins, legacy herds elect by id");
  restored.Leave(7);
  Expect(restored.Find(5) && restored.Find(5)->Leader() == 8,
         "the first surviving member succeeds the leader");
  restored.Leave(8);
  Expect(restored.Find(5) && restored.Find(5)->Leader() == 4,
         "duplicate positions break ties by id");
}

void TestSteering()
{
  const glm::vec3 sheep(0.9f, 1.1f, 1.4f);
  GroupLead lead;
  lead.pos = glm::vec3(50, 0, 0);
  lead.groupSize = 5;
  bool following = false;
  const auto back = GroupSteering::Herd(following, glm::vec3(0), lead, sheep);
  Expect(back && back->dir.x > 0.99f && back->speedScale > 1.f && following,
         "a straggler walks back, a bit faster");
  const float radius = GroupSteering::HerdRadius(5, sheep);
  Expect(GroupSteering::Herd(following, glm::vec3(50 - radius, 0, 0), lead,
                             sheep)
             .has_value(),
         "it does not stop at the rim");
  Expect(!GroupSteering::Herd(following, glm::vec3(50 - radius * .5f, 0, 0),
                              lead, sheep) &&
             !following,
         "but inside it is free again");
  Expect(!GroupSteering::Herd(following, glm::vec3(50 - radius * 1.2f, 0, 0),
                              lead, sheep),
         "and may drift a little before turning back");

  lead.courseDir = glm::vec3(0, 0, 1);
  lead.moving = true;
  const auto with = GroupSteering::School(glm::vec3(50, 0, -1),
                                          glm::vec3(1, 0, 0), lead, sheep);
  Expect(with.dir.z > 0.99f, "close to the leader: its course");
  const auto late = GroupSteering::School(glm::vec3(20, 0, 0),
                                          glm::vec3(1, 0, 0), lead, sheep);
  Expect(late.dir.x > 0.99f && late.speedScale > 1.3f,
         "left behind: straight to it and faster");

  const glm::vec3 prey(20, 0, 0);
  const auto left = GroupSteering::PackApproach(glm::vec3(0), prey, 1);
  const auto right = GroupSteering::PackApproach(glm::vec3(0), prey, 2);
  Expect(GroupSteering::PackApproach(glm::vec3(0), prey, 0) == prey &&
             left.z * right.z < 0.f,
         "a pack comes from different sides");
  Expect(GroupSteering::PackApproach(glm::vec3(17, 0, 0), prey, 1) == prey,
         "and closes in at the end");
}

void TestMembership()
{
  UMeadow meadow;
  meadow.species.ecology.groupMax = 3;
  for (CreatureId id = 1; id <= 5; ++id)
  {
    meadow.bodies[id].pos = glm::vec3(static_cast<float>(id), 0, 0);
  }
  meadow.bodies[9].type = "cow";
  std::map<CreatureId, GroupMemberState> state;
  const auto run = [&](float seconds)
  {
    for (float t = 0.f; t < seconds; t += 0.5f)
    {
      for (auto &[id, body] : meadow.bodies)
      {
        MaintainGroup(state[id], *meadow.GetCreatureView(id), meadow.species,
                      meadow, meadow, 0.5f);
      }
    }
  };
  run(30.f);
  for (CreatureId id = 1; id <= 5; ++id)
  {
    const auto *group = meadow.groups.Find(id);
    Expect(group && group->members.size() <= 3 && group->species == "sheep",
           "loners join kin, no group grows past its limit");
  }
  Expect(!meadow.groups.Find(9), "a cow among sheep stays alone");

  const CreatureId follower = meadow.groups.LeaderToFollow(2) ? 2 : 1;
  const CreatureId leader = meadow.groups.LeaderToFollow(follower);
  meadow.bodies[follower].pos = glm::vec3(200, 0, 0);
  run(10.f);
  Expect(meadow.groups.LeaderToFollow(follower) == leader,
         "a straggler does not give up at once");
  run(10.f);
  Expect(meadow.groups.LeaderToFollow(follower) == 0, "but it does in the end");

  UMeadow alone;
  alone.species.ecology.groupMax = 1;
  alone.bodies[1];
  alone.bodies[2];
  GroupMemberState one;
  for (int i = 0; i < 100; ++i)
  {
    MaintainGroup(one, *alone.GetCreatureView(1), alone.species, alone, alone,
                  0.5f);
  }
  Expect(alone.groups.GroupCount() == 0, "solitary species never group");
}

/// Mean spread over the last half of two minutes of roaming.
float Roam(CreatureHabitat habitat, bool groups, unsigned seed,
           float *speed = nullptr)
{
  UMeadow meadow;
  meadow.groupsOn = groups;
  meadow.species.habitat = habitat;
  meadow.species.locomotion.walkSpeed = 2.f;
  meadow.species.locomotion.flySpeed = 2.f;
  meadow.species.ecology.groupMax = 10;
  meadow.species.boundsSize = glm::vec3(0.8f);
  if (habitat == CreatureHabitat::Terrestrial)
  {
    meadow.species.behavior.wanderPauseMin = 1.5f;
    meadow.species.behavior.wanderPauseMax = 5.f;
  }
  ActivitySteeringRng().seed(seed);
  UWanderActivityAgent agent;
  UCreatureGroupRegistry::GroupId kin = 0;
  for (CreatureId id = 1; id <= 6; ++id)
  {
    meadow.bodies[id].pos =
        glm::vec3(static_cast<float>(id % 3) * 1.5f, 6.f,
                  static_cast<float>(id / 3) * 1.5f);
    if (habitat == CreatureHabitat::Terrestrial)
    {
      meadow.bodies[id].pos.y = 0.f;
    }
    agent.OnCreatureAdded(id, meadow.species.behavior);
    if (!meadow.groups.Join(kin, id, "sheep"))
    {
      kin = meadow.groups.Create(id, "sheep");
    }
  }
  const float dt = 0.05f;
  float sum = 0.f, path = 0.f;
  int samples = 0;
  for (int i = 0; i < 2400; ++i)
  {
    const glm::vec3 before = meadow.bodies[1].pos;
    agent.Tick(meadow, meadow, dt);
    meadow.Step(dt);
    path += glm::distance(before, meadow.bodies[1].pos);
    if (i >= 1200)
    {
      sum += meadow.Spread();
      ++samples;
    }
  }
  if (speed)
  {
    *speed = path / 120.f;
  }
  return sum / static_cast<float>(samples);
}

void TestRoaming()
{
  for (const auto &[habitat, limit, name] :
       {std::tuple{CreatureHabitat::Terrestrial, 9.f, "herd"},
        std::tuple{CreatureHabitat::Aquatic, 6.f, "school"},
        std::tuple{CreatureHabitat::Aerial, 9.f, "flock"}})
  {
    float together = 0.f, apart = 0.f, worst = 0.f;
    for (unsigned seed = 1; seed <= 12; ++seed)
    {
      float speed = 0.f;
      const float spread = Roam(habitat, true, seed, &speed);
      worst = std::max(worst, spread);
      together += spread / 12.f;
      apart += Roam(habitat, false, seed) / 12.f;
      Expect(speed > 0.4f, "a group still goes places");
    }
    std::cout << name << ": spread " << together << " (worst " << worst
              << ") against " << apart << " without groups\n";
    Expect(worst < limit, "the group stays together on every seed");
    Expect(together < 0.5f * apart, "and far closer than strangers do");
  }
}

void TestWallBetween()
{
  // The straggler has to walk around a wall between it and the leader.
  int arrived = 0;
  float longest = 0.f;
  for (unsigned seed = 1; seed <= 20; ++seed)
  {
    UMeadow meadow;
    meadow.wallHalf = 5.f;
    meadow.species.locomotion.walkSpeed = 2.f;
    meadow.species.ecology.groupMax = 8;
    meadow.species.boundsSize = glm::vec3(0.8f);
    meadow.bodies[1].pos = glm::vec3(20.f, 0.f, 0.f);
    meadow.bodies[2].pos = glm::vec3(0.f);
    meadow.groups.Join(meadow.groups.Create(1, "sheep"), 2, "sheep");
    ActivitySteeringRng().seed(seed);
    UWanderActivityAgent agent; // the leader stands: it is no member
    agent.OnCreatureAdded(2, meadow.species.behavior);
    for (float t = 0.f; t < 90.f; t += 0.05f)
    {
      agent.Tick(meadow, meadow, 0.05f);
      meadow.Step(0.05f);
      if (glm::distance(meadow.bodies[1].pos, meadow.bodies[2].pos) < 7.f)
      {
        ++arrived;
        longest = std::max(longest, t);
        break;
      }
    }
  }
  std::cout << "wall: " << arrived << " of 20 came around, the slowest in "
            << longest << " s\n";
  Expect(arrived >= 18, "a wall does not hold a straggler for good");
}

void TestBodyInTheWay()
{
  // Others stand between a follower and its leader: round, not to and fro.
  int turns = 0, arrived = 0;
  for (unsigned seed = 1; seed <= 10; ++seed)
  {
    UMeadow meadow;
    meadow.species.locomotion.walkSpeed = 2.f;
    meadow.species.ecology.groupMax = 8;
    meadow.species.boundsSize = glm::vec3(1.1f, 1.3f, 1.8f);
    meadow.bodies[1].pos = glm::vec3(20.f, 0.f, 0.f);
    meadow.bodies[2].pos = glm::vec3(0.f);
    meadow.corner = true;
    meadow.groups.Join(meadow.groups.Create(1, "sheep"), 2, "sheep");
    ActivitySteeringRng().seed(seed);
    UWanderActivityAgent agent;
    agent.OnCreatureAdded(2, meadow.species.behavior);
    glm::vec3 before(0.f);
    for (float t = 0.f; t < 40.f; t += 0.05f)
    {
      agent.Tick(meadow, meadow, 0.05f);
      meadow.Step(0.05f);
      const glm::vec3 dir = meadow.bodies[2].intent.moveDirWorld;
      turns += glm::dot(dir, before) < -0.2f ? 1 : 0;
      before = dir;
      if (glm::distance(meadow.bodies[1].pos, meadow.bodies[2].pos) < 8.f)
      {
        ++arrived;
        break;
      }
    }
  }
  std::cout << "body in the way: " << arrived << " of 10 arrived, " << turns
            << " sharp turns\n";
  Expect(arrived == 10 && turns <= 30, "a body in the way is walked around");
}

void TestFlockRests()
{
  // When the leader sits the others come down beside it, and follow it up.
  UMeadow meadow;
  meadow.species.habitat = CreatureHabitat::Aerial;
  meadow.species.locomotion.flySpeed = 2.5f;
  meadow.species.ecology.groupMax = 8;
  meadow.species.boundsSize = glm::vec3(0.6f);
  ActivitySteeringRng().seed(5);
  UWanderActivityAgent agent;
  UCreatureGroupRegistry::GroupId kin = 0;
  for (CreatureId id = 1; id <= 4; ++id)
  {
    meadow.bodies[id].pos = glm::vec3(static_cast<float>(id) * 1.5f, 6.f, 0.f);
    agent.OnCreatureAdded(id, meadow.species.behavior);
    if (!meadow.groups.Join(kin, id, "sheep"))
    {
      kin = meadow.groups.Create(id, "sheep");
    }
  }
  float allSat = 0.f, strayedSat = 0.f, total = 0.f;
  for (int i = 0; i < 12000; ++i)
  {
    agent.Tick(meadow, meadow, 0.05f);
    meadow.Step(0.05f);
    int sat = 0;
    for (const auto &[id, body] : meadow.bodies)
    {
      sat += body.intent.land ? 1 : 0;
    }
    allSat += sat == 4 ? 0.05f : 0.f;
    strayedSat += sat > 0 && !meadow.bodies[1].intent.land ? 0.05f : 0.f;
    total += 0.05f;
  }
  std::cout << "flock: all four sat " << allSat << " s of " << total
            << ", without the leader " << strayedSat << " s\n";
  Expect(allSat > 20.f, "the flock rests together");
  Expect(strayedSat < 0.5f * allSat, "and leaves with its leader");
}

void TestCarriedLeader()
{
  UMeadow meadow;
  meadow.bodies[1];
  meadow.bodies[2];
  const auto herd = meadow.groups.Create(1, "sheep");
  meadow.groups.Join(herd, 2, "sheep");
  Expect(LeadFor(2, meadow).has_value() && !LeadFor(1, meadow),
         "a follower has a lead, the leader has none");
  meadow.bodies[1].carried = true;
  Expect(!LeadFor(2, meadow), "a carried leader leads nobody");
  meadow.groupsOn = false;
  meadow.bodies[1].carried = false;
  Expect(!LeadFor(2, meadow), "groups can be switched off");
}

} // namespace

int main()
{
  TestRegistry();
  TestSteering();
  TestMembership();
  TestCarriedLeader();
  TestRoaming();
  TestWallBetween();
  TestBodyInTheWay();
  TestFlockRests();
  std::cout << "creature_group_test: ok" << std::endl;
  return 0;
}
