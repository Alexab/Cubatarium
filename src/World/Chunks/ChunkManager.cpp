#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <vector>
#include <stdexcept>

namespace cutum
{
namespace
{
// Allocate a new node and any required buckets with the real map allocator,
// then keep that node unpublished until the whole terrain owner is ready.
template<class Map,class... Args>
auto PrepareTerrainMapNode(Map &map,glm::ivec3 coord,Args&&... args)
{
  const auto inserted=map.try_emplace(coord,std::forward<Args>(args)...);
  return inserted.second?map.extract(inserted.first):typename Map::node_type{};
}
}
bool UChunkManager::VisitResidentChunks(
    std::optional<glm::ivec3> &cursor, size_t budget,
    const std::function<void(const UChunk &)> &fn) const
{
  auto position = cursor ? Chunks.find(*cursor) : Chunks.end();
  if (position == Chunks.end()) position = Chunks.begin();
  else ++position;
  for (size_t visited = 0; position != Chunks.end() && visited < budget; ++visited)
  {
    const auto coord = position->first;
    const auto revision = GetGeometryInputRevision();
    fn(*position->second);
    if (GetGeometryInputRevision() != revision)
    {
      cursor.reset();
      return false;
    }
    cursor = coord;
    ++position;
  }
  if (position != Chunks.end()) return false;
  cursor.reset();
  return true;
}


UChunkManager::EmptyMetadataStorage::EmptyMetadataStorage(const UChunkManager &manager)
    : Chunks(manager.Chunks.get_allocator()),LightFields(manager.LightFields.get_allocator()),
      LoadedAirSlices(manager.LoadedAirSlices.get_allocator()),DecodedTerrainSlices(manager.DecodedTerrainSlices.get_allocator()),
      UnresolvedTerrainColumnReads(manager.UnresolvedTerrainColumnReads.get_allocator()),AbsentLightFieldScan(manager.AbsentLightFieldScan.get_allocator()),
      ResidentColumnChunkCounts(manager.ResidentColumnChunkCounts.get_allocator()),ResidentColumnTerrainCounts(manager.ResidentColumnTerrainCounts.get_allocator()),
      FreeList(manager.FreeList.get_allocator()) {}

void UChunkManager::ReleaseEmptyMetadataStorage(EmptyMetadataStorage &replacement) noexcept
{
  Chunks.swap(replacement.Chunks);LightFields.swap(replacement.LightFields);LoadedAirSlices.swap(replacement.LoadedAirSlices);
  DecodedTerrainSlices.swap(replacement.DecodedTerrainSlices);UnresolvedTerrainColumnReads.swap(replacement.UnresolvedTerrainColumnReads);
  AbsentLightFieldScan.swap(replacement.AbsentLightFieldScan);ResidentColumnChunkCounts.swap(replacement.ResidentColumnChunkCounts);
  ResidentColumnTerrainCounts.swap(replacement.ResidentColumnTerrainCounts);FreeList.swap(replacement.FreeList);
}

void UChunkManager::ReleaseEmptyMetadataStorage()
{
  if(!Chunks.empty() || !LightFields.empty() || !LoadedAirSlices.empty() ||
      !DecodedTerrainSlices.empty() || !UnresolvedTerrainColumnReads.empty() ||
      !AbsentLightFieldScan.empty() || !ResidentColumnChunkCounts.empty() ||
      !ResidentColumnTerrainCounts.empty() || !FreeList.empty())
    throw std::logic_error("Metadata storage release requires cleared chunk manager");
  EmptyMetadataStorage replacement(*this);
  ReleaseEmptyMetadataStorage(replacement);
}

glm::ivec3 UChunkManager::WorldToChunk(glm::ivec3 worldPos)
{
  return glm::ivec3(FloorDiv(worldPos.x, CHUNK_SIZE),
                    FloorDiv(worldPos.y, CHUNK_SIZE),
                    FloorDiv(worldPos.z, CHUNK_SIZE));
}

glm::ivec3 UChunkManager::WorldToLocal(glm::ivec3 worldPos)
{
  return glm::ivec3(PositiveMod(worldPos.x, CHUNK_SIZE),
                    PositiveMod(worldPos.y, CHUNK_SIZE),
                    PositiveMod(worldPos.z, CHUNK_SIZE));
}

BlockId UChunkManager::GetBlock(glm::ivec3 worldPos) const
{
  // Legacy SoT: missing chunk still reports AIR for worldgen/light probes.
  // Prefer QueryBlock for interaction/raycast (Unloaded ≠ AIR).
  return QueryBlock(worldPos).id;
}

BlockQueryResult UChunkManager::QueryBlock(glm::ivec3 worldPos) const
{
  const glm::ivec3 chunkCoord = WorldToChunk(worldPos);
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return HasLoadedAirSlice(chunkCoord) ? MakeAirQuery() : MakeUnloadedQuery();
  }
  return MakeSolidQuery(it->second->GetBlockLocal(WorldToLocal(worldPos)));
}

