#ifndef CREATUREACTIVITYBLACKBOARD_H
#define CREATUREACTIVITYBLACKBOARD_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/Groups/GroupMembership.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/HabitatEscape.h"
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
};

} // namespace cutum

#endif
