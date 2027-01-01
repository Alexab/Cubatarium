#include "Activity/Agents/NpcRoleActivityAgent.h"
#include "Test/Support/CreatureActivityMocks.h"

#include <cmath>
#include <iostream>
#include <unordered_map>

namespace
{

void Expect(bool cond, const char *msg, int &failures)
{
  if (!cond)
  {
    std::cerr << "npc_role_activity_agent_test: FAILED: " << msg << '\n';
    ++failures;
  }
}

class NpcTestPerception final : public cutum::test::UWorldPerceptionMockBase
{
public:
  float TimeOfDay{0.45f};
  bool Night{false};
  bool Stormy{false};
  std::optional<cutum::ControlledCreatureInfo> Player;
  std::vector<cutum::CreatureNeighborView> Neighbors;
  std::optional<glm::vec3> DroppedItem;
  std::optional<glm::ivec3> FarmBlock;
  cutum::CreatureSurroundings Surroundings;

  std::optional<cutum::ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override
  {
    return Player;
  }
  std::vector<cutum::CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &, float,
                                 cutum::CreatureId skip) const override
  {
    std::vector<cutum::CreatureNeighborView> out;
    for (const auto &n : Neighbors)
      if (n.Id != skip)
        out.push_back(n);
    return out;
  }
  std::optional<glm::vec3>
  GetCreatureBodyOrigin(cutum::CreatureId id) const override
  {
    if (Player && Player->Id == id)
      return Player->bodyOrigin;
    for (const auto &n : Neighbors)
      if (n.Id == id)
        return n.bodyOrigin;
    return std::nullopt;
  }
  cutum::CreatureSurroundings SampleSurroundings(const glm::vec3 &,
                                                 const glm::vec3 &) const override
  {
    return Surroundings;
  }
  float GetTimeOfDayNormalized() const override { return TimeOfDay; }
  bool IsNightTime() const override { return Night; }
  bool IsStormyWeather() const override { return Stormy; }
  std::optional<glm::vec3>
  FindNearestDroppedItem(const glm::vec3 &, float) const override
  {
    return DroppedItem;
  }
  std::optional<glm::ivec3>
  FindNearestBlockByName(const glm::vec3 &, int, int,
                         const std::vector<std::string> &) const override
  {
    return FarmBlock;
  }
};

class NpcTestSink final : public cutum::IUCreatureActivitySink
{
public:
  std::unordered_map<cutum::CreatureId, cutum::CreatureActivityView> Views;
  std::unordered_map<cutum::CreatureId, cutum::NpcProfile> Profiles;
  std::unordered_map<cutum::CreatureId, cutum::CreatureIntent> Intents;
  std::unordered_map<cutum::CreatureId, float> HealthFracs;
  std::unordered_map<cutum::CreatureId, bool> HasBow;
  std::unordered_map<uint64_t, bool> HostilePairs;
  std::optional<std::pair<cutum::CreatureId, glm::vec3>> Prey;
  std::optional<std::pair<cutum::CreatureId, glm::vec3>> AlarmTarget;
  bool AllowEdits{true};
  int EatCount{0};
  int FarmTendCount{0};
  int CraftCount{0};

  static uint64_t PairKey(cutum::CreatureId a, cutum::CreatureId b)
  {
    return (a << 32) ^ b;
  }

