#include "Activity/Agents/NpcRoleActivityAgent.h"
#include "Test/Support/CreatureActivityMocks.h"
#include "Test/TestSupport.h"
#include <iostream>
#include <unordered_map>
#include <vector>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "npc_all_roles_and_village_test"};

namespace
{

class UVillagePerceptionMock final : public cutum::test::UWorldPerceptionMockBase
{
public:
  float TimeOfDay{0.40f};
  bool Night{false};
  bool Stormy{false};
  std::vector<CreatureNeighborView> Actors;
  std::optional<glm::vec3> WaterShore;
  std::optional<glm::ivec3> NearestBlock;

  float GetTimeOfDayNormalized() const override { return TimeOfDay; }
  bool IsNightTime() const override { return Night; }
  bool IsStormyWeather() const override { return Stormy; }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }

  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip_id) const override
  {
    std::vector<CreatureNeighborView> out;
    for (const auto &a : Actors)
    {
      if (a.Id == skip_id)
        continue;
      if (glm::distance(center, a.bodyOrigin) <= radius)
        out.push_back(a);
    }
    return out;
  }

  std::optional<glm::ivec3>
  FindNearestBlockByName(const glm::vec3 &, int, int,
                         const std::vector<std::string> &) const override
  {
    return NearestBlock;
  }

  std::optional<glm::vec3> FindNearestWaterShore(const glm::vec3 &,
                                                 int) const override
  {
    return WaterShore;
  }
};

class UVillageSinkMock final : public IUCreatureActivitySink
{
public:
  struct ActorData
  {
    CreatureActivityView View;
    CreatureBehaviorSnapshot Snap;
    NpcProfile Profile;
    CreatureIntent LastIntent;
  };

  std::unordered_map<CreatureId, ActorData> Actors;
  bool AllowRoleEdits{true};
  bool AllowAutonomousEdits{false};
  int ShearedCount{0};
  int FishedCount{0};
  int CookedCount{0};
  int ForgedCount{0};
  int DepositedCount{0};
  std::optional<std::pair<CreatureId, glm::vec3>> AlarmTarget;

  void AddNpc(CreatureId id, const std::string &role, FactionId faction,
              const glm::vec3 &pos, const glm::vec3 &workPos,
              const glm::vec3 &bedPos)
  {
    ActorData d;
    d.View.Id = id;
    d.View.typeId = "bot";
    d.View.bodyOrigin = pos;
    d.View.onGround = true;
    d.View.satiety = 1.0f;
    d.Snap.behavior.moveSpeed = 3.0f;
    d.Snap.behavior.aggroRadius = 18.f;
    d.Snap.locomotion.walkSpeed = 3.0f;
    d.Snap.habitat = CreatureHabitat::Terrestrial;
    d.Profile.RoleId = role;
    d.Profile.Faction = faction;
    d.Profile.HasHome = true;
    d.Profile.HomePos = bedPos;
    d.Profile.HasWork = true;
    d.Profile.WorkPos = workPos;
    d.Profile.HasBed = true;
    d.Profile.BedPos = bedPos;
    if (role == "guard" || role == "wandering_trader")
    {
      d.Profile.PatrolRoute = {workPos, workPos + glm::vec3(10.f, 0.f, 0.f)};
    }
    Actors[id] = std::move(d);
  }

