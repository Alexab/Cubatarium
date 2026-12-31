#include "World/Streaming/ColumnWorldRecordDomain.h"
#include "World/Streaming/VisualCacheChanges.h"
#include "World/Streaming/ColumnFrameObservation.h"
#include "World/Streaming/ColumnRelightInstallDomain.h"
#include "World/Streaming/IdleLightBand.h"
#include "World/Streaming/ColumnWorldPass.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Streaming/ColumnInterestDomain.h"
#include "World/Lighting/LightCalculationSettlement.h"
#include "World/Persistence/OwnershipSnapshot.h"
// #include <QPainter>
// #include <QJsonDocument>
// #include <QJsonObject>
// #include <QJsonValue>
// #include <QJsonArray>
// #include <QFile>
#include "Activity/WorldCreatureActivitySink.h"
#include "Core/Platform/Log.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "Core/Settings/RenderSettings.h"
#include "Audio/AudioApi.h"
#include "Audio/MaterialSoundMap.h"
#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Progress/IUProgressSink.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Player/Player.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Game/Economy/ResourceEconomy.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ToolCapabilities.h"
#include "Gpu/RenderBackendCaps.h"
#include "World/View/IUWorldCameraView.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkBuffer.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/KnownAirTerrainSlice.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "World/Core/WorldThreadState.h"
#include "World/Core/WorldOwnedCallbacks.h"
#include "World/Core/WorldFluidFacade.h"
#include "World/Core/WorldViewBinding.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/MovementDiagnosticsRecorder.h"
#include "World/Environment/WeatherAutoController.h"
#include "World/Environment/WeatherBiomeUtil.h"
#include "World/Fluids/FluidColumnSummary.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Interaction/BlockBreakService.h"
#include "World/Interaction/BlockPlacementService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/AsyncRelightBuilder.h"
#include "World/Lighting/AsyncRelightDriver.h"
#include "World/Lighting/TerrainRelightCoordinator.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/ColumnRelightInputs.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightChangeSet.h"
#include "World/Lighting/LightSampleApproach.h"
#include "World/Lighting/LightingPipelineFactory.h"
#include "World/Lighting/LitApplyInstaller.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Lighting/SceneLightRefresh.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/FluidCellState.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/WorldMeshDirtyPolicy.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Mesh/InitialMeshIntake.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Physics/FluidReflowScan.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/PhysicsProfileFactory.h"
#include "World/Physics/WorldBlockPhysicsService.h"
#include "World/Physics/WorldChunkDirtyService.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/Streaming/AntiFlickerPolicy.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnEmergeBump.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/ColumnRecordCoordinator.h"
#include "World/Streaming/ColumnRenderablePolicy.h"
#include "World/Streaming/ColumnVisualReadyPolicy.h"
#include "World/Streaming/DependencyStampBuilder.h"
#include "World/Streaming/EnterVisualGate.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/MeshLightStalePolicy.h"
#include "World/Streaming/MeshLitGate.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/NearestVisibleSlice.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "World/Streaming/OceanFrontierPolicy.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/RelightInstallPlanner.h"
#include "World/Streaming/RequiredDataCoverage.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/StandingReadinessSample.h"
#include "World/Streaming/LeadingLightColumn.h"
#include "World/Streaming/RingReadinessBudget.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/VisibleBlackAttribution.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"
#include "World/Streaming/WorldStreaming.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/ProceduralConfigIO.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContext.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using json = nlohmann::json;

#include "World/Core/EnterWarmupCoordinator.h"
#include "World/Core/WorldReadinessHelpers.h"

namespace cutum
{

void UEnterWarmupCoordinator::PrepareEnterGameSession(UWorld &world)
{
  world.PrepareEnterGameSession();
}

bool UEnterWarmupCoordinator::DrainEnterGameMeshWarmup(UWorld &world, int budget)
{
  return world.DrainEnterGameMeshWarmup(budget);
}

int UEnterWarmupCoordinator::MarkEnterMissingMeshesDirty(UWorld &world)
{
  return world.MarkEnterMissingMeshesDirty();
}

bool UEnterWarmupCoordinator::IsSpawnMeshRingReady(const UWorld &world)
{
  return world.IsSpawnMeshRingReady();
}

bool UEnterWarmupCoordinator::NeedsEnterGameVisualWarmup(const UWorld &world)
{
  return world.NeedsEnterGameVisualWarmup();
}

bool UEnterWarmupCoordinator::ValidateRequiredEnterPresentation(
    UWorld &world, double elapsed_ms)
{
  return world.ValidateRequiredEnterPresentation(elapsed_ms);
}

int UEnterWarmupCoordinator::TickEnterFovLitPass(
    UWorld &world, int capture_budget)
{
  return world.TickEnterFovLitPass(capture_budget);
}

bool UEnterWarmupCoordinator::IsEnterVisibilityReady(const UWorld &world)
{
  return world.IsEnterVisibilityReady();
}

bool UEnterWarmupCoordinator::IsEnterUnderfeetPresentReady(const UWorld &world)
{
  return world.IsEnterUnderfeetPresentReady();
}

bool UEnterWarmupCoordinator::IsCreateSpawnWarmupSettled(const UWorld &world)
{
  return world.IsCreateSpawnWarmupSettled();
}

bool UEnterWarmupCoordinator::IsEnterStreamingWarmupSettled(const UWorld &world)
{
  return world.IsEnterStreamingWarmupSettled();
}

void UWorld::WarmupSpawnAreaForEnterGame()
{
  Streaming->WarmupSpawnAreaForEnterGame(*this);
}

namespace
{
json RequiredPresentationJson(const RequiredPresentationCoverage &s,
                              int renderer_radius)
{
  return {{"schema", "required-presentation-witness.v2"},
          {"domain", "configured-render-ring.v1"},
          {"render_distance_chunks", renderer_radius},
          {"radius", s.radius},
          {"min_y", s.min_y},
          {"max_y", s.max_y},
          {"columns", s.columns},
          {"expected_columns", s.expected_columns},
          {"sections", s.sections},
          {"expected_sections", s.expected_sections},
          {"missing_data_columns", s.missing_data_columns},
          {"unknown_sections", s.unknown_sections},
          {"known_air_sections", s.known_air_sections},
          {"resident_air_sections", s.resident_air_sections},
          {"surface_sections", s.surface_sections},
          {"certified_no_surface_sections", s.certified_no_surface_sections},
          {"light_unready_sections", s.light_unready_sections},
          {"publication_unready_sections", s.publication_unready_sections},
          {"ready", s.Ready()}};
}
} // namespace

int UWorld::GetRequiredPresentationRadius() const
{
  return MeshService
             ? std::max(1, MeshService->GetCache().GetRenderDistanceChunks())
             : std::max(1, EffectiveRenderDistance);
}

void UWorld::MaintainRequiredWorldInputs(int data_budget,
                                         int light_visit_budget)
{
  if (!Streaming || !Streaming->GetStreamer() || !BlockRegistry)
    return;
  auto &streamer = *Streaming->GetStreamer();
  const auto focus = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const auto domain = RequiredWorldDomain::ForRenderDistance(
      GetRequiredPresentationRadius(), RequiresLightingLitGate());
  streamer.SetRequiredDataDomain(focus, domain.data,
                                 IsEnterSessionActive() || IsEnterLitGateActive());
  const uint64_t sample_epoch =
      MeshService ? MeshService->GetCache().GetCaptureStore().WorldEpoch() : 0;
  const double sample_horizon =
      AsyncRelight ? AsyncRelight->GetLightSampleHorizonSeconds()
                   : LightSampleApproachOptions{}.horizon_seconds;
  int forecast_visits = 0, forecast_clipped = 0;
  if (MeshService && RequiresLightingLitGate() &&
      BlockWorld.GetVerticalProfile().SliceBounds(focus.y, CHUNK_SIZE))
  {
    // Prime the bounded approach footprint before the eye crosses a section.
    // Register the actual focus first; the fair queue services it first on
    // entry.
    GetRenderDemandStore().RequestLightSample(focus, sample_epoch,
                                              StreamingFrameEpoch, 8);
    for (int dy = -1; dy <= 1; ++dy)
      for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
        {
          const auto coord = focus + glm::ivec3(dx, dy, dz);
          if (coord != focus &&
              BlockWorld.GetVerticalProfile().SliceBounds(coord.y, CHUNK_SIZE))
            GetRenderDemandStore().RequestLightSample(coord, sample_epoch,
                                                      StreamingFrameEpoch, 8);
        }
    // Register potential object samples before the enter/presentation gate.
    // A first draw must not be the first time an AIR field becomes required.
    // The approach ring also covers objects entering view on camera turns.
    const auto request_object = [&](glm::vec3 position, glm::vec3 velocity,
                                    LightSampleApproachOptions options)
    {
      auto cell = WorldPosToBlock(position);
      if (BlockRegistry->BlocksMovement(BlockWorld.GetBlock(cell)))
        ++cell.y;
      options.horizon_seconds = sample_horizon;
      bool clipped = false;
      forecast_visits += VisitLightSampleApproach(
          cell, velocity, BlockWorld.GetVerticalProfile(),
          [&](glm::ivec3 coord)
          {
            if (std::max(std::abs(coord.x - focus.x),
                         std::abs(coord.z - focus.z)) <= domain.approach)
              GetRenderDemandStore().RequestLightSample(coord, sample_epoch,
                                                        StreamingFrameEpoch, 8);
          },
          options, &clipped);
      forecast_clipped += clipped;
    };
    ForEachCreature(
        [&](const UCreature &creature)
        {
          const auto size = creature.GetBounds().currentSizeBlocks;
          const auto &facts = creature.GetLocomotionFacts();
          const auto velocity = facts.actualVelocity;
          LightSampleApproachOptions options;
          if (facts.mode == CreatureMovementMode::Walking && !facts.onGround &&
              !facts.inFluid)
            options.terminal_fall_speed =
                UCreatureLocomotionController::TerminalFallSpeed;
          request_object(creature.GetBodyOrigin() +
                             glm::vec3(0, size.y * .5f, 0),
                         velocity, options);
          if (creature.GetId() == GetControlledCreatureId())
            request_object(creature.GetEyePosition(), velocity, options);
        });
    GetItemSystem().ForEachRenderItemMotion(
        [&](glm::vec3 position, glm::vec3 velocity, float gravity)
        {
          LightSampleApproachOptions options;
          options.gravity = gravity;
          request_object(position, velocity, options);
        });
  }
  BlockWorld.GetChunkManager().RetireAbsentSectionLightFields(
      256,
      [&](glm::ivec3 coord)
      {
        return std::max(std::abs(coord.x - focus.x),
                        std::abs(coord.z - focus.z)) <= domain.data &&
               BlockWorld.GetVerticalProfile()
                   .SliceBounds(coord.y, CHUNK_SIZE)
                   .has_value() &&
               MeshService &&
               GetRenderDemandStore().HasLightSampleDemand(coord, sample_epoch,
                                                           StreamingFrameEpoch);
      });
  const int requested = streamer.EnsureDataColumns(
      RequiredDataColumns(focus, domain.data), std::max(0, data_budget));
  int sample_captures = 0;
  UChunkRenderDemandStore::LightSampleDrainStats sample_stats;
  if (MeshService)
    sample_stats = GetRenderDemandStore().DrainLightSampleDemands(
        sample_epoch, StreamingFrameEpoch, 8,
        [&](glm::ivec3 coord)
        {
          if (!RequiresLightingLitGate())
            return;
          if (BlockWorld.HasCompleteLightSamplingCalculation(
                  coord, BlockRegistry->GetDefinitionsCatalogSnapshot()))
          {
            // A neighbor repair can complete the physical field after the
            // earlier settlement was invalidated. Record current proof before
            // waking retained geometry, without scheduling a second mesh.
            if (MeshService->GetCache().IsGeometryAwaitingLight(coord) &&
                !HasCurrentChunkSliceLightSettlement(coord))
              NoteChunkSliceLightCalculationSettled(coord);
            return;
          }
          for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
              if (!IsTerrainColumnCompleteFast({coord.x + dx, 0, coord.z + dz}))
                return;
          NotePendingLightBeforeMesh(
              {coord.x, 0, coord.z}, coord.y * CHUNK_SIZE,
              coord.y * CHUNK_SIZE + CHUNK_SIZE - 1, "required_light_sample");
          // Mesh-oriented FIFO admission can defer a sample consumer for
          // seconds despite ready data. One bounded foreground capture shares
          // the existing worker, validation, apply and accounting paths.
          if (sample_captures == 0 &&
              (BlockWorld.GetChunkManager().HasChunk(coord) ||
               BlockWorld.IsKnownAbsentAirChunk(coord)) &&
              !IsAsyncRelightColumnInFlight({coord.x, coord.z}) &&
              (!AsyncRelight ||
               AsyncRelight->GetQueuedJobCount() +
                       AsyncRelight->GetCompletedSize() <
                   static_cast<size_t>(
                       std::max(1, AsyncRelight->GetWorkerCount()) * 4)))
          {
            sample_captures += EnqueueAsyncTerrainColumnRelight(
                coord.x * CHUNK_SIZE, coord.z * CHUNK_SIZE,
                coord.y * CHUNK_SIZE, coord.y * CHUNK_SIZE + CHUNK_SIZE - 1,
                true, true, true, true, "light_sample_consumer");
          }
        },
        [&](glm::ivec3 coord)
        {
          return RequiresLightingLitGate() &&
                 !BlockWorld.HasCompleteLightSamplingCalculation(
                     coord, BlockRegistry->GetDefinitionsCatalogSnapshot());
        });
  // The data halo is already leased. Use only a spare sample capture
  // slot for a deferred approach column, leaving the original FIFO owner
  // to reconcile against the validated result on its next visit.
  if (!sample_captures && light_visit_budget > 0 && MeshService && Persistence &&
      ProceduralTemplate.AsyncRelight && RequiresLightingLitGate() &&
      !IsEnterSessionActive() && !IsEnterLitGateActive() &&
      LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold &&
      HasAsyncRelightAdmissionRoom() && AsyncRelight &&
      AsyncRelight->GetQueuedJobCount() + AsyncRelight->GetCompletedSize() <
          static_cast<size_t>(std::max(1, AsyncRelight->GetWorkerCount()) * 4))
  {
    const auto key = FindLeadingLightColumn(
        focus, GetLastMovementDirXz(), domain.light, StreamingFrameEpoch,
        CHUNK_SIZE, [&](glm::ivec2 candidate)
        {
          if (IsAsyncRelightColumnInFlight(candidate) ||
              PendingLightBeforeMesh.find(candidate) == PendingLightBeforeMesh.end())
            return false;
          const auto owner =
              Persistence->GetTerrainColumnRelightQueueInfo(candidate * CHUNK_SIZE);
          if (!owner.deferred_far || owner.in_deque || owner.deferred_visible)
            return false;
          for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
              if (!IsTerrainColumnCompleteFast({candidate.x + dx, 0, candidate.y + dz}))
                return false;
          return true;
        });
    if (key)
    {
      const auto &pending = PendingLightBeforeMesh.at(*key);
      const auto block = *key * CHUNK_SIZE;
      sample_captures += EnqueueAsyncTerrainColumnRelight(
          block.x, block.y, pending.min_y, pending.max_y,
          true, true, true, false, "leading_light_column");
    }
  }
  int noted = 0;
  if (RequiresLightingLitGate())
    Streaming->GetRequiredLightScan().Drain(
        focus, domain.light, light_visit_budget,
        [&](glm::ivec3 column)
        {
          for (int hz = -1; hz <= 1; ++hz)
            for (int hx = -1; hx <= 1; ++hx)
              if (!IsTerrainColumnCompleteFast(column + glm::ivec3(hx, 0, hz)))
                return;
          const glm::ivec2 key(column.x, column.z);
          if (!HasCurrentColumnLightCoverage(key, ProceduralTemplate.MinHeight,
                                             ProceduralTemplate.MaxHeight))
          {
            NotePendingLightBeforeMesh(column, ProceduralTemplate.MinHeight,
                                       ProceduralTemplate.MaxHeight,
                                       "required_world_input_closure");
            ++noted;
          }
        });
  if ((requested || noted || sample_stats.fresh_active || sample_captures) &&
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    CubatariumLogInfo(
        "RequiredWorldInputs",
        "focus=(" + std::to_string(focus.x) + "," + std::to_string(focus.z) +
            ") presentation=" + std::to_string(domain.presentation) +
            " light=" + std::to_string(domain.light) +
            " data=" + std::to_string(domain.data) +
            " requested=" + std::to_string(requested) +
            " light_noted=" + std::to_string(noted) +
            " sample_visits=" + std::to_string(sample_stats.visited) +
            " sample_fresh=" + std::to_string(sample_stats.fresh_active) +
            " sample_fair=" + std::to_string(sample_stats.fair_active) +
            " sample_examined=" + std::to_string(sample_stats.examined) +
            " sample_captures=" + std::to_string(sample_captures) +
            " forecast_horizon_s=" + std::to_string(sample_horizon) +
            " forecast_visits=" + std::to_string(forecast_visits) +
            " forecast_clipped=" + std::to_string(forecast_clipped) +
            " epoch=" + std::to_string(StreamingFrameEpoch));
}

RequiredPresentationCoverage UWorld::SampleRequiredPresentationCoverage(
    RequiredPresentationProbeMode mode) const
{
  const bool stop_on_debt = mode == RequiredPresentationProbeMode::StopOnDebt;
  RequiredPresentationCoverage out;
  out.radius = GetRequiredPresentationRadius();
  out.min_y = ProceduralTemplate.MinHeight;
  out.max_y = ProceduralTemplate.MaxHeight;
  const int cy0 = FloorDiv(out.min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(out.max_y, CHUNK_SIZE);
  out.expected_columns = (2 * out.radius + 1) * (2 * out.radius + 1);
  out.expected_sections = out.expected_columns * (cy1 - cy0 + 1);
  const auto focus = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  UBlockWorld::InputStampValidationBatch absence;
  for (int z = focus.z - out.radius; z <= focus.z + out.radius; ++z)
    for (int x = focus.x - out.radius; x <= focus.x + out.radius; ++x)
    {
      ++out.columns;
      const bool data_complete = IsTerrainColumnCompleteFast({x, 0, z});
      if (!data_complete)
      {
        ++out.missing_data_columns;
        if (stop_on_debt)
          return out;
      }
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(x, cy, z);
        const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
        if (!chunk)
        {
          const bool known_air =
              data_complete &&
              BlockWorld.IsKnownAbsentAirChunk(coord, &absence);
          out.ObserveAbsent(known_air);
          const bool sample_light =
              !RequiresLightingLitGate() || !MeshService ||
              !GetRenderDemandStore().HasLightSampleDemand(
                  coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
                  StreamingFrameEpoch) ||
              BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog);
          if (known_air && !sample_light)
            ++out.light_unready_sections;
          if (stop_on_debt && (!known_air || !sample_light))
            return out;
          continue;
        }
        const bool no_surface = HasCurrentNoSurfaceProof(coord);
        if (no_surface)
          ++out.certified_no_surface_sections;
        const bool sample_required =
            MeshService &&
            GetRenderDemandStore().HasLightSampleDemand(
                coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
                StreamingFrameEpoch);
        const bool light =
            !RequiresLightingLitGate() || (no_surface && !sample_required) ||
            BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog);
        const bool publication = HasCurrentChunkSlicePublication(coord);
        out.ObserveResident(chunk->IsAirOnly(), light, publication);
        if (stop_on_debt && (!light || !publication))
          return out;
      }
    }
  return out;
}

