#pragma once
#include "Diagnostics/MemoryAccounting/CatalogStorageCensus.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockAppendSourceEnvelope.h"
namespace cutum
{
// Temporary inspection is outside append observation. No clone of old blocks.
inline CatalogCandidateEnvelope MeasureResourceBlockPayload(
    const std::vector<ResourcePackBlock> &blocks)
{
  detail::CatalogStorageInspector inspector;
  for(const auto &block:blocks){inspector.Definition(block.Definition);for(const auto &s:block.TextureStems)inspector.Text(s);}
  const auto &c=inspector.Result;CatalogCandidateEnvelope result;result.supported=c.unordered_model_supported;result.overflow=c.overflow;
  const auto add=[&](size_t n){detail::CandidateAdd(result.requested_heap_upper,n,result.overflow);};
  add(c.known_storage_bytes);add(c.msvc_unordered_extra_bytes);
  size_t backings=c.strings;detail::CandidateAdd(backings,c.vector_allocations,result.overflow);detail::CandidateAdd(backings,c.tables,result.overflow);
  if(backings>SIZE_MAX/39){result.overflow=true;result.requested_heap_upper=SIZE_MAX;}else add(backings*39);
  return result;
}
} // namespace cutum
