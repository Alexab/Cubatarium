#ifndef WORLDMESHSERVICE_H
#define WORLDMESHSERVICE_H

#include "Core/Memory/MemberCallbackStorage.h"

#include "Core/Settings/RenderSettings.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/CrossInstanceBatch.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "World/Interfaces/IUWorldMeshSink.h"
#include "World/Mesh/Contracts/SectionNoSurfaceProof.h"
#include "World/Mesh/DigSeamQueue.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include <chrono>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>

namespace cutum
{
class PhysicsEditInvalidations;
class PhysicsImmediateBatch;

class UBlockRegistry;
class UBlockWorld;
class IUWorldCameraView;
class IUChunkCull;
class IUChunkMesher;
struct Frustum;
struct PhysicsTelemetry;

/// Owns chunk mesh cache; bridge between World block data and Render meshing.
class UWorldMeshService
{
  friend class UChunkEmergeCoordinator;
public:
  MemberCallbackStorageSnapshot InspectStoredDependencyCallback(bool known) const noexcept;

  UWorldMeshService();

  static std::optional<SectionNoSurfaceProof>
  CaptureNoSurface(const UBlockWorld &world, glm::ivec3 coord,
                   UBlockRegistry &registry,
                   const std::shared_ptr<const BlockDefinitionCatalog> &catalog);

  UChunkMeshCache &GetCache() { return Cache; }
  const UChunkMeshCache &GetCache() const { return Cache; }

  void SetMeshSink(IUWorldMeshSink *sink) { MeshSink = sink; }

  /// When true, edit remesh prefers center Immediate + Dirty ring (GPU store).
  void SetPreferGpuStorePatch(bool enabled) { PreferGpuStorePatch = enabled; }
  bool GetPreferGpuStorePatch() const { return PreferGpuStorePatch; }
  uint64_t GetLastEditImmediateN() const { return LastEditImmediateN; }
  uint64_t GetLastEditDirtyN() const { return LastEditDirtyN; }

  void SetCullBackend(IUChunkCull *cull) { Cache.SetCullBackend(cull); }
  void SetMesherBackend(IUChunkMesher *mesher)
  {
    Cache.SetMesherBackend(mesher);
  }
  double GetLastGpuCullMs() const { return Cache.GetLastGpuCullMs(); }