nlohmann::json UWorld::ObserveRequiredPresentationBlocker(glm::ivec3 coord) const
{
  const auto &cache = GetMeshService().GetCache();
  const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  const auto queue = cache.ObserveSectionWork(coord);
  const bool field_required = RequiresLightingLitGate() &&
      ((chunk && !HasCurrentNoSurfaceProof(coord)) ||
       GetRenderDemandStore().HasLightSampleDemand(coord, epoch, StreamingFrameEpoch));
  const bool field_current = field_required &&
      BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog);
  const bool settled = chunk && ChunkSliceHasCurrentLightSettlement(*this, coord);
  const glm::ivec3 ground(coord.x, 0, coord.z);
  const char *owner = queue.owner;
  const char *input_owner = "none";
  const char *input_owner_scope = "none";
  const char *waiting_for = "current_mesh_publication";
  const char *next = queue.next_transition;
  if (!chunk && (!IsTerrainColumnCompleteFast(ground) ||
                 !BlockWorld.IsKnownAbsentAirChunk(coord)))
  {
    waiting_for = "terrain_section_or_known_air";
    const auto *scheduler = Streaming ? Streaming->GetChunkScheduler() : nullptr;
    if (Persistence && Persistence->HasTerrainColumnIoOwner(ground))
      input_owner = "terrain_disk_load";
    else if (scheduler && scheduler->IsPending(ground))
      input_owner = "terrain_generation_scheduler";
    if (input_owner != std::string_view("none"))
      input_owner_scope = "column";
    next = "obtain_current_terrain_section";
  }
  else if (field_required && !field_current)
  {
    waiting_for = "current_physical_light_field";
    next = "install_current_light_calculation";
    const glm::ivec2 column(coord.x, coord.z);
    if (IsAsyncRelightColumnInFlight(column))
    {
      input_owner = "async_relight_column";
      input_owner_scope = "column";
    }
    else if (Persistence)
    {
      const auto light_queue = Persistence->GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
      if (light_queue.y_band_defined && light_queue.min_world_y <= coord.y * CHUNK_SIZE &&
          light_queue.max_world_y >= (coord.y + 1) * CHUNK_SIZE - 1)
      {
        if (light_queue.in_deque)
          input_owner = "terrain_relight_fifo";
        else if (light_queue.deferred_visible)
          input_owner = "deferred_visible_relight";
        else if (light_queue.deferred_far)
          input_owner = "deferred_far_relight";
        if (light_queue.in_deque || light_queue.deferred_visible || light_queue.deferred_far)
          input_owner_scope = "signed_section_band";
      }
    }
  }
  else if (field_required && chunk && !settled)
  {
    waiting_for = "current_light_settlement";
    next = "confirm_current_light_calculation";
  }
  return {{"coord", {coord.x, coord.y, coord.z}}, {"world_epoch", epoch},
          {"incarnation", chunk ? chunk->GetIncarnation() : 0},
          {"owner", owner}, {"mesh_queue", queue.owner},
          {"input_owner", input_owner}, {"input_owner_scope", input_owner_scope},
          {"waiting_for", waiting_for}, {"next_transition", next},
          {"physical_field_required", field_required},
          {"physical_field_current", field_current}, {"settled", settled}};
}

bool UWorld::ValidateRequiredEnterPresentation(double elapsed_ms)
{
  // A column ticket is not an executable owner of every vertical section.
  // Recover exact ownerless publication debt, including zero-quad previews.
  const auto center = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = GetRequiredPresentationRadius();
  auto &mesh = GetMeshService();
  auto &cache = mesh.GetCache();
  const auto world_epoch = cache.GetCaptureStore().WorldEpoch();
  int admitted = 0;
  const int admit_cap = IsEnterLitGateActive() ? 24 : 4;
  RequiredPublicationRepairScan.Drain(
      center, radius, FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
      FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE),
      IsEnterLitGateActive() ? 512 : 256,
      [&](glm::ivec3 coord)
      {
        const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
        if (!chunk || HasCurrentChunkSlicePublication(coord))
          return;
        const bool no_surface = chunk->IsAirOnly() || HasCurrentNoSurfaceProof(coord);
        if (RequiresLightingLitGate() && !no_surface &&
            !ChunkSliceHasCurrentLightSettlement(*this, coord))
          return;
        if (mesh.IsChunkMeshDirty(coord))
        {
          // A priority ticket can outlive the work it requested. Retire only
          // after the actual publication, all version floors and current
          // physical inputs prove it fulfilled, with no active successor owner.
          // Priority or terminal-column flags alone cannot authorize this.
          if (CurrentSlicePublicationInputsReadyForWarmup(*this, coord))
          {
            cache.ClearDirtyAndRemeshAfterApply(coord);
            CubatariumLogInfo("RequiredPublicationRepair",
                              "retire_input_equivalent_dirty coord=(" +
                                  std::to_string(coord.x) + "," +
                                  std::to_string(coord.y) + "," +
                                  std::to_string(coord.z) + ")");
            return;
          }
          // An existing ordinary remesh can otherwise be muted by terminal
          // column/quiesce policy. Exact required publication debt owns
          // priority.
          if (mesh.HasDrawableGreedyMesh(coord) &&
              !cache.PrioritizeVisibleLightRepairRemesh(coord))
          {
            mesh.RequeueDirtyPriority(
                coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
            (void)cache.PrioritizeVisibleLightRepairRemesh(coord);
          }
          return;
        }
        if (mesh.IsRemeshAfterApplyPending(coord) ||
            mesh.HasInflightMeshBuild(coord) || mesh.IsPendingGpuApply(coord) ||
            mesh.IsGpuExtractInFlight(coord) ||
            cache.HasPendingCaptureWork(coord))
          return;
        const auto published = cache.GetMeshPublishRevs(coord);
        const auto *record = GetRenderDemandStore().Find(coord);
        // Refresh a lagging shadow only from a current actual publication.
        // Never lower a desired revision or declare a queue admission complete.
        if (record && record->world_epoch == world_epoch &&
            record->incarnation == chunk->GetIncarnation() &&
            !cache.HasProvisionalLightPreview(coord) &&
            cache.IsPublishedMeshCurrentForInputs(coord, BlockWorld) &&
            published.light_rev == chunk->GetLightFieldRevision() &&
            cache.GetMeshedLightRevision(coord) == published.light_rev &&
            mesh.GetChunkMeshRevision(coord) <= published.geom_rev)
        {
          GetRenderDemandStore().NotePublishedRevs(coord, published.geom_rev,
                                                   published.light_rev);
          if (HasCurrentChunkSlicePublication(coord))
            return;
        }
        if (admitted < admit_cap && !HasStablePublishedFaceDebt(coord))
        {
          EnsureVisualRepairDirtyPriority(coord);
          if (mesh.IsChunkMeshDirty(coord) ||
              mesh.IsRemeshAfterApplyPending(coord))
            ++admitted;
        }
      });
  bool ready = SampleRequiredPresentationCoverage(
                   RequiredPresentationProbeMode::StopOnDebt)
                   .Ready();
  if (elapsed_ms < LastRequiredRingDiagnosticMs ||
      elapsed_ms - LastRequiredRingDiagnosticMs >= 2000.0 || ready)
  {
    const auto coverage = SampleRequiredPresentationCoverage();
    ready = coverage.Ready();
    LastRequiredRingDiagnosticMs = elapsed_ms;
    auto row =
        RequiredPresentationJson(coverage, cache.GetRenderDistanceChunks());
    row["phase"] = "enter_gate";
    row["elapsed_ms"] = elapsed_ms;
    row["enter_gate_active"] = IsEnterLitGateActive();
    row["enter_session_active"] = IsEnterSessionActive();
    row["streaming_enabled"] = IsStreamingEnabled();
    row["lit_quiesce"] = MeshService->IsEnterLitQuiesce();
    row["mesh_drain_final"] = PhysicsTelemetryData.MeshDrainFinal;
    row["mesh_schedule_final"] = PhysicsTelemetryData.MeshScheduleFinal;
    row["mesh_schedule_observation"] = {
        {"scheduled", cache.GetLastMeshDirtyScheduleOkN()},
        {"first_mesh_scheduled", cache.GetLastMeshDirtyScheduleOkFmN()},
        {"remesh_scheduled", cache.GetLastMeshDirtyScheduleOkRemeshN()},
        {"first_mesh_cap", cache.GetLastFirstMeshScheduleEffectiveCap()},
        {"first_mesh_lane", cache.GetLastScheduleLaneFmN()},
        {"remesh_lane", cache.GetLastScheduleLaneRemeshN()},
        {"lane_starve_reason", cache.GetLastScheduleLaneStarveReason()},
        {"skip_pipeline", cache.GetLastMeshDirtyScheduleSkipPipelineN()},
        {"skip_snapshot", cache.GetLastMeshDirtyScheduleSkipSnapshotN()},
        {"skip_soft_defer", cache.GetLastMeshDirtyScheduleSkipSoftDeferN()},
        {"skip_locked", cache.GetLastMeshDirtyScheduleSkipLockedN()},
        {"skip_orphan", cache.GetLastMeshDirtyScheduleSkipOrphanN()},
        {"skip_remesh_starve",
         cache.GetLastMeshDirtyScheduleSkipRemeshStarveN()},
        {"skip_outside_focus",
         cache.GetLastMeshDirtyScheduleSkipOutsideFocusFmN()},
        {"skip_other", cache.GetLastMeshDirtyScheduleSkipOtherN()},
        {"snapshot_budget_ms", cache.GetMeshSnapshotBudgetMs()},
        {"emerge_budget_ms", cache.GetMeshEmergeTotalBudgetMs()}};
    const auto &snapshotDefers = cache.GetLastMeshSnapshotDeferStats();
    row["snapshot_defers"] = {
        {"refresh_count_budget", snapshotDefers.RefreshCountBudget},
        {"pipeline_bytes", snapshotDefers.PipelineBytes},
        {"missing_capture_band", snapshotDefers.MissingCaptureBand},
        {"dependency_changed", snapshotDefers.DependencyChanged},
        {"missing_neighbor_faces", snapshotDefers.MissingNeighborFaces},
        {"publication_rejected", snapshotDefers.PublicationRejected},
        {"store_commit_rejected", snapshotDefers.StoreCommitRejected}};
    row["blockers"] = json::array();
    const auto focus =
        UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
    const auto &mesh = GetMeshService();
    const auto &cache = mesh.GetCache();
    for (int z = focus.z - coverage.radius;
         z <= focus.z + coverage.radius && row["blockers"].size() < 32; ++z)
      for (int x = focus.x - coverage.radius;
           x <= focus.x + coverage.radius && row["blockers"].size() < 32; ++x)
        for (int cy = FloorDiv(coverage.min_y, CHUNK_SIZE);
             cy <= FloorDiv(coverage.max_y, CHUNK_SIZE) &&
             row["blockers"].size() < 32;
             ++cy)
        {
          const glm::ivec3 coord(x, cy, z);
          const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
          if (!chunk)
          {
            if (coverage.missing_data_columns == 0 && coverage.unknown_sections == 0 &&
                coverage.light_unready_sections == 0)
              continue;
            auto blocker = ObserveRequiredPresentationBlocker(coord);
            if (blocker["waiting_for"] != "current_mesh_publication")
              row["blockers"].push_back(std::move(blocker));
            continue;
          }
          if (HasCurrentChunkSlicePublication(coord))
            continue;
          const auto *demand = GetRenderDemandStore().Find(coord);
          const auto published = cache.GetMeshPublishRevs(coord);
          int32_t queue_index = -1, queue_size = 0;
          const auto queue_kind =
              cache.GetDirtyQueueTrace(coord, queue_index, queue_size);
          auto blocker = ObserveRequiredPresentationBlocker(coord);
          blocker.update({
              {"dirty_queue_kind", queue_kind},
              {"dirty_queue_index", queue_index},
              {"dirty_queue_size", queue_size},
              {"dirty_queue_age_frames", cache.GetDirtyQueueAgeFrames(coord)},
              {"drawable", mesh.HasDrawableGreedyMesh(coord)},
              {"published_draw", cache.HasPublishedSectionDraw(coord)},
              {"satisfies", mesh.HasMeshSatisfyingColumnReady(coord)},
              {"inputs_current",
               cache.IsPublishedMeshCurrentForInputs(coord, BlockWorld)},
              {"dirty", mesh.IsChunkMeshDirty(coord)},
              {"remesh_after_apply", mesh.IsRemeshAfterApplyPending(coord)},
              {"mesh_inflight", mesh.HasInflightMeshBuild(coord)},
              {"gpu_pending", mesh.IsPendingGpuApply(coord)},
              {"extract_inflight", mesh.IsGpuExtractInFlight(coord)},
              {"capture_pending", cache.HasPendingCaptureWork(coord)},
              {"published_light_refresh_pending",
               cache.IsPublishedLightRefreshPending(coord)},
              {"provisional", cache.HasProvisionalLightPreview(coord)},
              {"stable_face_debt", HasStablePublishedFaceDebt(coord)},
              {"occluded_publication", HasCurrentOccludedSlicePublication(coord)},
              {"defer_until_lit", cache.IsDeferMeshUntilLit(coord)},
              {"repair_defer_until_lit", cache.ShouldDeferMeshRepairUntilLit(coord)},
              {"field_light", chunk->GetLightFieldRevision()},
              {"meshed_light", cache.GetMeshedLightRevision(coord)},
              {"published_light", published.light_rev},
              {"source_geom", mesh.GetChunkMeshRevision(coord)},
              {"tracked_source_geom", cache.GetInflightSourceRevision(coord)},
              {"all_cpu_builder_owned", cache.GetAsyncBuilderInFlightCount()},
              {"all_mesh_completed", cache.GetMeshCompletedSize()},
              {"published_geom", published.geom_rev}});
          if (demand)
          {
            blocker["geom"] = {demand->desired_geom_rev,
                               demand->published_geom_rev};
            blocker["light"] = {demand->desired_light_rev,
                                demand->published_light_rev};
            blocker["coverage"] = {demand->desired_coverage_gen,
                                   demand->published_coverage_gen};
            blocker["face_debt_mask"] = demand->face_debt_mask;
          }
          struct RecentJobs
          {
            glm::ivec3 coord;
            json rows = json::array();
          } jobs{coord};
          UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
          UJobStageTrace::ForEachNewest(
              1024,
              [](const JobStageSpan &span, void *opaque)
              {
                auto &recent = *static_cast<RecentJobs *>(opaque);
                if (span.cx != recent.coord.x || span.cy != recent.coord.y ||
                    span.cz != recent.coord.z || recent.rows.size() >= 8)
                  return;
                recent.rows.push_back(
                    {{"job_id", span.job_id},
                     {"stage", UJobStageTrace::StageName(span.stage)},
                     {"reason",
                      UJobStageTrace::TerminalReasonName(span.terminal_reason)},
                     {"source_geom", span.source_geom_rev},
                     {"source_light", span.source_light_rev},
                     {"desired_geom", span.desired_geom_rev},
                     {"desired_light", span.desired_light_rev},
                     {"published_geom", span.published_geom_rev},
                     {"published_light", span.published_light_rev},
                     {"elapsed_ms", span.elapsed_ms}});
              },
              &jobs);
          blocker["recent_jobs"] = std::move(jobs.rows);
          row["blockers"].push_back(std::move(blocker));
        }
    CubatariumLogInfo("RequiredPresentationWitness", row.dump());
  }
  return ready;
}