  std::optional<cutum::CreatureActivityView>
  GetCreatureView(cutum::CreatureId id) const override
  {
    const auto it = Views.find(id);
    return it == Views.end() ? std::nullopt : std::optional(it->second);
  }
  std::optional<cutum::CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(cutum::CreatureId) const override
  {
    cutum::CreatureBehaviorSnapshot snap;
    snap.behavior.aggroRadius = 16.f;
    snap.behavior.attackRange = 1.8f;
    snap.behavior.attackCooldown = 1.0f;
    snap.behavior.moveSpeed = 3.5f;
    snap.locomotion.walkSpeed = 4.3f;
    return snap;
  }
  void SetIntent(cutum::CreatureId id, const cutum::CreatureIntent &i) override
  {
    Intents[id] = i;
  }
  const cutum::UWorld &GetWorld() const override
  {
    return *reinterpret_cast<const cutum::UWorld *>(1);
  }
  std::optional<cutum::NpcProfile>
  GetNpcProfile(cutum::CreatureId id) const override
  {
    const auto it = Profiles.find(id);
    return it == Profiles.end() ? std::nullopt : std::optional(it->second);
  }
  float GetCreatureHealthFraction(cutum::CreatureId id) const override
  {
    const auto it = HealthFracs.find(id);
    return it == HealthFracs.end() ? 1.f : it->second;
  }
  bool HasReadyRangedWeapon(cutum::CreatureId id) const override
  {
    const auto it = HasBow.find(id);
    return it != HasBow.end() && it->second;
  }
  bool SelectCombatWeapon(cutum::CreatureId, bool) override { return true; }
  bool TryEatFoodFromInventory(cutum::CreatureId) override
  {
    ++EatCount;
    return true;
  }
  bool TryCraftRoleSupplies(cutum::CreatureId) override
  {
    ++CraftCount;
    return true;
  }
  bool AllowsBotWorldEdits(cutum::CreatureId, bool) const override
  {
    return AllowEdits;
  }
  bool IsFactionHostile(cutum::CreatureId a,
                        cutum::CreatureId b) const override
  {
    const auto it = HostilePairs.find(PairKey(a, b));
    return it != HostilePairs.end() && it->second;
  }
  std::optional<std::pair<cutum::CreatureId, glm::vec3>>
  FindFactionAlarmTarget(cutum::CreatureId, const glm::vec3 &) const override
  {
    return AlarmTarget;
  }
  std::optional<std::pair<cutum::CreatureId, glm::vec3>>
  FindHuntablePrey(cutum::CreatureId, const glm::vec3 &, float) const override
  {
    return Prey;
  }
  bool TryTendFarmBlock(cutum::CreatureId, const glm::ivec3 &) override
  {
    ++FarmTendCount;
    return true;
  }
};

} // namespace

