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

#include "World/Core/WorldDiagnosticState.h"
#include "World/Core/WorldReadinessHelpers.h"
#include "World/Core/WorldVisualReadinessService.h"

namespace cutum
{

static void ResetFocusDataMeshCounts(FocusRingVisualCensus &census)
{

  census.resident_solid_slice_n = 0;
  census.resident_air_slice_n = 0;
  census.absent_slice_n = 0;
  census.non_air_voxel_n = 0;
  census.band_solid_slice_n = 0;
  census.band_solid_mesh_n = 0;
  census.band_solid_no_drawable_n = 0;
  census.band_solid_satisfying_n = 0;
  census.band_solid_accepted_empty_n = 0;
  census.band_solid_pending_mesh_n = 0;
  census.band_solid_pending_work_n = 0;
  census.band_solid_dirty_n = 0;
  census.band_solid_unowned_n = 0;
  census.camera_band_solid_slice_n = 0;
  census.camera_band_solid_no_drawable_n = 0;
  census.camera_band_solid_satisfying_n = 0;
  census.camera_band_solid_pending_work_n = 0;
  census.camera_band_solid_dirty_n = 0;
  census.camera_band_solid_oldest_dirty_age_frames = 0;
  census.camera_band_oldest_dirty_cx = 0;
  census.camera_band_oldest_dirty_cy = 0;
  census.camera_band_oldest_dirty_cz = 0;
  census.camera_band_solid_unowned_n = 0;
  census.band_solid_unresolved_no_work_n = 0;
  census.band_solid_draw_gate_closed_n = 0;
  census.band_solid_draw_ready_n = 0;
  census.band_solid_gpu_live_n = 0;
}

static uint16_t CountBoundaryNonAir(const UChunk &boundary_chunk, int face,
                                    bool peer_side)
{

  uint16_t count = 0;
  for (int a = 0; a < CHUNK_SIZE; ++a)
  {
    for (int b = 0; b < CHUNK_SIZE; ++b)
    {
      glm::ivec3 local{};
      switch (face)
      {
      case 0:
        local = {peer_side ? CHUNK_SIZE - 1 : 0, a, b};
        break;
      case 1:
        local = {peer_side ? 0 : CHUNK_SIZE - 1, a, b};
        break;
      case 2:
        local = {a, peer_side ? CHUNK_SIZE - 1 : 0, b};
        break;
      case 3:
        local = {a, peer_side ? 0 : CHUNK_SIZE - 1, b};
        break;
      case 4:
        local = {a, b, peer_side ? CHUNK_SIZE - 1 : 0};
        break;
      default:
        local = {a, b, peer_side ? 0 : CHUNK_SIZE - 1};
        break;
      }
      if (boundary_chunk.GetBlockLocal(local) != BLOCK_AIR)
      {
        ++count;
      }
    }
  }
  return count;
}


bool UWorldVisualReadinessService::CanRecoverUnlitFocusMeshes(
    const UWorld &world, int max_columns)
{
  return world.CanRecoverUnlitFocusMeshes(max_columns);
}

int UWorldVisualReadinessService::RecoverUnlitFocusMeshes(
    UWorld &world, int max_columns, const glm::ivec2 *only_column)
{
  return world.RecoverUnlitFocusMeshes(max_columns, only_column);
}

int UWorldVisualReadinessService::AdmitFocusMeshIngress(
    UWorld &world, int max_columns)
{
  return world.AdmitFocusMeshIngress(max_columns);
}

int UWorldVisualReadinessService::CountUnfinishedVisualNear(
    const UWorld &world, glm::ivec3 focus_ground_chunk, int radius_chunks)
{
  return world.CountUnfinishedVisualNear(focus_ground_chunk, radius_chunks);
}

int UWorldVisualReadinessService::AdmitUnfinishedVisualDemand(
    UWorld &world, int max_n)
{
  return world.AdmitUnfinishedVisualDemand(max_n);
}

VisibleBlackFocusCounts
UWorldVisualReadinessService::CountVisibleBlackFocusMeshes(
    const UWorld &world, glm::ivec3 focus_ground_chunk, int radius_chunks)
{
  return world.CountVisibleBlackFocusMeshes(focus_ground_chunk, radius_chunks);
}

bool UWorldVisualReadinessService::IsChunkSliceRenderReady(
    const UWorld &world, glm::ivec3 chunk_coord)
{
  return world.IsChunkSliceRenderReady(chunk_coord);
}

bool UWorldVisualReadinessService::IsColumnBusyForUnload(
    const UWorld &world, glm::ivec2 col)
{
  return world.IsColumnBusyForUnload(col);
}

bool UWorld::IsColumnBusyForUnload(glm::ivec2 col_chunk_xz) const
{
  return IsPendingLightBeforeMesh(col_chunk_xz) ||
         IsTerrainColumnRelightQueued(col_chunk_xz) ||
         IsAsyncRelightColumnInFlight(col_chunk_xz) ||
         IsColumnStickyRemesh(col_chunk_xz) ||
         GetColumnFlowExecutor().HasRepairTicket(col_chunk_xz);
}

bool UWorld::CanRecoverUnlitFocusMeshes(int max_columns) const
{
  return MeshService && Persistence && !LightingRelightDeferred &&
         max_columns > 0;
}

int UWorld::RecoverUnlitFocusMeshes(int max_columns,
                                    const glm::ivec2 *only_column)
{
  if (!CanRecoverUnlitFocusMeshes(max_columns))
    return 0;
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 focus = UChunkManager::WorldToChunk(focus_block);
  const int radius = GetStreamingFocusRadius();
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  const int visible_band_min =
      std::max(ProceduralTemplate.MinHeight, focus_block.y - CHUNK_SIZE);
  const int visible_band_max = std::min(max_y, focus_block.y + CHUNK_SIZE * 2);
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  // Preserve already-visible holes when pending first-mesh columns need to
  // enter the bounded visible relight lane under FIFO backpressure.
  std::vector<glm::ivec2> protected_visible_columns;
  if (UnfinishedVisualCache.valid && UnfinishedVisualCache.focus.x == focus.x &&
      UnfinishedVisualCache.focus.z == focus.z)
  {
    protected_visible_columns.reserve(
        UnfinishedVisualCache.unfinished_keys.size());
    for (const uint64_t packed : UnfinishedVisualCache.unfinished_keys)
    {
      const int cx = static_cast<int>(static_cast<uint32_t>(packed >> 32));
      const int cz = static_cast<int>(static_cast<uint32_t>(packed));
      const int horiz =
          std::max(std::abs(cx - focus.x), std::abs(cz - focus.z));
      if (horiz <= kVisualStageNearFovHoriz)
      {
        protected_visible_columns.emplace_back(cx, cz);
      }
    }
  }
  // Playerв€Єsea band, plus deeper ocean floor (sea-4 chunks).
  int band_min =
      std::max(ProceduralTemplate.MinHeight, focus.y * CHUNK_SIZE - CHUNK_SIZE);
  int band_max = std::min(max_y, focus.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  if (ProceduralTemplate.FillWater)
  {
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE * 2));
  }
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  int repaired = 0;
  for (int r = 0; r <= radius && repaired < max_columns; ++r)
  {
    for (int dz = -r; dz <= r && repaired < max_columns; ++dz)
    {
      for (int dx = -r; dx <= r && repaired < max_columns; ++dx)
      {
        if (r > 0 && std::max(std::abs(dx), std::abs(dz)) != r)
        {
          continue;
        }
        const glm::ivec2 key(focus.x + dx, focus.z + dz);
        if (only_column && key != *only_column)
        {
          continue;
        }
        const glm::ivec3 ground(key.x, 0, key.y);
        bool has_mesh = false;
        bool missing_mesh = false;
        NearestVisibleSlice first_visible_missing_mesh;
        uint64_t first_visible_missing_mesh_incarnation = 0;
        uint64_t first_visible_missing_mesh_content_revision = 0;
        bool any_sky = false;
        bool any_solid = false;
        std::optional<glm::ivec3> first_fully_dark_unsettled_coord;
        std::optional<glm::ivec3> first_stale_dark_coord;
        UChunkMeshCache::StaleDarkWitness first_stale_dark_witness{};
        bool first_stale_dark_settled = false;
        for (int cy = cy0; cy <= cy1; ++cy)
        {
          const glm::ivec3 coord(ground.x, cy, ground.z);
          const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
          if (!chunk)
          {
            continue;
          }
          if (MeshService->HasMeshSatisfyingColumnReady(coord) ||
              MeshService->IsPendingGpuApply(coord))
          {
            has_mesh = true;
          }
          else
          {
            // Only count missing when the slice has something to draw.
            const bool slice_solid = !chunk->IsAirOnly();
            if (slice_solid)
            {
              missing_mesh = true;
              const int slice_min_y = cy * CHUNK_SIZE;
              const int slice_max_y =
                  std::min(max_y, slice_min_y + CHUNK_SIZE - 1);
              if (slice_max_y >= visible_band_min &&
                  slice_min_y <= visible_band_max)
              {
                const int vertical_distance =
                    focus_block.y < slice_min_y
                        ? slice_min_y - focus_block.y
                        : (focus_block.y > slice_max_y
                               ? focus_block.y - slice_max_y
                               : 0);
                if (first_visible_missing_mesh.Consider(coord,
                                                        vertical_distance))
                {
                  first_visible_missing_mesh_incarnation =
                      chunk->GetIncarnation();
                  first_visible_missing_mesh_content_revision =
                      chunk->GetContentRevision();
                }
              }
            }
          }
          any_solid = any_solid || !chunk->IsAirOnly();
          for (int z = 0; z < CHUNK_SIZE && !any_sky; z += 4)
          {
            for (int x = 0; x < CHUNK_SIZE && !any_sky; x += 4)
            {
              for (int y = CHUNK_SIZE - 1; y >= 0 && !any_sky;
                   y -= 4)
              {
                const glm::ivec3 local(x, y, z);
                if (chunk->GetSkyLightLocal(local) > 0)
                {
                  any_sky = true;
                }
              }
            }
          }
        }
        if (!any_solid)
        {
          continue;
        }
        const bool pending = IsPendingLightBeforeMesh(key);
        int remesh_min = band_min;
        int remesh_max = band_max;
        if (const auto pit = PendingLightBeforeMesh.find(key);
            pit != PendingLightBeforeMesh.end())
        {
          const int span = pit->second.max_y - pit->second.min_y;
          if (span >= 0 && span <= CHUNK_SIZE * 4)
          {
            remesh_min = std::min(remesh_min, pit->second.min_y);
            remesh_max = std::max(remesh_max, pit->second.max_y);
          }
        }
        const bool underfeet = r <= 1;
        // A24 R1: do not RemoveChunk pending FullyDark (hole-over-black).
        // D2 keeps PL while FD — drop path caused mass near_focus_holes
        // (manual 155529). Keep mesh/GPU; heal continues below.
        if (pending && has_mesh)
        {
          for (int cy = cy0; cy <= cy1; ++cy)
          {
            const glm::ivec3 coord(ground.x, cy, ground.z);
            if (!MeshService->HasGreedyMesh(coord))
            {
              continue;
            }
            if (!MeshService->GetCache().ChunkHasFullyDarkFace(coord))
            {
              continue;
            }
            const bool had_gpu = MeshService->GetCache().HasLiveGpuDraw(coord);
            if (ShouldDropPendingFullyDarkMesh(pending, /*fully_dark=*/true,
                                               had_gpu))
            {
              if (ShouldKeepGpuSlotUntilBindInRing(had_gpu, r, radius, false))
              {
                continue;
              }
              MeshService->RemoveChunk(coord);
            }
          }
        }
        // Focus ring: enqueue relight and unlock ring via LitReady. Keep
        // PendingLight until MarkRelit so soft-defer blocks light=0 remesh of
        // an already-built mesh (ClearPending here caused frequent dark
        // chunks).
        if (pending)
        {
          // Already has sky in chunk data but gate never cleared (async
          // MarkRelit starved / discarded). Clear gate + remesh вЂ” idle
          // west-strip plateau at focus edge had pending=36 forever with
          // relight_drainв‰€0.
          if (any_sky && ClearPendingLightBeforeMesh(key))
          {
            ReleaseInactiveAsyncRelightColumn(key);
            SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
            MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
                ground, remesh_min, remesh_max,
                /*include_horizontal_neighbors=*/false,
                MeshRevisionBumpReason::PriorityWorldCoreCommit);
            SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
            ++repaired;
            continue;
          }
          int enqueue_min = remesh_min;
          int enqueue_max = remesh_max;
          if (const auto pit = PendingLightBeforeMesh.find(key);
              pit != PendingLightBeforeMesh.end())
          {
            enqueue_min = pit->second.min_y;
            enqueue_max = pit->second.max_y;
          }
          const glm::ivec2 world_block_key(key.x * CHUNK_SIZE,
                                           key.y * CHUNK_SIZE);
          const int fifo_before =
              Persistence->GetPendingTerrainColumnRelightCount();
          const bool queued_before =
              Persistence->IsTerrainColumnRelightQueued(world_block_key);
          const bool async_before = IsAsyncRelightColumnInFlight(key);
          bool admitted_visible = false;
          uint8_t visible_admission_outcome = 0;
          int visible_victim_horiz = -1;
          const bool has_visible_first_mesh_candidate =
              first_visible_missing_mesh.Coord.has_value();
          const int visible_first_mesh_band_min =
              has_visible_first_mesh_candidate
                  ? first_visible_missing_mesh.Coord->y * CHUNK_SIZE
                  : enqueue_min;
          const int visible_first_mesh_band_max =
              has_visible_first_mesh_candidate
                  ? std::min(max_y,
                             visible_first_mesh_band_min + CHUNK_SIZE - 1)
                  : enqueue_max;
          const bool focus_pending_visible = r <= kVisualStageLitDrawableHoriz;
          if (focus_pending_visible)
          {
            admitted_visible = Persistence->EnqueueVisibleRelight(
                world_block_key.x, world_block_key.y, enqueue_min, enqueue_max,
                focus, kVisualStageLitDrawableHoriz, protected_visible_columns,
                &visible_admission_outcome, &visible_victim_horiz,
                __FUNCTION__);
          }
          // A failed exact-visible admission must not fall back through the
          // ordinary FIFO gate: that path can recreate the same far-deferred
          // ticket immediately after the visible ticket was dequeued. The
          // pending-light record remains the durable debt and this pass will
          // retry bounded visible admission as queue capacity becomes free.
          if (!admitted_visible && !focus_pending_visible)
          {
            Persistence->EnqueueTerrainColumnRelight(
                world_block_key.x, world_block_key.y, /*priority=*/true,
                enqueue_min, enqueue_max, __FUNCTION__, this);
          }
          const bool queued_after =
              Persistence->IsTerrainColumnRelightQueued(world_block_key);
          const bool async_after = IsAsyncRelightColumnInFlight(key);
          if ((admitted_visible || queued_after) &&
              has_visible_first_mesh_candidate &&
              r <= kVisualStageLitDrawableHoriz)
          {
            Persistence->NoteVisibleFirstMeshRelight(
                world_block_key, visible_first_mesh_band_min,
                visible_first_mesh_band_max);
          }
          const auto queue_info =
              Persistence->GetTerrainColumnRelightQueueInfo(world_block_key);
          if (audit_relight && has_visible_first_mesh_candidate &&
              r <= kVisualStageLitDrawableHoriz)
          {
            const ChunkRenderDemandRecord *trace_demand =
                GetRenderDemandStore().Find(*first_visible_missing_mesh.Coord);
            const bool flow_ticket =
                GetColumnFlowExecutor().HasRepairTicket(key);
            const FirstMeshAdmissionSignature signature{
                visible_admission_outcome,
                first_visible_missing_mesh.Coord->y,
                queued_after,
                async_after,
                queue_info.deferred_visible,
                queue_info.priority,
                queue_info.y_band_defined,
                queue_info.min_world_y,
                queue_info.max_world_y,
                flow_ticket,
                first_visible_missing_mesh_incarnation};
            auto &last_first_mesh_admission_signature =
                GetDiagnosticState().LastFirstMeshAdmissionSignatures;
            const auto last = last_first_mesh_admission_signature.find(key);
            if (last == last_first_mesh_admission_signature.end() ||
                last->second != signature)
            {
              last_first_mesh_admission_signature[key] = signature;
              CubatariumLogInfo(
                  "RelightAudit",
                  "first_mesh_admission column=(" + std::to_string(key.x) +
                      "," + std::to_string(key.y) + ") target=(" +
                      std::to_string(first_visible_missing_mesh.Coord->x) +
                      "," +
                      std::to_string(first_visible_missing_mesh.Coord->y) +
                      "," +
                      std::to_string(first_visible_missing_mesh.Coord->z) +
                      ") horiz=" + std::to_string(r) + " target_band=" +
                      std::to_string(visible_first_mesh_band_min) + ":" +
                      std::to_string(visible_first_mesh_band_max) +
                      " request_band=" + std::to_string(enqueue_min) + ":" +
                      std::to_string(enqueue_max) +
                      " visible_admitted=" + std::to_string(admitted_visible) +
                      " outcome=" + std::to_string(visible_admission_outcome) +
                      " victim_horiz=" + std::to_string(visible_victim_horiz) +
                      " fifo=" + std::to_string(fifo_before) + "->" +
                      std::to_string(
                          Persistence->GetPendingTerrainColumnRelightCount()) +
                      " queued=" + std::to_string(queued_before) + "->" +
                      std::to_string(queued_after) +
                      " async=" + std::to_string(async_before) + "->" +
                      std::to_string(async_after) + " deferred=" +
                      std::to_string(queue_info.deferred_visible) +
                      " priority=" + std::to_string(queue_info.priority) +
                      " queue=" + std::to_string(queue_info.queue_index) + "/" +
                      std::to_string(queue_info.queue_size) + " flow_ticket=" +
                      std::to_string(flow_ticket) + " incarnation=" +
                      std::to_string(first_visible_missing_mesh_incarnation) +
                      " content_revision=" +
                      std::to_string(
                          first_visible_missing_mesh_content_revision) +
                      " vertical_distance=" +
                      std::to_string(first_visible_missing_mesh.Distance) +
                      " demand_light=" +
                      std::to_string(
                          trace_demand ? trace_demand->desired_light_rev : 0) +
                      ":" +
                      std::to_string(trace_demand
                                         ? trace_demand->published_light_rev
                                         : 0));
            }
          }
          if (!Persistence->IsTerrainColumnRelightQueued(world_block_key) &&
              !IsAsyncRelightColumnInFlight(key))
          {
            // Admission can be refused by FIFO backpressure. Keep the existing
            // Flow ticket as the retry owner; do not report progress or unlock
            // the column as LitReady without executable relight work.
            continue;
          }
          SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
          (void)missing_mesh;
          // Do NOT MarkDirty pending columns here. Re-admitting missing slices
          // before light lands only floods Dirty with work that the soft-defer
          // gate will reject again.
          ++repaired;
          continue;
        }
        // Gate cleared but GreedyCache still incomplete.
        if (missing_mesh)
        {
          SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
          // Focus repair must use the ownership-aware path, including the
          // underfeet column. Blindly re-dirtying every slice on each census
          // invalidated live FirstMesh revisions and starved publication.
          MeshService->MarkMissingSlicesDirtyPriority(BlockWorld, ground,
                                                      remesh_min, remesh_max);
          ++repaired;
          continue;
        }
        // Stuck black mesh on lit-ready columns: remesh when baked side/top
        // faces are dark or world light outran the mesh (stale bake).
        // Era18 I-L1: void/fully-dark must NotePendingLightBeforeMesh — FIFO +
        // MarkDirty alone leaves pending_light_focus=0 and starves drain
        // (manual 165953).
        bool bad_mesh = false;
        bool fully_dark = false;
        bool stale_dark_faces = false;
        if (has_mesh)
        {
          for (int cy = cy0; cy <= cy1; ++cy)
          {
            const glm::ivec3 coord(ground.x, cy, ground.z);
            if (!MeshService->HasGreedyMesh(coord))
            {
              continue;
            }
            const bool slice_settled =
                ChunkSliceHasCurrentLightSettlement(*this, coord);
            if (MeshService->GetCache().ChunkHasFullyDarkFace(coord) &&
                !slice_settled)
            {
              fully_dark = true;
              bad_mesh = true;
              if (!first_fully_dark_unsettled_coord.has_value())
              {
                first_fully_dark_unsettled_coord = coord;
              }
            }
            UChunkMeshCache::StaleDarkWitness stale_witness{};
            if (MeshService->GetCache().ChunkHasStaleDarkFaces(
                    coord, BlockWorld, &stale_witness))
            {
              stale_dark_faces = true;
              bad_mesh = true;
              if (!first_stale_dark_coord.has_value())
              {
                first_stale_dark_coord = coord;
                first_stale_dark_witness = stale_witness;
                first_stale_dark_settled = slice_settled;
              }
            }
            if (fully_dark && stale_dark_faces)
            {
              break;
            }
          }
        }
        if (has_mesh && bad_mesh)
        {
          // A23 LightConverge bifurcate (sole heal owner for focus FullyDark):
          //   sky|stale_dark → InvalidateMeshCapture + one priority Dirty
          //   !sky && !stale → PendingLight + Relight only (no Dirty)
          const bool remesh_heal =
              ShouldHealFullyDarkWithRemesh(any_sky, stale_dark_faces);
          const bool relight_only = ShouldHealFullyDarkWithRelightOnly(
              fully_dark, any_sky, stale_dark_faces);
          const bool enqueue_relight = !any_sky || fully_dark || relight_only;
          if (audit_relight)
          {
            const auto trigger_candidate =
                first_stale_dark_coord ? first_stale_dark_coord
                                       : first_fully_dark_unsettled_coord;
            const glm::ivec3 trigger_coord =
                trigger_candidate.value_or(glm::ivec3(-1));
            const UChunk *trigger_chunk =
                trigger_candidate.has_value()
                    ? BlockWorld.GetChunkManager().GetChunk(trigger_coord)
                    : nullptr;
            const ChunkRenderDemandRecord *trigger_demand =
                trigger_candidate.has_value()
                    ? GetRenderDemandStore().Find(trigger_coord)
                    : nullptr;
            const glm::ivec3 source_coord =
                first_stale_dark_witness.source_chunk;
            const UChunk *source_chunk =
                first_stale_dark_coord.has_value()
                    ? BlockWorld.GetChunkManager().GetChunk(source_coord)
                    : nullptr;
            const ChunkRenderDemandRecord *source_demand =
                first_stale_dark_coord.has_value()
                    ? GetRenderDemandStore().Find(source_coord)
                    : nullptr;
            const uint64_t source_field_rev =
                source_chunk ? source_chunk->GetLightFieldRevision() : 0;
            const bool source_settled =
                first_stale_dark_coord.has_value() &&
                ChunkSliceHasCurrentLightSettlement(*this, source_coord);
            const MeshPublishRevs trigger_published =
                trigger_candidate.has_value()
                    ? MeshService->GetCache().GetMeshPublishRevs(trigger_coord)
                    : MeshPublishRevs{};
            CubatariumLogInfo(
                "RelightAudit",
                "recover decision column=(" + std::to_string(key.x) + "," +
                    std::to_string(key.y) + ") action=" +
                    std::string(enqueue_relight ? "relight" : "mesh_only") +
                    " pending=" + std::to_string(pending) +
                    " any_sky=" + std::to_string(any_sky) +
                    " any_solid=" + std::to_string(any_solid) +
                    " has_mesh=" + std::to_string(has_mesh) +
                    " missing_mesh=" + std::to_string(missing_mesh) +
                    " fully_dark_unsettled=" + std::to_string(fully_dark) +
                    " stale_dark=" + std::to_string(stale_dark_faces) +
                    " remesh_heal=" + std::to_string(remesh_heal) +
                    " relight_only=" + std::to_string(relight_only) +
                    " trigger_present=" +
                    std::to_string(trigger_candidate.has_value()) +
                    " trigger=(" + std::to_string(trigger_coord.x) + "," +
                    std::to_string(trigger_coord.y) + "," +
                    std::to_string(trigger_coord.z) + ") trigger_settled=" +
                    std::to_string(first_stale_dark_coord.has_value()
                                       ? first_stale_dark_settled
                                       : (trigger_candidate.has_value() &&
                                          ChunkSliceHasCurrentLightSettlement(
                                              *this, trigger_coord))) +
                    " trigger_light=" +
                    std::to_string(trigger_chunk
                                       ? trigger_chunk->GetLightFieldRevision()
                                       : 0) +
                    ":" +
                    std::to_string(trigger_demand
                                       ? trigger_demand->desired_light_rev
                                       : 0) +
                    ":" +
                    std::to_string(trigger_demand
                                       ? trigger_demand->published_light_rev
                                       : 0) +
                    " mesh=" + std::to_string(trigger_published.geom_rev) +
                    ":" + std::to_string(trigger_published.light_rev) + ":" +
                    std::to_string(
                        trigger_candidate.has_value()
                            ? MeshService->GetCache().GetMeshedLightRevision(
                                  trigger_coord)
                            : 0) +
                    " stale_source=(" + std::to_string(source_coord.x) + "," +
                    std::to_string(source_coord.y) + "," +
                    std::to_string(source_coord.z) + ") source_incarnation=" +
                    std::to_string(
                        first_stale_dark_witness.source_incarnation) +
                    ":" +
                    std::to_string(source_chunk ? source_chunk->GetIncarnation()
                                                : 0) +
                    " source_light_rev=" +
                    std::to_string(
                        first_stale_dark_witness.source_light_revision) +
                    ":" + std::to_string(source_field_rev) +
                    " source_settled=" + std::to_string(source_settled) +
                    " source_demand_light=" +
                    std::to_string(
                        source_demand ? source_demand->desired_light_rev : 0) +
                    ":" +
                    std::to_string(source_demand
                                       ? source_demand->published_light_rev
                                       : 0) +
                    " stale_sample=(" +
                    std::to_string(first_stale_dark_witness.sampled_block.x) +
                    "," +
                    std::to_string(first_stale_dark_witness.sampled_block.y) +
                    "," +
                    std::to_string(first_stale_dark_witness.sampled_block.z) +
                    ") packed=" +
                    std::to_string(first_stale_dark_witness.packed_light) +
                    " face=" +
                    std::to_string(first_stale_dark_witness.face_index) +
                    " gpu=" +
                    std::to_string(first_stale_dark_witness.gpu_probe));
          }
          if (enqueue_relight)
          {
            TryNotePendingLightBeforeMesh(ground, remesh_min, remesh_max,
                                          __FUNCTION__);
            // Light path owns heal — do not leave StickyRemesh ghost (IDLE
            // black_sticky=1 with faces already 0; manual/autofly false
            // sticky).
            StickyRemeshAfterLight.erase(glm::ivec2(ground.x, ground.z));
            Persistence->EnqueueTerrainColumnRelight(
                ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE, /*priority=*/true,
                remesh_min, remesh_max, __FUNCTION__, this);
            if (remesh_heal)
            {
              // A24 R2: always Invalidate so equal-rev Capture cannot no-op
              // even when Dirty already owns the column; no seamed neighbors
              // (A23 neighbors=true drove dirty_dropped ~3x vs A22).
              for (int cy = cy0; cy <= cy1; ++cy)
              {
                const glm::ivec3 coord(ground.x, cy, ground.z);
                if (MeshService->HasGreedyMesh(coord) &&
                    (MeshService->GetCache().ChunkHasFullyDarkFace(coord) ||
                     MeshService->GetCache().ChunkHasStaleDarkFaces(
                         coord, BlockWorld)))
                {
                  MeshService->GetCache().InvalidateMeshCapture(coord);
                }
              }
              const bool already_owned = MeshService->HasDirtyInColumnBand(
                  key, remesh_min, remesh_max);
              if (!already_owned)
              {
                MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
                    ground, remesh_min, remesh_max,
                    /*include_horizontal_neighbors=*/false,
                    MeshRevisionBumpReason::PriorityWorldCoreCommit);
              }
            }
            ++repaired;
            continue;
          }
          // Stale-dark with sky, not FullyDark: Invalidate + Dirty (no PL).
          if (remesh_heal)
          {
            for (int cy = cy0; cy <= cy1; ++cy)
            {
              const glm::ivec3 coord(ground.x, cy, ground.z);
              if (MeshService->HasGreedyMesh(coord) &&
                  MeshService->GetCache().ChunkHasStaleDarkFaces(coord,
                                                                 BlockWorld))
              {
                MeshService->GetCache().InvalidateMeshCapture(coord);
              }
            }
            const bool already_owned =
                MeshService->HasDirtyInColumnBand(key, remesh_min, remesh_max);
            if (!already_owned)
            {
              MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
                  ground, remesh_min, remesh_max,
                  /*include_horizontal_neighbors=*/false,
                  MeshRevisionBumpReason::PriorityWorldCoreCommit);
            }
            ++repaired;
          }
        }
      }
    }
  }
  return repaired;
}

int UWorld::AdmitFocusMeshIngress(int max_columns)
{
  if (!MeshService || !Persistence || LightingRelightDeferred ||
      max_columns <= 0)
  {
    return 0;
  }
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = GetStreamingFocusRadius();
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  int remesh_min = std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE);
  int remesh_max = std::min(max_y, sea + CHUNK_SIZE * 2);
  const int player_min =
      std::max(ProceduralTemplate.MinHeight, focus.y * CHUNK_SIZE - CHUNK_SIZE);
  const int player_max =
      std::min(max_y, focus.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  remesh_min = std::min(remesh_min, player_min);
  remesh_max = std::max(remesh_max, player_max);
  const int cy0 = FloorDiv(remesh_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(remesh_max, CHUNK_SIZE);
  int admitted = 0;
  // Cheap path: only columns already in PendingLightBeforeMesh near focus.
  for (const auto &entry : PendingLightBeforeMesh)
  {
    if (admitted >= max_columns)
    {
      break;
    }
    const glm::ivec2 key = entry.first;
    const int dist =
        std::max(std::abs(key.x - focus.x), std::abs(key.y - focus.z));
    if (dist > radius)
    {
      continue;
    }
    const glm::ivec3 ground(key.x, 0, key.y);
    bool missing = false;
    for (int cy = cy0; cy <= cy1 && !missing; ++cy)
    {
      const glm::ivec3 coord(ground.x, cy, ground.z);
      const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
      if (!chunk || MeshService->HasMeshSatisfyingColumnReady(coord) ||
          MeshService->IsPendingGpuApply(coord))
      {
        continue;
      }
      missing = missing || !chunk->IsAirOnly();
    }
    if (!missing)
    {
      continue;
    }
    int enqueue_min = remesh_min;
    int enqueue_max = remesh_max;
    if (const auto pit =
            PendingLightBeforeMesh.find(glm::ivec2(ground.x, ground.z));
        pit != PendingLightBeforeMesh.end())
    {
      enqueue_min = pit->second.min_y;
      enqueue_max = pit->second.max_y;
    }
    Persistence->EnqueueTerrainColumnRelight(
        ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE, /*priority=*/true,
        enqueue_min, enqueue_max, __FUNCTION__, this);
    if (IsColumnLitReady(ground))
    {
      MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
          ground, remesh_min, remesh_max,
          /*include_horizontal_neighbors=*/false,
          MeshRevisionBumpReason::PriorityWorldCoreCommit);
      SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
    }
    ++admitted;
  }
  return admitted;
}

int UWorld::AdmitFocusVisibleMissing(int max_columns, glm::vec2 forward_xz,
                                     const glm::ivec2 *only_column, int only_cy)
{
  if (!MeshService || max_columns <= 0)
  {
    return 0;
  }
  AdmitFocusMarkBuffer_.clear();
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = GetStreamingFocusRadius();
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  int remesh_min = std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE);
  int remesh_max = std::min(max_y, sea + CHUNK_SIZE * 2);
  const int player_min =
      std::max(ProceduralTemplate.MinHeight, focus.y * CHUNK_SIZE - CHUNK_SIZE);
  const int player_max =
      std::min(max_y, focus.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  remesh_min = std::min(remesh_min, player_min);
  remesh_max = std::max(remesh_max, player_max);
  const int cy0 = FloorDiv(remesh_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(remesh_max, CHUNK_SIZE);
  // Signed chunk Y values, including -1, are valid targets; reserved
  // sentinels request a whole range.
  const bool full_column_only = only_cy == kWholeColumnChunkSlice;
  const int scan_cy1 = full_column_only ? FloorDiv(max_y, CHUNK_SIZE) : cy1;
  const glm::vec2 fwd_norm = glm::length(forward_xz) > 0.01f
                                 ? glm::normalize(forward_xz)
                                 : glm::vec2(0.0f);

  struct Candidate
  {
    glm::ivec2 key;
    int horiz;
    float forward_score;
  };
  std::vector<Candidate> candidates;
  candidates.reserve(static_cast<size_t>((radius + 1) * (radius + 1)));

  for (int r = 0; r <= radius; ++r)
  {
    for (int dz = -r; dz <= r; ++dz)
    {
      for (int dx = -r; dx <= r; ++dx)
      {
        if (r > 0 && std::max(std::abs(dx), std::abs(dz)) != r)
        {
          continue;
        }
        const glm::ivec2 key(focus.x + dx, focus.z + dz);
        if (only_column && key != *only_column)
        {
          continue;
        }
        const int horiz = std::max(std::abs(dx), std::abs(dz));
        const glm::ivec3 ground(key.x, 0, key.y);
        bool missing = false;
        // Scan full column for missing solid slices — player-altitude band
        // alone missed cy=0..2 at exit (manual 110751: miss_cy=0–3, underfeet
        // OK).
        for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
             cy <= scan_cy1 && !missing; ++cy)
        {
          const glm::ivec3 coord(ground.x, cy, ground.z);
          const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
          const bool mesh_satisfying =
              chunk && MeshService->HasMeshSatisfyingColumnReady(coord);
          const bool geometry_debt =
              mesh_satisfying && MeshService->HasGeometryPublicationDebt(
                                     coord, chunk->GetIncarnation());
          if (!chunk || (mesh_satisfying && !geometry_debt) ||
              MeshService->IsPendingGpuApply(coord) ||
              MeshService->HasInflightMeshBuild(coord))
          {
            continue;
          }
          missing = missing || !chunk->IsAirOnly();
        }
        if (!missing)
        {
          continue;
        }
        float forward_score = 0.0f;
        if (fwd_norm.x != 0.0f || fwd_norm.y != 0.0f)
        {
          const glm::vec2 to_col(static_cast<float>(dx),
                                 static_cast<float>(dz));
          if (glm::length(to_col) > 0.01f)
          {
            forward_score = glm::dot(glm::normalize(to_col), fwd_norm);
          }
        }
        candidates.push_back({key, horiz, forward_score});
      }
    }
  }

  // P1: idle FOV fill — prefer look direction more strongly than ring alone
  // (k≥1.5 vs MeshForwardBiasK 0.75). Horiz still primary via score.
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            {
              const float score_a = static_cast<float>(a.horiz) -
                                    1.5f * std::max(0.0f, a.forward_score);
              const float score_b = static_cast<float>(b.horiz) -
                                    1.5f * std::max(0.0f, b.forward_score);
              if (score_a != score_b)
              {
                return score_a < score_b;
              }
              if (a.forward_score != b.forward_score)
              {
                return a.forward_score > b.forward_score;
              }
              return a.horiz < b.horiz;
            });

  int admitted = 0;
  int marked_total = 0;
  for (const Candidate &candidate : candidates)
  {
    if (admitted >= max_columns)
    {
      break;
    }
    const glm::ivec3 ground(candidate.key.x, 0, candidate.key.y);
    const bool pending = IsPendingLightBeforeMesh(candidate.key);
    // Accelerate Capture for PendingLight, but do NOT skip Dirty — that left
    // forever-holes (manual 170154 miss_end=1): SoftDefer already allows
    // UnlitFirstMesh while Admit refused MarkDirty (SoTA should_mesh).
    if (pending && Persistence)
    {
      int enqueue_min = remesh_min;
      int enqueue_max = remesh_max;
      if (const auto pit = PendingLightBeforeMesh.find(candidate.key);
          pit != PendingLightBeforeMesh.end())
      {
        enqueue_min = pit->second.min_y;
        enqueue_max = pit->second.max_y;
      }
      Persistence->EnqueueTerrainColumnRelight(
          ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE, /*priority=*/true,
          enqueue_min, enqueue_max, __FUNCTION__, this);
    }
    int marked = 0;
    int mark_min = ProceduralTemplate.MinHeight;
    int mark_max = remesh_max;
    if (only_cy != kNoChunkSlice && !full_column_only)
    {
      mark_min = only_cy * CHUNK_SIZE;
      mark_max = mark_min + CHUNK_SIZE - 1;
    }
    else if (full_column_only)
    {
      mark_min = ProceduralTemplate.MinHeight;
      mark_max = max_y;
    }
    marked = CountMissingSlicesInRange(BlockWorld, MeshService.get(), ground,
                                       mark_min, mark_max);
    ++PhysicsTelemetryData.AdmitCandidatesN;
    if (marked > 0)
    {
      AdmitFocusMarkBuffer_.push_back({candidate.key, mark_min, mark_max});
      marked_total += marked;
      ++admitted;
    }
  }
  return marked_total;
}

void UWorld::ClearAdmitFocusMarkBuffer() { AdmitFocusMarkBuffer_.clear(); }

ColumnRecordBirthProducer UWorld::MakeColumnRecordBirthProducer(
    ColumnRecordProducerKind kind,const void *input,glm::ivec3 position,
    uint64_t protocol,uint64_t items,int min_y,int max_y) const noexcept
{
  ColumnRecordProducerData data;
  data.kind=kind;data.world=this;data.input=input;data.position=position;
  data.clock=BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  if(const auto clock=data.clock.lock())data.input_revision=*clock;
  data.frame=StreamingFrameEpoch;data.source_revision=ColumnRecords.Birth.revision;
  data.protocol=protocol;data.items=items;data.min_y=min_y;data.max_y=max_y;
  if(kind==ColumnRecordProducerKind::WorldPending)data.owner=&PendingLightBeforeMesh;
  else if(kind==ColumnRecordProducerKind::WorldEmerge||kind==ColumnRecordProducerKind::WorldRenderReady)
    data.owner=&ColumnEmergeStates;
  else
  {
    if(!MeshService)return {};
    data.owner=MeshService.get();
    data.epoch=MeshService->GetCache().GetCaptureStore().WorldEpoch();
    if(const UChunk *chunk=BlockWorld.GetChunkManager().GetChunk(position))
    {data.incarnation=chunk->GetIncarnation();data.light_revision=chunk->GetLightFieldRevision();}
    if((kind==ColumnRecordProducerKind::WorldFocusRepair||kind==ColumnRecordProducerKind::WorldSettledRepair)&&!data.incarnation)
      return {};
  }
  return ColumnRecordBirthProducer(std::move(data));
}