void UWorld::RecordFirstRenderedRequiredRing()
{
  if (FirstRenderedRequiredRingRecorded)
    return;
  FirstRenderedRequiredRingRecorded = true;
  auto row = RequiredPresentationJson(
      SampleRequiredPresentationCoverage(),
      MeshService->GetCache().GetRenderDistanceChunks());
  const auto focus = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  row["phase"] = "first_world_paint";
  row["focus"] = {focus.x, focus.y, focus.z};
  row["world_epoch"] = MeshService->GetCache().GetCaptureStore().WorldEpoch();
  row["render_pass_complete"] = true;
  if (row["publication_unready_sections"].get<int>() > 0)
  {
    const auto &cache = MeshService->GetCache();
    auto &details = row["unready_publications"] = json::array();
    const int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
    const int cy1 = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
    const int radius = GetRequiredPresentationRadius();
    for (int z = focus.z-radius; z <= focus.z+radius; ++z)
      for (int x = focus.x-radius; x <= focus.x+radius; ++x)
        for (int cy = cy0; cy <= cy1 && details.size() < 128; ++cy)
        {
          const glm::ivec3 coord(x,cy,z);
          if (!BlockWorld.GetChunkManager().GetChunk(coord) || HasCurrentChunkSlicePublication(coord))
            continue;
          const auto published = cache.GetMeshPublishRevs(coord);
          const auto *demand = GetRenderDemandStore().Find(coord);
          details.push_back({{"coord",{x,cy,z}},
              {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,BlockWorld)},
              {"drawable",MeshService->HasDrawableGreedyMesh(coord)},
              {"dirty",MeshService->IsChunkMeshDirty(coord)},
              {"cpu_owner",cache.HasCpuMeshBuildInFlight(coord)},
              {"capture_owner",cache.HasPendingCaptureWork(coord)},
              {"gpu_owner",MeshService->IsPendingGpuApply(coord)},
              {"published_geom",published.geom_rev},
              {"desired_geom",demand?demand->desired_geom_rev:0},
              {"face_debt",demand?demand->face_debt_mask:0}});
        }
    row["unready_publications_limit"] = 128;
  }
  CubatariumLogInfo("FirstWorldFrameWitness", row.dump());
  Streaming->LogWorldMemoryPhase(*this, "first_world_paint");
  CubatariumFlushLogs();
}

void UWorld::PrepareEnterGameSession()
{
  FirstRenderedRequiredRingRecorded = false;
  LastRequiredRingDiagnosticMs = -2000.0;
  RequiredPublicationRepairScan.Reset();
  Streaming->PrepareEnterGameSession(*this);
}

namespace
{

int EnterGameMeshRadiusChunks(const UWorld &world)
{
  // Era20/33: Dirty/greedy underfeet r≤2 for enter mesh burst — not full FOV.
  // LitDrawable ring=4 settle is NeedsEnterGameVisualWarmup. r=4 Dirty thrash
  // left missing sticky while dirty_n≈30 (214138).
  (void)world;
  return 2;
}

void EnterSpawnMeshPresentableBand(const UWorld &world, int &out_cy0,
                                   int &out_cy1)
{
  const glm::ivec3 focus = world.GetPreferredLoadFocusBlock();
  const auto &proc = world.GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(std::max(proc.MinHeight, focus.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy,
                               out_cy0, out_cy1,
                               FloorDiv(proc.MinHeight, CHUNK_SIZE));
}

bool HasBlockingSpawnMeshDirty(const UWorld &world,
                               const UWorldMeshService &mesh, glm::ivec3 center,
                               int radius)
{
  if (!world.IsEnterLitGateActive() && !world.IsEnterSessionActive())
  {
    return mesh.HasDirtyWithinHorizontalRadius(center, radius);
  }
  int cy0 = FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnMeshPresentableBand(world, cy0, cy1);
  return mesh.HasUnsatisfiedDirtyInHorizontalRadiusBand(center, radius, cy0,
                                                        cy1);
}

bool EnterMeshAsyncBlocksRing(const UWorld &world,
                              const UWorldMeshService &mesh,
                              glm::ivec3 center_ground_chunk, int radius_chunks)
{
  // Era53 / Phase 5.5.1: under enter gate only near-band async blocks ring
  // (full spawn radius hinterland async is PresentableCatchUp / cruise).
  if (world.IsEnterLitGateActive() || world.IsEnterSessionActive())
  {
    const int near_r = EnterMeshAsyncBlockRadiusChunks(radius_chunks);
    int cy0 = FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
    int cy1 = 0;
    EnterSpawnMeshPresentableBand(world, cy0, cy1);
    glm::ivec3 blocker{};
    bool completed = false;
    return mesh.FindFirstUndrawableAsyncMeshInHorizontalBand(
        center_ground_chunk, near_r, cy0, cy1, blocker, completed);
  }
  return mesh.HasPendingAsyncMeshWork();
}

bool HasDirtyWithinHorizontalRadiusBand(const UWorldMeshService &mesh,
                                        glm::ivec3 center, int radius, int cy0,
                                        int cy1)
{
  return mesh.HasUnsatisfiedDirtyInHorizontalRadiusBand(center, radius, cy0,
                                                        cy1);
}

bool FindFirstSpawnRingMissingGreedyImpl(const UWorld &world,
                                         glm::ivec3 &out_coord)
{
  // Do not CountNonAir here: under streamer contention it can stall for
  // minutes. SoftDefer empty has HasGreedy but !Drawable — treat as missing
  // (sky-only) only when the slice still has solid. True-empty 0-quad is ready.
  // Presentable cy band (not cy=0 only): underfeet can be ready while bedrock
  // SoftDefer empty kept missing=1 forever (manual 182802).
  const glm::ivec3 focus = world.GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus);
  const int radius = EnterGameMeshRadiusChunks(world);
  const UWorldMeshService &mesh = world.GetMeshService();
  const auto &proc = world.GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(std::max(proc.MinHeight, focus.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(proc.MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                               cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
  auto has_non_air = [](const UChunk *chunk) -> bool
  {
    if (!chunk)
    {
      return false;
    }
    return !chunk->IsAirOnly();
  };
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
        if (!world.GetBlockWorld().GetChunkManager().HasChunk(coord))
        {
          continue;
        }
        if (mesh.HasInflightMeshBuild(coord) || mesh.IsPendingGpuApply(coord))
        {
          continue;
        }
        if (mesh.HasMeshSatisfyingColumnReady(coord))
        {
          continue;
        }
        if (mesh.HasGreedyMesh(coord) &&
            !has_non_air(
                world.GetBlockWorld().GetChunkManager().GetChunk(coord)))
        {
          continue;
        }
        out_coord = coord;
        return true;
      }
    }
  }
  return false;
}

bool HasMissingGreedyMeshesNearFocus(const UWorld &world)
{
  glm::ivec3 unused{};
  return FindFirstSpawnRingMissingGreedyImpl(world, unused);
}

} // namespace

bool UWorld::DrainEnterGameMeshWarmup(int budget)
{
  if (!BlockWorldReady && CachedBlockCount == 0 &&
      MeshService->GetGreedyCacheSize() == 0)
  {
    return true;
  }
  UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 center =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = EnterGameMeshRadiusChunks(*this);
  const bool spawn_meshes_pending =
      HasBlockingSpawnMeshDirty(*this, mesh, center, radius) ||
      HasMissingGreedyMeshesNearFocus(*this);
  const bool async_mesh_pending =
      EnterMeshAsyncBlocksRing(*this, mesh, center, radius);
  const int gpu_pending_near =
      mesh.CountPendingGpuAppliesInHorizontalRadius(center, radius);
  // Era43e/43f: must not return early while GPU uploads remain.
  if (!ShouldContinueEnterMeshWarmupDrain(spawn_meshes_pending,
                                          async_mesh_pending, gpu_pending_near))
  {
    return true;
  }
  if (!BlockRegistry)
  {
    return mesh.GetGreedyCacheSize() > 0;
  }
  const UChunkEmergeCoordinator::FrameBudget mesh_budget =
      UChunkEmergeCoordinator::CooperativeWarmupBudget(std::max(budget, 16));
  // Never MarkAllDirtyFromWorld here: ForEachChunk races with streamer workers
  // and re-dirties the entire load radius every frame (hang / crash).
  if (spawn_meshes_pending && HasMissingGreedyMeshesNearFocus(*this))
  {
    const auto &proc = GetProceduralSettings();
    const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
    const int player_cy = FloorDiv(
        std::max(proc.MinHeight, GetPreferredLoadFocusBlock().y), CHUNK_SIZE);
    const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
    int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
    int cy1 = 0;
    EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                                 cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        for (int cy = cy0; cy <= cy1; ++cy)
        {
          const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
          if (!BlockWorld.GetChunkManager().HasChunk(coord))
          {
            continue;
          }
          // Align with HasMissingGreedyMeshesNearFocus: SoftDefer empty
          // (HasGreedy && !ready && solid) must Dirty — !HasGreedy-only left
          // missing=1 dirty=0 forever (manual enter 143303 ~96% bar).
          if (mesh.HasMeshSatisfyingColumnReady(coord))
          {
            continue;
          }
          if (mesh.HasGreedyMesh(coord))
          {
            const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord);
            bool any_solid = false;
            if (ch)
            {
              any_solid = any_solid || !ch->IsAirOnly();
            }
            if (!any_solid)
            {
              continue;
            }
          }
          EnsureVisualRepairDirtyPriority(coord);
        }
      }
    }
  }
  if (spawn_meshes_pending || async_mesh_pending)
  {
    mesh.RebuildDirtyChunks(BlockWorld, *BlockRegistry,
                            mesh_budget.MaxMeshDrain,
                            mesh_budget.MaxMeshSchedule);
    mesh.DrainAsyncMeshResults(BlockWorld, *BlockRegistry,
                               mesh_budget.MaxMeshDrain);
  }
  if (gpu_pending_near > 0 || mesh.GetPendingGpuAppliesCount() > 0)
  {
    mesh.DrainPendingGpuMeshes(BlockWorld, *BlockRegistry,
                               mesh_budget.MaxMeshDrain,
                               std::max(8.0, static_cast<double>(budget)));
  }
  return !HasMissingGreedyMeshesNearFocus(*this) &&
         !HasBlockingSpawnMeshDirty(*this, mesh, center, radius) &&
         !EnterMeshAsyncBlocksRing(*this, mesh, center, radius) &&
         mesh.CountPendingGpuAppliesInHorizontalRadius(center, radius) == 0;
}

