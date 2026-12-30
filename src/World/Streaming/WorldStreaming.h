#ifndef WORLDSTREAMING_H
#define WORLDSTREAMING_H

#include "Core/Memory/MemberCallbackStorage.h"

#include "Core/Memory/NameStorageSource.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkLoadScheduler.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/ChunkStreamer.h"
#include "World/Chunks/StreamingAltitudePolicy.h"
#include "World/Math/GridMath.h"
#include "World/Physics/ChunkPhysicsSeed.h"
#include "World/Streaming/MemoryBudgetController.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/RingReadinessBudget.h"
#include "World/Streaming/CooperativeTerrainHandoffSource.h"
#include "World/Streaming/TerrainAdmittedUnionSource.h"
#include "World/Streaming/ColumnCoarseProducerBound.h"
#include "World/Streaming/ColumnRetentionOwnerSource.h"
#include "World/Streaming/ColumnRelightProducerSource.h"
#include "World/Streaming/ColumnRetrySampleSource.h"
#include "World/Streaming/ColumnRetryLeaseBound.h"
#include "World/Streaming/StandingReadinessSample.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/StreamingPressure.h"
#include "World/View/FogRangeSmoother.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include <chrono>
#include <climits>
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <list>
#include <optional>
#include <glm/glm.hpp>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{
class UColumnFlowExecutor;

class UWorld;
struct WorldEarlyFluidMedium;
struct RelightJobSpec;
struct ColumnRetryProducerBound;
struct FastGenerationExitObservation;
class UCore;
class UWorldMeshService;
class UChunkEmergeCoordinator;
struct ProceduralSettings;
struct RenderSettings;

class UWorldStreaming
{
public:
  /// For the last save of a session. Returns the number of columns served.
  int ServeAllTerrainShoreSeals(UWorld &world);
  /// Background save only. True means one column was served; yield this tick.
  bool ServeNextTerrainShoreSealForSave(UWorld &world);
  void NoteTerrainLifecycleTransition() noexcept {if(TerrainLifecycleRevision!=UINT64_MAX)++TerrainLifecycleRevision;}
  CooperativeTerrainHandoffSource ReadCooperativeTerrainHandoffSource(const UWorld &world) const noexcept;
  bool IsCooperativeTerrainHandoffSourceCurrent(const UWorld &world,const CooperativeTerrainHandoffSource &source) const noexcept;
  TerrainAdmittedUnionSource ReadTerrainAdmittedUnionSource(const UWorld &world) const noexcept;
  bool IsTerrainAdmittedUnionSourceCurrent(const UWorld &world,const TerrainAdmittedUnionSource &source) const noexcept;
  MemberCallbackStorageSnapshot InspectStoredCallbacks(UWorld &world,bool known) const noexcept;

  UWorldStreaming();
  ~UWorldStreaming();

