#pragma once
#include "World/Streaming/ColumnRecordPhase.h"
#include "World/Streaming/ColumnDirectFlow.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/BoundaryProjection.h"
#include "World/Streaming/ColumnRetryProducerBound.h"

namespace cutum
{
// One main-thread retirement pass and its transient input envelope. This
// is an upper bound on keys, not a byte charge or an eviction quota.
struct ColumnSweepDomain
{
  using Math = RelightCaptureInputDomain;
  struct Limits
  {
    uint64_t coarse{}, indexed{}, deferred{}, markers{}, retry{}, records{};
    uint64_t boundary{}, ingress{};
    std::optional<uint64_t> Upper() const noexcept
    {
      uint64_t total = 0;
      for (auto part : {coarse, indexed, deferred, markers, retry, records, boundary, ingress})
        if (!Math::Add(total, part, total)) return std::nullopt;
      if (total >= SIZE_MAX / 304) return std::nullopt;
      return total;
    }
  };

  struct Ingress
  {
    Limits bound;
    uint64_t phase{}, direct{};
  };

  // Same-call projection for one additional coordinator phase. Delivery
  // and schedule are the actual per-pass arguments, not historical peaks.
  // Read again at every admission change before another phase is charged.
  template<class World, class Flow>
  static std::optional<Ingress> WithIngress(World &world, Flow &flow, glm::ivec3 center,
      int radius, int requested, const ColumnRetryProducerBound &source,
      const ColumnFlowRecordDomain &jobs, int recovery, int apply,
      const MeshDeliveryBudget &delivery, const MeshScheduleBudget &schedule,
      const BoundaryProjection::Stamp *boundary = nullptr, int face_budget = 8)
  {
    const auto base = Read(world, flow, center, radius, requested, source, jobs, boundary, face_budget);
    if (!base) return std::nullopt;
    const auto &coordinator = world.GetStreamingService()->GetEmergeCoordinator();
    const auto phase = ColumnRecordPhase::Upper(world.GetColumnRecords(),
        world.ReadWorldRecordDomain(requested), jobs, recovery,
        coordinator.ReadGpuRecordDomain(world), delivery, schedule,
        ColumnRelightInstallDomain::Read(world), world, flow, apply);
    const auto direct = ColumnDirectFlow::Read(world, jobs.predecessor, center);
    if (!phase || !direct || phase->retained != base->records ||
        !world.GetColumnRecords().IsBirthSourceCurrent(jobs.predecessor))
      return std::nullopt;
    // Keep the base sweep's separate pending promotion and transfer
    // envelope. Only incremental keys, never the phase predecessor twice.
    Ingress out{*base, phase->keys, direct->keys};
    auto &keys = out.bound.ingress;
    if (!Math::Add(keys, out.phase, keys) || !Math::Add(keys, out.direct, keys) ||
        !out.bound.Upper()) return std::nullopt;
    return out;
  }

  struct Report
  {
    Limits before{}, after{};
    uint64_t deferred_limit{}, related_limit{}, record_visits{}, retry_visits{}, retry_retired{};
    bool qualified{}, returned{}, tightened{};
  };

  template<class World, class Flow>
  static std::optional<Limits> Read(World &world, Flow &flow, glm::ivec3 center, int radius,
      int requested, const ColumnRetryProducerBound &source, const ColumnFlowRecordDomain &jobs,
      const BoundaryProjection::Stamp *boundary = nullptr, int face_budget = 8)
  {
    if (!flow.IsRecordDomainCurrent(world, requested, center, radius, jobs))
      return std::nullopt;
    auto held = Retained(world, center, radius, source, jobs.predecessor, boundary, face_budget);
    const auto next = jobs.Upper();
    const auto derived = jobs.DerivedUpper();
    if (!held || !next || !derived || next->nodes < held->records || derived->nodes < held->records)
      return std::nullopt;
    auto &v = *held;
    // Replayed keys and both flow passes can overlap. Reserve a further
    // fresh direct key while its node is in the allocator.
    if (!Math::Add(next->nodes - v.records, derived->nodes - v.records, v.ingress) ||
        !Math::Add(v.ingress, 1, v.ingress) || !v.Upper()) return std::nullopt;
    return v;
  }

