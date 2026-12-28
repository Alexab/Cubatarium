#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockAppendSourceEnvelope.h"

namespace cutum
{

struct MergePendingAppendAdmission
{
  size_t rows{},capacity{},next_capacity{},loaded_rows{},pack_rows_moved{};
  size_t loaded_array{},loaded_children{},prior_pack_children{},parent_names{},moved_from_shells{};
  size_t old_array{},new_array{},incoming_names{},incoming_names_retained{},hash_construction{},relocation_copy{};
  size_t additional{},compound{};
  const void *old_data{};
  bool growth{},copies_old{},supported{},overflow{};
};

struct MergePendingLiveSource
{
  size_t rows{},array{},children{},names{};
  bool supported{},overflow{};
};

struct MergePendingMapAdmission
{
  MergePendingLiveSource pending;
  size_t map_rows{},old_buckets{},next_buckets{},current_map{},replaced_child{};
  size_t temp_default{},temp_copy{},temp_rename{};
  size_t new_node{},new_key{},new_buckets{},mapped_default{},mapped_copy{};
  size_t additional{},compound{};
  bool inserting{},supported{},overflow{};
};

struct MergePendingMapObserver
{
  void *context{};
  void (*before)(void *,const MergePendingMapAdmission &) noexcept{};
  void (*after)(void *,const MergePendingMapAdmission &,bool,size_t,size_t) noexcept{};
};

struct MergeOverrideApplyObserver;

struct MergePendingSourceObserver
{
  void *context{};
  void (*before)(void *,const MergePendingAppendAdmission &) noexcept{};
  void (*after)(void *,const MergePendingAppendAdmission &,bool,size_t,size_t,const void *) noexcept{};
  const MergePendingMapObserver *map{};
  const MergeOverrideApplyObserver *override_apply{};
};

struct MergePendingPhaseSource
{
  size_t committed_rows{},compound_upper{};
  bool complete{},supported{},overflow{};
};

// One fresh parent vector and ONE current loaded vector. Parsed children
// transfer into PendingBlock; charge the current pack's children once while
// both vectors exist. A copying relocation owns genuinely new backings.
class MergePendingBlockSource
{
  ResourceBlockLoadedRowsSource Loaded;
  NameStorageEnvelope State{0,ResourceBlockAppendModelSupported(),false};
  size_t PriorPackChildren{},ParentNames{},PackRows{},Rows{},Peak{};

  static size_t Add(size_t x,size_t y,NameStorageEnvelope &math) noexcept
  {
    NameStorageEnvelope local{x,math.supported,false};
    NameStorageAdd(local,y);
    math.supported=math.supported&&local.supported;
    math.overflow=math.overflow||local.overflow;
    return local.requested;
  }

  static size_t StringCapacity(size_t old,size_t length,size_t max,NameStorageEnvelope &math) noexcept
  {
    if (length>max || old>max)
    {
      math.supported=false;
      return 0;
    }
    if (length<=old)
      return old;
    const size_t geometric=old>max-old/2?max:old+old/2;
    return std::max(std::min(length|size_t{15},max),geometric);
  }

  static size_t StringBacking(size_t capacity,NameStorageEnvelope &math) noexcept
  {
    if (capacity<=15)
      return 0;
    return NameStorageBufferRequest(Add(capacity,1,math),sizeof(char),math);
  }

  static size_t EmptyHash(NameStorageEnvelope &math) noexcept
  {
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    using Map=decltype(BlockDefinition::DigGroups);
    using Node=std::_List_node<Map::value_type,void *>;
    // Default and move construction each allocate an empty list and 8 buckets.
    return Add(sizeof(Node),NameStorageBufferRequest(8,2*sizeof(void *),math),math);
#else
    math.supported=false;
    return 0;
#endif
  }

  static size_t SeparateRequests(size_t count,size_t each,NameStorageEnvelope &math) noexcept
  {
    if (each && count>SIZE_MAX/each)
    {
      math.overflow=true;
      math.supported=false;
      return SIZE_MAX;
    }
    return count*each;
  }

public:
  void BeginPack(const std::vector<ResourcePackBlock> &blocks,
                 const ResourceBlockLoadedRowsSource &loaded) noexcept
  {
    Loaded=loaded;
    PackRows=0;
    State.supported=State.supported&&loaded.supported&&loaded.rows==blocks.size()&&
        loaded.capacity==blocks.capacity()&&loaded.data==blocks.data();
    State.overflow=State.overflow||loaded.overflow;
  }

