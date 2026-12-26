#include "World/Chunks/ChunkBuffer.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace cutum
{

namespace
{

int TreeFeatureBlockRank(BlockId id,
                         const std::pmr::unordered_map<BlockId, int> &treeBlockRanks)
{
  if (id == BLOCK_AIR)
  {
    return 0;
  }
  const auto it = treeBlockRanks.find(id);
  return it == treeBlockRanks.end() ? 0 : it->second;
}

bool ShouldApplyGeneratedBlock(
    BlockId current, BlockId incoming, bool ownerChunk,
    const std::pmr::unordered_map<BlockId, int> &treeBlockRanks)
{
  if (current == BLOCK_AIR)
    return true;

  // Only the owner may replace ordinary terrain. Two tree features
  // compete by rank and then by ID in either commit order.
  const int currentRank = TreeFeatureBlockRank(current, treeBlockRanks);
  const int incomingRank = TreeFeatureBlockRank(incoming, treeBlockRanks);
  if (currentRank == 0 || incomingRank == 0)
    return ownerChunk;
  return incomingRank != currentRank ? incomingRank > currentRank : incoming < current;
}

} // namespace

TerrainSliceInstallDomain TerrainSliceInstallDomain::Read() noexcept
{
  TerrainSliceInstallDomain out;
  out.decoded_columns=1;out.covered|=1; // Actual validated decoded-slice install source.
  out.absent_columns=1;out.covered|=2;
  return out;
}

UBlockWorldWriter::UBlockWorldWriter(UBlockWorld &world) : World(world) {}

void UBlockWorldWriter::SetBlock(glm::ivec3 worldPos, BlockId id)
{
  World.SetBlock(worldPos, id);
}

BlockId UBlockWorldWriter::GetBlock(glm::ivec3 worldPos) const
{
  return World.GetBlock(worldPos);
}

UChunkBuffer::StoragePtr UChunkBuffer::CreateStorage(const Storage *source)
{
  auto owner=ActiveBufferBudget;
  if(!owner.budget && source) owner=source->Budget;
  if(owner.budget) owner.budget->Reserve(*owner.job,sizeof(Storage));
  static_assert(alignof(Storage) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);
  void *allocation = nullptr;
  Storage *raw;
  try
  {
    allocation = ::operator new(sizeof(Storage));
    if (owner.budget)
      owner.budget->AddLiveRequest(sizeof(Storage));
    raw = ::new (allocation) Storage(owner);
  }
  catch (...)
  {
    if (allocation)
    {
      ::operator delete(allocation);
      if (owner.budget)
        owner.budget->RemoveLiveRequest(sizeof(Storage));
    }
    if (owner.budget)
      owner.budget->Release(*owner.job, sizeof(Storage));
    throw;
  }
  StoragePtr storage(raw);
  if(source) {
    if(source->SourceObserver.lifetime){storage->SourceObserver=source->SourceObserver;storage->SourceObserver.cooperative_original=false;}
    storage->State=source->State; storage->Blocks=source->Blocks;
    storage->FluidPacked=source->FluidPacked; storage->LightPacked=source->LightPacked;
    storage->WorldGenTreeBlockRanks=source->WorldGenTreeBlockRanks;
  }
  return storage;
}

void UChunkBuffer::StorageDelete::operator()(Storage *storage) const noexcept
{
  auto owner=storage->Budget;
  std::destroy_at(storage);
  ::operator delete(storage);
  if (owner.budget)
  {
    owner.budget->RemoveLiveRequest(sizeof(Storage));
    owner.budget->Release(*owner.job, sizeof(Storage));
  }
}

UChunkBuffer::UChunkBuffer(const UChunkBuffer &other)
    : Payload(other.Payload ? CreateStorage(other.Payload.get()) : StoragePtr{}),CooperativeLoan(other.CooperativeLoan) {}

UChunkBuffer &UChunkBuffer::operator=(const UChunkBuffer &other)
{
  if(this!=&other) {
    auto copy=other.Payload ? CreateStorage(other.Payload.get()) : StoragePtr{};
    if(CooperativeLoan && CooperativeLoan!=other.CooperativeLoan)CooperativeLoan->Unknown();
    Payload=std::move(copy);
    CooperativeLoan=other.CooperativeLoan;
  }
  return *this;
}

UChunkBuffer &UChunkBuffer::operator=(UChunkBuffer &&other) noexcept
{
  if(this!=&other){if(CooperativeLoan && CooperativeLoan!=other.CooperativeLoan)CooperativeLoan->Unknown();
    Payload=std::move(other.Payload);CooperativeLoan=std::move(other.CooperativeLoan);}
  return *this;
}

UAllocationCountingResource::Snapshot UChunkBuffer::GetAllocationSnapshot() const
{
  return Payload ? Payload->Memory.GetSnapshot() : UAllocationCountingResource::Snapshot{};
}

size_t UChunkBuffer::GetOwnedAllocationBytes() const
{
  return Payload ? sizeof(Storage)+Payload->Memory.GetSnapshot().live_bytes : 0;
}

bool UChunkBuffer::OwnsStorageIn(const UBufferAllocationBudget &budget) const
{
  return Payload && Payload->Budget.budget.get() == &budget;
}

void UChunkBuffer::SetBlock(glm::ivec3 worldPos, BlockId id)
{
  EnsureStorage();
  NoteGenerationColumnWrite(UChunkManager::WorldToChunk(worldPos));
  Payload->State.DecodedFrameValid = false;
  if (id == BLOCK_AIR)
  {
    Payload->Blocks.erase(worldPos);
    Payload->FluidPacked.erase(worldPos);
    Payload->LightPacked.erase(worldPos);
    return;
  }
  Payload->Blocks[worldPos] = id;
  if (!Payload->State.HasBounds)
  {
    Payload->State.HasBounds = true;
    Payload->State.MinY = worldPos.y;
    Payload->State.MaxY = worldPos.y;
    return;
  }
  Payload->State.MinY = std::min(Payload->State.MinY, worldPos.y);
  Payload->State.MaxY = std::max(Payload->State.MaxY, worldPos.y);
}

void UChunkBuffer::SetFluidPacked(glm::ivec3 worldPos, uint8_t packed)
{
  EnsureStorage();
  NoteGenerationColumnWrite(UChunkManager::WorldToChunk(worldPos));
  Payload->State.DecodedFrameValid = false;
  if (packed == 0)
  {
    Payload->FluidPacked.erase(worldPos);
    return;
  }
  Payload->FluidPacked[worldPos] = packed;
}

void UChunkBuffer::SetLightPacked(glm::ivec3 worldPos, uint8_t packed)
{
  EnsureStorage();
  NoteGenerationColumnWrite(UChunkManager::WorldToChunk(worldPos));
  Payload->State.DecodedFrameValid = false;
  // Zero is an explicit light removal when applying over resident data.
  Payload->LightPacked[worldPos] = packed;
}

void UChunkBuffer::SetChunkLightData(
    glm::ivec3 chunkCoord, const std::array<uint8_t, CHUNK_VOLUME> &light)
{
  EnsureStorage();
  Payload->State.DecodedFrameValid = false;
  Payload->State.HasChunkLight = true;
  NoteGenerationColumnWrite(chunkCoord);
  Payload->State.ChunkLightCoord = chunkCoord;
  Payload->State.ChunkLight = light;
}

void UChunkBuffer::SetChunkWeatherState(glm::ivec3 chunkCoord, float wetness,
                                        double last_update_sec)
{
  EnsureStorage();
  Payload->State.DecodedFrameValid = false;
  Payload->State.HasChunkWeather = true;
  NoteGenerationColumnWrite(chunkCoord);
  Payload->State.ChunkWeatherCoord = chunkCoord;
  Payload->State.ChunkWetness =
      std::clamp(std::isfinite(wetness) ? wetness : 0.0f, 0.0f, 1.0f);
  Payload->State.ChunkWeatherLastUpdateSec =
      std::isfinite(last_update_sec) ? std::max(0.0, last_update_sec) : 0.0;
}

void UChunkBuffer::SetWorldGenOwnerChunk(
    glm::ivec3 chunkCoord, const UBlockRegistry &registry,
    const std::vector<std::pair<BlockId, int>> &treeBlockRanks)
{
  SetWorldGenOwnerChunk(chunkCoord,registry,treeBlockRanks.data(),treeBlockRanks.size());
}

void UChunkBuffer::SetWorldGenOwnerChunk(glm::ivec3 chunkCoord,const UBlockRegistry &registry,
    const std::pair<BlockId,int> *treeBlockRanks,size_t rankCount)
{
  EnsureStorage();
  Payload->State.GenerationSource={};
  Payload->SourceObserver.Unknown();
  Payload->State.DecodedFrameValid = false;
  Payload->State.WorldGenOwnerChunk = chunkCoord;
  Payload->State.HasWorldGenOwnerChunk = true;
  Payload->WorldGenTreeBlockRanks.clear();
  const std::array<std::pair<const char *, int>, 4> builtins = {
      {{"tree_log", 3},
       {"tree_bark", 3},
       {"tree_branch", 2},
       {"tree_leaves", 1}}};
  for (const auto &[name, rank] : builtins)
  {
    const BlockId id = registry.GetIdByTypeName(name);
    if (id != BLOCK_AIR)
    {
      Payload->WorldGenTreeBlockRanks[id] = rank;
    }
  }
  for (size_t index=0;index<rankCount;++index)
  {
    const auto &[id,rank]=treeBlockRanks[index];
    if (id != BLOCK_AIR && rank > 0)
    {
      Payload->WorldGenTreeBlockRanks[id] = std::max(Payload->WorldGenTreeBlockRanks[id], rank);
    }
  }
}

BlockId UChunkBuffer::GetBlock(glm::ivec3 worldPos) const
{
  if(!Payload) return BLOCK_AIR;
  const auto it = Payload->Blocks.find(worldPos);
  if (it == Payload->Blocks.end())
  {
    return BLOCK_AIR;
  }
  return it->second;
}

uint8_t UChunkBuffer::GetFluidPacked(glm::ivec3 worldPos) const
{
  if(!Payload) return 0;
  const auto it = Payload->FluidPacked.find(worldPos);
  if (it == Payload->FluidPacked.end())
  {
    return 0;
  }
  return it->second;
}

uint8_t UChunkBuffer::GetLightPacked(glm::ivec3 worldPos) const
{
  if(!Payload) return 0;
  if (Payload->State.HasChunkLight)
  {
    const glm::ivec3 local = worldPos - Payload->State.ChunkLightCoord * CHUNK_SIZE;
    if (local.x >= 0 && local.x < CHUNK_SIZE && local.y >= 0 &&
        local.y < CHUNK_SIZE && local.z >= 0 && local.z < CHUNK_SIZE)
    {
      const int index = local.x + CHUNK_SIZE * (local.y + CHUNK_SIZE * local.z);
      return Payload->State.ChunkLight[static_cast<size_t>(index)];
    }
  }
  const auto it = Payload->LightPacked.find(worldPos);
  if (it == Payload->LightPacked.end())
  {
    return 0;
  }
  return it->second;
}

std::optional<glm::ivec3> UChunkBuffer::FindNewTerrainColumn(const UChunkManager &chunks) const
{
  if (!Payload)
    return std::nullopt;
  const auto new_column = [&](glm::ivec3 coord) -> std::optional<glm::ivec3> {
    coord.y = 0;
    return chunks.HasResidentTerrainColumn(coord) ? std::nullopt : std::optional{coord};
  };
  const auto new_column_for_writes = [&](const auto &writes) -> std::optional<glm::ivec3> {
    for (const auto &entry : writes)
      if (auto column = new_column(UChunkManager::WorldToChunk(entry.first)))
        return column;
    return std::nullopt;
  };
  const auto &state = Payload->State;
  // Conservative upper bound. ApplyTo can suppress cross-column writes
  // when the live world's disk index owns their destination.
  if (state.HasChunkLight)
    if (auto column = new_column(state.ChunkLightCoord))
      return column;
  if (state.HasChunkWeather)
    if (auto column = new_column(state.ChunkWeatherCoord))
      return column;
  if (auto column = new_column_for_writes(Payload->Blocks))
    return column;
  return new_column_for_writes(Payload->LightPacked);
}

void UChunkBuffer::ApplyTo(UBlockWorld &world) const
{
  if(!Payload) return;
  std::optional<glm::ivec3> last_neighbor;
  bool saved_neighbor = false;
  // Generated columns usually contain long runs in the same section. Reuse
  // only established non-air sections within this synchronous apply. Never
  // carry a pointer over a call that can allocate or notify the world.
  UChunk *current = nullptr;
  glm::ivec3 current_coord{};
  const bool has_fluid = !Payload->FluidPacked.empty();
  for (const auto &entry : Payload->Blocks)
  {
    const auto target = UChunkManager::WorldToChunk(entry.first);
    const auto &owner = Payload->State.WorldGenOwnerChunk;
    const bool ownerChunk = !Payload->State.HasWorldGenOwnerChunk || target == owner;
    if (!ownerChunk && (target.x != owner.x || target.z != owner.z))
    {
      // Missing RAM still reads as AIR during disk load. A tree fragment
      // here would create an unvalidated section before its full frame
      // arrives. Respect saved terrain (including saved air) in either
      // commit order. Recheck ownership for each new generation result.
      const glm::ivec3 column(target.x, 0, target.z);
      if (last_neighbor != column)
      {
        current = nullptr;
        last_neighbor = column;
        saved_neighbor = world.HasSavedColumn(column);
      }
      if (saved_neighbor)
        continue;
    }
    if (!current || current_coord != target)
    {
      current = world.GetChunkManager().GetChunk(target);
      current_coord = target;
    }
    if (current && !current->IsAirOnly())
    {
      if (Payload->State.HasWorldGenOwnerChunk &&
          !ShouldApplyGeneratedBlock(current->GetBlockLocal(UChunkManager::WorldToLocal(entry.first)),
                                     entry.second, ownerChunk, Payload->WorldGenTreeBlockRanks))
        continue;
      world.SetBlockInChunk(*current, entry.first, entry.second);
    }
    else
    {
      // The manager owns allocation and the first non-air notification.
      // Do not keep a chunk pointer across that callback.
      if (!current && TraceChunkResidencyEnabled(target))
        TraceChunkResidency(
            Payload->State.HasWorldGenOwnerChunk ? "worldgen_buffer_missing" : "buffer_missing",
            target, Payload->State.WorldGenOwnerChunk, entry.second, &world.GetChunkManager());
      current = nullptr;
      world.SetBlock(entry.first, entry.second);
    }
    if (!has_fluid)
      continue;
    const auto fluid_it = Payload->FluidPacked.find(entry.first);
    if (fluid_it != Payload->FluidPacked.end() && fluid_it->second != 0)
    {
      const auto fluid = UnpackFluidCellState(fluid_it->second);
      if (current)
        world.SetFluidStateInChunk(*current, entry.first, fluid);
      else
        world.SetFluidState(entry.first, fluid);
    }
  }
  if (Payload->State.HasChunkLight)
  {
    world.GetChunkManager().EnsureChunk(Payload->State.ChunkLightCoord);
    if (UChunk *chunk = world.GetChunkManager().GetChunk(Payload->State.ChunkLightCoord))
    {
      chunk->ReplaceLightData(Payload->State.ChunkLight);
    }
  }
  if (Payload->State.HasChunkWeather)
  {
    world.GetChunkManager().EnsureChunk(Payload->State.ChunkWeatherCoord);
    if (UChunk *chunk = world.GetChunkManager().GetChunk(Payload->State.ChunkWeatherCoord))
    {
      chunk->SetWeatherState(Payload->State.ChunkWetness, Payload->State.ChunkWeatherLastUpdateSec);
    }
  }
  for (const auto &entry : Payload->LightPacked)
  {
    const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(entry.first);
    world.GetChunkManager().EnsureChunk(chunk_coord);
    UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    if (!chunk)
    {
      continue;
    }
    const glm::ivec3 local = UChunkManager::WorldToLocal(entry.first);
    chunk->SetLightLocal(local, entry.second & 0x0F, entry.second >> 4);
  }
}

void UChunkBuffer::ApplyToChunk(UBlockWorld &world, glm::ivec3 chunkCoord) const
{
  if (IsEmpty())
  {
    return;
  }

  UChunkManager &chunks = world.GetChunkManager();
  // A geometry-free AIR owner is a complete empty base too. Existing geometry
  // may contain an unvalidated partial generation or local edits, so applying
  // a sparse decoded overlay there cannot mint new full-frame authority.
  const bool fresh_target = !chunks.HasChunk(chunkCoord);
  const bool decoded_input=Payload->State.DecodedFrameValid && Payload->State.DecodedCoord == chunkCoord && fresh_target &&
      !Payload->State.HasWorldGenOwnerChunk && HasGeometryPayload();
  const bool prepared=decoded_input&&chunks.PrepareDecodedTerrainSlice(chunkCoord);
  try
  {
    chunks.EnsureChunk(chunkCoord);
    UChunk *chunk = chunks.GetChunk(chunkCoord);
    if (!chunk)
    {
      if(prepared)chunks.CancelPreparedDecodedTerrainSlice(chunkCoord);
      return;
    }

    for (const auto &entry : Payload->Blocks)
    {
      assert(UChunkManager::WorldToChunk(entry.first) == chunkCoord);
      world.SetBlockInChunk(*chunk, entry.first, entry.second);
      const auto fluid_it = Payload->FluidPacked.find(entry.first);
      if (fluid_it != Payload->FluidPacked.end() && fluid_it->second != 0)
      {
        world.SetFluidStateInChunk(*chunk, entry.first,
                                   UnpackFluidCellState(fluid_it->second));
      }
    }

    if (Payload->State.HasChunkLight)
    {
      assert(Payload->State.ChunkLightCoord == chunkCoord);
      chunk->ReplaceLightData(Payload->State.ChunkLight);
    }
    if (Payload->State.HasChunkWeather)
    {
      assert(Payload->State.ChunkWeatherCoord == chunkCoord);
      chunk->SetWeatherState(Payload->State.ChunkWetness, Payload->State.ChunkWeatherLastUpdateSec);
    }

    for (const auto &entry : Payload->LightPacked)
    {
      const glm::ivec3 entry_chunk = UChunkManager::WorldToChunk(entry.first);
      assert(entry_chunk == chunkCoord);
      if (entry_chunk != chunkCoord)
      {
        const glm::ivec3 fallback_chunk_coord = entry_chunk;
        chunks.EnsureChunk(fallback_chunk_coord);
        UChunk *fallback_chunk = chunks.GetChunk(fallback_chunk_coord);
        if (fallback_chunk)
        {
          fallback_chunk->SetLightLocal(UChunkManager::WorldToLocal(entry.first),
                                        entry.second & 0x0F, entry.second >> 4);
        }
        continue;
      }
      chunk->SetLightLocal(UChunkManager::WorldToLocal(entry.first),
                           entry.second & 0x0F, entry.second >> 4);
    }
    if (decoded_input)
      chunks.NoteDecodedTerrainSlice(chunkCoord);
  }
  catch(...){if(prepared)chunks.CancelPreparedDecodedTerrainSlice(chunkCoord);throw;}
}

std::optional<LoadedAirSlice>
UChunkBuffer::GetDecodedAirSlice(glm::ivec3 coord) const
{
  if(!Payload) return std::nullopt;
  if (!Payload->State.DecodedFrameValid || Payload->State.DecodedCoord != coord || !Payload->Blocks.empty() ||
      !Payload->FluidPacked.empty() || !Payload->LightPacked.empty() || Payload->State.HasWorldGenOwnerChunk ||
      (Payload->State.HasChunkLight && Payload->State.ChunkLightCoord != coord) ||
      (Payload->State.HasChunkWeather && Payload->State.ChunkWeatherCoord != coord))
    return std::nullopt;
  LoadedAirSlice result;
  result.Coord = coord;
  result.ExplicitDecode = true;
  if (Payload->State.HasChunkLight)
    result.LegacyLight =
        std::make_shared<const std::array<uint8_t, CHUNK_VOLUME>>(Payload->State.ChunkLight);
  result.HasWeather = Payload->State.HasChunkWeather;
  result.Wetness = Payload->State.ChunkWetness;
  result.WeatherLastUpdateSec = Payload->State.ChunkWeatherLastUpdateSec;
  return result;
}

void UChunkBuffer::Clear()
{
  if(CooperativeLoan)CooperativeLoan->Unknown();
  Payload.reset();
  CooperativeLoan.reset();
}

} // namespace cutum
