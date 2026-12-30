#ifndef CHUNKEMERGECOORDINATOR_H
#define CHUNKEMERGECOORDINATOR_H

#include "Core/Memory/MemberCallbackStorage.h"

#include "World/Chunks/ChunkManager.h"
#include "World/Streaming/FaceDebtRepairQueue.h"
#include "World/Streaming/MeshEmergeBudgeter.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/SoftDeferEmptyTracker.h"
#include "World/Streaming/SoftDeferFramePolicy.h"
#include "World/Streaming/StreamingPressure.h"
#include "World/Streaming/ColumnRecordBirthSource.h"

#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

class UWorld;
class UCore;
class UWorldMeshService;
class UColumnFlowExecutor;
struct ProceduralSettings;
struct ColumnCoordinatorRecordDomain;
struct ColumnGpuRecordDomain;

/// Per-frame budgets for chunk commit and mesh rebuild during streaming emerge.
class UChunkEmergeCoordinator
{
public:
  ColumnGpuRecordDomain ReadGpuRecordDomain(const UWorld &world) const noexcept;
  ColumnCoordinatorRecordDomain ReadRecordDomain(const UWorld &world) const noexcept;
  MemberCallbackStorageSnapshot InspectStoredCallbacks(const UWorldMeshService &mesh,const UWorld &world,bool known) const noexcept;

  using FrameBudget = EmergeFrameBudget;

  static constexpr int kDefaultMeshDrain =
      UMeshEmergeBudgeter::kDefaultMeshDrain;
  static constexpr int kDefaultMeshSchedule =
      UMeshEmergeBudgeter::kDefaultMeshSchedule;
  static constexpr int kWarmupMeshFlush = UMeshEmergeBudgeter::kWarmupMeshFlush;

  const FrameBudget &GetLastBudget() const { return LastBudget; }

  FrameBudget ComputeBudget(const ProceduralSettings &procedural,
                            float movement_speed, int default_load_ops,
                            double last_frame_ms = 0.0) const;

  static FrameBudget WarmupBudget(int mesh_flush = kWarmupMeshFlush);
  static FrameBudget CooperativeWarmupBudget(int coop_budget);
  static FrameBudget CreateMeshWarmupBudget(int coop_budget);

  void SetLimitedFrameBudget(const FrameBudget &budget)
  {
    LimitedFrameBudget = budget;
    LimitedFramePending = true;
  }

  void BeginFrame(const ProceduralSettings &procedural, float movement_speed,
                  int default_load_ops, double last_frame_ms = 0.0);

  void TickMeshEmerge(UWorld &world, const StreamingPressureCaps &pressure);
  void ResetRuntimeState();

