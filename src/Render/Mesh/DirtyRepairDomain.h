#pragma once
#include "Render/Mesh/ChunkDirtyStorageDomain.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include <climits>

namespace cutum
{
// Separate intervals: refresh may retire a ticket into stale debt, so read
// the stale inputs after the refresh drain, before active-ring discovery.
struct DirtyRepairDomain
{
  static auto Dependencies(const UChunkDirtySet &dirty, size_t pending) noexcept
  {
    // Admission budgets bound successful transfers, not attempted keys.
    return ChunkDirtyStorageDomain::Read(dirty,pending,0);
  }
  static auto Refresh(const UChunkDirtySet &dirty, size_t tickets, int request) noexcept
  {
    return ChunkDirtyStorageDomain::Read(dirty,
        std::min(tickets, MeshDeliveryBudget::Limited(request)),0);
  }
  static std::optional<ChunkDirtyStorageDomain> Stale(
      const UChunkDirtySet &dirty, size_t debt, size_t publications,
      bool focus, int request) noexcept
  {
    if (!focus || request <= 0) return ChunkDirtyStorageDomain::Read(dirty,0,0);
    if (debt > INT_MAX || publications > INT_MAX - debt) return std::nullopt;
    return ChunkDirtyStorageDomain::Read(dirty,debt+publications,0);
  }
};
}