  // Handoff without a flow dispatch. Never bind or clear the shared
  // executor just to measure a world being prepared in the background.
  template<class World>
  static std::optional<Limits> Retained(World &world, glm::ivec3 center, int radius,
      const ColumnRetryProducerBound &source, const ColumnRecordBirthSource &pre,
      const BoundaryProjection::Stamp *boundary, int face_budget)
  {
    const auto *stream = world.GetStreamingService();
    const auto &guard = source.selected.guard;
    if (!stream || !stream->IsColumnRetryProducerBoundCurrent(world, guard.job_id, center, radius, source) ||
        !world.GetColumnRecords().IsBirthSourceCurrent(pre))
      return std::nullopt;
    if (pre.world != guard.world || pre.frame != guard.frame ||
        pre.input_revision != guard.input_revision || pre.clock.owner_before(guard.clock) ||
        guard.clock.owner_before(pre.clock)) return std::nullopt;
    const auto &metadata = source.context;
    const auto coarse = metadata.coarse.ColumnsUpper();
    const auto parts = metadata.MetadataComponents();
    const auto markers = metadata.MarkerColumnsUpper();
    const auto phase = source.PhaseUpper();
    const auto records = pre.TypedNodesUpper();
    const auto frame = boundary
        ? BoundaryProjection::Read(world, boundary->target, boundary->face, boundary->publisher,
                                   face_budget, boundary)
        : BoundaryProjection::Read(world, center, 1, center, face_budget);
    if (!coarse || !parts || !markers || !phase || !records ||
        !frame || !frame->Total())
      return std::nullopt;
    Limits v{};
    v.coarse = *coarse;
    for (unsigned i : {0u, 1u, 2u, 4u, 5u})
      if (!Math::Add(v.indexed, (*parts)[i], v.indexed)) return std::nullopt;
    v.deferred = (*parts)[3];
    v.markers = *markers;
    // Retry lifetime, metadata and demand guards can retain arbitrary
    // members. Never substitute a retirement budget for their input domain.
    for (auto n : {phase->positions, phase->columns, phase->air, phase->samples,
                   phase->explicit_sections, phase->targets, phase->all_reads})
      if (!Math::Add(v.retry, n, v.retry)) return std::nullopt;
    v.records = *records;
    v.boundary = frame->Total()->columns;
    if (!v.Upper()) return std::nullopt;
    return v;
  }

  template<class World, class Flow>
  static void Run(UWorldStreaming &stream, World &world, Flow &flow, glm::ivec3 center,
                  int radius, size_t budget, bool limited, int requested,
                  uint64_t job, Report &out)
  {
    out = {};
    if (world.GetStreamingService() != &stream) return;
    flow.BindDecideWorld(&world);
    const auto source = stream.ReadColumnRetryProducerBound(world, job, center, radius);
    const auto jobs = flow.ReadRecordDomain(world, requested, center, radius);
    const auto upper = Read(world, flow, center, radius, requested, source, jobs);
    if (!upper) return;
    // Establish the fallback before any fallible collection. A later throw
    // can leave earlier lanes retired but cannot publish a global reduction.
    out.before = out.after = *upper;
    out.qualified = true;
    const auto actual = stream.RetireUnownedColumnRecords(
        world, flow, center, radius, budget, limited);
    out.returned = true;
    out.record_visits = actual.visited;
    out.retry_visits = actual.retry_visited;
    out.retry_retired = actual.retry_retired;
    out.deferred_limit = actual.deferred_limit;
    out.related_limit = actual.related_limit;
    if (!limited || !budget || !actual.deferred_history_completed ||
        !actual.marker_history_completed || !actual.deferred_post_sweep_upper ||
        !actual.marker_post_sweep_upper || actual.related_limit == SIZE_MAX ||
        actual.deferred_prewrite_upper != upper->deferred ||
        actual.marker_prewrite_upper != upper->markers ||
        *actual.deferred_post_sweep_upper > actual.deferred_limit ||
        *actual.marker_post_sweep_upper > actual.related_limit ||
        world.GetColumnRecords().Size() > actual.related_limit) return;
    // The limit is fixed before the record sweep. The real store size is
    // only a postcondition check. Inputs added later require a fresh read.
    out.after.deferred = std::min(upper->deferred, *actual.deferred_post_sweep_upper);
    out.after.markers = std::min(upper->markers, *actual.marker_post_sweep_upper);
    out.after.records = std::min<uint64_t>(upper->records, actual.related_limit);
    out.tightened = true;
  }
};
}
