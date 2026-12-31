#pragma once

#include "Core/Jobs/JobThreadPool.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/AllocationCountingResource.h"
#include "Core/Memory/NameStorageSource.h"
#include "Core/Memory/SharedCountingAllocator.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "Render/Mesh/CrossInstanceBatch.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Math/BlockTypes.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UBlockRegistry;
class UChunkRenderDemandStore;
class IUChunkMesher;
class UAsyncMeshBuilder;
class StlSourceStorage;
struct BlockDefinitionCatalog;
struct GreedyQuad;

enum class MeshEnqueueResult : uint8_t
{
  Accepted = 0,
  WorkSlotRejected,
  SnapshotBudgetRejected,
  WorkerPoolRejected,
  RetryCapacityRejected,
  AllocationRejected,
};

struct MeshBuildResult
{
  glm::ivec3 coord{0};
  std::vector<GreedyMeshBatch> batches;
  std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> crossCenters;
  uint64_t sourceRevision{0};
  uint64_t sourceWorldEpoch{0};
  uint64_t sourceCaptureGeneration{0};
  MeshLightInputs lightInputs{MeshLightInputs::Baked};
  uint64_t jobId{0};
  uint64_t submitEpoch{0};
  JobStageSpan stageTrace{};
  /// Shared with the exact job owner; explicit retirement/supersession revokes retry.
  std::shared_ptr<std::atomic<bool>> RetryAllowed;
  /// P5: worker deferred eligible opaque extract to main (GL) thread.
  bool GpuExtractPending{false};
  bool ProvisionalLightPreview{false};
  // An optional storage observation follows this result through light pairing.
  uint8_t SynchronousStorageSample{0};
  std::unique_ptr<ChunkMeshSnapshot> PendingSnapshot;
  std::unique_ptr<UPipelineCreditGuard> ResultCredit;
  std::array<ChunkInputStamp, kChunkMeshInputStampCount> InputStamps{};
  std::array<uint64_t, kChunkMeshNeighborStampCount>
      InputLightHaloSignatures{};
  bool InputStampsValid{false};
  bool CertifiedPaddedLight{false};
  /// Geometry may outlive its baked light inputs in Full mode. Only the
  /// publication owner sets this after matching a current certified field to
  /// the original immutable geometry; captured stamps are never rewritten.
  bool IndependentPhysicalField{false};
  std::shared_ptr<const BlockDefinitionCatalog> InputCatalog;
  SectionGeometryRenderInputs GeometryInputs;
  std::optional<SectionRenderLightSnapshot> RenderLight;
  /// W1: sticky overlay from capture — ApplyMeshResult must stamp CPU path too
  /// (CommitGpu already got it via pending.snapshot).
  BoundaryOverlayState BoundaryOverlay{};
};

void AddMeshCpuBacking(StlSourceStorage &storage, const std::vector<GreedyMeshBatch> &batches,
                      const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &cross_centers) noexcept;
void AddMeshResultBacking(StlSourceStorage &storage, const MeshBuildResult &result) noexcept;

namespace packed_host_phase
{
struct StockTransientView
{
  const UAsyncMeshBuilder &builder;
  const ChunkMeshSnapshot &snapshot;
  const MeshBuildResult &result;
  const std::vector<GreedyQuad> &quads;
  const std::unordered_map<BlockId, GreedyMeshBatch> &material_batches;
};

// Test-only owning-thread observation. The view is borrowed for the call
// after output reserve and before any material batch moves.
using StockTransientSink = void (*)(const StockTransientView &) noexcept;
inline std::atomic<StockTransientSink> ObserveStockTransient{nullptr};
}

