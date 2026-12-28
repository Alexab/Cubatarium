#include "App/FrameLoopCoordinator.h"

#include "App/Application.h"
#include "App/Core.h"
#include "App/Diagnostics/FramePerfMonitor.h"
#include "App/Settings/AppState.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Platform/Log.h"
#include "Core/Progress/IUProgressSink.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Diagnostics/CreaturePassTimingProbe.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/InfluenceResolver.h"
#include "Game/Interaction/BlockInputController.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/ViewEngine.h"
#include "World/Core/World.h"
#include "World/Math/BlockTypes.h"
#include "World/Mesh/WorldMeshService.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>

namespace cutum
{

namespace
{

class UEngineAutosaveHost final : public IUAutosaveHost
{
public:
  UEngineAutosaveHost(UCore *core, UWorld *world, UApplication *application)
      : Core(core), World(world), Application(application)
  {
  }

  bool IsInGame() const override
  {
    return Core && World && Application &&
           Application->GetState() == AppState::InGame;
  }

  bool IsMainMenuWithWorldSession() const override
  {
    return Core && World && Application &&
           Application->GetState() == AppState::MainMenu &&
           Application->HasWorldSession();
  }

  bool CanWriteOwnership() const override
  {
    return World && Core && World->CanWriteOwnership();
  }

  std::string GetActiveWorldFolder() const override
  {
    return Core ? Core->GetActiveWorldFolder().string() : std::string{};
  }

  bool IsFrameEditHot() const override
  {
    if (!World)
    {
      return false;
    }
    const PhysicsTelemetry &tele = World->GetPhysicsTelemetry();
    if (tele.BreakCompleteN > 0 || tele.PlaceCompleteN > 0)
    {
      return true;
    }
    return World->GetMeshService().GetLastMeshImmediateCount() > 0;
  }

  void RecordAutosaveDeferred() override
  {
    if (World)
    {
      ++World->GetPhysicsTelemetryMutable().AutosaveDeferredN;
    }
  }

  void RecordAutosaveSkippedTick() override
  {
    if (World)
    {
      ++World->GetPhysicsTelemetryMutable().AutosaveSkippedTickN;
    }
  }

  bool HasActiveCooperativeOperation() const override
  {
    return World && World->HasActiveCooperativeOperation();
  }

  void CancelCooperativeOperation() override
  {
    if (World)
    {
      World->CancelCooperativeOperation();
    }
  }

  void BeginCooperativeSave(const std::string &folder) override
  {
    if (World)
    {
      World->BeginCooperativeSave(folder);
    }
  }

  AutosaveStepOutcome TickCooperativeSaveStep() override
  {
    AutosaveStepOutcome outcome;
    if (!World)
    {
      return outcome;
    }
    UNullProgressSink sink;
    if (!World->TickCooperativeSave(sink, /*chunkBudget=*/1))
    {
      return outcome;
    }
    outcome.Finished = true;
    outcome.ErrorMessage = World->GetCooperativeSaveError();
    outcome.ErrorCode = World->GetCooperativeSaveErrorCode();
    outcome.BlockedByUnreadableTerrain =
        World->IsCooperativeSaveBlockedByUnreadableTerrain();
    if (!outcome.ErrorMessage.empty())
    {
      CubatariumLogError("Autosave", outcome.ErrorMessage);
    }
    World->ResumeAfterSessionSave();
    return outcome;
  }

