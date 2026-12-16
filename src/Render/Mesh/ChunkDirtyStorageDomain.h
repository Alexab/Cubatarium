#pragma once

#include "Render/Mesh/ChunkDirtySet.h"
#include <algorithm>
#include <optional>
#include <limits>

namespace cutum
{
// One interval of Dirty mutations on the same live set. Include unqueued
// priority/ray pins in the input domain. Copy, assignment, move or a change
// of admission profile starts a new interval from its own actual backing.
struct ChunkDirtyStorageDomain
{
  using Cell = ChunkDirtyStorageCell;
  static constexpr size_t Count = ChunkDirtyStorageSource::Count;
  static_assert(Count == 12);
  const UChunkDirtySet *owner{};
  size_t coordinates{}, retained{}, transient{};
  std::array<ChunkDirtyStorageCellSource, Count> cells{};

  static std::optional<ChunkDirtyStorageDomain> Read(const UChunkDirtySet &dirty,
      std::optional<size_t> additionalCoordinates, std::optional<size_t> reserveLimit) noexcept
  {
    const auto pre = dirty.GetStorageSourceSnapshot();
    if (pre.owner != &dirty) return std::nullopt;
    return FromSource(pre, additionalCoordinates, reserveLimit);
  }

private:
  friend struct DirtyStreamingReserve;
  friend class DirtySourceChain;
  static std::optional<ChunkDirtyStorageDomain> FromSource(const ChunkDirtyStorageSource &pre,
      std::optional<size_t> additionalCoordinates, std::optional<size_t> reserveLimit) noexcept
  {
    if (!additionalCoordinates || !reserveLimit || !pre.Complete()) return std::nullopt;
    ChunkDirtyStorageDomain result;
    result.owner = static_cast<const UChunkDirtySet *>(pre.owner);
    result.coordinates = *additionalCoordinates;
    // A pin can outlive its queued coordinate. Aliases between the two
    // pending sets can only lower this union. A stale concat is not demand.
    constexpr auto maxCount = static_cast<size_t>((std::numeric_limits<int>::max)());
    for (auto id : {Cell::FirstMeshQueue, Cell::RemeshQueue,
                    Cell::DeferredPriority, Cell::DeferredScreenRay})
    {
      const auto count = pre.cells[static_cast<size_t>(id)].elements;
      if (result.coordinates > maxCount || count > maxCount - result.coordinates)
        return std::nullopt;
      result.coordinates += count;
    }

    StlSourceStorage total;
    size_t overlap = 0;
    for (size_t i = 0; i < Count; ++i)
    {
      const auto id = static_cast<Cell>(i);
      const auto &old = pre.cells[i];
      auto &cell = result.cells[i];
      cell.elements = std::max(old.elements, result.coordinates);
      const bool vector = i <= static_cast<size_t>(Cell::UnifiedQueue);
      const bool reserved = vector || id == Cell::FirstMeshMembership ||
          id == Cell::RemeshMembership || id == Cell::DeferredPriority ||
          id == Cell::ScreenRayRemesh || id == Cell::DeferredScreenRay;
      const size_t reserve = reserved ? *reserveLimit : 0;
      if (reserve > maxCount) return std::nullopt;
      StlSourceStorage bytes;
      if (vector)
      {
        // MSVC single inserts grow by at most 1.5 times the required
        // cardinality. The lazy concat reserves its exact combined length.
        const auto growth = id == Cell::UnifiedQueue ? 0 : result.coordinates / 2;
        cell.capacity = std::max({old.capacity, reserve, result.coordinates + growth});
        bytes.Buffer(cell.capacity, sizeof(glm::ivec3));
        cell.buffer_requested = bytes.bytes.requested;
      }
      else
      {
        // MSVC hash buckets are powers of two. reserve can establish an
        // intermediate power (e.g. 256); the next insert may grow it 8x.
        size_t buckets = 8;
        while (buckets < std::max(reserve, result.coordinates)) buckets *= 2;
        for (size_t base = 8; base < 512 && base < result.coordinates; base *= 2)
          buckets = std::max(buckets, base * 8);
        cell.capacity = std::max(old.capacity, buckets);
        bytes.Buffer(cell.capacity, 2 * sizeof(void *));
        cell.buffer_requested = bytes.bytes.requested;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
        using Column = UChunkDirtySet::ColumnMap::value_type;
        using Age = UChunkDirtySet::AgeMap::value_type;
        const size_t node = id == Cell::ColumnCounts ? sizeof(std::_List_node<Column, void *>)
            : id == Cell::EnqueueFrames ? sizeof(std::_List_node<Age, void *>)
            : sizeof(std::_List_node<glm::ivec3, void *>);
        if (cell.elements >= SIZE_MAX / node) return std::nullopt;
        bytes.Add((cell.elements + 1) * node); // one sentinel per table
#else
        return std::nullopt;
#endif
      }
      cell.requested = bytes.bytes.requested;
      if (!bytes.bytes.supported || bytes.bytes.overflow || old.requested > cell.requested)
        return std::nullopt;
      total.Add(cell.requested);
      // The containers reallocate sequentially. Only one old contiguous
      // allocation can overlap its replacement at an insertion boundary.
      if (cell.capacity > old.capacity)
        overlap = std::max(overlap, cell.buffer_requested);
    }
    result.retained = total.bytes.requested;
    total.Add(overlap);
    if (!total.bytes.supported || total.bytes.overflow) return std::nullopt;
    result.transient = total.bytes.requested;
    return result;
  }
};
}
