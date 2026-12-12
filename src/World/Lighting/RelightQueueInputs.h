#pragma once
#include "World/Lighting/RelightInputTotals.h"
#include "World/Lighting/RelightRequestAdmission.h"

namespace cutum
{
// Kept under the same lock as its list. Whole-list splices transfer the
// cached sums in constant time, including unknown obligations.
class RelightQueueInputs
{
public:
  void Retain(const RelightRequestAdmission &job) noexcept
  {
    if (!Totals.Count())
    {
      World = job.World;
      Builder = job.Builder;
      Clock = job.Clock;
      Epoch = job.WorldEpoch;
      MinY = job.MinY;
      MaxY = job.MaxY;
    }
    else if (!Matches(job.World, job.Builder, job.Clock, job.WorldEpoch, job.MinY, job.MaxY))
      Mixed = true;
    Totals.Retain(job.Input);
  }

  void Release(const RelightRequestAdmission &job) noexcept
  {
    Totals.Release(job.Input);
    if (!Totals.Count()) *this = {};
  }

  void TransferFrom(RelightQueueInputs &other) noexcept
  {
    if (!other.Totals.Count()) return;
    if (!Totals.Count()) *this = other;
    else
    {
      Mixed |= other.Mixed || !Matches(other.World, other.Builder, other.Clock,
                                       other.Epoch, other.MinY, other.MaxY);
      Totals.Join(other.Totals);
    }
    other = {};
  }

  bool Current(const void *world, const void *builder,
               const std::weak_ptr<const uint64_t> &clock, uint64_t epoch,
               const WorldVerticalProfile &profile, size_t count) const noexcept
  {
    return Totals.Count()==count && Totals.Upper() && (!count ||
        (!Mixed && world && builder && !Clock.expired() &&
         Matches(world,builder,clock,epoch,profile.MinY,profile.MaxY)));
  }
  const RelightInputTotals &Inputs() const noexcept { return Totals; }

private:
  bool Matches(const void *world, const void *builder,
               const std::weak_ptr<const uint64_t> &clock, uint64_t epoch,
               int min_y, int max_y) const noexcept
  {
    return World==world && Builder==builder && Epoch==epoch &&
        MinY==min_y && MaxY==max_y && !Clock.owner_before(clock) && !clock.owner_before(Clock);
  }
  RelightInputTotals Totals;
  const void *World{}, *Builder{};
  std::weak_ptr<const uint64_t> Clock;
  uint64_t Epoch{};
  int MinY{}, MaxY{};
  bool Mixed{};
};

struct RelightOwnerInputs
{
  RelightInputTotals obligations, completed, workers;
  // Physical upper bound. During Compute both the snapshot and the
  // unpublished output can own a request and its read set.
  RelightInputTotals PhysicalUpper() const noexcept
  {
    auto total = obligations;
    total.Join(completed);
    total.Join(workers);
    total.Join(workers);
    return total;
  }
};
}