  void EnsureStreamer(class UBlockWorld &blockWorld,
                      class UBlockRegistry &registry, uint32_t seed,
                      const ProceduralSettings &settings);
  bool HasStreamer() const { return Streamer != nullptr; }
  RequiredLightScan &GetRequiredLightScan() { return RequiredLightInputs; }
  UChunkStreamer *GetStreamer() { return Streamer.get(); }
  const UChunkStreamer *GetStreamer() const { return Streamer.get(); }
  int GetColumnWorkRetentionRadius(const UWorld &world, glm::ivec3 focus) const;
  bool HasColumnWorkRetentionOwner(const UWorld &world, glm::ivec2 column,
                                   glm::ivec3 focus, int radius) const;
  ColumnRelightProducerSource ReadColumnRelightProducerSource(const UWorld &world) const noexcept;
  bool IsColumnRelightProducerSourceCurrent(const UWorld &world,const ColumnRelightProducerSource &source) const noexcept;
  ColumnRetentionOwnerSource ReadColumnRetentionOwnerSource(const UWorld &world,glm::ivec2 column,
      glm::ivec3 focus,int radius) const noexcept;
  bool IsColumnRetentionOwnerSourceCurrent(const UWorld &world,glm::ivec2 column,glm::ivec3 focus,
      int radius,const ColumnRetentionOwnerSource &source) const noexcept;
  ColumnCoarseProducerBound ReadColumnCoarseProducerBound(const UWorld &world,glm::ivec2 column,glm::ivec3 focus,int radius) const noexcept;
  bool IsColumnCoarseProducerBoundCurrent(const UWorld &world,glm::ivec2 column,glm::ivec3 focus,int radius,const ColumnCoarseProducerBound &source) const noexcept;
  ColumnRetrySampleSource ReadColumnRetrySampleSource(const UWorld &world,uint64_t job_id,
      glm::ivec3 focus,int radius) const noexcept;
  bool IsColumnRetrySampleSourceCurrent(const UWorld &world,uint64_t job_id,glm::ivec3 focus,int radius,
      const ColumnRetrySampleSource &source) const noexcept;
  ColumnRetryLeaseBound ReadColumnRetryLeaseBound(const UWorld &world, uint64_t job_id,
      glm::ivec3 focus, int radius, std::optional<uint64_t> index = {}) const noexcept;
  bool IsColumnRetryLeaseBoundCurrent(const UWorld &world, uint64_t job_id,
      glm::ivec3 focus, int radius, const ColumnRetryLeaseBound &source) const noexcept;
  ColumnRetryProducerBound ReadColumnRetryProducerBound(const UWorld &world, uint64_t job_id,
      glm::ivec3 focus, int radius, std::optional<uint64_t> index = {}) const noexcept;
  bool IsColumnRetryProducerBoundCurrent(const UWorld &world, uint64_t job_id,
      glm::ivec3 focus, int radius, const ColumnRetryProducerBound &source) const noexcept;
  UChunkGenerationRegistry &GetChunkGenTokens() { return ChunkGenTokens; }
  const UChunkGenerationRegistry &GetChunkGenTokens() const
  {
    return ChunkGenTokens;
  }

  void SetRenderDistance(int distance);
  void SetStreamingEnabled(bool enabled) { if(StreamingEnabled!=enabled)NoteTerrainLifecycleTransition();StreamingEnabled = enabled; }
  bool IsStreamingEnabled() const { return StreamingEnabled; }

  void InitStreamerCallbacks(UWorld &world);
  void RefreshStreamerSettings(const ProceduralSettings &settings,
                               int maxLoadOpsPerFrame,
                               int maxUnloadOpsPerFrame);

  void UpdateStreaming(UWorld &world, UWorldMeshService &meshService,
                       const RenderSettings &render, int renderDistanceChunks,
                       int &effectiveRenderDistance,
                       float &effectiveFogStartRatio,
                       StreamingAltitudePolicyParams &altitudeParams,
                       glm::vec3 &lastCameraPosition, float &lastMovementSpeed,
                       glm::vec2 &lastMovementDirXz);

  void TickAsyncChunkSystems(UWorld &world);
  void TickMeshEmerge(UWorld &world);
  void TickStreamingPhase(UWorld &world, WorldEarlyFluidMedium fluidMedium);
  void QueueLoadedTerrainPhysics(UWorld &world, glm::ivec3 column,
                                 int highest_disk_cy);
  void QuiesceBackgroundWork(UWorld &world,
                             std::chrono::milliseconds async_io_timeout =
                                 std::chrono::milliseconds(2000));
  /// Cancel old generation and poll retirement without waiting on a worker.
  /// Keep the old world and its producers owned until this returns true.
  bool TryRetireTerrainWorkForWorldReplace();
  void PauseChunkGeneration(
      std::chrono::milliseconds worker_wait = std::chrono::milliseconds(10000));
  /// Cancel queued gen + bump tokens without waiting for in-flight populate.
  void CancelChunkGeneration(const char *reason = "cancelled_all");
  /// Normal teardown joins the pool while its token and catalog owners are live.
  void StopChunkGenerationAndJoin() noexcept;
  /// Process exit: cancel gen, brief wait, then drop or leak workers so
  /// Join never blocks forever on late ChunkPopulate/carve.
  void AbandonWorkersForProcessExit(
      std::chrono::milliseconds timeout = std::chrono::milliseconds(250),
      FastGenerationExitObservation *observation = nullptr);
  void ResumeStreamerAfterQuiesce();

