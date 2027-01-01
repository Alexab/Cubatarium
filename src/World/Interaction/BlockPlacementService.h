#ifndef BLOCK_PLACEMENT_SERVICE_H
#define BLOCK_PLACEMENT_SERVICE_H

#include <glm/glm.hpp>
#include <string>

namespace cutum
{

class UCreature;
class UWorld;

/// Block/object placement from view ray or explicit actor intent (economy-gated
/// for blocks).
class UBlockPlacementService
{
public:
  static bool AddObjectByView(UWorld &world, const glm::vec3 &position,
                              const glm::vec3 &front);
  static bool PlaceActiveObjectByView(UWorld &world, const glm::vec3 &position,
                                      const glm::vec3 &front);
  /// Place `blockId` at the view target and consume one of the held item.
  static bool PlaceBlockFromHeldItem(UWorld &world, const glm::vec3 &position,
                                     const glm::vec3 &front,
                                     const std::string &blockId);
  /// Actor-generic block placement (for autonomous bots, remote players, and
  /// server-side actions) without camera raycasts.
  static bool PlaceBlockForCreature(UWorld &world, UCreature &actor,
                                    const glm::ivec3 &blockPos,
                                    const std::string &blockId,
                                    bool consumeInventory = true,
                                    bool autonomousExpansion = false);
};

} // namespace cutum

#endif
