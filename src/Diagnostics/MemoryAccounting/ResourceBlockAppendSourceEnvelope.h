#pragma once
#include "ResourcePacks/ResourceBlockSource.h"
#include "Diagnostics/MemoryAccounting/CatalogCandidateSourceEnvelope.h"

namespace cutum
{
// Additional ordinary-new requests during actual append only. Existing block
// array/payload and incoming parsed payload remain separate live source terms.
inline CatalogCandidateEnvelope BoundResourceBlockAppend(size_t size,size_t capacity,
    const CatalogCandidateEnvelope &prior_payload)
{
  CatalogCandidateEnvelope result;result.supported=prior_payload.supported;result.overflow=prior_payload.overflow;
  const auto add=[&](size_t a,size_t b){detail::CandidateAdd(a,b,result.overflow);return a;};
  const auto mul=[&](size_t a,size_t b){if(b && a>SIZE_MAX/b){result.overflow=true;return SIZE_MAX;}return a*b;};
  if(size>capacity){result.overflow=true;return result;}
  size_t array=0;
  if(size==capacity){const auto next=std::max(add(size,1),add(capacity,capacity/2));array=add(mul(next,sizeof(ResourcePackBlock)),39);}
  result.requested_heap_upper=add(add(16384,array),mul(prior_payload.requested_heap_upper,2));
  return result;
}
inline constexpr bool ResourceBlockAppendModelSupported() noexcept
{
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION == 145 && (_MSVC_STL_UPDATE == 202604L || _MSVC_STL_UPDATE == 202609L) && _ITERATOR_DEBUG_LEVEL == 0 && !_HAS_CXX20
  return true;
#else
  return false;
#endif
}
// Retained-subset source: successfully parsed/adopted default row children
// were all live during this same C_i conversion. Pure move/copy in the pinned
// local loader preserves/reduces text/vector capacity and preserves hash
// buckets. Thus R_i<=C_i. This is not a previous Append peak or an owner tag.
inline CatalogCandidateEnvelope BoundResourceBlockRetainedRowSource(const CatalogJsonSourceShape &input)
{
  bool overflow=input.overflow;size_t values=input.bytes;detail::CandidateAdd(values,1,overflow);
  auto out=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{values,input.bytes,overflow});
  out.supported=out.supported&&input.success&&input.model_supported&&input.kind==CatalogJsonKind::ResourceBlocks&&ResourceBlockAppendModelSupported();
  return out;
}
} // namespace cutum
