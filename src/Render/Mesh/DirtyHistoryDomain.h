#pragma once
#include "Render/Mesh/ChunkDirtyStorageDomain.h"
#include <climits>

namespace cutum
{
// Ordered, finite history on one owner thread. Supply source bounds before
// the first mutation. No discount for duplicate keys across intervals.
// At most one staged copy may coexist with the original. A foreign owner
// or a new, unplanned producer requires a fresh projection.
struct DirtyHistoryDomain
{
  struct Interval
  {
    std::optional<size_t> additional, reserve;
  };
  ChunkDirtyStorageDomain storage;
  size_t additional{}, reserve{}, simultaneous{};

  template<size_t N>
  static std::optional<DirtyHistoryDomain> Read(const UChunkDirtySet &dirty,
      const std::array<Interval,N> &intervals) noexcept
  {
    static_assert(N > 0);
    DirtyHistoryDomain h;
    for (const auto &step : intervals)
    {
      if (!step.additional || !step.reserve || *step.additional > INT_MAX - h.additional)
        return std::nullopt;
      h.additional += *step.additional;
      h.reserve = std::max(h.reserve,*step.reserve);
    }
    auto limit = ChunkDirtyStorageDomain::Read(dirty,h.additional,h.reserve);
    if (!limit) return std::nullopt;
    h.storage = *limit;
    // A copy may shrink a vector even when the initial capacity dominated
    // the whole history. Its later growth can overlap a second buffer.
    size_t buffer = 0;
    for (const auto &cell : h.storage.cells)
      buffer = std::max(buffer,cell.buffer_requested);
    if (h.storage.retained > (SIZE_MAX - buffer) / 2) return std::nullopt;
    h.storage.transient = h.storage.retained + buffer;
    h.simultaneous = h.storage.retained + h.storage.transient;
    return h;
  }
};
}
