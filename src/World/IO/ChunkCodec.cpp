#include "World/IO/ChunkCodec.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/BufferedJsonStream.h"
#include "World/IO/ColumnLightJsonReader.h"
#include "World/IO/WorldMetadataJson.h"
#include "World/Lighting/PersistedSectionLight.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <ctime>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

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
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())))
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

bool FitsInt(const json &number)
{
  if (number.is_number_unsigned())
    return number.get<uint64_t>() <= (std::numeric_limits<int>::max)();
  return number.is_number_integer() &&
         number.get<int64_t>() >= (std::numeric_limits<int>::min)() &&
         number.get<int64_t>() <= (std::numeric_limits<int>::max)();
}

StlSourceStorage ReceiptOutputBacking(
    const PersistedColumnLight &receipts) noexcept
{
  StlSourceStorage output;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // Locally built read result with default make_shared controls and one unique
  // section allocation per decoded row.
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
    const IoCodecStorage sample{
        inner.kind, scratch.bytes.requested, 0, output.bytes.requested,
        value.stack_buffer + inner.stack_buffer_bytes,
        inner.supported && scratch.bytes.supported && output.bytes.supported};
    value.destination->sample(value.destination->context, sample);
  }

  static void Window(void *context, IoCodecWindow kind, bool entering) noexcept
  {
    const auto *destination =
        static_cast<ReceiptReadObservation *>(context)->destination;
    if (destination->window)
      destination->window(destination->context, kind, entering);
  }
};

