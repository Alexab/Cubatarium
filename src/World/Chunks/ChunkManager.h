#ifndef CHUNKMANAGER_H
#define CHUNKMANAGER_H

#include "World/Chunks/BlockQuery.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/LoadedAirSlice.h"
#include "World/Chunks/TerrainResidencySource.h"
#include "World/Chunks/TerrainCreationSource.h"
#include "World/Math/BlockTypes.h"
#include "Core/Memory/SharedCountingAllocator.h"
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

struct IVec3Hash
{
  size_t operator()(const glm::ivec3 &v) const noexcept
  {
    const size_t h1 = std::hash<int>()(v.x);
    const size_t h2 = std::hash<int>()(v.y);
    const size_t h3 = std::hash<int>()(v.z);
    return h1 ^ (h2 << 1) ^ (h3 << 2);
  }
};

struct ChunkGenerationToken;
struct RelightComputeResult;

class UChunkManager
{
  friend struct WorldOwnedStorageInspector;
  friend class AllocatorOwnerCensus;
public:
  class EmptyMetadataStorage;
  std::shared_ptr<UConcurrentAllocationCountingResource> GetMetadataAllocationResource() const
  {return Chunks.get_allocator().resource;}
  UAllocationCountingResource::Snapshot GetMetadataAllocationSnapshot() const
  {return GetMetadataAllocationResource()->GetSnapshot();}
  void ReleaseEmptyMetadataStorage();
  BlockId GetBlock(glm::ivec3 worldPos) const;
  /// Phase 4: Unloaded ≠ AIR for raycast/place contracts.
  BlockQueryResult QueryBlock(glm::ivec3 worldPos) const;
  FluidCellState GetFluidState(glm::ivec3 worldPos) const;
  void SetBlock(glm::ivec3 worldPos, BlockId Id);
  void SetFluidState(glm::ivec3 worldPos, FluidCellState state);
  void ClearFluidState(glm::ivec3 worldPos);
  void Clear();
  void ForEachBlock(const std::function<void(glm::ivec3, BlockId)> &fn) const;