void UWorld::NotePendingLightBeforeMesh(glm::ivec3 ground, int min_y, int max_y,
                                        const char *audit_source)
{
  if (!RequiresLightingLitGate())
    return;
  min_y = std::max(min_y, ProceduralTemplate.MinHeight);
  max_y = std::min(max_y, ProceduralTemplate.MaxHeight);
  if (max_y < min_y)
    return;
  ground.y = 0;
  const glm::ivec2 key(ground.x, ground.z);
  const auto [range, inserted] = PendingLightBeforeMesh.try_emplace(key);
  if (inserted)
    PendingLightHistoryWindow.NoteAdmission(PendingLightBeforeMesh.size());
  auto &coverage = range->second;
  auto prepared = coverage;
  std::optional<std::list<glm::ivec2>::iterator> new_scan;
  PendingLightCoverage::SectionMask added = 0;
  try
  {
    added = prepared.RequestIf(min_y, max_y, [&](int cy)
    {
      return !HasCurrentColumnLightCoverage(key, cy * CHUNK_SIZE,
                                           cy * CHUNK_SIZE + CHUNK_SIZE - 1);
    });
    if (!added)
    {
      if (inserted)
        PendingLightBeforeMesh.erase(range);
      return;
    }
    if (inserted && added)
    {
      new_scan = PendingLightRepairScan.insert(PendingLightRepairScan.end(), key);
      prepared.repair_scan_entry = *new_scan;
    }
    // Keep accepted coverage unchanged while downstream work can still fail.
    // A same-band retry must not mistake partial preparation for completion.
    NoteUnfinishedColumnDirty(key);
    PendingLightCoverage::VisitSections(added, [&](int cy) {
      const glm::ivec3 coord(ground.x, cy, ground.z);
      if (MeshService && !HasCurrentChunkSliceLightSettlement(coord))
      {
        if (const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord))
          GetRenderDemandStore().InvalidateLightCalculationSettlement(
              coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
              chunk->GetIncarnation());
      }
    });
    SetColumnEmergeState(ground, ColumnEmergeState::Lighting);
  }
  catch (...)
  {
    if (new_scan)
      PendingLightRepairScan.erase(*new_scan);
    if (inserted)
      PendingLightBeforeMesh.erase(range);
    throw;
  }
  // The initial visibility snapshot and scheduling throttles never own new
  // obligations. Even while an older job runs, expanded coverage stays here.
  coverage = prepared;
  auto &record = ColumnRecords.GetOrCreate(key,MakeColumnRecordBirthProducer(
      ColumnRecordProducerKind::WorldPending,&coverage,ground,added,coverage.Size(),min_y,max_y));
  record.legal_dark_settled = false;
  record.visual_obligation = VisualObligation::LightRepair;
  if (record.visual_attempt_id == 0)
    record.visual_deadline_ms = 0;
  if (Persistence)
    Persistence->SetColumnLightComplete(key, false, "new_light_coverage");
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    CubatariumLogInfo(
        "RelightAudit",
        "pending request source=" +
            std::string(audit_source ? audit_source : "unspecified") +
            " column=(" + std::to_string(key.x) + "," + std::to_string(key.y) +
            ") band=" + std::to_string(coverage.min_y) + ":" +
            std::to_string(coverage.max_y) +
            " added_sections=" +
            std::to_string(PendingLightCoverage::CountSections(added)) +
            " pending_sections=" + std::to_string(coverage.Size()));
}

bool UWorld::TryNotePendingLightBeforeMesh(glm::ivec3 ground, int min_y,
                                           int max_y, const char *audit_source)
{
  const glm::ivec2 col(ground.x, ground.z);
  const bool owned =
      IsAsyncRelightColumnInFlight(col) || IsPendingLightBeforeMesh(col);
  // Queue coalescing may suppress another admission, never the new coverage.
  NotePendingLightBeforeMesh(ground, min_y, max_y, audit_source);
  if (owned)
    ++PhysicsTelemetryData.RelightNoteSkippedDupN;
  return !owned && IsPendingLightBeforeMesh(col);
}

void UWorld::EnqueueVoidDarkColumnRelightNote(glm::ivec2 col_xz)
{
  if (!Persistence || !ShouldNotePendingLightOnVoidEnqueue(true))
  {
    return;
  }
  // Cap flood: already-Noted columns keep Dispatch/FIFO; do not re-Note/Enqueue
  // every TickDerived frame (IDLE emerge tax).
  if (IsPendingLightBeforeMesh(col_xz))
  {
    return;
  }
  // Enter OpenSky owns the column — do not re-flood FIFO after LitReady.
  if (EnterLitGateActive && EnterVisualGateCtrl.WasOpenSkyApplied(col_xz) &&
      IsColumnLitReady(glm::ivec3(col_xz.x, 0, col_xz.y)))
  {
    return;
  }
  const auto origin = RepairChunkBlockOrigin(glm::ivec3(col_xz.x, 0, col_xz.y));
  if (!origin) return;
  const int max_y = ProceduralTemplate.MaxHeight;
  const glm::ivec3 ground(col_xz.x, 0, col_xz.y);
  // Era37 P5: per-column surface band (hills/trees), not focus Y only.
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const int col_top_cy = GetHighestNonAirChunkSlice(
      BlockWorld, ground, max_y, ProceduralTemplate.MinHeight);
  const int col_top_y = col_top_cy != kNoTerrainChunkSlice
                            ? std::min(max_y, col_top_cy * CHUNK_SIZE + (CHUNK_SIZE - 1))
                            : int(std::max<int64_t>(INT_MIN, int64_t(ProceduralTemplate.MinHeight) - 1));
  const auto surface_band = RelightSurfaceBandForColumn(
      focus_block.y, col_top_y, CHUNK_SIZE, max_y, ProceduralTemplate.MinHeight,
      max_y, ProceduralTemplate.MinHeight);
  if (surface_band.second < surface_band.first)
  {
    return;
  }
  int nearest_unsettled_dark_cy = kNoChunkSlice;
  int nearest_unsettled_dark_dist = INT_MAX;
  if (MeshService)
  {
    const int min_cy = FloorDiv(surface_band.first, CHUNK_SIZE);
    const int max_cy = FloorDiv(surface_band.second, CHUNK_SIZE);
    bool has_settled_dark_drawable = false;
    bool has_unsettled_dark_drawable = false;
    const int focus_cy = FloorDiv(focus_block.y, CHUNK_SIZE);
    for (int cy = min_cy; cy <= max_cy; ++cy)
    {
      const glm::ivec3 coord(col_xz.x, cy, col_xz.y);
      if (!MeshService->HasDrawableGreedyMesh(coord) ||
          !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
      {
        continue;
      }
      if (ChunkSliceHasCurrentLightSettlement(*this, coord))
      {
        has_settled_dark_drawable = true;
      }
      else
      {
        has_unsettled_dark_drawable = true;
        const int distance = std::abs(cy - focus_cy);
        if (distance < nearest_unsettled_dark_dist)
        {
          nearest_unsettled_dark_cy = cy;
          nearest_unsettled_dark_dist = distance;
        }
      }
    }
    if (has_settled_dark_drawable && !has_unsettled_dark_drawable)
    {
      // Current dark light is a completed result. Renderer rejection of its
      // mesh is handled by the settled mesh-repair path; reopening PendingLight
      // here would immediately invalidate the proof and repeat this loop.
      return;
    }
  }
  int relight_min_y = surface_band.first;
  int relight_max_y = surface_band.second;
  // If a drawable dark slice is missing a current calculation proof, repair
  // the nearest such slice first. A column-wide surface interval invalidates
  // settlements in unrelated slices before we know whether they need work.
  if (nearest_unsettled_dark_cy != kNoChunkSlice)
  {
    relight_min_y = nearest_unsettled_dark_cy * CHUNK_SIZE;
    relight_max_y =
        std::min(max_y, nearest_unsettled_dark_cy * CHUNK_SIZE + (CHUNK_SIZE - 1));
    // Register the lifecycle watcher before relight admission. Renderer pixel
    // probes run after streaming work in a frame and can otherwise discover a
    // provisional image only after its queue/capture/install events have
    // already passed.
    UJobStageTrace::WatchVisualChunk(col_xz.x, nearest_unsettled_dark_cy,
                                     col_xz.y);
  }
  Persistence->EnqueueTerrainColumnRelight(
      origin->x, origin->z,
      /*priority=*/true, relight_min_y, relight_max_y, __FUNCTION__, this);
  const glm::ivec2 world_block_key(origin->x,
                                   origin->z);
  const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
  const bool flow_owned =
      flow_scheduler.Contains(col_xz, ColumnWorkKind::RelightThenMesh) ||
      flow_scheduler.Contains(col_xz, ColumnWorkKind::PromoteRelight);
  if (!Persistence->IsTerrainColumnRelightQueued(world_block_key) &&
      !IsAsyncRelightColumnInFlight(col_xz) && !flow_owned)
  {
    if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    {
      CubatariumLogInfo("RelightAudit",
                        "void-dark enqueue rejected column=(" +
                            std::to_string(col_xz.x) + "," +
                            std::to_string(col_xz.y) +
                            ") band=" + std::to_string(relight_min_y) + ":" +
                            std::to_string(relight_max_y));
    }
    return;
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const auto queue_info =
        Persistence->GetTerrainColumnRelightQueueInfo(world_block_key);
    CubatariumLogInfo(
        "RelightAudit",
        "void_dark_owner column=(" + std::to_string(col_xz.x) + "," +
            std::to_string(col_xz.y) +
            ") band=" + std::to_string(relight_min_y) + ":" +
            std::to_string(relight_max_y) +
            " keyed=" + std::to_string(queue_info.keyed) +
            " in_deque=" + std::to_string(queue_info.in_deque) +
            " priority=" + std::to_string(queue_info.priority) +
            " queue_index=" + std::to_string(queue_info.queue_index) +
            " queue_size=" + std::to_string(queue_info.queue_size) +
            " deferred_far=" + std::to_string(queue_info.deferred_far) +
            " deferred_visible=" + std::to_string(queue_info.deferred_visible) +
            " flow=" + std::to_string(flow_owned) + " inflight=" +
            std::to_string(IsAsyncRelightColumnInFlight(col_xz)));
  }
  // Match RecoverUnlit: light path owns heal — drop StickyRemesh ghost only
  // after an executable relight owner has accepted the work.
  StickyRemeshAfterLight.erase(col_xz);
  TryNotePendingLightBeforeMesh(ground, relight_min_y, relight_max_y,
                                __FUNCTION__);
}

bool UWorld::HasCurrentNoSurfaceProof(glm::ivec3 coord) const
{
  if (!BlockRegistry || !BlockWorld.GetChunkManager().HasChunk(coord))
    return false;
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  const bool allow_reuse = !IsEnterSessionActive();
  const auto &chunks = BlockWorld.GetChunkManager();
  const auto &profile = BlockWorld.GetVerticalProfile();
  const auto read_evidence = [&]() -> UBlockWorld::KnownAirEvidenceVersion
  {
    return WorldKnownAirVersionCallback{const_cast<UWorld *>(this)}();
  };
  struct NoSurfaceFalseCache
  {
    const UWorld *world{nullptr};
    uint64_t geom_rev{0};
    const void *geom_id{nullptr};
    const BlockDefinitionCatalog *catalog{nullptr};
    WorldVerticalProfile profile{};
    std::array<uint64_t, 4> producers{};
    int min_y{0}, max_y{0};
    std::string folder;
    bool valid{false};
    std::unordered_set<glm::ivec3, IVec3Hash> coords;
  };
  static thread_local NoSurfaceFalseCache false_cache;
  const auto evidence = allow_reuse ? read_evidence()
                                    : UBlockWorld::KnownAirEvidenceVersion{};
  const auto key_matches = [&](const UBlockWorld::KnownAirEvidenceVersion &e)
  {
    return false_cache.valid && false_cache.world == this &&
           false_cache.geom_rev == chunks.GetGeometryInputRevision() &&
           false_cache.geom_id == chunks.GetGeometryInputRevisionIdentity().get() &&
           false_cache.catalog == catalog.get() &&
           false_cache.profile.MinY == profile.MinY &&
           false_cache.profile.MaxY == profile.MaxY &&
           false_cache.profile.SeaLevelY == profile.SeaLevelY &&
           false_cache.profile.BedrockTopY == profile.BedrockTopY &&
           false_cache.profile.DatumY == profile.DatumY &&
           false_cache.producers == e.producers &&
           false_cache.min_y == e.min_y && false_cache.max_y == e.max_y &&
           false_cache.folder == e.folder;
  };
  if (allow_reuse)
  {
    if (key_matches(evidence))
    {
      if (false_cache.coords.find(coord) != false_cache.coords.end())
        return false;
    }
    else
    {
      false_cache.coords.clear();
      false_cache.world = this;
      false_cache.geom_rev = chunks.GetGeometryInputRevision();
      false_cache.geom_id = chunks.GetGeometryInputRevisionIdentity().get();
      false_cache.catalog = catalog.get();
      false_cache.profile = profile;
      false_cache.producers = evidence.producers;
      false_cache.min_y = evidence.min_y;
      false_cache.max_y = evidence.max_y;
      false_cache.folder = evidence.folder;
      false_cache.valid = true;
    }
  }
  else
  {
    false_cache.valid = false;
    false_cache.coords.clear();
  }
  const auto found = NoSurfaceCache.find(coord);
  if (allow_reuse && found != NoSurfaceCache.end() &&
      found->second.CanReuseInputs(BlockWorld, catalog, StreamingFrameEpoch))
  {
    const bool ready =
        found->second.proof && found->second.proof->Matches(found->second.inputs);
    if (!ready && key_matches(read_evidence()) &&
        false_cache.coords.size() < NoSurfaceCacheLimit)
      false_cache.coords.insert(coord);
    return ready;
  }

  const auto inputs = BlockWorld.CaptureGeometryRenderInputs(coord, catalog);
  if (!inputs.valid)
    return false;
  if (found != NoSurfaceCache.end() && found->second.inputs.Matches(inputs))
  {
    if (allow_reuse)
      found->second.RememberResidentInputs(BlockWorld, StreamingFrameEpoch);
    const bool ready =
        found->second.proof && found->second.proof->Matches(inputs);
    if (allow_reuse && !ready && key_matches(read_evidence()) &&
        false_cache.coords.size() < NoSurfaceCacheLimit)
      false_cache.coords.insert(coord);
    return ready;
  }
  NoSurfaceCacheEntry entry{inputs, std::nullopt};
  if (allow_reuse)
    entry.RememberResidentInputs(BlockWorld, StreamingFrameEpoch);
  entry.proof = UWorldMeshService::CaptureNoSurface(
      BlockWorld, coord, *BlockRegistry, catalog);
  // Bounded across long flights and world resets. Clearing only drops cached
  // evidence; it cannot make a section ready or preserve stale evidence.
  if (NoSurfaceCache.size() >= NoSurfaceCacheLimit)
    NoSurfaceCache.clear();
  const bool ready = entry.proof && entry.proof->Matches(inputs);
  NoSurfaceCache.insert_or_assign(coord, std::move(entry));
  if (allow_reuse && !ready && key_matches(read_evidence()) &&
      false_cache.coords.size() < NoSurfaceCacheLimit)
    false_cache.coords.insert(coord);
  return ready;
}

bool UWorld::HasCurrentColumnLightCoverage(glm::ivec2 column, int min_y,
                                           int max_y) const
{
  return HasCurrentColumnLightCoverage(column, min_y, max_y, nullptr);
}

bool UWorld::HasCurrentColumnLightCoverage(
    glm::ivec2 column, int min_y, int max_y,
    ColumnLightMaintenanceObservation *observation) const
{
  if (!RequiresLightingLitGate())
    return true;
  min_y = std::max(min_y, ProceduralTemplate.MinHeight);
  max_y = std::min(max_y, ProceduralTemplate.MaxHeight);
  if (max_y < min_y || !BlockRegistry)
    return false;
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  const bool terrain_complete =
      IsTerrainColumnCompleteFast(glm::ivec3(column.x, 0, column.y));
  UBlockWorld::InputStampValidationBatch absence;
  for (int cy = FloorDiv(min_y, CHUNK_SIZE); cy <= FloorDiv(max_y, CHUNK_SIZE);
       ++cy)
  {
    if (observation)
      ++observation->section_checks;
    const glm::ivec3 coord(column.x, cy, column.y);
    if (BlockWorld.GetChunkManager().HasChunk(coord))
    {
      const bool sample_required =
          MeshService &&
          GetRenderDemandStore().HasLightSampleDemand(
              coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
              StreamingFrameEpoch);
      if ((sample_required || !HasCurrentNoSurfaceProof(coord)) &&
          !BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog))
        return false;
    }
    else
    {
      if (!terrain_complete ||
          !BlockWorld.IsKnownAbsentAirChunk(coord, &absence))
        return false;
      if (MeshService &&
          GetRenderDemandStore().HasLightSampleDemand(
              coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
              StreamingFrameEpoch) &&
          !BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog))
        return false;
    }
  }
  return true;
}

bool UWorld::ClearPendingLightBeforeMesh(glm::ivec2 column)
{
  return ClearPendingLightBeforeMesh(column, nullptr);
}

bool UWorld::ClearPendingLightBeforeMesh(
    glm::ivec2 column, ColumnLightMaintenanceObservation *observation)
{
  auto it = PendingLightBeforeMesh.find(column);
  if (it == PendingLightBeforeMesh.end())
    return true;
  const auto completed = it->second.Reconcile(
      [&](int cy)
      {
        return HasCurrentColumnLightCoverage(column, cy * CHUNK_SIZE,
                                             cy * CHUNK_SIZE + CHUNK_SIZE - 1,
                                             observation);
      });
  const auto remaining = it->second.Size();
  if (completed && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    CubatariumLogInfo("RelightAudit",
                      "pending reconcile column=(" + std::to_string(column.x) +
                          "," + std::to_string(column.y) +
                          ") completed_sections=" + std::to_string(completed) +
                          " pending_sections=" + std::to_string(remaining));
  if (remaining)
    return false;
  RetirePendingLightBeforeMesh(column);
  return true;
}

UWorld::PendingLightRanges::iterator UWorld::ErasePendingLightRange(PendingLightRanges::iterator range)
{
  const auto entry = range->second.repair_scan_entry;
  if (PendingLightAfterMeshCursor && *PendingLightAfterMeshCursor == entry)
  {
    auto next = std::next(entry);
    if (next == PendingLightRepairScan.end())
      next = PendingLightRepairScan.begin();
    if (next == entry)
      PendingLightAfterMeshCursor.reset();
    else
      PendingLightAfterMeshCursor = next;
  }
  PendingLightRepairScan.erase(entry);
  return PendingLightBeforeMesh.erase(range);
}

void UWorld::RetirePendingLightBeforeMesh(glm::ivec2 ground_xz)
{
  const auto pending = PendingLightBeforeMesh.find(ground_xz);
  const bool retired = pending != PendingLightBeforeMesh.end();
  if (retired)
    ErasePendingLightRange(pending);
  const bool visual_state_changed = StickyRemeshAfterLight.erase(ground_xz) > 0 || retired;
  if (Persistence)
  {
    Persistence->ClearVisibleFirstMeshRelightIfNotQueued(
        glm::ivec2(ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE));
  }
  if (visual_state_changed)
  {
    NoteUnfinishedColumnDirty(ground_xz);
  }
}

void UWorld::NoteVisibleFirstMeshRelightBand(glm::ivec2 chunk_xz, int min_y,
                                             int max_y)
{
  if (!Persistence || max_y < min_y)
  {
    return;
  }
  Persistence->NoteVisibleFirstMeshRelight(
      glm::ivec2(chunk_xz.x * CHUNK_SIZE, chunk_xz.y * CHUNK_SIZE), min_y,
      max_y);
}

int UWorld::ReconcilePendingLightUnderPressure(int soft_cap)
{
  if (soft_cap <= 0 || !BlockRegistry || !RequiresLightingLitGate())
    return 0;
  return ReconcilePendingLightRanges(static_cast<std::size_t>(soft_cap),
                                     /*max_admissions=*/0);
}

int UWorld::TrimFarRelightFifoFarthest(glm::ivec3 focus_ground_horiz,
                                       int soft_cap)
{
  if (!Persistence)
  {
    return 0;
  }
  const int fifo_n = Persistence->GetPendingTerrainColumnRelightCount();
  const int completed_n = static_cast<int>(GetRelightCompletedSize());
  const int protect =
      RelightFifoEffectiveTrimProtectHoriz(fifo_n, soft_cap, completed_n);
  const int dropped = Persistence->TrimFarRelightFifoFarthest(
      focus_ground_horiz, soft_cap, protect);
  const int overflow = Persistence->TakeRelightFifoOverflowDropped();
  const int saved = Persistence->TakeRelightFifoPinSaved();
  const int protect_block = Persistence->TakeRelightFifoProtectBlock();
  PhysicsTelemetryData.RelightFifoDropN += overflow;
  PhysicsTelemetryData.RelightFifoOverflowDropN += overflow;
  PhysicsTelemetryData.RelightFifoPinSavedN += saved;
  PhysicsTelemetryData.RelightFifoProtectBlockN += protect_block;
  PhysicsTelemetryData.RelightFifoDropped +=
      static_cast<uint64_t>(std::max(0, overflow));
  PhysicsTelemetryData.RelightFifoOverflowDroppedTotal +=
      static_cast<uint64_t>(std::max(0, overflow));
  return dropped;
}

bool UWorld::IsPendingLightBeforeMesh(glm::ivec2 ground_xz) const
{
  return PendingLightBeforeMesh.find(ground_xz) != PendingLightBeforeMesh.end();
}

bool UWorld::IsPendingLightBeforeMeshSlice(glm::ivec3 chunk_coord) const
{
  const auto pending =
      PendingLightBeforeMesh.find(glm::ivec2(chunk_coord.x, chunk_coord.z));
  if (pending == PendingLightBeforeMesh.end())
  {
    return false;
  }
  const bool overlaps_pending_band = pending->second.Contains(chunk_coord.y);
  if (!overlaps_pending_band)
  {
    return false;
  }
  // The pending map is column-scoped for queue ownership and closeout, but a
  // settled slice in a wider band can mesh independently. If its light field
  // changes, the settlement proof becomes stale and this gate closes again.
  return !HasCurrentChunkSliceLightSettlement(chunk_coord);
}

void UWorld::NoteChunkSliceLightCalculationSettled(glm::ivec3 chunk_coord)
{
  if (!MeshService)
  {
    return;
  }
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return;
  }
  if (RequiresLightingLitGate() &&
      !BlockWorld.HasCompleteLightSamplingCalculation(
          chunk_coord, BlockRegistry
                           ? BlockRegistry->GetDefinitionsCatalogSnapshot()
                           : nullptr))
  {
    GetRenderDemandStore().InvalidateLightCalculationSettlement(
        chunk_coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
        chunk->GetIncarnation());
    NotePendingLightBeforeMesh(
        {chunk_coord.x, 0, chunk_coord.z}, chunk_coord.y * CHUNK_SIZE,
        chunk_coord.y * CHUNK_SIZE + CHUNK_SIZE - 1, "unsettled_install");
    return;
  }
  GetRenderDemandStore().NoteLightCalculationSettled(
      chunk_coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(),
      chunk->GetBlockIdRevision());
  MeshService->GetCache().NotifyGeometryLightReady(chunk_coord);
}

bool UWorld::HasCurrentChunkSliceLightSettlement(glm::ivec3 chunk_coord) const
{
  return MeshService && ChunkSliceHasCurrentLightSettlement(*this, chunk_coord);
}

bool UWorld::HasCurrentOccludedSlicePublication(glm::ivec3 coord) const
{
  return MeshService && BlockRegistry &&
         CurrentOccludedSliceReadyForWarmup(*this, coord);
}

void UWorld::SetColumnEmergeState(glm::ivec3 ground, ColumnEmergeState state)
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  const ColumnEmergeState current = GetColumnEmergeState(ground);
  // Exclusive store: Denied is illegal regression; LitReady-after-Meshing is
  // Noop.
  const ColumnEmergeBumpResult bump =
      TryAcquireColumnEmergeBump(current, state);
  if (bump == ColumnEmergeBumpResult::Denied)
  {
    ++PhysicsTelemetryData.ColumnBumpDenied;
    return;
  }
  if (bump == ColumnEmergeBumpResult::Noop)
  {
    return;
  }
  const glm::ivec2 ground_xz(ground.x, ground.z);
  // All fallible preparation precedes the authoritative state/telemetry
  // change. An empty staged record cannot turn the identical retry into Noop.
  const auto origin=MakeColumnRecordBirthProducer(ColumnRecordProducerKind::WorldEmerge,
      &ground,ground,static_cast<uint64_t>(state),1);
  ColumnRecords.PrepareEmerge(ground_xz, state, origin); // Actual World Emerge producer before node allocation.
  NoteUnfinishedColumnDirty(ground_xz);
  const auto [entry, inserted] = ColumnEmergeStates.try_emplace(ground_xz, state);
  if (!inserted)
  {
    AdjustColumnEmergeTelemetryCount(entry->second, -1);
    entry->second = state;
  }
  AdjustColumnEmergeTelemetryCount(state, 1);
  // Phase 2 dual-write: ColumnRecord mirrors emerge SoT.
  ColumnRecords.SetEmerge(glm::ivec2(ground.x, ground.z), state, origin);
  if (state == ColumnEmergeState::RenderReady)
  {
    ColumnRecords.GetOrCreate(glm::ivec2(ground.x, ground.z),MakeColumnRecordBirthProducer(
        ColumnRecordProducerKind::WorldRenderReady,&ground,ground,static_cast<uint64_t>(state),1)).inflight_job = 0;
  }
}

void UWorld::MaintainChunkRenderDemandStore()
{
  MaintainChunkRenderDemandStore(VisualObligationNowMs());
}

void UWorld::AdjustColumnEmergeTelemetryCount(ColumnEmergeState state,
                                              int delta)
{
  switch (state)
  {
  case ColumnEmergeState::Lighting:
    ColumnLightingTelemetryN += delta;
    break;
  case ColumnEmergeState::Meshing:
    ColumnMeshingTelemetryN += delta;
    break;
  case ColumnEmergeState::RenderReady:
    ColumnRenderReadyTelemetryN += delta;
    break;
  default:
    break;
  }
}

void UWorld::MaintainChunkRenderDemandStore(double now_ms)
{
  if (!kChunkDemandShadow())
  {
    return;
  }
  const auto maintenance_t0 = std::chrono::high_resolution_clock::now();
  // ReconcileMaintenance visits at most 128 records and performs the orphan
  // cancellation while it walks them. Avoid a second full-map orphan scan.
  const auto maintenance = GetRenderDemandStore().ReconcileMaintenance(
      /*max_n=*/128, now_ms);
  // A cancelled/reminted attempt leaves a live desire without an admission
  // owner: its Dirty entry was lost, so no producer reaches NoteDemand and
  // the record freezes (PERF-0.30 witness: des_g climbing, pub_g stuck,
  // queues empty). Hand the coord back to the mesh pipeline; the normal
  // admission re-mints the demand while enqueueing real work. Cooldown per
  // coord: a build that cannot complete (deferred/stale-input) must not
  // turn the reclaim into an orphan-cancel dirty loop (stop dirty churn).
  if (MeshService && !maintenance.reclaim_coords.empty())
  {
    auto &reclaim_state = GetDiagnosticState().DemandReclaimStates;
    if (reclaim_state.size() > 256)
    {
      reclaim_state.clear();
    }
    for (const glm::ivec3 &coord : maintenance.reclaim_coords)
    {
      const glm::ivec2 col(coord.x, coord.z);
      DemandReclaimState &state = reclaim_state[col];
      if (now_ms - state.LastMs < 2000.0)
      {
        continue;
      }
      // Do not fight an intentional deferral: re-dirtying a withheld chunk
      // recreates the orphan the reconcile just cancelled (stop dirty churn).
      if (!MayMeshColumn(glm::ivec3(coord.x, 0, coord.z),
                         /*underfeet_preview=*/false) ||
          MeshService->GetCache().IsRemeshDeferred(coord))
      {
        continue;
      }
      // Break the reclaim cycle: if consecutive reclaims produced no
      // publication (the scheduler declines the chunk — rim diet, face-debt
      // repair ownership), stop re-dirtying it. Every reclaim-dirty bumps
      // the mesh revision and advances the demand target with no build, so
      // the cycle des_g→orphan→cancel→reclaim was pure churn (PERF-0.30
      // cycle_trace: des_g 12→18, pub_g=3, no attempts between bumps). The
      // counter resets once the demand publishes.
      if (const ChunkRenderDemandRecord *rec =
              GetRenderDemandStore().Find(coord))
      {
        if (rec->published_geom_rev >= rec->desired_geom_rev &&
            rec->published_light_rev >= rec->desired_light_rev)
        {
          state.Fruitless = 0;
        }
      }
      if (state.Fruitless >= 2)
      {
        state.LastMs = now_ms;
        // Break the cycle honestly: the desire target climbed only through
        // queue-operation bumps with no build and no content change. Rebase
        // it to the published truth; the stale-light/halo scans re-raise a
        // real demand when the mesh is genuinely stale.
        GetRenderDemandStore().RebaseDesiredToPublished(coord);
        continue;
      }
      state.LastMs = now_ms;
      const bool published_before = [this, &coord]()
      {
        const ChunkRenderDemandRecord *rec = GetRenderDemandStore().Find(coord);
        return rec && rec->published_geom_rev >= rec->desired_geom_rev &&
               rec->published_light_rev >= rec->desired_light_rev;
      }();
      const bool needs_first_mesh = !MeshService->HasDrawableGreedyMesh(coord);
      const bool fully_dark_drawable =
          !needs_first_mesh &&
          MeshService->GetCache().ChunkHasFullyDarkFace(coord);
      if (needs_first_mesh || fully_dark_drawable)
      {
        MeshService->GetCache().MarkDirtyPriority(coord);
      }
      else
      {
        MeshService->GetCache().MarkDirty(coord);
      }
      if (!published_before)
      {
        ++state.Fruitless;
      }
      ++PhysicsTelemetryData.ChunkDemandReclaimDirtyN;
    }
  }
  PhysicsTelemetryData.ChunkDemandMaintenanceMs +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - maintenance_t0)
          .count();
}

void UWorld::SampleColumnEmergeStageTelemetry()
{
  const double now_ms = VisualObligationNowMs();
  // Demand-store upkeep is owned by TickAsyncChunkSystems each frame. Keep
  // this post-emerge sample limited to the rate-limited diagnostic census.
  PhysicsTelemetryData.ColumnEmergeStageSampleAgeMs =
      LastColumnEmergeTelemetrySampleMs > 0.0
          ? std::max(0.0, now_ms - LastColumnEmergeTelemetrySampleMs)
          : 0.0;
  constexpr double kSampleIntervalMs = 250.0;
  if (NextColumnEmergeTelemetrySampleMs > now_ms)
  {
    return;
  }
  NextColumnEmergeTelemetrySampleMs = now_ms + kSampleIntervalMs;
  LastColumnEmergeTelemetrySampleMs = now_ms;
  PhysicsTelemetryData.ColumnEmergeStageSampleAgeMs = 0.0;
  ++PhysicsTelemetryData.ColumnEmergeStageSampleCount;
  const auto sample_t0 = std::chrono::high_resolution_clock::now();
  PhysicsTelemetryData.ColumnLightingN = ColumnLightingTelemetryN;
  PhysicsTelemetryData.ColumnMeshingN = ColumnMeshingTelemetryN;
  PhysicsTelemetryData.ColumnRenderReadyN = ColumnRenderReadyTelemetryN;

  // Focus-ring job graph census (distinct from emerge FSM above).
  const glm::ivec3 focus = GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus);
  const glm::ivec3 focus_ground(focus_chunk.x, 0, focus_chunk.z);
  int job_pl = 0;
  int job_mesh = 0;
  int job_gpu = 0;
  int job_ready = 0;
  auto stage_t0 = std::chrono::high_resolution_clock::now();
  GetColumnFlowExecutor().CountFocusRingJobStages(focus_ground, 4, job_pl,
                                                  job_mesh, job_gpu, job_ready);
  PhysicsTelemetryData.ColumnEmergeFocusJobsMs +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - stage_t0)
          .count();
  PhysicsTelemetryData.ColumnJobPendingLightN = job_pl;
  PhysicsTelemetryData.ColumnJobMeshingN = job_mesh;
  PhysicsTelemetryData.ColumnJobGpuPendingN = job_gpu;
  PhysicsTelemetryData.ColumnJobRenderReadyN = job_ready;
  {
    stage_t0 = std::chrono::high_resolution_clock::now();
    const uint64_t shadow_n = UColumnRecordCoordinator::ShadowMismatchCount();
    PhysicsTelemetryData.ColumnRecordShadowMismatchN =
        shadow_n > static_cast<uint64_t>(INT_MAX) ? INT_MAX
                                                  : static_cast<int>(shadow_n);
    PhysicsTelemetryData.ColumnRecordShadowStageDisagreeN =
        UColumnRecordCoordinator::ShadowStageDisagreeFocusN();
    const auto &shadow = GetDiagnosticState().VisualObligationShadow;
    PhysicsTelemetryData.VisualObligationShadowSampleN = shadow.samples;
    PhysicsTelemetryData.VisualObligationShadowMismatchN =
        shadow.draw_mismatches;
    PhysicsTelemetryData.ColumnEmergeShadowCensusMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - stage_t0)
            .count();
  }
  {
    stage_t0 = std::chrono::high_resolution_clock::now();
    if (kChunkDemandShadow())
    {
      const auto br = GetRenderDemandStore().CountUnsatisfiedBreakdown();
      PhysicsTelemetryData.DemandUnsatGeom = br.geom;
      PhysicsTelemetryData.DemandUnsatLight = br.light;
      PhysicsTelemetryData.DemandUnsatFace = br.face;
      PhysicsTelemetryData.DemandUnsatCoverage = br.coverage;
      PhysicsTelemetryData.DemandUnsatRetain = br.retain;
    }
    PhysicsTelemetryData.ColumnEmergeDemandBreakdownMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - stage_t0)
            .count();
    stage_t0 = std::chrono::high_resolution_clock::now();
    // The scoped StopConverged consults world state (chunk lookup, column
    // mesh admissibility) per open record — throttle the recompute to 4 Hz
    // and cache the indicator between samples (PERF-0.30: per-frame lambda
    // calls over ~400 open records cost visible main-thread time).
    static double s_last_scoped_converge_ms = 0.0;
    static int s_cached_scoped_converged = 0;
    if (s_last_scoped_converge_ms <= 0.0 ||
        now_ms - s_last_scoped_converge_ms >= 250.0)
    {
      s_last_scoped_converge_ms = now_ms;
      s_cached_scoped_converged =
          GetRenderDemandStore().StopConverged(
              now_ms,
              [this](const glm::ivec3 &peer_coord)
              {
                return BlockWorld.GetChunkManager().GetChunk(peer_coord) !=
                       nullptr;
              },
              [this](const glm::ivec3 &coord)
              {
                // Withheld by column policy, parked in the schedule diet's
                // deferred ring, or simply outside the diet's focus radius:
                // the requeue/defer rotation moves coords in and out of the
                // ring every tick, so only the focus-radius rule is stable.
                // Demand records for such chunks park instead of blocking
                // stop convergence; motion re-enters them via the frontier.
                return !MayMeshColumn(glm::ivec3(coord.x, 0, coord.z),
                                      /*underfeet_preview=*/false) ||
                       MeshService->GetCache().IsRemeshDeferred(coord) ||
                       MeshService->GetCache().IsOutsideScheduleFocus(coord);
              })
              ? 1
              : 0;
    }
    PhysicsTelemetryData.DemandStopConverged = s_cached_scoped_converged;
    PhysicsTelemetryData.ColumnEmergeDemandStopMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - stage_t0)
            .count();
  }
  PhysicsTelemetryData.ColumnEmergeStageSampleMs +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - sample_t0)
          .count();
}

ColumnEmergeState UWorld::GetColumnEmergeState(glm::ivec3 ground) const
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  // Map remains bump SoT; ColumnRecord mirrors (SetDesired must not win Empty).
  const auto it = ColumnEmergeStates.find(glm::ivec2(ground.x, ground.z));
  if (it != ColumnEmergeStates.end())
  {
    return it->second;
  }
  if (const ColumnRecord *rec =
          ColumnRecords.Find(glm::ivec2(ground.x, ground.z)))
  {
    return rec->emerge;
  }
  return ColumnEmergeState::Empty;
}

void UWorld::ClearColumnEmergeState(glm::ivec2 ground_xz)
{
  const auto it = ColumnEmergeStates.find(ground_xz);
  if (it != ColumnEmergeStates.end())
  {
    AdjustColumnEmergeTelemetryCount(it->second, -1);
    ColumnEmergeStates.erase(it);
  }
  ColumnRecords.Erase(ground_xz);
}

bool UWorld::IsColumnLitReady(glm::ivec3 ground) const
{
  return IsColumnLitReady(ground, nullptr);
}

bool UWorld::IsColumnLitReady(
    glm::ivec3 ground, ColumnLightMaintenanceObservation *observation) const
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  if (IsPendingLightBeforeMesh(glm::ivec2(ground.x, ground.z)))
    return false;
  // Scheduling labels are not a second completion authority. Aggregate the
  // current section calculation/no-surface/known-AIR proofs instead; geometry
  // mutation or incarnation replacement closes this gate immediately.
  return HasCurrentColumnLightCoverage({ground.x, ground.z},
      ProceduralTemplate.MinHeight, ProceduralTemplate.MaxHeight, observation);
}

bool UWorld::IsColumnVisualReadyForRing(glm::ivec3 ground) const
{
  // V5 visual/keep SLA — NOT terrain RingPrerequisitesMet (voxels-only).
  // Keep ring: best-effort once first-light gate is passed.
  if (!IsColumnLitReady(ground))
  {
    return false;
  }
  // Strict ring: only while stopped (TimeSinceMotionSec>0) for first 8s.
  // Moving keeps TimeSinceMotionSec==0 — must NOT treat that as strict
  // (was forcing RenderReady scans on every ring-gate column → hang).
  const glm::ivec3 focus_ground =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int cheb = std::max(std::abs(ground.x - focus_ground.x),
                            std::abs(ground.z - focus_ground.z));
  const bool in_strict_focus_ring = cheb <= GetStreamingFocusRadius();
  const double since_stop = GetTimeSinceMotionSec();
  const bool strict_window = since_stop > 0.0 && since_stop <= 8.0;
  if (in_strict_focus_ring && strict_window)
  {
    return IsColumnRenderReady(ground);
  }
  return true;
}

void UWorld::UpdateMotionState(float speed, float dt_sec)
{
  LastMovementSpeed = speed;
  const float stop_threshold =
      std::max(0.01f, ProceduralTemplate.MovementPrefetchThreshold * 0.5f);
  if (speed <= stop_threshold)
  {
    TimeSinceMotionSec =
        std::min(30.0, TimeSinceMotionSec + std::max(0.0f, dt_sec));
  }
  else
  {
    TimeSinceMotionSec = 0.0;
  }
}

bool UWorld::HasCurrentChunkSlicePublication(glm::ivec3 coord) const
{
  if (!MeshService || !BlockRegistry)
    return false;
  const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
  if (!chunk)
    return false;
  if (chunk->IsAirOnly() || HasCurrentNoSurfaceProof(coord))
    return !MeshService->GetCache().HasPublishedSectionDraw(coord);
  return CurrentSlicePublicationReadyForWarmup(*this, coord);
}

bool UWorld::IsColumnRenderReady(glm::ivec3 ground) const
{
  return MeshService && BlockRegistry && GetColumnReadiness(ground).render;
}

