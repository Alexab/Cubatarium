#pragma once
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include <vector>
#include <cstdint>

namespace cutum
{
// Completed logical JSON -> Block conversion declarations plus ONE fresh
// private LoadBlocks vector Append compound maximum. Not retained mutable
// Merge,DOM/provider,prior pack/pending roots or arbitrary public mutation.
// One fixed receipt per Merge. No retained callback, names, DOM or input owner.
struct ResourcePackBlock;
// Borrowed same-call output for the parent append. The vector owns the data.
// Only successful committed row children are counted, excluding array/peak.
struct ResourceBlockLoadedRowsSource
{
  const ResourcePackBlock *data{};
  size_t rows{},capacity{},children_upper{};
  bool supported{},overflow{};
};
struct ResourceBlockAppendAdmission
{
  size_t size{},capacity{},next_capacity{},retained_payload_upper{},incoming_source_upper{};
  size_t old_array_upper{},new_array_upper{},additional_upper{},compound_upper{};
  uintptr_t vector_identity{},data_identity{};
  bool growth{},supported{},overflow{};
};
struct ResourceBlockSourceReceipt
{
  size_t files{},logical_bytes{},parser_source_sum{},candidate_conversion_sum{},largest_input{};
  size_t append_attempts{},appended_rows{},append_growth_attempts{},append_local_peak_source_upper{};
  bool supported{kCatalogJsonSourceModelSupported},overflow{},complete{},append_supported{},append_overflow{};
  void Admit(const CatalogJsonSourceShape &source) noexcept;
  void Append(const ResourceBlockSourceReceipt &source) noexcept;
  void ObserveAppend(const ResourceBlockAppendAdmission &phase) noexcept;
  size_t QualifiedAppendLocalPeakSourceUpper() const noexcept
  {return supported&&!overflow&&append_supported&&!append_overflow?append_local_peak_source_upper:0;}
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
  void (*before_append)(void *,const ResourceBlockSourceReceipt &,const ResourceBlockAppendAdmission &) noexcept{};
  // Borrowed vector expires before this callback returns;no payload owner is retained.
  void (*after_append)(void *,const ResourceBlockSourceReceipt &,const ResourceBlockAppendAdmission &,
      const std::vector<ResourcePackBlock> &,bool success) noexcept{};
};
} // namespace cutum
