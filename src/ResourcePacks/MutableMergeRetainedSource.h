#pragma once
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "WorldGen/Core/MergePendingBlockSource.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace cutum
{
// Same-call borrowed source model, not an allocator observer. Every read is a
// typed input/current KNOWN component before its next mutation. No heap, TLS,
// retained callback, final census, parser peak or history of old certificates.
struct MutableMergeRebuildSource
{
  using Registry=UBlockMergeRegistry;
  using Entry=Registry::MergedEntry;
  using Overlay=std::pair<BlockDefinition,std::array<std::string,6>>;
  using Certificate=MutableMergeSourceCertificate;
  enum class Purpose { Rebuild, Mutation };
  Registry &owner;Purpose purpose;Certificate::Kind publish_kind;
  NameStorageEnvelope math{0,Supported(),false};
  bool known{};uint64_t generation{};
  size_t packs{},keep{},block_shape{},block_keys{},block_rows{};
  size_t names_shape{},names_text{},ids_shape{},ids_text{},descs_array{},descs_children{};
  size_t rows{},bindings{};
  size_t overlay_array{},overlay_children{},overlay_copy_children{},removed_shape{},removed_text{};
  bool block_phase{},definition_phase{},override_phase{},atlas_phase{},binding_phase{};

  static constexpr bool Supported() noexcept
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION==145 && _MSVC_STL_UPDATE==202604L && _ITERATOR_DEBUG_LEVEL==0 && !_HAS_CXX20
    return true;
#else
    return false;
#endif
  }
  size_t Add(size_t a,size_t b) noexcept {NameStorageEnvelope n{a,math.supported,false};NameStorageAdd(n,b);Merge(n);return n.requested;}
  size_t Mul(size_t n,size_t width) noexcept {if(width&&n>SIZE_MAX/width){math.overflow=true;math.supported=false;return SIZE_MAX;}return n*width;}
  size_t Buffer(size_t n,size_t width) noexcept {const auto v=NameStorageBufferRequest(n,width,math);return v;}
  void Merge(const NameStorageEnvelope &v) noexcept {math.supported=math.supported&&v.supported;math.overflow=math.overflow||v.overflow;}
  void Replace(size_t &total,size_t old,size_t next) noexcept {if(old>total){math.supported=false;return;}total=Add(total-old,next);}
  template<class Text> size_t TextNow(const Text &text) noexcept {StlSourceStorage out;out.Text(text);Merge(out.bytes);return out.bytes.requested;}
  template<class Text> size_t TextCopy(const Text *old,const Text &input) noexcept
  {
    // xstring::_Calculate_growth(length,oldCapacity,maxSize), BEFORE assign.
    // Retaining the old external buffer for a shorter assignment is real
    // capacity retention, not old parser/operation-peak multiplication.
    using Char=typename Text::value_type;
    const size_t sso=16/sizeof(Char)-1;
    const size_t cap=old?old->capacity():sso,n=input.size(),max=input.max_size();
    if(n>max||cap>max){math.supported=false;return 0;}
    if(n<=cap)return old?TextNow(*old):0;
    const size_t masked=n|sso,geometric=cap>max-cap/2?max:cap+cap/2;
    const size_t next=masked>max?max:std::max(masked,geometric);
    if(next==SIZE_MAX){math.supported=false;math.overflow=true;return SIZE_MAX;}
    return Buffer(next+1,sizeof(Char));
  }
  template<class Vector> size_t ArrayCopy(const Vector *old,const Vector &input) noexcept
  {
    // vector::_Assign_counted_range calls _Clear_and_reserve_geometric.
    const size_t cap=old?old->capacity():0,n=input.size(),max=input.max_size();
    const size_t next=n<=cap?cap:cap>max-cap/2?max:std::max(n,cap+cap/2);
    return Buffer(next,sizeof(typename Vector::value_type));
  }
  template<class Table> size_t Hash(size_t count,size_t buckets) noexcept
  {
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL==0
    using Node=std::_List_node<typename Table::value_type,void*>;
    // Individual node requests; only the bucket vector is contiguous.
    const auto node=Buffer(1,sizeof(Node));return Add(Mul(Add(count,1),node),Buffer(buckets,2*sizeof(void*)));
#else
    math.supported=false;return 0;
#endif
  }
  template<class Table> size_t HashNow(const Table &table) noexcept {return Hash<Table>(table.size(),table.bucket_count());}
  size_t NextBuckets(size_t buckets,size_t next,float load=1.0f) noexcept
  {
    // xhash::_Min_load_factor_buckets uses ceilf(float(size)); retain that
    // source operation rather than silently assuming an exact integer cast.
    if(load!=1.0f){math.supported=false;return 0;}
    const float f=std::ceil(static_cast<float>(next));
    if(!std::isfinite(f)||f>=static_cast<float>(SIZE_MAX)){math.supported=false;return 0;}
    const size_t minimum=std::max(size_t{8},static_cast<size_t>(f));
    if(minimum>buckets){if(buckets<512&&buckets<=SIZE_MAX/8&&buckets*8>=minimum)buckets*=8;
      else{buckets=8;while(buckets<minimum){if(buckets>SIZE_MAX/2){math.supported=false;math.overflow=true;return 0;}buckets*=2;}}}
    return buckets;
  }
  template<class Table> size_t HashNext(const Table &table,size_t next) noexcept
  {return Hash<Table>(next,NextBuckets(table.bucket_count(),next,table.max_load_factor()));}
  template<class Vector> size_t TextVectorNow(const Vector &input) noexcept
  {size_t n=Buffer(input.capacity(),sizeof(typename Vector::value_type));for(const auto &v:input)n=Add(n,TextNow(v));return n;}
  template<class Vector> size_t TextVectorCopy(const Vector *old,const Vector &input) noexcept
  {size_t n=ArrayCopy(old,input);const bool reuse=old&&input.size()<=old->capacity();
    for(size_t i=0;i<input.size();++i)n=Add(n,TextCopy(reuse&&i<old->size()?&(*old)[i]:nullptr,input[i]));return n;}
  size_t DefinitionNow(const BlockDefinition &d) noexcept
  {size_t n=Add(TextNow(d.Name),TextNow(d.DisplayName));n=Add(n,TextVectorNow(d.Types));n=Add(n,HashNow(d.DigGroups));for(const auto &e:d.DigGroups)n=Add(n,TextNow(e.first));return n;}
  size_t DefinitionCopy(const BlockDefinition *old,const BlockDefinition &d) noexcept
  {
    size_t n=Add(TextCopy(old?&old->Name:nullptr,d.Name),TextCopy(old?&old->DisplayName:nullptr,d.DisplayName));
    n=Add(n,TextVectorCopy(old?&old->Types:nullptr,d.Types));
    n=Add(n,Hash<decltype(d.DigGroups)>(d.DigGroups.size(),NextBuckets(old?old->DigGroups.bucket_count():size_t{8},d.DigGroups.size(),d.DigGroups.max_load_factor())));
    // _List assignment may reuse old key buffers irrespective of key identity.
    // This is a conservative retained-capacity SUBSET allowance: old external
    // key buffers once plus fresh source-key copies once, no old node history.
    if(old)for(const auto &e:old->DigGroups)n=Add(n,TextNow(e.first));
    for(const auto &e:d.DigGroups)n=Add(n,TextCopy<std::string>(nullptr,e.first));return n;
  }
  size_t RowNow(const Entry &e) noexcept
  {size_t n=Add(DefinitionNow(e.Definition),TextNow(e.OwnerPackId));for(const auto &s:e.Stems)n=Add(n,TextNow(s));return n;}
  size_t RowCopy(const Entry *old,const Entry &input) noexcept
  {size_t n=Add(DefinitionCopy(old?&old->Definition:nullptr,input.Definition),TextCopy(old?&old->OwnerPackId:nullptr,input.OwnerPackId));
    for(size_t i=0;i<6;++i)n=Add(n,TextCopy(old?&old->Stems[i]:nullptr,input.Stems[i]));return n;}
  size_t ManifestCopy(const ResourcePackManifest *old,const ResourcePackManifest &p) noexcept
  {size_t n=TextCopy(old?&old->Id:nullptr,p.Id);n=Add(n,TextCopy(old?&old->Name:nullptr,p.Name));
    n=Add(n,TextCopy(old?&old->License:nullptr,p.License));n=Add(n,TextCopy(old?&old->MinGameVersion:nullptr,p.MinGameVersion));
    n=Add(n,TextCopy(old?&old->Root.native():nullptr,p.Root.native()));
    n=Add(n,TextVectorCopy(old?&old->Depends:nullptr,p.Depends));return Add(n,TextVectorCopy(old?&old->Conflicts:nullptr,p.Conflicts));}

  size_t DefinitionFreshCopy(const BlockDefinition &d) noexcept
  {
    // Copy CONSTRUCTOR differs from default+copy assignment: it clones the
    // source unordered bucket count, including deliberate spare buckets.
    if(d.DigGroups.max_load_factor()!=1.0f||d.DigGroups.load_factor()>1.0f)math.supported=false;
    size_t n=Add(TextCopy<std::string>(nullptr,d.Name),TextCopy<std::string>(nullptr,d.DisplayName));
    n=Add(n,TextVectorCopy<decltype(d.Types)>(nullptr,d.Types));n=Add(n,Hash<decltype(d.DigGroups)>(d.DigGroups.size(),d.DigGroups.bucket_count()));
    for(const auto &e:d.DigGroups)n=Add(n,TextCopy<std::string>(nullptr,e.first));return n;
  }
  size_t OverlayNow(const Overlay &r) noexcept
  {size_t n=DefinitionNow(r.first);for(const auto &s:r.second)n=Add(n,TextNow(s));return n;}
  size_t OverlayFreshCopy(const BlockDefinition &definition,const std::array<std::string,6> &stems) noexcept
  {size_t n=DefinitionFreshCopy(definition);for(const auto &s:stems)n=Add(n,TextCopy<std::string>(nullptr,s));return n;}
  explicit MutableMergeRebuildSource(Registry &value,Purpose mode=Purpose::Rebuild,
      Certificate::Kind kind=Certificate::Kind::Rebuild) noexcept:owner(value),purpose(mode),publish_kind(kind)
  {
    const auto entry=owner.MutableSource;known=entry.known&&!entry.overflow&&Supported();generation=entry.generation;
    owner.InvalidateMutableSource(); // before every fallible owned mutation
    if(!known)return;
    const auto &current=owner.MutableComponents;
    packs=current.packs;overlay_children=current.overlay_children;overlay_copy_children=current.overlay_copy_children;
    overlay_array=Buffer(owner.RuntimeOverlay.capacity(),sizeof(decltype(owner.RuntimeOverlay)::value_type));
    removed_shape=HashNow(owner.RuntimeOverlayRemoved);removed_text=current.removed_text;RefreshKeep();
    if(purpose==Purpose::Rebuild){
      block_shape=Hash<decltype(owner.BlocksByName)>(0,owner.BlocksByName.bucket_count());
      names_shape=Hash<decltype(owner.NameToId)>(0,owner.NameToId.bucket_count());
      ids_shape=Hash<decltype(owner.IdToName)>(0,owner.IdToName.bucket_count());
      descs_array=Buffer(owner.CubeDescs.capacity(),sizeof(MergedCubeDesc));
    }else{
      // Scalar model plus O(1) typed shape reads; NEVER a full M census.
      block_shape=HashNow(owner.BlocksByName);block_keys=current.block_keys;block_rows=current.block_rows;
      names_shape=HashNow(owner.NameToId);names_text=current.names_text;
      ids_shape=HashNow(owner.IdToName);ids_text=current.ids_text;
      descs_array=Buffer(owner.CubeDescs.capacity(),sizeof(MergedCubeDesc));descs_children=current.descriptor_children;
      rows=owner.BlocksByName.size();bindings=owner.CubeDescs.size();
    }
  }
  void RefreshKeep() noexcept
  {
    keep=Add(owner.MutableSource.primary_payload_upper,owner.MutableSource.worldgen_payload_upper);
    for(const auto part:{overlay_array,overlay_children,removed_shape,removed_text})keep=Add(keep,part);
  }
  ~MutableMergeRebuildSource() noexcept
  {if(!owner.MutableSource.known)owner.MutableSource.overflow=owner.MutableSource.overflow||math.overflow;}
  void BeforePacks(const std::vector<ResourcePackManifest> &input) noexcept
  {if(!known)return;packs=ArrayCopy(&owner.ActivePacks,input);const bool reuse=input.size()<=owner.ActivePacks.capacity();
    for(size_t i=0;i<input.size();++i)packs=Add(packs,ManifestCopy(reuse&&i<owner.ActivePacks.size()?&owner.ActivePacks[i]:nullptr,input[i]));}
  void CheckBlocks(const MergePendingPhaseSource &pending) noexcept
  {
    block_phase=true;
    if (!known)
      return;
    math.overflow=math.overflow||pending.overflow;
    math.supported=math.supported&&owner.BlockFileSource.supported&&!owner.BlockFileSource.overflow&&
        pending.complete&&pending.supported&&pending.committed_rows==owner.BlockFileSource.appended_rows&&
        (!pending.committed_rows||pending.compound_upper);
  }
  void BeforeRow(const std::string &key,Entry &input) noexcept
  {
    if(!known)return;const auto found=owner.BlocksByName.find(key);const auto *old=found==owner.BlocksByName.end()?nullptr:&found->second;
    const auto retained=RowCopy(old,input);Replace(block_rows,old?old->RetainedSourceUpper:0,retained);input.RetainedSourceUpper=retained;
    if(!old){++rows;block_keys=Add(block_keys,TextCopy<std::string>(nullptr,key));}
    block_shape=HashNext(owner.BlocksByName,rows);
  }
  void BeforeRowMove(const std::string &key,Entry &input) noexcept
  {
    if(!known)return;const auto found=owner.BlocksByName.find(key);const auto *old=found==owner.BlocksByName.end()?nullptr:&found->second;
    const auto retained=RowNow(input);Replace(block_rows,old?old->RetainedSourceUpper:0,retained);input.RetainedSourceUpper=retained;
    if(!old){++rows;block_keys=Add(block_keys,TextCopy<std::string>(nullptr,key));}block_shape=HashNext(owner.BlocksByName,rows);
  }
  void BeforeRowErase(const std::string &key) noexcept
  {
    if(!known)return;const auto found=owner.BlocksByName.find(key);if(found==owner.BlocksByName.end())return;
    Replace(block_rows,found->second.RetainedSourceUpper,0);Replace(block_keys,TextNow(found->first),0);
    if(!rows){math.supported=false;return;}--rows;block_shape=Hash<decltype(owner.BlocksByName)>(rows,owner.BlocksByName.bucket_count());
  }
  void BeforeOverlayErase(const Overlay &record) noexcept
  {
    if(!known)return;Replace(overlay_children,OverlayNow(record),0);
    Replace(overlay_copy_children,OverlayFreshCopy(record.first,record.second),0);RefreshKeep();
  }
  void BeforeOverlayAppend(const BlockDefinition &definition,const std::array<std::string,6> &stems) noexcept
  {
    if(!known)return;const size_t incoming=OverlayFreshCopy(definition,stems),cap=owner.RuntimeOverlay.capacity(),n=owner.RuntimeOverlay.size()+1;
    static_assert(std::is_same_v<Overlay,decltype(owner.RuntimeOverlay)::value_type>);
    // Erase/remove only move-assigns survivors. Reallocation may COPY them.
    static_assert(std::is_nothrow_move_assignable_v<Overlay>);
    if(n>cap){
      const size_t max=owner.RuntimeOverlay.max_size(),next=cap>max-cap/2?max:std::max(n,cap+cap/2);
      overlay_array=Buffer(next,sizeof(Overlay));
      if constexpr(!std::is_nothrow_move_constructible_v<Overlay>)overlay_children=overlay_copy_children;
    }
    overlay_children=Add(overlay_children,incoming);overlay_copy_children=Add(overlay_copy_children,incoming);RefreshKeep();
  }
  void BeforeRemovedErase(const std::string &name) noexcept
  {
    if(!known)return;const auto found=owner.RuntimeOverlayRemoved.find(name);if(found==owner.RuntimeOverlayRemoved.end())return;
    Replace(removed_text,TextNow(*found),0);removed_shape=Hash<decltype(owner.RuntimeOverlayRemoved)>(owner.RuntimeOverlayRemoved.size()-1,owner.RuntimeOverlayRemoved.bucket_count());RefreshKeep();
  }
  void BeforeRemovedInsert(const std::string &name) noexcept
  {
    if(!known||owner.RuntimeOverlayRemoved.find(name)!=owner.RuntimeOverlayRemoved.end())return;
    removed_text=Add(removed_text,TextCopy<std::string>(nullptr,name));removed_shape=HashNext(owner.RuntimeOverlayRemoved,owner.RuntimeOverlayRemoved.size()+1);RefreshKeep();
  }
  void BeforeRemovedClear() noexcept
  {if(!known)return;removed_text=0;removed_shape=Hash<decltype(owner.RuntimeOverlayRemoved)>(0,owner.RuntimeOverlayRemoved.bucket_count());RefreshKeep();}
  void BeforeClearBindings() noexcept
  {
    if(!known)return;bindings=0;names_text=0;ids_text=0;descs_children=0;
    names_shape=Hash<decltype(owner.NameToId)>(0,owner.NameToId.bucket_count());
    ids_shape=Hash<decltype(owner.IdToName)>(0,owner.IdToName.bucket_count());descs_array=Buffer(owner.CubeDescs.capacity(),sizeof(MergedCubeDesc));
  }
  void AssignName(Entry &entry,const std::string &name)
  {
    if(!known){entry.Definition.Name=name;return;}
    const auto old=entry.RetainedSourceUpper;size_t next=RowNow(entry);Replace(next,TextNow(entry.Definition.Name),TextCopy(&entry.Definition.Name,name));
    Replace(block_rows,old,next);entry.Definition.Name=name;entry.RetainedSourceUpper=next;
  }
  void AssignStem(Entry &entry,size_t face,const std::string &stem)
  {
    if(!known){entry.Stems[face]=stem;return;}
    const auto old=entry.RetainedSourceUpper;size_t next=RowNow(entry);Replace(next,TextNow(entry.Stems[face]),TextCopy(&entry.Stems[face],stem));
    Replace(block_rows,old,next);entry.Stems[face]=stem;entry.RetainedSourceUpper=next;
  }
  void AssignStemMove(Entry &entry,size_t face,std::string &&stem)
  {
    if(!known){entry.Stems[face]=std::move(stem);return;}
    const auto old=entry.RetainedSourceUpper;size_t next=RowNow(entry);Replace(next,TextNow(entry.Stems[face]),TextNow(stem));
    Replace(block_rows,old,next);entry.Stems[face]=std::move(stem);entry.RetainedSourceUpper=next;
  }
  void CheckOverrides() noexcept
  {override_phase=true;if(known&&(!owner.OverrideFileSource.supported||owner.OverrideFileSource.overflow))math.supported=false;}
  void BeforeBinding(const std::string &name,const MergedCubeDesc &desc) noexcept
  {
    if(!known)return;++bindings;names_shape=HashNext(owner.NameToId,bindings);ids_shape=HashNext(owner.IdToName,bindings);
    names_text=Add(names_text,TextCopy<std::string>(nullptr,name));ids_text=Add(ids_text,TextCopy<std::string>(nullptr,name));
    const size_t old=owner.CubeDescs.capacity(),n=owner.CubeDescs.size()+1;
    size_t next=old;if(n>old){if(old>SIZE_MAX-old/2){math.supported=false;math.overflow=true;return;}next=std::max(n,old+old/2);}
    descs_array=Buffer(next,sizeof(MergedCubeDesc));
    // MergedCubeDesc has nothrow string moves, so existing child allocations
    // and the new descriptor's children transfer without an additional copy.
    static_assert(std::is_nothrow_move_constructible_v<MergedCubeDesc>);
    descs_children=Add(descs_children,TextNow(desc.Name));for(const auto &s:desc.Stems)descs_children=Add(descs_children,TextNow(s));
  }
  void Commit() noexcept
  {
    if(!known||!math.supported||math.overflow||generation==UINT64_MAX||rows!=owner.BlocksByName.size()||bindings!=owner.CubeDescs.size())return;
    if(purpose==Purpose::Rebuild&&(!block_phase||!definition_phase||!override_phase||!atlas_phase||!binding_phase||
       !owner.BlockFileSource.complete||!owner.OverrideFileSource.complete))return;
    RefreshKeep();size_t n=Add(packs,keep);
    for(const auto part:{block_shape,block_keys,block_rows,names_shape,names_text,ids_shape,ids_text,descs_array,descs_children})n=Add(n,part);
    if(!math.supported||math.overflow)return;
    owner.MutableComponents={packs,block_keys,block_rows,names_text,ids_text,descs_children,overlay_children,overlay_copy_children,removed_text};
    owner.MutableSource.retained_payload_upper=n;owner.MutableSource.generation=generation+1;
    owner.MutableSource.kind=publish_kind;owner.MutableSource.overflow=false;owner.MutableSource.known=true;
  }
};
} // namespace cutum