int UWorld::MarkEnterMissingMeshesDirty()
{
  if (!MeshService || !BlockRegistry)
  {
    return 0;
  }
  UWorldMeshService &mesh = *MeshService;
  if (!HasMissingGreedyMeshesNearFocus(*this))
  {
    return 0;
  }
  const glm::ivec3 center =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = EnterGameMeshRadiusChunks(*this);
  const auto &proc = GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(
      std::max(proc.MinHeight, GetPreferredLoadFocusBlock().y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                               cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
  int marked = 0;
  const bool underfeet_exit_blocked =
      IsEnterLitGateActive() && !IsEnterUnderfeetPresentReady();
  // SRBR-P0.3 / manual 202127: underfeet nh≤1 before rim scan order — InGame
  // exit SoT must not wait on hinterland gate_miss while nh=0 stays missing.
  if (underfeet_exit_blocked)
  {
    for (int horiz = 0; horiz <= 1; ++horiz)
    {
      for (int dx = -horiz; dx <= horiz; ++dx)
      {
        for (int dz = -horiz; dz <= horiz; ++dz)
        {
          if (std::max(std::abs(dx), std::abs(dz)) != horiz)
          {
            continue;
          }
          for (int cy = cy0; cy <= cy1; ++cy)
          {
            const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
            if (!BlockWorld.GetChunkManager().HasChunk(coord) ||
                mesh.HasMeshSatisfyingColumnReady(coord) ||
                mesh.IsPendingGpuApply(coord) ||
                mesh.HasInflightMeshBuild(coord))
            {
              continue;
            }
            const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord);
            bool any_solid = false;
            if (ch)
            {
              any_solid = any_solid || !ch->IsAirOnly();
            }
            if (!any_solid)
            {
              continue;
            }
            EnsureVisualRepairDirtyPriority(coord);
            ++marked;
          }
        }
      }
    }
  }
  // SRBR-P0.2: gate SoT slice — one Dirty owner even when ring scan/pin miss
  // (manual 094507: (-5,3,0) orphan soft_held=0 defer=0 inflight=0).
  glm::ivec3 gate_miss{};
  if (FindFirstSpawnRingMissingGreedy(gate_miss) &&
      !mesh.HasInflightMeshBuild(gate_miss) &&
      !mesh.IsPendingGpuApply(gate_miss) &&
      !mesh.HasMeshSatisfyingColumnReady(gate_miss))
  {
    const glm::ivec2 miss_xz(gate_miss.x, gate_miss.z);
    const bool gate_dirty = mesh.IsChunkMeshDirty(gate_miss);
    const bool gate_fm_ticket = GetColumnFlowExecutor().Scheduler().Contains(
        miss_xz, ColumnWorkKind::FirstMesh);
    if (!gate_fm_ticket || !gate_dirty)
    {
      EnsureVisualRepairDirtyPriority(gate_miss);
      marked = 1;
    }
  }
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
        if (!BlockWorld.GetChunkManager().HasChunk(coord))
        {
          continue;
        }
        if (mesh.HasMeshSatisfyingColumnReady(coord))
        {
          continue;
        }
        if (mesh.HasGreedyMesh(coord))
        {
          const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord);
          bool any_solid = false;
          if (ch)
          {
            any_solid = any_solid || !ch->IsAirOnly();
          }
          if (!any_solid)
          {
            continue;
          }
        }
        // SRBR-P0.2: one owner — skip slices already owned by pipeline/ticket.
        const bool soft_held = mesh.IsSoftDeferHeld(coord);
        const bool dirty = mesh.IsChunkMeshDirty(coord);
        const bool raa = mesh.IsRemeshAfterApplyPending(coord);
        const bool inflight = mesh.HasInflightMeshBuild(coord);
        const bool pending_gpu = mesh.IsPendingGpuApply(coord);
        if (soft_held)
        {
          const bool soft_still = mesh.GetCache().IsDeferMeshUntilLit(coord);
          if (ShouldTransferSoftDeferHeldToDirty(soft_held, soft_still))
          {
            EnsureVisualRepairDirtyPriority(coord);
            ++marked;
            continue;
          }
          if (IsEnterLitGateActive())
          {
            const int horiz = std::max(std::abs(coord.x - center.x),
                                       std::abs(coord.z - center.z));
            const bool pending =
                IsPendingLightBeforeMesh(glm::ivec2(coord.x, coord.z));
            if (EnterLitQuiesceMayLiftSpawnSoftDefer(
                    IsEnterLitQuiesceLatched(), horiz, pending,
                    /*spawn_radius=*/2, underfeet_exit_blocked))
            {
              EnsureVisualRepairDirtyPriority(coord);
              ++marked;
            }
          }
          continue;
        }
        const glm::ivec2 col_xz(coord.x, coord.z);
        const bool fm_ticket = GetColumnFlowExecutor().Scheduler().Contains(
            col_xz, ColumnWorkKind::FirstMesh);
        if (fm_ticket && !dirty && !mesh.HasMeshSatisfyingColumnReady(coord))
        {
          EnsureVisualRepairDirtyPriority(coord);
          ++marked;
          continue;
        }
        if (MissSliceAlreadyOwned(dirty, raa, inflight, false, pending_gpu,
                                  fm_ticket, mesh.HasDrawableGreedyMesh(coord)))
        {
          continue;
        }
        EnsureVisualRepairDirtyPriority(coord);
        ++marked;
      }
    }
  }
  return marked;
}

bool UWorld::FindFirstSpawnRingMissingGreedy(glm::ivec3 &out_coord) const
{
  return FindFirstSpawnRingMissingGreedyImpl(*this, out_coord);
}

