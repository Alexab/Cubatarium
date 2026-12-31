#pragma once

#include "World/Chunks/ChunkManager.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkCodec.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/IO/DiskChunkIndex.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/IO/WorldFileDurability.h"
#include "World/Lighting/PersistedSectionLightTypes.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>

namespace cutum
{

class UBlockRegistry;
class UBlockWorld;
class UChunk;
class UAsyncChunkIO;
struct AsyncIoCredit;

class UChunkStorageService
{
public:
  explicit UChunkStorageService(ChunkStorageSettings settings = {});
  /// Optional main-thread capture diagnostics, independent of acceptance.
  std::function<void(glm::ivec3, const ColumnLightCaptureStats &)>
      ObserveLightCapture;

  void SetSettings(const ChunkStorageSettings &settings);
  const ChunkStorageSettings &GetSettings() const { return Settings; }
  void SetWriteFormat(ChunkWriteFormat format)
  {
    Settings.writeFormat = format;
  }

  static bool HasChunkFilesOnDisk(const std::string &worldFolder);
  static std::string ChunksDir(const std::string &worldFolder);

  std::string ChunkFilePath(const std::string &worldFolder, glm::ivec3 coord,
                            ChunkDiskFormat format) const;
  ChunkDiskFormat DetectFormatOnDisk(const std::string &worldFolder,
                                     glm::ivec3 coord) const;

  /// Main-thread recheck for a missing internal slice of a saved column.
  /// Ungenerated columns, pending saves and filesystem errors remain unknown.
  std::optional<LoadedAirSlice>
  ReadKnownAbsentTerrainSlice(const std::string &worldFolder,
                              glm::ivec3 coord) const;

  bool SaveChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                 const std::string &worldFolder, UBlockRegistry &registry,
                 std::error_code *failure = nullptr,
                 bool verify_staged = false);
  int LoadChunk(glm::ivec3 chunkCoord, UBlockWorld &world,
                const std::string &worldFolder, UBlockRegistry &registry);

  int GetHighestChunkSliceOnDisk(const std::string &worldFolder,
                                 glm::ivec3 groundCoord) const;
  /// Exact membership from the same complete directory index as the highest
  /// slice query. Absence alone does not certify terrain generation or AIR.
  bool IsChunkSliceAbsentOnDisk(const std::string &worldFolder,
                                glm::ivec3 chunkCoord) const;
  /// Update the initialized disk index after an asynchronous slice write.
  void RecordChunkSliceSaved(const std::string &worldFolder,
                             glm::ivec3 chunkCoord) const;
  /// Build the per-world directory index before terrain streaming starts.
  /// Call from a background I/O job; later lookups are constant-time.
  void PrepareHighestChunkSliceIndex(const std::string &worldFolder,
                                     const IoCodecProbe *probe = nullptr) const;
  static constexpr size_t kMaxCachedDiskIndexes =
      UDiskChunkIndex::kMaxCachedDiskIndexes;
  static constexpr size_t kMaxDirtyDiskColumns =
      UDiskChunkIndex::kMaxDirtyDiskColumns;
  // Limits stale backing only. A compatible column with more live slices
  // remains readable; deleting from it retires its folder cache instead.
  static constexpr size_t kMaxDirtyDiskSliceSlots =
      UDiskChunkIndex::kMaxDirtyDiskSliceSlots;
  IoDiskIndexStorage InspectDiskIndexStorage(
      const std::string *worldFolder = nullptr) const;
  bool RemoveChunkSliceFromDisk(const std::string &worldFolder,
                                glm::ivec3 chunkCoord,
                                std::string *outError = nullptr,
                                const IoCodecProbe *probe = nullptr) const;
  /// Delete all Y-slices for a ground column (stale/incomplete purge).
  bool RemoveTerrainColumnFromDisk(const std::string &worldFolder,
                                   glm::ivec3 groundCoord, int maxWorldY,
                                   std::string *outError = nullptr,
                                   int minWorldY = 0,
                                   const IoCodecProbe *probe = nullptr) const;

