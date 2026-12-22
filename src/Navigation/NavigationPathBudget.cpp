#include "Navigation/NavigationPathBudget.h"
#include <algorithm>
#include <atomic>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{
namespace
{

std::atomic<int> &ExpandsPerTick()
{
  static std::atomic<int> limit{UNavigationPathBudget::kDefaultExpandsPerTick};
  return limit;
}

std::atomic<int> &ExpandsUsed()
{
  static std::atomic<int> used{0};
  return used;
}

struct SearchQueue
{
  std::unordered_set<std::uint64_t> asked;
  /// Creatures turned away and still asking, with the number they were given
  /// the first time: the longest wait goes first.
  std::unordered_map<std::uint64_t, std::uint64_t> waiting;
  std::uint64_t nextNumber{0};
  int askedLastTick{0};
};

SearchQueue &Searches()
{
  static SearchQueue queue;
  return queue;
}

} // namespace

void UNavigationPathBudget::BeginActivityTick()
{
  ExpandsUsed().store(0, std::memory_order_relaxed);
  SearchQueue &queue = Searches();
  queue.askedLastTick = static_cast<int>(queue.asked.size());
  for (auto it = queue.waiting.begin(); it != queue.waiting.end();)
  {
    // One that stopped asking (dead, out of range) must not hold a place.
    it = queue.asked.count(it->first) == 0 ? queue.waiting.erase(it)
                                           : std::next(it);
  }
  queue.asked.clear();
}

int UNavigationPathBudget::RequestSearch(std::uint64_t creatureId)
{
  SearchQueue &queue = Searches();
  queue.asked.insert(creatureId);
  const int share =
      std::max(kMinSearchExpands,
               GetExpandsPerTick() / std::max(1, queue.askedLastTick));
  const auto own = queue.waiting.find(creatureId);
  int ahead = 0;
  for (const auto &[id, number] : queue.waiting)
  {
    if (own == queue.waiting.end() || number < own->second)
    {
      ++ahead;
    }
  }
  const int available = GetExpandsRemaining() - ahead * share;
  // A search of a few nodes finds nothing and costs a back-off: wait instead.
  if (available < std::min(share, kMinSearchExpands))
  {
    if (own == queue.waiting.end())
    {
      queue.waiting.emplace(creatureId, queue.nextNumber++);
    }
    return 0;
  }
  if (own != queue.waiting.end())
  {
    queue.waiting.erase(own);
  }
  return std::min(share, available);
}

void UNavigationPathBudget::SetExpandsPerTick(int expands)
{
  ExpandsPerTick().store(std::max(1, expands), std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsPerTick()
{
  return ExpandsPerTick().load(std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsUsed()
{
  return ExpandsUsed().load(std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsRemaining()
{
  return std::max(0, GetExpandsPerTick() - GetExpandsUsed());
}

bool UNavigationPathBudget::HasRemainingBudget()
{
  return GetExpandsRemaining() > 0;
}

bool UNavigationPathBudget::TryConsumeExpand()
{
  const int limit = GetExpandsPerTick();
  int used = ExpandsUsed().load(std::memory_order_relaxed);
  while (used < limit)
  {
    if (ExpandsUsed().compare_exchange_weak(used, used + 1,
                                            std::memory_order_relaxed))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
