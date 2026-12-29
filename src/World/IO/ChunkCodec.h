#pragma once

#include "World/Chunks/ChunkBuffer.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/IO/WorldFileDurability.h"
#include "World/Lighting/PersistedSectionLightTypes.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <iosfwd>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace cutum
{

inline constexpr int kNoChunkSliceOnDisk = std::numeric_limits<int>::min();

class UBlockRegistry;
class UBlockWorld;
class UChunk;

struct ColumnLightCaptureStats
{
  size_t fields{0}, padded{0}, current{0}, retained_current{0},
      equivalent_catalog{0}, stale_inputs{0}, no_context{0}, exported{0},
      bytes{0};
  size_t frozen_context{0}, complete_context{0}, recorded_output{0};
  bool has_stale_sample{false};
  glm::ivec3 stale_coord{0};
  int stale_reason{0}, absent_before{0}, absent_now{0};
  uint64_t incarnation_before{0}, incarnation_now{0}, content_before{0},
      content_now{0};
};

// Stateless codec, path naming, light receipt I/O, and commit-record helpers.
// Safe to call directly from worker threads without constructing a stateful
// UChunkStorageService.
class UChunkCodec
{
public:
  static constexpr int kStorageFormatVersion = 4;
  static constexpr const char *kBinaryExtension = ".cchunk";
  static constexpr const char *kJsonExtension = ".json";

  static std::string ChunksDir(const std::string &worldFolder);
  static std::string ChunkFilePath(const std::string &worldFolder,
                                   glm::ivec3 coord, ChunkDiskFormat format);
  static std::string ColumnLightFilePath(const std::string &worldFolder,
                                         glm::ivec3 column);
  static std::string PendingColumnRecordPath(const std::string &worldFolder,
                                             glm::ivec3 column);
  static std::string QuarantineRoot(const std::string &worldFolder);

  static bool HasChunkFilesOnDisk(const std::string &worldFolder);
  static ChunkDiskFormat DetectFormatOnDisk(const std::string &worldFolder,
                                            glm::ivec3 coord);

  static std::optional<glm::ivec3> ParseDiskSliceStem(std::string_view stem) noexcept;
  static std::optional<glm::ivec2> ParseColumnStem(std::string_view stem) noexcept;
  static void InsertDiskSlice(std::vector<int> &slices, int cy);
  static bool IsChunkSliceExtension(std::string_view extension) noexcept;

  static SerializedChunk SerializeChunk(glm::ivec3 chunkCoord,
                                        const UChunk &chunk,
                                        const ChunkStorageSettings &settings,
                                        const IoCodecProbe *probe = nullptr);
  static UChunkBuffer DeserializeChunk(const std::vector<uint8_t> &bytes,
                                       glm::ivec3 chunkCoord,
                                       ChunkDiskFormat format,
                                       UBlockRegistry &registry,
                                       const BlockIdRemap *remap = nullptr,
                                       const IoCodecProbe *probe = nullptr);
  static UChunkBuffer DeserializeChunkStream(
      std::istream &file, glm::ivec3 chunkCoord, ChunkDiskFormat format,
      UBlockRegistry &registry, const BlockIdRemap *remap = nullptr,
      const IoCodecProbe *probe = nullptr, bool injectInvalidFrame = false);

  static std::vector<uint8_t> ReadBinaryChunkBytes(std::istream &file);
  static bool WriteBytesAtomically(
      const std::string &filePath, const std::vector<uint8_t> &bytes,
      std::error_code *failure = nullptr,
      WorldFileDurability durability = WorldFileDurability::Ordered,
      const std::function<void()> &before_replace = {});
  static bool ReadBytesFromFile(const std::string &filePath,
                                std::vector<uint8_t> &outBytes);
  static bool VerifyPublishedBytes(const std::filesystem::path &path,
                                   const std::vector<uint8_t> &bytes,
                                   std::error_code *failure = nullptr);

  static std::shared_ptr<const PersistedColumnLight> CaptureColumnLight(
      glm::ivec3 column, const UBlockWorld &world, UBlockRegistry &registry,
      const std::function<void(glm::ivec3, const ColumnLightCaptureStats &)>
          &observe = {});
  static bool WriteColumnLight(
      const std::string &worldFolder, glm::ivec3 column,
      const PersistedColumnLight &receipts, std::error_code *failure = nullptr,
      const IoCodecProbe *probe = nullptr, bool verify_staged = false,
      const std::function<void()> &before_replace = {});
  static std::shared_ptr<const PersistedColumnLight> ReadColumnLight(
      const std::string &worldFolder, glm::ivec3 column,
      const IoCodecProbe *probe = nullptr);

  static std::optional<int> ReadStorageFormatVersion(
      const std::string &worldFolder);
  static std::string DescribeUnsupportedStorageFormat(
      const std::string &worldFolder);
  static bool WriteStorageMarker(const std::string &worldFolder,
                                 ChunkWriteFormat writeFormat,
                                 std::error_code *failure = nullptr);
  static std::optional<ChunkWriteFormat> ReadStorageWriteFormat(
      const std::string &worldFolder);

  static std::error_code WriteColumnCommitRecord(
      const std::string &worldFolder, glm::ivec3 column, int committedTop);
  static bool BeginColumnCommit(const std::string &worldFolder,
                                glm::ivec3 column, int committedTop,
                                std::error_code *failure = nullptr);
  static bool CompleteColumnCommit(const std::string &worldFolder,
                                   glm::ivec3 column,
                                   std::error_code *failure = nullptr);
  static bool HasPendingColumnCommit(const std::string &worldFolder,
                                     glm::ivec3 column);

  static std::string QuarantineStamp();
  static bool MoveFileInto(const std::filesystem::path &source,
                           const std::filesystem::path &directory,
                           std::string &first_error, bool optional = false);
};

} // namespace cutum
