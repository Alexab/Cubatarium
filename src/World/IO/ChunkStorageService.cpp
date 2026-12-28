#include "World/IO/ChunkStorageService.h"
#include "World/IO/AsyncChunkIO.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/WorldMetadataJson.h"
#include "World/IO/ColumnLightJsonReader.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Lighting/PersistedSectionLight.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cutum
{

using json = nlohmann::json;

namespace
{

std::string CoordStem(glm::ivec3 coord)
{
  return std::to_string(coord.x) + "_" + std::to_string(coord.y) + "_" +
         std::to_string(coord.z);
}

bool TryParseInt(std::string_view text, int &out) noexcept
{
  // Match the original decimal filename grammar, including leading
  // whitespace and a leading plus, without allocating substrings.
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    text.remove_prefix(1);
  if (!text.empty() && text.front() == '+')
  {
    text.remove_prefix(1);
    if (text.empty() || text.front() < '0' || text.front() > '9')
      return false;
  }
  if (text.empty())
    return false;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, out);
  return parsed.ec == std::errc{} && parsed.ptr == end;
}

std::optional<glm::ivec3> ParseDiskSliceStem(std::string_view stem) noexcept
{
  const auto first = stem.find('_');
  const auto last = stem.rfind('_');
  if (first == std::string_view::npos || first == last)
    return std::nullopt;
  glm::ivec3 coord;
  if (!TryParseInt(stem.substr(0, first), coord.x) ||
      !TryParseInt(stem.substr(first + 1, last - first - 1), coord.y) ||
      !TryParseInt(stem.substr(last + 1), coord.z))
    return std::nullopt;
  return coord;
}

void InsertDiskSlice(std::vector<int> &slices, int cy)
{
  const auto position = std::lower_bound(slices.begin(), slices.end(), cy);
  if (position == slices.end() || *position != cy)
    slices.insert(position, cy);
}

bool HasExtensionFiles(const std::filesystem::path &chunks_dir,
                       const char *extension)
{
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    return false;
  }
  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    if (entry.path().extension() == extension)
    {
      return true;
    }
  }
  return false;
}

bool VerifyPublishedBytes(const std::filesystem::path &path, const std::vector<uint8_t> &bytes,
                          std::error_code *failure)
{
  std::ifstream input(path, std::ios::binary);
  std::array<uint8_t, 4096> block;
  size_t offset = 0;
  while (offset < bytes.size())
  {
    const auto count = std::min(block.size(), bytes.size() - offset);
    if (!input.read(reinterpret_cast<char *>(block.data()), static_cast<std::streamsize>(count)) ||
        !std::equal(block.data(), block.data() + count, bytes.data() + offset))
      break;
    offset += count;
  }
  const bool verified = offset == bytes.size() && input.peek() == std::char_traits<char>::eof() &&
                        input.eof() && !input.bad();
  if (!verified && failure)
    *failure = std::make_error_code(std::errc::io_error);
  return verified;
}

std::string QuarantineStamp()
{
  const auto now = std::chrono::system_clock::now();
  const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &seconds);
#else
  gmtime_r(&seconds, &utc);
#endif
  char text[32] = {};
  std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &utc);
  static std::atomic<uint32_t> sequence{0};
  return std::string(text) + "-" + std::to_string(++sequence);
}

std::optional<glm::ivec2> ParseColumnStem(std::string_view stem) noexcept
{
  const auto split = stem.find('_');
  if (split == std::string_view::npos || stem.find('_', split + 1) != std::string_view::npos)
    return std::nullopt;
  glm::ivec2 column;
  if (!TryParseInt(stem.substr(0, split), column.x) ||
      !TryParseInt(stem.substr(split + 1), column.y))
    return std::nullopt;
  return column;
}

// A stale path or an I/O failure must not be interpreted as a completed
// move. In particular, never overwrite a file from a previous quarantine.
bool MoveFileInto(const std::filesystem::path &source, const std::filesystem::path &directory,
                  std::string &first_error, bool optional = false)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  if (optional && !fs::exists(source, ec) && !ec)
    return false;
  const auto destination = directory / source.filename();
  if (!ec)
    fs::create_directories(directory, ec);
  if (!ec && fs::exists(destination, ec))
    ec = std::make_error_code(std::errc::file_exists);
  if (!ec)
    fs::rename(source, destination, ec);
  if (ec && first_error.empty())
    first_error = source.string() + ": " + ec.message();
  return !ec;
}

std::error_code WriteColumnRecord(const std::filesystem::path &record,
                                  glm::ivec3 column, int committed_top)
{
  json body;
  body["format_version"] = 1;
  body["column"] = json::array({column.x, column.z});
  body["committed_top"] =
      committed_top == kNoChunkSliceOnDisk ? json(nullptr) : json(committed_top);
  const auto text = body.dump();
  // The record must reach the disk before the slices it guards.
  return WriteWorldFileBytesAtomically(record, text.data(), text.size(),
                                        WorldFileDurability::Flushed);
}

bool FitsInt(const json &number)
{
  if (number.is_number_unsigned())
    return number.get<uint64_t>() <= (std::numeric_limits<int>::max)();
  return number.is_number_integer() && number.get<int64_t>() >= (std::numeric_limits<int>::min)() &&
         number.get<int64_t>() <= (std::numeric_limits<int>::max)();
}

} // namespace

UChunkStorageService::UChunkStorageService(ChunkStorageSettings settings)
    : Settings(std::move(settings))
{
  JsonSerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  BinarySerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
}

void UChunkStorageService::DiskTerrainColumnIndex::RecordSlice(DiskTerrainColumnKey column, int cy)
{
  auto found = slice_cys.find(column);
  if (found == slice_cys.end())
    slice_cys.emplace(column, std::vector<int>{cy});
  else
    InsertDiskSlice(found->second, cy);
}

bool UChunkStorageService::DiskTerrainColumnIndex::MarkDirty(DiskTerrainColumnKey column)
{
  const auto found = slice_cys.find(column);
  if (found == slice_cys.end() || dirty_columns.count(column))
    return true;
  const auto slots = found->second.capacity();
  if (dirty_columns.size() >= kMaxDirtyDiskColumns || slots > kMaxDirtyDiskSliceSlots - dirty_slice_slots)
    return false;
  dirty_columns.insert(column);
  dirty_slice_slots += slots;
  return true;
}

void UChunkStorageService::SetSettings(const ChunkStorageSettings &settings)
{
  Settings = settings;
  JsonSerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  BinarySerializer.SetBlockIdRemap(Settings.blockIdRemap.get());
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
}

