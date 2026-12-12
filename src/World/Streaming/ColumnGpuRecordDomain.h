#pragma once
#include "World/Streaming/ColumnDeliveryRecordDomain.h"
#include "Render/Mesh/MeshGpuPacketBudget.h"

namespace cutum
{
// Quiescent owner-thread inputs. Every queued, dispatched, kicked or held
// packet carries the same reservation through transfers and publication.
// The admission cap bounds future work. Observations only validate ownership.
struct ColumnGpuRecordDomain
{
  ColumnDeliveryRecordDomain delivery;
  uint64_t cap{}, reserved{}, minimum{}, revision{};
  uint64_t queued{}, dispatched{}, kicked{};
  bool waiting{}, handoff{}, valid{};

  bool Same(const ColumnGpuRecordDomain &other) const noexcept
  {
    return valid && other.valid && delivery.Same(other.delivery) &&
           cap == other.cap && reserved == other.reserved && minimum == other.minimum &&
           revision == other.revision && queued == other.queued &&
           dispatched == other.dispatched && kicked == other.kicked &&
           waiting == other.waiting && handoff == other.handoff;
  }

  struct Limits
  {
    uint64_t packets{}, counter_attempts{}, finish_attempts{}, kick_attempts{};
    uint64_t kick_notices{}, publications{};
    ColumnCoordinatorRecordDomain::Limits records;
  };

  std::optional<Limits> Upper(MeshDeliveryBudget phases,
                              const MeshScheduleBudget &schedule = {}) const noexcept
  {
    if (!valid || !minimum || revision == UINT64_MAX || reserved > cap ||
        (waiting && handoff)) return std::nullopt;
    auto remaining = reserved / minimum;
    for (auto count : {queued, dispatched, kicked, uint64_t(waiting || handoff)})
    {
      if (count > remaining) return std::nullopt;
      remaining -= count;
    }
    const auto passes = phases.gpu_passes;
    Limits result;
    result.packets = cap / minimum;
    if (passes && result.packets > UINT64_MAX / passes) return std::nullopt;
    const auto all = result.packets * passes;
    // B0 can visit every Dispatched packet, including zero-quad publication.
    // The two Kicked passes share finish_attempts. A failed kick can retire
    // a queued packet without increasing kicked, so bound trials by all.
    constexpr uint64_t ring = UGpuMeshPipeline::kReadbackRing;
    result.counter_attempts = all;
    result.finish_attempts = std::min(result.packets, 2 * ring) * passes;
    result.kick_attempts = all;
    // Each publication removes its packet. Waiting replay returns immediately.
    // A kick notice can be retried on a later pass, but after a successful
    // dispatch its step is None. A refused notice exits processing.
    result.kick_notices = all;
    result.publications = all;
    if (all > UINT64_MAX - phases.completions) return std::nullopt;
    phases.completions += all;
    // Existing result envelope covers CommitGpuMeshResult plus finish progress.
    const auto upper = delivery.Upper(phases, result.kick_notices, schedule);
    if (!upper) return std::nullopt;
    result.records = *upper;
    return result;
  }
};
}