UWorld::ColumnReadiness UWorld::GetColumnReadiness(glm::ivec3 ground) const
{
  ground.y = 0;
  const bool lit = IsColumnLitReady(ground);
  if (!lit || !MeshService || !BlockRegistry || !IsTerrainColumnCompleteFast(ground))
    return {lit, false};
  UBlockWorld::InputStampValidationBatch absence;
  const int min_cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = min_cy; cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(ground.x, cy, ground.z);
    const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    if (!chunk)
    {
      if (!BlockWorld.IsKnownAbsentAirChunk(coord, &absence))
        return {lit, false};
      continue;
    }
    if (!HasCurrentChunkSlicePublication(coord))
      return {lit, false};
  }
  return {lit, true};
}

void UWorld::InvalidateChunkSliceRenderReadyMemo() const
{
  SliceReadyMemoEpoch = UINT64_MAX;
  SliceReadyMemo.clear();
}

bool UWorld::ShouldDrawProvisionalLightPreview(glm::ivec3 chunk_coord) const
{
  if (!MeshService)
  {
    return false;
  }

  const UChunkMeshCache &cache = MeshService->GetCache();
  const glm::ivec2 column(chunk_coord.x, chunk_coord.z);
  if (!cache.HasDrawableGreedyMesh(chunk_coord))
  {
    return false;
  }
  if (cache.HasProvisionalLightPreview(chunk_coord))
  {
    return true;
  }

  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  const ChunkRenderDemandRecord *demand =
      GetRenderDemandStore().Find(chunk_coord);
  const bool demand_identity_current =
      demand && chunk &&
      demand->world_epoch == cache.GetCaptureStore().WorldEpoch() &&
      demand->incarnation == chunk->GetIncarnation();
  const uint64_t field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
  const MeshPublishRevs published = cache.GetMeshPublishRevs(chunk_coord);
  const auto meshed = cache.GetMeshedLightRevision(chunk_coord);
  const bool stale = chunk && (published.light_rev < field_light_rev ||
                               meshed < field_light_rev);
  const bool revisions_match =
      (!demand || (demand_identity_current &&
                   demand->desired_light_rev <= demand->published_light_rev)) &&
      published.light_rev == field_light_rev && meshed == field_light_rev;
  // A stale drawable still needs the ambient fallback once its field settles.
  // Mixed meshes with a dark face also require the repair policy below.
  return NeedsDynamicLightPreview(
      stale, cache.ChunkHasFullyDarkFace(chunk_coord), revisions_match,
      [&] { return HasCurrentChunkSliceLightSettlement(chunk_coord); },
      [&](bool field_settled_current)
      {
        const bool demand_owns_light_repair =
            demand_identity_current && demand->has_active_attempt &&
            demand->desired_light_rev > demand->published_light_rev;
        bool deferred_relight_owned = false;
        if (Persistence)
        {
          const auto queue =
              Persistence->GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
          deferred_relight_owned = queue.deferred_far || queue.deferred_visible;
        }
        const bool relight_owned = IsTerrainColumnRelightQueued(column) ||
                                   deferred_relight_owned ||
                                   IsAsyncRelightColumnInFlight(column) ||
                                   GetColumnFlowExecutor().HasRepairTicket(column);
        const bool mesh_repair_owned =
            cache.IsChunkMeshDirty(chunk_coord) ||
            cache.HasInflightMeshBuild(chunk_coord) ||
            cache.IsRemeshAfterApplyPending(chunk_coord) ||
            cache.IsPendingGpuApply(chunk_coord) ||
            cache.IsPendingGpuQueued(chunk_coord) ||
            cache.IsPendingGpuKickedOrDispatched(chunk_coord) ||
            cache.IsGpuExtractInFlight(chunk_coord);

        static const bool old_preview_policy =
            std::getenv("CUBA_PREVIEW_OLD_POLICY") != nullptr;
        return DarkFaceNeedsPreview(field_settled_current, IsPendingLightBeforeMesh(column),
                                    demand_owns_light_repair, relight_owned,
                                    mesh_repair_owned, old_preview_policy);
      });
}

bool UWorld::IsChunkSliceRenderReady(glm::ivec3 chunk_coord) const
{
  // NoDraw is separate from light-ready. Suppress any predecessor geometry
  // before the frame memo; a new proof must also hide an old surface mesh.
  if (HasCurrentNoSurfaceProof(chunk_coord))
    return false;

  if (!MeshService)
  {
    return false;
  }
  // Loading does not advance StreamingFrameEpoch. A rejected early sample
  // must not outlive light/mesh publications during the entire enter warmup.
  // The solver's authoritative input-revision memo remains available.
  const bool memo_allowed = !IsEnterSessionActive();
  if (SliceReadyMemoEpoch != StreamingFrameEpoch)
  {
    SliceReadyMemoEpoch = StreamingFrameEpoch;
    SliceReadyMemo.clear();
  }
  if (memo_allowed)
  {
    const auto it = SliceReadyMemo.find(chunk_coord);
    if (it != SliceReadyMemo.end())
    {
      return it->second;
    }
  }
  auto memo = [&](bool ready, bool provisional_preview = false) -> bool
  {
    bool shadow_ready = ready;
    if (VisualObligationShadowEnabled() || VisualObligationCutoverEnabled())
    {
      using cutum::ClassifyVisualObligation;
      using cutum::VisualObligationAllowsDraw;
      auto &shadow = GetDiagnosticState().VisualObligationShadow;
      ++shadow.samples;

      const UChunkMeshCache &cache = MeshService->GetCache();
      const bool has_lit_drawable =
          MeshService->ChunkHasLitDrawableFace(chunk_coord);
      const bool has_greedy_mesh =
          MeshService->HasMeshSatisfyingColumnReady(chunk_coord);
      const bool fully_dark =
          cache.ChunkHasFullyDarkFace(chunk_coord) && !has_lit_drawable;
      const bool stale = fully_dark && MeshService->ChunkHasStaleDarkFaces(
                                           chunk_coord, BlockWorld);
      const glm::ivec2 col_xz(chunk_coord.x, chunk_coord.z);
      const ColumnRecord *column = ColumnRecords.Find(col_xz);
      const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(chunk_coord);
      const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
      const bool air_only = chunk && chunk->IsAirOnly();
      const uint64_t field_light_rev =
          chunk ? chunk->GetLightFieldRevision() : 0;
      const MeshPublishRevs published = cache.GetMeshPublishRevs(chunk_coord);
      const uint64_t meshed_light_rev =
          cache.GetMeshedLightRevision(chunk_coord);
      const bool settled_light_current =
          ChunkSliceHasCurrentLightSettlement(*this, chunk_coord);
      const bool demand_light_current =
          !demand || (chunk && demand->incarnation == chunk->GetIncarnation() &&
                      demand->desired_light_rev <= demand->published_light_rev);
      const bool dark_image_current = CurrentDarkSliceImageMayDraw(
          fully_dark, settled_light_current, stale, demand_light_current,
          field_light_rev, published.light_rev, meshed_light_rev);
      // Revision equality at zero is not proof that this slice was lit. A
      // dark image needs the same per-slice settlement and publication checks
      // as the renderer before the shadow policy may classify it as legal.
      const bool light_unsatisfied =
          (demand && demand->desired_light_rev > demand->published_light_rev) ||
          (fully_dark && !dark_image_current);
      const bool geom_unsatisfied =
          (demand && demand->desired_geom_rev > demand->published_geom_rev) ||
          (!has_greedy_mesh && !air_only);
      if (provisional_preview)
      {
        // This mesh is explicitly marked and shader-lit with an ambient
        // fallback. It remains a presentation preview, not a settled image.
        shadow_ready = ready;
      }
      else
      {
        const VisualObligation shadow_obligation = ClassifyVisualObligation(
            has_lit_drawable || air_only, fully_dark,
            stale || light_unsatisfied,
            EnterVisualGateCtrl.WasOpenSkyApplied(col_xz),
            column && column->legal_dark_settled && dark_image_current,
            cache.IsSoftDeferHeld(chunk_coord), geom_unsatisfied);
        shadow_ready = VisualObligationAllowsDraw(shadow_obligation);
      }
      if (shadow_ready != ready)
      {
        ++shadow.draw_mismatches;
      }
    }
    bool final_ready = ready;
    if (VisualObligationCutoverEnabled())
    {
      const glm::ivec3 focus_chunk =
          UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
      const int horiz = std::max(std::abs(chunk_coord.x - focus_chunk.x),
                                 std::abs(chunk_coord.z - focus_chunk.z));
      if (horiz <= GetStreamingFocusRadius())
      {
        final_ready = shadow_ready;
      }
    }
    if (memo_allowed)
      SliceReadyMemo.emplace(chunk_coord, final_ready);
    return final_ready;
  };
  const UChunkMeshCache &mesh_cache = MeshService->GetCache();
  // When visual-obligation shadow/cutover is inactive, provisional preview and
  // lit live GPU draw both return memo(true); check the cheap single-cache
  // live-lit path before the multi-lookup preview debounce query.
  if (!VisualObligationShadowEnabled() && !VisualObligationCutoverEnabled() &&
      mesh_cache.HasLiveGpuDraw(chunk_coord) &&
      !mesh_cache.ChunkHasFullyDarkFace(chunk_coord))
  {
    return memo(true);
  }
  if (ShouldDrawProvisionalLightPreview(chunk_coord))
  {
    return memo(true, /*provisional_preview=*/true);
  }
  // P0 sticky: live lit GPU always draws until a lit replacement binds —
  // must win even when CPU SoftDefer/empty left Satisfying false.
  if (mesh_cache.HasLiveGpuDraw(chunk_coord) &&
      !mesh_cache.ChunkHasFullyDarkFace(chunk_coord))
  {
    return memo(true);
  }
  // ColdFix P3: keep live lit GPU opaque. FullyDark live plugs do not keep
  // (prior-lit hold / zero-in-frame) — fall through to Satisfying hide.
  if (MeshService->GetCache().HasLiveGpuDraw(chunk_coord))
  {
    const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
    const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus_block);
    const int horiz = std::max(std::abs(chunk_coord.x - focus_chunk.x),
                               std::abs(chunk_coord.z - focus_chunk.z));
    const bool live_fd =
        MeshService->GetCache().ChunkHasFullyDarkFace(chunk_coord);
    if (ShouldKeepLiveGpuOpaqueDespiteFullyDark(
            true, horiz, /*has_repair_progress=*/false,
            RelightFifoTrimProtectHoriz(), live_fd))
    {
      return memo(true);
    }
  }
  if (MeshService->HasMeshSatisfyingColumnReady(chunk_coord))
  {
    const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
    const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus_block);
    const int horiz = std::max(std::abs(chunk_coord.x - focus_chunk.x),
                               std::abs(chunk_coord.z - focus_chunk.z));
    const glm::ivec2 col_xz(chunk_coord.x, chunk_coord.z);
    const bool pending = IsPendingLightBeforeMesh(col_xz);
    // ColdPL F4: underfeet keep drawing during pending_light remesh window.
    if (horiz <= 1 && pending &&
        (MeshService->GetCache().HasLiveGpuDraw(chunk_coord) ||
         MeshService->IsPendingGpuApply(chunk_coord) ||
         MeshService->HasInflightMeshBuild(chunk_coord)))
    {
      return memo(true);
    }
    // A40 / A31-03: FullyDark classes are mutually exclusive —
    // LightStale (repair owed) ≠ LegalDarkSettled (draw OK) ≠ GeometryMissing.
    // FD census alone is never eternal hide without a live repair ticket.
    const bool fully_dark =
        MeshService->GetCache().ChunkHasFullyDarkFace(chunk_coord) &&
        !MeshService->ChunkHasLitDrawableFace(chunk_coord);
    if (fully_dark)
    {
      const bool lit_drawable = false;
      const bool keep_prior_lit_gpu = false;
      if (!ShouldPublishMeshToDraw(lit_drawable, keep_prior_lit_gpu,
                                   /*unlit_preview=*/false))
      {
        const bool stale =
            MeshService->ChunkHasStaleDarkFaces(chunk_coord, BlockWorld);
        const UChunk *slice_chunk =
            BlockWorld.GetChunkManager().GetChunk(chunk_coord);
        const uint64_t field_light_rev =
            slice_chunk ? slice_chunk->GetLightFieldRevision() : 0;
        const MeshPublishRevs published_revs =
            MeshService->GetCache().GetMeshPublishRevs(chunk_coord);
        const uint64_t meshed_light_rev =
            MeshService->GetCache().GetMeshedLightRevision(chunk_coord);
        const ChunkRenderDemandRecord *slice_demand =
            GetRenderDemandStore().Find(chunk_coord);
        const bool demand_light_current =
            !slice_demand ||
            (slice_chunk &&
             slice_demand->incarnation == slice_chunk->GetIncarnation() &&
             slice_demand->desired_light_rev <=
                 slice_demand->published_light_rev);
        // Keep an existing dark image visible when this slice's light data is
        // settled and its mesh still matches that data. Column-wide geometry
        // or relight work can belong to another Y slice; hiding this drawable
        // while that work runs turns retained meshes into visible holes.
        // If lighting changes, the stale-dark witness closes the gate until a
        // matching replacement is published.
        const bool slice_light_settled =
            ChunkSliceHasCurrentLightSettlement(*this, chunk_coord);
        const bool current_dark_image = CurrentDarkSliceImageMayDraw(
            fully_dark, slice_light_settled, stale, demand_light_current,
            field_light_rev, published_revs.light_rev, meshed_light_rev);
        if (current_dark_image)
        {
          return memo(true);
        }
        // A column-level LegalDark/OpenSky stamp can describe another Y slice.
        // Fully dark geometry is drawable only after this exact chunk slice
        // has a validated light calculation and a matching published lightmap.
        return memo(false);
      }
    }
    return memo(true);
  }
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return memo(false);
  }
  // Perf-root P2: O(1) air-only flag — no 4096-voxel scan on draw path.
  return memo(chunk->IsAirOnly());
}

ColumnRenderableState
UWorld::GetColumnRenderableState(glm::ivec2 ground_xz) const
{
  ColumnRenderableState out;
  if (!MeshService)
  {
    out.reason = ColumnRenderableState::BlockReason::NotLoaded;
    return out;
  }
  const glm::ivec3 ground(ground_xz.x, 0, ground_xz.y);
  out.stage = GetColumnEmergeState(ground);
  // Live ColumnFlow Contains OR sticky OR real Dirty/Inflight/PendingLight.
  out.has_repair_ticket = GetColumnFlowExecutor().HasRepairTicket(ground_xz) ||
                          IsColumnStickyRemesh(ground_xz) ||
                          ColumnHasRepairProgress(ground_xz);

  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus_block);
  const int horiz_from_focus = std::max(std::abs(ground.x - focus_chunk.x),
                                        std::abs(ground.z - focus_chunk.z));
  int band_min =
      std::max(ProceduralTemplate.MinHeight, focus_block.y - CHUNK_SIZE);
  int band_max =
      std::min(ProceduralTemplate.MaxHeight, focus_block.y + CHUNK_SIZE * 2);
  if (ProceduralTemplate.FillWater)
  {
    const int sea = ProceduralTemplate.SeaLevel;
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(
        band_max, std::min(ProceduralTemplate.MaxHeight, sea + CHUNK_SIZE * 2));
  }
  // Underfeet: full column — camera±1 band alone falsely reports NotLoaded(6)
  // when surface mesh sits below the player band (manual 201626).
  int cy0 = std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                     FloorDiv(band_min, CHUNK_SIZE));
  int cy1 = std::min(max_cy, FloorDiv(band_max, CHUNK_SIZE));
  if (horiz_from_focus <= 1)
  {
    const bool moving =
        LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold;
    const bool visual_holes = PhysicsTelemetryData.NearMeshRepairPressure > 0;
    const bool pending_uf = IsPendingLightBeforeMesh(ground_xz);
    const int mh = PhysicsTelemetryData.MissHoriz;
    const bool safety_full = visual_holes || pending_uf || (mh >= 0 && mh <= 2);
    // I10-F2: cruise clear uses camera band only; safety paths keep full
    // column.
    if (!moving || safety_full)
    {
      cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
      cy1 = max_cy;
    }
  }

  if (IsPendingLightBeforeMesh(ground_xz))
  {
    bool saw_drawable = false;
    bool saw_gpu_inflight = false;
    bool saw_missing_solid = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(ground.x, cy, ground.z);
      // SoT draw_ok: drawable / GpuPacked / queued GPU. Empty SoftDefer
      // placeholders (HasGreedy, !Drawable) must not look ready (manual
      // 101824).
      if (MeshService->HasMeshSatisfyingColumnReady(coord))
      {
        saw_drawable = true;
        continue;
      }
      if (MeshService->IsPendingGpuApply(coord) ||
          MeshService->IsGpuExtractInFlight(coord))
      {
        saw_gpu_inflight = true;
        continue;
      }
      const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
      if (chunk && !chunk->IsAirOnly() &&
          !MeshService->HasDrawableGreedyMesh(coord))
      {
        // PendingLightBeforeMesh is column-wide, but FirstMesh is per slice.
        // A ready sibling must not hide a resident solid slice that has no
        // drawable and no GPU owner; the column then stays in unfinished_keys
        // so the slice admission pass can mint its own demand.
        saw_missing_solid = true;
      }
    }
    if (saw_missing_solid)
    {
      out.draw_ok = saw_drawable || saw_gpu_inflight;
      out.reason = ColumnRenderableState::BlockReason::MissingMesh;
      return out;
    }
    if (saw_drawable)
    {
      out.draw_ok = true;
      out.reason = ColumnRenderableState::BlockReason::None;
      return out;
    }
    if (saw_gpu_inflight)
    {
      out.draw_ok = true;
      out.reason = ColumnRenderableState::BlockReason::GpuInFlight;
      return out;
    }
    out.reason = ColumnRenderableState::BlockReason::PendingLight;
    return out;
  }

  if (horiz_from_focus > 1)
  {
    bool has_mesh_or_gpu = false;
    bool stale_dark_with_mesh = false;
    bool fully_dark_drawable = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(ground.x, cy, ground.z);
      if (ColumnHasMeshOrGpuOwner(coord))
      {
        has_mesh_or_gpu = true;
      }
      UChunkMeshCache::LitApplyMeshProbe probe{};
      MeshService->FillLitApplyMeshProbe(coord, probe);
      uint64_t field_rev = 0;
      if (const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord))
      {
        field_rev = ch->GetLightFieldRevision();
      }
      const bool stale_o1 =
          probe.gpu_resident
              ? (horiz_from_focus <= 2
                     // R4.5.2: near SoT ignores lone GpuHasDarkFace stickiness.
                     ? IsMeshLightStale(probe.meshed_light_rev, field_rev)
                     : IsMeshLightStaleGpu(true, probe.gpu_has_dark_face,
                                           probe.meshed_light_rev, field_rev))
              : (probe.has_drawable &&
                 IsMeshLightStale(probe.meshed_light_rev, field_rev));
      if (probe.has_drawable && stale_o1)
      {
        stale_dark_with_mesh = true;
      }
      if (MeshService->HasDrawableGreedyMesh(coord) &&
          MeshService->GetCache().ChunkHasFullyDarkFace(coord))
      {
        fully_dark_drawable = true;
      }
    }
    const bool sticky = IsColumnStickyRemesh(ground_xz);
    const bool has_real_repair_ticket =
        GetColumnFlowExecutor().HasRepairTicket(ground_xz) || sticky ||
        ColumnHasRepairProgress(ground_xz);
    // Era32: column draw_ok stays meshed-ready (holes telem = missing mesh).
    // Per-slice LitDrawable hide is IsChunkSliceRenderReady (no black plugs).
    const ColumnSoTDecision sot = ClassifyStickyStaleDarkSoT(
        has_mesh_or_gpu, sticky, stale_dark_with_mesh, horiz_from_focus,
        has_real_repair_ticket, fully_dark_drawable,
        // A21 P7: EffectiveLitRing behind flag (default OFF → baseline 4).
        Streaming->GetEffectiveLitRingOrBaseline(
            kVisualStageLitDrawableHoriz));
    if (sot.kind == ColumnSoTKind::StickyRemesh)
    {
      out.reason = ColumnRenderableState::BlockReason::StickyRemesh;
      out.has_repair_ticket = has_real_repair_ticket || sot.has_repair_ticket;
      out.draw_ok = has_mesh_or_gpu;
      return out;
    }
    if (sot.kind == ColumnSoTKind::StaleDark)
    {
      out.reason = ColumnRenderableState::BlockReason::StaleDark;
      out.has_repair_ticket = has_real_repair_ticket;
      out.draw_ok = has_mesh_or_gpu;
      return out;
    }
  }

  // SoT: draw-when-drawable even if ColumnEmerge FSM is mid-transition
  // (Generating/etc). Empty SoftDefer (HasGreedy, !Drawable) is NOT ready —
  // HasGreedy-only left rim undrawn while fog/unfinished looked healed
  // (manual 101824 / 222446 trade: prefer visible fill over false draw_ok).
  bool has_mesh_or_gpu = false;
  bool saw_gpu_inflight_early = false;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground.x, cy, ground.z);
    if (MeshService->HasMeshSatisfyingColumnReady(coord))
    {
      has_mesh_or_gpu = true;
    }
    else if (MeshService->GetCache().HasLiveGpuDraw(coord) &&
             !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
    {
      has_mesh_or_gpu = true;
    }
    else if (MeshService->IsPendingGpuApply(coord) ||
             MeshService->IsGpuExtractInFlight(coord))
    {
      has_mesh_or_gpu = true;
      saw_gpu_inflight_early = true;
    }
    else if (ColumnHasMeshOrGpuOwner(coord))
    {
      has_mesh_or_gpu = true;
    }
  }
  if (out.stage != ColumnEmergeState::RenderReady &&
      out.stage != ColumnEmergeState::LitReady &&
      out.stage != ColumnEmergeState::Meshing &&
      out.stage != ColumnEmergeState::Empty)
  {
    if (has_mesh_or_gpu)
    {
      out.draw_ok = true;
      out.reason = saw_gpu_inflight_early
                       ? ColumnRenderableState::BlockReason::GpuInFlight
                       : ColumnRenderableState::BlockReason::None;
      return out;
    }
    out.reason = ColumnRenderableState::BlockReason::NotReadyState;
    return out;
  }
  bool saw_loaded_meshable = false;
  bool saw_gpu_inflight = false;
  bool saw_missing_solid = false;
  bool saw_unstable_missing_solid = false;
  const ColumnRecord *column_record = ColumnRecords.Find(ground_xz);
  const bool column_has_face_debt =
      column_record && ColumnHasFaceDebt(column_record->face_debt_mask);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground.x, cy, ground.z);
    const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    if (!chunk)
    {
      if (horiz_from_focus <= 1 && (MeshService->IsPendingGpuApply(coord) ||
                                    MeshService->IsGpuExtractInFlight(coord)))
      {
        saw_loaded_meshable = true;
        saw_gpu_inflight = true;
      }
      continue;
    }
    if (MeshService->HasMeshSatisfyingColumnReady(coord))
    {
      saw_loaded_meshable = true;
      continue;
    }
    if (MeshService->GetCache().HasLiveGpuDraw(coord) &&
        !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
    {
      saw_loaded_meshable = true;
      continue;
    }
    if (MeshService->IsPendingGpuApply(coord) ||
        MeshService->IsGpuExtractInFlight(coord))
    {
      saw_loaded_meshable = true;
      saw_gpu_inflight = true;
      continue;
    }
    // O(1) maintained counter instead of scanning 4096 voxels per call.
    if (chunk->IsAirOnly())
    {
      continue;
    }
    // P2: missing solid cy does not block drawing ready sibling slices
    // (JE-like section progressive reveal). HasMissing* telemetry unchanged.
    saw_missing_solid = true;
    if (!column_has_face_debt || !HasStablePublishedFaceDebt(coord))
    {
      saw_unstable_missing_solid = true;
    }
  }
  out.stable_face_debt_only = saw_missing_solid && !saw_unstable_missing_solid;
  if (saw_loaded_meshable || out.stage == ColumnEmergeState::Empty)
  {
    out.draw_ok = true;
    out.reason = saw_gpu_inflight
                     ? ColumnRenderableState::BlockReason::GpuInFlight
                     : (saw_missing_solid
                            ? ColumnRenderableState::BlockReason::MissingMesh
                            : ColumnRenderableState::BlockReason::None);
    // draw_ok true even with MissingMesh reason — partial column visible.
    return out;
  }
  if (saw_missing_solid)
  {
    out.reason = ColumnRenderableState::BlockReason::MissingMesh;
    return out;
  }
  if (horiz_from_focus <= 1 &&
      !IsTerrainColumnCompleteFast(glm::ivec3(ground.x, 0, ground.z)))
  {
    out.reason = ColumnRenderableState::BlockReason::NotReadyState;
    return out;
  }
  out.reason = ColumnRenderableState::BlockReason::NotLoaded;
  return out;
}

namespace
{
uint64_t PackUnfinishedColKey(int x, int z)
{
  return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
         static_cast<uint32_t>(z);
}

bool TraceMeshOwners()
{
  static const bool enabled = IsEnvironmentFlagEnabled("CUBATARIUM_MESH_OWNER_TRACE");
  return enabled;
}

void LogMeshOwnerColumn(const UWorld &world, glm::ivec3 focus_ground_chunk, int cx, int cz,
                        const char *tag, std::chrono::steady_clock::time_point now)
{
  const auto steady_us = std::chrono::duration_cast<std::chrono::microseconds>(
      now.time_since_epoch()).count();
  const auto live = ClassifyFocusColumnVisual(world, focus_ground_chunk,
      cx - focus_ground_chunk.x, cz - focus_ground_chunk.z);
  std::string message = "column=" + std::to_string(cx) + "," + std::to_string(cz) +
      " focus=" + std::to_string(focus_ground_chunk.x) + "," +
      std::to_string(focus_ground_chunk.z) + " live_missing=" +
      std::to_string(live == FocusColumnVisualClass::MissingMesh) +
      " pending=" + std::to_string(world.IsPendingLightBeforeMesh({cx, cz})) +
      " rd=" + std::to_string(world.GetStreamingFocusRadius() - 1);
  message += " epoch=" + std::to_string(world.GetStreamingFrameEpoch()) +
      " steady_us=" + std::to_string(steady_us) +
      " live_class=" + std::to_string(static_cast<int>(live));
  VisualBlackTraceRecord queue{};
  world.PopulateRendererRelightQueueTrace({cx, cz}, queue);
  const auto camera = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const auto *camera_slice = world.GetBlockWorld().GetChunkManager().GetChunk({cx, camera.y, cz});
  message += " camera_y=" + std::to_string(camera.y) +
      " camera_air=" + std::to_string(camera_slice ? int(camera_slice->IsAirOnly()) : -1) +
      " relight_async=" + std::to_string(world.IsAsyncRelightColumnInFlight({cx, cz})) +
      " relight_queue=" + std::to_string(queue.relight_queue_kind) +
      " relight_index=" + std::to_string(queue.relight_queue_index) +
      " relight_size=" + std::to_string(queue.relight_queue_size) +
      " band_known=" + std::to_string(queue.relight_y_band_defined) +
      " band_min=" + std::to_string(queue.relight_band_min_y) +
      " band_max=" + std::to_string(queue.relight_band_max_y) +
      " flow=" + std::to_string(queue.column_flow_ticket_flags);
  const auto &service = world.GetMeshService();
  const auto &settings = world.GetProceduralSettings();
  const auto &mesh = service.GetCache();
  const int first = FloorDiv(settings.MinHeight, CHUNK_SIZE);
  const int last = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
  for (int cy = first; cy <= last && cy - first < 32; ++cy)
  {
    const glm::ivec3 coord(cx, cy, cz);
    const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    if (!chunk || chunk->IsAirOnly() || service.HasMeshSatisfyingColumnReady(coord))
      continue;
    int32_t index = -1, size = 0;
    const auto lane = mesh.GetDirtyQueueTrace(coord, index, size);
    message += " cy=" + std::to_string(cy) + " lane=" + std::to_string(lane) +
        " index=" + std::to_string(index) + " size=" + std::to_string(size) +
        " published=" + std::to_string(mesh.HasPublishedSectionDraw(coord)) +
        " live_gpu=" + std::to_string(mesh.HasLiveGpuDraw(coord)) +
        " dark=" + std::to_string(mesh.ChunkHasFullyDarkFace(coord)) +
        " incarnation=" + std::to_string(chunk->GetIncarnation()) +
        " age=" + std::to_string(mesh.GetDirtyQueueAgeFrames(coord)) +
        " outside=" + std::to_string(mesh.IsOutsideScheduleFocus(coord)) +
        " drawable=" + std::to_string(service.HasDrawableGreedyMesh(coord)) +
        " build=" + std::to_string(service.HasInflightMeshBuild(coord)) +
        " gpu=" + std::to_string(service.IsPendingGpuApply(coord) ||
                                 service.IsGpuExtractInFlight(coord)) +
        " deferred=" + std::to_string(mesh.IsRemeshDeferred(coord)) +
        " capture=" + std::to_string(mesh.HasPendingCaptureWork(coord)) +
        " awaiting_light=" + std::to_string(mesh.IsGeometryAwaitingLight(coord)) +
        " defer_lit=" + std::to_string(mesh.IsDeferMeshUntilLit(coord)) +
        " settled=" + std::to_string(world.HasCurrentChunkSliceLightSettlement(coord)) +
        " geom_rev=" + std::to_string(service.GetChunkMeshRevision(coord)) +
        " published_rev=" + std::to_string(mesh.GetMeshPublishRevs(coord).geom_rev) +
        " field_rev=" + std::to_string(chunk->GetLightFieldRevision());
  }
  CubatariumLogInfo(tag, message);
}

} // namespace

bool UWorld::IsTerrainColumnCompleteFast(glm::ivec3 ground) const
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  if (Streaming)
  {
    if (const UChunkStreamer *streamer = Streaming->GetStreamer())
    {
      return streamer->IsTerrainChunkCompleteCached(ground);
    }
  }
  return IsTerrainChunkComplete(
      BlockWorld, ground, ProceduralTemplate.MaxHeight, kNoTerrainChunkSlice,
      ProceduralTemplate.MinHeight);
}