class UAsyncMeshBuilder
{
public:
  // Bound the union of executable owners and undelivered coordinate retries.
  // Refused new coordinates remain with the caller's Dirty owner.
  static constexpr size_t kMaxOwnedCoordinates = 1024;
  struct RetryStorageSnapshot
  {
    size_t overflow_count{0}, discarded_count{0}, in_flight_count{0};
    UAllocationCountingResource::Snapshot jobs, discarded;
    size_t completed_count{0}, completed_slots{0};
  };
  RetryStorageSnapshot GetRetryStorageSnapshot() const;
  struct DispatchStorage
  {
    size_t workers{}, pending{}, active{}, tasks{}, taskBytes{}, snapshotReservation{}, queueBytes{};
  };
  std::optional<DispatchStorage> InspectDispatchStorage() const;
  UAllocationCountingResource::Snapshot InspectTaskStorage() const
  {
    return TaskMemory->GetSnapshot();
  }
  // Pinned Windows Release allocator requests for the named stock CPU
  // geometry containers during one running job before result admission.
  static NameStorageEnvelope StockCpuGeometryWorkingStorageUpper() noexcept;
  explicit UAsyncMeshBuilder(
      std::size_t thread_count = 0,
      std::shared_ptr<USharedCpuJobPool> shared_pool = nullptr);

  void
  SetRenderDemandStore(std::shared_ptr<const UChunkRenderDemandStore> store)
  {
    RenderDemandStore = std::move(store);
  }

  void SetMesher(IUChunkMesher *mesher) { Mesher = mesher; }
  IUChunkMesher *GetMesher() const { return Mesher; }

  /// A failed bounded GPU attempt can require canonical CPU geometry. This
  /// per-job choice bypasses both backend eligibility and backend extraction;
  /// the same worker/admission/result credits and pinned catalog still apply.
  [[nodiscard]] bool Enqueue(ChunkMeshSnapshot snapshot,
                             UBlockRegistry &registry, bool force_cpu = false);
  [[nodiscard]] MeshEnqueueResult EnqueueDetailed(ChunkMeshSnapshot snapshot,
                                                  UBlockRegistry &registry,
                                                  bool force_cpu = false);
  struct DrainPreparationStorage
  {
    NameStorageEnvelope ring_slots, ready_backing, inactive_backing, task_allocator;
    size_t take{}, stale{}, staged{}, terminal_event_bytes{};
    size_t slot_capacity{}, ready{}, inactive{};
    size_t retry_entries{}, retry_buckets_before{}, retry_buckets_after{};
    size_t job_table_bytes{}, retry_table_bytes{}, mesh_task_bytes{};
    uint64_t first_job{}, last_job{};
    bool prepared{};
  };
  std::vector<MeshBuildResult> DrainCompleted(int maxPerFrame,
                                             DrainPreparationStorage *storage = nullptr);
  template<class Inspector> void InspectCompletedCatalogRoots(Inspector &out) const
  {Completed.InspectValues([&](const auto &result){out.MeshResult(result);});}
  template<class Capacity, class Visitor>
  void InspectCompletedStorage(Capacity &&capacity, Visitor &&visit) const
  {
    Completed.InspectConstructedStorage(std::forward<Capacity>(capacity), std::forward<Visitor>(visit));
  }
  bool IsInFlight(glm::ivec3 coord) const;
  bool OwnsJobOrRetry(glm::ivec3 coord) const;
  int GetInFlightCount() const;
  int GetWorkerCount() const { return WorkerCount; }
  template<class Inspector> void InspectJobPools(Inspector &out) const
  {out.Pool("mesh",Pool,8);}
  int GetMaxPipelineDepth() const
  {
    return WorkerCount * kPipelineSlotsPerWorker;
  }
  bool HasPendingWork() const;
  /// Era53: enter ring checks async only near spawn (not global pool depth).
  bool HasInflightInHorizontalRadius(glm::ivec3 center_ground_chunk,
                                     int radius_chunks) const;
  /// Finds queued/in-flight work in a presentable band that has no drawable
  /// image to retain. The predicate must only inspect cache state; it must not
  /// call back into this builder while its in-flight map is locked.
  bool FindFirstUndrawableInflightInHorizontalBand(
      glm::ivec3 center_ground_chunk, int radius_chunks, int min_cy, int max_cy,
      const std::function<bool(glm::ivec3)> &has_drawable,
      glm::ivec3 &out_coord, bool &out_completed) const;
  void WaitIdle();
  bool WaitIdleFor(std::chrono::milliseconds timeout);
  void CancelPending();
  /// Preserve exact jobs inside the lease; cancel queued/completed work outside.
  void CancelPendingOutsideHorizontalRadius(glm::ivec3 focus, int keep_radius);
  /// Retire this coord: cancel its queued/completed job and ignore late running results.
  /// A later demand must enqueue its own job; the retired job cannot create retry debt.
  void ForgetInflight(glm::ivec3 coord);
  uint64_t GetDiscardedLateCount() const
  {
    return DiscardedLate.load(std::memory_order_relaxed);
  }
  uint64_t GetDiscardedLateEpochCount() const
  {
    return DiscardedLateEpoch.load(std::memory_order_relaxed);
  }
  uint64_t GetDiscardedLateJobMismatchCount() const
  {
    return DiscardedLateJobMismatch.load(std::memory_order_relaxed);
  }
  std::size_t GetCompletedSize() const { return Completed.Size(); }
  std::size_t GetCompletedCapacity() const { return Completed.Capacity(); }
  uint64_t GetCompletedDiscardedOverflow() const
  {
    return Completed.DiscardedOverflow();
  }
  void SetCompletedCapacity(std::size_t cap);
  struct RetryReceipt
  {
    glm::ivec3 coord;
    uint64_t job_id;
  };
  /// Keep each accepted retry until the consumer acknowledges its job ID.
  std::vector<RetryReceipt> SnapshotOverflowRetries() const;
  bool OwnsOverflowRetry(const RetryReceipt &retry) const;
  void AcknowledgeOverflowRetry(const RetryReceipt &retry);
  std::vector<RetryReceipt> SnapshotDiscardedRetries() const;
  bool OwnsDiscardedRetry(const RetryReceipt &retry) const;
  void AcknowledgeDiscardedRetry(const RetryReceipt &retry);
  /// Coords whose Completed mesh was dropped by overflow; remesh via Dirty.
  std::vector<glm::ivec3> TakeOverflowCoords();
  /// Coords discarded for stale epoch / jobId mismatch; remesh via Dirty.
  std::vector<glm::ivec3> TakeDiscardedCoords();

private:
  friend struct MeshBuilderAdmissionTestAccess;
  void NoteObsoleteJob(glm::ivec3 coord, const JobStageSpan &span,
                       JobTerminalReason reason,
                       const std::shared_ptr<std::atomic<bool>> &retry_allowed);
  void MarkOverflowRetryLocked(glm::ivec3 coord, uint64_t id) noexcept;
  std::shared_ptr<const UChunkRenderDemandStore> RenderDemandStore;

