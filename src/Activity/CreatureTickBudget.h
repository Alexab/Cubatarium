#ifndef CREATURE_TICK_BUDGET_H
#define CREATURE_TICK_BUDGET_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutum
{

/// Round-robin over creatures for AI ticks. The director
/// used to tick 1-2 behavior agents per stress tick, each running every
/// creature of its behavior: all melee mobs could go several ticks without a
/// brain update while every wanderer ran. Now each stress tick runs a slice
/// of creatures (in id order, continuing after the last one ticked), and a
/// creature that waited gets the time it missed (capped) so its timers keep
/// pace.
class UCreatureTickBudget
{
public:
  using Id = uint64_t;
  static constexpr size_t kMinPerTick = 16;
  static constexpr float kMaxCreatureDt = 0.5f;

  /// Slice size for `count` creatures: everyone at least every 4 stress
  /// ticks, never fewer than kMinPerTick.
  static size_t BudgetFor(size_t count)
  {
    return std::min(count, std::max(kMinPerTick, (count + 3) / 4));
  }

  /// `sortedIds` ascending. Accrues `dt` for every creature, then returns
  /// the next `budget` creatures after the last one ticked, each with its
  /// accrued time (capped).
  std::vector<std::pair<Id, float>> Select(const std::vector<Id> &sortedIds,
                                           float dt, size_t budget)
  {
    return Select(sortedIds, dt, budget, [](Id) { return 1; });
  }

  /// `strideOf(id)`: the creature is due on every n-th tick only; one that is
  /// not due takes no place in the slice.
  template <typename StrideOf>
  std::vector<std::pair<Id, float>> Select(const std::vector<Id> &sortedIds,
                                           float dt, size_t budget,
                                           StrideOf strideOf)
  {
    std::vector<std::pair<Id, float>> out;
    for (const Id id : sortedIds)
    {
      Owed &owed = Pending[id];
      owed.sec += dt;
      ++owed.ticks;
    }
    if (sortedIds.empty() || budget == 0)
    {
      return out;
    }
    size_t start = static_cast<size_t>(
        std::upper_bound(sortedIds.begin(), sortedIds.end(), LastTicked) -
        sortedIds.begin());
    out.reserve(std::min(budget, sortedIds.size()));
    for (size_t i = 0; i < sortedIds.size() && out.size() < budget; ++i)
    {
      const Id id = sortedIds[(start + i) % sortedIds.size()];
      Owed &owed = Pending[id];
      if (owed.ticks < strideOf(id))
      {
        continue;
      }
      out.emplace_back(id, std::min(owed.sec, kMaxCreatureDt));
      owed = Owed{};
      LastTicked = id;
    }
    return out;
  }

  /// The time limit stopped the slice after `done` creatures: the rest keep
  /// what they are owed and go first next time.
  void ReturnUnticked(const std::vector<std::pair<Id, float>> &slice,
                      size_t done)
  {
    if (done >= slice.size())
    {
      return;
    }
    for (size_t i = done; i < slice.size(); ++i)
    {
      Owed &owed = Pending[slice[i].first];
      owed.sec += slice[i].second;
      owed.ticks = kAlwaysDue;
    }
    // Resume right before the first one left out.
    LastTicked = slice[done].first - 1;
  }

  void Remove(Id id) { Pending.erase(id); }

private:
  struct Owed
  {
    float sec{0.f};
    int ticks{0};
  };
  static constexpr int kAlwaysDue = 1 << 20;

  Id LastTicked{0};
  std::unordered_map<Id, Owed> Pending;
};

} // namespace cutum

#endif
