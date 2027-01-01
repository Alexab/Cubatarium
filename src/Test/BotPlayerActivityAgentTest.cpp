#include "Activity/Agents/BotPlayerActivityAgent.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Test/Support/CreatureActivityMocks.h"
#include "Test/TestSupport.h"
#include "WorldGen/Features/StructureGridRules.h"

#include <cmath>
#include <iostream>
#include <map>
#include <set>

static constexpr cutum::test::FatalExpectations Expect{
    "bot_player_activity_agent_test"};
using namespace cutum;

namespace
{

class UBotArena : public cutum::test::UWorldPerceptionMockBase,
                  public cutum::test::UCreatureActivitySinkMockBase
{
public:
  struct Actor
  {
    glm::vec3 pos{0.f};
    std::string type{"bot"};
    bool possessed{false};
    bool isPlayerCharacter{false};
    bool hostile{false};
    CreatureIntent lastIntent{};
    int intentCalls{0};
  };

  std::map<CreatureId, Actor> actors;
  std::optional<ControlledCreatureInfo> controlled;
  CreatureBehaviorSnapshot botSnapshot;
  bool inActivityRange{true};

  UBotArena()
  {
    botSnapshot.behavior.Id = "bot_player";
    botSnapshot.behavior.moveSpeed = 3.0f;
    botSnapshot.behavior.aggroRadius = 16.0f;
    botSnapshot.behavior.attackRange = 1.5f;
    botSnapshot.behavior.attackCooldown = 1.0f;
    botSnapshot.behavior.wanderIntervalMin = 2.0f;
    botSnapshot.behavior.wanderIntervalMax = 4.0f;
    botSnapshot.locomotion.walkSpeed = 4.3f;
    botSnapshot.locomotion.jumpHeightBlocks = 1.25f;
    botSnapshot.habitat = CreatureHabitat::Terrestrial;
    botSnapshot.boundsSize = glm::vec3(0.6f, 1.8f, 0.6f);
  }

  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override
  {
    return controlled;
  }

  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip) const override
  {
    std::vector<CreatureNeighborView> out;
    for (const auto &[id, actor] : actors)
    {
      if (id == skip)
      {
        continue;
      }
      if (glm::distance(actor.pos, center) <= radius)
      {
        out.push_back({id, actor.pos});
      }
    }
    return out;
  }

  std::optional<glm::vec3> GetCreatureBodyOrigin(CreatureId id) const override
  {
    const auto it = actors.find(id);
    return it != actors.end() ? std::optional<glm::vec3>(it->second.pos)
                              : std::nullopt;
  }

  bool IsWithinActivityRange(const glm::vec3 &) const override
  {
    return inActivityRange;
  }

  std::optional<CreatureActivityView>
  GetCreatureView(CreatureId id) const override
  {
    const auto it = actors.find(id);
    if (it == actors.end())
    {
      return std::nullopt;
    }
    CreatureActivityView view;
    view.Id = id;
    view.bodyOrigin = it->second.pos;
    view.typeId = it->second.type;
    view.possessed = it->second.possessed;
    view.isPlayerCharacter = it->second.isPlayerCharacter;
    view.onGround = true;
    return view;
  }

  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId id) const override
  {
    if (actors.find(id) == actors.end())
    {
      return std::nullopt;
    }
    return botSnapshot;
  }

  bool IsHostileTarget(CreatureId self, CreatureId other) const override
  {
    if (self == other)
    {
      return false;
    }
    const auto it = actors.find(other);
    return it != actors.end() && it->second.hostile;
  }

  void SetIntent(CreatureId id, const CreatureIntent &intent) override
  {
    auto it = actors.find(id);
    if (it != actors.end())
    {
      it->second.lastIntent = intent;
      ++it->second.intentCalls;
    }
  }
};

} // namespace

