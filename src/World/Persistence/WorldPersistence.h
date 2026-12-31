#ifndef WORLDPERSISTENCE_H
#define WORLDPERSISTENCE_H

#include "Core/Memory/MemberCallbackStorage.h"
#include <nlohmann/json_fwd.hpp>

#include "Core/Memory/NameStorageSource.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Math/GridMath.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/IO/DiskAirCancellationProbe.h"
#include "World/IO/DiskReadFailureProbe.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/IO/ColumnSaveReceipt.h"
#include "World/Lighting/SectionLightRestoreQueue.h"
#include "World/Lighting/TerrainRelightQueue.h"
#include "World/Persistence/ColumnLightFlagStore.h"
#include "World/Persistence/WorldMetadataStore.h"
#include "World/Persistence/TerrainReadAdmissionSource.h"
#include "World/Persistence/TerrainSaveAdmissionSource.h"
#include "World/Persistence/TerrainIoInstallSource.h"
#include "World/Persistence/ColumnMetadataOwnerSource.h"
#include "World/Persistence/ColumnMetadataQueueBound.h"
#include "World/Persistence/ColumnMetadataIoQueueBound.h"
#include "World/Persistence/DeferredColumnAdmissionSource.h"
#include "World/Persistence/MarkerColumnAdmissionSource.h"
#include "World/Persistence/ColumnMetadataProducerBound.h"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UCore;
class UBlockRegistry;
class UBlockWorld;
class UWorld;
struct BlockDefinitionCatalog;
struct RequiredDataLease;

enum class ChunkIoDrainIntent { Ordinary, SessionSave };

struct AsyncChunkIoTickMetrics
{
  double tick_wall_ms{0.0};
  double unattributed_ms{0.0};
  double light_flags_result_drain_ms{0.0};
  double light_flags_result_queue_mutex_wait_ms{0.0};
  double light_flags_result_queue_mutex_held_ms{0.0};
  std::size_t light_flags_result_count{0};
  double queue_snapshot_ms{0.0};
  double discard_cancelled_ms{0.0};
  double result_selection_ms{0.0};
  double result_selection_mutex_wait_ms{0.0};
  double result_selection_mutex_held_ms{0.0};
  double result_processing_ms{0.0};
  // Nested in result_processing_ms; measures only block-buffer/chunk mutation.
  double world_apply_ms{0.0};
  double column_finalize_ms{0.0};
  double result_requeue_ms{0.0};
  double result_requeue_mutex_wait_ms{0.0};
  double result_requeue_mutex_held_ms{0.0};
  double load_result_push_mutex_wait_ms{0.0};
  double load_result_push_mutex_held_ms{0.0};
  double load_result_push_mutex_wait_max_ms{0.0};
  double load_result_push_mutex_held_max_ms{0.0};
  double save_drain_ms{0.0};
  double light_flags_save_ms{0.0};
  double light_flags_snapshot_ms{0.0};
  double light_flags_enqueue_ms{0.0};
  std::size_t light_flags_complete_columns_n{0};
  uint64_t light_flags_saved_revision{0};
  uint64_t light_flags_last_result_revision{0};
  int light_flags_last_result_success{-1};
  double light_flags_worker_queue_wait_ms{0.0};
  double light_flags_worker_service_ms{0.0};
  uint64_t load_result_push_n{0};
  std::size_t cancelled_discard_n{0};
  std::size_t ready_loads_before_n{0};
  std::size_t selected_loads_n{0};
  std::size_t processed_loads_n{0};
  std::size_t requeued_loads_n{0};
  std::size_t applied_slices_n{0};
  std::size_t saves_processed_n{0};
  std::size_t load_pending_jobs_n{0};
  std::size_t load_active_jobs_n{0};
  std::size_t load_workers_n{0};
  std::size_t background_pending_jobs_n{0};
  std::size_t background_active_jobs_n{0};
  std::size_t background_workers_n{0};
  std::size_t load_result_queue_depth_n{0};
  std::size_t save_result_queue_depth_n{0};
  bool apply_time_budget_hit{false};
};

