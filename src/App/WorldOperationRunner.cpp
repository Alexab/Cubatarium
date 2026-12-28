#include "App/WorldOperationRunner.h"
#include "App/Core.h"
#include "Core/Platform/Log.h"
#include "World/Persistence/SaveFailurePolicy.h"
#include "World/IO/WorldFileDurability.h"
#include "Core/Progress/ProgressTypes.h"
#include "Core/StallTimer.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/EnterLitDiagnostics.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldSaveRelocation.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "glog/logging.h"
#include <chrono>
#include <iostream>
#include <string>

namespace cutum
{
void UWorldOperationRunner::UpdateEnterGameWarmupPeaks(
    const EnterLitSample &lit_sample, int fov_debt)
{
  if (fov_debt > EnterGameFovLitPeakDebt)
  {
    EnterGameFovLitPeakDebt = fov_debt;
  }
  EnterGameFifoPeak = std::max(EnterGameFifoPeak, lit_sample.fifo_n);
  EnterGameGpuPeak =
      std::max(EnterGameGpuPeak, lit_sample.mesh_gpu_pending_near);
  EnterGameRingPeak = std::max(EnterGameRingPeak, lit_sample.ring_not_ready);
}

namespace
{

WorldOperationKind KindForRunnerOp(WorldRunnerOp op)
{
  switch (op)
  {
  case WorldRunnerOp::Save:
  case WorldRunnerOp::SaveThenLoad:
  case WorldRunnerOp::SaveThenCreate:
  case WorldRunnerOp::Relocate:
    return WorldOperationKind::Save;
  case WorldRunnerOp::Load:
    return WorldOperationKind::Load;
  case WorldRunnerOp::Create:
    return WorldOperationKind::Create;
  case WorldRunnerOp::EnterGame:
    return WorldOperationKind::EnterGame;
  case WorldRunnerOp::Shutdown:
    return WorldOperationKind::Shutdown;
  }
  return WorldOperationKind::Load;
}

bool RelocationFailureNeedsDecision(const std::error_code &error)
{
  return SaveFailureNeedsNewLocation(error) ||
         error == std::errc::file_exists ||
         error == std::errc::invalid_argument ||
         error == std::errc::operation_not_supported ||
         error == std::errc::no_such_file_or_directory ||
         error == std::errc::state_not_recoverable;
}

constexpr int kChunkBudgetPerFrame = 16;
constexpr int kEnterGameGpuWarmupMinFrames = 3;
constexpr int kEnterGameGpuWarmupMaxFrames = 24;

} // namespace

UWorldOperationRunner::UWorldOperationRunner(UCore &core, UWorld &world)
    : Core(core), World(world)
{
}

UWorldOperationRunner::~UWorldOperationRunner() = default;

void UWorldOperationRunner::Start(WorldRunnerRequest request)
{
  if (Relocation)
  {
    World.CancelCooperativeOperation();
    Relocation.reset();
  }
  Request = std::move(request);
  Active = true;
  AnnouncedStage = Stage::Idle;
  Success = false;
  SaveFailure = false;
  SaveRetryAt = {};
  Error.clear();
  PendingWorldName.clear();
  SaveBeforeOp = false;
  PendingWorldOp = WorldRunnerOp::Load;
  EnterLoadElapsedMs = 0.0;
  EnterGameColdCreate = false;

  switch (Request.op)
  {
  case WorldRunnerOp::Save:
    CurrentStage = Stage::WorldOperation;
    PendingWorldOp = WorldRunnerOp::Save;
    break;
  case WorldRunnerOp::Load:
    CurrentStage = Stage::WorldOperation;
    PendingWorldOp = WorldRunnerOp::Load;
    Core.PrepareLoadWorld(Request.worldName);
    PendingWorldName = Request.worldName;
    break;
  case WorldRunnerOp::Create:
    CurrentStage = Stage::PrepareCreate;
    PendingWorldOp = WorldRunnerOp::Create;
    break;
  case WorldRunnerOp::SaveThenLoad:
    // World settings may have changed since the menu began its own save.
    if (World.HasActiveCooperativeOperation())
      World.CancelCooperativeOperation();
    SaveBeforeOp = true;
    CurrentStage = Stage::WorldOperation;
    PendingWorldOp = WorldRunnerOp::Save;
    PendingWorldName = Request.worldName;
    break;
  case WorldRunnerOp::SaveThenCreate:
    // World settings may have changed since the menu began its own save.
    if (World.HasActiveCooperativeOperation())
      World.CancelCooperativeOperation();
    SaveBeforeOp = true;
    CurrentStage = Stage::WorldOperation;
    PendingWorldOp = WorldRunnerOp::Save;
    break;
  case WorldRunnerOp::EnterGame:
    CurrentStage = Stage::EnterGameList;
    break;
  case WorldRunnerOp::Shutdown:
    CurrentStage = Stage::ShutdownQuiesce;
    // Drop any in-flight autosave: TickBudgetedAutosave stops in Loading and
    // would otherwise leave a half-finished coop session for ShutdownSave.
    if (World.HasActiveCooperativeOperation())
    {
      World.CancelCooperativeOperation();
    }
    World.BeginBackgroundQuiesce(ShutdownQuiesceState);
    break;
  case WorldRunnerOp::Relocate:
    CurrentStage = Stage::Relocation;
    break;
  }
}

void UWorldOperationRunner::Fail(const std::string &message,
                                 IUProgressSink &sink)
{
  Error = message;
  Success = false;
  Active = false;
  CurrentStage = Stage::Failed;
  sink.End(false, message);
  std::cerr << "World operation failed: " << message << std::endl;
}

bool UWorldOperationRunner::TickSave(IUProgressSink &sink, int budget,
                                     bool resume_streaming)
{
  if (!World.CanWriteOwnership())
  {
    SaveFailure = true;
    Fail("Cannot save an incomplete world. Original files preserved.", sink);
    return true;
  }
  if (std::chrono::steady_clock::now() < SaveRetryAt)
  {
    sink.Report("save", -1.0f, "Saving world...");
    return false;
  }
  const std::string folder = Core.GetActiveWorldFolder().string();
  if (folder.empty())
  {
    SaveFailure = true;
    Fail("No active world folder to save.", sink);
    return true;
  }
  if (!World.HasActiveCooperativeOperation())
  {
    SaveRetryAt = {};
    World.BeginCooperativeSave(folder, resume_streaming);
  }
  {
    // Explicit and exit saves flush every terrain file they write; autosave
    // (UWindowManager) and streaming unloads keep cached terrain writes.
    const ScopedDurableTerrainWrites durable_terrain;
    if (!World.TickCooperativeSave(sink, budget))
      return false;
  }
  if (World.GetCooperativeSaveError().empty())
    return true;

  if (!Request.retryTransientSave ||
      SaveFailureNeedsNewLocation(World.GetCooperativeSaveErrorCode()) ||
      World.GetCooperativeSaveErrorCode() == std::errc::invalid_argument ||
      World.IsCooperativeSaveBlockedByUnreadableTerrain())
  {
    // Unreadable terrain needs the player's quarantine decision: retrying
    // alone would block this save (and every later one) forever.
    SaveFailure = true;
    Fail(World.GetCooperativeSaveError(), sink);
    return true;
  }
  CubatariumLogError("Save", World.GetCooperativeSaveError());
  SaveRetryAt = std::chrono::steady_clock::now() + kSaveRetryDelay;
  // Keep the operation and its original continuation. The progress screen
  // consumes its snapshot after this tick, so it sees normal save progress.
  sink.Report("save", -1.0f, "Saving world...");
  return false;
}

bool UWorldOperationRunner::TickRelocation(IUProgressSink &sink, int budget)
{
  if (!World.CanWriteOwnership())
  {
    SaveFailure = true;
    Fail("Cannot save an incomplete world. Original files preserved.", sink);
    return true;
  }
  if (std::chrono::steady_clock::now() < SaveRetryAt)
    return false;
  SaveRetryAt = {};
  std::filesystem::path destination;
  std::string persistence_path;
  bool writing_location = false;
  bool keep_prepared_stage = false;
  const auto fail = [&](const std::exception &error, const std::error_code &code) {
    CubatariumLogError("SaveRelocation", error.what());
    bool retry = Request.retryTransientSave && code && !RelocationFailureNeedsDecision(code);
    if (Relocation && (!retry || !keep_prepared_stage))
    {
      World.CancelCooperativeOperation();
      if (!Relocation->Rollback())
      {
        CubatariumLogError("SaveRelocation", "Could not remove the provisional world copy");
        retry = false;
      }
      Relocation.reset();
    }
    if (retry)
    {
      SaveRetryAt = std::chrono::steady_clock::now() + kSaveRetryDelay;
      sink.Report("move", -1.f, "Moving the world...");
      return false;
    }
    SaveFailure = true;
    Fail(writing_location
        ? "The game could not save the new location in its settings. Check that the settings drive can be written, then choose a folder again."
        : "The world could not be saved in the selected folder. Choose another folder or try again.",
        sink);
    return true;
  };
  try
  {
    const auto &source = Core.GetActiveWorldFolder();
    if (source.empty() || source.string() != World.GetWorldFolderPath())
      throw std::runtime_error("The current save location is unavailable.");
    if (!Relocation)
    {
      if (World.HasActiveCooperativeOperation())
        throw std::runtime_error("Another operation still owns the current world.");
      Relocation = std::make_unique<WorldSaveRelocation>(source, Request.relocationParent);
      World.BeginCooperativeStagedSave(Relocation->StagingPath().string());
      sink.Report("move", -1.f, "Preparing to move the world...");
      return false;
    }
    {
      // Moving a world is an explicit save: flush every file it writes.
      const ScopedDurableTerrainWrites durable_terrain;
      if (!World.TickCooperativeStagedSave(sink, budget, *Relocation))
        return false;
    }
    if (!World.GetCooperativeSaveError().empty())
    {
      const auto error = World.GetCooperativeSaveErrorCode();
      if (error)
        throw std::system_error(error, World.GetCooperativeSaveError());
      throw std::runtime_error(World.GetCooperativeSaveError());
    }
    if (!World.CanCommitCooperativeStagedSave())
      throw std::runtime_error("The current world changed before the move could be verified.");

    // Prepare all in-memory path representations before either publication.
    destination = Relocation->DestinationPath();
    persistence_path = destination.string();
    if (std::filesystem::path(persistence_path) != destination)
      throw std::runtime_error("The selected folder name cannot be used by world storage.");
    keep_prepared_stage = true;
    Relocation->Publish();
    writing_location = true;
    Core.WriteRelocatedWorldLocation(source, destination);
  }
  catch (const std::system_error &error)
  {
    return fail(error, error.code());
  }
  catch (const std::exception &error)
  {
    return fail(error, {});
  }

  // The locator now points to a complete directory. No allocation or file
  // write is needed to switch the live owners and acknowledge saved edits.
  Relocation->KeepAfterLocatorCommit();
  World.CommitCooperativeStagedSave(std::move(persistence_path));
  Core.ActivateRelocatedWorldFolder(std::move(destination));
  Relocation.reset();
  Request.relocationParent.clear();
  World.ResumeAfterSessionSave();
  Success = true;
  Active = false;
  CurrentStage = Stage::Done;
  sink.End(true);
  return true;
}

bool UWorldOperationRunner::TickWorldOp(IUProgressSink &sink, int chunkBudget)
{
  const int budget = std::max(1, chunkBudget);
  switch (PendingWorldOp)
  {
  case WorldRunnerOp::Save:
    // A preliminary save followed by replacement keeps streaming fenced.
    return TickSave(sink, budget, !SaveBeforeOp);
  case WorldRunnerOp::Load:
  {
    const std::string folder = Core.GetActiveWorldFolder().string();
    if (folder.empty() || !Core.IsWorldFolderAvailable(PendingWorldName))
    {
      Fail("No world folder to load.", sink);
      return true;
    }
    if (!World.HasActiveCooperativeOperation())
    {
      // Refuse a newer save before anything reads or repairs it.
      const auto unsupported = UChunkStorageService::DescribeUnsupportedStorageFormat(folder);
      if (!unsupported.empty())
      {
        Fail(unsupported, sink);
        return true;
      }
      World.BeginCooperativeLoad(folder);
    }
    try
    {
      return World.TickCooperativeLoad(sink, budget);
    }
    catch (const std::exception &error)
    {
      // JSON parse and field errors also derive directly from std::exception.
      // Recovery and block-table failures must not continue with guessed
      // terrain or escape into the desktop event loop.
      World.CancelCooperativeOperation();
      Fail(error.what(), sink);
      return true;
    }
  }
  case WorldRunnerOp::Create:
  {
    if (PendingWorldName.empty())
    {
      Fail("World name was not prepared.", sink);
      return true;
    }
    if (!World.HasActiveCooperativeOperation())
    {
      World.SetWorldFolderPath(Core.GetActiveWorldFolder().string());
      World.BeginCooperativeCreate(PendingWorldName);
    }
    if (World.TickCooperativeCreate(sink, budget))
    {
      return true;
    }
    return false;
  }
  default:
    return true;
  }
}

void UWorldOperationRunner::PrepareCreateWorld()
{
  Core.ApplyNewWorldCreationRequest(Request.settings, Request.packs,
                                    Request.view, Request.gameMode,
                                    Request.difficulty);
  PendingWorldName = Core.SetupNewWorldForCreation();
}

void UWorldOperationRunner::AccumulateEnterLoadMs(double frame_ms)
{
  if (!Active || Request.op != WorldRunnerOp::EnterGame)
  {
    return;
  }
  if (frame_ms > 0.0)
  {
    EnterLoadElapsedMs += frame_ms;
  }
}

bool UWorldOperationRunner::EnterVisualCapReached() const
{
  if (Request.op != WorldRunnerOp::EnterGame)
  {
    return false;
  }
  // Soft-ready only: do NOT key off EnterLoadElapsedMs here — that timer
  // includes cooperative terrain load (seconds) and would abort/skip warmup
  // after 200ms with an unfinished world (stuck on "World loaded" 100%).
  return World.IsEnterFocusTerrainReady() &&
         !World.NeedsEnterGameMeshWarmup() && World.IsSpawnMeshRingReady() &&
         World.IsEnterVisibilityReady();
}

bool UWorldOperationRunner::AdvanceEnterGameGpuWarmup(IUProgressSink &sink,
                                                      double frame_ms)
{
  if (CurrentStage != Stage::EnterGameGpuWarmup)
  {
    return true;
  }
  EnterGameGpuWarmupElapsedMs += frame_ms;
  const auto &tune = URuntimeTuning::Get();
  EnterLitSample lit_sample{};
  UEnterLitDiagnostics::Sample(World, EnterGameGpuWarmupElapsedMs, lit_sample);
  const int fov_debt = lit_sample.snapshot_debt;
  if (fov_debt <= 0 &&
      World.GetEnterSessionPhase() == EnterSessionPhase::GpuWarmup)
  {
    World.SetEnterSessionPhase(EnterSessionPhase::Quiesce);
  }
  UpdateEnterGameWarmupPeaks(lit_sample, fov_debt);
  const int fifo_peak = std::max(1, EnterGameFifoPeak);
  const int gpu_peak = std::max(1, EnterGameGpuPeak);
  const int ring_peak = std::max(1, EnterGameRingPeak);
  const int fov_peak = std::max(1, EnterGameFovLitPeakDebt);

  const bool coop_prepared = World.IsSpawnAreaPreparedByCooperativeLoad();
  const bool focus_terrain_ready = World.IsEnterFocusTerrainReady();
  const bool ring_ready = coop_prepared || World.IsSpawnMeshRingReady();
  const bool mesh_blockers_clear =
      coop_prepared || !World.NeedsEnterGameMeshWarmup();
  const bool fov_ready = coop_prepared || fov_debt <= 0;
  const int visibility_debt = lit_sample.visibility_debt;
  // Phase 5.4.1: coop_prepared alone must not ignore visibility_debt.
  const bool visibility_ready =
      World.IsEnterVisibilityReady() ||
      (coop_prepared && EnterVisDebtAllowsExitBypass(visibility_debt));
  const bool underfeet_present = World.IsEnterUnderfeetPresentReady();
  const glm::ivec3 underfeet_center =
      UChunkManager::WorldToChunk(World.GetPreferredLoadFocusBlock());
  const int underfeet_gpu_pending =
      World.GetMeshService().CountPendingGpuAppliesInHorizontalRadius(
          underfeet_center, 1);
  const bool underfeet_mesh_ok =
      underfeet_present ||
      !World.GetMeshService().HasMissingGreedyMeshInHorizontalRadius(
          World.GetBlockWorld(),
          glm::ivec3(underfeet_center.x, 0, underfeet_center.z), 1);
  const bool visibility_ready_for_exit = EnterVisibilityReadyForExit(
      visibility_ready, World.IsEnterSessionActive(), underfeet_present,
      fov_debt, underfeet_gpu_pending, EnterGameAbortDrainMode,
      EnterGameGpuWarmupElapsedMs, tune.EnterMeshAbortMs, visibility_debt);
  const bool ring_ready_for_exit = EnterRingReadyForExit(
      ring_ready, World.IsEnterSessionActive(), underfeet_present,
      underfeet_gpu_pending, underfeet_mesh_ok, visibility_debt);
  const bool mesh_blockers_for_exit =
      mesh_blockers_clear ||
      (World.IsEnterSessionActive() && underfeet_present &&
       underfeet_gpu_pending <= 0 && fov_debt <= 0 &&
       (World.IsEnterLitQuiesceLatched() || EnterGameAbortDrainMode ||
        EnterGameGpuWarmupElapsedMs >=
            static_cast<double>(tune.EnterMeshAbortMs)));
  const bool soft_ready = focus_terrain_ready && mesh_blockers_for_exit &&
                          fov_ready && ring_ready_for_exit &&
                          visibility_ready_for_exit;

  const bool cap_reached =
      focus_terrain_ready &&
      ShouldForceEnterVisualCap(EnterGameGpuWarmupElapsedMs, soft_ready,
                                EnterGameColdCreate, tune.EnterFovLitHardWallMs,
                                tune.EnterLitRequireZero);
  if (!cap_reached && (fov_debt > 0 || visibility_debt > 0) &&
      EnterGameGpuWarmupElapsedMs >=
          static_cast<double>(tune.EnterFovLitHardWallMs) &&
      !EnterGameLitWarnLogged)
  {
    EnterGameLitWarnLogged = true;
    std::cerr
        << "[Era42/48] enter lit/visibility still draining past warn wall ("
        << EnterGameGpuWarmupElapsedMs << "ms, lit=" << fov_debt
        << " vis=" << visibility_debt << ")\n";
  }
  // Era48: never EndEnterLitGate on lit abort while visibility debt remains —
  // keep unified drain (log only).
  if (!EnterGameForceLitAbort && tune.EnterLitRequireZero && fov_debt > 0 &&
      tune.EnterLitAbortMs > 0 &&
      EnterGameGpuWarmupElapsedMs >=
          static_cast<double>(tune.EnterLitAbortMs) &&
      World.IsEnterLitGateActive())
  {
    EnterGameForceLitAbort = true;
    std::cerr << "[Era43/48] enter lit abort wall after "
              << EnterGameGpuWarmupElapsedMs << "ms, residual_lit=" << fov_debt
              << " vis=" << visibility_debt
              << " (continuing drain; no force InGame)\n";
  }
  if (!EnterGameAbortDrainMode &&
      ShouldForceEnterMeshAbort(fov_debt, ring_ready,
                                EnterGameGpuWarmupElapsedMs,
                                tune.EnterMeshAbortMs))
  {
    EnterGameForceMeshAbort = true;
    EnterGameAbortDrainMode = true;
    if (!EnterGameAbortDrainLogged)
    {
      EnterGameAbortDrainLogged = true;
      LOG(INFO) << "[EnterWarmup] abort_drain elapsed_ms="
                << EnterGameGpuWarmupElapsedMs
                << " dirty=" << (lit_sample.mesh_dirty ? 1 : 0)
                << " missing=" << (lit_sample.mesh_missing_greedy ? 1 : 0)
                << " gpu_pending=" << lit_sample.mesh_gpu_pending_near
                << " async=" << (lit_sample.mesh_async_pending ? 1 : 0)
                << " ring_not_ready=" << lit_sample.ring_not_ready
                << " fifo=" << lit_sample.fifo_n
                << " visibility_debt=" << visibility_debt;
      CubatariumFlushLogs();
    }
  }

  const float raw_prog = EnterGpuWarmupProgressFraction(
      lit_sample.fifo_n, fifo_peak, lit_sample.mesh_gpu_pending_near, gpu_peak,
      lit_sample.ring_not_ready, ring_peak, fov_debt + visibility_debt,
      std::max(fov_peak, 1));
  const float enter_prog =
      EnterGpuWarmupMonotonicProgress(raw_prog, EnterGameDisplayProgress);
  // Era48: hold bar under 100% until visibility ready.
  const float capped_prog =
      visibility_ready_for_exit ? enter_prog : std::min(enter_prog, 0.99f);
  const float frac = 0.93f + 0.07f * capped_prog;
  const std::string status = BuildEnterWarmupStatus(
      lit_sample, fov_debt, ring_ready, EnterGameAbortDrainMode,
      EnterGameGpuWarmupElapsedMs, tune.EnterFovLitHardWallMs, visibility_debt);
  sink.Report("prepare_view", frac, status);

  if (EnterGameGpuWarmupFramesLeft > 0)
  {
    --EnterGameGpuWarmupFramesLeft;
  }
  const int frame_index =
      kEnterGameGpuWarmupMaxFrames - EnterGameGpuWarmupFramesLeft;
  UEnterLitDiagnostics::MaybeLog(lit_sample, frame_index);
  UEnterLitDiagnostics::MaybeLogHeartbeat(lit_sample, 2000.0, &World);
  const bool min_frames_done = frame_index >= kEnterGameGpuWarmupMinFrames;
  if (!mesh_blockers_for_exit || !ring_ready_for_exit)
  {
    World.SetEnterGameWarmupMissingGreedy(lit_sample.ring_not_ready);
  }
  if (ring_ready_for_exit && mesh_blockers_for_exit && fov_ready &&
      visibility_ready_for_exit)
  {
    UEnterLitDiagnostics::MaybeLogProfileSummary(lit_sample);
  }

  const bool underfeet_present_cap = World.IsEnterUnderfeetPresentReady();
  // Phase 5.7R4: UF Dirty carve before soft_force wall (existing budgets).
  if (ShouldCarveUnderfeetBeforeSoftForce(underfeet_present_cap,
                                          EnterGameGpuWarmupElapsedMs,
                                          tune.EnterForceInGameMs))
  {
    World.MarkSpawnRingUnfinishedDirty(8);
  }
  // Timeouts may change scheduling or diagnostics, but cannot authorize
  // presentation of a section whose data/light/publication proof is missing.
  const int combined_debt = EnterWarmupCombinedDebt(lit_sample, fov_debt);
  if (!focus_terrain_ready || !min_frames_done ||
      !World.ValidateRequiredEnterPresentation(EnterGameGpuWarmupElapsedMs))
    return false;
  if (!EnterGameForceInGameLogged)
  {
    EnterGameForceInGameLogged = true;
    World.SetLastEnterSettleReason("live_blockers");
    LOG(INFO) << "[EnterWarmup] settle_reason=live_blockers elapsed_ms="
              << EnterGameGpuWarmupElapsedMs
              << " combined_debt=" << combined_debt
              << " needs_mesh=" << (mesh_blockers_clear ? 0 : 1)
              << " underfeet=" << (underfeet_present ? 1 : 0)
              << " ring_ready=" << (ring_ready ? 1 : 0)
              << " visibility_debt=" << visibility_debt;
    CubatariumFlushLogs();
  }
  if (World.IsEnterLitGateActive())
  {
    // Preserve the blocker values which were used to authorize this exit.
    // The post-End sample below intentionally records the transition result;
    // fields such as visibility debt can change once the enter snapshot clears.
    EnterLitSample gate_decision_sample{};
    UEnterLitDiagnostics::Sample(World, EnterGameGpuWarmupElapsedMs,
                                 gate_decision_sample);
    UEnterLitDiagnostics::MaybeLog(gate_decision_sample,
                                   /*frame_index=*/0,
                                   /*every_n_frames=*/1);
    World.EndEnterLitGate();
    // 162400: sample after gate clears so enter_lit JSONL gets gate_end=1 and
    // settle_reason before EndSession closes the file (AnalyzeEnterLit SoT).
    EnterLitSample gate_end_sample{};
    UEnterLitDiagnostics::Sample(World, EnterGameGpuWarmupElapsedMs,
                                 gate_end_sample);
    UEnterLitDiagnostics::MaybeLog(gate_end_sample, /*frame_index=*/0,
                                   /*every_n_frames=*/1);
    UEnterLitDiagnostics::EndSession();
  }
  CurrentStage = Stage::EnterGameFinalize;
  return false;
}

bool UWorldOperationRunner::AnnounceSynchronousStage(IUProgressSink &sink)
{
  // Stages that run one long synchronous call: show their label first, run on
  // the next frame, so the UI never freezes on a stale screen.
  const char *announce = nullptr;
  switch (CurrentStage)
  {
  case Stage::PrepareCreate:
    announce = "Preparing new world...";
    break;
  case Stage::PreReplaceTerrain:
    announce = "Clearing previous world...";
    break;
  case Stage::PostLoadUsers:
    announce = "Finishing world load...";
    break;
  case Stage::PostCreateUsers:
    announce = "Setting up new world...";
    break;
  default:
    break;
  }
  if (announce && AnnouncedStage != CurrentStage)
  {
    AnnouncedStage = CurrentStage;
    sink.Report("prepare", 0.f, announce);
    return true;
  }
  if (!announce)
  {
    AnnouncedStage = Stage::Idle;
  }
  return false;
}

const char *UWorldOperationRunner::CurrentStageName() const
{
  static const char *const kStageNames[] = {"Runner.Idle",
                                            "Runner.PrepareCreate",
                                            "Runner.PreReplaceTerrain",
                                            "Runner.WorldOperation",
                                            "Runner.PostLoadUsers",
                                            "Runner.PostCreateUsers",
                                            "Runner.PostCreateSave",
                                            "Runner.EnterGameList",
                                            "Runner.EnterGameCreate",
                                            "Runner.EnterGameLoad",
                                            "Runner.EnterGameFinalize",
                                            "Runner.EnterGameGpuWarmup",
                                            "Runner.ShutdownQuiesce",
                                            "Runner.ShutdownSave",
                                            "Runner.ShutdownFinalize",
                                            "Runner.Done",
                                            "Runner.Failed",
                                            "Runner.Relocation"};
  return kStageNames[static_cast<int>(CurrentStage)];
}

bool UWorldOperationRunner::Tick(IUProgressSink &sink, int chunkBudgetPerFrame)
{
  if (!Active || CurrentStage == Stage::Done || CurrentStage == Stage::Failed)
  {
    return true;
  }

  const int budget =
      chunkBudgetPerFrame > 0 ? chunkBudgetPerFrame : kChunkBudgetPerFrame;

  if (AnnounceSynchronousStage(sink))
    return false;
  UScopedStallTimer stage_timer(CurrentStageName(), 100.0);

  switch (CurrentStage)
  {
  case Stage::PrepareCreate:
    sink.Begin(WorldOperationKind::Create);
    PrepareCreateWorld();
    CurrentStage = Stage::WorldOperation;
    sink.Report("prepare", 0.f, "Preparing new world...");
    return false;

  case Stage::PreReplaceTerrain:
    if (Request.op == WorldRunnerOp::SaveThenLoad)
    {
      // Reject a newer world before releasing the previous session or
      // changing the active save folder. Recheck at actual load as well.
      const auto refusal = Core.IsWorldFolderAvailable(PendingWorldName)
          ? UChunkStorageService::DescribeUnsupportedStorageFormat(
                Core.WorldFolderPath(PendingWorldName).string())
          : "The saved world folder is unavailable.";
      if (!refusal.empty())
      {
        World.ResumeAfterSessionSave();
        Fail(refusal, sink);
        return true;
      }
    }
    sink.Report("teardown", 0.05f, "Clearing previous world...");
    if (!World.TryAbandonTerrainForWorldReplace())
      return false;
    if (Request.op == WorldRunnerOp::SaveThenLoad)
    {
      Core.PrepareLoadWorld(PendingWorldName);
      PendingWorldOp = WorldRunnerOp::Load;
      CurrentStage = Stage::WorldOperation;
      sink.Begin(WorldOperationKind::Load);
      sink.Report("load", 0.f, "Loading world...");
    }
    else
    {
      PendingWorldOp = WorldRunnerOp::Create;
      CurrentStage = Stage::PrepareCreate;
    }
    return false;

  case Stage::WorldOperation:
  {
    const WorldOperationKind kind =
        PendingWorldOp == WorldRunnerOp::Save &&
                (Request.op == WorldRunnerOp::SaveThenLoad ||
                 Request.op == WorldRunnerOp::SaveThenCreate)
            ? WorldOperationKind::Save
            : KindForRunnerOp(PendingWorldOp);
    if (!World.HasActiveCooperativeOperation())
    {
      sink.Begin(kind);
    }
    if (!TickWorldOp(sink, budget))
    {
      return false;
    }

    if (!Active)
      return true;

    if (PendingWorldOp == WorldRunnerOp::Save &&
        (Request.op == WorldRunnerOp::SaveThenLoad ||
         Request.op == WorldRunnerOp::SaveThenCreate))
    {
      SaveBeforeOp = false;
      CurrentStage = Stage::PreReplaceTerrain;
      sink.Report("teardown", 0.f, "Clearing previous world...");
      return false;
    }

    if (PendingWorldOp == WorldRunnerOp::Load)
    {
      CurrentStage = Stage::PostLoadUsers;
      return false;
    }
    if (PendingWorldOp == WorldRunnerOp::Create)
    {
      CurrentStage = Stage::PostCreateUsers;
      return false;
    }
    if (Request.op == WorldRunnerOp::Save)
    {
      Success = true;
      Active = false;
      CurrentStage = Stage::Done;
      sink.End(true);
      return true;
    }
    break;
  }

  case Stage::PostLoadUsers:
    Core.FinalizeLoadedWorld();
    if (Request.saveConfigAfter)
    {
      Core.SaveConfigFile();
    }
    if (Request.op == WorldRunnerOp::EnterGame)
    {
      LogWorldMemoryPhase("cooperative_loaded", World);
      if (EnterVisualCapReached())
      {
        CurrentStage = Stage::EnterGameFinalize;
        return false;
      }
      CurrentStage = Stage::EnterGameGpuWarmup;
      World.SetEnterSessionPhase(EnterSessionPhase::GpuWarmup);
      EnterGameGpuWarmupFramesLeft = kEnterGameGpuWarmupMaxFrames;
      EnterGameGpuWarmupElapsedMs = 0.0;
      EnterGameFovLitPeakDebt = 0;
      EnterGameLitWarnLogged = false;
      EnterGameForceLitAbort = false;
      EnterGameForceMeshAbort = false;
      EnterGameAbortDrainMode = false;
      EnterGameAbortDrainLogged = false;
      EnterGameForceInGameLogged = false;
      EnterGameFifoPeak = 0;
      EnterGameGpuPeak = 0;
      EnterGameRingPeak = 0;
      EnterGameDisplayProgress = 0.0f;
      EnterGameColdCreate = false;
      return false;
    }
    Success = true;
    Active = false;
    CurrentStage = Stage::Done;
    sink.End(true);
    return true;

  case Stage::PostCreateUsers:
    Core.ApplyDefaultEnvironmentToWorld();
    if (World.GetCurrentUser() == nullptr)
    {
      World.GenerateUsers();
    }
    if (auto merge_registry = Core.GetBlockMergeRegistry())
    {
      World.SetCatalogFingerprint(merge_registry->ComputeCatalogFingerprint());
    }
    WarnIfSpawnSkylightMissing(World, "before create save");
    CurrentStage = Stage::PostCreateSave;
    PendingWorldOp = WorldRunnerOp::Save;
    sink.Begin(WorldOperationKind::Save);
    sink.Report("save", 0.f, "Saving new world...");
    return false;

  case Stage::PostCreateSave:
    if (!TickWorldOp(sink, budget))
    {
      return false;
    }
    if (!Active)
      return true;
    Core.RefreshWorldListAfterSave();
    World.RefreshPersistedTerrainAfterSave();
    if (Request.saveConfigAfter)
    {
      Core.SaveConfigFile();
    }
    if (Request.op == WorldRunnerOp::EnterGame)
    {
      if (EnterVisualCapReached())
      {
        CurrentStage = Stage::EnterGameFinalize;
        return false;
      }
      CurrentStage = Stage::EnterGameGpuWarmup;
      World.SetEnterSessionPhase(EnterSessionPhase::GpuWarmup);
      EnterGameGpuWarmupFramesLeft = kEnterGameGpuWarmupMaxFrames;
      EnterGameGpuWarmupElapsedMs = 0.0;
      EnterGameFovLitPeakDebt = 0;
      EnterGameLitWarnLogged = false;
      EnterGameColdCreate = true;
      return false;
    }
    // Create + enterGameAfter: PrepareView already settled LitDrawable ring;
    // EnterGameAfterWorldChange runs from Application after Done.
    Success = true;
    Active = false;
    CurrentStage = Stage::Done;
    sink.End(true);
    return true;

  case Stage::EnterGameGpuWarmup:
    return false;

  case Stage::EnterGameFinalize:
    if (World.IsEnterLitGateActive())
    {
      EnterLitSample gate_decision_sample{};
      UEnterLitDiagnostics::Sample(World, EnterGameGpuWarmupElapsedMs,
                                   gate_decision_sample);
      UEnterLitDiagnostics::MaybeLog(gate_decision_sample,
                                     /*frame_index=*/0,
                                     /*every_n_frames=*/1);
      World.EndEnterLitGate();
      EnterLitSample gate_end_sample{};
      UEnterLitDiagnostics::Sample(World, EnterGameGpuWarmupElapsedMs,
                                   gate_end_sample);
      UEnterLitDiagnostics::MaybeLog(gate_end_sample, /*frame_index=*/0,
                                     /*every_n_frames=*/1);
      UEnterLitDiagnostics::EndSession();
    }
    Core.FinalizeEnterGameSession();
    Core.SaveConfigFile();
    Success = true;
    Active = false;
    CurrentStage = Stage::Done;
    sink.End(true);
    return true;

  case Stage::EnterGameList:
    sink.Begin(WorldOperationKind::EnterGame);
    Core.PrepareEnterGameWorldList();
    if (Core.NeedsCreateWorldOnStartup())
    {
      CurrentStage = Stage::EnterGameCreate;
      sink.Report("prepare", 0.f, "Creating world...");
    }
    else
    {
      CurrentStage = Stage::EnterGameLoad;
      Core.PrepareLoadWorld(Core.GetAppSettings().DefaultWorld);
      PendingWorldName = Core.GetAppSettings().DefaultWorld;
      sink.Report("prepare", 0.f, "Loading world...");
    }
    return false;

  case Stage::EnterGameCreate:
    Core.PrepareStartupWorldCreation();
    Request.settings = Core.GetProceduralTemplate();
    Request.packs = Core.GetDefaultResourcePackSelection();
    CurrentStage = Stage::PrepareCreate;
    PendingWorldOp = WorldRunnerOp::Create;
    return false;

  case Stage::EnterGameLoad:
    PendingWorldOp = WorldRunnerOp::Load;
    CurrentStage = Stage::WorldOperation;
    sink.Begin(WorldOperationKind::Load);
    return false;

  case Stage::ShutdownQuiesce:
    sink.Begin(WorldOperationKind::Shutdown);
    if (!World.TickBackgroundQuiesce(ShutdownQuiesceState,
                                     std::chrono::milliseconds(100), &sink))
    {
      return false;
    }
    if (Request.shutdownSaveSession)
    {
      CurrentStage = Stage::ShutdownSave;
      return false;
    }
    CurrentStage = Stage::ShutdownFinalize;
    return false;

  case Stage::ShutdownSave:
  {
    // Do not resume streaming after quit-save. PrepareForShutdown follows.
    if (!TickSave(sink, budget, false))
      return false;
    if (SaveFailure)
      return true;
    CurrentStage = Stage::ShutdownFinalize;
    return false;
  }

  case Stage::ShutdownFinalize:
    if (Request.shutdownCloseApplication)
    {
      if (!World.TryFinalizeShutdownAfterQuiesce())
      {
        sink.Report("shutdown", 0.99f, "Closing world...");
        return false;
      }
    }
    else
    {
      World.ResumeAfterSessionSave();
    }
    Success = true;
    Active = false;
    CurrentStage = Stage::Done;
    sink.End(true);
    return true;

  case Stage::Relocation:
    return TickRelocation(sink, budget);

  default:
    break;
  }

  return CurrentStage == Stage::Done || CurrentStage == Stage::Failed;
}

} // namespace cutum
