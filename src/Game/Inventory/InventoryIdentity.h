#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
namespace cutum
{
inline uint64_t InventoryInstanceIdentity(uint64_t existing,
                                          uint64_t minimum = 1)
{
  static std::atomic<uint64_t> serial{
      uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count())
      << 16};
  if (existing >= UINT64_MAX - 1 || minimum >= UINT64_MAX - 1)
    throw std::overflow_error("Inventory identifier exhausted");
  auto seen = serial.load(std::memory_order_relaxed);
  for (;;)
  {
    const auto candidate = std::max(seen, minimum);
    const auto id = existing ? existing : candidate;
    if (id >= UINT64_MAX - 1)
      throw std::overflow_error("Inventory identifier exhausted");
    const auto next = std::max(candidate, id + 1);
    if (serial.compare_exchange_weak(seen, next, std::memory_order_relaxed))
      return id;
  }
}
} // namespace cutum
