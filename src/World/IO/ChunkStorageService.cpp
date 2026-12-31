#include "World/IO/ChunkStorageService.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/IO/WorldMetadataJson.h"
#include "World/Lighting/PersistedSectionLight.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

namespace cutum
{

using json = nlohmann::json;

namespace
{

bool FitsInt(const json &number)
{
  if (number.is_number_unsigned())
    return number.get<uint64_t>() <= (std::numeric_limits<int>::max)();
  return number.is_number_integer() &&
         number.get<int64_t>() >= (std::numeric_limits<int>::min)() &&
         number.get<int64_t>() <= (std::numeric_limits<int>::max)();
}

} // namespace

UChunkStorageService::UChunkStorageService(ChunkStorageSettings settings)
    : Settings(std::move(settings))
{
  JsonSerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  BinarySerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
}

void UChunkStorageService::SetSettings(const ChunkStorageSettings &settings)
{
  Settings = settings;
  JsonSerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  BinarySerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  DiskIndex.BumpRevision();
}

bool UChunkStorageService::HasChunkFilesOnDisk(const std::string &worldFolder)
{
  return UChunkCodec::HasChunkFilesOnDisk(worldFolder);
}

std::string UChunkStorageService::ChunksDir(const std::string &worldFolder)
{
  return UChunkCodec::ChunksDir(worldFolder);
}

std::string UChunkStorageService::ChunkFilePath(const std::string &worldFolder,
                                                glm::ivec3 coord,
                                                ChunkDiskFormat format) const
{
  return UChunkCodec::ChunkFilePath(worldFolder, coord, format);
}

ChunkDiskFormat UChunkStorageService::DetectFormatOnDisk(
    const std::string &worldFolder, glm::ivec3 coord) const
{
  return UChunkCodec::DetectFormatOnDisk(worldFolder, coord);
}

const IUChunkSerializer &UChunkStorageService::GetSerializer(
    ChunkDiskFormat format) const
{
  return format == ChunkDiskFormat::Json
             ? static_cast<const IUChunkSerializer &>(JsonSerializer)
             : static_cast<const IUChunkSerializer &>(BinarySerializer);
}

const IUChunkSerializer &UChunkStorageService::GetWriteSerializer() const
{
  return Settings.writeFormat == ChunkWriteFormat::Json
             ? static_cast<const IUChunkSerializer &>(JsonSerializer)
             : static_cast<const IUChunkSerializer &>(BinarySerializer);
}

SerializedChunk UChunkStorageService::SerializeChunk(
    glm::ivec3 chunkCoord, const UChunk &chunk, const IoCodecProbe *probe) const
{
  return GetWriteSerializer().Serialize(chunkCoord, chunk, probe);
}

UChunkBuffer UChunkStorageService::DeserializeChunk(
    const std::vector<uint8_t> &bytes, glm::ivec3 chunkCoord,
    ChunkDiskFormat format, UBlockRegistry &registry,
    const IoCodecProbe *probe) const
{
  if (format == ChunkDiskFormat::Absent || bytes.empty())
    return {};
  return GetSerializer(format).Deserialize(bytes, chunkCoord, registry, probe);
}

int UChunkStorageService::ApplyBufferToWorld(const UChunkBuffer &buffer,
                                             UBlockWorld &world) const
{
  if (buffer.IsEmpty())
    return 0;
  const size_t before = world.CountNonAir();
  buffer.ApplyTo(world);
  const size_t after = world.CountNonAir();
  return static_cast<int>(after > before ? after - before : 0);
}

bool UChunkStorageService::WriteBytesAtomically(
    const std::string &filePath, const std::vector<uint8_t> &bytes,
    std::error_code *failure, WorldFileDurability durability,
    const std::function<void()> &before_replace) const
{
  return UChunkCodec::WriteBytesAtomically(filePath, bytes, failure, durability,
                                           before_replace);
}

bool UChunkStorageService::ReadBytesFromFile(
    const std::string &filePath, std::vector<uint8_t> &outBytes) const
{
  return UChunkCodec::ReadBytesFromFile(filePath, outBytes);
}

std::vector<uint8_t> UChunkStorageService::ReadBinaryChunkBytes(
    std::istream &file)
{
  return UChunkCodec::ReadBinaryChunkBytes(file);
}

bool UChunkStorageService::SaveChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                                     const std::string &worldFolder,
                                     UBlockRegistry &registry,
                                     std::error_code *failure,
                                     bool verify_staged)
{
  const SerializedChunk serialized =
      SerializeChunk(chunkCoord, chunk, registry);
  const std::string filePath =
      ChunkFilePath(worldFolder, chunkCoord, serialized.format);
  if (!WriteBytesAtomically(filePath, serialized.bytes, failure,
                            TerrainFileDurability()))
    return false;
  if (verify_staged)
  {
    if (!UChunkCodec::VerifyPublishedBytes(filePath, serialized.bytes, failure))
      return false;
    if (serialized.format == ChunkDiskFormat::Json)
    {
      std::error_code error;
      std::filesystem::remove(
          ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Binary),
          error);
      if (error)
      {
        if (failure)
          *failure = error;
        return false;
      }
    }
  }

  if (Settings.writeFormat == ChunkWriteFormat::Binary &&
      Settings.deleteLegacyJsonOnBinarySave)
  {
    std::error_code ec;
    std::filesystem::remove(
        ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Json), ec);
  }
  RecordChunkSliceSaved(worldFolder, chunkCoord);
  return true;
}

