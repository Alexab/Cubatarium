#ifndef WANDERACTIVITYAGENT_H
#define WANDERACTIVITYAGENT_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/Helpers/FlightPlanner.h"
#include "Activity/Helpers/ProgressWatch.h"
#include "Activity/IUCreatureActivityAgent.h"
#include <glm/glm.hpp>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

void NormalizeWanderIntervalRange(float rawMin, float rawMax, float &outMin,
                                  float &outMax);

/// Length of the rest after a wander leg for a roll in [0, 1].
float PickWanderPause(float rawMin, float rawMax, float roll);

struct WanderAgentState
{
  float timer{0.0f};
  glm::vec3 direction{1.0f, 0.0f, 0.0f};
  glm::vec3 lastBodyOrigin{};
  float stuckTimer{0.0f};
  float idleTimer{0.0f};
  /// Seconds left of the current rest between two legs.
  float pauseTimer{0.0f};
  float intervalMin{2.0f};
  float intervalMax{4.0f};
  bool forceRepick{false};
  FlightState flight;
  /// Walking back to the herd; hysteresis of GroupSteering::Herd.
  bool followingHerd{false};
  /// Side taken around an obstacle while following, and for how long it holds.
  glm::vec3 sideWay{0.0f};
  float sideWaySec{0.0f};
  /// The way to the leader is blocked: walk around for a moment, then try
  /// again.
  float detourSec{0.0f};
  ProgressWatch followProgress;
};

class UWanderActivityAgent : public IUCreatureActivityAgent
{
public:
  const char *GetBehaviorId() const override { return "wander"; }
  void OnCreatureAdded(CreatureId Id,
                       const CreatureBehaviorParams &behavior) override;
  void OnCreatureRemoved(CreatureId Id) override;
  void Tick(IUWorldPerception &perception, IUCreatureActivitySink &sink,
            float dt) override;

  /// One wander step for a single creature (also driven by agents of other
  /// behaviors that fall back to roaming when they have nothing to do).
  void TickCreature(CreatureId Id, IUWorldPerception &perception,
                    IUCreatureActivitySink &sink, float dt) override;

private:
  void ResetWanderState(CreatureId Id, float intervalMin, float intervalMax);

  std::unordered_set<CreatureId> Members;
  std::unordered_map<CreatureId, WanderAgentState> State;
};

} // namespace cutum

#endif
