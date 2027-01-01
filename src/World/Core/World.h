#ifndef WORLD_H
#define WORLD_H

#include "Core/Memory/MemberCallbackStorage.h"
#include <system_error>

#include "Activity/IUWorldPerception.h"
#include "Core/Settings/RenderSettings.h"
#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Influence/DigSessionState.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Game/Physics/ThrowSettings.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/StreamingAltitudePolicy.h"
#include "World/Collision/WorldCollision.h"
#include "World/Core/BlockCountTracker.h"
#include "World/Atmosphere/WorldAtmosphere.h"
#include "World/Atmosphere/WorldAtmosphereTypes.h"
#include "World/Diagnostics/FramePhaseTimings.h"
#include "World/Diagnostics/WorldMovementDiagnostics.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/NoSurfaceCacheEntry.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Core/WorldCooperativeOps.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/Environment/WeatherField.h"
#include "World/Environment/WorldEnvironment.h"
#include "Creatures/Core/CreatureCapabilities.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/Interaction/BlockBreakService.h"
#include "World/Interaction/InteractionReach.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include "World/Lighting/PendingLightCoverage.h"
#include "World/Lighting/RelightRetryQueue.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"
#include "World/Physics/PhysicsProfile.h"
#include "World/Physics/PhysicsTelemetry.h"
#include "World/Physics/WorldSimulationTick.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnRecord.h"
#include "World/Streaming/EnterSessionPhase.h"
#include "World/Streaming/EnterVisualGate.h"
#include "World/Streaming/RelightInstallPlanner.h"
#include "World/Streaming/RequiredPresentationCoverage.h"
#include "World/Streaming/RequiredSectionScan.h"
#include "World/Streaming/VisibleBlackAttribution.h"
#include "World/Streaming/WorldBorderPolicy.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "World/Core/WorldOwnedStorage.h"
#include "World/Streaming/StickyRemeshColumns.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenInputState.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "World/Persistence/UnreadableTerrain.h"

namespace cutum
{

struct RuntimeOverlayFlushResult;
class UCore;
class UApplication;
class UDesktopPlatformWindow;
class UChunkMeshCache;
class UAsyncRelightDriver;
class ULitApplyInstaller;
class UTerrainRelightCoordinator;
class UTerrainRelightQueue;
class UColumnFlowExecutor;
class UWorldVisualReadinessService;
class UEnterWarmupCoordinator;
class UWorld;
struct ColumnWorldRecordDomain;
// The driver holds both owners, and this invocation never survives Tick.
struct WorldEarlyFluidMedium
{
  using Function = void (*)(void *, const UWorld &, const UBlockWorld &,
                            const UBlockRegistry &, UChunkMeshCache &,
                            glm::ivec3, uint64_t);
  void *Owner{};
  Function Advance{};
};
class UChunkRenderDemandStore;

/// Draw readiness SoT (TD-ARCH-028). Telemetry unfinished/holes derive from
/// this.
struct ColumnRenderableState
{
  enum class BlockReason : uint8_t
  {
    None = 0,
    PendingLight,
    StickyRemesh,
    StaleDark,
    MissingMesh,
    GpuInFlight,
    NotLoaded,
    NotReadyState,
  };

  ColumnEmergeState stage{ColumnEmergeState::Empty};
  bool draw_ok{false};
  BlockReason reason{BlockReason::None};
  bool has_repair_ticket{false};
  /// Every unresolved solid slice already published its current empty mesh and
  /// is waiting only for peer coverage; this is not executable FirstMesh debt.
  bool stable_face_debt_only{false};
};

/// A drawable focus column held behind the render gate until its light is
/// repaired, with the Y range containing the mesh/light witness.
struct DrawGateRelightTarget
{
  glm::ivec2 column{0};
  int min_world_y{0};
  int max_world_y{0};
  glm::ivec3 rejected_slice{0};
  /// The current light field is settled but this slice's mesh baked an older
  /// light revision, so it needs a mesh rebuild without another relight.
  bool settled_mesh_repair{false};
};

/// Per-column focus-ring status used to explain visually unfinished terrain.
enum class FocusColumnVisualClass : uint8_t
{
  Ready = 0,
  TerrainIncomplete,
  PendingLight,
  StickyRemesh,
  StaleDark,
  MissingMesh,
  GpuInFlight,
  NotLoaded,
  NotReadyState,
  FaceDebt,
  Count,
};

struct FocusRingVisualCensus
{
  std::array<int, static_cast<size_t>(FocusColumnVisualClass::Count)> counts{};

  /// Bounded diagnostic census of actual voxel occupancy and mesh readiness.
  /// Sampled at a bounded cadence when CUBA_VISUAL_BLACK_TRACE is enabled.
  bool data_mesh_valid{false};
  uint64_t data_mesh_sample_age_frames{0};
  int resident_solid_slice_n{0};
  int resident_air_slice_n{0};
  int absent_slice_n{0};
  int non_air_voxel_n{0};
  int band_solid_slice_n{0};
  int band_solid_mesh_n{0};
  int band_solid_no_drawable_n{0};
  int band_solid_satisfying_n{0};
  int band_solid_accepted_empty_n{0};
  int band_solid_pending_mesh_n{0};
  int band_solid_pending_work_n{0};
  int band_solid_dirty_n{0};
  int camera_band_solid_slice_n{0};
  int camera_band_solid_no_drawable_n{0};
  int camera_band_solid_satisfying_n{0};
  int camera_band_solid_pending_work_n{0};
  int camera_band_solid_dirty_n{0};
  uint64_t camera_band_solid_oldest_dirty_age_frames{0};
  int camera_band_oldest_dirty_cx{0};
  int camera_band_oldest_dirty_cy{0};
  int camera_band_oldest_dirty_cz{0};
  /// No mesh-work in the direct pipeline and no relight/ColumnFlow owner.
  /// Mirrors focus_state=1 in the coordinate trace.
  int band_solid_unowned_n{0};
  /// Same disjoint counters restricted to the camera's current vertical band.
  int camera_band_solid_unowned_n{0};
  /// Historical no-mesh-work count; can overlap relight/ColumnFlow ownership.
  int band_solid_unresolved_no_work_n{0};
  int band_solid_draw_gate_closed_n{0};
  int band_solid_draw_ready_n{0};
  int band_solid_gpu_live_n{0};

  int Get(FocusColumnVisualClass visual_class) const
  {
    return counts[static_cast<size_t>(visual_class)];
  }
};

class UCreatureDefinitionStorage;
class USkinDefinitionStorage;
struct CreatureDefinition;

class IUViewCameraProvider;
class IUWorldCameraView;
class UWorldViewBinding;
class UAsyncRelightBuilder;
class SceneLightRefresh;
struct BlockEmissionPublication;
class IULightingPipeline;
class UViewEngine;
class UTextureCubeStorage;
class UObjectLibrary;
class UItemDefinitionStorage;
class UUser;
class UCamera;
class UWorldMeshService;
class PhysicsEditInvalidations;
class PhysicsImmediateBatch;
class UChunkStorageService;
class UWorldPersistence;
class WorldSaveRelocation;
struct TerrainRelightQueueSizes;
class UWorldStreaming;
struct FastGenerationExitObservation;
class UChunkEmergeCoordinator;
class UWorldBlockPhysicsService;
class UWorldChunkDirtyService;
struct BlockUpdateQueueStats;
struct FluidUpdateSetStats;
struct FallingBlocksStats;
struct FluidSpreadStats;
struct VisualBlackTraceRecord;

struct UBackgroundQuiesceState
{
  enum class Phase : uint8_t
  {
    Start,
    StreamingOff,
    DrainIo,
    CancelWorkers,
    WaitRelight,
    WaitMesh,
    Finalize,
    Done
  };

  Phase phase{Phase::Start};
  int drainIoPasses{0};
  int waitRelightPasses{0};
  int waitMeshPasses{0};
  static constexpr int kMaxDrainIoPasses = 32;
  static constexpr int kMaxWaitPasses = 120;
};

class UWorld : public IUWorldPerception
{
public:
  MemberCallbackStorageSnapshot InspectStoredEnterCallback(bool known) const noexcept;
  MemberCallbackStorageSnapshot InspectStoredMemberCallbacks(const UGeometryEngine *geometry,const UApplication *application,const AllocatorSourcePhase &phase,bool known) const noexcept;

  WorldOwnedStorageSnapshot InspectOwnedGeneratorsAndCallbacks(const class UCore *core,const class UApplication *application,bool source_history_known) const noexcept;
  UChunkRenderDemandStore &GetRenderDemandStore();
  const UChunkRenderDemandStore &GetRenderDemandStore() const;

  using WeatherType = WorldWeatherType;
  using CelestialBodyType = WorldCelestialBodyType;
  using UCelestialBodyVisual = WorldCelestialBodyVisual;
  using EnvironmentState = WorldEnvironmentState;
  using LightingSettings = WorldLightingSettings;

  UWorld(std::shared_ptr<UTextureCubeStorage> texture_cube,
         std::shared_ptr<UViewEngine> views);
  ~UWorld();

  void GenerateUsers();

  std::string GetWorldName() const;
  void SetWorldName(const std::string &value);

  glm::vec3 GetSpawnPoint() const;
  void SetSpawnPoint(glm::vec3 value);
  bool IsPlayerDead() const { return PlayerDead; }
  void SetPlayerDead(bool dead) { PlayerDead = dead; }
  const std::string &GetLastDeathCause() const { return LastDeathCause; }
  void SetLastDeathCause(std::string cause) { LastDeathCause = std::move(cause); }
  bool IsHardcoreDead() const { return HardcoreDead; }
  void SetHardcoreDead(bool dead)
  {
    HardcoreDead = dead;
    if (dead)
    {
      PlayerDead = true;
    }
  }
  glm::ivec3 GetPreferredLoadFocusBlock() const;
  glm::ivec3 GetEnterWarmupFocusBlock() const;
  bool UsesEnterWarmupFocus() const;

  void SetTerrainParams(uint32_t Seed, const std::string &terrainType);
  void SetProceduralSettings(const ProceduralSettings &settings,
                             bool rebuildPipeline = true);
  const ProceduralSettings &GetProceduralSettings() const
  {
    return ProceduralTemplate;
  }
  uint32_t GetWorldSeed() const { return WorldSeed; }
  const std::string &GetTerrainType() const { return TerrainType; }
  const ThrowSettings &GetThrowSettings() const { return ThrowRules; }
  void SetThrowSettings(const ThrowSettings &rules) { ThrowRules = rules; }
  WorldGameMode GetGameMode() const { return GameMode; }
  void SetGameMode(WorldGameMode mode);
  WorldDifficulty GetDifficulty() const { return Difficulty; }
  void SetDifficulty(WorldDifficulty difficulty) { Difficulty = difficulty; }
  bool GetAllowCheats() const { return AllowCheats; }
  void SetAllowCheats(bool allow) { AllowCheats = allow; }
  bool GetKeepInventory() const { return KeepInventory; }
  void SetKeepInventory(bool keep) { KeepInventory = keep; }
  /// Survival: disable creative double-space fly for non-aerial species.
  void ApplyGameModeLocomotionPolicy();

  void Create(const std::string &world_name);
  /// Create world data for CLI/tools without building render meshes or view
  /// readiness.
  void CreateHeadless(const std::string &world_name);
  void Load(const std::string &world_folder_path);
  void RequireOwnershipWrite() const;
  bool CanWriteOwnership() const { return !OwnershipWriteBlocked; }
  bool ConsumeOwnershipRecoveryNotice()
  {
    bool result = OwnershipRecoveryNotice;
    OwnershipRecoveryNotice = false;
    return result;
  }
  void Save(const std::string &world_folder_path);
  /// Fast save for exit/autosave: metadata plus modified terrain only.
  void SaveSessionSnapshot(const std::string &world_folder_path,
                           bool skip_quiesce = false);
  /// Write world_data.json only (view, packs, seed metadata) — no terrain dump.
  void PersistWorldMetadata();
  bool RequestWorldMetadataSave() noexcept;
  std::error_code TickWorldMetadataSave(std::chrono::steady_clock::time_point now);
  void SuspendWorldMetadataSave() noexcept;

  void BeginCooperativeLoad(const std::string &world_folder_path);
  bool TickCooperativeLoad(class IUProgressSink &sink, int chunkBudget);
  /// Era31 I-T4: skip cooperative load warmup when enter visual cap hit.
  bool ForceCapEnterGameLoad(class IUProgressSink &sink);
  void BeginCooperativeSave(const std::string &world_folder_path,
                            bool resume_streaming_after_save = true);
  /// Returns terminal status; inspect GetCooperativeSaveError for success.
  bool TickCooperativeSave(class IUProgressSink &sink, int chunkBudget);
  void BeginCooperativeStagedSave(const std::string &staging_folder);
  bool TickCooperativeStagedSave(class IUProgressSink &sink, int chunkBudget,
                                 WorldSaveRelocation &relocation);
  bool CanCommitCooperativeStagedSave() const;
  void CommitCooperativeStagedSave(std::string destination) noexcept;
  const std::string &GetCooperativeSaveError() const;
  std::error_code GetCooperativeSaveErrorCode() const;
  bool IsCooperativeSaveDiskFull() const;
  /// The last save stopped on terrain that repeatedly could not be read.
  bool IsCooperativeSaveBlockedByUnreadableTerrain() const;
  /// First unreadable column that still blocks saves (quarantined ones don't).
  std::optional<glm::ivec3> GetSaveBlockingUnresolvedTerrainColumn() const;
  bool IsTerrainColumnQuarantined(glm::ivec3 column) const
  {
    return QuarantinedTerrain.Contains(column);
  }
  /// Player choice after a save stopped on unreadable terrain: moves every
  /// file of each unreadable column into <world>/quarantine/<stamp>/ (kept
  /// for recovery), so the rest of the world can be saved. The columns are
  /// never written this session and regenerate when the world is next loaded.
  size_t QuarantineUnreadableTerrainColumns(std::string *quarantine_folder = nullptr,
                                            std::string *error = nullptr);
  void ClearQuarantinedTerrainColumns() noexcept { QuarantinedTerrain.Clear(); }
  void BeginCooperativeCreate(const std::string &world_name,
                              bool prepare_visuals = true);
  bool TickCooperativeCreate(class IUProgressSink &sink, int columnBudget);
  bool HasActiveCooperativeOperation() const;
  void CancelCooperativeOperation();
  bool BlocksAsyncRelightDrain() const;

  /// Poll old generation retirement, then drop the outgoing terrain and mesh
  /// work for SaveThenCreate/Load. Call again on a later frame if still busy.
  [[nodiscard]] bool TryAbandonTerrainForWorldReplace();

  std::shared_ptr<UUser> GetUser(const std::string &Name);
  bool AddUser(const std::string &Name, CreatureId savedId = 0);
  void DelUser(const std::string &Name);

  const std::string &GetCurrentUserName() const;
  std::shared_ptr<UUser> GetCurrentUser();
  std::shared_ptr<UUser> GetCurrentUser() const;
  bool SetCurrentUserName(const std::string &Name);