  void SetRenderSettings(const RenderSettings &settings);
  void SetRenderDistanceChunks(int distance);
  void SetMeshRebuildFocus(glm::ivec3 ground_chunk_coord, int radius_chunks,
                           uint64_t frame_epoch = 0);
  void SetMeshVerticalPriority(int preferred_cy, bool prefer_lower_cy);
  void ClearMeshVerticalPriority();
  void SetMeshForwardBias(float bias_k, glm::vec2 forward_xz);
  void SetDeferMeshUntilLitFn(std::function<bool(glm::ivec3)> fn);
  void SetIsLightRepairRemeshFn(std::function<bool(glm::ivec3)> fn);
  void SetChunkResidentFn(std::function<bool(glm::ivec3)> fn);
  int PruneGhostDirty(UBlockWorld &world, int cap);
  void SetOnLitPendingNeededFn(std::function<void(glm::ivec3)> fn);
  void SetOnSoftDeferHeldFn(std::function<void(glm::ivec3)> fn);
  void SetOnLitDrawableCommittedFn(std::function<void(glm::ivec3)> fn);
  void SetOnFirstDrawableCoverageFn(std::function<void(glm::ivec3)> fn);
  void
  SetOnBoundaryOverlayPublishedFn(std::function<void(glm::ivec3, uint8_t)> fn);
  void SetOnFaceDebtFn(std::function<void(glm::ivec3)> fn);
  void SetOnFaceDebtDirtyFn(std::function<void(glm::ivec3)> fn);
  void SetOnFaceDebtMaskFn(std::function<void(glm::ivec3, uint8_t)> fn);
  void SetOnGpuPipelineProgressFn(std::function<void(glm::ivec3)> fn);
  /// Cruise wall P3: MarkDirty / MarkDirtyPriority notify unfinished cache.
  void SetOnMeshColumnDirtyFn(std::function<void(glm::ivec3)> fn);
  /// P1: debug ownership — log MarkDirtyPriority outside ColumnFlow Contains.
  void SetColumnFlowContainsFn(std::function<bool(glm::ivec2)> fn);
  void SetStarveOutsideFocusMesh(bool starve);
  void SetStarveRemeshForHoles(bool starve);
  void SetStarveRemeshKeepHoriz(int keep_h);
  void SetMeshWorkAdmission(const MeshWorkAdmission &adm);
  const MeshWorkAdmission &GetMeshWorkAdmission() const;
  /// Era47: EnterLitGate GPU quiesce drain (PreferKick-only RAA, no Normal
  /// throttle).
  void SetEnterGpuQuiesceDrain(bool active);
  bool IsEnterGpuQuiesceDrain() const;
  void SetEnterLitQuiesce(bool active);
  bool IsEnterLitQuiesce() const;
  void HoldEnterTerminal(glm::ivec3 chunk_coord);
  void ClearEnterTerminalHeld();
  bool IsEnterTerminalHeld(glm::ivec3 chunk_coord) const;
  size_t GetEnterTerminalHeldCount() const;
  void SyncEnterGateDoneColumns(const std::vector<glm::ivec2> &done_cols);
  size_t GetEnterGateDoneColumnCount() const;
  void SetEnterVoidTelemLitReadyFn(std::function<bool(glm::ivec2)> fn);
  int PruneEnterPhantomDirty(const UBlockWorld &world);
  uint64_t GetEnterPhantomDirtyPrunedTotal() const;
  /// Consume one Dirty-admit slot for FirstMesh/Held/neighbor (false = deny).
  bool TryConsumeDirtyAdmit();
  int DropRemeshDirtyBeyondRadius(glm::ivec3 center_chunk, int keep_radius,
                                  int keep_cy = kNoChunkSlice,
                                  bool remesh_only = false);
  int DropFarFirstMeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                        int keep_radius,
                                        int keep_cy = kNoChunkSlice);
  int ParkDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                      int radius_chunks);
  void SetSyncHoleFillRadius(int radius_chunks);
  void SetMaxOutsideFocusMeshPerFrame(int count);
  void SetMaxRearFocusMeshPerFrame(int count);
  void SetMeshScheduleMaxHorizontalDist(int radius_chunks);
  void SetMeshScheduleOverflowPerFrame(int count);
  void SetMeshSnapshotBudgetMs(double ms);
  void SetMeshEmergeTotalBudgetMs(double ms);
  double GetMeshEmergeTotalBudgetMs() const;
  void SetAltitudeCullState(float altitude_above_terrain, int threshold_blocks);

  void MarkDirty(glm::ivec3 chunk_coord);
  void MarkDirty(glm::ivec3 chunk_coord, MeshRevisionBumpReason reason);
  void MarkDirtyPriority(glm::ivec3 chunk_coord);
  void MarkDirtyPriority(glm::ivec3 chunk_coord, MeshRevisionBumpReason reason);
  void RequeueDirtyPriority(glm::ivec3 chunk_coord,
                            MeshRevisionBumpReason reason);
  void QueueMeshDependencyInvalidations(
      const UBlockWorld &world,
      const std::vector<glm::ivec3> &changed_input_chunks,
      const char *cause = nullptr);
  void QueueMeshDependencyInvalidationsForChunk(const UBlockWorld &world,
                                                glm::ivec3 changed_input_chunk,
                                                const char *cause = nullptr);
  void QueueMeshDependencyInvalidation(glm::ivec3 dependent_chunk);
  void QueueMeshDependencyInvalidation(glm::ivec3 dependent_chunk,
                                       MeshRevisionBumpReason reason);
  void QueueStaleLightRemesh(glm::ivec3 chunk_coord);
  int GetLastMeshDependencyQueuedN() const
  {
    return Cache.GetLastMeshDependencyQueuedN();
  }
  int GetLastMeshDependencyAppliedN() const
  {
    return Cache.GetLastMeshDependencyAppliedN();
  }
  int GetMeshDependencyInvalidationBacklogN() const
  {
    return Cache.GetMeshDependencyInvalidationBacklogN();
  }
  void PrefetchMeshCapture(const UBlockWorld &world, glm::ivec3 chunk_coord);
  bool IsWorkerCaptureEnabled() const noexcept;
  static int GetReadbackRingDepth() noexcept;
  void PumpCaptureWorkerCommits();
  void PrefetchMeshCaptureBand(const UBlockWorld &world,
                               glm::ivec3 ground_chunk_coord, int min_y,
                               int max_y);
  void RequestRemeshAfterApply(glm::ivec3 chunk_coord);
  size_t GetRemeshAfterApplyCount() const;
  bool IsRemeshAfterApplyPending(glm::ivec3 chunk_coord) const;
  bool FindFirstDirtyInHorizontalRadius(glm::ivec3 center_chunk,
                                        int radius_chunks,
                                        glm::ivec3 &out_coord) const;
  /// Invalidate fluid surface column cache when this block or a neighbor is
  /// liquid.
  void NotifyFluidSurfaceDirtyAtBlock(const UBlockWorld &world,
                                      UBlockRegistry *registry,
                                      glm::ivec3 block_pos);
  void InvalidateFluidSurfaceForColumn(glm::ivec3 ground_chunk_coord,
                                       bool include_neighbors = true);
  void MarkAllDirtyFromWorld(const UBlockWorld &world);
  void RemoveChunk(glm::ivec3 chunk_coord);
  void RemoveColumn(glm::ivec3 ground_coord, int min_cy, int max_cy);
  void MarkColumnMeshDirty(int world_x, int world_z, int min_y, int max_y);
  void MarkTerrainChunkMeshDirty(glm::ivec3 ground_chunk_coord, int min_y,
                                 int max_y);
  void
  MarkTerrainChunkMeshDirtySeamed(glm::ivec3 ground_chunk_coord, int min_y,
                                  int max_y,
                                  bool include_horizontal_neighbors = true);
  void MarkTerrainChunkMeshDirtySeamed(glm::ivec3 ground_chunk_coord, int min_y,
                                       int max_y,
                                       bool include_horizontal_neighbors,
                                       MeshRevisionBumpReason reason);
  void MarkTerrainChunkMeshDirtyPriority(glm::ivec3 ground_chunk_coord,
                                         int min_y, int max_y);
  void MarkTerrainChunkMeshDirtySeamedPriority(
      glm::ivec3 ground_chunk_coord, int min_y, int max_y,
      bool include_horizontal_neighbors = true);
  void MarkTerrainChunkMeshDirtySeamedPriority(
      glm::ivec3 ground_chunk_coord, int min_y, int max_y,
      bool include_horizontal_neighbors, MeshRevisionBumpReason reason);
  /// Dirty only solid slices in [min_y,max_y] that fail column-ready / not
  /// in-flight.
  int MarkMissingSlicesDirtyPriority(const UBlockWorld &world,
                                     glm::ivec3 ground_chunk_coord, int min_y,
                                     int max_y);
  /// Enqueue missing solid slices below placed block for post-place DigSeam.
  int EnqueueColumnMissingDigSeamBelow(const UBlockWorld &world,
                                       glm::ivec3 block_pos,
                                       int max_enqueue,
                                       int min_world_y);

  void RebuildAll(UBlockWorld &world, UBlockRegistry &registry);
  void RebuildDirtyChunks(UBlockWorld &world, UBlockRegistry &registry,
                          int max_drain_per_frame, int max_schedule_per_frame);
  MeshRebuildTickStats RebuildDirtyChunksWithStats(
      UBlockWorld &world, UBlockRegistry &registry, int max_drain_per_frame,
      int max_schedule_per_frame, bool force_sync = false,
      int max_sync_rebuild = -1, double max_sync_ms = 6.0,
      bool skip_gpu_consume = false);
  int ConsumeGpuApplyBacklog(UBlockWorld &world, UBlockRegistry &registry,
                             int max_drain, int gpu_max, double gpu_budget_ms);
  UChunkMeshCache::AsyncDrainStats DrainAsyncMeshResults(UBlockWorld &world, UBlockRegistry &registry,
                             int max_per_frame, bool idle_progress = false);
  void RebuildChunkImmediate(const UBlockWorld &world, UBlockRegistry &registry,
                             glm::ivec3 chunk_coord);
  /// Invalidate inflight/async apply for edit neighborhood (face neighbors).
  void InvalidateEditMeshNeighborhood(
      const std::vector<glm::ivec3> &block_positions,
      PhysicsEditInvalidations *batch = nullptr);
  void ResetImmediateMeshStats();
  void BeginHoleQueryFrame(glm::ivec3 focus_ground_chunk);
  void SetPendingLightFocusPressure(int n);
  void SetVisibleBlackNoTicketPressure(int n);
  void SetVisibleBlackFocusPressure(int n);
  void SetEnterFovLitPressure(bool v);
  void SetColumnLoadedNoMeshPressure(int n);
  void SetEnterUnderfeetExitBlocked(bool v);
  void SetFmDirtyEnqueueReserve(int n);
  void SetFz2DeferGated(bool v);
  double GetLastMeshImmediateMs() const;
  int GetLastMeshImmediateCount() const;
  void WaitForAsyncMeshIdle();
  bool WaitForAsyncMeshIdleFor(std::chrono::milliseconds timeout);
  void CancelAsyncMeshWork();
  void CancelAsyncInFlightKeepDirty();
  void CancelAsyncInFlightKeepDirty(glm::ivec3 focus_ground_chunk,
                                    int keep_horiz_lease);
  void CancelInFlightOutsideHorizontalRadius(glm::ivec3 focus_ground_chunk,
                                             int radius_chunks,
                                             int keep_horiz_lease = 1);

  bool HasPendingDirty() const;
  bool HasDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                      int radius_chunks) const;
  int CountDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                       int radius_chunks) const;
  int GetLastFocusDirtyReconcileDelta() const;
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
  size_t GetDirtyCount() const;
  void ReserveDirtyCapacity(size_t n);
  int MaybeDropFarthestDirty(glm::ivec3 focus_ground_chunk, size_t soft_cap,
                             int min_keep_horiz = 1);
  int GetAsyncInFlightCount() const;
  size_t GetMeshCompletedSize() const;
  size_t GetMeshCompletedCapacity() const;
  uint64_t GetMeshCompletedDiscardedOverflow() const;
  void SetMeshCompletedCapacity(size_t cap);
  uint64_t GetMeshDiscardedLateCount() const;
  uint64_t GetMeshDiscardedLateEpochCount() const;
  uint64_t GetMeshDiscardedLateJobMismatchCount() const;
  uint64_t GetMeshApplyStaleCount() const;
  uint64_t GetMeshApplyStaleVisualCount() const;
  uint64_t GetMeshApplyStaleGeomCount() const;
  uint64_t GetMeshApplyStaleLightCount() const;
  uint64_t GetMeshApplyStaleCatalogCount() const;
  uint64_t GetMeshApplyStaleStampInvalidCount() const;
  uint64_t GetMeshApplyStaleRevCount() const;
  uint64_t GetMeshApplySupersededCount() const;
  uint64_t GetMeshApplyDropNoActiveCount() const;
  uint64_t GetMeshReplaceHoleAvoidedCount() const;
  uint64_t GetPubRejectLightInvalidCount() const;
  uint64_t GetPubRejectSourceMismatchCount() const;
  uint64_t GetPubRejectOtherCount() const;
  uint64_t GetPubAcceptFirstPublishCount() const;
  uint64_t GetPriorLitHoldCount() const;
  int GetPriorLitHoldAgeMax() const;
  uint64_t GetSoftDeferEmptyPublishAvoidedCount() const;
  size_t GetPendingGpuAppliesCount() const;
  size_t GetPendingGpuQueuedCount() const;
  size_t GetPendingGpuKickedCount() const;
  int GetLastGpuKickN() const;
  int GetLastGpuKickDebtForcedN() const;
  const std::string &GetLastGpuKickDeferReason() const;
  int GetLastGpuFinishN() const;
  int GetLastGpuFinishNotReadyN() const;
  int CountPendingGpuAppliesInHorizontalRadius(glm::ivec3 center_ground_chunk,
                                               int radius_chunks) const;
  int DrainPendingGpuMeshes(UBlockWorld &world, UBlockRegistry &registry,
                            int max_count, double budget_ms);
  double GetLastFlatRebuildMs() const;
  double GetLastMeshSyncMs() const;
  double GetLastMeshSnapshotMs() const;
  const MeshSnapshotDeferStats &GetLastMeshSnapshotDeferStats() const
  {
    return Cache.GetLastMeshSnapshotDeferStats();
  }
  double GetLastMeshDirtyTickMs() const;
  double GetLastMeshDirtyPrePruneMs() const;
  double GetLastMeshDirtyPruneMs() const;
  int GetLastMeshDirtyPruneN() const;
  double GetLastMeshDirtySortMs() const;
  double GetLastMeshDirtyDrainMs() const;
  int GetLastMeshDirtyDrainN() const;
  double GetLastMeshDirtyScheduleMs() const;
  int GetLastMeshDirtyScheduleOkN() const;
  int GetLastMeshDirtyScheduleOkFmN() const;
  int GetLastMeshDirtyScheduleOkRemeshN() const;
  int GetLastFirstMeshScheduleEffectiveCap() const;
  int GetLastScheduleLaneStarveReason() const;
  int GetLastMeshDirtyScheduleSkipN() const;
  int GetLastMeshDirtyScheduleSkipPipelineN() const;
  int GetLastMeshDirtyScheduleSkipSnapshotN() const;
  int GetLastMeshDirtyScheduleSkipSoftDeferN() const;
  int GetLastMeshDirtyScheduleSkipLockedN() const;
  int GetLastMeshDirtyScheduleSkipOrphanN() const;
  int GetLastMeshDirtyScheduleSkipRemeshStarveN() const;
  int GetLastMeshDirtyScheduleSkipOtherN() const;
  int GetLastMeshDirtyScheduleSkipOutsideFocusFmN() const;
  int GetLastFmConsumerStarvedActive() const;
  uint64_t GetFreeChunkLiveN() const;
  double GetLastMeshDirtyGpuMs() const;
  int GetLastMeshDirtyGpuN() const;
  double GetLastMeshDirtySyncMs() const;
  int GetLastMeshDirtySyncN() const;
  double GetLastMeshGpuKickMs() const;
  double GetLastMeshGpuFinishMs() const;
  double GetLastMeshAsyncDrainMs() const;
  int GetLastMeshCaptureStoreHitN() const;
  int GetLastMeshCaptureStoreMissN() const;
  int GetLastMeshPendingCaptureN() const;
  int GetLastMeshScheduleRetryAfterCaptureN() const;
  void ResetFrameCaptureRetryTelemetry();
  int GetLastMeshWorkerInflightN() const;
  int GetLastMeshPendingCaptureReadyN() const;
  int GetLastMeshPendingCaptureStaleN() const;
  int GetLastMeshPendingCaptureMaxAge() const;
  int GetPendingCaptureCount() const;
  int GetLastMeshDegradedCaptureN() const;
  int GetLastDirtyTouchN() const;
  int GetLastDirtyRevisitSameN() const;
  int GetLastDirtyFmN() const;
  int GetLiveDirtyFirstMeshCount() const;
  int GetLastDirtyRemeshN() const;
  size_t GetGreedyCacheSize() const;
  bool HasGreedyMesh(glm::ivec3 chunk_coord) const;
  /// True only when cache has GPU quads or non-empty CPU batches (not empty
  /// placeholder entries that SoftDefer treated as "has mesh").
  bool HasDrawableGreedyMesh(glm::ivec3 chunk_coord) const;
  /// R06 R2: sticky BoundaryOverlay on last-applied greedy mesh.
  bool HasActiveBoundaryOverlay(glm::ivec3 chunk_coord) const;
  bool HasActiveBoundaryOverlayFace(glm::ivec3 chunk_coord, int face) const;
  bool HasMeshSatisfyingColumnReady(glm::ivec3 chunk_coord) const;
  /// True when a resident slice has unpublished geometry/coverage work or
  /// unresolved face coverage for the same incarnation.
  bool HasGeometryPublicationDebt(glm::ivec3 chunk_coord,
                                  uint64_t incarnation) const;
  /// True when a new mesh publication can make progress without waiting for a
  /// boundary-face repair owner. Active face debt may be backed by a published
  /// boundary overlay and is handled by ChunkEmergeCoordinator's face-debt
  /// queue; callers must not repeatedly mint geometry revisions for it.
  bool HasScreenRayRepairableGeometryDebt(glm::ivec3 chunk_coord,
                                          uint64_t incarnation) const;
  size_t GetSoftDeferHeldCount() const;
  /// Era24: SoftDeferHeld membership for Hide⇒Ticket ownership.
  bool IsSoftDeferHeld(glm::ivec3 chunk_coord) const;
  /// Era22 I-S2: SoftDeferHeld slice in column (xz) for repair-progress
  /// honesty.
  bool HasSoftDeferHeldInColumn(glm::ivec2 ground_xz) const;
  bool IsGpuExtractInFlight(glm::ivec3 chunk_coord) const;
  /// Queued in PendingGpuApplies — orphaned GpuExtractInFlight alone is not.
  bool IsPendingGpuApply(glm::ivec3 chunk_coord) const;
  void SetWitnessSwapGrace(glm::ivec2 prior_xz, int frames);
  void TickWitnessSwapGrace();
  bool IsPendingGpuQueued(glm::ivec3 chunk_coord) const;
  bool IsPendingGpuKickedOrDispatched(glm::ivec3 chunk_coord) const;
  bool PreferKickPendingGpuQueued(glm::ivec3 chunk_coord);
  bool DropQueuedPendingGpuApply(glm::ivec3 chunk_coord);
  bool ChunkHasStaleDarkFaces(glm::ivec3 chunk_coord,
                              const UBlockWorld &world) const;
  void FillLitApplyMeshProbe(glm::ivec3 chunk_coord,
                             UChunkMeshCache::LitApplyMeshProbe &out) const;
  bool ChunkHasLitDrawableFace(glm::ivec3 chunk_coord) const;
  bool IsChunkMeshDirty(glm::ivec3 chunk_coord) const;
  uint64_t GetChunkMeshRevision(glm::ivec3 chunk_coord) const;
  bool HasInflightMeshBuild(glm::ivec3 chunk_coord) const;
  uint64_t GetInflightSourceRevision(glm::ivec3 chunk_coord) const;
  bool HasMissingGreedyMeshInHorizontalRadius(
      const UBlockWorld &world, glm::ivec3 center_ground_chunk,
      int radius_chunks, glm::ivec3 *missing_coord_out = nullptr,
      bool *memo_hit_out = nullptr) const;
  bool FindNearestMissingGreedyMesh(const UBlockWorld &world,
                                    glm::ivec3 center_ground_chunk,
                                    int radius_chunks,
                                    glm::ivec3 &out_coord) const;
  /// Track nearest sticky miss for moving Immediate escape (F3).
  void UpdateStickyNearestHole(glm::ivec3 coord, bool alive);
  int GetStickyNearestHoleFrames() const { return StickyNearestHoleFrames; }
  glm::ivec3 GetStickyNearestHoleCoord() const
  {
    return StickyNearestHoleCoord;
  }
  const MeshRebuildTickStats &GetLastRebuildTickStats() const;
  uint64_t GetMeshRevision() const;
  uint64_t GetCullRevision() const;
  size_t GetGreedyVertexCount() const;
  size_t GetInstanceCount() const;

  void UpdateVisibleInstances(const Frustum &frustum,
                              const glm::mat4 &view_proj,
                              const glm::vec3 &camera_pos);
  void WarmupVisibleListFromViewProj(const glm::mat4 &view_proj,
                                     const glm::vec3 &camera_pos);

  const std::vector<FaceInstance> &
  PrepareFaceInstances(UBlockWorld &world, UBlockRegistry &registry,
                       const std::shared_ptr<IUWorldCameraView> &camera,
                       int max_drain_per_frame = 8,
                       int max_schedule_per_frame = 8);

  const std::vector<GreedyMeshBatch> &
  GetGreedyRenderBatches(UBlockWorld &world, UBlockRegistry &registry,
                         const std::shared_ptr<IUWorldCameraView> &camera);

  struct GreedyDrawSnapshot
  {
    const UChunkMeshCache &cache;
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs;
    const std::vector<GreedyBatchRef> &transparentRefs;
    const std::vector<CrossInstanceBatch> &crossBatches;
    uint64_t meshRevision{0};
    uint64_t cullRevision{0};
  };
  GreedyDrawSnapshot
  PrepareGreedyDraw(UBlockWorld &world, UBlockRegistry &registry,
                    const std::shared_ptr<IUWorldCameraView> &camera);

  void MarkBlockChunkDirtyFromEdit(
      UBlockWorld &block_world, UBlockRegistry *registry, glm::ivec3 block_pos,
      std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks,
      bool sync_neighbor_chunks = false, bool sync_light_ring = false,
      PhysicsImmediateBatch *batch = nullptr);
  void MarkBlocksChunkDirtyBatchFromEdit(
      UBlockWorld &block_world, UBlockRegistry *registry,
      const std::vector<glm::ivec3> &block_positions,
      std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks,
      bool sync_neighbor_chunks = false, bool sync_light_ring = false,
      bool collect_break_diag = false, PhysicsTelemetry *break_tele = nullptr,
      PhysicsImmediateBatch *batch = nullptr);
  void MarkChunksContainingBlockIds(const UBlockWorld &block_world,
                                    const std::vector<BlockId> &block_ids);

  /// DigSeam: P2-demoted face Immediate → guaranteed remesh (manual 215711
  /// X-ray).
  void EnqueueDigSeam(glm::ivec3 chunk_coord);
  size_t GetDigSeamPendingCount() const { return DigSeam.Size(); }
  int GetLastDigSeamRemeshN() const { return LastDigSeamRemeshN; }
  int GetLastDigSeamPendingN() const { return LastDigSeamPendingN; }
  void TickDigSeamDrain(UBlockWorld &block_world, UBlockRegistry &registry,
                        const PhysicsTelemetry *frame_tele);

  const std::vector<CrossInstanceBatch> &
  GetCrossRenderBatches(UBlockWorld &world, UBlockRegistry &registry,
                        const std::shared_ptr<IUWorldCameraView> &camera);

  void GetGpuAllocationCounters(size_t &freeSlots, size_t &boundSlots,
                                size_t &maxSlots, uint64_t &stagingFailures);

private:
  auto MakeStoredUWorldMeshService0();

  void NotifyChunkBlocksChanged(glm::ivec3 chunk_coord);
  void NotifyChunkUnloaded(glm::ivec3 chunk_coord);

  UChunkMeshCache Cache;
  IUWorldMeshSink *MeshSink{nullptr};
  bool PreferGpuStorePatch{false};
  uint64_t LastEditImmediateN{0};
  uint64_t LastEditDirtyN{0};
  glm::ivec3 StickyNearestHoleCoord{0};
  int StickyNearestHoleFrames{0};

  DigSeamQueue DigSeam;
  int LastDigSeamRemeshN{0};
  int LastDigSeamPendingN{0};
  std::function<void(glm::ivec3)> OnMeshColumnDirtyFn;
  std::function<bool(glm::ivec2)> ColumnFlowContainsFn;
};

} // namespace cutum

#endif