class UWorldPersistence
{
public:
  TerrainReadAdmissionSource ReadTerrainReadAdmissionSource(const UWorld &world) const;
  bool IsTerrainReadAdmissionSourceBound(const UWorld &world,
                                         const TerrainReadAdmissionSource &source) const;
  TerrainSaveAdmissionSource ReadTerrainSaveAdmissionSource(const UWorld &world) const;
  bool IsTerrainSaveAdmissionSourceBound(const UWorld &world,
                                         const TerrainSaveAdmissionSource &source) const;
  TerrainIoInstallSource ReadTerrainIoInstallSource(const UWorld &world) const;
  bool IsTerrainIoInstallSourceCurrent(const UWorld &world,const TerrainIoInstallSource &source) const;
  bool IsTerrainIoRootBindingCurrent(const UWorld &world,const TerrainIoInstallSource &source,
      const AllocatorSourcePhase &phase,const AsyncIoRootBinding &binding) const;
  MemberCallbackStorageSnapshot InspectStoredLightObserver(bool known) const noexcept;
  std::optional<UAsyncChunkIO::DispatchStorage> InspectIoDispatch(const UBlockRegistry &registry) const
  {
    if (!AsyncChunkIo) return UAsyncChunkIO::DispatchStorage{};
    if (!ChunkStorage) return std::nullopt;
    return AsyncChunkIo->InspectDispatchStorage(*ChunkStorage, registry);
  }

  template<class Inspector> void InspectCatalogDomain(Inspector &out) const {
    out.Io(AsyncChunkIo.get());out.BlockCatalog(LightFlagStore.GetSignatureCatalog());
    for(const auto &entry:UnloadSaveReceipts)out.BlockCatalog(entry.second.catalog);
  }
  using TerrainColumnRelightQueueInfo = cutum::TerrainColumnRelightQueueInfo;
  using RelightQueueStorage = cutum::RelightQueueStorage;

  explicit UWorldPersistence(UWorld *world_context = nullptr);

  UTerrainRelightQueue &GetRelightQueue() noexcept { return RelightQueue; }
  const UTerrainRelightQueue &GetRelightQueue() const noexcept
  {
    return RelightQueue;
  }

  static bool HasPersistedTerrainOnDisk(const std::string &world_folder_path);

  void EnsureChunkIoInitialized();
  void SetChunkWriteFormat(ChunkWriteFormat format);
  ChunkWriteFormat GetChunkWriteFormat() const;

  UChunkStorageService &GetChunkStorage() { return *ChunkStorage; }
  const UChunkStorageService &GetChunkStorage() const { return *ChunkStorage; }

  const std::string &GetWorldFolderPath() const { return WorldFolderPath; }
  void SetWorldFolderPath(const std::string &path);

  void LoadUsers(UWorld &world, const std::string &file_name, const nlohmann::json *staged = nullptr);
  void SaveUsers(UWorld &world, const std::string &file_name);
  void LoadWorldData(UWorld &world, const std::string &file_name);
  void SaveWorldData(UWorld &world, const std::string &file_name);
  /// World load, once the final block catalog is known and before any chunk
  /// decode: resolves block_ids.json against the catalog and installs a
  /// disk<->runtime remap only when they differ.
  void ApplyBlockIdTable(UWorld &world);
  /// New worlds: runtime ids are the disk ids.
  void ResetBlockIdTable();
  /// Publish all disk IDs before any synchronous or asynchronous terrain write.
  void PrepareBlockIdTableForSave(UWorld &world, const std::string &folder);
  void RequestWorldMetadataSave() noexcept;
  std::error_code TickWorldMetadataSave(UWorld &world, std::chrono::steady_clock::time_point now);
  void SuspendWorldMetadataSave() noexcept;