bool UWorld::IsSpawnMeshRingReady() const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  const glm::ivec3 focus = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus);
  const int radius = EnterGameMeshRadiusChunks(*this);
  const auto &proc = GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(std::max(proc.MinHeight, focus.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                               cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
  const bool underfeet_present = IsEnterUnderfeetPresentReady();
  // Near presentable: underfeet + no near async/gpu (debt may remain
  // hinterland).
  const bool enter_gate_active = EnterLitGateActive || IsEnterSessionActive();
  const bool near_async =
      enter_gate_active &&
      EnterMeshAsyncBlocksRing(*this, *MeshService, center, radius);
  const int near_gpu =
      MeshService->CountPendingGpuAppliesInHorizontalRadius(center, 1);
  const bool near_presentable_ready =
      underfeet_present && !near_async && near_gpu <= 0;
  const bool ignore_hinterland = EnterSpawnRingIgnoresHinterlandMeshDebt(
      EnterLitGateActive || IsEnterSessionActive(), CountEnterVisibilityDebt(),
      underfeet_present, near_presentable_ready);
  if (!ignore_hinterland && CountPostLoadRingNotReady() > 0)
  {
    return false;
  }
  // Era49 / manual 182802: after worklist Done + underfeet, only presentable
  // cy-band Dirty blocks — residual deep SoftDefer empty GPU/async is cruise.
  if (ignore_hinterland)
  {
    const bool async_pending =
        EnterMeshAsyncBlocksRing(*this, *MeshService, center, radius);
    const int gpu_pending =
        MeshService->CountPendingGpuAppliesInHorizontalRadius(center, 1);
    if (gpu_pending > 0 || async_pending)
    {
      return false;
    }
    return !HasDirtyWithinHorizontalRadiusBand(*MeshService, center, radius,
                                               cy0, cy1);
  }
  if (MeshService->HasDirtyWithinHorizontalRadius(center, radius))
  {
    return false;
  }
  const bool async_pending =
      EnterMeshAsyncBlocksRing(*this, *MeshService, center, radius);
  const int gpu_pending =
      MeshService->CountPendingGpuAppliesInHorizontalRadius(center, radius);
  return gpu_pending <= 0 && !async_pending;
}

int UWorld::CountPostLoadRingNotReady() const
{
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int vis_r = EnterVisualWorkRadiusChunks();
  // Enter SLA: keep a true R=4 walk. Cruise must not stomp
  // UnfinishedVisualCache (radius 4 vs streaming R) — dual full walks were ~2×
  // O(R²) per frame.
  if (IsEnterLitGateActive() || IsEnterSessionActive() ||
      GetEnterGameMeshBurstFrames() > 0)
  {
    return CountUnfinishedVisualNear(focus, vis_r);
  }
  auto &cache = UnfinishedVisualCache;
  if (cache.valid && cache.focus.x == focus.x && cache.focus.z == focus.z &&
      cache.radius >= vis_r)
  {
    int n = 0;
    for (uint64_t key : cache.unfinished_keys)
    {
      const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
      const int cz = static_cast<int>(static_cast<uint32_t>(key));
      const int rdx = std::abs(cx - focus.x);
      const int rdz = std::abs(cz - focus.z);
      if (std::max(rdx, rdz) <= vis_r)
      {
        ++n;
      }
    }
    return n;
  }
  return CountUnfinishedVisualNear(focus, vis_r);
}

int UWorld::MarkSpawnRingUnfinishedDirty(int max_marks, int max_horiz)
{
  if (!MeshService || !BlockRegistry || max_marks <= 0)
  {
    return 0;
  }
  UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int vis_r = EnterVisualWorkRadiusChunks();
  const int ring_r = max_horiz < 0 ? vis_r : std::min(vis_r, max_horiz);
  const auto &proc = GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(
      std::max(proc.MinHeight, GetPreferredLoadFocusBlock().y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                               cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
  int marked = 0;
  auto try_mark_slice = [&](glm::ivec3 coord) -> bool
  {
    if (!BlockWorld.GetChunkManager().HasChunk(coord))
    {
      return false;
    }
    if (EnterCatchUpSkipMarkBecauseMeshOwned(
            mesh.HasMeshSatisfyingColumnReady(coord),
            mesh.IsPendingGpuApply(coord),
            IsColumnVisualReady(glm::ivec2(coord.x, coord.z))))
    {
      return false;
    }
    const bool soft_held = mesh.IsSoftDeferHeld(coord);
    const bool dirty = mesh.IsChunkMeshDirty(coord);
    const bool raa = mesh.IsRemeshAfterApplyPending(coord);
    const bool inflight = mesh.HasInflightMeshBuild(coord);
    const bool pending_gpu = mesh.IsPendingGpuApply(coord);
    if (soft_held)
    {
      const bool soft_still = mesh.GetCache().IsDeferMeshUntilLit(coord);
      if (ShouldTransferSoftDeferHeldToDirty(soft_held, soft_still))
      {
        EnsureVisualRepairDirtyPriority(coord);
        return true;
      }
      return false;
    }
    const glm::ivec2 col_xz(coord.x, coord.z);
    const bool fm_ticket = GetColumnFlowExecutor().Scheduler().Contains(
        col_xz, ColumnWorkKind::FirstMesh);
    if (fm_ticket && !dirty && !mesh.HasMeshSatisfyingColumnReady(coord))
    {
      EnsureVisualRepairDirtyPriority(coord);
      return true;
    }
    if (MissSliceAlreadyOwned(dirty, raa, inflight, false, pending_gpu,
                              fm_ticket, mesh.HasDrawableGreedyMesh(coord)))
    {
      return false;
    }
    EnsureVisualRepairDirtyPriority(coord);
    return true;
  };
  // Underfeet-first ring order — nh=0 before rim backlog (miss_stuck SLA).
  for (int horiz = 0; horiz <= ring_r && marked < max_marks; ++horiz)
  {
    for (int dx = -horiz; dx <= horiz && marked < max_marks; ++dx)
    {
      for (int dz = -horiz; dz <= horiz && marked < max_marks; ++dz)
      {
        if (std::max(std::abs(dx), std::abs(dz)) != horiz)
        {
          continue;
        }
        const FocusColumnVisualClass visual_class =
            ClassifyFocusColumnVisual(*this, focus, dx, dz);
        if (!IsUnfinishedFocusColumnVisual(visual_class))
        {
          continue;
        }
        for (int cy = cy0; cy <= cy1 && marked < max_marks; ++cy)
        {
          if (try_mark_slice(glm::ivec3(focus.x + dx, cy, focus.z + dz)))
          {
            ++marked;
          }
        }
      }
    }
  }
  return marked;
}

bool UWorld::HealPinnedMissSlice(glm::ivec3 coord)
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  if (!BlockWorld.GetChunkManager().HasChunk(coord))
  {
    return false;
  }
  UWorldMeshService &mesh = *MeshService;
  if (mesh.HasMeshSatisfyingColumnReady(coord))
  {
    return true;
  }
  const glm::ivec2 col_xz(coord.x, coord.z);
  const bool dirty = mesh.IsChunkMeshDirty(coord);
  const bool soft_held = mesh.IsSoftDeferHeld(coord);
  if (soft_held)
  {
    const bool soft_still = mesh.GetCache().IsDeferMeshUntilLit(coord);
    if (ShouldTransferSoftDeferHeldToDirty(soft_held, soft_still))
    {
      EnsureVisualRepairDirtyPriority(coord);
    }
  }
  else
  {
    const bool fm_ticket = GetColumnFlowExecutor().Scheduler().Contains(
        col_xz, ColumnWorkKind::FirstMesh);
    if (!dirty || fm_ticket)
    {
      EnsureVisualRepairDirtyPriority(coord);
    }
  }
  if (mesh.IsPendingGpuApply(coord) || mesh.IsPendingGpuQueued(coord) ||
      mesh.IsPendingGpuKickedOrDispatched(coord))
  {
    mesh.PreferKickPendingGpuQueued(coord);
  }
  return false;
}

void UWorld::TickEnterGameMeshBurst()
{
  if (EnterGameMeshBurstFrames > 0)
  {
    --EnterGameMeshBurstFrames;
  }
}

void UWorld::BeginEnterGameMeshBurst(int frames)
{
  EnterGameMeshBurstFrames =
      std::max(EnterGameMeshBurstFrames, std::max(0, frames));
}

void UWorld::SetEnterGameWarmupMissingGreedy(int n)
{
  EnterGameWarmupMissingGreedy = std::max(0, n);
  PhysicsTelemetryData.EnterGameWarmupMissingGreedy =
      EnterGameWarmupMissingGreedy;
}

void UWorld::SampleEnterGameMeshWarmupBlockers(
    EnterGameMeshWarmupBlockers &out) const
{
  out = {};
  if (!MeshService || (!BlockWorldReady && CachedBlockCount == 0 &&
                       MeshService->GetGreedyCacheSize() == 0))
  {
    return;
  }
  const UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus);
  const int radius = EnterGameMeshRadiusChunks(*this);
  const auto &proc = GetProceduralSettings();
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const int player_cy = FloorDiv(std::max(proc.MinHeight, focus.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(proc.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = 0;
  EnterSpawnPresentableCyRange(player_cy, sea_cy, proc.FillWater, max_cy, cy0,
                               cy1, FloorDiv(proc.MinHeight, CHUNK_SIZE));
  out.missing_greedy = HasMissingGreedyMeshesNearFocus(*this);
  out.visual_warmup = NeedsEnterGameVisualWarmup();
  const bool enter_warmup_gate = EnterLitGateActive || IsEnterSessionActive();
  const glm::ivec3 focus_ground(center.x, 0, center.z);
  if (enter_warmup_gate)
  {
    // Enter exit: hinterland miss is post-InGame catch-up (SRBR enter
    // convergence).
    out.missing_greedy = IsEnterUnderfeetPresentReady()
                             ? false
                             : mesh.HasMissingGreedyMeshInHorizontalRadius(
                                   BlockWorld, focus_ground, 1);
  }
  if (EnterSpawnRingIgnoresHinterlandMeshDebt(
          enter_warmup_gate, CountEnterVisibilityDebt(),
          IsEnterUnderfeetPresentReady(),
          /*near_presentable_ready=*/
          IsEnterUnderfeetPresentReady() &&
              !EnterMeshAsyncBlocksRing(*this, mesh, center, radius) &&
              mesh.CountPendingGpuAppliesInHorizontalRadius(center, 1) <= 0))
  {
    out.dirty =
        HasDirtyWithinHorizontalRadiusBand(mesh, center, radius, cy0, cy1);
    // Hinterland GPU/async is not an enter blocker; underfeet GPU still is
    // (remaining==0 + CPU drawable used to drop the bar while gpu_finish=0).
    out.gpu_pending_near =
        mesh.CountPendingGpuAppliesInHorizontalRadius(center, 1);
    // Near-band async only (EnterMeshAsyncBlocksRing already near-scoped).
    out.async_mesh_raw_pending_near = mesh.HasAsyncInflightInHorizontalRadius(
        center, EnterMeshAsyncBlockRadiusChunks(radius));
    out.async_mesh_pending =
        EnterMeshAsyncBlocksRing(*this, mesh, center, radius);
    if (out.async_mesh_pending)
    {
      out.async_mesh_blocker_found =
          mesh.FindFirstUndrawableAsyncMeshInHorizontalBand(
              center, EnterMeshAsyncBlockRadiusChunks(radius), cy0, cy1,
              out.async_mesh_blocker_coord, out.async_mesh_blocker_completed);
    }
    return;
  }
  out.dirty = mesh.HasDirtyWithinHorizontalRadius(center, radius);
  out.gpu_pending_near =
      mesh.CountPendingGpuAppliesInHorizontalRadius(center, radius);
  out.async_mesh_pending =
      EnterMeshAsyncBlocksRing(*this, mesh, center, radius);
}

bool UWorld::NeedsEnterGameMeshWarmup() const
{
  // Phase5 S2: post-enter cruise must not pay SampleEnterGameMeshWarmupBlockers
  // every Refresh (~60ms setup_probe). Enter exit still samples while gate or
  // session is active (MeshWarmupFinalize / visual warmup paths included).
  if (!EnterLitGateActive && !IsEnterSessionActive())
  {
    return false;
  }
  if (!BlockWorldReady && CachedBlockCount == 0 &&
      MeshService->GetGreedyCacheSize() == 0)
  {
    return false;
  }
  // Phase 5.2.0: do NOT memo on StreamingFrameEpoch. Epoch advances only in
  // TickWorldStreamingPhase (InGame); Loading/PrepareView freezes it so the
  // first mesh_dirty=1 sample pinned CachedNeedsEnterMeshWarmup forever and
  // stuck PrepareView at 100% until soft_exit 150s.
  EnterGameMeshWarmupBlockers blockers{};
  SampleEnterGameMeshWarmupBlockers(blockers);
  bool need = false;
  if (blockers.dirty || blockers.missing_greedy)
  {
    need = true;
  }
  else if (blockers.async_mesh_pending || blockers.gpu_pending_near > 0)
  {
    need = true;
  }
  else
  {
    need = blockers.visual_warmup;
  }
  CachedNeedsEnterMeshWarmup = need;
  EnterWarmupSampleEpoch = StreamingFrameEpoch;
  return need;
}

bool UWorld::NeedsEnterGameVisualWarmup() const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  // PrepareView already baked spawn-ring Presentable. GpuWarmup is upload-only.
  if (SpawnAreaPreparedByCooperativeLoad)
  {
    return false;
  }
  const bool underfeet_present = IsEnterUnderfeetPresentReady();
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int underfeet_gpu_pending =
      MeshService->CountPendingGpuAppliesInHorizontalRadius(center, 1);
  // Enter north-star: underfeet present — hinterland vis/mesh debt is
  // post-InGame.
  if (IsEnterSessionActive() && underfeet_present &&
      underfeet_gpu_pending <= 0 &&
      (EnterVisualGateCtrl.IsCaptured() || EnterLitQuiesceLatched))
  {
    return false;
  }
  // Yield when LitDrawable r=4 is VisualReady (not r=2 Dirty-clear).
  if (EnterVisualWarmupYieldsToGateRemaining(
          EnterLitGateActive || IsEnterSessionActive(),
          CountEnterVisibilityDebt(), underfeet_present, underfeet_gpu_pending))
  {
    return false;
  }
  const UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus_ground(center.x, 0, center.z);
  const int visual_r = EnterVisualWarmupRadiusChunks();
  if (HasPendingLightBeforeMeshNear(focus_ground, visual_r))
  {
    return true;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const int focus_cy = FloorDiv(
      std::max(ProceduralTemplate.MinHeight, focus_block.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = std::min(max_cy, std::max(focus_cy + 2, sea_cy + 1));
  if (ProceduralTemplate.FillWater)
  {
    cy0 = std::min(cy0,
                   std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                            sea_cy - 1));
  }
  cy0 =
      std::min(cy0, std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                             focus_cy - 1));
  for (int dx = -visual_r; dx <= visual_r; ++dx)
  {
    for (int dz = -visual_r; dz <= visual_r; ++dz)
    {
      const bool soft_underfeet = std::max(std::abs(dx), std::abs(dz)) <= 1;
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
        const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
        if (!chunk)
        {
          continue;
        }
        if (CurrentOccludedSliceReadyForWarmup(*this, coord))
          continue;
        const bool has_drawable = mesh.HasDrawableGreedyMesh(coord);
        const bool has_greedy = mesh.HasGreedyMesh(coord);
        const bool soft_held = mesh.IsSoftDeferHeld(coord);
        const bool empty_or_held = (!has_drawable && has_greedy) || soft_held;
        if (EnterSoftDeferEmptyNeedsFirstMesh(empty_or_held, soft_underfeet))
        {
          return true;
        }
        const bool any_solid = !chunk->IsAirOnly();
        if (!any_solid)
        {
          continue;
        }
        if (!has_greedy && !has_drawable)
        {
          return true;
        }
        if (mesh.IsPendingGpuApply(coord) || mesh.IsGpuExtractInFlight(coord))
        {
          return true;
        }
        if (!soft_underfeet)
        {
          continue;
        }
        const bool fully_dark = has_drawable &&
                                mesh.GetCache().ChunkHasFullyDarkFace(coord) &&
                                !mesh.ChunkHasLitDrawableFace(coord);
        const bool lit_drawable =
            has_drawable && mesh.ChunkHasLitDrawableFace(coord);
        const bool pending_col = IsPendingLightBeforeMeshSlice(coord);
        const bool stale = fully_dark && MeshService->ChunkHasStaleDarkFaces(
                                             coord, BlockWorld);
        const bool true_dark = fully_dark && !pending_col && !stale &&
                               HasCurrentChunkSliceLightSettlement(coord) &&
                               IsChunkSliceRenderReady(coord);
        if (!EnterUnderfeetSliceReady(lit_drawable, pending_col, true_dark))
        {
          return true;
        }
        // SoftDefer empty / !drawable is a hole — not present.
        if (soft_held && !has_drawable)
        {
          return true;
        }
        if (has_drawable && !IsChunkSliceRenderReady(coord))
        {
          return true;
        }
      }
    }
  }
  return false;
}

int UWorld::GetPendingTerrainRelightFifoCount() const
{
  return Persistence ? Persistence->GetPendingTerrainColumnRelightCount() : 0;
}

TerrainRelightQueueSizes UWorld::GetTerrainRelightQueueSizes() const
{
  return Persistence ? Persistence->GetTerrainRelightQueueSizes() : TerrainRelightQueueSizes{};
}

bool UWorld::IsColumnHistoryDiagnosticsEnabled()
{
  static const bool enabled = IsEnvironmentFlagEnabledUncached("CUBATARIUM_COLUMN_HISTORY_DIAGNOSTICS");
  return enabled;
}

std::string UWorld::FormatColumnHistoryWindow() const
{
  std::ostringstream out;
  const auto append = [&](const char *name, const ColumnHistoryWindow &window, size_t live)
  {
    out << ' ' << name << "_start=" << window.start
        << ' ' << name << "_peak=" << window.peak
        << ' ' << name << "_admissions=" << window.admissions
        << ' ' << name << "_live=" << live;
  };
  append("records", ColumnRecords.GetHistoryWindow(), ColumnRecords.Size());
  append("pending", PendingLightHistoryWindow, PendingLightBeforeMesh.size());
  const auto queues = GetTerrainRelightQueueSizes();
  append("deferred", Persistence ? Persistence->GetDeferredHistoryWindow() : ColumnHistoryWindow{},
         queues.deferred_columns);
  append("markers", Persistence ? Persistence->GetMarkerHistoryWindow() : ColumnHistoryWindow{},
         queues.marker_columns);
  return out.str();
}

void UWorld::ResetColumnHistoryWindows()
{
  ColumnRecords.ResetHistoryWindow();
  PendingLightHistoryWindow.Reset(PendingLightBeforeMesh.size());
  if (Persistence)
    Persistence->ResetTerrainHistoryWindows();
}

int UWorld::EnterLitGateLitRadiusChunks() const
{
  return EnterVisualWarmupRadiusChunks();
}

bool UWorld::ColumnFullyDarkSolidDrawable(glm::ivec2 col_chunk_xz) const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(col_chunk_xz.x, cy, col_chunk_xz.y);
    const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    if (!chunk || !MeshService->HasDrawableGreedyMesh(coord))
    {
      continue;
    }
    const bool any_solid = !chunk->IsAirOnly();
    if (!any_solid)
    {
      continue;
    }
    // Unlit-only: FullyDark verts and no lit drawable face.
    if (MeshService->GetCache().ChunkHasFullyDarkFace(coord) &&
        !MeshService->ChunkHasLitDrawableFace(coord))
    {
      return true;
    }
  }
  return false;
}

bool UWorld::ColumnHasLitDrawableFace(glm::ivec2 col_chunk_xz) const
{
  if (!MeshService)
  {
    return false;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(col_chunk_xz.x, cy, col_chunk_xz.y);
    if (MeshService->HasDrawableGreedyMesh(coord) &&
        MeshService->ChunkHasLitDrawableFace(coord))
    {
      return true;
    }
  }
  return false;
}

bool UWorld::IsEnterLitSnapshotColumnResolved(glm::ivec2 col_chunk_xz) const
{
  // Worklist Done is enter SoT — do not keep snapshot debt after Remaining=0.
  if (EnterLitSnapshotResolvedByWorklistDone(
          EnterVisualGateCtrl.IsCaptured(),
          EnterVisualGateCtrl.Contains(col_chunk_xz),
          EnterVisualGateCtrl.GetState(col_chunk_xz) ==
              EnterVisualItemState::Done))
  {
    return true;
  }
  const bool pending = IsPendingLightBeforeMesh(col_chunk_xz);
  const bool lit_ready =
      IsColumnLitReady(glm::ivec3(col_chunk_xz.x, 0, col_chunk_xz.y));
  if (EnterLitSnapshotResolvedByStickyRemesh(
          EnterLitGateActive, StickyRemeshAfterLight.count(col_chunk_xz) > 0,
          pending, lit_ready))
  {
    return true;
  }
  if (pending)
  {
    return false;
  }
  if (!lit_ready)
  {
    return false;
  }
  // Lit drawable faces (even with leftover dark verts) are enter-resolved.
  if (ColumnHasLitDrawableFace(col_chunk_xz))
  {
    return true;
  }
  if (!ColumnFullyDarkSolidDrawable(col_chunk_xz))
  {
    return true;
  }
  const bool stale = ColumnFullyDarkLooksStaleWithLitField(col_chunk_xz);
  const bool open_sky = EnterVisualGateCtrl.WasOpenSkyApplied(col_chunk_xz);
  const ColumnRecord *rec = ColumnRecords.Find(col_chunk_xz);
  const bool legal_settled = rec && rec->legal_dark_settled;
  return EnterFullyDarkColumnSettled(open_sky, pending, lit_ready, stale,
                                     /*has_lit_drawable=*/false, legal_settled);
}

int UWorld::CountEnterLitSnapshotDebt() const
{
  int debt = 0;
  for (const glm::ivec2 &col : EnterLitDebtSnapshot)
  {
    if (!IsEnterLitSnapshotColumnResolved(col))
    {
      ++debt;
    }
  }
  return debt;
}

void UWorld::CaptureEnterLitDebtSnapshot()
{
  EnterLitDebtSnapshot.clear();
  if (!MeshService || !BlockRegistry)
  {
    return;
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int lit_r = EnterLitGateLitRadiusChunks();
  for (int dx = -lit_r; dx <= lit_r; ++dx)
  {
    for (int dz = -lit_r; dz <= lit_r; ++dz)
    {
      const glm::ivec2 col(center.x + dx, center.z + dz);
      if (IsPendingLightBeforeMesh(col) || ColumnFullyDarkSolidDrawable(col))
      {
        EnterLitDebtSnapshot.insert(col);
      }
    }
  }
  EnterLitSnapshotCaptured = true;
}

void UWorld::EnqueueEnterLitSnapshotRelight()
{
  if (!Persistence || !EnterLitSnapshotCaptured)
  {
    return;
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int fov_r = EnterVisualWarmupRadiusChunks();
  const int max_y = ProceduralTemplate.MaxHeight;
  const int band_min = ProceduralTemplate.MinHeight;
  const int band_max = max_y;
  const glm::ivec3 focus_ground(center.x, 0, center.z);
  std::vector<glm::ivec2> protected_visible_columns;
  protected_visible_columns.reserve(EnterLitDebtSnapshot.size());
  for (const glm::ivec2 &col : EnterLitDebtSnapshot)
  {
    const int horiz =
        std::max(std::abs(col.x - center.x), std::abs(col.y - center.z));
    if (horiz <= fov_r)
    {
      protected_visible_columns.push_back(col);
    }
  }

  auto try_enqueue = [&](glm::ivec2 col, bool priority)
  {
    if (!EnterLitDebtSnapshot.count(col))
    {
      return;
    }
    const glm::ivec2 world_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
    if (IsAsyncRelightColumnInFlight(col))
    {
      return;
    }
    const bool already_queued =
        Persistence->IsTerrainColumnRelightQueued(world_key);
    if (priority)
    {
      // Entry FOV light debt is exact visible work. Use bounded visible
      // admission so FIFO backpressure does not demote it to deferred-far
      // storage, and so an existing far-FIFO ticket is promoted in place.
      if (Persistence->EnqueueVisibleRelight(
              world_key.x, world_key.y, band_min, band_max, focus_ground, fov_r,
              protected_visible_columns, nullptr, nullptr, __FUNCTION__))
      {
        return;
      }
      if (already_queued)
      {
        return;
      }
    }
    else if (already_queued)
    {
      return;
    }
    Persistence->EnqueueTerrainColumnRelight(world_key.x, world_key.y, priority,
                                             band_min, band_max, __FUNCTION__,
                                             this);
  };

  for (int dx = -fov_r; dx <= fov_r; ++dx)
  {
    for (int dz = -fov_r; dz <= fov_r; ++dz)
    {
      try_enqueue(glm::ivec2(center.x + dx, center.z + dz), /*priority=*/true);
    }
  }
  for (const glm::ivec2 &col : EnterLitDebtSnapshot)
  {
    const int horiz =
        std::max(std::abs(col.x - center.x), std::abs(col.y - center.z));
    if (horiz <= fov_r)
    {
      continue;
    }
    try_enqueue(col, /*priority=*/false);
  }
}

void UWorld::RepairEnterLitSnapshotFifoGhosts()
{
  if (!Persistence || !EnterLitSnapshotCaptured)
  {
    return;
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  const int band_min = ProceduralTemplate.MinHeight;
  const int band_max = max_y;
  for (const glm::ivec2 &col : EnterLitDebtSnapshot)
  {
    if (IsEnterLitSnapshotColumnResolved(col))
    {
      continue;
    }
    // Era48: void-edge FullyDark (LitReady, zero field) is not a fifo-ghost —
    // remesh cannot invent light; snapshot treats it resolved. Only pending /
    // !LitReady columns need another terrain relight enqueue here.
    if (!IsPendingLightBeforeMesh(col) &&
        IsColumnLitReady(glm::ivec3(col.x, 0, col.y)))
    {
      continue;
    }
    const glm::ivec2 world_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
    if (Persistence->IsTerrainColumnRelightQueued(world_key) ||
        IsAsyncRelightColumnInFlight(col))
    {
      continue;
    }
    const int horiz = std::max(
        std::abs(col.x -
                 UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock()).x),
        std::abs(col.y -
                 UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock()).z));
    const bool priority = horiz <= EnterVisualWarmupRadiusChunks();
    Persistence->EnqueueTerrainColumnRelight(world_key.x, world_key.y, priority,
                                             band_min, band_max, __FUNCTION__,
                                             this);
  }
}

bool UWorld::ColumnFullyDarkLooksStaleWithLitField(
    glm::ivec2 col_chunk_xz) const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  if (!ColumnFullyDarkSolidDrawable(col_chunk_xz))
  {
    return false;
  }
  // Sticky owns the one OpenSky→bake remesh for enter. Residual FullyDark after
  // that attempt is true-dark / cave — not unfinished bake debt.
  // P5 out-of-scope: mixed GPU chunks can keep GpuHasDarkFace after one remesh
  // (no separate GpuHasLitFace); full dark-free first paint needs that bit.
  if (StickyRemeshAfterLight.count(col_chunk_xz) > 0)
  {
    return false;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(col_chunk_xz.x, cy, col_chunk_xz.y);
    if (!MeshService->HasDrawableGreedyMesh(coord) ||
        !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
    {
      continue;
    }
    // Match ChunkMeshCache stale vs void-edge split (face air/solid sample).
    if (MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld))
    {
      return true;
    }
  }
  return false;
}

int UWorld::RepairEnterLitSnapshotFullyDarkRemesh()
{
  if (!MeshService || !EnterLitGateActive)
  {
    return 0;
  }
  if (!EnterVisualGateCtrl.IsCaptured() && !EnterLitSnapshotCaptured)
  {
    return 0;
  }
  int scheduled = 0;
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int vis_r = EnterVisualWorkRadiusChunks();

  if (auto *watch = ColumnWorldPass::observer)
    watch->repair = ColumnWorldPass::Direct(ColumnRecords, ColumnWorldPass::Source::Repair,
        EnterVisualGateCtrl.IsCaptured() ? EnterVisualGateCtrl.Items().size() : 0,
        EnterLitDebtSnapshot.size(), vis_r);
  auto schedule_col = [&](glm::ivec2 col)
  {
    const auto origin = RepairChunkBlockOrigin(glm::ivec3(col.x, 0, col.y));
    if (!origin) return;
    const bool fully_dark = ColumnFullyDarkSolidDrawable(col);
    const bool stale = ColumnFullyDarkLooksStaleWithLitField(col);
    // Missing-from-worklist is GetState=Done; those spawn columns still need
    // OpenSky/relight if snapshot debt remains. Skip only worklist-Done that
    // snapshot already treats as resolved.
    if (EnterVisualGateCtrl.Contains(col) &&
        EnterVisualGateCtrl.GetState(col) == EnterVisualItemState::Done &&
        IsEnterLitSnapshotColumnResolved(col))
    {
      return;
    }
    if (MeshService->HasSoftDeferHeldInColumn(col) &&
        !GetColumnFlowExecutor().Scheduler().Contains(
            col, ColumnWorkKind::FirstMesh))
    {
      ColumnWorldPass::Note(ColumnWorldPass::Source::Repair);
      GetColumnFlowExecutor().EnqueueForWorld(*this, col, ColumnWorkKind::FirstMesh,
                                      /*priority=*/100);
    }
    if (IsPendingLightBeforeMesh(col) ||
        !IsColumnLitReady(glm::ivec3(col.x, 0, col.y)))
    {
      return;
    }
    if (!fully_dark)
    {
      return;
    }
    const bool has_fm_ticket = GetColumnFlowExecutor().Scheduler().Contains(
        col, ColumnWorkKind::FirstMesh);
    const bool soft_ticket =
        MeshService->HasSoftDeferHeldInColumn(col) && has_fm_ticket;
    const bool open_sky_done = EnterVisualGateCtrl.WasOpenSkyApplied(col);
    const bool relight_owned = IsPendingLightBeforeMesh(col) ||
                               IsAsyncRelightColumnInFlight(col) ||
                               GetColumnFlowExecutor().Scheduler().Contains(
                                   col, ColumnWorkKind::RelightThenMesh) ||
                               GetColumnFlowExecutor().Scheduler().Contains(
                                   col, ColumnWorkKind::PromoteRelight);
    const EnterVoidEdgeAction action = ClassifyEnterVoidEdgeAction(
        /*fully_dark=*/true, stale, soft_ticket, relight_owned, open_sky_done);

    if (action == EnterVoidEdgeAction::RelightOnce)
    {
      if (!open_sky_done)
      {
        const int sea = ProceduralTemplate.SeaLevel;
        const int max_h = ProceduralTemplate.MaxHeight;
        const int dirty_min =
            RepairBlockBandLower(sea, CHUNK_SIZE, ProceduralTemplate.MinHeight);
        const int dirty_max = RepairBlockBandUpper(sea, CHUNK_SIZE * 2, max_h);
        std::vector<glm::ivec3> changed_light_chunks;
        ApplyEnterOpenSkyBoundary(
            BlockWorld, *BlockRegistry, origin->x, origin->z,
            dirty_min, dirty_max, &changed_light_chunks, "enter_visual_repair");
        if (MeshService && !changed_light_chunks.empty())
        {
          for (const glm::ivec3 changed : changed_light_chunks)
          {
            MeshService->QueueMeshDependencyInvalidation(
                changed, MeshRevisionBumpReason::PriorityLightDependencyRepair);
          }
          MeshService->QueueMeshDependencyInvalidations(
              BlockWorld, changed_light_chunks, "enter_open_sky_boundary");
        }
        const uint64_t open_sky_event =
            EnterVisualGateCtrl.NoteOpenSkyApplied(col);
        NoteOpenSkyRepairTargets(col, dirty_min, dirty_max, open_sky_event);
        StickyRemeshAfterLight.erase(col);
      }
      EnterVisualGateCtrl.NoteVoidRelightProbed(col);
      ColumnWorldPass::Note(ColumnWorldPass::Source::Repair);
      GetColumnFlowExecutor().EnqueueForWorld(*this, col, ColumnWorkKind::RelightThenMesh,
                                      /*priority=*/80);
      EnqueueVoidDarkColumnRelightNote(col);
      if (scheduled < INT_MAX) ++scheduled;
      return;
    }
    if (action != EnterVoidEdgeAction::RemeshStale)
    {
      return;
    }
    // Sticky owns one remesh attempt after OpenSky — do not re-MarkDirty spin.
    if (StickyRemeshAfterLight.count(col) > 0)
    {
      return;
    }
    bool touched = false;
    for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
         cy <= max_cy; ++cy)
    {
      const glm::ivec3 coord(col.x, cy, col.y);
      if (!MeshService->HasDrawableGreedyMesh(coord) ||
          !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
      {
        continue;
      }
      // Already rebuilding — count as the one enter remesh attempt.
      if (MeshService->IsChunkMeshDirty(coord) ||
          MeshService->IsRemeshAfterApplyPending(coord) ||
          MeshService->HasInflightMeshBuild(coord))
      {
        StickyRemeshAfterLight.Insert(col);
        touched = true;
        continue;
      }
      if (MeshService->IsPendingGpuApply(coord))
      {
        MeshService->PreferKickPendingGpuQueued(coord);
        StickyRemeshAfterLight.Insert(col);
        touched = true;
        if (scheduled < INT_MAX) ++scheduled;
        continue;
      }
      // ColPipe P7/P2: one remesh owner — Dirty only (no dual RAA + sticky
      // producer).
      EnsureVisualRepairDirtyPriority(coord);
      touched = true;
      if (scheduled < INT_MAX) ++scheduled;
    }
    (void)touched;
    (void)has_fm_ticket;
  };

  if (EnterVisualGateCtrl.IsCaptured())
  {
    for (const auto &kv : EnterVisualGateCtrl.Items())
    {
      if (kv.second != EnterVisualItemState::Done)
      {
        schedule_col(kv.first);
      }
    }
  }
  for (const glm::ivec2 &col : EnterLitDebtSnapshot)
  {
    schedule_col(col);
  }
  // Convergence: when worklist Remaining==0, do not re-sweep full LitDrawable
  // ring every frame (refeeds Dirty forever; manual 173849 dirty≈50–80).
  if (EnterVisualGateCtrl.IsCaptured() && EnterVisualGateCtrl.Remaining() <= 0)
  {
    return scheduled;
  }
  for (int dx = -vis_r; dx <= vis_r; ++dx)
  {
    for (int dz = -vis_r; dz <= vis_r; ++dz)
    {
      schedule_col(glm::ivec2(center.x + dx, center.z + dz));
    }
  }
  return scheduled;
}

auto UWorld::MakeStoredSyncEnterVisualGateQuiesceFlags0()
{
  return [this](glm::ivec2 col)
        { return IsColumnLitReady(glm::ivec3(col.x, 0, col.y)); };
}

void UWorld::SyncEnterVisualGateQuiesceFlags()
{
  if (!MeshService)
  {
    return;
  }
  const bool gate = EnterLitGateActive;
  if (gate && EnterVisualGateCtrl.IsCaptured())
  {
    std::vector<glm::ivec2> done_cols;
    done_cols.reserve(static_cast<size_t>(EnterVisualGateCtrl.Peak()));
    for (const auto &kv : EnterVisualGateCtrl.Items())
    {
      if (kv.second == EnterVisualItemState::Done)
      {
        done_cols.push_back(kv.first);
      }
    }
    MeshService->SyncEnterGateDoneColumns(done_cols);
  }
  else if (!gate)
  {
    MeshService->SyncEnterGateDoneColumns({});
  }
  if (gate)
  {
    MeshService->SetEnterVoidTelemLitReadyFn(
        MakeStoredSyncEnterVisualGateQuiesceFlags0());
  }
  else
  {
    MeshService->SetEnterVoidTelemLitReadyFn({});
  }
  EnterLitQuiesceLatched = EnterPublicationQuiesceAllowed(
      gate, gate && SampleRequiredPresentationCoverage(
                        RequiredPresentationProbeMode::StopOnDebt)
                        .Ready());
  MeshService->SetEnterGpuQuiesceDrain(EnterGpuQuiesceDrainAllowed(gate));
  // New real section debt reopens consumers even after a light-only worklist
  // previously looked complete. Redundant input-equivalent repair is handled
  // by the publication proof guard, not by suppressing all drawable remeshes.
  MeshService->SetEnterLitQuiesce(EnterLitQuiesceLatched);
}

void UWorld::RefreshEnterVisualWorklistStates()
{
  if (!EnterVisualGateCtrl.IsCaptured() || !MeshService)
  {
    return;
  }
  for (const auto &kv : EnterVisualGateCtrl.Items())
  {
    const glm::ivec2 col = kv.first;
    if (kv.second == EnterVisualItemState::Done)
    {
      continue;
    }
    const bool pending = IsPendingLightBeforeMesh(col);
    const bool lit_ready = IsColumnLitReady(glm::ivec3(col.x, 0, col.y));
    const bool fully_dark = ColumnFullyDarkSolidDrawable(col);
    const bool has_lit = ColumnHasLitDrawableFace(col);
    const bool stale = fully_dark && ColumnFullyDarkLooksStaleWithLitField(col);
    const bool true_dark = fully_dark && !pending && lit_ready &&
                           EnterVisualGateCtrl.WasOpenSkyApplied(col) && !stale;
    // A lit drawable in one vertical slice is not enough to discharge a
    // column-wide pending-light obligation. The worklist is monotonic, so
    // marking Done while pending is true would permanently hide that debt
    // from the entry gate even when another visible slice still uses preview
    // light.
    const bool terminal =
        !pending && (IsColumnVisualReady(col) || has_lit || true_dark);
    bool gpu_busy = false;
    if (!terminal && MeshService)
    {
      const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
      for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
           cy <= max_cy && !gpu_busy; ++cy)
      {
        const glm::ivec3 coord(col.x, cy, col.y);
        if (MeshService->IsPendingGpuApply(coord) ||
            MeshService->HasInflightMeshBuild(coord))
        {
          gpu_busy = true;
        }
      }
    }
    const EnterVisualItemState observed = ClassifyEnterVisualItemState(
        pending || !lit_ready, stale, gpu_busy, terminal);
    EnterVisualGateCtrl.ObserveColumn(col, observed);
  }
  const int rem = EnterVisualGateCtrl.Remaining();
  if (rem <= 0)
  {
    EnterVisualGateCtrl.SetPhase(EnterVisualGatePhase::Verify);
  }
  else if (EnterVisualGateCtrl.Phase() == EnterVisualGatePhase::Capture ||
           EnterVisualGateCtrl.Phase() == EnterVisualGatePhase::Idle)
  {
    EnterVisualGateCtrl.SetPhase(EnterVisualGatePhase::DrainLight);
  }
}