bool UChunkStorageService::HasChunkFilesOnDisk(const std::string &worldFolder)
{
  const std::filesystem::path chunks_dir = ChunksDir(worldFolder);
  return HasExtensionFiles(chunks_dir, ".cchunk") ||
         HasExtensionFiles(chunks_dir, ".json");
}

std::string UChunkStorageService::ChunksDir(const std::string &worldFolder)
{
  return worldFolder + "/chunks";
}

std::string UChunkStorageService::ChunkFilePath(const std::string &worldFolder,
                                                glm::ivec3 coord,
                                                ChunkDiskFormat format) const
{
  const std::string ext = format == ChunkDiskFormat::Json
                              ? JsonSerializer.FileExtension()
                              : BinarySerializer.FileExtension();
  return ChunksDir(worldFolder) + "/" + CoordStem(coord) + ext;
}

std::string UChunkStorageService::HighestChunkSliceIndexKey(
    const std::string &worldFolder) const
{
  return std::filesystem::path(ChunksDir(worldFolder))
      .lexically_normal()
      .string();
}

void UChunkStorageService::BuildHighestChunkSliceIndex(
    const std::string &worldFolder, DiskTerrainColumnIndex &index,
    IoCodecStorage *directory_peak) const
{
  const std::filesystem::path chunks_dir(ChunksDir(worldFolder));
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    index.initialized = true;
    KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
    return;
  }

  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    const std::string extension = entry.path().extension().string();
    const auto observe_entry = [&](const std::string *stem) {
      if (!directory_peak)
        return;
      const auto layout = GetCatalogFilesystemLayout();
      StlSourceStorage storage;
      storage.Add(layout.simple_shared_block);
      storage.Text(chunks_dir.native());
      storage.Text(entry.path().native());
      storage.Text(extension);
      if (stem)
        storage.Text(*stem);
      const bool supported = layout.supported && storage.bytes.supported;
      if (directory_peak->kind == IoCodecKind::Count)
      {
        directory_peak->kind = IoCodecKind::DiskDirectoryEntry;
        directory_peak->supported = supported;
        directory_peak->stack_buffer_bytes = sizeof(chunks_dir) + layout.iterator_inline;
      }
      directory_peak->supported &= supported;
      directory_peak->scratch_bytes = (std::max)(storage.bytes.requested, directory_peak->scratch_bytes);
    };
    if (extension != JsonSerializer.FileExtension() &&
        extension != BinarySerializer.FileExtension())
    {
      observe_entry(nullptr);
      continue;
    }
    const std::string stem = entry.path().stem().string();
    observe_entry(&stem);
    if (const auto coord = ParseDiskSliceStem(stem))
      index.RecordSlice({coord->x, coord->z}, coord->y);
  }
  index.initialized = true;
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
}

std::vector<int> UChunkStorageService::ScanDiskColumnSlices(
    const std::string &worldFolder, glm::ivec3 groundCoord) const
{
  const std::filesystem::path chunks_dir(ChunksDir(worldFolder));
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    return {};
  }
  std::vector<int> slices;
  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    const std::string extension = entry.path().extension().string();
    if (extension != JsonSerializer.FileExtension() &&
        extension != BinarySerializer.FileExtension())
    {
      continue;
    }
    const auto coord = ParseDiskSliceStem(entry.path().stem().string());
    if (coord && coord->x == groundCoord.x && coord->z == groundCoord.z)
      InsertDiskSlice(slices, coord->y);
  }
  return slices;
}

ChunkDiskFormat
UChunkStorageService::DetectFormatOnDisk(const std::string &worldFolder,
                                         glm::ivec3 coord) const
{
  const std::string binaryPath =
      ChunkFilePath(worldFolder, coord, ChunkDiskFormat::Binary);
  if (std::filesystem::exists(binaryPath))
  {
    return ChunkDiskFormat::Binary;
  }
  const std::string jsonPath =
      ChunkFilePath(worldFolder, coord, ChunkDiskFormat::Json);
  if (std::filesystem::exists(jsonPath))
  {
    return ChunkDiskFormat::Json;
  }
  return ChunkDiskFormat::Absent;
}

const IUChunkSerializer &
UChunkStorageService::GetSerializer(ChunkDiskFormat format) const
{
  return format == ChunkDiskFormat::Json
             ? static_cast<const IUChunkSerializer &>(JsonSerializer)
             : static_cast<const IUChunkSerializer &>(BinarySerializer);
}

IUChunkSerializer &
UChunkStorageService::MutableSerializer(ChunkDiskFormat format)
{
  return format == ChunkDiskFormat::Json
             ? static_cast<IUChunkSerializer &>(JsonSerializer)
             : static_cast<IUChunkSerializer &>(BinarySerializer);
}

const IUChunkSerializer &UChunkStorageService::GetWriteSerializer() const
{
  return Settings.writeFormat == ChunkWriteFormat::Json
             ? static_cast<const IUChunkSerializer &>(JsonSerializer)
             : static_cast<const IUChunkSerializer &>(BinarySerializer);
}

SerializedChunk
UChunkStorageService::SerializeChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                                     const IoCodecProbe *probe) const
{
  return GetWriteSerializer().Serialize(chunkCoord, chunk, probe);
}

UChunkBuffer UChunkStorageService::DeserializeChunk(
    const std::vector<uint8_t> &bytes, glm::ivec3 chunkCoord,
    ChunkDiskFormat format, UBlockRegistry &registry, const IoCodecProbe *probe) const
{
  if (format == ChunkDiskFormat::Absent || bytes.empty())
  {
    return {};
  }
  return GetSerializer(format).Deserialize(bytes, chunkCoord, registry, probe);
}

int UChunkStorageService::ApplyBufferToWorld(const UChunkBuffer &buffer,
                                             UBlockWorld &world) const
{
  if (buffer.IsEmpty())
  {
    return 0;
  }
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
  const auto error = bytes.empty() ? std::make_error_code(std::errc::invalid_argument)
      : WriteWorldFileBytesAtomically(filePath, bytes.data(), bytes.size(), durability,
                                       nullptr, before_replace);
  if (failure)
    *failure = error;
  return !error;
}

bool UChunkStorageService::ReadBytesFromFile(
    const std::string &filePath, std::vector<uint8_t> &outBytes) const
{
  std::ifstream file(filePath, std::ios::binary);
  if (!file.is_open())
  {
    return false;
  }
  outBytes.assign(std::istreambuf_iterator<char>(file),
                  std::istreambuf_iterator<char>());
  return !outBytes.empty();
}

