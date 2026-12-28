#pragma once
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/CatalogConstructionComposition.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"

namespace cutum
{
// Prefix source declaration for ONE fresh headless Load candidate. No DOM scan,
// filesystem traversal, heap owner, final-capacity fit, or gameplay limit.
struct HeadlessDefinitionSourceState
{
  CatalogCandidateEnvelope Initial;
  size_t files{},candidate_source_sum{};
  bool supported{},overflow{};
  explicit HeadlessDefinitionSourceState(CatalogCandidateEnvelope initial) noexcept
      :Initial(initial),supported(initial.supported && !initial.overflow &&
          initial.requested_heap_upper<=kDefinitionDirectorySourceFixed),overflow(initial.overflow) {}
  CatalogCandidateEnvelope Current() const noexcept
  {
    if(files==0) {auto out=Initial;out.supported=out.supported && supported;out.overflow=out.overflow || overflow;return out;}
    auto out=BoundDefinitionDirectoryPayloadSource(files,candidate_source_sum,supported,overflow);
    // The existing fixed65536 includes the initial catalog once; no I+P sum.
    out.shared_blocks_bytes=Initial.shared_blocks_bytes;
    return out;
  }
  CatalogCandidateEnvelope Admit(const CatalogJsonSourceShape &source) noexcept
  {
    bool candidateOverflow=source.overflow;
    size_t values=source.bytes;detail::CandidateAdd(values,1,candidateOverflow);
    // Same exact coarse file-to-candidate input as BoundCatalogFileSource:
    // V<=N+1,T<=N. N belongs to the completed logical stream, not file_size.
    const auto candidate=BoundCatalogCandidateSource(CatalogCandidateKind::Block,
        {values,source.bytes,candidateOverflow});
    supported=supported && source.success && source.kind==CatalogJsonKind::Definitions &&
        source.model_supported && candidate.supported;
    overflow=overflow || candidate.overflow;
    detail::CandidateAdd(files,1,overflow);
    detail::CandidateAdd(candidate_source_sum,candidate.requested_heap_upper,overflow);
    return Current();
  }
};
} // namespace cutum