  UChunkEmergeCoordinator &GetEmergeCoordinator() { return *EmergeCoordinator; }
  const UChunkEmergeCoordinator &GetEmergeCoordinator() const
  {
    return *EmergeCoordinator;
  }
  UColumnFlowExecutor &GetColumnFlowExecutor() { return *ColumnFlowExecutor; }
  const UColumnFlowExecutor &GetColumnFlowExecutor() const
  {
    return *ColumnFlowExecutor;
  }
  int GetEffectiveLitRingOrBaseline(
      int baseline = kVisualStageLitDrawableHoriz) const
  {
    return EffectiveLitRingFromOutputs(LastRingReadiness_, baseline);
  }
  void ResetRuntimeState();
  UChunkLoadScheduler *GetChunkScheduler() { return ChunkScheduler.get(); }
  const UChunkLoadScheduler *GetChunkScheduler() const
  {
    return ChunkScheduler.get();
  }
  bool IsChunkSchedulerReplacementPending() const { return ChunkSchedulerReplacementPending; }

  void EnsureCollisionChunks(const glm::ivec3 &feetBlock,
                             const glm::vec3 &forward);

  void ResetFrameTiming();
  double GetFrameStreamingGenMs() const { return FrameStreamingGenMs; }
  double GetFrameStreamingIoMs() const { return FrameStreamingIoMs; }
  const StreamingFrameStats *GetLastFrameStats() const;

  void SetStreamerMaxLoadOpsPerFrame(int value);

  void WarmupSpawnAreaForEnterGame(UWorld &world);
  void PrepareEnterGameSession(UWorld &world);
  void LogWorldMemoryPhase(const UWorld &world, const char *phase,
                           bool log_relight_census = false) const;

  void MarkPersistedColumnsFromWorld();

