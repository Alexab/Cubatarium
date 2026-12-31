#ifndef CREATUREINTENT_H
#define CREATUREINTENT_H

#include "Creatures/Influence/InfluenceTypes.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>

namespace cutum
{

/// Desired influence for this tick (melee/dig/use/aura). Sole attack/dig SoT.
struct InfluenceIntent
{
  InfluenceChannel Channel{InfluenceChannel::None};
  uint64_t TargetId{0};
  glm::vec3 TargetPoint{0.0f};
  bool HasTargetPoint{false};
  glm::ivec3 TargetBlockPos{0};
  bool HasTargetBlock{false};
  std::string ActionId;
};

struct CreatureIntent
{
  glm::vec3 moveDirWorld{0.0f};
  float moveSpeed{0.0f};
  bool wantJump{false};
  /// Leave the ground to this height even without legs (a fish on land).
  float hopHeight{0.0f};
  /// A flyer stops flying: gravity sets it down and it sits.
  bool land{false};
  bool clearOnApply{true};
  /// The brain is chasing or attacking a target. Influence names a target only
  /// on the tick of a strike, so it cannot tell when a hunt begins.
  bool hunting{false};
  LocomotionState suggestedAnim{LocomotionState::Idle};
  glm::vec3 lookAtWorld{0.0f};
  float lookAtWeight{0.0f};
  InfluenceIntent Influence{};
};

} // namespace cutum

#endif
