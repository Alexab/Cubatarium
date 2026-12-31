#include "World/Physics/FluidUpdateSet.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "World/Core/BlockWorld.h"

#include <algorithm>

namespace cutum
{

bool UFluidUpdateSet::Enqueue(glm::ivec3 block_pos)
{
  if (Keys.find(block_pos) != Keys.end())
  {
    return false;
  }
  if (Keys.size() >= static_cast<size_t>(Budgets.LiquidQueueHardLimit))
  {
    ++Stats.Dropped;
    // W6.3: remember the drop for retry instead of losing the cell.
    if (DroppedRetry.size() < kMaxDroppedRetry)
    {
      DroppedRetry.push_back(block_pos);
    }
    return false;
  }
  Keys.insert(block_pos);
  Fifo.push_back(block_pos);
  ++Stats.Enqueued;
  Stats.Depth = Keys.size();
  return true;
}

void UFluidUpdateSet::EnqueueFrontier(
    const UBlockWorld &world, const UBlockDefinitionStorage &definitions,
    glm::ivec3 center, int radius_blocks)
{
  const int radius = std::max(0, radius_blocks);
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dy = -radius; dy <= radius; ++dy)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        const glm::ivec3 pos(center.x + dx, center.y + dy, center.z + dz);
        const BlockId id = world.GetBlock(pos);
        if (const BlockDefinition *def = definitions.GetById(id))
        {
          if (def->Physics.IsLiquid)
          {
            Enqueue(pos);
          }
        }
      }
    }
  }
}

int UFluidUpdateSet::GetTickBudget() const
{
  return std::max(0, Budgets.FluidBlocksPerTickMax > 0
                         ? Budgets.FluidBlocksPerTickMax
                         : Budgets.LiquidEventsPerTickMax);
}

std::vector<glm::ivec3> UFluidUpdateSet::PopBudgeted()
{
  return PopBudgeted(GetTickBudget());
}

std::vector<glm::ivec3> UFluidUpdateSet::PopBudgeted(int budget)
{
  std::vector<glm::ivec3> out;
  out.reserve(static_cast<size_t>(budget));
  while (!Fifo.empty() && static_cast<int>(out.size()) < budget)
  {
    const glm::ivec3 pos = Fifo.front();
    Fifo.pop_front();
    if (Keys.erase(pos) == 0)
    {
      continue;
    }
    out.push_back(pos);
    ++Stats.Processed;
  }
  // W6.3: once the pressure is gone, give the dropped cells another turn.
  // The retry threshold is the parsed-but-previously-unused
  // LiquidQueueSoftLimit (water audit W6.7): drops re-enter when the queue
  // drains below the soft limit.
  const size_t retry_threshold =
      Budgets.LiquidQueueSoftLimit > 0
          ? static_cast<size_t>(Budgets.LiquidQueueSoftLimit)
          : static_cast<size_t>(std::max(1, Budgets.LiquidQueueHardLimit)) / 2;
  if (!DroppedRetry.empty() && Keys.size() < retry_threshold)
  {
    const size_t pending = std::min(DroppedRetry.size(), kRetryBatchMax);
    const size_t limit = static_cast<size_t>(Budgets.LiquidQueueHardLimit);
    for (size_t attempt = 0; attempt < pending && Keys.size() < limit; ++attempt)
    {
      const glm::ivec3 pos = DroppedRetry.front();
      DroppedRetry.pop_front();
      Enqueue(pos);
    }
  }
  Stats.Depth = Keys.size();
  return out;
}

size_t UFluidUpdateSet::RemoveSection(glm::ivec3 section)
{
  if (Keys.empty() && DroppedRetry.empty())
    return 0;
  const auto in_section = [section](const glm::ivec3 &cell) {
    return UChunkManager::WorldToChunk(cell) == section;
  };
  // Remove both representations. A stale FIFO entry could otherwise
  // consume the key for a newly loaded incarnation of the same cell.
  const auto queued = Fifo.size();
  Fifo.erase(std::remove_if(Fifo.begin(), Fifo.end(), [&](const glm::ivec3 &cell) {
    if (!in_section(cell))
      return false;
    Keys.erase(cell);
    return true;
  }), Fifo.end());
  size_t removed = queued - Fifo.size();
  const auto retry_before = DroppedRetry.size();
  DroppedRetry.erase(std::remove_if(DroppedRetry.begin(), DroppedRetry.end(), in_section),
                     DroppedRetry.end());
  removed += retry_before - DroppedRetry.size();
  Stats.Depth = Keys.size();
  return removed;
}

void UFluidUpdateSet::Clear()
{
  Keys.clear();
  Fifo.clear();
  DroppedRetry.clear();
  Stats = {};
}

} // namespace cutum
