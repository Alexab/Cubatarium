#pragma once

#include "Audio/AudioEvent.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace cutum
{

/// Bounded MPMC ring buffer for audio events with condvar wake.
///
/// Storage is allocated once in the constructor. Producers (game thread) call
/// Post() without allocating or waiting; when the ring is full the oldest event
/// is evicted in place. The consumer (audio director thread) calls DrainWait()
/// which wakes immediately on a post or after @p timeoutMs for housekeeping.
class UAudioEventQueue
{
public:
  explicit UAudioEventQueue(std::size_t capacity = 256);

  /// Non-blocking post; wakes the consumer. Never allocates.
  void Post(const UAudioEvent &event);

  /// Drains all pending events. Returns false on timeout with none pending.
  bool DrainWait(std::vector<UAudioEvent> &out, std::uint32_t timeoutMs);

  /// Total events evicted by overflow since construction (telemetry).
  std::uint64_t DiscardedOverflow() const
  {
    return DiscardedCount.load(std::memory_order_relaxed);
  }

  std::size_t Capacity() const { return Ring.size(); }

private:
  std::vector<UAudioEvent> Ring;
  std::size_t Head{0};
  std::size_t Count{0};
  mutable std::mutex Mutex;
  std::condition_variable WakeCv;
  std::atomic<std::uint64_t> DiscardedCount{0};
};

} // namespace cutum
