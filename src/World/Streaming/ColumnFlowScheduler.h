#pragma once

#include "World/Math/GridMath.h"
#include "Core/Memory/AllocationCountingResource.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <set>
#include <unordered_map>
#include <vector>

namespace cutum
{

inline constexpr int kColumnWorkWholeRemeshBandCy = kNoChunkSlice;
inline constexpr int kColumnWorkWholeColumnCy = kWholeColumnChunkSlice;

inline bool IsConcreteColumnWorkCy(int cy)
{
  return cy != kColumnWorkWholeRemeshBandCy && cy != kColumnWorkWholeColumnCy;
}

enum class ColumnWorkKind : uint8_t
{
  RelightThenMesh = 0,
  FirstMesh = 1,
  RemeshSeam = 2,
  PromoteRelight = 3,
};

struct ColumnWorkItem
{
  glm::ivec2 column{0};
  ColumnWorkKind kind{ColumnWorkKind::FirstMesh};
  int priority{0};
  /// True: Admit scans full focus ring (only=nullptr). False: filter to column.
  bool scan_full_focus{false};
  /// A concrete signed chunk Y requests that slice. The sentinels request the
  /// whole remesh band or column; coalescing distinct scopes widens to column.
  int cy{kColumnWorkWholeRemeshBandCy};
  /// Monotonic ticket generation for this column occupancy (M02 / A05).
  uint64_t generation{0};
};

/// Full-width column coordinate (no 16-bit truncation).
struct ColumnCoord
{
  int x{0};
  int z{0};

  ColumnCoord() = default;
  explicit ColumnCoord(glm::ivec2 c) : x(c.x), z(c.y) {}
  ColumnCoord(int X, int Z) : x(X), z(Z) {}

  glm::ivec2 IVec() const { return glm::ivec2(x, z); }

  bool operator==(const ColumnCoord &o) const { return x == o.x && z == o.z; }
};

struct ColumnCoordHash
{
  size_t operator()(const ColumnCoord &c) const noexcept
  {
    const uint64_t ux = static_cast<uint32_t>(c.x);
    const uint64_t uz = static_cast<uint32_t>(c.z);
    return static_cast<size_t>((ux << 32) ^ uz);
  }
};

/// Single-owner focus column work queue (V4 / M02).
/// Live map and ordered index contain exactly one entry per accepted column.
class UColumnFlowScheduler
{
public:
  UColumnFlowScheduler() : Heap(&Memory), Live(&Memory)
  {
    Live.reserve(kMaxLiveTickets);
  }
  // Diagnostic executor snapshots copy tickets into a distinct resource;
  // never copy the resource identity or point containers at the source owner.
  UColumnFlowScheduler(const UColumnFlowScheduler &other) : UColumnFlowScheduler()
  {
    *this = other;
  }
  UColumnFlowScheduler &operator=(const UColumnFlowScheduler &other)
  {
    if (this == &other) return *this;
    Heap = other.Heap;
    Live = other.Live;
    next_generation_ = other.next_generation_;
    next_sequence_ = other.next_sequence_;
    denied_n_ = other.denied_n_;
    upgrade_n_ = other.upgrade_n_;
    superseded_n_ = other.superseded_n_;
    capacity_refused_n_ = other.capacity_refused_n_;
    return *this;
  }
  UAllocationCountingResource::Snapshot GetAllocationSnapshot() const
  {
    return Memory.GetSnapshot();
  }
  static constexpr size_t kMaxLiveTickets = 1024;
  uint64_t CapacityRefusedCount() const { return capacity_refused_n_; }
  /// True means this scope transferred to the live ticket; false leaves it
  /// with the caller (for example a competing higher-rank ticket owns XZ).
  bool Enqueue(glm::ivec2 column, ColumnWorkKind kind, int priority);
  bool Enqueue(const ColumnWorkItem &item);
  /// Replace a live ticket of a specific kind with a dependent repair kind.
  bool ReplaceColumnTicket(const ColumnWorkItem &item,
                           ColumnWorkKind expected_kind);
  /// Observe the real next ticket before preparing fallible consumer ownership.
  bool PeekOne(ColumnWorkItem &out) const noexcept
  {
    if (Heap.empty()) return false;
    out = Heap.begin()->item;
    return true;
  }
  bool DrainOne(ColumnWorkItem &out);
  void Clear();
  /// Forget queued work for a column that has left the streamer's keep set.
  /// Removes its ordered entry immediately; no deferred tombstones.
  bool RemoveColumn(glm::ivec2 column);

  /// Live tickets only (excludes superseded heap entries).
  size_t LiveCount() const { return Live.size(); }
  size_t LiveCount(ColumnWorkKind kind) const
  {
    size_t count = 0;
    for (const auto &entry : Live)
    {
      count += entry.second.kind == kind ? 1U : 0U;
    }
    return count;
  }
  size_t HeapCount() const { return static_cast<size_t>(Heap.size()); }
  size_t StaleCount() const
  {
    return HeapCount() >= LiveCount() ? HeapCount() - LiveCount() : 0;
  }
  /// Alias for LiveCount — callers expecting "queue size" mean live work.
  size_t Size() const { return LiveCount(); }

  bool Contains(glm::ivec2 column, ColumnWorkKind kind) const;
  bool Contains(glm::ivec2 column, ColumnWorkKind kind,
                bool scan_full_focus) const;
  /// True if any kind is queued for this column (exclusive mutex).
  bool ContainsColumn(glm::ivec2 column) const;
  /// Copy the authoritative live ticket for diagnostics without draining it.
  bool GetLiveTicket(glm::ivec2 column, ColumnWorkItem &out) const;

  template <typename Fn> void ForEachOccupiedColumn(Fn &&fn) const
  {
    for (const auto &kv : Live)
    {
      fn(kv.first.IVec());
    }
  }

  uint64_t DeniedCount() const { return denied_n_; }
  void ClearDeniedCount() { denied_n_ = 0; }
  uint64_t UpgradeCount() const { return upgrade_n_; }
  void ClearUpgradeCount() { upgrade_n_ = 0; }
  uint64_t SupersededCount() const { return superseded_n_; }
  void ClearSupersededCount() { superseded_n_ = 0; }

private:
  struct LiveTicket
  {
    ColumnWorkKind kind{ColumnWorkKind::FirstMesh};
    int priority{0};
    bool scan_full_focus{false};
    int cy{kColumnWorkWholeRemeshBandCy};
    uint64_t generation{0};
    uint64_t sequence{0};
  };

  struct HeapEntry
  {
    ColumnWorkItem item{};
    uint64_t sequence{0};
  };

  struct Compare
  {
    bool operator()(const HeapEntry &a, const HeapEntry &b) const noexcept
    {
      if (a.item.priority != b.item.priority)
      {
        return a.item.priority > b.item.priority;
      }
      // Stable tie-break: older sequence first when priorities equal.
      return a.sequence < b.sequence;
    }
  };

  void PushLive(const ColumnWorkItem &item);

  // Historical HeapCount accessor reports this exact removable priority index.
  // Resource outlives both containers. Reserve once for the declared admission
  // limit so bucket growth cannot add transient rehash allocations at capacity.
  UAllocationCountingResource Memory;
  std::pmr::set<HeapEntry, Compare> Heap;
  std::pmr::unordered_map<ColumnCoord, LiveTicket, ColumnCoordHash> Live;
  uint64_t next_generation_{1};
  uint64_t next_sequence_{1};
  uint64_t denied_n_{0};
  uint64_t upgrade_n_{0};
  uint64_t superseded_n_{0};
  uint64_t capacity_refused_n_{0};
};

} // namespace cutum
