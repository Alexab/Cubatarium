#ifndef NAVIGATIONPATHBUDGET_H
#define NAVIGATIONPATHBUDGET_H

#include <cstdint>

namespace cutum
{

/// Global A* expand budget shared across all creatures for one activity tick.
class UNavigationPathBudget
{
public:
  static constexpr int kDefaultExpandsPerTick = 256;

  static void BeginActivityTick();
  static void SetExpandsPerTick(int expands);
  static int GetExpandsPerTick();
  static int GetExpandsUsed();
  static int GetExpandsRemaining();
  /// Consume one node expand; returns false when the tick budget is exhausted.
  static bool TryConsumeExpand();
  static bool HasRemainingBudget();

  /// Smallest useful search, granted however many creatures ask.
  static constexpr int kMinSearchExpands = 48;

  /// Admits one path search of a creature this tick and returns how many nodes
  /// it may expand; 0 means "ask again next tick". The tick budget is divided
  /// by the number of creatures that asked last tick, so an unreachable goal
  /// cannot take all of it, and those turned away are served in the order they
  /// started waiting.
  /// Simulation thread only.
  static int RequestSearch(std::uint64_t creatureId);
};

} // namespace cutum

#endif