  UChunk *GetChunk(glm::ivec3 chunk_coord);
  const UChunk *GetChunk(glm::ivec3 chunk_coord) const;
  bool HasChunk(glm::ivec3 chunk_coord) const;
  void EnsureChunk(glm::ivec3 chunk_coord);
  /// Caller supplies the current owning column sequence, never a cached one.
  bool InstallLoadedAirSlice(const LoadedAirSlice &slice,
                             const ChunkGenerationToken &token,
                             uint64_t current_sequence, bool cancelled);
  bool HasLoadedAirSlice(glm::ivec3 coord) const;
  /// Complete terrain data from a validated decode, retained through local
  /// edits/materialization. Allocation/light bytes never mint this authority.
  /// This is not a physical light calculation or open-sky certificate.
  bool HasDecodedTerrainSlice(glm::ivec3 coord) const
  {
    const auto found = DecodedTerrainSlices.find(coord);
    if (found == DecodedTerrainSlices.end())
      return false;
    if (const auto *chunk = GetChunk(coord))
      return found->second.geometry &&
             found->second.incarnation != 0 &&
             found->second.incarnation == chunk->GetIncarnation();
    return !found->second.geometry && HasLoadedAirSlice(coord);
  }
  bool HasLoadedTerrainSlice(glm::ivec3 coord) const
  {
    return HasChunk(coord) || HasLoadedAirSlice(coord);
  }
  bool HasUnresolvedTerrainColumnRead(glm::ivec3 column) const
  {
    return UnresolvedTerrainColumnReads.count({column.x, 0, column.z}) != 0;
  }
  void MarkTerrainColumnReadUnresolved(glm::ivec3 column)
  {
    if (UnresolvedTerrainColumnReads.insert({column.x, 0, column.z}).second)
      NoteInputMutation();
  }
  std::optional<glm::ivec3> GetUnresolvedTerrainColumnRead() const
  {
    if (UnresolvedTerrainColumnReads.empty())
      return {};
    return *UnresolvedTerrainColumnReads.begin();
  }
  template<class Visit> void ForEachUnresolvedTerrainColumnRead(Visit &&visit) const
  {
    for (const auto &column : UnresolvedTerrainColumnReads)
      visit(column);
  }
  /// Legacy serialization carrier only; never inserts geometry into the world.
  struct TerrainSaveState
  {
    bool terrain{false};
    uint64_t geometry{0}, content{0}, field{0}, light{0};
    float wetness{0};
    double weatherTime{0};
    bool operator==(const TerrainSaveState &other) const
    {
      return terrain == other.terrain && geometry == other.geometry &&
             content == other.content && field == other.field && light == other.light &&
             wetness == other.wetness && weatherTime == other.weatherTime;
    }
    bool operator!=(const TerrainSaveState &other) const { return !(*this == other); }
  };
  TerrainSaveState CaptureTerrainSaveState(glm::ivec3 coord) const;
  std::unique_ptr<UChunk> MakeTerrainSaveSnapshot(glm::ivec3 coord) const;
  /// Light ownership may exist without allocating a geometry chunk. Allocation
  /// alone is not evidence of known AIR or a completed physical calculation.
  std::shared_ptr<const SectionLightField>
  GetSectionLightField(glm::ivec3 coord) const;
  std::shared_ptr<const SectionLightField>
  EnsureSectionLightField(glm::ivec3 coord);
  bool ReplaceSectionLightData(glm::ivec3 coord,
                               const std::array<uint8_t, CHUNK_VOLUME> &data);
  /// Explicit retirement for absent geometry; resident adapters retain
  /// ownership.
  bool ReplaceComputedSectionLightVolume(glm::ivec3 coord,
                                         const SectionLightVolume &volume,
                                         bool sky, bool block);
  bool ReleaseAbsentSectionLightField(glm::ivec3 coord);
  /// Fair bounded retirement scan. Resident adapters are always retained;
  /// external shared snapshots remain immutable after ownership is released.
  size_t
  RetireAbsentSectionLightFields(size_t visit_budget,
                                 const std::function<bool(glm::ivec3)> &keep);
  // The two domain proofs may share one context. Charge both slots even
  // for stale proofs until the field actually leaves the manager.
  static size_t LightMemoCapacity(size_t fields) noexcept
  {return fields>(SIZE_MAX-1024)/2 ? SIZE_MAX : 2*fields+1024;}
  size_t LightMemoSize() const noexcept {return LightMemoEntries.size();}
  size_t GetSectionLightFieldCount() const { return LightFields.size(); }
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const
  {
    for(const auto &entry:LightFields)out.LightField(entry.second);
    ForEachChunk([&](const UChunk &chunk){out.Field(chunk.GetSectionLightField());});
  }
  /// Fired when a chunk transitions to non-air (its first populated block
  /// arrives via SetBlock). Subscriber handles cross-thread sync; set once
  /// before async IO starts.
  std::function<void(glm::ivec3)> OnChunkBecameNonAir;
  // A slice removal retires its terrain incarnation. An empty value retires
  // the entire terrain domain without walking all individual slices.
  std::function<void(std::optional<glm::ivec3>)> OnTerrainRetired;
  void RemoveChunk(glm::ivec3 chunk_coord);
  void ForEachChunk(const std::function<void(const UChunk &)> &fn) const;
  /// Owner-thread bounded round-robin visit. The cursor retains a coordinate,
  /// never an iterator or chunk owner across residency changes. A callback
  /// that mutates geometry ends this pass safely and restarts on the next call.
  /// Returns true after reaching the end of the current resident map.
  bool VisitResidentChunks(std::optional<glm::ivec3> &cursor, size_t budget,
                           const std::function<void(const UChunk &)> &fn) const;
  /// Iterate each geometry-resident horizontal column once (Y is always 0).
  void ForEachColumn(const std::function<void(const glm::ivec3 &)> &fn) const;
  /// Iterate columns owning actual terrain data, including geometry-free AIR.
  void ForEachTerrainDataColumn(
      const std::function<void(const glm::ivec3 &)> &fn) const;
  size_t GetResidentTerrainColumnCount() const
  {
    return ResidentColumnTerrainCounts.size();
  }
  size_t GetResidentGeometryColumnCount() const
  {
    return ResidentColumnChunkCounts.size();
  }
  bool HasResidentTerrainColumn(glm::ivec3 column) const
  {
    return ResidentColumnTerrainCounts.count({column.x, 0, column.z}) != 0;
  }
  bool HasResidentGeometryColumn(glm::ivec3 column) const
  {
    return ResidentColumnChunkCounts.count({column.x, 0, column.z}) != 0;
  }
  /// O(1) resident chunk count (loaded map size, not free-list).
  size_t GetResidentChunkCount() const { return Chunks.size(); }
  TerrainResidencySource GetTerrainResidencySourceSnapshot() const noexcept
  {
    TerrainResidencySource out;out.owner=this;out.clock=GetInputRevisionIdentity();out.revision=GetInputRevision();
    out.Add(TerrainResidencyCell::GeometryChunks,Chunks.size());
    out.Add(TerrainResidencyCell::LoadedAirSlices,LoadedAirSlices.size());
    out.Add(TerrainResidencyCell::DecodedSlices,DecodedTerrainSlices.size());
    out.Add(TerrainResidencyCell::TerrainColumns,ResidentColumnTerrainCounts.size()); // Actual resident terrain source row.
    out.Add(TerrainResidencyCell::GeometryColumns,ResidentColumnChunkCounts.size());
    out.Add(TerrainResidencyCell::LightFields,LightFields.size());
    out.Add(TerrainResidencyCell::FreeList,FreeList.size());
    return out;
  }
  bool IsTerrainResidencySourceCurrent(const TerrainResidencySource &source) const noexcept
  {
    if(!source.Complete()||source.owner!=this||source.revision!=GetInputRevision())return false;
    const auto identity=GetInputRevisionIdentity();
    return !source.clock.owner_before(identity)&&!identity.owner_before(source.clock);
  }
  TerrainCreationSource ReadTerrainCreationSource() const noexcept;
  TerrainAdmittedColumnSource ReadTerrainAdmittedColumnSource() const noexcept
  {return {ReadTerrainCreationSource(),TerrainCreation.AdmittedColumnsUpper().value_or(UINT64_MAX)};}
  bool IsTerrainAdmittedColumnSourceCurrent(const TerrainAdmittedColumnSource &source) const noexcept
  {return source.ColumnsUpper()&&source.Same(ReadTerrainAdmittedColumnSource());}
  bool IsTerrainCreationSourceCurrent(const TerrainCreationSource &source) const noexcept
  {return source.Complete()&&source.Same(ReadTerrainCreationSource());}
  /// Changes for every resident data/light mutation and residency transition.
  /// Keeps a revision counter's identity distinct across manager replacement.
  std::shared_ptr<const uint64_t> GetInputRevisionIdentity() const
  {
    return InputRevision
        ? std::shared_ptr<const uint64_t>(InputRevision, &InputRevision->Value)
        : std::shared_ptr<const uint64_t>{};
  }
  uint64_t GetInputRevision() const
  {
    return InputRevision ? InputRevision->Value : 0;
  }
  bool AttachFluidMediumChanges(const std::shared_ptr<FluidMediumChangeGrid> &previous,
                                const std::shared_ptr<FluidMediumChangeGrid> &next) const
  {
    if (!InputRevision)
      return false;
    const auto current = InputRevision->Medium.lock();
    if (current && current != previous)
      return false;
    InputRevision->Medium = next;
    return true;
  }
  bool OwnsFluidMediumChanges(const std::shared_ptr<FluidMediumChangeGrid> &view) const
  {
    return InputRevision && InputRevision->Medium.lock() == view;
  }
  /// Physical light snapshots read block IDs. Residency and block ID changes
  /// advance both clocks. Packed fluid and light writes advance the general
  /// clock used with full mesh/save input. Identity protects replacement.
  std::shared_ptr<const uint64_t> GetGeometryInputRevisionIdentity() const
  {
    return GeometryInputRevision;
  }
  uint64_t GetGeometryInputRevision() const
  {
    return GeometryInputRevision ? *GeometryInputRevision : 0;
  }
  /// O(1) count of columns with resident geometry slices (not AIR-only data).
  size_t GetResidentColumnCount() const
  {
    return ResidentColumnChunkCounts.size();
  }
  /// Cap the geometry pool and release any surplus when the limit drops.
  void SetMaxFreeListChunks(size_t cap)
  {
    MaxFreeListChunks = cap;
    if (FreeList.size() > cap)
      FreeList.resize(cap);
  }
  size_t GetMaxFreeListChunks() const { return MaxFreeListChunks; }
  size_t GetFreeListSize() const { return FreeList.size(); }
  // Owner-thread generation scratch hook; runs before a new resident chunk
  // and its light field are allocated. Ordinary worlds leave this empty.
  void SetBeforeChunkAllocationFn(std::function<void()> fn) {BeforeChunkAllocation=std::move(fn);}

