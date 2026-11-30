#pragma once
#include <cstddef>

namespace cutum
{
// One fixed receipt for the last ordinary override-file phase. No file/DOM/map
// owner, callback or source history retained. Current mutable Merge remains0.
struct TextureOverrideSourceReceipt
{
  size_t json_files{},yaml_files{},logical_bytes{},parser_source_sum{},conversion_source_sum{},largest_input{};
  bool supported{true},overflow{},complete{};
  void Append(const TextureOverrideSourceReceipt &source) noexcept;
  size_t QualifiedConversionSourceSum() const noexcept
  {return supported&&!overflow?conversion_source_sum:0;}
};
struct TextureOverrideSourceObserver
{
  void *context{};
  // Borrowed and never retained. Prefix is published before first return of
  // the next source character and before conversion/parser result constructors.
  void (*before_allocation)(void *,const TextureOverrideSourceReceipt &,bool json,
      size_t bytes,size_t lines,size_t commas,bool completed) noexcept{};
};
} // namespace cutum
