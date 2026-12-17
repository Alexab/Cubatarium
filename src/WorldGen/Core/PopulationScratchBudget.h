#pragma once
#include "Core/Memory/BufferAllocationBudget.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/Chunk.h"
#include <optional>
#include <stdexcept>

namespace cutum
{
class UPopulationScratchBudget;
struct PopulationMetadataReserveCallback {
  UPopulationScratchBudget *owner{};
  void operator()(size_t bytes)const;
};
struct PopulationChunkReserveCallback {
  UPopulationScratchBudget *owner{};
  void operator()()const;
};
// One cleared scratch manager, owned by one Populate call. Keep conservative
// payload credit until all scratch chunks/fields have actually been destroyed.
class UPopulationScratchBudget
{
public:
  UPopulationScratchBudget(UChunkManager &manager,BufferBudgetContext context)
      : Manager(manager),Context(std::move(context)),Metadata(manager.GetMetadataAllocationResource()),
        Fields(std::make_shared<UConcurrentAllocationCountingResource>()),FieldScope(Fields),EmptyMetadata(std::in_place,manager)
  {
    if(Manager.GetResidentChunkCount()!=0 || Manager.GetFreeListSize()!=0)
      throw std::logic_error("Population scratch budget requires a cleared manager");
    try {
      if(Context.budget) {
        Fields->SetBeforeAllocationFn(BufferBudgetReserveCallback{Context});
        Fields->SetAfterDeallocationFn(BufferBudgetReleaseCallback{Context});
      }
      Manager.SetBeforeChunkAllocationFn(PopulationChunkReserveCallback{this});
      Metadata->SetBeforeAllocationFn(PopulationMetadataReserveCallback{this});
    } catch(...) {
      Manager.SetBeforeChunkAllocationFn({}); Metadata->SetBeforeAllocationFn({}); throw;
    }
  }
  ~UPopulationScratchBudget() {
    Manager.SetBeforeChunkAllocationFn({});
    Metadata->SetBeforeAllocationFn({});
    Manager.Clear();
    // Preparation can refuse during construction; destruction only swaps and frees.
    Manager.ReleaseEmptyMetadataStorage(*EmptyMetadata);
    EmptyMetadata.reset();
    if(Context.budget && Credit) Context.budget->Release(*Context.job,Credit);
  }
  UPopulationScratchBudget(const UPopulationScratchBudget &)=delete;
  UPopulationScratchBudget &operator=(const UPopulationScratchBudget &)=delete;
  std::shared_ptr<UConcurrentAllocationCountingResource> GetFieldAllocationResource() const {return Fields;}
  struct WorkingStorage
  {
    size_t resident_chunks{}, recycled_chunks{}, light_fields{};
    size_t metadata_requested_bytes{}, field_requested_bytes{};
  };
  // The population thread owns the manager at this checkpoint. Free-list
  // capacity is charged by the same resource as the manager's indexes.
  WorkingStorage InspectWorkingStorage() const
  {
    return {Manager.GetResidentChunkCount(), Manager.GetFreeListSize(), Manager.GetSectionLightFieldCount(),
            Metadata->GetSnapshot().live_bytes, Fields->GetSnapshot().live_bytes};
  }
private:
  friend class AllocatorOwnerCensus;
  friend struct PopulationMetadataReserveCallback;
  friend struct PopulationChunkReserveCallback;
  UChunkManager &Manager;
  BufferBudgetContext Context;
  std::shared_ptr<UConcurrentAllocationCountingResource> Metadata;
  std::shared_ptr<UConcurrentAllocationCountingResource> Fields;
  UScopedSharedAllocationResource FieldScope;
  std::optional<UChunkManager::EmptyMetadataStorage> EmptyMetadata;
  size_t Credit{0};
  void Reserve(size_t bytes) {
    if(!Context.budget) return;
    Context.budget->Reserve(*Context.job,bytes); Credit+=bytes;
  }
};
inline void PopulationMetadataReserveCallback::operator()(size_t bytes)const {owner->Reserve(bytes);}
inline void PopulationChunkReserveCallback::operator()()const {owner->Reserve(sizeof(UChunk));}
} // namespace cutum
