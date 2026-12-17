#pragma once

#include "Core/Jobs/JobThreadBudget.h"
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace cutum
{
// One pool's worth of simultaneous model decodes, shared by synchronous
// preview, catalog and world callers. Wait before opening files or parsing.
// Only leaf decoders take a permit. Cache hits and publication need none.
class VisualDecodePermit
{
public:
  static constexpr size_t Limit = kMaxWorkersPerPool;
  struct Counts { size_t active, waiting; };

  VisualDecodePermit()
  {
    std::unique_lock lock(Mutex);
    const auto ticket = Next++;
    Available.wait(lock, [ticket] { return ticket == Serving && Active < Limit; });
    ++Serving;
    ++Active;
    if (Serving != Next && Active < Limit)
      Available.notify_all();
  }

  VisualDecodePermit(const VisualDecodePermit &) = delete;
  VisualDecodePermit &operator=(const VisualDecodePermit &) = delete;

  ~VisualDecodePermit()
  {
    const std::lock_guard lock(Mutex);
    --Active;
    if (Serving != Next)
      Available.notify_all();
  }

  static Counts Inspect()
  {
    const std::lock_guard lock(Mutex);
    return {Active, static_cast<size_t>(Next - Serving)};
  }

private:
  inline static std::mutex Mutex;
  inline static std::condition_variable Available;
  inline static std::uint64_t Next{}, Serving{};
  inline static size_t Active{};
};
} // namespace cutum