  std::optional<CreatureActivityView>
  GetCreatureView(CreatureId Id) const override
  {
    auto it = Actors.find(Id);
    return it == Actors.end() ? std::nullopt : std::optional(it->second.View);
  }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId Id) const override
  {
    auto it = Actors.find(Id);
    return it == Actors.end() ? std::nullopt : std::optional(it->second.Snap);
  }
  void SetIntent(CreatureId Id, const CreatureIntent &intent) override
  {
    Actors[Id].LastIntent = intent;
  }
  const UWorld &GetWorld() const override
  {
    return *reinterpret_cast<const UWorld *>(this);
  }
  std::optional<NpcProfile> GetNpcProfile(CreatureId Id) const override
  {
    auto it = Actors.find(Id);
    return it == Actors.end() ? std::nullopt : std::optional(it->second.Profile);
  }
  FactionId GetCreatureFaction(CreatureId Id) const override
  {
    auto it = Actors.find(Id);
    return it == Actors.end() ? FactionId::Wildlife : it->second.Profile.Faction;
  }
  bool AllowsBotWorldEdits(CreatureId, bool autonomous) const override
  {
    return autonomous ? AllowAutonomousEdits : AllowRoleEdits;
  }
  bool IsFactionHostile(CreatureId self, CreatureId other) const override
  {
    const FactionId sf = GetCreatureFaction(self);
    const FactionId of = GetCreatureFaction(other);
    return (sf == FactionId::Bandits && of == FactionId::Villagers) ||
           (sf == FactionId::Villagers && of == FactionId::Bandits);
  }
  std::optional<std::pair<CreatureId, glm::vec3>>
  FindFactionAlarmTarget(CreatureId self, const glm::vec3 &) const override
  {
    if (GetCreatureFaction(self) == FactionId::Villagers)
      return AlarmTarget;
    return std::nullopt;
  }
  std::optional<std::pair<CreatureId, glm::vec3>>
  FindShearableLivestock(CreatureId, const glm::vec3 &origin, float) const override
  {
    return std::make_pair(CreatureId{900}, origin + glm::vec3(1.f, 0.f, 0.f));
  }
  bool TryShearLivestock(CreatureId, CreatureId) override
  {
    ++ShearedCount;
    return true;
  }
  bool TryFishStep(CreatureId, const glm::vec3 &) override
  {
    ++FishedCount;
    return true;
  }
  bool HasRawFood{false};
  bool HasRawFoodToCook(CreatureId) const override { return HasRawFood; }
  bool TryCookAtCampfire(CreatureId, const glm::ivec3 &) override
  {
    ++CookedCount;
    return true;
  }
  bool TryDepositSurplusToSettlementChest(CreatureId) override
  {
    ++DepositedCount;
    return true;
  }
  bool TryBlacksmithForgeStep(CreatureId) override
  {
    ++ForgedCount;
    return true;
  }
  std::optional<std::pair<glm::ivec3, std::string>>
  FindNextBlueprintBlockToPlace(CreatureId, const glm::vec3 &anchor) const override
  {
    if (!AllowAutonomousEdits)
      return std::nullopt;
    return std::make_pair(
        glm::ivec3(static_cast<int>(anchor.x), static_cast<int>(anchor.y) - 1,
                   static_cast<int>(anchor.z)),
        std::string("mtg_cobble"));
  }
};

} // namespace