  UCreatureInventory *GetPlayerInventory(const std::shared_ptr<UUser> &user);
  const UCreatureInventory *
  GetPlayerInventory(const std::shared_ptr<UUser> &user) const;
  void EnsurePlayerHotbarCount(const std::shared_ptr<UUser> &user,
                               size_t barCount);

  std::shared_ptr<IUWorldCameraView>
  GetUserCameraView(const std::string &Name);
  std::shared_ptr<IUWorldCameraView> GetCurrentCameraView();
  std::shared_ptr<IUWorldCameraView> GetCurrentCameraView() const;
  std::shared_ptr<IUViewCameraProvider> GetViewCameraProvider() const;

  std::shared_ptr<UCamera> GetUserCamera(const std::string &Name);
  std::shared_ptr<UCamera> GetCurrentUserCamera();
  std::shared_ptr<UCamera> GetCurrentUserCamera() const;

  std::shared_ptr<UViewEngine> GetViewEngine() const;

  const UBlockWorld &GetBlockWorld() const { return BlockWorld; }
  UBlockWorld &GetBlockWorld() { return BlockWorld; }
  UBlockRegistry &GetBlockRegistry() { return *BlockRegistry; }
  bool HasBlockRegistry() const { return BlockRegistry != nullptr; }
  const UBlockRegistry &GetBlockRegistry() const { return *BlockRegistry; }

  UWorldMeshService &GetMeshService();
  const UWorldMeshService &GetMeshService() const;
  UWorldChunkDirtyService *GetChunkDirtyService()
  {
    return ChunkDirtyService.get();
  }

  void WaitForPendingMeshJobs();
  void WaitForPendingRelightJobs();
  bool WaitForPendingRelightJobsFor(std::chrono::milliseconds timeout);
  /// The close runner polls generation after quiesce and any requested save.
  /// It can keep processing frames while a cancelled worker finishes.
  [[nodiscard]] bool TryFinalizeShutdownAfterQuiesce();
  void PrepareForShutdown();
  /// Flight-only preparation for immediate std::_Exit with no C++ teardown.
  void PrepareForShutdownFast(FastGenerationExitObservation *observation = nullptr);
  /// UX U5: metadata-only session refresh (storage marker, users,
  /// creatures, world data) without the full terrain-column dump or the
  /// 2s quiesce join. Terrain is persisted by the streaming layer / coop
  /// saves; call only when streaming+persisted (see WorldLifecycleFacade).
  void SaveSessionSnapshotMetadataOnly(const std::string &world_folder_path);
  void QuiesceBackgroundWork(std::chrono::milliseconds async_timeout =
                                 std::chrono::milliseconds(2000));
  void BeginBackgroundQuiesce(UBackgroundQuiesceState &state);
  /// @return true when quiesce finished.
  bool TickBackgroundQuiesce(UBackgroundQuiesceState &state,
                             std::chrono::milliseconds step_timeout,
                             class IUProgressSink *sink = nullptr);
  void EnsureStreamingActiveAfterBackgroundQuiesce();
  void ResumeAfterSessionSave();
  bool IsBackgroundQuiesceFinished() const { return BackgroundQuiesceFinished; }
  void RefreshBlockRegistry();
  void OnBlockRegistryChanged();
  void OnBlockRegistryEmissionChanged(const BlockEmissionPublication &publication) noexcept;
  /// Existing owner-thread tick and explicit cooperative drains share this
  /// bounded service. False retains a durable retry obligation.
  bool DrainPendingBlockEmissionRefresh() noexcept;
  bool HasPendingBlockEmissionRefresh() const noexcept { return BlockEmissionRefreshPending; }
  void OnBlockRegistryRuntimeOverlayChanged(
      const RuntimeOverlayFlushResult *flush = nullptr);
  void SetOnBlockRegistryChanged(std::function<void()> callback)
  {
    OnBlockRegistryChangedCallback = std::move(callback);
  }
  void OnCreatureCatalogChanged();
  void ReloadAllCreatureVisuals();
  void SetOnCreatureCatalogChanged(std::function<void()> callback)
  {
    OnCreatureCatalogChangedCallback = std::move(callback);
  }
  void SetBlockDefinitionStorage(
      std::shared_ptr<UBlockDefinitionStorage> definitions);
  void SetBlockMergeRegistry(
      std::shared_ptr<class UBlockMergeRegistry> merge_registry);

  const std::vector<std::string> &GetResourcePacksEnabled() const
  {
    return ResourcePacksEnabled;
  }
  const std::vector<std::string> &GetResourcePacksPrimary() const
  {
    return ResourcePacksPrimary;
  }
  const std::vector<std::string> &GetResourcePacksSecondary() const
  {
    return ResourcePacksSecondary;
  }
  const std::string &GetWorldgenOwnerPackId() const
  {
    return WorldgenOwnerPackId;
  }
  const std::string &GetCatalogFingerprint() const
  {
    return CatalogFingerprint;
  }
  void SetCatalogFingerprint(std::string fingerprint)
  {
    CatalogFingerprint = std::move(fingerprint);
  }
  void SetResourcePacksEnabled(const std::vector<std::string> &enabled)
  {
    ResourcePacksEnabled = enabled;
    ResourcePacksPrimary = enabled;
    ResourcePacksSecondary.clear();
  }
  void SetResourcePackSelection(const std::vector<std::string> &primary,
                                const std::vector<std::string> &secondary,
                                const std::string &worldgenOwner = {})
  {
    ResourcePacksPrimary = primary;
    ResourcePacksSecondary = secondary;
    ResourcePacksEnabled = primary;
    ResourcePacksEnabled.insert(ResourcePacksEnabled.end(), secondary.begin(),
                                secondary.end());
    WorldgenOwnerPackId = worldgenOwner;
  }
  void SetOnAfterWorldDataLoaded(std::function<void()> callback)
  {
    OnAfterWorldDataLoaded = std::move(callback);
  }

  SampledFluidState SampleFluidPhysics(const glm::vec3 &eyePos,
                                       const PlayerCapsule &cap) const;
  FluidColumnSurface FindFluidColumnSurface(const glm::vec3 &eye) const;
  FluidColumnSurface FindFluidColumnSurfaceAt(int bx, int bz, int hintY) const;
  bool HasNearbyFluidSurface(glm::ivec3 cameraBlock,
                             int radiusBlocks = 48) const;
  /// True when eye.y is strictly below BlockTopY of the topmost liquid block
  /// in the eye column (binary; no body-in-fluid or grace terms).
  bool IsCameraInsideFluid(const glm::vec3 &eye,
                           BlockId *outFluid = nullptr) const;
  void ApplySpawnToCamera();
  void FinalizePlayerAfterWorldLoad();
  void ResetPhysicsRuntimeState();
  void WarmupSpawnAreaForEnterGame();
  void PrepareEnterGameSession();
  int GetRequiredPresentationRadius() const;
  void MaintainRequiredWorldInputs(int data_budget, int light_visit_budget);
  void RefreshSceneLightSampleBeforePaint(glm::ivec3 cell);
  /// StopOnDebt may return a partial, necessarily unready census. Only the
  /// default complete traversal supplies a diagnostic/first-paint witness.
  RequiredPresentationCoverage SampleRequiredPresentationCoverage(
      RequiredPresentationProbeMode mode =
          RequiredPresentationProbeMode::FullCensus) const;
  bool ValidateRequiredEnterPresentation(double elapsed_ms);
  void RecordFirstRenderedRequiredRing();
  bool IsFirstRenderedRequiredRingRecorded() const
  {
    return FirstRenderedRequiredRingRecorded;
  }

  bool IsEnterStreamingWarmupSettled() const;
  void TickEnterStreamingWarmup(int iteration_budget);
  /// Era43: mesh emerge drain while ingress frozen (no UpdateStreaming).
  void TickEnterGateMeshDrain(int iteration_budget, double max_wall_ms = 12.0);
  /// Era46: shared enter drain frame (explicit GPU + gate emerge iterations).
  void TickEnterWarmupDrainFrame(int mesh_budget, int gate_iterations,
                                 double max_gate_wall_ms = 12.0);
  void WarmupVisibleListAtCamera();
  /// Build pending terrain meshes before GPU upload (returns true when ready).
  bool DrainEnterGameMeshWarmup(int budget);
  /// SRBR-P0.2: gate path SoftDefer-empty / !ready → one Dirty (transfer Held).
  int MarkEnterMissingMeshesDirty();
  /// TD-ARCH-021: burst-mark unfinished spawn visual ring (budget per frame).
  /// Phase 5.7R2: max_horiz < 0 → EnterVisualWorkRadius; else clamp ring.
  int MarkSpawnRingUnfinishedDirty(int max_marks, int max_horiz = -1);
  /// SRBR-P0.2: force Dirty/GPU kick on pinned miss slice (nh≤1 SLA).
  bool HealPinnedMissSlice(glm::ivec3 coord);
  bool NeedsEnterGameMeshWarmup() const;
  struct EnterGameMeshWarmupBlockers
  {
    bool dirty{false};
    bool missing_greedy{false};
    int gpu_pending_near{0};
    bool async_mesh_pending{false};
    bool async_mesh_raw_pending_near{false};
    bool async_mesh_blocker_found{false};
    glm::ivec3 async_mesh_blocker_coord{0};
    bool async_mesh_blocker_completed{false};
    bool visual_warmup{false};
  };
  void
  SampleEnterGameMeshWarmupBlockers(EnterGameMeshWarmupBlockers &out) const;
  /// Era29: underfeet LitDrawable / SoftDefer empty / PendingLight still owed.
  bool NeedsEnterGameVisualWarmup() const;
  /// Era42: PendingLight (global) + FullyDark in RD+1 around spawn focus.
  int CountEnterFovLitDebt() const;
  /// Era48: missing mesh / FullyDark / pending light within render distance.
  int CountEnterVisibilityDebt() const;
  /// Era49: pure column VisualReady outcome (not Sticky/schedule/quiesce).
  bool IsColumnVisualReady(glm::ivec2 col_chunk_xz) const;
  /// Unified unload-safety check: true when a column has pending light,
  /// queued/in-flight relight, sticky remesh, or a live ColumnFlow repair ticket.
  bool IsColumnBusyForUnload(glm::ivec2 col_chunk_xz) const;
  /// Era49: count columns in radius that are not VisualReady.
  int CountUnreadyColumns(glm::ivec3 center_chunk, int radius_chunks) const;
  /// Era48: visibility debt clear + no stale FullyDark in ring + underfeet
  /// present.
  bool IsEnterVisibilityReady() const;
  /// Enter underfeet r≤1: lit/true-dark slice AND opaque-ready draw (not
  /// SoftDefer hole).
  bool IsEnterUnderfeetPresentReady() const;
  /// Era42: priority-enqueue RD/PendingLight + elevated Capture/apply on bar.
  int TickEnterFovLitPass(int capture_budget = -1);
  /// Spawn ring has greedy mesh committed (no missing, no pending GPU apply).
  bool IsSpawnMeshRingReady() const;
  /// Current player camera column has a complete streamed terrain result.
  bool IsEnterFocusTerrainReady() const;
  /// SRBR-P0.2: first blocking miss in spawn ring presentable band (HasMissing
  /// SoT).
  bool FindFirstSpawnRingMissingGreedy(glm::ivec3 &out_coord) const;
  int CountPostLoadRingNotReady() const;
  int GetEnterGameMeshBurstFrames() const { return EnterGameMeshBurstFrames; }
  void TickEnterGameMeshBurst();
  void BeginEnterGameMeshBurst(int frames = 5);
  /// Idle catch-up until Visual RD columns are draw-ready (TD-ARCH-021/026).
  bool NeedsSpawnRingCatchUp() const;
  /// Hide⇒Ticket: mark column for ColumnFlow RemeshSeam (StickyRemesh set).
  void NoteColumnRepairNeeded(glm::ivec2 ground_xz);
  /// Era16: targeted RemeshSeam for one column (MarkDirty + clear sticky).
  int RemeshColumnSeamTicket(glm::ivec2 ground_xz);
  void SetEnterGameWarmupMissingGreedy(int n);
  int GetEnterGameWarmupMissingGreedy() const
  {
    return EnterGameWarmupMissingGreedy;
  }
  bool IsEnterFovLitPassActive() const { return EnterFovLitPassActive; }
  /// Era43: frozen enter lit gate (snapshot debt + no streaming ingress).
  void BeginEnterLitGate();
  void EndEnterLitGate();
  bool IsEnterLitGateActive() const { return EnterLitGateActive; }
  double GetEnterLitGateElapsedMs() const;
  const std::string &GetLastEnterSettleReason() const
  {
    return LastEnterSettleReason;
  }
  void SetLastEnterSettleReason(const char *reason);
  /// Enter-load session (Loading screen until InGame). Freezes cruise heal
  /// producers.
  EnterSessionPhase GetEnterSessionPhase() const
  {
    return EnterSessionPhaseValue;
  }
  void SetEnterSessionPhase(EnterSessionPhase phase)
  {
    EnterSessionPhaseValue = phase;
  }
  bool IsEnterSessionActive() const
  {
    return IsEnterSessionPhaseActive(EnterSessionPhaseValue);
  }
  bool IsEnterLitSnapshotCaptured() const { return EnterLitSnapshotCaptured; }
  /// Era47: latched lit-quiesce (debt=0 and fifo hit 0 once under gate).
  bool IsEnterLitQuiesceLatched() const { return EnterLitQuiesceLatched; }
  int GetEnterLitSnapshotSize() const
  {
    return static_cast<int>(EnterLitDebtSnapshot.size());
  }
  bool IsCreateSpawnWarmupSettled() const;
  /// Era34 P0: near-FOV (r≤2) create-bar debt; sets underfeet LitDrawable
  /// ready.
  int CountCreateNearFovWarmupDebt(bool *out_underfeet_lit_ready) const;
  void DrainSpawnRadiusMeshWarmup(int budget);
  void RefreshPersistedTerrainAfterSave();
  void MarkSpawnAreaPreparedByCooperativeLoad();
  bool ConsumeSpawnAreaPreparedByCooperativeLoad();
  void ClearSpawnAreaPreparedByCooperativeLoad();
  bool IsSpawnAreaPreparedByCooperativeLoad() const
  {
    return SpawnAreaPreparedByCooperativeLoad;
  }
  bool IsBlockWorldReady() const { return BlockWorldReady; }
  void InvalidateBlockMesh();

  bool AddObjectByView();
  bool PlaceActiveObjectByView();
  bool DelObjectByView();
  bool DelBlockAt(glm::ivec3 blockPos);
  bool ReplaceBlockAt(glm::ivec3 blockPos, const std::string &type);
  /// Swaps one plant for another or for air without the instant relight and
  /// remesh of a player's edit: both run on workers and the old picture stays
  /// until they are done. Refuses solid and glowing blocks.
  bool ReplacePlantAt(glm::ivec3 blockPos, BlockId id);
  /// The light workers would take a plant edit now. Without them it would cost
  /// as much as a player's edit, and nobody asked for it.
  bool HasPlantEditRoom() const;

