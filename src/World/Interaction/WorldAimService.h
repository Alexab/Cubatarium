#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "World/Interaction/InteractionReach.h"
#include "World/Raycast/BlockRaycast.h"
#include <glm/glm.hpp>
#include <optional>

namespace cutum
{

class UWorld;

/// Player aim-ray resolution, reach queries, block/creature targeting, and
/// intersection state updates decoupled from UWorldViewBinding.
class UWorldAimService
{
public:
  static void UpdateIntersection(UWorld &world, const glm::vec3 &position,
                                 const glm::vec3 &front);
  static bool GetPlayerAimRay(const UWorld &world, PlayerAimRay &out);
  static float GetPlayerBlockReach(const UWorld &world);
  static float GetPlayerToolReach(const UWorld &world);
  static std::optional<BlockRayHit>
  RaycastAimBlock(const UWorld &world, const PlayerAimRay &ray, float reach,
                  BlockRaycastTargetMode mode);
  static bool IsHoldingPlaceableBlock(const UWorld &world);
  static glm::vec3 GetPlayerAimDirectionFromEye(const UWorld &world,
                                                const PlayerAimRay &ray,
                                                float maxDistance);
  static std::optional<CreatureId> PickAimCreature(const UWorld &world,
                                                   const PlayerAimRay &ray,
                                                   float reach);
};

} // namespace cutum