void CollectLightCaptureDiagnostics(
    glm::ivec3 coord, const UBlockWorld &world,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
    ColumnLightCaptureStats &stats)
{
  const auto field = world.GetChunkManager().GetSectionLightField(coord);
  if (!field)
    return;
  ++stats.fields;
  stats.recorded_output += world.HasRecordedLightSamplingOutput(coord);
  stats.padded += field->GetPaddedData() && field->GetPaddedDomains() == 3;
  stats.current += world.HasCompleteLightSamplingCalculation(coord, catalog);
  const auto context =
      world.GetRecordedLightInputContext(coord, LightDomain::Sky);
  if (!context || !context->input_catalog)
  {
    ++stats.no_context;
    return;
  }
  stats.frozen_context += bool(context->content_certificate);
  stats.complete_context += context->inputs_complete;
  stats.retained_current +=
      world.HasCompleteLightSamplingCalculation(coord, context->input_catalog);
  stats.equivalent_catalog +=
      context->input_catalog != catalog && catalog &&
      LightCacheCatalogsEquivalent(*context->input_catalog, *catalog);
  const ChunkInputStamp *stale = nullptr;
  const auto validation = ValidateRelightInputs(
      *context, world, context->input_catalog, true, &stale);
  stats.stale_inputs += validation != RelightInputValidation::Current;
  if (!stats.has_stale_sample && validation != RelightInputValidation::Current)
  {
    stats.stale_reason = static_cast<int>(validation);
    if (stale)
    {
      const auto now = world.CaptureInputStamp(stale->coord, false, true);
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

} // namespace

std::string UChunkCodec::ChunksDir(const std::string &worldFolder)
{
  return worldFolder + "/chunks";
}

std::string UChunkCodec::ChunkFilePath(const std::string &worldFolder,
                                       glm::ivec3 coord, ChunkDiskFormat format)
{
  const char *ext =
      format == ChunkDiskFormat::Json ? kJsonExtension : kBinaryExtension;
  return ChunksDir(worldFolder) + "/" + CoordStem(coord) + ext;
}

std::string UChunkCodec::ColumnLightFilePath(const std::string &worldFolder,
                                             glm::ivec3 column)
{
  return worldFolder + "/light/" + std::to_string(column.x) + "_" +
         std::to_string(column.z) + ".json";
}

std::string UChunkCodec::PendingColumnRecordPath(const std::string &worldFolder,
                                                 glm::ivec3 column)
{
  return worldFolder + "/pending_columns/" + std::to_string(column.x) + "_" +
         std::to_string(column.z) + ".json";
}

std::string UChunkCodec::QuarantineRoot(const std::string &worldFolder)
{
  return worldFolder + "/quarantine";
}

bool UChunkCodec::HasChunkFilesOnDisk(const std::string &worldFolder)
{
  const std::filesystem::path chunks_dir = ChunksDir(worldFolder);
  return HasExtensionFiles(chunks_dir, kBinaryExtension) ||
         HasExtensionFiles(chunks_dir, kJsonExtension);
}

ChunkDiskFormat UChunkCodec::DetectFormatOnDisk(const std::string &worldFolder,
                                                glm::ivec3 coord)
{
  if (std::filesystem::exists(
          ChunkFilePath(worldFolder, coord, ChunkDiskFormat::Binary)))
    return ChunkDiskFormat::Binary;
  if (std::filesystem::exists(
          ChunkFilePath(worldFolder, coord, ChunkDiskFormat::Json)))
    return ChunkDiskFormat::Json;
  return ChunkDiskFormat::Absent;
}

std::optional<glm::ivec3> UChunkCodec::ParseDiskSliceStem(
    std::string_view stem) noexcept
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

std::optional<glm::ivec2> UChunkCodec::ParseColumnStem(
    std::string_view stem) noexcept
{
  const auto split = stem.find('_');
  if (split == std::string_view::npos ||
      stem.find('_', split + 1) != std::string_view::npos)
    return std::nullopt;
  glm::ivec2 column;
  if (!TryParseInt(stem.substr(0, split), column.x) ||
      !TryParseInt(stem.substr(split + 1), column.y))
    return std::nullopt;
  return column;
}

void UChunkCodec::InsertDiskSlice(std::vector<int> &slices, int cy)
{
  const auto position = std::lower_bound(slices.begin(), slices.end(), cy);
  if (position == slices.end() || *position != cy)
    slices.insert(position, cy);
}

bool UChunkCodec::IsChunkSliceExtension(std::string_view extension) noexcept
{
  return extension == kJsonExtension || extension == kBinaryExtension;
}

SerializedChunk UChunkCodec::SerializeChunk(
    glm::ivec3 chunkCoord, const UChunk &chunk,
    const ChunkStorageSettings &settings, const IoCodecProbe *probe)
{
  const BlockIdRemap *remap = settings.blockIdRemap.get();
  if (settings.writeFormat == ChunkWriteFormat::Json)
  {
    UJsonChunkSerializer serializer;
    serializer.SetBlockIdRemap(remap);
    return serializer.Serialize(chunkCoord, chunk, probe);
  }
  UBinaryChunkSerializer serializer;
  serializer.SetBlockIdRemap(remap);
  return serializer.Serialize(chunkCoord, chunk, probe);
}

UChunkBuffer UChunkCodec::DeserializeChunk(const std::vector<uint8_t> &bytes,
                                           glm::ivec3 chunkCoord,
                                           ChunkDiskFormat format,
                                           UBlockRegistry &registry,
                                           const BlockIdRemap *remap,
                                           const IoCodecProbe *probe)
{
  if (format == ChunkDiskFormat::Absent || bytes.empty())
    return {};
  if (format == ChunkDiskFormat::Json)
  {
    UJsonChunkSerializer serializer;
    serializer.SetBlockIdRemap(remap);
    return serializer.Deserialize(bytes, chunkCoord, registry, probe);
  }
  UBinaryChunkSerializer serializer;
  serializer.SetBlockIdRemap(remap);
  return serializer.Deserialize(bytes, chunkCoord, registry, probe);
}

UChunkBuffer UChunkCodec::DeserializeChunkStream(
    std::istream &file, glm::ivec3 chunkCoord, ChunkDiskFormat format,
    UBlockRegistry &registry, const BlockIdRemap *remap,
    const IoCodecProbe *probe, bool injectInvalidFrame)
{
  if (format == ChunkDiskFormat::Json)
  {
    UJsonChunkSerializer serializer;
    serializer.SetBlockIdRemap(remap);
    return serializer.DeserializeStream(file, chunkCoord, registry, probe,
                                        injectInvalidFrame);
  }
  if (format == ChunkDiskFormat::Binary)
  {
    const auto bytes = ReadBinaryChunkBytes(file);
    return DeserializeChunk(bytes, chunkCoord, format, registry, remap, probe);
  }
  return {};
}

std::vector<uint8_t> UChunkCodec::ReadBinaryChunkBytes(std::istream &file)
{
  if (!file)
    return {};

  file.seekg(0, std::ios::end);
  const auto length = static_cast<std::streamoff>(file.tellg());
  if (length <= 0 ||
      length >
          static_cast<std::streamoff>(UBinaryChunkSerializer::kMaxFrameBytes))
    return {};

  file.seekg(0, std::ios::beg);
  if (!file)
    return {};
  std::vector<uint8_t> bytes(static_cast<size_t>(length));
  if (!file.read(reinterpret_cast<char *>(bytes.data()),
                 static_cast<std::streamsize>(length)) ||
      file.peek() != std::char_traits<char>::eof() || file.bad())
    return {};
  return bytes;
}

bool UChunkCodec::WriteBytesAtomically(
    const std::string &filePath, const std::vector<uint8_t> &bytes,
    std::error_code *failure, WorldFileDurability durability,
    const std::function<void()> &before_replace)
{
  const auto error =
      bytes.empty()
          ? std::make_error_code(std::errc::invalid_argument)
          : WriteWorldFileBytesAtomically(filePath, bytes.data(), bytes.size(),
                                          durability, nullptr, before_replace);
  if (failure)
    *failure = error;
  return !error;
}

bool UChunkCodec::ReadBytesFromFile(const std::string &filePath,
                                    std::vector<uint8_t> &outBytes)
{
  std::ifstream file(filePath, std::ios::binary);
  if (!file.is_open())
    return false;
  outBytes.assign(std::istreambuf_iterator<char>(file),
                  std::istreambuf_iterator<char>());
  return !outBytes.empty();
}

bool UChunkCodec::VerifyPublishedBytes(const std::filesystem::path &path,
                                       const std::vector<uint8_t> &bytes,
                                       std::error_code *failure)
{
  std::ifstream input(path, std::ios::binary);
  std::array<uint8_t, 4096> block;
  size_t offset = 0;
  while (offset < bytes.size())
  {
    const auto count = (std::min)(block.size(), bytes.size() - offset);
    if (!input.read(reinterpret_cast<char *>(block.data()),
                    static_cast<std::streamsize>(count)) ||
        !std::equal(block.data(), block.data() + count, bytes.data() + offset))
      break;
    offset += count;
  }
  const bool verified = offset == bytes.size() &&
                        input.peek() == std::char_traits<char>::eof() &&
                        input.eof() && !input.bad();
  if (!verified && failure)
    *failure = std::make_error_code(std::errc::io_error);
  return verified;
}

std::shared_ptr<const PersistedColumnLight> UChunkCodec::CaptureColumnLight(
    glm::ivec3 column, const UBlockWorld &world, UBlockRegistry &registry,
    const std::function<void(glm::ivec3, const ColumnLightCaptureStats &)>
        &observe)
{
  auto receipts = std::make_shared<PersistedColumnLight>();
  ColumnLightCaptureStats stats;
  const auto finish = [&]() -> std::shared_ptr<const PersistedColumnLight>
  {
    if (observe)
      observe(column, stats);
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
    const glm::ivec3 coord(column.x, static_cast<int>(cy), column.z);
    if (observe)
      CollectLightCaptureDiagnostics(coord, world, catalog, stats);
    auto receipt = CaptureSectionLight(world, coord, catalog);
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

bool UChunkCodec::WriteColumnLight(
    const std::string &worldFolder, glm::ivec3 column,
    const PersistedColumnLight &receipts, std::error_code *failure,
    const IoCodecProbe *probe, bool verify_staged,
    const std::function<void()> &before_replace)
{
  if (failure)
    *failure = std::make_error_code(std::errc::invalid_argument);
  if (receipts.size() > kMaxColumnLightSections)
    return false;
  size_t bytes = 0;
  int64_t previous = (std::numeric_limits<int>::min)() - int64_t{1};
  for (const auto &receipt : receipts)
  {
    if (!receipt || receipt->coord.x != column.x ||
        receipt->coord.z != column.z || receipt->coord.y <= previous ||
        receipt->signature.empty() ||
        receipt->signature.size() > persisted_light_detail::kMaxSignatureBytes ||
        receipt->inputs.size() > PersistedSectionLight::MaxDependencies ||
        PersistedLightBytes(*receipt) > kMaxColumnLightBytes - bytes)
      return false;
    previous = receipt->coord.y;
    bytes += PersistedLightBytes(*receipt);
  }
  const auto emit = [&](auto &append)
  {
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
    auto append = [&](std::string_view text) {
      payload.insert(payload.end(), text.begin(), text.end());
    };
    emit(append);
    return true;
  });
  if (!encoded)
    return false;
  StlSourceStorage output;
  if (probe)
  {
    output.Buffer(payload.capacity(), sizeof(uint8_t));
    probe->sample(probe->context,
                  {IoCodecKind::ReceiptEncode, 0, 0, output.bytes.requested,
                   persisted_light_detail::kReceiptEncodingBufferBytes,
                   output.bytes.supported});
  }
  try
  {
    const auto path = ColumnLightFilePath(worldFolder, column);
    if (probe)
    {
      StlSourceStorage scratch;
      scratch.Text(path);
      probe->sample(probe->context,
                    {IoCodecKind::ReceiptWrite, scratch.bytes.requested, 0,
                     output.bytes.requested, 0,
                     scratch.bytes.supported && output.bytes.supported});
    }
    return WriteBytesAtomically(path, payload, failure, TerrainFileDurability(),
                                before_replace) &&
           (!verify_staged || VerifyPublishedBytes(path, payload, failure));
  }
  catch (const std::filesystem::filesystem_error &error)
  {
    if (failure)
      *failure = error.code();
    return false;
  }
}

std::shared_ptr<const PersistedColumnLight> UChunkCodec::ReadColumnLight(
    const std::string &worldFolder, glm::ivec3 column,
    const IoCodecProbe *probe)
{
  try
  {
    std::ifstream file(ColumnLightFilePath(worldFolder, column),
                       std::ios::binary);
    if (!file)
      return {};
    auto receipts = std::make_shared<PersistedColumnLight>();
    BufferedJsonStream source(file, kMaxColumnLightBytes);
    constexpr auto stack_bytes =
        sizeof(source) + sizeof(column_light_json::Reader);
    ReceiptReadObservation observation{probe, *receipts, stack_bytes};
    const IoCodecProbe section_probe{&observation,
                                     ReceiptReadObservation::Sample,
                                     ReceiptReadObservation::Window};
    column_light_json::Reader reader(column, *receipts,
                                     probe ? &section_probe : nullptr);
    const bool valid = RunIoCodecWindow(probe, IoCodecWindow::JsonParse, [&] {
      using Input = BufferedJsonInput<column_light_json::Reader>;
      nlohmann::detail::parser<json, Input> parser{Input{source, reader}};
      return parser.sax_parse(&reader, true) && source.Complete() &&
             reader.Complete();
    });
    if (!valid)
      return {};
    if (probe)
    {
      const auto output = ReceiptOutputBacking(*receipts);
      probe->sample(probe->context,
                    {IoCodecKind::ReceiptRead, 0, 0, output.bytes.requested,
                     stack_bytes, output.bytes.supported});
    }
    return receipts;
  }
  catch (const json::exception &)
  {
    return {};
  }
}

std::optional<int> UChunkCodec::ReadStorageFormatVersion(
    const std::string &worldFolder)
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
      return std::nullopt;
    if (marker.contains("format_version") && FitsInt(marker["format_version"]) &&
        marker["format_version"] > 0)
      return marker["format_version"].get<int>();
  }
  throw std::runtime_error(
      "Cannot read the world format in chunks.json. "
      "Check the file or restore a backup. The world was not changed.");
}

std::string UChunkCodec::DescribeUnsupportedStorageFormat(
    const std::string &worldFolder)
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

bool UChunkCodec::WriteStorageMarker(const std::string &worldFolder,
                                     ChunkWriteFormat writeFormat,
                                     std::error_code *failure)
{
  json marker;
  marker["format_version"] = kStorageFormatVersion;
  marker["storage"] = ChunkWriteFormatToString(writeFormat);
  marker["legacy_json"] = true;
  const std::string chunks_file = worldFolder + "/chunks.json";
  const auto text = marker.dump();
  return WriteBytesAtomically(chunks_file,
                              std::vector<uint8_t>(text.begin(), text.end()),
                              failure, WorldFileDurability::Flushed);
}

std::optional<ChunkWriteFormat> UChunkCodec::ReadStorageWriteFormat(
    const std::string &worldFolder)
{
  const std::string chunks_file = worldFolder + "/chunks.json";
  if (!std::filesystem::exists(chunks_file))
    return std::nullopt;
  try
  {
    std::ifstream file(chunks_file);
    if (!file.is_open())
      return std::nullopt;
    const json marker = json::parse(file);
    if (marker.contains("storage") && marker["storage"].is_string())
      return ChunkWriteFormatFromString(marker["storage"].get<std::string>());
  }
  catch (const json::exception &)
  {
  }
  return std::nullopt;
}

std::error_code UChunkCodec::WriteColumnCommitRecord(
    const std::string &worldFolder, glm::ivec3 column, int committedTop)
{
  json body;
  body["format_version"] = 1;
  body["column"] = json::array({column.x, column.z});
  body["committed_top"] =
      committedTop == kNoChunkSliceOnDisk ? json(nullptr) : json(committedTop);
  const auto text = body.dump();
  // The record must reach disk before the slices it guards.
  return WriteWorldFileBytesAtomically(
      PendingColumnRecordPath(worldFolder, column), text.data(), text.size(),
      WorldFileDurability::Flushed);
}

bool UChunkCodec::BeginColumnCommit(const std::string &worldFolder,
                                    glm::ivec3 column, int committedTop,
                                    std::error_code *failure)
{
  const std::filesystem::path record(
      PendingColumnRecordPath(worldFolder, column));
  std::error_code ec;
  if (std::filesystem::exists(record, ec))
    return true;
  if (ec)
  {
    if (failure)
      *failure = ec;
    return false;
  }
  ec = WriteColumnCommitRecord(worldFolder, column, committedTop);
  if (failure)
    *failure = ec;
  return !ec;
}

bool UChunkCodec::CompleteColumnCommit(const std::string &worldFolder,
                                       glm::ivec3 column,
                                       std::error_code *failure)
{
  std::error_code ec;
  std::filesystem::remove(PendingColumnRecordPath(worldFolder, column), ec);
  if (ec && failure)
    *failure = ec;
  return !ec;
}

bool UChunkCodec::HasPendingColumnCommit(const std::string &worldFolder,
                                         glm::ivec3 column)
{
  std::error_code ec;
  // A filesystem error cannot certify the absence of a record.
  return std::filesystem::exists(PendingColumnRecordPath(worldFolder, column),
                                 ec) ||
         ec;
}

std::string UChunkCodec::QuarantineStamp()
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

bool UChunkCodec::MoveFileInto(const std::filesystem::path &source,
                               const std::filesystem::path &directory,
                               std::string &first_error, bool optional)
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

} // namespace cutum