  AsyncChunkIoTickMetrics TickAsyncChunkIo(UWorld &world,
                                           std::size_t max_slice_applies = 0,
                                           double max_apply_ms = 0.0,
                                           std::optional<std::size_t> terrain_limit = std::nullopt,
                                           const RequiredDataLease *entry_reserve = nullptr,
                                           ChunkIoDrainIntent intent = ChunkIoDrainIntent::Ordinary);
  void FlushAsyncChunkIo(UWorld &world);
  bool TickDrainAsyncChunkIo(UWorld &world, int max_iterations,
                             ChunkIoDrainIntent intent = ChunkIoDrainIntent::Ordinary);
  bool TickDrainAsyncChunkIoBounded(UWorld &world,
                                    std::size_t max_slice_applies,
                                    double max_apply_ms,
                                    ChunkIoDrainIntent intent = ChunkIoDrainIntent::Ordinary);
  void RecordPersistedColumnSave(
      glm::ivec3 ground_coord, const std::string &folder, int min_y, int max_y,
      const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
      TerrainColumnSaveStamp stamp, bool durable);
  bool HasCurrentPersistedColumnSave(
      const UWorld &world, glm::ivec3 ground_coord, const std::string &folder,
      int min_y, int max_y,
      const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
      bool require_durable,
      TerrainColumnSaveStamp *out_stamp = nullptr,
      bool *out_durable = nullptr) const;
  void ClearPersistedColumnSave(glm::ivec3 ground_coord);
  void ClearAllPersistedColumnSaves();
  bool IsAsyncChunkIoQuiescent(ChunkIoDrainIntent intent = ChunkIoDrainIntent::Ordinary) const;
  void TraceAsyncChunkIoShutdownState() const;
  void AbortAsyncChunkIo(UWorld &world);
  bool AbortAsyncChunkIoFor(UWorld &world, std::chrono::milliseconds timeout,
                           ChunkIoDrainIntent intent = ChunkIoDrainIntent::Ordinary);
  /// Only for permanent replacement. Pending unloads still own their data until ACK.
  [[nodiscard]] bool TryRetireTerrainWritesForWorldReplace(UWorld &world);
  void EnqueueTerrainColumnRelight(int world_x, int world_z,
                                   bool priority, int min_y,
                                   int max_y,
                                   const char *producer = nullptr,
                                   UWorld *world_context = nullptr);
  /// Queue a relight because an installed horizontal boundary light changed.
  /// This dependency is real work even when the target has no existing visual
  /// dark-face witness, so it bypasses only the settled/no-op admission guard.
  void EnqueueBoundaryDependencyRelight(UWorld &world, int world_x, int world_z,
                                        int min_y, int max_y);
  /// Admit bounded visible relight work with far-victim replacement/reserve
  /// when normal near-ring FIFO admission is backpressured.
  bool EnqueueVisibleRelight(
      int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
      int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
      uint8_t *outcome = nullptr, int *victim_horiz = nullptr,
      const char *producer = nullptr);
  /// Preserve an exact FirstMesh light band through surface-range selection.
  /// The key is the block-space XZ column origin used by the relight queues.
  void NoteVisibleFirstMeshRelight(glm::ivec2 world_block_key, int min_y,
                                   int max_y);
  void ClearVisibleFirstMeshRelightIfNotQueued(glm::ivec2 world_block_key);
  /// Compatibility entry point for renderer draw-gate callers.
  bool EnqueueVisibleDrawGateRelight(
      int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
      int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
      uint8_t *outcome = nullptr, int *victim_horiz = nullptr,
      const char *producer = nullptr);
  /// F3b: enqueue only when column surface still needs relight.
  bool TryEnqueueTerrainColumnRelight(UWorld &world, int world_x, int world_z,
                                      bool priority, int min_y,
                                      int max_y);
  void DeferFarRelightColumn(glm::ivec2 ground_xz, int min_y, int max_y,
                             bool priority, const char *reason = nullptr);
  void ClearDeferredFarRelightColumn(glm::ivec2 ground_xz,
                                     const char *reason = nullptr);
  int AdmitDeferredFarRelightColumns(UWorld &world, glm::ivec3 focus_ground,
                                     int pin_horiz);
  void CollectDeferredFarRelightKeys(size_t budget, std::vector<glm::ivec2> &keys);
  /// Streaming calls this after the column leaves interest and its data and workers retire.
  bool TryRetireDeferredFarRelightColumn(glm::ivec2 ground_xz);
  void CollectTerrainRelightMarkerKeys(size_t budget, std::vector<glm::ivec2> &keys);
  /// Remove bookkeeping for an out-of-interest column with no remaining work owner.
  void RetireTerrainRelightMarkers(glm::ivec2 ground_xz);
  /// Move an already-queued world-block-key column from far to priority FIFO.
  void PromoteTerrainColumnRelight(glm::ivec2 world_block_key);
  /// Move one queued near-focus column to the priority head, preserving the
  /// active relight pin immediately ahead of it when that pin is queued.
  bool PrioritizeTerrainColumnRelight(glm::ivec2 world_block_key,
                                      bool pin_in_flight = false);
  /// Promote all pending far-FIFO columns within focus radius (block keys).
  int PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground,
                                       int radius_chunks);
  void DrainTerrainColumnRelights(UWorld &world, int max_columns);
  int GetPendingTerrainColumnRelightCount() const;
  DeferredColumnAdmissionSource ReadDeferredColumnAdmissionSource(const UWorld &world) const noexcept;
  MarkerColumnAdmissionSource ReadMarkerColumnAdmissionSource(const UWorld &world) const noexcept;
  ColumnMetadataProducerBound ReadColumnMetadataProducerBound(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius) const noexcept;
  bool IsColumnMetadataProducerBoundCurrent(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius,
      const ColumnMetadataProducerBound &source) const noexcept;
  bool IsMarkerColumnAdmissionSourceCurrent(const UWorld &world,const MarkerColumnAdmissionSource &source) const noexcept;
  bool IsDeferredColumnAdmissionSourceCurrent(const UWorld &world,const DeferredColumnAdmissionSource &source) const noexcept;

  std::optional<RelightQueueStorage> ReadRelightQueueStorage(
      const UWorld &world, const ColumnMetadataQueueBound &queue,
      const DeferredColumnAdmissionSource &deferred,
      const MarkerColumnAdmissionSource &markers) const noexcept;
  TerrainRelightQueueSizes GetTerrainRelightQueueSizes() const;
  const ColumnHistoryWindow &GetDeferredHistoryWindow() const
  {
    return RelightQueue.GetDeferredHistoryWindow();
  }
  const ColumnHistoryWindow &GetMarkerHistoryWindow() const
  {
    return RelightQueue.GetMarkerHistoryWindow();
  }
  void ResetTerrainHistoryWindows()
  {
    RelightQueue.ResetTerrainHistoryWindows();
  }
  bool IsTerrainColumnRelightQueued(glm::ivec2 world_block_key) const;
  /// Drop queued/deferred visual relight debt for a column being evicted.
  /// Callers must invalidate its disk-light-complete flag when this abandons
  /// unfinished lighting so a later disk load recomputes it.
  int CancelTerrainColumnRelight(glm::ivec2 world_block_key);
  TerrainColumnRelightQueueInfo
  GetTerrainColumnRelightQueueInfo(glm::ivec2 world_block_key) const;
  /// Drop farthest far-FIFO columns until size <= soft_cap (priority
  /// untouched).
  int TrimFarRelightFifoFarthest(glm::ivec3 focus_ground, int soft_cap,
                                 int protect_horiz = -1);
  /// P1: miss / PromoteRelightHold column that far overflow must not pop.
  void SetRelightFifoPin(glm::ivec2 chunk_xz, bool valid);
  int TakeRelightFifoOverflowDropped();
  int TakeRelightFifoPinSaved();
  int TakeRelightFifoPriorityInsert();
  int TakeRelightFifoProtectBlock();
  void ClearPendingRelights(const char *reason = nullptr);
  static constexpr size_t kMaxPendingTerrainColumnLoads = 32;
  TerrainColumnRead RequestAsyncTerrainColumnLoad(UWorld &world, glm::ivec3 ground_coord,
                                                 uint64_t demand_id = 0);
  bool RequestAsyncTerrainColumnSave(UWorld &world, glm::ivec3 ground_coord);
  bool TrySaveTerrainColumnForUnload(UWorld &world, glm::ivec3 ground_coord);
  // Unload cancels workers before serializing the still-resident column.
  // Retain its data until that save/eviction has completed.
  void CancelAsyncTerrainColumnLoad(UWorld &world, glm::ivec3 ground_coord,
                                    bool retain_for_column_save = false);
  int CancelAsyncTerrainColumnLoadsOutsideRadius(UWorld &world,
                                                 glm::ivec3 center,
                                                 int radius_chunks);
  bool IsTerrainColumnDiskLoadPending(glm::ivec3 ground_coord) const;
  bool HasTerrainColumnIoOwner(glm::ivec3 ground_coord) const;
  size_t GetTerrainColumnIoOwnerCountUpperBound() const;
  struct IoAdmissionSnapshot
  {
    size_t loads, writes, light_flags;
    size_t load_limit, write_limit, light_flag_limit;
  };
  IoAdmissionSnapshot ReadIoAdmission() const;
  struct TerrainIoMemorySnapshot
  {
    AsyncIoStorage queues;
    IoDiskIndexStorage index;
    NameStorageEnvelope flag_columns;
    size_t pending_reads{}, pending_saves{}, save_receipts{}, resident_save_holds{};
    size_t restore_sections{}, restore_payload_bytes{};
  };
  TerrainIoMemorySnapshot InspectTerrainIoMemory(const UChunkManager &chunks,
      AsyncIoStorageIdentity *scratch, size_t scratch_count) const;
  /// Indexed owner checks only; no FIFO position scans.
  bool HasTerrainColumnMetadataOwner(glm::ivec3 ground_coord) const;
  ColumnMetadataOwnerSource ReadColumnMetadataOwnerSource(const UWorld &world,glm::ivec3 ground) const noexcept;
  ColumnMetadataQueueBound ReadColumnMetadataQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept;
  ColumnMetadataIoQueueBound ReadColumnMetadataIoQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept;
  bool IsColumnMetadataIoQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,
      const ColumnMetadataIoQueueBound &source) const noexcept;
  bool IsColumnMetadataQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,
      const ColumnMetadataQueueBound &source) const noexcept;
  bool IsColumnMetadataOwnerSourceCurrent(const UWorld &world,glm::ivec3 ground,
      const ColumnMetadataOwnerSource &source) const noexcept;

  int LoadTerrainColumn(glm::ivec3 coord, UBlockWorld &block_world,
                        UBlockRegistry &registry, int max_height,
                        int min_height);
  bool SaveTerrainColumn(glm::ivec3 ground_coord, UBlockWorld &block_world,
                         UBlockRegistry &registry, int max_height,
                         int min_height);
  /// Remove all disk slices for a ground column (used when incomplete in RAM
  /// must not leave a stale complete ocean/land file behind).
  void RemoveTerrainColumnFromDisk(glm::ivec3 ground_coord, int max_height,
                                   int min_height);
  /// Preserve an incompletely read saved column until its data can be read.
  void PreserveIncompleteTerrainColumn(UBlockWorld &block_world,
                                       glm::ivec3 ground_coord);
  void LoadInitialTerrainColumns(UWorld &world, glm::vec3 spawn_point,
                                 int render_distance_chunks);

  /// Minetest-style lighting_complete: disk lightmap trusted for this column.
  bool IsColumnLightComplete(glm::ivec2 ground_xz) const;
  void SetColumnLightComplete(glm::ivec2 ground_xz, bool complete,
                              const char *reason = nullptr);
  void ClearColumnLightComplete(glm::ivec2 ground_xz,
                                const char *reason = nullptr);
  void LoadColumnLightFlags();
  void SaveColumnLightFlagsIfDirty(double *snapshot_ms = nullptr,
                                   double *enqueue_ms = nullptr,
                                   std::size_t *complete_columns_n = nullptr,
                                   uint64_t *saved_revision = nullptr);

