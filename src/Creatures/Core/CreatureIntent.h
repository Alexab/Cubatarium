#ifndef CREATUREINTENT_H
#define CREATUREINTENT_H

#include "Creatures/Influence/InfluenceTypes.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>

namespace cutum
{

/// Desired influence for this tick (melee/ranged/dig/place/use/interact/aura).
struct InfluenceIntent
{
  InfluenceChannel Channel{InfluenceChannel::None};
  uint64_t TargetId{0};
  glm::vec3 TargetPoint{0.0f};
  bool HasTargetPoint{false};
  glm::ivec3 TargetBlockPos{0};
  glm::ivec3 TargetFaceNormal{0, 1, 0};
  bool HasTargetBlock{false};
  std::string ActionId;
  /// Block type id for InfluenceChannel::Place (empty = active hotbar block).
  std::string BlockId;
  /// True when InfluenceChannel::Use targets a world block/creature via
  /// USurvivalSystems (hoe/seeds/shears/water/flint) instead of self-consume.
  bool WorldUse{false};
  /// True when a bot action is an autonomous world expansion (gated by
  /// gameplay.bot_world_edits == "autonomous").
  bool AutonomousExpansion{false};
};

struct CreatureIntent
{
  glm::vec3 moveDirWorld{0.0f};
  float moveSpeed{0.0f};
  bool wantJump{false};
  bool wantCrouch{false};
  bool wantSprint{false};
  bool wantBlocking{false};
  bool wantSit{false};
  bool wantSleep{false};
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
