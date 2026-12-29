#pragma once

#include "Activity/CreatureThinkPolicy.h"
#include "Activity/CreatureActivityTypes.h"
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class IUWorldCameraView;
class UCreature;
class UWorld;

/// Per-frame simulation tick coordinator: player/camera locomotion sync,
/// collision ring readiness gate, NPC intent execution, rider carry,
/// controlled creature influence, and survival systems.
class UWorldSimulationTick
{
public:
  void RunPhysicsFrame(UWorld &world);

  void EnsureCollisionRingReadiness(
      UWorld &world, const std::shared_ptr<IUWorldCameraView> &camera,
      const glm::ivec3 &feetBlock);
  void UpdateCollisionReadinessGate(
      UWorld &world, const std::shared_ptr<IUWorldCameraView> &camera,
      const glm::ivec3 &feetBlock, bool hasFeetBlock);
  bool SyncControlledBodyFromCamera(
      UWorld &world, UCreature *controlled,
      const std::shared_ptr<IUWorldCameraView> &camera);
  void TickNpcCreatureIntents(UWorld &world, float dt, CreatureFrameLoad load,
                              CreatureId mountId,
                              const glm::vec3 &mountOriginBefore,
                              float mountYawBefore);
  void ResolveControlledCreatureInfluence(UWorld &world, float dt);
  void TickSurvivalSystems(UWorld &world, float dt);

private:
  bool PrevCollisionRingReady{true};
  bool WasCollisionReady{true};
};

} // namespace cutum