  static constexpr int kPipelineSlotsPerWorker = 6;

  int WorkerCount{1};
  IUChunkMesher *Mesher{nullptr};
  // Completed before Pool — pool joins first while completed queue stays valid (M08).
  UCompletedJobQueue<MeshBuildResult> Completed;
  mutable std::mutex InFlightMutex;
  struct TrackedJob
  {
    uint64_t id{0};
    std::shared_ptr<std::atomic<bool>> retry_allowed;
    bool overflow_retry{false};
  };
  UAllocationCountingResource JobMemory;
  std::pmr::unordered_map<glm::ivec3, TrackedJob, IVec3Hash> TrackedJobs{&JobMemory};
  std::size_t OverflowRetryCount{0};
  std::atomic<uint64_t> NextJobId{1};
  std::atomic<uint64_t> Epoch{1};
  std::atomic<uint64_t> DiscardedLate{0};
  std::atomic<uint64_t> DiscardedLateEpoch{0};
  std::atomic<uint64_t> DiscardedLateJobMismatch{0};
  mutable std::mutex DiscardedMutex;
  UAllocationCountingResource DiscardedMemory;
  std::pmr::unordered_map<glm::ivec3, uint64_t, IVec3Hash> DiscardedRetries{&DiscardedMemory};
  // The counted task contains the captured snapshot and its executable state.
  std::shared_ptr<UConcurrentAllocationCountingResource> TaskMemory{
      std::make_shared<UConcurrentAllocationCountingResource>()};
  // Destroy first: callbacks access all the members above until workers join.
  UJobThreadPool Pool;
};

} // namespace cutum
