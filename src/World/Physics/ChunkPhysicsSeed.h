#ifndef CHUNKPHYSICSSEED_H
#define CHUNKPHYSICSSEED_H

#include "World/Physics/FluidReflowScan.h"
#include <glm/glm.hpp>

namespace cutum
{

class UWorld;
class UWorldBlockPhysicsService;

struct ChunkPhysicsSeedBudgets
{
  int MaxColumnsPerCommit{8};
  int MaxLiquidEnqueuePerCommit{128};
};

struct DeferredPhysicsSeed
{
  glm::ivec3 Section{0};
  FluidFrontierCursor Frontier;
  bool FallingSeeded{false};
  bool Rescan{false};
};

bool SeedPhysicsOnChunkCommitted(UWorld &world, UWorldBlockPhysicsService &physics,
                                 DeferredPhysicsSeed &work,
                                 const ChunkPhysicsSeedBudgets &budgets);

} // namespace cutum

#endif // CHUNKPHYSICSSEED_H
