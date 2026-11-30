#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

// Embedded in actual resident mapped records; it owns no extra allocation.
struct MeshReconcileNodeLinks
{
  glm::ivec3 previous{0};
  glm::ivec3 next{0};
  uint64_t seen_epoch{0};
};

// Main-thread borrowed access only. All actual resident admissions/erasures
// must Link/Unlink. No hash iterator survives a callback or container mutation.
// Each pass admits the membership present at its O(1) start; arrivals wait for
// the next pass. Completing an old tail never starts a new pass in that call.
class MeshReconcileResidentOrder
{
public:
  struct VisitStats
  {
    size_t examined{0};
    size_t visited{0};
    bool pass_complete{false};
    bool invalid_cursor{false};
  };

  void Clear() noexcept
  {
    Epoch_ = 0;
    Remaining_ = 0;
    Next_ = glm::ivec3(0);
    Valid_ = false;
  }

  template <class Map>
  bool LinkAfterSuccessfulAdmission(Map &map, glm::ivec3 coord)
  {
    const auto current = map.find(coord);
    if (current == map.end()) return false;
    if (map.size() == 1)
    {
      // Also repairs scalar state in an empty, implicitly moved-from owner.
      Clear();
      current->second.ReconcileLinks = {coord, coord, Epoch_};
      Next_ = coord;
      Valid_ = true;
      return true;
    }
    if (!Valid_) return false;
    const auto next = map.find(Next_);
    if (next == map.end()) return false;
    const auto previous = map.find(next->second.ReconcileLinks.previous);
    if (previous == map.end()) return false;
    current->second.ReconcileLinks = {previous->first, next->first, Epoch_};
    previous->second.ReconcileLinks.next = coord;
    next->second.ReconcileLinks.previous = coord;
    return true;
  }

  template <class Map>
  bool UnlinkBeforeErase(Map &map, glm::ivec3 coord)
  {
    const auto current = map.find(coord);
    if (current == map.end()) return false;
    if (map.size() == 1)
    {
      Clear();
      return true;
    }
    if (!Valid_) return false;
    const auto links = current->second.ReconcileLinks;
    const auto previous = map.find(links.previous);
    const auto next = map.find(links.next);
    if (previous == map.end() || next == map.end()) return false;
    if (Remaining_ && links.seen_epoch != Epoch_)
      --Remaining_;
    previous->second.ReconcileLinks.next = links.next;
    next->second.ReconcileLinks.previous = links.previous;
    if (Next_ == coord) Next_ = links.next;
    return true;
  }

  template <class Map, class Visitor>
  VisitStats Visit(Map &map, size_t budget, Visitor &&visit)
  {
    VisitStats stats;
    if (map.empty())
    {
      Clear();
      stats.pass_complete = true;
      return stats;
    }
    if (!budget) return stats;
    if (!Valid_)
    {
      stats.invalid_cursor = true;
      return stats;
    }
    if (!Remaining_)
    {
      // Never wrap into old per-node tags, nor rebase them with a full scan.
      if (Epoch_ == std::numeric_limits<uint64_t>::max())
        throw std::overflow_error("Mesh reconciliation epoch exhausted");
      ++Epoch_;
      Remaining_ = map.size();
    }
    while (stats.examined < budget && Remaining_)
    {
      const auto current = map.find(Next_);
      if (current == map.end())
      {
        stats.invalid_cursor = true;
        break;
      }
      auto &links = current->second.ReconcileLinks;
      ++stats.examined;
      // Pending old members are contiguous before the visited/new suffix.
      // A broken mutation seam must fail closed, never scan for a replacement.
      if (links.seen_epoch == Epoch_)
      {
        stats.invalid_cursor = true;
        break;
      }
      const auto coord = current->first;
      Next_ = links.next;
      links.seen_epoch = Epoch_;
      --Remaining_;
      ++stats.visited;
      visit(coord, current->second);
      // Callback may erase current/next, admit another node, or clear owners.
      // Their Link/Unlink/Clear updates state; no iterator/ref is reused here.
    }
    stats.pass_complete = Remaining_ == 0;
    return stats;
  }

private:
  friend struct MeshReconcileResidentOrderTestAccess;
  uint64_t Epoch_{0};
  size_t Remaining_{0};
  glm::ivec3 Next_{0};
  bool Valid_{false};
};

// Historical reference and explicit original-boundary-copy negative control.
// Production maintenance uses MeshReconcileResidentOrder, never this O(N) copy.
/// Keep a stable key snapshot for each bounded pass. Refresh after a complete
/// pass even if streaming replaced entries without changing the map's size.
/// Live growth/shrink also waits for the tail; retired keys are skipped by the
/// consumer. An empty cache retires the snapshot immediately.
template <typename MeshMap>
bool RefreshMeshReconcileSnapshot(const MeshMap &meshes,
                                  std::vector<glm::ivec3> &keys, size_t &cursor)
{
  if (!meshes.empty() && cursor < keys.size())
    return false;
  keys.clear();
  keys.reserve(meshes.size());
  for (const auto &entry : meshes)
    keys.push_back(entry.first);
  cursor = 0;
  return true;
}

} // namespace cutum
