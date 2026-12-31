#pragma once
#include "ResourcePacks/ResourceBlockSource.h"
#include "ResourcePacks/ResourcePack.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockAppendSourceEnvelope.h"
#include "Core/Memory/StlSourceStorage.h"
#include <type_traits>

namespace cutum
{
enum class ResourceBlockLoadStep { Scan, JsonWindow, Conversion, Append };
struct ResourceBlockLoadOperationAdmission
{
  ResourceBlockLoadStep step{};
  size_t path_units{},filesystem_source{},stream_source{},loaded_array{},loaded_children{};
  size_t json_source{},incoming_source{},append_additional{},read_bytes{},additional{},compound{};
  bool supported{},overflow{};
};
struct ResourceBlockLoadOperationConsumer
{
  void *context{};
  void (*before)(void *,const ResourceBlockLoadOperationAdmission &) noexcept{};
  void (*after)(void *,const ResourceBlockLoadOperationAdmission &,bool) noexcept{};
  void (*complete)(void *,bool,bool) noexcept{};
};
// One loader, one current returned vector and one current JSON document. The
// default stream/filesystem source profile is the already accepted C05
// ordinary-new profile. Provider/kernel/CRT internal bytes stay in E12.
class ResourceBlockLoadOperationSource
{
  const ResourceBlockLoadOperationConsumer *consumer{};
  NameStorageEnvelope math{0,ResourceBlockAppendModelSupported(),false};
  ResourceBlockLoadOperationAdmission last;
  size_t path{},filesystem{},stream{};
  bool in_phase{},finished{},valid{true};
  size_t Add(size_t a,size_t b) noexcept
  {NameStorageEnvelope n{a,math.supported,false};NameStorageAdd(n,b);math.supported=math.supported&&n.supported;math.overflow=math.overflow||n.overflow;return n.requested;}
public:
  ResourceBlockLoadOperationSource(const ResourcePackManifest &manifest,const ResourceBlockLoadOperationConsumer *input) noexcept:consumer(input)
  {
    size_t filename=0;
#if defined(_WIN64) && defined(_MSVC_STL_VERSION)
    filename=std::extent_v<decltype(__std_fs_find_data::_File_name)>;
#else
    math.supported=false;
#endif
    // Root/blocks plus separator/current ABI-bounded find-data name. This is
    // not an arbitrary asset cap or a filesystem rescan/second file read.
    path=Add(Add(manifest.Root.native().size(),8),filename);
    const auto fs=BoundCatalogFilesystemSource({path,0,manifest.Id.size(),false});
    math.supported=math.supported&&fs.supported;math.overflow=math.overflow||fs.overflow;filesystem=fs.combined_heap_upper;
    const auto chars=Add(path,32);
    stream=Add(16384,NameStorageBufferRequest(chars,64,math));
  }
  ~ResourceBlockLoadOperationSource() noexcept
  {
    if(!finished){After(false);if(consumer&&consumer->complete)consumer->complete(consumer->context,false,math.overflow);}
  }
  ResourceBlockLoadOperationAdmission Before(ResourceBlockLoadStep step,const ResourceBlockLoadedRowsSource &loaded,
      const CatalogJsonSourceShape *json=nullptr,const CatalogCandidateEnvelope *candidate=nullptr,
      const ResourceBlockAppendAdmission *append=nullptr) noexcept
  {
    ResourceBlockLoadOperationAdmission a;a.step=step;a.path_units=path;a.filesystem_source=filesystem;a.stream_source=stream;
    math.supported=math.supported&&loaded.supported;math.overflow=math.overflow||loaded.overflow;
    a.loaded_array=NameStorageBufferRequest(loaded.capacity,sizeof(ResourcePackBlock),math);a.loaded_children=loaded.children_upper;
    if(json){math.supported=math.supported&&json->model_supported;math.overflow=math.overflow||json->overflow;a.json_source=json->requested_heap_upper;a.read_bytes=json->bytes;}
    if(candidate){math.supported=math.supported&&candidate->supported;math.overflow=math.overflow||candidate->overflow;a.incoming_source=candidate->requested_heap_upper;}
    size_t payload=Add(a.loaded_array,a.loaded_children);
    if(append)
    {
      math.supported=math.supported&&append->supported;math.overflow=math.overflow||append->overflow;
      a.incoming_source=append->incoming_source_upper;a.append_additional=append->additional_upper;payload=append->compound_upper;
    }
    else payload=Add(payload,a.incoming_source);
    a.additional=Add(a.json_source,Add(a.incoming_source,a.append_additional));
    a.compound=Add(Add(filesystem,stream),Add(payload,a.json_source));
    a.supported=valid&&math.supported&&!math.overflow;a.overflow=math.overflow;
    if(!a.supported)a.additional=a.compound=0;
    last=a;in_phase=true;
    if(consumer&&consumer->before)consumer->before(consumer->context,a);
    return a;
  }
  void After(bool success) noexcept
  {
    if(!in_phase)return;
    if(consumer&&consumer->after)consumer->after(consumer->context,last,success);
    in_phase=false;if(!success)valid=false;
  }
  void Complete(const ResourceBlockLoadedRowsSource &loaded,const ResourceBlockSourceReceipt &receipt) noexcept
  {
    After(true);finished=true;
    const bool known=valid&&math.supported&&!math.overflow&&loaded.supported&&!loaded.overflow&&receipt.supported&&!receipt.overflow&&!receipt.append_overflow;
    if(consumer&&consumer->complete)consumer->complete(consumer->context,known,math.overflow||loaded.overflow||receipt.overflow||receipt.append_overflow);
  }
};
} // namespace cutum