  /// Immutable main-thread snapshot of one terrain column ready for parallel
  /// serialization and atomic disk writes without touching UBlockWorld/UBlockRegistry.
  struct PreparedTerrainColumnSave
  {
    glm::ivec3 groundCoord{0};
    int minCy{0};
    int maxCy{-1};
    int highestOnDisk{kNoChunkSliceOnDisk};
    int highestToSave{kNoChunkSliceOnDisk};
    bool fieldOnly{false};
    std::shared_ptr<const PersistedColumnLight> light;
    std::vector<std::shared_ptr<const UChunk>> slices;
  };
  bool PrepareTerrainColumnSave(glm::ivec3 groundCoord, const UBlockWorld &world,
                                const std::string &worldFolder,
                                UBlockRegistry &registry, int maxWorldY,
                                int minWorldY,
                                PreparedTerrainColumnSave &out) const;
  bool WritePreparedTerrainColumn(const PreparedTerrainColumnSave &prepared,
                                  const std::string &worldFolder,
                                  std::error_code *failure = nullptr,
                                  bool verify_staged = false) const;

  /// Refuse unknown slices before any metadata/terrain write; false also
  /// reports a filesystem write failure. Existing disk height is mandatory.
  bool SaveTerrainColumn(glm::ivec3 groundCoord, const UBlockWorld &world,
                         const std::string &worldFolder,
                         UBlockRegistry &registry, int maxWorldY,
                         int minWorldY = 0, std::error_code *failure = nullptr,
                         bool verify_staged = false,
                         const std::function<void()> &prepare_ids = {});
  static std::string ColumnLightFilePath(const std::string &worldFolder,
                                         glm::ivec3 column);
  std::shared_ptr<const PersistedColumnLight>
  CaptureColumnLight(glm::ivec3 column, const UBlockWorld &world,
                     UBlockRegistry &registry) const;
  bool WriteColumnLight(const std::string &worldFolder, glm::ivec3 column,
                        const PersistedColumnLight &receipts,
                        std::error_code *failure = nullptr,
                        const IoCodecProbe *probe = nullptr,
                        bool verify_staged = false,
                        const std::function<void()> &before_replace = {}) const;
  std::shared_ptr<const PersistedColumnLight>
  ReadColumnLight(const std::string &worldFolder, glm::ivec3 column,
                  const IoCodecProbe *probe = nullptr) const;
  int LoadTerrainColumn(glm::ivec3 groundCoord, UBlockWorld &world,
                        const std::string &worldFolder,
                        UBlockRegistry &registry, int maxWorldY,
                        int minWorldY = 0);

