#ifndef CHUNKDIRTYSET_H
#define CHUNKDIRTYSET_H

#include "World/Chunks/ChunkManager.h"
#include "Render/Mesh/ChunkDirtyStorageSource.h"
#include "Render/Mesh/MeshMaintenanceOrder.h"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

/// Deduped dual queue of chunk coords pending mesh rebuild.
/// FirstMeshQ ← MarkDirtyPriority; RemeshQ ← MarkDirty (Cruise wall P1).
/// Unified Queue is rebuilt lazily for legacy begin()/end() iteration.
class UChunkDirtySet
{
public:
  void MarkDirty(glm::ivec3 coord, bool demote_first_mesh = false);
  void MarkDirtyPriority(glm::ivec3 coord);
  /// Keep a visible repair ahead of generic remesh work, including when its
  /// current build owns the chunk and the follow-up Dirty ticket is deferred.
  bool PrioritizeRemesh(glm::ivec3 coord);
  /// Keep a screen-ray-confirmed geometry hole at the head of visible repair
  /// work, including across queue sorting and deferred RAA ownership.
  bool PrioritizeScreenRayRemesh(glm::ivec3 coord);
  /// An urgency hint owned only by an existing FirstMesh queue entry.
  bool PrioritizeScreenRayFirstMesh(glm::ivec3 coord);
  bool IsScreenRayFirstMesh(glm::ivec3 coord) const
  {
    return ScreenRayFirstMeshSet.count(coord) > 0;
  }
  /// Drop a deferred ray pin after its visual demand and debt are satisfied.
  void ClearDeferredScreenRayRemesh(glm::ivec3 coord);
  // One synchronous visit. Callers bound a pass by its initial population.
  bool NextMaintenanceCoord(glm::ivec3 &coord);
  // Transient selection only. Consume on the owner thread before mutation.
  // This is a visit budget, independent of the number of draws dispatched.
  static constexpr size_t OrderingVisits = 256;
  using OrderingWindow = std::array<glm::ivec3, OrderingVisits>;
  size_t ReadOrderingWindow(OrderingWindow &keys);

  struct Ranking
  {
    bool focused{}, lower{}, vertical{}, relit{};
    glm::ivec3 focus{0};
    glm::ivec2 column{0};
    glm::vec2 forward{0};
    float bias{};
    int preferred{}, radius{}, nearRadius{}, approachRadius{}, relitRadius{};
  };
  static constexpr size_t RankingFront = 64;
  static constexpr size_t RankingLimit = OrderingVisits + 4 * RankingFront;
  size_t RankLargeQueue(const Ranking &policy,
                        const std::function<bool(glm::ivec3)> &missing);
  void AdvanceScheduleFrame() { ++ScheduleFrame; }
  void Erase(glm::ivec3 coord);
  void Clear();
  bool IsFirstMesh(glm::ivec3 coord) const
  {
    return FirstMeshSet.find(coord) != FirstMeshSet.end();
  }
  bool IsPriorityRemesh(glm::ivec3 coord) const
  {
    return PriorityRemeshSet.find(coord) != PriorityRemeshSet.end();
  }
  bool IsScreenRayRemesh(glm::ivec3 coord) const
  {
    return ScreenRayRemeshSet.find(coord) != ScreenRayRemeshSet.end() ||
           DeferredScreenRayRemeshSet.find(coord) !=
               DeferredScreenRayRemeshSet.end();
  }
  uint64_t GetScheduleFrame() const { return ScheduleFrame; }