  void ShowFatalSaveFailure(const std::string &message) override
  {
    if (Application)
    {
      Application->ShowFatalSaveFailure(message);
    }
  }

private:
  UCore *Core{nullptr};
  UWorld *World{nullptr};
  UApplication *Application{nullptr};
};

} // namespace

void UFrameLoopCoordinator::RefreshEngineEditHotSticky(
    UAutosaveController &autosave, UWorld *world,
    std::chrono::steady_clock::time_point now)
{
  UEngineAutosaveHost host(nullptr, world, nullptr);
  autosave.RefreshEditHotSticky(host, now);
}

void UFrameLoopCoordinator::TickEngineAutosaveTimer(
    UAutosaveController &autosave, UCore *core, UWorld *world,
    UApplication *application, std::chrono::steady_clock::time_point now)
{
  UEngineAutosaveHost host(core, world, application);
  autosave.TickTimer(host, now);
}

void UFrameLoopCoordinator::TickEngineBudgetedAutosave(
    UAutosaveController &autosave, UCore *core, UWorld *world,
    UApplication *application, std::chrono::steady_clock::time_point now)
{
  UEngineAutosaveHost host(core, world, application);
  autosave.TickBudgetedSave(host, now);
}

void UFrameLoopCoordinator::PrepareFrameDelta(UWorld *world, double deltaTime)
{
  if (world)
  {
    world->SetWallFrameDelta(deltaTime);
  }
}

void UFrameLoopCoordinator::ResetPerFramePhysicsTelemetry(UWorld &world)
{
  // A loading paint can reuse the same UWorld before another streaming tick.
  world.GetMeshService().GetCache().ResetEarlyFluidSurfaceBudget();
  PhysicsTelemetry &tele = world.GetPhysicsTelemetryMutable();
  tele.ViewsMs = 0.0;
  tele.DoMovementMs = 0.0;
  tele.EnsureCollisionMs = 0.0;
  tele.CreatureTickMs = 0.0;
  tele.CameraDoMovementMs = 0.0;
  tele.CameraGroundSupportMs = 0.0;
  tele.CameraLocomotionMs = 0.0;
  tele.CameraHorizMoveMs = 0.0;
  tele.CameraSyncMs = 0.0;
  tele.EnvironmentTickMs = 0.0;
  tele.NpcIntentExecuteMs = 0.0;
  tele.ControlledInfluenceMs = 0.0;
  tele.VitalsTickMs = 0.0;
  tele.StatusEffectsTickMs = 0.0;
  tele.CreaturesTotal = 0;
  tele.CreaturesAiTicked = 0;
  tele.WorldCreaturesSkipped = 0;
  tele.PlayerLocomotionBlockMs = 0.0;
  tele.WorldAiAfterPlayerMs = 0.0;
  tele.CreaturesAiBudget = 0;
  tele.CreaturesAiDeferred = 0;
  tele.WorldStreamingPhaseMs = 0.0;
  tele.BlockInputMs = 0.0;
  tele.TickEnvMs = 0.0;
  tele.BreakCompleteN = 0;
  tele.BreakInflightRaceN = 0;
  tele.BreakDarkFaceN = 0;
  tele.PlaceCompleteN = 0;
  tele.PlaceEmissionN = 0;
  tele.AutosaveDeferredN = 0;
  tele.AutosaveSkippedTickN = 0;
  tele.DigSeamPendingN = 0;
  tele.DigSeamRemeshN = 0;
  tele.StaleRepairWaveN = 0;
  tele.StandRimDirtyN = 0;
  tele.StandRimImmN = 0;
  tele.EditLightEmission = 0;
  tele.FastRelightMs = 0.0;
  tele.EditToFirstMeshMs = 0.0;
}

void UFrameLoopCoordinator::ExecuteFlightSimBreakIfRequested(UWorld &world)
{
  if (!world.ConsumeFlightSimBreakRequest())
  {
    return;
  }
  if (auto camera = world.GetCurrentUserCamera())
  {
    world.UpdateIntersection(camera->GetPosition(), camera->GetFront());
  }
  glm::ivec3 target = world.GetBreakBlockPos();
  bool haveTarget = world.GetIsBlockIntersectionExists() &&
                    world.GetBlockWorld().GetBlock(target) != BLOCK_AIR;
  // An explicit target keeps a synthetic boundary witness independent of
  // physics camera correction and creature interaction range. This opt-in
  // does not affect ordinary block input.
  bool directBreakTarget = false;
  if (const char *blockSpec = std::getenv("CUBA_FLIGHT_BREAK_BLOCK"))
  {
    int x = 0;
    int y = 0;
    int z = 0;
    std::istringstream blockStream(blockSpec);
    if (blockStream >> x >> y >> z)
    {
      target = glm::ivec3(x, y, z);
      directBreakTarget = true;
      haveTarget = world.GetBlockWorld().GetBlock(target) != BLOCK_AIR;
    }
  }
  if (!haveTarget)
  {
    // Standing ocean save may look at empty air/water; break underfeet solid.
    if (auto camera = world.GetCurrentUserCamera())
    {
      const glm::vec3 eye = camera->GetPosition();
      const int bx = static_cast<int>(std::floor(eye.x));
      const int by = static_cast<int>(std::floor(eye.y));
      const int bz = static_cast<int>(std::floor(eye.z));
      for (int dy = 1; dy <= 12 && !haveTarget; ++dy)
      {
        const glm::ivec3 cand(bx, by - dy, bz);
        const BlockId id = world.GetBlockWorld().GetBlock(cand);
        if (id != BLOCK_AIR && world.GetBlockRegistry().IsSolid(id))
        {
          target = cand;
          haveTarget = true;
        }
      }
    }
  }
  if (haveTarget)
  {
    UCreature *controlled = world.GetControlledCreature();
    if (controlled && !directBreakTarget)
    {
      CreatureIntent intent = controlled->GetIntent();
      intent.Influence = InfluenceIntent{};
      intent.Influence.Channel = InfluenceChannel::Dig;
      intent.Influence.TargetBlockPos = target;
      intent.Influence.HasTargetBlock = true;
      controlled->SetIntent(intent);
      InfluencePrediction pred = InfluenceResolver::Resolve(
          world, *controlled, world.GetGameMode(), nullptr);
      InfluenceApplier::Apply(world, pred, world.GetGameMode(),
                              /*dt=*/1.0e6f);
      CreatureIntent cleared = controlled->GetIntent();
      cleared.Influence = InfluenceIntent{};
      controlled->SetIntent(cleared);
    }
    else
    {
      world.StartBreakSession(target);
      const bool completed = world.CompleteBreakSession();
      if (directBreakTarget)
      {
        std::cout << "flight-sim: explicit break target=(" << target.x << ","
                  << target.y << "," << target.z << ") completed=" << completed
                  << " after=" << world.GetBlockWorld().GetBlock(target)
                  << std::endl;
      }
    }
  }
  else if (directBreakTarget)
  {
    std::cout << "flight-sim: explicit break target is not solid" << std::endl;
  }
}

void UFrameLoopCoordinator::ApplyDiagnosticBreakEyeOverride(UWorld &world)
{
  // Opt-in synthetic boundary witness: physics may snap the player back to
  // the ground after AppRunner selects the break target. Restore only the
  // diagnostic render eye after simulation so the centre ray and the broken
  // boundary block remain coincident. Ordinary runs never enter this branch.
  static const std::optional<std::array<float, 5>> cachedEye =
      []() -> std::optional<std::array<float, 5>>
  {
    const char *eyeSpec = std::getenv("CUBA_FLIGHT_BREAK_EYE");
    if (!eyeSpec)
    {
      return std::nullopt;
    }
    std::array<float, 5> values{};
    std::istringstream eyeStream(eyeSpec);
    if (eyeStream >> values[0] >> values[1] >> values[2] >> values[3] >>
        values[4])
    {
      return values;
    }
    return std::nullopt;
  }();
  if (cachedEye)
  {
    if (auto camera = world.GetCurrentUserCamera())
    {
      camera->SetPosition(
          glm::vec3((*cachedEye)[0], (*cachedEye)[1], (*cachedEye)[2]));
      camera->SetOrientation((*cachedEye)[3], (*cachedEye)[4]);
    }
  }
}

void UFrameLoopCoordinator::TickWorldLogic(const FrameLoopContext &ctx,
                                           double deltaTime)
{
  using clock = std::chrono::steady_clock;
  if (ctx.World)
  {
    ResetPerFramePhysicsTelemetry(*ctx.World);
  }

  if (ctx.Views)
  {
    const auto t0 = clock::now();
    {
      UFrameStageWatchdog::Scope stage("world.views_update");
      ctx.Views->UpdateFrameTime();
    }
    if (ctx.World)
    {
      ctx.World->GetPhysicsTelemetryMutable().ViewsMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
  }

  if (ctx.World && ctx.Application &&
      ctx.Application->GetState() == AppState::InGame)
  {
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.do_movement");
      ctx.World->DoMovement();
      ctx.World->GetPhysicsTelemetryMutable().DoMovementMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
    // Era14: stream/mesh outside DoMovement so phys_ms stays locomotion-only.
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.streaming_phase");
      const auto phaseWorld = ctx.World;
      const auto phaseGeometry = ctx.Geometries;
      phaseWorld->TickWorldStreamingPhase(
          {phaseGeometry.get(),
           [](void *owner, const UWorld &phase, const UBlockWorld &blocks,
              const UBlockRegistry &registry, UChunkMeshCache &cache,
              glm::ivec3 eye, uint64_t frameEpoch)
           {
             if (!owner)
             {
               return;
             }
             auto &geometry = *static_cast<UGeometryEngine *>(owner);
             if (auto *medium = geometry.BorrowFluidMediumForStreaming(&phase))
             {
               medium->AdvanceMedium(blocks, registry, cache, eye, frameEpoch);
             }
           }});
      ctx.World->GetPhysicsTelemetryMutable().WorldStreamingPhaseMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }

    UFrameStageWatchdog::Scope postStage("world.post_streaming_logic");
    ExecuteFlightSimBreakIfRequested(*ctx.World);
    ApplyDiagnosticBreakEyeOverride(*ctx.World);

    if (ctx.BlockInput)
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.block_input");
      BlockInputContext inputCtx;
      inputCtx.World = ctx.World;
      inputCtx.Geometries = ctx.Geometries.get();
      inputCtx.Ui = ctx.Core ? &ctx.Core->GetUiSettings() : nullptr;
      inputCtx.Window = ctx.DesktopWindow;
      inputCtx.App = ctx.Application;
      ctx.BlockInput->Tick(static_cast<float>(deltaTime), inputCtx);
      ctx.World->GetPhysicsTelemetryMutable().BlockInputMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
    RefreshEngineEditHotSticky(Autosave, ctx.World.get());

    // DigSeam after BlockInput so dig Immediate is visible and we do not stack
    // a second Immediate on the dig frame (manual 215711).
    {
      PhysicsTelemetry &tele = ctx.World->GetPhysicsTelemetryMutable();
      UWorldMeshService &mesh = ctx.World->GetMeshService();
      UFrameStageWatchdog::Scope stage("world.dig_seam_drain");
      mesh.TickDigSeamDrain(ctx.World->GetBlockWorld(),
                            ctx.World->GetBlockRegistry(), &tele);
      tele.DigSeamPendingN = mesh.GetLastDigSeamPendingN();
      tele.DigSeamRemeshN = mesh.GetLastDigSeamRemeshN();
      if (tele.DigSeamRemeshN > 0)
      {
        tele.MeshImmediateCount = mesh.GetLastMeshImmediateCount();
        tele.MeshImmediateMs = mesh.GetLastMeshImmediateMs();
      }
    }
  }

  TickEngineAutosaveTimer(Autosave, ctx.Core, ctx.World.get(),
                          ctx.Application);
}

void UFrameLoopCoordinator::TickBudgetedAutosave(const FrameLoopContext &ctx)
{
  const auto tAutosave = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("window.autosave");
    TickEngineBudgetedAutosave(Autosave, ctx.Core, ctx.World.get(),
                               ctx.Application);
  }
  if (ctx.World)
  {
    ctx.World->SetLastAutosaveMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - tAutosave)
            .count());
  }
}

