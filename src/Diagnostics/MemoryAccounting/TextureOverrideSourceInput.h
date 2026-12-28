#pragma once
#include "ResourcePacks/TextureOverrideSource.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideSourceEnvelope.h"
#include <istream>
#include <streambuf>

namespace cutum::detail
{
// Same-call source state. Current file REPLACES one contribution against a
// fixed entry receipt; it never recursively sums per-character prefix bounds.
class TextureOverrideFileSource
{
  TextureOverrideSourceReceipt &Out;
  const TextureOverrideSourceReceipt Entry;
  const TextureOverrideSourceObserver *Observer;
  bool Json;
  bool Valid{true};
public:
  TextureOverrideYamlInput Yaml;
  TextureOverrideFileSource(TextureOverrideSourceReceipt &out,bool json,
      const TextureOverrideSourceObserver *observer=nullptr) noexcept
      :Out(out),Entry(out),Observer(observer),Json(json)
  {
    if(Json)Publish(0,0,BoundTextureOverrideConversion(0,0),false);
    else Publish(0,0,BoundTextureOverrideYamlSource(Yaml),false);
  }
  TextureOverrideFileSource(const TextureOverrideFileSource &)=delete;
  TextureOverrideFileSource &operator=(const TextureOverrideFileSource &)=delete;
  void Publish(size_t bytes,size_t parser,const CatalogCandidateEnvelope &bound,bool completed) noexcept
  {
    Out=Entry;Out.complete=false;
    CandidateAdd(Json?Out.json_files:Out.yaml_files,1,Out.overflow);
    CandidateAdd(Out.logical_bytes,bytes,Out.overflow);
    CandidateAdd(Out.parser_source_sum,parser,Out.overflow);
    CandidateAdd(Out.conversion_source_sum,bound.requested_heap_upper,Out.overflow);
    Out.largest_input=std::max(Out.largest_input,bytes);
    Out.supported=Out.supported&&Valid&&bound.supported;Out.overflow=Out.overflow||bound.overflow;
    if(Observer&&Observer->before_allocation)
      Observer->before_allocation(Observer->context,Out,Json,bytes,Json?0:Yaml.lines,Json?0:Yaml.commas,completed);
  }
  void JsonCompleted(const CatalogJsonSourceShape &input) noexcept
  {
    bool overflow=input.overflow;size_t values=input.bytes;CandidateAdd(values,1,overflow);
    auto bound=BoundTextureOverrideJsonSource({values,input.bytes,overflow});
    bound.supported=bound.supported&&input.success&&input.model_supported&&input.kind==CatalogJsonKind::Overrides;
    Publish(input.bytes,input.requested_heap_upper,bound,true);
  }
  void YamlPeek(char value) noexcept
  {
    Yaml.Admit(value);Publish(Yaml.bytes,0,BoundTextureOverrideYamlSource(Yaml),false);
  }
  void Invalidate() noexcept {Valid=false;Out.supported=false;Out.complete=false;}
};

// No get-area: EVERY first source character delivery is gated by underflow.
// A pending lookahead is idempotent until actual uflow consumption. No file
// replay, whole-file copy, private STL layout access or owning input mirror.
class CountedTextureOverrideYamlBuffer final:public std::streambuf
{
  std::streambuf *Source;
  TextureOverrideFileSource &Input;
  int_type Pending{traits_type::eof()};
  bool HasPending{};
protected:
  int_type underflow() override
  {
    if(!HasPending){
      Pending=Source->sgetc();HasPending=true;
      if(!traits_type::eq_int_type(Pending,traits_type::eof()))Input.YamlPeek(traits_type::to_char_type(Pending));
    }
    return Pending;
  }
  int_type uflow() override
  {
    const auto expected=underflow();
    if(traits_type::eq_int_type(expected,traits_type::eof()))return expected;
    const auto consumed=Source->sbumpc();HasPending=false;
    if(!traits_type::eq_int_type(consumed,expected))Input.Invalidate();
    return consumed;
  }
public:
  CountedTextureOverrideYamlBuffer(std::streambuf *source,TextureOverrideFileSource &input)
      :Source(source),Input(input) {}
  CountedTextureOverrideYamlBuffer(const CountedTextureOverrideYamlBuffer &)=delete;
  CountedTextureOverrideYamlBuffer &operator=(const CountedTextureOverrideYamlBuffer &)=delete;
#if defined(_MSVC_STL_VERSION)
  // MSVC sentry locks its current buffer; preserve the real filebuf lock.
  void _Lock() override {Source->_Lock();}
  void _Unlock() override {Source->_Unlock();}
#endif
};
class ScopedTextureOverrideYamlBuffer
{
  std::istream &Stream;
  std::streambuf *Original;
  TextureOverrideFileSource &Input;
public:
  ScopedTextureOverrideYamlBuffer(std::istream &stream,std::streambuf *counted,
      TextureOverrideFileSource &input):Stream(stream),Original(stream.rdbuf()),Input(input)
  {
    // basic_ios::rdbuf clears entry flags as well as final flags. Keep the
    // same state before the parser; nonfresh input is an unsupported profile.
    const auto state=Stream.rdstate();Stream.rdbuf(counted);Stream.clear(state);
    if(state!=std::ios::goodbit)Input.Invalidate();
  }
  ScopedTextureOverrideYamlBuffer(const ScopedTextureOverrideYamlBuffer &)=delete;
  ScopedTextureOverrideYamlBuffer &operator=(const ScopedTextureOverrideYamlBuffer &)=delete;
  ~ScopedTextureOverrideYamlBuffer() noexcept
  {
    // Only the ordinary private loader's default-exception-mask stream is
    // wrapped. basic_ios::rdbuf setter clears state; restore produced flags.
    const auto state=Stream.rdstate();if(Stream.bad())Input.Invalidate();
    Stream.rdbuf(Original);Stream.clear(state);
  }
};
} // namespace cutum::detail
