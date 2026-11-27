#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

// Counts successful node insertions and the largest live size since the last
// pass. An insertion still counts if its node is erased before that pass.
struct ColumnHistoryWindow
{
  std::size_t start{0};
  std::size_t peak{0};
  std::size_t admissions{0};

  void NoteAdmission(std::size_t live) noexcept
  {
    ++admissions;
    peak = std::max(peak, live);
  }

  void Reset(std::size_t live) noexcept { *this = {live, live, 0}; }
};

class UColumnRetirementOrder
{
public:
  UColumnRetirementOrder() = default;
  UColumnRetirementOrder(const UColumnRetirementOrder &) = delete;
  UColumnRetirementOrder &operator=(const UColumnRetirementOrder &) = delete;

  // Embed in a stable map node so an admission needs no second allocation.
  struct Link
  {
    Link() = default;
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

  private:
    friend class UColumnRetirementOrder;
    glm::ivec2 column{0};
    Link *previous{nullptr};
    Link *next{nullptr};
  };

  void Append(Link &entry, glm::ivec2 column, std::size_t live) noexcept
  {
    assert(!entry.next);
    entry.column = column;
    entry.previous = Last ? Last : &entry;
    entry.next = Last ? Last->next : &entry;
    entry.previous->next = &entry;
    entry.next->previous = &entry;
    Last = &entry;
    History.NoteAdmission(live);
  }

  const ColumnHistoryWindow &GetHistoryWindow() const noexcept { return History; }
  void ResetHistoryWindow(std::size_t live) noexcept { History.Reset(live); }

  void Forget(Link &entry) noexcept
  {
    assert(entry.next);
    if (entry.next == &entry)
    {
      Last = nullptr;
    }
    else
    {
      entry.previous->next = entry.next;
      entry.next->previous = entry.previous;
      if (Last == &entry)
        Last = entry.previous;
    }
    entry.previous = entry.next = nullptr;
  }

  // Count is clamped to the owning map size. Copy keys before callbacks can
  // erase entries. Later admissions join behind every waiting entry.
  void Collect(std::size_t count, std::vector<glm::ivec2> &keys)
  {
    keys.clear();
    keys.reserve(count);
    for (std::size_t n = 0; n < count; ++n)
    {
      assert(Last);
      Last = Last->next;
      keys.push_back(Last->column);
    }
  }

  // The owning map releases the links together on world retirement.
  void Clear() noexcept { Last = nullptr; }

private:
  Link *Last{nullptr};
  ColumnHistoryWindow History;
};

} // namespace cutum