void UChunkStorageService::RecordChunkSliceSaved(const std::string &worldFolder,
                                                 glm::ivec3 chunkCoord) const
{
  DiskIndex.RecordChunkSliceSaved(worldFolder, chunkCoord);
}

std::optional<LoadedAirSlice> UChunkStorageService::ReadKnownAbsentTerrainSlice(
    const std::string &worldFolder, glm::ivec3 coord) const
{
  const glm::ivec3 column(coord.x, 0, coord.z);
  if (worldFolder.empty() || IsColumnSavePending(column))
    return std::nullopt;
  const auto evidence = DiskIndex.LookupColumn(worldFolder, coord, true);
  if (evidence.highest == kNoChunkSliceOnDisk || coord.y > evidence.highest ||
      evidence.slice_present)
    return std::nullopt;
  if (HasPendingColumnCommit(worldFolder, column))
    return std::nullopt;
  for (const auto format : {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
  {
    std::error_code ec;
    if (std::filesystem::exists(ChunkFilePath(worldFolder, coord, format),
                                ec) ||
        ec)
      return std::nullopt;
  }
  LoadedAirSlice air;
  air.Coord = coord;
  return air;
}

int UChunkStorageService::LoadChunk(glm::ivec3 chunkCoord, UBlockWorld &world,
                                    const std::string &worldFolder,
                                    UBlockRegistry &registry)
{
  const ChunkDiskFormat format = DetectFormatOnDisk(worldFolder, chunkCoord);
  if (format == ChunkDiskFormat::Absent)
    return -1;

  const std::string filePath = ChunkFilePath(worldFolder, chunkCoord, format);
  UChunkBuffer buffer;
  {
    std::ifstream file(filePath, std::ios::binary);
    if (format == ChunkDiskFormat::Json)
      buffer = JsonSerializer.DeserializeStream(file, chunkCoord, registry);
    else
    {
      const auto bytes = ReadBinaryChunkBytes(file);
      file.close();
      buffer = DeserializeChunk(bytes, chunkCoord, format, registry);
    }
  }

  const size_t before = world.CountNonAir();
  if (!ApplyTerrainSliceLoad(world, chunkCoord, &buffer, nullptr,
                             {{chunkCoord.x, 0, chunkCoord.z}, 0}, 0, false))
  {
    world.GetChunkManager().MarkTerrainColumnReadUnresolved(chunkCoord);
    return -1;
  }
  const size_t after = world.CountNonAir();
  return static_cast<int>(after > before ? after - before : 0);
}

bool UChunkStorageService::ResolveTerrainColumnRead(
    UBlockWorld &world, const std::string &worldFolder, glm::ivec3 column,
    int maxWorldY, int minWorldY)
{
  column.y = 0;
  const int highest = GetHighestChunkSliceOnDisk(worldFolder, column);
  if (highest == kNoChunkSliceOnDisk || maxWorldY < minWorldY ||
      highest < FloorDiv(minWorldY, CHUNK_SIZE) ||
      highest > FloorDiv(maxWorldY, CHUNK_SIZE))
    return false;
  auto &manager = world.GetChunkManager();
  for (int cy = FloorDiv(minWorldY, CHUNK_SIZE); cy <= highest; ++cy)
  {
    const glm::ivec3 coord(column.x, cy, column.z);
    if (IsChunkSliceAbsentOnDisk(worldFolder, coord))
    {
      if (!manager.HasLoadedAirSlice(coord) &&
          !manager.HasDecodedTerrainSlice(coord))
        return false;
    }
    else if (!manager.HasDecodedTerrainSlice(coord))
      return false;
  }
  manager.ResolveTerrainColumnRead(column);
  return true;
}

int UChunkStorageService::GetHighestChunkSliceOnDisk(
    const std::string &worldFolder, glm::ivec3 groundCoord) const
{
  return DiskIndex.LookupColumn(worldFolder, groundCoord, false).highest;
}

bool UChunkStorageService::IsChunkSliceAbsentOnDisk(
    const std::string &worldFolder, glm::ivec3 chunkCoord) const
{
  if (worldFolder.empty())
    return false;
  return !DiskIndex.LookupColumn(worldFolder, chunkCoord, true).slice_present;
}

void UChunkStorageService::PrepareHighestChunkSliceIndex(
    const std::string &worldFolder, const IoCodecProbe *probe) const
{
  DiskIndex.PrepareIndex(worldFolder, probe);
}

IoDiskIndexStorage UChunkStorageService::InspectDiskIndexStorage(
    const std::string *worldFolder) const
{
  return DiskIndex.InspectStorage(worldFolder);
}

bool UChunkStorageService::RemoveChunkSliceFromDisk(
    const std::string &worldFolder, glm::ivec3 chunkCoord,
    std::string *outError, const IoCodecProbe *probe) const
{
  const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
  const std::string cache_key = UDiskChunkIndex::FolderIndexKey(worldFolder);

  // Invalidate both before and after filesystem work. Never hold the index
  // mutex while the filesystem can block.
  DiskIndex.MarkColumnDirty(worldFolder, ground);
  bool success = true;
  std::string first_error;
  for (const ChunkDiskFormat format :
       {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
  {
    const std::string filePath = ChunkFilePath(worldFolder, chunkCoord, format);
    const std::filesystem::path path(filePath);
    if (probe)
    {
      StlSourceStorage paths;
      paths.Text(cache_key);
      paths.Text(filePath);
      paths.Text(path.native());
      paths.Text(first_error);
      probe->sample(probe->context,
                    {IoCodecKind::SliceCleanup, paths.bytes.requested, 0, 0, 0,
                     paths.bytes.supported});
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (ec)
    {
      success = false;
      if (outError && first_error.empty())
        first_error = filePath + ": " + ec.message();
    }
  }
  DiskIndex.MarkColumnDirty(worldFolder, ground);
  if (outError && !success)
    *outError = std::move(first_error);
  return success;
}

bool UChunkStorageService::RemoveTerrainColumnFromDisk(
    const std::string &worldFolder, glm::ivec3 groundCoord, int maxWorldY,
    std::string *outError, int minWorldY, const IoCodecProbe *probe) const
{
  groundCoord.y = 0;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int maxCy = FloorDiv(maxWorldY, CHUNK_SIZE);
  const int highestOnDisk =
      GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  const int toCy = highestOnDisk == kNoChunkSliceOnDisk
                       ? maxCy
                       : (std::max)(maxCy, highestOnDisk);
  bool success = true;
  std::string first_error;
  for (int cy = minCy; cy <= toCy; ++cy)
  {
    std::string remove_error;
    if (!RemoveChunkSliceFromDisk(
            worldFolder, glm::ivec3(groundCoord.x, cy, groundCoord.z),
            &remove_error, probe))
    {
      success = false;
      if (first_error.empty())
        first_error = std::move(remove_error);
    }
  }
  std::error_code light_error;
  std::filesystem::remove(ColumnLightFilePath(worldFolder, groundCoord),
                          light_error);
  if (light_error)
  {
    success = false;
    if (first_error.empty())
      first_error = light_error.message();
  }
  std::error_code record_error;
  if (success &&
      !CompleteColumnCommit(worldFolder, groundCoord, &record_error))
  {
    success = false;
    if (first_error.empty())
      first_error = record_error.message();
  }
  if (outError && !success)
    *outError = std::move(first_error);
  return success;
}

std::string UChunkStorageService::ColumnLightFilePath(
    const std::string &worldFolder, glm::ivec3 column)
{
  return UChunkCodec::ColumnLightFilePath(worldFolder, column);
}

std::shared_ptr<const PersistedColumnLight>
UChunkStorageService::CaptureColumnLight(glm::ivec3 column,
                                         const UBlockWorld &world,
                                         UBlockRegistry &registry) const
{
  return UChunkCodec::CaptureColumnLight(column, world, registry,
                                         ObserveLightCapture);
}

bool UChunkStorageService::WriteColumnLight(
    const std::string &worldFolder, glm::ivec3 column,
    const PersistedColumnLight &receipts, std::error_code *failure,
    const IoCodecProbe *probe, bool verify_staged,
    const std::function<void()> &before_replace) const
{
  return UChunkCodec::WriteColumnLight(worldFolder, column, receipts, failure,
                                       probe, verify_staged, before_replace);
}

std::shared_ptr<const PersistedColumnLight>
UChunkStorageService::ReadColumnLight(const std::string &worldFolder,
                                      glm::ivec3 column,
                                      const IoCodecProbe *probe) const
{
  return UChunkCodec::ReadColumnLight(worldFolder, column, probe);
}

bool UChunkStorageService::PrepareTerrainColumnSave(
    glm::ivec3 groundCoord, const UBlockWorld &world,
    const std::string &worldFolder, UBlockRegistry &registry, int maxWorldY,
    int minWorldY, PreparedTerrainColumnSave &out) const
{
  out = {};
  if (world.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord))
    return false;
  groundCoord.y = 0;
  if (maxWorldY < minWorldY)
    return false;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int maxCy = FloorDiv(maxWorldY, CHUNK_SIZE);
  const int highestOnDisk =
      GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  const int highestData =
      GetHighestTerrainSliceForSave(world, groundCoord, maxWorldY, minWorldY);
  int highestToSave = highestData;
  if (highestOnDisk != kNoChunkSliceOnDisk)
  {
    highestToSave = highestToSave == kNoTerrainChunkSlice
                        ? highestOnDisk
                        : (std::max)(highestOnDisk, highestToSave);
  }
  out.groundCoord = groundCoord;
  out.minCy = minCy;
  out.maxCy = maxCy;
  out.highestOnDisk = highestOnDisk;
  if (highestToSave == kNoTerrainChunkSlice)
  {
    out.highestToSave = kNoChunkSliceOnDisk;
    out.fieldOnly = true;
    out.light = CaptureColumnLight(groundCoord, world, registry);
    return static_cast<bool>(out.light);
  }
  highestToSave = std::clamp(highestToSave, minCy, maxCy);
  UBlockWorld::InputStampValidationBatch batch;
  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    if (!world.GetChunkManager().HasLoadedTerrainSlice(slice) &&
        !world.IsKnownAbsentAirChunk(slice, &batch))
      return false;
  }
  out.highestToSave = highestToSave;
  out.light = CaptureColumnLight(groundCoord, world, registry);
  if (!out.light)
    return false;
  out.slices.reserve(static_cast<size_t>(highestToSave - minCy + 1));
  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    out.slices.push_back(world.GetChunkManager().MakeTerrainSaveSnapshot(slice));
  }
  return true;
}

bool UChunkStorageService::WritePreparedTerrainColumn(
    const PreparedTerrainColumnSave &prepared, const std::string &worldFolder,
    std::error_code *failure, bool verify_staged) const
{
  if (failure)
    *failure = std::make_error_code(std::errc::state_not_recoverable);
  if (!prepared.light)
    return false;
  const glm::ivec3 groundCoord = prepared.groundCoord;
  if (prepared.fieldOnly)
  {
    return WriteColumnLight(worldFolder, groundCoord, *prepared.light, failure,
                            nullptr, verify_staged, {});
  }
  const bool grows = prepared.highestOnDisk == kNoChunkSliceOnDisk ||
                     prepared.highestToSave > prepared.highestOnDisk;
  const auto prepare_growth = [&]()
  {
    std::error_code ec;
    if (!BeginColumnCommit(worldFolder, groundCoord, prepared.highestOnDisk, &ec))
      throw std::filesystem::filesystem_error("Cannot record column growth", ec);
  };
  if (!WriteColumnLight(worldFolder, groundCoord, *prepared.light, failure,
                        nullptr, verify_staged,
                        grows ? std::function<void()>(prepare_growth)
                              : std::function<void()>{}))
    return false;

  const auto write_slice = [&](glm::ivec3 sliceCoord, const UChunk &chunk) -> bool
  {
    const SerializedChunk serialized = SerializeChunk(sliceCoord, chunk);
    const std::string filePath =
        ChunkFilePath(worldFolder, sliceCoord, serialized.format);
    if (!WriteBytesAtomically(filePath, serialized.bytes, failure,
                              TerrainFileDurability()))
      return false;
    if (verify_staged)
    {
      if (!UChunkCodec::VerifyPublishedBytes(filePath, serialized.bytes, failure))
        return false;
      if (serialized.format == ChunkDiskFormat::Json)
      {
        std::error_code error;
        std::filesystem::remove(
            ChunkFilePath(worldFolder, sliceCoord, ChunkDiskFormat::Binary),
            error);
        if (error)
        {
          if (failure)
            *failure = error;
          return false;
        }
      }
    }
    if (Settings.writeFormat == ChunkWriteFormat::Binary &&
        Settings.deleteLegacyJsonOnBinarySave)
    {
      std::error_code ec;
      std::filesystem::remove(
          ChunkFilePath(worldFolder, sliceCoord, ChunkDiskFormat::Json), ec);
    }
    RecordChunkSliceSaved(worldFolder, sliceCoord);
    return true;
  };

  for (int cy = prepared.minCy; cy <= prepared.highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    const auto &snapshot =
        prepared.slices[static_cast<size_t>(cy - prepared.minCy)];
    if (snapshot)
    {
      if (!write_slice(slice, *snapshot))
        return false;
    }
    else
    {
      const UChunk empty_slice(slice);
      if (!write_slice(slice, empty_slice))
        return false;
    }
  }
  if (prepared.highestOnDisk != kNoChunkSliceOnDisk &&
      prepared.highestToSave < prepared.highestOnDisk)
  {
    for (int cy = prepared.highestToSave + 1; cy <= prepared.maxCy; ++cy)
    {
      if (!RemoveChunkSliceFromDisk(
              worldFolder, glm::ivec3(groundCoord.x, cy, groundCoord.z)))
      {
        if (failure)
          *failure = std::make_error_code(std::errc::io_error);
        return false;
      }
    }
  }
  return CompleteColumnCommit(worldFolder, groundCoord, failure);
}

bool UChunkStorageService::SaveTerrainColumn(
    glm::ivec3 groundCoord, const UBlockWorld &world,
    const std::string &worldFolder, UBlockRegistry &registry, int maxWorldY,
    int minWorldY, std::error_code *failure, bool verify_staged,
    const std::function<void()> &prepare_ids)
{
  if (failure)
    *failure = std::make_error_code(std::errc::state_not_recoverable);
  if (world.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord))
    return false;
  groundCoord.y = 0;
  if (maxWorldY < minWorldY)
    return false;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int maxCy = FloorDiv(maxWorldY, CHUNK_SIZE);
  const int highestOnDisk =
      GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  const int highestData =
      GetHighestTerrainSliceForSave(world, groundCoord, maxWorldY, minWorldY);
  int highestToSave = highestData;
  if (highestOnDisk != kNoChunkSliceOnDisk)
  {
    highestToSave = highestToSave == kNoTerrainChunkSlice
                        ? highestOnDisk
                        : (std::max)(highestOnDisk, highestToSave);
  }
  if (highestToSave == kNoTerrainChunkSlice)
  {
    const auto light = CaptureColumnLight(groundCoord, world, registry);
    return WriteColumnLight(worldFolder, groundCoord, *light, failure, nullptr,
                            verify_staged, prepare_ids);
  }
  highestToSave = std::clamp(highestToSave, minCy, maxCy);

  UBlockWorld::InputStampValidationBatch batch;
  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    if (!world.GetChunkManager().HasLoadedTerrainSlice(slice) &&
        !world.IsKnownAbsentAirChunk(slice, &batch))
      return false;
  }
  const auto light = CaptureColumnLight(groundCoord, world, registry);
  const bool grows = highestOnDisk == kNoChunkSliceOnDisk ||
                     highestToSave > highestOnDisk;
  const auto prepare_growth = [&]()
  {
    if (prepare_ids)
      prepare_ids();
    std::error_code ec;
    if (!BeginColumnCommit(worldFolder, groundCoord, highestOnDisk, &ec))
      throw std::filesystem::filesystem_error("Cannot record column growth",
                                              ec);
  };
  if (!WriteColumnLight(
          worldFolder, groundCoord, *light, failure, nullptr, verify_staged,
          grows ? std::function<void()>(prepare_growth) : prepare_ids))
    return false;

  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    const auto snapshot =
        world.GetChunkManager().MakeTerrainSaveSnapshot(slice);
    if (snapshot)
    {
      if (!SaveChunk(slice, *snapshot, worldFolder, registry, failure,
                     verify_staged))
        return false;
    }
    else
    {
      const UChunk empty_slice(slice);
      if (!SaveChunk(slice, empty_slice, worldFolder, registry, failure,
                     verify_staged))
        return false;
    }
  }

  if (highestOnDisk != kNoChunkSliceOnDisk && highestToSave < highestOnDisk)
  {
    for (int cy = highestToSave + 1; cy <= maxCy; ++cy)
    {
      if (!RemoveChunkSliceFromDisk(
              worldFolder, glm::ivec3(groundCoord.x, cy, groundCoord.z)))
      {
        if (failure)
          *failure = std::make_error_code(std::errc::io_error);
        return false;
      }
    }
  }
  return CompleteColumnCommit(worldFolder, groundCoord, failure);
}