  void StartBreakSession(glm::ivec3 blockPos, float pendingWearDelta = 0.f,
                         std::string pendingToolId = {});
  void CancelBreakSession();
  void TickBreakSession(float dt, float durationSeconds);
  bool CompleteBreakSession();
  float GetBreakProgress() const;

  void StartBreakSessionForCreature(CreatureId actorId, glm::ivec3 blockPos,
                                    float pendingWearDelta = 0.f,
                                    std::string pendingToolId = {});
  void CancelBreakSessionForCreature(CreatureId actorId);
  void TickBreakSessionForCreature(CreatureId actorId, float dt,
                                   float durationSeconds);
  bool CompleteBreakSessionForCreature(CreatureId actorId);
  float GetBreakProgressForCreature(CreatureId actorId) const;
  bool HasBreakSessionForCreature(CreatureId actorId) const
  {
    return BreakService && BreakService->HasSessionForCreature(actorId);
  }
  std::optional<glm::ivec3>
  GetBreakSessionBlockPosForCreature(CreatureId actorId) const;
  /// Surface-material id for audio at a block position (0 = unknown); used
  /// by gameplay SFX posts. Read-only, safe from any game-thread site.
  std::uint32_t ResolveAudioMaterialAt(const glm::ivec3 &blockPos) const;
  /// A falling block came to rest at this cell.
  void PostBlockLandingAudio(const glm::ivec3 &blockPos) const;
  bool HasBreakSession() const
  {
    return BreakService && BreakService->HasSession();
  }
  std::optional<glm::ivec3> GetBreakSessionBlockPos() const;
  /// Flight-sim break-stand: request one CompleteBreakSession on next Update.
  void RequestFlightSimBreak() { FlightSimBreakRequested = true; }
  bool ConsumeFlightSimBreakRequest()
  {
    const bool requested = FlightSimBreakRequested;
    FlightSimBreakRequested = false;
    return requested;
  }

  bool AddObject(const std::string type_id, const glm::vec3 &position);

  bool PlaceObject(const std::string &prefab_name, glm::ivec3 anchorWorldPos);
  bool CanPlaceObject(const std::string &prefab_name,
                      glm::ivec3 anchorWorldPos) const;
  std::optional<glm::ivec3>
  FindObjectAnchorFromView(const glm::vec3 &position,
                           const glm::vec3 &front) const;

  void SetObjectLibrary(UObjectLibrary *library) { ObjectLibrary = library; }
  UObjectLibrary *GetObjectLibrary() const { return ObjectLibrary; }
  void SetItemDefinitionStorage(UItemDefinitionStorage *storage)
  {
    ItemDefinitions = storage;
  }
  UItemDefinitionStorage *GetItemDefinitionStorage() const
  {
    return ItemDefinitions;
  }

  WorldGenSets &GetWorldGenSets() { return WorldGenInputs.EditSettings(); }
  const WorldGenSets &GetWorldGenSets() const { return WorldGenInputs.Settings(); }
  const WorldGenInputState &GetWorldGenInputState() const noexcept { return WorldGenInputs; }
  void SetWorldGenSets(const WorldGenSets &sets);
  void SaveWorldGenSetsToDisk();
  const ObjectFeatureConfig &GetResolvedObjectFeatures() const
  {
    return WorldGenInputs.ResolvedFeatures();
  }
  void RebuildResolvedObjectFeatures();
  void RebuildWorldGenPipeline();

  void SetCreatureDefinitionStorage(
      std::shared_ptr<UCreatureDefinitionStorage> storage);
  void
  SetSkinDefinitionStorage(std::shared_ptr<USkinDefinitionStorage> storage);
  const std::shared_ptr<UCreatureDefinitionStorage> &
  GetCreatureDefinitionStorage() const
  {
    return Environment.GetCreatureDefinitionStorage();
  }
  const std::shared_ptr<USkinDefinitionStorage> &
  GetSkinDefinitionStorage() const
  {
    return Environment.GetSkinDefinitionStorage();
  }

