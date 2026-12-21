#pragma once
#include <system_error>

#include "World/Chunks/ChunkManager.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/IO/WorldFileDurability.h"
#include "World/Lighting/PersistedSectionLightTypes.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

inline constexpr int kNoChunkSliceOnDisk = std::numeric_limits<int>::min();

class UBlockRegistry;
class UBlockWorld;
class UChunk;
class UAsyncChunkIO;
struct AsyncIoCredit;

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
                 std::error_code *failure = nullptr, bool verify_staged = false);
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
  static constexpr size_t kMaxCachedDiskIndexes = 4;
  static constexpr size_t kMaxDirtyDiskColumns = 256;
  // Limits stale backing only. A compatible column with more live slices
  // remains readable; deleting from it retires its folder cache instead.
  static constexpr size_t kMaxDirtyDiskSliceSlots = kMaxDirtyDiskColumns * 64;
  IoDiskIndexStorage InspectDiskIndexStorage(const std::string *worldFolder = nullptr) const;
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

  /// Refuse unknown slices before any metadata/terrain write; false also
  /// reports a filesystem write failure. Existing disk height is mandatory.
  bool SaveTerrainColumn(glm::ivec3 groundCoord, const UBlockWorld &world,
                         const std::string &worldFolder,
                         UBlockRegistry &registry, int maxWorldY,
                         int minWorldY = 0,
                         std::error_code *failure = nullptr, bool verify_staged = false,
                         const std::function<void()> &prepare_ids = {});
  static std::string ColumnLightFilePath(const std::string &worldFolder,
                                         glm::ivec3 column);
  std::shared_ptr<const PersistedColumnLight>
  CaptureColumnLight(glm::ivec3 column, const UBlockWorld &world,
                     UBlockRegistry &registry) const;
  bool WriteColumnLight(const std::string &worldFolder, glm::ivec3 column,
                        const PersistedColumnLight &receipts,
                        std::error_code *failure = nullptr,
                        const IoCodecProbe *probe = nullptr, bool verify_staged = false,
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
                                 UBlockRegistry &, const IoCodecProbe *probe = nullptr) const
  {
    return SerializeChunk(chunkCoord, chunk, probe);
  }
  UChunkBuffer DeserializeChunk(const std::vector<uint8_t> &bytes,
                                glm::ivec3 chunkCoord, ChunkDiskFormat format,
                                UBlockRegistry &registry,
                                const IoCodecProbe *probe = nullptr) const;
  int ApplyBufferToWorld(const UChunkBuffer &buffer, UBlockWorld &world) const;

  /// Terrain callers pass TerrainFileDurability(); metadata passes Flushed.
  bool WriteBytesAtomically(const std::string &filePath,
                            const std::vector<uint8_t> &bytes,
                            std::error_code *failure = nullptr,
                            WorldFileDurability durability =
                                WorldFileDurability::Ordered,
                            const std::function<void()> &before_replace = {}) const;
  bool ReadBytesFromFile(const std::string &filePath,
                         std::vector<uint8_t> &outBytes) const;
  static std::vector<uint8_t> ReadBinaryChunkBytes(std::istream &file);

  /// chunks.json `format_version` this build writes and the newest it reads.
  static constexpr int kStorageFormatVersion = 4;
  /// Missing or unversioned markers are legacy. A damaged marker throws
  /// instead of allowing an unknown format to be rewritten as this one.
  static std::optional<int> ReadStorageFormatVersion(const std::string &worldFolder);
  /// Player-facing refusal for a world saved by a newer build, or empty when
  /// this build can open the folder.
  static std::string DescribeUnsupportedStorageFormat(const std::string &worldFolder);
  bool WriteStorageMarker(const std::string &worldFolder,
                          std::error_code *failure = nullptr) const;

  // Column commit records. A column is ~20 independent slice files, so a
  // write that creates slice files above the committed top (or a column's
  // first save) first publishes `pending_columns/<x>_<z>.json` naming the
  // last committed top, and removes it once every slice is written. While a
  // record exists, a missing slice is never known AIR; at world open the
  // uncommitted slices are moved aside and the column returns to its last
  // committed state (or to "never saved", which worldgen regenerates).
  static std::string PendingColumnRecordPath(const std::string &worldFolder,
                                             glm::ivec3 column);
  static std::string QuarantineRoot(const std::string &worldFolder);
  /// Keeps an existing record: it still names the older committed top.
  bool BeginColumnCommit(const std::string &worldFolder, glm::ivec3 column,
                         int committedTop, std::error_code *failure = nullptr) const;
  /// Removes the record after every slice of the column write succeeded.
  bool CompleteColumnCommit(const std::string &worldFolder, glm::ivec3 column,
                            std::error_code *failure = nullptr) const;
  bool HasPendingColumnCommit(const std::string &worldFolder, glm::ivec3 column) const;
  struct ColumnCommitRecovery
  {
    size_t columns{0}, slices{0}, other_files{0};
    std::string quarantine_folder;
    std::string first_error;
  };
  /// World open, before any terrain read or disk index build for the folder.
  ColumnCommitRecovery RecoverUncommittedColumns(const std::string &worldFolder) const;
  /// Moves every file of a column (slices, light receipts, commit record)
  /// into `destination` (mirroring chunks/ and light/) and forgets it in the
  /// disk index, so the column reads as never saved.
  bool MoveTerrainColumnToQuarantine(const std::string &worldFolder, glm::ivec3 column,
                                     const std::string &destination,
                                     size_t *movedSlices = nullptr,
                                     std::string *outError = nullptr) const;
  void ApplyStorageMarkerFromDisk(const std::string &worldFolder);

  uint64_t GetKnownAirEvidenceRevision() const
  {
    return KnownAirEvidenceRevision.load(std::memory_order_acquire);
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
  // Only the actual producer can attribute a marker to its reserved credit.
  // Public/manual marks still veto unloading but cannot supply an IO bound.
  void MarkColumnSavePendingForIo(glm::ivec3 groundCoord,const UAsyncChunkIO &io,
                                 const std::shared_ptr<AsyncIoCredit> &credit);
  bool PendingSaveSourceBound(const UAsyncChunkIO *io) const noexcept;
  /// Caller has just completed all reads without failure. Each indexed frame
  /// must also have a complete resident base; allocations cannot clear a fault.
  bool ResolveTerrainColumnRead(UBlockWorld &world,
                                const std::string &worldFolder,
                                glm::ivec3 column, int maxWorldY,
                                int minWorldY);
  struct DiskTerrainColumnKey
  {
    int x{0};
    int z{0};

    bool operator==(const DiskTerrainColumnKey &other) const noexcept
    {
      return x == other.x && z == other.z;
    }
  };

  struct DiskTerrainColumnKeyHash
  {
    size_t operator()(const DiskTerrainColumnKey &key) const noexcept
    {
      const uint64_t packed = (static_cast<uint64_t>(
                                   static_cast<uint32_t>(key.x))
                               << 32) |
                              static_cast<uint32_t>(key.z);
      return std::hash<uint64_t>{}(packed);
    }
  };

  struct DiskTerrainColumnIndex
  {
    bool initialized{false};
    uint64_t last_access{0};
    std::unordered_map<DiskTerrainColumnKey, std::vector<int>,
                       DiskTerrainColumnKeyHash>
        slice_cys;
    std::unordered_set<DiskTerrainColumnKey, DiskTerrainColumnKeyHash>
        dirty_columns;
    size_t dirty_slice_slots{0};

    void RecordSlice(DiskTerrainColumnKey column, int cy);
    bool MarkDirty(DiskTerrainColumnKey column);
  };

  struct DiskColumnEvidence
  {
    int highest{kNoChunkSliceOnDisk};
    bool slice_present{false};
  };

  IUChunkSerializer &MutableSerializer(ChunkDiskFormat format);

  std::string HighestChunkSliceIndexKey(const std::string &worldFolder) const;
  DiskTerrainColumnIndex &FindOrPrepareDiskIndex(
      const std::string &worldFolder, const std::string &cacheKey,
      IoCodecStorage *directoryPeak = nullptr) const;
  void BuildHighestChunkSliceIndex(const std::string &worldFolder,
                                   DiskTerrainColumnIndex &index,
                                   IoCodecStorage *directory_peak = nullptr) const;
  std::vector<int> ScanDiskColumnSlices(const std::string &worldFolder,
                                      glm::ivec3 groundCoord) const;
  bool RefreshDiskColumnIndex(const std::string &worldFolder,
                              glm::ivec3 groundCoord,
                              DiskTerrainColumnIndex &index) const;
  DiskColumnEvidence LookupDiskColumn(const std::string &worldFolder,
                                     glm::ivec3 coord, bool checkSlice) const;

  inline static std::atomic<uint64_t> NextKnownAirEvidenceIdentity{1};
  uint64_t KnownAirEvidenceIdentity{NextKnownAirEvidenceIdentity.fetch_add(1)};
  mutable std::atomic<uint64_t> KnownAirEvidenceRevision{0};
  ChunkStorageSettings Settings;
  UJsonChunkSerializer JsonSerializer;
  UBinaryChunkSerializer BinarySerializer;
  std::unordered_set<glm::ivec3, IVec3Hash> PendingSaveColumns;
  std::weak_ptr<std::atomic<size_t>> PendingSaveWriteOwner;
  bool PendingSaveProvenanceKnown{true};
  mutable std::mutex HighestChunkSliceCacheMutex;
  mutable uint64_t DiskIndexAccessSequence{0};
  mutable std::unordered_map<std::string, DiskTerrainColumnIndex>
      HighestChunkSliceIndexByFolder;
};

} // namespace cutum
