#include "Activity/CreatureActivityDirector.h"
#include "Navigation/NavigationPathBudget.h"
#include <algorithm>
#include <chrono>
#include <optional>

namespace cutum
{

void UCreatureActivityDirector::RegisterAgent(
    std::unique_ptr<IUCreatureActivityAgent> agent)
{
  if (!agent)
  {
    return;
  }
  AgentsByBehaviorId[agent->GetBehaviorId()] = agent.get();
  Agents.push_back(std::move(agent));
}

void UCreatureActivityDirector::Clear()
{
  std::vector<CreatureId> ids;
  ids.reserve(Membership.size());
  for (const auto &entry : Membership)
  {
    ids.push_back(entry.first);
  }
  for (const CreatureId Id : ids)
  {
    OnCreatureRemoved(Id);
  }
  PathBudget.Reset();
}

void UCreatureActivityDirector::OnCreatureAdded(CreatureId Id,
                                                const std::string &behaviorId,
                                                const CreatureBehaviorParams
                                                    *behavior)
{
  if (Id == 0 || behaviorId.empty() || behaviorId == "none")
  {
    return;
  }
  IUCreatureActivityAgent *agent = FindAgent(behaviorId);
  if (!agent)
  {
    return;
  }
  OnCreatureRemoved(Id);
  const CreatureBehaviorParams emptyBehavior{};
  agent->OnCreatureAdded(Id, behavior ? *behavior : emptyBehavior);
  Membership[Id] = agent;
}

void UCreatureActivityDirector::OnCreatureRemoved(CreatureId Id)
{
  const auto it = Membership.find(Id);
  if (it == Membership.end())
  {
    return;
  }
  if (it->second)
  {
    it->second->OnCreatureRemoved(Id);
  }
  Membership.erase(it);
  Budget.Remove(Id);
}

void UCreatureActivityDirector::TickAgents(IUWorldPerception &perception,
                                           IUCreatureActivitySink &sink,
                                           float dt, CreatureFrameLoad load)
{
  LastAgentsTicked = 0;
  LastAgentsDeferred = 0;
  AccumulatedTickDt += dt;
  if (AccumulatedTickDt < ActivityTickInterval)
  {
    return;
  }
  const float cognitive_dt =
      std::min(AccumulatedTickDt, kMaxCognitiveDt);
  AccumulatedTickDt -= cognitive_dt;
  PathBudget.BeginActivityTick();

  // Budget creatures, not behavior types (see UCreatureTickBudget).
  std::vector<CreatureId> ids;
  ids.reserve(Membership.size());
  for (const auto &entry : Membership)
  {
    if (entry.second)
    {
      ids.push_back(entry.first);
    }
  }
  std::sort(ids.begin(), ids.end());
  const std::size_t budget =
      load == CreatureFrameLoad::Calm ? ids.size()
      : load == CreatureFrameLoad::Busy
          ? UCreatureTickBudget::BudgetFor(ids.size())
          : CreatureThinkPolicy::HitchBudgetFor(ids.size());
  const std::optional<ControlledCreatureInfo> player =
      perception.QueryControlledCreatureInfo();
  const auto slice = Budget.Select(
      ids, cognitive_dt, budget,
      [&](CreatureId id)
      {
        const std::optional<glm::vec3> origin =
            player ? perception.GetCreatureBodyOrigin(id) : std::nullopt;
        return origin && DistanceStrides
                   ? CreatureThinkPolicy::StrideFor(
                         glm::distance(*origin, player->bodyOrigin))
                   : 1;
      });

  using clock_t = std::chrono::steady_clock;
  const auto begin = clock_t::now();
  std::size_t done = 0;
  for (const auto &[Id, creatureDt] : slice)
  {
    if (load == CreatureFrameLoad::Hitch && done > 0 &&
        std::chrono::duration<double, std::milli>(clock_t::now() - begin)
                .count() >= CreatureThinkPolicy::kHitchTimeLimitMs)
    {
      break;
    }
    ++done;
    const auto it = Membership.find(Id);
    if (it != Membership.end() && it->second)
    {
      it->second->TickCreature(Id, perception, sink, creatureDt);
      ++LastAgentsTicked;
    }
  }
  Budget.ReturnUnticked(slice, done);
  LastAgentsDeferred = static_cast<int>(ids.size() - done);
}

void UCreatureActivityDirector::SetActivityTickInterval(float seconds)
{
  ActivityTickInterval = std::max(seconds, 0.01f);
}

IUCreatureActivityAgent *
UCreatureActivityDirector::FindAgent(const std::string &behaviorId) const
{
  const auto it = AgentsByBehaviorId.find(behaviorId);
  return it != AgentsByBehaviorId.end() ? it->second : nullptr;
}

} // namespace cutum
