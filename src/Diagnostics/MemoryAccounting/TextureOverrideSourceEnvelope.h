#pragma once
#include "Diagnostics/MemoryAccounting/CatalogCandidateSourceEnvelope.h"
#include "ResourcePacks/TextureOverrides.h"
#include <string_view>
#include <locale>
namespace cutum
{
struct TextureOverrideYamlInput {
  size_t bytes{},lines{1},commas{};bool overflow{};
  void Admit(char c) noexcept {
    detail::CandidateAdd(bytes,1,overflow);
    if(c=='\n')detail::CandidateAdd(lines,1,overflow);
    if(c==',')detail::CandidateAdd(commas,1,overflow);
  }
};
inline TextureOverrideYamlInput MeasureTextureOverrideYamlInput(std::string_view source)
{
  TextureOverrideYamlInput out;for(char c:source)out.Admit(c);return out;
}
// New conversion result and scratch only;borrowed DOM/istream backing/file
// buffer/prior versions are separate composition terms. Current MSVC Release.
inline CatalogCandidateEnvelope BoundTextureOverrideConversion(size_t elements,size_t text,bool overflow=false)
{
  CatalogCandidateEnvelope out;out.overflow=overflow;
  const auto add=[&](size_t a,size_t b){detail::CandidateAdd(a,b,out.overflow);return a;};
  const auto mul=[&](size_t a,size_t b){if(b && a>SIZE_MAX/b){out.overflow=true;return SIZE_MAX;}return a*b;};
  size_t cells=0;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  out.supported=true;
  cells=4*sizeof(TextureFaceOverride)+4*8*sizeof(int)+
    sizeof(std::_List_node<TextureOverrideMap::value_type,void*>)+16*2*sizeof(void*)+8*39+256;
#endif
  out.requested_heap_upper=add(add(16384,mul(elements,cells)),mul(text,64));return out;
}
inline CatalogCandidateEnvelope BoundTextureOverrideJsonSource(const CatalogCandidateInput &input)
{return BoundTextureOverrideConversion(input.values,input.text_bytes,input.overflow);}
inline CatalogCandidateEnvelope BoundTextureOverrideYamlCounterSource() noexcept
{
  CatalogCandidateEnvelope out;
#if defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION == 145 && (_MSVC_STL_UPDATE == 202604L || _MSVC_STL_UPDATE == 202609L) && _ITERATOR_DEBUG_LEVEL == 0
  // Pinned MSVC streambuf ctor owns new locale; the counter has NO get-area
  // or other heap owner. Filebuf/borrowed stream/CRT/provider terms separate.
  out.supported=true;out.requested_heap_upper=sizeof(std::locale)+39;
#endif
  return out;
}
inline CatalogCandidateEnvelope BoundTextureOverrideYamlSource(const TextureOverrideYamlInput &input)
{
  auto n=input.lines;bool overflow=input.overflow;detail::CandidateAdd(n,input.commas,overflow);detail::CandidateAdd(n,1,overflow);
  auto out=BoundTextureOverrideConversion(n,input.bytes,overflow);
  const auto counter=BoundTextureOverrideYamlCounterSource();out.supported=out.supported&&counter.supported;
  detail::CandidateAdd(out.requested_heap_upper,counter.requested_heap_upper,out.overflow);
  return out;
}
}
