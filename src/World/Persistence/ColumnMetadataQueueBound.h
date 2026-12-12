#pragma once
#include "World/Persistence/ColumnMetadataOwnerSource.h"
#include <limits>
#include <optional>

namespace cutum
{
// Borrowed ceilings of the shared FIFO and exact-visible reservation lane.
// Deferred columns and marker storage require separate phase/input proofs.
struct ColumnMetadataQueueBound
{
  ColumnMetadataOwnerSource metadata;
  size_t shared_fifo_limit{},visible_limit{};
  unsigned covered{};
  bool bound{};
  bool Known() const noexcept
  {
    return bound&&covered==3&&metadata.Known()&&shared_fifo_limit&&visible_limit&&
        shared_fifo_limit<SIZE_MAX-visible_limit&&metadata.lanes[4]<=shared_fifo_limit&&
        metadata.fifo_entries<=shared_fifo_limit&&metadata.lanes[5]<=visible_limit;
  }
  std::optional<size_t> QueuedColumnsUpper() const noexcept
  {return Known()?std::optional<size_t>{shared_fifo_limit+visible_limit}:std::nullopt;}
};
}
