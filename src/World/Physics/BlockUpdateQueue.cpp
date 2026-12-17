#include "World/Physics/BlockUpdateQueue.h"
#include "World/Physics/PhysicsChunkDistance.h"
#include "World/Physics/PhysicsQueuePurge.h"
#include <algorithm>
#include <tuple>
#include <utility>

namespace cutum
{

bool UBlockUpdateQueue::EventOrder::operator()(const BlockUpdateEvent &lhs,
                                               const BlockUpdateEvent &rhs) const
{
  const auto lk = std::make_tuple(lhs.TriggerTick, static_cast<int>(lhs.Priority),
                                  lhs.ChunkCoord.x, lhs.ChunkCoord.y,
                                  lhs.ChunkCoord.z, lhs.LocalOrder);
  const auto rk = std::make_tuple(rhs.TriggerTick, static_cast<int>(rhs.Priority),
                                  rhs.ChunkCoord.x, rhs.ChunkCoord.y,
                                  rhs.ChunkCoord.z, rhs.LocalOrder);
  return lk > rk;
}

size_t UBlockUpdateQueue::EventKeyHash::operator()(const EventKey &key) const noexcept
{
  size_t hash = static_cast<size_t>(key.triggerTick);
  hash ^= static_cast<size_t>(key.x) * 73856093u;
  hash ^= static_cast<size_t>(key.y) * 19349663u;
  hash ^= static_cast<size_t>(key.z) * 83492791u;
  hash ^= static_cast<size_t>(key.type) * 2654435761u;
  hash ^= static_cast<size_t>(key.terrainIncarnation) * 2246822519u;
  return hash;
}

UBlockUpdateQueue::EventKey
UBlockUpdateQueue::BuildKey(const BlockUpdateEvent &event) const
{
  return EventKey{event.BlockPos.x, event.BlockPos.y, event.BlockPos.z, event.Type,
                  event.TriggerTick, event.TerrainIncarnation};
}

void UBlockUpdateQueue::ReplaceLeastPreferred(const BlockUpdateEvent &event,
                                             const EventKey &key,
                                             const RetainPending &retain_pending)
{
  const auto rank = [&](const BlockUpdateEvent &queued)
  {
    return std::make_tuple(ChebyshevChunkDistance(queued.ChunkCoord, FocusChunk),
                           queued.Priority, queued.LocalOrder);
  };
  const auto victim = std::max_element(
      Queue.begin(), Queue.end(), [&](const auto &lhs, const auto &rhs)
      { return rank(lhs) < rank(rhs); });
  if (retain_pending)
    retain_pending(*victim);
  // The replacement uses the same heap slot and deduplication node.
  auto node = Keys.extract(BuildKey(*victim));
  node.value() = key;
  Keys.insert(std::move(node));
  *victim = event;
  std::make_heap(Queue.begin(), Queue.end(), EventOrder{});
  ++Stats.Purged;
  WarnOncePhysicsQueuePurge("block_update");
}

bool UBlockUpdateQueue::Enqueue(const BlockUpdateEvent &event,
                               const RetainPending &retain_pending)
{
  const EventKey key = BuildKey(event);
  if (Keys.find(key) != Keys.end())
  {
    return false;
  }
  const auto hard_limit = static_cast<size_t>(std::max(0, Budgets.BlockQueueHardLimit));
  if (hard_limit == 0 || Queue.size() > hard_limit)
  {
    // Let the consumer drain accepted work if limits were lowered at runtime.
    if (retain_pending)
      retain_pending(event);
    ++Stats.Dropped;
    return false;
  }
  if (Queue.size() >= static_cast<size_t>(Budgets.BlockQueueSoftLimit) &&
      event.Priority == BlockUpdatePriority::Low)
  {
    if (retain_pending)
      retain_pending(event);
    ++Stats.Deferred;
    return false;
  }

  if (Queue.size() == hard_limit)
  {
    ReplaceLeastPreferred(event, key, retain_pending);
  }
  else
  {
    const auto key_it = Keys.insert(key).first;
    try
    {
      Queue.push_back(event);
    }
    catch (...)
    {
      Keys.erase(key_it);
      throw;
    }
    std::push_heap(Queue.begin(), Queue.end(), EventOrder{});
  }
  ++Stats.Enqueued;
  Stats.Depth = Queue.size();
  return true;
}

std::vector<BlockUpdateEvent> UBlockUpdateQueue::PopBudgeted(size_t reserved)
{
  std::vector<BlockUpdateEvent> out;
  const size_t total =
      static_cast<size_t>(std::max(0, Budgets.BlockEventsPerTickMax));
  const size_t budget = total - std::min(total, reserved);
  out.reserve(std::min(budget, Queue.size()));
  while (!Queue.empty() && out.size() < budget)
  {
    std::pop_heap(Queue.begin(), Queue.end(), EventOrder{});
    out.push_back(Queue.back());
    Keys.erase(BuildKey(Queue.back()));
    Queue.pop_back();
  }
  if (!Queue.empty())
  {
    Stats.Deferred += Queue.size();
  }
  Stats.Processed += out.size();
  Stats.Depth = Queue.size();
  return out;
}

void UBlockUpdateQueue::Clear()
{
  Queue = std::vector<BlockUpdateEvent>{};
  Keys.clear();
  Stats = BlockUpdateQueueStats{};
}

} // namespace cutum
