#pragma once
#include "World/Chunks/ChunkManager.h"
#include <cstdint>
#include <stdexcept>
#include <unordered_map>

namespace cutum
{
// Synchronous cache maintenance only. Neither iterators nor references
// survive the call. Coordinates remain valid across rehash and staged copy.
struct MeshMaintenanceOrder
{
  struct Link
  {
    glm::ivec3 previous, next;
    uint64_t rank{};
  };
  using Table = std::unordered_map<glm::ivec3, Link, IVec3Hash>;

  static uint64_t Advance(uint64_t &sequence)
  {
    if (sequence == UINT64_MAX)
      throw std::overflow_error("mesh maintenance rank exhausted");
    return ++sequence;
  }

  template<class Map>
  static void Append(Map &nodes, glm::ivec3 &head, glm::ivec3 key, uint64_t rank)
  {
    auto &node = nodes.at(key);
    node.rank = rank;
    if (nodes.size() == 1)
      head = node.previous = node.next = key;
    else
    {
      auto &first = nodes.at(head);
      node.previous = first.previous;
      node.next = head;
      nodes.at(node.previous).next = key;
      first.previous = key;
    }
  }

  template<class Map>
  static void Unlink(Map &nodes, glm::ivec3 &head, glm::ivec3 key)
  {
    const auto &node = nodes.at(key);
    if (node.next != key)
    {
      nodes.at(node.previous).next = node.next;
      nodes.at(node.next).previous = node.previous;
      if (head == key)
        head = node.next;
    }
  }

  template<class Map>
  static void Visit(Map &nodes, glm::ivec3 &head, glm::ivec3 key, uint64_t rank)
  {
    if (key == head)
    {
      auto &node = nodes.at(key);
      head = node.next;
      node.rank = rank;
    }
    else
    {
      Unlink(nodes, head, key);
      Append(nodes, head, key, rank);
    }
  }
};

class PendingRemeshAfterApply
{
public:
  using Table = MeshMaintenanceOrder::Table;
  using iterator = Table::iterator;
  const Table &Storage() const { return nodes; }
  size_t size() const { return nodes.size(); }
  bool empty() const { return nodes.empty(); }
  size_t count(glm::ivec3 key) const { return nodes.count(key); }
  iterator begin() { return nodes.begin(); }
  iterator end() { return nodes.end(); }
  iterator find(glm::ivec3 key) { return nodes.find(key); }
  void clear() { nodes.clear(); }
  void Insert(glm::ivec3 key, uint64_t &sequence)
  {
    if (count(key)) return;
    const auto rank = MeshMaintenanceOrder::Advance(sequence);
    nodes.try_emplace(key, MeshMaintenanceOrder::Link{key, key, rank});
    MeshMaintenanceOrder::Append(nodes, head, key, rank);
  }
  iterator erase(iterator it)
  {
    MeshMaintenanceOrder::Unlink(nodes, head, it->first);
    return nodes.erase(it);
  }
  size_t erase(glm::ivec3 key)
  {
    auto it = nodes.find(key);
    if (it == nodes.end()) return 0;
    erase(it);
    return 1;
  }
  glm::ivec3 Head() const { return head; }
  uint64_t Rank() const { return nodes.at(head).rank; }
  void Visit(glm::ivec3 key, uint64_t rank)
  {
    MeshMaintenanceOrder::Visit(nodes, head, key, rank);
  }
private:
  Table nodes;
  glm::ivec3 head{0};
};
}