  SerializedChunk SerializeChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                                 const IoCodecProbe *probe = nullptr) const;
  SerializedChunk SerializeChunk(glm::ivec3 chunkCoord, const UChunk &chunk,
                                 UBlockRegistry &,
                                 const IoCodecProbe *probe = nullptr) const
  {
    return SerializeChunk(chunkCoord, chunk, probe);
  }
  UChunkBuffer DeserializeChunk(const std::vector<uint8_t> &bytes,
                                glm::ivec3 chunkCoord, ChunkDiskFormat format,
                                UBlockRegistry &registry,
                                const IoCodecProbe *probe = nullptr) const;
  int ApplyBufferToWorld(const UChunkBuffer &buffer, UBlockWorld &world) const;

  /// Terrain callers pass TerrainFileDurability(); metadata passes Flushed.
  bool WriteBytesAtomically(
      const std::string &filePath, const std::vector<uint8_t> &bytes,
      std::error_code *failure = nullptr,
      WorldFileDurability durability = WorldFileDurability::Ordered,
      const std::function<void()> &before_replace = {}) const;
  bool ReadBytesFromFile(const std::string &filePath,
                         std::vector<uint8_t> &outBytes) const;
  static std::vector<uint8_t> ReadBinaryChunkBytes(std::istream &file);

  /// chunks.json `format_version` this build writes and the newest it reads.
  static constexpr int kStorageFormatVersion =
      UChunkCodec::kStorageFormatVersion;
  /// Missing or unversioned markers are legacy. A damaged marker throws
  /// instead of allowing an unknown format to be rewritten as this one.
  static std::optional<int> ReadStorageFormatVersion(
      const std::string &worldFolder);
  /// Player-facing refusal for a world saved by a newer build, or empty when
  /// this build can open the folder.
  static std::string DescribeUnsupportedStorageFormat(
      const std::string &worldFolder);
  bool WriteStorageMarker(const std::string &worldFolder,
                          std::error_code *failure = nullptr) const;

  static std::string PendingColumnRecordPath(const std::string &worldFolder,
                                             glm::ivec3 column);
  static std::string QuarantineRoot(const std::string &worldFolder);
  /// Keeps an existing record: it still names the older committed top.
  bool BeginColumnCommit(const std::string &worldFolder, glm::ivec3 column,
                         int committedTop,
                         std::error_code *failure = nullptr) const;
  /// Removes the record after every slice of the column write succeeded.
  bool CompleteColumnCommit(const std::string &worldFolder, glm::ivec3 column,
                            std::error_code *failure = nullptr) const;
  bool HasPendingColumnCommit(const std::string &worldFolder,
                              glm::ivec3 column) const;
  struct ColumnCommitRecovery
  {
    size_t columns{0}, slices{0}, other_files{0};
    std::string quarantine_folder;
    std::string first_error;
  };
  /// World open, before any terrain read or disk index build for the folder.
  ColumnCommitRecovery RecoverUncommittedColumns(
      const std::string &worldFolder) const;
  /// Moves every file of a column (slices, light receipts, commit record)
  /// into `destination` (mirroring chunks/ and light/) and forgets it in the
  /// disk index, so the column reads as never saved.
  bool MoveTerrainColumnToQuarantine(const std::string &worldFolder,
                                     glm::ivec3 column,
                                     const std::string &destination,
                                     size_t *movedSlices = nullptr,
                                     std::string *outError = nullptr) const;
  void ApplyStorageMarkerFromDisk(const std::string &worldFolder);

  uint64_t GetKnownAirEvidenceRevision() const
  {
    return DiskIndex.GetRevision();
  }
  uint64_t GetKnownAirEvidenceIdentity() const
  {
    return KnownAirEvidenceIdentity;
  }
  bool IsColumnSavePending(glm::ivec3 groundCoord) const;
  void MarkColumnSavePending(glm::ivec3 groundCoord);
  void ClearColumnSavePending(glm::ivec3 groundCoord);

  const IUChunkSerializer &GetSerializer(ChunkDiskFormat format) const;
  const IUChunkSerializer &GetWriteSerializer() const;

private:
  friend class UWorldPersistence;
  friend struct TerrainSaveAdmissionSourceProbe;
  void MarkColumnSavePendingForIo(
      glm::ivec3 groundCoord, const UAsyncChunkIO &io,
      const std::shared_ptr<AsyncIoCredit> &credit);
  bool PendingSaveSourceBound(const UAsyncChunkIO *io) const noexcept;
  bool ResolveTerrainColumnRead(UBlockWorld &world,
                                const std::string &worldFolder,
                                glm::ivec3 column, int maxWorldY,
                                int minWorldY);

  inline static std::atomic<uint64_t> NextKnownAirEvidenceIdentity{1};
  uint64_t KnownAirEvidenceIdentity{NextKnownAirEvidenceIdentity.fetch_add(1)};
  ChunkStorageSettings Settings;
  UJsonChunkSerializer JsonSerializer;
  UBinaryChunkSerializer BinarySerializer;
  std::unordered_set<glm::ivec3, IVec3Hash> PendingSaveColumns;
  std::weak_ptr<std::atomic<size_t>> PendingSaveWriteOwner;
  bool PendingSaveProvenanceKnown{true};
  UDiskChunkIndex DiskIndex;
};

} // namespace cutum
