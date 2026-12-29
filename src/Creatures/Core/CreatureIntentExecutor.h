#pragma once

#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/LocomotionTypes.h"

#include <glm/vec3.hpp>

namespace cutum
{

class UCreature;
class IUCreatureWorldQuery;

/// Stateless executor for NPC creature intent steps and footprint orientation
/// over the narrow IUCreatureWorldQuery contract.
class UCreatureIntentExecutor
{
public:
  static void Execute(UCreature &creature, IUCreatureWorldQuery &world,
                      float dt);
  static void UpdateFootprintOrientation(UCreature &creature,
                                         const IUCreatureWorldQuery &world);

private:
  static bool TryIdleIntentFastPath(UCreature &creature,
                                    const IUCreatureWorldQuery &world, float dt,
                                    const glm::vec3 &bodyOriginBefore,
                                    CreatureHabitat habitat, bool airMobility);
  static void UpdateMovementModeForHabitat(UCreature &creature,
                                           CreatureHabitat habitat,
                                           bool airMobility);
  static void ShapeMovementWishAndSpeed(const UCreature &creature,
                                        const IUCreatureWorldQuery &world,
                                        CreatureHabitat habitat,
                                        bool airMobility, glm::vec3 &wish,
                                        float &speed);
  static void RunMotorStep(UCreature &creature, IUCreatureWorldQuery &world,
                           glm::vec3 &eye, const CreatureInput &verticalInput,
                           const glm::vec3 &wish, float speed, float dt);
  static void EnforceHabitatAfterMove(
      UCreature &creature, const IUCreatureWorldQuery &world,
      CreatureHabitat habitat, const glm::vec3 &bodyOriginBefore,
      const UCreatureLocomotionController &locomotionBefore,
      const glm::vec3 &diagIntentDir, float diagIntentSpeed,
      const glm::vec3 &wish);
  static void ApplyIdleFluidSink(UCreature &creature,
                                 IUCreatureWorldQuery &world,
                                 CreatureHabitat habitat, const glm::vec3 &wish,
                                 float dt, const CreatureInput &verticalInput);
  static void FaceTravelDirection(UCreature &creature,
                                  const glm::vec3 &bodyOriginBefore,
                                  const glm::vec3 &wish);
  static void FinishIntentFrame(UCreature &creature,
                                const IUCreatureWorldQuery &world, float dt,
                                const glm::vec3 &bodyOriginBefore,
                                const glm::vec3 &diagIntentDir,
                                float diagIntentSpeed);
};

} // namespace cutum
