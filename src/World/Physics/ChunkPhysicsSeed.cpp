#include "World/Physics/ChunkPhysicsSeed.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Physics/PhysicsChunkDistance.h"
#include "World/Physics/WorldBlockPhysicsService.h"

namespace cutum
{

namespace
{

void SeedFalling(UWorld &world, glm::ivec3 chunk_coord, int max_columns)
{
  const glm::ivec3 focus = world.GetMovementDiagnostics().feetChunk;
  const int liquid_radius = world.GetPhysicsBudgets().LiquidUpdateRadiusChunks;
  const int falling_radius = world.GetPhysicsBudgets().FallingScanRadiusChunks;
  const int max_radius = std::max(liquid_radius, falling_radius);
  if (ChebyshevChunkDistance(chunk_coord, focus) > max_radius)
  {
    return;
  }

  const UBlockRegistry &registry = world.GetBlockRegistry();
  UBlockWorld &block_world = world.GetBlockWorld();
  const glm::ivec3 origin = chunk_coord * CHUNK_SIZE;
  int columns_scanned = 0;

  for (int lz = 0;
       lz < CHUNK_SIZE && columns_scanned < max_columns; ++lz)
  {
    for (int lx = 0;
         lx < CHUNK_SIZE && columns_scanned < max_columns; ++lx)
    {
      ++columns_scanned;
      for (int ly = CHUNK_SIZE - 1; ly >= 0; --ly)
      {
        const glm::ivec3 pos = origin + glm::ivec3(lx, ly, lz);
        const BlockId id = block_world.GetBlock(pos);
        if (id == BLOCK_AIR)
        {
          continue;
        }
        if (registry.IsFallingBlock(id))
        {
          world.TrySeedFallingAt(pos);
        }
        break;
      }
    }
  }
}

int AvailableQueueSlots(int limit, size_t depth)
{
  return limit > 0 && depth < static_cast<size_t>(limit)
      ? limit - static_cast<int>(depth) : 0;
}

} // namespace

bool SeedPhysicsOnChunkCommitted(UWorld &world, UWorldBlockPhysicsService &physics,
                                 DeferredPhysicsSeed &work,
                                 const ChunkPhysicsSeedBudgets &budgets)
{
  if (!work.FallingSeeded && budgets.MaxColumnsPerCommit > 0)
  {
    SeedFalling(world, work.Section, budgets.MaxColumnsPerCommit);
    work.FallingSeeded = true;
  }

  const auto &queues = world.GetPhysicsBudgets();
  const FluidFrontierBudget frontier_budget{
      budgets.MaxLiquidEnqueuePerCommit,
      AvailableQueueSlots(queues.LiquidQueueHardLimit, physics.GetFluidQueueStats().Depth),
      AvailableQueueSlots(queues.BlockQueueHardLimit, physics.GetBlockQueueStats().Depth)};
  return ScanChunkFluidFrontier(world, work.Section, work.Frontier, frontier_budget);
}

} // namespace cutum