  size_t GetCount() const { return FirstMeshQ.size() + RemeshQ.size(); }
  size_t GetFirstMeshCount() const { return FirstMeshQ.size(); }
  size_t GetRemeshCount() const { return RemeshQ.size(); }
  // Quiescent owning-thread view. Snapshotting never calls EnsureUnified.
  // Inline UChunkDirtySet storage belongs to its containing owner separately.
  ChunkDirtyStorageSource GetStorageSourceSnapshot() const noexcept
  {
    ChunkDirtyStorageSource out;out.owner=this;out.unified_current=!UnifiedDirty;
    out.Vector(ChunkDirtyStorageCell::FirstMeshQueue,FirstMeshQ);
    out.Vector(ChunkDirtyStorageCell::RemeshQueue,RemeshQ);
    out.Vector(ChunkDirtyStorageCell::UnifiedQueue,Queue);
    out.Hash(ChunkDirtyStorageCell::FirstMeshMembership,FirstMeshSet);
    out.Hash(ChunkDirtyStorageCell::ScreenRayFirstMesh,ScreenRayFirstMeshSet);
    out.Hash(ChunkDirtyStorageCell::RemeshMembership,RemeshSet);
    out.Hash(ChunkDirtyStorageCell::PriorityRemesh,PriorityRemeshSet);
    out.Hash(ChunkDirtyStorageCell::ScreenRayRemesh,ScreenRayRemeshSet);
    out.Hash(ChunkDirtyStorageCell::DeferredPriority,DeferredPriorityRemeshSet);
    out.Hash(ChunkDirtyStorageCell::DeferredScreenRay,DeferredScreenRayRemeshSet);
    out.Hash(ChunkDirtyStorageCell::ColumnCounts,ColumnCounts);
    out.Hash(ChunkDirtyStorageCell::EnqueueFrames,EnqueueFrameByCoord); // Actual Dirty age-map source row.
    return out;
  }
  bool empty() const { return FirstMeshQ.empty() && RemeshQ.empty(); }
  bool Contains(glm::ivec3 coord) const
  {
    return FirstMeshSet.count(coord) > 0 || RemeshSet.count(coord) > 0;
  }

  // Borrowed on the cache thread. Like a vector iterator, invalidated by
  // mutation. RemoveAt returns the successor in the pre-removal order.
  class PendingIterator
  {
    friend class UChunkDirtySet;
    const UChunkDirtySet *owner{};
    glm::ivec3 key{0};
    bool first{}, includeRemesh{};
    PendingIterator(const UChunkDirtySet *set, glm::ivec3 coord, bool fm, bool both)
      : owner(set), key(coord), first(fm), includeRemesh(both) {}
  public:
    using iterator_category = std::input_iterator_tag;
    using value_type = glm::ivec3;
    using difference_type = std::ptrdiff_t;
    using reference = value_type;
    using pointer = const value_type *;
    PendingIterator() = default;
    reference operator*() const { return key; }
    pointer operator->() const { return &key; }
    PendingIterator &operator++();
    PendingIterator operator++(int) { auto old = *this; ++*this; return old; }
    bool operator==(const PendingIterator &other) const
    {
      return owner == other.owner && (!owner || (key == other.key && includeRemesh == other.includeRemesh));
    }
    bool operator!=(const PendingIterator &other) const { return !(*this == other); }
  };
  struct PendingRange
  {
    PendingIterator start;
    size_t count;
    PendingIterator begin() const { return start; }
    PendingIterator end() const { return {}; }
    size_t size() const { return count; }
  };
  PendingRange Pending() const;
  PendingRange PendingLane(bool first) const;
  PendingIterator FindPending(glm::ivec3 key) const;
  PendingIterator RemoveAt(PendingIterator it);

  // Publication may retire and re-admit a coordinate during a synchronous
  // batch. A coordinate alone cannot identify the original pending request.
  struct SyncTicket
  {
    glm::ivec3 coord{0};
    uint64_t admission{};
  };
  SyncTicket SyncStart(bool first, SyncTicket resume) const;
  SyncTicket SyncNext(SyncTicket current) const;
  bool SyncCurrent(bool first, SyncTicket ticket) const;
  bool LaneViewStale(bool first) const { return (first ? FirstOrder : RemeshOrder).stale; }

  using iterator = std::vector<glm::ivec3>::iterator;
  using const_iterator = std::vector<glm::ivec3>::const_iterator;
  iterator begin()
  {
    EnsureUnified();
    return Queue.begin();
  }
  iterator end()
  {
    EnsureUnified();
    return Queue.end();
  }
  const_iterator begin() const
  {
    EnsureUnified();
    return Queue.begin();
  }
  const_iterator end() const
  {
    EnsureUnified();
    return Queue.end();
  }

