#pragma once

#include "World/Lighting/RelightQueueInputs.h"
#include "World/Persistence/ColumnMetadataProducerBound.h"
#include "World/Streaming/ColumnRetryLeaseBound.h"

namespace cutum
{
// One main-thread phase. The sums span all queues. Only the selected
// retirement candidate needs a column-specific demand/metadata decision.
// The next fresh root must bring its own input descriptor at admission.
struct ColumnRetryProducerBound
{
  ColumnMetadataProducerBound context;
  ColumnRetryLeaseBound selected;
  RelightOwnerInputs owners;
  uint64_t limit{};
  bool bound{};

  std::optional<RelightCaptureInputDomain> PhaseUpper() const noexcept
  {
    const auto &s=selected.guard;
    const auto &g=context.coarse.guard;
    if (!bound || !limit || limit>=UINT64_MAX-1 || !s.Known() ||
        !context.BookkeepingColumnsUpper() || s.world!=g.world ||
        s.streaming!=g.streaming || s.frame!=g.frame || s.focus!=g.focus ||
        s.radius!=g.radius || s.input_revision!=g.input_revision ||
        s.streaming_revision!=g.streaming_revision || s.clock.owner_before(g.clock) ||
        g.clock.owner_before(s.clock) || s.retry_count>owners.obligations.Count() ||
        owners.obligations.Count()>limit) return std::nullopt;
    const auto inputs=owners.obligations.Upper();
    if (!inputs) return std::nullopt;
    if (!s.empty)
    {
      if (!selected.ReferencesUpper() || selected.air>inputs->air ||
          selected.samples>inputs->samples || selected.targets>inputs->targets ||
          s.positions>inputs->positions || (s.positions &&
          (bool(s.owners&4)!=g.MustRetain() ||
           bool(s.owners&8)!=context.queue.metadata.MustRetain()))) return std::nullopt;
    }
    else if (selected.bound || selected.index) return std::nullopt;

    auto phase=owners.PhysicalUpper();
    // A worker can publish while still holding its capture and local result.
    phase.Join(owners.workers);
    // Allow every retained input one resubmission before the next refresh.
    // The old obligation remains counted until transfer commits. Charge the
    // new obligation, capture, result and publication even on the refusal path.
    for (unsigned i=0;i<4;++i) phase.Join(owners.obligations);
    const auto total=phase.Upper();
    uint64_t references{};
    if (!total || !RelightCaptureInputDomain::Add(total->air,total->samples,references))
      return std::nullopt;
    return total;
  }

  // World entry gate plus one synchronous transfer before predecessor release.
  std::optional<uint64_t> RequestSlotsUpper() const noexcept
  { return PhaseUpper()?std::optional<uint64_t>{limit+1}:std::nullopt; }

  static bool SameInputs(const RelightInputTotals &a,const RelightInputTotals &b) noexcept
  {
    const auto x=a.Upper(),y=b.Upper();
    return x && y && a.Count()==b.Count() && x->positions==y->positions &&
           x->air==y->air && x->samples==y->samples &&
           x->explicit_sections==y->explicit_sections && x->columns==y->columns &&
           x->targets==y->targets && x->immediate_reads==y->immediate_reads &&
           x->all_reads==y->all_reads;
  }
};
}