void UFrameLoopCoordinator::TickFrame(
    const FrameLoopContext &ctx, double deltaTime,
    const std::function<void()> &processPlatformInput,
    const std::function<void()> &preApplicationUpdate)
{
  const auto inputBegin = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("window.process_input");
    if (processPlatformInput)
    {
      processPlatformInput();
    }
  }
  const double inputMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - inputBegin)
          .count();

  const auto appBegin = std::chrono::high_resolution_clock::now();
  if (preApplicationUpdate)
  {
    preApplicationUpdate();
  }
  if (ctx.Application)
  {
    UFrameStageWatchdog::Scope stage("window.application_update");
    ctx.Application->Update(deltaTime);
  }
  const double appMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - appBegin)
          .count();

  const auto worldBegin = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("window.logic_update");
    TickWorldLogic(ctx, deltaTime);
  }
  const double worldMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - worldBegin)
          .count();

  if (ctx.World)
  {
    ctx.World->SetLastInputMs(inputMs);
    ctx.World->SetLastAppUpdateMs(appMs);
    ctx.World->SetLastWorldTickMs(worldMs);
  }

  // Outside worldMs so autosave Init/Ticks do not inflate world_extra.
  TickBudgetedAutosave(ctx);
}

void UFrameLoopCoordinator::RecordFrameTiming(const FrameLoopContext &ctx,
                                              double swapWaitMs,
                                              double frameWallMs)
{
  if (ctx.World)
  {
    ctx.World->SetLastSwapWaitMs(swapWaitMs);
  }
  if (ctx.World && ctx.Application &&
      ctx.Application->GetState() == AppState::InGame)
  {
    double interval = 2.0;
    if (ctx.Core)
    {
      interval = ctx.Core->GetUiSettings().PerfLogIntervalSec;
    }
    UFrameStageWatchdog::Scope stage("window.perf_emit");
    UCreaturePassTimingProbe::CompleteWindowFrame(frameWallMs, swapWaitMs);
    UFramePerfMonitor::OnInGameFrame(*ctx.World, swapWaitMs, interval,
                                     frameWallMs);
    ctx.Application->RecordItemPerformanceFrame(frameWallMs, swapWaitMs);
  }
}

} // namespace cutum