int UWorld::CountUnfinishedVisualNear(glm::ivec3 focus_ground_chunk,
                                      int radius_chunks) const
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  ++UnfinishedVisualCache.prep_calls_n;
  auto &cache = UnfinishedVisualCache;
  static const char *const detail_trace_env =
      std::getenv("CUBA_STREAMING_DETAIL_TRACE");
  const bool detail_trace = detail_trace_env && detail_trace_env[0] == '1';
  const auto detail_trace_started = std::chrono::steady_clock::now();
  auto note_detail_trace = [&](const char *path, std::size_t work_n,
                               std::size_t source_n, std::size_t dirty_n)
  {
    if (TraceMeshOwners() && MeshService)
    {
      static thread_local std::chrono::steady_clock::time_point next_sample;
      if (detail_trace_started >= next_sample)
      {
        next_sample = detail_trace_started + std::chrono::seconds(2);
        int sampled = 0;
        for (const auto key : cache.unfinished_keys)
        {
          const auto it = cache.readiness_by_column.find(key);
          if (it == cache.readiness_by_column.end() ||
              it->second != FocusColumnVisualClass::MissingMesh)
            continue;
          const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
          const int cz = static_cast<int>(static_cast<uint32_t>(key));
          LogMeshOwnerColumn(*this, focus_ground_chunk, cx, cz, "MeshOwnerSample",
                             detail_trace_started);
          // Cover the complete RD4 + preload census in the opt-in trace.
          if (++sampled == 121)
            break;
        }
        CubatariumLogInfo("MeshOwnerSample", "sampled=" + std::to_string(sampled) +
            " total_unfinished=" + std::to_string(cache.count));
      }
    }
    if (!detail_trace)
    {
      return;
    }
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - detail_trace_started)
            .count();
    if (elapsed_ms < 5.0)
    {
      return;
    }
    const int ring_width = 2 * radius_chunks + 1;
    const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
    const std::string message =
        std::string("detail=unfinished_visual path=") + path + " focus=(" +
        std::to_string(focus_ground_chunk.x) + "," +
        std::to_string(focus_ground_chunk.z) +
        ") radius=" + std::to_string(radius_chunks) +
        " ring_columns=" + std::to_string(ring_width * ring_width) +
        " max_cy=" + std::to_string(max_cy) +
        " work_n=" + std::to_string(work_n) +
        " source_n=" + std::to_string(source_n) +
        " dirty_n=" + std::to_string(dirty_n) +
        " unfinished_n=" + std::to_string(cache.count) +
        " mesh_census=" + (cache.readiness.data_mesh_valid ? "1" : "0") +
        " elapsed_ms=" + std::to_string(elapsed_ms);
    CubatariumLogInfo("StreamingDetail", message);
  };
  auto refresh_data_mesh_census = [&]()
  {
    FocusRingVisualCensus &census = cache.readiness;

    if (!UJobStageTrace::VisualBlackTraceEnabled() || !MeshService)
    {
      census.data_mesh_valid = false;
      census.data_mesh_sample_age_frames = 0;
      ResetFocusDataMeshCounts(census);
      return;
    }
    constexpr uint64_t kDataMeshCensusIntervalFrames = 24;
    const glm::ivec3 camera_block = GetPreferredLoadFocusBlock();
    const int camera_cy = FloorDiv(camera_block.y, CHUNK_SIZE);
    const uint64_t world_epoch =
        MeshService->GetCache().GetCaptureStore().WorldEpoch();
    const bool same_context =
        cache.data_mesh_sample_world_epoch == world_epoch &&
        cache.data_mesh_sample_focus.x == cache.focus.x &&
        cache.data_mesh_sample_focus.y == cache.focus.y &&
        cache.data_mesh_sample_focus.z == cache.focus.z &&
        cache.data_mesh_sample_radius == cache.radius &&
        cache.data_mesh_sample_camera_cy == camera_cy;
    const uint64_t frame_epoch = StreamingFrameEpoch;
    const bool recent_sample =
        census.data_mesh_valid && same_context &&
        frame_epoch >= cache.data_mesh_sample_frame_epoch &&
        (frame_epoch - cache.data_mesh_sample_frame_epoch) <
            kDataMeshCensusIntervalFrames;
    if (recent_sample)
    {
      census.data_mesh_sample_age_frames =
          frame_epoch - cache.data_mesh_sample_frame_epoch;
      return;
    }
    cache.data_mesh_sample_frame_epoch = frame_epoch;
    cache.data_mesh_sample_world_epoch = world_epoch;
    cache.data_mesh_sample_focus = cache.focus;
    cache.data_mesh_sample_radius = cache.radius;
    cache.data_mesh_sample_camera_cy = camera_cy;
    census.data_mesh_valid = true;
    census.data_mesh_sample_age_frames = 0;
    ResetFocusDataMeshCounts(census);

    const int max_height = ProceduralTemplate.MaxHeight;
    const int max_cy = FloorDiv(max_height, CHUNK_SIZE);
    const int focus_y = camera_block.y;
    const int camera_band_min =
        std::max(ProceduralTemplate.MinHeight, focus_y - CHUNK_SIZE);
    const int camera_band_max = std::min(max_height, focus_y + CHUNK_SIZE * 2);
    int band_min = camera_band_min;
    int band_max = camera_band_max;
    if (ProceduralTemplate.FillWater)
    {
      band_min = std::min(
          band_min, std::max(ProceduralTemplate.MinHeight,
                             ProceduralTemplate.SeaLevel - CHUNK_SIZE * 4));
      band_max =
          std::max(band_max, std::min(max_height, ProceduralTemplate.SeaLevel +
                                                      CHUNK_SIZE * 2));
    }
    const int band_cy0 =
        std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                 FloorDiv(band_min, CHUNK_SIZE));
    const int band_cy1 = std::min(max_cy, FloorDiv(band_max, CHUNK_SIZE));
    const int camera_band_cy0 =
        std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                 FloorDiv(camera_band_min, CHUNK_SIZE));
    const int camera_band_cy1 =
        std::min(max_cy, FloorDiv(camera_band_max, CHUNK_SIZE));
    const auto &mesh_cache = MeshService->GetCache();
    const auto &chunk_manager = BlockWorld.GetChunkManager();
    struct FocusSliceCandidate
    {
      VisualBlackTraceRecord record{};
      bool in_visual_band{false};
      bool camera_band_no_drawable{false};
      int horizontal_distance{0};
      int vertical_distance{0};
    };
    std::vector<FocusSliceCandidate> focus_slice_candidates;
    focus_slice_candidates.reserve(128);
    for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
    {
      for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
      {
        const int cx = focus_ground_chunk.x + dx;
        const int cz = focus_ground_chunk.z + dz;
        for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
             cy <= max_cy; ++cy)
        {
          const glm::ivec3 coord(cx, cy, cz);
          const UChunk *chunk = chunk_manager.GetChunk(coord);
          if (!chunk)
          {
            ++census.absent_slice_n;
            continue;
          }
          if (chunk->IsAirOnly())
          {
            ++census.resident_air_slice_n;
            continue;
          }

          ++census.resident_solid_slice_n;
          census.non_air_voxel_n += chunk->GetNonAirCount();
          if (cy < band_cy0 || cy > band_cy1)
          {
            continue;
          }

          const bool in_camera_band =
              cy >= camera_band_cy0 && cy <= camera_band_cy1;
          ++census.band_solid_slice_n;
          if (in_camera_band)
          {
            ++census.camera_band_solid_slice_n;
          }
          const bool has_mesh = MeshService->HasDrawableGreedyMesh(coord);
          const bool satisfying =
              MeshService->HasMeshSatisfyingColumnReady(coord);
          const bool dirty = mesh_cache.IsChunkMeshDirty(coord);
          const bool inflight = MeshService->HasInflightMeshBuild(coord);
          const bool gpu_pending = MeshService->IsPendingGpuApply(coord);
          const bool gpu_extract = MeshService->IsGpuExtractInFlight(coord);
          const bool remesh_after_apply =
              mesh_cache.IsRemeshAfterApplyPending(coord);
          const bool mesh_work_pending =
              dirty || inflight || gpu_pending || gpu_extract ||
              remesh_after_apply || mesh_cache.IsPendingGpuQueued(coord) ||
              mesh_cache.IsPendingGpuKickedOrDispatched(coord) ||
              mesh_cache.HasPendingCaptureWork(coord);
          if (dirty)
          {
            ++census.band_solid_dirty_n;
            if (in_camera_band)
            {
              ++census.camera_band_solid_dirty_n;
              const uint64_t age = mesh_cache.GetDirtyQueueAgeFrames(coord);
              if (age > census.camera_band_solid_oldest_dirty_age_frames)
              {
                census.camera_band_solid_oldest_dirty_age_frames = age;
                census.camera_band_oldest_dirty_cx = coord.x;
                census.camera_band_oldest_dirty_cy = coord.y;
                census.camera_band_oldest_dirty_cz = coord.z;
              }
            }
          }
          bool work_pending = mesh_work_pending;
          if (!work_pending && !satisfying)
          {
            const glm::ivec2 column(coord.x, coord.z);
            const glm::ivec2 block_key(coord.x * CHUNK_SIZE,
                                       coord.z * CHUNK_SIZE);
            const bool relight_queued =
                Persistence &&
                Persistence->IsTerrainColumnRelightQueued(block_key);
            const bool relight_inflight = IsAsyncRelightColumnInFlight(column);
            const bool flow_ticket =
                GetColumnFlowExecutor().HasRepairTicket(column);
            work_pending = relight_queued || relight_inflight || flow_ticket;
          }
          bool draw_ready = false;
          if (satisfying)
          {
            ++census.band_solid_satisfying_n;
            if (in_camera_band)
            {
              ++census.camera_band_solid_satisfying_n;
            }
            if (!has_mesh)
            {
              ++census.band_solid_accepted_empty_n;
            }
          }
          if (has_mesh)
          {
            ++census.band_solid_mesh_n;
            if (mesh_cache.HasLiveGpuDraw(coord))
            {
              ++census.band_solid_gpu_live_n;
            }
            draw_ready = IsChunkSliceRenderReady(coord);
            if (draw_ready)
            {
              ++census.band_solid_draw_ready_n;
            }
            else
            {
              ++census.band_solid_draw_gate_closed_n;
            }
          }
          else
          {
            ++census.band_solid_no_drawable_n;
            if (in_camera_band)
            {
              ++census.camera_band_solid_no_drawable_n;
            }
            if (work_pending)
            {
              ++census.band_solid_pending_work_n;
              if (in_camera_band)
              {
                ++census.camera_band_solid_pending_work_n;
              }
            }
            if (mesh_work_pending)
            {
              ++census.band_solid_pending_mesh_n;
            }
            else if (!satisfying)
            {
              if (!work_pending && !HasStablePublishedFaceDebt(coord))
              {
                ++census.band_solid_unowned_n;
                if (in_camera_band)
                {
                  ++census.camera_band_solid_unowned_n;
                }
              }
              // This historical field describes the absence of mesh-pipeline
              // work. Relight and ColumnFlow tickets can still own the slice.
              ++census.band_solid_unresolved_no_work_n;
            }
          }

          // Trace states: 1=unresolved/no owner, 2=missing drawable/owned
          // work pending, 3=drawable mesh blocked by the draw gate.
          uint8_t focus_state = 0;
          if (!has_mesh && !satisfying)
          {
            focus_state = work_pending ? 2 : 1;
          }
          else if (has_mesh && !draw_ready)
          {
            focus_state = 3;
          }
          if (focus_state != 0 || (in_camera_band && !has_mesh))
          {
            FocusSliceCandidate candidate{};
            auto &trace = candidate.record;
            trace.sample_kind = 1;
            trace.focus_state = focus_state;
            trace.cx = coord.x;
            trace.cy = coord.y;
            trace.cz = coord.z;
            trace.focus_cx = focus_ground_chunk.x;
            trace.focus_cz = focus_ground_chunk.z;
            const uint64_t visual_column_key =
                PackUnfinishedColKey(coord.x, coord.z);
            const auto visual_class_it =
                cache.readiness_by_column.find(visual_column_key);
            if (visual_class_it != cache.readiness_by_column.end())
            {
              trace.focus_column_visual_class =
                  static_cast<uint8_t>(visual_class_it->second);
            }
            trace.focus_column_terrain_complete =
                IsTerrainColumnCompleteFast(glm::ivec3(coord.x, 0, coord.z))
                    ? 1
                    : 0;
            trace.focus_column_in_unfinished_keys =
                cache.unfinished_keys.count(visual_column_key) != 0 ? 1 : 0;
            trace.camera_x = camera_block.x;
            trace.camera_y = camera_block.y;
            trace.camera_z = camera_block.z;
            trace.non_air_blocks = chunk->GetNonAirCount();
            trace.chunk_content_revision = chunk->GetContentRevision();
            trace.frame_epoch = StreamingFrameEpoch;
            trace.incarnation = chunk->GetIncarnation();
            trace.mesh_dirty_queue_kind = mesh_cache.GetDirtyQueueTrace(
                coord, trace.mesh_dirty_queue_index,
                trace.mesh_dirty_queue_size);
            trace.draw_gate_ready = draw_ready ? 1 : 0;
            trace.flags = static_cast<uint32_t>(
                (has_mesh ? 1u << 0 : 0u) | (satisfying ? 1u << 1 : 0u) |
                (dirty ? 1u << 2 : 0u) | (inflight ? 1u << 3 : 0u) |
                (gpu_pending ? 1u << 4 : 0u) | (gpu_extract ? 1u << 5 : 0u) |
                (mesh_cache.HasLiveGpuDraw(coord) ? 1u << 6 : 0u) |
                (draw_ready ? 1u << 7 : 0u) |
                (remesh_after_apply ? 1u << 8 : 0u));
            candidate.horizontal_distance =
                std::max(std::abs(dx), std::abs(dz));
            candidate.vertical_distance = std::abs(cy - camera_cy);
            candidate.in_visual_band =
                cy >= camera_band_cy0 && cy <= camera_band_cy1;
            candidate.camera_band_no_drawable = in_camera_band && !has_mesh;
            focus_slice_candidates.push_back(candidate);
          }
        }
      }
    }
    const bool camera_band_no_drawable_peak =
        census.camera_band_solid_no_drawable_n >
        cache.camera_band_peak_no_drawable_n;
    const bool camera_band_unowned_peak =
        census.camera_band_solid_unowned_n > cache.camera_band_peak_unowned_n;
    if (camera_band_no_drawable_peak)
    {
      cache.camera_band_peak_no_drawable_n =
          census.camera_band_solid_no_drawable_n;
      UJobStageTrace::ResetCameraBandPeakTrace(12);
    }
    if (camera_band_unowned_peak)
    {
      cache.camera_band_peak_unowned_n = census.camera_band_solid_unowned_n;
      UJobStageTrace::ResetCameraBandPeakTrace(13);
    }
    std::sort(focus_slice_candidates.begin(), focus_slice_candidates.end(),
              [](const FocusSliceCandidate &a, const FocusSliceCandidate &b)
              {
                if (a.record.focus_state != b.record.focus_state)
                {
                  return a.record.focus_state < b.record.focus_state;
                }
                if (a.in_visual_band != b.in_visual_band)
                {
                  return a.in_visual_band;
                }
                if (a.horizontal_distance != b.horizontal_distance)
                {
                  return a.horizontal_distance < b.horizontal_distance;
                }
                return a.vertical_distance < b.vertical_distance;
              });
    int recorded_by_state[4]{};
    constexpr int kDefaultFocusSliceTracePerState = 12;
    constexpr long kMaxFocusSliceTracePerState = 64;
    int focus_slice_trace_per_state = kDefaultFocusSliceTracePerState;
    static const char *const trace_cap_env_cached =
        std::getenv("CUBA_FOCUS_SLICE_TRACE_PER_STATE");
    if (const char *trace_cap_env = trace_cap_env_cached)
    {
      char *end = nullptr;
      const long requested = std::strtol(trace_cap_env, &end, 10);
      if (end != trace_cap_env && *end == '\0')
      {
        focus_slice_trace_per_state = static_cast<int>(
            std::clamp(requested, 1L, kMaxFocusSliceTracePerState));
      }
    }
    for (const FocusSliceCandidate &candidate : focus_slice_candidates)
    {
      const int state = candidate.record.focus_state;
      const bool record_focus_slice =
          state > 0 && state < 4 &&
          recorded_by_state[state] < focus_slice_trace_per_state;
      const bool record_no_drawable_peak = camera_band_no_drawable_peak &&
                                           candidate.in_visual_band &&
                                           candidate.camera_band_no_drawable;
      const bool record_unowned_peak =
          camera_band_unowned_peak && candidate.in_visual_band && state == 1;
      if (!record_focus_slice && !record_no_drawable_peak &&
          !record_unowned_peak)
      {
        continue;
      }
      VisualBlackTraceRecord trace = candidate.record;
      const glm::ivec3 coord(trace.cx, trace.cy, trace.cz);
      trace.mesh_revision = MeshService->GetChunkMeshRevision(coord);
      const UChunk *focus_chunk = BlockWorld.GetChunkManager().GetChunk(coord);
      if (focus_chunk)
      {
        trace.field_light_rev = focus_chunk->GetLightFieldRevision();
      }
      const MeshPublishRevs published = mesh_cache.GetMeshPublishRevs(coord);
      trace.published_geom_rev = published.geom_rev;
      trace.published_light_rev = published.light_rev;
      trace.meshed_light_rev = mesh_cache.GetMeshedLightRevision(coord);
      trace.focus_mesh_cache_entry_present =
          mesh_cache.HasGreedyMesh(coord) ? 1 : 0;
      trace.focus_mesh_cpu_vertex_count = static_cast<uint32_t>(
          std::min<size_t>(mesh_cache.GetGreedyVertexCount(coord), UINT32_MAX));
      trace.focus_mesh_gpu_resident =
          mesh_cache.QueryGreedyGpuResident(coord) ? 1 : 0;
      trace.focus_mesh_gpu_quad_count = static_cast<uint32_t>(
          std::max(0, mesh_cache.QueryGreedyGpuQuadCount(coord)));
      for (int face = 0; face < 6; ++face)
      {
        if (mesh_cache.HasActiveBoundaryOverlayFace(coord, face))
        {
          trace.focus_mesh_boundary_overlay_mask =
              static_cast<uint8_t>(trace.focus_mesh_boundary_overlay_mask |
                                   static_cast<uint8_t>(1u << face));
        }
      }
      const ChunkRenderDemandRecord *focus_demand =
          GetRenderDemandStore().Find(coord);
      if (focus_demand)
      {
        trace.world_epoch = focus_demand->world_epoch;
        trace.demand_incarnation = focus_demand->incarnation;
        trace.attempt_id = focus_demand->has_active_attempt
                               ? focus_demand->active_attempt_id
                               : 0;
        trace.desired_geom_rev = focus_demand->desired_geom_rev;
        trace.desired_light_rev = focus_demand->desired_light_rev;
        trace.desired_coverage_gen = focus_demand->desired_coverage_gen;
        trace.demand_published_geom_rev = focus_demand->published_geom_rev;
        trace.demand_published_light_rev = focus_demand->published_light_rev;
        trace.demand_published_coverage_gen =
            focus_demand->published_coverage_gen;
        trace.face_debt_mask = focus_demand->face_debt_mask;
        trace.overlay_face_debt_mask = focus_demand->overlay_face_debt_mask;
        trace.peer_face_debt_mask = focus_demand->peer_face_debt_mask;
        trace.settled_light_rev = focus_demand->settled_light_rev;
        trace.has_settled_light = focus_demand->has_settled_light ? 1 : 0;
        trace.active_stage = static_cast<uint8_t>(focus_demand->active_stage);
        const double now_ms = VisualObligationNowMs();
        if (focus_demand->attempt_created_ms > 0.0)
        {
          trace.demand_attempt_age_ms =
              std::max(0.0, now_ms - focus_demand->attempt_created_ms);
        }
        if (focus_demand->last_progress_ms > 0.0)
        {
          trace.demand_progress_age_ms =
              std::max(0.0, now_ms - focus_demand->last_progress_ms);
        }
      }
      trace.stable_published_face_debt =
          HasStablePublishedFaceDebt(coord) ? 1 : 0;

      for (int face = 0; face < 6; ++face)
      {
        const uint8_t bit = static_cast<uint8_t>(1u << face);
        if (focus_demand)
        {
          trace.face_waiting_peer_gen[face] =
              focus_demand->waiting_peer_gen[face];
        }
        // Keep a complete six-face neighbor census for each selected slice.
        // Restricting this data to faces with current debt cannot distinguish
        // a legitimately occluded zero-quad slice from an exposed boundary
        // hidden by an unloaded neighbor.
        if (focus_chunk)
        {
          trace.face_focus_boundary_non_air[face] =
              CountBoundaryNonAir(*focus_chunk, face, false);
        }
        const glm::ivec3 peer_coord = coord + ChunkMeshFaceNeighborDelta(face);
        const UChunk *peer_chunk =
            BlockWorld.GetChunkManager().GetChunk(peer_coord);
        if (peer_chunk)
        {
          trace.face_peer_loaded_mask =
              static_cast<uint8_t>(trace.face_peer_loaded_mask | bit);
          trace.face_peer_incarnation[face] = peer_chunk->GetIncarnation();
          trace.face_peer_boundary_non_air[face] =
              CountBoundaryNonAir(*peer_chunk, face, true);
          if (peer_chunk->GetNonAirCount() > 0)
          {
            trace.face_peer_nonair_mask =
                static_cast<uint8_t>(trace.face_peer_nonair_mask | bit);
          }
        }
        const ChunkRenderDemandRecord *peer_demand =
            GetRenderDemandStore().Find(peer_coord);
        uint64_t effective_peer_gen = 0;
        if (peer_demand)
        {
          trace.face_peer_demand_published_geom_rev[face] =
              peer_demand->published_geom_rev;
          trace.face_peer_published_coverage_gen[face] =
              peer_demand->published_coverage_gen;
          trace.face_peer_desired_coverage_gen[face] =
              peer_demand->desired_coverage_gen;
          effective_peer_gen = peer_demand->published_coverage_gen;
        }
        const MeshPublishRevs peer_published =
            mesh_cache.GetMeshPublishRevs(peer_coord);
        trace.face_peer_published_geom_rev[face] = peer_published.geom_rev;
        trace.face_peer_effective_gen[face] = effective_peer_gen;
        if (mesh_cache.HasDrawableGreedyMesh(peer_coord))
        {
          trace.face_peer_drawable_mask =
              static_cast<uint8_t>(trace.face_peer_drawable_mask | bit);
        }
        if (mesh_cache.HasMeshSatisfyingColumnReady(peer_coord))
        {
          trace.face_peer_satisfying_mask =
              static_cast<uint8_t>(trace.face_peer_satisfying_mask | bit);
        }
      }
      const UChunkMeshCache &cache = MeshService->GetCache();
      const bool fully_dark = cache.ChunkHasFullyDarkFace(coord);
      const bool has_lit_face = MeshService->ChunkHasLitDrawableFace(coord);
      UChunkMeshCache::StaleDarkWitness stale_witness{};
      const bool stale_dark =
          state == 3 && fully_dark && !has_lit_face &&
          cache.ChunkHasStaleDarkFaces(coord, BlockWorld, &stale_witness);
      const glm::ivec2 col(coord.x, coord.z);
      const bool pending_light = IsPendingLightBeforeMesh(col);
      const bool soft_defer = cache.IsSoftDeferHeld(coord);
      const bool defer_until_lit = cache.IsDeferMeshUntilLit(coord);
      const bool column_lit = IsColumnLitReady(glm::ivec3(coord.x, 0, coord.z));
      const ColumnRecord *column = ColumnRecords.Find(col);
      const bool legal_dark = column && column->legal_dark_settled;
      const bool light_repair =
          column && column->visual_obligation == VisualObligation::LightRepair;
      const bool open_sky = EnterVisualGateCtrl.WasOpenSkyApplied(col);
      const bool true_dark = fully_dark && open_sky && !pending_light &&
                             column_lit && !stale_dark && !has_lit_face;
      const UColumnFlowExecutor &flow_executor = GetColumnFlowExecutor();
      const auto &flow_scheduler = flow_executor.Scheduler();
      const bool flow_ticket = flow_executor.HasRepairTicket(col);
      const bool flow_relight_then_mesh =
          flow_scheduler.Contains(col, ColumnWorkKind::RelightThenMesh);
      const bool flow_first_mesh =
          flow_scheduler.Contains(col, ColumnWorkKind::FirstMesh);
      const bool flow_remesh_seam =
          flow_scheduler.Contains(col, ColumnWorkKind::RemeshSeam);
      const bool flow_promote_relight =
          flow_scheduler.Contains(col, ColumnWorkKind::PromoteRelight);
      const bool sticky_remesh = IsColumnStickyRemesh(col);
      const bool repair_progress = ColumnHasRepairProgress(col);
      const bool repair_ticket =
          flow_ticket || sticky_remesh || repair_progress;
      const bool async_relight = IsAsyncRelightColumnInFlight(col);
      const glm::ivec2 block_key(coord.x * CHUNK_SIZE, coord.z * CHUNK_SIZE);
      const auto relight_queue =
          Persistence ? Persistence->GetTerrainColumnRelightQueueInfo(block_key)
                      : UWorldPersistence::TerrainColumnRelightQueueInfo{};
      const bool persistence_relight = relight_queue.keyed;
      // Keep the generic focus-slice trace's named owner fields consistent
      // with renderer samples. The aggregate `flags` below also contains
      // owner bits, but consumers should not have to decode that private mask
      // to distinguish a real FIFO ticket from an ownerless light debt.
      trace.relight_owner_flags =
          (pending_light ? 1u << 0 : 0u) |
          (persistence_relight ? 1u << 1 : 0u) |
          (async_relight ? 1u << 2 : 0u) | (defer_until_lit ? 1u << 3 : 0u) |
          (soft_defer ? 1u << 4 : 0u) | (column_lit ? 1u << 5 : 0u) |
          (RequiresLightingLitGate() ? 1u << 6 : 0u) |
          (repair_ticket ? 1u << 7 : 0u) |
          (relight_queue.deferred_far ? 1u << 8 : 0u);
      trace.column_flow_ticket_flags = (flow_relight_then_mesh ? 1u << 0 : 0u) |
                                       (flow_first_mesh ? 1u << 1 : 0u) |
                                       (flow_remesh_seam ? 1u << 2 : 0u) |
                                       (flow_promote_relight ? 1u << 3 : 0u);
      trace.relight_queue_kind =
          relight_queue.deferred_visible && !relight_queue.keyed
              ? 6
              : (relight_queue.deferred_far && !relight_queue.keyed
                     ? 7
                     : (!relight_queue.keyed
                            ? 0
                            : (!relight_queue.in_deque
                                   ? 3
                                   : (relight_queue.priority ? 1 : 2))));
      trace.relight_y_band_defined = relight_queue.y_band_defined ? 1 : 0;
      trace.relight_queue_index = relight_queue.queue_index;
      trace.relight_queue_size = relight_queue.queue_size;
      trace.relight_band_min_y = relight_queue.min_world_y;
      trace.relight_band_max_y = relight_queue.max_world_y;
      const bool mesh_dependency_pending =
          cache.HasPendingMeshDependencyInvalidation(coord);
      const bool pending_capture_work = cache.HasPendingCaptureWork(coord);
      const bool gpu_apply_queued = cache.IsPendingGpuQueued(coord);
      const bool gpu_apply_kicked_or_dispatched =
          cache.IsPendingGpuKickedOrDispatched(coord);
      const bool dirty = (trace.flags & (1u << 2)) != 0;
      const bool inflight = (trace.flags & (1u << 3)) != 0;
      const bool gpu_pending = (trace.flags & (1u << 4)) != 0;
      const bool gpu_extract = (trace.flags & (1u << 5)) != 0;
      const bool remesh_after_apply = (trace.flags & (1u << 8)) != 0;
      trace.mesh_work_owner_flags =
          (dirty ? 1u << 0 : 0u) | (inflight ? 1u << 1 : 0u) |
          (remesh_after_apply ? 1u << 2 : 0u) | (gpu_pending ? 1u << 3 : 0u) |
          (gpu_apply_queued ? 1u << 4 : 0u) |
          (gpu_apply_kicked_or_dispatched ? 1u << 5 : 0u) |
          (gpu_extract ? 1u << 6 : 0u) | (flow_ticket ? 1u << 7 : 0u) |
          (soft_defer ? 1u << 8 : 0u) | (defer_until_lit ? 1u << 9 : 0u) |
          (pending_light ? 1u << 10 : 0u) |
          (pending_capture_work ? 1u << 11 : 0u) |
          (cache.IsGeometryAwaitingLight(coord) ? 1u << 12 : 0u);
      trace.flags = static_cast<uint32_t>(
          trace.flags | (fully_dark ? 1u << 9 : 0u) |
          (has_lit_face ? 1u << 10 : 0u) | (stale_dark ? 1u << 11 : 0u) |
          (pending_light ? 1u << 12 : 0u) | (soft_defer ? 1u << 13 : 0u) |
          (column_lit ? 1u << 14 : 0u) | (repair_ticket ? 1u << 15 : 0u) |
          (flow_ticket ? 1u << 16 : 0u) | (sticky_remesh ? 1u << 17 : 0u) |
          (repair_progress ? 1u << 18 : 0u) | (async_relight ? 1u << 19 : 0u) |
          (persistence_relight ? 1u << 20 : 0u) |
          (mesh_dependency_pending ? 1u << 21 : 0u) |
          (legal_dark ? 1u << 22 : 0u) | (open_sky ? 1u << 23 : 0u) |
          (light_repair ? 1u << 24 : 0u) | (true_dark ? 1u << 25 : 0u) |
          (gpu_apply_queued ? 1u << 26 : 0u) |
          (gpu_apply_kicked_or_dispatched ? 1u << 27 : 0u) |
          (flow_relight_then_mesh ? 1u << 28 : 0u) |
          (flow_first_mesh ? 1u << 29 : 0u) |
          (flow_remesh_seam ? 1u << 30 : 0u) |
          (flow_promote_relight ? 1u << 31 : 0u));
      if (stale_dark)
      {
        trace.stale_sample_x = stale_witness.sampled_block.x;
        trace.stale_sample_y = stale_witness.sampled_block.y;
        trace.stale_sample_z = stale_witness.sampled_block.z;
        trace.stale_source_cx = stale_witness.source_chunk.x;
        trace.stale_source_cy = stale_witness.source_chunk.y;
        trace.stale_source_cz = stale_witness.source_chunk.z;
        trace.stale_source_incarnation = stale_witness.source_incarnation;
        trace.stale_source_light_rev = stale_witness.source_light_revision;
        trace.stale_face_index = stale_witness.face_index;
        trace.stale_sample_light = stale_witness.packed_light;
        trace.stale_sample_gpu_path = stale_witness.gpu_probe ? 1 : 0;
        // This trace row itself is bounded by VisualBlackTraceEnabled and
        // stale_dark. Do not require an existing chunk watch here: the first
        // witness can be emitted before WatchVisualChunk is opened.
        if (UJobStageTrace::VisualBlackTraceEnabled())
        {
          bool cache_entry_present = false;
          bool halo_stamp_valid = false;
          trace.stale_mesh_halo_state = static_cast<uint8_t>(
              MeshService->GetCache().GetPublishedLightHaloState(
                  coord, BlockWorld, &cache_entry_present, &halo_stamp_valid));
          trace.stale_mesh_cache_entry_present = cache_entry_present ? 1 : 0;
          trace.stale_mesh_halo_stamp_valid = halo_stamp_valid ? 1 : 0;
        }
      }
      if (record_focus_slice)
      {
        trace.sample_kind = 1;
        UJobStageTrace::NoteVisualBlack(trace);
        ++recorded_by_state[state];
      }
      if (record_no_drawable_peak)
      {
        VisualBlackTraceRecord peak_trace = trace;
        peak_trace.sample_kind = 12;
        peak_trace.camera_band_solid_no_drawable_n =
            static_cast<uint32_t>(census.camera_band_solid_no_drawable_n);
        peak_trace.camera_band_solid_unowned_n =
            static_cast<uint32_t>(census.camera_band_solid_unowned_n);
        UJobStageTrace::NoteVisualBlack(peak_trace);
      }
      if (record_unowned_peak)
      {
        VisualBlackTraceRecord peak_trace = trace;
        peak_trace.sample_kind = 13;
        peak_trace.camera_band_solid_no_drawable_n =
            static_cast<uint32_t>(census.camera_band_solid_no_drawable_n);
        peak_trace.camera_band_solid_unowned_n =
            static_cast<uint32_t>(census.camera_band_solid_unowned_n);
        UJobStageTrace::NoteVisualBlack(peak_trace);
      }
    }
    // Missing-solid slice samples do not cover columns whose only debt is
    // unfinished terrain. Emit a compact, bounded witness for those columns
    // instead of enabling framebuffer probes or watching the whole ring.
    std::vector<glm::ivec2> terrain_incomplete_columns;
    for (const auto &[key, visual_class] : cache.readiness_by_column)
    {
      if (visual_class == FocusColumnVisualClass::TerrainIncomplete)
      {
        terrain_incomplete_columns.emplace_back(
            static_cast<int>(static_cast<uint32_t>(key >> 32)),
            static_cast<int>(static_cast<uint32_t>(key)));
      }
    }
    std::sort(
        terrain_incomplete_columns.begin(), terrain_incomplete_columns.end(),
        [&](glm::ivec2 a, glm::ivec2 b)
        {
          const int da = std::max(std::abs(a.x - focus_ground_chunk.x),
                                  std::abs(a.y - focus_ground_chunk.z));
          const int db = std::max(std::abs(b.x - focus_ground_chunk.x),
                                  std::abs(b.y - focus_ground_chunk.z));
          return da != db ? da < db : (a.x != b.x ? a.x < b.x : a.y < b.y);
        });
    auto &first_frame = GetDiagnosticState().TerrainIncompleteFirstFrames;
    std::unordered_set<uint64_t> active_terrain_incomplete;
    active_terrain_incomplete.reserve(terrain_incomplete_columns.size());
    for (const glm::ivec2 col : terrain_incomplete_columns)
    {
      const uint64_t key = PackColumnKey(col);
      active_terrain_incomplete.insert(key);
      first_frame.try_emplace(key, StreamingFrameEpoch);
    }
    for (auto it = first_frame.begin(); it != first_frame.end();)
    {
      if (active_terrain_incomplete.count(it->first) == 0)
      {
        it = first_frame.erase(it);
      }
      else
      {
        ++it;
      }
    }
    constexpr size_t kTerrainIncompleteTraceLimit = 12;
    for (size_t i = 0; i < std::min(kTerrainIncompleteTraceLimit,
                                    terrain_incomplete_columns.size());
         ++i)
    {
      const glm::ivec2 col = terrain_incomplete_columns[i];
      VisualBlackTraceRecord trace{};
      trace.sample_kind = 20;
      trace.cx = col.x;
      trace.cz = col.y;
      trace.focus_cx = focus_ground_chunk.x;
      trace.focus_cz = focus_ground_chunk.z;
      trace.frame_epoch = StreamingFrameEpoch;
      trace.focus_column_visual_class =
          static_cast<uint8_t>(FocusColumnVisualClass::TerrainIncomplete);
      trace.mesh_dirty_queue_age_frames =
          StreamingFrameEpoch - first_frame.at(PackColumnKey(col)) + 1;
      if (const ColumnRecord *record = ColumnRecords.Find(col))
      {
        trace.column_emerge_stage = static_cast<uint8_t>(record->emerge);
        trace.desired_geom_rev = static_cast<uint64_t>(record->desired);
        trace.active_stage = static_cast<uint8_t>(record->pending.stage);
        trace.attempt_id = record->pending.token;
        trace.flags = 1u | (record->resident ? 1u << 1 : 0u) |
                      (record->pending_light ? 1u << 2 : 0u) |
                      (record->inflight_job != 0 ? 1u << 3 : 0u);
      }
      UJobStageTrace::NoteVisualBlack(trace);
    }
  };
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const int max_cy_band = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  int band_min_y =
      std::max(ProceduralTemplate.MinHeight, focus_block.y - CHUNK_SIZE);
  int band_max_y =
      std::min(ProceduralTemplate.MaxHeight, focus_block.y + CHUNK_SIZE * 2);
  if (ProceduralTemplate.FillWater)
  {
    const int sea = ProceduralTemplate.SeaLevel;
    band_min_y = std::min(
        band_min_y, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max_y = std::max(
        band_max_y, std::min(ProceduralTemplate.MaxHeight, sea + CHUNK_SIZE * 2));
  }
  const int current_band_cy0 =
      std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
               FloorDiv(band_min_y, CHUNK_SIZE));
  const int current_band_cy1 =
      std::min(max_cy_band, FloorDiv(band_max_y, CHUNK_SIZE));
  const bool band_matches =
      cache.band_cy0 == current_band_cy0 && cache.band_cy1 == current_band_cy1;

  if (cache.valid && band_matches && cache.focus == focus_ground_chunk &&
      cache.radius == radius_chunks && cache.dirty_cols.empty())
  {
    refresh_data_mesh_census();
    ++cache.prep_hit_n;
    ++cache.prep_incremental_n;
    LastUnfinishedVisualSample = cache.count;
    LastUnfinishedVisualSampleValid = true;
    note_detail_trace("cache_hit", 0, cache.unfinished_keys.size(), 0);
    return cache.count;
  }
  // Recheck the dirty neighborhoods without discarding the readiness map.
  if (cache.valid && band_matches && cache.focus == focus_ground_chunk &&
      cache.radius == radius_chunks && !cache.dirty_cols.empty())
  {
    const std::size_t dirty_source_n = cache.dirty_cols.size();
    int count = cache.count;
    const auto rechecked = visual_cache::VisitChanges(
        cache.dirty_cols, focus_ground_chunk.x, focus_ground_chunk.z,
        radius_chunks, [&](int rdx, int rdz)
    {
      const auto key = PackUnfinishedColKey(focus_ground_chunk.x + rdx,
                                             focus_ground_chunk.z + rdz);
      const FocusColumnVisualClass visual_class =
          ClassifyFocusColumnVisual(*this, focus_ground_chunk, rdx, rdz);
      const auto old_it = cache.readiness_by_column.find(key);
      const FocusColumnVisualClass was_class =
          old_it != cache.readiness_by_column.end()
              ? old_it->second
              : FocusColumnVisualClass::Ready;
      if (was_class != FocusColumnVisualClass::Count)
      {
        int &old_count = cache.readiness.counts[static_cast<size_t>(was_class)];
        old_count = std::max(0, old_count - 1);
      }
      ++cache.readiness.counts[static_cast<size_t>(visual_class)];
      cache.readiness_by_column[key] = visual_class;
      const bool now = IsUnfinishedFocusColumnVisual(visual_class);
      const bool was = cache.unfinished_keys.count(key) != 0;
      if (now == was)
        return;
      if (now)
      {
        cache.unfinished_keys.insert(key);
        ++count;
      }
      else
      {
        cache.unfinished_keys.erase(key);
        --count;
      }
    });
    cache.count = std::max(0, count);
    cache.dirty_cols.clear();
    ++cache.prep_incremental_n;
    refresh_data_mesh_census();
    LastUnfinishedVisualSample = cache.count;
    LastUnfinishedVisualSampleValid = true;
    note_detail_trace("incremental", rechecked, dirty_source_n,
                      dirty_source_n);
    return cache.count;
  }
  // Sliding-window reuse when moving focus or resizing with significant
  // overlap: ClassifyFocusColumnVisual depends only on (cx, cz), the shared
  // vertical band [band_cy0, band_cy1], and whether horiz_from_focus <= 1.
  if (cache.valid && band_matches && cache.radius >= 0)
  {
    const int old_min_x = cache.focus.x - cache.radius;
    const int old_max_x = cache.focus.x + cache.radius;
    const int old_min_z = cache.focus.z - cache.radius;
    const int old_max_z = cache.focus.z + cache.radius;
    const int new_min_x = focus_ground_chunk.x - radius_chunks;
    const int new_max_x = focus_ground_chunk.x + radius_chunks;
    const int new_min_z = focus_ground_chunk.z - radius_chunks;
    const int new_max_z = focus_ground_chunk.z + radius_chunks;
    const int ov_x =
        std::max(0, std::min(old_max_x, new_max_x) - std::max(old_min_x, new_min_x) + 1);
    const int ov_z =
        std::max(0, std::min(old_max_z, new_max_z) - std::max(old_min_z, new_min_z) + 1);
    const int new_ring_cols = (2 * radius_chunks + 1) * (2 * radius_chunks + 1);
    if (ov_x * ov_z * 4 >= new_ring_cols)
    {
      const glm::ivec3 old_focus = cache.focus;
      const int old_radius = cache.radius;
      int count = cache.count;
      std::size_t work_n = 0;
      const std::size_t dirty_source_n = cache.dirty_cols.size();
      auto reclassify_col = [&](int cx, int cz)
      {
        const int rdx = cx - focus_ground_chunk.x;
        const int rdz = cz - focus_ground_chunk.z;
        if (std::abs(rdx) > radius_chunks || std::abs(rdz) > radius_chunks)
        {
          return;
        }
        const uint64_t key = PackUnfinishedColKey(cx, cz);
        const FocusColumnVisualClass visual_class =
            ClassifyFocusColumnVisual(*this, focus_ground_chunk, rdx, rdz);
        ++work_n;
        const auto old_it = cache.readiness_by_column.find(key);
        if (old_it != cache.readiness_by_column.end())
        {
          const FocusColumnVisualClass was_class = old_it->second;
          if (was_class != FocusColumnVisualClass::Count)
          {
            int &old_count = cache.readiness.counts[static_cast<size_t>(was_class)];
            old_count = std::max(0, old_count - 1);
          }
          old_it->second = visual_class;
        }
        else
        {
          cache.readiness_by_column.emplace(key, visual_class);
        }
        ++cache.readiness.counts[static_cast<size_t>(visual_class)];
        const bool now = IsUnfinishedFocusColumnVisual(visual_class);
        const bool was = cache.unfinished_keys.count(key) != 0;
        if (now != was)
        {
          if (now)
          {
            cache.unfinished_keys.insert(key);
            ++count;
          }
          else
          {
            cache.unfinished_keys.erase(key);
            --count;
          }
        }
      };

      for (auto it = cache.readiness_by_column.begin();
           it != cache.readiness_by_column.end();)
      {
        const int cx = static_cast<int>(static_cast<uint32_t>(it->first >> 32));
        const int cz = static_cast<int>(static_cast<uint32_t>(it->first));
        if (cx < new_min_x || cx > new_max_x || cz < new_min_z || cz > new_max_z)
        {
          const FocusColumnVisualClass was_class = it->second;
          if (was_class != FocusColumnVisualClass::Count)
          {
            int &old_count = cache.readiness.counts[static_cast<size_t>(was_class)];
            old_count = std::max(0, old_count - 1);
          }
          if (cache.unfinished_keys.erase(it->first) > 0)
          {
            --count;
          }
          it = cache.readiness_by_column.erase(it);
        }
        else
        {
          ++it;
        }
      }

      if (!cache.dirty_cols.empty())
      {
        visual_cache::VisitChanges(
            cache.dirty_cols, focus_ground_chunk.x, focus_ground_chunk.z,
            radius_chunks, [&](int rdx, int rdz)
        {
          const int cx = focus_ground_chunk.x + rdx;
          const int cz = focus_ground_chunk.z + rdz;
          if (std::abs(cx - old_focus.x) <= old_radius &&
              std::abs(cz - old_focus.z) <= old_radius)
          {
            reclassify_col(cx, cz);
          }
        });
      }

      // Columns entering or leaving the inner 3x3 around focus may switch
      // between full-column and camera-band height checks.
      if (old_focus.x != focus_ground_chunk.x ||
          old_focus.z != focus_ground_chunk.z)
      {
        for (int oz = -1; oz <= 1; ++oz)
        {
          for (int ox = -1; ox <= 1; ++ox)
          {
            const int ocx = old_focus.x + ox;
            const int ocz = old_focus.z + oz;
            if (std::abs(ocx - old_focus.x) <= old_radius &&
                std::abs(ocz - old_focus.z) <= old_radius)
            {
              reclassify_col(ocx, ocz);
            }
            const int ncx = focus_ground_chunk.x + ox;
            const int ncz = focus_ground_chunk.z + oz;
            if (std::abs(ncx - old_focus.x) <= old_radius &&
                std::abs(ncz - old_focus.z) <= old_radius &&
                (std::abs(ncx - old_focus.x) > 1 ||
                 std::abs(ncz - old_focus.z) > 1))
            {
              reclassify_col(ncx, ncz);
            }
          }
        }
      }

      for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
      {
        for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
        {
          const int cx = focus_ground_chunk.x + dx;
          const int cz = focus_ground_chunk.z + dz;
          if (std::abs(cx - old_focus.x) <= old_radius &&
              std::abs(cz - old_focus.z) <= old_radius)
          {
            continue;
          }
          reclassify_col(cx, cz);
        }
      }

      cache.focus = focus_ground_chunk;
      cache.radius = radius_chunks;
      cache.band_cy0 = current_band_cy0;
      cache.band_cy1 = current_band_cy1;
      cache.count = std::max(0, count);
      cache.dirty_cols.clear();
      ++cache.prep_incremental_n;
      refresh_data_mesh_census();
      LastUnfinishedVisualSample = cache.count;
      LastUnfinishedVisualSampleValid = true;
      note_detail_trace("slide", work_n, static_cast<std::size_t>(new_ring_cols),
                        dirty_source_n);
      return cache.count;
    }
  }
  int unfinished = 0;
  cache.unfinished_keys.clear();
  cache.readiness.counts = {};
  cache.readiness_by_column.clear();
  cache.readiness_by_column.reserve(
      static_cast<size_t>((2 * radius_chunks + 1) * (2 * radius_chunks + 1)));
  cache.unfinished_keys.reserve(static_cast<size_t>(
      (2 * radius_chunks + 1) * (2 * radius_chunks + 1) / 4));
  std::size_t classified_columns = 0;
  for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
  {
    for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
    {
      const uint64_t key = PackUnfinishedColKey(focus_ground_chunk.x + dx,
                                                focus_ground_chunk.z + dz);
      const FocusColumnVisualClass visual_class =
          ClassifyFocusColumnVisual(*this, focus_ground_chunk, dx, dz);
      ++classified_columns;
      ++cache.readiness.counts[static_cast<size_t>(visual_class)];
      cache.readiness_by_column.emplace(key, visual_class);
      if (IsUnfinishedFocusColumnVisual(visual_class))
      {
        ++unfinished;
        cache.unfinished_keys.insert(key);
      }
    }
  }
  cache.valid = true;
  cache.focus = focus_ground_chunk;
  cache.radius = radius_chunks;
  cache.band_cy0 = current_band_cy0;
  cache.band_cy1 = current_band_cy1;
  cache.count = unfinished;
  cache.dirty_cols.clear();
  ++cache.prep_full_n;
  refresh_data_mesh_census();
  LastUnfinishedVisualSample = unfinished;
  LastUnfinishedVisualSampleValid = true;
  note_detail_trace("full", classified_columns, classified_columns, 0);
  return unfinished;
}

std::optional<int> UWorld::RecheckInnerMissingMeshes(glm::ivec3 focus, int radius) const
{
  auto &cache = UnfinishedVisualCache;
  const auto checked = visual_cache::RecheckInnerMissing(
      cache, focus.x, focus.z, radius, FocusColumnVisualClass::MissingMesh,
      [&](int dx, int dz) { return ClassifyFocusColumnVisual(*this, focus, dx, dz); },
      IsUnfinishedFocusColumnVisual);
  if (!checked)
    return std::nullopt;
  ++cache.prep_calls_n;
  ++cache.prep_incremental_n;
  return cache.count;
}