std::vector<uint8_t> UChunkStorageService::ReadBinaryChunkBytes(std::istream &file)
{
  if (!file)
    return {};

  file.seekg(0, std::ios::end);
  const auto length = static_cast<std::streamoff>(file.tellg());
  if (length <= 0 || length > static_cast<std::streamoff>(UBinaryChunkSerializer::kMaxFrameBytes))
    return {};

  file.seekg(0, std::ios::beg);
  if (!file)
    return {};
  std::vector<uint8_t> bytes(static_cast<size_t>(length));
  if (!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(length)) ||
      file.peek() != std::char_traits<char>::eof() || file.bad())
    return {};
  return bytes;
}

bool UChunkStorageService::SaveChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                                     const std::string &worldFolder,
                                     UBlockRegistry &registry,
                                     std::error_code *failure, bool verify_staged)
{
  const SerializedChunk serialized =
      SerializeChunk(chunkCoord, chunk, registry);
  const std::string filePath =
      ChunkFilePath(worldFolder, chunkCoord, serialized.format);
  if (!WriteBytesAtomically(filePath, serialized.bytes, failure,
                            TerrainFileDurability()))
  {
    return false;
  }
  if (verify_staged)
  {
    if (!VerifyPublishedBytes(filePath, serialized.bytes, failure))
      return false;
    if (serialized.format == ChunkDiskFormat::Json)
    {
      // A copied binary predecessor would otherwise hide the verified
      // JSON overlay from the ordinary reader. Only staging is affected.
      std::error_code error;
      std::filesystem::remove(ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Binary), error);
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
    const std::string legacyJson =
        ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Json);
    std::error_code ec;
    std::filesystem::remove(legacyJson, ec);
  }
  RecordChunkSliceSaved(worldFolder, chunkCoord);
  return true;
}

void UChunkStorageService::RecordChunkSliceSaved(
    const std::string &worldFolder, glm::ivec3 chunkCoord) const
{
  {
    std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
    auto &indexes = HighestChunkSliceIndexByFolder;
    auto folder_index = indexes.end();
    try
    {
      folder_index = indexes.find(HighestChunkSliceIndexKey(worldFolder));
      const DiskTerrainColumnKey column{chunkCoord.x, chunkCoord.z};
      if (folder_index != indexes.end() && folder_index->second.initialized &&
          !folder_index->second.dirty_columns.count(column))
      {
        auto &index = folder_index->second;
        const auto found = index.slice_cys.find(column);
        if (found == index.slice_cys.end() ||
            !std::binary_search(found->second.begin(), found->second.end(), chunkCoord.y))
        {
          // The acknowledgement can arrive after a later removal. Verify
          // newly indexed coordinates before publishing their presence.
          std::error_code ec;
          if (std::filesystem::exists(ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Binary), ec) ||
              (!ec && std::filesystem::exists(ChunkFilePath(worldFolder, chunkCoord, ChunkDiskFormat::Json), ec)))
            index.RecordSlice(column, chunkCoord.y);
          else if (ec)
            indexes.erase(folder_index);
        }
      }
    }
    catch (const std::bad_alloc &)
    {
      // The file is already committed. Retire any index that may be stale
      // so a later lookup rebuilds from the actual disk state.
      if (folder_index != indexes.end())
        indexes.erase(folder_index);
      else
        indexes.clear();
    }
  }
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
}

std::optional<LoadedAirSlice> UChunkStorageService::ReadKnownAbsentTerrainSlice(
    const std::string &worldFolder, glm::ivec3 coord) const
{
  const glm::ivec3 column(coord.x, 0, coord.z);
  if (worldFolder.empty() || IsColumnSavePending(column))
    return std::nullopt;
  const auto evidence = LookupDiskColumn(worldFolder, coord, true);
  if (evidence.highest == kNoChunkSliceOnDisk || coord.y > evidence.highest || evidence.slice_present)
    return std::nullopt;
  // An uncommitted column write may have published higher slices before
  // this one: its absence is not evidence of AIR.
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
  {
    return -1;
  }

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

UChunkStorageService::DiskTerrainColumnIndex &UChunkStorageService::FindOrPrepareDiskIndex(
    const std::string &worldFolder, const std::string &cacheKey,
    IoCodecStorage *directoryPeak) const
{
  auto &indexes = HighestChunkSliceIndexByFolder;
  auto found = indexes.find(cacheKey);
  if (found == indexes.end())
  {
    if (indexes.size() == kMaxCachedDiskIndexes)
      indexes.erase(std::min_element(indexes.begin(), indexes.end(),
          [](const auto &a, const auto &b) { return a.second.last_access < b.second.last_access; }));
    found = indexes.try_emplace(cacheKey).first;
    try
    {
      BuildHighestChunkSliceIndex(worldFolder, found->second, directoryPeak);
    }
    catch (...)
    {
      indexes.erase(found);
      throw;
    }
  }
  found->second.last_access = ++DiskIndexAccessSequence;
  return found->second;
}

bool UChunkStorageService::RefreshDiskColumnIndex(
    const std::string &worldFolder, glm::ivec3 groundCoord,
    DiskTerrainColumnIndex &index) const
{
  const DiskTerrainColumnKey column{groundCoord.x, groundCoord.z};
  const auto dirty = index.dirty_columns.find(column);
  if (dirty == index.dirty_columns.end())
    return true;

  auto slices = ScanDiskColumnSlices(worldFolder, groundCoord);
  // Dirty entries always own a previously indexed column. RecordSlice waits
  // for this refresh before adding backing to it.
  const auto previous = index.slice_cys.find(column);
  const bool removed = slices.empty();
  index.dirty_slice_slots -= previous->second.capacity();
  if (removed)
    index.slice_cys.erase(previous);
  else
    previous->second = std::move(slices);
  index.dirty_columns.erase(dirty);
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);

  // Retire bucket history after substantial shrinkage. A failed compaction
  // still leaves this lookup valid; its caller drops the cached folder.
  const auto buckets = index.slice_cys.bucket_count();
  if (removed && buckets > 16 && index.slice_cys.size() < buckets / 4)
  {
    try
    {
      // MSVC rehash retains a larger existing table. Reserve a fresh table
      // and move the original nodes without copying their packed slices.
      decltype(index.slice_cys) compact;
      compact.reserve(std::max(size_t{8}, index.slice_cys.size() * 2));
      compact.merge(index.slice_cys);
      index.slice_cys.swap(compact);
    }
    catch (const std::bad_alloc &) { return false; }
  }
  return true;
}