int UChunkStorageService::LoadTerrainColumn(glm::ivec3 groundCoord,
                                            UBlockWorld &world,
                                            const std::string &worldFolder,
                                            UBlockRegistry &registry,
                                            int maxWorldY, int minWorldY)
{
  if (groundCoord.y != 0 || IsColumnSavePending(groundCoord))
    return -1;
  const bool was_blocked =
      world.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord);

  int total = 0;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int highestOnDisk =
      GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  if (highestOnDisk == kNoChunkSliceOnDisk || highestOnDisk < minCy)
    return 0;
  const int highestToLoad =
      (std::min)(highestOnDisk, FloorDiv(maxWorldY, CHUNK_SIZE));
  for (int cy = minCy; cy <= highestToLoad; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    int placed = 0;
    if (DetectFormatOnDisk(worldFolder, slice) == ChunkDiskFormat::Absent)
    {
      const auto air = ReadKnownAbsentTerrainSlice(worldFolder, slice);
      if (!air || !ApplyTerrainSliceLoad(world, slice, nullptr, &*air,
                                         {groundCoord, 0}, 0, false))
      {
        world.GetChunkManager().MarkTerrainColumnReadUnresolved(groundCoord);
        return -1;
      }
    }
    else
    {
      placed = LoadChunk(slice, world, worldFolder, registry);
      if (placed < 0)
        return -1;
    }
    if (placed > 0)
      total += placed;
  }
  if (!ResolveTerrainColumnRead(world, worldFolder, groundCoord, maxWorldY,
                                minWorldY))
  {
    world.GetChunkManager().MarkTerrainColumnReadUnresolved(groundCoord);
    return -1;
  }
  if (was_blocked && !IsTerrainChunkComplete(world, groundCoord, maxWorldY,
                                             kNoTerrainChunkSlice, minWorldY))
  {
    world.GetChunkManager().MarkTerrainColumnReadUnresolved(groundCoord);
    return -1;
  }
  if (const auto receipts = ReadColumnLight(worldFolder, groundCoord))
  {
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    for (const auto &receipt : *receipts)
    {
      if (!world.HasCompleteLightSamplingCalculation(receipt->coord, catalog))
        RestoreSectionLight(world, *receipt, catalog);
    }
  }
  return total > 0 ? total : 1;
}

