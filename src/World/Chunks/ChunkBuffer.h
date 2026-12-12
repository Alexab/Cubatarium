#pragma once

#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/LoadedAirSlice.h"
#include "World/Chunks/GenerationColumnWriteSource.h"
#include "World/Chunks/GenerationColumnSourcePublication.h"
#include "World/IO/TerrainSliceInstallDomain.h"
#include "World/Core/IUBlockWriter.h"
#include "Core/Memory/BufferAllocationBudget.h"
#include <memory>
#include <array>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutum
{

class UBlockWorld;
class UBlockRegistry;
class UJobThreadPool;
class IUChunkPopulator;
struct ChunkPopulateRequest;
struct ChunkPopulateResult;
template<class T> class UCompletedJobQueue;

class UBlockWorldWriter : public IUBlockWriter
{
public:
  explicit UBlockWorldWriter(UBlockWorld &world);

  void SetBlock(glm::ivec3 worldPos, BlockId id) override;
  BlockId GetBlock(glm::ivec3 worldPos) const override;

private:
  UBlockWorld &World;
};

class UChunkBuffer : public IUBlockWriter
{
public:
  UChunkBuffer() = default;
  UChunkBuffer(const UChunkBuffer &other);
  UChunkBuffer &operator=(const UChunkBuffer &other);
  UChunkBuffer(UChunkBuffer &&) noexcept = default;
  UChunkBuffer &operator=(UChunkBuffer &&other) noexcept;
  UAllocationCountingResource::Snapshot GetAllocationSnapshot() const;
  size_t GetOwnedAllocationBytes() const;
  bool OwnsStorageIn(const UBufferAllocationBudget &budget) const;
  void SetBlock(glm::ivec3 worldPos, BlockId id) override;
  void SetFluidPacked(glm::ivec3 worldPos, uint8_t packed);
  void SetLightPacked(glm::ivec3 worldPos, uint8_t packed);
  void SetChunkLightData(glm::ivec3 chunkCoord,
                         const std::array<uint8_t, CHUNK_VOLUME> &light);
  void SetChunkWeatherState(glm::ivec3 chunkCoord, float wetness,
                            double last_update_sec);
  /// Mark a worker-generated buffer so object voxels crossing a chunk edge
  /// cannot race with the owning chunk's terrain when results are committed.
  void SetWorldGenOwnerChunk(
      glm::ivec3 chunkCoord, const UBlockRegistry &registry,
      const std::vector<std::pair<BlockId, int>> &treeBlockRanks = {});
  void SetWorldGenOwnerChunk(glm::ivec3 chunkCoord,const UBlockRegistry &registry,
      const std::pair<BlockId,int> *treeBlockRanks,size_t rankCount);
  BlockId GetBlock(glm::ivec3 worldPos) const override;
  uint8_t GetFluidPacked(glm::ivec3 worldPos) const;
  uint8_t GetLightPacked(glm::ivec3 worldPos) const;
  bool HasChunkLightData() const { return Payload && Payload->State.HasChunkLight; }
  bool HasGeometryPayload() const
  {
    return Payload && (!Payload->Blocks.empty() || !Payload->FluidPacked.empty());
  }
  bool IsEmpty() const
  {
    return !Payload || (Payload->Blocks.empty() && Payload->LightPacked.empty() &&
        !Payload->State.HasChunkLight && !Payload->State.HasChunkWeather);
  }
  bool HasYBounds() const { return Payload && Payload->State.HasBounds; }
  int GetMinY() const { return Payload ? Payload->State.MinY : 0; }
  int GetMaxY() const { return Payload ? Payload->State.MaxY : -1; }
  std::optional<glm::ivec3> FindNewTerrainColumn(const UChunkManager &chunks) const;
  bool AddsTerrainColumn(const UChunkManager &chunks) const
  { return FindNewTerrainColumn(chunks).has_value(); }
  GenerationColumnWriteSource GetGenerationColumnWriteSource() const noexcept
  {return Payload?Payload->State.GenerationSource:GenerationColumnWriteSource{};}
  void ApplyTo(UBlockWorld &world) const;
  /// Fast path for buffers known to contain one chunk (disk slice loads).
  void ApplyToChunk(UBlockWorld &world, glm::ivec3 chunkCoord) const;
  void Clear();
  /// Refuses unvalidated, subsequently edited, nonempty or foreign buffers.
  std::optional<LoadedAirSlice> GetDecodedAirSlice(glm::ivec3 coord) const;
  bool HasDecodedTerrainFrame(glm::ivec3 coord) const
  {
    return Payload && Payload->State.DecodedFrameValid && Payload->State.DecodedCoord == coord &&
        !Payload->State.HasWorldGenOwnerChunk;
  }
  TerrainSliceWriteSource ReadDecodedTerrainWriteSource(glm::ivec3 coord) const noexcept
  {
    return {this,coord,TerrainSliceInstallDomain::Read(),HasDecodedTerrainFrame(coord),
            TerrainSliceInstallDomain::Addressable(coord,CHUNK_SIZE)};
  }
  bool IsDecodedTerrainWriteSourceCurrent(const TerrainSliceWriteSource &source) const noexcept
  {
    return source.Complete() && source.buffer==this && HasDecodedTerrainFrame(source.coord) &&
           source.domain.Same(TerrainSliceInstallDomain::Read()) &&
           TerrainSliceInstallDomain::Addressable(source.coord,CHUNK_SIZE);
  }

private:
  friend class UAsyncChunkIO;
  void BindIoReadIdentity(uint64_t identity) noexcept
  {if(Payload)Payload->IoReadIdentity=identity;}
  bool IsIoReadIdentity(uint64_t identity) const noexcept
  {return identity&&Payload&&Payload->IoReadIdentity==identity;}
  friend class UChunkLoadScheduler;
  bool IsGenerationColumnSourceBoundTo(const std::shared_ptr<GenerationResultSourceOwner> &owner,
      GenerationColumnSourceBank::Ticket ticket,glm::ivec3 coord) const
  {
    if(!Payload||!owner||!Payload->State.HasWorldGenOwnerChunk||Payload->State.WorldGenOwnerChunk!=coord)return false;
    const auto &observer=Payload->SourceObserver;
    return !observer.unknown_sent&&!observer.owner.owner_before(owner)&&!owner.owner_before(observer.owner)&&
      observer.serial==ticket.serial&&observer.index==ticket.index&&
      owner->bank.IsPublished(ticket,Payload->State.GenerationSource);
  }
  friend void EnqueueCooperativePopulate(UJobThreadPool &,IUChunkPopulator *,const ChunkPopulateRequest &,UCompletedJobQueue<ChunkPopulateResult> *);
  void RetainCooperativeSourceLease(const std::shared_ptr<GenerationColumnSourceLease> &lease)
  {CooperativeLoan=lease;if(Payload){Payload->SourceObserver=GenerationColumnSourceObserver(lease);Payload->SourceObserver.cooperative_original=true;}}
  friend class UWorldCooperativeSession;
  bool IsCooperativeGenerationSourceBoundTo(const std::shared_ptr<GenerationColumnSourceLease> &lease,glm::ivec3 coord) const
  {
    return lease&&!lease->Invalidated()&&CooperativeLoan==lease&&Payload&&
      Payload->SourceObserver.lifetime==lease&&Payload->SourceObserver.cooperative_original&&
      IsGenerationColumnSourceBoundTo(lease->owner,lease->ticket,coord);
  }
  friend class UPipelineChunkPopulator;
  void BindGenerationColumnSourceObserver(const GenerationColumnSourceObserver &source)
  {CooperativeLoan=source.lifetime;if(Payload)Payload->SourceObserver=source;}
  void NoteGenerationColumnWrite(glm::ivec3 column)
  {
    auto &source=Payload->State.GenerationSource;source.ObserveColumn(column);
    if(!source.Supported())Payload->SourceObserver.Unknown();
  }
  void DeclareGenerationColumnSource(const std::optional<WorldGenWriteExtent> &extent) noexcept
  {
    if(!Payload)return;
    auto &state=Payload->State;
    // Declaration may only precede all terrain/light/weather writes.
    if(state.HasWorldGenOwnerChunk&&!state.HasBounds&&!state.HasChunkLight&&!state.HasChunkWeather&&
       Payload->Blocks.empty()&&Payload->FluidPacked.empty()&&Payload->LightPacked.empty())
      state.GenerationSource=GenerationColumnWriteSource::From(state.WorldGenOwnerChunk,extent);
    else state.GenerationSource={};
    Payload->SourceObserver.Publish(state.GenerationSource);
  }
  friend struct AsyncIoStorageInspector;
  friend class UBinaryChunkSerializer;
  friend class AllocatorOwnerCensus;
  friend class UJsonChunkSerializer;
  struct FrameState
  {
    bool DecodedFrameValid{false};
    glm::ivec3 DecodedCoord{0};
    bool HasChunkLight{false};
    glm::ivec3 ChunkLightCoord{0};
    std::array<uint8_t, CHUNK_VOLUME> ChunkLight{};
    bool HasChunkWeather{false};
    glm::ivec3 ChunkWeatherCoord{0};
    float ChunkWetness{0.0f};
    double ChunkWeatherLastUpdateSec{0.0};
    bool HasBounds{false};
    int MinY{0}, MaxY{-1};
    glm::ivec3 WorldGenOwnerChunk{0};
    bool HasWorldGenOwnerChunk{false};
    GenerationColumnWriteSource GenerationSource;
  };
  struct Storage
  {
    FrameState State;
    // A weak exact lease ticket,never an input/payload owner. Independent
    // copies intentionally do not copy this publication binding.
    GenerationColumnSourceObserver SourceObserver;
    // A copy is new decoded storage, so CreateStorage intentionally does not
    // copy this private publication identity. A real move transfers it.
    uint64_t IoReadIdentity{};
    BufferBudgetContext Budget;
    UBufferAllocationResource Memory;
    std::pmr::unordered_map<glm::ivec3,BlockId,IVec3Hash> Blocks{&Memory};
    std::pmr::unordered_map<glm::ivec3,uint8_t,IVec3Hash> FluidPacked{&Memory};
    std::pmr::unordered_map<glm::ivec3,uint8_t,IVec3Hash> LightPacked{&Memory};
    std::pmr::unordered_map<BlockId,int> WorldGenTreeBlockRanks{&Memory};
    explicit Storage(BufferBudgetContext budget) : Budget(std::move(budget)),Memory(Budget) {}
    Storage(const Storage &)=delete;
  };
  struct StorageDelete { void operator()(Storage *storage) const noexcept; };
  using StoragePtr=std::unique_ptr<Storage,StorageDelete>;
  StoragePtr Payload;
  // Empty returned buffers must keep the same physical family as their result
  // shell. Later storage construction binds this loan before the first write.
  std::shared_ptr<GenerationColumnSourceLease> CooperativeLoan;
  static StoragePtr CreateStorage(const Storage *source=nullptr);
  void EnsureStorage() { if(!Payload){Payload=CreateStorage();if(CooperativeLoan)Payload->SourceObserver=GenerationColumnSourceObserver(CooperativeLoan);} }
  void MarkDecodedFrame(glm::ivec3 coord)
  {
    EnsureStorage(); Payload->State.DecodedCoord=coord; Payload->State.DecodedFrameValid=true;
  }
};

} // namespace cutum
