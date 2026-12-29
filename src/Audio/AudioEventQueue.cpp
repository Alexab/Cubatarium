#include "Audio/AudioEventQueue.h"

#include <algorithm>
#include <chrono>

namespace cutum
{

UAudioEventQueue::UAudioEventQueue(std::size_t capacity) : Ring(capacity) {}

void UAudioEventQueue::Post(const UAudioEvent &event)
{
  {
    std::lock_guard<std::mutex> lock(Mutex);
    const std::size_t cap = Ring.size();
    if (cap == 0)
    {
      return;
    }
    if (Count >= cap)
    {
      Ring[Head] = event;
      Head = (Head + 1) % cap;
      DiscardedCount.fetch_add(1, std::memory_order_relaxed);
    }
    else
    {
      const std::size_t tail = (Head + Count) % cap;
      Ring[tail] = event;
      ++Count;
    }
  }
  WakeCv.notify_one();
}

bool UAudioEventQueue::DrainWait(std::vector<UAudioEvent> &out,
                                 std::uint32_t timeoutMs)
{
  out.clear();
  std::unique_lock<std::mutex> lock(Mutex);
  if (Count == 0)
  {
    // Spurious wakeups and racing posts are fine: worst case we loop once
    // more with an empty ring and fall back to the timeout.
    WakeCv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this]() { return Count > 0; });
    if (Count == 0)
    {
      return false;
    }
  }
  const std::size_t cap = Ring.size();
  const std::size_t firstSpan = std::min(Count, cap - Head);
  const std::size_t secondSpan = Count - firstSpan;
  out.reserve(std::max(out.capacity(), Count));
  for (std::size_t i = 0; i < firstSpan; ++i)
  {
    out.push_back(Ring[Head + i]);
  }
  for (std::size_t i = 0; i < secondSpan; ++i)
  {
    out.push_back(Ring[i]);
  }
  Head = 0;
  Count = 0;
  return true;
}

} // namespace cutum
