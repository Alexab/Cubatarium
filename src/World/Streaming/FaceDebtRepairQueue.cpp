#include "World/Streaming/FaceDebtRepairQueue.h"

#include <algorithm>

namespace cutum
{

bool UFaceDebtRepairQueue::EnqueueInto(
    std::deque<glm::ivec3> &queue,
    std::unordered_set<glm::ivec3, IVec3Hash> &set, glm::ivec3 coord)
{
  const auto [entry, inserted] = set.insert(coord);
  if (!inserted)
  {
    return false;
  }
  try
  {
    queue.push_back(coord);
  }
  catch (...)
  {
    set.erase(entry);
    throw;
  }
  return true;
}

bool UFaceDebtRepairQueue::ResetEpochOn(
    std::deque<glm::ivec3> &queue,
    std::unordered_set<glm::ivec3, IVec3Hash> &set, uint64_t &stored_epoch,
    uint64_t mesh_world_epoch)
{
  if (stored_epoch == mesh_world_epoch)
  {
    return false;
  }
  queue.clear();
  set.clear();
  stored_epoch = mesh_world_epoch;
  return true;
}

bool UFaceDebtRepairQueue::Enqueue(glm::ivec3 coord)
{
  return EnqueueInto(Queue_, Set_, coord);
}

void UFaceDebtRepairQueue::ResetForEpoch(uint64_t world_epoch)
{
  (void)ResetEpochOn(Queue_, Set_, WorldEpoch_, world_epoch);
}

void UFaceDebtRepairQueue::Clear()
{
  Queue_.clear();
  Set_.clear();
}

int UFaceDebtRepairQueue::Drain(
    int budget, const std::function<DrainAction(glm::ivec3)> &visitor)
{
  if (budget <= 0 || Queue_.empty() || !visitor)
  {
    return 0;
  }
  const int attempts = static_cast<int>(
      std::min<size_t>(Queue_.size(), static_cast<size_t>(budget)));
  int processed = 0;
  for (int i = 0; i < attempts && !Queue_.empty(); ++i)
  {
    const glm::ivec3 coord = Queue_.front();
    const DrainAction action = visitor(coord);
    Queue_.pop_front();
    if (action == DrainAction::Requeue)
    {
      Queue_.push_back(coord);
    }
    else
    {
      Set_.erase(coord);
    }
    ++processed;
  }
  return processed;
}

bool UFaceDebtRepairQueue::Contains(glm::ivec3 coord) const
{
  return Set_.count(coord) != 0;
}

} // namespace cutum