FluidCellState UChunkManager::GetFluidState(glm::ivec3 worldPos) const
{
  const glm::ivec3 chunkCoord = WorldToChunk(worldPos);
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return {};
  }
  return it->second->GetFluidLocal(WorldToLocal(worldPos));
}

TerrainCreationSource UChunkManager::ReadTerrainCreationSource() const noexcept
{
  TerrainCreationSource out;out.manager=this;out.clock=GetInputRevisionIdentity();
  out.input_revision=GetInputRevision();out.epoch=TerrainCreation.GetEpoch();
  out.revision=TerrainCreation.GetRevision();out.overflow=TerrainCreation.HasOverflow();
  out.declarations[0]=TerrainCreation.Get(TerrainCreationCell::Geometry);out.covered|=1;
  out.declarations[1]=TerrainCreation.Get(TerrainCreationCell::DecodedAir);out.covered|=2; // Actual decoded AIR creation source row.
  out.producer_kind=TerrainCreation.GetProducer();
  out.producer_mask=uint8_t(TerrainCreation.GetProducerMask()|TerrainCreationSource::ProducerContextCovered);
  out.unscoped_cold_creation=TerrainCreation.HasUnscopedColdCreation();
  return out;
}

void UChunkManager::SetBlock(glm::ivec3 worldPos, BlockId Id)
{
  const glm::ivec3 chunkCoord = WorldToChunk(worldPos);
  if (TraceChunkResidencyEnabled(chunkCoord) && !HasChunk(chunkCoord))
    TraceChunkResidency("set_block_missing", chunkCoord, worldPos, Id, this);
  UChunk &chunk = GetOrCreateChunk(chunkCoord);
  const bool was_air_only = chunk.IsAirOnly();
  chunk.SetBlockLocal(WorldToLocal(worldPos), Id);
  if (was_air_only && !chunk.IsAirOnly() && OnChunkBecameNonAir)
  {
    OnChunkBecameNonAir(chunkCoord);
  }
}

void UChunkManager::SetFluidState(glm::ivec3 worldPos, FluidCellState state)
{
  const auto coord = WorldToChunk(worldPos);
  if (TraceChunkResidencyEnabled(coord) && !HasChunk(coord))
    TraceChunkResidency("set_fluid_missing", coord, worldPos,
                        PackFluidCellState(state), this);
  UChunk &chunk = GetOrCreateChunk(coord);
  chunk.SetFluidLocal(WorldToLocal(worldPos), state);
}

void UChunkManager::ClearFluidState(glm::ivec3 worldPos)
{
  const glm::ivec3 chunkCoord = WorldToChunk(worldPos);
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return;
  }
  it->second->ClearFluidLocal(WorldToLocal(worldPos));
}

void UChunkManager::Clear()
{
  for (const auto &entry : LoadedAirSlices)
    if (const auto field = GetSectionLightField(entry.first))
      TraceChunkResidency("air_clear", entry.first, entry.first,
                          field->GetIncarnation(), this);
  NoteInputMutation();
  InputRevision->ContentCleared();
  Chunks.clear();
  LightFields.clear();
  LightMemoEntries.clear();
  LoadedAirSlices.clear();
  DecodedTerrainSlices.clear();
  UnresolvedTerrainColumnReads.clear();
  AbsentLightFieldScan.clear();
  ResidentColumnChunkCounts.clear();
  ResidentColumnTerrainCounts.clear();
  FreeList.clear();
  TerrainCreation.Cleared();
  if (OnTerrainRetired)
    OnTerrainRetired(std::nullopt);
}

