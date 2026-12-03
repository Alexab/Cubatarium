#pragma once
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include "WorldGen/Core/PlaceholderSourceEnvelope.h"
#include <exception>
namespace cutum
{
// Stack-only source for ONE actual atlas pass. The maps/strings remain owned
// by the ordinary caller. Only current shapes and transferred child totals
// survive to the next phase; no previous local peak is an input.
struct MergeAtlasSourceFrame
{
  using Owners=std::unordered_map<std::string,const ResourcePackManifest *>;
  using Memo=std::unordered_map<std::string,bool>;
  MutableMergeRebuildSource *source{};
  size_t pass{},face{},owners{},memo{},owner_text{},memo_text{},raw{},resolved{},key{};
  MergeAtlasAdmission last;
  bool open{},finished{};
  explicit MergeAtlasSourceFrame(MutableMergeRebuildSource *input) noexcept
  {if(input&&input->purpose==MutableMergeRebuildSource::Purpose::Rebuild){source=input;pass=source->BeginAtlasPass();}}
  ~MergeAtlasSourceFrame() noexcept {if(source&&!finished){After(false);source->EndAtlasPass(false);}}
  size_t Add(size_t a,size_t b) noexcept {return source?source->Add(a,b):0;}
  size_t Text(const std::string &value) noexcept {return source?source->TextNow(value):0;}
  size_t Fresh(size_t length) noexcept
  {
    if(!source)return 0;NameStorageSourceLayout layout;layout.string_sso=15;layout.string_max=std::string{}.max_size();
    return NameStorageStringGrowth(15,length,layout,source->math);
  }
  MergeAtlasAdmission Before(MergeAtlasStep step,size_t additional=0,size_t filesystem=0,
      const PlaceholderOperationAdmission *entry=nullptr,bool supported=true,bool overflow=false) noexcept
  {
    if(!source)return {};
    MergeAtlasAdmission out;out.step=step;out.pass=pass;out.face=face;out.owners=Add(owners,owner_text);out.memo=Add(memo,memo_text);
    out.raw_text=raw;out.resolved_text=resolved;out.key_text=key;out.additional=additional;out.filesystem=filesystem;
    out.local_compound=0;for(auto n:{out.owners,out.memo,raw,resolved,key,filesystem,additional})out.local_compound=Add(out.local_compound,n);
    out.supported=supported;out.overflow=overflow;last=source->BeforeAtlas(out,entry);open=true;return last;
  }
  void After(bool success) noexcept {if(source&&open)source->AfterAtlas(last,success);open=false;}
  void BeforeContainers() noexcept
  {if(source)Before(MergeAtlasStep::Containers,Add(source->Hash<Owners>(0,8),source->Hash<Memo>(0,8)));}
  void Containers(const Owners &a,const Memo &b) noexcept
  {if(source){owners=source->HashNow(a);memo=source->HashNow(b);After(true);}}
  bool BeforeOwner(const Owners &map,const std::string &id) noexcept
  {
    if(!source)return false;const bool fresh=map.find(id)==map.end();size_t added=0;
    if(fresh){added=Add(source->Buffer(1,MutableMergeRebuildSource::NodeWidth<Owners>()),Fresh(id.size()));
      const auto next=source->NextBuckets(map.bucket_count(),Add(map.size(),1),map.max_load_factor());if(next>map.bucket_count())added=Add(added,source->Buffer(next,2*sizeof(void*)));}
    Before(MergeAtlasStep::OwnerInsert,added);return fresh;
  }
  void Owner(const Owners &map,const std::string &id,bool fresh) noexcept
  {if(source){if(fresh)owner_text=Add(owner_text,Text(map.find(id)->first));owners=source->HashNow(map);After(true);}}
  struct FaceScope
  {
    MergeAtlasSourceFrame &frame;
    explicit FaceScope(MergeAtlasSourceFrame &value,size_t index) noexcept:frame(value){frame.face=index;frame.raw=frame.resolved=frame.key=0;}
    ~FaceScope() noexcept {frame.After(false);frame.raw=frame.resolved=frame.key=0;}
  };
  void BeforeRaw(const std::string &value) noexcept {Before(MergeAtlasStep::RawCopy,Fresh(value.size()));}
  void Raw(const std::string &value) noexcept {raw=Text(value);After(true);}
  struct LookupScope
  {
    MergeAtlasSourceFrame &frame;explicit LookupScope(MergeAtlasSourceFrame &value) noexcept:frame(value){}
    ~LookupScope() noexcept {frame.After(false);frame.key=0;}
  };
  void BeforeKey(size_t length) noexcept {Before(MergeAtlasStep::LookupKey,Fresh(length));}
  void Key(const std::string &value) noexcept {key=Text(value);After(true);}
  void BeforeFile(const ResourcePackManifest &pack,const std::string &stem) noexcept
  {
    if(!source)return;const auto path=Add(Add(pack.Root.native().size(),16),Add(stem.size(),4));
    const auto fs=BoundCatalogFilesystemSource({path,0,pack.Id.size(),false});Before(MergeAtlasStep::FileExists,0,fs.combined_heap_upper,nullptr,fs.supported,fs.overflow);
  }
  void BeforeMemo(const Memo &map,const std::string &value) noexcept
  {
    if(!source)return;size_t added=Add(source->Buffer(1,MutableMergeRebuildSource::NodeWidth<Memo>()),Fresh(value.size()));
    const auto next=source->NextBuckets(map.bucket_count(),Add(map.size(),1),map.max_load_factor());
    if(next>map.bucket_count())added=Add(added,source->Buffer(next,2*sizeof(void*)));Before(MergeAtlasStep::MemoInsert,added);
  }
  void MemoInserted(const Memo &map,const std::string &value,bool inserted) noexcept
  {if(source){if(inserted)memo_text=Add(memo_text,Text(map.find(value)->first));memo=source->HashNow(map);After(true);}}
  void BeforeReturn(size_t length) noexcept {Before(MergeAtlasStep::ResolvedReturn,Fresh(length));}
  void Returned(const std::string &value) noexcept {resolved=Text(value);After(true);}
  template<class Entry>void BeforeAssign(const Entry &entry,size_t index,const std::string &value,bool move=false) noexcept
  {Before(MergeAtlasStep::StemAssign,source&&!move?source->AddedText(&entry.Stems[index],value):0);}
  void BeforeWarning(const std::string &name,const std::string &owner,const std::string &value) noexcept
  {if(source)Before(MergeAtlasStep::Warning,Add(16384,source->Mul(Add(Add(name.size(),owner.size()),Add(value.size(),128)),64)));}
  static void PlaceholderBefore(void *ctx,const PlaceholderOperationAdmission &entry) noexcept
  {
    auto &frame=*static_cast<MergeAtlasSourceFrame *>(ctx);const auto bound=BoundPlaceholderSource(ReadPlaceholderSourceInput(entry.entry),entry.block_name_bytes,entry.tile_size);
    frame.Before(MergeAtlasStep::Placeholder,bound.requested_heap_upper,0,&entry,bound.supported,bound.overflow);
  }
  static void PlaceholderAfter(void *ctx,const PlaceholderOperationAdmission &entry,bool success,const PlaceholderRetainedSourceSnapshot &after) noexcept
  {
    auto &frame=*static_cast<MergeAtlasSourceFrame *>(ctx);
    size_t current=0;uintptr_t identity=0;uint64_t generation=0;
    if(frame.source)frame.source->CacheDomain(&current,nullptr,&identity,&generation);
    frame.last.cache_after_payload=after.Qualified();frame.last.cache_after_generation=after.generation;
    const bool joined=after.known&&!after.overflow&&entry.entry.generation!=UINT64_MAX&&after.generation==entry.entry.generation+1&&
      identity==entry.owner_identity&&generation==after.generation&&current==after.Qualified();
    frame.After(success&&joined);
  }
  PlaceholderOperationConsumer Consumer() noexcept {return {this,PlaceholderBefore,PlaceholderAfter};}
  void Finish() noexcept {if(source){After(true);source->EndAtlasPass(true);}finished=true;}
};
} // namespace cutum
