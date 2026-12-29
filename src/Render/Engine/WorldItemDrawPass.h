#ifndef WORLD_ITEM_DRAW_PASS_H
#define WORLD_ITEM_DRAW_PASS_H

#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Items/WorldItemSystem.h"
#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

namespace cutum
{

class CreatureDrawQueue;

/// Render pass submitting loose and carried physical world items into
/// CreatureDrawQueue, with conservative pre-submit distance and frustum culling
/// before mesh lookup or draw submission.
class UWorldItemDrawPass
{
public:
  static WorldItemDrawLight RequestDrawLight(IUWorldRenderReadModel &world,
                                             glm::vec3 position,
                                             uint64_t instance = 0);

  static void Draw(IUWorldRenderReadModel &world, CreatureDrawQueue &queue,
                   const glm::mat4 &viewProj, bool frustum_culling,
                   glm::vec3 camera, float max_distance, bool local_light);
};

} // namespace cutum

#endif
