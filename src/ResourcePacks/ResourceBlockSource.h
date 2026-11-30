#pragma once
#include "WorldGen/Core/CatalogJsonSource.h"

namespace cutum
{
// Completed logical JSON -> ONE Block conversion declarations, not a bound for
// Append's aggregate vector growth, retained mutable Merge, DOM/provider state,
// earlier Rebuild owners, overrides/YAML, or arbitrary public mutations.
// One fixed receipt per Merge. No retained callback, names, DOM or input owner.
struct ResourceBlockSourceReceipt
{
  size_t files{},logical_bytes{},parser_source_sum{},candidate_conversion_sum{},largest_input{};
  bool supported{kCatalogJsonSourceModelSupported},overflow{},complete{};
  void Admit(const CatalogJsonSourceShape &source) noexcept;
  void Append(const ResourceBlockSourceReceipt &source) noexcept;
  size_t QualifiedConversionSourceSum() const noexcept
  {return supported && !overflow?candidate_conversion_sum:0;}
};
// Optional same-call borrowed diagnostic hook. Production metadata above is
// updated even with NO observer. This is never retained by registry/receipt.
struct ResourceBlockSourceObserver
{
  void *context{};
  void (*before_candidate)(void *,const ResourceBlockSourceReceipt &,
      const CatalogJsonSourceShape &,bool stream_closed) noexcept{};
};
} // namespace cutum