bool UChunkStorageService::WriteStorageMarker(const std::string &worldFolder,
                                              std::error_code *failure) const
{
  return UChunkCodec::WriteStorageMarker(worldFolder, Settings.writeFormat,
                                         failure);
}

std::optional<int> UChunkStorageService::ReadStorageFormatVersion(
    const std::string &worldFolder)
{
  return UChunkCodec::ReadStorageFormatVersion(worldFolder);
}

std::string UChunkStorageService::DescribeUnsupportedStorageFormat(
    const std::string &worldFolder)
{
  return UChunkCodec::DescribeUnsupportedStorageFormat(worldFolder);
}

void UChunkStorageService::ApplyStorageMarkerFromDisk(
    const std::string &worldFolder)
{
  if (const auto format = UChunkCodec::ReadStorageWriteFormat(worldFolder))
    Settings.writeFormat = *format;
}

std::string UChunkStorageService::PendingColumnRecordPath(
    const std::string &worldFolder, glm::ivec3 column)
{
  return UChunkCodec::PendingColumnRecordPath(worldFolder, column);
}

std::string UChunkStorageService::QuarantineRoot(const std::string &worldFolder)
{
  return UChunkCodec::QuarantineRoot(worldFolder);
}

bool UChunkStorageService::BeginColumnCommit(const std::string &worldFolder,
                                             glm::ivec3 column,
                                             int committedTop,
                                             std::error_code *failure) const
{
  return UChunkCodec::BeginColumnCommit(worldFolder, column, committedTop,
                                        failure);
}