  const StreamingPressureCaps &GetLastPressureCaps() const
  {
    return LastPressureCaps;
  }

private:
  std::optional<bool> QueryColumnRetryOwnerCell(ColumnRetryOwnerCell cell,const UWorld &world,
      const RelightJobSpec &job,glm::ivec3 focus,int radius) const noexcept;
  bool CanRetireTerrainRetry(const UWorld &world,const RelightJobSpec &job,glm::ivec3 focus,int radius) const noexcept;
  std::optional<bool> QueryColumnRetentionOwnerCell(ColumnRetentionOwnerCell cell,const UWorld &world,
      glm::ivec2 column,glm::ivec3 focus,int radius) const noexcept;
  friend struct CooperativeTerrainLifecycleSourceProbe;
  friend struct WorldOwnedStorageInspector;
  friend struct TerrainQueueStorage;
  friend struct ColumnSweepDomain;
  friend struct CooperativeTerrainInputSourceProbe;
  friend struct FocusRepairLifecycleCases;
  uint64_t TerrainLifecycleRevision{1};
  NameStorageEnvelope AppendTerrainStorageCensus(const UWorld &world, glm::ivec3 focus,
      std::ostream &out,
      std::unordered_set<const SectionLightVolume *> *padded_owners = nullptr) const;
  std::optional<std::size_t> RefreshTerrainAdmission(UWorld &world);
  bool LoggedActiveSaveMemory{false};
  auto MakeStoredInitChunkScheduler0(UWorld &world);
  auto MakeStoredInitStreamerCallbacks0(UWorld &world);
  auto MakeStoredInitStreamerCallbacks1(UWorld &world);
  auto MakeStoredInitStreamerCallbacks2(UWorld &world);
  auto MakeStoredInitStreamerCallbacks3(UWorld &world);
  auto MakeStoredInitStreamerCallbacks4(UWorld &world);
  auto MakeStoredInitStreamerCallbacks5(UWorld &world);
  auto MakeStoredInitStreamerCallbacks6(UWorld &world);
  auto MakeStoredInitStreamerCallbacks7(UWorld &world);
  auto MakeStoredInitStreamerCallbacks8(UWorld &world);
  auto MakeStoredInitStreamerCallbacks9(UWorld &world);
  auto MakeStoredInitStreamerCallbacks10(UWorld &world);

  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct StreamingSchedulerReinitProbe;
  friend struct CallbackRootSourceProbe;
  struct RecordRetirementResult
  {
    std::optional<uint64_t> deferred_prewrite_upper;
    std::optional<uint64_t> deferred_post_sweep_upper;
    bool deferred_history_completed{false};
    std::optional<uint64_t> marker_prewrite_upper;
    std::optional<uint64_t> marker_post_sweep_upper;
    bool marker_history_completed{false};
    size_t visited{0};
    size_t retired{0};
    size_t deferred_visited{0};
    size_t retry_visited{0};
    size_t retry_retired{0};
    size_t marker_visited{0};
    size_t deferred_limit{0};
    size_t related_limit{0};
  };
  RecordRetirementResult RetireUnownedColumnRecords(
      UWorld &world, UColumnFlowExecutor &flow, glm::ivec3 center,
      int retention_radius, size_t budget, bool limit_history = false);
  RequiredLightScan RequiredLightInputs;
  void RecordGpuAllocationTelemetry(UWorld &world);
  bool PrepareChunkScheduler(UWorld &world);
  bool InitChunkScheduler(UWorld &world);
  void RetryChunkSchedulerReplacement(UWorld &world);
  void QueueTerrainShoreSeal(glm::ivec3 column, bool needs_intra);
  /// Places the barriers of a queued column now. A column must not reach the
  /// disk without them: loading never seals, it may hold the player's work.
  bool ServeTerrainShoreSeal(UWorld &world, glm::ivec3 column, bool near_column);
  void QueueTerrainPhysicsSeed(glm::ivec3 section);
  struct TerrainPhysicsSeedPass
  {
    int Sections;
    ChunkPhysicsSeedBudgets Budgets;
    std::chrono::high_resolution_clock::time_point Deadline;
  };
  void DrainTerrainPhysicsSeeds(UWorld &world, glm::ivec3 focus, int focus_radius,
                                const TerrainPhysicsSeedPass &near_pass,
                                const TerrainPhysicsSeedPass &far_pass);
  void PublishFluidSealMutations(UWorld &world,
                                 std::vector<glm::ivec3> changed_chunks,
                                 bool near_column);
  void RefreshStreamingPressure(
      UWorld &world, std::chrono::high_resolution_clock::time_point stream_t0,
      double stream_budget_ms);

  std::unique_ptr<UChunkStreamer> Streamer;
  std::unique_ptr<UChunkEmergeCoordinator> EmergeCoordinator;
  std::unique_ptr<UColumnFlowExecutor> ColumnFlowExecutor;
  RingReadinessOutputs LastRingReadiness_{};
  struct FStreamingRuntimeState
  {
    uint64_t SchedulerBudgetSkipFrames{0};
    int IngressStallFrames{0};
    int EnterPostLitFrames{999};
    int PeriodsSinceWitnessRetarget{999};
    int LastWitnessVbNoTicket{0};
    int StopVbBudgetFrames{0};
    int VisDebtCd{0};
    int CachedVisDebt{0};

