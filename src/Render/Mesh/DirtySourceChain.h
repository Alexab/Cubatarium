#pragma once
#include "Render/Mesh/DirtyHistoryDomain.h"

namespace cutum
{
// Same owner, serialized transfers. Each local projection includes the
// live lanes and both unqueued pins BEFORE that transfer. Retained capacity
// is monotone in the largest declared cardinality and reserve, even if an
// intervening clear or copy discarded storage. Reproject from the original
// backing, never from a measured peak or a sum of lifetime arrivals.
class DirtySourceChain
{
  using Limit=ChunkDirtyStorageDomain;
  using Source=ChunkDirtyStorageSource;
  Source last;
  Limit local{};
  size_t initial{};
  bool valid{}, active{};

  bool Reject() noexcept { valid=false; return false; }
  static bool Within(const Source &a,const Limit &b) noexcept
  {
    if (!a.Complete() || a.owner!=b.owner || a.heap.requested>b.retained) return false;
    for (size_t i=0;i<a.Count;++i)
    {
      const auto &x=a.cells[i], &y=b.cells[i];
      if (x.elements>y.elements || x.capacity>y.capacity ||
          x.buffer_requested>y.buffer_requested || x.requested>y.requested) return false;
    }
    return true;
  }

public:
  const Source origin;
  Limit limit{};
  size_t reserve{}, simultaneous{}, intervals{};

  explicit DirtySourceChain(const UChunkDirtySet &dirty) noexcept
      :last(dirty.GetStorageSourceSnapshot()),origin(last)
  {
    auto entry=Limit::FromSource(origin,0,0);
    if (!entry || entry->owner!=&dirty) return;
    initial=entry->coordinates;
    limit=*entry;
    valid=true;
  }

  bool Begin(const UChunkDirtySet &dirty,const std::optional<Limit> &next,
             std::optional<size_t> request) noexcept
  {
    if (!valid || active || !next || !request || next->owner!=origin.owner ||
        origin.owner!=&dirty || intervals==SIZE_MAX) return Reject();
    const auto now=dirty.GetStorageSourceSnapshot();
    if (!Within(now,*next) || now.unified_current!=last.unified_current) return Reject();
    for (size_t i=0;i<now.Count;++i)
      if (now.cells[i].elements!=last.cells[i].elements ||
          now.cells[i].capacity!=last.cells[i].capacity) return Reject();
    auto pre=Limit::FromSource(now,0,0);
    if (!pre || pre->coordinates>next->coordinates) return Reject();
    auto exact=Limit::FromSource(now,next->coordinates-pre->coordinates,*request);
    if (!exact || exact->retained!=next->retained) return Reject();
    local=*exact;
    reserve=std::max(reserve,*request);
    const auto high=std::max(limit.coordinates,next->coordinates);
    auto joined=Limit::FromSource(origin,high-initial,reserve);
    if (!joined) return Reject();
    size_t buffer=0;
    for (size_t i=0;i<now.Count;++i)
    {
      const auto &x=next->cells[i], &y=joined->cells[i];
      if (x.elements>y.elements || x.capacity>y.capacity ||
          x.buffer_requested>y.buffer_requested || x.requested>y.requested) return Reject();
      buffer=std::max(buffer,y.buffer_requested);
    }
    // A staged copy can shrink and regrow inside the original capacity.
    if (joined->retained>(SIZE_MAX-buffer)/2) return Reject();
    limit=*joined;
    limit.transient=limit.retained+buffer;
    simultaneous=limit.retained+limit.transient;
    active=true;
    return true;
  }

  bool End(const UChunkDirtySet &dirty) noexcept
  {
    if (!valid || !active) return Reject();
    last=dirty.GetStorageSourceSnapshot();
    if (!Within(last,local) || !Within(last,limit)) return Reject();
    active=false;
    ++intervals;
    return true;
  }
  bool Complete() const noexcept { return valid && intervals && !active; }
};
}
