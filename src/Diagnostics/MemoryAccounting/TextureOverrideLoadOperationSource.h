#pragma once
#include "ResourcePacks/TextureOverrideSource.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideSourceEnvelope.h"
#include "Core/Memory/NameStorageSource.h"
#include <exception>

namespace cutum
{
enum class TextureOverrideLoadStep { Scan, JsonWindow, JsonConversion, YamlPrefix };
struct TextureOverrideLoadAdmission
{
  TextureOverrideLoadStep step{};
  size_t path_units{},filesystem_source{},stream_source{},json_source{},conversion_source{},empty_map_source{};
  size_t bytes{},lines{},commas{},compound{};
  bool supported{},overflow{};
};
struct TextureOverrideLoadOperationConsumer
{
  void *context{};
  void (*before)(void *,const TextureOverrideLoadAdmission &) noexcept{};
  void (*after)(void *,const TextureOverrideLoadAdmission &,bool) noexcept{};
  void (*complete)(void *,bool,bool) noexcept{};
};
// Borrowed same-call source only. The existing JSON/YAML counters remain the
// producers; this owns no input, DOM, result map, callback history or file.
class TextureOverrideLoadOperationSource
{
  TextureOverrideSourceReceipt &out;
  const TextureOverrideSourceReceipt entry;
  const TextureOverrideLoadOperationConsumer *consumer{};
  NameStorageEnvelope math{0,true,false};
  TextureOverrideLoadAdmission last;
  size_t path{},filesystem{},stream{},empty{};
  int exceptions{};
  unsigned expected{};bool in_phase{};
  size_t Add(size_t a,size_t b) noexcept
  {NameStorageEnvelope n{a,math.supported,false};NameStorageAdd(n,b);math.supported=math.supported&&n.supported;math.overflow=math.overflow||n.overflow;return n.requested;}
  void After(bool success) noexcept
  {if(in_phase&&consumer&&consumer->after)consumer->after(consumer->context,last,success);in_phase=false;}
  void Before(TextureOverrideLoadStep step,size_t json,size_t conversion,size_t bytes,size_t lines,size_t commas,
      bool supported,bool overflow) noexcept
  {
    if(in_phase&&last.step!=step)After(true);
    math.supported=math.supported&&supported;math.overflow=math.overflow||overflow;
    TextureOverrideLoadAdmission a;a.step=step;a.path_units=path;a.filesystem_source=filesystem;a.stream_source=stream;
    a.json_source=json;a.conversion_source=conversion;a.empty_map_source=empty;a.bytes=bytes;a.lines=lines;a.commas=commas;
    a.compound=Add(Add(filesystem,stream),Add(empty,Add(json,conversion)));
    a.supported=math.supported&&!math.overflow;a.overflow=math.overflow;if(!a.supported)a.compound=0;
    last=a;in_phase=true;if(consumer&&consumer->before)consumer->before(consumer->context,a);
  }
public:
  TextureOverrideLoadOperationSource(const std::filesystem::path &root,TextureOverrideSourceReceipt &receipt,
      const TextureOverrideLoadOperationConsumer *input) noexcept:out(receipt),entry(receipt),consumer(input),exceptions(std::uncaught_exceptions())
  {
    constexpr size_t filename=std::max(sizeof("texture_overrides.json"),sizeof("texture_overrides.yaml"))-1;
    path=Add(root.native().size(),1+filename);
    const auto fs=BoundCatalogFilesystemSource({path,0,0,false});filesystem=fs.combined_heap_upper;
    const auto zero=BoundTextureOverrideConversion(0,0);empty=zero.requested_heap_upper;
    math.supported=fs.supported&&zero.supported;math.overflow=math.overflow||fs.overflow||zero.overflow;
    const auto chars=Add(path,32);
    if(chars>SIZE_MAX/64){math.overflow=true;math.supported=false;stream=0;}else stream=Add(16384,chars*64);
    Before(TextureOverrideLoadStep::Scan,0,0,0,0,0,true,false); // Before paths/exists/result/stream.
  }
  ~TextureOverrideLoadOperationSource() noexcept
  {
    bool known=math.supported&&!math.overflow&&out.supported&&!out.overflow&&entry.supported&&!entry.overflow&&
      std::uncaught_exceptions()==exceptions&&out.json_files>=entry.json_files&&out.yaml_files>=entry.yaml_files;
    if(known){const auto j=out.json_files-entry.json_files,y=out.yaml_files-entry.yaml_files;
      known=expected==0?j==0&&y==0:expected==1?j==1&&y==0:j==0&&y==1;}
    After(known);if(consumer&&consumer->complete)consumer->complete(consumer->context,known,math.overflow||out.overflow);
  }
  void ExpectJson() noexcept {expected=1;}
  void ExpectYaml() noexcept {expected=2;}
  static void BeforeJsonWindow(void *context,const CatalogJsonSourceShape &shape) noexcept
  {
    auto &source=*static_cast<TextureOverrideLoadOperationSource *>(context);
    source.Before(TextureOverrideLoadStep::JsonWindow,shape.requested_heap_upper,0,shape.bytes,0,0,shape.model_supported,shape.overflow);
  }
  void Published(const TextureOverrideSourceReceipt &current,bool json,size_t bytes,size_t lines,size_t commas,bool completed) noexcept
  {
    if(json&&!completed)return;
    bool known=current.supported&&current.conversion_source_sum>=entry.conversion_source_sum&&current.parser_source_sum>=entry.parser_source_sum;
    const size_t conversion=known?current.conversion_source_sum-entry.conversion_source_sum:0;
    const size_t parser=known?current.parser_source_sum-entry.parser_source_sum:0;
    Before(json?TextureOverrideLoadStep::JsonConversion:TextureOverrideLoadStep::YamlPrefix,parser,conversion,bytes,lines,commas,known,current.overflow);
  }
};
} // namespace cutum
