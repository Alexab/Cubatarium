#ifndef CHUNKMESHCACHE_H
#define CHUNKMESHCACHE_H
#include "Core/Settings/RenderSettings.h"
#include "Core/Memory/NameStorageSource.h"
#include "Render/Camera/CullInputKey.h"
#include "Render/Lighting/SectionRenderLightBinding.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "World/Mesh/Contracts/BoundaryOverlay.h"
#include "Render/Mesh/ChunkDirtySet.h"
#include "Render/Mesh/DeferredRemeshRing.h"
#include "Render/Mesh/MeshReconcileSnapshot.h"
#include "Render/Mesh/ChunkMeshRevisionRegistry.h"
#include "Render/Mesh/CrossInstanceBatch.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GpuPackedMeshTypes.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Mesh/MeshCaptureStore.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace cutum
{
namespace west_wet_packet { struct Probe; }
class SectionNoSurfaceProof;

enum class PublishedLightHaloState : uint8_t
{
  Unavailable = 0,
  MatchesCurrent = 1,
  DiffersFromCurrent = 2,
};

enum class MeshRevisionBumpReason : uint8_t;
struct Frustum;
struct GreedyQuad;
struct MeshBuildResult;
class IUChunkCull;
class IUChunkMesher;

struct MeshRebuildTickStats
{
  int Completed{0};
  int Scheduled{0};
  int SyncRebuilt{0};
};

struct MeshSnapshotDeferStats
{
  int ScheduleTimeBudget{0};
  int RefreshCountBudget{0};
  int PipelineBytes{0};
  int MissingCaptureBand{0};
  int DependencyChanged{0};
  int PublicationRejected{0};
  int StoreCommitRejected{0};
  int MissingNeighborFaces{0};
  int AllocationRefused{0};
  bool GeometryLightCapacityRefused{false};
};

struct FaceInstance
{
  glm::mat4 model{1.0f};
  BlockId Id{BLOCK_AIR};
  int faceIndex{0};
  glm::vec2 quadSize{1.0f, 1.0f};
};
using BlockInstance = FaceInstance;
class UBlockRegistry;
class UBlockWorld;
class UChunkMeshCache
{
  friend struct west_wet_packet::Probe;
  friend class UGeometryEngine;
  friend struct MemberCallbackStorageInspector;
  friend struct CoordinatorPhysicalWriterProbe;
  friend struct BoundaryOwnerDomain;
  friend struct CatalogMeshSources;
  friend class UWorld;
  friend class UWorldMeshService;
  friend class UChunkEmergeCoordinator;
public:
  // Publication bookkeeping can change without changing the mesh-cache data
  // view. Publication owners use this main-thread handle explicitly.
  std::shared_ptr<UChunkRenderDemandStore> GetRenderDemandStoreHandle() const
  {
    return RenderDemandStore;
  }
  UChunkRenderDemandStore &GetRenderDemandStore() { return *RenderDemandStore; }
  const UChunkRenderDemandStore &GetRenderDemandStore() const
  {
    return *RenderDemandStore;
  }

  void MarkAllDirty();
  void MarkAllDirtyFromWorld(const UBlockWorld &world,
                             bool clear_existing_caches = false);
  void MarkDirty(glm::ivec3 chunkCoord);
  void MarkDirty(glm::ivec3 chunkCoord, MeshRevisionBumpReason reason);
  void MarkDirtyPriority(glm::ivec3 chunkCoord);
  void MarkDirtyPriority(glm::ivec3 chunkCoord, MeshRevisionBumpReason reason);
  /// Re-admit an unfinished target without changing its mesh revision.
  /// Use only when a live render-demand record already owns this exact target.
  void RequeueDirtyPriority(glm::ivec3 chunkCoord,
                            MeshRevisionBumpReason reason);
  bool PrioritizeVisibleLightRepairRemesh(glm::ivec3 chunkCoord);
  bool PrioritizeScreenRayRepair(glm::ivec3 chunkCoord);
  void QueueMeshDependencyInvalidations(
      const UBlockWorld &world,
      const std::vector<glm::ivec3> &changed_input_chunks,
      const char *cause = nullptr);
  void QueueMeshDependencyInvalidations(const UBlockWorld &world,
                                        const glm::ivec3 *changed_input_chunks,
                                        size_t count,
                                        const char *cause = nullptr);
  void QueueMeshDependencyInvalidationsForChunk(const UBlockWorld &world,
                                                glm::ivec3 changed_input_chunk,
                                                const char *cause = nullptr)
  {
    QueueMeshDependencyInvalidations(world, &changed_input_chunk, 1, cause);
  }
  PublishedLightHaloState
  GetPublishedLightHaloState(glm::ivec3 chunk_coord, const UBlockWorld &world,
                             bool *cache_entry_present = nullptr,
                             bool *signature_stamp_valid = nullptr) const;
  void QueueMeshDependencyInvalidation(glm::ivec3 dependent_chunk);
  void QueueMeshDependencyInvalidation(glm::ivec3 dependent_chunk,
                                       MeshRevisionBumpReason reason);
  void QueueStaleLightRemesh(glm::ivec3 chunk_coord,
                             const char *cause = nullptr);
  bool HasPendingStaleLightRemesh(glm::ivec3 chunk_coord) const
  {
    return PendingStaleLightRemeshes_.count(chunk_coord) != 0;
  }
  /// PERF-0.30: the coord was intentionally deferred by the stop-phase
  /// schedule diet (DeferRemeshCoord) and sits in the bounded deferred ring.
  /// Demand records for such chunks park instead of blocking stop
  /// convergence; RequeueDeferredRemesh re-enters them when the focus moves.
  bool IsRemeshDeferred(glm::ivec3 chunk_coord) const
  {
    return RemeshDeferredSet_.count(chunk_coord) != 0;
  }
  /// PERF-0.30 diagnostic: current deferred-ring population.
  int GetRemeshDeferredCount() const
  {
    return static_cast<int>(RemeshDeferredSet_.size());
  }
  /// PERF-0.30: the stop-phase schedule diet territory — chunks outside the
  /// focus radius are deferred regardless of the transient deferred-ring
  /// membership (the requeue/dief rotation moves coords in and out every
  /// tick, so ring membership alone flaps). Demand records for such chunks
  /// park instead of blocking stop convergence.
  bool IsOutsideScheduleFocus(glm::ivec3 chunk_coord) const
  {
    if (!MeshFocusValid)
    {
      return false;
    }
    const int dx = std::abs(chunk_coord.x - MeshFocusGroundChunk.x);
    const int dz = std::abs(chunk_coord.z - MeshFocusGroundChunk.z);
    return std::max(dx, dz) > MeshFocusRadiusChunks;
  }
  int GetStaleLightRemeshBacklogN() const
  {
    return static_cast<int>(PendingStaleLightRemeshes_.size());
  }
  void SetOnMeshDependencyAppliedFn(std::function<void(glm::ivec3)> fn)
  {
    OnMeshDependencyAppliedFn_ = std::move(fn);
  }
  int GetLastMeshDependencyQueuedN() const
  {
    return LastMeshDependencyQueuedN_;
  }
  int GetLastMeshDependencyAppliedN() const
  {
    return LastMeshDependencyAppliedN_;
  }
  int GetMeshDependencyInvalidationBacklogN() const
  {
    return static_cast<int>(PendingMeshDependencyInvalidations_.size());
  }
  bool HasPendingMeshDependencyInvalidation(glm::ivec3 coord) const
  {
    return PendingMeshDependencyInvalidations_.count(coord) != 0;
  }
  /// P3: next Dirty sort boosts this column within the supplied near/approach
  /// horizon, plus underfeet FirstMesh entries.
  void SetJustRelitFirstMeshColumn(glm::ivec2 column, bool valid)
  {
    JustRelitFirstMeshValid_ = valid;
    JustRelitFirstMeshColumn_ = column;
  }
  bool HasLiveGpuDraw(glm::ivec3 chunk_coord) const
  {
    return ChunkHasLiveGpuDraw(chunk_coord);
  }
  /// Non-zero when chunk has a live GPU draw slot; packs (quads<<32)|slotIndex.
  /// Never returns a synthetic sentinel (e.g. 1).
  uint64_t QueryLiveGpuResidencyToken(glm::ivec3 chunk_coord) const;
  /// Fluid column cache invalidation — call on fluid voxel changes only, not
  /// on every mesh remesh.
  void InvalidateFluidSurfaceForChunk(glm::ivec3 chunkCoord);
  /// Once per terrain column (gen/light), not on every cy MarkDirty.
  void InvalidateFluidSurfaceForColumn(glm::ivec3 ground_chunk_coord,
                                       bool include_neighbors = true);
  void RemoveChunk(glm::ivec3 chunkCoord);
  /// Removes all Y slices for a terrain column with one greedy-list
  /// invalidation.
  void RemoveColumn(glm::ivec3 ground_coord, int min_cy, int max_cy);
  void RebuildDirtyChunks(UBlockWorld &world, UBlockRegistry &registry,
                          int max_drain_per_frame = 8,
                          int max_schedule_per_frame = 8);
  MeshRebuildTickStats RebuildDirtyChunksWithStats(
      UBlockWorld &world, UBlockRegistry &registry, int max_drain_per_frame,
      int max_schedule_per_frame, bool force_sync = false,
      int max_sync_rebuild = -1, double max_sync_ms = 6.0,
      bool skip_gpu_consume = false);
  /// DrainCompleted + ProcessPendingGpuMeshes so admission can Finalize on
  /// post-Finish pending (F0 drain-first).
  int ConsumeGpuApplyBacklog(UBlockWorld &world, UBlockRegistry &registry,
                             int max_drain, int gpu_max, double gpu_budget_ms);
  void RebuildAll(UBlockWorld &world, UBlockRegistry &registry);
  void RebuildChunkImmediate(const UBlockWorld &world, UBlockRegistry &registry,
                             glm::ivec3 chunkCoord);
  /// Reset per-frame Immediate counters (call at start of TickMeshEmerge).
  void ResetImmediateMeshStats();
  double GetLastMeshImmediateMs() const { return LastMeshImmediateMs; }
  int GetLastMeshImmediateCount() const { return LastMeshImmediateCount; }
  bool HasPendingDirty() const;
  bool IsGeometryAwaitingLight(glm::ivec3 coord) const
  {
    return GeometryAwaitingLight_.count(coord) != 0;
  }
  /// Scheduling hint for an already-owned result; never a readiness proof.
  bool NotifyGeometryLightReady(glm::ivec3 coord);
  size_t GetGeometryAwaitingLightCount() const
  {
    return GeometryAwaitingLight_.size();
  }
  /// Scheduling hint for existing ready I/O; never proof of data or light.
  bool NeedsPhysicalFieldInputColumn(glm::ivec3 column) const;
  size_t GetGeometryAwaitingLightBytes() const
  {
    return GeometryAwaitingLightBytes_;
  }
  bool HasDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                      int radius_chunks) const;
  /// Dirty chunk count inside Chebyshev radius (lit-but-dirty debt metric).
  int CountDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                       int radius_chunks) const;
  int GetLastFocusDirtyReconcileDelta() const
  {
    return LastFocusDirtyReconcileDelta_;
  }
  /// Drop Dirty entries inside Chebyshev radius (spawn park while relight
  /// deferred).
  int ParkDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                      int radius_chunks);
  bool HasDirtyInColumnBand(glm::ivec2 ground_xz, int min_y, int max_y) const;
  bool HasPendingAsyncMeshWork() const;
  bool HasAsyncInflightInHorizontalRadius(glm::ivec3 center_ground_chunk,
                                          int radius_chunks) const;
  bool FindFirstUndrawableAsyncMeshInHorizontalBand(
      glm::ivec3 center_ground_chunk, int radius_chunks, int min_cy, int max_cy,
      glm::ivec3 &out_coord, bool &out_completed) const;
  bool HasUnsatisfiedDirtyInHorizontalRadiusBand(glm::ivec3 center_chunk,
                                                 int radius_chunks, int min_cy,
                                                 int max_cy) const;
  void WaitForAsyncMeshIdle();
  bool WaitForAsyncMeshIdleFor(std::chrono::milliseconds timeout);
  void CancelAsyncMeshWork();
  /// Cancel in-flight async mesh; coords stay in Dirty (except underfeet
  /// lease).
  void CancelAsyncInFlightKeepDirty();
  void CancelAsyncInFlightKeepDirty(glm::ivec3 focus_ground_chunk,
                                    int keep_horiz_lease);
  /// Drop Active/PendingGpu outside radius. Never touch horiz≤keep_horiz_lease
  /// (underfeet residency lease).
  void CancelInFlightOutsideHorizontalRadius(glm::ivec3 focus_ground_chunk,
                                             int radius_chunks,
                                             int keep_horiz_lease = 1);
  struct AsyncDrainStats
  {
    int consumed{};
    int completed{};
    bool deferred{};
    bool critical{};
    double critical_ms{};
    bool exceeded{};
  };
  AsyncDrainStats DrainAsyncMeshResults(UBlockWorld &world, UBlockRegistry &registry,
                             int max_per_frame, bool idle_progress = false);
  double GetLastFlatRebuildMs() const { return LastFlatRebuildMs; }
  double GetLastMeshSyncMs() const { return LastMeshSyncMs; }
  double GetLastMeshSnapshotMs() const { return LastMeshSnapshotMs; }
  double GetMeshSnapshotBudgetMs() const { return MeshSnapshotBudgetMs; }
  double GetCaptureSnapshotCostEmaMs() const
  {
    return CaptureSnapshotCostEmaMs_;
  }
  int GetLastMeshSnapshotRefreshCreditsInitialN() const
  {
    return LastMeshSnapshotRefreshCreditsInitialN_;
  }
  int GetCaptureRefreshBudgetLeft() const { return CaptureRefreshBudgetLeft; }
  int GetFirstMeshCaptureReserveLeft() const
  {
    return FirstMeshCaptureReserveLeft;
  }
  int GetLightRepairCaptureReserveLeft() const
  {
    return LightRepairCaptureReserveLeft;
  }
  int GetLastMeshSnapshotFirstMeshRefreshDefersN() const
  {
    return LastMeshSnapshotFirstMeshRefreshDefersN_;
  }
  int GetLastMeshSnapshotRemeshRefreshDefersN() const
  {
    return LastMeshSnapshotRemeshRefreshDefersN_;
  }
  double GetLastMeshDirtyTickMs() const { return LastMeshDirtyTickMs; }
  /// Cruise wall A1: substages inside RebuildDirtyChunksWithStats (ms / ops).
  double GetLastMeshDirtyPrePruneMs() const { return LastMeshDirtyPrePruneMs; }
  double GetLastMeshDirtyPruneMs() const { return LastMeshDirtyPruneMs; }
  int GetLastMeshDirtyPruneN() const { return LastMeshDirtyPruneN; }
  double GetLastMeshDirtySortMs() const { return LastMeshDirtySortMs; }
  double GetLastMeshDirtyDrainMs() const { return LastMeshDirtyDrainMs; }
  int GetLastMeshDirtyDrainN() const { return LastMeshDirtyDrainN; }
  double GetLastMeshDirtyScheduleMs() const { return LastMeshDirtyScheduleMs; }
  int GetLastMeshDirtyScheduleOkN() const { return LastMeshDirtyScheduleOkN; }
  int GetLastMeshDirtyScheduleOkFmN() const
  {
    return LastMeshDirtyScheduleOkFmN;
  }
  int GetLastMeshDirtyScheduleOkRemeshN() const
  {
    return LastMeshDirtyScheduleOkRemeshN;
  }
  int GetLastMeshDirtyScheduleSkipN() const
  {
    return LastMeshDirtyScheduleSkipN;
  }
  int GetLastMeshDirtyScheduleSkipPipelineN() const
  {
    return LastMeshDirtyScheduleSkipPipelineN;
  }
  int GetLastMeshDirtyScheduleSkipSnapshotN() const
  {
    return LastMeshDirtyScheduleSkipSnapshotN;
  }
  const MeshSnapshotDeferStats &GetLastMeshSnapshotDeferStats() const
  {
    return LastMeshSnapshotDeferStats;
  }
  int GetLastMeshDirtyScheduleSkipSoftDeferN() const
  {
    return LastMeshDirtyScheduleSkipSoftDeferN;
  }
  int GetLastMeshDirtyScheduleSkipLockedN() const
  {
    return LastMeshDirtyScheduleSkipLockedN;
  }
  int GetLastMeshDirtyScheduleSkipOrphanN() const
  {
    return LastMeshDirtyScheduleSkipOrphanN;
  }
  int GetLastMeshDirtyScheduleSkipRemeshStarveN() const
  {
    return LastMeshDirtyScheduleSkipRemeshStarveN;
  }
  int GetLastMeshDirtyScheduleSkipOtherN() const
  {
    return LastMeshDirtyScheduleSkipOtherN;
  }
  int GetLastMeshDirtyScheduleSkipOutsideFocusFmN() const
  {
    return LastMeshDirtyScheduleSkipOutsideFocusFmN;
  }
  int GetLastFmConsumerStarvedActive() const
  {
    return FmConsumerStarvedActive_;
  }
  uint64_t GetFreeChunkLiveN() const { return FreeChunkLiveN; }
  double GetLastMeshDirtyGpuMs() const { return LastMeshDirtyGpuMs; }
  int GetLastMeshDirtyGpuN() const { return LastMeshDirtyGpuN; }
  double GetLastMeshDirtySyncMs() const { return LastMeshDirtySyncMs; }
  int GetLastMeshDirtySyncN() const { return LastMeshDirtySyncN; }
  double GetLastMeshGpuKickMs() const { return LastMeshGpuKickMs; }
  double GetLastMeshGpuFinishMs() const { return LastMeshGpuFinishMs; }
  double GetLastMeshAsyncDrainMs() const { return LastMeshAsyncDrainMs; }
  int GetLastMeshCaptureStoreHitN() const { return LastMeshCaptureStoreHitN; }
  int GetLastMeshCaptureStoreMissN() const { return LastMeshCaptureStoreMissN; }
  int GetLastMeshPendingCaptureN() const { return LastMeshPendingCaptureN_; }
  int GetLastMeshScheduleRetryAfterCaptureN() const
  {
    return LastMeshScheduleRetryAfterCaptureN_;
  }
  void ResetFrameCaptureRetryTelemetry()
  {
    LastMeshScheduleRetryAfterCaptureN_ = 0;
  }
  int GetLastMeshWorkerInflightN() const { return LastMeshWorkerInflightN_; }
  int GetLastMeshPendingCaptureReadyN() const
  {
    return LastMeshPendingCaptureReadyN_;
  }
  int GetLastMeshPendingCaptureStaleN() const
  {
    return LastMeshPendingCaptureStaleN_;
  }
  int GetLastMeshPendingCaptureMaxAge() const
  {
    return LastMeshPendingCaptureMaxAge_;
  }
  int GetPendingCaptureCount() const;
  /// Exact slice ownership in the asynchronous capture stage, including a
  /// completed capture waiting for the mesh scheduler to consume it.
  bool HasPendingCaptureWork(glm::ivec3 chunk_coord) const;
  int GetLastMeshDegradedCaptureN() const { return LastMeshDegradedCaptureN_; }
  int GetLastDirtyTouchN() const { return LastDirtyTouchN; }
  int GetLastDirtyRevisitSameN() const { return LastDirtyRevisitSameN; }
  int GetLastDirtyFmN() const { return LastDirtyFmN; }
  int GetLiveDirtyFirstMeshCount() const
  {
    return static_cast<int>(Dirty.GetFirstMeshCount());
  }
  int GetLastDirtyRemeshN() const { return LastDirtyRemeshN; }
  /// CPU mesh-build workers only; excludes GPU extraction tickets.
  int GetAsyncBuilderInFlightCount() const;
  std::size_t GetAsyncBuilderWorkerCount() const
  {
    return AsyncBuilder ? static_cast<std::size_t>(AsyncBuilder->GetWorkerCount()) : 0;
  }
  /// GPU extraction coordinates, which overlap PendingGpuApplies by design.
  size_t GetGpuExtractInFlightCount() const
  {
    return GpuExtractInFlight.size();
  }
  int GetAsyncInFlightCount() const;
  size_t GetMeshCompletedSize() const;
  size_t GetMeshCompletedCapacity() const;
  UAsyncMeshBuilder::RetryStorageSnapshot InspectAsyncMeshStorage() const
  {
    return AsyncBuilder ? AsyncBuilder->GetRetryStorageSnapshot() : UAsyncMeshBuilder::RetryStorageSnapshot{};
  }
  uint64_t GetMeshCompletedDiscardedOverflow() const;
  void SetMeshCompletedCapacity(size_t cap);
  uint64_t GetMeshDiscardedLateCount() const;
  uint64_t GetMeshDiscardedLateEpochCount() const;
  uint64_t GetMeshDiscardedLateJobMismatchCount() const;
  uint64_t GetMeshApplyStaleCount() const { return MeshApplyStaleCount; }
  uint64_t GetMeshApplyStaleVisualCount() const
  {
    return MeshApplyStaleVisualCount;
  }
  uint64_t GetMeshApplyStaleGeomCount() const
  {
    return MeshApplyStaleGeomCount;
  }
  uint64_t GetMeshApplyStaleLightCount() const
  {
    return MeshApplyStaleLightCount;
  }
  uint64_t GetMeshApplyStaleCatalogCount() const
  {
    return MeshApplyStaleCatalogCount;
  }
  uint64_t GetMeshApplyStaleStampInvalidCount() const
  {
    return MeshApplyStaleStampInvalidCount;
  }
  uint64_t GetMeshApplyStaleLightAcceptedCount() const
  {
    return MeshApplyStaleLightAcceptedCount;
  }
  uint64_t GetMeshApplyStaleGeomAcceptedCount() const
  {
    return MeshApplyStaleGeomAcceptedCount;
  }
  uint64_t GetMeshApplyStaleAcceptedRefreshCount() const
  {
    return MeshApplyStaleAcceptedRefreshCount;
  }
  /// SoT 100303: accepted-stale empty-spoof holds skipped (first-fill publish).
  uint64_t GetI3tHoldEmptySpoofCount() const { return I3tHoldEmptySpoofN; }
  uint64_t GetMeshApplyStaleRevCount() const { return MeshApplyStaleRevCount; }
  /// Older apply discarded while Active tracks a newer revision (not remesh).
  uint64_t GetMeshApplySupersededCount() const
  {
    return MeshApplySupersededCount;
  }
  /// DropNoActive: no Active revision tracking when apply arrived.
  uint64_t GetMeshApplyDropNoActiveCount() const
  {
    return MeshApplyDropNoActiveCount;
  }
  /// Era15 TD-049: times write-before-free avoided a GPU-only drawable hole.
  uint64_t GetMeshReplaceHoleAvoidedCount() const
  {
    return MeshReplaceHoleAvoided;
  }
  /// A34: publication validator reject / first-accept counters.
  uint64_t GetPubRejectLightInvalidCount() const
  {
    return PubRejectLightInvalidN;
  }
  uint64_t GetPubRejectSourceMismatchCount() const
  {
    return PubRejectSourceMismatchN;
  }
  uint64_t GetPubRejectOtherCount() const { return PubRejectOtherN; }
  uint64_t GetPubAcceptFirstPublishCount() const
  {
    return PubAcceptFirstPublishN;
  }
  uint64_t GetPriorLitHoldCount() const { return PriorLitHoldN; }
  int GetPriorLitHoldAgeMax() const { return PriorLitHoldAgeMax; }
  /// Era46: RAA commit → MarkDirty vs PreferKick telemetry.
  uint64_t GetRaaCommitMarkDirtyCount() const { return RaaCommitMarkDirtyN; }
  uint64_t GetMarkDirtyToRaaCount() const { return MarkDirtyToRaaN; }
  /// Era47 P0: Dirty schedule skipped while async InFlight.
  uint64_t GetDirtyScheduleSkipInflightCount() const
  {
    return DirtyScheduleSkipInflightN;
  }
  uint64_t GetSoftDeferEmptyPublishAvoidedCount() const
  {
    return SoftDeferEmptyPublishAvoided;
  }
  size_t GetPendingGpuAppliesCount() const
  {
    return PendingGpuApplies.size() + HasGpuDeliveryOwner();
  }
  size_t GetPendingGpuQueuedCount() const;
  size_t GetPendingGpuKickedCount() const;
  int GetLastGpuKickN() const { return LastGpuKickN; }
  int GetLastGpuKickDebtForcedN() const { return LastGpuKickDebtForcedN; }
  uint64_t GetGpuSlotEvictionCount() const { return GpuSlotEvictionCount_; }
  uint64_t GetGpuSlotNoVictimCount() const { return GpuSlotNoVictimCount_; }
  uint64_t GetGpuZeroQuadSlotReleaseCount() const
  {
    return GpuZeroQuadSlotReleaseCount_;
  }
  const std::string &GetLastGpuKickDeferReason() const
  {
    return LastGpuKickDeferReason_;
  }
  int GetLastGpuFinishN() const { return LastGpuFinishN; }
  /// Sysreset v3: zero kick/finish telem once per emerge frame before Consume.
  void ResetGpuConsumeTelemForFrame()
  {
    LastMeshGpuKickMs = 0.0;
    LastMeshGpuFinishMs = 0.0;
    LastMeshAsyncDrainMs = 0.0;
    LastGpuKickN = 0;
    LastGpuKickDebtForcedN = 0;
    LastGpuKickDeferReason_.clear();
    LastGpuFinishN = 0;
    LastGpuFinishNotReadyN = 0;
  }
  int GetLastGpuFinishNotReadyN() const { return LastGpuFinishNotReadyN; }
  int CountPendingGpuAppliesInHorizontalRadius(glm::ivec3 center_ground_chunk,
                                               int radius_chunks) const;
  int DrainPendingGpuMeshes(UBlockWorld &world, UBlockRegistry &registry,
                            int max_count, double budget_ms);
  size_t GetGreedyCacheSize() const { return GreedyCache.size(); }
  struct PublicationStorage
  {
    NameStorageEnvelope published_cpu, awaiting_cpu, returned_cpu,
                        synchronous_delivery_cpu, packed_delivery_cpu,
                        light_outside_world;
    NameStorageEnvelope completed_result_backing, completed_result_inactive_backing, completed_result_slots;
    NameStorageEnvelope mesh_task_allocator, gpu_pending_host;
    UAllocationCountingResource::Snapshot mesh_tasks;
    UMeshCaptureStore::StorageSnapshot capture_cache;
    size_t completed_results{}, completed_slot_capacity{}, completed_result_credits{};
    size_t completed_inactive_slots{};
    size_t completed_gpu_snapshots{}, gpu_pending_snapshots{};
    size_t gpu_pending_queue_requested_bytes{};
    size_t published{}, awaiting{}, prior_with_awaiting{}, packed_prior_with_awaiting{};
    size_t returned{};
    size_t pending_publication_notices{}, embedded_notice_bytes{};
    bool synchronous_delivery{};
    size_t packed_delivery_slot_bytes{};
    size_t awaiting_packed_slots{}, awaiting_packed_slot_bytes{};
    size_t light_references{}, distinct_lights{}, world_shared_lights{};
  };
  // The caller owns a stable census of the world volumes from this phase.
  PublicationStorage InspectPublicationStorage(
      const std::unordered_set<const SectionLightVolume *> &world_volumes) const;
  std::optional<UAsyncMeshBuilder::DispatchStorage> InspectMeshDispatch() const {
    if (!AsyncBuilder) return UAsyncMeshBuilder::DispatchStorage{};
    return AsyncBuilder->InspectDispatchStorage();
  }
  std::optional<UMeshCaptureWorker::DispatchStorage> InspectCaptureDispatch() const {
    if (!CaptureWorker) return UMeshCaptureWorker::DispatchStorage{};
    return CaptureWorker->InspectDispatchStorage();
  }
  template<class Inspector> void InspectJobPools(Inspector &out) const {
    if(AsyncBuilder)AsyncBuilder->InspectJobPools(out);
    if(CaptureWorker)CaptureWorker->InspectJobPools(out);
  }
  using SharedCpuPoolProviderFn = std::shared_ptr<USharedCpuJobPool> (*)(void *);
  void SetSharedCpuJobPoolProvider(SharedCpuPoolProviderFn provider,
                                   void *ctx) noexcept
  {
    SharedPoolProvider = provider;
    SharedPoolProviderCtx = ctx;
  }
  template<class Inspector> void InspectCompletedCatalogRoots(Inspector &out) const {
    if(AsyncBuilder)AsyncBuilder->InspectCompletedCatalogRoots(out);
  }
  // Quiescent publication-thread diagnostic; worker callable/completion
  // queues and caller-owned copies are separate supplied roots.
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const
  {
    for(const auto &entry:GreedyCache){
      const auto &mesh=entry.second;out.Geometry(mesh.RenderGeometryInputs);
      if(mesh.RenderLight)out.LightSnapshot(*mesh.RenderLight);
      out.Binding(mesh.RenderLightBinding);out.Binding(mesh.GpuRenderLightBinding);
      out.NoSurface(mesh.PublishedNoSurface);
      for(const auto &batch:mesh.batches)out.DrawBatch(batch);
    }
    for(const auto &ref:GpuPackedOpaqueRefs)out.DrawBatch(ref);
    for(const auto &ref:GpuPackedTransparentRefs)out.DrawBatch(ref);
    for(const auto &batch:CrossBatches)out.CrossBatch(batch);
    for(const auto &entry:GeometryAwaitingLight_)out.MeshResult(entry.second.result);
    for(const auto &result:ReturnedMeshResults_)out.MeshResult(result);
    if (ActiveMeshDelivery_)
      for (const auto &result : ActiveMeshDelivery_->batch)
        out.MeshResult(result);
    if (SynchronousMeshDelivery_)
      out.MeshResult(*SynchronousMeshDelivery_);
    for(const auto &pending:PendingGpuApplies){
      out.BlockCatalog(pending.inputCatalog);out.MeshSnapshot(pending.snapshot);
    }
    if (HasGpuDeliveryOwner())
    {
      out.BlockCatalog(GpuDelivery_->pending.inputCatalog);
      out.MeshSnapshot(GpuDelivery_->pending.snapshot);
    }
    CaptureStore.InspectCatalogRoots(out);
  }
  /// Budgeted round-robin sweep: any published mesh whose recorded geometry
  /// input stamps no longer match the resident chunks (and that has no pending
  /// rebuild) is re-dirtied. Guarantees eventual consistency even if an
  /// invalidation event was dropped (stale meshes = see-through holes).
  void ReconcilePublishedMeshInputs(const UBlockWorld &world, int max_checks);
  uint64_t GetReconcileRedirtyCount() const { return ReconcileRedirtyN; }
  bool RequestPublishedLightRefresh(const UBlockWorld &world,
                                    const UBlockRegistry &registry,
                                    glm::ivec3 coord);
  size_t GetPublishedLightRefreshPendingCount() const
  {
    return PublishedLightRefreshPending_.size();
  }
  uint64_t GetPublishedLightRefreshCount() const
  {
    return PublishedLightRefreshCount_;
  }
  bool IsPublishedLightRefreshPending(glm::ivec3 coord) const
  {
    return PublishedLightRefreshPending_.count(coord) != 0;
  }
  /// World used by the redundant-repair guard (set once by UWorld).
  void SetRepairGuardWorld(const UBlockWorld *world)
  {
    RepairGuardWorld = world;
  }
  /// True when the satisfying published mesh was baked from exactly the current
  /// geometry inputs and light (content/incarnation of center + 6 face
  /// neighbors, light revision, neighbor light halos): rebuilding it would
  /// reproduce the same vertices. An intentional zero-quad result counts when
  /// no newer geometry, coverage, or executor obligation remains outstanding.
  bool IsPublishedMeshCurrentForInputs(glm::ivec3 chunk_coord,
                                       const UBlockWorld &world) const;
  uint64_t GetRedundantRepairSkipCount() const { return RedundantRepairSkipN; }
  /// Content revision of the center chunk the published mesh was built from
  /// (0 when unknown). Diagnostics: edit-visibility tracing.
  uint64_t GetPublishedCenterContentRev(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    return (it != GreedyCache.end() && it->second.PublishedGeomStampsValid)
               ? it->second.PublishedGeomStamps[0].content
               : 0;
  }
  /// Content revision of what is actually drawn: the live GPU slot when the
  /// chunk is GPU-resident, otherwise the published CPU mesh.
  uint64_t GetDrawnCenterContentRev(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    if (it == GreedyCache.end())
    {
      return 0;
    }
    if (it->second.GpuResident)
    {
      return it->second.GpuBoundContentRev;
    }
    return it->second.PublishedGeomStampsValid
               ? it->second.PublishedGeomStamps[0].content
               : 0;
  }
  std::optional<SectionGeometryRenderInputs>
  GetPublishedGeometryRenderInputs(glm::ivec3 coord) const
  {
    const auto it = GreedyCache.find(coord);
    if (it == GreedyCache.end() || !it->second.RenderGeometryInputs.valid)
      return std::nullopt;
    return it->second.RenderGeometryInputs;
  }
  std::optional<SectionRenderLightSnapshot>
  GetPublishedRenderLightSnapshot(glm::ivec3 coord) const
  {
    const auto it = GreedyCache.find(coord);
    return it == GreedyCache.end() ? std::nullopt : it->second.RenderLight;
  }
  uint32_t GetPublishCount(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    return it != GreedyCache.end() ? it->second.PublishCount : 0;
  }
  /// Diagnostics only: published CPU batches of a chunk (nullptr if none).
  const std::vector<GreedyMeshBatch> *
  DebugGetChunkBatches(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    return it != GreedyCache.end() ? &it->second.batches : nullptr;
  }
  bool HasGreedyMesh(glm::ivec3 chunk_coord) const;
  size_t GetGreedyVertexCount(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyVertexCountByChunk.find(chunk_coord);
    return it != GreedyVertexCountByChunk.end() ? it->second : 0;
  }
  /// True only when the cache entry has GPU quads or non-empty CPU batches.
  /// Empty placeholders must NOT clear missing-mesh / SoftDefer holes
  /// (manual 215919: place-block remesh instantly fills "invisible" chunk).
  bool HasDrawableGreedyMesh(glm::ivec3 chunk_coord) const;
  /// Published cube/packed/Cross representations, including retained
  /// predecessors. A no-surface proof does not retire these resources.
  bool HasPublishedSectionDraw(glm::ivec3 chunk_coord) const;
  /// True for an explicitly provisional drawable preview; never light-ready.
  bool HasProvisionalLightPreview(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    return it != GreedyCache.end() && it->second.ProvisionalLightPreview;
  }
  int CountProvisionalLightPreviewsNear(
      glm::ivec3 focus_chunk, int radius_chunks, int min_cy, int max_cy,
      const std::function<bool(glm::ivec3)> &is_dynamic_preview = {},
      std::size_t *out_scanned_entries = nullptr) const;
  /// R06 R2: last-applied BoundaryOverlay still active (sticky closing faces).
  bool HasActiveBoundaryOverlay(glm::ivec3 chunk_coord) const;
  /// True if overlay missing-face bit for shell face 0..5 is set.
  bool HasActiveBoundaryOverlayFace(glm::ivec3 chunk_coord, int face) const;
  /// Drawable OR intentional GPU 0-quad commit (occluded). SoftDefer empty
  /// (HasGreedy, !GpuResident) stays false — rim hole SoT (manual 101824).
  bool HasMeshSatisfyingColumnReady(glm::ivec3 chunk_coord) const;
  bool QueryGreedyGpuResident(glm::ivec3 chunk_coord) const;
  int QueryGreedyGpuQuadCount(glm::ivec3 chunk_coord) const;
  /// SoftDeferHeld side-set size (outside-focus !Drawable FirstMesh).
  size_t GetSoftDeferHeldCount() const { return SoftDeferHeld.size(); }
  /// R4.5.2: max SoftDeferHeldAge across Held.
  int GetSoftDeferHeldAgeMax() const
  {
    int max_age = 0;
    for (const auto &kv : SoftDeferHeldAge)
    {
      max_age = std::max(max_age, kv.second);
    }
    return max_age;
  }
  /// Phase 5.7R2: SoftDeferHeld age for DiscardedLate escape (O(1)).
  int GetSoftDeferHeldAge(glm::ivec3 chunk_coord) const
  {
    const auto it = SoftDeferHeldAge.find(chunk_coord);
    return it != SoftDeferHeldAge.end() ? it->second : 0;
  }
  /// Era24 / Era50: SoftDeferHeld membership for Hide⇒Ticket ownership.
  bool IsSoftDeferHeld(glm::ivec3 chunk_coord) const
  {
    return SoftDeferHeld.count(chunk_coord) > 0;
  }
  /// Use the same lighting policy for repair admission and mesh publication.
  bool ShouldDeferMeshRepairUntilLit(glm::ivec3 chunk_coord) const
  {
    return ShouldDeferBakedMeshUntilLit(chunk_coord);
  }
  /// Raw legacy column-light callback, retained for diagnostics.
  bool IsDeferMeshUntilLit(glm::ivec3 chunk_coord) const
  {
    return DeferMeshUntilLit && DeferMeshUntilLit(chunk_coord);
  }
  /// Era50: enter void-edge terminal placeholder (Hide⇒Ticket).
  bool HoldSoftDeferFirstMesh(glm::ivec3 chunk_coord);
  /// Era51: latch SoftDefer so MarkDirty under enter gate cannot wipe it.
  void HoldEnterTerminal(glm::ivec3 chunk_coord);
  bool IsEnterTerminalHeld(glm::ivec3 chunk_coord) const
  {
    return EnterTerminalHeld.count(chunk_coord) > 0;
  }
  void ClearEnterTerminalHeld();
  size_t GetEnterTerminalHeldCount() const { return EnterTerminalHeld.size(); }
  /// Era52: gate Done columns — void telem skips terminal void-edge faces.
  void SyncEnterGateDoneColumns(const std::vector<glm::ivec2> &done_cols);
  void ClearEnterGateDoneColumns();
  size_t GetEnterGateDoneColumnCount() const
  {
    return EnterGateDoneColumns.size();
  }
  void SetEnterVoidTelemLitReadyFn(std::function<bool(glm::ivec2)> fn)
  {
    EnterVoidTelemLitReadyFn = std::move(fn);
  }
  void ClearEnterVoidTelemLitReadyFn() { EnterVoidTelemLitReadyFn = {}; }
  /// Era52: drop orphan Dirty under enter gate (no chunk / no mesh pipeline).
  int PruneEnterPhantomDirty(const UBlockWorld &world);
  uint64_t GetEnterPhantomDirtyPrunedTotal() const
  {
    return EnterPhantomDirtyPrunedTotal;
  }
  /// Era22 I-S2: any SoftDeferHeld slice in column (xz).
  bool HasSoftDeferHeldInColumn(glm::ivec2 ground_xz) const;
  /// Era51b: drop Dirty + RemeshAfterApply for enter SoftDefer terminal (ring
  /// clear).
  void ClearDirtyAndRemeshAfterApply(glm::ivec3 chunk_coord);
  /// Prefetch immutable Capture into store (MarkRelit / commit). Main only.
  void PrefetchMeshCapture(const UBlockWorld &world, glm::ivec3 chunk_coord,
                           const UBlockRegistry *registry = nullptr);
  /// End-of-emerge pump: wait briefly for worker bands, then commit to store.
  void PumpCaptureWorkerCommits(const UBlockWorld *world = nullptr,
                                const UBlockRegistry *registry = nullptr);
  void InvalidateMeshCapture(glm::ivec3 chunk_coord);
  UMeshCaptureStore &GetCaptureStore() { return CaptureStore; }
  const UMeshCaptureStore &GetCaptureStore() const { return CaptureStore; }
  bool IsGpuExtractInFlight(glm::ivec3 chunk_coord) const;
  bool IsPendingGpuApply(glm::ivec3 chunk_coord) const;
  /// True only while PendingGpuApply for coord is still Phase::Queued (not
  /// Dispatched/Kicked). Used by sticky Immediate escape — never drop kicked.
  bool IsPendingGpuQueued(glm::ivec3 chunk_coord) const;
  /// True while coord is Kicked or Dispatched in the GPU ring.
  bool IsPendingGpuKickedOrDispatched(glm::ivec3 chunk_coord) const;
  /// Move Queued/Kicked/Dispatched ticket for coord to front (Era15 TD-051:
  /// Finish drains nearest tops; was Queued-only no-op under Kick stall).
  bool PreferKickPendingGpuQueued(glm::ivec3 chunk_coord);
  /// Drop Queued-only pending for coord so Immediate can rebuild. Returns true
  /// if a Queued entry was erased. Leaves Dispatched/Kicked untouched.
  bool DropQueuedPendingGpuApply(glm::ivec3 chunk_coord);
  /// True if any non-bottom greedy vertex has sky+block light == 0.
  /// −Y bottoms are ignored (normally unlit).
  bool ChunkHasFullyDarkFace(glm::ivec3 chunk_coord) const;
  /// True if any non-bottom greedy vertex has sky or block light > 0.
  bool ChunkHasLitDrawableFace(glm::ivec3 chunk_coord) const;
  /// A21 P4: observational dark-face census (not sole remesh / LightValidity).
  /// Zero sky+block is legal; remesh from rev mismatch or explicit invalid.
  /// −Y bottoms are ignored (normally unlit).
  static bool
  BatchesHaveFullyDarkFace(const std::vector<GreedyMeshBatch> &batches);
  static bool
  BatchesHaveLitDrawableFace(const std::vector<GreedyMeshBatch> &batches);
  /// Mesh vertex light=0 but current world light at the face air neighbor
  /// is non-zero — stale bake (empty lightmap / missed MarkRelit remesh).
  struct StaleDarkWitness
  {
    glm::ivec3 sampled_block{0};
    glm::ivec3 source_chunk{0};
    uint64_t source_incarnation{0};
    uint64_t source_light_revision{0};
    uint8_t packed_light{0};
    uint8_t face_index{0};
    bool gpu_probe{false};
  };
  bool ChunkHasStaleDarkFaces(glm::ivec3 chunk_coord, const UBlockWorld &world,
                              StaleDarkWitness *witness = nullptr) const;
  bool ChunkHasStaleDarkFacesUncached(glm::ivec3 chunk_coord,
                                      const UBlockWorld &world,
                                      StaleDarkWitness *witness) const;
  mutable std::unordered_map<glm::ivec3, std::pair<uint64_t, bool>, IVec3Hash>
      StaleDarkMemo_;
  /// FZ2.7-B1: light revision baked into mesh at last commit (O(1) stale).
  /// Inline like GetMeshPublishRevs — GreedyGpuPublication links without
  /// ChunkMeshCache.cpp (publication_audit /
  /// greedy_vertex_pool_production_test).
  uint64_t GetMeshedLightRevision(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    if (it == GreedyCache.end())
    {
      return 0;
    }
    return it->second.MeshedLightRevision;
  }
  /// Sysreset v2: Accept-gate revs for GPU publish writer (inline — lightweight
  /// link units compile GreedyGpuPublication without ChunkMeshCache.cpp).
  MeshPublishRevs GetMeshPublishRevs(glm::ivec3 chunk_coord) const
  {
    const auto it = GreedyCache.find(chunk_coord);
    if (it == GreedyCache.end())
    {
      return {};
    }
    return it->second.PublishRevs;
  }

  /// FZ2.7-B1b: single-pass mesh state for MarkRelit snapshot (one GreedyCache
  /// lookup).
  struct LitApplyMeshProbe
  {
    bool has_greedy{false};
    bool has_drawable{false};
    bool is_dirty{false};
    bool raa_pending{false};
    bool gpu_pending{false};
    bool inflight{false};
    bool soft_defer{false};
    bool fully_dark{false};
    bool gpu_resident{false};
    bool gpu_has_dark_face{false};
    uint64_t meshed_light_rev{0};
  };
  void FillLitApplyMeshProbe(glm::ivec3 chunk_coord,
                             LitApplyMeshProbe &out) const;

  struct DarkFaceHit
  {
    glm::ivec3 block{0};
    glm::ivec3 chunk{0};
    BlockId blockId{BLOCK_AIR};
    int faceIndex{0};
    float dist{0.0f};
  };
  /// Nearest non-bottom mesh vertex with sky+block light == 0 (diag).
  /// When `world` is set, also splits count into stale-dark (light-field lit)
  /// vs void-edge (both mesh and field dark) for ARCH_D3 edge gates.
  bool FindNearestDarkFaceNear(const glm::vec3 &camera_pos, float max_dist,
                               int chunk_radius, DarkFaceHit &out,
                               int *out_count_near = nullptr,
                               const UBlockWorld *world = nullptr,
                               int *out_stale_dark = nullptr,
                               int *out_void_edge = nullptr) const;

  /// Chunks whose greedy geometry changed since last GPU pool consume.
  void ConsumeGeometryDirtyChunks(
      std::unordered_set<glm::ivec3, IVec3Hash> &out) const;
  /// Call once per draw before opaque+transparent RefreshPassRefs so both
  /// passes see the same dirty set (opaque consume must not blind transparent).
  void BeginGpuPassDirtyFrame() const;
  bool GpuPassDirtyHitsChunk(glm::ivec3 chunk_coord) const;
  bool HasMissingGreedyMeshInHorizontalRadius(
      const UBlockWorld &world, glm::ivec3 center_ground_chunk,
      int radius_chunks, glm::ivec3 *missing_coord_out = nullptr,
      bool *memo_hit_out = nullptr) const;
  bool FindNearestMissingGreedyMesh(const UBlockWorld &world,
                                    glm::ivec3 center_ground_chunk,
                                    int radius_chunks,
                                    glm::ivec3 &out_coord) const;
  /// Start a query frame and requeue deferred remesh when focus moves.
  void BeginHoleQueryFrame(glm::ivec3 focus_ground_chunk);
  void SetPendingLightFocusPressure(int n) { PendingLightFocusPressure_ = n; }
  void SetVisibleBlackNoTicketPressure(int n)
  {
    VisibleBlackNoTicketPressure_ = n;
  }
  void SetVisibleBlackFocusPressure(int n)
  {
    if (LastVisibleBlackFocusPressure_ >= 0)
    {
      VbFocusBlinkDelta_ = std::abs(n - LastVisibleBlackFocusPressure_);
    }
    else
    {
      VbFocusBlinkDelta_ = 0;
    }
    if (n == LastVisibleBlackFocusPressure_)
    {
      ++VbFocusStableFrames_;
    }
    else
    {
      VbFocusStableFrames_ = 0;
    }
    LastVisibleBlackFocusPressure_ = n;
    VisibleBlackFocusPressure_ = n;
  }
  int GetVbFocusStableFrames() const { return VbFocusStableFrames_; }
  int GetVbFocusBlinkDelta() const { return VbFocusBlinkDelta_; }
  void SetEnterFovLitPressure(bool v) { EnterFovLitPressure_ = v; }
  void SetColumnLoadedNoMeshPressure(int n) { ColumnLoadedNoMeshPressure_ = n; }
  void SetFmDirtyEnqueueReserve(int n) { FmDirtyEnqueueReserveN_ = n; }
  int GetFmDirtyToGpuFinishMatchN() const { return FmDirtyToGpuFinishMatchN_; }
  int ConsumeFmDirtyToGpuFinishMatchN()
  {
    const int n = FmDirtyToGpuFinishMatchN_;
    FmDirtyToGpuFinishMatchN_ = 0;
    return n;
  }
  int GetFmDirtyGpuWatchCount() const
  {
    return static_cast<int>(FmDirtyGpuWatchAge_.size());
  }
  int GetFmDirtyGpuWatchMaxAge() const;
  int GetFmDirtyGpuWatchTimeoutDelta() const
  {
    return FmDirtyGpuWatchTimeoutDelta_;
  }
  void ResetFmDirtyGpuWatchTimeoutDelta() { FmDirtyGpuWatchTimeoutDelta_ = 0; }
  int GetLastGpuFinishWatchRimN() const { return LastGpuFinishWatchRimN_; }
  void SetWitnessSwapGrace(glm::ivec2 prior_xz, int frames);
  void TickWitnessSwapGrace();
  bool HasWitnessSwapGraceAt(glm::ivec2 coord_xz) const;
  int GetLastFirstMeshScheduleEffectiveCap() const
  {
    return LastFirstMeshScheduleEffectiveCap_;
  }
  int GetLastScheduleLaneFmN() const { return LastScheduleLaneFmN_; }
  int GetLastScheduleLaneRemeshN() const { return LastScheduleLaneRemeshN_; }
  int GetLastScheduleLaneStarveReason() const
  {
    return LastScheduleLaneStarveReason_;
  }
  void SetEnterUnderfeetExitBlocked(bool v) { EnterUnderfeetExitBlocked_ = v; }
  void SetFz2DeferGated(bool v) { Fz2DeferGated_ = v; }
  const MeshRebuildTickStats &GetLastRebuildTickStats() const
  {
    return LastRebuildTickStats;
  }
  size_t GetDirtyCount() const { return Dirty.GetCount(); }
  ChunkDirtyStorageSource GetDirtyStorageSourceSnapshot() const noexcept
  {return Dirty.GetStorageSourceSnapshot();}
  bool HasScreenRayRepairPin(glm::ivec3 chunk_coord) const
  {
    return Dirty.IsScreenRayRemesh(chunk_coord) ||
           Dirty.IsScreenRayFirstMesh(chunk_coord);
  }
  void ReserveDirtyCapacity(size_t n) { Dirty.ReserveCapacity(n); }
  int MaybeDropFarthestDirty(glm::ivec3 focus_ground_chunk, size_t soft_cap,
                             int min_keep_horiz = 1);
  bool IsChunkMeshDirty(glm::ivec3 chunk_coord) const;
  bool WasScheduledThisFrame(glm::ivec3 chunk_coord) const
  {
    return ScheduledThisFrame_.count(chunk_coord) > 0;
  }
  /// Diagnostic queue owner: 0=none, 1=FirstMesh, 2=priority Remesh,
  /// 3=ordinary Remesh. Index and size are queue-local.
  uint8_t GetDirtyQueueTrace(glm::ivec3 chunk_coord, int32_t &index,
                             int32_t &size) const;
  uint64_t GetDirtyQueueAgeFrames(glm::ivec3 chunk_coord) const
  {
    return Dirty.GetEnqueueAgeFrames(chunk_coord);
  }
  uint64_t GetChunkMeshRevision(glm::ivec3 chunk_coord) const
  {
    return MeshRevisions.Current(chunk_coord);
  }
  bool HasInflightMeshBuild(glm::ivec3 chunk_coord) const;
  /// Actual async CPU worker/completed ownership; unlike the compatibility
  /// source-revision owner, this ends when the result transfers to GPU apply.
  bool HasCpuMeshBuildInFlight(glm::ivec3 chunk_coord) const;
  struct SectionWorkObservation
  {
    const char *owner;
    const char *next_transition;
  };
  /// Describe the concrete publication owner without advancing any queue.
  SectionWorkObservation ObserveSectionWork(glm::ivec3 coord) const;
  /// Drop stale async apply for this chunk (revision bump + clear
  /// RemeshAfterApply).
  void InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord);
  void InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord, MeshRevisionBumpReason reason);
  uint64_t GetInflightSourceRevision(glm::ivec3 chunk_coord) const;
  size_t GetInstanceCount() const { return Instances.size(); }
  size_t GetGreedyVertexCount() const;
  uint64_t GetMeshRevision() const { return MeshRevision; }
  uint64_t GetCullRevision() const { return CullRevision; }
  void UpdateVisibleInstances(const Frustum &frustum, const glm::mat4 &viewProj,
                              const glm::vec3 &cameraPos);
  /// Public cull entry for IUChunkCull backends (rebuilds flat greedy refs).
  void RebuildGreedyVisibleForCull(const Frustum *frustum,
                                   const glm::vec3 *camera_pos,
                                   float max_cull_distance);

  struct CullSphereEntry
  {
    glm::vec4 sphere{0.0f}; // xyz center, w radius
    glm::ivec3 coord{0};
  };
  /// Fill one sphere per greedy chunk for GPU frustum compaction.
  void CollectGreedyCullSpheres(std::vector<CullSphereEntry> &out) const;
  /// Rebuild flat greedy refs for chunks marked visible (parallel to Collect).
  void RebuildFlatGreedyFromVisibilityMask(
      const uint32_t *vis, size_t vis_count,
      const std::vector<CullSphereEntry> &entries);

  /// Bound once from RenderBackendFactory (non-owning).
  void SetCullBackend(IUChunkCull *cull) { CullBackend = cull; }
  void SetMesherBackend(IUChunkMesher *mesher) { MesherBackend = mesher; }
  IUChunkCull *GetCullBackend() const { return CullBackend; }
  IUChunkMesher *GetMesherBackend() const { return MesherBackend; }
  double GetLastGpuCullMs() const { return LastGpuCullMs; }
  void SetRenderSettings(const RenderSettings &settings);
  const RenderSettings &GetRenderSettings() const { return Render; }
  void SetRenderDistanceChunks(int distance)
  {
    RenderDistanceChunks = distance;
  }
  void SetMeshRebuildFocus(glm::ivec3 ground_chunk_coord, int radius_chunks,
                           uint64_t frame_epoch = 0);
  /// preferred_cy: sea/surface slice; prefer_lower_cy=true when camera
  /// underwater.
  void SetMeshVerticalPriority(int preferred_cy, bool prefer_lower_cy)
  {
    MeshVerticalPreferredCy = preferred_cy;
    MeshPreferLowerCy = prefer_lower_cy;
    MeshVerticalPriorityValid = true;
  }
  void ClearMeshVerticalPriority() { MeshVerticalPriorityValid = false; }
  /// Soft motion/view bias for Dirty sort (Chebyshev units).
  void SetMeshForwardBias(float bias_k, glm::vec2 forward_xz)
  {
    MeshForwardBiasK = bias_k;
    MeshForwardXz = forward_xz;
  }
  /// Legacy baked-light mesh gate. Physical geometry proceeds independently;
  /// its publication requires the actual current field through
  /// PrepareRenderLight.
  void SetDeferMeshUntilLitFn(std::function<bool(glm::ivec3)> fn)
  {
    DeferMeshUntilLit = std::move(fn);
  }
  /// A42: SoftDefer schedule fallthrough for LightRepair drawable remesh.
  void SetIsLightRepairRemeshFn(std::function<bool(glm::ivec3)> fn)
  {
    IsLightRepairRemesh = std::move(fn);
  }
  /// SRBR-P0: optional HasChunk gate for MarkDirty* (unset = admit, tests).
  void SetChunkResidentFn(std::function<bool(glm::ivec3)> fn)
  {
    ChunkResidentFn = std::move(fn);
  }
  bool ShouldAdmitDirtyCoord(glm::ivec3 coord) const
  {
    if (!ChunkResidentFn)
    {
      return true;
    }
    return ChunkResidentFn(coord);
  }
  /// Era15 TD-050: Unlit/dark publish → LitPending (Note+RemeshSeam in World).
  void SetOnLitPendingNeededFn(std::function<void(glm::ivec3)> fn)
  {
    OnLitPendingNeeded = std::move(fn);
  }
  /// Era15 TD-050: SoftDeferHeld insert → ColumnFlow FirstMesh ticket.
  void SetOnSoftDeferHeldFn(std::function<void(glm::ivec3)> fn)
  {
    OnSoftDeferHeld = std::move(fn);
  }
  /// Era49: lit GPU commit (!FullyDark) → clear StickyRemesh work-set.
  void SetOnLitDrawableCommittedFn(std::function<void(glm::ivec3)> fn)
  {
    OnLitDrawableCommitted = std::move(fn);
  }
  /// R06 seam: first published drawable coverage → remesh face neighbors
  /// (clears overlay water walls without stamp thrash).
  void SetOnFirstDrawableCoverageFn(std::function<void(glm::ivec3)> fn)
  {
    OnFirstDrawableCoverage = std::move(fn);
  }
  /// Notify after each accepted mesh publication, including intentional-empty
  /// coverage, so target-local boundary-overlay debt can be reconciled.
  void
  SetOnBoundaryOverlayPublishedFn(std::function<void(glm::ivec3, uint8_t)> fn)
  {
    OnBoundaryOverlayPublished = std::move(fn);
  }
  /// Sysreset v3: Accept Retain / PublishedEmpty → FaceDebt on column.
  void SetOnFaceDebtFn(std::function<void(glm::ivec3)> fn)
  {
    OnFaceDebt = std::move(fn);
  }
  /// Optional Dirty schedule for geom/material mismatch (not light Retain).
  void SetOnFaceDebtDirtyFn(std::function<void(glm::ivec3)> fn)
  {
    OnFaceDebtDirty = std::move(fn);
  }
  void NoteFaceDebt(glm::ivec3 chunk_coord, bool schedule_dirty = false) const
  {
    if (OnFaceDebt)
    {
      OnFaceDebt(chunk_coord);
    }
    if (schedule_dirty && OnFaceDebtDirty)
    {
      OnFaceDebtDirty(chunk_coord);
    }
  }
  /// Sysreset v4: overlay missingNeighborFaces → per-face FaceDebt (sky seam).
  void SetOnFaceDebtMaskFn(std::function<void(glm::ivec3, uint8_t)> fn)
  {
    OnFaceDebtMask = std::move(fn);
  }
  void NoteFaceDebtOverlayMask(glm::ivec3 chunk_coord, uint8_t mask) const
  {
    if (mask == 0)
    {
      return;
    }
    if (OnFaceDebtMask)
    {
      OnFaceDebtMask(chunk_coord, mask);
    }
    else if (OnFaceDebt)
    {
      OnFaceDebt(chunk_coord);
    }
  }
  void NoteBoundaryOverlayPublished(glm::ivec3 chunk_coord,
                                    uint8_t missing_face_mask) const
  {
    if (OnBoundaryOverlayPublished)
    {
      OnBoundaryOverlayPublished(chunk_coord, missing_face_mask);
    }
  }
  /// Sysreset v4: Kick/Finish counts as publish progress for PreferKick gate.
  void SetOnGpuPipelineProgressFn(std::function<void(glm::ivec3)> fn)
  {
    OnGpuPipelineProgress = std::move(fn);
  }
  void NoteGpuPipelineProgress(glm::ivec3 chunk_coord) const
  {
    if (OnGpuPipelineProgress)
    {
      OnGpuPipelineProgress(chunk_coord);
    }
  }
  /// Audit S2: packed bind must drop MDI/pool resident for the same coord.
  void SetOnPackedRepresentationSwitchFn(std::function<void(glm::ivec3)> fn)
  {
    OnPackedRepresentationSwitch = std::move(fn);
  }
  using PrepareRenderLightFn =
      std::function<std::shared_ptr<SectionRenderLightBinding>(
          uint64_t, const SectionGeometryRenderInputs &,
          const SectionRenderLightSnapshot &)>;
  /// When installed, every publication must prepare a compatible live GPU
  /// lease before overwriting geometry or retiring a packed predecessor.
  void SetPrepareRenderLightFn(PrepareRenderLightFn fn)
  {
    if (!fn)
    {
      ClearPublishedLightRefresh(true);
      if (PrepareRenderLight)
      {
        RequestCpuSettingsRetirement();
        RequestPackedSettingsRetirement();
      }
    }
    PrepareRenderLight = std::move(fn);
    if (CpuSettingsRetirementPending_)
      (void)TryRetireMeshWorkForSettings(nullptr);
  }
  std::shared_ptr<SectionRenderLightBinding>
  GetPublishedRenderLightBinding(glm::ivec3 coord) const
  {
    const auto it = GreedyCache.find(coord);
    return it == GreedyCache.end() ? nullptr : it->second.RenderLightBinding;
  }
  /// When true, skip outside-focus dirty trickle (near holes / pending light).
  void SetStarveOutsideFocusMesh(bool starve)
  {
    StarveOutsideFocusMesh = starve;
  }
  /// When true, skip remesh (already has greedy) until holes clear.
  void SetStarveRemeshForHoles(bool starve) { StarveRemeshForHoles = starve; }
  /// Keep remesh within this Chebyshev radius while StarveRemeshForHoles
  /// (neighbor black-face repair beside holes; manual 090713).
  void SetStarveRemeshKeepHoriz(int keep_h)
  {
    StarveRemeshKeepHoriz = std::max(0, keep_h);
  }
  void SetMeshWorkAdmission(const MeshWorkAdmission &adm)
  {
    WorkAdmission = adm;
    DirtyAdmitRemaining = std::max(0, adm.dirty_admit_budget);
    EnqueueGpuRemaining = std::max(0, adm.enqueue_gpu_budget);
  }
  /// Era47: under EnterLitGate — PreferKick-only RAA commit + no Normal
  /// drain_cap/schedule throttles that stall GPU quiescence.
  void SetEnterGpuQuiesceDrain(bool active)
  {
    if (active && !EnterGpuQuiesceDrain)
    {
      EnterFullyDarkStaleRemeshOnce.clear();
    }
    if (!active)
    {
      EnterFullyDarkStaleRemeshOnce.clear();
    }
    EnterGpuQuiesceDrain = active;
  }
  bool IsEnterGpuQuiesceDrain() const { return EnterGpuQuiesceDrain; }
  /// Era47: lit SoT quiesce (debt=0, fifo=0) — drop drawable remesh Dirty /
  /// no mid-flight RAA park that refeeds GPU.
  void SetEnterLitQuiesce(bool active) { EnterLitQuiesce = active; }
  bool IsEnterLitQuiesce() const { return EnterLitQuiesce; }
  const MeshWorkAdmission &GetMeshWorkAdmission() const
  {
    return WorkAdmission;
  }
  bool TryConsumeDirtyAdmit()
  {
    if (DirtyAdmitRemaining <= 0)
    {
      return false;
    }
    --DirtyAdmitRemaining;
    return true;
  }
  bool TryConsumeEnqueueGpu()
  {
    if (EnqueueGpuRemaining <= 0)
    {
      return false;
    }
    --EnqueueGpuRemaining;
    return true;
  }
  /// Drop Dirty beyond keep shell (Chebyshev horiz + optional |cy|).
  /// remesh_only: only drop entries that already have greedy mesh (or are in
  /// RemeshAfterApply) — safe on cruise; idle F2 fd_end uses remesh_only=false
  /// to also clear first-mesh/air Dirty outside the eye shell. Actual FirstMesh
  /// owners in the known configured render ring survive either maintenance
  /// mode until their required publication can be produced.
  int DropRemeshDirtyBeyondRadius(glm::ivec3 center_chunk, int keep_radius,
                                  int keep_cy = kNoChunkSlice,
                                  bool remesh_only = false);
  /// Drop FirstMesh Dirty beyond keep shell — frees schedule for nearest hole
  /// (163559: dirty_fm≈192 starved nh≤2 witness while rim FM flooded queue).
  int DropFarFirstMeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                        int keep_radius,
                                        int keep_cy = kNoChunkSlice);
  /// SRBR-P0: Remove Dirty / RemeshAfterApply coords without a resident chunk.
  int PruneGhostDirty(UBlockWorld &world, int cap, int *examined = nullptr);
  /// Chebyshev radius for SyncRebuildVisibleMissing hole-fill (1=underfeet).
  void SetSyncHoleFillRadius(int radius_chunks)
  {
    SyncHoleFillRadius = std::max(0, radius_chunks);
  }
  /// Cap outside-focus dirty schedules per frame (0 = hard deny).
  void SetLeadingMeshMotion(bool moving) { LeadingMeshMotion = moving; }
  void SetMaxOutsideFocusMeshPerFrame(int count)
  {
    MaxOutsideFocusMeshPerFrame = std::max(0, count);
  }
  /// Reserved focus schedules behind movement forward (cruise rear catch-up).
  void SetMaxRearFocusMeshPerFrame(int count)
  {
    MaxRearFocusMeshPerFrame = std::max(0, count);
  }
  /// Queue remesh after in-flight Apply (light changed mid-build).
  void RequestRemeshAfterApply(glm::ivec3 chunk_coord)
  {
    RemeshAfterApply.Insert(chunk_coord, Dirty.MaintenanceSequence);
  }
  size_t GetRemeshAfterApplyCount() const { return RemeshAfterApply.size(); }
  bool IsRemeshAfterApplyPending(glm::ivec3 chunk_coord) const
  {
    return RemeshAfterApply.count(chunk_coord) > 0;
  }
  bool FindFirstDirtyInHorizontalRadius(glm::ivec3 center_chunk,
                                        int radius_chunks,
                                        glm::ivec3 &out_coord) const;
  /// When >= 0, prefer scheduling within this Chebyshev distance. Chunks
  /// farther may still schedule up to MeshScheduleOverflowPerFrame (soft
  /// prefer).
  void SetMeshScheduleMaxHorizontalDist(int radius_chunks)
  {
    MeshScheduleMaxHorizontalDist = radius_chunks;
  }
  void SetMeshSnapshotBudgetMs(double ms)
  {
    MeshSnapshotBudgetMs = std::max(1.0, ms);
  }
  void SetMeshEmergeTotalBudgetMs(double ms)
  {
    MeshEmergeTotalBudgetMs = std::max(5.0, ms);
  }
  double GetMeshEmergeTotalBudgetMs() const { return MeshEmergeTotalBudgetMs; }
  void SetMeshScheduleOverflowPerFrame(int count)
  {
    MeshScheduleOverflowPerFrame = std::max(0, count);
  }
  void SetAltitudeCullState(float altitude_above_terrain, int threshold_blocks)
  {
    AltitudeAboveTerrain = altitude_above_terrain;
    AltitudeFogThresholdBlocks = threshold_blocks;
  }
  float GetAltitudeAboveTerrain() const { return AltitudeAboveTerrain; }
  int GetAltitudeFogThresholdBlocks() const
  {
    return AltitudeFogThresholdBlocks;
  }
  int GetRenderDistanceChunks() const { return RenderDistanceChunks; }
  const FluidSurfaceColumnSlice *
  GetFluidSurfaceSlice(const UBlockWorld &world, UBlockRegistry &registry,
                       glm::ivec3 groundChunkCoord, int scanHintY);
  FluidSurfaceSliceStep AdvanceFluidSurfaceSlice(
      const UBlockWorld &world, UBlockRegistry &registry,
      glm::ivec3 groundChunkCoord, int scanHintY, FluidSurfaceCpuBudget &budget,
      bool allow_over_deadline = false);
  // The platform clears the lease at the next logic frame, including Loading.
  void ResetEarlyFluidSurfaceBudget() { EarlyFluidSurfaceBudget.reset(); }
  int ResumePendingCpuFluidSurfaceScan(const UBlockWorld &world,
                                      const UBlockRegistry &registry,
                                      glm::vec3 renderEye, uint64_t frameEpoch);
  FluidSurfaceCpuBudget *GetEarlyFluidSurfaceBudget(uint64_t frameEpoch);
  FluidSurfaceCpuBudget &ShareEarlyFluidSurfaceBudget(uint64_t frameEpoch);
  void AcknowledgeFluidSurfaceStaging(glm::ivec3 groundChunkCoord);
  std::optional<glm::ivec3> PendingCpuFluidSurfaceGround() const
  {
    return CpuFluidSurfaceBuild.Ground();
  }
  void CancelCpuFluidSurfaceBuild();
  void PruneFluidSurfaceDirtyOutsideWindow(glm::ivec2 originBlock,
                                           int sizeBlocks);
  const std::unordered_set<glm::ivec3, IVec3Hash> &
  GetFluidSurfaceDirtyGroundChunks() const
  {
    return FluidSurfaceDirty;
  }
  const std::vector<FaceInstance> &GetFaceInstances() const
  {
    return Instances;
  }
  const std::vector<FaceInstance> &GetInstances() const { return Instances; }
  const std::vector<GreedyBatchRef> &GetGreedyOpaqueCutoutRefs() const
  {
    return GreedyOpaqueCutoutRefs;
  }
  const std::vector<GreedyBatchRef> &GetGreedyTransparentRefs() const
  {
    return GreedyTransparentRefs;
  }
  const std::vector<GpuPackedChunkRef> &GetGpuPackedOpaqueRefs() const
  {
    return GpuPackedOpaqueRefs;
  }
  const std::vector<GpuPackedChunkRef> &GetGpuPackedTransparentRefs() const
  {
    return GpuPackedTransparentRefs;
  }
  UGpuMeshPipeline *GetGpuMeshPipeline();
  const UGpuMeshPipeline *GetGpuMeshPipeline() const;
  struct GreedyBatchWithLightView
  {
    const GreedyMeshBatch *batch{nullptr};
    const SectionRenderLightBinding *renderLight{nullptr};
  };
  GreedyBatchWithLightView
  TryGetGreedyBatchWithLight(const GreedyBatchRef &ref) const
  {
    const auto it = GreedyCache.find(ref.chunkCoord);
    if (it == GreedyCache.end() || ref.batchIndex >= it->second.batches.size())
    {
      return {};
    }
    return {&it->second.batches[ref.batchIndex],
            it->second.RenderLightBinding.get()};
  }
  uint64_t GetGreedyCacheContentEpoch() const noexcept
  {
    return GreedyCacheContentEpoch_;
  }
  const GreedyMeshBatch *TryGetGreedyBatch(const GreedyBatchRef &ref) const
  {
    const auto it = GreedyCache.find(ref.chunkCoord);
    if (it == GreedyCache.end())
    {
      return nullptr;
    }
    const std::vector<GreedyMeshBatch> &batches = it->second.batches;
    if (ref.batchIndex >= batches.size())
    {
      return nullptr;
    }
    return &batches[ref.batchIndex];
  }
  /// N01: all non-empty greedy batches for coord matching pass (Transparent
  /// flag). Does NOT apply frustum — publish-only helper.
  void AppendGreedyPassBatchRefs(glm::ivec3 coord, bool transparent_pass,
                                 std::vector<GreedyBatchRef> &out) const;
  const std::vector<CrossInstanceBatch> &GetCrossBatches() const
  {
    return CrossBatches;
  }
  bool UseHorizontalCullDistance() const
  {
    return AltitudeAboveTerrain >
           static_cast<float>(AltitudeFogThresholdBlocks);
  }
  /// Render-horizon distance admit for frustum cull (same as RebuildVisible).
  float MaxCullDistance() const;