int main()
{
  // 1. Structure grid V2 fixes diagonal-only placement across all 4 quadrants.
  {
    std::set<std::pair<int, int>> legacyHits;
    std::set<std::pair<int, int>> v2Hits;
    for (int cx = -6; cx <= 6; ++cx)
    {
      for (int cz = -6; cz <= 6; ++cz)
      {
        if (ShouldEvaluateStructureCell(cx, cz, 2, false))
        {
          legacyHits.insert({cx, cz});
        }
        if (ShouldEvaluateStructureCell(cx, cz, 2, true))
        {
          v2Hits.insert({cx, cz});
        }
      }
    }
    Expect(!legacyHits.count({4, 0}) && !legacyHits.count({-4, 2}),
           "legacy grid excludes off-diagonal cells");
    Expect(v2Hits.count({4, 0}) && v2Hits.count({0, 4}) &&
               v2Hits.count({-4, 2}) && v2Hits.count({2, -4}) &&
               v2Hits.count({-4, -6}),
           "grid v2 populates all four quadrants evenly");
    Expect(!v2Hits.count({1, 0}) && !v2Hits.count({0, -1}) &&
               !v2Hits.count({-3, -3}),
           "grid v2 enforces spacingCells stride");
  }

  // 2. Autonomous bots do not take lethal starvation/dehydration damage.
  {
    Expect(CreatureVitalsSystem::TakesLethalNeedDamage(true, false),
           "player character takes lethal need damage");
    Expect(CreatureVitalsSystem::TakesLethalNeedDamage(false, true),
           "possessed creature takes lethal need damage");
    Expect(!CreatureVitalsSystem::TakesLethalNeedDamage(false, false),
           "autonomous bot has non-lethal need safety guard");
  }

  // 3. Guard checks: possessed, player, and out-of-range bots are skipped.
  {
    UBotArena arena;
    UBotPlayerActivityAgent agent;
    arena.actors[1] = {{0.f, 0.f, 0.f}, "bot", true, false, false};
    arena.actors[2] = {{2.f, 0.f, 0.f}, "human", false, true, false};
    agent.OnCreatureAdded(1, arena.botSnapshot.behavior);
    agent.OnCreatureAdded(2, arena.botSnapshot.behavior);
    agent.Tick(arena, arena, 0.1f);
    Expect(arena.actors[1].intentCalls == 0 && arena.actors[2].intentCalls == 0,
           "possessed and player creatures are skipped");

    arena.actors[1].possessed = false;
    arena.inActivityRange = false;
    agent.Tick(arena, arena, 0.1f);
    Expect(arena.actors[1].intentCalls == 0,
           "out-of-activity-range bots are skipped");
  }

  // 4. Melee engagement, cooldown pacing, vertical reach check, sticky target,
  //    and state reset back to Idle when threats clear.
  {
    UBotArena arena;
    UBotPlayerActivityAgent agent;
    arena.actors[10] = {{0.f, 0.f, 0.f}, "bot", false, false, false};
    arena.actors[20] = {{1.2f, 0.f, 0.f}, "zombie", false, false, true};
    agent.OnCreatureAdded(10, arena.botSnapshot.behavior);

    // First tick strikes immediately and keeps clearOnApply = false.
    agent.Tick(arena, arena, 0.1f);
    const CreatureIntent first = arena.actors[10].lastIntent;
    Expect(!first.clearOnApply, "bot intent persists between 20Hz AI ticks");
    Expect(first.Influence.Channel == InfluenceChannel::Melee &&
               first.Influence.TargetId == 20,
           "bot strikes adjacent hostile");
    Expect(agent.GetCreatureState(10) == CreatureFsmState::Attack,
           "bot enters Attack state");

    // Next tick within cooldown does NOT double-strike.
    agent.Tick(arena, arena, 0.2f);
    Expect(arena.actors[10].lastIntent.Influence.Channel ==
               InfluenceChannel::None,
           "bot respects melee attack cooldown");

    // After cooldown expires, bot strikes again.
    agent.Tick(arena, arena, 0.9f);
    Expect(arena.actors[10].lastIntent.Influence.Channel ==
                   InfluenceChannel::Melee &&
               arena.actors[10].lastIntent.Influence.TargetId == 20,
           "bot strikes again once cooldown elapses");

    // Sticky target: a second closer hostile does not cause target flapping
    // while sticky target 20 stays valid in aggro range.
    arena.actors[20].pos = {5.0f, 0.f, 0.f};
    arena.actors[21] = {{1.0f, 0.f, 0.f}, "zombie", false, false, true};
    agent.Tick(arena, arena, 0.1f);
    Expect(agent.GetCreatureState(10) == CreatureFsmState::Chase,
           "bot stays locked onto sticky target 20");
    Expect(arena.actors[10].lastIntent.moveDirWorld.x > 0.5f &&
               arena.actors[10].lastIntent.suggestedAnim ==
                   LocomotionState::Run,
           "bot chases sticky target at run speed");

    // Vertical gap > 1.5 blocks prevents swinging at unreachable overhead mobs.
    arena.actors.erase(20);
    arena.actors[21].pos = {0.8f, 3.0f, 0.f};
    agent.Tick(arena, arena, 1.5f);
    Expect(arena.actors[10].lastIntent.Influence.Channel ==
               InfluenceChannel::None,
           "bot does not melee-strike hostile 3 blocks above it");
    Expect(agent.GetCreatureState(10) == CreatureFsmState::Chase,
           "bot chases vertically separated hostile instead of swinging");

    // Removing all hostiles resets state cleanly back to Idle.
    arena.actors.erase(21);
    arena.controlled = ControlledCreatureInfo{99, {2.0f, 0.f, 0.f}, {2.0f, 1.62f, 0.f}};
    agent.Tick(arena, arena, 0.1f);
    Expect(agent.GetCreatureState(10) == CreatureFsmState::Idle,
           "bot resets stale combat FSM state back to Idle");
    Expect(arena.actors[10].lastIntent.suggestedAnim == LocomotionState::Idle &&
               arena.actors[10].lastIntent.moveSpeed == 0.f,
           "bot idles when already near controlled player");
  }

  // 5. Follow controlled player beyond followStart and fallback wander without
  //    controlled player.
  {
    UBotArena arena;
    UBotPlayerActivityAgent agent;
    arena.actors[10] = {{0.f, 0.f, 0.f}, "bot", false, false, false};
    arena.controlled =
        ControlledCreatureInfo{99, {12.0f, 0.f, 0.f}, {12.0f, 1.62f, 0.f}};
    agent.OnCreatureAdded(10, arena.botSnapshot.behavior);

    agent.Tick(arena, arena, 0.1f);
    Expect(arena.actors[10].lastIntent.moveDirWorld.x > 0.7f &&
               arena.actors[10].lastIntent.moveSpeed >= 4.2f &&
               arena.actors[10].lastIntent.suggestedAnim ==
                   LocomotionState::Run,
           "bot follows distant controlled player at full walkSpeed");

    arena.controlled.reset();
    agent.Tick(arena, arena, 0.1f);
    Expect(glm::length(arena.actors[10].lastIntent.moveDirWorld) > 0.5f &&
               arena.actors[10].lastIntent.suggestedAnim ==
                   LocomotionState::Walk,
           "bot falls back to walking wander when no controlled player exists");
  }

  std::cout << "bot_player_activity_agent_test: OK\n";
  return 0;
}
