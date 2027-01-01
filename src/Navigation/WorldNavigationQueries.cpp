#include "Navigation/WorldNavigationQueries.h"
#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Environment/CreatureTraverseQueries.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"

namespace cutum
{

NavigationStandNode NavigationStandNodeFromBody(const glm::vec3 &body_origin)
{
  NavigationStandNode node;
  node.x = WorldCoordToBlockIndex(body_origin.x);
  node.z = WorldCoordToBlockIndex(body_origin.z);
  node.ground_y = WorldCoordToBlockIndex(body_origin.y - 0.05f);
  return node;
}

UWorldNavigationQueries::UWorldNavigationQueries(const UWorld &world)
    : World(world)
{
}

bool UWorldNavigationQueries::IsTerrestrialStandNode(
    const NavigationStandNode &node, float body_height, float body_width,
    bool reject_fluid_nodes) const
{
  const UBlockRegistry &registry = World.GetBlockRegistry();
  const glm::ivec3 ground(node.x, node.ground_y, node.z);
  const BlockId ground_id = World.GetBlockWorld().GetBlock(ground);
  if (!registry.BlocksMovement(ground_id) || ground_id == BLOCK_AIR)
  {
    return false;
  }
  const float feet_y = BlockTopY(node.ground_y);
  const glm::vec3 size_blocks(body_width, body_height, body_width);
  const glm::vec3 body_origin(static_cast<float>(node.x), feet_y,
                              static_cast<float>(node.z));
  // Nav-hot path: ground + block clearance only (no fluid volume probe).
  if (!CanCreatureStandAtNav(World, body_origin, size_blocks, 1.25f))
  {
    return false;
  }
  // Terrestrial A* runs with reject_fluid_nodes: a stand whose body column
  // touches water (liquid blocks or waterlogged kelp/seagrass) is not a
  // walkable node — chase/flee paths must not route across lakes.
  if (reject_fluid_nodes && CreatureColumnTouchesFluid(World, body_origin,
                                                       body_height))
  {
    return false;
  }
  return true;
}

bool UWorldNavigationQueries::CanStepTerrestrial(
    const NavigationStandNode &from, const NavigationStandNode &to,
    float max_jump, float max_drop, float body_height,
    float body_width, bool reject_fluid_nodes) const
{
  const int dx = std::abs(to.x - from.x);
  const int dz = std::abs(to.z - from.z);
  if (dx + dz != 1)
  {
    return false;
  }
  if (!IsTerrestrialStandNode(to, body_height, body_width, reject_fluid_nodes))
  {
    return false;
  }
  const float dy = static_cast<float>(to.ground_y - from.ground_y);
  if (dy > max_jump + 0.01f || dy < -max_drop - 0.01f)
  {
    return false;
  }
  // Climb-through cells only (not the landing solid at to.ground_y).
  // Old check used from.ground_y+1 at destination — for dy==1 that IS the
  // landing block, so every 1-block step-up was rejected (pits/stairs).
  if (dy > 0.01f)
  {
    for (int y = from.ground_y + 1; y < to.ground_y; ++y)
    {
      const glm::ivec3 climb_cell(to.x, y, to.z);
      if (World.GetBlockRegistry().BlocksMovement(
              World.GetBlockWorld().GetBlock(climb_cell)))
      {
        return false;
      }
    }
  }
  return true;
}

bool UWorldNavigationQueries::CanTraverseDoorAt(const NavigationStandNode &node,
                                                float body_height) const
{
  const UBlockRegistry &registry = World.GetBlockRegistry();
  const UBlockWorld &bw = World.GetBlockWorld();
  const glm::ivec3 ground(node.x, node.ground_y, node.z);
  const BlockId ground_id = bw.GetBlock(ground);
  if (!registry.BlocksMovement(ground_id) || ground_id == BLOCK_AIR)
  {
    return false;
  }
  const int heightCells = std::max(1, static_cast<int>(std::ceil(body_height)));
  bool sawDoor = false;
  for (int dy = 1; dy <= heightCells; ++dy)
  {
    const glm::ivec3 cell(node.x, node.ground_y + dy, node.z);
    const BlockId id = bw.GetBlock(cell);
    if (registry.IsLiquid(id))
    {
      return false;
    }
    if (!registry.BlocksMovement(id))
    {
      continue;
    }
    const std::string &name = registry.GetTypeNameById(id);
    if (name == "wooden_door" || name == "wooden_door_upper" ||
        name == "wooden_gate" || name == "trapdoor")
    {
      sawDoor = true;
      continue;
    }
    return false;
  }
  return sawDoor;
}

float UWorldNavigationQueries::StepCostMultiplier(
    const NavigationStandNode &node) const
{
  const BlockId id =
      World.GetBlockWorld().GetBlock(glm::ivec3(node.x, node.ground_y, node.z));
  if (id == BLOCK_AIR)
  {
    return 1.0f;
  }
  const std::string &name = World.GetBlockRegistry().GetTypeNameById(id);
  if (name == "mtg_cobble" || name == "mtg_mossycobble" ||
      name == "mtg_desert_cobble" || name.rfind("cu_masonry_", 0) == 0)
  {
    return 0.72f;
  }
  return 1.0f;
}

} // namespace cutum
