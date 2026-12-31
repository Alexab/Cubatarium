#ifndef FLUIDREFLOWSCAN_H
#define FLUIDREFLOWSCAN_H

#include <glm/glm.hpp>

namespace cutum
{

class UWorld;

struct FluidFrontierCursor
{
  int Cell{0};
  int Action{0};
};

struct FluidFrontierBudget
{
  int Events{0};
  int FluidSlots{0};
  int MaterialSlots{0};
};

// Enqueue fluid frontier cells around a block change (Luanti ReflowScan-style).
void EnqueueFluidFrontierAt(UWorld &world, glm::ivec3 block_pos);

// Continue one section and its six neighboring faces. Return true when all
// eligible work has been visited. The next unsubmitted action stays in cursor.
bool ScanChunkFluidFrontier(UWorld &world, glm::ivec3 chunk_coord,
                            FluidFrontierCursor &cursor, FluidFrontierBudget budget);

} // namespace cutum

#endif // FLUIDREFLOWSCAN_H