private:
  friend struct ChunkMeshCaptureAdmissionTestAccess;
  // Shared only with enqueue-side diagnostics; another world/cache gets its
  // own state, and worker execution never reads the mutable store.
  std::shared_ptr<UChunkRenderDemandStore> RenderDemandStore =
      std::make_shared<UChunkRenderDemandStore>();
  uint64_t GreedyCacheContentEpoch_{1};

  void MarkDirtyPriorityImpl(glm::ivec3 chunkCoord,
                             MeshRevisionBumpReason reason, bool bump_revision,
                             bool orphaned_retry = false);
  void ConsumeMeshOverflowRetries(const UBlockWorld &world);
  void ConsumeDiscardedMeshRetries(const UBlockWorld &world);
  bool TryTransferMeshRetryToDirty(const UBlockWorld &world, glm::ivec3 coord,
                                   bool bump_revision = false);
  void CaptureDirtyRevisitSnapshot();
  void EmitDirtyTickForensicTraces(
      const UBlockWorld &world, int scheduled, int max_schedule_per_frame,
      int first_mesh_cap_base, int first_mesh_cap,
      int pre_first_mesh_schedule_limit, int max_pipeline,
      double snapshot_budget_ms,
      std::chrono::high_resolution_clock::time_point dirty_tick_t0);

  enum class MeshNoticeStage : uint8_t
  {
    GeometryDirty = 1, Boundary = 2, Coverage = 4, LitDrawable = 8,
    LitPending = 16, Repair = 32
  };
  enum class MeshPublicationPath : uint8_t { Cpu, Packed, KeepPacked };
  struct MeshPublicationEffects
  {
    MeshPublicationPath path;
    uint8_t missing_faces;
    bool refresh_after_stale{false};
    bool prefer_kept_packed{false};
  };
  struct MeshPublicationNotice
  {
    MeshPublicationNotice *previous{nullptr};
    MeshPublicationNotice *next{nullptr};
    glm::ivec3 coord{0};
    uint32_t publication{0};
    uint64_t world_epoch{0};
    uint64_t capture_generation{0};
    uint64_t incarnation{0};
    uint64_t sequence{0};
    uint8_t stages{0};
    MeshPublicationEffects effects{};
  };

  struct ChunkGreedyMesh
  {
    std::vector<GreedyMeshBatch> batches;
    std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> crossCenters;
    bool GpuResident{false};
    int GpuSlotIndex{-1};
    uint32_t GpuQuadCount{0};
    // Own the field belonging to the live packed slot independently of newer
    // CPU/Cross publications retained alongside it during replacement.
    std::shared_ptr<SectionRenderLightBinding> GpuRenderLightBinding;
    bool GpuTransparent{false};
    bool GpuHasDarkFace{false};
    bool GpuHasLitDrawableFace{false};
    // Cached CPU batch classification for hot readiness and repair queries.
    bool CpuHasDarkFace{false};
    bool CpuHasLitDrawableFace{false};
    bool ProvisionalLightPreview{false};
    uint64_t MeshedLightRevision{0};
    std::array<uint64_t, kChunkMeshNeighborStampCount>
        MeshedLightHaloSignatures{};
    bool MeshedLightHaloSignaturesValid{false};
    /// Sysreset v2: Accept gate stamps (geom/light/material).
    MeshPublishRevs PublishRevs{};
    /// S4 versioned neighbor-missing overlay (independent of stamp).
    BoundaryOverlayState BoundaryOverlay{};
    std::vector<GpuBlockDrawRange> GpuBlockRanges;
    /// Geometry inputs (center + 6 face neighbors, content/incarnation only)
    /// this mesh was built from; used by ReconcilePublishedMeshInputs to heal
    /// any lost invalidation (level-triggered check, not event-triggered).
    std::array<ChunkInputStamp, 7> PublishedGeomStamps{};
    bool PublishedGeomStampsValid{false};
    SectionGeometryRenderInputs RenderGeometryInputs;
    std::shared_ptr<const SectionNoSurfaceProof> PublishedNoSurface;
    uint64_t NoSurfaceWorldEpoch{0};
    std::optional<SectionRenderLightSnapshot> RenderLight;
    std::shared_ptr<SectionRenderLightBinding> RenderLightBinding;
    uint32_t PublishCount{0};
    MeshPublicationNotice PendingNotice;
    /// Center content revision baked into the live GPU packed slot (0 unknown).
    uint64_t GpuBoundContentRev{0};
    MeshReconcileNodeLinks ReconcileLinks;
  };
  static void RecordPublishedGeomStamps(
      ChunkGreedyMesh &mesh,
      const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
      SectionGeometryRenderInputs geometry_inputs = {},
      std::optional<SectionRenderLightSnapshot> source_light = std::nullopt,
      const SectionNoSurfaceProof *no_surface = nullptr,
      uint64_t source_world_epoch = 0);
  bool TryPrepareRenderLight(
      uint64_t source_world_epoch,
      const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
      const SectionGeometryRenderInputs &geometry,
      const std::optional<SectionRenderLightSnapshot> &light, bool provisional,
      std::shared_ptr<SectionRenderLightBinding> &prepared,
      const SectionNoSurfaceProof *no_surface = nullptr);
  bool CanRefreshPublishedLight(
      const UBlockWorld &world, glm::ivec3 coord,
      const std::shared_ptr<const BlockDefinitionCatalog> &catalog) const;
  bool QueuePublishedLightRefresh(
      const UBlockWorld &world, glm::ivec3 coord,
      const std::shared_ptr<const BlockDefinitionCatalog> &catalog);
  bool QueuePublishedLightHint(glm::ivec3 coord);
  bool HasInflightGeometryBuild(glm::ivec3 coord) const;
  void DropPublishedLightRefresh(glm::ivec3 coord);
  void RetirePublishedLightRefreshToStaleLight(glm::ivec3 coord);
  void ClearPublishedLightRefresh(bool keep_debt);
  void FinishPublishedLightRefresh(const UBlockWorld &world, glm::ivec3 coord);
  int DrainPublishedLightRefresh(const UBlockWorld &world,
                                 UBlockRegistry &registry, int max_count);
  struct PendingGpuApply
  {
    enum class Phase : uint8_t
    {
      Queued = 0,
      Dispatched = 1, // greedy done, awaiting counter poll + emit
      Kicked = 2,     // quads in PBO, awaiting Finish
    };
    glm::ivec3 coord{0};
    uint64_t sourceRevision{0};
    ChunkMeshSnapshot snapshot;
    std::unique_ptr<UPipelineCreditGuard> resultCredit;
    // Pending payload plus reserved staging envelope, released with this owner.
    std::unique_ptr<UPipelineCreditGuard> gpuCredit;
    std::shared_ptr<const BlockDefinitionCatalog> inputCatalog;
    std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> crossCenters;
    Phase phase{Phase::Queued};
    std::chrono::steady_clock::time_point queuedAt{};
    std::chrono::steady_clock::time_point phaseSince{};
    JobStageSpan stageTrace{};
    bool transparent{false};
    /// N04 H4: accepted light/geom-stale input — refresh Dirty after commit.
    bool accepted_input_stale{false};
    /// Sysreset v6: geom-stale Accept (not light) — dark reject + light-fresh.
    bool accepted_geom_stale{false};
    enum class KickNoticeStep : uint8_t { None, Stage, Extract, Progress };
    KickNoticeStep kick_notice_step{KickNoticeStep::None};
    UGpuMeshPipeline::GpuApplyTicket ticket{};
  };
  struct PackedGpuDelivery
  {
    PendingGpuApply pending;
    GpuMeshProcessResult result;
    bool waiting{false};
    bool applying{false};
    bool cancelled{false};
    bool kick_handoff{false};
  };
  // Reserve one reusable owner before collecting finished GPU work. It holds
  // the existing job's credits and slot while publication is deferred.
  std::unique_ptr<PackedGpuDelivery> GpuDelivery_;
  bool HasGpuDeliveryOwner() const
  {return GpuDelivery_&&(GpuDelivery_->waiting||GpuDelivery_->kick_handoff);}
  bool PackedSettingsRetirementPending_{false};
  void RequestPackedSettingsRetirement();
  void EnsureGpuPipeline();
  void ReleasePendingGpuTicket(PendingGpuApply &pending);
  bool TryDispatchGpuKickNotice(PendingGpuApply &pending);
  void ResetGpuDelivery();
  void DropGpuDelivery(glm::ivec3 coord);
  bool PublishGpuDelivery(const UBlockWorld &world, UBlockRegistry &registry,
                          bool replay = false);
  void CancelPendingGpuOutsideLease(glm::ivec3 focus, int keep_horiz_lease);
  void RequeueFailedGpuMesh(glm::ivec3 coord);
  bool CommitGpuMeshResult(
      const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 coord,
      uint64_t source_revision, GpuMeshProcessResult &&gpu_result,
      std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &&cross_centers,
      bool accepted_input_stale = false, uint64_t source_light_revision = 0,
      bool has_source_light_revision = false,
      BoundaryOverlayState boundary_overlay = {},
      bool accepted_geom_stale = false, JobStageSpan stage_trace = {},
      const std::array<ChunkInputStamp, kChunkMeshInputStampCount>
          *source_stamps = nullptr,
      SectionGeometryRenderInputs source_geometry = {},
      std::optional<SectionRenderLightSnapshot> source_light = std::nullopt,
      uint64_t source_world_epoch = 0,
      std::unique_ptr<UPipelineCreditGuard> &&result_credit = nullptr,
      const std::array<uint64_t, kChunkMeshNeighborStampCount>
          *source_light_signatures = nullptr,
      MeshLightInputs light_inputs = MeshLightInputs::Baked,
      uint64_t capture_policy_generation = 0,
      bool *defer_delivery = nullptr, const bool *cancelled = nullptr);
  int ProcessPendingGpuMeshes(UBlockWorld &world, UBlockRegistry &registry,
                              int max_count, double budget_ms,
                              MeshRebuildTickStats &stats);
  enum class SynchronousRebuildResult : uint8_t
  {
    Processed,
    DeferredCoordinate,
    DeferredBatch
  };
  SynchronousRebuildResult TryRebuildSynchronousChunk(
      const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 coord,
      bool immediate = false);
  uint8_t ObserveSynchronousGreedyStorage(
      const ChunkMeshSnapshot &snapshot, const IUChunkMesher *backend,
      const std::vector<GreedyQuad> &quads,
      const std::unordered_map<BlockId, GreedyMeshBatch> &grouping,
      const std::vector<GreedyMeshBatch> &batches,
      const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &cross_centers,
      bool physical) noexcept;
  void NoteSynchronousGreedyPublication(uint8_t sequence, glm::ivec3 coord, uint64_t world_epoch,
                                       uint64_t capture_generation, uint64_t revision,
                                       bool physical) noexcept;
  struct SynchronousGreedyStorageCheckpoint
  {
    glm::ivec3 coord{};
    uint64_t world_epoch{}, capture_generation{}, revision{};
    uint32_t prior_count{};
    bool physical{}, published{};
  };
  static constexpr size_t kSyncStorageSamplesPerGroup = 4;
  std::array<SynchronousGreedyStorageCheckpoint, 4 * kSyncStorageSamplesPerGroup> SyncStorageCheckpoints{};
  std::array<size_t, 4> SyncStorageSampleCounts{};
  PublicationStorage InspectPublicationBacking() const;
  static NameStorageEnvelope InspectPackedPendingBacking(
      const PendingGpuApply &pending, packed_host_phase::PacketChildren *children = nullptr) noexcept;
  void ObservePackedHostPhase(const PendingGpuApply &pending,
                              const GpuStagingSlotKey &staging,
                              packed_host_phase::Point point,
                              packed_host_phase::RangeKind range_kind,
                              packed_host_phase::Outcome outcome,
                              const GpuMeshProcessResult *range,
                              bool local_packet) const noexcept;
  void ObserveMeshDrainPreparation(
      const UAsyncMeshBuilder::DrainPreparationStorage &storage, uint64_t frame) noexcept;
  size_t MeshDrainStorageSamples_{};
  uint64_t NextMeshDrainSampleFrame_{};
  void ObserveGpuBatchReadbackStorage(const MeshBuildResult &result, size_t old_output_capacity) noexcept;
  std::array<size_t, 2> GpuBatchStorageSampleCounts{};
  struct MeshDeliveryStorage
  {
    NameStorageEnvelope slots, prefix, current, suffix, parked;
    NameStorageEnvelope ready_slots, ready_backing, inactive_backing;
    size_t active_index{}, local_count{}, local_capacity{}, parked_count{};
    size_t ready_count{}, ready_capacity{}, inactive_count{};
    size_t prefix_payloads{}, ready_credits{};
  };
  MeshDeliveryStorage InspectMeshDeliveryStorage() const;
  void DrainBakedMeshFollowUp(const UBlockWorld &world);
  void DropBakedMeshFollowUp(glm::ivec3 first, int max_y);
  uint64_t QueueMeshPublicationNotice(const UBlockWorld &world, glm::ivec3 coord,
                                      bool had_mesh, bool is_drawable,
                                      bool lit_drawable, bool lit_pending,
                                      MeshPublicationEffects effects);
  void FinishMeshPublicationRepair(glm::ivec3 coord, MeshPublicationEffects effects);
  void DispatchMeshPublicationNotice(const UBlockWorld &world, glm::ivec3 coord,
                                      uint64_t sequence, MeshNoticeStage stage);
  void DrainMeshPublicationNotices(const UBlockWorld &world, int max_count);
  void LinkMeshPublicationNotice(MeshPublicationNotice &notice);
  void UnlinkMeshPublicationNotice(MeshPublicationNotice &notice);
  using GreedyCacheMap =
      std::unordered_map<glm::ivec3, ChunkGreedyMesh, IVec3Hash>;
  std::pair<GreedyCacheMap::iterator, bool>
  TryEmplaceGreedyChunk(glm::ivec3 coord);
  void EraseGreedyChunk(glm::ivec3 coord);
  bool TryAdmitSynchronousMesh(const UChunk &chunk, bool immediate,
                               bool promote_priority = false);
  void AdmitDeferredSynchronousMeshes(const UBlockWorld &world, int budget);
  void DropDeferredSynchronousMeshes(glm::ivec3 first, int max_y);
  void RebuildChunk(const UBlockWorld &world, UBlockRegistry &registry,
                    glm::ivec3 chunkCoord, bool physical_publication);
  int DrainSynchronousMeshDelivery(const UBlockWorld &world,
                                   UBlockRegistry &registry);
  void ClearSynchronousMeshDelivery();
  void ApplyMeshResult(const UBlockWorld &world, UBlockRegistry &registry,
                       MeshBuildResult &&result, bool *defer_delivery = nullptr);
  int DrainMeshCompletions(const UBlockWorld &world, UBlockRegistry &registry,
                           int max_count, int &completed);
  void DropReturnedMeshResult(glm::ivec3 coord);
  void ClearReturnedMeshResults(JobTerminalReason reason);
  void RequestCpuSettingsRetirement();
  struct KeepDirtyCancellation
  {
    glm::ivec3 focus;
    int radius;
    bool Outside(glm::ivec3 coord) const;
  };
  bool TryCancelMeshWorkKeepingDirty(const KeepDirtyCancellation &request,
                                     const UBlockWorld *world = nullptr);
  void RetireCaptureRequests(const KeepDirtyCancellation &request);
  bool MeshDeliveryIsApplying() const;
  bool MeshPublicationHasPendingRetirement(glm::ivec3 coord) const;
  bool MeshCaptureOwnerStillCurrent(const UBlockWorld &world,
                                    uint64_t world_epoch, uint64_t generation,
                                    MeshLightInputs policy) const;
  bool ConfigureCapturePolicy(const UBlockWorld &world);
  bool TryRetireMeshWorkForSettings(
      const UBlockWorld *world, std::optional<MeshLightInputs> new_policy = std::nullopt);
  bool HasPhysicalNoSurfacePublication(glm::ivec3 coord) const;
  bool ShouldDeferBakedMeshUntilLit(glm::ivec3 coord) const;
  bool IsCurrentPhysicalGeometry(const UBlockWorld &world,
                                 const UBlockRegistry &registry,
                                 const MeshBuildResult &result) const;
  bool RetainGeometryAwaitingLight(
      const UBlockWorld &world, const UBlockRegistry &registry,
      MeshBuildResult &&result,
      GpuMeshProcessResult *gpu = nullptr,
      bool *allocation_refused = nullptr);
  int DrainGeometryAwaitingLight(const UBlockWorld &world,
                                 UBlockRegistry &registry, int max_count);
  struct GeometryAwaitingLight;
  void ReleaseAwaitingLightStorage(const GeometryAwaitingLight &owner);
  bool IsApplyingAwaitingLight(glm::ivec3 coord) const;
  void DropGeometryAwaitingLight(
      glm::ivec3 coord, JobTerminalReason reason = JobTerminalReason::JobIdentityReplaced);
  void ClearGeometryAwaitingLight(JobTerminalReason reason);
  void EnsureAsyncBuilder();
  void EnsureCaptureWorker();
  enum class SnapshotAcquireKind : uint8_t
  {
    Ready,
    PendingCapture,
    Deferred,
  };
  enum class SnapshotAcquireDeferReason : uint8_t
  {
    None,
    RefreshCountBudget,
    PipelineBytes,
    MissingCaptureBand,
    DependencyChanged,
    PublicationRejected,
    StoreCommitRejected,
    MissingNeighborFaces,
    AllocationRefused,
  };
  SnapshotAcquireDeferReason SubmitWorkerCapture(const UBlockWorld &world,
                                                  const UBlockRegistry *registry,
                                                  glm::ivec3 coord,
                                                  uint64_t source_revision);
  struct SnapshotAcquireResult
  {
    SnapshotAcquireKind kind{SnapshotAcquireKind::Deferred};
    SnapshotAcquireDeferReason deferReason{SnapshotAcquireDeferReason::None};
    std::optional<ChunkMeshSnapshot> snapshot;
  };
  SnapshotAcquireResult TryAcquireSnapshotForSchedule(const UBlockWorld &world,
                                                      UBlockRegistry &registry,
                                                      glm::ivec3 coord,
                                                      uint64_t source_revision);
  int RetryPendingCaptures(UBlockWorld &world, UBlockRegistry &registry,
                           int max_per_frame, int &scheduled);
  MeshEnqueueResult TryScheduleCpuMesh(ChunkMeshSnapshot &&snapshot,
                                       UBlockRegistry &registry, bool force_cpu);
  void ObserveAdmittedMeshSnapshotStorage() noexcept;
  int ComputeCaptureRetryBudget(int max_schedule_per_frame,
                                int scheduled_ok) const;
  bool ShouldDeferNewCaptureEnqueue(int first_mesh_cap) const;
  void DrainCaptureWorkerCommits(const UBlockWorld &world,
                                 const UBlockRegistry *registry,
                                 int max_per_frame = 8);
  WorkToken MakeCaptureWorkToken(glm::ivec3 coord) const;
  void CommitCompletedCapture(const UBlockWorld &world,
                              const UBlockRegistry *registry,
                              UMeshCaptureWorker::CompletedCapture &done);
  /// Main-thread capture+commit. Q7: reserves snapshot credits first; false if
  /// admission exhausted or band/deps fail (no allocate-then-drop).
  bool
  CaptureAndCommitOnMain(const UBlockWorld &world,
                         const UBlockRegistry *registry, glm::ivec3 coord,
                         uint64_t source_revision,
                         SnapshotAcquireDeferReason *defer_reason = nullptr);
  void AgePendingCaptureEntries();
  bool IsWorkerCaptureSaturated() const;
  uint8_t ComputeNeighborShellFaceMask(glm::ivec3 coord,
                                       glm::ivec3 neighbor_coord) const;
  void RebuildChunkLegacy(const UBlockWorld &world, UBlockRegistry &registry,
                          glm::ivec3 chunkCoord,
                          std::vector<FaceInstance> &chunkInstances);
  void RebuildFlatInstanceList(const Frustum *frustum,
                               const glm::vec3 *cameraPos,
                               float maxCullDistance);
  void RebuildFlatGreedyBatches(const Frustum *frustum,
                                const glm::vec3 *cameraPos,
                                float maxCullDistance);
  void RebuildFlatCrossInstances(const Frustum *frustum,
                                 const glm::vec3 *cameraPos,
                                 float maxCullDistance);
  void InvalidateVisibleList();
  void TouchPendingGpuIndex() { ++PendingGpuMutationEpoch; }
  void EnsurePendingGpuIndex() const;
  std::unordered_map<glm::ivec3, std::vector<FaceInstance>, IVec3Hash> Cache;
  GreedyCacheMap GreedyCache;
  MeshPublicationNotice *FirstMeshPublicationNotice_{nullptr};
  MeshPublicationNotice *LastMeshPublicationNotice_{nullptr};
  size_t MeshPublicationNoticeCount_{0};
  uint64_t NextMeshPublicationNotice_{0};
  bool DispatchingMeshPublicationNotice_{false};
  UChunkDirtySet Dirty;
  UChunk::MeshAdmissionLink DeferredSynchronousMeshes;
  struct BakedMeshFollowUp
  {
    enum class Step { FaceDebt, Demand, Boundary, Coverage, LitDrawable, PackedSuccessor, LitPending };
    glm::ivec3 coord;
    uint64_t world_epoch;
    uint64_t capture_generation;
    uint64_t incarnation;
    uint32_t publish_count;
    uint8_t missing_faces;
    bool keep_packed;
    bool prefer_gpu;
    bool notify_lit;
    bool first_coverage;
    bool lit_drawable;
    Step step{Step::FaceDebt};
  };
  std::optional<BakedMeshFollowUp> BakedMeshFollowUp_;
  bool ApplyingBakedMeshFollowUp_{false};
  std::vector<FaceInstance> Instances;
  std::vector<GreedyBatchRef> GreedyOpaqueCutoutRefs;
  std::vector<GreedyBatchRef> GreedyTransparentRefs;
  std::vector<GpuPackedChunkRef> GpuPackedOpaqueRefs;
  std::vector<GpuPackedChunkRef> GpuPackedTransparentRefs;
  std::vector<CrossInstanceBatch> CrossBatches;
  bool InstancesDirty{true};
  bool GreedyBatchesDirty{true};
  bool CrossBatchesDirty{true};
  uint64_t MeshRevision{0};
  uint64_t CullRevision{0};
  CullInputKey LastFlatCullInputKey{};
  uint64_t LastVisibleMeshRevision{0};
  std::vector<glm::ivec3> LastVisibleChunks;
  int RenderDistanceChunks{4};
  float AltitudeAboveTerrain{0.0f};
  int AltitudeFogThresholdBlocks{32};
  RenderSettings Render;
  std::unique_ptr<UAsyncMeshBuilder> AsyncBuilder;
  // The delivery batch keeps its result credits through allocation refusal.
  // Work which has not reached the owner thread stays in the worker ring.
  static constexpr int kMeshDeliveryBatchSize = 32;
  std::vector<MeshBuildResult> ReturnedMeshResults_;
  struct ActiveMeshDelivery
  {
    const std::vector<MeshBuildResult> &batch;
    size_t index{};
  };
  const ActiveMeshDelivery *ActiveMeshDelivery_{nullptr};
  std::optional<KeepDirtyCancellation> PendingKeepDirtyCancellation_;
  bool CpuSettingsRetirementPending_{false};
  bool MeshCompletionBatchApplying_{false};
  // Owner-thread rebuilds may finish while publication allocators refuse.
  // One reserved result bounds synchronous output independently of workers.
  std::unique_ptr<MeshBuildResult> SynchronousMeshDelivery_;
  bool SynchronousMeshDeliveryRegistered_{false};
  bool SynchronousMeshDeliveryApplying_{false};
  bool SynchronousMeshDeliveryCancelled_{false};
  bool SynchronousDirtyRemeshNext_{false};
  uint64_t MeshDeliveryReset_{0};
  // Cursor diagnostics expose the pending admission IDs, not vector offsets.
  std::array<uint64_t, 2> SynchronousDirtyCursor_{};
  std::array<glm::ivec3, 2> SynchronousDirtyNext_{};
  struct GeometryAwaitingLight
  {
    MeshBuildResult result;
    size_t bytes{0};
    std::optional<GpuMeshProcessResult> gpu;
    bool lightReadyHint{false};
    bool cancelled{false};
  };
  // Completed geometry retains its result credit and GPU staging key, if any,
  // until paired or retired.
  // Both limits are independent of the number of loaded world sections.
  static constexpr size_t kAwaitingLightMaxCount = 32;
  static constexpr size_t kAwaitingLightMaxBytes = 32u * 1024u * 1024u;
  std::unordered_map<glm::ivec3, GeometryAwaitingLight, IVec3Hash>
      GeometryAwaitingLight_;
  // A binding callback may cancel the active node or reenter a drain. Keep
  // its references and queue charge valid until the outer attempt returns.
  GeometryAwaitingLight *ApplyingAwaitingLight_{nullptr};
  // Reserve all queue positions before accepting the first candidate so a
  // still-waiting entry can rotate without allocating.
  std::vector<glm::ivec3> GeometryAwaitingLightQueue_;
  size_t GeometryAwaitingLightBytes_{0};
  uint8_t GeometryAwaitingLightDrainPhase_{0};
  std::unique_ptr<UGpuMeshPipeline> GpuPipeline;
  UMeshCaptureStore CaptureStore;
  int CaptureRefreshBudgetLeft{4};
  int LastMeshSnapshotRefreshCreditsInitialN_{0};
  int LastMeshSnapshotFirstMeshRefreshDefersN_{0};
  int LastMeshSnapshotRemeshRefreshDefersN_{0};
  /// Rolling capture cost estimate used to translate snapshot ms into a bounded
  /// refresh count. LastMeshSnapshotMs remains the authoritative time limit.
  double CaptureSnapshotCostEmaMs_{0.5};
  /// A42b: reserved Capture refreshes for LightRepair remesh when FM spent
  /// budget.
  int LightRepairCaptureReserveLeft{0};
  /// Keep one count-budget refresh for an active focus FirstMesh miss.
  int FirstMeshCaptureReserveLeft{0};
  /// A27 S5: resumable Capture/dirty scan cursor across frames.
  ResumableWorkCursor CaptureWorkCursor_{};
  bool GpuPipelineInitAttempted{false};
  UAllocationCountingResource PendingGpuMemory;
  std::pmr::deque<PendingGpuApply> PendingGpuApplies{&PendingGpuMemory};
  mutable std::unordered_map<glm::ivec3, PendingGpuApply::Phase, IVec3Hash>
      PendingGpuIndex;
  uint64_t PendingGpuMutationEpoch{0};
  mutable uint64_t PendingGpuIndexEpoch{0};
  std::unordered_set<glm::ivec3, IVec3Hash> GpuExtractInFlight;
  /// A failed section stays on the canonical CPU route until eviction/reset.
  /// This is resource recovery policy, never evidence of presentation
  /// readiness.
  std::unordered_set<glm::ivec3, IVec3Hash> CpuMeshRecovery;
  double LastFlatRebuildMs{0.0};
  double LastGpuCullMs{0.0};
  double LastMeshSyncMs{0.0};
  double LastMeshSnapshotMs{0.0};
  double LastMeshDirtyTickMs{0.0};
  double LastMeshDirtyPrePruneMs{0.0};
  double LastMeshDirtyPruneMs{0.0};
  int LastMeshDirtyPruneN{0};
  double LastMeshDirtySortMs{0.0};
  double LastMeshDirtyDrainMs{0.0};
  int LastMeshDirtyDrainN{0};
  double LastMeshDirtyScheduleMs{0.0};
  int LastMeshDirtyScheduleOkN{0};
  int LastMeshDirtyScheduleOkFmN{0};
  int LastMeshDirtyScheduleOkRemeshN{0};
  int LastMeshDirtyScheduleSkipN{0};
  int LastMeshDirtyScheduleSkipPipelineN{0};
  int LastMeshDirtyScheduleSkipSnapshotN{0};
  MeshSnapshotDeferStats LastMeshSnapshotDeferStats{};
  int LastMeshDirtyScheduleSkipSoftDeferN{0};
  int LastMeshDirtyScheduleSkipLockedN{0};
  int LastMeshDirtyScheduleSkipOrphanN{0};
  int LastMeshDirtyScheduleSkipRemeshStarveN{0};
  int LastMeshDirtyScheduleSkipOtherN{0};
  int LastMeshDirtyScheduleSkipOutsideFocusFmN{0};
  int FmConsumerStarvedActive_{0};
  /// FZ2.7-P10: publication loss attribution.
  uint64_t FreeChunkLiveN{0};
  double LastMeshDirtyGpuMs{0.0};
  int LastMeshDirtyGpuN{0};
  double LastMeshDirtySyncMs{0.0};
  int LastMeshDirtySyncN{0};
  double LastMeshGpuKickMs{0.0};
  double LastMeshGpuFinishMs{0.0};
  double LastMeshAsyncDrainMs{0.0};
  int LastMeshCaptureStoreHitN{0};
  int LastMeshCaptureStoreMissN{0};
  struct PendingCaptureEntry
  {
    uint64_t source_revision{0};
    int age_frames{0};
    uint64_t capture_id{0};
  };
  static constexpr auto kMaxPendingCaptureSet = UMeshCaptureWorker::kMaxOutstanding;
  static constexpr int kPendingCaptureStaleFrames = 8;
  static constexpr int kWorkerInflightCap = 8;

  bool WorkerCaptureEnabled_{UMeshCaptureWorker::kWorkerCaptureEnabled};
  std::unique_ptr<UMeshCaptureWorker> CaptureWorker;
  std::unordered_map<glm::ivec3, PendingCaptureEntry, IVec3Hash>
      PendingCaptureSet_;
  std::unordered_map<glm::ivec3, uint64_t, IVec3Hash> PendingCaptureReady_;
  mutable std::atomic<uint64_t> NextCaptureId_{1};
  int LastMeshPendingCaptureN_{0};
  int LastMeshScheduleRetryAfterCaptureN_{0};
  int LastMeshWorkerInflightN_{0};
  int LastMeshPendingCaptureReadyN_{0};
  int LastMeshPendingCaptureStaleN_{0};
  int LastMeshPendingCaptureMaxAge_{0};
  int LastMeshDegradedCaptureN_{0};
  int LastDirtyTouchN{0};
  int LastDirtyRevisitSameN{0};
  int LastDirtyFmN{0};
  int LastDirtyRemeshN{0};
  /// Prior-frame Dirty coords (capped) for dirty_revisit_same_n.
  std::unordered_set<glm::ivec3, IVec3Hash> PrevDirtyForRevisit;
  /// FZ2.3-O3: coords successfully scheduled this RebuildDirtyChunksWithStats.
  std::unordered_set<glm::ivec3, IVec3Hash> ScheduledThisFrame_;
  int LastDirtyScheduleDedupN{0};
  double LastMeshImmediateMs{0.0};
  int LastMeshImmediateCount{0};
  uint64_t MeshApplyStaleCount{0};
  /// 162400: InputsStillValid / catalog / stamp mismatch drops.
  uint64_t MeshApplyStaleVisualCount{0};
  /// Post-N01: reason split (sum == MeshApplyStaleVisualCount).
  uint64_t MeshApplyStaleGeomCount{0};
  uint64_t MeshApplyStaleLightCount{0};
  uint64_t MeshApplyStaleCatalogCount{0};
  uint64_t MeshApplyStaleStampInvalidCount{0};
  /// Light-stale accepted on live drawable (not Visual thrash).
  uint64_t MeshApplyStaleLightAcceptedCount{0};
  /// Geom-stale accepted on live drawable (N04 autopsy wrong-tex).
  uint64_t MeshApplyStaleGeomAcceptedCount{0};
  /// N04 H4: Dirty refresh queued after accepting light/geom stale drawable.
  uint64_t MeshApplyStaleAcceptedRefreshCount{0};
  /// Reconciliation: published meshes found built from outdated geometry
  /// inputs with no pending work, re-dirtied by the periodic sweep.
  uint64_t ReconcileRedirtyN{0};
  uint64_t RedundantRepairSkipN{0};
  const UBlockWorld *RepairGuardWorld{nullptr};
  uint64_t ReconcileFrame{0};
  MeshReconcileResidentOrder ReconcileOrder;
  struct ReconcileRepairStamp
  {
    uint64_t Frame{0};
    uint64_t Publication{0};
  };
  std::unordered_map<glm::ivec3, ReconcileRepairStamp, IVec3Hash>
      ReconcileLastRepair;
  /// SoT 100303: accepted-stale would have held empty spoof — publish instead.
  uint64_t I3tHoldEmptySpoofN{0};
  /// I3t: last ApplyMeshResult held prior draw (not a Completed publish).
  bool LastApplyWasRetainedPrior_{false};
  /// 162400: RemeshObsoleteTracked (Current moved under Active).
  uint64_t MeshApplyStaleRevCount{0};
  uint64_t MeshApplySupersededCount{0};
  uint64_t MeshApplyDropNoActiveCount{0};
  uint64_t MeshReplaceHoleAvoided{0};
  /// A34 empty-world hot-fix: ArtifactManifest reject class counts.
  uint64_t PubRejectLightInvalidN{0};
  uint64_t PubRejectSourceMismatchN{0};
  uint64_t PubRejectOtherN{0};
  uint64_t PubAcceptFirstPublishN{0};
  /// Prior-lit hold: dark/unlit commit rejected because lit prior exists (R05).
  uint64_t PriorLitHoldN{0};
  /// Keep the historical maximum retry count for existing telemetry only.
  int PriorLitHoldAgeMax{0};
  struct PriorLitHold
  {
    std::chrono::steady_clock::time_point started{};
    int attempts{0};
    int ElapsedMs(std::chrono::steady_clock::time_point now) const;
  };
  std::unordered_map<glm::ivec3, PriorLitHold, IVec3Hash> PriorLitHolds;
  void NotePriorLitHold(glm::ivec3 coord);
  void ClearPriorLitHoldAge(glm::ivec3 coord);
  int GetPriorLitHoldAgeMs(glm::ivec3 coord) const;
  /// Era46: RemeshAfterApply erase → MarkDirtyPriority (not PreferKick).
  uint64_t RaaCommitMarkDirtyN{0};
  /// Era46: MarkDirty*/Active → RemeshAfterApply insert.
  uint64_t MarkDirtyToRaaN{0};
  /// Era47 P0: RebuildDirty skipped InFlight Dirty entries.
  uint64_t DirtyScheduleSkipInflightN{0};
  /// Era47: EnterLitGate mesh/GPU quiesce drain mode.
  bool EnterGpuQuiesceDrain{false};
  /// Enter SoT: at most one FullyDark+stale MarkDirty per chunk under gate.
  std::unordered_set<glm::ivec3, IVec3Hash> EnterFullyDarkStaleRemeshOnce;
  /// Era47: EnterLitGate + fifo/debt=0 producer suppress.
  bool EnterLitQuiesce{false};
  /// Era51: enter SoftDefer terminal — MarkDirty must not erase SoftDeferHeld.
  std::unordered_set<glm::ivec3, IVec3Hash> EnterTerminalHeld;
  struct ColumnGroundHash
  {
    std::size_t operator()(const glm::ivec2 &v) const noexcept
    {
      return static_cast<std::size_t>(
          (static_cast<uint64_t>(static_cast<uint32_t>(v.x)) << 32) ^
          static_cast<uint32_t>(v.y));
    }
  };
  std::unordered_set<glm::ivec2, ColumnGroundHash> EnterGateDoneColumns;
  std::function<bool(glm::ivec2)> EnterVoidTelemLitReadyFn;
  uint64_t EnterPhantomDirtyPrunedTotal{0};
  /// Era24 I-E1: SoftDefer undrawn publish avoided (Hide⇒Ticket).
  uint64_t SoftDeferEmptyPublishAvoided{0};
  /// Era39: frames since SoftDeferEmptyPublishAvoided (Dirty damp).
  std::unordered_map<glm::ivec3, int, IVec3Hash> SoftDeferEmptyAvoidFrames;
  void NoteSoftDeferEmptyPublishAvoided(glm::ivec3 coord);
  bool TryHoldSoftDeferEmptyResult(glm::ivec3 coord);
  void MaybeMarkDirtyAfterSoftDeferEmptyAvoid(glm::ivec3 coord,
                                             bool consuming_dirty = false);
  void AgeSoftDeferEmptyAvoidFrames();
  IUChunkCull *CullBackend{nullptr};
  IUChunkMesher *MesherBackend{nullptr};
  bool PendingMeshRevisionBump{false};
  UChunkMeshRevisionRegistry MeshRevisions;
  std::unordered_map<glm::ivec3, uint64_t, IVec3Hash> ActiveMeshSourceRevision;
  std::unordered_map<glm::ivec3, size_t, IVec3Hash> GreedyVertexCountByChunk;
  size_t GreedyVertexCountTotal{0};
  MeshRebuildTickStats LastRebuildTickStats{};
  int LastGpuKickN{0};
  int LastGpuKickDebtForcedN{0};
  std::string LastGpuKickDeferReason_;
  int LastGpuFinishN{0};
  int LastGpuFinishNotReadyN{0};
  uint64_t GpuSlotEvictionCount_{0};
  uint64_t GpuSlotNoVictimCount_{0};
  uint64_t GpuZeroQuadSlotReleaseCount_{0};
  uint64_t LastGpuSlotNoVictimFrameEpoch_{0};
  std::unordered_map<glm::ivec3, FluidSurfaceColumnSlice, IVec3Hash>
      FluidSurfaceCache;
  std::unordered_set<glm::ivec3, IVec3Hash> FluidSurfaceDirty;
  FluidSurfaceCpuBuild CpuFluidSurfaceBuild;
  std::optional<FluidSurfaceCpuBudget> EarlyFluidSurfaceBudget;
  uint64_t EarlyFluidSurfaceBudgetFrame{0};
  void BumpMeshRevisionIfNeeded();
  bool ShouldBumpChunkMeshRevisionOnDirty(glm::ivec3 chunk_coord,
                                          MeshRevisionBumpReason reason) const;
  void BumpChunkMeshRevision(glm::ivec3 chunk_coord,
                             MeshRevisionBumpReason reason);
  void ClearSatisfiedScreenRayRepairPin(glm::ivec3 chunk_coord);
  void DrainMeshDependencyInvalidations(UBlockWorld &world,
                                        int max_schedule_per_frame);
  void DrainStaleLightRemeshDebt(UBlockWorld &world, UBlockRegistry &registry,
                                 int max_schedule_per_frame);
  /// Draw SoT: GreedyCache GpuResident flags must match live allocator slot.
  bool ChunkHasLiveGpuDraw(glm::ivec3 chunk_coord) const;
  void ClearStaleGpuResidentFlags(glm::ivec3 chunk_coord);
  bool TryEvictFarthestGpuMeshForStagingSlot(const UBlockWorld &world,
                                             UGpuMeshPipeline &pipeline);
  bool HasAnyValidatedDrawRefs() const;
  void RebuildFluidSurfaceSlice(const UBlockWorld &world,
                                UBlockRegistry &registry,
                                glm::ivec3 groundChunkCoord, int scanHintY,
                                bool allow_over_deadline = false);
  size_t TotalCrossCenterCount() const;
  bool TrySkipFlatRebuildForVisibleChunks(const Frustum *frustum,
                                          const glm::vec3 *cameraPos,
                                          float maxCullDistance);
  int SyncRebuildVisibleMissing(UBlockWorld &world, UBlockRegistry &registry,
                                int max_sync, double max_ms = 0.0);
  void NoteFirstMeshCompletionTrace(glm::ivec3 coord, uint64_t job_id,
                                    double created_ms);
  glm::ivec3 MeshFocusGroundChunk{0};
  int MeshFocusRadiusChunks{6};
  uint64_t MeshFocusFrameEpoch{0};
  uint64_t LastMeshTaskStorageSampleFrame{0};
  uint8_t MeshTaskStorageSamples{0};
  bool MeshFocusValid{false};
  /// Kept for existing telemetry consumers; the value is zero now that dirty
  /// membership is counted by the authoritative Dirty set column index.
  mutable int LastFocusDirtyReconcileDelta_{0};
  bool JustRelitFirstMeshValid_{false};
  glm::ivec2 JustRelitFirstMeshColumn_{0};
  int MeshVerticalPreferredCy{0};
  bool MeshPreferLowerCy{false};
  bool MeshVerticalPriorityValid{false};
  float MeshForwardBiasK{0.0f};
  glm::vec2 MeshForwardXz{0.0f};
  bool StarveOutsideFocusMesh{false};
  bool StarveRemeshForHoles{false};
  int StarveRemeshKeepHoriz{2};
  MeshWorkAdmission WorkAdmission{};
  int DirtyAdmitRemaining{8};
  int EnqueueGpuRemaining{8};
  /// SyncRebuildVisibleMissing: fill missing within this Chebyshev radius.
  int SyncHoleFillRadius{1};
  int MaxOutsideFocusMeshPerFrame{2};
  bool LeadingMeshMotion{false};
  int MaxRearFocusMeshPerFrame{0};
  PendingRemeshAfterApply RemeshAfterApply;
  /// Published neighbor meshes awaiting input/coverage-dependent remesh. Kept
  /// separate from Dirty so filtered side effects cannot silently drop debt.
  std::unordered_map<glm::ivec3, MeshRevisionBumpReason, IVec3Hash>
      PendingMeshDependencyInvalidations_;
  /// Stale-light remesh requests survive Dirty admission until the replacement
  /// mesh publishes the current light-field revision.
  std::unordered_set<glm::ivec3, IVec3Hash> PendingStaleLightRemeshes_;
  struct PublishedLightRefreshTicket
  {
    enum class Stage : uint8_t { Refresh, Demand, Notify, RetireToStaleLight };
    uint64_t world_epoch{0};
    uint32_t publication_count{0};
    Stage stage{Stage::Refresh};
    bool notify_lit{false};
    uint64_t sequence{0};
    std::list<glm::ivec3>::iterator position;
  };
  /// At most one lightweight ticket per resident published geometry artifact.
  /// No voxel captures, mesh payloads, or staging allocations are retained.
  std::unordered_map<glm::ivec3, PublishedLightRefreshTicket, IVec3Hash>
      PublishedLightRefreshPending_;
  std::list<glm::ivec3> PublishedLightRefreshQueue_;
  bool DrainingPublishedLightRefresh_{false};
  uint64_t PublishedLightRefreshCount_{0};
  uint64_t NextPublishedLightRefreshTicket_{0};
  int MeshDependencyQueuedSinceDrain_{0};
  int LastMeshDependencyQueuedN_{0};
  int LastMeshDependencyAppliedN_{0};
  std::function<void(glm::ivec3)> OnMeshDependencyAppliedFn_;
  /// SoftDefer dropped !Drawable FirstMesh outside focus — requeue when
  /// MayMesh / focus admits (rim plan B4; avoid forever-RemoveAt).
  static constexpr size_t kSoftDeferHeldCapacity = 384;
  std::unordered_set<glm::ivec3, IVec3Hash> SoftDeferHeld;
  /// R4.3: frames each SoftDeferHeld coord has remained Held (ticket-only).
  std::unordered_map<glm::ivec3, int, IVec3Hash> SoftDeferHeldAge;
  bool TryReleaseSoftDeferToDirty(glm::ivec3 coord);
  void RequeueSoftDeferHeld();
  /// GPU pool incremental upload: chunks mutated since last Consume.
  mutable std::unordered_set<glm::ivec3, IVec3Hash> GeometryDirtyChunks;
  /// Snapshot at BeginGpuPassDirtyFrame — shared across opaque+transparent.
  mutable std::unordered_set<glm::ivec3, IVec3Hash> GpuPassDirtyFrame;
  void NoteGeometryDirty(glm::ivec3 chunk_coord);
  /// -1 = no extra horizontal schedule cap (only focus starve applies).
  int MeshScheduleMaxHorizontalDist{-1};
  double MeshSnapshotBudgetMs{6.0};
  double MeshEmergeTotalBudgetMs{25.0};
  /// When MaxHorizontalDist >= 0, allow this many farther schedules/frame.
  int MeshScheduleOverflowPerFrame{0};
  std::function<bool(glm::ivec3)> DeferMeshUntilLit;
  /// A42: true when column visual_obligation == LightRepair (Emerge installs).
  std::function<bool(glm::ivec3)> IsLightRepairRemesh;
  std::function<bool(glm::ivec3)> ChunkResidentFn;
  std::function<void(glm::ivec3)> OnLitPendingNeeded;
  std::function<void(glm::ivec3)> OnSoftDeferHeld;
  std::function<void(glm::ivec3)> OnLitDrawableCommitted;
  std::function<void(glm::ivec3)> OnFirstDrawableCoverage;
  std::function<void(glm::ivec3, uint8_t)> OnBoundaryOverlayPublished;
  mutable std::function<void(glm::ivec3)> OnFaceDebt;
  mutable std::function<void(glm::ivec3)> OnFaceDebtDirty;
  mutable std::function<void(glm::ivec3, uint8_t)> OnFaceDebtMask;
  mutable std::function<void(glm::ivec3)> OnGpuPipelineProgress;
  std::function<void(glm::ivec3)> OnPackedRepresentationSwitch;
  PrepareRenderLightFn PrepareRenderLight;
  // Per-streaming-update-frame memo: HasMissing/FindNearest are called many
  // times during one movement/update cycle.
  mutable uint64_t HoleQueryEpoch{0};
  struct MissingQueryMemo
  {
    uint64_t epoch{0};
    glm::ivec3 center{0};
    int radius{-1};
    bool result{false};
    glm::ivec3 missing_coord{0};
  };
  mutable MissingQueryMemo MissingMemo{};
  struct NearestQueryMemo
  {
    uint64_t epoch{0};
    glm::ivec3 center{0};
    int radius{-1};
    bool found{false};
    glm::ivec3 coord{0};
  };
  mutable NearestQueryMemo NearestMemo{};
  glm::ivec3 LastHoleQueryFocus_{0};
  int PendingLightFocusPressure_{0};
  int VisibleBlackNoTicketPressure_{0};
  int VisibleBlackFocusPressure_{0};
  int LastVisibleBlackFocusPressure_{-1};
  int VbFocusStableFrames_{0};
  int VbFocusBlinkDelta_{0};
  int DirtySortFrameCounter_{0};
  bool EnterFovLitPressure_{false};
  int ColumnLoadedNoMeshPressure_{0};
  int FmDirtyEnqueueReserveN_{0};
  /// I12-D1 / I13-C: FM dirty coords scheduled awaiting GpuFinish (age in
  /// frames).
  std::unordered_map<glm::ivec3, int, IVec3Hash> FmDirtyGpuWatchAge_;
  static constexpr int kFmDirtyGpuWatchMaxAgeFrames = 120;
  int FmDirtyToGpuFinishMatchN_{0};
  int FmDirtyGpuWatchTimeoutDelta_{0};
  int LastGpuFinishWatchRimN_{0};
  WitnessSwapGrace WitnessSwapGrace_{};
  void AgeFmDirtyGpuWatchFrames();
  bool TryConsumeFmDirtyGpuWatch(glm::ivec3 coord);
  int LastFirstMeshScheduleEffectiveCap_{0};
  int LastScheduleLaneFmN_{0};
  int LastScheduleLaneRemeshN_{0};
  int LastScheduleLaneStarveReason_{0};
  bool EnterUnderfeetExitBlocked_{false};
  bool Fz2DeferGated_{true};
  friend struct DeferredRemeshStorage;
  DeferredRemeshRing RemeshDeferredRing_;
  std::unordered_set<glm::ivec3, IVec3Hash> RemeshDeferredSet_;
  /// False at capacity: caller retains its existing Dirty owner.
  void ReconcileMeshReservations(UBlockWorld &world);
  void ReconcileRemeshAfterApply(UBlockWorld &world);
  bool DeferRemeshCoord(const glm::ivec3 &coord);
  void RequeueDeferredRemesh(int max_n);
  bool ShouldLeaveInRemeshUnderPlPressure() const
  {
    return PendingLightFocusPressure_ > 30;
  }
  SharedCpuPoolProviderFn SharedPoolProvider{nullptr};
  void *SharedPoolProviderCtx{nullptr};
};
} // namespace cutum
#endif