  iterator RemoveAt(iterator it);

  /// Sort FirstMeshQ then RemeshQ independently, then refresh unified view.
  void SortByDistanceKey(glm::ivec3 focus_ground_chunk, int preferred_cy,
                         bool prefer_lower_cy, bool vertical_valid,
                         const std::function<bool(glm::ivec3)> &missing_mesh,
                         float forward_bias_k = 0.0f,
                         glm::vec2 forward_xz = glm::vec2(0.0f),
                         int focus_radius_for_tail = -1);

  /// P3: stable-partition FirstMeshQ so underfeet / just-relit nh≤2 sit first.
  void BoostJustRelitNear(glm::ivec3 focus_ground_chunk, glm::ivec2 relit_xz,
                          int max_horiz);
  /// Keep near-FOV work first, then promote only forward-facing approach
  /// FirstMeshes inside a bounded horizontal and vertical camera band.
  void BoostForwardApproachFirstMesh(glm::ivec3 focus_ground_chunk,
                                     glm::vec2 forward_xz, int near_horiz,
                                     int max_approach_horiz,
                                     int max_vertical_delta,
                                     size_t distance_sorted_prefix,
                                     int preferred_cy, bool prefer_lower_cy,
                                     bool vertical_valid,
                                     float forward_bias_k);

  void PartialSortByDistanceKey(
      glm::ivec3 focus_ground_chunk, int preferred_cy, bool prefer_lower_cy,
      bool vertical_valid,
      const std::function<bool(glm::ivec3)> &missing_mesh, size_t keep_front,
      float forward_bias_k = 0.0f, glm::vec2 forward_xz = glm::vec2(0.0f),
      int focus_radius_for_tail = -1);

  void PrioritizeChunksWithoutMesh(
      const std::function<bool(glm::ivec3)> &missing_mesh);
  void PrioritizeNearHorizontal(glm::ivec3 focus_ground_chunk, int radius_chunks);
  void PrioritizeAgedNearHorizontal(glm::ivec3 focus_ground_chunk,
                                    int radius_chunks,
                                    uint64_t minimum_age_frames);
  /// Promote only aged entries in the already-prioritized RemeshQ prefix.
  void PrioritizeAgedPriorityRemeshNearHorizontal(
      glm::ivec3 focus_ground_chunk, int radius_chunks,
      uint64_t minimum_age_frames);
  void PrioritizeVerticalCy(glm::ivec3 focus_ground_chunk, int radius_chunks,
                            int preferred_cy, bool prefer_lower_cy);

  /// Drop farthest ordinary remesh entries until total Size <= soft_cap.
  /// Never drops FirstMeshQ, priority visible repairs, or underfeet / missing
  /// remesh when missing_mesh is set.
  int MaybeDropFarthest(glm::ivec3 focus_ground_chunk, size_t soft_cap,
                        int min_keep_horiz = 1,
                        const std::function<bool(glm::ivec3)> &missing_mesh = {});

  void ReserveCapacity(size_t n)
  {
    FirstMeshQ.reserve(n);
    RemeshQ.reserve(n);
    FirstMeshSet.reserve(n);
    RemeshSet.reserve(n);
    Queue.reserve(n);
    DeferredPriorityRemeshSet.reserve(n);
    ScreenRayRemeshSet.reserve(n);
    DeferredScreenRayRemeshSet.reserve(n);
  }

  const std::vector<glm::ivec3> &FirstMeshQueue() const { RefreshLane(true); return FirstMeshQ; }
  const std::vector<glm::ivec3> &RemeshQueue() const { RefreshLane(false); return RemeshQ; }