UChunkStorageService::DiskColumnEvidence UChunkStorageService::LookupDiskColumn(
    const std::string &worldFolder, glm::ivec3 coord, bool checkSlice) const
{
  std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
  // Known-air validation probes the same folder for each column. Match
  // an already-normalized key without allocating a filesystem path for
  // every stamp. Aliases (including "..") still use lexical normalization.
  const auto matches = [&](const auto &item)
  {
    constexpr std::string_view suffix = "/chunks";
    const auto &key = item.first;
    if (key.size() != worldFolder.size() + suffix.size())
      return false;
    for (size_t i = 0; i < key.size(); ++i)
    {
      const char c = i < worldFolder.size() ? worldFolder[i] : suffix[i - worldFolder.size()];
#ifdef _WIN32
      if (key[i] != (c == '/' ? '\\' : c))
#else
      if (key[i] != c)
#endif
        return false;
    }
    return true;
  };
  auto &indexes = HighestChunkSliceIndexByFolder;
  const auto found = std::find_if(indexes.begin(), indexes.end(), matches);
  std::string normalized;
  if (found == indexes.end())
    normalized = HighestChunkSliceIndexKey(worldFolder);
  const auto &cache_key = found == indexes.end() ? normalized : found->first;
  auto &index = FindOrPrepareDiskIndex(worldFolder, cache_key);
  const bool retain = RefreshDiskColumnIndex(worldFolder, coord, index);
  DiskColumnEvidence evidence;
  const auto cached = index.slice_cys.find({coord.x, coord.z});
  if (cached != index.slice_cys.end())
  {
    const auto &slices = cached->second;
    evidence.highest = slices.back();
    evidence.slice_present = checkSlice && std::binary_search(slices.begin(), slices.end(), coord.y);
  }
  if (!retain)
    HighestChunkSliceIndexByFolder.erase(cache_key);
  return evidence;
}

int UChunkStorageService::GetHighestChunkSliceOnDisk(
    const std::string &worldFolder, glm::ivec3 groundCoord) const
{
  return LookupDiskColumn(worldFolder, groundCoord, false).highest;
}

bool UChunkStorageService::IsChunkSliceAbsentOnDisk(
    const std::string &worldFolder, glm::ivec3 chunkCoord) const
{
  if (worldFolder.empty())
    return false;
  return !LookupDiskColumn(worldFolder, chunkCoord, true).slice_present;
}

void UChunkStorageService::PrepareHighestChunkSliceIndex(
    const std::string &worldFolder, const IoCodecProbe *probe) const
{
  const std::string cache_key = HighestChunkSliceIndexKey(worldFolder);
  IoCodecStorage directory_peak;
  {
    std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
    FindOrPrepareDiskIndex(worldFolder, cache_key, probe ? &directory_peak : nullptr);
  }
  // This is a high point from earlier in the scan. Invoke the observer
  // outside the index lock and do not attribute the iterator to live roots.
  if (probe && directory_peak.kind == IoCodecKind::DiskDirectoryEntry)
    probe->sample(probe->context, directory_peak);
}

IoDiskIndexStorage UChunkStorageService::InspectDiskIndexStorage(const std::string *worldFolder) const
{
  const auto selected_key = worldFolder ? HighestChunkSliceIndexKey(*worldFolder) : std::string{};
  std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
  IoDiskIndexStorage result;
  StlSourceStorage storage, slices;
  const auto table = [&](const auto &values) {
    ++result.tables;
    result.nodes += values.size();
    result.bucket_slots += values.bucket_count();
    storage.Hash(values);
  };
  result.folders = HighestChunkSliceIndexByFolder.size();
  table(HighestChunkSliceIndexByFolder);
  for (const auto &[path, index] : HighestChunkSliceIndexByFolder)
  {
    const bool selected = worldFolder && path == selected_key;
    if (selected)
    {
      result.selected_initialized = index.initialized;
      result.selected_columns = index.slice_cys.size();
    }
    storage.Text(path);
    result.initialized += index.initialized;
    result.heights += index.slice_cys.size();
    result.columns += index.slice_cys.size();
    result.dirty += index.dirty_columns.size();
    result.dirty_slice_slots += index.dirty_slice_slots;
    table(index.slice_cys);
    table(index.dirty_columns);
    for (const auto &entry : index.slice_cys)
    {
      result.slices += entry.second.size();
      if (selected)
        result.selected_slices += entry.second.size();
      result.slice_slots += entry.second.capacity();
      slices.Buffer(entry.second.capacity(), sizeof(int));
    }
  }
  result.slice_requested = slices.bytes.requested;
  storage.Add(result.slice_requested);
  result.requested = storage.bytes.requested;
  result.supported = storage.bytes.supported && slices.bytes.supported;
  return result;
}

bool UChunkStorageService::RemoveChunkSliceFromDisk(
    const std::string &worldFolder, glm::ivec3 chunkCoord,
    std::string *outError, const IoCodecProbe *probe) const
{
  const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
  const std::string cache_key = HighestChunkSliceIndexKey(worldFolder);
  const DiskTerrainColumnKey column{ground.x, ground.z};
  const auto invalidate_cached_highest = [&]()
  {
    std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
    auto &indexes = HighestChunkSliceIndexByFolder;
    const auto folder_index = indexes.find(cache_key);
    if (folder_index != indexes.end() &&
        folder_index->second.initialized)
    {
      try
      {
        if (!folder_index->second.MarkDirty(column))
          indexes.erase(folder_index);
      }
      catch (const std::bad_alloc &) { indexes.erase(folder_index); }
      KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
    }
  };

  // Invalidate both before and after filesystem work. A concurrent lookup may
  // consume the first dirty mark and scan while removals are in progress; the
  // second mark forces the next lookup to see the completed disk state. Never
  // hold the global index mutex while the filesystem can block.
  invalidate_cached_highest();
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
      probe->sample(probe->context, {IoCodecKind::SliceCleanup, paths.bytes.requested,
                                    0, 0, 0, paths.bytes.supported});
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (ec)
    {
      success = false;
      if (outError && first_error.empty())
      {
        first_error = filePath + ": " + ec.message();
      }
    }
  }
  invalidate_cached_highest();
  if (outError && !success)
  {
    *outError = std::move(first_error);
  }
  return success;
}

bool UChunkStorageService::RemoveTerrainColumnFromDisk(
    const std::string &worldFolder, glm::ivec3 groundCoord,
    int maxWorldY, std::string *outError, int minWorldY, const IoCodecProbe *probe) const
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int maxCy = FloorDiv(maxWorldY, CHUNK_SIZE);
  const int highestOnDisk = GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  const int toCy = highestOnDisk == kNoChunkSliceOnDisk
                       ? maxCy
                       : std::max(maxCy, highestOnDisk);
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
      {
        first_error = std::move(remove_error);
      }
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
  if (success && !CompleteColumnCommit(worldFolder, groundCoord, &record_error))
  {
    success = false;
    if (first_error.empty())
      first_error = record_error.message();
  }
  if (outError && !success)
  {
    *outError = std::move(first_error);
  }
  return success;
}

