#ifndef NAVIGATIONPATHBUDGET_H
#define NAVIGATIONPATHBUDGET_H

#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

/// Per-world A* expand budget shared across all creatures for one activity tick.
/// Owned by UCreatureActivityDirector so multiple worlds and tests stay isolated.
class UNavigationPathBudget
{
public:
  static constexpr int kDefaultExpandsPerTick = 256;
  /// Smallest useful search, granted however many creatures ask.
  static constexpr int kMinSearchExpands = 48;

  void BeginActivityTick();
  void Reset();
  void SetExpandsPerTick(int expands);
  int GetExpandsPerTick() const;
  int GetExpandsUsed() const;
  int GetExpandsRemaining() const;
  /// Consume one node expand; returns false when the tick budget is exhausted.
  bool TryConsumeExpand();
  bool HasRemainingBudget() const;

  /// Admits one path search of a creature this tick and returns how many nodes
  /// it may expand; 0 means "ask again next tick". The tick budget is divided
  /// by the number of creatures that asked last tick, so an unreachable goal
  /// cannot take all of it, and those turned away are served in the order they
  /// started waiting.
  /// Simulation thread only.
  int RequestSearch(std::uint64_t creatureId);

private:
  struct SearchQueue
  {
    std::unordered_set<std::uint64_t> Asked;
    /// Creatures turned away and still asking, with the number they were given
    /// the first time: the longest wait goes first.
    std::unordered_map<std::uint64_t, std::uint64_t> Waiting;
    std::uint64_t NextNumber{0};
    int AskedLastTick{0};
  };

  std::atomic<int> ExpandsPerTickLimit{kDefaultExpandsPerTick};
  std::atomic<int> ExpandsUsedCount{0};
  SearchQueue Searches;
};

} // namespace cutum

#endif