int main()
{
  UVillagePerceptionMock perc;
  UVillageSinkMock sink;
  UNpcRoleActivityAgent agent;

  perc.TimeOfDay = 0.45f; // daytime work
  perc.Night = false;
  perc.WaterShore = glm::vec3(20.f, 65.f, 0.f);
  perc.NearestBlock = glm::ivec3(40, 65, 0);

  // Spawn all Phase 7 roles + village roster.
  sink.AddNpc(1, "villager", FactionId::Villagers, {0, 65, 0}, {0, 65, 0}, {0, 65, -4});
  sink.AddNpc(2, "shepherd", FactionId::Villagers, {10, 65, 0}, {10, 65, 0}, {10, 65, -4});
  sink.AddNpc(3, "guard", FactionId::Villagers, {15, 65, 0}, {15, 65, 0}, {15, 65, -4});
  sink.AddNpc(4, "fisherman", FactionId::Villagers, {20, 65, 0}, {20, 65, 0}, {20, 65, -4});
  sink.AddNpc(5, "trader", FactionId::Traders, {30, 65, 0}, {30, 65, 0}, {30, 65, -4});
  sink.AddNpc(6, "wandering_trader", FactionId::Traders, {35, 65, 0}, {35, 65, 0}, {35, 65, -4});
  sink.AddNpc(7, "woodcutter", FactionId::Villagers, {40, 65, 0}, {40, 65, 0}, {40, 65, -4});
  sink.AddNpc(8, "miner", FactionId::Villagers, {40, 65, 1}, {40, 65, 1}, {40, 65, -4});
  sink.AddNpc(9, "blacksmith", FactionId::Villagers, {50, 65, 0}, {50, 65, 0}, {50, 65, -4});
  sink.AddNpc(10, "builder", FactionId::Villagers, {60, 65, 0}, {60, 65, 0}, {60, 65, -4});

  CreatureBehaviorParams bp;
  for (CreatureId id = 1; id <= 10; ++id)
    agent.OnCreatureAdded(id, bp);

  // 1. Daytime work cycle across all roles (AllowAutonomousEdits = false).
  agent.Tick(perc, sink, 0.25f);
  Expect(agent.GetActiveTaskName(1) == "role_villager", "villager runs role_villager");
  Expect(agent.GetActiveTaskName(2) == "role_shepherd" && sink.ShearedCount >= 1,
         "shepherd shears nearby sheep");
  Expect(agent.GetActiveTaskName(3) == "role_guard", "guard runs perimeter patrol");
  Expect(agent.GetActiveTaskName(4) == "role_fisherman" && sink.FishedCount >= 1,
         "fisherman fishes at water shore via UFishingService");
  Expect(agent.GetActiveTaskName(5) == "role_trader", "trader tends stall");
  Expect(agent.GetActiveTaskName(6) == "role_trader", "wandering_trader travels route");
  Expect(agent.GetActiveTaskName(7) == "role_woodcutter" &&
             sink.Actors[7].LastIntent.Influence.Channel == InfluenceChannel::Dig,
         "woodcutter issues Dig intent on nearby tree log");
  Expect(agent.GetActiveTaskName(8) == "role_miner" &&
             sink.Actors[8].LastIntent.Influence.Channel == InfluenceChannel::Dig,
         "miner issues Dig intent on nearby stone/ore");
  Expect(agent.GetActiveTaskName(9) == "role_blacksmith" && sink.ForgedCount >= 1,
         "blacksmith runs forge step");
  Expect(agent.GetActiveTaskName(10) == "role_builder" &&
             sink.Actors[10].LastIntent.Influence.Channel == InfluenceChannel::None,
         "builder does NOT place blocks when BotWorldEditPolicy != Autonomous");

  // 2. Enable BotWorldEditPolicy::Autonomous -> builder places blueprint block!
  sink.AllowAutonomousEdits = true;
  agent.Tick(perc, sink, 0.25f);
  Expect(sink.Actors[10].LastIntent.Influence.Channel == InfluenceChannel::Place &&
             sink.Actors[10].LastIntent.Influence.AutonomousExpansion &&
             sink.Actors[10].LastIntent.Influence.BlockId == "mtg_cobble",
         "autonomous builder issues Place intent with AutonomousExpansion=true");

  // 3. Bandit raid alarm -> guard engages combat while villager flees!
  sink.AddNpc(99, "bandit_raider", FactionId::Bandits, {16, 65, 0}, {16, 65, 0}, {16, 65, 0});
  perc.Actors = {{99, {16, 65, 0}}};
  sink.AlarmTarget = std::make_pair(CreatureId{99}, glm::vec3(16, 65, 0));
  agent.Tick(perc, sink, 0.25f);
  Expect(agent.GetActiveTaskName(3) == "combat_or_flee",
         "guard answers bandit alarm with combat");
  Expect(agent.GetActiveTaskName(1) == "combat_or_flee" &&
             sink.Actors[1].LastIntent.Influence.Channel == InfluenceChannel::None,
         "unarmed civilian villager flees rather than attacking bandit");

  // 4. Night cycle -> civilians shelter/sleep at bed while guard stays on patrol!
  perc.Actors.clear();
  sink.AlarmTarget.reset();
  perc.TimeOfDay = 0.92f;
  perc.Night = true;
  sink.Actors[1].View.bodyOrigin = sink.Actors[1].Profile.BedPos;
  agent.Tick(perc, sink, 0.25f);
  Expect(agent.GetActiveTaskName(1) == "shelter_and_sleep" &&
             sink.Actors[1].LastIntent.wantSleep,
         "villager sleeps in bed at night");
  Expect(agent.GetActiveTaskName(3) == "role_guard" &&
             !sink.Actors[3].LastIntent.wantSleep,
         "guard stays on night patrol duty");

  // 5. Evening rest: hunter holding raw meat walks toward campfire (>3.2m) then cooks!
  sink.AddNpc(11, "hunter", FactionId::Villagers, {0, 65, 0}, {0, 65, 0}, {0, 65, -4});
  agent.OnCreatureAdded(11, bp);
  perc.TimeOfDay = 0.78f; // Rest slot
  perc.Night = false;
  perc.NearestBlock = glm::ivec3(8, 65, 0);
  sink.HasRawFood = true;
  agent.Tick(perc, sink, 0.25f);
  Expect(agent.GetActiveTaskName(11) == "craft_and_cook" &&
             sink.Actors[11].LastIntent.moveSpeed > 0.f &&
             sink.Actors[11].LastIntent.moveDirWorld.x > 0.5f,
         "hunter holding raw meat walks toward nearby campfire during Rest");
  sink.Actors[11].View.bodyOrigin = glm::vec3(7.f, 65.f, 0.f);
  const int cookedBefore = sink.CookedCount;
  agent.Tick(perc, sink, 0.25f);
  Expect(sink.CookedCount > cookedBefore,
         "hunter cooks raw meat once within campfire reach");

  std::cout << "npc_all_roles_and_village_test: OK" << std::endl;
  return 0;
}
