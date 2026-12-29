#include "Navigation/NavigationPathBudget.h"
#include <algorithm>
#include <iterator>

namespace cutum
{

void UNavigationPathBudget::BeginActivityTick()
{
  ExpandsUsedCount.store(0, std::memory_order_relaxed);
  Searches.AskedLastTick = static_cast<int>(Searches.Asked.size());
  for (auto it = Searches.Waiting.begin(); it != Searches.Waiting.end();)
  {
    // One that stopped asking (dead, out of range) must not hold a place.
    it = Searches.Asked.count(it->first) == 0 ? Searches.Waiting.erase(it)
                                              : std::next(it);
  }
  Searches.Asked.clear();
}

void UNavigationPathBudget::Reset()
{
  ExpandsUsedCount.store(0, std::memory_order_relaxed);
  Searches.Asked.clear();
  Searches.Waiting.clear();
  Searches.NextNumber = 0;
  Searches.AskedLastTick = 0;
}

int UNavigationPathBudget::RequestSearch(std::uint64_t creatureId)
{
  Searches.Asked.insert(creatureId);
  const int share =
      std::max(kMinSearchExpands,
               GetExpandsPerTick() / std::max(1, Searches.AskedLastTick));
  const auto own = Searches.Waiting.find(creatureId);
  int ahead = 0;
  for (const auto &[id, number] : Searches.Waiting)
  {
    if (own == Searches.Waiting.end() || number < own->second)
    {
      ++ahead;
    }
  }
  const int available = GetExpandsRemaining() - ahead * share;
  // A search of a few nodes finds nothing and costs a back-off: wait instead.
  if (available < std::min(share, kMinSearchExpands))
  {
    if (own == Searches.Waiting.end())
    {
      Searches.Waiting.emplace(creatureId, Searches.NextNumber++);
    }
    return 0;
  }
  if (own != Searches.Waiting.end())
  {
    Searches.Waiting.erase(own);
  }
  return std::min(share, available);
}

void UNavigationPathBudget::SetExpandsPerTick(int expands)
{
  ExpandsPerTickLimit.store(std::max(1, expands), std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsPerTick() const
{
  return ExpandsPerTickLimit.load(std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsUsed() const
{
  return ExpandsUsedCount.load(std::memory_order_relaxed);
}

int UNavigationPathBudget::GetExpandsRemaining() const
{
  return std::max(0, GetExpandsPerTick() - GetExpandsUsed());
}

bool UNavigationPathBudget::HasRemainingBudget() const
{
  return GetExpandsRemaining() > 0;
}

bool UNavigationPathBudget::TryConsumeExpand()
{
  const int limit = GetExpandsPerTick();
  int used = ExpandsUsedCount.load(std::memory_order_relaxed);
  while (used < limit)
  {
    if (ExpandsUsedCount.compare_exchange_weak(used, used + 1,
                                               std::memory_order_relaxed))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
