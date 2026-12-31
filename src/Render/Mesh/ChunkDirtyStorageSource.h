#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include <array>
namespace cutum
{
enum class ChunkDirtyStorageCell : size_t
{
  FirstMeshQueue,RemeshQueue,UnifiedQueue,FirstMeshMembership,ScreenRayFirstMesh,
  RemeshMembership,PriorityRemesh,ScreenRayRemesh,DeferredPriority,DeferredScreenRay,
  ColumnCounts,EnqueueFrames,Count
};
struct ChunkDirtyStorageCellSource
{
  size_t elements{},capacity{},requested{},buffer_requested{};
};
struct ChunkDirtyStorageSource
{
  static constexpr size_t Count=static_cast<size_t>(ChunkDirtyStorageCell::Count);
  static constexpr uint64_t All=(uint64_t{1}<<Count)-1;
  std::array<ChunkDirtyStorageCellSource,Count> cells{};
  NameStorageEnvelope heap{0,StlSourceStorage::SupportedProfile(),false};
  const void *owner{};uint64_t present{};bool unified_current{};
  bool Complete() const noexcept {return owner&&present==All&&heap.supported&&!heap.overflow;}
  // Fixed standard-allocator container metadata only. Values are coordinates
  // and numeric counters with no child allocations. No iteration/materialized
  // lazy view/owner lease/history peak is needed. This is current backing,
  // NOT proof of a producer cardinality limit or global Dirty admission.
  void Add(ChunkDirtyStorageCell cell,const NameStorageEnvelope &bytes,
           size_t elements,size_t capacity,size_t buffer) noexcept
  {
    const auto index=static_cast<size_t>(cell);if(index>=Count){heap.supported=false;return;}
    const auto bit=uint64_t{1}<<index;if(present&bit){heap.supported=false;return;}
    present|=bit;cells[index]={elements,capacity,bytes.requested,buffer};
    heap.supported=heap.supported&&bytes.supported;heap.overflow=heap.overflow||bytes.overflow;NameStorageAdd(heap,bytes.requested);
  }
  template<class T>void Vector(ChunkDirtyStorageCell cell,const T &values) noexcept
  {
    StlSourceStorage source;source.VectorBacking(values);
    Add(cell,source.bytes,values.size(),values.capacity(),source.bytes.requested);
  }
  template<class T>void Hash(ChunkDirtyStorageCell cell,const T &values) noexcept
  {
    StlSourceStorage source;source.Hash(values);StlSourceStorage buffer;buffer.Buffer(values.bucket_count(),2*sizeof(void*));
    source.bytes.supported=source.bytes.supported&&buffer.bytes.supported;
    source.bytes.overflow=source.bytes.overflow||buffer.bytes.overflow;
    Add(cell,source.bytes,values.size(),values.bucket_count(),buffer.bytes.requested);
  }
};
}
