#pragma once
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/UiPump.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include "Diagnostics/MemoryAccounting/MergeOverrideApplySource.h"
#include "Diagnostics/MemoryAccounting/MergeRebuildOperationSource.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockLoadOperationSource.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideLoadOperationSource.h"
#include "Diagnostics/MemoryAccounting/MergeAtlasOperationSource.h"
#include "Diagnostics/MemoryAccounting/MergeTailOperationSource.h"
#include "ResourcePacks/BlockNameUtil.h"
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
  using Pending=Registry::PendingBlock;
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
  MergePendingLiveSource pending_map;
  size_t pending_map_committed{},pending_map_peak{};
  bool pending_map_phase{};
  size_t override_apply_committed{},override_apply_peak{};
  bool override_apply_phase{};
  MergeRebuildOperationReceipt operation;
  MergeRebuildOperationReceipt *operation_output{};
  bool manifest_declared{},manifest_active_committed{};
  const MergeOperationPhaseObserver *phase_observer{};
  size_t load_expected{},load_started{},load_completed{},parent_commits{};
  bool load_declared{};
  bool rows_definitions_overrides_declared{};
  size_t definitions_committed{},override_load_started{},override_load_completed{};
  const MergeAtlasObserver *atlas_observer{};
  const UPlaceholderTextureCache *atlas_input_cache{};
  PlaceholderRetainedSourceSnapshot atlas_old_cache_entry,atlas_input_cache_entry;
  uintptr_t atlas_old_cache_identity{},atlas_input_cache_identity{};
  size_t atlas_expected{},atlas_started{},atlas_completed{};
  bool atlas_declared{},atlas_cache_swapped{},atlas_old_escaped{},atlas_cache_supported{true};
  const MergeTailObserver *tail_observer{};
  bool tail_declared{},runtime_complete{};
  size_t runtime_expected{},runtime_visited{},runtime_attempted{},runtime_committed{},id_committed{};
  size_t missing_live{},missing_text{},descriptor_live{},missing_count{},missing_capacity{};
  bool whole_declared{};
  UBlockingWorkPump::Source progress;

  static constexpr bool Supported() noexcept
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION==145 && (_MSVC_STL_UPDATE==202604L || _MSVC_STL_UPDATE==202609L) && _ITERATOR_DEBUG_LEVEL==0 && !_HAS_CXX20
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
    operation.entry_registry=entry.Qualified();operation.overflow=entry.overflow;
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
  {PublishOperation();if(!owner.MutableSource.known)owner.MutableSource.overflow=owner.MutableSource.overflow||math.overflow;}
  size_t ManifestNow(const ResourcePackManifest &p) noexcept
  {
    size_t n=Add(TextNow(p.Id),TextNow(p.Name));n=Add(n,TextNow(p.License));
    n=Add(n,TextNow(p.MinGameVersion));n=Add(n,TextNow(p.Root.native()));
    n=Add(n,TextVectorNow(p.Depends));return Add(n,TextVectorNow(p.Conflicts));
  }
  size_t AddedManifestCopy(const ResourcePackManifest *old,const ResourcePackManifest &p) noexcept
  {
    size_t n=Add(AddedText(old?&old->Id:nullptr,p.Id),AddedText(old?&old->Name:nullptr,p.Name));
    n=Add(n,AddedText(old?&old->License:nullptr,p.License));
    n=Add(n,AddedText(old?&old->MinGameVersion:nullptr,p.MinGameVersion));
    const auto *oldRoot=old?&old->Root.native():nullptr;
    if (!oldRoot||p.Root.native().size()>oldRoot->capacity())
      n=Add(n,TextCopy(oldRoot,p.Root.native()));
    n=Add(n,AddedTypes(old?&old->Depends:nullptr,p.Depends));
    return Add(n,AddedTypes(old?&old->Conflicts:nullptr,p.Conflicts));
  }
  void PublishOperation() noexcept
  {if(operation_output)*operation_output=operation;}
  void BeginWholeOperation() noexcept
  {whole_declared=true;progress=UBlockingWorkPump::ReadSource();}
  void CompleteWholeOperation() noexcept
  {
    if(purpose!=Purpose::Rebuild)return;
    const bool finished=whole_declared&&progress.Current()&&
      known&&owner.MutableSource.known&&!owner.MutableSource.overflow&&generation!=UINT64_MAX&&owner.MutableSource.generation==generation+1&&
      operation.QualifiedPrefix()&&operation.coverage==MergeRebuildOperationReceipt::All&&
      manifest_active_committed&&load_started==load_expected&&load_completed==load_expected&&
      block_phase&&pending_map_phase&&definition_phase&&override_phase&&override_apply_phase&&atlas_phase&&binding_phase&&
      atlas_completed==atlas_expected&&runtime_complete&&tail_declared&&id_committed==bindings&&
      !missing_live&&!descriptor_live&&owner.BlockFileSource.complete&&owner.OverrideFileSource.complete;
    const auto current=CurrentOwnedSource(),cache=CacheDomain();
    const auto final=ComposeMergeWholeFinal(current,operation.input_extra,operation.sorted_additional,cache,
      finished&&math.supported&&atlas_cache_supported,math.overflow||operation.overflow);
    operation.overflow=operation.overflow||final.overflow;
    operation.whole_supported=finished&&final.supported&&!final.overflow;
    operation.complete=operation.whole_supported;
    operation.whole_upper=operation.whole_supported?std::max(operation.prefix_peak,final.requested):0;
    PublishOperation();
  }
  void SetAtlasObserver(const MergeAtlasObserver *observer) noexcept {atlas_observer=observer;}
  void BeginAtlasOperation(const std::shared_ptr<UPlaceholderTextureCache> &input) noexcept
  {
    atlas_declared=true;atlas_expected=owner.RuntimeOverlay.empty()?1:2;atlas_input_cache=input.get();
    atlas_input_cache_identity=reinterpret_cast<uintptr_t>(input.get());
    atlas_old_cache_identity=reinterpret_cast<uintptr_t>(owner.PlaceholderCache.get());
    atlas_old_escaped=owner.PlaceholderCache&&owner.PlaceholderCache.use_count()>1&&atlas_old_cache_identity!=atlas_input_cache_identity;
    if(owner.PlaceholderCache)atlas_old_cache_entry=owner.PlaceholderCache->GetRetainedSourceSnapshot();
    if(input)atlas_input_cache_entry=input->GetRetainedSourceSnapshot();
    operation.cache_entry_peak=CacheDomain();
  }
  size_t CacheDomain(size_t *current=nullptr,size_t *old=nullptr,uintptr_t *identity=nullptr,uint64_t *generation_out=nullptr,
      const PlaceholderOperationAdmission *override_entry=nullptr) noexcept
  {
    if(current)*current=0;if(old)*old=0;if(identity)*identity=0;if(generation_out)*generation_out=0;
    if(!atlas_declared)return 0;size_t total=0;
    const auto include=[&](const PlaceholderRetainedSourceSnapshot &s) {
      atlas_cache_supported=atlas_cache_supported&&s.known&&!s.overflow;math.overflow=math.overflow||s.overflow;
      return Add(s.structural_heap_upper,s.pixel_heap_upper);
    };
    if(!atlas_cache_swapped)
    {
      if(owner.PlaceholderCache){const auto s=owner.PlaceholderCache->GetRetainedSourceSnapshot();
        atlas_cache_supported=atlas_cache_supported&&s.generation==atlas_old_cache_entry.generation;const auto n=include(s);total=Add(total,n);if(old)*old=n;}
      if(atlas_input_cache&&atlas_input_cache_identity!=atlas_old_cache_identity){const auto s=atlas_input_cache->GetRetainedSourceSnapshot();
        atlas_cache_supported=atlas_cache_supported&&s.generation==atlas_input_cache_entry.generation;const auto n=include(s);total=Add(total,n);if(current)*current=n;}
    }
    else
    {
      // Old externally retained data is an immutable ENTRY owner under this
      // stable-input profile, not another current-M charge or old phase peak.
      if(atlas_old_escaped){const auto n=include(atlas_old_cache_entry);total=Add(total,n);if(old)*old=n;}
      if(owner.PlaceholderCache)
      {
        const auto id=reinterpret_cast<uintptr_t>(owner.PlaceholderCache.get());
        PlaceholderRetainedSourceSnapshot s;
        if(override_entry){atlas_cache_supported=atlas_cache_supported&&override_entry->owner_identity==id;s=override_entry->entry;}
        else s=owner.PlaceholderCache->GetRetainedSourceSnapshot();
        const auto n=include(s);total=Add(total,n);if(current)*current=n;if(identity)*identity=id;if(generation_out)*generation_out=s.generation;
      }
      else if(override_entry)atlas_cache_supported=false;
    }
    return total;
  }
  void AfterPlaceholderSwap() noexcept
  {
    if(atlas_declared)atlas_cache_supported=atlas_cache_supported&&reinterpret_cast<uintptr_t>(owner.PlaceholderCache.get())==atlas_input_cache_identity;
    atlas_cache_swapped=true;
  }
  void BeginManifestOperation(const std::vector<ResourcePackManifest> &input,
      MergeRebuildOperationReceipt *output) noexcept
  {
    operation_output=output;
    operation.input_alias=&input==&owner.ActivePacks;
    operation.old_active=packs;
    if (!known||!math.supported||math.overflow||operation.old_active>operation.entry_registry)
    {PublishOperation();return;}
    operation.input_manifests=Buffer(input.capacity(),sizeof(ResourcePackManifest));
    operation.sorted_additional=Buffer(input.size(),sizeof(ResourcePackManifest));
    const bool reuse=input.size()<=owner.ActivePacks.capacity();
    operation.active_retained=ArrayCopy(&owner.ActivePacks,input);
    if (!reuse)
      operation.active_additional=operation.active_retained;
    for (size_t i=0;i<input.size();++i)
    {
      const auto &p=input[i];
      const auto *old=reuse&&i<owner.ActivePacks.size()?&owner.ActivePacks[i]:nullptr;
      operation.input_manifests=Add(operation.input_manifests,ManifestNow(p));
      operation.active_retained=Add(operation.active_retained,ManifestCopy(old,p));
      operation.active_additional=Add(operation.active_additional,AddedManifestCopy(old,p));
      // Copy construction gives the vector size capacity and fresh nested
      // strings/vectors; it does not clone input spare capacities.
      operation.sorted_additional=Add(operation.sorted_additional,ManifestCopy(nullptr,p));
    }
    operation.input_extra=operation.input_alias?0:operation.input_manifests;
    operation.manifest_supported=math.supported&&!math.overflow&&atlas_cache_supported;
    operation.overflow=math.overflow;
    manifest_declared=true;
    PublishOperation();
  }
  MergeManifestAdmission BeforeManifestPhase(MergeManifestPhase phase) noexcept
  {
    MergeManifestAdmission out;
    out.phase=phase;out.entry_registry=operation.entry_registry;
    out.registry=reinterpret_cast<uintptr_t>(&owner);
    out.generation=generation;
    out.prior_cache=atlas_old_cache_identity;
    out.input_cache=atlas_input_cache_identity;
    out.prior_generation=out.prior_cache ? atlas_old_cache_entry.generation : 0;
    out.input_generation=out.input_cache ? atlas_input_cache_entry.generation : 0;
    out.input_manifests=operation.input_manifests;out.input_extra=operation.input_extra;
    out.old_active=operation.old_active;out.active_retained=operation.active_retained;
    out.input_alias=operation.input_alias;
    out.cache_domain=CacheDomain();
    out.overflow=operation.overflow||math.overflow;
    if (!manifest_declared||!known||!operation.manifest_supported||!math.supported||math.overflow||
        (phase==MergeManifestPhase::SortedCopy&&!manifest_active_committed))
      return out;
    const auto entry=phase==MergeManifestPhase::ActiveAssignment?operation.entry_registry:
        Add(operation.entry_registry-operation.old_active,operation.active_retained);
    out.additional=phase==MergeManifestPhase::ActiveAssignment?operation.active_additional:operation.sorted_additional;
    auto compound=ComposeMergeManifestPhase(entry,operation.input_extra,out.additional,math.supported&&atlas_cache_supported,math.overflow);
    NameStorageAdd(compound,out.cache_domain);
    Merge(compound);out.supported=compound.supported&&!compound.overflow;out.overflow=compound.overflow;
    if(out.supported)out.compound=compound.requested;else out.additional=0;
    return out;
  }
  void CommitManifestPhase(const MergeManifestAdmission &a) noexcept
  {
    if (!manifest_declared||!a.supported||a.overflow||!a.compound||!known||!math.supported||math.overflow)
    {operation.manifest_supported=false;PublishOperation();return;}
    operation.manifest_peak=std::max(operation.manifest_peak,a.compound);
    if (a.phase==MergeManifestPhase::ActiveAssignment)
    {
      manifest_active_committed=packs==operation.active_retained;
      operation.manifest_supported=manifest_active_committed;
    }
    else if (manifest_active_committed)
      operation.coverage|=MergeRebuildOperationReceipt::Manifests;
    PublishOperation();
  }
  size_t CurrentOwnedSource() noexcept
  {
    RefreshKeep();size_t n=Add(packs,keep);
    for(const auto part:{block_shape,block_keys,block_rows,names_shape,names_text,ids_shape,ids_text,descs_array,descs_children})n=Add(n,part);
    return n;
  }
  void SetPhaseObserver(const MergeOperationPhaseObserver *observer) noexcept {phase_observer=observer;}
  void BeginLoadPending(size_t packCount) noexcept
  {
    load_expected=packCount;load_declared=true;
    operation.prefix_supported=known&&math.supported&&!math.overflow&&operation.QualifiedManifest();
    operation.prefix_peak=operation.manifest_peak;PublishOperation();
  }
  MergeOperationPhaseAdmission BeforeLoadLocal(const MergePendingLiveSource &prior,
      const ResourceBlockLoadOperationAdmission &a) noexcept
  {
    MergeOperationPhaseAdmission out;
    out.stage=static_cast<MergeOperationPhase>(static_cast<int>(a.step));
    out.path_units=a.path_units;out.filesystem_source=a.filesystem_source;out.stream_source=a.stream_source;
    out.loaded_array=a.loaded_array;out.loaded_children=a.loaded_children;out.json_source=a.json_source;
    out.incoming_source=a.incoming_source;out.append_additional=a.append_additional;out.read_bytes=a.read_bytes;
    out.prior_array=prior.array;out.prior_children=prior.children;out.prior_names=prior.names;
    out.local_compound=a.compound;out.overflow=a.overflow||prior.overflow||math.overflow;
    if(load_declared&&known&&operation.prefix_supported&&a.supported&&prior.supported&&!out.overflow)
    {
      out.current_m=CurrentOwnedSource();out.input_extra=operation.input_extra;out.sorted=operation.sorted_additional;
      size_t n=Add(out.current_m,Add(out.input_extra,out.sorted));
      out.cache_domain=CacheDomain();n=Add(n,out.cache_domain);
      for(const auto part:{out.prior_array,out.prior_children,out.prior_names,out.local_compound})n=Add(n,part);
      out.supported=math.supported&&atlas_cache_supported&&!math.overflow;out.overflow=math.overflow;
      if(out.supported)out.compound=n;
    }
    if(load_declared){operation.prefix_supported=operation.prefix_supported&&out.supported;operation.overflow=operation.overflow||out.overflow;}
    ObserveLoadPrefix(out);return out;
  }
  void ObserveLoadPrefix(const MergeOperationPhaseAdmission &out) noexcept
  {
    if(out.supported)
    {
      operation.load_pending_peak=std::max(operation.load_pending_peak,out.compound);
      operation.prefix_peak=std::max(operation.prefix_peak,out.compound);
    }
    PublishOperation();if(phase_observer&&phase_observer->before)phase_observer->before(phase_observer->context,out);
  }
  void AfterLoadPhase(const MergeOperationPhaseAdmission &out,bool success) noexcept
  {if(phase_observer&&phase_observer->after)phase_observer->after(phase_observer->context,out,success);}
  struct LoadBridge
  {
    MutableMergeRebuildSource *source{};MergePendingLiveSource prior;MergeOperationPhaseAdmission last;
    static void Before(void *ctx,const ResourceBlockLoadOperationAdmission &a) noexcept
    {auto &b=*static_cast<LoadBridge *>(ctx);b.last=b.source->BeforeLoadLocal(b.prior,a);}
    static void After(void *ctx,const ResourceBlockLoadOperationAdmission &,bool success) noexcept
    {auto &b=*static_cast<LoadBridge *>(ctx);b.source->AfterLoadPhase(b.last,success);}
    static void Complete(void *ctx,bool supported,bool overflow) noexcept
    {
      auto &b=*static_cast<LoadBridge *>(ctx);auto &s=*b.source;++s.load_completed;
      s.operation.prefix_supported=s.operation.prefix_supported&&supported;
      s.operation.overflow=s.operation.overflow||overflow;s.PublishOperation();
    }
    ResourceBlockLoadOperationConsumer Consumer() noexcept
    {return {this,Before,After,Complete};}
  };
  LoadBridge BeginLoader(const MergePendingLiveSource &prior) noexcept
  {++load_started;return {this,prior,{}};}
  MergeOperationPhaseAdmission BeforeParentOperation(const MergePendingAppendAdmission &a) noexcept
  {
    MergeOperationPhaseAdmission out;out.stage=MergeOperationPhase::ParentAppend;
    out.prior_array=a.old_array;out.prior_children=a.prior_pack_children;out.prior_names=a.parent_names;
    out.loaded_array=a.loaded_array;out.loaded_children=a.loaded_children;out.append_additional=a.additional;
    out.local_compound=a.compound;out.overflow=a.overflow||math.overflow;
    if(load_declared&&known&&operation.prefix_supported&&a.supported&&!out.overflow)
    {
      out.current_m=CurrentOwnedSource();out.input_extra=operation.input_extra;out.sorted=operation.sorted_additional;
      out.cache_domain=CacheDomain();const auto n=Add(Add(out.current_m,Add(out.input_extra,out.sorted)),Add(a.compound,out.cache_domain));
      out.supported=math.supported&&atlas_cache_supported&&!math.overflow;out.overflow=math.overflow;if(out.supported)out.compound=n;
    }
    if(load_declared){operation.prefix_supported=operation.prefix_supported&&out.supported;operation.overflow=operation.overflow||out.overflow;}
    ObserveLoadPrefix(out);return out;
  }
  void CompleteParentOperation(const MergeOperationPhaseAdmission &out,bool success) noexcept
  {if(success)++parent_commits;AfterLoadPhase(out,success);}
  void EndLoadPending(const MergePendingPhaseSource &pending) noexcept
  {
    const bool complete=load_declared&&operation.prefix_supported&&!operation.overflow&&math.supported&&!math.overflow&&
      load_started==load_expected&&load_completed==load_expected&&pending.complete&&pending.supported&&!pending.overflow&&
      pending.committed_rows==parent_commits&&pending.committed_rows==owner.BlockFileSource.appended_rows;
    operation.prefix_supported=complete;
    if(complete)operation.coverage|=MergeRebuildOperationReceipt::LoadPending;
    PublishOperation();
  }
  void BeginRowDefinitionsOverrides() noexcept {rows_definitions_overrides_declared=true;}
  MergeOperationPhaseAdmission PrepareII(MergeOperationPhaseAdmission out,uint32_t required) noexcept
  {
    out.overflow=out.overflow||math.overflow;
    if(rows_definitions_overrides_declared&&known&&operation.prefix_supported&&out.supported&&!out.overflow&&
        (operation.coverage&required)==required)
    {
      out.current_m=CurrentOwnedSource();out.input_extra=operation.input_extra;out.sorted=operation.sorted_additional;
      out.cache_domain=CacheDomain();out.compound=Add(Add(out.current_m,Add(out.input_extra,out.sorted)),Add(out.local_compound,out.cache_domain));
      out.supported=math.supported&&atlas_cache_supported&&!math.overflow;out.overflow=math.overflow;
    }
    else out.supported=false;
    operation.prefix_supported=operation.prefix_supported&&out.supported;operation.overflow=operation.overflow||out.overflow;
    if(out.supported)
    {
      size_t *peak=out.stage==MergeOperationPhase::MapRow?&operation.map_rows_peak:
        out.stage==MergeOperationPhase::DefinitionName?&operation.definitions_peak:&operation.overrides_peak;
      *peak=std::max(*peak,out.compound);operation.prefix_peak=std::max(operation.prefix_peak,out.compound);
    }
    else out.compound=0;
    PublishOperation();if(phase_observer&&phase_observer->before)phase_observer->before(phase_observer->context,out);
    return out;
  }
  void AfterII(const MergeOperationPhaseAdmission &out,bool success) noexcept
  {
    if(!success)operation.prefix_supported=false;
    if(success&&out.stage==MergeOperationPhase::DefinitionName)++definitions_committed;
    PublishOperation();AfterLoadPhase(out,success);
  }
  void CompleteII(uint32_t required,uint32_t bit,bool completed) noexcept
  {
    operation.prefix_supported=operation.prefix_supported&&rows_definitions_overrides_declared&&known&&math.supported&&
      !math.overflow&&!operation.overflow&&(operation.coverage&required)==required&&completed;
    if(operation.prefix_supported)operation.coverage|=bit;
    PublishOperation();
  }
  MergeOperationPhaseAdmission BeforeMapOperation(const MergePendingMapAdmission &a) noexcept
  {
    MergeOperationPhaseAdmission out;out.stage=MergeOperationPhase::MapRow;
    out.prior_array=a.pending.array;out.prior_children=a.pending.children;out.prior_names=a.pending.names;
    out.incoming_source=a.additional;out.local_compound=Add(Add(out.prior_array,out.prior_children),Add(out.prior_names,a.additional));
    out.supported=a.supported;out.overflow=a.overflow;
    return PrepareII(out,MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending);
  }
  MergeOperationPhaseAdmission BeforeDefinitionOperation(const Entry &entry,const std::string &name) noexcept
  {
    MergeOperationPhaseAdmission out;out.stage=MergeOperationPhase::DefinitionName;
    out.incoming_source=AddedText(&entry.Definition.Name,name);out.local_compound=out.incoming_source;
    out.supported=known&&math.supported;out.overflow=math.overflow;
    return PrepareII(out,MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending|MergeRebuildOperationReceipt::MapRows);
  }
  void EndDefinitionOperation() noexcept
  {
    CompleteII(MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending|MergeRebuildOperationReceipt::MapRows,
      MergeRebuildOperationReceipt::Definitions,definition_phase&&definitions_committed==owner.BlocksByName.size());
  }
  MergeOperationPhaseAdmission BeforeOverrideLoadOperation(const TextureOverrideLoadAdmission &a) noexcept
  {
    MergeOperationPhaseAdmission out;
    out.stage=static_cast<MergeOperationPhase>(static_cast<int>(MergeOperationPhase::OverrideScan)+static_cast<int>(a.step));
    out.path_units=a.path_units;out.filesystem_source=a.filesystem_source;out.stream_source=a.stream_source;
    out.json_source=a.json_source;out.incoming_source=Add(a.empty_map_source,a.conversion_source);out.read_bytes=a.bytes;
    out.source_lines=a.lines;out.source_commas=a.commas;out.local_compound=a.compound;out.supported=a.supported;out.overflow=a.overflow;
    return PrepareII(out,MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending|
      MergeRebuildOperationReceipt::MapRows|MergeRebuildOperationReceipt::Definitions);
  }
  struct OverrideLoadBridge
  {
    MutableMergeRebuildSource *source{};MergeOperationPhaseAdmission last;
    static void Before(void *ctx,const TextureOverrideLoadAdmission &a) noexcept
    {auto &b=*static_cast<OverrideLoadBridge *>(ctx);b.last=b.source->BeforeOverrideLoadOperation(a);}
    static void After(void *ctx,const TextureOverrideLoadAdmission &,bool success) noexcept
    {auto &b=*static_cast<OverrideLoadBridge *>(ctx);b.source->AfterII(b.last,success);}
    static void Complete(void *ctx,bool supported,bool overflow) noexcept
    {
      auto &source=*static_cast<OverrideLoadBridge *>(ctx)->source;++source.override_load_completed;
      source.operation.prefix_supported=source.operation.prefix_supported&&supported;
      source.operation.overflow=source.operation.overflow||overflow;source.PublishOperation();
    }
    TextureOverrideLoadOperationConsumer Consumer() noexcept {return {this,Before,After,Complete};}
  };
  OverrideLoadBridge BeginOverrideLoader() noexcept {++override_load_started;return {this,{}};}
  MergeOperationPhaseAdmission BeforeOverrideFaceOperation(const MergeOverrideApplyAdmission &a) noexcept
  {
    MergeOperationPhaseAdmission out;out.stage=MergeOperationPhase::OverrideFace;
    out.loaded_children=a.map.map_children_upper;out.incoming_source=a.additional;
    out.local_compound=Add(out.loaded_children,out.incoming_source);out.supported=a.supported;out.overflow=a.overflow;
    return PrepareII(out,MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending|
      MergeRebuildOperationReceipt::MapRows|MergeRebuildOperationReceipt::Definitions);
  }
  void EndOverrideOperation(size_t packCount) noexcept
  {
    CompleteII(MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending|
      MergeRebuildOperationReceipt::MapRows|MergeRebuildOperationReceipt::Definitions,MergeRebuildOperationReceipt::Overrides,
      override_apply_phase&&override_load_started==packCount&&override_load_completed==packCount);
  }
  size_t BeginAtlasPass() noexcept {return atlas_started++;}
  MergeAtlasAdmission BeforeAtlas(MergeAtlasAdmission out,const PlaceholderOperationAdmission *cache_entry=nullptr) noexcept
  {
    out.cache_domain=CacheDomain(&out.current_cache_payload,&out.old_cache_payload,&out.cache_identity,&out.cache_generation,cache_entry);
    out.current_m=CurrentOwnedSource();out.input_extra=operation.input_extra;out.sorted=operation.sorted_additional;
    out.overflow=out.overflow||math.overflow;
    out.supported=out.supported&&atlas_declared&&known&&operation.prefix_supported&&atlas_cache_supported&&math.supported&&!out.overflow&&
      (operation.coverage&31)==31&&out.pass<atlas_expected;
    if(out.supported)
    {
      out.compound=Add(Add(out.current_m,Add(out.input_extra,out.sorted)),Add(out.cache_domain,out.local_compound));
      out.supported=math.supported&&!math.overflow;out.overflow=math.overflow;
    }
    operation.prefix_supported=operation.prefix_supported&&out.supported;operation.overflow=operation.overflow||out.overflow;
    if(out.supported){operation.atlas_peak=std::max(operation.atlas_peak,out.compound);operation.prefix_peak=std::max(operation.prefix_peak,out.compound);}
    else out.compound=0;
    PublishOperation();if(atlas_observer&&atlas_observer->before)atlas_observer->before(atlas_observer->context,out);return out;
  }
  void AfterAtlas(const MergeAtlasAdmission &out,bool success) noexcept
  {
    if(!success)operation.prefix_supported=false;PublishOperation();
    if(atlas_observer&&atlas_observer->after)atlas_observer->after(atlas_observer->context,out,success);
  }
  void EndAtlasPass(bool completed) noexcept
  {
    if(completed)++atlas_completed;
    operation.prefix_supported=operation.prefix_supported&&atlas_declared&&completed&&known&&math.supported&&!math.overflow&&atlas_cache_supported&&
      atlas_completed==atlas_started&&atlas_started<=atlas_expected;
    if(operation.prefix_supported&&atlas_completed==atlas_expected)operation.coverage|=MergeRebuildOperationReceipt::Atlas;
    PublishOperation();
  }
  bool TailActive() const noexcept {return purpose==Purpose::Rebuild;}
  void SetTailObserver(const MergeTailObserver *observer) noexcept {tail_observer=observer;}
  MergeTailAdmission BeforeTail(MergeTailStep step,size_t additional=0,size_t id=0) noexcept
  {
    MergeTailAdmission out;out.step=step;out.additional=additional;out.id=id;
    if(!TailActive())return out;
    out.current_m=CurrentOwnedSource();out.input_extra=operation.input_extra;out.sorted=operation.sorted_additional;out.cache_domain=CacheDomain();
    out.missing_live=missing_live;out.descriptor_live=descriptor_live;out.missing_count=missing_count;out.missing_capacity=missing_capacity;
    out.rows_before=owner.BlocksByName.size();out.bindings_before=owner.CubeDescs.size();
    out.runtime_expected=runtime_expected;out.runtime_visited=runtime_visited;out.runtime_attempted=runtime_attempted;out.runtime_committed=runtime_committed;out.id_committed=id_committed;
    const bool runtime=step==MergeTailStep::RuntimeBegin||step==MergeTailStep::RuntimeRow;
    out.supported=tail_declared&&known&&operation.prefix_supported&&math.supported&&!math.overflow&&atlas_cache_supported&&
      (runtime?(operation.coverage&31)==31&&atlas_completed>=1:(operation.coverage&127)==127&&runtime_complete&&atlas_completed==atlas_expected);
    out.local_compound=Add(Add(missing_live,descriptor_live),additional);out.overflow=math.overflow;
    if(out.supported){out.compound=Add(Add(out.current_m,Add(out.input_extra,out.sorted)),Add(out.cache_domain,out.local_compound));out.supported=math.supported&&!math.overflow;out.overflow=math.overflow;}
    operation.prefix_supported=operation.prefix_supported&&out.supported;operation.overflow=operation.overflow||out.overflow;
    if(out.supported){auto &peak=runtime?operation.runtime_peak:operation.ids_peak;peak=std::max(peak,out.compound);operation.prefix_peak=std::max(operation.prefix_peak,out.compound);}else out.compound=0;
    PublishOperation();if(tail_observer&&tail_observer->before)tail_observer->before(tail_observer->context,out);return out;
  }
  void AfterTail(const MergeTailAdmission &out,bool success) noexcept
  {
    if(!TailActive())return;if(!success)operation.prefix_supported=false;
    if(success&&out.step==MergeTailStep::RuntimeRow)++runtime_committed;
    if(success&&out.step==MergeTailStep::BindingPublish)++id_committed;
    PublishOperation();if(tail_observer&&tail_observer->after)tail_observer->after(tail_observer->context,out,success);
  }
  void BeginRuntimeIdsOperation() noexcept
  {tail_declared=true;runtime_expected=owner.RuntimeOverlay.size();}
  void VisitRuntimeOverlay() noexcept {++runtime_visited;}
  size_t AddedRuntimeCopy(const BlockDefinition &definition,const std::array<std::string,6> &stems) noexcept
  {
    size_t n=AddedText(nullptr,definition.Name);n=Add(n,AddedText(nullptr,definition.DisplayName));
    n=Add(n,AddedTypes(nullptr,definition.Types));n=Add(n,AddedDigGroups(nullptr,definition.DigGroups));
    for(const auto &stem:stems)n=Add(n,AddedText(nullptr,stem));return n; // "runtime" is the supported SBO7 owner ID.
  }
  MergeTailAdmission BeforeRuntimeRow(const BlockDefinition &definition,const std::array<std::string,6> &stems) noexcept
  {
    ++runtime_attempted;const auto initial=Hash<decltype(BlockDefinition::DigGroups)>(0,8),copy=AddedRuntimeCopy(definition,stems);
    size_t added=Add(Add(initial,copy),Add(initial,copy)); // Distinct temporary and mapped default/copy owners.
    added=Add(added,Add(Buffer(1,NodeWidth<decltype(owner.BlocksByName)>()),AddedText(nullptr,definition.Name)));
    const auto next=NextBuckets(owner.BlocksByName.bucket_count(),Add(owner.BlocksByName.size(),1),owner.BlocksByName.max_load_factor());
    if(next>owner.BlocksByName.bucket_count())added=Add(added,Buffer(next,2*sizeof(void*)));
    return BeforeTail(MergeTailStep::RuntimeRow,added);
  }
  void EndRuntimeOverlay() noexcept
  {
    runtime_complete=tail_declared&&runtime_visited==runtime_expected&&runtime_attempted==runtime_committed&&rows==owner.BlocksByName.size();
    operation.prefix_supported=operation.prefix_supported&&runtime_complete;
    if(operation.prefix_supported)operation.coverage|=MergeRebuildOperationReceipt::RuntimeOverlay;PublishOperation();
  }
  MergeTailAdmission BeforeDescriptorCopy(const std::string &name,const Entry &entry) noexcept
  {
    size_t added=AddedText(nullptr,name);for(const auto &stem:entry.Stems)added=Add(added,AddedText(nullptr,stem));
    return BeforeTail(MergeTailStep::DescriptorCopy,added);
  }
  void DescriptorCopied(const MergedCubeDesc &desc) noexcept
  {descriptor_live=TextNow(desc.Name);for(const auto &stem:desc.Stems)descriptor_live=Add(descriptor_live,TextNow(stem));}
  void DescriptorRetired() noexcept {descriptor_live=0;}
  template<class Map>size_t AddedBindingTable(const Map &map,const std::string &text) noexcept
  {
    size_t added=Add(Buffer(1,NodeWidth<Map>()),AddedText(nullptr,text));
    const auto next=NextBuckets(map.bucket_count(),Add(map.size(),1),map.max_load_factor());
    if(next>map.bucket_count())added=Add(added,Buffer(next,2*sizeof(void*)));return added;
  }
  MergeTailAdmission BeforeIdBinding(const std::string &name,BlockId id) noexcept
  {
    size_t added=Add(AddedBindingTable(owner.NameToId,name),AddedBindingTable(owner.IdToName,name));
    const auto cap=owner.CubeDescs.capacity(),n=Add(owner.CubeDescs.size(),1);
    if(n>cap){if(cap>SIZE_MAX-cap/2){math.overflow=true;math.supported=false;}else added=Add(added,Buffer(std::max(n,cap+cap/2),sizeof(MergedCubeDesc)));}
    if(owner.NameToId.count(name)||owner.IdToName.count(id))math.supported=false;
    return BeforeTail(MergeTailStep::BindingPublish,added,id);
  }
  MergeTailAdmission BeforeMissingAppend(const std::vector<std::string> &list,const std::string &name) noexcept
  {
    size_t added=AddedText(nullptr,name);const auto cap=list.capacity(),n=Add(list.size(),1);
    if(n>cap){if(cap>SIZE_MAX-cap/2){math.overflow=true;math.supported=false;}else added=Add(added,Buffer(std::max(n,cap+cap/2),sizeof(std::string)));}
    return BeforeTail(MergeTailStep::MissingAppend,added);
  }
  void MissingAppended(const std::vector<std::string> &list) noexcept
  {missing_text=Add(missing_text,TextNow(list.back()));missing_count=list.size();missing_capacity=list.capacity();missing_live=Add(Buffer(list.capacity(),sizeof(std::string)),missing_text);}
  MergeTailAdmission BeforeIdWarning(const std::string &name) noexcept
  {return BeforeTail(MergeTailStep::Warning,Add(16384,Mul(Add(name.size(),128),64)));}
  void EndIdsOperation() noexcept
  {
    operation.prefix_supported=operation.prefix_supported&&tail_declared&&runtime_complete&&binding_phase&&id_committed==owner.CubeDescs.size()&&
      owner.NameToId.size()==id_committed&&owner.IdToName.size()==id_committed&&bindings==id_committed;
    if(operation.prefix_supported)operation.coverage|=MergeRebuildOperationReceipt::Ids;PublishOperation();
  }
  void RetireIdTemporaries() noexcept {missing_live=missing_text=missing_count=missing_capacity=descriptor_live=0;}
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
  size_t AddedText(const std::string *old,const std::string &text) noexcept
  {
    return old&&text.size()<=old->capacity()?0:TextCopy(old,text);
  }

  size_t AddedTypes(const std::vector<std::string> *old,const std::vector<std::string> &types) noexcept
  {
    const bool reuse=old&&types.size()<=old->capacity();
    size_t added=reuse?0:ArrayCopy(old,types);
    for (size_t i=0;i<types.size();++i)
      added=Add(added,AddedText(reuse&&i<old->size()?&(*old)[i]:nullptr,types[i]));
    return added;
  }

  template<class Map> size_t NodeWidth() noexcept
  {
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    return sizeof(std::_List_node<typename Map::value_type,void *>);
#else
    math.supported=false;
    return 0;
#endif
  }

  size_t AddedDigGroups(const decltype(BlockDefinition::DigGroups) *old,
                        const decltype(BlockDefinition::DigGroups) &groups) noexcept
  {
    using DigMap=decltype(BlockDefinition::DigGroups);
    const auto oldBuckets=old?old->bucket_count():size_t{8};
    const auto next=NextBuckets(oldBuckets,groups.size(),groups.max_load_factor());
    size_t added=next>oldBuckets?Buffer(next,2*sizeof(void *)):0;
    const size_t oldCount=old?old->size():0;
    if (groups.size()>oldCount)
      added=Add(added,Mul(groups.size()-oldCount,Buffer(1,NodeWidth<DigMap>())));
    for (const auto &group:groups)
    {
      const auto &key=group.first;
      const auto length=key.size();
      if (!old)
        added=Add(added,AddedText(nullptr,key));
      else if (length>15)
      {
        // The intermediate temporary can rehash and reorder its list.
        // Any slot that allocates has capacity below length. Saturated
        // growth from length-1 bounds every possible reused and fresh slot.
        NameStorageSourceLayout textLayout;
        textLayout.string_sso=15;
        textLayout.string_max=key.max_size();
        const auto request=NameStorageStringGrowth(length-1,length,textLayout,math);
        added=Add(added,request);
      }
    }
    return added;
  }

  size_t AddedPendingCopy(const Entry *old,const Pending &input,const std::string &definitionName) noexcept
  {
    const auto &def=input.Block.Definition;
    const auto *oldDef=old?&old->Definition:nullptr;
    size_t n=AddedText(oldDef?&oldDef->Name:nullptr,definitionName);
    n=Add(n,AddedText(oldDef?&oldDef->DisplayName:nullptr,def.DisplayName));
    n=Add(n,AddedTypes(oldDef?&oldDef->Types:nullptr,def.Types));
    n=Add(n,AddedDigGroups(oldDef?&oldDef->DigGroups:nullptr,def.DigGroups));
    for (size_t i=0;i<input.Block.TextureStems.size();++i)
      n=Add(n,AddedText(old?&old->Stems[i]:nullptr,input.Block.TextureStems[i]));
    return Add(n,AddedText(old?&old->OwnerPackId:nullptr,input.Pack->Id));
  }

  void BeginPendingMap(const MergePendingLiveSource &live) noexcept
  {
    pending_map=live;
    if (known)
    {
      math.supported=math.supported&&live.supported;
      math.overflow=math.overflow||live.overflow;
    }
  }

  MergePendingMapAdmission BeforeMapRow(const Pending &input,const Entry *old) noexcept
  {
    MergePendingMapAdmission out;
    out.pending=pending_map;
    out.map_rows=owner.BlocksByName.size();
    out.old_buckets=owner.BlocksByName.bucket_count();
    out.inserting=!old;
    out.next_buckets=out.old_buckets;
    if (!known||!math.supported||math.overflow)
    {
      out.overflow=math.overflow;
      return out;
    }
    math.supported=rows==out.map_rows&&input.Pack&&(!old||old->RetainedSourceUpper!=0);
    if (!math.supported)
      return out;

    out.current_map=Add(block_shape,Add(block_keys,block_rows));
    out.replaced_child=old?old->RetainedSourceUpper:0;
    out.temp_default=Hash<decltype(BlockDefinition::DigGroups)>(0,8);
    const auto &name=input.Block.Definition.Name;
    out.temp_copy=AddedPendingCopy(nullptr,input,name);
    // At a fresh string's first assignment, an external length's roundup
    // (>=31) dominates the SSO15 geometric step (22).
    const size_t copiedCapacity=name.size()<=15?15:std::min(name.size()|size_t{15},name.max_size());
    NameStorageSourceLayout textLayout;
    textLayout.string_sso=15;
    textLayout.string_max=name.max_size();
    out.temp_rename=NameStorageStringGrowth(copiedCapacity,input.RegistryName.size(),textLayout,math);

    if (out.inserting)
    {
      const auto newRows=Add(out.map_rows,1);
      out.next_buckets=NextBuckets(out.old_buckets,newRows,owner.BlocksByName.max_load_factor());
      out.new_node=Buffer(1,NodeWidth<decltype(owner.BlocksByName)>());
      out.new_key=AddedText(nullptr,input.RegistryName);
      out.mapped_default=out.temp_default;
      if (out.next_buckets>out.old_buckets)
        out.new_buckets=Buffer(out.next_buckets,2*sizeof(void *));
    }
    out.mapped_copy=AddedPendingCopy(old,input,input.RegistryName);
    for (const auto n:{out.temp_default,out.temp_copy,out.temp_rename,out.new_node,
                       out.new_key,out.new_buckets,out.mapped_default,out.mapped_copy})
      out.additional=Add(out.additional,n);
    out.compound=out.additional;
    for (const auto n:{out.pending.array,out.pending.children,out.pending.names,out.current_map})
      out.compound=Add(out.compound,n);
    out.supported=math.supported&&!math.overflow;
    out.overflow=math.overflow;
    if (!out.supported)
      out.additional=out.compound=0;
    return out;
  }

  void CommitMapRow(const MergePendingMapAdmission &out) noexcept
  {
    if (!known)
      return;
    math.overflow=math.overflow||out.overflow;
    math.supported=math.supported&&out.supported&&out.compound&&
        owner.BlocksByName.size()==out.map_rows+out.inserting&&owner.BlocksByName.bucket_count()==out.next_buckets;
    if (math.supported)
    {
      ++pending_map_committed;
      pending_map_peak=std::max(pending_map_peak,out.compound);
    }
  }

  void EndPendingMap(size_t admitted) noexcept
  {
    pending_map_phase=true;
    if (known)
      math.supported=math.supported&&pending_map_committed==admitted&&admitted<=pending_map.rows&&
          (!admitted||pending_map_peak);
    CompleteII(MergeRebuildOperationReceipt::Manifests|MergeRebuildOperationReceipt::LoadPending,
      MergeRebuildOperationReceipt::MapRows,pending_map_phase&&pending_map_committed==admitted);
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
  void ObserveOverrideMap(const MergeOverrideMapSource &map) noexcept
  {
    if (!known)
      return;
    math.supported=math.supported&&map.supported;
    math.overflow=math.overflow||map.overflow;
  }

  MergeOverrideApplyAdmission BeforeOverrideFace(const MergeOverrideMapSource &map,const Entry &entry,size_t face,
      const std::string &key,const std::string &stem) noexcept
  {
    MergeOverrideApplyAdmission out;
    out.map=map;
    const auto &old=entry.Stems[face];
    out.old_stem_capacity=old.capacity();
    out.new_stem_length=stem.size();
    out.namespaced=IsQualifiedBlockName(key);
    if (!known||!math.supported||math.overflow||!map.supported||!map.map_children_upper)
    {
      out.overflow=math.overflow||map.overflow;
      return out;
    }

    // The existing face backing is already part of the current M row ledger.
    // Keep that old source once, and add only a real growing copy request.
    out.current_map=Add(block_shape,Add(block_keys,block_rows));
    out.old_stem_bytes=TextNow(old);
    out.additional=AddedText(&old,stem);
    out.compound=Add(Add(out.current_map,map.map_children_upper),out.additional);
    out.supported=math.supported&&!math.overflow;
    out.overflow=math.overflow;
    if (!out.supported)
      out.additional=out.compound=0;
    return out;
  }

  void CommitOverrideFace(const MergeOverrideApplyAdmission &out) noexcept
  {
    if (!known)
      return;
    math.supported=math.supported&&out.supported&&out.compound;
    math.overflow=math.overflow||out.overflow;
    if (math.supported)
    {
      ++override_apply_committed;
      override_apply_peak=std::max(override_apply_peak,out.compound);
    }
  }

  void EndOverrideApply(size_t applied) noexcept
  {
    override_apply_phase=true;
    if (known)
      math.supported=math.supported&&applied==override_apply_committed&&(!applied||override_apply_peak);
  }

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
    if(purpose==Purpose::Rebuild&&(!operation.QualifiedPrefix()||!block_phase||!pending_map_phase||!definition_phase||!override_phase||!override_apply_phase||!atlas_phase||!binding_phase||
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