std::string
UChunkStorageService::ColumnLightFilePath(const std::string &worldFolder,
                                          glm::ivec3 column)
{
  return worldFolder + "/light/" + std::to_string(column.x) + "_" +
         std::to_string(column.z) + ".json";
}

std::shared_ptr<const PersistedColumnLight>
UChunkStorageService::CaptureColumnLight(glm::ivec3 column,
                                         const UBlockWorld &world,
                                         UBlockRegistry &registry) const
{
  auto receipts = std::make_shared<PersistedColumnLight>();
  ColumnLightCaptureStats stats;
  const auto finish = [&]() -> std::shared_ptr<const PersistedColumnLight>
  {
    if (ObserveLightCapture)
      ObserveLightCapture(column, stats);
    return receipts;
  };
  const auto &profile = world.GetVerticalProfile();
  if (!profile.IsValid())
    return finish();
  const int64_t low = profile.MinChunkY(CHUNK_SIZE);
  const int64_t high = profile.MaxChunkY(CHUNK_SIZE);
  if (high - low + 1 > PersistedSectionLight::MaxDependencies)
    return finish();
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  size_t bytes = 0;
  for (int64_t cy = low; cy <= high; ++cy)
  {
    const glm::ivec3 coord(column.x, int(cy), column.z);
    if (ObserveLightCapture)
      if (const auto field =
              world.GetChunkManager().GetSectionLightField(coord))
      {
        ++stats.fields;
        stats.recorded_output += world.HasRecordedLightSamplingOutput(coord);
        stats.padded +=
            field->GetPaddedData() && field->GetPaddedDomains() == 3;
        stats.current +=
            world.HasCompleteLightSamplingCalculation(coord, catalog);
        const auto context =
            world.GetRecordedLightInputContext(coord, LightDomain::Sky);
        if (context && context->input_catalog)
        {
          stats.frozen_context += bool(context->content_certificate);
          stats.complete_context += context->inputs_complete;
          stats.retained_current += world.HasCompleteLightSamplingCalculation(
              coord, context->input_catalog);
          stats.equivalent_catalog +=
              context->input_catalog != catalog && catalog &&
              LightCacheCatalogsEquivalent(*context->input_catalog, *catalog);
          const ChunkInputStamp *stale = nullptr;
          const auto validation = ValidateRelightInputs(
              *context, world, context->input_catalog, true, &stale);
          stats.stale_inputs += validation != RelightInputValidation::Current;
          if (!stats.has_stale_sample &&
              validation != RelightInputValidation::Current)
          {
            stats.stale_reason = static_cast<int>(validation);
            if (stale)
            {
              const auto now =
                  world.CaptureInputStamp(stale->coord, false, true);
              stats.has_stale_sample = true;
              stats.stale_coord = stale->coord;
              stats.absent_before = static_cast<int>(stale->missingEvidence);
              stats.absent_now = static_cast<int>(now.missingEvidence);
              stats.incarnation_before = stale->incarnation;
              stats.incarnation_now = now.incarnation;
              stats.content_before = stale->content;
              stats.content_now = now.content;
            }
          }
        }
        else
          ++stats.no_context;
      }
    auto receipt =
        CaptureSectionLight(world, {column.x, int(cy), column.z}, catalog);
    if (!receipt)
      continue;
    const size_t size = PersistedLightBytes(*receipt);
    if (receipts->size() >= kMaxColumnLightSections ||
        size > kMaxColumnLightBytes - bytes)
      break;
    bytes += size;
    ++stats.exported;
    stats.bytes = bytes;
    receipts->push_back(
        std::make_shared<const PersistedSectionLight>(std::move(*receipt)));
  }
  return finish();
}

bool UChunkStorageService::WriteColumnLight(
    const std::string &worldFolder, glm::ivec3 column,
    const PersistedColumnLight &receipts, std::error_code *failure,
    const IoCodecProbe *probe, bool verify_staged,
    const std::function<void()> &before_replace) const
{
  if (failure)
    *failure = std::make_error_code(std::errc::invalid_argument);
  if (receipts.size() > kMaxColumnLightSections)
    return false;
  size_t bytes = 0;
  int64_t previous = std::numeric_limits<int>::min() - int64_t{1};
  for (const auto &receipt : receipts)
  {
    if (!receipt || receipt->coord.x != column.x ||
        receipt->coord.z != column.z || receipt->coord.y <= previous ||
        receipt->signature.empty() || receipt->signature.size() > persisted_light_detail::kMaxSignatureBytes ||
        receipt->inputs.size() > PersistedSectionLight::MaxDependencies ||
        PersistedLightBytes(*receipt) > kMaxColumnLightBytes - bytes)
      return false;
    previous = receipt->coord.y;
    bytes += PersistedLightBytes(*receipt);
  }
  const auto emit = [&](auto &append) {
    using namespace persisted_light_detail;
    append(R"({"column":[)");
    AppendReceiptNumber(append, column.x);
    append(",");
    AppendReceiptNumber(append, column.z);
    append(R"(],"fields":[)");
    bool first = true;
    for (const auto &receipt : receipts)
    {
      if (!first)
        append(",");
      first = false;
      AppendReceiptPayload(*receipt, true, append);
    }
    append(R"(],"format_version":1})");
  };
  std::vector<uint8_t> payload;
  const bool encoded = RunIoCodecWindow(probe, IoCodecWindow::JsonDump, [&] {
    size_t size = 0;
    auto count = [&](std::string_view text) { size += text.size(); };
    emit(count);
    if (size > kMaxColumnLightBytes)
      return false;
    payload.reserve(size);
    auto append = [&](std::string_view text) { payload.insert(payload.end(), text.begin(), text.end()); };
    emit(append);
    return true;
  });
  if (!encoded)
    return false;
  StlSourceStorage output;
  if (probe)
  {
    output.Buffer(payload.capacity(), sizeof(uint8_t));
    probe->sample(probe->context, {IoCodecKind::ReceiptEncode, 0, 0, output.bytes.requested,
                                  persisted_light_detail::kReceiptEncodingBufferBytes, output.bytes.supported});
  }
  try
  {
    const auto path = ColumnLightFilePath(worldFolder, column);
    if (probe)
    {
      StlSourceStorage scratch;
      scratch.Text(path);
      probe->sample(probe->context, {IoCodecKind::ReceiptWrite, scratch.bytes.requested,
                                    0, output.bytes.requested, 0,
                                    scratch.bytes.supported && output.bytes.supported});
    }
    return WriteBytesAtomically(path, payload, failure, TerrainFileDurability(), before_replace) &&
           (!verify_staged || VerifyPublishedBytes(path, payload, failure));
  }
  catch (const std::filesystem::filesystem_error &error)
  {
    if (failure)
      *failure = error.code();
    return false;
  }
}