  UCreature *GetCreature(CreatureId Id);
  const UCreature *GetCreature(CreatureId Id) const;
  bool GetControlledViewRay(glm::vec3 &eye, glm::vec3 &forward) const;
  UCreature *GetControlledCreature();
  const UCreature *GetControlledCreature() const;
  UCreature *GetPlayerCreature();
  const UCreature *GetPlayerCreature() const;
  CreatureId GetControlledCreatureId() const
  {
    return Environment.GetControlledCreatureId();
  }
  CreatureId GetPlayerCreatureId() const
  {
    return Environment.GetPlayerCreatureId();
  }
  bool SetControlledCreature(CreatureId Id);
  void ApplyLocomotionDefinitionToCamera(IUWorldCameraView &camera,
                                         const CreatureDefinition &def) const;
  glm::vec3 ResolveControlledDefaultEyeOffset() const;
  void RegisterDefaultActivityAgents();
  void SnapCreatureFeetToGround(UCreature &creature) const;

  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override;
  std::vector<ControlledCreatureInfo>
  QueryPlayersInRadius(const glm::vec3 &center, float radius) const override;
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &center,
                                            float radius) const override;
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsOverlappingVolume(const CollisionVolume &vol,
                                          CreatureId skip_id) const;
  /// Rider mount under the given feet position: (creature id, back Y).
  std::optional<std::pair<CreatureId, float>>
  FindMountCreatureUnder(const glm::vec3 &feetPos, const glm::vec3 &halfExtents,
                         CreatureId skipId) const;
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip_id) const override;
  /// Entity AABB clear of other creatures (not blocks). Prefer this name over
  /// the legacy alias.
  bool CreaturesClearAt(const glm::vec3 &body_origin,
                        const glm::vec3 &size_blocks,
                        CreatureId skip_id) const override;
  [[deprecated("Use CreaturesClearAt — checks entities only, not blocks")]]
  bool CreatureVolumeClearAt(const glm::vec3 &body_origin,
                             const glm::vec3 &size_blocks,
                             CreatureId skip_id) const
  {
    return CreaturesClearAt(body_origin, size_blocks, skip_id);
  }
  std::optional<glm::vec3> GetCreatureBodyOrigin(CreatureId id) const override;
  /// Top face under feet: highest solid in column at or below referenceFeetY
  /// (runtime pose).
  std::optional<float> QueryGroundFeetYUnder(int worldX, int worldZ,
                                             float referenceFeetY) const;
  /// Top face of the highest solid in the full column (spawn / load snap).
  std::optional<float> QueryGroundFeetYColumn(int worldX, int worldZ) const;
  std::optional<int> FindHighestSolidY(int x, int z) const;
  /// Stand cell is column top with standing clearance (step-up / landing
  /// validation).
  bool IsValidStandCell(const glm::ivec3 &cell, const PlayerCapsule &cap) const;
  /// Enough footprint samples on valid stand cells at `feetY` (blocks corner
  /// ledge / wall lip landings).
  bool IsValidStandFootprint(const glm::vec3 &eyePos, const PlayerCapsule &cap,
                             float feetY) const;
  CreatureId SpawnCreature(
      const std::string &speciesId, const glm::vec3 &bodyOrigin,
      const std::string &skinId = "",
      CreatureSpawnSource source = CreatureSpawnSource::CreativeManual);
  bool SpawnCreatureByView(const std::string &speciesId);
  bool CanSpawnCreatureByView(const std::string &speciesId);
  std::string GetCreatureSpawnBlockedHint(const std::string &speciesId);
  bool CanCreatureOccupyAt(CreatureHabitat habitat, const glm::vec3 &bodyOrigin,
                           const glm::vec3 &sizeBlocks) const override;
  bool HabitatAllowsAt(CreatureHabitat habitat, const glm::vec3 &bodyOrigin,
                       const glm::vec3 &sizeBlocks) const override;
  bool HabitatAllowsMovementAt(CreatureHabitat habitat,
                               const glm::vec3 &bodyOrigin,
                               const glm::vec3 &sizeBlocks) const override;
  bool IsWithinActivityRange(const glm::vec3 &body_origin) const override;
  bool BlocksClearAt(const glm::vec3 &bodyOrigin,
                     const glm::vec3 &sizeBlocks) const override;
  std::optional<CreatureSurfaceBelow>
  SurfaceBelow(const glm::vec3 &position) const override;
  CreatureSurroundings
  SampleSurroundings(const glm::vec3 &bodyOrigin,
                     const glm::vec3 &sizeBlocks) const override;
  std::optional<glm::vec3>
  FindRefuge(CreatureHabitat habitat, const glm::vec3 &bodyOrigin,
             const glm::vec3 &sizeBlocks) const override;
  std::optional<ForageSpot> FindForage(const CreatureDiet &diet,
                                       const glm::vec3 &position,
                                       float radius) const override;
  float GetTimeOfDayNormalized() const override;
  bool IsStormyWeather() const override;
  std::optional<glm::vec3>
  FindNearestDroppedItem(const glm::vec3 &origin, float radius) const override;
  std::optional<glm::ivec3> FindNearestBlockByName(
      const glm::vec3 &origin, int radiusXZ, int radiusY,
      const std::vector<std::string> &blockNames) const override;
  std::optional<glm::vec3>
  FindNearestWaterShore(const glm::vec3 &origin, int radiusXZ) const override;
  std::optional<CreatureId> PickCreatureByView(const glm::vec3 &eye,
                                               const glm::vec3 &front,
                                               float maxDistance) const;
  bool TryApplySkin(CreatureId target, const std::string &skinId,
                    std::string *outError = nullptr);
  void RemoveCreature(CreatureId Id);
  /// See UWorldEnvironment::GetCreatureGeneration.
  uint64_t GetCreatureGeneration() const;
  void SyncPhysicalCreatureIndex() { Environment.SyncCreatureSpatialIndex(); }
  void ForEachCreature(const std::function<void(UCreature &)> &fn);
  void ForEachCreature(const std::function<void(const UCreature &)> &fn) const;
  std::string ResolveAnimationTypeId(const UCreature &creature) const;
  const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const;
  UCreaturePosePresenterRegistry &GetPosePresenterRegistry()
  {
    return Environment.GetPosePresenterRegistry();
  }
  const UCreaturePosePresenterRegistry &GetPosePresenterRegistry() const
  {
    return Environment.GetPosePresenterRegistry();
  }
  ResolvedCreatureAppearance
  GetResolvedAppearance(const UCreature &creature) const;
  std::shared_ptr<const ResolvedCreatureAppearance>
  GetResolvedAppearanceShared(const UCreature &creature) const;
  std::string GetEffectiveAppearanceSkinId(const UCreature &creature) const;

  void LoadCreatures(const std::string &file_name);
  void SaveCreatures(const std::string &file_name);

  bool CheckBlockCollisionVolume(const CollisionVolume &vol) const;
  bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                    CreatureId skipCreatureId) const;
  bool CheckCollisionVolume(const CollisionVolume &vol,
                            CreatureId skipCreatureId = 0) const;
  bool HasGroundSupportVolume(const CollisionVolume &vol, float feetY) const;
  bool HasBodySupport(const CollisionVolume &vol) const;
  /// Moves from body origin along delta (Y, X, Z axis order).
  glm::vec3 ResolveMovementBody(const glm::vec3 &bodyOrigin,
                                const glm::vec3 &delta,
                                const glm::vec3 &currentSizeBlocks,
                                CreatureId skipCreatureId = 0) const;
  SampledFluidState SampleFluidPhysicsVolume(const CollisionVolume &vol) const;

  /// `eyePos` is camera/eye position; collision AABB derived from `cap`.
  bool CheckCollision(const glm::vec3 &eyePos, const PlayerCapsule &cap) const;
  bool CheckCollision(const glm::vec3 &eyePos, const PlayerCapsule &cap,
                      CreatureId skipCreatureId) const;
  /// Lifts eye position until the capsule no longer intersects solids.
  bool DepenetrateEye(glm::vec3 &eyePos, const PlayerCapsule &cap,
                      CreatureId skipCreatureId = 0) const;
  /// Horizontal unstick from overlapping creature AABBs.
  bool DepenetrateCreatureBodyXZ(glm::vec3 &bodyOrigin,
                                 const glm::vec3 &sizeBlocks,
                                 CreatureId skipCreatureId) const;
  bool DepenetrateBlockBodyXZ(glm::vec3 &bodyOrigin,
                              const glm::vec3 &sizeBlocks) const;
  /// Solid block directly under the player feet (for step-up / grounded
  /// checks).
  bool HasGroundSupport(const glm::vec3 &eyePos,
                        const PlayerCapsule &cap) const;
  /// Moves from eye position along delta with axis-separated resolution (Y,
  /// then X, then Z).
  glm::vec3 ResolveMovement(const glm::vec3 &eyePos, const glm::vec3 &delta,
                            const PlayerCapsule &cap,
                            CreatureId skipCreatureId = 0) const;

  CreatureId GetMovementCollisionSkipId() const
  {
    return Environment.GetControlledCreatureId();
  }

  using StepUpProbe = UWorldCollision::StepUpProbe;
  StepUpProbe ProbeStepUp(const glm::vec3 &eyePos, const glm::vec3 &horiz,
                          const PlayerCapsule &cap,
                          float maxTriggerDistance) const;
  /// Landing eye position on a step when within range; false if already on the
  /// step or blocked.
  bool GetStepUpLanding(const glm::vec3 &eyePos, const glm::vec3 &horiz,
                        const PlayerCapsule &cap, float maxTriggerDistance,
                        glm::vec3 &outLanding) const;
  /// Snap onto a 1-block ledge when within `maxTriggerDistance` of its riser
  /// (instant, one frame).
  bool TryStepUp(glm::vec3 &eyePos, const glm::vec3 &horiz,
                 const PlayerCapsule &cap, float maxTriggerDistance) const;
  void DoMovement();
  void RunLegacyPhysicsFrame();
  /// Era14: streaming/mesh phase outside locomotion (TD-ARCH-040).
  void TickWorldStreamingPhase(WorldEarlyFluidMedium fluidMedium = {});
  void UpdateIntersection(const glm::vec3 &position, const glm::vec3 &front);
  void UpdateStreaming();
  size_t GetRenderInstanceCount() const;
  size_t GetCachedBlockCount() const { return CachedBlockCount; }

  /// Raw break target along the view ray (unclamped; flight-sim bot and the
  /// block inspector read it). Player input and the outline must use
  /// IsBreakTargetInReach() as well.
  bool GetIsBlockIntersectionExists() const { return HasIntersectionBlock; }
  glm::ivec3 GetIntersectionBlockPos() const { return IntersectionBlockPos; }
  glm::ivec3 GetBreakBlockPos() const { return IntersectionBlockPos; }
  /// Raw break target exists and lies within the player's block reach.
  bool IsBreakTargetInReach() const
  {
    return HasIntersectionBlock && BreakTargetInReach;
  }
  bool HasPlaceTarget() const { return PlaceTargetActive; }
  glm::ivec3 GetPlaceBlockPos() const { return PlaceBlockPos; }

  /// The single aim ray for every "act where I look" player input (dig,
  /// place, melee, tools, grab, pick-block, workstations, throw). Same ray as
  /// the selection outline in first person, F5 and isometric (cursor).
  bool GetPlayerAimRay(PlayerAimRay &out) const;
  /// Block reach for the current mode and camera (InteractionReach.h).
  float GetPlayerBlockReach() const;
  /// Tool / held-item reach for the current mode and camera.
  float GetPlayerToolReach() const;
  /// First block along `ray` whose hit point is within `reach` of the eye.
  std::optional<BlockRayHit> RaycastAimBlock(
      const PlayerAimRay &ray, float reach,
      BlockRaycastTargetMode mode = BlockRaycastTargetMode::Pointable) const;
  /// First creature (not the player) along `ray` within `reach` of the eye;
  /// terrain in front of it blocks the pick.
  std::optional<CreatureId> PickAimCreature(const PlayerAimRay &ray,
                                            float reach) const;
  /// The active slot places a block (block entry, or an item whose use
  /// places one): the green placement outline is shown only then.
  bool IsHoldingPlaceableBlock() const;
  /// Unit direction from the eye to what the aim ray points at (first block
  /// within `maxDistance`, else a far point on the ray). Removes F5 parallax
  /// and turns the isometric cursor into a world target (throws, arrows).
  glm::vec3 GetPlayerAimDirectionFromEye(const PlayerAimRay &ray,
                                         float maxDistance = 96.0f) const;

  const FramePhaseTimings &GetFrameTimings() const { return FrameTimings; }
  FramePhaseTimings &GetFrameTimingsMutable() { return FrameTimings; }
  uint64_t GetDurationDoMovementMks() const;
  uint64_t GetDurationDrawSceneMks() const
  {
    return FrameTimings.DurationDrawSceneMks;
  }
  uint64_t GetDurationViewUpdateMks() const
  {
    return FrameTimings.DurationViewUpdateMks;
  }
  void SetWallFrameDelta(double seconds);
  double GetWallFrameDelta() const { return WallFrameDeltaSec; }
  void SetLastSwapWaitMs(double ms) { FrameTimings.LastSwapWaitMs = ms; }
  double GetLastSwapWaitMs() const { return FrameTimings.LastSwapWaitMs; }

  /// Per-frame phase timings (ms) for unaccounted breakdown in
  /// FramePerfMonitor.
  void SetLastInputMs(double ms) { FrameTimings.LastInputMs = ms; }
  void SetLastAppUpdateMs(double ms) { FrameTimings.LastAppUpdateMs = ms; }
  void SetLastWorldTickMs(double ms) { FrameTimings.LastWorldTickMs = ms; }
  void SetLastPrepareFrameMs(double ms)
  {
    FrameTimings.LastPrepareFrameMs = ms;
  }
  void SetLastRenderWindowSetupMs(double ms)
  {
    FrameTimings.LastRenderWindowSetupMs = ms;
  }
  void SetLastRenderFrameSetupMs(double ms)
  {
    FrameTimings.LastRenderFrameSetupMs = ms;
  }
  void SetLastRenderEquipmentSetupMs(double ms)
  {
    FrameTimings.LastRenderEquipmentSetupMs = ms;
  }
  void SetLastGeometryPaintMs(double ms)
  {
    FrameTimings.LastGeometryPaintMs = ms;
  }
  void SetLastFpViewmodelMs(double ms) { FrameTimings.LastFpViewmodelMs = ms; }
  void SetLastPostSceneMs(double ms) { FrameTimings.LastPostSceneMs = ms; }
  void SetLastGuiOverlayMs(double ms) { FrameTimings.LastGuiOverlayMs = ms; }
  void SetLastAutosaveMs(double ms) { FrameTimings.LastAutosaveMs = ms; }
  double GetLastAutosaveMs() const { return FrameTimings.LastAutosaveMs; }
  void SetLastRenderTotalMs(double ms) { FrameTimings.LastRenderTotalMs = ms; }
  double GetLastRenderTotalMs() const { return FrameTimings.LastRenderTotalMs; }
  double GetLastInputMs() const { return FrameTimings.LastInputMs; }
  double GetLastAppUpdateMs() const { return FrameTimings.LastAppUpdateMs; }
  double GetLastWorldTickMs() const { return FrameTimings.LastWorldTickMs; }
  double GetLastPrepareFrameMs() const
  {
    return FrameTimings.LastPrepareFrameMs;
  }
  double GetLastRenderWindowSetupMs() const
  {
    return FrameTimings.LastRenderWindowSetupMs;
  }
  double GetLastRenderFrameSetupMs() const
  {
    return FrameTimings.LastRenderFrameSetupMs;
  }
  double GetLastRenderEquipmentSetupMs() const
  {
    return FrameTimings.LastRenderEquipmentSetupMs;
  }
  double GetLastGeometryPaintMs() const
  {
    return FrameTimings.LastGeometryPaintMs;
  }
  double GetLastFpViewmodelMs() const { return FrameTimings.LastFpViewmodelMs; }
  double GetLastPostSceneMs() const { return FrameTimings.LastPostSceneMs; }
  double GetLastGuiOverlayMs() const { return FrameTimings.LastGuiOverlayMs; }

  void SetLastFluidMapCpuMs(double ms) { FrameTimings.LastFluidMapCpuMs = ms; }
  void SetLastFluidMapGpuMs(double ms) { FrameTimings.LastFluidMapGpuMs = ms; }
  void SetLastFluidMapDirtyChunks(int n)
  {
    FrameTimings.LastFluidMapDirtyChunks = n;
  }
  void SetLastFluidMapFullRebuild(bool v)
  {
    FrameTimings.LastFluidMapFullRebuild = v;
  }
  double GetLastFluidMapCpuMs() const { return FrameTimings.LastFluidMapCpuMs; }
  double GetLastFluidMapGpuMs() const { return FrameTimings.LastFluidMapGpuMs; }
  int GetLastFluidMapDirtyChunks() const
  {
    return FrameTimings.LastFluidMapDirtyChunks;
  }
  bool GetLastFluidMapFullRebuild() const
  {
    return FrameTimings.LastFluidMapFullRebuild;
  }

  void SetPhysicsProfile(PhysicsProfile profile);
  PhysicsProfile GetPhysicsProfile() const { return ActivePhysicsProfile; }
  void SetPhysicsFeatureFlags(const PhysicsFeatureFlags &flags);
  void SetPhysicsBudgets(const PhysicsBudgets &budgets);
  const PhysicsTelemetry &GetPhysicsTelemetry() const
  {
    return PhysicsTelemetryData;
  }
  PhysicsTelemetry &GetPhysicsTelemetryMutable()
  {
    return PhysicsTelemetryData;
  }
  const PhysicsBudgets &GetPhysicsBudgets() const
  {
    return PhysicsBudgetConfig;
  }
  uint64_t GetPhysicsTickCounter() const { return PhysicsTickCounter; }
  void PublishBlockPhysicsEvent(glm::ivec3 blockPos);
  void PublishNeighborPhysicsEvents(glm::ivec3 blockPos);
  void TryEnqueueFluidAt(glm::ivec3 blockPos);
  void ForceEnqueueFluidAt(glm::ivec3 blockPos);
  void WakeFluidFrontier(glm::ivec3 blockPos, int radius_blocks = 2);
  void MarkFluidRegionDirty(glm::ivec3 center, int block_radius = 1);
  void TrySeedFallingAt(glm::ivec3 blockPos);
  const PhysicsFeatureFlags &GetPhysicsFeatureFlags() const
  {
    return PhysicsFlags;
  }
  bool IsCollisionReadyAtFeet(const glm::ivec3 &feetBlock) const;

  using MovementDiagnostics = WorldMovementDiagnostics;

  const MovementDiagnostics &GetMovementDiagnostics() const
  {
    return MovementDiag;
  }

  void SetStreamingEnabled(bool enabled);
  void SetRenderDistanceChunks(int distance);
  int GetRenderDistanceChunks() const { return RenderDistanceChunks; }
  int GetEffectiveRenderDistance() const { return EffectiveRenderDistance; }
  /// Visual/effective RD + 1: promote, mesh focus, incomplete scan, recover.
  int GetStreamingFocusRadius() const
  {
    return std::max(1, EffectiveRenderDistance) + 1;
  }
  const WorldBorderConfig &GetWorldBorder() const { return WorldBorder; }
  UColumnRecordStore &GetColumnRecords() { return ColumnRecords; }
  const UColumnRecordStore &GetColumnRecords() const { return ColumnRecords; }
  float GetEffectiveFogStartRatio() const { return EffectiveFogStartRatio; }
  /// Fog horizon RD (may be tighter than mesh/visual EffectiveRenderDistance).
  int GetEffectiveFogRenderDistance() const
  {
    return EffectiveFogRenderDistance > 0 ? EffectiveFogRenderDistance
                                          : EffectiveRenderDistance;
  }
  void SetEffectiveFogRenderDistance(int distance)
  {
    EffectiveFogRenderDistance = std::max(1, distance);
  }
  /// Extra / pulled end margin for ComputeDistanceFog (0 → use RenderSettings).
  int GetEffectiveFogEndMarginBlocks(int fallback_margin) const
  {
    return EffectiveFogEndMarginBlocks > 0 ? EffectiveFogEndMarginBlocks
                                           : fallback_margin;
  }
  void SetEffectiveFogEndMarginBlocks(int margin)
  {
    EffectiveFogEndMarginBlocks = std::max(0, margin);
  }
  /// Smoothed fog range actually sent to the renderer; negative means unset.
  float GetPresentedFogHorizonBlocks() const
  {
    return PresentedFogHorizonBlocks;
  }
  float GetPresentedFogStartBlocks() const { return PresentedFogStartBlocks; }
  void SetPresentedFogRange(float start_blocks, float horizon_blocks)
  {
    PresentedFogStartBlocks = start_blocks;
    PresentedFogHorizonBlocks = horizon_blocks;
  }
  /// Unfinished/holes while near water — stronger fog + wider sky horizon.
  bool GetNearWaterUnfinishedFog() const { return NearWaterUnfinishedFog; }
  void SetNearWaterUnfinishedFog(bool enabled)
  {
    NearWaterUnfinishedFog = enabled;
  }
  float GetAltitudeAboveTerrain() const { return AltitudeAboveTerrain; }
  void SetAltitudeAboveTerrain(float altitude)
  {
    AltitudeAboveTerrain = altitude;
  }
  void UpdateFrameHitchDiagnostics(double draw_scene_mks,
                                   double view_update_mks);
  void SetChunkWriteFormat(ChunkWriteFormat format);
  ChunkWriteFormat GetChunkWriteFormat() const;
  void SetMaxLoadOpsPerFrame(int value) { MaxLoadOpsPerFrame = value; }
  void SetMaxUnloadOpsPerFrame(int value) { MaxUnloadOpsPerFrame = value; }
  UChunkStorageService &GetChunkStorage();
  const UChunkStorageService &GetChunkStorage() const;
  UWorldPersistence *GetPersistenceService() { return Persistence.get(); }
  const UWorldPersistence *GetPersistenceService() const
  {
    return Persistence.get();
  }
  UTerrainRelightCoordinator &GetRelightCoordinator() const;
  ULitApplyInstaller &GetLitApplyInstaller();
  UAsyncRelightDriver &GetAsyncRelightDriver() const;
  const std::string &GetWorldFolderPath() const;
  void SetWorldFolderPath(const std::string &path);
  bool IsStreamingEnabled() const;

  void SetRenderSettings(const RenderSettings &settings);
  const RenderSettings &GetRenderSettings() const { return Render; }
  /// CPU lighting backend (Full propagation vs Flat constant lightmap).
  IULightingPipeline &GetLightingPipeline();
  const IULightingPipeline &GetLightingPipeline() const;
  bool RequiresLightingLitGate() const;
  bool AllowsAsyncLighting() const;
  void RefreshStreamerSettings();
  void TickEnvironment(float dtSeconds);
  BiomeEnvironmentSample
  SampleBiomeEnvironmentAt(const glm::vec3 &position) const;
  /// Registry id (e.g. "forest") of the dominant biome at `position`.
  std::string DominantBiomeIdAt(const glm::vec3 &position) const;
  /// Biome of a cave at the position. `key` may name a biome added by the
  /// worldgen pack, `base` is the built-in one below it. Both are empty where
  /// caves have no biome of their own (less than 5 blocks deep).
  struct CaveBiomeIds
  {
    std::string key;
    std::string base;
  };
  CaveBiomeIds CaveBiomeAt(const glm::vec3 &position) const;
  /// True between dusk and dawn (DayNightFactor below half).
  bool IsNightTime() const override;
  WeatherSample SampleWeatherAt(const glm::vec3 &position) const;
  double GetWeatherSimulationTimeSec() const;
  void UpdateChunkWeatherState(glm::ivec3 chunk_coord,
                               const WeatherSample &weather);
  void BuildWeatherCoverageField(const glm::vec2 &center, float world_size,
                                 int resolution,
                                 std::vector<uint8_t> &out_pixels) const;
  /// Snapshot of everything the (expensive) cloud-coverage field needs, so it
  /// can be computed off the render thread with ComputeWeatherCoverageField.
  using WeatherCoverageFieldRequest = cutum::WeatherCoverageFieldRequest;
  WeatherCoverageFieldRequest MakeWeatherCoverageFieldRequest() const;
  static void
  ComputeWeatherCoverageField(const WeatherCoverageFieldRequest &request,
                              const glm::vec2 &center, float world_size,
                              int resolution, std::vector<uint8_t> &out_pixels);
  UWorldAtmosphere &GetAtmosphere() { return Atmosphere; }
  const UWorldAtmosphere &GetAtmosphere() const { return Atmosphere; }
  const EnvironmentState &GetEnvironmentState() const
  {
    return Atmosphere.GetState();
  }
  const LightingSettings &GetLightingSettings() const
  {
    return LightingSettingsData;
  }
  /// Main-thread draw consumer: renews bounded in-domain physical demand even
  /// when the caller still has a previous presentation sample to display.
  SceneLightSample RequestSceneLightSample(glm::ivec3 cell,
                                           SceneLightConsumer consumer,
                                           uint64_t consumer_identity = 0);
  void SetTimeOfDayNormalized(float value);
  void AddTimeOfDayNormalized(float delta);
  void SetTimeFrozen(bool frozen) { Atmosphere.SetTimeFrozen(frozen); }
  void SetDayLengthMinutes(float minutes);
  void SetWeather(WeatherType weather, float transitionSeconds = 45.0f);
  void SetWeatherByName(const std::string &name,
                        float transitionSeconds = 45.0f);
  void SetWeatherInternal(WeatherType weather, float transitionSeconds,
                          bool manual_override);
  void ApplyEnvironmentConfig(const EnvironmentConfig &config,
                              bool reset_weather_runtime = true);
  const EnvironmentConfig &GetEnvironmentConfig() const
  {
    return Atmosphere.GetConfig();
  }
  EnvironmentConfig &GetEnvironmentConfigMutable()
  {
    return Atmosphere.GetConfigMutable();
  }
  const WorldViewSettings &GetViewSettings() const { return ViewSettings; }
  void SetViewSettings(const WorldViewSettings &settings)
  {
    ViewSettings = settings;
    ViewSettings.Validate();
  }
  float GetCelestialHorizonFade() const;
  void SetWeatherAutoEnabled(bool enabled);
  bool IsWeatherAutoEnabled() const;
  bool HasRegionalWeather() const;
  void ClearWeatherManualOverride();
  std::string GetWeatherAutoStatusText() const;
  std::string GetWeatherName() const;
  static std::string WeatherTypeToString(WeatherType value);
  static bool WeatherTypeFromString(const std::string &value, WeatherType &out);
  void SetLightingDebugEnabled(bool enabled)
  {
    LightingSettingsData.DebugEnabled = enabled;
    if (!enabled)
    {
      LightingSettingsData.DebugMode = 0;
    }
    else if (LightingSettingsData.DebugMode == 0)
    {
      LightingSettingsData.DebugMode = 1;
    }
  }
  void SetLightingDebugMode(uint8_t mode)
  {
    LightingSettingsData.DebugMode = mode;
    LightingSettingsData.DebugEnabled = mode != 0;
  }
  void SetLightingMinAmbient(float value)
  {
    LightingSettingsData.MinAmbient = std::clamp(value, 0.02f, 0.5f);
  }
  void SetWeatherOverlayEnabled(bool enabled)
  {
    LightingSettingsData.WeatherOverlayEnabled = enabled;
  }
  void SetWeatherParticlesEnabled(bool enabled)
  {
    LightingSettingsData.WeatherParticlesEnabled = enabled;
  }
  void SetWeatherDebugMode(uint8_t mode)
  {
    LightingSettingsData.WeatherDebugMode = mode;
  }
  void EnsureDefaultCelestialBodies();
  void RefreshSkyVisualStateForRender();
  void UpdateCelestialLightingFactors();
  void ResetCelestialBodies();
  void SetStarVisibility(float value);
  void SetCloudCoverage(float value);
  void RebuildAllLightingDirtyMeshes();

  void SetLightingRelightDeferred(bool deferred)
  {
    LightingRelightDeferred = deferred;
  }
  bool IsLightingRelightDeferred() const { return LightingRelightDeferred; }
  /// Idle lit-but-dirty catch-up: MarkRelit dirties primary only (no seam
  /// flood).
  void SetSuppressRelightSeamDirty(bool suppress)
  {
    SuppressRelightSeamDirty = suppress;
  }
  bool IsSuppressRelightSeamDirty() const { return SuppressRelightSeamDirty; }
  bool ShouldDeferStreamingMeshForRelight() const
  {
    return ProceduralTemplate.AsyncRelight && !LightingRelightDeferred &&
           RequiresLightingLitGate();
  }
  void SetLightingSkylightBulkComplete(bool complete)
  {
    LightingSkylightBulkComplete = complete;
  }
  void SetCooperativeBulkGenerating(bool value)
  {
    CooperativeBulkGenerating = value;
  }
  bool IsCooperativeBulkGenerating() const { return CooperativeBulkGenerating; }
  void SetLastMovementFrameMs(double ms)
  {
    FrameTimings.LastMovementFrameMs = ms;
  }
  double GetLastMovementFrameMs() const
  {
    return FrameTimings.LastMovementFrameMs;
  }
  float GetLastMovementSpeed() const { return LastMovementSpeed; }
  void UpdateMotionState(float speed, float dt_sec);
  double GetTimeSinceMotionSec() const { return TimeSinceMotionSec; }
  /// Horizontal motion/view direction for mesh/relight forward bias (xz).
  glm::vec2 GetLastMovementDirXz() const { return LastMovementDirXz; }
  void RelightTerrainColumn(int world_x, int world_z, int min_y, int max_y,
                            bool priority_mesh = false,
                            bool include_skylight = true,
                            bool include_block_light = true);
  void RelightPlayerEdit(const std::vector<glm::ivec3> &block_positions,
                         int min_world_y);
  /// At this limit, a producer retains its request until the world has room.
  static constexpr size_t kAsyncRelightRequestLimit = 96;
  bool HasAsyncRelightAdmissionRoom() const;
  RelightCaptureInputDomain ReadDeferredRelightInput(uint64_t job_id) const noexcept;
  std::optional<RelightOwnerInputs> ReadRelightOwnerInputs() const;
  bool EnqueueAsyncTerrainColumnRelight(
      int world_x, int world_z, int min_y, int max_y,
      bool include_skylight = true, bool include_block_light = true,
      bool finalize_pending_gate = true, bool visible_draw_gate_repair = false,
      const char *audit_source = "unspecified");
  [[nodiscard]] bool EnqueueAsyncChunkSkylightRelight(glm::ivec3 chunk_coord,
                                        int frontier_iterations = 1);
  [[nodiscard]] bool EnqueueAsyncChunkRelight(glm::ivec3 chunk_coord, bool include_skylight,
                                bool include_block_light,
                                int frontier_iterations);
  int DrainAsyncRelightResults(int max_per_frame, bool priority_mesh,
                               bool enqueue_background_frontier);
  bool HasPendingAsyncRelightWork() const;
  int GetAsyncRelightInFlightCount() const;
  /// Owner-thread QA watermark; reading it never submits or retains work.
  uint64_t GetLastAssignedAsyncRelightJobIdForObservation() const
  {
    return NextAsyncRelightJobId;
  }
  size_t GetRelightCompletedSize() const;
  size_t GetRelightCompletedCapacity() const;
  uint64_t GetRelightCompletedDiscardedOverflow() const;
  /// Zero restores the automatic capacity of the live world's queue.
  void SetRelightCompletedCapacity(size_t cap);
  bool IsAsyncRelightColumnInFlight(glm::ivec2 ground_xz) const;
  void ReleaseInactiveAsyncRelightColumn(glm::ivec2 ground_xz);
  bool IsTerrainColumnRelightQueued(glm::ivec2 ground_xz) const;
  /// Add exact FIFO/ColumnFlow ownership to opt-in renderer draw-gate traces.
  void PopulateRendererRelightQueueTrace(glm::ivec2 chunk_column,
                                         VisualBlackTraceRecord &trace) const;
  /// Drop column inflight marks when the async builder has no jobs (stale set).
  void ReconcileAsyncRelightColumnInFlight();
  uint64_t GetRelightDiscardedLateCount() const;
  uint64_t GetMeshDiscardedLateCount() const;
  uint64_t GetMeshDiscardedLateEpochCount() const;
  uint64_t GetMeshDiscardedLateJobMismatchCount() const;
  int GetPlayerRelightMeshBurstFrames() const
  {
    return PlayerRelightMeshBurstFrames;
  }
  void TickPlayerRelightMeshBurst();
  /// Re-enqueue skylight for focus columns that already have a mesh but no sky.
  /// If only_column is set, prefer that column (V4 ColumnFlowExecutor).
  int RecoverUnlitFocusMeshes(int max_columns = 4,
                              const glm::ivec2 *only_column = nullptr);
  /// Idle stop: sync rebuild nearest focus column when async pool saturated.
  int SyncIdleFocusGreedyRemesh(int max_columns = 1);
  /// Clear PendingLight after mesh committed for lit focus columns.
  int ClearPendingLightAfterMeshCommitted(int max_columns = 8);
  /// Drop StickyRemeshAfterLight columns outside radius (cruise prune).
  int PruneStickyRemeshOutside(glm::ivec3 focus_ground_chunk,
                               int radius_chunks);
  struct AdmitFocusMarkRange
  {
    glm::ivec2 column;
    int min_y{0};
    int max_y{0};
  };
  /// Focus ingress: Dirty + priority relight for Lighting columns without mesh.
  int AdmitFocusMeshIngress(int max_columns = 8);
  /// Ring-scan focus for solid slices missing GreedyCache; mark Dirty only.
  /// If only_column is set, prefer that column first (V4 ColumnFlowExecutor).
  /// A concrete signed cy restricts MarkMissing to that slice. kNoChunkSlice
  /// scans the remesh band; kWholeColumnChunkSlice scans the full world height.
  int AdmitFocusVisibleMissing(int max_columns = 8,
                               glm::vec2 forward_xz = glm::vec2(0.0f),
                               const glm::ivec2 *only_column = nullptr,
                               int only_cy = kNoChunkSlice);
  /// R3 M4: ColumnFlow-owned MarkDirty — scan only; marks applied in
  /// ColumnFlow.
  void ClearAdmitFocusMarkBuffer();
  const std::vector<AdmitFocusMarkRange> &GetAdmitFocusMarkBuffer() const
  {
    return AdmitFocusMarkBuffer_;
  }
  bool IsColumnStickyRemesh(glm::ivec2 ground_xz) const;
  /// Era49: lit GPU commit clears remesh-after-lit work-set for column.
  void ClearStickyRemeshAfterLightColumn(glm::ivec2 ground_xz);
  /// Track remesh-after-lit / trusted-disk settle until mesh is presentable.
  void NoteStickyRemeshAfterLight(glm::ivec2 ground_xz);
  /// Disk light_complete flag (trusted lightmap without Capture).
  bool IsColumnDiskLightComplete(glm::ivec2 ground_xz) const;

  /// Near-focus columns waiting for first light before first mesh (plan A).
  void NotePendingLightBeforeMesh(glm::ivec3 ground, int min_y, int max_y,
                                  const char *audit_source = nullptr);
  /// Always merge coverage; false suppresses only duplicate queue admission.
  bool TryNotePendingLightBeforeMesh(glm::ivec3 ground, int min_y, int max_y,
                                     const char *audit_source = nullptr);
  /// Era23 I-V5: NotePendingLight + priority FIFO on void enqueue (ColumnFlow).
  void EnqueueVoidDarkColumnRelightNote(glm::ivec2 col_xz);
  /// Reconcile only physically proven sections; true when no work remains.
  bool ClearPendingLightBeforeMesh(glm::ivec2 ground_xz);
  /// Retire the mesh-gating range after settlement or column retirement.
  /// Persistence owns cancellation of separately scheduled bands on unload.
  void RetirePendingLightBeforeMesh(glm::ivec2 ground_xz);
  /// Current geometry proof only. Does not attest physical-light readiness.
  bool HasCurrentNoSurfaceProof(glm::ivec3 coord) const;
  bool HasCurrentColumnLightCoverage(glm::ivec2 ground_xz, int min_y,
                                     int max_y) const;
  void NoteVisibleFirstMeshRelightBand(glm::ivec2 chunk_xz, int min_y,
                                       int max_y);
  bool IsPendingLightBeforeMesh(glm::ivec2 ground_xz) const;
  /// True only when this slice overlaps the column's pending Y band and has
  /// no current per-slice light-settlement proof.
  bool IsPendingLightBeforeMeshSlice(glm::ivec3 chunk_coord) const;
  /// Stamp a validated lighting calculation on one loaded chunk slice.
  void NoteChunkSliceLightCalculationSettled(glm::ivec3 chunk_coord);
  /// True only for a current, validated calculation stamp; revision zero is
  /// valid when the calculation completed without changing the light field.
  bool HasCurrentChunkSliceLightSettlement(glm::ivec3 chunk_coord) const;
  /// Current published zero-quad geometry with matching calculated light.
  bool HasCurrentOccludedSlicePublication(glm::ivec3 chunk_coord) const;
  bool HasPendingLightBeforeMeshNear(glm::ivec3 focus_ground_horiz,
                                     int radius_chunks) const;
  size_t GetPendingLightBeforeMeshCount() const
  {
    return PendingLightBeforeMesh.size();
  }
  int GetPendingTerrainRelightFifoCount() const;
  TerrainRelightQueueSizes GetTerrainRelightQueueSizes() const;
  static bool IsColumnHistoryDiagnosticsEnabled();
  std::string FormatColumnHistoryWindow() const;
  /// Retire proved ranges toward the soft cap with a bounded scan.
  int ReconcilePendingLightUnderPressure(int soft_cap);
  int TrimFarRelightFifoFarthest(glm::ivec3 focus_ground_horiz, int soft_cap);
  int CountPendingLightBeforeMeshNear(glm::ivec3 focus_ground_horiz,
                                      int radius_chunks) const;
  /// Fill out with PendingLight focus columns (nearest first, capped).
  int CollectPendingLightFocusColumns(glm::ivec3 focus_ground_horiz,
                                      int radius_chunks,
                                      std::vector<glm::ivec2> &out,
                                      int max_cols) const;
  /// Fill out with StickyRemeshAfterLight columns under focus.
  int CollectStickyRemeshFocusColumns(glm::ivec3 focus_ground_horiz,
                                      int radius_chunks,
                                      std::vector<glm::ivec2> &out,
                                      int max_cols) const;
  /// Focus columns with greedy mesh that still have stale dark faces.
  int CollectStaleDarkFocusColumns(glm::ivec3 focus_ground_horiz,
                                   int radius_chunks,
                                   std::vector<glm::ivec2> &out,
                                   int max_cols) const;
  /// Nearest drawable columns blocked by stale light or unapplied OpenSky.
  /// Includes columns with existing repair owners and reports the Y range.
  int CollectDrawGateRelightTargets(glm::ivec3 focus_ground_chunk,
                                    int radius_chunks,
                                    std::vector<DrawGateRelightTarget> &out,
                                    int max_cols) const;
  /// Queue one exact mesh-only repair after the draw gate observes that its
  /// resident slice has a current settled field and stale baked light.
  bool QueueSettledDrawGateMeshRepair(glm::ivec3 chunk_coord,
                                      bool *out_queued = nullptr);
  /// True while an exact settled draw-gate mesh repair ticket is still needed.
  bool IsSettledDrawGateMeshRepairPending(glm::ivec3 chunk_coord) const;
  /// Remember a mesh rejected by a renderer draw gate so streaming can repair
  /// the exact visible slice on its next update.
  void NoteRendererDrawGateRejection(glm::ivec3 chunk_coord);
  /// True while a renderer draw-gate rejection is recent enough to own repair.
  bool WasRecentlyRendererDrawGateRejected(glm::ivec3 chunk_coord) const;
  /// Focus columns with greedy mesh that still have fully-dark faces (void-edge
  /// debt: mesh dark and light field 0 — needs Relight, not remesh alone).
  int CollectFullyDarkFocusColumns(glm::ivec3 focus_ground_horiz,
                                   int radius_chunks,
                                   std::vector<glm::ivec2> &out,
                                   int max_cols) const;
  /// N04 autopsy I3a: ticketed FullyDark stalled (Contains ∧ ¬Progress) on mid
  /// ring → MarkDirty (not Priority). Cap max_dirty chunks; returns dirty
  /// count.
  int RemeshTicketedFullyDarkStalledNearFocus(glm::ivec3 focus_ground_horiz,
                                              int radius_chunks, int max_dirty);
  /// "(cx,cz),..." for PendingLightBeforeMesh inside focus (max_cols cap).
  std::string FormatPendingLightFocusColumns(glm::ivec3 focus_ground_horiz,
                                             int radius_chunks,
                                             int max_cols = 12) const;
  /// Focus columns with GreedyMesh and PendingLightBeforeMesh (sticky black).
  int CountBlackStickyFocusMeshes(
      glm::ivec3 focus_ground_chunk, int radius_chunks,
      std::size_t *out_scanned_columns = nullptr,
      std::size_t *out_y_slice_checks = nullptr) const;
  int CountProvisionalLightPreviewFocusMeshes(
      glm::ivec3 focus_ground_chunk, int radius_chunks,
      std::size_t *out_scanned_mesh_entries = nullptr) const;
  /// Era16 TD-052: focus columns with drawable dark/stale mesh (user-visible
  /// black), independent of StickyRemeshAfterLight.
  /// out_no_ticket = VB ∧ ¬Contains ∧ ¬Progress ∧ ¬Sticky.
  /// out_progress = VB ∧ (Contains ∨ Progress ∨ Sticky).
  /// out_stalled = VB ∧ Contains ∧ ¬Progress ∧ ¬Sticky (queued, no mesh/light
  /// work yet). ticketed_consume_scan: skip columns without
  /// ticket/progress/sticky (FZ2.5-Perf3).
  VisibleBlackFocusCounts
  CountVisibleBlackFocusMeshes(glm::ivec3 focus_ground_chunk, int radius_chunks,
                               bool ticketed_consume_scan = false,
                               int vb_stable_frames = 0) const;
  /// Legacy wrapper — fills optional out params from
  /// CountVisibleBlackFocusMeshes.
  int CountVisibleBlackFocusMeshes(glm::ivec3 focus_ground_chunk,
                                   int radius_chunks, int *out_no_ticket,
                                   int *out_progress, int *out_stalled,
                                   bool ticketed_consume_scan,
                                   int vb_stable_frames) const;
  /// Era17: Dirty / Inflight|Queued|Kicked / PendingLight for a column.
  bool ColumnHasRepairProgress(glm::ivec2 ground_xz) const;
  /// FZ2.6-P1: do not re-ticket until GPU mesh applied for column.
  bool ShouldDeferRepairReticketUntilGpuApplied(glm::ivec2 ground_xz) const;
  /// PendingLight columns that already have a greedy mesh (dark preview).
  int CountPendingDarkFocusMeshes(
      glm::ivec3 focus_ground_chunk, int radius_chunks,
      std::size_t *out_scanned_columns = nullptr,
      std::size_t *out_y_slice_checks = nullptr) const;
  /// Re-queue priority relight for PendingLightBeforeMesh columns under focus.
  int PromotePendingLightRelightsNear(glm::ivec3 focus_ground_horiz,
                                      int radius_chunks);
  /// Promote terrain-column FIFO near focus (ColumnFlow PromoteRelight only).
  int PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground_horiz,
                                       int radius_chunks);
  void
  PromotePendingLightBeforeMesh(const std::vector<glm::ivec3> &relit_chunks,
                                bool priority_mesh);

  void SetColumnEmergeState(glm::ivec3 ground, ColumnEmergeState state);
  ColumnEmergeState GetColumnEmergeState(glm::ivec3 ground) const;
  void ClearColumnEmergeState(glm::ivec2 ground_xz);
  /// Sample logger-only column/job/demand census at a bounded time cadence.
  void SampleColumnEmergeStageTelemetry();
  /// Run the bounded demand-store upkeep independently of telemetry census.
  void MaintainChunkRenderDemandStore();
  void MaintainChunkRenderDemandStore(double now_ms);
  /// Current section calculation/no-surface/known-AIR aggregate; coarse emerge
  /// labels cannot certify light readiness.
  bool IsColumnLitReady(glm::ivec3 ground) const;
  /// True when column may unlock outer streaming rings (LitReady+).
  bool IsColumnVisualReadyForRing(glm::ivec3 ground) const;
  /// Completed current section publications and light inputs across the full
  /// profile. Draw permission/retained predecessors use GetColumnRenderableState.
  bool IsColumnRenderReady(glm::ivec3 ground) const;
  struct ColumnReadiness
  {
    bool lit{};
    bool render{};
  };
  /// One query for the column stage. Neither answer is retained across updates.
  ColumnReadiness GetColumnReadiness(glm::ivec3 ground) const;
  /// Canonical resident-section publication completion. AIR/no-surface needs
  /// retirement of all old cube/packed/Cross draws; field demand is separate.
  bool HasCurrentChunkSlicePublication(glm::ivec3 chunk_coord) const;
  /// R4.6.1: Streamer TerrainCompleteCache on ring probes (fallback raw
  /// complete).
  bool IsTerrainColumnCompleteFast(glm::ivec3 ground) const;
  /// P2: single cy-slice may draw when meshed/Pending even if siblings missing.
  bool IsChunkSliceRenderReady(glm::ivec3 chunk_coord) const;
  /// Keep a dark drawable visible with an ambient floor while its owned light
  /// repair is pending, until a correctly lit image is published.
  bool ShouldDrawProvisionalLightPreview(glm::ivec3 chunk_coord) const;
  /// The streaming tick epoch may contain state changes before the renderer
  /// consumes the frame. Drop readiness decisions at the render-frame boundary.
  void InvalidateChunkSliceRenderReadyMemo() const;
  /// Full draw-gate state including repair-ticket flag (TD-ARCH-028).
  ColumnRenderableState GetColumnRenderableState(glm::ivec2 ground_xz) const;
  /// Focus columns that are loaded but not yet safe to render.
  int CountUnfinishedVisualNear(glm::ivec3 focus_ground_chunk,
                                int radius_chunks) const;
  FocusRingVisualCensus GetFocusRingVisualCensus() const;
  /// True when current geometry/light publication has only unsettled face debt.
  bool HasStablePublishedFaceDebt(glm::ivec3 coord) const;
  /// Pre-admission record bounds for this world and request.
  ColumnWorldRecordDomain ReadWorldRecordDomain(int max_n) const noexcept;
  /// A37 H2: owned desire→admit for unfinished keys (replaces Kick as writer).
  /// Returns number of NewDemand/MarkDirty admits this call.
  int AdmitUnfinishedVisualDemand(int max_n = 8);
  /// A36 S6 / A37 H6: symptom Kick — OFF unless CUBA_KICK_UNFINISHED=1.
  void KickUnfinishedVisualRemesh(int max_n = 4);
  /// Cruise wall P3: invalidate unfinished ring cache (focus shift / mesh
  /// events).
  void InvalidateUnfinishedVisualCache() const;
  void NoteUnfinishedColumnDirty(glm::ivec2 col) const;
  /// Harvest per-frame unfinished cache counters into telem.
  void HarvestUnfinishedPrepTelem(PhysicsTelemetry &tele) const;
  /// Cached unfinished sample from UpdateStreaming (avoid dual full scans).
  int GetLastUnfinishedVisualSample(bool *out_valid = nullptr) const;
  void SetLastUnfinishedVisualSample(int count) const;
  struct VisibleBlackFocusSample
  {
    uint64_t frame_epoch{0};
    int focus_n{0};
    int no_ticket_n{0};
    int progress_n{0};
    int stalled_n{0};
    bool valid{false};
  };
  void SetVisibleBlackFocusSample(const VisibleBlackFocusSample &sample) const;
  VisibleBlackFocusSample GetVisibleBlackFocusSample() const;
  /// Phase 5.7.6: dirty-ring invalidate between full VB cadences.
  void InvalidateVisibleBlackFocusSample() const;
  bool ConsumeVisibleBlackFocusSampleDirty() const;
  /// Closeout Phase B: same-frame focus-ring visual sample (epoch-gated).
  struct FocusRingVisualSample
  {
    uint64_t frame_epoch{0};
    int pending_light{0};
    int dirty_n{0};
    int black_sticky{0};
    int provisional_light_preview{0};
    int unfinished{0};
    int visible_black_focus_n{0};
    int visible_black_no_ticket_n{0};
    int column_loaded_no_mesh_n{0};
    bool valid{false};
  };
  const FocusRingVisualSample &GetFocusRingVisualSample() const;
  void SetFocusRingVisualSample(const FocusRingVisualSample &sample) const;
  uint64_t GetStreamingFrameEpoch() const { return StreamingFrameEpoch; }
  const UWorldStreaming *GetStreamingService() const { return Streaming.get(); }
  UColumnFlowExecutor &GetColumnFlowExecutor();
  const UColumnFlowExecutor &GetColumnFlowExecutor() const;
  template<class Inspector> void InspectCatalogDomain(Inspector &out) const {
    out.BlockStorage(BlockDefinitions,"world");out.Merge(BlockMergeRegistry);out.TextureCubes(TextureCubeInstance);
    out.Registry(BlockRegistry.get());out.FeaturesValue(GetResolvedObjectFeatures());
    out.MeshService(MeshService.get());out.Streaming(Streaming.get());out.Persistence(Persistence.get());
    out.Relight(AsyncRelight.get());out.Coop(CoopSession.get());
    if (ReturnedRelightResult) out.RelightResult(*ReturnedRelightResult);
  }
  void AdvanceStreamingFrameEpoch() { if(StreamingFrameEpoch!=UINT64_MAX)++StreamingFrameEpoch; }
  /// Split unfinished focus by movement/view forward (dot>=0 ahead, else
  /// behind).
  void CountUnfinishedVisualByFacing(glm::ivec3 focus_ground_chunk,
                                     int radius_chunks, glm::vec2 forward_xz,
                                     int &out_ahead, int &out_behind) const;
  /// Authoritative mesh gate: LitReady+ or underfeet first-mesh preview.
  bool MayMeshColumn(glm::ivec3 ground, bool underfeet_preview) const;
  /// Centralized focus-ring drain: promote pending relight + clear lit-ready
  /// pending after mesh. Does not Recover/Admit (those stay watchdogs).
  int DrainFocusVisualWork(glm::ivec3 focus_ground_horiz, int radius_chunks,
                           int clear_pending_budget);
  /// Supplemental async relight FIFO drain (adds to RelightDrainMs). Used by
  /// MeshEmerge cold-hole same-tick promote→drain so SoftDefer can lift.
  void DrainTerrainRelightQueueBudget(int max_columns);
  void RecoverPendingLightWork(int max_admissions);
  /// Idle sync relight for focus pending columns that already have preview
  /// mesh.
  int DrainIdleFocusPendingLight(glm::ivec3 focus_ground_horiz,
                                 int radius_chunks, int max_columns);
  /// Break-glass for frozen pending focus light. With AsyncRelight: priority
  /// FIFO enqueue only (no sync RelightTerrainColumn — manual 164613 hitch).
  /// Without AsyncRelight: sync RelightTerrainColumn (outer ring first).
  int DrainIdleFocusPendingLightSync(glm::ivec3 focus_ground_horiz,
                                     int radius_chunks, int max_columns);
  /// Commit-time skylight seed is only safe when the neighbor ring is loaded.
  bool CanSeedSkylightAtCommit(glm::ivec3 ground) const;

  void SetStepUpEnabled(bool enabled) { StepUpEnabled = enabled; }
  bool IsStepUpEnabled() const { return StepUpEnabled; }

  void SetFoliageClimbEnabled(bool enabled) { FoliageClimbEnabled = enabled; }
  bool IsFoliageClimbEnabled() const { return FoliageClimbEnabled; }
  bool IsFoliageFluidBlock(BlockId id) const;

  void SetEntityCollisionEnabled(bool enabled)
  {
    Collision.SetEntityCollisionEnabled(enabled);
  }
  /// Riding: turn the rider (position around the mount + view) with the mount.
  void SetRiderYawCarryEnabled(bool enabled) { RiderYawCarryEnabled = enabled; }
  bool IsRiderYawCarryEnabled() const { return RiderYawCarryEnabled; }
  bool RiderYawCarryEnabled{false};
  bool IsEntityCollisionEnabled() const
  {
    return Collision.IsEntityCollisionEnabled();
  }

  void SetActivityTickHz(float hz);
  /// `gameplay.creature_scheduler`: off brings back brains that stop on hitch
  /// frames and bodies that all move on every frame.
  void SetCreatureSchedulerEnabled(bool enabled);
  /// `gameplay.creature_habitat_survival`: creatures outside their element try
  /// to get back and die in the end; flyers cruise and perch.
  void SetCreatureHabitatSurvivalEnabled(bool enabled)
  {
    CreatureHabitatSurvivalEnabled = enabled;
  }
  bool IsCreatureHabitatSurvivalEnabled() const
  {
    return CreatureHabitatSurvivalEnabled;
  }
  bool CreatureHabitatSurvivalEnabled{true};
  /// `gameplay.creature_groups`: herds, schools, flocks and packs.
  void SetCreatureGroupsEnabled(bool enabled) { CreatureGroupsEnabled = enabled; }
  bool IsCreatureGroupsEnabled() const { return CreatureGroupsEnabled; }
  UCreatureGroupRegistry &GetCreatureGroups()
  {
    return Environment.GetCreatureGroups();
  }
  const UCreatureGroupRegistry &GetCreatureGroups() const
  {
    return Environment.GetCreatureGroups();
  }
  bool CreatureGroupsEnabled{true};
  bool IsVisibleToPlayer(const glm::vec3 &origin, float height) const
  {
    return Environment.IsVisibleToPlayer(origin, height);
  }
  void NoteCreatureKilled(CreatureId killer, const UCreature &victim)
  {
    if (CreatureEcologyEnabled)
    {
      Environment.GetCreatureEcology().NoteKill(*this, killer, victim);
    }
    Environment.NoteCreatureKilledFactions(killer, victim);
  }
  /// `gameplay.creature_ecology`: hunger, grazing, hunting and spawning by
  /// food and prey.
  void SetCreatureEcologyEnabled(bool enabled)
  {
    CreatureEcologyEnabled = enabled;
  }
  bool IsCreatureEcologyEnabled() const { return CreatureEcologyEnabled; }
  UWorldEnvironment &Creatures() { return Environment; }
  const UWorldEnvironment &Creatures() const { return Environment; }
  UCreatureActivityDirector &GetCreatureActivityDirector()
  {
    return Environment.GetActivityDirector();
  }
  const UCreatureActivityDirector &GetCreatureActivityDirector() const
  {
    return Environment.GetActivityDirector();
  }
  class UWorldItemSystem &GetItemSystem();
  const class UWorldItemSystem &GetItemSystem() const;
  /// World-owned crafting service (MP-0 #1: no global singleton).
  class UWorldCraftingService &GetCraftingService();
  const class UWorldCraftingService &GetCraftingService() const;
  /// World-owned sparse interactive block state store (doors, beds, chests,
  /// campfires; MP-0 #1 & #4).
  UWorldBlockStateStore &GetBlockStateStore() { return BlockStates; }
  const UWorldBlockStateStore &GetBlockStateStore() const
  {
    return BlockStates;
  }
  /// World-owned settlement/POI registry, chunk-dormant bot store, and
  /// dynamic encounter spawner (MP-0 #1 & #5).
  class UWorldPoiRegistry &GetPoiRegistry();
  const class UWorldPoiRegistry &GetPoiRegistry() const;
  class UChunkDormantBotStore &GetDormantBotStore();
  const class UChunkDormantBotStore &GetDormantBotStore() const;
  class UEncounterSpawner &GetEncounterSpawner();
  const class UEncounterSpawner &GetEncounterSpawner() const;
  /// World-owned NPC trade & fishing services (MP-0 #1 & #6).
  class UTradeService &GetTradeService();
  const class UTradeService &GetTradeService() const;
  class UFishingService &GetFishingService();
  const class UFishingService &GetFishingService() const;
  void SetBotWorldEditPolicy(BotWorldEditPolicy policy)
  {
    BotWorldEdits = policy;
  }
  BotWorldEditPolicy GetBotWorldEditPolicy() const { return BotWorldEdits; }

  /// Active NPC dialog sessions (`npcId -> playerId`) so NPCs pause and face
  /// the interacting player (MP-0 #2/#6 multi-player safe).
  void SetActiveDialogNpc(CreatureId npcId, CreatureId playerId);
  void ClearActiveDialogNpc(CreatureId npcId);
  CreatureId GetDialogPartnerForNpc(CreatureId npcId) const noexcept;

  /// World-owned transient HUD notification queue drained by UApplication.
  void PushHudMessage(std::string message);
  std::string ConsumePendingHudMessage();

  /// Synchronizes visual doorway blocks when BlockStates door open state changes.
  void SyncDoorStateVisual(const glm::ivec3 &basePos);

  UCreatureEcology &GetCreatureEcology()
  {
    return Environment.GetCreatureEcology();
  }
  const UCreatureEcology &GetCreatureEcology() const
  {
    return Environment.GetCreatureEcology();
  }
  bool CreatureEcologyEnabled{true};
  /// `gameplay.creature_bonds`: trust, feeding by hand, pets and young. Food
  /// is known to the ecology, so there is none of it without.
  void SetCreatureBondsEnabled(bool enabled) { CreatureBondsEnabled = enabled; }
  bool IsCreatureBondsEnabled() const
  {
    return CreatureBondsEnabled && CreatureEcologyEnabled;
  }
  UCreatureBonds &GetCreatureBonds() { return Environment.GetCreatureBonds(); }
  const UCreatureBonds &GetCreatureBonds() const
  {
    return Environment.GetCreatureBonds();
  }
  UFactionSystem &GetFactionSystem() { return Environment.GetFactionSystem(); }
  const UFactionSystem &GetFactionSystem() const
  {
    return Environment.GetFactionSystem();
  }
  FactionId ResolveCreatureFaction(const UCreature &creature) const
  {
    return Environment.ResolveCreatureFaction(creature);
  }
  void NoteCreatureHurt(CreatureId attacker, UCreature &victim)
  {
    if (IsCreatureBondsEnabled())
    {
      Environment.GetCreatureBonds().NoteHurt(*this, attacker, victim);
    }
    Environment.NoteCreatureHurtFactions(attacker, victim);
  }
  bool MoveCreatureUnseen(UCreature &creature, const glm::vec3 &beside)
  {
    return Environment.MoveCreatureUnseen(creature, beside);
  }
  bool CreatureBondsEnabled{true};
  bool CreatureSchedulerEnabled{true};
  BotWorldEditPolicy BotWorldEdits{BotWorldEditPolicy::Role};

  static bool HasPersistedTerrainOnDisk(const std::string &world_folder_path);

  void ClearCreaturesAndUsers();

  friend class UWorldViewBinding;
  friend class UWorldAimService;
  friend class UWorldSimulationTick;
  friend class ActorStorageCensus;
  friend class UMovementDiagnosticsRecorder;
  friend class UBlockPlacementService;
  friend class UBlockBreakService;
  friend class UWorldPoiRegistry;

