#pragma once

#include "Core/Progress/IUProgressSink.h"
#include "World/Core/CooperativeTerrainBounds.h"
#include "World/Core/CooperativeTerrainInputSource.h"
#include "World/Core/CooperativeGenerationGrid.h"
#include "World/Core/CooperativeTerrainDirectSource.h"
#include "World/Core/CooperativeTerrainWorkerSource.h"
#include "World/Core/CooperativeTerrainGenerationPlanSource.h"
#include "World/IO/ColumnSaveReceipt.h"
#include <chrono>
#include <memory>
#include <climits>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace cutum
{
class WorldSaveRelocation;
struct EnterWarmupStepSample;
struct BlockDefinitionCatalog;
struct ChunkPopulateResult;
struct RuntimeTextInputSourceSnapshot;

class UWorld;
class UCore;

struct CooperativeParallelGenState;
struct OwnershipReadPlan;

enum class WorldCoopKind
{
  Load,
  Save,
  Create
};

class UWorldCooperativeSession
{
  friend void RunTerrainSaveFailureProbe(UCore &core);
  friend struct CooperativeTerrainBoundsSourceProbe;
  friend struct WorldOwnedStorageInspector;
  friend struct CooperativeTerrainInputSourceProbe;
  friend struct CooperativeTerrainDirectSourceProbe;
  friend struct CooperativeTerrainWorkerSourceProbe;
  friend struct CooperativeTerrainHandoffSourceProbe;
  friend struct CooperativeTerrainLifecycleSourceProbe;
  friend class UWorldLoadOp;
  friend class UWorldSaveOp;
  friend class UWorldCreateOp;
public:
  uint64_t GetTerrainLifecycleRevision() const noexcept {return TerrainLifecycleRevision;}
  CooperativeTerrainWorkerSource ReadTerrainWorkerSource(const UWorld &world) const noexcept;
  bool IsTerrainWorkerSourceCurrent(const UWorld &world,const CooperativeTerrainWorkerSource &source) const noexcept;
  CooperativeTerrainDirectSource ReadTerrainDirectSource(const UWorld &world) const noexcept;
  bool IsTerrainDirectSourceCurrent(const UWorld &world,const CooperativeTerrainDirectSource &source) const noexcept;
  CooperativeTerrainInputSource ReadTerrainInputSource(const UWorld &world) const noexcept;
  bool IsTerrainInputSourceCurrent(const UWorld &world,const CooperativeTerrainInputSource &source) const noexcept;
  CooperativeTerrainGenerationPlanSource ReadTerrainGenerationPlanSource(const UWorld &world) const noexcept;
  bool IsTerrainGenerationPlanSourceCurrent(const UWorld &world,const CooperativeTerrainGenerationPlanSource &source) const noexcept;
  GenerationColumnSourceBank::AdmittedSummary ReadTerrainWorkerAdmittedSource(const UWorld &world) const noexcept;
  bool IsTerrainWorkerAdmittedSourceCurrent(const UWorld &world,const GenerationColumnSourceBank::AdmittedSummary &source) const noexcept;
  RuntimeTextInputSourceSnapshot ReadGenerationPlanTextStorage() const noexcept;
  struct GenerationPoolDomain
  {
    const void *identity{};
    std::size_t workers{},pending{},active{},requestBytes{},pendingBytes{},activeUpper{};
    bool dispatchKnown{};
  };
  GenerationPoolDomain GetGenerationPoolDomain() const;
  template<class Inspector> void InspectCatalogDomain(Inspector &out) const {
    out.BlockCatalog(Save.Catalog);const auto s=GetGenerationPoolDomain();
    for(const auto &key:Gen.PlanTextKeys)out.CallerText(key);
    out.PoolSnapshot("cooperative-generation",s.identity,{s.pending,s.active,s.workers},4);
  }
  WorldCoopKind Kind{WorldCoopKind::Load};
  bool Active{false};
  bool ResumeStreamingAfterSave{true};
  bool PrepareCreateVisuals{true};

  ~UWorldCooperativeSession();

  void BeginLoad(UWorld &world, const std::string &world_folder_path);
  /// When resume_streaming_after_save is false (shutdown save), SaveMetadata
  /// must not recreate streamer/worker pools before PrepareForShutdown.
  void BeginSave(UWorld &world, const std::string &world_folder_path,
                 bool resume_streaming_after_save = true);
  void BeginStagedSave(UWorld &world, const std::string &staging_folder);
  bool CanCommitStagedSave(const UWorld &world) const;
  void CommitStagedSave(UWorld &world, std::string destination) noexcept;
  void BeginCreate(UWorld &world, const std::string &world_name,
                   bool prepare_visuals = true);
  /// @return true when the operation finished successfully.
  bool Tick(UWorld &world, IUProgressSink &sink, int chunkBudget,
            WorldSaveRelocation *relocation = nullptr);
  /// Era31 I-T4: force-complete EnterGame load when visual cap reached.
  bool ForceCapEnterGameVisual(UWorld &world, IUProgressSink &sink);
  const std::string &SaveError() const { return ErrorMessage; }
  std::error_code SaveErrorCode() const { return SaveFailureCode; }
  bool HasFailed() const noexcept { return Failed; }
  size_t LastSaveUnchangedSkippedCount() const noexcept { return Save.UnchangedSkippedCount; }
  size_t LastSaveScheduledColumnCount() const noexcept { return Save.SaveChunkCoords.size(); }
  size_t LastSaveWrittenColumnCount() const noexcept { return Save.WrittenColumns.size(); }
  std::optional<glm::ivec3> UnreadableColumnForQuarantine(const std::string &folder) const
  {
    if (!Active && Failed && Kind == WorldCoopKind::Save && Save.HasUnreadableColumn &&
        StagedSaveSource.empty() && FolderPath == folder)
      return Save.UnreadableColumn;
    return std::nullopt;
  }
  void Cancel();
  void CancelBackgroundWorkers();

  /// When true, main-thread TickAsyncChunkSystems should not run (coop owns or
  /// quiesces workers).
  bool BlocksStreamingTick() const;
  bool OwnsLoadColumnRelight() const noexcept
  {
    return Active && Kind == WorldCoopKind::Load && CurrentPhase == Phase::RelightColumns;
  }
  /// Load/create bar-side enter visual warmup (MeshWarmup..PrepareView).
  bool IsEnterVisualWarmupActive() const;

private:
  void ResetForOperation();
  void AdvanceTerrainLifecycle() noexcept;
  uint64_t TerrainLifecycleRevision{};
  void BeginInputSource(const UWorld &world) noexcept;
  void NoteInputWorld(const UWorld &world) noexcept;
  bool IsCooperativeDiskInputCurrent(const UWorld &world,glm::ivec3 coord,const std::string &folder,bool declared,bool column) const;
  static std::optional<TerrainColumnRectangle> SpatialInputRectangle(glm::ivec3 center,int radius) noexcept;
  void SealSpatialInput();
  struct FInputState
  {
    const UWorld *World{};
    std::weak_ptr<const uint64_t> Clock;
    uint64_t Epoch{},PredecessorRevision{},PredecessorColumns{};
    TerrainColumnRectangle SpatialRectangle;
    WorldCoopKind Kind{WorldCoopKind::Load};
    bool WorldBound{},LegacyKnown{},SpatialKnown{},SpatialPlan{};
  };
  FInputState Input;
  void PublishDirectWriteSource(UWorld &world);
  struct FDirectState
  {
    TerrainColumnRectangle Envelope;
    WorldGenWriteExtent LastExtent;
    uintptr_t LastProducer{};
    uint64_t Revision{},Attempts{},Published{};
    bool Unknown{};
  };
  FDirectState Direct;
  std::shared_ptr<GenerationResultSourceOwner> WorkerSources;
  const UWorld *WorkerWorld{};
  std::weak_ptr<const uint64_t> WorkerClock;
  TerrainColumnRectangle WorkerInstalled;
  uint64_t WorkerInstallRevision{};
  bool WorkerInstalledKnown{true};
  void RecordWorkerInstallSource(const ChunkPopulateResult &result);
  void DrainPreparedViewMeshes(UWorld &world,
                               EnterWarmupStepSample &step_sample,
                               int meshBudget, int gateIters);
  void ResetLoadViewWarmup();
  bool BeginPreparedViewLoad(UWorld &world, IUProgressSink &sink, int budget);
  enum class Phase
  {
    Init,
    Metadata,
    Entities,
    ScanChunks,
    LoadChunks,
    SpatialChunks,
    RelightChunks,
    RelightColumns,
    RelightBulkChunks,
    RelightEmissiveBlockLight,
    MeshWarmup,
    PrepareEnter,
    PrepareView,
    PostLoadAnalysis,
    ProceduralFill,
    FinalizeWorld,
    ScanSaveChunks,
    DrainAsyncIo,
    CopySaveSource,
    SaveChunks,
    SaveMetadataMarker,
    SaveMetadataUsers,
    SaveMetadataCreatures,
    SaveMetadataWorldData,
    SaveMetadataDiag,
    GenerateColumns,
    ResolveSpawn,
    PostCreate,
    Done
  };

  void Report(IUProgressSink &sink, const std::string &phaseId, float fraction,
              const std::string &message, int subDone = -1,
              int subTotal = -1) const;
  void RecordPhaseTiming(const UWorld &world);
  /// Incremental chunk-file scan (UX U2/S8): one directory batch per call
  /// under a wall budget instead of a full-directory sweep in one tick.
  /// Returns false while more batches remain.
  bool ScanChunkFilesBatch(double maxWallMs);
  void ScanSaveChunkCoords(UWorld &world);
  // Use the extents from the corresponding direct and worker configurations.
  // Unknown generation extents leave the disk inputs measurable.
  CooperativeTerrainBounds GetTerrainColumnBounds(
      const std::optional<WorldGenWriteExtents> &extents) const;
  void InitGenerationGrid(UWorld &world, bool center_on_load_focus = false);
  void InvalidateGenerationPlanSource() noexcept;
  void PublishGenerationPlanSource(UWorld &world,const ProceduralSettings *worker_settings=nullptr) noexcept;
  void SealFluidInGenerationPatch(UWorld &world);
  /// S5: seals one row of chunks per call; returns false while more rows
  /// remain (multi-tick instead of a whole-patch sweep in one tick).
  bool SealFluidInGenerationPatchRow(UWorld &world);
  bool LoadOneChunkFile(UWorld &world, const std::filesystem::path &path);
  bool AdvanceGeneration(UWorld &world, int budget);

  // Phase handlers (UX plan R1): one method per Tick switch case;
  // switch-exit breaks became returns.
  void HandlePhaseInit(UWorld &world, IUProgressSink &sink, int budget);
  void HandleInitLoad(UWorld &world, IUProgressSink &sink);
  void HandlePhaseLoadMetadata(UWorld &world, IUProgressSink &sink);
  void HandlePhaseLoadEntities(UWorld &world, IUProgressSink &sink);
  void HandleInitSave(UWorld &world, IUProgressSink &sink);
  void HandlePhaseSaveScan(UWorld &world, IUProgressSink &sink);
  void HandlePhaseSaveMetadataUsers(UWorld &world, IUProgressSink &sink);
  void HandlePhaseSaveMetadataWorldData(UWorld &world, IUProgressSink &sink);
  void HandlePhaseSaveMetadataDiag(UWorld &world, IUProgressSink &sink);
  void HandleInitCreate(UWorld &world, IUProgressSink &sink);
  void HandlePhaseLoadChunks(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePhaseSpatialChunks(UWorld &world, IUProgressSink &sink,
                                int budget);
  void HandlePhaseRelightChunks(UWorld &world, IUProgressSink &sink,
                                int budget);
  void HandlePhaseRelightBulkChunks(UWorld &world, IUProgressSink &sink,
                                    int budget);
  void HandlePhaseRelightColumns(UWorld &world, IUProgressSink &sink,
                                 int budget);
  void HandlePhaseRelightEmissiveBlockLight(UWorld &world, IUProgressSink &sink,
                                            int budget);
  void HandlePhaseMeshWarmup(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePhasePostLoadAnalysis(UWorld &world, IUProgressSink &sink,
                                   int budget);
  void HandlePhaseProceduralFill(UWorld &world, IUProgressSink &sink,
                                 int budget);
  void HandlePhaseResolveSpawn(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePhasePrepareView(UWorld &world, IUProgressSink &sink, int budget);
  // PrepareView splits by operation kind (create spawn warmup vs load
  // enter-lit warmup); the post-warmup tail stays in the dispatcher.
  void HandlePrepareViewCreate(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePrepareViewLoad(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePhaseDrainAsyncIo(UWorld &world, IUProgressSink &sink, int budget);
  void FailSave(UWorld &world, IUProgressSink &sink, const std::string &message);
  void ReportSaveIoWait(UWorld &world, IUProgressSink &sink);
  void HandlePhaseSaveChunks(UWorld &world, IUProgressSink &sink, int budget);
  void HandlePhaseGenerateColumns(UWorld &world, IUProgressSink &sink,
                                  int budget);
  void HandlePhasePostCreate(UWorld &world, IUProgressSink &sink, int budget);

  Phase CurrentPhase{Phase::Init};
  std::string TimedPhaseId;
  std::chrono::steady_clock::time_point OperationStartedAt{};
  std::chrono::steady_clock::time_point PhaseStartedAt{};
  std::shared_ptr<OwnershipReadPlan> OwnershipPlan;
  std::string FolderPath;
  std::string StagedSaveSource;
  std::string TargetWorldName;

  // These options are supplied by the application runtime configuration and
  // are applied after loading legacy world metadata by Core. Preserve them
  // across LoadWorldData so the startup spatial-column phase uses the same
  // async policy as the rest of the session.
  bool RuntimeAsyncChunkGeneration{true};
  bool RuntimeAsyncChunkIo{true};
  int RuntimeMaxChunkCommitsPerFrame{3};

  std::vector<std::filesystem::path> ChunkFiles;
  size_t ChunkFileIndex{0};
  size_t CompletedChunkFileCount{0};
  /// S8 incremental scan cursor.
  std::filesystem::directory_iterator ChunkScanCursor;

  std::string ChunksFileName;

  /// Max pending seen this warmup - frozen-total display base (UX U1).
  bool ProceduralFillLoadPath{false};
  /// Era35 P3: last raw debt for monotonic display.
  /// Era35 P3: monotonic display debt (only decreases).
  /// Era44b: abort-drain after enter_mesh_abort_ms (gate stays active).
  /// Phase 5.2.0: one-shot settle_reason log for load PrepareView.
  /// A35 R0: MeshWarmup wall/tick timeout left MeshService dirty residual.
  /// LitRing C: best (lowest) FOV lit debt seen; stall abort when no progress.

  void BeginDeferredRelightQueue(UWorld &world);
  void BeginBulkChunkRelightQueue(UWorld &world);
  void BeginColumnRelightQueue(UWorld &world);
  void BeginEmissiveBlockLightQueue(UWorld &world);
  void FinishEmissiveBlockLightRelight(UWorld &world);
  void FinishHeadlessCreate(UWorld &world);
  void BeginMeshWarmupInner(UWorld &world);
  void BeginMeshWarmup(UWorld &world);
  void ReportMeshWarmupStart(IUProgressSink &sink) const;
  void BeginPrepareEnter();
  const char *PhaseId() const;
  struct GenChunkEntry
  {
    int Cx;
    int Cz;
  };
  struct GenColumnEntry
  {
    int X;
    int Z;
  };
  bool EnsureParallelGenerationInfrastructure(UWorld &world);
  bool AdvanceParallelGeneration(UWorld &world, int budget);

  struct FSpatialState
  {
    int SpatialRadius{0};
    glm::ivec3 SpatialCenter{0};
    std::vector<glm::ivec3> SpatialColumnQueue;
    size_t SpatialColumnQueueIndex{0};
    std::vector<glm::ivec3> SpatialAsyncColumns;
    size_t SpatialColumnsVisited{0};
    bool SpatialStreamingLoad{false};
  };
  FSpatialState Spatial;
  struct FMeshWarmupState
  {
    int MeshWarmupTicks{0};
    std::chrono::steady_clock::time_point MeshWarmupStartedAt{};
    size_t MeshWarmupStartPending{0};
    size_t MeshWarmupSeenTotal{0};
    bool MeshWarmupFinalizeOnly{false};
    size_t MinimumPending{0};
    int TicksWithoutProgress{0};
    bool MeshWarmupTimedOutWithDirty{false};
  };
  FMeshWarmupState MeshWarmup;
  struct FStreamingWarmupState
  {
    int StreamingWarmupTicks{0};
    int StreamingWarmupPeakDebt{0};
    int StreamingWarmupLastRawDebt{0};
    int StreamingWarmupDisplayDebt{0};
    std::chrono::steady_clock::time_point StreamingWarmupWallStart{};
    bool StreamingWarmupLitWarnLogged{false};
    bool StreamingWarmupAbortDrainMode{false};
    bool StreamingWarmupAbortLogged{false};
    bool StreamingWarmupAbortCapLogged{false};
    bool StreamingWarmupSettleLogged{false};
    int StreamingWarmupBestFovDebt{INT_MAX};
    std::chrono::steady_clock::time_point StreamingWarmupLitProgressAt{};
    bool StreamingWarmupLitStallLogged{false};
  };
  FStreamingWarmupState StreamingWarmup;
  struct FGenState
  {
    CooperativeTerrainGenerationPlanCapture PlanSource;
    std::array<std::string,4> PlanTextKeys;
    bool GridReady{false};
    int GenCenterX{0};
    int GenCenterZ{0};
    int GenPatchMinX{0};
    int GenPatchMaxX{0};
    int GenPatchMinZ{0};
    int GenPatchMaxZ{0};
    std::vector<GenChunkEntry> GenChunkQueue;
    size_t GenChunkScheduleIndex{0};
    std::vector<GenColumnEntry> GenColumnQueue;
    size_t GenColumnIndex{0};
    int GenTotalColumns{0};
    int GenDoneColumns{0};
    /// S5 fluid-seal cursor (next chunk row X to seal).
    int FluidSealNextCx{INT_MIN};
  };
  FGenState Gen;
  struct FSaveState
  {
    std::vector<glm::ivec3> SaveChunkCoords;
    std::unordered_map<glm::ivec3, TerrainColumnSaveStamp, IVec3Hash>
        WrittenColumns;
    std::unordered_map<glm::ivec3, bool, IVec3Hash> WrittenColumnDurable;
    size_t UnchangedSkippedCount{0};
    std::shared_ptr<const BlockDefinitionCatalog> Catalog;
    int MinY{0}, MaxY{-1};
    size_t SaveChunkIndex{0};
    bool SaveUsesTerrainColumns{false};
    int SaveDrainIoFrames{0};
    uint64_t LightFlagsRevision{0};
    std::chrono::steady_clock::time_point IoWaitStartedAt{};
    // Repeated read failures of one column stop the save for a player choice.
    glm::ivec3 UnreadableColumn{0};
    bool HasUnreadableColumn{false};
    int UnreadableAttempts{0};
    std::chrono::steady_clock::time_point UnreadableSince{};
  };
  FSaveState Save;
  struct FRelightState
  {
    std::vector<glm::ivec3> RelightQueue;
    size_t RelightQueueIndex{0};
    std::vector<glm::ivec2> ColumnRelightQueue;
    size_t ColumnRelightIndex{0};
    size_t ColumnRelightScheduledIndex{0};
    size_t ColumnRelightAppliedCount{0};
    std::vector<glm::ivec3> BulkRelightChunkQueue;
    size_t BulkRelightChunkScheduledIndex{0};
    size_t BulkRelightChunkAppliedCount{0};
    std::vector<glm::ivec3> EmissiveChunkRelightQueue;
    /// S4: chunks still needing the 16^3 emissive scan (drained per tick).
    std::vector<glm::ivec3> EmissiveChunkScanQueue;
    size_t EmissiveChunkRelightIndex{0};
    std::chrono::steady_clock::time_point RelightColumnsStartedAt{};
  };
  FRelightState Relight;
  int ChunkFilesRead{0};
  size_t VoxelsFromChunkFiles{0};
  bool NeedsProceduralFill{false};
  bool Failed{false};
  std::string ErrorMessage;
  std::error_code SaveFailureCode;
  Phase LastDiagPhase{Phase::Done};
  CooperativeParallelGenState *ParallelGen{nullptr};
};

} // namespace cutum