namespace
{
StlSourceStorage ReceiptOutputBacking(const PersistedColumnLight &receipts) noexcept
{
  StlSourceStorage output;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // This is the locally built read result, with default make_shared controls
  // and one unique section allocation per decoded row.
  output.Add(sizeof(std::_Ref_count_obj2<PersistedColumnLight>));
  output.Buffer(receipts.capacity(), sizeof(PersistedColumnLight::value_type));
  for (const auto &section : receipts)
  {
    output.Add(sizeof(std::_Ref_count_obj2<const PersistedSectionLight>));
    persisted_light_detail::ReceiptTextAndInputs(*section, output);
  }
#else
  (void)receipts;
#endif
  return output;
}

struct ReceiptReadObservation
{
  const IoCodecProbe *destination;
  const PersistedColumnLight &decoded;
  size_t stack_buffer;

  static void Sample(void *context, const IoCodecStorage &inner) noexcept
  {
    const auto &value = *static_cast<ReceiptReadObservation *>(context);
    StlSourceStorage scratch;
    scratch.Add(inner.scratch_bytes);
    scratch.Add(inner.input_bytes);
    const auto output = ReceiptOutputBacking(value.decoded);
    const IoCodecStorage sample{inner.kind, scratch.bytes.requested, 0,
                                output.bytes.requested, value.stack_buffer + inner.stack_buffer_bytes,
                                inner.supported && scratch.bytes.supported && output.bytes.supported};
    value.destination->sample(value.destination->context, sample);
  }

  static void Window(void *context, IoCodecWindow kind, bool entering) noexcept
  {
    const auto *destination = static_cast<ReceiptReadObservation *>(context)->destination;
    if (destination->window)
      destination->window(destination->context, kind, entering);
  }
};
} // namespace

std::shared_ptr<const PersistedColumnLight>
UChunkStorageService::ReadColumnLight(const std::string &worldFolder,
                                      glm::ivec3 column, const IoCodecProbe *probe) const
{
  try
  {
    std::ifstream file(ColumnLightFilePath(worldFolder, column),
                       std::ios::binary);
    if (!file)
      return {};
    auto receipts = std::make_shared<PersistedColumnLight>();
    BufferedJsonStream source(file, kMaxColumnLightBytes);
    constexpr auto stack_bytes = sizeof(source) + sizeof(column_light_json::Reader);
    ReceiptReadObservation observation{probe, *receipts, stack_bytes};
    const IoCodecProbe section_probe{&observation, ReceiptReadObservation::Sample,
                                    ReceiptReadObservation::Window};
    column_light_json::Reader reader(column, *receipts, probe ? &section_probe : nullptr);
    const bool valid = RunIoCodecWindow(probe, IoCodecWindow::JsonParse, [&] {
      using Input = BufferedJsonInput<column_light_json::Reader>;
      nlohmann::detail::parser<json, Input> parser{Input{source, reader}};
      return parser.sax_parse(&reader, true) && source.Complete() && reader.Complete();
    });
    if (!valid)
      return {};
    if (probe)
    {
      const auto output = ReceiptOutputBacking(*receipts);
      probe->sample(probe->context, {IoCodecKind::ReceiptRead, 0, 0, output.bytes.requested,
                                    stack_bytes, output.bytes.supported});
    }
    return receipts;
  }
  catch (const json::exception &)
  {
    return {};
  }
}

bool UChunkStorageService::SaveTerrainColumn(glm::ivec3 groundCoord,
                                             const UBlockWorld &world,
                                             const std::string &worldFolder,
                                             UBlockRegistry &registry,
                                             int maxWorldY, int minWorldY,
                                             std::error_code *failure, bool verify_staged,
                                             const std::function<void()> &prepare_ids)
{
  if (failure)
    *failure = std::make_error_code(std::errc::state_not_recoverable);
  if (world.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord))
    return false; // Unknown disk data cannot authorize overwrite/truncation.
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  if (maxWorldY < minWorldY)
    return false;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int maxCy = FloorDiv(maxWorldY, CHUNK_SIZE);
  const int highestOnDisk = GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  const int highestData =
      GetHighestTerrainSliceForSave(world, groundCoord, maxWorldY, minWorldY);
  int highestToSave = highestData;
  if (highestOnDisk != kNoChunkSliceOnDisk)
  {
    highestToSave = highestToSave == kNoTerrainChunkSlice
                        ? highestOnDisk
                        : std::max(highestOnDisk, highestToSave);
  }
  if (highestToSave == kNoTerrainChunkSlice)
  {
    const auto light = CaptureColumnLight(groundCoord, world, registry);
    return WriteColumnLight(worldFolder, groundCoord, *light, failure, nullptr, verify_staged,
                            prepare_ids);
  }
  highestToSave = std::clamp(highestToSave, minCy, maxCy);

  // An absent RAM allocation is not a decoded AIR frame. Preflight the whole
  // range, including the indexed disk ceiling, before changing even metadata.
  // Known absence is accepted only through the world's ordinary evidence API.
  UBlockWorld::InputStampValidationBatch batch;
  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    if (!world.GetChunkManager().HasLoadedTerrainSlice(slice) &&
        !world.IsKnownAbsentAirChunk(slice, &batch))
      return false;
  }
  // Column light is the first file. A refused temp write must not create
  // block_ids.json or a pending column record. Both must be durable before
  // publishing the first file of a growing column.
  const auto light = CaptureColumnLight(groundCoord, world, registry);
  const bool grows = highestOnDisk == kNoChunkSliceOnDisk || highestToSave > highestOnDisk;
  const auto prepare_growth = [&]() {
    if (prepare_ids)
      prepare_ids();
    std::error_code ec;
    if (!BeginColumnCommit(worldFolder, groundCoord, highestOnDisk, &ec))
      throw std::filesystem::filesystem_error("Cannot record column growth", ec);
  };
  if (!WriteColumnLight(worldFolder, groundCoord, *light, failure, nullptr, verify_staged,
                        grows ? std::function<void()>(prepare_growth) : prepare_ids))
    return false;

  for (int cy = minCy; cy <= highestToSave; ++cy)
  {
    const glm::ivec3 slice(groundCoord.x, cy, groundCoord.z);
    const auto snapshot =
        world.GetChunkManager().MakeTerrainSaveSnapshot(slice);
    if (snapshot)
    {
      if (!SaveChunk(slice, *snapshot, worldFolder, registry, failure, verify_staged))
        return false;
    }
    else
    {
      const UChunk empty_slice(slice);
      if (!SaveChunk(slice, empty_slice, worldFolder, registry, failure, verify_staged))
        return false;
    }
  }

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
  // Also retires a record left by an earlier failed write of this column.
  return CompleteColumnCommit(worldFolder, groundCoord, failure);
}