  template<class Pending>
  MergePendingAppendAdmission Before(const std::vector<Pending> &pending,
      const ResourcePackBlock &block,const ResourcePackManifest &pack) noexcept
  {
    static_assert(std::is_copy_constructible_v<Pending>);
    MergePendingAppendAdmission out;
    out.rows=pending.size();
    out.capacity=pending.capacity();
    out.old_data=pending.data();
    out.loaded_rows=Loaded.rows;
    out.pack_rows_moved=PackRows;
    out.growth=out.rows==out.capacity;
    out.copies_old=out.growth&&out.rows&&!std::is_nothrow_move_constructible_v<Pending>;
    auto math=State;
    math.supported=math.supported&&Rows==out.rows&&PackRows<Loaded.rows&&
        Loaded.data&&Loaded.data+PackRows==&block&&out.rows<pending.max_size();
    if (math.supported && !math.overflow)
    {
      const auto max=pending.max_size();
      const size_t geometric=out.capacity>max-out.capacity/2?max:out.capacity+out.capacity/2;
      out.next_capacity=out.growth?std::max(out.rows+1,geometric):out.capacity;
      out.old_array=NameStorageBufferRequest(out.capacity,sizeof(Pending),math);
      out.new_array=out.growth?NameStorageBufferRequest(out.next_capacity,sizeof(Pending),math):0;
      out.loaded_array=NameStorageBufferRequest(Loaded.capacity,sizeof(ResourcePackBlock),math);
      out.loaded_children=Loaded.children_upper;
      out.prior_pack_children=PriorPackChildren;
      out.parent_names=ParentNames;
      const auto children=Add(out.prior_pack_children,out.loaded_children,math);
      const auto shell=EmptyHash(math);
      out.moved_from_shells=SeparateRequests(PackRows,shell,math);
      out.hash_construction=Add(shell,shell,math);

      const auto &name=block.Definition.Name;
      const auto local=StringBacking(StringCapacity(15,name.size(),name.max_size(),math),math);
      out.incoming_names=Add(local,local,math); // LocalName and first RegistryName
      out.incoming_names_retained=out.incoming_names;
      if (pack.MergeMode==PackMergeMode::Duplicate)
      {
        const auto prefixLength=Add(pack.Id.size(),sizeof(kQualifiedBlockSeparator)-1,math);
        const auto prefix=StringCapacity(15,prefixLength,name.max_size(),math);
        const auto fullLength=Add(prefixLength,name.size(),math);
        const auto full=StringCapacity(prefix,fullLength,name.max_size(),math);
        // The intermediate + and append can allocate while the initial
        // RegistryName still owns its buffer. Charge both requests if grown.
        const auto qualified=StringBacking(full,math);
        out.incoming_names=Add(out.incoming_names,StringBacking(prefix,math),math);
        if (full!=prefix)
          out.incoming_names=Add(out.incoming_names,qualified,math);
        out.incoming_names_retained=Add(local,qualified,math);
      }

      // The exact current loaded/pending partition need not walk old rows.
      // All input children bound the old pending subset in a copying growth.
      // Fresh copies preserve hash buckets and don't enlarge owned text.
      const auto movablePrefix=PackRows?children:PriorPackChildren;
      out.relocation_copy=out.copies_old?Add(movablePrefix,ParentNames,math):0;
      out.additional=Add(Add(out.new_array,out.relocation_copy,math),
                         Add(out.incoming_names,out.hash_construction,math),math);
      const auto oldArrays=Add(out.old_array,out.loaded_array,math);
      const auto oldChildren=Add(children,Add(ParentNames,out.moved_from_shells,math),math);
      out.compound=Add(Add(oldArrays,oldChildren,math),out.additional,math);
    }
    out.supported=math.supported&&!math.overflow;
    out.overflow=math.overflow;
    if (!out.supported)
      out.additional=out.compound=0;
    return out;
  }

  template<class Pending>
  void Commit(const std::vector<Pending> &pending,const MergePendingAppendAdmission &out) noexcept
  {
    State.supported=State.supported&&out.supported&&pending.size()==Rows+1&&pending.capacity()==out.next_capacity;
    State.overflow=State.overflow||out.overflow;
    if (State.supported && !State.overflow)
    {
      ParentNames=Add(ParentNames,out.incoming_names_retained,State);
      Peak=std::max(Peak,out.compound);
    }
    ++Rows;
    ++PackRows;
  }

  void EndPack() noexcept
  {
    State.supported=State.supported&&PackRows==Loaded.rows;
    if (State.supported && !State.overflow)
      PriorPackChildren=Add(PriorPackChildren,Loaded.children_upper,State);
    Loaded={};
  }

  template<class Pending>
  MergePendingLiveSource Live(const std::vector<Pending> &pending) const noexcept
  {
    auto math=State;
    const bool match=Rows==pending.size()&&!Loaded.data&&Loaded.rows==0;
    const auto array=NameStorageBufferRequest(pending.capacity(),sizeof(Pending),math);
    const bool known=match&&math.supported&&!math.overflow;
    return {Rows,known?array:0,known?PriorPackChildren:0,known?ParentNames:0,known,math.overflow};
  }

  MergePendingPhaseSource Complete(size_t rows) const noexcept
  {
    const bool known=State.supported&&!State.overflow&&Rows==rows;
    return {Rows,known?Peak:0,true,known,State.overflow};
  }
};

} // namespace cutum
