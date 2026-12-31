#pragma once
#include "World/Streaming/ColumnSweepDomain.h"

namespace cutum
{
// Main-thread, one admission interval. The result is a numeric projection,
// never a lease on future frames or a count of physical allocations.
struct ColumnLiveDomain
{
  using Math = RelightCaptureInputDomain;
  enum Part : size_t { Resident, Generation, ColdIo, Startup, Creation, Records, Boundary, Count };
  using Parts = std::array<uint64_t, Count>;

  static std::optional<uint64_t> Sum(const Parts &parts) noexcept
  {
    uint64_t n{};
    for (auto part : parts)
      if (!Math::Add(n, part, n)) return std::nullopt;
    // The sentinel occupies the last available node.
    if (n >= SIZE_MAX / 304) return std::nullopt;
    return n;
  }

  // Same-call allocator requests only. No extra fields in StoredRecord.
  struct RecordProjection
  {
    Parts parts;
    size_t node_bytes, allocated_bytes, pending_bytes, additional_bytes, total_bytes;
  };

  template<class World, class Flow>
  static std::optional<RecordProjection> Read(World &world, Flow &flow, glm::ivec3 center,
      int radius, int requested, const ColumnRetryProducerBound &source,
      const ColumnFlowRecordDomain &jobs, int recovery, int apply,
      const MeshDeliveryBudget &delivery, const MeshScheduleBudget &schedule,
      const BoundaryProjection::Stamp &stamp, int face_budget)
  {
    if (face_budget < 0 || stamp.epoch != source.selected.guard.world_epoch)
      return std::nullopt;
    const auto pass = ColumnSweepDomain::WithIngress(world, flow, center, radius, requested,
        source, jobs, recovery, apply, delivery, schedule, &stamp, face_budget);
    if (!pass) return std::nullopt;
    const auto parts = Partition(source, pass->bound);
    if (!parts) return std::nullopt;
    const auto &store = world.GetColumnRecords();
    const auto &pre = jobs.predecessor;
    const auto retained = pre.TypedNodesUpper();
    const auto n = Sum(*parts);
    if (!retained || !n || *retained > (*parts)[Records] || !store.IsBirthSourceCurrent(pre))
      return std::nullopt;

    // The map owns a single sentinel even when empty. A reservation can
    // precede the allocator request, so charge the unallocated portion once.
    const auto actual = store.GetAllocationSnapshot();
    const size_t unit = pre.node_request_bytes;
    const size_t live = static_cast<size_t>(pre.live_nodes) + 1;
    const size_t reserved = (static_cast<size_t>(*retained) + 1) * unit;
    const size_t total = (static_cast<size_t>(*n) + 1) * unit;
    if (actual.live_allocations != live || actual.live_bytes != live * unit)
      return std::nullopt;
    return RecordProjection{*parts, unit, actual.live_bytes, reserved - actual.live_bytes,
                            total - reserved, total};
  }

  // At a terrain handoff no mesh/flow pass is being launched. The input
  // already includes the accepted grid, workers, scheduler and IO leases.
  template<class World>
  static std::optional<Parts> Handoff(World &world, const ColumnRetryProducerBound &source,
      const ColumnRecordBirthSource &pre, const BoundaryProjection::Stamp &stamp,
      int face_budget = 0)
  {
    if (face_budget < 0) return std::nullopt;
    const auto &guard = source.selected.guard;
    if (stamp.epoch != guard.world_epoch) return std::nullopt;
    const auto held = ColumnSweepDomain::Retained(world, guard.focus, guard.radius,
        source, pre, &stamp, face_budget);
    if (!held) return std::nullopt;
    return Partition(source, *held);
  }

