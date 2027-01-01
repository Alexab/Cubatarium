#include "Activity/Agents/NpcRoleActivityAgent.h"
#include "Activity/Npc/NpcTasks.h"
#include <algorithm>

namespace cutum
{

UNpcRoleActivityAgent::UNpcRoleActivityAgent()
    : Tasks(CreateDefaultNpcTasks())
{
}

void UNpcRoleActivityAgent::OnCreatureAdded(
    CreatureId Id, const CreatureBehaviorParams &behavior)
{
  Members.insert(Id);
  Blackboards[Id] = NpcBlackboard{};
  Behaviors[Id] = behavior;
}

void UNpcRoleActivityAgent::OnCreatureRemoved(CreatureId Id)
{
  Members.erase(Id);
  Blackboards.erase(Id);
  Behaviors.erase(Id);
}

template <typename Ids>
void UNpcRoleActivityAgent::TickIds(const Ids &ids,
                                    IUWorldPerception &perception,
                                    IUCreatureActivitySink &sink, float dt)
{
  const float timeOfDay = perception.GetTimeOfDayNormalized();
  const bool isNight = perception.IsNightTime();
  const bool isStormy = perception.IsStormyWeather();

  for (const CreatureId Id : ids)
  {
    const auto view = sink.GetCreatureView(Id);
    if (!view || view->possessed || view->isPlayerCharacter)
      continue;
    if (!perception.IsWithinActivityRange(view->bodyOrigin))
      continue;
    const auto snapshot = sink.GetBehaviorSnapshot(Id);
    if (!snapshot)
      continue;

    NpcProfile profile = sink.GetNpcProfile(Id).value_or(NpcProfile{});
    if (profile.RoleId.empty())
    {
      profile.RoleId = "companion";
      profile.Faction = FactionId::Player;
    }

    NpcBlackboard &bb = Blackboards[Id];
    bb.AttackCooldownSec = std::max(0.f, bb.AttackCooldownSec - dt);
    bb.EatCooldownSec = std::max(0.f, bb.EatCooldownSec - dt);
    bb.EquipCooldownSec = std::max(0.f, bb.EquipCooldownSec - dt);
    bb.CraftCooldownSec = std::max(0.f, bb.CraftCooldownSec - dt);
    bb.WorkCooldownSec = std::max(0.f, bb.WorkCooldownSec - dt);
    bb.WanderTimerSec = std::max(0.f, bb.WanderTimerSec - dt);

    const NpcScheduleSlot schedule =
        ResolveNpcScheduleSlot(timeOfDay, isNight, isStormy, profile.RoleId);
    NpcTickContext ctx{Id, *view, *snapshot, profile, schedule,
                       perception, sink, bb, dt};

    // Rank eligible tasks by score (highest first) so if a top task returns
    // false (e.g. SelfCare with no food in inventory), execution falls cleanly
    // to the next highest-scoring eligible task.
    struct RankedTask
    {
      float Score{0.f};
      const IUNpcTask *Task{nullptr};
    };
    std::vector<RankedTask> ranked;
    ranked.reserve(Tasks.size());
    for (const auto &task : Tasks)
    {
      const float score = task->EvaluateScore(ctx);
      if (score > 0.f)
        ranked.push_back({score, task.get()});
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const RankedTask &a, const RankedTask &b)
                     { return a.Score > b.Score; });

    CreatureIntent intent{};
    intent.clearOnApply = false;
    bool executed = false;
    for (const auto &entry : ranked)
    {
      if (entry.Task->Execute(ctx, intent))
      {
        bb.ActiveTaskName = entry.Task->GetName();
        executed = true;
        break;
      }
    }
    if (!executed)
    {
      bb.ActiveTaskName = "idle";
      intent.suggestedAnim = LocomotionState::Idle;
    }
    sink.SetIntent(Id, intent);
  }
}

void UNpcRoleActivityAgent::Tick(IUWorldPerception &perception,
                                 IUCreatureActivitySink &sink, float dt)
{
  TickIds(Members, perception, sink, dt);
}

void UNpcRoleActivityAgent::TickCreature(CreatureId Id,
                                         IUWorldPerception &perception,
                                         IUCreatureActivitySink &sink, float dt)
{
  if (Members.count(Id) != 0)
  {
    const CreatureId one[] = {Id};
    TickIds(one, perception, sink, dt);
  }
}

std::optional<std::string>
UNpcRoleActivityAgent::GetActiveTaskName(CreatureId Id) const
{
  const auto it = Blackboards.find(Id);
  if (it == Blackboards.end())
    return std::nullopt;
  return it->second.ActiveTaskName;
}

} // namespace cutum