  static glm::ivec3 WorldToChunk(glm::ivec3 world_pos);
  static glm::ivec3 WorldToLocal(glm::ivec3 world_pos);

private:
  friend class UPopulationScratchBudget;
  // Replacement was prepared before fallible scratch work.
  void ReleaseEmptyMetadataStorage(EmptyMetadataStorage &replacement) noexcept;
  friend class UBlockWorld;
  friend class UChunkBuffer;
  friend class UChunkStorageService;
  friend class UWorld;
  friend class UWorldStreaming;
  friend class UWorldPersistence;
  friend class UWorldCooperativeSession;
  friend class UChunkStreamer;
  friend class UChunkLoadScheduler;
  friend struct TerrainIoInstallSourceProbe;
  friend struct TerrainAdmittedBoundProbe;
  TerrainCreationProducerScope BeginTerrainProducerInput(TerrainCreationProducerKind kind) noexcept
  {return TerrainCreation.BeginProducer(kind);}
  TerrainCreationProducerScope BeginTerrainProducerInput(TerrainCreationProducerKind kind,
      std::optional<uint64_t> admitted_columns) noexcept
  {return TerrainCreation.BeginProducer(kind,GetResidentTerrainColumnCount(),admitted_columns);}
  void ResolveTerrainColumnRead(glm::ivec3 column)
  {
    if (UnresolvedTerrainColumnReads.erase({column.x, 0, column.z}))
      NoteInputMutation();
  }
  UChunk &GetOrCreateChunk(glm::ivec3 chunk_coord);
  void PublishNewSectionLightField(glm::ivec3 coord,
                                   const std::shared_ptr<SectionLightField> &field);
  void NoteTerrainSliceRemoved(glm::ivec3 coord);
  void NoteDecodedTerrainSlice(glm::ivec3 coord);
  bool PrepareDecodedTerrainSlice(glm::ivec3 coord)
  {return DecodedTerrainSlices.try_emplace(coord,DecodedTerrainOwner{true,0}).second;}
  void CancelPreparedDecodedTerrainSlice(glm::ivec3 coord)
  {if(!HasDecodedTerrainSlice(coord))DecodedTerrainSlices.erase(coord);}

