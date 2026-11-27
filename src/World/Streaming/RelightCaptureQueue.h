#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <optional>

namespace cutum
{
enum class RelightQueueDecision { Capture, Wait, Retire };

// Running columns retain their queue obligations but cannot monopolize the
// capture lane. Each lane gets a bounded scan, including when priority is busy.
template <typename Key, typename Choose>
std::optional<Key> PopRelightColumn(std::deque<Key> &priority, std::deque<Key> &ordinary,
                                   Choose choose, bool &from_priority, std::size_t scan_cap = 64)
{
  const auto pop = [&](std::deque<Key> &queue) -> std::optional<Key>
  {
    const auto count = std::min(scan_cap, queue.size());
    for (std::size_t i = 0; i < count; ++i)
    {
      const Key key = queue.front();
      const auto decision = choose(key);
      if (decision == RelightQueueDecision::Wait)
        queue.push_back(key);
      queue.pop_front();
      if (decision == RelightQueueDecision::Capture)
        return key;
    }
    return std::nullopt;
  };
  from_priority = true;
  if (auto key = pop(priority))
    return key;
  from_priority = false;
  return pop(ordinary);
}

template <typename Key, typename Ready>
std::optional<Key> PopReadyRelightColumn(std::deque<Key> &priority, std::deque<Key> &ordinary,
                                        Ready ready, bool &from_priority, std::size_t scan_cap = 64)
{
  return PopRelightColumn(priority, ordinary, [&](const Key &key)
  { return ready(key) ? RelightQueueDecision::Capture : RelightQueueDecision::Wait; },
      from_priority, scan_cap);
}
} // namespace cutum
