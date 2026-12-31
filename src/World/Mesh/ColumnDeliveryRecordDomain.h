#pragma once
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "Render/Mesh/MeshScheduleBudget.h"

namespace cutum
{
class UWorld;

// One source snapshot per entry. Tick projections must supply the admission
// at each consume site because the coordinator finalizes it again mid-frame.
struct ColumnDeliveryRecordDomain
{
  using Budget = MeshDeliveryBudget;
  using Limits = ColumnCoordinatorRecordDomain::Limits;
  ColumnCoordinatorRecordDomain source;
  MeshWorkAdmission admission;

  static ColumnDeliveryRecordDomain Read(const UWorld &world) noexcept;
  bool Same(const ColumnDeliveryRecordDomain &other) const noexcept
  {
    return source.Same(other.source) && admission.mode == other.admission.mode &&
           admission.max_drain == other.admission.max_drain;
  }

  static Budget Warmup(bool create, int budget, const MeshWorkAdmission &adm, bool entry_pending)
  {
    const int n = Budget::Warmup(create, budget);
    auto result = Budget::Rebuild(n, n, adm, false, create);
    if (create)
      return Repeat(result, Budget::Passes(true));
    result = Join(result, Budget::Async(n));
    return entry_pending ? Join(result, Budget::Pending(n)) : result;
  }

  static Budget Tick(int pre_drain, const MeshWorkAdmission &pre, int drain, int schedule,
                     const MeshWorkAdmission &post, const MeshWorkAdmission &second,
                     const MeshWorkAdmission &extra)
  {
    auto result = Budget::Consume(pre_drain, pre);
    result = Join(result, Budget::Rebuild(drain, schedule, post, true, false));
    result = Join(result, Budget::Consume(FinalizeDrain(drain, second), second));
    result = Join(result, Budget::Async(std::max(drain, post.max_drain)));
    return Join(result, Budget::Consume(std::max(1, FinalizeDrain(drain, extra)), extra));
  }

  std::optional<Limits> Upper(const Budget &b, uint64_t kick_notices = 0,
                              const MeshScheduleBudget &schedule = {}) const noexcept
  {
    using Cell = MemberCallbackCell;
    const auto previous = source.predecessor.TypedNodesUpper();
    if (!previous || !source.Upper(Cell::FirstCoverage, {})) return std::nullopt;
    Limits result;
    const auto charge = [&](Cell cell, uint64_t count) {
      // Interior coordinates maximize the horizontal neighborhood. Charge
      // distinct keys even when several stages could share the same record.
      const auto step = source.Upper(cell, {});
      return step && Add(result.calls, count, step->calls) &&
             Add(result.keys, count, step->keys) && Add(result.peers, count, step->peers);
    };
    const auto publication = [&](uint64_t count) {
      return charge(Cell::FirstCoverage, count) && charge(Cell::LitCommitted, count) &&
             charge(Cell::LitPending, count);
    };
    if (!charge(Cell::GpuProgress, kick_notices) || !publication(b.notices) || !charge(Cell::LitCommitted, b.refresh) ||
        !publication(b.baked) || !charge(Cell::FaceMask, b.baked)) return std::nullopt;
    const auto work = schedule.Upper();
    if (!work) return std::nullopt;
    // A prune can park an empty mesh. A schedule attempt can park or
    // report missing faces even when no work reaches the async builder.
    if (!charge(Cell::SoftHeld, work->prune) || !charge(Cell::SoftHeld, work->schedule) ||
        !charge(Cell::FaceMask, work->schedule)) return std::nullopt;
    // Include direct RebuildChunk callbacks plus both possible follow-ups.
    // Previously retained delivery is already charged by b.sync and b.baked.
    const auto builds = work->rebuild;
    if (!charge(Cell::SoftHeld, builds) || !charge(Cell::FaceDebt, builds) ||
        !charge(Cell::FaceMask, builds) || !publication(builds) ||
        !charge(Cell::FaceMask, builds)) return std::nullopt;
    for (auto count : {b.awaiting, b.sync, b.completions, builds})
    {
      // Cover CPU conversion and its one fallback invocation, or a packed
      // commit. Include both debt sites and the early lit-pending path.
      for (int pass = 0; pass < 2; ++pass)
        if (!publication(count) || !charge(Cell::SoftHeld, count) ||
            !charge(Cell::FaceMask, count) || !charge(Cell::FaceDebt, count) ||
            !charge(Cell::LitPending, count) || !charge(Cell::GpuProgress, count))
          return std::nullopt;
    }
    result.nodes = *previous;
    if (!Add(result.nodes, result.keys, 1) ||
        result.nodes >= SIZE_MAX / source.predecessor.node_request_bytes) return std::nullopt;
    result.bytes = (result.nodes + 1) * source.predecessor.node_request_bytes;
    return result;
  }

private:
  static bool Add(uint64_t &sum, uint64_t count, uint64_t cost)
  {
    if (cost && count > (UINT64_MAX - sum) / cost) return false;
    sum += count * cost;
    return true;
  }
  // Internal inputs are at most INT_MAX per counter and eight passes.
  static Budget Join(Budget a, Budget b)
  {
    return {a.notices+b.notices, a.refresh+b.refresh, a.awaiting+b.awaiting,
            a.baked+b.baked, a.sync+b.sync, a.completions+b.completions,
            a.gpu_passes+b.gpu_passes};
  }
  static Budget Repeat(Budget a, int passes)
  {
    Budget total;
    for (int i = 0; i < passes; ++i) total = Join(total, a);
    return total;
  }
};
}