  /// Column aggregate promotion after a lit slice publication notification.
  /// The caller supplies the scheduling owner; section publication remains
  /// owned and validated by the mesh service.
  static bool TryPromoteLitColumn(UWorld &world, glm::ivec2 column,
                                  UColumnFlowExecutor &executor);

private:
  bool TryCoalesceSeaSeamRemesh(glm::ivec3 coord)
  {
    return SeaSeamRemeshCoalesceCols.insert(coord).second;
  }
  ColumnRecordBirthProducer MakeRecordBirthProducer(UWorld &world,
      ColumnRecordProducerKind kind,const glm::ivec3 &input,glm::ivec3 position,
      uint64_t detail=0,uint64_t dependency=0,uint64_t required=0) const noexcept;
  auto MakeStoredInstallSoftDeferCallbacks0();
  auto MakeStoredInstallSoftDeferCallbacks1();
  auto MakeStoredInstallSoftDeferCallbacks2();
  auto MakeStoredInstallSoftDeferCallbacks3();
  auto MakeStoredInstallSoftDeferCallbacks4();
  auto MakeStoredInstallSoftDeferCallbacks5();
  auto MakeStoredInstallSoftDeferCallbacks6();
  auto MakeStoredInstallSoftDeferCallbacks7();
  auto MakeStoredInstallSoftDeferCallbacks8();
  auto MakeStoredInstallSoftDeferCallbacks9();
  auto MakeStoredInstallSoftDeferCallbacks10();
  auto MakeStoredInstallSoftDeferCallbacks11();
  auto MakeStoredInstallSoftDeferCallbacks12();
  auto MakeStoredInstallSoftDeferCallbacks13();

  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct CallbackRootSourceProbe;
  friend struct CoordinatorPhysicalWriterProbe;
  friend struct BoundaryOwnerDomain;
  friend struct CoordinatorCoverageWriterProbe;
  friend struct BoundaryRepairEnvelopeProbe;
  friend struct TerrainQueueStorage;
  friend struct BoundarySpatialDomain;
  bool HasResidentChunk(glm::ivec3 chunk_coord);
  void OnSoftDeferHeld(glm::ivec3 chunk_coord);
  void ResetFaceDebtEpoch(UWorld &world);
  FrameBudget LastBudget{};
  FrameBudget LimitedFrameBudget{};
  bool LimitedFramePending{false};
  void EnqueueFaceDebtRepair(glm::ivec3 coord);
  void DrainFaceDebtRepairs(UWorld &world, int budget);
  /// One-time SoftDefer/mesh-service callback installation (first
  /// TickMeshEmerge). Callbacks read per-frame state from SoftDeferPolicy.
  void InstallSoftDeferCallbacks(UWorldMeshService &mesh_service);
  int DualLaneRrToken_{0};
  /// A28 T1: DirtyDropped watermark for CapDirtyAdmitUnderThrash recent rate.
  uint64_t LastDirtyDroppedForAdmit_{0};
  int UndrawnForceCd{0};
  int StuckSmokeCd{0};
  int FocusScanCd{0};
  int RimScanSkipStreak{0};
  /// Stand witness full-column Dirty rate-limit (manual 131827 cy0–2 rim).
  int StandWitnessColumnDirtyCd{0};
  /// Stand nh≤3 sticky frames (Inflight must not reset; separate from cruise).
  int StandRimStickyFrames{0};
  int StandRimStickyCx{0};
  int StandRimStickyCy{0};
  int StandRimStickyCz{0};
  /// Era22 I-M8: consecutive frames with FOV miss (~120f ≈ 1 period ≈2s).
  int MissWitnessAgeFrames{0};
  /// Era22 F2b: once-per-period self-heal scan for long miss witnesses.
  int MissStuckSelfHealPeriod{0};
  /// Era22 F2c: once-per-period FirstMesh pin after stuck age threshold.
  int MissStuckForcePinPeriod{0};
  /// I10-C1: consecutive frames miss stuck without schedule progress.
  int MissStuckRunFrames{0};
  /// I11-A2: consecutive frames miss stuck without drawable completion.
  int MissCompletionStuckFrames{0};
  /// Phase 5.7R2: empty-gpu remesh edge latch (clear when miss episode ends).
  bool MissWitnessRemeshLatched{false};
  /// Phase C: wall EMA for adaptive emerge cap on cruise.
  double WallEmaMs{0.0};
  /// Era51 F1a: adaptive stop-phase emerge budget with decay.
  double StopIdleEmergeMs{20.0};
  /// Era24 I-E4: SoftDefer empty / Hide⇒Ticket age (frames since first seen).
  std::unordered_map<glm::ivec3, int, IVec3Hash> SoftDeferEmptyAgeFrames;
  /// Era39: sticky SoftDefer empty ownership until healed.
  std::unordered_set<glm::ivec3, IVec3Hash> SoftDeferEmptyOwned;
  /// Phase 5.7R3: last StreamingFrameEpoch SoftDefer underfeet MarkDirty.
  std::unordered_map<glm::ivec3, uint64_t, IVec3Hash>
      SoftDeferUnderfeetMarkEpoch;
  /// Era39: previous-frame SoftDefer empty set (hidden-neighbor seam).
  std::unordered_set<glm::ivec3, IVec3Hash> SoftDeferEmptyPrevSeen;
  /// Era34 P1: rotate SoftDefer empty ownership when cap saturates.
  int SoftDeferEmptyScanOffset{0};
  /// Stable SoftDefer policy POD; Set*Fn installed once against this.
  SoftDeferFramePolicy SoftDeferPolicy{};
  bool SoftDeferCallbacksInstalled{false};
  /// One sea-seam remesh per exact signed peer section per emerge tick.
  std::unordered_set<glm::ivec3, IVec3Hash> SeaSeamRemeshCoalesceCols;
  /// Sysreset v5: FaceDebt already-known peer remesh cap (shared with
  /// BecameKnown).
  int FaceDebtAlreadyKnownRemeshN{0};
  /// Durable level-triggered retry for face debt, including late peer loads and
  /// accepted-empty peers that do not emit a first-drawable callback.
  std::deque<glm::ivec3> PendingFaceDebtRepairs_;
  std::unordered_set<glm::ivec3, IVec3Hash> PendingFaceDebtRepairSet_;
  uint64_t FaceDebtWorldEpoch_{0};
  /// Prior-frame FM enqueue / schedule baselines (was function-static).
  int FmEnqueuePrior{0};
  int ScheduleOkPrior{0};
  int DirtyFmPrior{0};
  int DirtyCountPrior{0};
  int HeavyCadenceFocusX{std::numeric_limits<int>::min()};
  int HeavyCadenceFocusZ{std::numeric_limits<int>::min()};
  bool HeavyCadenceFocusValid{false};
  uint32_t HeavyCadenceFrame{0};
  int CruiseClearPeriods{0};
  /// Phase 5.3.0: empty_batch_event rise/drop detector (steady_clock ms).
  int EmptyBatchPrevBacklog{0};
  int64_t EmptyBatchRiseT0Ms{0};
  int EmptyBatchRisePeak{0};
  int64_t EmptyBatchDropMarkMs{0};
  struct FEmergeRuntimeState
  {
    uint64_t NextSdAttempt{1};
    int IdleFocusDirtyPrev{0};
    int IdleFocusDirtyHighFrames{0};
    int IdleCancelCooldown{0};
    int IdleVisualDrainCd{0};
    int IdlePendingPlateauFrames{0};
    int IdlePendingPlateauLast{-1};
    int StickyRemeshDrainCd{0};
    int SoftDeferRimScanCd{0};
    int AsyncReliefCooldown{0};
    bool RingCacheValid{false};
    bool RingCachedReady{true};
    bool RingEnterWasActive{false};
    glm::ivec3 RingCacheFocus{0};
    uint64_t RingWorldEpoch{0};
    bool RingWasDirty{false};
    bool RingHadUnfinished{false};
    bool RingHadNotReady{false};
    uint64_t RingNextRecheckEpoch{0};
    bool FlushedForHoles{false};
    bool WasMoving{false};
    int IdlePendingPromoteCd{0};
    int IdlePendingSyncCd{0};
    int OceanVoidDrainCd{0};
    int LandPendingDrainCd{0};
    int RecoverWatchdogFrames{0};
    int UnderfeetImmediateCd{0};
    int ForceHoleCd{0};
    glm::ivec3 LastCarveHole{0, std::numeric_limits<int>::min(), 0};
    uint64_t LastCarveEpoch{0};
    int TelemetryMismatchFrames{0};
    int RimOwnershipCd{0};
    int RimChainStallFrames{0};
    int IngressDebtStreak{0};
    int IngressDebtOkPeriods{0};
    uint64_t PriorWitnessRetarget{0};

    void Reset() { *this = {}; }
  } RuntimeState_{};
  MeshWorkAdmissionState AdmissionState_{};
  std::unique_ptr<std::unordered_set<uint64_t>> PrevFocusRing_;
  std::unique_ptr<USoftDeferEmptyTracker> SoftDeferTracker_;
};

} // namespace cutum

#endif
