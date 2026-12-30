#include "World/Streaming/SoftDeferEmptyTracker.h"

#include <algorithm>

namespace cutum
{

void USoftDeferEmptyTracker::Reset()
{
  AgeFrames_.clear();
  Owned_.clear();
  PrevSeen_.clear();
  ScratchA_.clear();
  ScratchB_.clear();
  ScanOffset_ = 0;
}

USoftDeferEmptyTracker::TickSummary USoftDeferEmptyTracker::UpdateObserved(
    const std::vector<glm::ivec3> &observed_empties, int max_owned)
{
  TickSummary summary{};
  PrevSeen_.clear();
  for (const glm::ivec3 &coord : observed_empties)
  {
    PrevSeen_.insert(coord);
  }

  ScratchA_.clear();
  for (auto &[coord, age] : AgeFrames_)
  {
    if (PrevSeen_.count(coord) == 0)
    {
      ScratchA_.push_back(coord);
    }
    else
    {
      ++age;
      summary.MaxAgeFrames = std::max(summary.MaxAgeFrames, age);
    }
  }
  for (const glm::ivec3 &healed : ScratchA_)
  {
    AgeFrames_.erase(healed);
    Owned_.erase(healed);
    ++summary.PrunedCount;
  }

  for (const glm::ivec3 &coord : observed_empties)
  {
    auto [it, inserted] = AgeFrames_.emplace(coord, 1);
    if (inserted)
    {
      summary.MaxAgeFrames = std::max(summary.MaxAgeFrames, 1);
    }
  }
  summary.ActiveCount = static_cast<int>(AgeFrames_.size());

  if (max_owned > 0 && !observed_empties.empty())
  {
    const size_t n = observed_empties.size();
    const size_t start =
        n > 0 ? static_cast<size_t>(std::max(0, ScanOffset_)) % n : 0;
    for (size_t i = 0; i < n && static_cast<int>(Owned_.size()) < max_owned;
         ++i)
    {
      const glm::ivec3 &cand = observed_empties[(start + i) % n];
      if (Owned_.insert(cand).second)
      {
        ++summary.NewlyOwnedCount;
      }
    }
    ScanOffset_ = static_cast<int>((start + 1) % n);
  }

  return summary;
}

bool USoftDeferEmptyTracker::IsOwned(glm::ivec3 coord) const
{
  return Owned_.count(coord) != 0;
}

int USoftDeferEmptyTracker::GetAgeFrames(glm::ivec3 coord) const
{
  const auto it = AgeFrames_.find(coord);
  return it != AgeFrames_.end() ? it->second : 0;
}

} // namespace cutum
