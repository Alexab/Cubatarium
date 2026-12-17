#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include <glm/glm.hpp>
#include <list>
#include <unordered_map>

namespace cutum
{
// A key keeps its position until visited. New obligations join the tail even
// when inserting them changes the index's bucket layout.
template <typename Hash> class StickyRemeshColumns
{
public:
  using iterator = std::list<glm::ivec2>::const_iterator;

  StickyRemeshColumns() = default;
  StickyRemeshColumns(const StickyRemeshColumns &) = delete;
  StickyRemeshColumns &operator=(const StickyRemeshColumns &) = delete;

  bool empty() const { return Order.empty(); }
  std::size_t size() const { return Order.size(); }
  std::size_t count(glm::ivec2 key) const { return Entries.count(key); }
  iterator begin() const { return Order.begin(); }
  iterator end() const { return Order.end(); }

  bool Insert(glm::ivec2 key)
  {
    const auto [entry, inserted] = Entries.try_emplace(key, Order.end());
    if (!inserted)
      return false;
    try
    {
      entry->second = Order.insert(Order.end(), key);
    }
    catch (...)
    {
      Entries.erase(entry);
      throw;
    }
    return true;
  }

  std::size_t erase(glm::ivec2 key)
  {
    const auto entry = Entries.find(key);
    if (entry == Entries.end())
      return 0;
    Order.erase(entry->second);
    Entries.erase(entry);
    return 1;
  }

  iterator erase(iterator position)
  {
    Entries.erase(*position);
    return Order.erase(position);
  }

  void clear()
  {
    Entries.clear();
    Order.clear();
  }

  glm::ivec2 RotateFront()
  {
    const auto key = Order.front();
    Order.splice(Order.end(), Order, Order.begin());
    return key;
  }

  NameStorageEnvelope RequestedStorage() const noexcept
  {
    StlSourceStorage storage;
    storage.Hash(Entries);
    storage.List(Order);
    return storage.bytes;
  }

private:
  std::list<glm::ivec2> Order;
  std::unordered_map<glm::ivec2, std::list<glm::ivec2>::iterator, Hash> Entries;
};
} // namespace cutum
