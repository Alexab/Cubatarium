#pragma once

#include "Core/Memory/NameStorageSource.h"
#include "World/Math/GridMath.h"
#include "World/Persistence/ColumnMetadataOwnerSource.h"
#include "World/Persistence/ColumnMetadataQueueBound.h"
#include "World/Persistence/DeferredColumnAdmissionSource.h"
#include "World/Persistence/MarkerColumnAdmissionSource.h"
#include "World/Persistence/TerrainRelightMarkers.h"
#include "World/Persistence/TerrainRelightQueueSizes.h"
#include "World/Streaming/ColumnRetirementOrder.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <glm/glm.hpp>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cutum
{

class UCore;
class UWorld;
class UWorldPersistence;
template <typename Key> class RelightCapturePass;

struct TerrainColumnRelightQueueInfo
{
  bool keyed{false};
  bool priority{false};
  bool in_deque{false};
  bool deferred_visible{false};
  bool deferred_far{false};
  bool boundary_dependency{false};
  bool y_band_defined{false};
  int queue_index{-1};
  int queue_size{0};
  int min_world_y{0};
  int max_world_y{-1};
};

// Retained allocator requests only. Container shells belong to the world layout.
struct RelightQueueStorage
{
  size_t fifo{}, keys{}, visible{}, deferred{}, markers{}, retained_upper{};
  size_t deferred_node{}, marker_node{}, key_buckets{}, visible_buckets{};
};

// Owns terrain-column relight FIFO queues (priority + far), visible draw-gate
// reserve, deferred far-column retirement state, relight markers, and bounded
// capture draining. Extracted from UWorldPersistence to break the
// Persistence <-> Streaming coupling.
class UTerrainRelightQueue
{
public:
  static constexpr int kTerrainRelightFifoCapacity = 96;
  static constexpr int kVisibleDrawGateRelightTargetLimit = 8;

  explicit UTerrainRelightQueue(UWorld *world_context = nullptr,
                                UWorldPersistence *persistence_owner = nullptr)
      : WorldContext(world_context), PersistenceOwner(persistence_owner)
  {
  }

  void SetWorldContext(UWorld *world_context) noexcept
  {
    WorldContext = world_context;
  }

  void ResetFrameCounters() noexcept
  {
    StopVbStuckFrames = 0;
    LastStopVbNoTicket = -1;
    StopVbFocusPlateauFrames = 0;
    LastStopVbFocus = -1;
    TelemetryMismatchFrames = 0;
  }

  void EnqueueTerrainColumnRelight(int world_x, int world_z, bool priority,
                                   int min_y, int max_y,
                                   const char *producer = nullptr,
                                   UWorld *world_context = nullptr);

  void EnqueueBoundaryDependencyRelight(UWorld &world, int world_x, int world_z,
                                        int min_y, int max_y);

  bool EnqueueVisibleRelight(
      int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
      int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
      uint8_t *outcome = nullptr, int *victim_horiz = nullptr,
      const char *producer = nullptr);

  void NoteVisibleFirstMeshRelight(glm::ivec2 world_block_key, int min_y,
                                   int max_y);
  void ClearVisibleFirstMeshRelightIfNotQueued(glm::ivec2 world_block_key);

  bool EnqueueVisibleDrawGateRelight(
      int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
      int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
      uint8_t *outcome = nullptr, int *victim_horiz = nullptr,
      const char *producer = nullptr);

  bool TryEnqueueTerrainColumnRelight(UWorld &world, int world_x, int world_z,
                                      bool priority, int min_y, int max_y);

  void DeferFarRelightColumn(glm::ivec2 ground_xz, int min_y, int max_y,
                             bool priority, const char *reason = nullptr);
  void ClearDeferredFarRelightColumn(glm::ivec2 ground_xz,
                                     const char *reason = nullptr);
  int AdmitDeferredFarRelightColumns(UWorld &world, glm::ivec3 focus_ground,
                                     int pin_horiz);
  void CollectDeferredFarRelightKeys(size_t budget,
                                     std::vector<glm::ivec2> &keys);
  bool TryRetireDeferredFarRelightColumn(glm::ivec2 ground_xz);
  void CollectTerrainRelightMarkerKeys(size_t budget,
                                       std::vector<glm::ivec2> &keys);
  void RetireTerrainRelightMarkers(glm::ivec2 ground_xz);

  void PromoteTerrainColumnRelight(glm::ivec2 world_block_key);
  bool PrioritizeTerrainColumnRelight(glm::ivec2 world_block_key,
                                      bool pin_in_flight = false);
  int PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground,
                                       int radius_chunks);
  void DrainTerrainColumnRelights(UWorld &world, int max_columns);
  int GetPendingTerrainColumnRelightCount() const;

  std::optional<RelightQueueStorage> ReadRelightQueueStorage(
      const UWorldPersistence &persistence, const UWorld &world,
      const ColumnMetadataQueueBound &queue,
      const DeferredColumnAdmissionSource &deferred,
      const MarkerColumnAdmissionSource &markers) const noexcept;

  TerrainRelightQueueSizes GetTerrainRelightQueueSizes() const;
  const ColumnHistoryWindow &GetDeferredHistoryWindow() const
  {
    return DeferredFarRelightRetirement.GetHistoryWindow();
  }
  const ColumnHistoryWindow &GetMarkerHistoryWindow() const
  {
    return RelightMarkers.GetHistoryWindow();
  }
  void ResetTerrainHistoryWindows()
  {
    DeferredFarRelightRetirement.ResetHistoryWindow(
        DeferredFarRelightColumns.size());
    RelightMarkers.ResetHistoryWindow();
  }
  void PublishDeferredHistoryCeiling(uint64_t ceiling) noexcept
  {
    if (DeferredFarRelightColumns.size() <= ceiling)
    {
      DeferredColumnAdmissions.TightenAfterSweep(ceiling);
    }
  }
  void PublishMarkerHistoryCeiling(uint64_t ceiling) noexcept
  {
    RelightMarkers.CertifyHistoryCeiling(ceiling);
  }

  bool IsTerrainColumnRelightQueued(glm::ivec2 world_block_key) const;
  int CancelTerrainColumnRelight(glm::ivec2 world_block_key);
  TerrainColumnRelightQueueInfo
  GetTerrainColumnRelightQueueInfo(glm::ivec2 world_block_key) const;
  int TrimFarRelightFifoFarthest(glm::ivec3 focus_ground, int soft_cap,
                                 int protect_horiz = -1);

  void SetRelightFifoPin(glm::ivec2 chunk_xz, bool valid);
  int TakeRelightFifoOverflowDropped();
  int TakeRelightFifoPinSaved();
  int TakeRelightFifoPriorityInsert();
  int TakeRelightFifoProtectBlock();
  void ClearPendingRelights(const char *reason = nullptr);

  std::optional<bool> QueryQueuedMetadataOwnerCell(
      ColumnMetadataOwnerCell cell, glm::ivec2 world_key) const noexcept;
  bool HasQueuedTerrainRelightOwner(glm::ivec2 world_key) const;
  bool HasDeferredFarColumn(glm::ivec2 ground_xz) const noexcept
  {
    return DeferredFarRelightColumns.count(ground_xz) != 0;
  }

  static std::optional<glm::ivec2> RelightBlockOrigin(glm::ivec2 column);

private:
  friend class UWorldPersistence;
  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct TerrainReadAdmissionSourceProbe;

  struct DeferredFarRelightEntry
  {
    glm::ivec2 y_band;
    bool priority{false};
    std::chrono::steady_clock::time_point first_deferred_at{};
  };

  struct StoredDeferredFarRelight : DeferredFarRelightEntry
  {
    UColumnRetirementOrder::Link retirement;
  };

  struct DrainContext;
  struct ColumnDrainSelection;

  void ClearColumnLightComplete(glm::ivec2 ground_xz, const char *reason);

  void LogQueueRequestAudit(glm::ivec2 ground_xz, glm::ivec2 key,
                            bool priority, int min_y, int max_y,
                            bool visible_admission, const char *producer,
                            UWorld *world_context, const char *outcome) const;

  void CollectDeferredFarCandidates(glm::ivec3 focus_ground, int pin_horiz,
                                    std::vector<glm::ivec2> &candidates) const;

  void TraceDeniedRelightAdmission(glm::ivec2 ground_xz, int min_y, int max_y,
                                   UWorld *world_context, const char *producer,
                                   int fifo_n, int horiz, glm::ivec2 key,
                                   bool priority);

  void EnqueueTerrainColumnRelightImpl(int world_x, int world_z, bool priority,
                                       int min_y, int max_y,
                                       bool visible_admission,
                                       const char *producer = nullptr,
                                       UWorld *world_context = nullptr);

  void PreserveRelightFifoVictimAsDeferred(glm::ivec2 world_block_key,
                                           bool priority,
                                           const char *reason = nullptr);

  int EvictFarthestTerrainRelight(
      glm::ivec3 focus_ground, int farther_than,
      const std::vector<glm::ivec2> &protected_columns, const char *reason);

  bool PrioritizeNearestTerrainColumnRelight(UWorld &world,
                                             glm::ivec3 focus_ground,
                                             int radius_chunks, int scan_cap,
                                             bool async_capture);

  int EraseTerrainRelightMarkers(glm::ivec2 world_key);
  int RetireTerrainRelightColumnState(glm::ivec2 world_block_key,
                                      const char *reason);
  bool HasTerrainRelightCaptureInput(const UWorld &world, glm::ivec2 column,
                                     bool async_capture) const;

  void LogCaptureState(UWorld &world, const char *phase, int cap,
                       int drained) const;
  void HarvestFifoOverflow(UWorld &world);
  void PrepareDrainPriorityAndPins(UWorld &world, DrainContext &ctx);
  void PinNearEmptyAndMissColumns(UWorld &world, DrainContext &ctx);
  void EscalatePostStopVbStuck(UWorld &world, DrainContext &ctx);
  void PromoteDrawGateTargetsForDrain(UWorld &world, DrainContext &ctx);
  void ComputeDrainCaptureBudget(UWorld &world, int max_bg_columns,
                                 DrainContext &ctx);
  bool SelectAndAdjustBandForColumn(UWorld &world, int max_bg_columns,
                                    DrainContext &ctx, glm::ivec2 col,
                                    bool dequeued_priority,
                                    ColumnDrainSelection &sel,
                                    int &skipped_inflight);
  void ApplyTopDownBandSplitAndFinalizeDedup(UWorld &world,
                                             const DrainContext &ctx,
                                             ColumnDrainSelection &sel,
                                             int retained_band_min,
                                             int retained_band_max);
  bool SubmitAndRequeueColumn(UWorld &world, int max_bg_columns,
                              DrainContext &ctx,
                              const ColumnDrainSelection &sel,
                              RelightCapturePass<glm::ivec2> &capture_pass,
                              int &skipped_inflight);
  bool DrainOneColumn(UWorld &world, int max_bg_columns, DrainContext &ctx,
                      RelightCapturePass<glm::ivec2> &capture_pass,
                      int &skipped_inflight);
  bool EraseKeyFromDeques(glm::ivec2 key);
  bool TryMoveQueuedKeyToPriorityFront(glm::ivec2 key);
  void EnsureKeyAtPriorityFront(UWorld &world, glm::ivec2 key, int max_y,
                                const char *producer);

  std::deque<glm::ivec2> PendingTerrainColumnRelights;
  std::deque<glm::ivec2> PendingTerrainColumnRelightsPriority;
  std::unordered_set<glm::ivec2, IVec2Hash> PendingTerrainColumnRelightKeys;
  UTerrainRelightMarkers RelightMarkers;
  std::unordered_map<glm::ivec2, glm::ivec2, IVec2Hash>
      DeferredVisibleDrawGateRelightYBands;
  std::map<glm::ivec2, StoredDeferredFarRelight, RelightColumnLess>
      DeferredFarRelightColumns;
  UColumnRetirementOrder DeferredFarRelightRetirement;
  DeferredColumnAdmissionState DeferredColumnAdmissions;
  std::chrono::steady_clock::time_point LastDeferredFarAgeServiceAttemptAt{};
  glm::ivec2 LastDeferredFarAgeServiceWorldKey{};
  bool LastDeferredFarAgeServiceWorldKeyValid{false};
  UWorld *WorldContext{nullptr};
  UWorldPersistence *PersistenceOwner{nullptr};
  bool RelightFifoPinValid{false};
  int RelightFifoPinCx{0};
  int RelightFifoPinCz{0};
  bool RelightFifoTrimFocusValid{false};
  int RelightFifoTrimFocusCx{0};
  int RelightFifoTrimFocusCz{0};
  int RelightFifoOverflowDroppedN{0};
  int RelightFifoPinSavedN{0};
  int RelightFifoPriorityInsertN{0};
  int RelightFifoProtectBlockN{0};
  int RelightEnqueueMissHoriz_{-1};
  int RelightEnqueueWitnessHoldN_{0};

  // Formerly function-static counters in DrainTerrainColumnRelights.
  int StopVbStuckFrames{0};
  int LastStopVbNoTicket{-1};
  int StopVbFocusPlateauFrames{0};
  int LastStopVbFocus{-1};
  int TelemetryMismatchFrames{0};
  std::chrono::steady_clock::time_point LastAdmissionAudit{};
  std::chrono::steady_clock::time_point LastAgedServiceDetailAudit{};

  // Reusable scratch buffers for DrainTerrainColumnRelights (avoid per-frame
  // heap allocations).
  std::vector<glm::ivec2> ScratchPendingCols;
  std::vector<std::pair<int, glm::ivec2>> ScratchNearEmpty;
  std::vector<glm::ivec2> ScratchStuckCols;
  std::vector<glm::ivec2> ScratchDrawGateTargetKeys;
  std::vector<glm::ivec2> ScratchProtectedVisibleColumns;
};

} // namespace cutum