int UChunkStorageService::LoadTerrainColumn(glm::ivec3 groundCoord,
                                            UBlockWorld &world,
                                            const std::string &worldFolder,
                                            UBlockRegistry &registry,
                                            int maxWorldY, int minWorldY)
{
  if (groundCoord.y != 0)
  {
    return -1;
  }
  if (IsColumnSavePending(groundCoord))
  {
    return -1;
  }
  const bool was_blocked =
      world.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord);

  int total = 0;
  const int minCy = FloorDiv(minWorldY, CHUNK_SIZE);
  const int highestOnDisk = GetHighestChunkSliceOnDisk(worldFolder, groundCoord);
  if (highestOnDisk == kNoChunkSliceOnDisk || highestOnDisk < minCy)
  {
    return 0;
  }
  const int highestToLoad = std::min(highestOnDisk, FloorDiv(maxWorldY, CHUNK_SIZE));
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
    {
      total += placed;
    }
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
    for (const auto &receipt : *receipts)
      if (!world.HasCompleteLightSamplingCalculation(
              receipt->coord, registry.GetDefinitionsCatalogSnapshot()))
        RestoreSectionLight(world, *receipt,
                            registry.GetDefinitionsCatalogSnapshot());
  return total > 0 ? total : 1;
}

bool UChunkStorageService::WriteStorageMarker(
    const std::string &worldFolder, std::error_code *failure) const
{
  json marker;
  marker["format_version"] = kStorageFormatVersion;
  marker["storage"] = ChunkWriteFormatToString(Settings.writeFormat);
  marker["legacy_json"] = true;
  const std::string chunks_file = worldFolder + "/chunks.json";
  const auto text = marker.dump();
  return WriteBytesAtomically(chunks_file,
                              std::vector<uint8_t>(text.begin(), text.end()),
                              failure, WorldFileDurability::Flushed);
}

std::optional<int> UChunkStorageService::ReadStorageFormatVersion(const std::string &worldFolder)
{
  const auto path = std::filesystem::path(worldFolder) / "chunks.json";
  std::error_code ec;
  if (!std::filesystem::exists(path, ec) && !ec)
    return std::nullopt;
  std::ifstream file(path, std::ios::binary);
  if (file)
  {
    const json marker = ParseWorldMetadata(file);
    if (marker.is_object() && !marker.contains("format_version"))
      return std::nullopt; // Legacy, unversioned marker.
    if (marker.contains("format_version") && FitsInt(marker["format_version"]) &&
        marker["format_version"] > 0)
      return marker["format_version"].get<int>();
  }
  throw std::runtime_error("Cannot read the world format in chunks.json. "
                           "Check the file or restore a backup. The world was not changed.");
}

std::string UChunkStorageService::DescribeUnsupportedStorageFormat(const std::string &worldFolder)
{
  std::optional<int> version;
  try
  {
    version = ReadStorageFormatVersion(worldFolder);
  }
  catch (const std::runtime_error &error)
  {
    return error.what();
  }
  if (!version || *version <= kStorageFormatVersion)
    return {};
  return "This world was saved by a newer version of Cubatarium (world format " +
         std::to_string(*version) + "; this version reads up to format " +
         std::to_string(kStorageFormatVersion) +
         "). Update the game to open it. The world was not changed.";
}

void UChunkStorageService::ApplyStorageMarkerFromDisk(
    const std::string &worldFolder)
{
  const std::string chunks_file = worldFolder + "/chunks.json";
  if (!std::filesystem::exists(chunks_file))
  {
    return;
  }
  try
  {
    std::ifstream file(chunks_file);
    if (!file.is_open())
    {
      return;
    }
    const json marker = json::parse(file);
    if (marker.contains("storage") && marker["storage"].is_string())
    {
      Settings.writeFormat =
          ChunkWriteFormatFromString(marker["storage"].get<std::string>());
    }
  }
  catch (const json::exception &)
  {
  }
}

std::string UChunkStorageService::PendingColumnRecordPath(const std::string &worldFolder,
                                                         glm::ivec3 column)
{
  return worldFolder + "/pending_columns/" + std::to_string(column.x) + "_" +
         std::to_string(column.z) + ".json";
}

std::string UChunkStorageService::QuarantineRoot(const std::string &worldFolder)
{
  return worldFolder + "/quarantine";
}

bool UChunkStorageService::BeginColumnCommit(const std::string &worldFolder, glm::ivec3 column,
                                             int committedTop, std::error_code *failure) const
{
  const std::filesystem::path record(PendingColumnRecordPath(worldFolder, column));
  std::error_code ec;
  if (std::filesystem::exists(record, ec))
    return true;
  if (ec)
  {
    if (failure)
      *failure = ec;
    return false;
  }
  ec = WriteColumnRecord(record, column, committedTop);
  if (failure)
    *failure = ec;
  return !ec;
}

bool UChunkStorageService::CompleteColumnCommit(const std::string &worldFolder,
                                                glm::ivec3 column,
                                                std::error_code *failure) const
{
  std::error_code ec;
  std::filesystem::remove(PendingColumnRecordPath(worldFolder, column), ec);
  if (ec && failure)
    *failure = ec;
  return !ec;
}

bool UChunkStorageService::HasPendingColumnCommit(const std::string &worldFolder,
                                                  glm::ivec3 column) const
{
  std::error_code ec;
  // A filesystem error cannot certify the absence of a record.
  return std::filesystem::exists(PendingColumnRecordPath(worldFolder, column), ec) || ec;
}

