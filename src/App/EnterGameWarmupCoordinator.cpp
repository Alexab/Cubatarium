#include "App/EnterGameWarmupCoordinator.h"

#include "App/WorldOperationRunner.h"
#include "Core/Platform/Log.h"
#include "Core/Progress/IUProgressSink.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/EnterLitDiagnostics.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace cutum
{

void UEnterGameWarmupCoordinator::ResetFirstPaintBarrier() noexcept
{
  PendingFirstWorldPaint = false;
  FirstWorldPaintWaitMs = 0.0;
  LastFirstPaintProgressMs = -1000.0;
  FirstWorldPaintRepairFrames = 0;
  FirstPaintPeakDebt = 0;
  FirstPaintDisplayProgress = 0.0f;
}

void UEnterGameWarmupCoordinator::ArmFirstPaintBarrier(UWorld &world)
{
  if (const char *probe = std::getenv("CUBA_FLIGHT_QA_FIRST_PAINT_DEBT");
      probe && std::string(probe) == "1")
  {
    const auto focus =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto &settings = world.GetProceduralSettings();
    bool injected = false;
    for (int cy = FloorDiv(settings.MinHeight, CHUNK_SIZE);
         cy <= FloorDiv(settings.MaxHeight, CHUNK_SIZE); ++cy)
    {
      const glm::ivec3 coord(focus.x, cy, focus.z);
      if (!world.HasCurrentChunkSlicePublication(coord) ||
          !world.GetMeshService().HasDrawableGreedyMesh(coord))
      {
        continue;
      }
      const bool physicalLight = world.RequiresLightingLitGate();
      if (physicalLight && !world.HasCurrentChunkSliceLightSettlement(coord))
      {
        throw std::runtime_error(
            "First-paint probe requires current physical light");
      }
      world.GetMeshService().RemoveColumn({focus.x, 0, focus.z}, cy, cy);
      if (physicalLight)
      {
        world.NoteChunkSliceLightCalculationSettled(coord);
        if (!world.HasCurrentChunkSliceLightSettlement(coord))
        {
          throw std::runtime_error(
              "First-paint probe lost its physical light proof");
        }
      }
      if (world.HasCurrentChunkSlicePublication(coord))
      {
        throw std::runtime_error(
            "First-paint probe failed to retire publication");
      }
      CubatariumLogInfo("FirstPaintBarrierProbe",
                        "publication_retired coord=(" +
                            std::to_string(coord.x) + "," +
                            std::to_string(coord.y) + "," +
                            std::to_string(coord.z) +
                            ") voxel_data_preserved=1");
      injected = true;
      break;
    }
    if (!injected)
    {
      throw std::runtime_error(
          "First-paint probe requires a current drawable section");
    }
  }
  PendingFirstWorldPaint = true;
  FirstWorldPaintWaitMs = 0.0;
  LastFirstPaintProgressMs = -1000.0;
  FirstWorldPaintRepairFrames = 0;
  FirstPaintPeakDebt = 0;
  FirstPaintDisplayProgress = 0.0f;
}

void UEnterGameWarmupCoordinator::TickFirstPaintBarrier(
    UWorld &world, ULatestProgressSink &progressSink, double dt)
{
  FirstWorldPaintWaitMs += dt * 1000.0;
  if (!world
           .SampleRequiredPresentationCoverage(
               RequiredPresentationProbeMode::StopOnDebt)
           .Ready())
  {
    ++FirstWorldPaintRepairFrames;
    if (!world.IsEnterLitGateActive())
    {
      world.BeginEnterLitGate();
    }
    world.ValidateRequiredEnterPresentation(FirstWorldPaintWaitMs);
    world.TickEnterWarmupDrainFrame(
        EnterWarmupMeshBudgetDefault(),
        std::max(4, URuntimeTuning::Get().EnterGateMeshDrainIterations), 28.0);
    if (FirstWorldPaintRepairFrames == 1 ||
        FirstWorldPaintWaitMs - LastFirstPaintProgressMs >= 150.0)
    {
      LastFirstPaintProgressMs = FirstWorldPaintWaitMs;
      const auto cov = world.SampleRequiredPresentationCoverage(
          RequiredPresentationProbeMode::FullCensus);
      const int terrainDebt =
          cov.missing_data_columns + cov.unknown_sections;
      const int lightDebt = cov.light_unready_sections;
      const int meshDebt = cov.publication_unready_sections;
      const int totalDebt = terrainDebt + lightDebt + meshDebt;
      if (totalDebt > FirstPaintPeakDebt)
      {
        FirstPaintPeakDebt = totalDebt;
      }
      const float rawProg =
          FirstPaintPeakDebt > 0
              ? std::clamp(1.0f - static_cast<float>(totalDebt) /
                                      static_cast<float>(FirstPaintPeakDebt),
                           0.02f, 0.99f)
              : 0.99f;
      FirstPaintDisplayProgress =
          std::max(FirstPaintDisplayProgress, rawProg);
      std::string message;
      if (terrainDebt > 0)
      {
        message = "Preparing terrain (" + std::to_string(terrainDebt) +
                  " left)...";
      }
      else if (lightDebt > 0)
      {
        message = "Lighting world (" + std::to_string(lightDebt) +
                  " sections left)...";
      }
      else if (meshDebt > 0)
      {
        message = "Building terrain meshes (" + std::to_string(meshDebt) +
                  " left)...";
      }
      else
      {
        message = "Entering world...";
      }
      progressSink.Report("prepare_view", FirstPaintDisplayProgress, message);
    }
  }
}

bool UEnterGameWarmupCoordinator::TryCompleteFirstPaintBeforeRender(
    UWorld &world, UGeometryEngine &geometry)
{
  if (!PendingFirstWorldPaint)
  {
    return false;
  }
  geometry.PrepareFrameRendering();
  if (!world
           .SampleRequiredPresentationCoverage(
               RequiredPresentationProbeMode::StopOnDebt)
           .Ready())
  {
    return false;
  }
  world.EndEnterLitGate();
  PendingFirstWorldPaint = false;
  CubatariumLogInfo(
      "FirstPaintBarrier",
      "ready_before_render wait_ms=" + std::to_string(FirstWorldPaintWaitMs) +
          " repair_frames=" + std::to_string(FirstWorldPaintRepairFrames));
  return true;
}

void UEnterGameWarmupCoordinator::TickEnterGameGpuWarmup(
    UWorld &world, UGeometryEngine *geometry, UWorldOperationRunner &runner,
    ULatestProgressSink &progressSink, double dt)
{
  constexpr int kGpuWarmupMaxFrames = 24;
  constexpr int kGpuWarmupMinFrames = 3;
  constexpr int kGpuWarmupMeshBudget = EnterWarmupMeshBudgetDefault();
  const int gateIterations =
      std::max(4, URuntimeTuning::Get().EnterGateMeshDrainIterations);
  const int remaining = runner.EnterGameGpuWarmupFramesRemaining();
  const int frame = kGpuWarmupMaxFrames - remaining;
  EnterWarmupStepSample stepSample{};
  const auto &physBefore = world.GetPhysicsTelemetry();
  const int relightCompletedBefore = physBefore.RelightCompletedN;
  const int gpuFinishBefore = physBefore.GpuFinishN;
  if (geometry)
  {
    const bool coopPrepared = world.IsSpawnAreaPreparedByCooperativeLoad();
    const bool drainCpu = ShouldDrainPreparedEnterWarmup(
        coopPrepared,
        world.HasPendingAsyncRelightWork() ||
            world.GetPendingTerrainRelightFifoCount() > 0 ||
            world.NeedsEnterGameMeshWarmup() ||
            world.GetMeshService().GetAsyncInFlightCount() > 0 ||
            world.GetMeshService().GetMeshCompletedSize() > 0 ||
            world.GetMeshService().GetPendingCaptureCount() > 0 ||
            world.GetMeshService().GetPendingGpuAppliesCount() > 0,
        world.IsEnterVisibilityReady(), world.IsEnterUnderfeetPresentReady(),
        world.SampleRequiredPresentationCoverage().Ready());
    if (frame == 0 && ShouldResetRenderStateForGpuWarmup(coopPrepared))
    {
      geometry->ResetWorldRenderState();
      LogWorldLoadDiag("gpu_warmup_reset", world);
    }
    if (!world.IsEnterLitGateActive() && drainCpu)
    {
      UEnterLitDiagnostics::BeginSession("application_gpu_warmup");
      world.BeginEnterLitGate();
    }
    if (drainCpu && world.IsEnterLitGateActive())
    {
      const auto t0 = std::chrono::high_resolution_clock::now();
      world.TickEnterWarmupDrainFrame(kGpuWarmupMeshBudget, gateIterations,
                                      28.0);
      const double drainFrameMs = std::chrono::duration<double, std::milli>(
                                      std::chrono::high_resolution_clock::now() -
                                      t0)
                                      .count();
      stepSample.drain_mesh_ms = drainFrameMs * 0.35;
      stepSample.gate_drain_ms = drainFrameMs * 0.65;
      if (drainFrameMs > 100.0)
      {
        CubatariumLogInfo("EnterWarmup",
                          "TickEnterWarmupDrainFrame ms=" +
                              std::to_string(drainFrameMs));
      }
    }
    else if (drainCpu &&
             ShouldRunEnterStreamingWarmupDespiteSpawnPrepared(coopPrepared))
    {
      if (world.NeedsEnterGameMeshWarmup())
      {
        world.DrainEnterGameMeshWarmup(kGpuWarmupMeshBudget);
      }
      world.TickEnterStreamingWarmup(gateIterations);
    }
    if (drainCpu)
    {
      const auto t0 = std::chrono::high_resolution_clock::now();
      world.TickEnterFovLitPass(
          std::max(1, URuntimeTuning::Get().EnterFovLitCaptureBudget));
      stepSample.lit_pass_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - t0)
              .count();
      if (stepSample.lit_pass_ms > 100.0)
      {
        CubatariumLogInfo("EnterWarmup", "TickEnterFovLitPass ms=" +
                                             std::to_string(stepSample.lit_pass_ms));
      }
    }
    const auto &physAfter = world.GetPhysicsTelemetry();
    stepSample.relight_drain_ms = physAfter.RelightDrainMs;
    stepSample.mesh_emerge_ms = physAfter.MeshEmergeMs;
    stepSample.mesh_immediate_ms = physAfter.MeshImmediateMs;
    stepSample.mesh_emerge_prep_missing_ms =
        physAfter.MeshEmergePrepMissingMs;
    stepSample.mesh_emerge_prep_sticky_ms = physAfter.MeshEmergePrepStickyMs;
    stepSample.mesh_emerge_prep_drop_dirty_ms =
        physAfter.MeshEmergePrepDropDirtyMs;
    stepSample.relight_completed_delta =
        physAfter.RelightCompletedN - relightCompletedBefore;
    stepSample.gpu_finish_delta = physAfter.GpuFinishN - gpuFinishBefore;
    UEnterLitDiagnostics::RecordFrameSteps(stepSample);
    const bool uploadReady =
        frame >= kGpuWarmupMinFrames - 1 &&
        (coopPrepared || !world.NeedsEnterGameMeshWarmup());
    if (uploadReady)
    {
      world.WarmupVisibleListAtCamera();
      if (ShouldWarmupGreedyGpuDuringEnter(
              remaining, world.IsSpawnAreaPreparedByCooperativeLoad(), frame,
              kGpuWarmupMinFrames))
      {
        geometry->WarmupGreedyGpuFromWorld();
        LogWorldLoadDiag("gpu_warmup_draw", world);
      }
    }
  }
  runner.AdvanceEnterGameGpuWarmup(progressSink, dt * 1000.0);
}

} // namespace cutum