void UChunkManager::ForEachBlock(
    const std::function<void(glm::ivec3, BlockId)> &fn) const
{
  for (const auto &entry : Chunks)
  {
    const glm::ivec3 chunkCoord = entry.first;
    const UChunk &chunk = *entry.second;
    if (chunk.IsAirOnly())
    {
      continue;
    }
    for (int z = 0; z < CHUNK_SIZE; ++z)
    {
      for (int y = 0; y < CHUNK_SIZE; ++y)
      {
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const glm::ivec3 local(x, y, z);
          const BlockId Id = chunk.GetBlockLocal(local);
          if (Id == BLOCK_AIR)
          {
            continue;
          }
          const glm::ivec3 worldPos(chunkCoord.x * CHUNK_SIZE + x,
                                    chunkCoord.y * CHUNK_SIZE + y,
                                    chunkCoord.z * CHUNK_SIZE + z);
          fn(worldPos, Id);
        }
      }
    }
  }
}

size_t UChunkManager::CountNonAir() const
{
  size_t count = 0;
  for (const auto &entry : Chunks)
  {
    if (entry.second)
    {
      count += static_cast<size_t>(entry.second->GetNonAirCount());
    }
  }
  return count;
}

bool UChunkManager::HasAnyNonAir() const
{
  for (const auto &entry : Chunks)
  {
    if (entry.second && !entry.second->IsAirOnly())
    {
      return true;
    }
  }
  return false;
}

UChunk *UChunkManager::GetChunk(glm::ivec3 chunkCoord)
{
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return nullptr;
  }
  return it->second.get();
}

const UChunk *UChunkManager::GetChunk(glm::ivec3 chunkCoord) const
{
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return nullptr;
  }
  return it->second.get();
}

bool UChunkManager::HasChunk(glm::ivec3 chunkCoord) const
{
  return Chunks.find(chunkCoord) != Chunks.end();
}

bool UChunkManager::HasLoadedAirSlice(glm::ivec3 coord) const
{
  return LoadedAirSlices.find(coord) != LoadedAirSlices.end();
}

bool UChunkManager::InstallLoadedAirSlice(const LoadedAirSlice &slice,
                                          const ChunkGenerationToken &token,
                                          uint64_t current_sequence,
                                          bool cancelled)
{
  const auto coord = slice.Coord;
  if (cancelled || !token.IsValidFor({coord.x, 0, coord.z}, current_sequence) ||
      HasChunk(coord) || HasLoadedAirSlice(coord))
    return false;
  TerrainCreation.Declare(TerrainCreationCell::DecodedAir,!HasResidentTerrainColumn({coord.x,0,coord.z}),GetResidentTerrainColumnCount());
  // Never inherit a computed proof from an earlier field-only owner. Loading
  // legacy light bytes is not a new physical calculation.
  auto field = MakeScopedShared<SectionLightField>();
  if (slice.LegacyLight)
    field->Replace(*slice.LegacyLight);
  auto metadata = slice;
  metadata.LegacyLight.reset(); // canonical bytes now belong to LightFields
  const glm::ivec3 ground(coord.x,0,coord.z);
  auto light_node=PrepareTerrainMapNode(LightFields,coord,field);
  auto air_node=PrepareTerrainMapNode(LoadedAirSlices,coord,std::move(metadata));
  auto decoded_node=slice.ExplicitDecode?
      PrepareTerrainMapNode(DecodedTerrainSlices,coord,DecodedTerrainOwner{false,0}):decltype(DecodedTerrainSlices)::node_type{};
  auto count_node=PrepareTerrainMapNode(ResidentColumnTerrainCounts,ground,size_t{0});
  AbsentLightFieldScan.emplace_back(coord, field->GetIncarnation());
  if(!light_node.empty())LightFields.insert(std::move(light_node));
  else LightFields.find(coord)->second=field;
  LoadedAirSlices.insert(std::move(air_node));
  if(!decoded_node.empty())DecodedTerrainSlices.insert(std::move(decoded_node));
  if(!count_node.empty())ResidentColumnTerrainCounts.insert(std::move(count_node));
  if (InputRevision)
    InputRevision->ContentChanged(coord);
  ++ResidentColumnTerrainCounts.find(ground)->second;
  NoteInputMutation();
  TraceChunkResidency("air_install", coord, coord, field->GetIncarnation(),
                      this);
  return true;
}