private:
  auto MakeStoredSyncEnterVisualGateQuiesceFlags0();

  void TraceRelightWatchdog();
  bool CanRecoverUnlitFocusMeshes(int max_columns) const;
  bool HasMeshOrFirstMeshOwner(glm::ivec3 coord) const;
  bool ColumnHasMeshOrGpuOwner(glm::ivec3 coord) const;
  void AdjustColumnEmergeTelemetryCount(ColumnEmergeState state, int delta);

  /// Track dark drawable slices that must receive a post-OpenSky publication.
  void NoteOpenSkyRepairTargets(glm::ivec2 column, int min_y, int max_y,
                                uint64_t event_id);

  /// Keep generic FirstMesh recovery off stable peer-waiting coverage debt.
  void EnsureVisualRepairDirtyPriority(glm::ivec3 coord);

  friend class UWorldCooperativeSession;
  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct StreamingSchedulerReinitProbe;
  friend struct WorldOwnedStorageProbe;
  friend struct TerrainReadAdmissionSourceProbe;
  friend struct TerrainSaveAdmissionSourceProbe;
  friend struct TerrainIoInstallSourceProbe;
  friend struct CooperativeTerrainBoundsSourceProbe;
  friend struct CooperativeTerrainInputSourceProbe;
  friend struct CooperativeTerrainDirectSourceProbe;
  friend struct CooperativeTerrainWorkerSourceProbe;
  friend struct CooperativeTerrainHandoffSourceProbe;
  friend struct TerrainCreatorGenerationContextProbe;
  friend struct CooperativeTerrainLifecycleSourceProbe;
  RelightRequestAdmission MakeRelightAdmission(const RelightJobSpec &input, uint64_t job_id,
      const RelightJobSpec *predecessor, RelightRequestAdmission::Path path) const noexcept;
  friend struct ColumnRecordNativeWriterProbe;
  friend struct CoordinatorPhysicalWriterProbe;
  friend struct CoordinatorCoverageWriterProbe;
  friend struct WorldInputsWorldBindingProbe;
  friend struct WorldOwnedStorageInspector;
  friend struct CatalogMeshSources;
  friend struct MemberCallbackStorageInspector;
  friend struct CallbackRootSourceProbe;
  void RebuildWorldGenPipelineFromResolvedSources();
  friend struct WorldKnownAirVersionCallback;
  friend struct WorldColumnMeshDirtyCallback;
  friend struct WorldPopulationInvalidationCallback;
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);
  friend class UWorldStreaming;
  friend class UWorldVisualReadinessService;
  friend class UEnterWarmupCoordinator;
  std::optional<int> RecheckInnerMissingMeshes(glm::ivec3 focus, int radius) const;
  void ResetColumnHistoryWindows();
  friend class UWorldPersistence;
  friend class UWorldMetadataStore;
  friend class UChunkEmergeCoordinator;
  friend class ULitApplyInstaller;
  friend class UAsyncRelightDriver;
  friend class UTerrainRelightQueue;
  friend class UTerrainRelightCoordinator;

  bool CheckPositionFree(const glm::vec3 &position, float size = 1.0) const;
  std::optional<glm::vec3>
  FindNearestFreeCubePosition(const glm::vec3 &position, const glm::vec3 &front,
                              const PlayerCapsule &cap) const;

  bool AddObjectByView(const glm::vec3 &position, const glm::vec3 &front);
  bool PlaceActiveObjectByView(const glm::vec3 &position,
                               const glm::vec3 &front);
  bool DelObjectByView(const glm::vec3 &position, const glm::vec3 &front);

  void LoadUsers(const std::string &file_name);
  void SaveUsers(const std::string &file_name);
  void LinkUsersToPlayerCreatures();
  void ResetCreaturesBeforeEntityLoad();

  void LoadInitialStreamingChunks();

  void LoadWorldData(const std::string &file_name);
  void SaveWorldData(const std::string &file_name);

  void GenerateWorldBlocks();
  void RebuildBlockMesh();
  void InitStreamerCallbacks();
  void TickAsyncChunkSystems();
  /// PERF holes A2: chunks populated while neighbor meshes were already
  /// built (streaming arrival) must invalidate those neighbor meshes — the
  /// mesher culled/kept faces against the then-absent chunk. The population
  /// signal arrives from IO/generation threads; drain on the main tick.
  void SubscribeChunkPopulationInvalidation();
  void DrainChunkPopulationInvalidations();
  // Unbounded storage, bounded consumer: a busy frame defers events, never
  // retires geometry obligations that have not reached their neighbors.
  UCompletedJobQueue<glm::ivec3> ChunkPopulationPending_;
  void DrainAsyncRelightResults();
  void TickMeshEmerge();
  void ApplyUserToCamera(const std::shared_ptr<UUser> &user);
  bool IsReasonablePlayerPosition(const glm::vec3 &position) const;
  void SanitizeUserPosition(const std::shared_ptr<UUser> &user);
  // Phase 6 fluid facade slice: isolate placement/break flood policy.
  bool TryAddFluidObject(glm::ivec3 blockPos, BlockId liquidId);
  void ApplyBreakSiteFluidFlood(glm::ivec3 blockPos,
                                std::vector<glm::ivec3> &mesh_touch_blocks);
  void UpdateEditRelightTelemetry();
  void ApplyEditFastRelight(const std::vector<glm::ivec3> &block_positions,
                            PhysicsEditInvalidations *batch = nullptr);
  bool EnqueueAsyncPlayerRelight(const std::vector<glm::ivec3> &block_positions,
                                 int min_world_y);
  bool HasAsyncRelightJobIdRoom() const;
  void EnsureAsyncRelightBuilder();
  void CancelAsyncRelightWork();
  /// primary_grounds: column XZ whose light job completed — only these clear
  /// PendingLightBeforeMesh (when finalize_pending_gate). Neighbors remesh
  /// seams.
  void MarkRelitChunksForMesh(const std::vector<glm::ivec3> &relit_chunks,
                              bool priority_mesh,
                              const std::vector<glm::ivec2> &primary_grounds,
                              bool finalize_pending_gate = true,
                              bool primary_only = false,
                              bool visible_draw_gate_repair = false);
  /// FZ2.7-B3: apply planner output (MarkRelit refactor).
  void ExecuteLitApplyPlan(const LitApplyPlan &plan, const glm::ivec2 &column,
                           const glm::ivec3 &ground, bool finalize_gate,
                           bool light_repair_reserved);
  ColumnRecordBirthProducer MakeColumnRecordBirthProducer(
      ColumnRecordProducerKind kind,const void *input,glm::ivec3 position,
      uint64_t protocol,uint64_t items,int min_y=0,int max_y=0) const noexcept;
  void EnsurePlayerOnGround();
  std::optional<size_t> GetFreeTerrainColumnsForEdit() const;
  bool CanEditTerrainAt(glm::ivec3 block_pos) const;
  void MarkBlockChunkDirty(glm::ivec3 blockPos,
                           bool sync_neighbor_chunks = false,
                           bool sync_light_ring = false,
                           PhysicsImmediateBatch *batch = nullptr);
  void MarkBlocksChunkDirtyBatch(const std::vector<glm::ivec3> &block_positions,
                                 bool sync_neighbor_chunks = false,
                                 bool sync_light_ring = false,
                                 bool collect_break_diag = false);
  void MarkBlockChunkDirtyFromPhysics(glm::ivec3 blockPos);
  void MarkFluidChangeDirty(glm::ivec3 blockPos);
  void MarkFluidFloodMeshDirty(glm::ivec3 blockPos,
                               const std::vector<glm::ivec3> &filled_blocks);
  void UpdatePhysicsQueueStats(const BlockUpdateQueueStats &blockStats,
                               const FluidUpdateSetStats &fluidStats);
  void AccumulateFallingStats(const FallingBlocksStats &stats);
  void AccumulateFluidStats(const FluidSpreadStats &stats);
  void ConfigurePhysicsServices();
  bool IsWithinLiquidUpdateRadius(glm::ivec3 blockPos) const;
  void MarkColumnMeshDirty(int world_x, int world_z, int min_y, int max_y);
  void MarkTerrainChunkMeshDirty(glm::ivec3 groundChunkCoord, int min_y,
                                 int max_y);
  void
  MarkTerrainChunkMeshDirtySeamed(glm::ivec3 groundChunkCoord, int min_y,
                                  int max_y,
                                  bool include_horizontal_neighbors = true);
  void SaveMovementDiagnostics(const std::string &file_name) const;
  void ResetMeshLoadDiagnostics();
  void TickMeshLoadDiagnostics();

  std::string WorldName;
  /// Read before anything sets it when a world folder has no metadata.
  glm::vec3 SpawnPoint{0.f};
  bool OwnershipWriteBlocked{false};
  bool OwnershipRecoveryNotice{false};
  bool PlayerDead{false};
  bool HardcoreDead{false};
  std::string LastDeathCause;
  bool AllowCheats{true};
  bool KeepInventory{true};
  std::string CurrentUserName;
  uint32_t WorldSeed{12345};
  std::string TerrainType{"heightmap"};
  ThrowSettings ThrowRules;
  WorldGameMode GameMode{WorldGameMode::Creative};
  WorldDifficulty Difficulty{WorldDifficulty::Normal};
  ProceduralSettings ProceduralTemplate;
  std::unique_ptr<IUWorldGenPipeline> WorldGen;
  size_t CachedBlockCount{0};
  bool BlockWorldReady{false};
  int PhysicsSuspendFrames{0};
  bool AllowProceduralFill{true};
  bool HasPersistedSave{false};
  bool LoadedFromChunkSave{false};
  std::vector<std::string> ResourcePacksEnabled;
  std::vector<std::string> ResourcePacksPrimary;
  std::vector<std::string> ResourcePacksSecondary;
  std::string WorldgenOwnerPackId;
  std::string CatalogFingerprint;
  std::function<void()> OnAfterWorldDataLoaded;
  std::function<void()> OnBlockRegistryChangedCallback;
  std::function<void()> OnCreatureCatalogChangedCallback;

  std::map<std::string, std::shared_ptr<UUser>> Users;

  UWorldEnvironment Environment;
  std::unique_ptr<class UWorldItemSystem> ItemSystem;
  mutable std::unique_ptr<class UWorldCraftingService> CraftingService;
  mutable std::unique_ptr<class UWorldPoiRegistry> PoiRegistry;
  mutable std::unique_ptr<class UChunkDormantBotStore> DormantBotStore;
  mutable std::unique_ptr<class UEncounterSpawner> EncounterSpawner;
  mutable std::unique_ptr<class UTradeService> TradeService;
  mutable std::unique_ptr<class UFishingService> FishingService;

  std::shared_ptr<UTextureCubeStorage> TextureCubeInstance;
  std::unique_ptr<UWorldViewBinding> ViewBinding;
  UObjectLibrary *ObjectLibrary{nullptr};
  UItemDefinitionStorage *ItemDefinitions{nullptr};
  WorldGenInputState WorldGenInputs;

  std::shared_ptr<UBlockDefinitionStorage> BlockDefinitions;
  std::shared_ptr<class UBlockMergeRegistry> BlockMergeRegistry;
  std::unique_ptr<UBlockRegistry> BlockRegistry;
  UBlockWorld BlockWorld;
  UWorldBlockStateStore BlockStates;
  std::unordered_map<CreatureId, CreatureId> ActiveDialogNpcs;
  std::vector<std::string> PendingHudMessages;
  bool SyncingDoorVisual{false};
  UWorldCollision Collision;
  UBlockCountTracker BlockCounter;

