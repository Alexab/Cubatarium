#ifndef FLEEACTIVITYAGENT_H
#define FLEEACTIVITYAGENT_H

#include "Activity/Agents/WanderActivityAgent.h"
#include "Activity/Brain/CreatureActivityBlackboard.h"
#include "Activity/Brain/SimpleFsmBrain.h"
#include "Activity/Ecology/EcologyBrain.h"
#include "Activity/IUCreatureActivityAgent.h"
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

/// Animals: they run from danger, feed when hungry (UEcologyBrain) and roam the
/// rest of the time. Bold ones fight an attacker instead. The mode decides
/// what counts as danger: SimpleFsmMode::Flee also fears the player,
/// SimpleFsmMode::Panic only a creature that has just hurt this one.
class UFleeActivityAgent : public IUCreatureActivityAgent
{
public:
  UFleeActivityAgent(const char *behaviorId, SimpleFsmMode mode);

  const char *GetBehaviorId() const override { return BehaviorId; }
  void OnCreatureAdded(CreatureId Id,
                       const CreatureBehaviorParams &behavior) override;
  void OnCreatureRemoved(CreatureId Id) override;
  void Tick(IUWorldPerception &perception, IUCreatureActivitySink &sink,
            float dt) override;
  void TickCreature(CreatureId Id, IUWorldPerception &perception,
                    IUCreatureActivitySink &sink, float dt) override;

private:
  template <typename Ids>
  void TickIds(const Ids &ids, IUWorldPerception &perception,
               IUCreatureActivitySink &sink, float dt);

  const char *BehaviorId;
  std::unordered_set<CreatureId> Members;
  std::unordered_map<CreatureId, UCreatureActivityBlackboard> State;
  std::unique_ptr<IUAgentBrain> Brain;
  UEcologyBrain Ecology;
  UWanderActivityAgent Wander;
};

} // namespace cutum

#endif
