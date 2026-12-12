#pragma once
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include <utility>

namespace cutum
{
// Direct TickMeshEmerge submissions only. Stored callbacks, TickDerived
// and DrainBudget have separate producers and do not enter these totals.
struct ColumnDirectFlow
{
  enum Lane : size_t { Single, Ownership, Escape, Immediate, Neighbor,
                       Carve, Isolated, First, VoidNote, Count };
  using Counts = std::array<uint64_t, Count>;
  static constexpr int EscapeCap = 16;
  static constexpr int ImmediateCap = 4;
  struct Limits
  {
    Counts lanes{};
    uint64_t cells{}, slices{}, keys{}, calls{}, nodes{}, bytes{};
  };

  static std::optional<Limits> Project(const ColumnRecordBirthSource &start,
      int distance, glm::ivec3 center, int low, int high)
  {
    const auto previous = start.TypedNodesUpper();
    const auto focus = TryRepairFocusEnvelope(distance, center);
    if (!previous || !focus || low > high) return std::nullopt;
    Limits v;
    v.cells = focus->cells;
    v.slices = uint64_t(int64_t(FloorDiv(high, CHUNK_SIZE)) -
                        FloorDiv(low, CHUNK_SIZE) + 1);
    // cells <= INT_MAX and slices <= 2^28. The disjoint near/rim
    // partition visits each candidate once, even on a failed transfer.
    const auto candidates = v.cells * v.slices;
    // At most two submissions per immediate column, eight noncentral
    // neighbors, two carve probes and twelve calls of the seven-site pin.
    v.lanes = {32, 3 * candidates, EscapeCap, 2 * ImmediateCap, 8, 2,
               12 * 7, 1, candidates};
    for (auto count : v.lanes) v.keys += count;
    // Intent, enqueue and transfer use one XZ. A void note may instead
    // perform the three pending-light operations on its own XZ.
    v.calls = v.keys * ColumnFlowRecordDomain::ExternalCalls(true);
    if (v.keys > UINT64_MAX - *previous) return std::nullopt;
    v.nodes = *previous + v.keys;
    if (v.nodes >= SIZE_MAX / start.node_request_bytes) return std::nullopt;
    v.bytes = (v.nodes + 1) * start.node_request_bytes;
    return v;
  }

  template<class World>
  static std::optional<Limits> Read(const World &world, const ColumnRecordBirthSource &start,
                                    glm::ivec3 center)
  {
    if (!world.GetColumnRecords().IsBirthSourceCurrent(start)) return std::nullopt;
    const auto &settings = world.GetProceduralSettings();
    return Project(start, world.GetEffectiveRenderDistance(), center,
                   settings.MinHeight, settings.MaxHeight);
  }

  struct Witness
  {
    std::optional<Limits> limit;
    Counts requests{};
    uint64_t ticks{};
    bool valid{true};
  };
  inline static thread_local Witness *observer{};
  struct Scope
  {
    Witness *prior = observer;
    explicit Scope(Witness &w) { observer = &w; }
    ~Scope() { observer = prior; }
    Scope(const Scope &) = delete;
  };
  template<class World>
  static void Begin(const World &world, glm::ivec3 center)
  {
    if (auto *w = observer)
    {
      ++w->ticks;
      w->limit = Read(world, world.GetColumnRecords().ReadBirthSource(), center);
      w->valid &= w->ticks == 1 && w->limit.has_value();
    }
  }
  static void Note(Lane lane)
  {
    if (auto *w = observer)
    {
      const auto count = ++w->requests[lane];
      w->valid &= w->limit && count <= w->limit->lanes[lane];
    }
  }
  template<class Flow, class... Args>
  static void Submit(Lane lane, Flow &flow, Args &&...args)
  {
    Note(lane);
    flow.EnqueueForWorld(std::forward<Args>(args)...);
  }
};
}
