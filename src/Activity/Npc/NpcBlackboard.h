#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"
#include "Activity/Npc/NpcSchedule.h"
#include "Creatures/Core/NpcProfile.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>

namespace cutum
{

struct NpcBlackboard
{
  std::string ActiveTaskName{"idle"};
  CreatureId TargetId{0};
  glm::vec3 TargetPos{0.f};
  bool HasTargetPos{false};
  float AttackCooldownSec{0.f};
  float EatCooldownSec{0.f};
  float EquipCooldownSec{0.f};
  float CraftCooldownSec{0.f};
  float WorkCooldownSec{0.f};
  float WanderTimerSec{0.f};
  glm::vec3 WanderDir{0.f};
  size_t PatrolIndex{0};
  float StandoffSide{1.f};
  CreatureNavigationState Navigation;
};

struct NpcTickContext
{
  CreatureId SelfId{0};
  const CreatureActivityView &View;
  const CreatureBehaviorSnapshot &Snapshot;
  const NpcProfile &Profile;
  NpcScheduleSlot Schedule{NpcScheduleSlot::Work};
  IUWorldPerception &Perception;
  IUCreatureActivitySink &Sink;
  NpcBlackboard &Blackboard;
  float Dt{0.05f};
};

} // namespace cutum