    void Reset() { *this = {}; }
  } RuntimeState_{};
  // Tokens outlive the scheduler and every cancellation callback it owns.
  UChunkGenerationRegistry ChunkGenTokens;
  std::unique_ptr<UPipelineChunkPopulator> ChunkPopulator;
  std::unique_ptr<UChunkLoadScheduler> ChunkScheduler;
  bool ChunkSchedulerReplacementPending{false};
  bool ChunkGenerationWorldRetirementPending{false};
  bool StreamingEnabled{true};
  double FrameStreamingGenMs{0.0};
  double FrameStreamingIoMs{0.0};
  std::list<DeferredPhysicsSeed> DeferredPhysicsSeedQueue;
  std::unordered_map<glm::ivec3, std::list<DeferredPhysicsSeed>::iterator, IVec3Hash>
      DeferredPhysicsSeedBySection;
  bool GiveFarPhysicsSeedTurn{false};
  std::deque<glm::ivec3> DeferredShoreSealQueue;
  /// Dedupe for DeferredShoreSealQueue: without it, every commit's neighbor
  /// re-seal (W5.1) multiplies the queue by ~5 during bulk world load and
  /// each seal mutation re-dirties already-counted meshes — the load
  /// progress bar oscillates and stalls (user report).
  std::unordered_set<glm::ivec3, IVec3Hash> DeferredShoreSealQueued;
  /// Columns that still need IntraChunk seal (never sync on commit — CB hitch).
  std::unordered_set<glm::ivec3, IVec3Hash> DeferredIntraChunkSealNeeded;
  /// Sync GenerateColumn path: one CoarseHeightCache per ground chunk.
  glm::ivec3 SyncCoarseCacheGround{INT32_MAX, 0, INT32_MAX};
  int AdaptiveEffectiveRd{-1};
  double PhysMsEma{0.0};
  std::chrono::steady_clock::time_point AdaptiveRdLastAdjust{};
  int FogPullInRd{-1};
  std::chrono::steady_clock::time_point FogPullInLastAdjust{};
  std::chrono::steady_clock::time_point FogPullInLastShrink{};
  /// Hole-debt latch: hold pull-in after holes clear so fog End / start_ratio
  /// do not thrash every period (manual 084551 opaque 1037↔223).
  int FogPullInHoleHoldFrames{0};
  std::chrono::steady_clock::time_point FogPullInLastDebtSeen{};
  int FogPullInMarginHeld{-1};
  float FogPullInStartRatioHeld{-1.0f};
  float FogPresentedHorizonBlocks{-1.0f};
  float FogPresentedStartBlocks{-1.0f};
  FogRangeSmootherState FogHorizonSmoother{};
  FogRangeSmootherState FogStartSmoother{};
  std::chrono::steady_clock::time_point FogPresentationLastUpdate{};
  StreamingPressureState PressureState{};
  StreamingPressureCaps LastPressureCaps{};
  /// Cached once per RefreshStreamingPressure — safe for commit callback.
  int LastPendingLightFocus{0};
  UMemoryBudgetController MemoryBudget{};
  int StreamingFrameCounter{0};
  int LastUnderfeetSyncFrame{-1};
  MemoryBudgetDecision LastMemoryDecision{};
  uint64_t LastMeshCompletedDiscarded{0};
  uint64_t LastRelightCompletedDiscarded{0};
  uint64_t LastPubRejectSourceMismatch{0};
  uint64_t LastGpuStagingAllocationFailure{0};
  int LastCompletedExpandFrame{-10000};
  /// Era27 I-A1: SoftDefer Capture witness pin (cx, cz, cy) for T frames.
  bool SoftDeferCapturePinValid{false};
  int SoftDeferCapturePinCx{0};
  int SoftDeferCapturePinCz{0};
  int SoftDeferCapturePinCy{kNoChunkSlice};
  int SoftDeferCapturePinHoriz{0};
  int SoftDeferCapturePinAge{0};
  /// Pin length; Era29 enter sets EnterSpawnCapturePinFrames(), else Era27 T=8.
  int SoftDeferCapturePinMaxAge{8};
  /// MissOwn VB P2: consecutive frames pin has been drawable (flicker damp).
  int SoftDeferCapturePinDrawableRun{0};
  /// MissOwn VB P3: last frame age when PreferKick/Dirty fired on aged pin.
  int SoftDeferCaptureLastAgedKickAge{-1};
  /// I18-D1: hold prior column drawable briefly on witness column swap.
  WitnessSwapGrace WitnessColumnGrace{};
  /// R4.5.1: same-frame camera-column complete (UpdateStreaming → Refresh).
  glm::ivec3 LastCameraTerrainCompleteGround{INT32_MAX, 0, INT32_MAX};
  bool LastCameraTerrainComplete{false};
  int LastCameraTerrainCompleteFrame{-1};