  // Borrow the departing cooperative bank without extending the lifetime
  // of either world. Only finalized output families can cross this boundary.
  class Departure
  {
    friend struct ColumnLiveDomain;
    std::weak_ptr<const uint64_t> clock;
    std::weak_ptr<GenerationResultSourceOwner> bank;
    uint64_t revision{}, columns{};
    size_t leases{};
    Departure() = default;
  public:
    Departure(const Departure &) = default;
    std::optional<uint64_t> Remaining() const
    {
      if (!clock.expired()) return std::nullopt;
      const auto root = bank.lock();
      if (!root) return 0;
      const auto now = root->bank.Read();
      // One release advances the revision once. Acquiring, changing or
      // republishing any slot advances it beyond the net release count.
      if (now.overflow || now.preparing || now.unknown || now.leased > leases ||
          now.revision < revision || now.revision - revision != leases - now.leased ||
          now.columns_sum > columns) return std::nullopt;
      return now.columns_sum;
    }
  };

  template<class World>
  static std::optional<Departure> Depart(World &world, const ColumnRetryProducerBound &source,
      const ColumnRecordBirthSource &pre, const BoundaryProjection::Stamp &stamp)
  {
    if (!Handoff(world, source, pre, stamp)) return std::nullopt;
    const auto &terrain = source.context.coarse.terrain;
    const auto &worker = terrain.handoff.worker;
    const auto &outputs = worker.outputs;
    if (!worker.initialized || worker.root.expired() || outputs.overflow ||
        outputs.unknown || outputs.preparing || terrain.cooperative.finalized != outputs.leased ||
        terrain.cooperative.columns != outputs.columns_sum) return std::nullopt;
    Departure result;
    result.clock = pre.clock;
    result.bank = worker.root;
    result.revision = outputs.revision;
    result.columns = outputs.columns_sum;
    result.leases = outputs.leased;
    return result;
  }

  template<class World>
  static std::optional<Parts> Replacement(World &world, const ColumnRetryProducerBound &source,
      const ColumnRecordBirthSource &pre, const BoundaryProjection::Stamp &stamp,
      const Departure &departed)
  {
    auto parts = Handoff(world, source, pre, stamp);
    const auto remaining = departed.Remaining();
    if (!parts || !remaining || !Math::Add((*parts)[Startup], *remaining, (*parts)[Startup]) ||
        !Sum(*parts)) return std::nullopt;
    return parts;
  }

private:
  static std::optional<Parts> Partition(const ColumnRetryProducerBound &source,
      const ColumnSweepDomain::Limits &v)
  {
    const auto &coarse = source.context.coarse;
    const auto guard = coarse.Components();
    const auto terrain = coarse.terrain.Components();
    if (!guard || !terrain) return std::nullopt;
    const auto &h = coarse.terrain.handoff;
    const auto &[interest, data, pending, light, indexed_io] = *guard;
    const auto &[creation, handoff, entry, grid, scheduler, worker] = *terrain;

    // Partition the existing handoff instead of adding it again. The
    // creation interval already carries the resident predecessor plus
    // nested public edits, prefab, physics and streamer admissions.
    const auto io = h.io.IoOwnerColumnsUpper();
    if (!io || creation < h.resident_columns) return std::nullopt;
    const uint64_t reads = h.inactive_empty ? 0 : *io;
    const uint64_t ordinary = h.inactive_empty ? 0 : h.admission.ordinary_threshold;
    const uint64_t output = h.generation_enabled ? h.generation.source.columns_sum : 0;
    uint64_t assigned{};
    if (!Math::Add(reads, ordinary, assigned) || !Math::Add(assigned, output, assigned) ||
        assigned > handoff || data != coarse.terrain.ColumnsUpper()) return std::nullopt;
    // Each group is a subset of the checked sweep total. Distinct in-flight
    // obligations may refer to a common XZ and must both remain covered.
    const Parts parts{interest + ordinary, pending + scheduler + output, indexed_io + reads,
        handoff - assigned + entry + grid + worker, creation,
        light + v.indexed + v.deferred + v.markers + v.retry + v.records + v.ingress,
        v.boundary};
    const auto n = Sum(parts);
    if (!n || n != v.Upper()) return std::nullopt;
    return parts;
  }
};
}