UChunkManager::TerrainSaveState
UChunkManager::CaptureTerrainSaveState(glm::ivec3 coord) const
{
  TerrainSaveState state;
  if (const auto *chunk = GetChunk(coord))
  {
    state.terrain = true;
    state.geometry = chunk->GetIncarnation();
    state.content = chunk->GetContentRevision();
    state.wetness = chunk->GetSurfaceWetness();
    state.weatherTime = chunk->GetWeatherLastUpdateSec();
  }
  else if (const auto air = LoadedAirSlices.find(coord); air != LoadedAirSlices.end())
  {
    state.terrain = true;
    state.wetness = air->second.Wetness;
    state.weatherTime = air->second.WeatherLastUpdateSec;
  }
  if (const auto field = GetSectionLightField(coord))
  {
    state.field = field->GetIncarnation();
    state.light = field->StoredLightRevision;
  }
  return state;
}

std::unique_ptr<UChunk>
UChunkManager::MakeTerrainSaveSnapshot(glm::ivec3 coord) const
{
  if (const auto *chunk = GetChunk(coord))
  {
    auto result = std::make_unique<UChunk>(*chunk);
    // The codecs persist the packed light plane. Leave the padded sampling
    // volume with the live field so save queues cannot extend its lifetime.
    result->Light.field->PaddedLight.reset();
    result->Light.field->PaddedDomains = 0;
    return result;
  }
  const auto air = LoadedAirSlices.find(coord);
  if (air == LoadedAirSlices.end())
    return nullptr;
  auto result = std::make_unique<UChunk>(coord);
  if (const auto field = GetSectionLightField(coord))
    result->ReplaceLightData(field->GetData());
  if (air->second.HasWeather)
    result->SetWeatherState(air->second.Wetness,
                            air->second.WeatherLastUpdateSec);
  return result;
}

std::shared_ptr<const SectionLightField>
UChunkManager::GetSectionLightField(glm::ivec3 coord) const
{
  const auto found = LightFields.find(coord);
  return found == LightFields.end() ? nullptr : found->second;
}

std::shared_ptr<const SectionLightField>
UChunkManager::EnsureSectionLightField(glm::ivec3 coord)
{
  const auto found = LightFields.find(coord);
  if (found != LightFields.end()) return found->second;
  auto field = MakeScopedShared<SectionLightField>();
  PublishNewSectionLightField(coord, field);
  return field;
}

void UChunkManager::PublishNewSectionLightField(
    glm::ivec3 coord, const std::shared_ptr<SectionLightField> &field)
{
  std::shared_ptr<ChunkInputRevisionClock> initial_revision;
  if (!InputRevision)
    initial_revision = std::make_shared<ChunkInputRevisionClock>();
  const bool absent = !HasChunk(coord);
  if (absent)
    AbsentLightFieldScan.emplace_back(coord, field->GetIncarnation());
  try
  {
    LightFields.emplace(coord, field);
  }
  catch (...)
  {
    if (absent)
      AbsentLightFieldScan.pop_back();
    throw;
  }
  if (initial_revision)
    InputRevision = std::move(initial_revision);
  NoteLightInputMutation();
}

bool UChunkManager::ReplaceSectionLightData(
    glm::ivec3 coord, const std::array<uint8_t, CHUNK_VOLUME> &data)
{
  EnsureSectionLightField(coord);
  if (!LightFields.at(coord)->Replace(data))
    return false;
  NoteLightInputMutation();
  return true;
}

bool UChunkManager::ReplaceComputedSectionLightVolume(
    glm::ivec3 coord, const SectionLightVolume &volume, bool sky, bool block)
{
  if (!sky && !block)
    return false;
  const auto existing = LightFields.find(coord);
  if (existing == LightFields.end())
  {
    auto field = MakeScopedShared<SectionLightField>();
    if (!field->ReplaceComputedVolume(volume, sky, block))
      return false;
    PublishNewSectionLightField(coord, field);
    return true;
  }
  if (!existing->second->ReplaceComputedVolume(volume, sky, block))
    return false;
  NoteLightInputMutation();
  return true;
}