  /// Perf-root P3: explicit cadence state (was function-static locals).
  struct RefreshProbeState
  {
    int miss_probe_cd{0};
    int screen_ray_sample_phase{0};
    bool last_missing_near{false};
    int miss_positive_hold{0};
    glm::ivec2 last_sticky_focus_xz{INT_MAX, INT_MAX};
    int last_sticky_keep_cols{-1};
    int unfinished_reuse_age{0};
    int prev_focus_pressure{0};
    int focus_dirty_sample_cd{0};
    int last_focus_dirty{0};
    glm::ivec3 last_dirty_focus{0};
    int last_dirty_radius{-1};
    int unfinished_sample_cd{0};
    int last_unfinished_visual{0};
    glm::ivec3 last_unfinished_focus{0};
    int last_unfinished_radius{-1};
    int visible_black_sample_cd{0};
    int vb_published{0};
    int vb_pending_raw{0};
    int vb_pending_stable{0};
    int last_visible_black_no_ticket{0};
    int last_visible_black_progress{0};
    int last_visible_black_stalled{0};
    int last_visible_black_stale_lit{0};
    int last_visible_black_fully_dark_repair{0};
    int last_visible_black_fully_dark_no_ticket{0};
    int last_visible_black_fully_dark_stalled{0};
    int last_visible_black_legal_dark{0};
    /// Diagnostic only: follow the first raw mesh miss until ready or past fog.
    bool near_focus_tracked_witness_valid{false};
    glm::ivec3 near_focus_tracked_witness_coord{-1};
    int near_focus_tracked_witness_age_frames{0};
    int near_focus_tracked_witness_sample_cd{0};
    bool near_focus_tracked_witness_entered_fog{false};
    float near_focus_tracked_witness_last_distance{-1.0f};
    int near_focus_tracked_witness_resident{-1};
    int near_focus_tracked_witness_has_mesh{-1};
    int near_focus_tracked_witness_drawable{-1};
    int near_focus_tracked_witness_satisfying{-1};
    int near_focus_tracked_witness_dirty{-1};
    int near_focus_tracked_witness_build_in_flight{-1};
    int near_focus_tracked_witness_pending_gpu_apply{-1};
    int near_focus_tracked_witness_geometry_debt{-1};
    int near_focus_tracked_witness_flow_ticket_valid{-1};
    int near_focus_tracked_witness_column_job_stage{-1};
    uint64_t near_focus_tracked_witness_resolved_before_fog_total{0};
    uint64_t near_focus_tracked_witness_entered_fog_unready_total{0};
    uint64_t near_focus_tracked_witness_resolved_after_fog_total{0};
    uint64_t near_focus_tracked_witness_exited_fog_unready_total{0};
    std::deque<glm::ivec3> near_focus_tracked_witness_terminal_coords;
    int oldest_missing_resident_age_frames{0};
    int oldest_stale_vertex_light_age_frames{0};
    int prev_oracle_missing_resident_n{0};
    int prev_oracle_stale_vertex_light_n{0};
    int vb_focus_stable_frames{0};
    int facing_sample_cd{0};
    UStandingReadinessSample standing_readiness;
    UDarkFaceSampleGate dark_face_gate;
    int last_ahead{0};
    int last_behind{0};
    bool uf_predicted_latched{false};
    int uf_predicted_hold{0};
    /// SoftDefer witness retarget baseline (was function-static).
    uint64_t last_softdefer_witness_retarget{0};
  } RefreshProbe{};
  double StreamHitchEma{0.0};
};

} // namespace cutum

#endif // WORLDSTREAMING_H