  /// Perf-root P2: O(R²) column-index lookup instead of O(|Dirty|) scan.
  int CountWithinHorizontalRadius(glm::ivec3 center_chunk,
                                  int radius_chunks) const;
  /// Number of scheduler frames since this coordinate entered its dirty lane.
  /// Returns zero when it has no live dirty entry.
  uint64_t GetEnqueueAgeFrames(glm::ivec3 coord) const;

private:
  void InvalidateUnified() const { UnifiedDirty = true; }
  void EnsureUnified() const;
  void ConsumePending(glm::ivec3 coord);
  void NoteColumnAdd(glm::ivec3 coord);
  void NoteColumnRemove(glm::ivec3 coord);

  mutable std::vector<glm::ivec3> FirstMeshQ;
  mutable std::vector<glm::ivec3> RemeshQ;
  std::unordered_set<glm::ivec3, IVec3Hash> FirstMeshSet;
  std::unordered_set<glm::ivec3, IVec3Hash> ScreenRayFirstMeshSet;
  std::unordered_set<glm::ivec3, IVec3Hash> RemeshSet;
  std::unordered_set<glm::ivec3, IVec3Hash> PriorityRemeshSet;
  /// Screen-ray hits form a stable sub-prefix ahead of other priority remesh.
  std::unordered_set<glm::ivec3, IVec3Hash> ScreenRayRemeshSet;
  /// Priority requested while a build/RAA owns the coord; consumed on enqueue.
  std::unordered_set<glm::ivec3, IVec3Hash> DeferredPriorityRemeshSet;
  std::unordered_set<glm::ivec3, IVec3Hash> DeferredScreenRayRemeshSet;
  /// Lazy concat FirstMeshQ + RemeshQ for legacy iterators.
  mutable std::vector<glm::ivec3> Queue;
  mutable bool UnifiedDirty{true};
  /// Packed (x,z) → dirty chunk count in that column (all cy).
  struct ColumnState
  {
    int count{};
    size_t firstCount{};
    int firstY{};
    uint64_t boost{};
  };
  using ColumnMap = std::unordered_map<uint64_t, ColumnState>;
  ColumnMap ColumnCounts;
  /// First insertion frame; repeated priority marks must not reset queue age.
  uint64_t ScheduleFrame{0};
  // Coordinate links remain valid across hash growth and staged queue copies.
  friend struct ChunkDirtyStorageDomain;
  friend class UChunkMeshCache;
  uint64_t MaintenanceSequence{};
  struct PendingAge
  {
    uint64_t frame;
    glm::ivec3 previous, next;
    uint64_t rank{}, admission{};
    glm::ivec3 lanePrev{0}, laneNext{0};
    glm::ivec3 orderPrev{0}, orderNext{0};
    glm::ivec3 agePrev{0}, ageNext{0};
    int columnPrev{}, columnNext{};
    uint64_t consumedBoost{};
    enum class AgeLane : uint8_t { None, First, Remesh };
    AgeLane ageLane{AgeLane::None};
  };
  using AgeMap = std::unordered_map<glm::ivec3, PendingAge, IVec3Hash>;
  AgeMap EnqueueFrameByCoord;
  glm::ivec3 MaintenanceHead{0}, OrderingHead{0};
  struct Lane
  {
    glm::ivec3 head{0};
    size_t count{};
    mutable bool stale{};
  };
  Lane FirstOrder, RemeshOrder;
  std::optional<glm::ivec3> FirstAgeHead, RemeshAgeHead;
  void RetireAgeVisit(glm::ivec3 coord, PendingAge &node);
  void AttachAgeVisit(glm::ivec3 coord, PendingAge &node, bool first);
  void PromoteOverdue(bool first, glm::ivec3 focus, int radius, uint64_t minimum);
  // The priority prefix includes the exact screen-ray prefix.
  std::optional<glm::ivec3> RayTail, PriorityTail;
  void LinkLane(glm::ivec3 coord, bool first);
  void UnlinkLane(glm::ivec3 coord, bool first);
  void RefreshLane(bool first) const;
  void PublishLane(bool first);
  std::pair<AgeMap::iterator, bool> AdmitAge(glm::ivec3 coord);
  void RetireAge(glm::ivec3 coord);
};

} // namespace cutum

#endif