int main()
{
  using namespace cutum;
  int failures = 0;

  UNpcRoleActivityAgent agent;
  CreatureBehaviorParams params;
  params.aggroRadius = 16.f;
  params.attackRange = 1.8f;

  // 1. Companion follows owner and obeys Stay order.
  {
    NpcTestPerception perc;
    NpcTestSink sink;
    perc.Player = ControlledCreatureInfo{1, glm::vec3(12, 65.6f, 0),
                                         glm::vec3(12, 64, 0), PlayerGait::Walk};
    CreatureActivityView compView;
    compView.Id = 10;
    compView.typeId = "bot";
    compView.bodyOrigin = glm::vec3(0, 64, 0);
    sink.Views[10] = compView;
    NpcProfile p;
    p.RoleId = "companion";
    p.Faction = FactionId::Player;
    p.OwnerId = 1;
    p.Order = CompanionOrder::Follow;
    sink.Profiles[10] = p;
    agent.OnCreatureAdded(10, params);

    agent.TickCreature(10, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(10) == "role_companion",
           "companion runs role_companion task", failures);
    Expect(sink.Intents[10].moveSpeed > 0.f && sink.Intents[10].moveDirWorld.x > 0.5f,
           "companion steers toward owner when Follow", failures);

    sink.Profiles[10].Order = CompanionOrder::Stay;
    agent.TickCreature(10, perc, sink, 0.05f);
    Expect(sink.Intents[10].moveSpeed == 0.f,
           "companion stops when ordered Stay", failures);
    agent.OnCreatureRemoved(10);
  }

  // 2. Farmer tends crops by day, flees bandits, sleeps at night.
  {
    NpcTestPerception perc;
    NpcTestSink sink;
    CreatureActivityView view;
    view.Id = 20;
    view.typeId = "bot";
    view.bodyOrigin = glm::vec3(0, 64, 0);
    sink.Views[20] = view;
    NpcProfile p;
    p.RoleId = "farmer";
    p.Faction = FactionId::Villagers;
    p.HomePos = glm::vec3(0, 64, 0);
    p.HasHome = true;
    p.WorkPos = glm::vec3(0, 64, 0);
    p.HasWork = true;
    p.BedPos = glm::vec3(0, 64, 0);
    p.HasBed = true;
    sink.Profiles[20] = p;
    perc.FarmBlock = glm::ivec3(1, 64, 0);
    agent.OnCreatureAdded(20, params);

    agent.TickCreature(20, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(20) == "role_farmer" && sink.FarmTendCount == 1,
           "farmer tends nearby crop block in daytime", failures);

    // Night -> sleep
    perc.Night = true;
    perc.TimeOfDay = 0.90f;
    agent.TickCreature(20, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(20) == "shelter_and_sleep" &&
               sink.Intents[20].wantSleep,
           "farmer sleeps at bed at night", failures);

    // Bandit appears -> civilian farmer flees!
    perc.Night = false;
    perc.TimeOfDay = 0.45f;
    perc.Neighbors.push_back({99, glm::vec3(4, 64, 0)});
    sink.HostilePairs[NpcTestSink::PairKey(20, 99)] = true;
    agent.TickCreature(20, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(20) == "combat_or_flee" &&
               sink.Intents[20].wantSprint &&
               sink.Intents[20].Influence.Channel == InfluenceChannel::None,
           "civilian farmer flees hostile bandit instead of attacking", failures);
    agent.OnCreatureRemoved(20);
  }

  // 3. Hunter stalks prey and fires ballistic arrow (InfluenceChannel::Ranged).
  {
    NpcTestPerception perc;
    NpcTestSink sink;
    CreatureActivityView view;
    view.Id = 30;
    view.typeId = "bot";
    view.bodyOrigin = glm::vec3(0, 64, 0);
    sink.Views[30] = view;
    NpcProfile p;
    p.RoleId = "hunter";
    p.Faction = FactionId::Villagers;
    p.HomePos = glm::vec3(0, 64, 0);
    p.HasHome = true;
    sink.Profiles[30] = p;
    sink.HasBow[30] = true;
    sink.Prey = std::make_pair(CreatureId{77}, glm::vec3(12, 64, 0));
    agent.OnCreatureAdded(30, params);

    agent.TickCreature(30, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(30) == "role_hunter",
           "hunter executes role_hunter", failures);
    Expect(sink.Intents[30].Influence.Channel == InfluenceChannel::Ranged &&
               sink.Intents[30].Influence.TargetId == 77 &&
               sink.Intents[30].wantCrouch,
           "hunter crouches and fires ranged arrow at prey within range",
           failures);
    agent.OnCreatureRemoved(30);
  }

  // 4. Bandit Archer engages player at standoff via Ranged, Raider via Melee.
  {
    NpcTestPerception perc;
    NpcTestSink sink;
    perc.Player = ControlledCreatureInfo{1, glm::vec3(10, 65.6f, 0),
                                         glm::vec3(10, 64, 0), PlayerGait::Walk};
    CreatureActivityView archer;
    archer.Id = 40;
    archer.typeId = "bot";
    archer.bodyOrigin = glm::vec3(0, 64, 0);
    sink.Views[40] = archer;
    NpcProfile ap;
    ap.RoleId = "bandit_archer";
    ap.Faction = FactionId::Bandits;
    sink.Profiles[40] = ap;
    sink.HasBow[40] = true;
    sink.HostilePairs[NpcTestSink::PairKey(40, 1)] = true;
    agent.OnCreatureAdded(40, params);

    agent.TickCreature(40, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(40) == "combat_or_flee" &&
               sink.Intents[40].Influence.Channel == InfluenceChannel::Ranged &&
               sink.Intents[40].Influence.TargetId == 1,
           "bandit archer fires ranged arrow at player", failures);

    // Self-care priority when hungry and out of combat
    sink.HostilePairs.clear();
    sink.Views[40].satiety = 0.3f;
    agent.TickCreature(40, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(40) == "self_care" && sink.EatCount == 1,
           "hungry NPC eats food from inventory", failures);

    // Escape lava beats everything
    perc.Surroundings.inLava = true;
    agent.TickCreature(40, perc, sink, 0.05f);
    Expect(agent.GetActiveTaskName(40) == "escape_hazard" &&
               sink.Intents[40].wantJump,
           "escape_hazard overrides all other tasks in lava", failures);
    agent.OnCreatureRemoved(40);
  }

  if (failures != 0)
    return 1;
  std::cout << "npc_role_activity_agent_test: OK\n";
  return 0;
}
