#include "Activity/Agents/FleeActivityAgent.h"

namespace cutum
{

UFleeActivityAgent::UFleeActivityAgent(const char *behaviorId,
                                       SimpleFsmMode mode)
    : BehaviorId(behaviorId), Brain(std::make_unique<USimpleFsmBrain>(mode))
{
}

void UFleeActivityAgent::OnCreatureAdded(
    CreatureId Id, const CreatureBehaviorParams &behavior)
{
  Members.insert(Id);
  Wander.OnCreatureAdded(Id, behavior);
  State[Id] = UCreatureActivityBlackboard{};
}

void UFleeActivityAgent::OnCreatureRemoved(CreatureId Id)
{
  Members.erase(Id);
  State.erase(Id);
  Wander.OnCreatureRemoved(Id);
}

template <typename Ids>
void UFleeActivityAgent::TickIds(const Ids &ids, IUWorldPerception &perception,
                                 IUCreatureActivitySink &sink, float dt)
{
  for (const CreatureId Id : ids)
  {
    const std::optional<CreatureActivityView> view = sink.GetCreatureView(Id);
    if (!view || view->possessed || view->isPlayerCharacter)
    {
      continue;
    }
    if (!perception.IsWithinActivityRange(view->bodyOrigin))
    {
      continue;
    }
    UCreatureActivityBlackboard &blackboard = State[Id];
    if (const auto snapshot = sink.GetBehaviorSnapshot(Id))
    {
      if (sink.HabitatSurvivalEnabled() &&
          TryEscapeToHabitat(blackboard.escape, *view, *snapshot, perception,
                             sink, dt))
      {
        continue;
      }
      MaintainGroup(blackboard.group, *view, *snapshot, perception, sink, dt);
    }
    Brain->Tick(blackboard, Id, perception, sink, dt);
    // Nothing to run from: graze instead of standing at the spawn point.
    if (blackboard.state != CreatureFsmState::Flee)
    {
      Wander.TickCreature(Id, perception, sink, dt);
    }
  }
}

void UFleeActivityAgent::Tick(IUWorldPerception &perception,
                              IUCreatureActivitySink &sink, float dt)
{
  TickIds(Members, perception, sink, dt);
}

void UFleeActivityAgent::TickCreature(CreatureId Id, IUWorldPerception &perception,
                                      IUCreatureActivitySink &sink, float dt)
{
  if (Members.count(Id) != 0)
  {
    const CreatureId one[] = {Id};
    TickIds(one, perception, sink, dt);
  }
}

} // namespace cutum
