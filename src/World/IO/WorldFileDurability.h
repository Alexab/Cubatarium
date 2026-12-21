#pragma once

#include <atomic>
#include <cstdint>

namespace cutum
{
// How a replace-in-place file write reaches the disk (see AtomicWorldFile.h).
enum class WorldFileDurability : uint8_t
{
  // Replace without write-through. Only for rebuildable caches.
  CacheOnly,
  // Write-through replace; file data may still sit in the OS cache. This is
  // the historical behaviour of every world writer.
  Ordered,
  // Flush the file data (FlushFileBuffers/fsync) before the write-through
  // replace, so the replacement never publishes unwritten data.
  Flushed,
};

enum class WorldFileWriteStage : uint8_t
{
  None,
  Directory,
  Open,
  Write,
  Flush,
  Replace,
};

namespace atomic_world_file_detail
{
inline std::atomic<int> &DurableTerrainWriteRequests() noexcept
{
  static std::atomic<int> requests{0};
  return requests;
}
} // namespace atomic_world_file_detail

/// Explicit saves and exit saves request flushed terrain (chunk/light) files
/// for their duration. Metadata writers always request Flushed themselves.
class ScopedDurableTerrainWrites
{
public:
  ScopedDurableTerrainWrites() noexcept
  {
    atomic_world_file_detail::DurableTerrainWriteRequests().fetch_add(1, std::memory_order_acq_rel);
  }
  ~ScopedDurableTerrainWrites()
  {
    atomic_world_file_detail::DurableTerrainWriteRequests().fetch_sub(1, std::memory_order_acq_rel);
  }
  ScopedDurableTerrainWrites(const ScopedDurableTerrainWrites &) = delete;
  ScopedDurableTerrainWrites &operator=(const ScopedDurableTerrainWrites &) = delete;
};

/// Durability for terrain slices and per-column light receipts: flushed only
/// while an explicit or exit save is running, so autosave and streaming
/// unloads keep their previous cost.
inline WorldFileDurability TerrainFileDurability() noexcept
{
  return atomic_world_file_detail::DurableTerrainWriteRequests().load(std::memory_order_acquire) > 0
             ? WorldFileDurability::Flushed
             : WorldFileDurability::Ordered;
}
} // namespace cutum