FocusRingVisualCensus UWorld::GetFocusRingVisualCensus() const
{
  FocusRingVisualCensus census = UnfinishedVisualCache.readiness;
  // The periodic trace only sees census refreshes. Record the live state
  // of inner misses when the cached sample is consumed, including frames
  // that reuse it. This probe must never refresh or repair the cache.
  if (StreamingFrameEpoch && TraceMeshOwners() && MeshService &&
      census.Get(FocusColumnVisualClass::MissingMesh))
  {
    const auto &cache = UnfinishedVisualCache;
    const auto focus = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
    const int rd = GetStreamingFocusRadius() - 1;
    if (cache.valid && cache.radius == rd + 1 && cache.focus.x == focus.x &&
        cache.focus.z == focus.z)
    {
      const auto now = std::chrono::steady_clock::now();
      for (const auto key : cache.unfinished_keys)
      {
        const auto it = cache.readiness_by_column.find(key);
        if (it == cache.readiness_by_column.end() ||
            it->second != FocusColumnVisualClass::MissingMesh)
          continue;
        const int cx = static_cast<int32_t>(key >> 32);
        const int cz = static_cast<int32_t>(key);
        if (std::abs(int64_t(cx) - focus.x) <= rd && std::abs(int64_t(cz) - focus.z) <= rd)
          LogMeshOwnerColumn(*this, cache.focus, cx, cz, "MeshOwnerFrame", now);
      }
    }
  }
  if (census.data_mesh_valid &&
      StreamingFrameEpoch >= UnfinishedVisualCache.data_mesh_sample_frame_epoch)
  {
    census.data_mesh_sample_age_frames =
        StreamingFrameEpoch -
        UnfinishedVisualCache.data_mesh_sample_frame_epoch;
  }
  return census;
}

bool UWorld::HasStablePublishedFaceDebt(glm::ivec3 coord) const
{
  if (!MeshService)
  {
    return false;
  }
  const UChunkRenderDemandStore &demand = GetRenderDemandStore();
  const ChunkRenderDemandRecord *active_demand = demand.Find(coord);
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
  const uint64_t mesh_revision = MeshService->GetChunkMeshRevision(coord);
  const uint64_t world_epoch =
      MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const MeshPublishRevs published =
      MeshService->GetCache().GetMeshPublishRevs(coord);
  const bool demand_identity_matches =
      !active_demand || (active_demand->world_epoch == world_epoch && chunk &&
                         active_demand->incarnation == chunk->GetIncarnation());
  const bool coverage_waits_on_face_debt =
      active_demand && (active_demand->desired_coverage_gen ==
                            active_demand->published_coverage_gen ||
                        (active_demand->desired_coverage_gen >
                             active_demand->published_coverage_gen &&
                         active_demand->face_debt_mask != 0));
  if (chunk && active_demand && demand_identity_matches &&
      active_demand->face_debt_mask != 0 && coverage_waits_on_face_debt &&
      !active_demand->retained_awaiting_successor &&
      !MeshService->IsSoftDeferHeld(coord) &&
      MeshService->HasGreedyMesh(coord) &&
      !MeshService->IsChunkMeshDirty(coord) &&
      !MeshService->IsRemeshAfterApplyPending(coord) &&
      !MeshService->HasInflightMeshBuild(coord) &&
      !MeshService->IsGpuExtractInFlight(coord) &&
      !MeshService->IsPendingGpuApply(coord) && mesh_revision != 0 &&
      mesh_revision == published.geom_rev &&
      active_demand->desired_geom_rev == published.geom_rev &&
      active_demand->published_geom_rev == published.geom_rev &&
      active_demand->desired_light_rev == published.light_rev &&
      active_demand->published_light_rev == published.light_rev &&
      chunk->GetLightFieldRevision() == published.light_rev)
  {
    return true;
  }
  return false;
}

void UWorld::EnsureVisualRepairDirtyPriority(glm::ivec3 coord)
{
  if (!MeshService || HasCurrentOccludedSlicePublication(coord) ||
      HasStablePublishedFaceDebt(coord))
  {
    // RepairFaceDebt owns both target-local overlay debt and peer-face debt. A
    // current published mesh (drawable or not) with coverage lag caused only by
    // unresolved face debt has no changed mesh input to consume. Re-admitting
    // it through generic FirstMesh repair cannot close that dependency while
    // peer inputs are unchanged. A lifecycle stage such as Admitted is not
    // itself a concrete mesh owner; the Dirty, in-flight, capture, and GPU
    // checks above determine whether executable work exists. Keep the visual
    // obligation open, but avoid advancing the same geometry revision on every
    // census. A peer incarnation/coverage change is still handled by
    // RepairFaceDebt; local geometry or light changes fail the revision checks
    // above and admit a real rebuild.
    return;
  }
  // Dark-mesh commit applies this same column-wide gate. Generic visual repair
  // must not recreate Dirty immediately after that rejection: relight owns the
  // executable successor until the gate opens.
  if (!ShouldAdmitVisualMeshRepairUnderLitGate(
          MeshService->GetCache().ShouldDeferMeshRepairUntilLit(coord)))
  {
    return;
  }
  UChunkRenderDemandStore &demand = GetRenderDemandStore();
  const ChunkRenderDemandRecord *active_demand = demand.Find(coord);
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
  const uint64_t mesh_revision = MeshService->GetChunkMeshRevision(coord);
  const uint64_t world_epoch =
      MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const MeshPublishRevs published =
      MeshService->GetCache().GetMeshPublishRevs(coord);
  const bool demand_identity_matches =
      !active_demand || (active_demand->world_epoch == world_epoch && chunk &&
                         active_demand->incarnation == chunk->GetIncarnation());
  const bool requeue_existing_target = chunk && demand_identity_matches &&
                                       mesh_revision != 0 &&
                                       mesh_revision > published.geom_rev;
  if (requeue_existing_target)
  {
    // The current mesh revision is already newer than the published mesh.
    // Re-admit that outstanding target even if its demand record has not been
    // created yet; advancing it on each retry lets repair producers outrun the
    // scheduler when a gate temporarily removes the Dirty owner.
    MeshService->RequeueDirtyPriority(
        coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
    // RequeueDirtyPriority preserves the revision, but a drawable predecessor
    // is routed to RemeshQ by MarkDirtyPriorityImpl. Keep this admitted visible
    // geometry debt in the priority Remesh lane so repeated FirstMesh demand
    // cannot leave it behind the ordinary remesh backlog.
    if (MeshService->HasDrawableGreedyMesh(coord))
    {
      (void)MeshService->GetCache().PrioritizeVisibleLightRepairRemesh(coord);
    }
  }
  else
  {
    MeshService->MarkDirtyPriority(
        coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
    // MarkDirtyPriority routes an existing drawable mesh into RemeshQ. Give
    // this newly-created visible repair the same lane priority as a requeued
    // target; if an active build owns it, DirtySet carries that priority into
    // the deferred RemeshAfterApply ticket.
    if (MeshService->HasDrawableGreedyMesh(coord))
    {
      (void)MeshService->GetCache().PrioritizeVisibleLightRepairRemesh(coord);
    }
  }
}

ColumnWorldRecordDomain UWorld::ReadWorldRecordDomain(int max_n) const noexcept
{
  return {ColumnRecords.ReadBirthSource(), &UnfinishedVisualCache.unfinished_keys,
          &PendingLightBeforeMesh, UnfinishedVisualCache.unfinished_keys.size(),
          PendingLightBeforeMesh.size(), ProceduralTemplate.MinHeight,
          ProceduralTemplate.MaxHeight, max_n,
          GetLastMovementSpeed() > ProceduralTemplate.MovementPrefetchThreshold};
}

int UWorld::AdmitUnfinishedVisualDemand(int max_n)
{
  // Avoid retrying an unpublished slice every frame after an actual attempt.
  constexpr double kUnownedGeometryOwnerRetryCooldownMs = 2000.0;
  constexpr double kUnownedGeometryDeniedRetryCooldownMs = 250.0;
  if (max_n <= 0 || !MeshService)
  {
    return 0;
  }
  const auto &raw_keys = UnfinishedVisualCache.unfinished_keys;
  const bool moving = GetLastMovementSpeed() > ProceduralTemplate.MovementPrefetchThreshold;
  if (raw_keys.empty() && PendingLightBeforeMesh.empty() && !moving)
  {
    return 0;
  }
  // A39 P2: focus-near first + CapDirtyAdmitUnderThrash (not Kick).
  const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_g = UChunkManager::WorldToChunk(focus_block);
  std::vector<uint64_t> keys(raw_keys.begin(), raw_keys.end());
  std::unordered_set<uint64_t> key_set(keys.begin(), keys.end());
  // The unfinished-visual census is column-level. A column can look ready
  // because one vertical slice has a drawable mesh while another visible
  // slice still carries PendingLightBeforeMesh. Keep that exact light debt in
  // the bounded near repair pass instead of letting the census hide it.
  for (const auto &pending_entry : PendingLightBeforeMesh)
  {
    const glm::ivec2 column = pending_entry.first;
    const auto horiz = ChunkRepairHorizontalDistance(column, {focus_g.x, focus_g.z});
    if (horiz > ColumnWorldRecordDomain::Approach)
    {
      continue;
    }
    const uint64_t key = PackUnfinishedColKey(column.x, column.y);
    if (key_set.insert(key).second)
    {
      keys.push_back(key);
    }
  }
  std::sort(keys.begin(), keys.end(),
            [&](uint64_t a, uint64_t b)
            {
              const int ax = static_cast<int>(static_cast<uint32_t>(a >> 32));
              const int az = static_cast<int>(static_cast<uint32_t>(a));
              const int bx = static_cast<int>(static_cast<uint32_t>(b >> 32));
              const int bz = static_cast<int>(static_cast<uint32_t>(b));
              const auto da = ChunkRepairHorizontalDistance({ax, az}, {focus_g.x, focus_g.z});
              const auto db = ChunkRepairHorizontalDistance({bx, bz}, {focus_g.x, focus_g.z});
              if (da != db)
              {
                return da < db;
              }
              return a < b;
            });
  static uint64_t s_last_dirty_dropped_watermark = 0;
  const uint64_t dropped_now = GetPhysicsTelemetry().DirtyDropped;
  const int dropped_recent = static_cast<int>(std::min<uint64_t>(
      100000ull, dropped_now - s_last_dirty_dropped_watermark));
  s_last_dirty_dropped_watermark = dropped_now;
  const int unfinished = int(std::min<size_t>(keys.size(), INT_MAX));
  const int base =
      (std::min)(64, (std::max)(max_n, (std::max)(8, unfinished / 2)));
  const int budget = CapDirtyAdmitUnderThrash(
      base, GetPhysicsTelemetry().VisibleBlackFullyDarkRepairN, dropped_recent,
      /*dropped_soft_cap=*/800);
  // A bounded visible relight admission may evict far work. Protect only the
  // immediate near-FOV ring; protecting the wider lit ring also protected
  // farther candidates that should yield their FIFO slots to nearer holes.
  std::vector<glm::ivec2> protected_visible_columns;
  protected_visible_columns.reserve(keys.size());
  for (const uint64_t key : keys)
  {
    const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
    const int cz = static_cast<int>(static_cast<uint32_t>(key));
    const auto horiz = ChunkRepairHorizontalDistance({cx, cz}, {focus_g.x, focus_g.z});
    if (horiz <= kVisualStageNearFovHoriz)
    {
      protected_visible_columns.emplace_back(cx, cz);
    }
  }
  std::unordered_set<glm::ivec2, IVec2Hash> first_mesh_visible_relight_columns;
  constexpr size_t kFirstMeshVisibleRelightLimit = 8;
  UChunkRenderDemandStore &demand = GetRenderDemandStore();
  const double demand_now_ms = VisualObligationNowMs();
  const auto retry_on_cooldown = [&](glm::ivec3 coord, uint64_t revision)
  {
    const auto *rec = demand.Find(coord);
    if (!rec || rec->unowned_geometry_retry_geom_rev != revision ||
        rec->last_unowned_geometry_retry_ms <= 0.0)
      return false;
    const double cooldown = rec->unowned_geometry_retry_cooldown_ms > 0.0
                                ? rec->unowned_geometry_retry_cooldown_ms
                                : kUnownedGeometryOwnerRetryCooldownMs;
    return demand_now_ms - rec->last_unowned_geometry_retry_ms < cooldown;
  };
  const auto has_deferred_visible_relight = [&](glm::ivec2 block_key)
  {
    return Persistence &&
           Persistence->GetTerrainColumnRelightQueueInfo(block_key)
               .deferred_visible;
  };
  const auto has_live_slice_owner = [&](glm::ivec3 coord)
  {
    const glm::ivec2 column(coord.x, coord.z);
    const glm::ivec2 block_key(coord.x * CHUNK_SIZE, coord.z * CHUNK_SIZE);
    const bool mesh_in_flight = MeshService->IsRemeshAfterApplyPending(coord) ||
                                MeshService->HasInflightMeshBuild(coord) ||
                                MeshService->IsGpuExtractInFlight(coord) ||
                                MeshService->IsPendingGpuApply(coord);
    // PendingLightBeforeMesh is debt state, not an executable owner. Treating
    // an orphaned debt as live work skipped the defer branch forever and left
    // FirstMesh Dirty queued while no relight existed to clear the debt.
    const bool relight_owned =
        IsAsyncRelightColumnInFlight(column) ||
        (Persistence && Persistence->IsTerrainColumnRelightQueued(block_key)) ||
        has_deferred_visible_relight(block_key);
    return mesh_in_flight || relight_owned;
  };
  const auto has_slice_work_owner = [&](glm::ivec3 coord)
  {
    return MeshService->IsChunkMeshDirty(coord) || has_live_slice_owner(coord);
  };
  const auto mark_slice_dirty_without_reordering_first_mesh =
      [&](glm::ivec3 coord)
  {
    int32_t queue_index = -1;
    int32_t queue_size = 0;
    // This admission pass revisits the same unresolved census every frame.
    // Re-promoting its already queued FirstMesh item resets its queue age
    // and lets a later batch of repeated demands rotate ahead of older
    // visible holes. Keep those existing owners in place; new work and
    // remesh-to-first-mesh promotions still use the normal priority path.
    if (MeshService->GetCache().GetDirtyQueueTrace(coord, queue_index,
                                                   queue_size) == 1)
    {
      return;
    }
    EnsureVisualRepairDirtyPriority(coord);
  };
  const int max_y = ProceduralTemplate.MaxHeight;
  const int cy0 = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  const size_t vertical_slice_count = cy1 >= cy0
      ? static_cast<size_t>(static_cast<int64_t>(cy1) - cy0 + 1)
      : 0;
  std::unordered_map<uint64_t, int> outer_reserved_target_cy;
  std::unordered_map<uint64_t, bool> outer_reserved_geometry_debt;
  std::unordered_map<uint64_t, uint8_t> outer_relight_admission_results;
  std::vector<uint64_t> outer_reserved_keys;
  size_t outer_candidate_count = 0;
  size_t outer_light_candidate_count = 0;
  size_t outer_geometry_candidate_count = 0;
  size_t outer_selected_light_count = 0;
  size_t outer_selected_geometry_count = 0;
  size_t outer_reserved_slots = 0;
  if (budget > 0)
  {
    glm::vec2 forward = GetLastMovementDirXz();
    if (GetLastMovementSpeed() <=
            ProceduralTemplate.MovementPrefetchThreshold ||
        glm::length(forward) <= 0.01f)
    {
      if (const auto camera = GetCurrentCameraView())
      {
        const glm::vec3 front = camera->GetFront();
        forward = glm::vec2(front.x, front.z);
      }
    }
    const float forward_len = glm::length(forward);
    if (forward_len > 0.01f)
    {
      forward /= forward_len;
      const int approach_ring = kVisualStageFirstMeshRelightForwardHoriz;
      const int pending_light_ring_min =
          kVisualStageFirstMeshRelightApproachHoriz;
      const int geometry_debt_ring_min = kVisualStageNearFovHoriz;
      const int camera_band_min =
          int(std::max<int64_t>(ProceduralTemplate.MinHeight, int64_t(focus_block.y) - CHUNK_SIZE));
      const int camera_band_max =
          int(std::min<int64_t>(max_y, int64_t(focus_block.y) + CHUNK_SIZE * 2));
      const int camera_cy_min =
          std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
                   FloorDiv(camera_band_min, CHUNK_SIZE));
      const int camera_cy_max =
          std::min(cy1, FloorDiv(camera_band_max, CHUNK_SIZE));
      struct OuterCandidate
      {
        uint64_t key{0};
        int cy{-1};
        float forward_score{0.0f};
        float forward_distance{0.0f};
        bool settled_geometry_debt{false};
      };
      std::vector<OuterCandidate> candidates;
      std::unordered_set<uint64_t> candidate_columns;
      candidate_columns.reserve(64);
      // The unfinished visual cache is intentionally limited to the lit
      // drawable work radius (currently h4). Discover forward relight debt
      // from its pending-light owner starting at h5, the ordinary approach
      // ring whose global FIFO admissions can be saturated.
      if (Persistence && RequiresLightingLitGate())
      {
        for (const auto &pending_entry : PendingLightBeforeMesh)
        {
          const glm::ivec2 column = pending_entry.first;
          const int cx = column.x;
          const int cz = column.y;
          const int64_t dx = int64_t(cx) - focus_g.x;
          const int64_t dz = int64_t(cz) - focus_g.z;
          const auto horiz = (std::max)(std::abs(dx), std::abs(dz));
          if (horiz < pending_light_ring_min || horiz > approach_ring)
          {
            continue;
          }
          const glm::vec2 to_column(static_cast<float>(dx),
                                    static_cast<float>(dz));
          const float distance = glm::length(to_column);
          if (distance <= 0.01f)
          {
            continue;
          }
          const float forward_score = glm::dot(to_column / distance, forward);
          if (forward_score < 0.5f)
          {
            continue;
          }
          const auto origin = RepairChunkBlockOrigin(glm::ivec3(cx, 0, cz));
          if (!origin) continue;
          const glm::ivec2 block_key(origin->x, origin->z);
          if (Persistence->IsTerrainColumnRelightQueued(block_key) ||
              IsAsyncRelightColumnInFlight(column))
          {
            continue;
          }

          int target_cy = kNoChunkSlice;
          int64_t best_vertical_distance = INT64_MAX;
          for (int cy = camera_cy_min; cy <= camera_cy_max; ++cy)
          {
            const glm::ivec3 coord(cx, cy, cz);
            const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
            if (!chunk || chunk->GetNonAirCount() <= 0 ||
                MeshService->IsPendingGpuApply(coord) ||
                MeshService->HasInflightMeshBuild(coord) ||
                (RequiresLightingLitGate() &&
                 HasCurrentChunkSliceLightSettlement(coord)))
            {
              continue;
            }
            // A retained drawable is not proof that pending light is
            // satisfied. The exact settled-light check above owns this gate;
            // keep stale drawables eligible for their relight successor.
            const int slice_min_y = cy * CHUNK_SIZE;
            const int slice_max_y =
                std::min(max_y, slice_min_y + (CHUNK_SIZE - 1));
            if (slice_max_y < pending_entry.second.min_y ||
                slice_min_y > pending_entry.second.max_y)
            {
              continue;
            }
            const int64_t vertical_distance =
                focus_block.y < slice_min_y
                    ? int64_t(slice_min_y) - focus_block.y
                    : (focus_block.y > slice_max_y ? int64_t(focus_block.y) - slice_max_y
                                                   : 0);
            if (vertical_distance < best_vertical_distance)
            {
              target_cy = cy;
              best_vertical_distance = vertical_distance;
            }
          }
          if (target_cy != kNoChunkSlice)
          {
            const uint64_t key = PackUnfinishedColKey(cx, cz);
            if (candidate_columns.insert(key).second)
            {
              const float forward_distance = glm::dot(to_column, forward);
              candidates.push_back(
                  {key, target_cy, forward_score, forward_distance, false});
            }
          }
        }
      }

      // The h4 census can report Ready for a drawable predecessor even after
      // its ordinary remesh was shed. Recover that exact revision at h2–h4
      // before it reaches the camera, sharing the existing h5–h7 slots.
      // Leave ordinary census and pending-light columns in their own order.
      for (int dz = -approach_ring; dz <= approach_ring; ++dz)
      {
        for (int dx = -approach_ring; dx <= approach_ring; ++dx)
        {
          const int horiz = (std::max)(std::abs(dx), std::abs(dz));
          if (horiz < geometry_debt_ring_min || horiz > approach_ring)
          {
            continue;
          }
          const glm::vec2 to_column(static_cast<float>(dx),
                                    static_cast<float>(dz));
          const float distance = glm::length(to_column);
          if (distance <= 0.01f)
          {
            continue;
          }
          const float forward_score = glm::dot(to_column / distance, forward);
          if (forward_score < 0.5f)
          {
            continue;
          }
          const int cx = focus_g.x + dx;
          const int cz = focus_g.z + dz;
          if (!RepairChunkBlockOrigin(cx) || !RepairChunkBlockOrigin(cz)) continue;
          const uint64_t key = PackUnfinishedColKey(cx, cz);
          const bool inner = horiz <= kVisualStageLitDrawableHoriz;
          if (candidate_columns.count(key) != 0 ||
              (inner && key_set.count(key) != 0))
          {
            continue;
          }

          int target_cy = kNoChunkSlice;
          int64_t best_vertical_distance = INT64_MAX;
          for (int cy = camera_cy_min; cy <= camera_cy_max; ++cy)
          {
            const glm::ivec3 coord(cx, cy, cz);
            const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
            if (!chunk || chunk->IsAirOnly())
            {
              continue;
            }
            const uint64_t desired_geom =
                MeshService->GetChunkMeshRevision(coord);
            const MeshPublishRevs published =
                MeshService->GetCache().GetMeshPublishRevs(coord);
            if (desired_geom <= published.geom_rev ||
                has_slice_work_owner(coord) ||
                (inner && (!MeshService->HasDrawableGreedyMesh(coord) ||
                           !MeshService->HasMeshSatisfyingColumnReady(coord) ||
                           MeshService->GetCache().HasPendingCaptureWork(coord) ||
                           MeshService->GetCache().IsGeometryAwaitingLight(coord) ||
                           retry_on_cooldown(coord, desired_geom))) ||
                (RequiresLightingLitGate() &&
                 !HasCurrentChunkSliceLightSettlement(coord)))
            {
              continue;
            }
            const int slice_min_y = cy * CHUNK_SIZE;
            const int slice_max_y =
                std::min(max_y, slice_min_y + (CHUNK_SIZE - 1));
            const int64_t vertical_distance =
                focus_block.y < slice_min_y
                    ? int64_t(slice_min_y) - focus_block.y
                    : (focus_block.y > slice_max_y ? int64_t(focus_block.y) - slice_max_y
                                                   : 0);
            if (vertical_distance < best_vertical_distance)
            {
              target_cy = cy;
              best_vertical_distance = vertical_distance;
            }
          }
          if (target_cy != kNoChunkSlice)
          {
            candidate_columns.insert(key);
            const float forward_distance = glm::dot(to_column, forward);
            candidates.push_back(
                {key, target_cy, forward_score, forward_distance, true});
          }
        }
      }
      std::sort(candidates.begin(), candidates.end(),
                [](const OuterCandidate &a, const OuterCandidate &b)
                {
                  // Spend scarce outer slots on the nearest approaching
                  // columns first. With angle-only ranking, equal-direction
                  // candidates fell through to packed-key order, which put
                  // farther h6-h7 work ahead of the h5 visual frontier.
                  if (a.forward_distance != b.forward_distance)
                  {
                    return a.forward_distance < b.forward_distance;
                  }
                  if (a.forward_score != b.forward_score)
                  {
                    return a.forward_score > b.forward_score;
                  }
                  if (a.settled_geometry_debt != b.settled_geometry_debt)
                  {
                    return a.settled_geometry_debt;
                  }
                  return a.key < b.key;
                });
      outer_candidate_count = candidates.size();
      for (const OuterCandidate &candidate : candidates)
      {
        if (candidate.settled_geometry_debt)
        {
          ++outer_geometry_candidate_count;
        }
        else
        {
          ++outer_light_candidate_count;
        }
      }

      // Reserve at most two slots within this frame's existing admission
      // budget. Guarantee the nearest eligible light-debt candidate one slot
      // when present; use the remaining slot(s) for nearest forward work.
      const size_t outer_slots =
          std::min<size_t>(ColumnWorldRecordDomain::ForwardSlots, static_cast<size_t>(std::max(0, budget)));
      const size_t budget_slots = static_cast<size_t>(std::max(0, budget));
      const size_t insert_at =
          budget_slots > outer_slots
              ? std::min(keys.size(), budget_slots - outer_slots)
              : 0;
      std::vector<size_t> selected_candidate_indices;
      selected_candidate_indices.reserve(outer_slots);
      if (outer_slots > 0)
      {
        const auto nearest_light =
            std::find_if(candidates.begin(), candidates.end(),
                         [](const OuterCandidate &candidate)
                         { return !candidate.settled_geometry_debt; });
        if (nearest_light != candidates.end())
        {
          selected_candidate_indices.push_back(static_cast<size_t>(
              std::distance(candidates.begin(), nearest_light)));
        }
      }
      for (size_t i = 0; i < candidates.size() &&
                         selected_candidate_indices.size() < outer_slots;
           ++i)
      {
        if (std::find(selected_candidate_indices.begin(),
                      selected_candidate_indices.end(),
                      i) == selected_candidate_indices.end())
        {
          selected_candidate_indices.push_back(i);
        }
      }
      size_t inserted = 0;
      for (const size_t candidate_index : selected_candidate_indices)
      {
        const OuterCandidate &candidate = candidates[candidate_index];
        const auto key_it = std::find(keys.begin(), keys.end(), candidate.key);
        if (key_it != keys.end())
        {
          keys.erase(key_it);
        }
        const size_t position = std::min(insert_at + inserted, keys.size());
        keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(position),
                    candidate.key);
        outer_reserved_target_cy[candidate.key] = candidate.cy;
        outer_reserved_geometry_debt[candidate.key] =
            candidate.settled_geometry_debt;
        outer_reserved_keys.push_back(candidate.key);
        if (candidate.settled_geometry_debt)
        {
          ++outer_selected_geometry_count;
        }
        else
        {
          ++outer_selected_light_count;
        }
        ++inserted;
      }
      outer_reserved_slots = inserted;
    }
  }
  int admitted = 0;
  size_t outer_reserved_admissions = 0;
  const int ordinary_admission_limit =
      std::max(0, budget - static_cast<int>(outer_reserved_slots));
  for (uint64_t key : keys)
  {
    if (admitted >= budget)
    {
      break;
    }
    const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
    const int cz = static_cast<int>(static_cast<uint32_t>(key));
    if (!RepairChunkBlockOrigin(cx) || !RepairChunkBlockOrigin(cz)) continue;
    const auto col_horiz = ChunkRepairHorizontalDistance({cx, cz}, {focus_g.x, focus_g.z});
    const auto outer_target = outer_reserved_target_cy.find(key);
    const bool outer_reserved_column =
        outer_target != outer_reserved_target_cy.end();
    if (!outer_reserved_column && admitted >= ordinary_admission_limit)
    {
      continue;
    }
    const bool within_first_mesh_relight_horizon =
        col_horiz <= kVisualStageFirstMeshRelightApproachHoriz ||
        outer_reserved_column;
    const int y_cap = (col_horiz <= 2) ? 2 : 1;
    // Beyond two chunks we can admit only one slice per column. A pristine
    // air slice at camera height must not use that slot ahead of the missing
    // surface below it. Keep edits, retained draws and lighting debt eligible
    // in the original order, and always honor an explicit reserved target.
    const auto visual = UnfinishedVisualCache.readiness_by_column.find(key);
    const bool single_slot_missing = y_cap == 1 && !outer_reserved_column &&
        visual != UnfinishedVisualCache.readiness_by_column.end() &&
        visual->second == FocusColumnVisualClass::MissingMesh;
    struct SliceCandidate
    {
      int cy;
      bool idle_air;
    };
    std::vector<SliceCandidate> ys;
    // Chunk coordinates can be negative. Reserve the number of slices in
    // the configured range, not an upper coordinate converted to size_t.
    ys.reserve(vertical_slice_count);
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      if (outer_reserved_column && col_horiz <= kVisualStageLitDrawableHoriz &&
          cy != outer_target->second)
        continue;
      const glm::ivec3 coord(cx, cy, cz);
      const auto *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
      if (!chunk)
      {
        continue;
      }
      const auto &cache = MeshService->GetCache();
      const bool idle_air = single_slot_missing && chunk->IsAirOnly() &&
          !MeshService->GetChunkMeshRevision(coord) &&
          !cache.HasGreedyMesh(coord) && !cache.HasLiveGpuDraw(coord) &&
          !cache.IsDeferMeshUntilLit(coord) && !cache.IsGeometryAwaitingLight(coord);
      ys.push_back({cy, idle_air});
    }
    std::sort(ys.begin(), ys.end(),
              [&](const SliceCandidate &lhs, const SliceCandidate &rhs)
              {
                if (lhs.idle_air != rhs.idle_air)
                  return !lhs.idle_air;
                const int a = lhs.cy, b = rhs.cy;
                if (outer_reserved_column)
                {
                  if (a == outer_target->second)
                  {
                    return b != outer_target->second;
                  }
                  if (b == outer_target->second)
                  {
                    return false;
                  }
                }
                return std::abs(a - focus_g.y) < std::abs(b - focus_g.y);
              });
    int y_taken = 0;
    for (const auto &candidate : ys)
    {
      const int cy = candidate.cy;
      if (admitted >=
              (outer_reserved_column ? budget : ordinary_admission_limit) ||
          y_taken >= y_cap)
      {
        break;
      }
      const glm::ivec3 coord(cx, cy, cz);
      const bool outer_reserved_slice =
          outer_reserved_column && cy == outer_target->second;
      const auto consume_dirty_admit = [&]()
      {
        if (MeshService->TryConsumeDirtyAdmit())
        {
          return true;
        }
        if (outer_reserved_slice &&
            outer_reserved_admissions < outer_reserved_slots)
        {
          ++outer_reserved_admissions;
          return true;
        }
        return false;
      };
      const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord);
      if (!ch)
      {
        continue;
      }
      demand.BindIdentity(
          coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
          ch->GetIncarnation());
      const uint64_t current_mesh_revision =
          MeshService->GetChunkMeshRevision(coord);
      const MeshPublishRevs current_published_revs =
          MeshService->GetCache().GetMeshPublishRevs(coord);
      const bool geometry_revision_debt =
          current_mesh_revision > current_published_revs.geom_rev;
      const bool has_geometry_slice_owner = has_slice_work_owner(coord);
      // An untouched solid slice has revision 0 on both sides. Under red
      // pressure the ordinary remesh budget can stay at zero indefinitely.
      // At rest let an orphaned first publication on the approach ring use
      // the same bounded admission and retry cooldown as unpublished edits.
      // Keep unsettled lighting on its existing queue and retry cadence.
      const auto &mesh_cache = MeshService->GetCache();
      const bool first_publication_debt =
          !moving && !has_geometry_slice_owner &&
          col_horiz == GetStreamingFocusRadius() &&
          col_horiz <= kVisualStageFirstMeshRelightApproachHoriz &&
          current_mesh_revision == 0 && current_published_revs.geom_rev == 0 &&
          raw_keys.count(key) && !ch->IsAirOnly() &&
          !mesh_cache.HasGreedyMesh(coord) &&
          !mesh_cache.HasPendingCaptureWork(coord) &&
          !mesh_cache.IsGeometryAwaitingLight(coord) &&
          (!RequiresLightingLitGate() || HasCurrentChunkSliceLightSettlement(coord));
      const bool unowned_geometry_debt =
          (geometry_revision_debt && !has_geometry_slice_owner) || first_publication_debt;
      const bool approach_geometry_revision_debt =
          geometry_revision_debt &&
          col_horiz <= kVisualStageFirstMeshRelightApproachHoriz;
      // A drawable with an unpublished geometry revision is a repair
      // obligation, not ordinary approach-ring prefetch. Preserve the normal
      // dirty-admission budget, but let an otherwise unowned debt item in the
      // first-mesh relight approach ring use the bounded world-admission slot
      // below instead of retrying forever behind the h4-only fallback.
      const bool approach_geometry_debt =
          unowned_geometry_debt && col_horiz <= kVisualStageFirstMeshRelightApproachHoriz;
      const bool approach_owned_geometry_debt =
          geometry_revision_debt && has_geometry_slice_owner &&
          col_horiz <= kVisualStageFirstMeshRelightApproachHoriz;
      if (approach_geometry_revision_debt &&
          UJobStageTrace::VisualBlackTraceEnabled())
      {
        // Start the detailed lifecycle watch as soon as bounded admission
        // discovers this repair target. Renderer census can select the stale
        // face later in the frame, after earlier geometry-revision bumps have
        // already happened; without this early watch the trace has the final
        // revisions but misses the producers that advanced them.
        UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
      }
      if (approach_owned_geometry_debt &&
          MeshService->HasDrawableGreedyMesh(coord))
      {
        // An existing Dirty owner is real work, but its drawable successor may
        // be sitting in the ordinary RemeshQ lane after a world-streaming
        // commit. Promote that bounded h5 geometry debt in place so it does not
        // wait behind unrelated remeshes; this changes ordering, not the shared
        // mesh-work budget.
        (void)MeshService->GetCache().PrioritizeVisibleLightRepairRemesh(coord);
      }
      const auto note_unowned_geometry_retry_attempt = [&](const char *action)
      {
        if (!unowned_geometry_debt)
        {
          return;
        }
        const bool owner_after = has_slice_work_owner(coord);
        if (ChunkRenderDemandRecord *rec = demand.Find(coord))
        {
          // Keep an admitted owner behind the longer disappearance guard.
          // Budget denial gets only a short bounded retry delay, so it
          // cannot hide unpublished geometry for the full owner SLA.
          rec->last_unowned_geometry_retry_ms = demand_now_ms;
          rec->unowned_geometry_retry_geom_rev =
              MeshService->GetChunkMeshRevision(coord);
          rec->unowned_geometry_retry_cooldown_ms =
              owner_after ? kUnownedGeometryOwnerRetryCooldownMs
                          : kUnownedGeometryDeniedRetryCooldownMs;
        }
        if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
        {
          const auto &cache = MeshService->GetCache();
          const ChunkRenderDemandRecord *preview_demand = demand.Find(coord);
          const bool drawable = MeshService->HasDrawableGreedyMesh(coord);
          const bool provisional_light_preview =
              cache.HasProvisionalLightPreview(coord);
          const uint64_t field_light_rev = ch->GetLightFieldRevision();
          const uint64_t meshed_light_rev = cache.GetMeshedLightRevision(coord);
          int32_t dirty_queue_index = -1;
          int32_t dirty_queue_size = 0;
          const uint8_t dirty_queue_kind = cache.GetDirtyQueueTrace(
              coord, dirty_queue_index, dirty_queue_size);
          const glm::ivec2 column(coord.x, coord.z);
          const glm::ivec2 block_key(coord.x * CHUNK_SIZE,
                                     coord.z * CHUNK_SIZE);
          const bool mesh_inflight = MeshService->HasInflightMeshBuild(coord);
          const bool gpu_extract = MeshService->IsGpuExtractInFlight(coord);
          const bool gpu_pending = MeshService->IsPendingGpuApply(coord);
          const bool raa = MeshService->IsRemeshAfterApplyPending(coord);
          const bool capture_pending = cache.HasPendingCaptureWork(coord);
          const bool async_relight = IsAsyncRelightColumnInFlight(column);
          const bool persistence_relight =
              Persistence &&
              Persistence->IsTerrainColumnRelightQueued(block_key);
          const bool deferred_visible_relight =
              has_deferred_visible_relight(block_key);
          const bool flow_ticket =
              GetColumnFlowExecutor().HasRepairTicket(column);
          const ChunkRenderDemandRecord *retry_demand = demand.Find(coord);
          const uint64_t attempt_id =
              retry_demand && retry_demand->has_active_attempt
                  ? retry_demand->active_attempt_id
                  : 0;
          const int attempt_stage =
              retry_demand && retry_demand->has_active_attempt
                  ? static_cast<int>(retry_demand->active_stage)
                  : 0;
          CubatariumLogInfo(
              "RelightAudit",
              "unowned geometry debt retry coord=(" + std::to_string(coord.x) +
                  "," + std::to_string(coord.y) + "," +
                  std::to_string(coord.z) + ") focus=(" +
                  std::to_string(focus_g.x) + "," + std::to_string(focus_g.z) +
                  ") world_epoch=" +
                  std::to_string(cache.GetCaptureStore().WorldEpoch()) +
                  " incarnation=" + std::to_string(ch->GetIncarnation()) +
                  " action=" + action + " owner_after=" +
                  std::to_string(owner_after) + " retry_cooldown_ms=" +
                  std::to_string(owner_after
                                     ? kUnownedGeometryOwnerRetryCooldownMs
                                     : kUnownedGeometryDeniedRetryCooldownMs) +
                  " drawable=" + std::to_string(drawable) +
                  " provisional_light_preview=" +
                  std::to_string(provisional_light_preview) + " desired_geom=" +
                  std::to_string(current_mesh_revision) + " published_geom=" +
                  std::to_string(current_published_revs.geom_rev) +
                  " field_light_rev=" + std::to_string(field_light_rev) +
                  " meshed_light_rev=" + std::to_string(meshed_light_rev) +
                  " published_light_rev=" +
                  std::to_string(current_published_revs.light_rev) +
                  " settled=" +
                  std::to_string(preview_demand &&
                                 preview_demand->has_settled_light) +
                  ":" +
                  std::to_string(
                      preview_demand ? preview_demand->settled_light_rev : 0) +
                  " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
                  std::to_string(dirty_queue_index) + "/" +
                  std::to_string(dirty_queue_size) + " dirty_age_frames=" +
                  std::to_string(cache.GetDirtyQueueAgeFrames(coord)) +
                  " inflight=" + std::to_string(mesh_inflight) +
                  " raa=" + std::to_string(raa) +
                  " gpu_pending=" + std::to_string(gpu_pending) +
                  " gpu_extract=" + std::to_string(gpu_extract) +
                  " capture_pending=" + std::to_string(capture_pending) +
                  " relight_async=" + std::to_string(async_relight) +
                  " relight_persistence=" +
                  std::to_string(persistence_relight) + " relight_deferred=" +
                  std::to_string(deferred_visible_relight) +
                  " flow_ticket=" + std::to_string(flow_ticket) +
                  " attempt=" + std::to_string(attempt_id) + ":" +
                  std::to_string(attempt_stage));
        }
      };
      if (unowned_geometry_debt &&
          retry_on_cooldown(coord, current_mesh_revision))
      {
        continue;
      }
      if (const ChunkRenderDemandRecord *rec = demand.Find(coord))
      {
        if (rec->has_active_attempt)
        {
          const auto st = static_cast<uint8_t>(rec->active_stage);
          if (st >= static_cast<uint8_t>(JobStage::Admitted) &&
              st <= static_cast<uint8_t>(JobStage::Uploaded))
          {
            // Demand stage alone is not a live owner: earlier paths could
            // mark Admitted even when MarkDirtyPriority was gated/deduped.
            // Keep the attempt only while its exact mesh slice or owning
            // column has a concrete mesh/relight queue owner. Generic
            // column progress alone does not keep a dead attempt alive.
            const glm::ivec2 column(coord.x, coord.z);
            const glm::ivec2 block_key(coord.x * CHUNK_SIZE,
                                       coord.z * CHUNK_SIZE);
            const bool mesh_in_flight =
                MeshService->IsRemeshAfterApplyPending(coord) ||
                MeshService->HasInflightMeshBuild(coord) ||
                MeshService->IsGpuExtractInFlight(coord) ||
                MeshService->IsPendingGpuApply(coord);
            const bool relight_queued_or_inflight =
                IsAsyncRelightColumnInFlight(column) ||
                (Persistence &&
                 Persistence->IsTerrainColumnRelightQueued(block_key)) ||
                has_deferred_visible_relight(block_key);
            const bool deferred_without_light_owner =
                !mesh_in_flight &&
                MeshService->GetCache().IsDeferMeshUntilLit(coord) &&
                !relight_queued_or_inflight;
            const bool dirty_only = (MeshService->IsChunkMeshDirty(coord) &&
                                     !has_live_slice_owner(coord)) ||
                                    deferred_without_light_owner;
            if (has_slice_work_owner(coord) && !dirty_only)
            {
              continue;
            }
            const double since_progress_ms =
                rec->last_progress_ms > 0.0
                    ? demand_now_ms - rec->last_progress_ms
                    : (rec->attempt_created_ms > 0.0
                           ? demand_now_ms - rec->attempt_created_ms
                           : 0.0);
            // A queued owner can disappear between admission and execution.
            // Give ordinary work the existing light-repair SLA to reappear;
            // a mesh held by defer-until-lit cannot execute and must not delay
            // recovery when its concrete relight owner is gone. An unpublished
            // geometry revision with no concrete owner is retried through the
            // per-slice cooldown above, so cruise flight can recover promptly
            // without repeatedly reminting work every frame.
            if (since_progress_ms < kLightRepairSlaMs &&
                !deferred_without_light_owner && !unowned_geometry_debt)
            {
              continue;
            }
            (void)demand.NoteInstallResult(
                coord, InstallResult::CancelledSuperseded,
                /*published_geom_rev=*/0, /*published_light_rev=*/0,
                rec->active_attempt_id);
          }
        }
      }
      // Demand geometry and published geometry are MeshRevisions values, not
      // Chunk content revisions (the two counters are independent).
      uint64_t desired_geom = MeshService->GetChunkMeshRevision(coord);
      uint64_t desired_light = ch->GetLightFieldRevision();
      // Use the same current-settlement proof as the renderer. A zero-change
      // relight can settle revision zero; column LitReady is not a reason to
      // reopen debt for this already-computed slice.
      const bool slice_light_settled =
          HasCurrentChunkSliceLightSettlement(coord);
      const MeshPublishRevs pub_early =
          MeshService->GetCache().GetMeshPublishRevs(coord);
      // Do not invent a mismatch when a published mesh already has a source
      // rev.
      if (desired_geom == 0 && desired_light == 0)
      {
        if (pub_early.geom_rev != 0)
        {
          desired_geom = pub_early.geom_rev;
          desired_light = pub_early.light_rev;
        }
        else
        {
          desired_geom = 1;
        }
      }
      uint64_t desired_coverage = 0;
      if (const ChunkRenderDemandRecord *existing = demand.Find(coord))
      {
        if (existing->face_debt_mask != 0 || existing->desired_coverage_gen > 0)
        {
          desired_coverage =
              (std::max)(existing->desired_coverage_gen, uint64_t{1});
        }
      }
      const MeshPublishRevs pub =
          MeshService->GetCache().GetMeshPublishRevs(coord);
      demand.NotePublishedRevs(coord, pub.geom_rev, pub.light_rev);
      // A39 P1: desire stays at field light (reachable). RelightOnly owns
      // FullyDark / mesh-behind — never invent content+1 / pub+1.
      UChunkMeshCache::LitApplyMeshProbe probe{};
      MeshService->FillLitApplyMeshProbe(coord, probe);
      // Any single zero-light face is normal in shaded/cave geometry. Repair
      // only a wholly unlit drawable or a mesh demonstrably stale against the
      // current light field.
      const bool fully_dark = probe.has_drawable && probe.fully_dark;
      const bool has_dark_surface =
          probe.has_drawable &&
          (probe.gpu_has_dark_face ||
           MeshService->GetCache().ChunkHasFullyDarkFace(coord));
      const bool stale_dark_faces =
          has_dark_surface &&
          MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld);
      const bool mesh_behind_light =
          probe.has_drawable && probe.meshed_light_rev < desired_light;
      const bool still_stale =
          probe.has_drawable && probe.meshed_light_rev < desired_light;
      const bool light_surface_stale = still_stale || stale_dark_faces;
      const glm::ivec2 column_xz(cx, cz);
      const bool open_sky = EnterVisualGateCtrl.WasOpenSkyApplied(column_xz);
      const uint64_t open_sky_event =
          EnterVisualGateCtrl.OpenSkyEventId(column_xz);
      if (open_sky && fully_dark)
      {
        demand.NoteOpenSkyRepairRequired(coord, open_sky_event, desired_light);
      }
      const bool open_sky_repair_pending =
          demand.HasOpenSkyRepairPending(coord, desired_light);
      const bool open_sky_repair_published =
          open_sky &&
          demand.IsOpenSkyRepairPublished(coord, open_sky_event, desired_light);
      const bool legal_dark_current =
          slice_light_settled &&
          IsLegalDarkEqualRevFullyDark(fully_dark, stale_dark_faces, open_sky,
                                       open_sky_repair_pending,
                                       open_sky_repair_published) &&
          pub.light_rev == desired_light &&
          probe.meshed_light_rev == desired_light;
      const bool defer_until_lit =
          MeshService->GetCache().IsDeferMeshUntilLit(coord);
      const glm::ivec3 ground(cx, 0, cz);
      // ColumnEmergeState can advance to Meshing/LitReady before this exact
      // slice has a settled light proof. Seed lighting for visible first-mesh
      // work from the slice's publication gate, not the coarse column state.
      const bool first_mesh_needs_lighting =
          !probe.has_drawable && ch->GetNonAirCount() > 0 &&
          RequiresLightingLitGate() && within_first_mesh_relight_horizon &&
          !slice_light_settled &&
          (!IsColumnLitReady(ground) || desired_light == 0);
      // A drawable provisional image is already visible, but it must not be
      // mistaken for a completed light obligation. Column LitReady and equal
      // mesh/field revisions can coexist with a missing exact-slice settlement
      // proof; ensure such a visible preview has executable relight ownership.
      const bool provisional_preview_needs_lighting =
          RequiresLightingLitGate() && !slice_light_settled &&
          ShouldDrawProvisionalLightPreview(coord);
      const glm::ivec2 slice_column(cx, cz);
      const glm::ivec2 slice_block_key(cx * CHUNK_SIZE, cz * CHUNK_SIZE);
      const auto ensure_slice_relight =
          [&](bool visible_light_repair_candidate, const char *trigger_reason)
      {
        if (Persistence)
        {
          const bool reserved_outer_candidate = outer_reserved_column;
          // Only the two opt-in traces consume this per-slice description.
          static const bool trace_admission =
              TraceMeshOwners() || IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
          const std::string admission_source = !trace_admission ? std::string{} :
              std::string(__FUNCTION__) + ":" +
              (trigger_reason ? trigger_reason : "unspecified") +
              "|outer=" + std::to_string(reserved_outer_candidate) +
              ",defer=" + std::to_string(defer_until_lit) +
              ",first_mesh=" + std::to_string(first_mesh_needs_lighting) +
              ",preview=" + std::to_string(provisional_preview_needs_lighting) +
              ",visible_candidate=" +
              std::to_string(visible_light_repair_candidate) +
              ",fully_dark=" + std::to_string(fully_dark) +
              ",stale_dark=" + std::to_string(stale_dark_faces) +
              ",behind_light=" + std::to_string(mesh_behind_light) +
              ",rev_mismatch=" +
              std::to_string(probe.has_drawable &&
                             probe.meshed_light_rev != desired_light) +
              ",settled=" + std::to_string(slice_light_settled) +
              ",open_sky=" + std::to_string(open_sky) +
              ",published_light=" + std::to_string(pub.light_rev) +
              ",field_light=" + std::to_string(desired_light) +
              ",meshed_light=" + std::to_string(probe.meshed_light_rev) +
              ",legal_dark_current=" + std::to_string(legal_dark_current);
          const bool use_visible_admission =
              (reserved_outer_candidate || defer_until_lit ||
               first_mesh_needs_lighting || visible_light_repair_candidate) &&
              within_first_mesh_relight_horizon &&
              (reserved_outer_candidate || provisional_preview_needs_lighting ||
               first_mesh_visible_relight_columns.count(slice_column) != 0 ||
               first_mesh_visible_relight_columns.size() <
                   kFirstMeshVisibleRelightLimit);
          if (use_visible_admission)
          {
            const bool was_queued =
                Persistence->IsTerrainColumnRelightQueued(slice_block_key);
            uint8_t visible_admission_outcome = 0;
            const bool admitted_visible = Persistence->EnqueueVisibleRelight(
                slice_block_key.x, slice_block_key.y, cy * CHUNK_SIZE,
                cy * CHUNK_SIZE + (CHUNK_SIZE - 1), focus_g,
                outer_reserved_column
                    ? kVisualStageFirstMeshRelightForwardHoriz
                    : kVisualStageFirstMeshRelightApproachHoriz,
                protected_visible_columns, &visible_admission_outcome, nullptr,
                admission_source.c_str());
            if (reserved_outer_candidate)
            {
              outer_relight_admission_results[PackUnfinishedColKey(cx, cz)] =
                  static_cast<uint8_t>(visible_admission_outcome |
                                       (admitted_visible ? 0x80u : 0u));
            }
            if (admitted_visible)
            {
              Persistence->NoteVisibleFirstMeshRelight(
                  slice_block_key, cy * CHUNK_SIZE, cy * CHUNK_SIZE + (CHUNK_SIZE - 1));
            }
            if (admitted_visible && !was_queued &&
                (Persistence->IsTerrainColumnRelightQueued(slice_block_key) ||
                 has_deferred_visible_relight(slice_block_key)))
            {
              first_mesh_visible_relight_columns.insert(slice_column);
            }
          }
          else
          {
            Persistence->EnqueueTerrainColumnRelight(
                cx * CHUNK_SIZE, cz * CHUNK_SIZE, /*priority=*/true,
                cy * CHUNK_SIZE, cy * CHUNK_SIZE + (CHUNK_SIZE - 1),
                admission_source.c_str(), this);
            if (Persistence->IsTerrainColumnRelightQueued(slice_block_key) ||
                IsAsyncRelightColumnInFlight(slice_column))
            {
              Persistence->NoteVisibleFirstMeshRelight(
                  slice_block_key, cy * CHUNK_SIZE, cy * CHUNK_SIZE + (CHUNK_SIZE - 1));
            }
          }
        }
        // PendingLightBeforeMesh records debt, not executable work. Treating
        // the map entry itself as success let a rejected FIFO admission mark
        // the render-demand attempt as progressing while no relight owner
        // existed. Keep only concrete persistence, async, or ColumnFlow
        // relight owners in this check.
        const auto &flow = GetColumnFlowExecutor().Scheduler();
        return (Persistence &&
                Persistence->IsTerrainColumnRelightQueued(slice_block_key)) ||
               has_deferred_visible_relight(slice_block_key) ||
               IsAsyncRelightColumnInFlight(slice_column) ||
               flow.Contains(slice_column, ColumnWorkKind::RelightThenMesh) ||
               flow.Contains(slice_column, ColumnWorkKind::PromoteRelight);
      };
      // Visible admission intentionally bypasses the general no-op FIFO
      // guard. A settled, equal-revision dark cave slice is already a valid
      // terminal state; repeatedly relighting it leaves lit_ready false and
      // creates an endless no-change job loop. Open-sky dark slices and any
      // unsettled/stale/revision-mismatched slice remain repair candidates.
      const bool relight_only =
          (fully_dark && !legal_dark_current) || stale_dark_faces ||
          mesh_behind_light ||
          (probe.has_drawable && probe.meshed_light_rev != desired_light);
      DemandResult dr = demand.NoteDemand(
          coord, desired_geom, desired_light, desired_coverage, demand_now_ms,
          MeshService->GetCache().GetCaptureStore().WorldEpoch(),
          ch->GetIncarnation());
      if (defer_until_lit || first_mesh_needs_lighting ||
          provisional_preview_needs_lighting)
      {
        // Lighting owns this visible slice until it has an exact settlement
        // proof. An unsettled preview may have no PendingLight/defer owner, so
        // admit relight directly instead of treating its drawable fallback as
        // satisfying demand. Create PendingLight debt only after a queue,
        // in-flight relight, or pending-light owner confirms executable work.
        const bool relight_enqueued = ensure_slice_relight(
            provisional_preview_needs_lighting, "lighting_gate");
        note_unowned_geometry_retry_attempt("defer_relight");
        if (relight_enqueued && first_mesh_needs_lighting &&
            !IsPendingLightBeforeMesh(slice_column))
        {
          NotePendingLightBeforeMesh(ground, cy * CHUNK_SIZE,
                                     cy * CHUNK_SIZE + (CHUNK_SIZE - 1), __FUNCTION__);
        }
        const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
        if (attempt_id != 0 && relight_enqueued)
        {
          demand.NoteStageProgress(coord, JobStage::Admitted, attempt_id,
                                   demand_now_ms);
        }
        if (relight_enqueued)
        {
          ++admitted;
          ++y_taken;
        }
        continue;
      }
      if (relight_only)
      {
        // A41: open_sky equal-rev FD and any concrete stale-light witness
        // require a bounded LightRepair Dirty attempt. A stale-dark witness
        // means current world light is already available, so RelightThenMesh
        // alone can become a ticket without executable light work.
        const bool open_sky_repair_pending =
            demand.HasOpenSkyRepairPending(coord, desired_light);
        const bool open_sky_repair_published =
            open_sky && demand.IsOpenSkyRepairPublished(coord, open_sky_event,
                                                        desired_light);
        if (NeedsOpenSkyEqualRevLightRepair(fully_dark, light_surface_stale,
                                            open_sky, open_sky_repair_pending,
                                            open_sky_repair_published) ||
            stale_dark_faces)
        {
          ColumnRecord &orec = ColumnRecords.GetOrCreate(glm::ivec2(cx, cz),MakeColumnRecordBirthProducer(
              ColumnRecordProducerKind::WorldFocusRepair,&probe,coord,desired_light,1,cy*CHUNK_SIZE,cy*CHUNK_SIZE+(CHUNK_SIZE-1)));
          orec.legal_dark_settled = false;
          orec.visual_obligation = VisualObligation::LightRepair;
          const bool live_pipeline = LightRepairHasLivePipeline(
              MeshService->IsRemeshAfterApplyPending(coord),
              MeshService->IsPendingGpuApply(coord),
              MeshService->HasInflightMeshBuild(coord));
          const double now_ms = VisualObligationNowMs();
          if (ShouldRemintLightRepairDirty(
                  /*obligation=*/true, live_pipeline, orec.visual_attempt_id,
                  orec.visual_deadline_ms, now_ms))
          {
            const bool dirty_admit_allowed = consume_dirty_admit();
            if (dirty_admit_allowed ||
                col_horiz <= kVisualStageLitDrawableHoriz ||
                approach_geometry_debt)
            {
              MeshService->GetCache().InvalidateMeshCapture(coord);
              mark_slice_dirty_without_reordering_first_mesh(coord);
              note_unowned_geometry_retry_attempt(
                  !dirty_admit_allowed && approach_geometry_debt
                      ? "geometry_debt_approach_reserved"
                      : "light_repair_mesh");
              if (has_slice_work_owner(coord))
              {
                static uint64_t next_admit_lr = 1;
                orec.visual_attempt_id = next_admit_lr++;
                orec.visual_deadline_ms = StampLightRepairDeadlineMs(now_ms);
                const uint64_t attempt_id =
                    DemandActiveAttemptId(demand, coord);
                if (attempt_id != 0)
                {
                  demand.NoteStageProgress(coord, JobStage::Admitted,
                                           attempt_id, demand_now_ms);
                }
                ++admitted;
                ++y_taken;
                continue;
              }
            }
            else if (stale_dark_faces)
            {
              note_unowned_geometry_retry_attempt("light_repair_admit_denied");
            }
          }
        }
        if (stale_dark_faces)
        {
          // Do not replace a current-light mesh repair with a relight ticket.
          // When the SLA/admission gate is closed, leave the obligation for
          // the next bounded admission pass.
          continue;
        }
        const bool visible_light_repair_candidate =
            RequiresLightingLitGate() &&
            col_horiz <= kVisualStageFirstMeshRelightApproachHoriz;
        const bool relight_enqueued = ensure_slice_relight(
            visible_light_repair_candidate, "relight_only");
        note_unowned_geometry_retry_attempt(visible_light_repair_candidate
                                                ? "relight_only_visible"
                                                : "relight_only");
        const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
        if (attempt_id != 0 && relight_enqueued)
        {
          demand.NoteStageProgress(coord, JobStage::Admitted, attempt_id,
                                   demand_now_ms);
        }
        if (relight_enqueued)
        {
          ++admitted;
          ++y_taken;
        }
        continue;
      }
      if (dr == DemandResult::AlreadySatisfied)
      {
        if (!MeshService->HasMeshSatisfyingColumnReady(coord))
        {
          const bool dirty_admit_allowed = consume_dirty_admit();
          if (!dirty_admit_allowed &&
              col_horiz > kVisualStageLitDrawableHoriz &&
              !approach_geometry_debt)
          {
            note_unowned_geometry_retry_attempt("dirty_admit_denied");
            continue;
          }
          mark_slice_dirty_without_reordering_first_mesh(coord);
          note_unowned_geometry_retry_attempt(
              !dirty_admit_allowed && approach_geometry_debt
                  ? "geometry_debt_approach_reserved"
                  : "already_satisfied_mesh");
          uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
          if (attempt_id == 0)
          {
            (void)demand.NoteDemand(
                coord, desired_geom, desired_light, desired_coverage,
                demand_now_ms,
                MeshService->GetCache().GetCaptureStore().WorldEpoch(),
                ch->GetIncarnation());
            attempt_id = DemandActiveAttemptId(demand, coord);
          }
          if (attempt_id != 0 && has_slice_work_owner(coord))
          {
            demand.NoteStageProgress(coord, JobStage::Admitted, attempt_id,
                                     demand_now_ms);
          }
          if (has_slice_work_owner(coord))
          {
            ++admitted;
            ++y_taken;
          }
        }
        continue;
      }
      const bool dirty_admit_allowed = consume_dirty_admit();
      if (!dirty_admit_allowed && col_horiz > kVisualStageLitDrawableHoriz &&
          !approach_geometry_debt)
      {
        note_unowned_geometry_retry_attempt("dirty_admit_denied");
        continue;
      }
      mark_slice_dirty_without_reordering_first_mesh(coord);
      note_unowned_geometry_retry_attempt(
          !dirty_admit_allowed && approach_geometry_debt
              ? "geometry_debt_approach_reserved"
              : "mesh");
      uint64_t attempt_id = 0;
      if (const ChunkRenderDemandRecord *rec = demand.Find(coord))
      {
        attempt_id = rec->active_attempt_id;
      }
      if (has_slice_work_owner(coord))
      {
        demand.NoteStageProgress(coord, JobStage::Admitted, attempt_id,
                                 demand_now_ms);
        ++admitted;
        ++y_taken;
      }
    }
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    static auto audit_window_start = std::chrono::steady_clock::now();
    static uint64_t audit_calls = 0;
    static uint64_t audit_candidates = 0;
    static uint64_t audit_light_candidates = 0;
    static uint64_t audit_geometry_candidates = 0;
    static uint64_t audit_selected = 0;
    static uint64_t audit_selected_light = 0;
    static uint64_t audit_selected_geometry = 0;
    static uint64_t audit_relight_attempts = 0;
    static uint64_t audit_relight_accepted = 0;
    static std::string audit_last_selected;
    ++audit_calls;
    audit_candidates += outer_candidate_count;
    audit_light_candidates += outer_light_candidate_count;
    audit_geometry_candidates += outer_geometry_candidate_count;
    audit_selected += outer_reserved_keys.size();
    audit_selected_light += outer_selected_light_count;
    audit_selected_geometry += outer_selected_geometry_count;
    audit_relight_attempts += outer_relight_admission_results.size();
    for (const auto &entry : outer_relight_admission_results)
    {
      audit_relight_accepted += (entry.second & 0x80u) != 0 ? 1u : 0u;
    }
    if (!outer_reserved_keys.empty())
    {
      audit_last_selected.clear();
      for (const uint64_t key : outer_reserved_keys)
      {
        const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
        const int cz = static_cast<int>(static_cast<uint32_t>(key));
        const auto target = outer_reserved_target_cy.find(key);
        const auto geometry = outer_reserved_geometry_debt.find(key);
        const auto result = outer_relight_admission_results.find(key);
        if (!audit_last_selected.empty())
        {
          audit_last_selected += ";";
        }
        audit_last_selected +=
            "(" + std::to_string(cx) + "," + std::to_string(cz) + ",cy=" +
            (target == outer_reserved_target_cy.end()
                 ? std::string("?")
                 : std::to_string(target->second)) +
            ",debt=" +
            (geometry != outer_reserved_geometry_debt.end() && geometry->second
                 ? std::string("geometry")
                 : std::string("light")) +
            ",admit=";
        if (result == outer_relight_admission_results.end())
        {
          audit_last_selected += "not_called";
        }
        else
        {
          audit_last_selected +=
              ((result->second & 0x80u) != 0 ? "accepted:" : "rejected:") +
              std::to_string(result->second & 0x7fu);
        }
        audit_last_selected += ")";
      }
    }
    const auto audit_now = std::chrono::steady_clock::now();
    if (audit_now - audit_window_start >= std::chrono::seconds(1))
    {
      CubatariumLogInfo(
          "RelightAudit",
          "forward_relight_admission focus=(" + std::to_string(focus_g.x) +
              "," + std::to_string(focus_g.z) +
              ") calls=" + std::to_string(audit_calls) +
              " candidate_rows=" + std::to_string(audit_candidates) +
              " light_candidates=" + std::to_string(audit_light_candidates) +
              " geometry_candidates=" +
              std::to_string(audit_geometry_candidates) +
              " selected=" + std::to_string(audit_selected) +
              " selected_light=" + std::to_string(audit_selected_light) +
              " selected_geometry=" + std::to_string(audit_selected_geometry) +
              " visible_attempts=" + std::to_string(audit_relight_attempts) +
              " visible_accepted=" + std::to_string(audit_relight_accepted) +
              " last_selected=[" + audit_last_selected + "]");
      audit_window_start = audit_now;
      audit_calls = 0;
      audit_candidates = 0;
      audit_light_candidates = 0;
      audit_geometry_candidates = 0;
      audit_selected = 0;
      audit_selected_light = 0;
      audit_selected_geometry = 0;
      audit_relight_attempts = 0;
      audit_relight_accepted = 0;
      audit_last_selected.clear();
    }
  }
  return admitted;
}