void UWorld::BeginEnterLitGate()
{
  if (EnterLitGateActive)
  {
    return;
  }
  StreamingEnabledBeforeEnterLitGate = IsStreamingEnabled();
  EnterLitGateActive = true;
  EnterLitGateBeginTp = std::chrono::steady_clock::now();
  LastEnterSettleReason.clear();
  LastEnterGateElapsedMs = 0.0;
  EnterLitQuiesceLatched = false;
  CreateSpawnWarmupSettledLatched = false;
  EnterVisualGateCtrl.Reset();
  if (MeshService)
  {
    // Era50: GPU quiesce for whole gate; lit quiesce only after remaining==0.
    MeshService->SetEnterGpuQuiesceDrain(true);
    MeshService->SetEnterLitQuiesce(false);
  }
  if (URuntimeTuning::Get().EnterLitUseSnapshotDebt)
  {
    CaptureEnterLitDebtSnapshot();
  }
  CaptureEnterVisualWorkSnapshot();
  if (EnterLitSnapshotCaptured && BlockRegistry)
  {
    const int sea = ProceduralTemplate.SeaLevel;
    const int max_h = ProceduralTemplate.MaxHeight;
    const int dirty_min =
        RepairBlockBandLower(sea, CHUNK_SIZE, ProceduralTemplate.MinHeight);
    const int dirty_max = RepairBlockBandUpper(sea, CHUNK_SIZE * 2, max_h);
    if (auto *watch = ColumnWorldPass::observer)
      watch->begin = ColumnWorldPass::Direct(ColumnRecords,
          ColumnWorldPass::Source::Begin, 0, EnterLitDebtSnapshot.size());
    for (const glm::ivec2 &col : EnterLitDebtSnapshot)
    {
      const auto origin = RepairChunkBlockOrigin(glm::ivec3(col.x, 0, col.y));
      if (!origin) continue;
      std::vector<glm::ivec3> changed_light_chunks;
      ApplyEnterOpenSkyBoundary(BlockWorld, *BlockRegistry, origin->x,
                                origin->z, dirty_min, dirty_max,
                                &changed_light_chunks, "enter_lit_snapshot");
      if (MeshService && !changed_light_chunks.empty())
      {
        for (const glm::ivec3 changed : changed_light_chunks)
        {
          MeshService->QueueMeshDependencyInvalidation(
              changed, MeshRevisionBumpReason::PriorityLightDependencyRepair);
        }
        MeshService->QueueMeshDependencyInvalidations(
            BlockWorld, changed_light_chunks, "enter_open_sky_boundary");
      }
      const uint64_t open_sky_event =
          EnterVisualGateCtrl.NoteOpenSkyApplied(col);
      NoteOpenSkyRepairTargets(col, dirty_min, dirty_max, open_sky_event);
      ColumnWorldPass::Note(ColumnWorldPass::Source::Begin);
      GetColumnFlowExecutor().EnqueueForWorld(*this, col, ColumnWorkKind::RelightThenMesh,
                                      /*priority=*/80);
      // OpenSky inject is a light delta — remesh via ColumnFlow (not direct
      // MarkDirty).
      if (MeshService && ColumnFullyDarkSolidDrawable(col))
      {
        StickyRemeshAfterLight.erase(col);
        ColumnWorldPass::Note(ColumnWorldPass::Source::Begin);
        GetColumnFlowExecutor().EnqueueForWorld(*this, col, ColumnWorkKind::FirstMesh,
                                        /*priority=*/85);
      }
    }
    EnqueueEnterLitSnapshotRelight();
  }
}