public:
  std::shared_ptr<USharedCpuJobPool> EnsureSharedCpuJobPool();
  const std::shared_ptr<USharedCpuJobPool> &GetSharedCpuJobPool() const
  {
    return SharedCpuPool;
  }

private:
  // Shared CPU worker pool must outlive MeshService, Streaming, and AsyncRelight
  // so every priority lane drains and unregisters before worker threads join.
  std::shared_ptr<USharedCpuJobPool> SharedCpuPool;
  std::unique_ptr<UWorldMeshService> MeshService;
  std::unique_ptr<UWorldStreaming> Streaming;
  std::unique_ptr<UWorldPersistence> Persistence;
  std::unique_ptr<UAsyncRelightBuilder> AsyncRelight;
  RelightRetryQueue DeferredRelightRetries;
  std::optional<RelightComputeResult> ReturnedRelightResult;
  bool ApplyingReturnedRelight{false};
  std::unique_ptr<IULightingPipeline> LightingPipeline;
  uint64_t NextAsyncRelightJobId{1};
  bool StepUpEnabled{true};
  bool FoliageClimbEnabled{true};
  RenderSettings Render;
  UWorldAtmosphere Atmosphere;
  WorldViewSettings ViewSettings;
  LightingSettings LightingSettingsData;
  bool LightingRelightDeferred{false};
  bool SuppressRelightSeamDirty{false};
  bool LightingSkylightBulkComplete{false};
  bool CooperativeBulkGenerating{false};
  int PlayerRelightMeshBurstFrames{0};
  int EnterGameMeshBurstFrames{0};
  int EnterGameWarmupMissingGreedy{0};
  /// Era41b: DrainRelightQueues uses elevated Capture/inflight while true.
  bool EnterFovLitPassActive{false};
  /// Era43: enter lit gate — snapshot columns + frozen streaming until debt==0.
  bool EnterLitGateActive{false};
  std::chrono::steady_clock::time_point EnterLitGateBeginTp{};
  std::string LastEnterSettleReason;
  double LastEnterGateElapsedMs{0.0};
  EnterSessionPhase EnterSessionPhaseValue{EnterSessionPhase::None};
  bool FirstRenderedRequiredRingRecorded{false};
  double LastRequiredRingDiagnosticMs{-2000.0};
  RequiredSectionScan RequiredPublicationRepairScan;

  bool EnterLitSnapshotCaptured{false};
  /// Derived from current required publications; new debt reopens consumers.
  bool EnterLitQuiesceLatched{false};
  /// Latch IsCreateSpawnWarmupSettled after first true — avoid O(FOV) debt
  /// recount every cruise frame (prep_softdefer_setup was ~33–55ms).
  mutable bool CreateSpawnWarmupSettledLatched{false};
  bool StreamingEnabledBeforeEnterLitGate{true};
  int EnterLitGateLitRadiusChunks() const;
  bool ColumnFullyDarkSolidDrawable(glm::ivec2 col_chunk_xz) const;
  bool ColumnHasLitDrawableFace(glm::ivec2 col_chunk_xz) const;
  /// Era48: FullyDark mesh but light field already non-zero (stale bake).
  bool ColumnFullyDarkLooksStaleWithLitField(glm::ivec2 col_chunk_xz) const;
  void CaptureEnterLitDebtSnapshot();
  /// Era49b: precompute RD visual work set at gate begin (monotonic debt).
  void CaptureEnterVisualWorkSnapshot();
  /// Era50: sync EnterGpuQuiesceDrain vs EnterLitQuiesce (remaining==0 only).
  void SyncEnterVisualGateQuiesceFlags();
  /// Era50: refresh worklist item states from live column evidence.
  void RefreshEnterVisualWorklistStates();
  void EnqueueEnterLitSnapshotRelight();
  void RepairEnterLitSnapshotFifoGhosts();
  /// Era48: schedule remesh-after-lit for FullyDark snapshot columns.
  int RepairEnterLitSnapshotFullyDarkRemesh();
  int CountEnterLitSnapshotDebt() const;
  bool IsEnterLitSnapshotColumnResolved(glm::ivec2 col_chunk_xz) const;
  /// True if column has any chunk in enter visibility cy-band.
  bool ColumnHasTerrainInEnterVisualBand(glm::ivec2 col_chunk_xz) const;
  struct PendingRelightMeshColumnRange : PendingLightCoverage
  {
    std::optional<uint64_t> last_finalize_epoch;
    std::list<glm::ivec2>::iterator repair_scan_entry;
  };
  using GroundColumnHash = IVec2Hash;
  std::unordered_set<glm::ivec2, GroundColumnHash> EnterLitDebtSnapshot;
  /// Era49b/Era50: frozen RD columns + FSM worklist (Gate is SoT for debt).
  std::unordered_set<glm::ivec2, GroundColumnHash> EnterVisualWorkSnapshot;
  bool EnterVisualWorkSnapshotCaptured{false};
  int EnterVisualWorkPeak{0};
  UEnterVisualGate EnterVisualGateCtrl;
  /// Near columns: light must apply before first mesh dirty.
  using PendingLightRanges =
      std::unordered_map<glm::ivec2, PendingRelightMeshColumnRange, GroundColumnHash>;
  struct ColumnLightMaintenanceObservation
  {
    size_t pending_visits{0};
    size_t sticky_visits{0};
    size_t section_checks{0};
  };
  static constexpr std::size_t kColumnLightMaintenanceVisits = 32;
  bool HasCurrentColumnLightCoverage(glm::ivec2 column, int min_y, int max_y,
                                     ColumnLightMaintenanceObservation *observation) const;
  bool IsColumnLitReady(glm::ivec3 ground,
                        ColumnLightMaintenanceObservation *observation) const;
  bool ClearPendingLightBeforeMesh(glm::ivec2 column,
                                  ColumnLightMaintenanceObservation *observation);
  nlohmann::json ObserveRequiredPresentationBlocker(glm::ivec3 coord) const;
  int ClearPendingLightAfterMeshCommitted(int max_columns,
                                         ColumnLightMaintenanceObservation *observation);
  PendingLightRanges::iterator ErasePendingLightRange(PendingLightRanges::iterator range);
  int ReconcilePendingLightRanges(std::size_t target_count, int max_admissions,
                                  ColumnLightMaintenanceObservation *observation = nullptr);
  std::list<glm::ivec2> PendingLightRepairScan;
  std::optional<std::list<glm::ivec2>::iterator> PendingLightAfterMeshCursor;
  PendingLightRanges PendingLightBeforeMesh;
  ColumnHistoryWindow PendingLightHistoryWindow;
  /// Lit columns awaiting remesh after MarkRelit (GreedyMesh present, stale).
  StickyRemeshColumns<GroundColumnHash> StickyRemeshAfterLight;
  bool ServiceStickyRemeshFirst{false};
  /// Columns with an async terrain-column relight job in flight (chunk xz).
  std::unordered_map<glm::ivec2, uint64_t, GroundColumnHash>
      AsyncRelightColumnsInFlight;
  std::unordered_map<glm::ivec2, ColumnEmergeState, GroundColumnHash>
      ColumnEmergeStates;
  /// Incremental mirror for the logger-only stage counts; avoids a periodic
  /// full walk of ColumnEmergeStates on the frame thread.
  int ColumnLightingTelemetryN{0};
  int ColumnMeshingTelemetryN{0};
  int ColumnRenderReadyTelemetryN{0};
  /// Full telemetry census is diagnostic; demand maintenance stays per frame.
  double NextColumnEmergeTelemetrySampleMs{0.0};
  double LastColumnEmergeTelemetrySampleMs{0.0};
  /// Phase 2: dual-write SoT store (mirrors emerge / desired / revs).
  UColumnRecordStore ColumnRecords;
  WorldBorderConfig WorldBorder;
  bool SpawnAreaPreparedByCooperativeLoad{false};
  bool ShutdownPrepared{false};
  bool BackgroundQuiesceFinished{false};
  int RenderDistanceChunks{4};
  int EffectiveRenderDistance{4};
  /// Fog-only RD (pull-in); 0 → use EffectiveRenderDistance via getter.
  int EffectiveFogRenderDistance{0};
  /// Dynamic fog end margin (pull-in boost); 0 → RenderSettings default.
  int EffectiveFogEndMarginBlocks{0};
  float PresentedFogHorizonBlocks{-1.0f};
  float PresentedFogStartBlocks{-1.0f};
  /// Hole/unfinished debt while near fluid / sea — fog A+B boost.
  bool NearWaterUnfinishedFog{false};
  // Use the configured ratio until streaming publishes its first override.
  float EffectiveFogStartRatio{-1.0f};
  float AltitudeAboveTerrain{0.0f};
  StreamingAltitudePolicyParams AltitudeParams;
  glm::vec3 LastCameraPosition{0.0f};
  float LastMovementSpeed{0.0f};
  double TimeSinceMotionSec{0.0};
  glm::vec2 LastMovementDirXz{0.0f};
  int MaxLoadOpsPerFrame{4};
  int MaxUnloadOpsPerFrame{2};
  std::unordered_set<glm::ivec3, IVec3Hash> ModifiedChunks;
  QuarantinedTerrainColumns QuarantinedTerrain;

  bool HasIntersectionBlock{false};
  bool BreakTargetInReach{false};
  glm::ivec3 IntersectionBlockPos{0};
  bool PlaceTargetActive{false};
  glm::ivec3 PlaceBlockPos{0};

  mutable std::unique_ptr<UBlockBreakService> BreakService;
  struct WorldDiagnosticState;
  WorldDiagnosticState &GetDiagnosticState() const;
  mutable std::unique_ptr<WorldDiagnosticState> DiagnosticState;
  bool FlightSimBreakRequested{false};

  FramePhaseTimings FrameTimings;
  std::unique_ptr<SceneLightRefresh> SceneLightRefreshBeforePaint;
  bool BlockEmissionRefreshPending{false}, DrainingBlockEmissionRefresh{false};
  bool BlockEmissionRefreshSweepStarted{false}, BlockEmissionRefreshSweepUnsettled{false};
  uint64_t BlockEmissionRefreshGeometryRevision{0};
  std::optional<glm::ivec3> BlockEmissionRefreshCursor;
  MovementDiagnostics MovementDiag;
  std::vector<MovementDiagnostics> MovementDiagHistory;
  std::unique_ptr<UWorldCooperativeSession> CoopSession;
  float LastPlayerY{0.0f};
  bool HasLastPlayerY{false};
  int FramesSinceLoad{0};
  bool MeshBacklogClearedLatch{false};
  bool MeshLoadDiagActive{false};
  PhysicsProfile ActivePhysicsProfile{PhysicsProfile::Primitive};
  PhysicsFeatureFlags PhysicsFlags;
  PhysicsBudgets PhysicsBudgetConfig;
  PhysicsTelemetry PhysicsTelemetryData;
  /// Cruise wall P3 / SoT Phase 1a: unfinished visual ring cache.
  /// Overflow of dirty_cols never wipes the ring — ring-buffer oldest dirty.
  mutable struct UnfinishedVisualCacheState
  {
    bool valid{false};
    glm::ivec3 focus{0};
    int radius{-1};
    int band_cy0{0};
    int band_cy1{-1};
    int count{0};
    FocusRingVisualCensus readiness{};
    std::unordered_map<uint64_t, FocusColumnVisualClass> readiness_by_column;
    /// Packed xz of columns currently counted unfinished in the ring.
    std::unordered_set<uint64_t> unfinished_keys;
    /// Columns needing ±1 recheck (MarkDirty / mesh-ready / load).
    std::vector<glm::ivec2> dirty_cols;
    int prep_full_n{0};
    int prep_incremental_n{0};
    int prep_hit_n{0};
    int prep_overflow_n{0};
    int prep_calls_n{0};
    uint64_t data_mesh_sample_frame_epoch{0};
    uint64_t data_mesh_sample_world_epoch{0};
    glm::ivec3 data_mesh_sample_focus{0};
    int data_mesh_sample_radius{-1};
    int data_mesh_sample_camera_cy{-1};
    /// Run-wide maxima for the opt-in visible camera-band diagnostic. They
    /// persist as focus moves so a peak snapshot is not lost on the next ring.
    int camera_band_peak_no_drawable_n{0};
    int camera_band_peak_unowned_n{0};
  } UnfinishedVisualCache;
  /// Last unfinished count produced by Streaming (Coordinator reuses — no 2nd
  /// O(R²)).
  mutable int LastUnfinishedVisualSample{0};
  mutable bool LastUnfinishedVisualSampleValid{false};
  mutable VisibleBlackFocusSample LastVisibleBlackFocusSample{};
  mutable bool VisibleBlackFocusSampleDirty{false};
  /// Same-frame focus-ring sample for Coordinator (Phase B).
  mutable FocusRingVisualSample LastFocusRingVisualSample{};
  /// Perf-root P2: per-frame memo for IsChunkSliceRenderReady (draw path).
  mutable uint64_t SliceReadyMemoEpoch{UINT64_MAX};
  mutable std::unordered_map<glm::ivec3, bool, IVec3Hash> SliceReadyMemo;
  static constexpr size_t NoSurfaceCacheLimit=16384;
  mutable std::unordered_map<glm::ivec3, NoSurfaceCacheEntry, IVec3Hash>
      NoSurfaceCache;

  /// Phase5 S2: same-frame memo for NeedsEnterGameMeshWarmup (enter phase
  /// only).
  mutable uint64_t EnterWarmupSampleEpoch{UINT64_MAX};
  mutable bool CachedNeedsEnterMeshWarmup{false};
  /// Phase5 S2: cadence memo for NeedsSpawnRingCatchUp (cruise ring walk).
  mutable uint64_t SpawnCatchUpSampleEpoch{UINT64_MAX};
  mutable bool CachedNeedsSpawnRingCatchUp{false};
  std::vector<AdmitFocusMarkRange> AdmitFocusMarkBuffer_;
  struct SettledDrawGateMeshRepairRetry
  {
    uint64_t incarnation{0};
    uint64_t field_light_revision{0};
    uint64_t next_retry_epoch{0};
    uint8_t attempts{0};
  };
  /// A draw-gate repair remains outstanding after one enqueue even when an
  /// async result temporarily drops its mesh owner. This backoff prevents the
  /// renderer from bumping MeshRevision and invalidating the same repair every
  /// frame while still allowing bounded retries for a persistent hole.
  std::unordered_map<glm::ivec3, SettledDrawGateMeshRepairRetry, IVec3Hash>
      SettledDrawGateMeshRepairRetries;
  std::unordered_map<glm::ivec3, uint64_t, IVec3Hash>
      RecentRendererDrawGateRejections;
  uint64_t RendererDrawGateRejectPruneEpoch{UINT64_MAX};
  uint64_t StreamingFrameEpoch{0};
  uint64_t PhysicsTickCounter{0};
  double WallFrameDeltaSec{0.0};
  uint64_t PhysicsEventOrderCounter{0};
  std::unique_ptr<class UWorldBlockPhysicsService> BlockPhysicsService;
  UWorldSimulationTick SimulationTick;
  std::unique_ptr<class UWorldChunkDirtyService> ChunkDirtyService;
  mutable std::unique_ptr<UTerrainRelightCoordinator> RelightCoordinator;

  friend class UWorldChunkDirtyService;
  friend class UWorldFluidFacade;
  friend class UWorldBlockPhysicsService;
};

} // namespace cutum

#endif // WORLD_H
