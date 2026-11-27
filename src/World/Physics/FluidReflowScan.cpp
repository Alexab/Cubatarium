#include <array>

#include "World/Physics/FluidReflowScan.h"

#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/World.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/MaterialReactionRules.h"

namespace cutum
{

namespace
{

constexpr std::array<glm::ivec3, 6> kNeighbors = {
    glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
    glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};

bool SuppressOceanSeed(const UWorld &world, const UBlockDefinitionStorage &defs,
                       glm::ivec3 pos, BlockId id)
{
  const auto &settings = world.GetProceduralSettings();
  if (!settings.FillWater || pos.y > settings.SeaLevel)
    return false;
  const auto *def = defs.GetById(id);
  // Calm sea sources and low-level liquids below the sea use the seal path.
  return def && def->Physics.IsLiquid &&
         (def->Physics.FluidMaxLevel < 7 || world.GetBlockWorld().GetFluidState(pos).IsSource());
}

bool TryEnqueueCell(UWorld &world, glm::ivec3 pos)
{
  if (!world.GetPhysicsFeatureFlags().EnableFluids)
    return false;
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const auto &terrain = world.GetBlockWorld();
  const UBlockDefinitionStorage *definitions = registry.GetDefinitions();
  const BlockId id = terrain.GetBlock(pos);
  if (!definitions || SuppressOceanSeed(world, *definitions, pos, id) ||
      !UFluidSpreadSystem::HasSpreadTarget(terrain, *definitions, pos,
                                          world.GetProceduralSettings().MinHeight))
    return false;

  // Let the transform tick reschedule a liquid cell that is off-phase.
  world.ForceEnqueueFluidAt(pos);
  return true;
}

int EnqueueLocalFrontier(UWorld &world, glm::ivec3 pos, int budget)
{
  if (budget <= 0)
    return 0;
  int enqueued = TryEnqueueCell(world, pos) ? 1 : 0;
  // Horizontal flow is computed by the receiving cell, even when the liquid
  // source is already stable. Check both sides of that frontier.
  for (const auto offset : kNeighbors)
  {
    if (enqueued == budget)
      break;
    enqueued += TryEnqueueCell(world, pos + offset) ? 1 : 0;
  }
  return enqueued;
}

void ScanColumn(UWorld &world, glm::ivec3 column_base, int max_enqueue,
                int &enqueued)
{
  if (enqueued >= max_enqueue)
  {
    return;
  }
  const UBlockWorld &block_world = world.GetBlockWorld();
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const UBlockDefinitionStorage *definitions = registry.GetDefinitions();
  if (definitions == nullptr)
  {
    return;
  }

  for (int y = CHUNK_SIZE - 1; y >= 0; --y)
  {
    const glm::ivec3 pos = column_base + glm::ivec3(0, y, 0);
    const BlockId id = block_world.GetBlock(pos);
    if (id == BLOCK_AIR)
    {
      continue;
    }
    if (registry.IsLiquid(id))
    {
      const auto profile = world.GetPhysicsProfile();
      if ((profile == PhysicsProfile::Advanced ||
           (profile == PhysicsProfile::Standard && world.GetPhysicsFeatureFlags().EnableMaterialRules)) &&
          UMaterialReactionRules::HasLiquidContact(block_world, registry, pos))
      {
        world.PublishBlockPhysicsEvent(pos);
        ++enqueued;
      }
      if (!SuppressOceanSeed(world, *definitions, pos, id))
        enqueued += EnqueueLocalFrontier(world, pos, max_enqueue - enqueued);
    }
    else if (UFluidSpreadSystem::CanReceiveFluid(block_world, *definitions, pos))
      enqueued += TryEnqueueCell(world, pos) ? 1 : 0;
    break;
  }
}

} // namespace

void EnqueueFluidFrontierAt(UWorld &world, glm::ivec3 block_pos)
{
  EnqueueLocalFrontier(world, block_pos, 1 + static_cast<int>(kNeighbors.size()));
}

void ScanChunkFluidFrontier(UWorld &world, glm::ivec3 chunk_coord,
                            int max_enqueue)
{
  const glm::ivec3 origin = chunk_coord * CHUNK_SIZE;
  int enqueued = 0;
  for (int lz = 0; lz < CHUNK_SIZE && enqueued < max_enqueue; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE && enqueued < max_enqueue; ++lx)
    {
      ScanColumn(world, origin + glm::ivec3(lx, 0, lz), max_enqueue, enqueued);
    }
  }
  for (int i = 0; i < CHUNK_SIZE && enqueued < max_enqueue; ++i)
  {
    ScanColumn(world, origin + glm::ivec3(i, 0, -1), max_enqueue, enqueued);
    ScanColumn(world, origin + glm::ivec3(i, 0, CHUNK_SIZE), max_enqueue,
               enqueued);
    ScanColumn(world, origin + glm::ivec3(-1, 0, i), max_enqueue, enqueued);
    ScanColumn(world, origin + glm::ivec3(CHUNK_SIZE, 0, i), max_enqueue,
               enqueued);
  }
}

} // namespace cutum