double UWorld::GetEnterLitGateElapsedMs() const
{
  if (!EnterLitGateActive)
  {
    return LastEnterGateElapsedMs;
  }
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - EnterLitGateBeginTp)
      .count();
}

void UWorld::SetLastEnterSettleReason(const char *reason)
{
  LastEnterSettleReason = reason ? reason : "";
}

void UWorld::EndEnterLitGate()
{
  if (!EnterLitGateActive)
  {
    return;
  }
  LastEnterGateElapsedMs = GetEnterLitGateElapsedMs();
  EnterLitGateActive = false;
  EnterLitSnapshotCaptured = false;
  EnterLitQuiesceLatched = false;
  // Phase5.1: latch spawn-warmup settled on gate end — quiesce flag is cleared
  // above and must not reopen O(FOV) IsCreateSpawnWarmupSettled on cruise.
  CreateSpawnWarmupSettledLatched = true;
  EnterLitDebtSnapshot.clear();
  EnterVisualWorkSnapshot.clear();
  EnterVisualWorkSnapshotCaptured = false;
  EnterVisualWorkPeak = 0;
  EnterVisualGateCtrl.Reset();
  if (MeshService)
  {
    MeshService->SetEnterGpuQuiesceDrain(false);
    MeshService->SetEnterLitQuiesce(false);
    MeshService->ClearEnterTerminalHeld();
  }
  SetStreamingEnabled(StreamingEnabledBeforeEnterLitGate);
  EnsurePlayerOnGround();
  PhysicsSuspendFrames = std::max(PhysicsSuspendFrames, 2);
}

int UWorld::CountEnterFovLitDebt() const
{
  if (EnterLitGateActive && EnterLitSnapshotCaptured &&
      URuntimeTuning::Get().EnterLitUseSnapshotDebt)
  {
    return CountEnterLitSnapshotDebt();
  }
  if (!MeshService || !BlockRegistry)
  {
    return 0;
  }
  const UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int lit_r = EnterLitGateLitRadiusChunks();
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);

  int debt = static_cast<int>(PendingLightBeforeMesh.size());

  for (int dx = -lit_r; dx <= lit_r; ++dx)
  {
    for (int dz = -lit_r; dz <= lit_r; ++dz)
    {
      const glm::ivec2 col(center.x + dx, center.z + dz);
      if (IsPendingLightBeforeMesh(col))
      {
        continue;
      }
      // Live FOV debt mirrors snapshot: only stale-dark (remesh-able) counts.
      if (ColumnFullyDarkLooksStaleWithLitField(col))
      {
        ++debt;
      }
    }
  }
  (void)mesh;
  (void)max_cy;
  return debt;
}

int UWorld::CountEnterVisibilityDebt() const
{
  if (!MeshService || !BlockRegistry)
  {
    return 0;
  }
  // Enter worklist Remaining is spawn-ring Presentable (true-dark/lit Done).
  // Live CountUnreadyColumns treats ocean FullyDark as holes and never hits 0.
  if (EnterLitGateActive && EnterVisualGateCtrl.IsCaptured())
  {
    return EnterVisualGateCtrl.Remaining();
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  return CountUnreadyColumns(center, EnterVisualWorkRadiusChunks());
}

bool UWorld::ColumnHasTerrainInEnterVisualBand(glm::ivec2 col_chunk_xz) const
{
  if (!BlockRegistry)
  {
    return false;
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const int focus_cy = FloorDiv(
      std::max(ProceduralTemplate.MinHeight, focus_block.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = std::min(max_cy, std::max(focus_cy + 2, sea_cy + 1));
  if (ProceduralTemplate.FillWater)
  {
    cy0 = std::min(cy0,
                   std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                            sea_cy - 1));
  }
  cy0 =
      std::min(cy0, std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                             focus_cy - 1));
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    if (BlockWorld.GetChunkManager().HasChunk(
            glm::ivec3(col_chunk_xz.x, cy, col_chunk_xz.y)))
    {
      return true;
    }
  }
  return false;
}

void UWorld::CaptureEnterVisualWorkSnapshot()
{
  EnterVisualWorkSnapshot.clear();
  EnterVisualWorkSnapshotCaptured = false;
  EnterVisualWorkPeak = 0;
  EnterVisualGateCtrl.BeginCapture();
  if (!MeshService || !BlockRegistry)
  {
    EnterVisualGateCtrl.EndCapture();
    return;
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int vis_r = EnterVisualWorkRadiusChunks();
  for (int dx = -vis_r; dx <= vis_r; ++dx)
  {
    for (int dz = -vis_r; dz <= vis_r; ++dz)
    {
      const glm::ivec2 col(center.x + dx, center.z + dz);
      const bool pending = IsPendingLightBeforeMesh(col);
      const bool fully_dark = ColumnFullyDarkSolidDrawable(col);
      // Terrain-band N/A excluded, but full-column FullyDark is snapshot debt
      // even when the enter visual band looks ready.
      if (!ColumnHasTerrainInEnterVisualBand(col) && !pending && !fully_dark)
      {
        continue;
      }
      if (IsColumnVisualReady(col) && !fully_dark && !pending)
      {
        continue;
      }
      EnterVisualWorkSnapshot.insert(col);
      const bool lit_ready = IsColumnLitReady(glm::ivec3(col.x, 0, col.y));
      const bool stale =
          fully_dark && ColumnFullyDarkLooksStaleWithLitField(col);
      const EnterVisualItemState initial =
          ClassifyEnterVisualItemState(pending || !lit_ready, stale,
                                       /*gpu*/ false, /*terminal*/ false);
      EnterVisualGateCtrl.AddCapturedColumn(col, initial);
    }
  }
  EnterVisualGateCtrl.EndCapture();
  EnterVisualWorkPeak = EnterVisualGateCtrl.Peak();
  EnterVisualWorkSnapshotCaptured = EnterVisualGateCtrl.IsCaptured();
}

bool UWorld::IsColumnVisualReady(glm::ivec2 col_chunk_xz) const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  const bool pending = IsPendingLightBeforeMesh(col_chunk_xz);
  if (pending)
  {
    return false;
  }
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const int focus_cy = FloorDiv(
      std::max(ProceduralTemplate.MinHeight, focus_block.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = std::min(max_cy, std::max(focus_cy + 2, sea_cy + 1));
  if (ProceduralTemplate.FillWater)
  {
    cy0 = std::min(cy0,
                   std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                            sea_cy - 1));
  }
  cy0 =
      std::min(cy0, std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                             focus_cy - 1));

  bool any_chunk = false;
  bool fully_dark_solid = false;
  bool missing_greedy = false;
  bool soft_defer_empty = false;

  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(col_chunk_xz.x, cy, col_chunk_xz.y);
    if (!BlockWorld.GetChunkManager().HasChunk(coord))
    {
      continue;
    }
    any_chunk = true;
    const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    bool any_solid = false;
    if (chunk)
    {
      any_solid = any_solid || !chunk->IsAirOnly();
    }
    if (!any_solid)
    {
      continue;
    }
    if (MeshService->HasDrawableGreedyMesh(coord) &&
        MeshService->GetCache().ChunkHasFullyDarkFace(coord) &&
        !MeshService->ChunkHasLitDrawableFace(coord))
    {
      // Stale FullyDark (or sticky remesh) is not Presentable. True-dark
      // ocean/cave (field 0, bake done) is Presentable — not a hole.
      const bool stale = ColumnFullyDarkLooksStaleWithLitField(col_chunk_xz);
      const bool sticky = StickyRemeshAfterLight.count(col_chunk_xz) > 0;
      if (stale || sticky)
      {
        fully_dark_solid = true;
        break;
      }
      continue;
    }
    if (!MeshService->HasGreedyMesh(coord))
    {
      // Phase 5.7.3: intentional 0-quad / satisfying empty is not missing debt.
      if (MeshService->HasMeshSatisfyingColumnReady(coord))
      {
        continue;
      }
      missing_greedy = true;
      break;
    }
    // SoftDefer empty is a hole — not VisualReady (ticket alone ≠ present).
    if (MeshService->IsSoftDeferHeld(coord) &&
        !MeshService->HasDrawableGreedyMesh(coord))
    {
      if (MeshService->HasMeshSatisfyingColumnReady(coord))
      {
        continue;
      }
      soft_defer_empty = true;
      break;
    }
  }

  // Era49b: no terrain in band under frozen enter streaming = N/A (not debt).
  if (!any_chunk)
  {
    return true;
  }

  // Presentable mesh (lit or true-dark) is VisualReady even if FSM is still
  // Lighting — exclusive bump must not hold the enter bar on stale stage.
  // Each mesh failure above independently vetoes presentation. Otherwise
  // the mesh itself satisfies the enter gate, so querying the full column
  // light certificate here cannot change the result.
  return !fully_dark_solid && !missing_greedy && !soft_defer_empty;
}

int UWorld::CountUnreadyColumns(glm::ivec3 center_chunk,
                                int radius_chunks) const
{
  if (!MeshService || !BlockRegistry || radius_chunks < 0)
  {
    return 0;
  }
  int debt = 0;
  for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
  {
    for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
    {
      const glm::ivec2 col(center_chunk.x + dx, center_chunk.z + dz);
      if (!IsColumnVisualReady(col))
      {
        ++debt;
      }
    }
  }
  return debt;
}

bool UWorld::IsEnterVisibilityReady() const
{
  if (CountEnterVisibilityDebt() > 0)
  {
    return false;
  }
  // Presentable remaining is the enter vis SoT. Stale FullyDark is cruise
  // ColumnFlow heal, not a second InGame gate.
  return IsEnterUnderfeetPresentReady();
}

bool UWorld::IsEnterFocusTerrainReady() const
{
  if (!IsStreamingEnabled() || !Streaming || !Streaming->HasStreamer())
  {
    return true;
  }
  const glm::ivec3 center =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  return IsTerrainColumnCompleteFast(glm::ivec3(center.x, 0, center.z));
}

bool UWorld::IsEnterUnderfeetPresentReady() const
{
  if (!MeshService || !BlockRegistry)
  {
    return false;
  }
  if (!IsEnterFocusTerrainReady())
  {
    return false;
  }
  // Presentation is a publication/input proof, not a lit-face/dark-face
  // census. A bottom-only opaque section has neither observational label,
  // yet its calculated zero-light publication is fully valid.
  const UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const int focus_cy = FloorDiv(
      std::max(ProceduralTemplate.MinHeight, focus_block.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = std::min(max_cy, std::max(focus_cy + 2, sea_cy + 1));
  if (ProceduralTemplate.FillWater)
  {
    cy0 = std::min(cy0,
                   std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                            sea_cy - 1));
  }
  cy0 =
      std::min(cy0, std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                             focus_cy - 1));
  bool saw_solid_focus = false;
  bool opaque_present = false;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(center.x, cy, center.z);
    const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    if (!chunk)
    {
      continue;
    }
    if (chunk->IsAirOnly())
      continue;
    saw_solid_focus = true;
    if (!CurrentSlicePublicationReadyForWarmup(*this, coord))
      return false;
    if (!mesh.HasDrawableGreedyMesh(coord))
      continue;
    opaque_present = true;
  }
  if (!saw_solid_focus)
  {
    return true;
  }
  return EnterUnderfeetPresentReady(/*slice_ready=*/true, opaque_present);
}

