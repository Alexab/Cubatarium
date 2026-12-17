#include "World/Physics/BlockUpdateQueue.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>

static void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << "block_update_queue_purge_test: " << message << std::endl;
    std::exit(1);
  }
}

namespace
{

using cutum::BlockUpdateEvent;
using cutum::BlockUpdatePriority;
using cutum::PhysicsBudgets;
using cutum::UBlockUpdateQueue;

PhysicsBudgets Budgets(int hard, int soft = 8)
{
  PhysicsBudgets budgets;
  budgets.BlockEventsPerTickMax = 16;
  budgets.BlockQueueHardLimit = hard;
  budgets.BlockQueueSoftLimit = soft;
  return budgets;
}

BlockUpdateEvent Event(int chunk_x, BlockUpdatePriority priority, int order)
{
  BlockUpdateEvent event;
  event.BlockPos = {16 * chunk_x + order, -33, 0};
  event.ChunkCoord = {chunk_x, -3, 0};
  event.TriggerTick = 1;
  event.Priority = priority;
  event.LocalOrder = order;
  return event;
}

bool Contains(const std::vector<BlockUpdateEvent> &events,
              const BlockUpdateEvent &expected)
{
  return std::any_of(events.begin(), events.end(), [&](const auto &event)
  {
    return event.BlockPos == expected.BlockPos &&
           event.LocalOrder == expected.LocalOrder &&
           event.Priority == expected.Priority;
  });
}

bool DuplicateKeepsExistingEvents()
{
  UBlockUpdateQueue queue;
  queue.SetBudgets(Budgets(2));
  queue.SetFocusChunk({0, -3, 0});
  const auto near = Event(0, BlockUpdatePriority::Normal, 0);
  const auto far = Event(-6, BlockUpdatePriority::Low, 1);
  Expect(queue.Enqueue(near) && queue.Enqueue(far), "fill duplicate fixture");
  auto duplicate = near;
  duplicate.LocalOrder = 9;
  const bool refused = !queue.Enqueue(duplicate);
  const auto events = queue.PopBudgeted();
  return refused && queue.GetStats().Purged == 0 && events.size() == 2 &&
         Contains(events, near) && Contains(events, far);
}

bool SoftRefusalKeepsExistingEvents()
{
  UBlockUpdateQueue queue;
  queue.SetBudgets(Budgets(2, 1));
  queue.SetFocusChunk({0, -3, 0});
  const auto near = Event(0, BlockUpdatePriority::Normal, 0);
  const auto far = Event(-6, BlockUpdatePriority::Normal, 1);
  Expect(queue.Enqueue(near) && queue.Enqueue(far), "fill soft-limit fixture");
  const bool refused = !queue.Enqueue(Event(1, BlockUpdatePriority::Low, 2));
  const auto events = queue.PopBudgeted();
  return refused && queue.GetStats().Deferred == 1 &&
         queue.GetStats().Purged == 0 && events.size() == 2 &&
         Contains(events, near) && Contains(events, far);
}

bool EvictionKeepsHigherPriorityAtSameDistance()
{
  UBlockUpdateQueue queue;
  queue.SetBudgets(Budgets(3));
  queue.SetFocusChunk({0, -3, 0});
  const auto critical = Event(-3, BlockUpdatePriority::Critical, 0);
  const auto older_low = Event(-3, BlockUpdatePriority::Low, 1);
  const auto newer_low = Event(-3, BlockUpdatePriority::Low, 2);
  const auto incoming = Event(0, BlockUpdatePriority::Normal, 3);
  Expect(queue.Enqueue(critical) && queue.Enqueue(older_low) &&
             queue.Enqueue(newer_low) && queue.Enqueue(incoming),
         "fill and replace in priority fixture");
  const auto events = queue.PopBudgeted();
  return queue.GetStats().Purged == 1 && events.size() == 3 &&
         Contains(events, critical) && Contains(events, older_low) &&
         !Contains(events, newer_low) && Contains(events, incoming) &&
         queue.Enqueue(newer_low);
}

bool ReducedCapacityKeepsExistingEvents(int hard)
{
  UBlockUpdateQueue queue;
  queue.SetBudgets(Budgets(2));
  const auto near = Event(0, BlockUpdatePriority::Normal, 0);
  const auto far = Event(-6, BlockUpdatePriority::Normal, 1);
  Expect(queue.Enqueue(near) && queue.Enqueue(far), "fill capacity-change fixture");
  queue.SetBudgets(Budgets(hard));
  const bool refused = !queue.Enqueue(Event(1, BlockUpdatePriority::High, 2));
  const auto events = queue.PopBudgeted();
  return refused && queue.GetStats().Dropped == 1 &&
         queue.GetStats().Purged == 0 && events.size() == 2 &&
         Contains(events, near) && Contains(events, far);
}

bool Report(const char *name, bool passed)
{
  std::cout << name << '=' << (passed ? "PASS" : "FAIL") << '\n';
  return passed;
}

} // namespace

int main()
{
  cutum::UBlockUpdateQueue queue;
  cutum::PhysicsBudgets budgets;
  budgets.BlockEventsPerTickMax = 16;
  budgets.BlockQueueSoftLimit = 8;
  budgets.BlockQueueHardLimit = 4;
  queue.SetBudgets(budgets);
  queue.SetFocusChunk(glm::ivec3(0, 0, 0));

  cutum::BlockUpdateEvent far_event;
  far_event.Type = cutum::BlockUpdateEventType::BlockChanged;
  far_event.Priority = cutum::BlockUpdatePriority::Low;
  far_event.BlockPos = glm::ivec3(100, 0, 0);
  far_event.ChunkCoord = glm::ivec3(6, 0, 0);
  far_event.TriggerTick = 1;
  far_event.LocalOrder = 1;

  for (int i = 0; i < 4; ++i)
  {
    cutum::BlockUpdateEvent ev = far_event;
    ev.BlockPos.x = 100 + i;
    ev.ChunkCoord.x = 6 + i;
    ev.LocalOrder = static_cast<uint64_t>(i);
    Expect(queue.Enqueue(ev), "expected far enqueue");
  }

  cutum::BlockUpdateEvent near_event = far_event;
  near_event.Priority = cutum::BlockUpdatePriority::Critical;
  near_event.BlockPos = glm::ivec3(0, 0, 0);
  near_event.ChunkCoord = glm::ivec3(0, 0, 0);
  near_event.LocalOrder = 99;
  Expect(queue.Enqueue(near_event), "near critical should evict and enqueue");
  Expect(queue.GetStats().Purged >= 1, "expected purge when at hard limit");

  const std::vector<cutum::BlockUpdateEvent> popped = queue.PopBudgeted();
  Expect(!popped.empty(), "expected popped events");
  Expect(popped.front().Priority == cutum::BlockUpdatePriority::Critical,
         "near critical should be processed first");

  const bool duplicate = Report("duplicate_at_capacity", DuplicateKeepsExistingEvents());
  const bool soft = Report("soft_refusal_at_capacity", SoftRefusalKeepsExistingEvents());
  const bool priority = Report("eviction_priority_and_age", EvictionKeepsHigherPriorityAtSameDistance());
  const bool disabled = Report("zero_capacity_retains_backlog", ReducedCapacityKeepsExistingEvents(0));
  const bool reduced = Report("reduced_capacity_retains_backlog", ReducedCapacityKeepsExistingEvents(1));
  Expect(duplicate && soft && priority && disabled && reduced, "pressure cases failed");

  std::cout << "block_update_queue_purge_test: OK" << std::endl;
  return 0;
}