void UWorld::KickUnfinishedVisualRemesh(int max_n)
{
  // A37 H6: symptom Kick off by default — use AdmitUnfinishedVisualDemand.
  static const char *const kick_env = std::getenv("CUBA_KICK_UNFINISHED");
  if (const char *env = kick_env)
  {
    if (!(env[0] == '1' || env[0] == 't' || env[0] == 'T'))
    {
      return;
    }
  }
  else
  {
    return;
  }
  if (max_n <= 0 || !MeshService)
  {
    return;
  }
  if (MeshService->GetDirtyCount() > 0)
  {
    return; // work already queued — not a starve case
  }
  const auto &keys = UnfinishedVisualCache.unfinished_keys;
  if (keys.empty())
  {
    return;
  }
  int marked = 0;
  for (uint64_t key : keys)
  {
    if (marked >= max_n)
    {
      break;
    }
    const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
    const int cz = static_cast<int>(static_cast<uint32_t>(key));
    EnsureVisualRepairDirtyPriority(glm::ivec3(cx, 0, cz));
    ++marked;
  }
}

void UWorld::InvalidateUnfinishedVisualCache() const
{
  UnfinishedVisualCache.valid = false;
  UnfinishedVisualCache.dirty_cols.clear();
  UnfinishedVisualCache.unfinished_keys.clear();
  UnfinishedVisualCache.readiness_by_column.clear();
  UnfinishedVisualCache.readiness.counts = {};
  UnfinishedVisualCache.count = 0;
  LastUnfinishedVisualSampleValid = false;
  // Phase 5.7R: do not InvalidateVisibleBlackFocusSample here — unfinished
  // remesh thrash was forcing VB cd→1 every frame. VB dirty only on
  // dark/drawable transitions (SetVisibleBlackFocusSample / explicit
  // Invalidate).
}

void UWorld::NoteUnfinishedColumnDirty(glm::ivec2 col) const
{
  if (!UnfinishedVisualCache.valid)
  {
    return;
  }
  const auto &focus = UnfinishedVisualCache.focus;
  if (!visual_cache::TouchesRing(col.x, col.y, focus.x, focus.z, UnfinishedVisualCache.radius))
    return;
  auto &dirty = UnfinishedVisualCache.dirty_cols;
  for (const glm::ivec2 &existing : dirty)
  {
    if (existing.x == col.x && existing.y == col.y)
    {
      return;
    }
  }
  if (dirty.size() >= visual_cache::DirtyLimit)
  {
    // A saturated list requests an in-place recheck of all cached entries.
    dirty.erase(dirty.begin());
    ++UnfinishedVisualCache.prep_overflow_n;
  }
  dirty.push_back(col);
}

void UWorld::HarvestUnfinishedPrepTelem(PhysicsTelemetry &tele) const
{
  tele.PrepUnfinishedCallsN = UnfinishedVisualCache.prep_calls_n;
  tele.PrepUnfinishedFullN = UnfinishedVisualCache.prep_full_n;
  tele.PrepUnfinishedIncrementalN = UnfinishedVisualCache.prep_incremental_n;
  tele.UnfinishedCacheHitN = UnfinishedVisualCache.prep_hit_n;
  tele.UnfinishedCacheOverflowN = UnfinishedVisualCache.prep_overflow_n;
  UnfinishedVisualCache.prep_calls_n = 0;
  UnfinishedVisualCache.prep_full_n = 0;
  UnfinishedVisualCache.prep_incremental_n = 0;
  UnfinishedVisualCache.prep_hit_n = 0;
  UnfinishedVisualCache.prep_overflow_n = 0;
}

int UWorld::GetLastUnfinishedVisualSample(bool *out_valid) const
{
  if (out_valid)
  {
    *out_valid = LastUnfinishedVisualSampleValid;
  }
  return LastUnfinishedVisualSample;
}

void UWorld::SetLastUnfinishedVisualSample(int count) const
{
  LastUnfinishedVisualSample = count;
  LastUnfinishedVisualSampleValid = true;
}

void UWorld::SetVisibleBlackFocusSample(
    const VisibleBlackFocusSample &sample) const
{
  LastVisibleBlackFocusSample = sample;
  VisibleBlackFocusSampleDirty = false;
}

UWorld::VisibleBlackFocusSample UWorld::GetVisibleBlackFocusSample() const
{
  return LastVisibleBlackFocusSample;
}

void UWorld::InvalidateVisibleBlackFocusSample() const
{
  VisibleBlackFocusSampleDirty = true;
}

bool UWorld::ConsumeVisibleBlackFocusSampleDirty() const
{
  const bool dirty = VisibleBlackFocusSampleDirty;
  VisibleBlackFocusSampleDirty = false;
  return dirty;
}

const UWorld::FocusRingVisualSample &UWorld::GetFocusRingVisualSample() const
{
  return LastFocusRingVisualSample;
}

void UWorld::SetFocusRingVisualSample(const FocusRingVisualSample &sample) const
{
  LastFocusRingVisualSample = sample;
}

void UWorld::CountUnfinishedVisualByFacing(glm::ivec3 focus_ground_chunk,
                                           int radius_chunks,
                                           glm::vec2 forward_xz, int &out_ahead,
                                           int &out_behind) const
{
  out_ahead = 0;
  out_behind = 0;
  if (radius_chunks < 0)
  {
    return;
  }
  if (UnfinishedVisualCache.valid &&
      UnfinishedVisualCache.focus.x == focus_ground_chunk.x &&
      UnfinishedVisualCache.focus.z == focus_ground_chunk.z &&
      UnfinishedVisualCache.radius == radius_chunks &&
      UnfinishedVisualCache.dirty_cols.empty())
  {
    for (const uint64_t key : UnfinishedVisualCache.unfinished_keys)
    {
      const int cx = static_cast<int>(static_cast<uint32_t>(key >> 32));
      const int cz = static_cast<int>(static_cast<uint32_t>(key));
      CountColumnByFacing(cx - focus_ground_chunk.x, cz - focus_ground_chunk.z,
                          forward_xz, out_ahead, out_behind);
    }
    return;
  }
  for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
  {
    for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
    {
      const glm::ivec3 ground(focus_ground_chunk.x + dx, 0,
                              focus_ground_chunk.z + dz);
      // R4.6.1: TerrainCompleteCache — Facing is O(R²) and must not raw-scan.
      if (!IsTerrainColumnCompleteFast(ground))
      {
        continue;
      }
      if (IsColumnRenderReady(ground))
      {
        continue;
      }
      CountColumnByFacing(dx, dz, forward_xz, out_ahead, out_behind);
    }
  }
}

bool UWorld::MayMeshColumn(glm::ivec3 ground, bool underfeet_preview) const
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  const ColumnEmergeState state = GetColumnEmergeState(ground);
  switch (state)
  {
  case ColumnEmergeState::LitReady:
  case ColumnEmergeState::Meshing:
  case ColumnEmergeState::RenderReady:
    return true;
  default:
    break;
  }
  // Preview while Lighting: underfeet OR any caller that already scoped focus
  // (soft-defer allows focus first-mesh separately).
  if (underfeet_preview &&
      IsPendingLightBeforeMesh(glm::ivec2(ground.x, ground.z)))
  {
    return true;
  }
  if (IsPendingLightBeforeMesh(glm::ivec2(ground.x, ground.z)))
  {
    return false;
  }
  return state == ColumnEmergeState::Empty ||
         state == ColumnEmergeState::VoxelsReady ||
         state == ColumnEmergeState::Lighting;
}

bool UWorld::HasPendingLightBeforeMeshNear(glm::ivec3 focus_ground_horiz,
                                           int radius_chunks) const
{
  return CountPendingLightBeforeMeshNear(focus_ground_horiz, radius_chunks) > 0;
}

int UWorld::DrainFocusVisualWork(glm::ivec3 focus_ground_horiz,
                                 int radius_chunks, int clear_pending_budget)
{
  (void)focus_ground_horiz;
  (void)radius_chunks;
  // Promote is ColumnFlow-only; this helper only clears committed PendingLight.
  return ClearPendingLightAfterMeshCommitted(clear_pending_budget);
}

void UWorld::RecoverPendingLightWork(int max_admissions)
{
  if (!RequiresLightingLitGate() || !Persistence || !BlockRegistry ||
      LightingRelightDeferred || max_admissions <= 0)
    return;
  ReconcilePendingLightRanges(/*target_count=*/0, max_admissions);
}

int UWorld::ReconcilePendingLightRanges(
    std::size_t target_count, int max_admissions,
    ColumnLightMaintenanceObservation *observation)
{
  if (PendingLightRepairScan.size() <= target_count)
    return 0;
  const auto catalog = max_admissions > 0
                           ? BlockRegistry->GetDefinitionsCatalogSnapshot()
                           : nullptr;
  // Rotation is independent of distance and unordered-map order. Work that
  // loses a FIFO slot retains an owner here; unknown inputs wait without
  // repeatedly dispatching the same lower-bound calculation.
  const auto visits = std::min(kColumnLightMaintenanceVisits, PendingLightRepairScan.size());
  int admitted = 0;
  int reconciled = 0;
  for (std::size_t n = 0; n < visits && PendingLightRepairScan.size() > target_count; ++n)
  {
    if (observation)
      ++observation->pending_visits;
    const auto entry = PendingLightRepairScan.begin();
    const auto column = *entry;
    PendingLightRepairScan.splice(PendingLightRepairScan.end(), PendingLightRepairScan, entry);
    if (ClearPendingLightBeforeMesh(column, observation))
    {
      ++reconciled;
      continue;
    }
    if (admitted >= max_admissions || IsAsyncRelightColumnInFlight(column))
      continue;
    const auto it = PendingLightBeforeMesh.find(column);
    if (it == PendingLightBeforeMesh.end())
      continue;
    const auto queued =
        Persistence->GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
    // A surface job is not an owner of an outstanding underground section.
    // Upgrade/merge that admission before allowing it to suppress recovery.
    if ((queued.in_deque || queued.deferred_visible || queued.deferred_far) &&
        it->second.IsOwnedByBand(queued.boundary_dependency,
                                 queued.y_band_defined, queued.min_world_y,
                                 queued.max_world_y))
      continue;
    std::vector<glm::ivec3> resident;
    it->second.VisitPendingSections([&](int cy) {
      const glm::ivec3 coord(column.x, cy, column.y);
      if (BlockWorld.GetChunkManager().HasChunk(coord) ||
          (MeshService &&
           GetRenderDemandStore().HasLightSampleDemand(
               coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
               StreamingFrameEpoch) &&
           BlockWorld.IsKnownAbsentAirChunk(coord)))
        resident.push_back(coord);
    });
    if (resident.empty() || BlockWorld.LightCalculationsStillCurrent(
                                resident, true, true, catalog, true))
      continue;
    const int min_y = it->second.min_y;
    const int max_y = it->second.max_y;
    Persistence->EnqueueBoundaryDependencyRelight(
        *this, column.x * CHUNK_SIZE, column.y * CHUNK_SIZE, min_y, max_y);
    ++admitted;
  }
  return reconciled;
}

void UWorld::DrainTerrainRelightQueueBudget(int max_columns)
{
  if (!Persistence || max_columns <= 0)
  {
    return;
  }
  const auto t0 = std::chrono::high_resolution_clock::now();
  RecoverPendingLightWork(std::min(2, max_columns));
  Persistence->DrainTerrainColumnRelights(*this, max_columns);
  const double capture_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::high_resolution_clock::now() - t0)
                                .count();
  PhysicsTelemetryData.RelightCaptureMs += capture_ms;
  PhysicsTelemetryData.RelightDrainMs += capture_ms;
}

bool UWorld::CanSeedSkylightAtCommit(glm::ivec3 ground) const
{
  if (ground.y != 0)
  {
    ground.y = 0;
  }
  if (!IsTerrainChunkComplete(BlockWorld, ground, ProceduralTemplate.MaxHeight,
                              kNoTerrainChunkSlice,
                              ProceduralTemplate.MinHeight))
  {
    return false;
  }
  int ring_complete = 0;
  int cardinals_complete = 0;
  for (int dz = -1; dz <= 1; ++dz)
  {
    for (int dx = -1; dx <= 1; ++dx)
    {
      const glm::ivec3 neighbor(ground.x + dx, 0, ground.z + dz);
      if (!IsTerrainChunkComplete(
              BlockWorld, neighbor, ProceduralTemplate.MaxHeight,
              kNoTerrainChunkSlice, ProceduralTemplate.MinHeight))
      {
        continue;
      }
      ++ring_complete;
      if (dx == 0 || dz == 0)
      {
        ++cardinals_complete;
      }
    }
  }
  // Full 3x3 neighborhood: safest fast path.
  if (ring_complete >= 9)
  {
    return true;
  }
  // Frontier ingress: center + most cardinals loaded (missing unload wedge OK).
  return cardinals_complete >= 3;
}

int UWorld::DrainIdleFocusPendingLight(glm::ivec3 focus_ground_horiz,
                                       int radius_chunks, int max_columns)
{
  if (LightingRelightDeferred || !MeshService || !BlockRegistry ||
      max_columns <= 0 || radius_chunks < 0 || PendingLightBeforeMesh.empty())
  {
    return 0;
  }
  if (LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold)
  {
    // Era26 I-O1: under miss+void/VB allow capped drain while moving
    // (ocean lateral Relight; idle-only gate starved fifo on 214325).
    // Era36 B3: also drain on land when pending_light_focus is high.
    const int pending_focus_n =
        CountPendingLightBeforeMeshNear(focus_ground_horiz, radius_chunks);
    if (!ShouldDrainPendingLightUnderMissMoving(
            PhysicsTelemetryData.FocusMissingMesh != 0, /*moving=*/true,
            PhysicsTelemetryData.DarkFaceVoidNearN,
            PhysicsTelemetryData.VisibleBlackFocusN) &&
        !ShouldDrainPendingLightUnderOceanVoid(
            /*moving=*/true, PhysicsTelemetryData.DarkFaceVoidNearN,
            PhysicsTelemetryData.VisibleBlackFocusN) &&
        !ShouldDrainPendingLightLandMoving(pending_focus_n))
    {
      return 0;
    }
  }
  const auto band = IdleLightBand::Read(focus_ground_horiz.y,
      ProceduralTemplate.MinHeight, ProceduralTemplate.MaxHeight,
      ProceduralTemplate.FillWater, ProceduralTemplate.SeaLevel);
  if (!band) return 0;
  const int band_min = band->low, band_max = band->high;
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);

  struct Candidate
  {
    int dist;
    bool has_mesh;
    glm::ivec2 key;
    int min_y;
    int max_y;
  };
  std::vector<Candidate> candidates;
  candidates.reserve(PendingLightBeforeMesh.size());
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const glm::ivec2 key = entry.first;
    const auto distance = IdleLightBand::Distance(key, focus_ground_horiz, radius_chunks);
    if (!distance) continue;
    const int dist = *distance;
    bool has_mesh = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      if (MeshService->HasGreedyMesh(glm::ivec3(key.x, cy, key.y)))
      {
        has_mesh = true;
        break;
      }
    }
    // V2a: first light has no mesh yet — still must requeue (old filter
    // skipped the whole idle debt → pending plateau / relight_drain≈0).
    int remesh_min = band_min;
    int remesh_max = band_max;
    if (IdleLightBand::ShortRange(entry.second.min_y, entry.second.max_y))
    {
      remesh_min = std::min(remesh_min, entry.second.min_y);
      remesh_max = std::max(remesh_max, entry.second.max_y);
    }
    candidates.push_back({dist, has_mesh, key, remesh_min, remesh_max});
  }
  if (candidates.empty())
  {
    return 0;
  }
  // First-light (no mesh): inner/focus first so underfeet+view clear.
  // Lit remesh (has mesh): outer ring first — ingress wedge used to starve.
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            {
              if (a.has_mesh != b.has_mesh)
              {
                return !a.has_mesh && b.has_mesh;
              }
              if (!a.has_mesh)
              {
                return a.dist < b.dist;
              }
              return a.dist > b.dist;
            });
  int drained = 0;
  for (const Candidate &c : candidates)
  {
    if (drained >= max_columns)
    {
      break;
    }
    // Only clear ghost InFlight marks. Erasing a live mark let Drain start a
    // duplicate while the first job still ran — and skipped_inflight thrash
    // left pending frozen with relight_drain≈0 (autofly stop plateau).
    if (IsAsyncRelightColumnInFlight(c.key))
    {
      if (GetAsyncRelightInFlightCount() == 0)
      {
        ReleaseInactiveAsyncRelightColumn(c.key);
      }
      else
      {
        continue;
      }
    }
    if (!Persistence)
    {
      continue;
    }
    const glm::ivec2 world_block_key = c.key * CHUNK_SIZE;
    const auto queued_relight =
        Persistence->GetTerrainColumnRelightQueueInfo(world_block_key);
    const bool band_covered = queued_relight.y_band_defined &&
                              queued_relight.min_world_y <= c.min_y &&
                              queued_relight.max_world_y >= c.max_y;
    const bool queued_priority_owner = queued_relight.keyed &&
                                       queued_relight.in_deque &&
                                       queued_relight.priority && band_covered;
    const bool deferred_priority_owner =
        !queued_relight.keyed && queued_relight.deferred_far &&
        queued_relight.priority && band_covered;
    if (queued_priority_owner || deferred_priority_owner)
    {
      // A durable priority owner already covers this exact focus/pending
      // union. Re-enqueueing it every frame cannot add work, and counting the
      // coalesce against max_columns lets one waiting column starve peers.
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      {
        CubatariumLogInfo(
            "RelightAudit",
            "relight_admission event=idle_focus_skip_covered column=(" +
                std::to_string(c.key.x) + "," + std::to_string(c.key.y) +
                ") owner=" +
                (queued_priority_owner ? std::string("priority_queue")
                                       : std::string("deferred_far")) +
                " requested_band=" + std::to_string(c.min_y) + ":" +
                std::to_string(c.max_y) +
                " queued_band=" + std::to_string(queued_relight.min_world_y) +
                ":" + std::to_string(queued_relight.max_world_y) +
                " queue_index=" + std::to_string(queued_relight.queue_index) +
                " fifo_n=" +
                std::to_string(
                    Persistence->GetPendingTerrainColumnRelightCount()));
      }
      continue;
    }
    Persistence->EnqueueTerrainColumnRelight(
        c.key.x * CHUNK_SIZE, c.key.y * CHUNK_SIZE, /*priority=*/true, c.min_y,
        c.max_y, __FUNCTION__, this);
    ++drained;
  }
  return drained;
}