private:
  friend class UWorldStreaming;
  void PublishDeferredHistoryCeiling(uint64_t ceiling) noexcept;
  void PublishMarkerHistoryCeiling(uint64_t ceiling) noexcept;
  std::optional<bool> QueryColumnMetadataOwnerCell(ColumnMetadataOwnerCell cell,glm::ivec3 ground) const noexcept;
  std::optional<bool> QueryQueuedMetadataOwnerCell(ColumnMetadataOwnerCell cell,glm::ivec2 world_key) const noexcept;
  friend class UWorldCooperativeSession;
  uint64_t WriteSessionLightFlags(const std::string &folder);
  bool SessionLightFlagsCurrent(uint64_t revision) const noexcept;
  void AcknowledgeSessionLightFlags(uint64_t revision) noexcept;
  void ActivateRelocatedFolder(std::string folder) noexcept;

  auto MakeStoredUWorldPersistence0();

  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct TerrainReadAdmissionSourceProbe;
  friend struct TerrainSaveAdmissionSourceProbe;
  friend struct TerrainIoInstallSourceProbe;
  void NoteTerrainIoWorld(const UWorld &world) noexcept
  { TerrainIoSourcesWorldKnown=TerrainIoSourcesWorldKnown && WorldContext==&world; }
  bool TerrainIoSourcesWorldKnown{true};
  DiskAirCancellationProbe AirCancellationProbe;
  DiskReadFailureProbe ReadFailureProbe;
  std::optional<glm::ivec3> ReadFailureEditCell;
  std::optional<uint64_t> ReadFailureRecoverySaveDemand;
  bool ReadFailureRecoverySaveRequested{false};
  void ObserveReadFailureSaveProbe(UWorld &world, glm::ivec3 ground,
                                   uint64_t demand_id);
  struct TerrainReadOrder
  {
    int focus{0}, min_cy{0}, max_cy{-1}, below{-1}, above{0};
    std::optional<int> sea;
    bool focus_pending{false}, sea_pending{false};
    std::optional<int> TakeNext();
  };
  struct PendingAsyncColumnLoadState
  {
    uint64_t demand_id{0};
    int remaining_results{0};
    int highest_cy_on_disk{kNoChunkSliceOnDisk};
    TerrainReadOrder read_order;
    ChunkGenerationToken token;
    bool include_light_receipts{false};
    std::shared_ptr<std::atomic<bool>> cancellation;
    TerrainSliceLoadOwnership installed_terrain;
    std::unordered_set<glm::ivec3, IVec3Hash> consumed_slices;
    std::chrono::steady_clock::time_point requested_at{};
    double disk_discovery_ms{0.0};
    int timing_slice_count{0};
    double format_detect_ms{0.0};
    double worker_queue_ms{0.0};
    double worker_queue_max_ms{0.0};
    double file_open_ms{0.0};
    double file_read_ms{0.0};
    double file_read_max_ms{0.0};
    double disk_probe_ms{0.0};
    double disk_probe_max_ms{0.0};
    double result_wait_ms{0.0};
    double result_wait_max_ms{0.0};
    double deserialize_ms{0.0};
    double deserialize_max_ms{0.0};
    double apply_ms{0.0};
    double apply_max_ms{0.0};
    double deserialize_apply_ms{0.0};
    double deserialize_apply_max_ms{0.0};
    bool had_disk_read_failure{false};
    bool had_invalid_token{false};
    bool had_disk_light{false};
    bool has_persisted_light{false};
    // At most one existing restore-queue round before ordinary recovery.
    uint16_t restore_visits_remaining{0};
    // Trace boundaries only. Neither timestamp controls admission.
    std::chrono::steady_clock::time_point slices_completed_at{};
    std::chrono::steady_clock::time_point restore_round_completed_at{};
    int retry_generation{0};
  };

  static constexpr int kMaxAsyncColumnLoadRetries = 4;

  void BeginTerrainColumnRead(UWorld &world, glm::ivec3 ground,
                              PendingAsyncColumnLoadState &state, bool include_light);
  void SubmitTerrainColumnReads(UWorld &world, glm::ivec3 ground,
                                PendingAsyncColumnLoadState &state);
  void PumpTerrainColumnReads(UWorld &world);

  std::size_t RetireCancelledAirLoad(UWorld &world, glm::ivec3 ground_coord,
                                     PendingAsyncColumnLoadState &state);

  void FinalizeAsyncTerrainColumnLoad(UWorld &world, glm::ivec3 ground_coord,
                                      PendingAsyncColumnLoadState &state);
  std::size_t DrainPendingSectionLightRestores(UWorld &world);
  void ProcessColumnLightFlagSaveResults(
      double *queue_mutex_wait_ms = nullptr,
      double *queue_mutex_held_ms = nullptr,
      std::size_t *result_count = nullptr,
      AsyncChunkIoTickMetrics *tick_metrics = nullptr);
  bool FlushColumnLightFlagsForWorldSwitch();

  // Storage outlives AsyncChunkIo's worker pool: warmup jobs retain its
  // reference until the pool joins during destruction.
  std::unique_ptr<UChunkStorageService> ChunkStorage;
  UWorldMetadataStore MetadataStore;
  bool PrepareStreamingBlockTable(UWorld &world, glm::ivec3 column);
  std::unique_ptr<UAsyncChunkIO> AsyncChunkIo;
  bool DiskIndexWarmupPending{false};
  std::unordered_map<glm::ivec3, PendingAsyncColumnLoadState, IVec3Hash>
      PendingAsyncColumnLoadSlices;
  static constexpr size_t kMaxTerrainReadOwners = 256;
  std::unordered_map<glm::ivec3, std::chrono::steady_clock::time_point,
                     IVec3Hash>
      FailedColumnRetryAfter;
  void ExpireTerrainReadCooldowns(std::chrono::steady_clock::time_point now);
  bool PreferFieldInputLoadNext_{true};
  std::unordered_map<glm::ivec3, ColumnSaveCompletion, IVec3Hash> PendingAsyncColumnSaveSlices;
  struct UnloadSaveReceipt
  {
    TerrainColumnSaveStamp stamp;
    std::shared_ptr<const BlockDefinitionCatalog> catalog;
    std::string folder;
    int minY{0}, maxY{0};
    uint64_t batch{0};
    bool complete{false}, success{false};
    std::chrono::steady_clock::time_point retryAfter{};
  };
  std::unordered_map<glm::ivec3, UnloadSaveReceipt, IVec3Hash> UnloadSaveReceipts;
  struct PersistedColumnSaveRecord
  {
    TerrainColumnSaveStamp stamp;
    std::shared_ptr<const BlockDefinitionCatalog> catalog;
    std::string folder;
    int minY{0}, maxY{-1};
    bool durable{false};
  };
  std::unordered_map<glm::ivec3, PersistedColumnSaveRecord, IVec3Hash>
      PersistedColumnSaveReceipts;
  std::unordered_map<glm::ivec3, std::chrono::steady_clock::time_point,
                     IVec3Hash>
      IncompleteUnloadRetryAfter;
  UTerrainRelightQueue RelightQueue;
  /// Columns whose disk lightmap is trusted (lighting_complete).
  UColumnLightFlagStore LightFlagStore;
  SectionLightRestoreQueue PendingSectionLightRestores;
  UWorld *WorldContext{nullptr};
  const std::string &CurrentLightCacheSignature() const;
  bool EnsureLightCacheSignatureCurrent();
  std::string WorldFolderPath;
};

} // namespace cutum

#endif // WORLDPERSISTENCE_H