bool UChunkManager::ReleaseAbsentSectionLightField(glm::ivec3 coord)
{
  if (HasChunk(coord) || HasLoadedAirSlice(coord) || !LightFields.erase(coord))
    return false;
  TrimLightMemo();
  NoteLightInputMutation();
  return true;
}

size_t UChunkManager::RetireAbsentSectionLightFields(
    size_t visit_budget, const std::function<bool(glm::ivec3)> &keep)
{
  const size_t visits = std::min(visit_budget, AbsentLightFieldScan.size());
  size_t retired = 0;
  for (size_t i = 0; i < visits; ++i)
  {
    const auto entry = AbsentLightFieldScan.front();
    const auto field = LightFields.find(entry.first);
    if (field == LightFields.end() ||
        field->second->GetIncarnation() != entry.second ||
        HasChunk(entry.first))
    {
      AbsentLightFieldScan.pop_front();
      continue;
    }
    if (HasLoadedAirSlice(entry.first) || keep(entry.first))
      AbsentLightFieldScan.push_back(entry);
    else
    {
      if (!retired)
        NoteLightInputMutation();
      LightFields.erase(field);
      TrimLightMemo();
      ++retired;
    }
    AbsentLightFieldScan.pop_front();
  }
  return retired;
}

void UChunkManager::ForEachChunk(
    const std::function<void(const UChunk &)> &fn) const
{
  for (const auto &entry : Chunks)
  {
    fn(*entry.second);
  }
}

void UChunkManager::ForEachColumn(
    const std::function<void(const glm::ivec3 &)> &fn) const
{
  for (const auto &entry : ResidentColumnChunkCounts)
  {
    fn(entry.first);
  }
}

void UChunkManager::RemoveChunk(glm::ivec3 chunkCoord)
{
  if (LoadedAirSlices.erase(chunkCoord))
  {
    if (InputRevision)
      InputRevision->ContentChanged(chunkCoord);
    NoteTerrainSliceRemoved(chunkCoord);
    if (const auto field = GetSectionLightField(chunkCoord))
      TraceChunkResidency("air_remove", chunkCoord, chunkCoord,
                          field->GetIncarnation(), this);
    LightFields.erase(chunkCoord);
    TrimLightMemo();
    NoteInputMutation();
  }
  auto it = Chunks.find(chunkCoord);
  if (it == Chunks.end())
  {
    return;
  }
  TraceChunkResidency("remove", chunkCoord, chunkCoord,
                      it->second->GetIncarnation(), this);
  NoteInputMutation();
  std::unique_ptr<UChunk> chunk = std::move(it->second);
  chunk->MeshAdmission.Unlink();
  chunk->ClearLightCalculationProofs();
  Chunks.erase(it);
  InputRevision->ContentChanged(chunkCoord);
  NoteTerrainSliceRemoved(chunkCoord);
  LightFields.erase(chunkCoord);
  TrimLightMemo();
  const glm::ivec3 groundCoord(chunkCoord.x, 0, chunkCoord.z);
  auto columnIt = ResidentColumnChunkCounts.find(groundCoord);
  if (columnIt != ResidentColumnChunkCounts.end())
  {
    if (columnIt->second <= 1)
    {
      ResidentColumnChunkCounts.erase(columnIt);
    }
    else
    {
      --columnIt->second;
    }
  }
  if (chunk && FreeList.size() < MaxFreeListChunks)
  {
    chunk->Light.field.reset();
    FreeList.push_back(std::move(chunk));
  }
}

void UChunkManager::EnsureChunk(glm::ivec3 chunkCoord)
{
  if (TraceChunkResidencyEnabled(chunkCoord) && !HasChunk(chunkCoord))
    TraceChunkResidency("ensure_missing", chunkCoord, chunkCoord, 0, this);
  (void)GetOrCreateChunk(chunkCoord);
}