bool UChunkStorageService::CompleteColumnCommit(const std::string &worldFolder,
                                                glm::ivec3 column,
                                                std::error_code *failure) const
{
  return UChunkCodec::CompleteColumnCommit(worldFolder, column, failure);
}

bool UChunkStorageService::HasPendingColumnCommit(
    const std::string &worldFolder, glm::ivec3 column) const
{
  return UChunkCodec::HasPendingColumnCommit(worldFolder, column);
}

bool UChunkStorageService::MoveTerrainColumnToQuarantine(
    const std::string &worldFolder, glm::ivec3 column,
    const std::string &destination, size_t *movedSlices,
    std::string *outError) const
{
  namespace fs = std::filesystem;
  column.y = 0;
  std::string first_error;
  size_t moved = 0;
  const fs::path chunks_target = fs::path(destination) / "chunks";
  if (const auto ec = UChunkCodec::WriteColumnCommitRecord(
          worldFolder, column, kNoChunkSliceOnDisk))
  {
    if (outError)
      *outError = ec.message();
    return false;
  }
  try
  {
    for (const int cy :
         UDiskChunkIndex::ScanDiskColumnSlices(worldFolder, column))
    {
      for (const auto format : {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
      {
        const fs::path slice(
            ChunkFilePath(worldFolder, {column.x, cy, column.z}, format));
        if (UChunkCodec::MoveFileInto(slice, chunks_target, first_error, true))
          ++moved;
      }
    }
    const fs::path light(ColumnLightFilePath(worldFolder, column));
    UChunkCodec::MoveFileInto(light, fs::path(destination) / "light",
                              first_error, true);
    if (first_error.empty())
      UChunkCodec::MoveFileInto(PendingColumnRecordPath(worldFolder, column),
                                fs::path(destination) / "pending_columns",
                                first_error);
  }
  catch (const fs::filesystem_error &error)
  {
    first_error = error.what();
  }
  DiskIndex.MarkColumnDirty(worldFolder, column);
  DiskIndex.BumpRevision();
  if (movedSlices)
    *movedSlices = moved;
  if (outError && !first_error.empty())
    *outError = first_error;
  return first_error.empty();
}

UChunkStorageService::ColumnCommitRecovery
UChunkStorageService::RecoverUncommittedColumns(
    const std::string &worldFolder) const
{
  namespace fs = std::filesystem;
  ColumnCommitRecovery result;
  const fs::path records(fs::path(worldFolder) / "pending_columns");
  std::error_code ec;
  if (worldFolder.empty() || (!fs::exists(records, ec) && !ec))
    return result;
  std::vector<fs::path> pending;
  for (fs::directory_iterator it(records, ec), end; !ec && it != end;
       it.increment(ec))
  {
    if (it->path().extension() != ".json")
      continue;
    if (!it->is_regular_file(ec))
    {
      result.first_error = "Invalid column record: " + it->path().string();
      return result;
    }
    pending.push_back(it->path());
  }
  if (ec)
  {
    result.first_error = records.string() + ": " + ec.message();
    return result;
  }
  if (pending.empty())
    return result;
  const fs::path destination =
      fs::path(QuarantineRoot(worldFolder)) /
      ("uncommitted-" + UChunkCodec::QuarantineStamp());
  result.quarantine_folder = destination.string();
  for (const auto &record : pending)
  {
    const auto stem = UChunkCodec::ParseColumnStem(record.stem().string());
    std::optional<int> committed_top;
    std::ifstream input(record, std::ios::binary);
    const json body = input ? ParseWorldMetadata(input) : json();
    input.close();
    if (!stem ||
        record.filename() !=
            fs::path(PendingColumnRecordPath(worldFolder, {stem->x, 0, stem->y}))
                .filename() ||
        !body.contains("format_version") ||
        !body["format_version"].is_number_integer() ||
        body["format_version"] != 1 || !body.contains("column") ||
        body["column"] != json::array({stem->x, stem->y}) ||
        !FitsInt(body["column"][0]) || !FitsInt(body["column"][1]) ||
        !body.contains("committed_top") ||
        (!body["committed_top"].is_null() &&
         (!FitsInt(body["committed_top"]) ||
          body["committed_top"] == kNoChunkSliceOnDisk)))
    {
      ++result.other_files;
      result.first_error = "Cannot verify column record: " + record.string();
      break;
    }
    const glm::ivec3 column(stem->x, 0, stem->y);
    if (!body["committed_top"].is_null())
    {
      committed_top = body["committed_top"].get<int>();
      if (DetectFormatOnDisk(worldFolder, {column.x, *committed_top, column.z}) ==
          ChunkDiskFormat::Absent)
      {
        result.first_error =
            "Missing committed top for column record: " + record.string();
        break;
      }
    }
    if (!committed_top)
    {
      size_t moved = 0;
      std::string error;
      MoveTerrainColumnToQuarantine(worldFolder, column, destination.string(),
                                    &moved, &error);
      if (result.first_error.empty())
        result.first_error = error;
      result.slices += moved;
    }
    else
    {
      std::string column_error;
      for (const int cy :
           UDiskChunkIndex::ScanDiskColumnSlices(worldFolder, column))
      {
        if (cy <= *committed_top)
          continue;
        for (const auto format :
             {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
        {
          const fs::path slice(
              ChunkFilePath(worldFolder, {column.x, cy, column.z}, format));
          if (UChunkCodec::MoveFileInto(slice, destination / "chunks",
                                        column_error, true))
            ++result.slices;
        }
      }
      if (column_error.empty())
        UChunkCodec::MoveFileInto(record, destination / "pending_columns",
                                  column_error);
      if (result.first_error.empty())
        result.first_error = column_error;
    }
    if (!result.first_error.empty())
      break;
    ++result.columns;
  }
  DiskIndex.InvalidateFolder(worldFolder);
  return result;
}

bool UChunkStorageService::IsColumnSavePending(glm::ivec3 groundCoord) const
{
  groundCoord.y = 0;
  return PendingSaveColumns.count(groundCoord) > 0;
}

void UChunkStorageService::MarkColumnSavePending(glm::ivec3 groundCoord)
{
  groundCoord.y = 0;
  const bool changed = PendingSaveProvenanceKnown;
  PendingSaveProvenanceKnown = false;
  PendingSaveWriteOwner.reset();
  if (PendingSaveColumns.insert(groundCoord).second || changed)
    DiskIndex.BumpRevision();
}

void UChunkStorageService::MarkColumnSavePendingForIo(
    glm::ivec3 ground, const UAsyncChunkIO &io,
    const std::shared_ptr<AsyncIoCredit> &credit)
{
  ground.y = 0;
  const auto owner = io.TerrainWriteOwner(credit);
  const bool known = !owner.expired() &&
                     (PendingSaveColumns.empty() ||
                      (PendingSaveProvenanceKnown &&
                       !PendingSaveWriteOwner.owner_before(owner) &&
                       !owner.owner_before(PendingSaveWriteOwner)));
  const bool changed = PendingSaveProvenanceKnown != known;
  PendingSaveProvenanceKnown = known;
  if (known)
    PendingSaveWriteOwner = owner;
  else
    PendingSaveWriteOwner.reset();
  if (PendingSaveColumns.insert(ground).second || changed)
    DiskIndex.BumpRevision();
}

bool UChunkStorageService::PendingSaveSourceBound(
    const UAsyncChunkIO *io) const noexcept
{
  if (PendingSaveColumns.empty())
    return true;
  if (!io || !PendingSaveProvenanceKnown || PendingSaveWriteOwner.expired())
    return false;
  return !PendingSaveWriteOwner.owner_before(io->OutstandingWrites) &&
         !io->OutstandingWrites.owner_before(PendingSaveWriteOwner);
}

void UChunkStorageService::ClearColumnSavePending(glm::ivec3 groundCoord)
{
  groundCoord.y = 0;
  if (PendingSaveColumns.erase(groundCoord))
    DiskIndex.BumpRevision();
  if (PendingSaveColumns.empty())
  {
    PendingSaveWriteOwner.reset();
    PendingSaveProvenanceKnown = true;
  }
}

} // namespace cutum
