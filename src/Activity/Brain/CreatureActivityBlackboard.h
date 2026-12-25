#ifndef CREATUREACTIVITYBLACKBOARD_H
#define CREATUREACTIVITYBLACKBOARD_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/Ecology/EcologyState.h"
#include "Activity/Groups/GroupMembership.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/HabitatEscape.h"
#include "Activity/Helpers/ProgressWatch.h"
#include <glm/glm.hpp>

namespace cutum
{

enum class CreatureFsmState : uint8_t
{
  Idle,
  Flee,
  Chase,
  Attack
};

struct UCreatureActivityBlackboard
{
  CreatureFsmState state{CreatureFsmState::Idle};
  CreatureId targetId{0};
  glm::vec3 lastSeenPos{0.0f};
  /// Chase seconds left toward lastSeenPos after the target was lost.
  float lastSeenChaseSec{0.0f};
  float actionTimer{0.0f};
  /// Bot-only: current wander direction between repicks.
  glm::vec3 wanderDir{0.0f};
  CreatureNavigationState navigation;
  HabitatEscapeState escape;
  GroupMemberState group;
  EcologyState ecology;
  /// Cornered while fleeing: run aside for a moment.
  ProgressWatch fleeProgress;
  float sidestepSec{0.0f};
  glm::vec3 sidestepDir{0.0f};
};

} // namespace cutum

#endif