  // Keep the weak validation table with the fields so direct manager
  // removals also retire the excess without waiting for another query.
  struct LightMemoEntry
  {
    std::weak_ptr<const RelightComputeResult> input;
    std::shared_ptr<const uint64_t> input_identity;
    bool current{false};
  };
  mutable std::unordered_map<const RelightComputeResult *,LightMemoEntry> LightMemoEntries;
  void TrimLightMemo()
  {
    // At most two entries per removed field. Eviction only forces another
    // dependency validation, never changes a field or its proof.
    const auto limit=LightMemoCapacity(LightFields.size());
    while (LightMemoEntries.size()>limit)
      LightMemoEntries.erase(LightMemoEntries.begin());
  }
  void NoteLightInputMutation()
  {
    if (!InputRevision)
      InputRevision = std::make_shared<ChunkInputRevisionClock>();
    ++InputRevision->Value;
  }
  void NoteInputMutation()
  {
    NoteLightInputMutation();
    if (!GeometryInputRevision)
      GeometryInputRevision = std::make_shared<uint64_t>(0);
    ++*GeometryInputRevision;
  }
  std::shared_ptr<ChunkInputRevisionClock> InputRevision{
      std::make_shared<ChunkInputRevisionClock>()};
  std::shared_ptr<uint64_t> GeometryInputRevision{
      std::make_shared<uint64_t>(0)};
  TerrainCreationState TerrainCreation;
  std::shared_ptr<UConcurrentAllocationCountingResource> MetadataMemory{
      std::make_shared<UConcurrentAllocationCountingResource>()};
  template<class T> using ColumnMap=std::unordered_map<glm::ivec3,T,IVec3Hash,
      std::equal_to<glm::ivec3>,USharedCountingAllocator<std::pair<const glm::ivec3,T>>>;
  ColumnMap<std::unique_ptr<UChunk>> Chunks{ColumnMap<std::unique_ptr<UChunk>>::allocator_type{MetadataMemory}};
  ColumnMap<std::shared_ptr<SectionLightField>> LightFields{ColumnMap<std::shared_ptr<SectionLightField>>::allocator_type{MetadataMemory}};
  ColumnMap<LoadedAirSlice> LoadedAirSlices{ColumnMap<LoadedAirSlice>::allocator_type{MetadataMemory}};
  struct DecodedTerrainOwner
  {
    bool geometry{false};
    uint64_t incarnation{0};
  };
  ColumnMap<DecodedTerrainOwner> DecodedTerrainSlices{ColumnMap<DecodedTerrainOwner>::allocator_type{MetadataMemory}};
  using ColumnSet=std::unordered_set<glm::ivec3,IVec3Hash,std::equal_to<glm::ivec3>,USharedCountingAllocator<glm::ivec3>>;
  ColumnSet UnresolvedTerrainColumnReads{ColumnSet::allocator_type{MetadataMemory}};
  using LightScan=std::deque<std::pair<glm::ivec3,uint64_t>,USharedCountingAllocator<std::pair<glm::ivec3,uint64_t>>>;
  LightScan AbsentLightFieldScan{LightScan::allocator_type{MetadataMemory}};
  ColumnMap<size_t> ResidentColumnChunkCounts{ColumnMap<size_t>::allocator_type{MetadataMemory}};
  ColumnMap<size_t> ResidentColumnTerrainCounts{ColumnMap<size_t>::allocator_type{MetadataMemory}};
  using RecycleList=std::vector<std::unique_ptr<UChunk>,USharedCountingAllocator<std::unique_ptr<UChunk>>>;
  // Pooled chunks have no field. Attach a fresh field before reinitialization.
  RecycleList FreeList{RecycleList::allocator_type{MetadataMemory}};
  size_t MaxFreeListChunks{256};
  std::function<void()> BeforeChunkAllocation;
};

class UChunkManager::EmptyMetadataStorage
{
  friend class UChunkManager;
public:
  explicit EmptyMetadataStorage(const UChunkManager &manager);
  EmptyMetadataStorage(const EmptyMetadataStorage &)=delete;
  EmptyMetadataStorage &operator=(const EmptyMetadataStorage &)=delete;
private:
  decltype(UChunkManager::Chunks) Chunks;
  decltype(UChunkManager::LightFields) LightFields;
  decltype(UChunkManager::LoadedAirSlices) LoadedAirSlices;
  decltype(UChunkManager::DecodedTerrainSlices) DecodedTerrainSlices;
  decltype(UChunkManager::UnresolvedTerrainColumnReads) UnresolvedTerrainColumnReads;
  decltype(UChunkManager::AbsentLightFieldScan) AbsentLightFieldScan;
  decltype(UChunkManager::ResidentColumnChunkCounts) ResidentColumnChunkCounts;
  decltype(UChunkManager::ResidentColumnTerrainCounts) ResidentColumnTerrainCounts;
  decltype(UChunkManager::FreeList) FreeList;
};

} // namespace cutum

#endif
