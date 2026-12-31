#ifndef CREATUREACTIVITYDIRECTOR_H
#define CREATUREACTIVITYDIRECTOR_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/CreatureThinkPolicy.h"
#include "Activity/CreatureTickBudget.h"
#include "Activity/IUCreatureActivityAgent.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"
#include "Navigation/NavigationPathBudget.h"
#include "Navigation/UNavigationPathfinder.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UCreatureActivityDirector
{
public:
  static constexpr float kMaxCognitiveDt = 0.1f;

  void RegisterAgent(std::unique_ptr<IUCreatureActivityAgent> agent);
  void Clear();
  void OnCreatureAdded(CreatureId Id, const std::string &behaviorId,
                       const CreatureBehaviorParams *behavior = nullptr);
  void OnCreatureRemoved(CreatureId Id);
  void TickAgents(IUWorldPerception &perception, IUCreatureActivitySink &sink,
                  float dt, CreatureFrameLoad load = CreatureFrameLoad::Calm);
  void SetActivityTickInterval(float seconds);
  void SetDistanceStridesEnabled(bool enabled) { DistanceStrides = enabled; }
  float GetActivityTickInterval() const { return ActivityTickInterval; }
  /// Creatures whose brain ran in the last tick / had to wait for a later one.
  int GetLastAgentsTicked() const { return LastAgentsTicked; }
  int GetLastAgentsDeferred() const { return LastAgentsDeferred; }
  UNavigationPathBudget &GetPathBudget() const { return PathBudget; }
  UNavigationPathfinder::PathfindScratch &GetPathfindScratch() const
  {
    return PathScratch;
  }

private:
  IUCreatureActivityAgent *FindAgent(const std::string &behaviorId) const;

  std::vector<std::unique_ptr<IUCreatureActivityAgent>> Agents;
  std::unordered_map<std::string, IUCreatureActivityAgent *> AgentsByBehaviorId;
  std::unordered_map<CreatureId, IUCreatureActivityAgent *> Membership;
  float ActivityTickInterval{0.05f};
  float AccumulatedTickDt{0.0f};
  UCreatureTickBudget Budget;
  mutable UNavigationPathBudget PathBudget;
  mutable UNavigationPathfinder::PathfindScratch PathScratch;
  bool DistanceStrides{true};
  int LastAgentsTicked{0};
  int LastAgentsDeferred{0};
};

} // namespace cutum

#endif
