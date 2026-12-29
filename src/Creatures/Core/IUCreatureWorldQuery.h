#pragma once

#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "World/Collision/WorldCollision.h"
#include "World/Math/CollisionVolume.h"

#include <glm/vec3.hpp>
#include <string>

namespace cutum
{

class UCreature;
struct CreatureDefinition;

/// Narrow world contract required by UCreatureIntentExecutor so creature
/// intent execution and footprint orientation stay decoupled from UWorld.
class IUCreatureWorldQuery
{
public:
  virtual ~IUCreatureWorldQuery() = default;

  virtual const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const = 0;
  virtual bool IsCreatureHabitatSurvivalEnabled() const = 0;
  virtual bool IsStepUpEnabled() const = 0;
  virtual bool IsCameraInsideFluid(const glm::vec3 &pos) const = 0;
  virtual bool HasBodySupport(const CollisionVolume &vol) const = 0;
  virtual bool DepenetrateBlockBodyXZ(glm::vec3 &bodyOrigin,
                                      const glm::vec3 &size) const = 0;
  virtual bool CheckBlockCollisionVolume(const CollisionVolume &vol) const = 0;
  virtual bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                            CreatureId ignoreId) const = 0;
  virtual SampledFluidState
  SampleFluidPhysicsVolume(const CollisionVolume &vol) const = 0;
  virtual EnvironmentSample
  ProbeEnvironmentMemoized(const glm::vec3 &bodyOrigin,
                           const glm::vec3 &size) const = 0;
  virtual bool HabitatAllowsMovementAt(CreatureHabitat habitat,
                                       const glm::vec3 &bodyOrigin,
                                       const glm::vec3 &size,
                                       float maxClimbDropBlocks) const = 0;
  virtual glm::vec3
  ResolveTerrestrialMobMovement(const glm::vec3 &bodyOrigin,
                                const glm::vec3 &xzMove, const glm::vec3 &size,
                                CreatureId id, float maxClimb,
                                float maxDrop) const = 0;
  virtual void ApplyMotorStep(glm::vec3 &eye,
                              UCreatureLocomotionController &locomotion,
                              const CreatureInput &verticalInput,
                              const glm::vec3 &wish, float speed, float dt,
                              CreatureId id, bool stepUp) = 0;
  virtual void SyncFeetFromLocomotion(UCreature &creature,
                                      glm::vec3 &eyeAfterLocomotion) const = 0;
  virtual void RebuildLocomotionFacts(
      UCreature &creature, const CreatureLocomotionRawInput &rawInput,
      const CreatureLocomotionCapabilities &caps) const = 0;
};

} // namespace cutum
