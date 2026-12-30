#pragma once

#include "World/Math/GridMath.h"

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

/// Reusable-buffer tracker for SoftDefer empty placeholders (O18: avoids
/// per-frame std::vector allocations during emerge aging/pruning/rotation).
class USoftDeferEmptyTracker
{
public:
  struct TickSummary
  {
    int ActiveCount{0};
    int MaxAgeFrames{0};
    int NewlyOwnedCount{0};
    int PrunedCount{0};
  };

  void Reset();

  /// Advance one frame: age observed empties, prune healed entries, and
  /// admit up to max_owned sticky owners using a rotating scan cursor.
  TickSummary UpdateObserved(const std::vector<glm::ivec3> &observed_empties,
                             int max_owned);

  bool IsOwned(glm::ivec3 coord) const;
  int GetAgeFrames(glm::ivec3 coord) const;
  size_t OwnedCount() const noexcept { return Owned_.size(); }
  size_t ActiveCount() const noexcept { return AgeFrames_.size(); }
  int GetScanOffset() const noexcept { return ScanOffset_; }

  /// Reusable scratch vectors owned by this tracker (O18).
  std::vector<glm::ivec3> &AcquireScratchA() noexcept
  {
    ScratchA_.clear();
    return ScratchA_;
  }
  std::vector<glm::ivec3> &AcquireScratchB() noexcept
  {
    ScratchB_.clear();
    return ScratchB_;
  }
  size_t ScratchACapacity() const noexcept { return ScratchA_.capacity(); }
  size_t ScratchBCapacity() const noexcept { return ScratchB_.capacity(); }

private:
  std::unordered_map<glm::ivec3, int, IVec3Hash> AgeFrames_;
  std::unordered_set<glm::ivec3, IVec3Hash> Owned_;
  std::unordered_set<glm::ivec3, IVec3Hash> PrevSeen_;
  std::vector<glm::ivec3> ScratchA_;
  std::vector<glm::ivec3> ScratchB_;
  int ScanOffset_{0};
};

} // namespace cutum