UChunk &UChunkManager::GetOrCreateChunk(glm::ivec3 chunkCoord)
{
  auto it = Chunks.find(chunkCoord);
  if (it != Chunks.end())
  {
    return *it->second;
  }
  TerrainCreation.Declare(TerrainCreationCell::Geometry,!HasResidentTerrainColumn({chunkCoord.x,0,chunkCoord.z}),GetResidentTerrainColumnCount());
  if(BeforeChunkAllocation) BeforeChunkAllocation();
  std::unique_ptr<UChunk> chunk;
  if (!FreeList.empty())
  {
    auto field = MakeScopedShared<SectionLightField>();
    chunk = std::move(FreeList.back());
    FreeList.pop_back();
    chunk->Light.field = std::move(field);
    chunk->ResetForReuse(chunkCoord);
  }
  else
  {
    chunk = std::make_unique<UChunk>(chunkCoord);
  }
  TraceChunkResidency("create", chunkCoord, chunkCoord, chunk->GetIncarnation(),
                      this);
  NoteInputMutation();
  const bool had_air_data = HasLoadedAirSlice(chunkCoord);
  const bool had_decoded_air = HasDecodedTerrainSlice(chunkCoord);
  const glm::ivec3 groundCoord(chunkCoord.x, 0, chunkCoord.z);
  auto field_node=PrepareTerrainMapNode(LightFields,chunkCoord,chunk->Light.field);
  if(field_node.empty())chunk->Light.field=LightFields.find(chunkCoord)->second;
  auto chunk_node=PrepareTerrainMapNode(Chunks,chunkCoord,std::move(chunk));
  auto chunk_count_node=PrepareTerrainMapNode(ResidentColumnChunkCounts,groundCoord,size_t{0});
  auto terrain_count_node=PrepareTerrainMapNode(ResidentColumnTerrainCounts,groundCoord,size_t{0});
  auto &prepared=*chunk_node.mapped();
  if (const auto air = LoadedAirSlices.find(chunkCoord);
      air != LoadedAirSlices.end())
  {
    TraceChunkResidency("air_materialize", chunkCoord, chunkCoord,
                        prepared.Light.field->GetIncarnation(), this);
    if (air->second.HasWeather)
      prepared.SetWeatherState(air->second.Wetness,
                             air->second.WeatherLastUpdateSec);
    LoadedAirSlices.erase(air);
    InputRevision->ContentChanged(chunkCoord);
  }
  prepared.InputRevision.clock = InputRevision;
  prepared.InputRevision.geometry_clock = GeometryInputRevision;
  if(!field_node.empty())LightFields.insert(std::move(field_node));
  Chunks.insert(std::move(chunk_node));
  if(!chunk_count_node.empty())ResidentColumnChunkCounts.insert(std::move(chunk_count_node));
  if(!terrain_count_node.empty())ResidentColumnTerrainCounts.insert(std::move(terrain_count_node));
  InputRevision->ContentChanged(chunkCoord);
  if (had_decoded_air)
    DecodedTerrainSlices[chunkCoord] = {
        true, prepared.GetIncarnation()};
  ++ResidentColumnChunkCounts.find(groundCoord)->second;
  if (!had_air_data)
    ++ResidentColumnTerrainCounts.find(groundCoord)->second;
  return prepared;
}

void UChunkManager::ForEachTerrainDataColumn(
    const std::function<void(const glm::ivec3 &)> &fn) const
{
  for (const auto &entry : ResidentColumnTerrainCounts)
    fn(entry.first);
}

void UChunkManager::NoteTerrainSliceRemoved(glm::ivec3 coord)
{
  DecodedTerrainSlices.erase(coord);
  const auto found = ResidentColumnTerrainCounts.find({coord.x, 0, coord.z});
  if (found != ResidentColumnTerrainCounts.end())
  {
    if (found->second <= 1)
      ResidentColumnTerrainCounts.erase(found);
    else
      --found->second;
  }
  if (OnTerrainRetired)
    OnTerrainRetired(coord);
}

void UChunkManager::NoteDecodedTerrainSlice(glm::ivec3 coord)
{
  if (const auto *chunk = GetChunk(coord);
      chunk && !HasDecodedTerrainSlice(coord))
  {
    DecodedTerrainSlices[coord] = {true, chunk->GetIncarnation()};
    NoteInputMutation();
  }
}

} // namespace cutum