int UWorld::DrainIdleFocusPendingLightSync(glm::ivec3 focus_ground_horiz,
                                           int radius_chunks, int max_columns)
{
  // Manual 164613: sync RelightTerrainColumn here was 1–3s wall
  // (mesh_emerge_prep≈relight_drain, stream_ms small, holes=1). With
  // AsyncRelight, break-glass only priority-enqueues into the FIFO; paced
  // DrainRelightQueues owns Capture / Y-band (RelightCaptureBandCy).
  if (ProceduralTemplate.AsyncRelight)
  {
    return DrainIdleFocusPendingLight(focus_ground_horiz, radius_chunks,
                                      max_columns);
  }
  if (LightingRelightDeferred || !MeshService || !BlockRegistry ||
      max_columns <= 0 || radius_chunks < 0 || PendingLightBeforeMesh.empty())
  {
    return 0;
  }
  if (LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold)
  {
    // Era36 B3: also drain on land when pending_light_focus is high.
    const int sync_pending_n =
        CountPendingLightBeforeMeshNear(focus_ground_horiz, radius_chunks);
    if (!ShouldDrainPendingLightUnderMissMoving(
            PhysicsTelemetryData.FocusMissingMesh != 0, /*moving=*/true,
            PhysicsTelemetryData.DarkFaceVoidNearN,
            PhysicsTelemetryData.VisibleBlackFocusN) &&
        !ShouldDrainPendingLightUnderOceanVoid(
            /*moving=*/true, PhysicsTelemetryData.DarkFaceVoidNearN,
            PhysicsTelemetryData.VisibleBlackFocusN) &&
        !ShouldDrainPendingLightLandMoving(sync_pending_n))
    {
      return 0;
    }
  }
  const auto band = IdleLightBand::Read(focus_ground_horiz.y,
      ProceduralTemplate.MinHeight, ProceduralTemplate.MaxHeight,
      ProceduralTemplate.FillWater, ProceduralTemplate.SeaLevel);
  if (!band) return 0;
  const int band_min = band->low, band_max = band->high;
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);

  struct Candidate
  {
    int dist;
    glm::ivec2 key;
    int min_y;
    int max_y;
  };
  std::vector<Candidate> candidates;
  candidates.reserve(PendingLightBeforeMesh.size());
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const glm::ivec2 key = entry.first;
    const auto distance = IdleLightBand::Distance(key, focus_ground_horiz, radius_chunks);
    if (!distance) continue;
    const int dist = *distance;
    // V2a: underfeet may have no mesh yet — still sync-seed (was skipped).
    bool has_mesh = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      if (MeshService->HasGreedyMesh(glm::ivec3(key.x, cy, key.y)))
      {
        has_mesh = true;
        break;
      }
    }
    if (!has_mesh && dist > 1)
    {
      continue;
    }
    int remesh_min = band_min;
    int remesh_max = band_max;
    if (IdleLightBand::ShortRange(entry.second.min_y, entry.second.max_y))
    {
      remesh_min = std::min(remesh_min, entry.second.min_y);
      remesh_max = std::max(remesh_max, entry.second.max_y);
    }
    candidates.push_back({dist, key, remesh_min, remesh_max});
  }
  if (candidates.empty())
  {
    return 0;
  }
  // Outer ring first on sync break-glass — underfeet usually already seeded;
  // idle plateaus were west-strip ingress (dist≈focus_radius).
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            { return a.dist > b.dist; });
  int drained = 0;
  for (const Candidate &c : candidates)
  {
    if (drained >= max_columns)
    {
      break;
    }
    ReleaseInactiveAsyncRelightColumn(c.key);
    // Legacy path when AsyncRelight is off — full-column sync on main.
    RelightTerrainColumn(c.key.x * CHUNK_SIZE, c.key.y * CHUNK_SIZE, c.min_y,
                         c.max_y, /*priority_mesh=*/true,
                         /*include_skylight=*/true,
                         /*include_block_light=*/true);
    ++drained;
  }
  return drained;
}

int UWorld::CountPendingLightBeforeMeshNear(glm::ivec3 focus_ground_horiz,
                                            int radius_chunks) const
{
  if (PendingLightBeforeMesh.empty() || radius_chunks < 0)
  {
    return 0;
  }
  int count = 0;
  for (const auto &entry : PendingLightBeforeMesh)
  {
    if (ChunkRepairHorizontalDistance(entry.first, {focus_ground_horiz.x, focus_ground_horiz.z}) <= radius_chunks)
    {
      if (count == INT_MAX) return count;
      ++count;
    }
  }
  return count;
}

int UWorld::CollectPendingLightFocusColumns(glm::ivec3 focus_ground_horiz,
                                            int radius_chunks,
                                            std::vector<glm::ivec2> &out,
                                            int max_cols) const
{
  out.clear();
  if (PendingLightBeforeMesh.empty() || radius_chunks < 0 || max_cols <= 0)
  {
    return 0;
  }
  struct Entry
  {
    int dist;
    glm::ivec2 key;
  };
  std::vector<Entry> entries;
  entries.reserve(PendingLightBeforeMesh.size());
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const auto dist = ChunkRepairHorizontalDistance(entry.first, {focus_ground_horiz.x, focus_ground_horiz.z});
    if (dist > radius_chunks)
    {
      continue;
    }
    entries.push_back({int(dist), entry.first});
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &a, const Entry &b) { return a.dist < b.dist; });
  const int n = int(std::min<size_t>(max_cols, entries.size()));
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
  {
    out.push_back(entries[static_cast<size_t>(i)].key);
  }
  return static_cast<int>(out.size());
}

int UWorld::CollectStickyRemeshFocusColumns(glm::ivec3 focus_ground_horiz,
                                            int radius_chunks,
                                            std::vector<glm::ivec2> &out,
                                            int max_cols) const
{
  out.clear();
  if (StickyRemeshAfterLight.empty() || radius_chunks < 0 || max_cols <= 0)
  {
    return 0;
  }
  struct Entry
  {
    int dist;
    glm::ivec2 key;
  };
  std::vector<Entry> entries;
  entries.reserve(StickyRemeshAfterLight.size());
  for (const glm::ivec2 &key : StickyRemeshAfterLight)
  {
    const auto dist = ChunkRepairHorizontalDistance(key, {focus_ground_horiz.x, focus_ground_horiz.z});
    if (dist > radius_chunks)
    {
      continue;
    }
    entries.push_back({int(dist), key});
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &a, const Entry &b) { return a.dist < b.dist; });
  const int n = int(std::min<size_t>(max_cols, entries.size()));
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
  {
    out.push_back(entries[static_cast<size_t>(i)].key);
  }
  return static_cast<int>(out.size());
}

int UWorld::CollectStaleDarkFocusColumns(glm::ivec3 focus_ground_horiz,
                                         int radius_chunks,
                                         std::vector<glm::ivec2> &out,
                                         int max_cols) const
{
  out.clear();
  if (!MeshService || radius_chunks < 0 || max_cols <= 0)
  {
    return 0;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  struct Entry
  {
    int dist;
    glm::ivec2 key;
  };
  std::vector<Entry> entries;
  entries.reserve(64);
  const auto ring = ColumnInterestDomain::Read(focus_ground_horiz, radius_chunks);
  for (int64_t x = ring.min_x; x <= ring.max_x; ++x)
  {
    for (int64_t z = ring.min_z; z <= ring.max_z; ++z)
    {
      const glm::ivec2 key{int(x), int(z)};
      const int dist = int(ChunkRepairHorizontalDistance(key, {focus_ground_horiz.x, focus_ground_horiz.z}));
      if (IsColumnStickyRemesh(key))
      {
        continue; // sticky path already tickets RemeshSeam
      }
      // Era17: skip columns with live Flow Contains OR real repair progress
      // (Dirty/Inflight/PendingLight). Phantom live-window removed.
      if (GetColumnFlowExecutor().HasRepairTicket(key) ||
          ColumnHasRepairProgress(key))
      {
        continue;
      }
      bool stale = false;
      for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
           cy <= max_cy; ++cy)
      {
        const glm::ivec3 coord(key.x, cy, key.y);
        if (MeshService->HasDrawableGreedyMesh(coord) &&
            MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld))
        {
          stale = true;
          break;
        }
      }
      if (stale)
      {
        entries.push_back({dist, key});
      }
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &a, const Entry &b) { return a.dist < b.dist; });
  const int n = int(std::min<size_t>(max_cols, entries.size()));
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
  {
    out.push_back(entries[static_cast<size_t>(i)].key);
  }
  return static_cast<int>(out.size());
}

int UWorld::CollectDrawGateRelightTargets(
    glm::ivec3 focus_ground_chunk, int radius_chunks,
    std::vector<DrawGateRelightTarget> &out, int max_cols) const
{
  out.clear();
  if (!MeshService || radius_chunks < 0 || max_cols <= 0)
  {
    return 0;
  }

  const int max_y = ProceduralTemplate.MaxHeight;
  const uint64_t max_age_frames = 2;
  const UChunkMeshCache &cache = MeshService->GetCache();
  const uint32_t recent_rejections_n = static_cast<uint32_t>(
      std::min<size_t>(RecentRendererDrawGateRejections.size(), UINT32_MAX));
  uint32_t recent_age_n = 0;
  uint32_t in_radius_n = 0;
  uint32_t drawable_n = 0;
  uint32_t repairable_n = 0;
  struct Candidate
  {
    DrawGateRelightTarget target{};
    int horizontal_distance{0};
    int vertical_distance{0};
    uint64_t observed_epoch{0};
  };
  std::unordered_map<glm::ivec2, Candidate, IVec2Hash> candidates;
  std::unordered_map<glm::ivec2, Candidate, IVec2Hash> settled_mesh_candidates;
  candidates.reserve(RecentRendererDrawGateRejections.size());
  settled_mesh_candidates.reserve(RecentRendererDrawGateRejections.size());

  // Use the actual rejected draw refs from the previous render frame. A broad
  // radial scan selected unrelated dark meshes and could flood relight/GPU
  // work without repairing the geometry the player was looking at.
  for (const auto &[coord, observed_epoch] : RecentRendererDrawGateRejections)
  {
    if (StreamingFrameEpoch < observed_epoch ||
        StreamingFrameEpoch - observed_epoch > max_age_frames)
    {
      continue;
    }
    ++recent_age_n;
    const int horiz = std::max(std::abs(coord.x - focus_ground_chunk.x),
                               std::abs(coord.z - focus_ground_chunk.z));
    if (horiz > radius_chunks ||
        coord.y < FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE) ||
        coord.y * CHUNK_SIZE > max_y)
    {
      continue;
    }
    ++in_radius_n;
    if (!MeshService->HasDrawableGreedyMesh(coord))
    {
      continue;
    }
    ++drawable_n;

    UChunkMeshCache::StaleDarkWitness witness{};
    const bool stale_light =
        cache.ChunkHasStaleDarkFaces(coord, BlockWorld, &witness);
    const bool fully_dark = cache.ChunkHasFullyDarkFace(coord) &&
                            !MeshService->ChunkHasLitDrawableFace(coord);
    const glm::ivec2 column(coord.x, coord.z);
    const UChunk *slice_chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    const ChunkRenderDemandRecord *slice_demand =
        GetRenderDemandStore().Find(coord);
    const uint64_t field_light_rev =
        slice_chunk ? slice_chunk->GetLightFieldRevision() : 0;
    const bool demand_identity_current =
        slice_demand && slice_chunk &&
        slice_demand->incarnation == slice_chunk->GetIncarnation();
    const bool demand_light_current =
        !slice_demand ||
        (demand_identity_current &&
         slice_demand->desired_light_rev <= slice_demand->published_light_rev);
    const bool slice_light_settled =
        ChunkSliceHasCurrentLightSettlement(*this, coord);
    bool stale_source_light_settled = !stale_light;
    if (stale_light)
    {
      const UChunk *source_chunk =
          BlockWorld.GetChunkManager().GetChunk(witness.source_chunk);
      const ChunkRenderDemandRecord *source_demand =
          GetRenderDemandStore().Find(witness.source_chunk);
      stale_source_light_settled =
          source_chunk && source_demand && field_light_rev != 0 &&
          witness.source_incarnation == source_chunk->GetIncarnation() &&
          witness.source_light_revision ==
              source_chunk->GetLightFieldRevision() &&
          ChunkSliceHasCurrentLightSettlement(*this, witness.source_chunk);
    }
    const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
    bool settled_mesh_repair = false;
    // A current settlement proves the light field is already calculated.
    // If the rejected mesh still carries stale baked light, the remaining
    // obligation is a mesh rebuild/publication. Re-enqueueing relight for that
    // slice on every renderer rejection repeatedly dirties the same geometry
    // revision and can invalidate the mesh result that would close the gate.
    if (slice_light_settled && stale_source_light_settled &&
        field_light_rev != 0)
    {
      const bool baked_light_stale =
          published.light_rev < field_light_rev ||
          cache.GetMeshedLightRevision(coord) < field_light_rev;
      const bool mesh_work_owned =
          cache.IsChunkMeshDirty(coord) ||
          MeshService->HasInflightMeshBuild(coord) ||
          cache.IsRemeshAfterApplyPending(coord) ||
          cache.IsPendingGpuApply(coord) || cache.IsPendingGpuQueued(coord) ||
          cache.IsPendingGpuKickedOrDispatched(coord) ||
          cache.IsGpuExtractInFlight(coord) ||
          cache.HasPendingCaptureWork(coord);
      if (!baked_light_stale || mesh_work_owned)
      {
        continue;
      }
      settled_mesh_repair = true;
    }
    const bool current_dark_image = CurrentDarkSliceImageMayDraw(
        fully_dark, slice_light_settled, stale_light, demand_light_current,
        field_light_rev, published.light_rev,
        cache.GetMeshedLightRevision(coord));
    // Match IsChunkSliceRenderReady: open-sky column state alone cannot prove
    // this exact slice was lit. Any drawable dark slice that the gate rejects
    // for missing settlement or stale light publication must get repair work.
    if (!stale_light && !(fully_dark && !current_dark_image))
    {
      continue;
    }
    ++repairable_n;

    const int min_cy = !settled_mesh_repair && stale_light
                           ? std::min(coord.y, witness.source_chunk.y)
                           : coord.y;
    const int max_cy = !settled_mesh_repair && stale_light
                           ? std::max(coord.y, witness.source_chunk.y)
                           : coord.y;
    const int min_world_y =
        std::clamp(min_cy * CHUNK_SIZE, ProceduralTemplate.MinHeight, max_y);
    const int max_world_y = std::clamp((max_cy + 1) * CHUNK_SIZE - 1,
                                       ProceduralTemplate.MinHeight, max_y);
    const int vertical_distance = std::abs(coord.y - focus_ground_chunk.y);
    auto &candidate_set =
        settled_mesh_repair ? settled_mesh_candidates : candidates;
    auto [it, inserted] = candidate_set.try_emplace(
        column, Candidate{{column, min_world_y, max_world_y, coord,
                           settled_mesh_repair},
                          horiz,
                          vertical_distance,
                          observed_epoch});
    if (!inserted)
    {
      it->second.target.min_world_y =
          std::min(it->second.target.min_world_y, min_world_y);
      it->second.target.max_world_y =
          std::max(it->second.target.max_world_y, max_world_y);
      if (vertical_distance < it->second.vertical_distance ||
          (vertical_distance == it->second.vertical_distance &&
           observed_epoch > it->second.observed_epoch))
      {
        it->second.target.rejected_slice = coord;
        it->second.vertical_distance = vertical_distance;
      }
      it->second.observed_epoch =
          std::max(it->second.observed_epoch, observed_epoch);
    }
  }

  std::vector<Candidate> ordered;
  ordered.reserve(candidates.size() + settled_mesh_candidates.size());
  for (const auto &[column, candidate] : candidates)
  {
    (void)column;
    ordered.push_back(candidate);
  }
  for (const auto &[column, candidate] : settled_mesh_candidates)
  {
    (void)column;
    ordered.push_back(candidate);
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const Candidate &a, const Candidate &b)
            {
              if (a.horizontal_distance != b.horizontal_distance)
              {
                return a.horizontal_distance < b.horizontal_distance;
              }
              if (a.vertical_distance != b.vertical_distance)
              {
                return a.vertical_distance < b.vertical_distance;
              }
              return a.observed_epoch > b.observed_epoch;
            });
  const int n = std::min(max_cols, static_cast<int>(ordered.size()));
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
  {
    out.push_back(ordered[static_cast<size_t>(i)].target);
  }
  if (UJobStageTrace::VisualBlackTraceEnabled())
  {
    const glm::ivec3 focus_block = GetPreferredLoadFocusBlock();
    VisualBlackTraceRecord trace{};
    trace.sample_kind = 5;
    trace.frame_epoch = StreamingFrameEpoch;
    trace.focus_cx = focus_ground_chunk.x;
    trace.focus_cz = focus_ground_chunk.z;
    trace.camera_x = focus_block.x;
    trace.camera_y = focus_block.y;
    trace.camera_z = focus_block.z;
    trace.draw_gate_scan_recent_n = recent_rejections_n;
    trace.draw_gate_scan_recent_age_n = recent_age_n;
    trace.draw_gate_scan_radius_n = in_radius_n;
    trace.draw_gate_scan_drawable_n = drawable_n;
    trace.draw_gate_scan_repairable_n = repairable_n;
    trace.draw_gate_scan_target_n = static_cast<uint32_t>(n);
    UJobStageTrace::NoteVisualBlack(trace);
  }
  return static_cast<int>(out.size());
}

bool UWorld::QueueSettledDrawGateMeshRepair(glm::ivec3 chunk_coord,
                                            bool *out_queued)
{
  if (out_queued)
  {
    *out_queued = false;
  }
  if (!MeshService || !MeshService->HasDrawableGreedyMesh(chunk_coord))
  {
    return false;
  }
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk || !ChunkSliceHasCurrentLightSettlement(*this, chunk_coord) ||
      chunk->GetLightFieldRevision() == 0)
  {
    return false;
  }
  UChunkMeshCache &cache = MeshService->GetCache();
  const uint64_t field_light_rev = chunk->GetLightFieldRevision();
  const MeshPublishRevs published = cache.GetMeshPublishRevs(chunk_coord);
  if (published.light_rev >= field_light_rev &&
      cache.GetMeshedLightRevision(chunk_coord) >= field_light_rev)
  {
    SettledDrawGateMeshRepairRetries.erase(chunk_coord);
    return false;
  }
  auto retry_it = SettledDrawGateMeshRepairRetries.find(chunk_coord);
  // Counts are bounded to1..8. The otherwise unused high bit marks a durable
  // admission which must finish before the normal retry backoff can apply.
  constexpr uint8_t kAdmissionIncomplete = 0x80;
  constexpr uint8_t kAttemptCountMask = 0x0f;
  if (retry_it != SettledDrawGateMeshRepairRetries.end())
  {
    if (retry_it->second.incarnation != chunk->GetIncarnation() ||
        retry_it->second.field_light_revision != field_light_rev)
    {
      SettledDrawGateMeshRepairRetries.erase(retry_it);
      retry_it = SettledDrawGateMeshRepairRetries.end();
    }
    else if (!(retry_it->second.attempts & kAdmissionIncomplete) &&
             StreamingFrameEpoch < retry_it->second.next_retry_epoch)
    {
      return true;
    }
  }
  const bool has_retry_ticket =
      retry_it != SettledDrawGateMeshRepairRetries.end();
  const bool admission_incomplete = has_retry_ticket &&
      (retry_it->second.attempts & kAdmissionIncomplete);
  const bool active_work = cache.IsChunkMeshDirty(chunk_coord) ||
      MeshService->HasInflightMeshBuild(chunk_coord) ||
      cache.IsRemeshAfterApplyPending(chunk_coord) ||
      cache.IsPendingGpuApply(chunk_coord) ||
      cache.IsPendingGpuQueued(chunk_coord) ||
      cache.IsPendingGpuKickedOrDispatched(chunk_coord) ||
      cache.IsGpuExtractInFlight(chunk_coord) ||
      cache.HasPendingCaptureWork(chunk_coord);
  // Healthy accepted work and work belonging to another producer retain
  // their original behavior. Only our unfinished admission is resumed.
  if (active_work && !admission_incomplete)
    return has_retry_ticket;
  uint8_t attempts = 1;
  if (has_retry_ticket)
  {
    const uint8_t previous = retry_it->second.attempts & kAttemptCountMask;
    attempts = admission_incomplete ? previous : static_cast<uint8_t>(
        std::min<int>(static_cast<int>(previous) + 1, 8));
  }
  const uint64_t retry_delay = std::min<uint64_t>(
      8ull << std::min<int>(static_cast<int>(attempts) - 1, 3), 64ull);
  ColumnRecord &column_record = GetColumnRecords().GetOrCreate(
      glm::ivec2(chunk_coord.x, chunk_coord.z),MakeColumnRecordBirthProducer(
          ColumnRecordProducerKind::WorldSettledRepair,chunk,chunk_coord,field_light_rev,1));
  const auto [ticket, inserted] = SettledDrawGateMeshRepairRetries.try_emplace(
      chunk_coord,SettledDrawGateMeshRepairRetry{chunk->GetIncarnation(),field_light_rev,
          StreamingFrameEpoch,static_cast<uint8_t>(attempts | kAdmissionIncomplete)});
  auto &retry = ticket->second;
  retry = {chunk->GetIncarnation(),field_light_rev,StreamingFrameEpoch,
      static_cast<uint8_t>(attempts | kAdmissionIncomplete)};
  const auto stamp_retry = [&]()
  {
    retry = {chunk->GetIncarnation(),field_light_rev,
        StreamingFrameEpoch + retry_delay,attempts};
  };
  if (!active_work)
  {
    // Force the next capture to read the already-settled current field. Keep
    // the durable incomplete marker if any subsequent allocation is refused.
    cache.InvalidateMeshCapture(chunk_coord);
    MeshService->MarkDirty(chunk_coord,
                           MeshRevisionBumpReason::SettledDrawGateRepair);
    if (!cache.IsChunkMeshDirty(chunk_coord))
    {
      if (inserted)
        SettledDrawGateMeshRepairRetries.erase(chunk_coord);
      else if (!admission_incomplete)
        stamp_retry();
      return has_retry_ticket;
    }
    if (out_queued)
      *out_queued = true;
  }
  (void)cache.PrioritizeVisibleLightRepairRemesh(chunk_coord);
  SetColumnEmergeState(glm::ivec3(chunk_coord.x, 0, chunk_coord.z),
                       ColumnEmergeState::Meshing);
  column_record.legal_dark_settled = false;
  column_record.visual = ColumnVisualState::NeedRemesh;
  column_record.visual_obligation = VisualObligation::GeomRepair;
  stamp_retry();
  return true;
}

bool UWorld::IsSettledDrawGateMeshRepairPending(glm::ivec3 chunk_coord) const
{
  const auto retry = SettledDrawGateMeshRepairRetries.find(chunk_coord);
  if (retry == SettledDrawGateMeshRepairRetries.end() || !MeshService)
  {
    return false;
  }
  const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  const ChunkRenderDemandRecord *demand =
      GetRenderDemandStore().Find(chunk_coord);
  if (!chunk || !demand ||
      retry->second.incarnation != chunk->GetIncarnation() ||
      retry->second.field_light_revision != chunk->GetLightFieldRevision() ||
      !ChunkSliceHasCurrentLightSettlement(*this, chunk_coord))
  {
    return false;
  }
  const UChunkMeshCache &cache = MeshService->GetCache();
  const MeshPublishRevs published = cache.GetMeshPublishRevs(chunk_coord);
  return published.light_rev < chunk->GetLightFieldRevision() ||
         cache.GetMeshedLightRevision(chunk_coord) <
             chunk->GetLightFieldRevision();
}

void UWorld::NoteRendererDrawGateRejection(glm::ivec3 chunk_coord)
{
  if (RendererDrawGateRejectPruneEpoch != StreamingFrameEpoch)
  {
    for (auto it = SettledDrawGateMeshRepairRetries.begin();
         it != SettledDrawGateMeshRepairRetries.end();)
    {
      const uint64_t last_retry_epoch = it->second.next_retry_epoch;
      if (StreamingFrameEpoch > last_retry_epoch &&
          StreamingFrameEpoch - last_retry_epoch > 128)
      {
        it = SettledDrawGateMeshRepairRetries.erase(it);
      }
      else
      {
        ++it;
      }
    }
    for (auto it = RecentRendererDrawGateRejections.begin();
         it != RecentRendererDrawGateRejections.end();)
    {
      if (StreamingFrameEpoch > it->second &&
          StreamingFrameEpoch - it->second > 2)
      {
        it = RecentRendererDrawGateRejections.erase(it);
      }
      else
      {
        ++it;
      }
    }
    RendererDrawGateRejectPruneEpoch = StreamingFrameEpoch;
  }

  constexpr size_t kMaxRecentRendererDrawGateRejections = 256;
  if (RecentRendererDrawGateRejections.count(chunk_coord) == 0 &&
      RecentRendererDrawGateRejections.size() >=
          kMaxRecentRendererDrawGateRejections)
  {
    auto oldest = RecentRendererDrawGateRejections.begin();
    for (auto it = RecentRendererDrawGateRejections.begin();
         it != RecentRendererDrawGateRejections.end(); ++it)
    {
      if (it->second < oldest->second)
      {
        oldest = it;
      }
    }
    RecentRendererDrawGateRejections.erase(oldest);
  }
  RecentRendererDrawGateRejections[chunk_coord] = StreamingFrameEpoch;
}

bool UWorld::WasRecentlyRendererDrawGateRejected(glm::ivec3 chunk_coord) const
{
  const auto it = RecentRendererDrawGateRejections.find(chunk_coord);
  return it != RecentRendererDrawGateRejections.end() &&
         StreamingFrameEpoch >= it->second &&
         StreamingFrameEpoch - it->second <= 2;
}

int UWorld::CollectFullyDarkFocusColumns(glm::ivec3 focus_ground_horiz,
                                         int radius_chunks,
                                         std::vector<glm::ivec2> &out,
                                         int max_cols) const
{
  out.clear();
  if (!MeshService || radius_chunks < 0 || max_cols <= 0)
  {
    return 0;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  struct Entry
  {
    int dist;
    glm::ivec2 key;
  };
  std::vector<Entry> entries;
  entries.reserve(64);
  const auto ring = ColumnInterestDomain::Read(focus_ground_horiz, radius_chunks);
  for (int64_t x = ring.min_x; x <= ring.max_x; ++x)
  {
    for (int64_t z = ring.min_z; z <= ring.max_z; ++z)
    {
      const glm::ivec2 key{int(x), int(z)};
      const int dist = int(ChunkRepairHorizontalDistance(key, {focus_ground_horiz.x, focus_ground_horiz.z}));
      if (IsColumnStickyRemesh(key))
      {
        continue;
      }
      // Era26 I-O3: skip Relight/PendingLight ownership. FirstMesh-only must
      // not mask void (dual-debt). Dirty/gpu without FM still counts as
      // progress.
      const auto &flow = GetColumnFlowExecutor();
      const bool has_relight_or_pending =
          flow.Scheduler().Contains(key, ColumnWorkKind::RelightThenMesh) ||
          flow.Scheduler().Contains(key, ColumnWorkKind::PromoteRelight) ||
          IsPendingLightBeforeMesh(key);
      // Era29 P3: near FOV always report fully-dark (VB honesty); far keeps
      // Era26 Relight/Pending skip.
      if (CollectFullyDarkShouldSkipForOwnership(dist, has_relight_or_pending))
      {
        continue;
      }
      const bool first_mesh_only =
          flow.Scheduler().Contains(key, ColumnWorkKind::FirstMesh);
      if (!first_mesh_only && ColumnHasRepairProgress(key))
      {
        continue;
      }
      bool fully_dark = false;
      for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
           cy <= max_cy; ++cy)
      {
        const glm::ivec3 coord(key.x, cy, key.y);
        if (MeshService->HasDrawableGreedyMesh(coord) &&
            MeshService->GetCache().ChunkHasFullyDarkFace(coord) &&
            !ChunkSliceHasCurrentLightSettlement(*this, coord))
        {
          // A fully dark image is still a valid lighting result when its
          // exact slice has a current settlement stamp. Re-relighting it
          // invalidates that proof and can keep the renderer gate closed
          // forever even though no light bytes change.
          fully_dark = true;
          break;
        }
      }
      if (fully_dark)
      {
        entries.push_back({dist, key});
      }
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &a, const Entry &b) { return a.dist < b.dist; });
  const int n = int(std::min<size_t>(max_cols, entries.size()));
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
  {
    out.push_back(entries[static_cast<size_t>(i)].key);
  }
  return static_cast<int>(out.size());
}

int UWorld::RemeshTicketedFullyDarkStalledNearFocus(
    glm::ivec3 /*focus_ground_horiz*/, int /*radius_chunks*/, int /*max_dirty*/)
{
  // Audit16 S5: FullyDark census remesh path deleted — stub kept for ABI/docs.
  // Demand must come from dependency mismatch / coverage owner only.
  return 0;
}

void UWorld::NoteColumnRepairNeeded(glm::ivec2 ground_xz)
{
  StickyRemeshAfterLight.Insert(ground_xz);
}

int UWorld::RemeshColumnSeamTicket(glm::ivec2 ground_xz)
{
  if (!MeshService)
  {
    return 0;
  }
  // Skip if column no longer VisibleBlack — avoid idle emerge churn after heal.
  // Fully-dark (void) remesh cannot invent light — PromoteRelight owns that
  // path.
  bool stale_dark = false;
  bool remesh_owned = false;
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (ColumnHasRemeshOwner(MeshService->IsChunkMeshDirty(coord),
                             MeshService->IsRemeshAfterApplyPending(coord),
                             MeshService->IsPendingGpuApply(coord),
                             MeshService->HasInflightMeshBuild(coord)))
    {
      remesh_owned = true;
    }
    if (!MeshService->HasDrawableGreedyMesh(coord))
    {
      continue;
    }
    if (MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld))
    {
      stale_dark = true;
    }
  }
  // RAA/GPU already owns remesh — do not dual MarkDirty (DrainRemeshSeam).
  if (remesh_owned)
  {
    return 0;
  }
  if (!stale_dark)
  {
    StickyRemeshAfterLight.erase(ground_xz);
    return 0;
  }
  // A10 RelightReplace: MarkRelit owns FullyDark/stale_dark Dirty — skip seam
  // pump.
  if (IsRelightReplaceDirtyOwnerEnabled())
  {
    StickyRemeshAfterLight.erase(ground_xz);
    return 0;
  }
  // Era17 P1: VisibleBlack stale in focus ring always MarkDirty (heal-until).
  // Far/calm skip removed for stale_dark — churn capped by Collect repair_cap.
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int preferred_cy = focus.y;
  const int remesh_min = (preferred_cy - 1) * CHUNK_SIZE;
  const int remesh_max = (preferred_cy + 1) * CHUNK_SIZE + CHUNK_SIZE - 1;
  MeshService->MarkTerrainChunkMeshDirtySeamed(
      glm::ivec3(ground_xz.x, 0, ground_xz.y), remesh_min, remesh_max,
      /*include_horizontal_neighbors=*/false,
      MeshRevisionBumpReason::SettledDrawGateRepair);
  StickyRemeshAfterLight.erase(ground_xz);
  ClearPendingLightBeforeMesh(ground_xz);
  SetColumnEmergeState(glm::ivec3(ground_xz.x, 0, ground_xz.y),
                       ColumnEmergeState::Meshing);
  return 1;
}

bool UWorld::NeedsSpawnRingCatchUp() const
{
  // Phase 5.6.1 PresentableCatchUp: keep heal until shared clear predicate.
  if (PhysicsTelemetryData.EnterSettleSoftForceWithDebt != 0)
  {
    // Phase 5.7R2: use cached VisibilityDebt (WorldStreaming samples O(R²)).
    const int debt = PhysicsTelemetryData.VisibilityDebt;
    const int ring_nr = CountPostLoadRingNotReady();
    const int focus_miss = PhysicsTelemetryData.FocusMissingMesh;
    // Phase 5.7R4: clear latch only on real underfeet presentable.
    const bool underfeet = IsEnterUnderfeetPresentReady();
    if (!EnterPresentableCatchUpClear(PhysicsTelemetryData.SoftDeferOwnedNoGpuN,
                                      PhysicsTelemetryData.SoftDeferEmptyStuckN,
                                      debt, ring_nr, focus_miss, underfeet))
    {
      return true;
    }
  }
  if (IsEnterSessionActive())
  {
    return false;
  }
  // Enter lit / burst / StreamSimple: dense — never cadence-skip the ring walk.
  const bool force_dense = IsEnterLitGateActive() ||
                           GetEnterGameMeshBurstFrames() > 0 ||
                           URuntimeTuning::Get().StreamSimple;
  if (SpawnCatchUpSampleEpoch == StreamingFrameEpoch)
  {
    return CachedNeedsSpawnRingCatchUp;
  }
  if (!force_dense)
  {
    // Cruise: prior-frame telemetry already clear ⇒ skip
    // CountPostLoadRingNotReady for several frames (Refresh used to pay this
    // every frame via setup_probe). Audit P3: while moving, never cadence-skip
    // — west-sea rim debt grows between samples and leaves black columns at
    // LitDrawable edge.
    constexpr uint64_t kCatchUpRecheckFrames = 8;
    const bool cruise_moving = PhysicsTelemetryData.MovementSpeed > 2.0f;
    if (cruise_moving)
    {
      // TickAsyncChunkSystems publishes this readiness count every frame.
      // Rewalking the full visual ring here used to miss the UnfinishedVisual
      // cache whenever the camera crossed a chunk boundary, potentially
      // repeating the full scan inside UpdateStreaming. One frame of telemetry
      // latency is preferable to blocking the movement/streaming thread.
      const bool need = PhysicsTelemetryData.PostLoadRingNotReady > 0;
      CachedNeedsSpawnRingCatchUp = need;
      SpawnCatchUpSampleEpoch = StreamingFrameEpoch;
      return need;
    }
    const bool telemetry_clear =
        PhysicsTelemetryData.PostLoadRingNotReady <= 0 &&
        PhysicsTelemetryData.UnfinishedVisual <= 0;
    if (telemetry_clear && !CachedNeedsSpawnRingCatchUp &&
        SpawnCatchUpSampleEpoch != UINT64_MAX)
    {
      const uint64_t age = StreamingFrameEpoch - SpawnCatchUpSampleEpoch;
      if (age < kCatchUpRecheckFrames)
      {
        return false;
      }
    }
  }
  const bool need = CountPostLoadRingNotReady() > 0;
  CachedNeedsSpawnRingCatchUp = need;
  SpawnCatchUpSampleEpoch = StreamingFrameEpoch;
  return need;
}

std::string
UWorld::FormatPendingLightFocusColumns(glm::ivec3 focus_ground_horiz,
                                       int radius_chunks, int max_cols) const
{
  if (PendingLightBeforeMesh.empty() || radius_chunks < 0 || max_cols <= 0)
  {
    return {};
  }
  struct Entry
  {
    int dist;
    glm::ivec2 key;
  };
  std::vector<Entry> entries;
  entries.reserve(PendingLightBeforeMesh.size());
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const int dist = std::max(std::abs(entry.first.x - focus_ground_horiz.x),
                              std::abs(entry.first.y - focus_ground_horiz.z));
    if (dist > radius_chunks)
    {
      continue;
    }
    entries.push_back({dist, entry.first});
  }
  if (entries.empty())
  {
    return {};
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &a, const Entry &b)
            {
              if (a.dist != b.dist)
              {
                return a.dist > b.dist;
              }
              if (a.key.x != b.key.x)
              {
                return a.key.x < b.key.x;
              }
              return a.key.y < b.key.y;
            });
  std::string out;
  const int n = std::min(max_cols, static_cast<int>(entries.size()));
  for (int i = 0; i < n; ++i)
  {
    if (!out.empty())
    {
      out += ',';
    }
    out += '(' + std::to_string(entries[static_cast<size_t>(i)].key.x) + ',' +
           std::to_string(entries[static_cast<size_t>(i)].key.y) + ')';
  }
  return out;
}

int UWorld::CountBlackStickyFocusMeshes(glm::ivec3 focus_ground_chunk,
                                        int radius_chunks,
                                        std::size_t *out_scanned_columns,
                                        std::size_t *out_y_slice_checks) const
{
  if (out_scanned_columns)
  {
    *out_scanned_columns = 0;
  }
  if (out_y_slice_checks)
  {
    *out_y_slice_checks = 0;
  }
  if (!MeshService || radius_chunks < 0 || StickyRemeshAfterLight.empty())
  {
    return 0;
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  int band_min = std::max(ProceduralTemplate.MinHeight,
                          focus_ground_chunk.y * CHUNK_SIZE - CHUNK_SIZE);
  int band_max =
      std::min(max_y, focus_ground_chunk.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  if (ProceduralTemplate.FillWater)
  {
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE * 2));
  }
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  int sticky = 0;
  for (const glm::ivec2 &key : StickyRemeshAfterLight)
  {
    if (out_scanned_columns)
    {
      ++*out_scanned_columns;
    }
    const int dist = std::max(std::abs(key.x - focus_ground_chunk.x),
                              std::abs(key.y - focus_ground_chunk.z));
    if (dist > radius_chunks)
    {
      continue;
    }
    // Era18: remesh-on-lit MarkRelit inserts sticky before RemeshSeam drain —
    // do not count columns already ticketed / pending light (stop_tail max
    // flicker black_sticky=1 with faces already healing).
    if (GetColumnFlowExecutor().HasRepairTicket(key) ||
        IsPendingLightBeforeMesh(key))
    {
      continue;
    }
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      if (out_y_slice_checks)
      {
        ++*out_y_slice_checks;
      }
      const glm::ivec3 coord(key.x, cy, key.y);
      // I6: sticky set can linger after lit remesh; only count black/stale
      // debt.
      if (MeshService->HasGreedyMesh(coord) &&
          MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld))
      {
        ++sticky;
        break;
      }
    }
  }
  return sticky;
}

