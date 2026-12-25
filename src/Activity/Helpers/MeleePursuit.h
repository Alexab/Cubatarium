#ifndef MELEE_PURSUIT_H
#define MELEE_PURSUIT_H

#include "Activity/Brain/CreatureActivityBlackboard.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"

namespace cutum
{

/// Shared by the brains that chase and strike: monsters and hunting animals.

void RecordBrainIntent(CreatureId self_id, const CreatureActivityView &view,
                       const CreatureBehaviorSnapshot &snapshot,
                       CreatureFsmState state, const CreatureIntent &intent,
                       const char *reason = nullptr);

glm::vec3 SteerWithFeelersAndSeparation(
    IUWorldPerception &perception, const CreatureActivityView &view,
    const CreatureBehaviorSnapshot &snapshot, const glm::vec3 &raw_dir,
    float separation_weight);

/// Melee distance to a target body: edge to edge for wide bodies (see
/// MeleeDistanceXZ); falls back to the center distance when the target is gone.
float MeleeDistanceToTarget(const UWorld &world,
                            const CreatureActivityView &view,
                            const CreatureBehaviorSnapshot &snapshot,
                            CreatureId targetId, const glm::vec3 &targetBody);

float ResolveIntentMoveSpeed(const CreatureBehaviorSnapshot &snapshot);

struct PursuitTarget
{
  CreatureId id{0};
  glm::vec3 body{0.f};
  /// Where to run: the body, or where it was seen last.
  glm::vec3 goal{0.f};
  bool lost{false};
};

/// One step of a chase: strikes in reach and off cooldown, otherwise closes
/// in. Walkers take paths, swimmers and flyers go straight.
void PursueAndStrike(UCreatureActivityBlackboard &blackboard,
                     CreatureId self_id, IUWorldPerception &perception,
                     IUCreatureActivitySink &sink, float dt,
                     const CreatureActivityView &view,
                     const CreatureBehaviorSnapshot &snapshot,
                     const PursuitTarget &target, float speed_scale = 1.f);

/// One step towards a place, without a fight; stands when there is no way.
void HeadFor(UCreatureActivityBlackboard &blackboard,
             const CreatureActivityView &view,
             const CreatureBehaviorSnapshot &snapshot,
             IUWorldPerception &perception, IUCreatureActivitySink &sink,
             float dt, const glm::vec3 &goal, float speed_scale);

} // namespace cutum

#endif