int UWorld::TickEnterFovLitPass(int capture_budget)
{
  if (!Persistence || !MeshService || !BlockRegistry)
  {
    return 0;
  }
  struct EnterFovLitPassScope
  {
    UWorld &w;
    explicit EnterFovLitPassScope(UWorld &world) : w(world)
    {
      w.EnterFovLitPassActive = true;
    }
    ~EnterFovLitPassScope() { w.EnterFovLitPassActive = false; }
  } scope(*this);

  const int cap_budget =
      capture_budget > 0
          ? capture_budget
          : std::max(1, URuntimeTuning::Get().EnterFovLitCaptureBudget);
  const int apply_budget =
      std::max(1, URuntimeTuning::Get().EnterFovLitApplyBudget);

  if (EnterLitGateActive && EnterLitSnapshotCaptured)
  {
    RepairEnterLitSnapshotFifoGhosts();
    RepairEnterLitSnapshotFullyDarkRemesh();
    DrainTerrainRelightQueueBudget(cap_budget);
    ColumnRelightInstallDomain::ForEntry([&] {
      DrainAsyncRelightResults(apply_budget, /*priority_mesh=*/true,
                               /*enqueue_background_frontier=*/false);
    });
    return static_cast<int>(EnterLitDebtSnapshot.size());
  }

  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const int fov_r = EnterVisualWarmupRadiusChunks();
  const int lit_r = std::max(fov_r, GetRenderDistanceChunks() + 1);
  const int max_y = ProceduralTemplate.MaxHeight;
  const int max_cy = FloorDiv(max_y, CHUNK_SIZE);
  const int band_min = ProceduralTemplate.MinHeight;
  const int band_max = max_y;

  auto column_needs_light = [&](glm::ivec2 col) -> bool
  {
    if (IsPendingLightBeforeMesh(col))
    {
      return true;
    }
    return ColumnFullyDarkSolidDrawable(col);
  };

  std::vector<glm::ivec2> protected_visible_columns;
  protected_visible_columns.reserve(
      static_cast<size_t>((fov_r * 2 + 1) * (fov_r * 2 + 1)));
  for (int dx = -fov_r; dx <= fov_r; ++dx)
  {
    for (int dz = -fov_r; dz <= fov_r; ++dz)
    {
      const glm::ivec2 col(center.x + dx, center.z + dz);
      if (column_needs_light(col))
      {
        protected_visible_columns.push_back(col);
      }
    }
  }

  auto enqueue_col = [&](glm::ivec2 col, bool priority)
  {
    const glm::ivec2 world_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
    if (IsAsyncRelightColumnInFlight(col))
    {
      return;
    }
    const bool already_queued =
        Persistence->IsTerrainColumnRelightQueued(world_key);
    if (priority)
    {
      if (Persistence->EnqueueVisibleRelight(
              world_key.x, world_key.y, band_min, band_max,
              glm::ivec3(center.x, 0, center.z), fov_r,
              protected_visible_columns, nullptr, nullptr, __FUNCTION__))
      {
        return;
      }
      if (already_queued)
      {
        return;
      }
    }
    else if (already_queued)
    {
      return;
    }
    Persistence->EnqueueTerrainColumnRelight(world_key.x, world_key.y, priority,
                                             band_min, band_max, __FUNCTION__,
                                             this);
    // FZ2.1-B1c: skip follow-up if Enqueue put column in flight this frame.
    if (IsAsyncRelightColumnInFlight(col))
    {
      return;
    }
    // FZ2.1-B1b: no NotePendingLight here — ColumnFlow + terrain commit own PL.
  };

  int enqueued = 0;
  for (int dx = -fov_r; dx <= fov_r; ++dx)
  {
    for (int dz = -fov_r; dz <= fov_r; ++dz)
    {
      const glm::ivec2 col(center.x + dx, center.z + dz);
      if (!column_needs_light(col))
      {
        continue;
      }
      enqueue_col(col, /*priority=*/true);
      ++enqueued;
    }
  }
  for (int dx = -lit_r; dx <= lit_r; ++dx)
  {
    for (int dz = -lit_r; dz <= lit_r; ++dz)
    {
      if (std::max(std::abs(dx), std::abs(dz)) <= fov_r)
      {
        continue;
      }
      const glm::ivec2 col(center.x + dx, center.z + dz);
      if (!column_needs_light(col))
      {
        continue;
      }
      enqueue_col(col, /*priority=*/false);
      ++enqueued;
    }
  }
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const glm::ivec2 &col = entry.first;
    const int horiz =
        std::max(std::abs(col.x - center.x), std::abs(col.y - center.z));
    if (horiz <= lit_r)
    {
      continue;
    }
    if (!column_needs_light(col))
    {
      continue;
    }
    enqueue_col(col, /*priority=*/false);
    ++enqueued;
  }

  DrainTerrainRelightQueueBudget(cap_budget);
  ColumnRelightInstallDomain::ForEntry([&] {
    DrainAsyncRelightResults(apply_budget, /*priority_mesh=*/true,
                             /*enqueue_background_frontier=*/false);
  });
  return enqueued;
}

bool UWorld::IsCreateSpawnWarmupSettled() const
{
  if (CreateSpawnWarmupSettledLatched)
  {
    return true;
  }
  if (GetBlockWorld().CountNonAir() == 0)
  {
    CreateSpawnWarmupSettledLatched = true;
    return true;
  }
  // Phase5.1: EndEnterLitGate clears EnterLitQuiesceLatched — without this,
  // cruise pays CountCreateNearFovWarmupDebt every frame (~45ms prep_warmup).
  if (!EnterLitGateActive && !IsEnterSessionActive())
  {
    CreateSpawnWarmupSettledLatched = true;
    return true;
  }
  // Cruise: after enter gate quiesced, spawn-warmup debt recount is redundant.
  if (!EnterLitGateActive && EnterLitQuiesceLatched)
  {
    CreateSpawnWarmupSettledLatched = true;
    return true;
  }
  // Era34 P0: near-FOV settle; Era41: also LitDrawable FOV lit debt ring=4.
  bool underfeet_lit = false;
  const bool settled = CountCreateNearFovWarmupDebt(&underfeet_lit) == 0 &&
                       CountEnterFovLitDebt() == 0;
  if (settled)
  {
    CreateSpawnWarmupSettledLatched = true;
  }
  return settled;
}

int UWorld::CountCreateNearFovWarmupDebt(bool *out_underfeet_lit_ready) const
{
  bool underfeet_lit_ready = true;
  if (out_underfeet_lit_ready)
  {
    *out_underfeet_lit_ready = true;
  }
  if (!MeshService || !BlockRegistry)
  {
    return 0;
  }
  const UWorldMeshService &mesh = *MeshService;
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 center = UChunkManager::WorldToChunk(focus_block);
  const glm::ivec3 focus_ground(center.x, 0, center.z);
  const int near_r = CreateNearFovSoftDeferRadiusChunks();
  int debt = 0;
  const int vis_debt = CountEnterVisibilityDebt();
  const bool gate_visual_done = EnterVisualWarmupYieldsToGateRemaining(
      EnterLitGateActive || IsEnterSessionActive(), vis_debt,
      IsEnterUnderfeetPresentReady(),
      mesh.CountPendingGpuAppliesInHorizontalRadius(center, 1));
  if (HasPendingLightBeforeMeshNear(focus_ground, near_r))
  {
    ++debt;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const int focus_cy = FloorDiv(
      std::max(ProceduralTemplate.MinHeight, focus_block.y), CHUNK_SIZE);
  const int sea_cy = FloorDiv(ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  int cy1 = std::min(max_cy, std::max(focus_cy + 2, sea_cy + 1));
  if (ProceduralTemplate.FillWater)
  {
    cy0 = std::min(cy0,
                   std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                            sea_cy - 1));
  }
  cy0 =
      std::min(cy0, std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                             focus_cy - 1));
  for (int dx = -near_r; dx <= near_r; ++dx)
  {
    for (int dz = -near_r; dz <= near_r; ++dz)
    {
      const int horiz = std::max(std::abs(dx), std::abs(dz));
      const bool underfeet = horiz <= 1;
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(center.x + dx, cy, center.z + dz);
        const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
        if (!chunk)
        {
          continue;
        }
        if (CurrentOccludedSliceReadyForWarmup(*this, coord))
          continue;
        const bool has_drawable = mesh.HasDrawableGreedyMesh(coord);
        const bool has_greedy = mesh.HasGreedyMesh(coord);
        const bool soft_held = mesh.IsSoftDeferHeld(coord);
        const bool empty_or_held = (!has_drawable && has_greedy) || soft_held;
        if (empty_or_held && !gate_visual_done &&
            EnterSoftDeferEmptyNeedsFirstMesh(empty_or_held, underfeet))
        {
          ++debt;
          if (underfeet)
          {
            underfeet_lit_ready = false;
          }
          continue;
        }
        bool any_solid = false;
        // Era35 P5: stride-2 for near-FOV debt count (matches emerge scan).
        const int probe_stride = underfeet ? 2 : 4;
        for (int z = 0; z < CHUNK_SIZE && !any_solid; z += probe_stride)
        {
          for (int x = 0; x < CHUNK_SIZE && !any_solid; x += probe_stride)
          {
            for (int y = 0; y < CHUNK_SIZE && !any_solid; y += probe_stride)
            {
              if (chunk->GetBlockLocal(glm::ivec3(x, y, z)) != BLOCK_AIR)
              {
                any_solid = true;
              }
            }
          }
        }
        if (!any_solid)
        {
          continue;
        }
        if (!has_greedy && !has_drawable)
        {
          ++debt;
          if (underfeet)
          {
            underfeet_lit_ready = false;
          }
          continue;
        }
        if (mesh.IsPendingGpuApply(coord) || mesh.IsGpuExtractInFlight(coord))
        {
          ++debt;
          continue;
        }
        if (underfeet)
        {
          const bool fully_dark =
              has_drawable && mesh.GetCache().ChunkHasFullyDarkFace(coord) &&
              !mesh.ChunkHasLitDrawableFace(coord);
          const bool lit_drawable =
              has_drawable && mesh.ChunkHasLitDrawableFace(coord);
          const bool pending_col = IsPendingLightBeforeMeshSlice(coord);
          const bool stale = fully_dark && MeshService->ChunkHasStaleDarkFaces(
                                               coord, BlockWorld);
          const bool true_dark = fully_dark && !pending_col && !stale &&
                                 HasCurrentChunkSliceLightSettlement(coord) &&
                                 IsChunkSliceRenderReady(coord);
          if (!EnterUnderfeetSliceReady(lit_drawable, pending_col, true_dark))
          {
            ++debt;
            underfeet_lit_ready = false;
          }
        }
      }
    }
  }
  if (out_underfeet_lit_ready)
  {
    *out_underfeet_lit_ready = underfeet_lit_ready;
  }
  return debt;
}

void UWorld::DrainSpawnRadiusMeshWarmup(int budget)
{
  if (GetBlockWorld().CountNonAir() == 0 || !BlockRegistry)
  {
    return;
  }
  UWorldMeshService &mesh = *MeshService;
  const UChunkEmergeCoordinator::FrameBudget mesh_budget =
      UChunkEmergeCoordinator::CooperativeWarmupBudget(std::max(budget, 16));
  mesh.RebuildDirtyChunks(BlockWorld, *BlockRegistry, mesh_budget.MaxMeshDrain,
                          mesh_budget.MaxMeshSchedule);
  mesh.DrainAsyncMeshResults(BlockWorld, *BlockRegistry,
                             mesh_budget.MaxMeshDrain);
}

void UWorld::RefreshPersistedTerrainAfterSave()
{
  HasPersistedSave = true;
  LoadedFromChunkSave = true;
  EnsureStreamingActiveAfterBackgroundQuiesce();
  if (Streaming && Streaming->HasStreamer())
  {
    Streaming->MarkPersistedColumnsFromWorld();
  }
}

void UWorld::EnsureStreamingActiveAfterBackgroundQuiesce()
{
  DeferredRelightRetries.Resume();
  AllowProceduralFill = IsStreamingEnabled();
  if (Streaming)
  {
    Streaming->ResumeStreamerAfterQuiesce();
    InitStreamerCallbacks();
  }
}

void UWorld::ResumeAfterSessionSave()
{
  BackgroundQuiesceFinished = false;
  EnsureStreamingActiveAfterBackgroundQuiesce();
}

bool UWorld::IsEnterStreamingWarmupSettled() const
{
  if (!IsStreamingEnabled() || !Streaming || !Streaming->HasStreamer())
  {
    return true;
  }
  // Cooperative load already filled the spawn patch; waiting for the live
  // streamer to finish an expanding focus ring stalls EnterGame (and used to
  // remesh the whole world each frame).
  if (SpawnAreaPreparedByCooperativeLoad)
  {
    return true;
  }
  const glm::ivec3 feet = GetPreferredLoadFocusBlock();
  if (!IsCollisionReadyAtFeet(feet))
  {
    return false;
  }
  if (MeshService->HasPendingAsyncMeshWork())
  {
    return false;
  }
  const glm::ivec3 center = UChunkManager::WorldToChunk(feet);
  const int radius = EnterGameMeshRadiusChunks(*this);
  if (MeshService->HasDirtyWithinHorizontalRadius(center, radius))
  {
    return false;
  }
  if (Persistence && Persistence->GetPendingTerrainColumnRelightCount() > 0)
  {
    return false;
  }
  const int max_y = GetProceduralSettings().MaxHeight;
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      const glm::ivec3 coord(center.x + dx, 0, center.z + dz);
      if (!IsTerrainChunkComplete(BlockWorld, coord, max_y,
                                  kNoTerrainChunkSlice,
                                  GetProceduralSettings().MinHeight))
      {
        return false;
      }
    }
  }
  return true;
}

void UWorld::TickEnterGateMeshDrain(int iteration_budget, double max_wall_ms)
{
  const auto t0 = std::chrono::steady_clock::now();
  ColumnStreamingDriver::Run(iteration_budget, [&] {
    if (!(max_wall_ms > 0.0)) return false;
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count() >= max_wall_ms;
  }, [&] {
    if (MeshService && IsEnterLitGateActive()) SyncEnterVisualGateQuiesceFlags();
  }, [&] { TickAsyncChunkSystems(); }, [&] { TickMeshEmerge(); });
}

void UWorld::TickEnterWarmupDrainFrame(int mesh_budget, int gate_iterations,
                                       double max_gate_wall_ms)
{
  // Era50: EnterVisualGate owns enter drain — quiesce split + worklist FSM.
  // DrainEnterGameMeshWarmup owns explicit DrainPendingGpuMeshes; gate drain
  // runs TickMeshEmerge (ConsumeGpuApplyBacklog) for iterations.
  if (IsEnterLitGateActive())
    MaintainRequiredWorldInputs(4, 32);
  SyncEnterVisualGateQuiesceFlags();
  if (IsEnterLitGateActive())
  {
    RefreshEnterVisualWorklistStates();
  }
  const int gpu_finish_before = PhysicsTelemetryData.GpuFinishN;
  // Gate-active: TickEnterGateMeshDrain / TickMeshEmerge is the single GPU
  // consume. DrainEnterGameMeshWarmup is the no-gate mesh+GPU path only.
  if (NeedsEnterGameMeshWarmup() && !IsEnterLitGateActive())
  {
    DrainEnterGameMeshWarmup(std::max(1, mesh_budget));
  }
  if (IsEnterLitGateActive())
  {
    MeshService->PruneEnterPhantomDirty(BlockWorld);
    // Gate never runs DrainEnterGameMeshWarmup — transfer SoftDefer-empty /
    // !ready to one Dirty (SRBR-P0.2 single owner).
    MarkEnterMissingMeshesDirty();
    // Gate Tick: Repair is drain helper, not SoT — worklist Done is SoT.
    RepairEnterLitSnapshotFullyDarkRemesh();
    TickEnterGateMeshDrain(std::max(1, gate_iterations), max_gate_wall_ms);
    if (MeshService && BlockRegistry)
    {
      if (ColumnStreamingDriver::HasGpuWork(MeshService->GetPendingGpuAppliesCount(),
                                            MeshService->GetPendingGpuQueuedCount()))
      {
        MeshService->DrainPendingGpuMeshes(BlockWorld, *BlockRegistry,
                                           std::max(8, mesh_budget), 8.0);
      }
    }
    RefreshEnterVisualWorklistStates();
    SyncEnterVisualGateQuiesceFlags();
    const bool any_finish = PhysicsTelemetryData.GpuFinishN > gpu_finish_before;
    EnterVisualGateCtrl.NoteGpuFinishProgress(any_finish);
    if (EnterVisualGateCtrl.Remaining() <= 0)
    {
      EnterVisualGateCtrl.SetPhase(EnterVisualGatePhase::Verify);
    }
  }
}

void UWorld::TickEnterStreamingWarmup(int iteration_budget)
{
  if (!IsStreamingEnabled() || !Streaming->HasStreamer())
  {
    return;
  }
  if (EnterLitGateActive)
  {
    TickEnterGateMeshDrain(std::max(1, iteration_budget));
    return;
  }
  ColumnStreamingDriver::Run(iteration_budget, [] { return false; },
      [&] { UpdateStreaming(); }, [&] { TickAsyncChunkSystems(); },
      [&] { TickMeshEmerge(); });
}

MemberCallbackStorageSnapshot UWorld::InspectStoredEnterCallback(bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorld*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::EnterTelemetry,MeshService?&MeshService->GetCache().EnterVoidTelemLitReadyFn:nullptr,self.MakeStoredSyncEnterVisualGateQuiesceFlags0(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