bool UChunkStorageService::MoveTerrainColumnToQuarantine(
    const std::string &worldFolder, glm::ivec3 column, const std::string &destination,
    size_t *movedSlices, std::string *outError) const
{
  namespace fs = std::filesystem;
  column.y = 0;
  std::string first_error;
  size_t moved = 0;
  const fs::path chunks_target = fs::path(destination) / "chunks";
  // An interruption during user-approved quarantine can leave the bottom
  // slices missing. The first-save marker lets recovery finish the move
  // instead of interpreting that gap as AIR on the next launch.
  // An older growth record would preserve the remaining bottom slices and
  // turn missing ones into AIR. Replace it with this whole-column intent.
  if (const auto ec = WriteColumnRecord(PendingColumnRecordPath(worldFolder, column),
                                        column, kNoChunkSliceOnDisk))
  {
    if (outError)
      *outError = ec.message();
    return false;
  }
  try
  {
    for (const int cy : ScanDiskColumnSlices(worldFolder, column))
      for (const auto format : {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
      {
        const fs::path slice(ChunkFilePath(worldFolder, {column.x, cy, column.z}, format));
        if (MoveFileInto(slice, chunks_target, first_error, true))
          ++moved;
      }
    const fs::path light(ColumnLightFilePath(worldFolder, column));
    MoveFileInto(light, fs::path(destination) / "light", first_error, true);
    // The marker is the last file moved, even after a partially failed try.
    if (first_error.empty())
      MoveFileInto(PendingColumnRecordPath(worldFolder, column),
                   fs::path(destination) / "pending_columns", first_error);
  }
  catch (const fs::filesystem_error &error)
  {
    first_error = error.what();
  }
  {
    std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
    const auto folder_index = HighestChunkSliceIndexByFolder.find(HighestChunkSliceIndexKey(worldFolder));
    if (folder_index != HighestChunkSliceIndexByFolder.end() && folder_index->second.initialized)
    {
      try
      {
        if (!folder_index->second.MarkDirty({column.x, column.z}))
          HighestChunkSliceIndexByFolder.erase(folder_index);
      }
      catch (const std::bad_alloc &) { HighestChunkSliceIndexByFolder.erase(folder_index); }
    }
  }
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
  if (movedSlices)
    *movedSlices = moved;
  if (outError && !first_error.empty())
    *outError = first_error;
  return first_error.empty();
}

UChunkStorageService::ColumnCommitRecovery
UChunkStorageService::RecoverUncommittedColumns(const std::string &worldFolder) const
{
  namespace fs = std::filesystem;
  ColumnCommitRecovery result;
  const fs::path records(fs::path(worldFolder) / "pending_columns");
  std::error_code ec;
  if (worldFolder.empty() || (!fs::exists(records, ec) && !ec))
    return result;
  std::vector<fs::path> pending;
  for (fs::directory_iterator it(records, ec), end; !ec && it != end; it.increment(ec))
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
      fs::path(QuarantineRoot(worldFolder)) / ("uncommitted-" + QuarantineStamp());
  result.quarantine_folder = destination.string();
  for (const auto &record : pending)
  {
    const auto stem = ParseColumnStem(record.stem().string());
    std::optional<int> committed_top;
    std::ifstream input(record, std::ios::binary);
    const json body = input ? ParseWorldMetadata(input) : json();
    input.close(); // The file must be closed before renaming it on Windows.
    // A corrupt record is not proof of an uncommitted first save. Preserve
    // both the marker and all slices until the metadata can be recovered.
    if (!stem || record.filename() != fs::path(PendingColumnRecordPath(
            worldFolder, {stem->x, 0, stem->y})).filename() ||
        !body.contains("format_version") || !body["format_version"].is_number_integer() ||
        body["format_version"] != 1 || !body.contains("column") ||
        body["column"] != json::array({stem->x, stem->y}) ||
        !FitsInt(body["column"][0]) || !FitsInt(body["column"][1]) ||
        !body.contains("committed_top") ||
        (!body["committed_top"].is_null() &&
         (!FitsInt(body["committed_top"]) || body["committed_top"] == kNoChunkSliceOnDisk)))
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
        result.first_error = "Missing committed top for column record: " + record.string();
        break;
      }
    }
    if (!committed_top)
    {
      // Never committed before: the whole column rolls back to "not saved".
      size_t moved = 0;
      std::string error;
      MoveTerrainColumnToQuarantine(worldFolder, column, destination.string(), &moved, &error);
      if (result.first_error.empty())
        result.first_error = error;
      result.slices += moved;
    }
    else
    {
      std::string column_error;
      for (const int cy : ScanDiskColumnSlices(worldFolder, column))
      {
        if (cy <= *committed_top)
          continue;
        for (const auto format : {ChunkDiskFormat::Binary, ChunkDiskFormat::Json})
        {
          const fs::path slice(ChunkFilePath(worldFolder, {column.x, cy, column.z}, format));
          if (MoveFileInto(slice, destination / "chunks", column_error, true))
            ++result.slices;
        }
      }
      if (column_error.empty())
        MoveFileInto(record, destination / "pending_columns", column_error);
      if (result.first_error.empty())
        result.first_error = column_error;
    }
    if (!result.first_error.empty())
      break;
    ++result.columns;
  }
  {
    // Any index built before recovery described the uncommitted slices.
    std::lock_guard<std::mutex> lock(HighestChunkSliceCacheMutex);
    HighestChunkSliceIndexByFolder.erase(HighestChunkSliceIndexKey(worldFolder));
  }
  KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
  return result;
}

bool UChunkStorageService::IsColumnSavePending(glm::ivec3 groundCoord) const
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  return PendingSaveColumns.count(groundCoord) > 0;
}

void UChunkStorageService::MarkColumnSavePending(glm::ivec3 groundCoord)
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  const bool changed=PendingSaveProvenanceKnown;
  PendingSaveProvenanceKnown=false;
  PendingSaveWriteOwner.reset();
  if (PendingSaveColumns.insert(groundCoord).second || changed)
    KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
}

void UChunkStorageService::MarkColumnSavePendingForIo(glm::ivec3 ground,
    const UAsyncChunkIO &io,const std::shared_ptr<AsyncIoCredit> &credit)
{
  ground.y=0;
  const auto owner=io.TerrainWriteOwner(credit);
  const bool known=!owner.expired() && (PendingSaveColumns.empty() ||
      (PendingSaveProvenanceKnown && !PendingSaveWriteOwner.owner_before(owner) &&
       !owner.owner_before(PendingSaveWriteOwner)));
  const bool changed=PendingSaveProvenanceKnown!=known;
  PendingSaveProvenanceKnown=known;
  if(known)PendingSaveWriteOwner=owner;else PendingSaveWriteOwner.reset();
  if(PendingSaveColumns.insert(ground).second || changed)
    KnownAirEvidenceRevision.fetch_add(1,std::memory_order_release);
}

bool UChunkStorageService::PendingSaveSourceBound(const UAsyncChunkIO *io) const noexcept
{
  if(PendingSaveColumns.empty())return true;
  if(!io || !PendingSaveProvenanceKnown || PendingSaveWriteOwner.expired())return false;
  return !PendingSaveWriteOwner.owner_before(io->OutstandingWrites) &&
         !io->OutstandingWrites.owner_before(PendingSaveWriteOwner);
}

void UChunkStorageService::ClearColumnSavePending(glm::ivec3 groundCoord)
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  if (PendingSaveColumns.erase(groundCoord))
    KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
  if(PendingSaveColumns.empty())
  {
    PendingSaveWriteOwner.reset();PendingSaveProvenanceKnown=true;
  }
}

} // namespace cutum