int UWorld::CountProvisionalLightPreviewFocusMeshes(
    glm::ivec3 focus_ground_chunk, int radius_chunks,
    std::size_t *out_scanned_mesh_entries) const
{
  if (out_scanned_mesh_entries)
  {
    *out_scanned_mesh_entries = 0;
  }
  if (!MeshService || radius_chunks < 0)
  {
    return 0;
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  int band_min = std::max(ProceduralTemplate.MinHeight,
                          focus_ground_chunk.y * CHUNK_SIZE - CHUNK_SIZE);
  int band_max =
      std::min(max_y, focus_ground_chunk.y * CHUNK_SIZE + CHUNK_SIZE * 2 - 1);
  if (LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold)
  {
    const int eye_y = focus_ground_chunk.y * CHUNK_SIZE;
    band_min = std::max(ProceduralTemplate.MinHeight, eye_y - CHUNK_SIZE);
    band_max = std::min(max_y, eye_y + CHUNK_SIZE * 2);
    if (ProceduralTemplate.FillWater)
    {
      band_min = std::min(
          band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE));
      band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE));
    }
  }
  else if (ProceduralTemplate.FillWater)
  {
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE * 2));
  }
  return MeshService->GetCache().CountProvisionalLightPreviewsNear(
      focus_ground_chunk, radius_chunks, FloorDiv(band_min, CHUNK_SIZE),
      FloorDiv(band_max, CHUNK_SIZE), [this](glm::ivec3 coord)
      { return ShouldDrawProvisionalLightPreview(coord); },
      out_scanned_mesh_entries);
}

int UWorld::CountVisibleBlackFocusMeshes(glm::ivec3 focus_ground_chunk,
                                         int radius_chunks, int *out_no_ticket,
                                         int *out_progress, int *out_stalled,
                                         bool ticketed_consume_scan,
                                         int vb_stable_frames) const
{
  const VisibleBlackFocusCounts counts =
      CountVisibleBlackFocusMeshes(focus_ground_chunk, radius_chunks,
                                   ticketed_consume_scan, vb_stable_frames);
  if (out_no_ticket)
  {
    *out_no_ticket = counts.no_ticket;
  }
  if (out_progress)
  {
    *out_progress = counts.progress;
  }
  if (out_stalled)
  {
    *out_stalled = counts.stalled;
  }
  return counts.focus_n;
}

VisibleBlackFocusCounts UWorld::CountVisibleBlackFocusMeshes(
    glm::ivec3 focus_ground_chunk, int radius_chunks,
    bool ticketed_consume_scan, int vb_stable_frames) const
{
  VisibleBlackFocusCounts counts{};
  if (!MeshService || radius_chunks < 0)
  {
    return counts;
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  const bool moving =
      LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold;
  int band_min = std::max(ProceduralTemplate.MinHeight,
                          focus_ground_chunk.y * CHUNK_SIZE - CHUNK_SIZE);
  int band_max =
      std::min(max_y, focus_ground_chunk.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  if (moving)
  {
    // ColdWall S2b: cruise — eye ±1 cy ∪ sea±CHUNK (not sea±4*CHUNK).
    const int eye_y = focus_ground_chunk.y * CHUNK_SIZE;
    band_min = std::max(ProceduralTemplate.MinHeight, eye_y - CHUNK_SIZE);
    band_max = std::min(max_y, eye_y + CHUNK_SIZE * 2);
    if (ProceduralTemplate.FillWater)
    {
      band_min = std::min(
          band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE));
      band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE));
    }
  }
  else if (ProceduralTemplate.FillWater)
  {
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE * 2));
  }
  // FZ2.5-Perf3: standing VB stable 3+ frames — narrow cy band (eye±1).
  if (!moving && vb_stable_frames >= 3)
  {
    const int eye_y = focus_ground_chunk.y * CHUNK_SIZE;
    band_min = std::max(ProceduralTemplate.MinHeight, eye_y - CHUNK_SIZE);
    band_max = std::min(max_y, eye_y + CHUNK_SIZE * 2);
    if (ProceduralTemplate.FillWater)
    {
      band_min = std::min(
          band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE));
      band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE));
    }
  }
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  auto count_column = [&](glm::ivec2 key)
  {
    bool is_black = false;
    bool column_fully_dark = false;
    bool column_stale_dark = false;
    bool have_stale_coord = false;
    bool have_fully_dark_coord = false;
    bool have_light_mismatch_coord = false;
    glm::ivec3 first_stale_coord{};
    glm::ivec3 first_fully_dark_coord{};
    glm::ivec3 first_light_mismatch_coord{};
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(key.x, cy, key.y);
      if (!MeshService->HasDrawableGreedyMesh(coord))
      {
        continue;
      }
      // Tagged preview surfaces have an ambient shader floor and are tracked
      // separately; they are not black user-visible work even when packed
      // source light is still zero.
      if (ShouldDrawProvisionalLightPreview(coord))
      {
        continue;
      }
      const bool any_dark_face =
          MeshService->GetCache().ChunkHasFullyDarkFace(coord);
      const bool lit_drawable = MeshService->ChunkHasLitDrawableFace(coord);
      // A dark vertex on one face is common in shaded/cave geometry. A slice
      // is fully dark only when it has no lit drawable face at all.
      const bool fully_dark = any_dark_face && !lit_drawable;
      const bool stale_dark =
          MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld);
      if (stale_dark)
      {
        column_stale_dark = true;
        is_black = true;
        if (!have_stale_coord)
        {
          first_stale_coord = coord;
          have_stale_coord = true;
        }
      }
      if (fully_dark)
      {
        column_fully_dark = true;
        is_black = true;
        if (!have_fully_dark_coord)
        {
          first_fully_dark_coord = coord;
          have_fully_dark_coord = true;
        }
      }
      if (column_stale_dark && column_fully_dark)
      {
        break;
      }
    }
    if (!is_black)
    {
      return;
    }
    ++counts.focus_n;
    // PromoteRelight is a region-wide FIFO maintenance request; it does not
    // own repair of this exact dark column. Only targeted work can keep a
    // fully-dark, revision-matched column out of the LegalDark class.
    const bool contains = GetColumnFlowExecutor().HasTargetedRepairTicket(key);
    const bool progress = ColumnHasRepairProgress(key);
    const bool sticky = IsColumnStickyRemesh(key);
    const bool pending_replace = IsPendingLightBeforeMesh(key);
    // A21 residual R1: LegalDark needs matching meshed vs field light revs.
    bool light_revs_match = true;
    if (column_fully_dark)
    {
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(key.x, cy, key.y);
        if (!MeshService->HasDrawableGreedyMesh(coord) ||
            !MeshService->GetCache().ChunkHasFullyDarkFace(coord) ||
            MeshService->ChunkHasLitDrawableFace(coord))
        {
          continue;
        }
        UChunkMeshCache::LitApplyMeshProbe probe{};
        MeshService->FillLitApplyMeshProbe(coord, probe);
        uint64_t field_rev = 0;
        if (const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord))
        {
          field_rev = ch->GetLightFieldRevision();
        }
        // Zero is a real initial revision. Comparing only nonzero stamps
        // incorrectly treated an unstamped dark mesh as current.
        if (probe.meshed_light_rev != field_rev)
        {
          light_revs_match = false;
          if (!have_light_mismatch_coord)
          {
            first_light_mismatch_coord = coord;
            have_light_mismatch_coord = true;
          }
          break;
        }
      }
    }
    const bool counts_progress = ShouldCountVisibleBlackProgress(
        contains || progress || sticky, column_fully_dark, pending_replace);
    if (counts_progress)
    {
      ++counts.progress;
    }
    if (contains && !progress && !sticky)
    {
      ++counts.stalled;
    }
    if (!contains && !progress && !sticky)
    {
      ++counts.no_ticket;
    }
    // A stale lit face remains repair debt even when another Y slice in the
    // same column contains legal dark geometry.
    const bool stale_dark_attr = column_stale_dark;
    const VisibleBlackCause cause = ClassifyVisibleBlackColumn(
        stale_dark_attr, column_fully_dark, contains, progress, sticky,
        pending_replace, light_revs_match);
    switch (cause)
    {
    case VisibleBlackCause::StaleDarkWithLitField:
      ++counts.stale_lit;
      break;
    case VisibleBlackCause::FullyDarkPendingRepair:
      ++counts.fully_dark_repair;
      break;
    case VisibleBlackCause::FullyDarkNoTicket:
      ++counts.fully_dark_no_ticket;
      break;
    case VisibleBlackCause::FullyDarkStalledTicket:
      ++counts.fully_dark_stalled;
      // N04 autopsy I1: sample ≤8 FullyDark stalled for ticket/PendingLight.
      if (counts.stalled_sample_n < 8)
      {
        ++counts.stalled_sample_n;
        if (contains)
        {
          ++counts.stalled_sample_has_ticket_n;
        }
        if (pending_replace)
        {
          ++counts.stalled_sample_pending_light_n;
        }
      }
      break;
    case VisibleBlackCause::LegalDarkNoRepair:
      ++counts.legal_dark;
      break;
    }
    if (UJobStageTrace::VisualBlackTraceEnabled())
    {
      const glm::ivec3 coord =
          have_stale_coord
              ? first_stale_coord
              : (have_light_mismatch_coord ? first_light_mismatch_coord
                                           : first_fully_dark_coord);
      UChunkMeshCache::LitApplyMeshProbe probe{};
      MeshService->FillLitApplyMeshProbe(coord, probe);
      uint64_t field_light_rev = 0;
      if (const UChunk *ch = BlockWorld.GetChunkManager().GetChunk(coord))
      {
        field_light_rev = ch->GetLightFieldRevision();
      }
      const MeshPublishRevs published =
          MeshService->GetCache().GetMeshPublishRevs(coord);
      VisualBlackTraceRecord trace{};
      trace.focus_cx = focus_ground_chunk.x;
      trace.focus_cz = focus_ground_chunk.z;
      trace.cx = coord.x;
      trace.cy = coord.y;
      trace.cz = coord.z;
      trace.frame_epoch = StreamingFrameEpoch;
      trace.cause = static_cast<uint8_t>(cause);
      trace.meshed_light_rev = probe.meshed_light_rev;
      trace.field_light_rev = field_light_rev;
      trace.published_geom_rev = published.geom_rev;
      trace.published_light_rev = published.light_rev;
      const UChunkMeshCache &trace_cache = MeshService->GetCache();
      trace.mesh_dirty_queue_kind = trace_cache.GetDirtyQueueTrace(
          coord, trace.mesh_dirty_queue_index, trace.mesh_dirty_queue_size);
      trace.mesh_dirty_queue_age_frames =
          trace_cache.GetDirtyQueueAgeFrames(coord);
      const ColumnRenderableState column_render_state =
          GetColumnRenderableState(key);
      trace.renderer_column_reason =
          static_cast<uint8_t>(column_render_state.reason);
      trace.renderer_column_draw_ok = column_render_state.draw_ok ? 1u : 0u;
      trace.renderer_column_has_repair_ticket =
          column_render_state.has_repair_ticket ? 1u : 0u;
      const bool relight_queued = IsTerrainColumnRelightQueued(key);
      const auto relight_queue =
          Persistence ? Persistence->GetTerrainColumnRelightQueueInfo(
                            glm::ivec2(key.x * CHUNK_SIZE, key.y * CHUNK_SIZE))
                      : UWorldPersistence::TerrainColumnRelightQueueInfo{};
      const bool relight_inflight = IsAsyncRelightColumnInFlight(key);
      const bool defer_until_lit = trace_cache.IsDeferMeshUntilLit(coord);
      const bool soft_defer_held = MeshService->IsSoftDeferHeld(coord);
      const bool column_lit_ready =
          IsColumnLitReady(glm::ivec3(key.x, 0, key.y));
      const bool lit_gate_required = RequiresLightingLitGate();
      trace.relight_owner_flags =
          (pending_replace ? 1u << 0 : 0u) | (relight_queued ? 1u << 1 : 0u) |
          (relight_inflight ? 1u << 2 : 0u) | (defer_until_lit ? 1u << 3 : 0u) |
          (soft_defer_held ? 1u << 4 : 0u) | (column_lit_ready ? 1u << 5 : 0u) |
          (lit_gate_required ? 1u << 6 : 0u) | (contains ? 1u << 7 : 0u) |
          (relight_queue.deferred_far ? 1u << 8 : 0u);
      const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
      trace.column_flow_ticket_flags =
          (flow_scheduler.Contains(key, ColumnWorkKind::RelightThenMesh)
               ? 1u << 0
               : 0u) |
          (flow_scheduler.Contains(key, ColumnWorkKind::FirstMesh) ? 1u << 1
                                                                   : 0u) |
          (flow_scheduler.Contains(key, ColumnWorkKind::RemeshSeam) ? 1u << 2
                                                                    : 0u) |
          (flow_scheduler.Contains(key, ColumnWorkKind::PromoteRelight)
               ? 1u << 3
               : 0u);
      UChunkMeshCache::StaleDarkWitness stale_witness{};
      const bool slice_stale_dark =
          MeshService->GetCache().ChunkHasStaleDarkFaces(coord, BlockWorld,
                                                         &stale_witness);
      const bool slice_lit_drawable =
          MeshService->ChunkHasLitDrawableFace(coord);
      const bool slice_any_dark_face =
          MeshService->GetCache().ChunkHasFullyDarkFace(coord);
      trace.flags = static_cast<uint16_t>(
          (contains ? 1u << 0 : 0u) | (progress ? 1u << 1 : 0u) |
          (sticky ? 1u << 2 : 0u) | (pending_replace ? 1u << 3 : 0u) |
          (light_revs_match ? 1u << 4 : 0u) |
          (probe.has_drawable ? 1u << 5 : 0u) |
          (slice_any_dark_face ? 1u << 6 : 0u) |
          (probe.is_dirty ? 1u << 7 : 0u) | (probe.raa_pending ? 1u << 8 : 0u) |
          (probe.gpu_pending ? 1u << 9 : 0u) |
          (probe.inflight ? 1u << 10 : 0u) |
          (column_stale_dark ? 1u << 11 : 0u) |
          (probe.gpu_resident ? 1u << 12 : 0u) |
          (slice_stale_dark ? 1u << 13 : 0u) |
          (slice_lit_drawable ? 1u << 14 : 0u));
      if (const ChunkRenderDemandRecord *demand =
              GetRenderDemandStore().Find(coord))
      {
        trace.world_epoch = demand->world_epoch;
        trace.incarnation = demand->incarnation;
        trace.demand_incarnation = demand->incarnation;
        trace.attempt_id =
            demand->has_active_attempt ? demand->active_attempt_id : 0;
        trace.desired_geom_rev = demand->desired_geom_rev;
        trace.desired_light_rev = demand->desired_light_rev;
        trace.demand_published_geom_rev = demand->published_geom_rev;
        trace.demand_published_light_rev = demand->published_light_rev;
        trace.settled_light_rev = demand->settled_light_rev;
        trace.has_settled_light = demand->has_settled_light ? 1 : 0;
        trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        trace.face_debt_mask = demand->face_debt_mask;
        trace.overlay_face_debt_mask = demand->overlay_face_debt_mask;
        trace.peer_face_debt_mask = demand->peer_face_debt_mask;
        if (demand->has_active_attempt)
        {
          trace.flags = static_cast<uint16_t>(trace.flags | (1u << 15));
        }
      }
      if (const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord))
      {
        trace.non_air_blocks = chunk->GetNonAirCount();
        trace.chunk_content_revision = chunk->GetContentRevision();
        trace.incarnation = chunk->GetIncarnation();
      }
      trace.mesh_revision = MeshService->GetChunkMeshRevision(coord);
      if (slice_stale_dark)
      {
        trace.stale_sample_x = stale_witness.sampled_block.x;
        trace.stale_sample_y = stale_witness.sampled_block.y;
        trace.stale_sample_z = stale_witness.sampled_block.z;
        trace.stale_source_cx = stale_witness.source_chunk.x;
        trace.stale_source_cy = stale_witness.source_chunk.y;
        trace.stale_source_cz = stale_witness.source_chunk.z;
        trace.stale_source_incarnation = stale_witness.source_incarnation;
        trace.stale_source_light_rev = stale_witness.source_light_revision;
        trace.stale_face_index = stale_witness.face_index;
        trace.stale_sample_light = stale_witness.packed_light;
        trace.stale_sample_gpu_path = stale_witness.gpu_probe ? 1 : 0;
        bool cache_entry_present = false;
        bool halo_stamp_valid = false;
        trace.stale_mesh_halo_state = static_cast<uint8_t>(
            MeshService->GetCache().GetPublishedLightHaloState(
                coord, BlockWorld, &cache_entry_present, &halo_stamp_valid));
        trace.stale_mesh_cache_entry_present = cache_entry_present ? 1 : 0;
        trace.stale_mesh_halo_stamp_valid = halo_stamp_valid ? 1 : 0;
      }
      UJobStageTrace::NoteVisualBlack(trace);
    }
  };
  std::unordered_set<uint64_t> counted_cols;
  counted_cols.reserve(
      static_cast<size_t>((radius_chunks * 2 + 1) * (radius_chunks * 2 + 1)));
  auto count_column_once = [&](glm::ivec2 key)
  {
    const uint64_t col_key =
        (static_cast<uint64_t>(static_cast<uint32_t>(key.x)) << 32) |
        static_cast<uint32_t>(key.y);
    if (!counted_cols.insert(col_key).second)
    {
      return;
    }
    count_column(key);
  };
  if (ticketed_consume_scan)
  {
    GetColumnFlowExecutor().Scheduler().ForEachOccupiedColumn(
        count_column_once);
    for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
    {
      for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
      {
        const glm::ivec2 key(focus_ground_chunk.x + dx,
                             focus_ground_chunk.z + dz);
        if (GetColumnFlowExecutor().HasRepairTicket(key))
        {
          continue;
        }
        if (!ColumnHasRepairProgress(key) && !IsColumnStickyRemesh(key))
        {
          continue;
        }
        count_column_once(key);
      }
    }
  }
  else
  {
    for (int dx = -radius_chunks; dx <= radius_chunks; ++dx)
    {
      for (int dz = -radius_chunks; dz <= radius_chunks; ++dz)
      {
        count_column_once(
            glm::ivec2(focus_ground_chunk.x + dx, focus_ground_chunk.z + dz));
      }
    }
  }
  return counts;
}

bool UWorld::ColumnHasRepairProgress(glm::ivec2 ground_xz) const
{
  if (IsPendingLightBeforeMesh(ground_xz))
  {
    return true;
  }
  if (!MeshService)
  {
    return false;
  }
  // Era22 I-S2 / Era23 I-V6: SoftDeferHeld ∈ progress only when not fully-dark
  // (Held must not skip CollectFullyDark / mask void faces on 172232).
  if (MeshService->HasSoftDeferHeldInColumn(ground_xz))
  {
    bool fully_dark = false;
    const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
    for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
         cy <= max_cy; ++cy)
    {
      const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
      if (MeshService->HasDrawableGreedyMesh(coord) &&
          MeshService->GetCache().ChunkHasFullyDarkFace(coord))
      {
        fully_dark = true;
        break;
      }
    }
    if (SoftDeferHeldCountsAsVoidProgress(true, fully_dark))
    {
      return true;
    }
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  if (MeshService->HasDirtyInColumnBand(ground_xz, ProceduralTemplate.MinHeight,
                                        max_y))
  {
    return true;
  }
  const int max_cy = FloorDiv(max_y, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (MeshService->IsRemeshAfterApplyPending(coord) ||
        MeshService->IsPendingGpuApply(coord) ||
        MeshService->IsPendingGpuQueued(coord) ||
        MeshService->IsPendingGpuKickedOrDispatched(coord) ||
        MeshService->HasInflightMeshBuild(coord))
    {
      return true;
    }
  }
  return false;
}

bool UWorld::ShouldDeferRepairReticketUntilGpuApplied(
    glm::ivec2 ground_xz) const
{
  if (!MeshService)
  {
    return false;
  }
  const int max_cy = FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE);
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (MeshService->IsPendingGpuApply(coord) ||
        MeshService->IsGpuExtractInFlight(coord))
    {
      return true;
    }
  }
  return false;
}

int UWorld::CountPendingDarkFocusMeshes(glm::ivec3 focus_ground_chunk,
                                        int radius_chunks,
                                        std::size_t *out_scanned_columns,
                                        std::size_t *out_y_slice_checks) const
{
  if (out_scanned_columns)
  {
    *out_scanned_columns = 0;
  }
  if (out_y_slice_checks)
  {
    *out_y_slice_checks = 0;
  }
  // Soft-defer first mesh under PendingLight: terrain exists but is black.
  // Separate from StickyRemeshAfterLight so SyncIdle is not spuriously opened.
  if (!MeshService || radius_chunks < 0 || PendingLightBeforeMesh.empty())
  {
    return 0;
  }
  const int max_y = ProceduralTemplate.MaxHeight;
  const int sea = ProceduralTemplate.SeaLevel;
  int band_min = std::max(ProceduralTemplate.MinHeight,
                          focus_ground_chunk.y * CHUNK_SIZE - CHUNK_SIZE);
  int band_max =
      std::min(max_y, focus_ground_chunk.y * CHUNK_SIZE + CHUNK_SIZE * 3 - 1);
  if (ProceduralTemplate.FillWater)
  {
    band_min = std::min(
        band_min, std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE * 4));
    band_max = std::max(band_max, std::min(max_y, sea + CHUNK_SIZE * 2));
  }
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  int dark = 0;
  for (const auto &entry : PendingLightBeforeMesh)
  {
    if (out_scanned_columns)
    {
      ++*out_scanned_columns;
    }
    const glm::ivec2 &key = entry.first;
    const int dist = std::max(std::abs(key.x - focus_ground_chunk.x),
                              std::abs(key.y - focus_ground_chunk.z));
    if (dist > radius_chunks)
    {
      continue;
    }
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      if (out_y_slice_checks)
      {
        ++*out_y_slice_checks;
      }
      if (MeshService->HasGreedyMesh(glm::ivec3(key.x, cy, key.y)))
      {
        ++dark;
        break;
      }
    }
  }
  return dark;
}

bool UWorld::IsColumnStickyRemesh(glm::ivec2 ground_xz) const
{
  return StickyRemeshAfterLight.count(ground_xz) != 0;
}

void UWorld::ClearStickyRemeshAfterLightColumn(glm::ivec2 ground_xz)
{
  if (StickyRemeshAfterLight.erase(ground_xz))
  {
    ++PhysicsTelemetryData.StickyEraseRemeshCommitN;
  }
}

void UWorld::NoteStickyRemeshAfterLight(glm::ivec2 ground_xz)
{
  if (StickyRemeshAfterLight.Insert(ground_xz))
  {
    ++PhysicsTelemetryData.StickyInsertOtherN;
  }
}

bool UWorld::IsColumnDiskLightComplete(glm::ivec2 ground_xz) const
{
  return Persistence && Persistence->IsColumnLightComplete(ground_xz);
}

int UWorld::SyncIdleFocusGreedyRemesh(int max_columns)
{
  if (!MeshService || !BlockRegistry || max_columns <= 0)
  {
    return 0;
  }
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = GetStreamingFocusRadius();
  const int max_y = ProceduralTemplate.MaxHeight;
  // Narrow player band only — full sea±4*CHUNK caused mesh_emerge 500–740ms
  // spikes on manual stop (perf_20260720-194911).
  const int band_min =
      std::max(ProceduralTemplate.MinHeight, focus.y * CHUNK_SIZE - CHUNK_SIZE);
  const int band_max =
      std::min(max_y, focus.y * CHUNK_SIZE + CHUNK_SIZE * 2 - 1);
  const int preferred_cy = focus.y;
  struct Candidate
  {
    int dist;
    glm::ivec2 key;
    int min_y;
    int max_y;
  };
  std::vector<Candidate> candidates;
  candidates.reserve(StickyRemeshAfterLight.size() + 8);
  auto try_add = [&](const glm::ivec2 &key, int dist)
  {
    const glm::ivec3 ground(key.x, 0, key.y);
    if (!IsColumnLitReady(ground) &&
        GetColumnEmergeState(ground) != ColumnEmergeState::Meshing)
    {
      return;
    }
    // DrainRemeshSeam must not MarkDirty when RAA/GPU already owns remesh.
    for (int cy = FloorDiv(band_min, CHUNK_SIZE);
         cy <= FloorDiv(band_max, CHUNK_SIZE); ++cy)
    {
      const glm::ivec3 coord(key.x, cy, key.y);
      if (ColumnHasRemeshOwner(MeshService->IsChunkMeshDirty(coord),
                               MeshService->IsRemeshAfterApplyPending(coord),
                               MeshService->IsPendingGpuApply(coord),
                               MeshService->HasInflightMeshBuild(coord)))
      {
        return;
      }
    }
    int remesh_min = band_min;
    int remesh_max = band_max;
    if (const auto pit = PendingLightBeforeMesh.find(key);
        pit != PendingLightBeforeMesh.end())
    {
      const int span = pit->second.max_y - pit->second.min_y;
      if (span >= 0 && span <= CHUNK_SIZE * 3)
      {
        remesh_min = std::min(remesh_min, pit->second.min_y);
        remesh_max = std::max(remesh_max, pit->second.max_y);
      }
    }
    // Clamp to ±1 cy around player — at most 3 sync rebuilds per column.
    remesh_min = std::max(remesh_min, (preferred_cy - 1) * CHUNK_SIZE);
    remesh_max =
        std::min(remesh_max, (preferred_cy + 1) * CHUNK_SIZE + CHUNK_SIZE - 1);
    bool has_mesh = false;
    for (int cy = FloorDiv(remesh_min, CHUNK_SIZE);
         cy <= FloorDiv(remesh_max, CHUNK_SIZE); ++cy)
    {
      if (MeshService->HasGreedyMesh(glm::ivec3(key.x, cy, key.y)))
      {
        has_mesh = true;
        break;
      }
    }
    if (!has_mesh)
    {
      return;
    }
    candidates.push_back({dist, key, remesh_min, remesh_max});
  };
  for (const glm::ivec2 &key : StickyRemeshAfterLight)
  {
    const int dist =
        std::max(std::abs(key.x - focus.x), std::abs(key.y - focus.z));
    if (dist > radius)
    {
      continue;
    }
    try_add(key, dist);
  }
  // Era22: NEVER fall back to remeshing the focus ring when sticky is empty
  // or all remesh-owned. That sorted dist=0 first and forever remeshed the
  // column under the player (manual 172208: only underfeet flickers; fly to
  // next chunk → that one flickers). Sticky/TickDerived owns true debt.
  if (candidates.empty())
  {
    return 0;
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            { return a.dist < b.dist; });
  int synced = 0;
  std::vector<glm::ivec2> synced_keys;
  synced_keys.reserve(static_cast<size_t>(max_columns));
  for (const Candidate &c : candidates)
  {
    if (synced >= max_columns)
    {
      break;
    }
    const glm::ivec3 ground(c.key.x, 0, c.key.y);
    MeshService->MarkTerrainChunkMeshDirtySeamed(
        ground, c.min_y, c.max_y, /*include_horizontal_neighbors=*/false,
        MeshRevisionBumpReason::SettledDrawGateRepair);
    SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
    synced_keys.push_back(c.key);
    ++synced;
  }
  if (synced <= 0)
  {
    return 0;
  }
  for (const glm::ivec2 &key : synced_keys)
  {
    const Candidate *found = nullptr;
    for (const Candidate &c : candidates)
    {
      if (c.key == key)
      {
        found = &c;
        break;
      }
    }
    if (!found)
    {
      continue;
    }
    const int cy0 = FloorDiv(found->min_y, CHUNK_SIZE);
    const int cy1 = FloorDiv(found->max_y, CHUNK_SIZE);
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      // Closeout C: idle VB/stale drawable remesh → RemeshQ.
      MeshService->MarkDirty(glm::ivec3(key.x, cy, key.y),
                             MeshRevisionBumpReason::PostLightMeshFinalize);
    }
    StickyRemeshAfterLight.erase(key);
    ClearPendingLightBeforeMesh(key);
    SetColumnEmergeState(glm::ivec3(key.x, 0, key.y),
                         ColumnEmergeState::Meshing);
  }
  return synced;
}

int UWorld::ClearPendingLightAfterMeshCommitted(int max_columns)
{
  return ClearPendingLightAfterMeshCommitted(max_columns, nullptr);
}

int UWorld::ClearPendingLightAfterMeshCommitted(
    int max_columns, ColumnLightMaintenanceObservation *observation)
{
  if (!MeshService || max_columns <= 0 ||
      (PendingLightBeforeMesh.empty() && StickyRemeshAfterLight.empty()))
  {
    return 0;
  }
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int radius = GetStreamingFocusRadius();
  const int max_y = ProceduralTemplate.MaxHeight;
  const auto band = IdleLightBand::Read(focus.y, ProceduralTemplate.MinHeight,
      max_y, ProceduralTemplate.FillWater, ProceduralTemplate.SeaLevel);
  if (!band) return 0;
  const int band_min = band->low, band_max = band->high;
  if (auto *watch = ColumnWorldPass::observer)
    watch->maintenance = ColumnWorldPass::Direct(ColumnRecords,
        ColumnWorldPass::Source::Maintenance, kColumnLightMaintenanceVisits);
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  int cleared = 0;
  const auto service_pending = [&]
  {
    const auto visits = std::min(kColumnLightMaintenanceVisits, PendingLightRepairScan.size());
    for (size_t n = 0; n < visits && !PendingLightRepairScan.empty() && cleared < max_columns; ++n)
    {
      if (observation)
        ++observation->pending_visits;
      // Recovery rotates this same circular list, but applies a different
      // predicate. Sharing its cursor can hide the same keys from it forever.
      const auto entry = PendingLightAfterMeshCursor.value_or(PendingLightRepairScan.begin());
      const auto key = *entry;
      const auto next = std::next(entry);
      PendingLightAfterMeshCursor = next == PendingLightRepairScan.end()
          ? PendingLightRepairScan.begin() : next;
      const auto it = PendingLightBeforeMesh.find(key);
      if (it == PendingLightBeforeMesh.end())
        continue;
      const auto dist = ChunkRepairHorizontalDistance(key, {focus.x, focus.z});
      if (dist > radius)
      {
        continue;
      }
      const glm::ivec3 ground(key.x, 0, key.y);
      const ColumnRecord *settled_rec = ColumnRecords.Find(key);
      const bool legal_settled_early =
          settled_rec && settled_rec->legal_dark_settled;
      if (!IsColumnLitReady(ground, observation) && !legal_settled_early)
      {
        continue;
      }
      // PendingLight owns a recorded Y range. Do not satisfy it with a mesh
      // from the camera's current vertical band, which may be unrelated.
      const int ticket_min_y =
          std::max(ProceduralTemplate.MinHeight, it->second.min_y);
      const int ticket_max_y = std::min(max_y, it->second.max_y);
      if (ticket_max_y < ticket_min_y)
      {
        continue;
      }
      const int ticket_cy0 = FloorDiv(ticket_min_y, CHUNK_SIZE);
      const int ticket_cy1 = FloorDiv(ticket_max_y, CHUNK_SIZE);
      bool has_terminal_slice = false;
      bool all_resident_slices_accounted = true;
      for (int cy = ticket_cy0; cy <= ticket_cy1; ++cy)
      {
        const glm::ivec3 coord(key.x, cy, key.y);
        if (MeshService->HasGreedyMesh(coord))
        {
          has_terminal_slice = true;
          continue;
        }
        if (MeshService->IsPendingGpuApply(coord) ||
            MeshService->HasInflightMeshBuild(coord))
        {
          has_terminal_slice = true;
          continue;
        }
        const UChunk *slice = BlockWorld.GetChunkManager().GetChunk(coord);
        if (slice && slice->IsAirOnly())
        {
          has_terminal_slice = true;
        }
        else if (slice)
        {
          all_resident_slices_accounted = false;
          break;
        }
      }
      if (!has_terminal_slice || !all_resident_slices_accounted)
      {
        continue;
      }
      // A40/A42e: PendingLight clears on terminal Relight outcome (LitDrawable /
      // LitReady or LegalDarkSettled) — checked via IsColumnLitReady above.
      // Observational FullyDark/StaleVL mesh must NOT pin PL: SoftDefer stays ON,
      // ShouldRejectDarkMeshCommit rejects remesh, Capture stays dark (A42d
      // ok_remesh>0 / VB stuck). LightRepair remesh heals after SoftDefer lifts.
      if (MeshService->HasDirtyInColumnBand(key, it->second.min_y,
                                            it->second.max_y))
      {
        bool only_gpu_inflight = true;
        for (int cy = ticket_cy0; cy <= ticket_cy1; ++cy)
        {
          const glm::ivec3 coord(key.x, cy, key.y);
          if (!MeshService->IsChunkMeshDirty(coord))
          {
            continue;
          }
          if (!MeshService->IsPendingGpuApply(coord) &&
              !MeshService->HasInflightMeshBuild(coord))
          {
            only_gpu_inflight = false;
            break;
          }
        }
        if (!only_gpu_inflight)
        {
          continue;
        }
      }
      ReleaseInactiveAsyncRelightColumn(key);
      it->second.Reconcile(
          [&](int cy)
          {
            return HasCurrentColumnLightCoverage(
                key, cy * CHUNK_SIZE, cy * CHUNK_SIZE + CHUNK_SIZE - 1,
                observation);
          });
      if (!it->second.Empty())
      {
        continue;
      }
      ErasePendingLightRange(it);
      StickyRemeshAfterLight.erase(key);
      // A41: ClearPending must not write RenderReady — sole Ready = LitDrawable.
      SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
      ++cleared;
    }
  };
  const auto service_sticky = [&]
  {
    const auto visits = std::min(kColumnLightMaintenanceVisits, StickyRemeshAfterLight.size());
    for (size_t n = 0; n < visits && !StickyRemeshAfterLight.empty() && cleared < max_columns; ++n)
    {
      if (observation)
        ++observation->sticky_visits;
      const auto key = StickyRemeshAfterLight.RotateFront();
      if (PendingLightBeforeMesh.count(key) != 0)
      {
        continue;
      }
      const auto dist = ChunkRepairHorizontalDistance(key, {focus.x, focus.z});
      if (dist > radius)
      {
        StickyRemeshAfterLight.erase(key);
        continue;
      }
      const glm::ivec3 ground(key.x, 0, key.y);
      bool has_mesh = false;
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        if (MeshService->HasGreedyMesh(glm::ivec3(key.x, cy, key.y)))
        {
          has_mesh = true;
          break;
        }
      }
      if (!has_mesh)
      {
        continue;
      }
      // I6: lit + mesh + no stale-dark → clear sticky even if Dirty still queues
      // remesh. Holding sticky for Dirty pinned autofly post_stop sticky 4–6
      // while manual calm clears to 0 (async remesh does not need sticky SoT).
      bool still_stale = false;
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(key.x, cy, key.y);
        if (MeshService->HasGreedyMesh(coord) &&
            MeshService->ChunkHasStaleDarkFaces(coord, BlockWorld))
        {
          still_stale = true;
          break;
        }
      }
      // Trusted disk bake-before-present: promote LitReady only when remesh left
      // non-FullyDark drawable (residual void → RelightThenMesh, not LitReady).
      if (!IsColumnLitReady(ground, observation))
      {
        const bool trusted =
            Persistence && Persistence->IsColumnLightComplete(key);
        bool has_lit_drawable = false;
        bool remesh_in_flight = false;
        for (int cy = cy0; cy <= cy1; ++cy)
        {
          const glm::ivec3 coord(key.x, cy, key.y);
          if (MeshService->HasDrawableGreedyMesh(coord) &&
              !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
          {
            has_lit_drawable = true;
          }
          if (ColumnHasRemeshOwner(MeshService->IsChunkMeshDirty(coord),
                                   MeshService->IsRemeshAfterApplyPending(coord),
                                   MeshService->IsPendingGpuApply(coord),
                                   MeshService->HasInflightMeshBuild(coord)))
          {
            remesh_in_flight = true;
          }
        }
        if (!trusted ||
            !ShouldSetLitReadyOnTrustedDisk(has_lit_drawable, remesh_in_flight))
        {
          // Residual FullyDark after remesh: RelightThenMesh owns heal, not
          // LitReady.
          if (trusted && !remesh_in_flight)
          {
            bool any_drawable = false;
            for (int cy = cy0; cy <= cy1; ++cy)
            {
              if (MeshService->HasDrawableGreedyMesh(
                      glm::ivec3(key.x, cy, key.y)))
              {
                any_drawable = true;
                break;
              }
            }
            if (any_drawable && !has_lit_drawable)
            {
              ColumnWorldPass::Note(ColumnWorldPass::Source::Maintenance);
              GetColumnFlowExecutor().EnqueueForWorld(*this, key,
                                              ColumnWorkKind::RelightThenMesh,
                                              /*priority=*/80);
            }
          }
          continue;
        }
        SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
      }
      else if (still_stale)
      {
        continue;
      }
      if (MeshService->HasDirtyInColumnBand(key, band_min, band_max))
      {
        // Keep draining remesh, but sticky gate is for black/stale faces only.
        StickyRemeshAfterLight.erase(key);
        // A41: sticky clear → LitReady, not RenderReady (sole Ready =
        // LitDrawable).
        SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
        ++cleared;
        continue;
      }
      // Keep sticky only while stale-dark remesh debt remains. Void-edge faces
      // are Relight-owned — holding sticky forced RemeshSeam thrash (201621).
      StickyRemeshAfterLight.erase(key);
      SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
      ++cleared;
    }
  };

  // A lane reaching the shared completion budget must not starve the other.
  const bool both_lanes = !PendingLightRepairScan.empty() && !StickyRemeshAfterLight.empty();
  const bool sticky_first = both_lanes && ServiceStickyRemeshFirst;
  if (both_lanes)
    ServiceStickyRemeshFirst = !ServiceStickyRemeshFirst;
  if (sticky_first)
  {
    service_sticky();
    service_pending();
  }
  else
  {
    service_pending();
    service_sticky();
  }
  return cleared;
}

int UWorld::PruneStickyRemeshOutside(glm::ivec3 focus_ground_chunk,
                                     int radius_chunks)
{
  if (StickyRemeshAfterLight.empty() || radius_chunks < 0)
  {
    return 0;
  }
  int pruned = 0;
  for (auto it = StickyRemeshAfterLight.begin();
       it != StickyRemeshAfterLight.end();)
  {
    const int dist = std::max(std::abs(it->x - focus_ground_chunk.x),
                              std::abs(it->y - focus_ground_chunk.z));
    if (dist > radius_chunks)
    {
      it = StickyRemeshAfterLight.erase(it);
      ++pruned;
    }
    else
    {
      ++it;
    }
  }
  return pruned;
}


} // namespace cutum
