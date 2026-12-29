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
#include "Render/Backend/RenderBackendFactory.h"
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
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/ColumnRelightInputs.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightChangeSet.h"
#include "World/Lighting/LightSampleApproach.h"
#include "World/Lighting/LightingPipelineFactory.h"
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
#include "World/Physics/WorldMovementPhysicsService.h"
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

bool UWorld::HasMeshOrFirstMeshOwner(glm::ivec3 coord) const
{

  const glm::ivec2 column(coord.x, coord.z);
  const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
  return MeshService->GetCache().IsChunkMeshDirty(coord) ||
         MeshService->HasInflightMeshBuild(coord) ||
         MeshService->IsPendingGpuApply(coord) ||
         MeshService->IsGpuExtractInFlight(coord) ||
         MeshService->GetCache().HasPendingCaptureWork(coord) ||
         // A FirstMesh ticket owns a geometry-admission scan. Relight
         // tickets only admit/promote light work; after a completed apply
         // they do not guarantee that any slice was dirtied or meshed.
         flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh);
}

bool UWorld::ColumnHasMeshOrGpuOwner(glm::ivec3 coord) const
{

  if (MeshService->HasMeshSatisfyingColumnReady(coord))
  {
    return true;
  }
  // F3: published lit live GPU counts as presentable during pending remesh.
  if (MeshService->GetCache().HasLiveGpuDraw(coord) &&
      !MeshService->GetCache().ChunkHasFullyDarkFace(coord))
  {
    return true;
  }
  return MeshService->IsPendingGpuApply(coord) ||
         MeshService->IsGpuExtractInFlight(coord);
}

namespace
{

void AccumulateRelightEnqueueTimings(PhysicsTelemetry &telemetry,
                                     const AsyncRelightEnqueueTimings &timings)
{
  telemetry.RelightCaptureLockWaitMs += timings.capture_lock_wait_ms;
  telemetry.RelightSnapshotCopyMs += timings.snapshot_copy_ms;
  telemetry.RelightDependencyStampMs += timings.dependency_stamp_ms;
  telemetry.RelightSubmitSetupMs += timings.submit_setup_ms;
  telemetry.RelightQueueSubmitMs += timings.queue_submit_ms;
}

bool ChunkSliceHasCurrentLightSettlement(const UWorld &world, glm::ivec3 coord)
{
  const UChunk *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
  const ChunkRenderDemandRecord *demand =
      world.GetRenderDemandStore().Find(coord);
  if (!LightSettlementMatchesCurrentCalculation(
          demand, chunk,
          world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
          world.GetBlockWorld(),
          world.GetBlockRegistry().GetDefinitionsCatalogSnapshot()))
  {
    return false;
  }
  // Light calculation settlement and mesh publication are separate proofs.
  // A current settled field may still have an older/unpublished mesh; callers
  // use this helper to decide whether lighting work is needed. The renderer
  // independently checks desired/published mesh revisions before drawing.
  return true;
}

bool CurrentSlicePublicationInputsReadyForWarmup(const UWorld &world,
                                                 glm::ivec3 coord)
{
  const auto &mesh = world.GetMeshService();
  const auto &cache = mesh.GetCache();
  const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
  const auto *demand = world.GetRenderDemandStore().Find(coord);
  if (!chunk || !mesh.HasMeshSatisfyingColumnReady(coord) ||
      cache.HasProvisionalLightPreview(coord) ||
      mesh.IsRemeshAfterApplyPending(coord) ||
      mesh.HasInflightMeshBuild(coord) || mesh.IsPendingGpuApply(coord) ||
      mesh.IsGpuExtractInFlight(coord) || cache.HasPendingCaptureWork(coord))
    return false;
  // Flat publications have geometry/input provenance, but no physical light
  // calculation obligation. Full lighting additionally needs its current
  // calculation and demand/publication witnesses.
  if (!world.RequiresLightingLitGate())
    return cache.IsPublishedMeshCurrentForInputs(coord, world.GetBlockWorld());
  if (!demand || !ChunkSliceHasCurrentLightSettlement(world, coord))
    return false;
  const auto published = cache.GetMeshPublishRevs(coord);
  return published.light_rev == chunk->GetLightFieldRevision() &&
         cache.GetMeshedLightRevision(coord) ==
             chunk->GetLightFieldRevision() &&
         (!ChunkDemandAuthorityEnabled() ||
          (demand->desired_light_rev <= demand->published_light_rev &&
           demand->desired_geom_rev <= demand->published_geom_rev &&
           demand->desired_coverage_gen <= demand->published_coverage_gen)) &&
         mesh.GetChunkMeshRevision(coord) <= published.geom_rev &&
         cache.IsPublishedMeshCurrentForInputs(coord, world.GetBlockWorld());
}

bool CurrentSlicePublicationReadyForWarmup(const UWorld &world,
                                           glm::ivec3 coord)
{
  return !world.GetMeshService().IsChunkMeshDirty(coord) &&
         CurrentSlicePublicationInputsReadyForWarmup(world, coord);
}

bool CurrentOccludedSliceReadyForWarmup(const UWorld &world, glm::ivec3 coord)
{
  return !world.GetMeshService().HasDrawableGreedyMesh(coord) &&
         CurrentSlicePublicationReadyForWarmup(world, coord);
}

int CountMissingSlicesInRange(const UBlockWorld &world,
                              const UWorldMeshService *mesh_service,
                              glm::ivec3 ground_chunk_coord, int min_y,
                              int max_y)
{
  if (!mesh_service)
  {
    return 0;
  }
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  int marked = 0;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_chunk_coord.x, cy, ground_chunk_coord.z);
    const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
    const bool mesh_satisfying =
        chunk && mesh_service->HasMeshSatisfyingColumnReady(coord);
    const bool geometry_debt =
        mesh_satisfying && mesh_service->HasGeometryPublicationDebt(
                               coord, chunk->GetIncarnation());
    if (!chunk || (mesh_satisfying && !geometry_debt) ||
        mesh_service->IsPendingGpuApply(coord) ||
        mesh_service->HasInflightMeshBuild(coord))
    {
      continue;
    }
    const bool solid = !chunk->IsAirOnly();
    if (solid)
    {
      ++marked;
    }
  }
  return marked;
}

} // namespace

namespace
{

constexpr float kMaxReasonablePlayerY = 512.0f;
constexpr float kSecondsPerMinute = 60.0f;
constexpr float kMinDayLengthMinutes = 1.0f;
constexpr float kStarOrbitPeriodDays = 0.997f;
constexpr float kStarOrbitPhase = 0.25f;

float Clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }

float Smoothstep(float edge0, float edge1, float x)
{
  if (edge1 <= edge0)
  {
    return x >= edge1 ? 1.0f : 0.0f;
  }
  const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

float Wrap01(float value)
{
  if (!std::isfinite(value))
  {
    return 0.0f;
  }
  const float wrapped = std::fmod(value, 1.0f);
  return wrapped < 0.0f ? wrapped + 1.0f : wrapped;
}

std::string NormalizeToken(std::string value)
{
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch)
                 { return static_cast<char>(std::tolower(ch)); });
  return value;
}

glm::mat3 BuildCelestialFrameRotation(float period_days, float phase,
                                      float inclination_deg,
                                      float longitude_deg, float time_norm)
{
  const float period = std::max(0.01f, period_days);
  const float theta = (time_norm / period + phase) * 6.28318530718f;
  const float c = std::cos(theta);
  const float s = std::sin(theta);
  // R_z(theta): XY phase (column-major)
  const glm::mat3 R_phase(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f),
                          glm::vec3(0.0f, 0.0f, 1.0f));
  const float inc = glm::radians(inclination_deg);
  const float cos_i = std::cos(inc);
  const float sin_i = std::sin(inc);
  // R_x(inclination)
  const glm::mat3 R_inc(glm::vec3(1.0f, 0.0f, 0.0f),
                        glm::vec3(0.0f, cos_i, sin_i),
                        glm::vec3(0.0f, -sin_i, cos_i));
  const float lon = glm::radians(longitude_deg);
  const float cos_l = std::cos(lon);
  const float sin_l = std::sin(lon);
  // R_y(longitude)
  const glm::mat3 R_lon(glm::vec3(cos_l, 0.0f, -sin_l),
                        glm::vec3(0.0f, 1.0f, 0.0f),
                        glm::vec3(sin_l, 0.0f, cos_l));
  return R_lon * R_inc * R_phase;
}

glm::vec3 ComputeCelestialDirection(const UWorld::UCelestialBodyVisual &body,
                                    float time_norm)
{
  const glm::mat3 R = BuildCelestialFrameRotation(
      body.OrbitPeriodDays, body.OrbitPhase, body.OrbitInclinationDeg,
      body.OrbitLongitudeDeg, time_norm);
  glm::vec3 out = R * glm::vec3(1.0f, 0.0f, 0.0f);
  if (!std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z))
  {
    out = glm::vec3(0.0f, 1.0f, 0.0f);
  }
  const float len = glm::length(out);
  if (len <= 1e-5f)
  {
    return glm::vec3(0.0f, 1.0f, 0.0f);
  }
  return out / len;
}

} // namespace

std::optional<int> WorldKnownAirFloorCallback::operator()(glm::ivec3 column)const {return KnownAirTerrainColumnFloor(*owner,column);}
bool WorldKnownAirSliceCallback::operator()(glm::ivec3 coord)const {return IsKnownAbsentInternalTerrainSlice(*owner,coord);}
UBlockWorld::KnownAirEvidenceVersion WorldKnownAirVersionCallback::operator()()const {
  UBlockWorld::KnownAirEvidenceVersion version;
  if(owner->Streaming)if(const auto *streamer=owner->Streaming->GetStreamer()){
    version.producers[0]=streamer->GetTerrainEvidenceIdentity();version.producers[1]=streamer->GetTerrainEvidenceRevision();}
  if(owner->Persistence){const auto &storage=owner->Persistence->GetChunkStorage();
    version.producers[2]=storage.GetKnownAirEvidenceIdentity();version.producers[3]=storage.GetKnownAirEvidenceRevision();
    version.folder=owner->Persistence->GetWorldFolderPath();}
  version.min_y=owner->ProceduralTemplate.MinHeight;version.max_y=owner->ProceduralTemplate.MaxHeight;return version;
}
void WorldColumnMeshDirtyCallback::operator()(int x,int z,int min_y,int max_y)const {
  if(owner->CooperativeBulkGenerating)return;
  if(!owner->LightingRelightDeferred)owner->RelightTerrainColumn(x,z,min_y,max_y);
  owner->MeshService->MarkColumnMeshDirty(x,z,min_y,max_y);
}
void WorldPopulationInvalidationCallback::operator()(glm::ivec3 coord)const {owner->ChunkPopulationPending_.Push(coord);}

RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const UWorld &world) noexcept
{return ReadRuntimeTextInputSource(world.GetProceduralSettings(),&world.GetWorldgenOwnerPackId());}

struct FirstMeshAdmissionSignature
{
  uint8_t Outcome{0};
  int32_t TargetChunkY{0};
  bool QueuedAfter{false};
  bool AsyncAfter{false};
  bool DeferredVisible{false};
  bool Priority{false};
  bool YBandDefined{false};
  int32_t MinWorldY{0};
  int32_t MaxWorldY{0};
  bool FlowTicket{false};
  uint64_t Incarnation{0};

  bool operator==(const FirstMeshAdmissionSignature &other) const
  {
    return Outcome == other.Outcome && TargetChunkY == other.TargetChunkY &&
           QueuedAfter == other.QueuedAfter && AsyncAfter == other.AsyncAfter &&
           DeferredVisible == other.DeferredVisible &&
           Priority == other.Priority && YBandDefined == other.YBandDefined &&
           MinWorldY == other.MinWorldY && MaxWorldY == other.MaxWorldY &&
           FlowTicket == other.FlowTicket && Incarnation == other.Incarnation;
  }
  bool operator!=(const FirstMeshAdmissionSignature &other) const
  {
    return !(*this == other);
  }
};

struct DemandReclaimState
{
  double LastMs{-1e9};
  int Fruitless{0};
};

struct UWorld::WorldDiagnosticState
{
  std::unordered_map<glm::ivec2, FirstMeshAdmissionSignature,
                     UWorld::GroundColumnHash>
      LastFirstMeshAdmissionSignatures;
  std::unordered_map<glm::ivec2, DemandReclaimState, UWorld::GroundColumnHash>
      DemandReclaimStates;
  std::unordered_map<uint64_t, uint64_t> TerrainIncompleteFirstFrames;
};

UWorld::WorldDiagnosticState &UWorld::GetDiagnosticState() const
{
  if (!DiagnosticState)
  {
    DiagnosticState = std::make_unique<WorldDiagnosticState>();
  }
  return *DiagnosticState;
}

UWorld::UWorld(std::shared_ptr<UTextureCubeStorage> texture_cube,
               std::shared_ptr<UViewEngine> views)
    : TextureCubeInstance(texture_cube),
      ViewBinding(std::make_unique<UWorldViewBinding>(std::move(views))),
      MeshService(std::make_unique<UWorldMeshService>()),
      Streaming(std::make_unique<UWorldStreaming>()),
      Persistence(std::make_unique<UWorldPersistence>(this)),
      Environment(*this), Collision(BlockWorld, &Environment),
      LightingPipeline(ULightingPipelineFactory::Create(LightingMode::Full))
{
  ColumnRecords.BindBirthSource(this,&BlockWorld.GetChunkManager(),BlockWorld.GetChunkManager().GetInputRevisionIdentity(),&StreamingFrameEpoch);
  if (TextureCubeInstance)
  {
    BlockRegistry =
        std::make_unique<UBlockRegistry>(TextureCubeInstance, BlockDefinitions);
    Collision.SetBlockRegistry(BlockRegistry.get());
  }
  MeshService->GetCache().SetRepairGuardWorld(&BlockWorld);
  BlockWorld.SetSavedColumnQuery([](const void *owner, glm::ivec3 column) {
    const auto &world = *static_cast<const UWorld *>(owner);
    const auto &folder = world.GetWorldFolderPath();
    if (folder.empty())
      return false;
    const auto &storage = world.GetChunkStorage();
    return storage.IsColumnSavePending(column) ||
           storage.GetHighestChunkSliceOnDisk(folder, column) != kNoChunkSliceOnDisk;
  }, this);
  BlockWorld.SetKnownAirColumnFloorQuery(WorldKnownAirFloorCallback{this},WorldKnownAirVersionCallback{this},WorldKnownAirSliceCallback{this});
  // Fluids write only into resident, complete, readable columns.
  BlockWorld.SetTerrainColumnWriteAdmission(
      [](const void *context, glm::ivec3 column) {
        const auto &world = *static_cast<const UWorld *>(context);
        return !world.GetBlockWorld().GetChunkManager().HasUnresolvedTerrainColumnRead(column) &&
               world.IsTerrainColumnCompleteFast(column);
      },
      this);
  SubscribeChunkPopulationInvalidation();
  HasIntersectionBlock = false;
  Environment.Initialize();
  ConfigurePhysicsServices();
}

UWorld::~UWorld()
{
  GetColumnFlowExecutor().RetireWorld(this);
}

UChunkRenderDemandStore &UWorld::GetRenderDemandStore()
{
  return MeshService->GetCache().GetRenderDemandStore();
}

const UChunkRenderDemandStore &UWorld::GetRenderDemandStore() const
{
  return MeshService->GetCache().GetRenderDemandStore();
}

std::string UWorld::WeatherTypeToString(WeatherType value)
{
  return WorldWeatherTypeToString(value);
}

bool UWorld::WeatherTypeFromString(const std::string &value, WeatherType &out)
{
  const std::string normalized = NormalizeToken(value);
  if (normalized == "clear")
  {
    out = WeatherType::Clear;
    return true;
  }
  if (normalized == "cloudy")
  {
    out = WeatherType::Cloudy;
    return true;
  }
  if (normalized == "rain")
  {
    out = WeatherType::Rain;
    return true;
  }
  if (normalized == "storm")
  {
    out = WeatherType::Storm;
    return true;
  }
  if (normalized == "snow")
  {
    out = WeatherType::Snow;
    return true;
  }
  return false;
}

void UWorld::SetTimeOfDayNormalized(float value)
{
  EnvironmentStateData.TimeOfDayNormalized = Wrap01(value);
  UpdateCelestialLightingFactors();
}

void UWorld::UpdateCelestialLightingFactors()
{
  EnsureDefaultCelestialBodies();
  float sun_day = 0.0f;
  float moon_night = 0.0f;
  for (UCelestialBodyVisual &body : EnvironmentStateData.CelestialBodies)
  {
    if (body.Id.empty())
    {
      body.Id = body.Type == CelestialBodyType::Moon ? "moon_auto" : "sun_auto";
    }
    body.DirectionWorld = ComputeCelestialDirection(
        body, EnvironmentStateData.TimeOfDayNormalized);
    const float elev = body.DirectionWorld.y;
    const float above_horizon =
        Smoothstep(0.0f, GetCelestialHorizonFade(), elev);
    const float lit = above_horizon * std::max(body.Intensity, 0.0f);
    if (body.Type == CelestialBodyType::Sun)
    {
      sun_day = std::max(sun_day, lit);
    }
    else
    {
      moon_night = std::max(moon_night, lit);
    }
  }
  EnvironmentStateData.DayNightFactor = Clamp01(sun_day);
  EnvironmentStateData.MoonNightFactor = Clamp01(moon_night);
  const float night = 1.0f - EnvironmentStateData.DayNightFactor;
  // Cloud occlusion belongs to the cloud compositing pass. Keep the stellar
  // sphere's illumination independent from the weather at the camera.
  const float auto_star_visibility = Clamp01(night);
  EnvironmentStateData.StarVisibility =
      EnvironmentStateData.StarVisibilityOverride >= 0.0f
          ? Clamp01(EnvironmentStateData.StarVisibilityOverride)
          : auto_star_visibility;

  const UCelestialBodyVisual *primary_sun = nullptr;
  for (const UCelestialBodyVisual &body : EnvironmentStateData.CelestialBodies)
  {
    if (body.Type == CelestialBodyType::Sun)
    {
      primary_sun = &body;
      break;
    }
  }
  if (primary_sun != nullptr)
  {
    EnvironmentStateData.StarOrbitInclinationDeg =
        primary_sun->OrbitInclinationDeg;
    EnvironmentStateData.StarOrbitLongitudeDeg = primary_sun->OrbitLongitudeDeg;
  }
  EnvironmentStateData.StarOrbitPeriodDays = kStarOrbitPeriodDays;
  EnvironmentStateData.StarOrbitPhase = kStarOrbitPhase;
  const glm::mat3 star_frame =
      BuildCelestialFrameRotation(EnvironmentStateData.StarOrbitPeriodDays,
                                  EnvironmentStateData.StarOrbitPhase,
                                  EnvironmentStateData.StarOrbitInclinationDeg,
                                  EnvironmentStateData.StarOrbitLongitudeDeg,
                                  EnvironmentStateData.TimeOfDayNormalized);
  EnvironmentStateData.StarCelestialInv = glm::transpose(star_frame);
}

void UWorld::AddTimeOfDayNormalized(float delta)
{
  SetTimeOfDayNormalized(EnvironmentStateData.TimeOfDayNormalized + delta);
}

void UWorld::SetDayLengthMinutes(float minutes)
{
  EnvironmentStateData.DayLengthMinutes =
      std::max(kMinDayLengthMinutes, minutes);
}

void UWorld::SetWeather(WeatherType weather, float transitionSeconds)
{
  SetWeatherInternal(weather, transitionSeconds, true);
}

void UWorld::SetWeatherInternal(WeatherType weather, float transitionSeconds,
                                bool manual_override)
{
  if (manual_override)
  {
    EnvironmentSettingsData.WeatherRuntime.ManualOverride = true;
  }
  if (weather == WeatherType::Clear)
  {
    EnvironmentStateData.CloudCoverageOverride = -1.0f;
  }
  EnvironmentStateData.TargetWeather = weather;
  EnvironmentStateData.WeatherTransitionDurationSec =
      std::max(0.0f, transitionSeconds);
  EnvironmentStateData.WeatherTransitionSec = 0.0f;
  if (EnvironmentStateData.Weather == weather ||
      EnvironmentStateData.WeatherTransitionDurationSec <= 0.01f)
  {
    EnvironmentStateData.Weather = weather;
    EnvironmentStateData.TargetWeather = weather;
    EnvironmentStateData.WeatherTransitionSec =
        EnvironmentStateData.WeatherTransitionDurationSec;
  }
}

void UWorld::SetWeatherByName(const std::string &name, float transitionSeconds)
{
  WeatherType weather = WeatherType::Clear;
  if (WeatherTypeFromString(name, weather))
  {
    SetWeather(weather, transitionSeconds);
  }
}

std::string UWorld::GetWeatherName() const
{
  return WeatherTypeToString(EnvironmentStateData.Weather);
}

void UWorld::ApplyCelestialBodiesFromConfig()
{
  if (EnvironmentSettingsData.CelestialBodies.empty())
  {
    EnsureDefaultCelestialBodies();
    SyncDefaultCelestialBodiesToConfig();
    return;
  }
  EnvironmentStateData.CelestialBodies.clear();
  for (const EnvironmentCelestialBodySpec &spec :
       EnvironmentSettingsData.CelestialBodies)
  {
    UCelestialBodyVisual body;
    body.Id = spec.Id;
    const std::string type = NormalizeToken(spec.Type);
    body.Type =
        type == "moon" ? CelestialBodyType::Moon : CelestialBodyType::Sun;
    body.Color = spec.Color;
    body.Intensity = spec.Intensity;
    body.AngularSizeDeg = spec.AngularSizeDeg;
    body.OrbitInclinationDeg = spec.OrbitInclinationDeg;
    body.OrbitPeriodDays = spec.OrbitPeriodDays;
    body.OrbitPhase = spec.OrbitPhase;
    body.OrbitLongitudeDeg = spec.OrbitLongitudeDeg;
    EnvironmentStateData.CelestialBodies.push_back(body);
  }
  RefreshSkyVisualStateForRender();
}

void UWorld::SyncDefaultCelestialBodiesToConfig()
{
  EnvironmentSettingsData.CelestialBodies.clear();
  for (const UCelestialBodyVisual &body : EnvironmentStateData.CelestialBodies)
  {
    EnvironmentCelestialBodySpec spec;
    spec.Id = body.Id;
    spec.Type = body.Type == CelestialBodyType::Moon ? "moon" : "sun";
    spec.Color = body.Color;
    spec.Intensity = body.Intensity;
    spec.AngularSizeDeg = body.AngularSizeDeg;
    spec.OrbitInclinationDeg = body.OrbitInclinationDeg;
    spec.OrbitPeriodDays = body.OrbitPeriodDays;
    spec.OrbitPhase = body.OrbitPhase;
    spec.OrbitLongitudeDeg = body.OrbitLongitudeDeg;
    EnvironmentSettingsData.CelestialBodies.push_back(spec);
  }
}

void UWorld::ApplyEnvironmentConfig(const EnvironmentConfig &config,
                                    bool reset_weather_runtime)
{
  EnvironmentSettingsData = config;
  EnvironmentSettingsData.Validate();
  SetTimeOfDayNormalized(EnvironmentSettingsData.TimeOfDay);
  SetDayLengthMinutes(EnvironmentSettingsData.DayLengthMinutes);
  SetLightingMinAmbient(EnvironmentSettingsData.MinAmbient);
  ApplyCelestialBodiesFromConfig();
  if (reset_weather_runtime)
  {
    WeatherAutoRuntime runtime;
    runtime.Enabled = EnvironmentSettingsData.WeatherAuto.AutoChange;
    EnvironmentSettingsData.WeatherRuntime = runtime;
  }
}

float UWorld::GetCelestialHorizonFade() const
{
  return EnvironmentSettingsData.CelestialHorizonFade;
}

void UWorld::SetWeatherAutoEnabled(bool enabled)
{
  EnvironmentSettingsData.WeatherRuntime.Enabled = enabled;
  EnvironmentSettingsData.WeatherAuto.AutoChange = enabled;
  if (enabled)
  {
    EnvironmentSettingsData.WeatherRuntime.ManualOverride = false;
    EnvironmentSettingsData.WeatherRuntime.EpisodeRemainingSec = 0.0f;
  }
}

bool UWorld::IsWeatherAutoEnabled() const
{
  return EnvironmentSettingsData.WeatherAuto.AutoChange &&
         EnvironmentSettingsData.WeatherRuntime.Enabled;
}

bool UWorld::HasRegionalWeather() const
{
  return IsWeatherAutoEnabled() &&
         !EnvironmentSettingsData.WeatherRuntime.ManualOverride;
}

void UWorld::ClearWeatherManualOverride()
{
  EnvironmentSettingsData.WeatherRuntime.ManualOverride = false;
  EnvironmentSettingsData.WeatherRuntime.EpisodeRemainingSec = 0.0f;
}

std::string UWorld::GetWeatherAutoStatusText() const
{
  const WeatherAutoSettings &settings = EnvironmentSettingsData.WeatherAuto;
  const WeatherAutoRuntime &runtime = EnvironmentSettingsData.WeatherRuntime;
  std::string mode = "none";
  if (runtime.EpisodeMode == WeatherAutoEpisodeMode::Dry)
  {
    mode = "dry";
  }
  else if (runtime.EpisodeMode == WeatherAutoEpisodeMode::Precip)
  {
    mode = "precip";
  }
  return "auto=" + std::string(IsWeatherAutoEnabled() ? "on" : "off") +
         " manual=" + (runtime.ManualOverride ? "yes" : "no") +
         " dry/precip=" + std::to_string(settings.DryFraction).substr(0, 4) +
         "/" + std::to_string(settings.PrecipFraction).substr(0, 4) +
         " episode=" + mode + " remaining=" +
         std::to_string(runtime.EpisodeRemainingSec).substr(0, 5) + "s" +
         " weather=" + GetWeatherName();
}

void UWorld::TickWeatherAuto(float dtSeconds)
{
  UWeatherAutoController::Tick(*this, dtSeconds);
}

void UWorld::EnsureDefaultCelestialBodies()
{
  if (!EnvironmentStateData.CelestialBodies.empty())
  {
    return;
  }
  UCelestialBodyVisual sun_main;
  sun_main.Id = "sun_main";
  sun_main.Type = CelestialBodyType::Sun;
  sun_main.Color = glm::vec3(1.0f, 0.94f, 0.82f);
  sun_main.Intensity = 1.0f;
  sun_main.AngularSizeDeg = 5.0f;
  sun_main.OrbitInclinationDeg = 23.0f;
  sun_main.OrbitPeriodDays = 1.0f;
  sun_main.OrbitPhase = 0.0f;
  sun_main.OrbitLongitudeDeg = 0.0f;

  UCelestialBodyVisual sun_secondary = sun_main;
  sun_secondary.Id = "sun_secondary";
  sun_secondary.Color = glm::vec3(1.0f, 0.8f, 0.62f);
  sun_secondary.Intensity = 0.52f;
  sun_secondary.AngularSizeDeg = 3.8f;
  sun_secondary.OrbitInclinationDeg = 37.0f;
  sun_secondary.OrbitPeriodDays = 1.6f;
  sun_secondary.OrbitPhase = 0.22f;
  sun_secondary.OrbitLongitudeDeg = 48.0f;

  UCelestialBodyVisual moon_main;
  moon_main.Id = "moon_main";
  moon_main.Type = CelestialBodyType::Moon;
  moon_main.Color = glm::vec3(0.72f, 0.78f, 0.9f);
  moon_main.Intensity = 0.35f;
  moon_main.AngularSizeDeg = 4.2f;
  moon_main.OrbitInclinationDeg = 18.0f;
  moon_main.OrbitPeriodDays = 1.0f;
  moon_main.OrbitPhase = 0.5f;
  moon_main.OrbitLongitudeDeg = 8.0f;

  UCelestialBodyVisual moon_secondary = moon_main;
  moon_secondary.Id = "moon_secondary";
  moon_secondary.Color = glm::vec3(0.64f, 0.72f, 0.88f);
  moon_secondary.Intensity = 0.22f;
  moon_secondary.AngularSizeDeg = 3.2f;
  moon_secondary.OrbitInclinationDeg = 29.0f;
  moon_secondary.OrbitPeriodDays = 1.9f;
  moon_secondary.OrbitPhase = 0.08f;
  moon_secondary.OrbitLongitudeDeg = -34.0f;

  EnvironmentStateData.CelestialBodies = {sun_main, sun_secondary, moon_main,
                                          moon_secondary};
  RefreshSkyVisualStateForRender();
}

void UWorld::RefreshSkyVisualStateForRender()
{
  UpdateCelestialLightingFactors();
  if (EnvironmentStateData.CloudCoverageOverride >= 0.0f)
  {
    EnvironmentStateData.CloudCoverage =
        Clamp01(EnvironmentStateData.CloudCoverageOverride);
  }
}

void UWorld::SetStarVisibility(float value)
{
  EnvironmentStateData.StarVisibilityOverride = Clamp01(value);
  EnvironmentStateData.StarVisibility =
      EnvironmentStateData.StarVisibilityOverride;
}

void UWorld::ResetCelestialBodies()
{
  EnvironmentStateData.CelestialBodies.clear();
  EnsureDefaultCelestialBodies();
}

void UWorld::SetCloudCoverage(float value)
{
  EnvironmentStateData.CloudCoverageOverride = Clamp01(value);
  EnvironmentStateData.CloudCoverage =
      EnvironmentStateData.CloudCoverageOverride;
}

void UWorld::TickEnvironment(float dtSeconds)
{
  if (dtSeconds <= 0.0f || !std::isfinite(dtSeconds))
  {
    return;
  }
  EnvironmentSettingsData.WeatherRuntime.WeatherSimulationTimeSec +=
      static_cast<double>(dtSeconds);

  // Harness/diagnostics: pin the time of day (0..1, e.g. 0.25 = noon-ish for
  // the default primary-sun orbit; 0.5 is near the horizon) so
  // captured frames are comparable. In game use `time set <0..1>` and
  // `time freeze`.
  {
    static const char *const fixed_time_env = std::getenv("CUBA_FIXED_TIME");
    if (fixed_time_env && !FixedTimeApplied)
    {
      SetTimeOfDayNormalized(std::strtof(fixed_time_env, nullptr));
      SetTimeFrozen(true);
      FixedTimeApplied = true;
    }
  }

  if (!EnvironmentStateData.TimeFrozen)
  {
    const float cycle_seconds =
        std::max(kMinDayLengthMinutes, EnvironmentStateData.DayLengthMinutes) *
        kSecondsPerMinute;
    AddTimeOfDayNormalized(dtSeconds / std::max(1.0f, cycle_seconds));
  }

  const auto weather_to_cloudiness = [](WeatherType weather) -> float
  {
    switch (weather)
    {
    case WeatherType::Cloudy:
      return 0.55f;
    case WeatherType::Rain:
      return 0.75f;
    case WeatherType::Storm:
      return 0.95f;
    case WeatherType::Snow:
      return 0.8f;
    case WeatherType::Clear:
    default:
      return 0.1f;
    }
  };
  const auto weather_to_precip = [](WeatherType weather) -> float
  {
    switch (weather)
    {
    case WeatherType::Rain:
      return 0.6f;
    case WeatherType::Storm:
      return 1.0f;
    case WeatherType::Snow:
      return 0.55f;
    case WeatherType::Cloudy:
    case WeatherType::Clear:
    default:
      return 0.0f;
    }
  };
  const auto weather_to_fog = [](WeatherType weather) -> float
  {
    switch (weather)
    {
    case WeatherType::Cloudy:
      return 1.05f;
    case WeatherType::Rain:
      return 1.2f;
    case WeatherType::Storm:
      return 1.35f;
    case WeatherType::Snow:
      return 1.25f;
    case WeatherType::Clear:
    default:
      return 1.0f;
    }
  };
  const auto weather_to_wind = [](WeatherType weather) -> float
  {
    switch (weather)
    {
    case WeatherType::Storm:
      return 1.0f;
    case WeatherType::Rain:
      return 0.65f;
    case WeatherType::Cloudy:
      return 0.45f;
    case WeatherType::Snow:
      return 0.35f;
    case WeatherType::Clear:
    default:
      return 0.2f;
    }
  };

  const bool transitioning =
      EnvironmentStateData.Weather != EnvironmentStateData.TargetWeather;
  if (transitioning &&
      EnvironmentStateData.WeatherTransitionDurationSec > 0.01f)
  {
    EnvironmentStateData.WeatherTransitionSec += dtSeconds;
    const float alpha =
        Clamp01(EnvironmentStateData.WeatherTransitionSec /
                EnvironmentStateData.WeatherTransitionDurationSec);
    if (alpha >= 1.0f)
    {
      EnvironmentStateData.Weather = EnvironmentStateData.TargetWeather;
      EnvironmentStateData.WeatherTransitionSec =
          EnvironmentStateData.WeatherTransitionDurationSec;
    }
    const float from_cloud =
        weather_to_cloudiness(EnvironmentStateData.Weather);
    const float to_cloud =
        weather_to_cloudiness(EnvironmentStateData.TargetWeather);
    const float from_precip = weather_to_precip(EnvironmentStateData.Weather);
    const float to_precip =
        weather_to_precip(EnvironmentStateData.TargetWeather);
    const float from_fog = weather_to_fog(EnvironmentStateData.Weather);
    const float to_fog = weather_to_fog(EnvironmentStateData.TargetWeather);
    const float from_wind = weather_to_wind(EnvironmentStateData.Weather);
    const float to_wind = weather_to_wind(EnvironmentStateData.TargetWeather);

    EnvironmentStateData.Cloudiness =
        from_cloud + (to_cloud - from_cloud) * alpha;
    EnvironmentStateData.PrecipitationIntensity =
        from_precip + (to_precip - from_precip) * alpha;
    EnvironmentStateData.WeatherFogMultiplier =
        from_fog + (to_fog - from_fog) * alpha;
    EnvironmentStateData.WindStrength =
        from_wind + (to_wind - from_wind) * alpha;
  }
  else
  {
    EnvironmentStateData.Weather = EnvironmentStateData.TargetWeather;
    EnvironmentStateData.Cloudiness =
        weather_to_cloudiness(EnvironmentStateData.Weather);
    EnvironmentStateData.PrecipitationIntensity =
        weather_to_precip(EnvironmentStateData.Weather);
    EnvironmentStateData.WeatherFogMultiplier =
        weather_to_fog(EnvironmentStateData.Weather);
    EnvironmentStateData.WindStrength =
        weather_to_wind(EnvironmentStateData.Weather);
  }

  EnvironmentStateData.WeatherSkyAttenuation =
      std::clamp(1.0f - EnvironmentStateData.Cloudiness * 0.28f, 0.65f, 1.0f);

  const bool precip_active =
      EnvironmentStateData.PrecipitationIntensity > 0.05f &&
      (EnvironmentStateData.Weather == WeatherType::Rain ||
       EnvironmentStateData.TargetWeather == WeatherType::Rain ||
       EnvironmentStateData.Weather == WeatherType::Storm ||
       EnvironmentStateData.TargetWeather == WeatherType::Storm ||
       EnvironmentStateData.Weather == WeatherType::Snow ||
       EnvironmentStateData.TargetWeather == WeatherType::Snow);
  const float target_wetness =
      precip_active ? EnvironmentStateData.PrecipitationIntensity * 0.85f
                    : 0.0f;
  const float wet_lerp =
      std::clamp(dtSeconds * (precip_active ? 0.35f : 0.12f), 0.0f, 1.0f);
  EnvironmentStateData.SurfaceWetness +=
      (target_wetness - EnvironmentStateData.SurfaceWetness) * wet_lerp;
  const float auto_cloud_coverage = std::clamp(
      EnvironmentStateData.Cloudiness * 0.9f + target_wetness * 0.25f, 0.0f,
      1.0f);
  EnvironmentStateData.CloudCoverage =
      EnvironmentStateData.CloudCoverageOverride >= 0.0f
          ? Clamp01(EnvironmentStateData.CloudCoverageOverride)
          : auto_cloud_coverage;
  EnsureDefaultCelestialBodies();
  UpdateCelestialLightingFactors();
  WeatherAutoRuntime &weather_runtime = EnvironmentSettingsData.WeatherRuntime;
  const bool weather_auto_enabled = IsWeatherAutoEnabled();
  if (weather_auto_enabled)
  {
    weather_runtime.FieldAlgorithmVersion =
        UWeatherFrontField::kAlgorithmVersion;
    WeatherFrontFieldData.SetSeed(WorldSeed);
    WeatherFrontFieldData.SetSimulationTimeSec(
        weather_runtime.FieldSimulationTimeSec);
    WeatherFrontFieldData.Tick(dtSeconds);
    weather_runtime.FieldSimulationTimeSec =
        WeatherFrontFieldData.GetSimulationTimeSec();
  }
  if (weather_auto_enabled && !weather_runtime.ManualOverride)
  {
    weather_runtime.EpisodeMode = WeatherAutoEpisodeMode::None;
    weather_runtime.EpisodeRemainingSec = 0.0f;

    glm::vec3 sample_position = SpawnPoint;
    if (const UCreature *controlled = GetControlledCreature())
    {
      sample_position = controlled->GetBodyOrigin();
    }
    const WeatherSample local_weather = SampleWeatherAt(sample_position);
    EnvironmentStateData.Cloudiness = local_weather.CloudCoverage;
    EnvironmentStateData.CloudCoverage = local_weather.CloudCoverage;
    EnvironmentStateData.PrecipitationIntensity =
        local_weather.PrecipitationIntensity;
    EnvironmentStateData.WindStrength = local_weather.WindStrength;
    EnvironmentStateData.WindDirection = local_weather.WindDirection;
    EnvironmentStateData.WeatherFogMultiplier = local_weather.FogFactor;
    EnvironmentStateData.WeatherSkyAttenuation =
        local_weather.SkyLightAttenuation;
    const float wetness_lerp = std::clamp(dtSeconds * 0.25f, 0.0f, 1.0f);
    EnvironmentStateData.SurfaceWetness +=
        (local_weather.SurfaceWetness - EnvironmentStateData.SurfaceWetness) *
        wetness_lerp;
    if (local_weather.PrecipitationIntensity <= 0.05f)
    {
      EnvironmentStateData.Weather = WeatherType::Clear;
    }
    else if (local_weather.SnowFraction >= 0.5f)
    {
      EnvironmentStateData.Weather = WeatherType::Snow;
    }
    else
    {
      EnvironmentStateData.Weather = local_weather.WindStrength > 0.82f
                                         ? WeatherType::Storm
                                         : WeatherType::Rain;
    }
    EnvironmentStateData.TargetWeather = EnvironmentStateData.Weather;
  }
  else
  {
    TickWeatherAuto(dtSeconds);
  }

  const double weather_time =
      EnvironmentSettingsData.WeatherRuntime.WeatherSimulationTimeSec;
  if (weather_time - LastChunkWeatherUpdateSec >= 1.0)
  {
    glm::vec3 sample_position = SpawnPoint;
    if (const UCreature *controlled = GetControlledCreature())
    {
      sample_position = controlled->GetBodyOrigin();
    }
    const WeatherSample weather = SampleWeatherAt(sample_position);
    const glm::ivec3 column = UChunkManager::WorldToChunk(
        glm::ivec3(static_cast<int>(std::floor(sample_position.x)), 0,
                   static_cast<int>(std::floor(sample_position.z))));
    const WorldVerticalProfile &vertical = BlockWorld.GetVerticalProfile();
    const int min_chunk_y =
        UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MinY, 0)).y;
    const int max_chunk_y =
        UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MaxY, 0)).y;
    UChunkManager &chunks = BlockWorld.GetChunkManager();
    for (int cy = min_chunk_y; cy <= max_chunk_y; ++cy)
    {
      UChunk *chunk = chunks.GetChunk(glm::ivec3(column.x, cy, column.z));
      if (!chunk)
      {
        continue;
      }
      const double elapsed =
          std::max(0.0, weather_time - chunk->GetWeatherLastUpdateSec());
      const float time_constant =
          weather.SurfaceWetness > chunk->GetSurfaceWetness() ? 3.0f : 8.0f;
      const float blend = static_cast<float>(
          1.0 - std::exp(-elapsed / static_cast<double>(time_constant)));
      const float wetness =
          chunk->GetSurfaceWetness() +
          (weather.SurfaceWetness - chunk->GetSurfaceWetness()) *
              std::clamp(blend, 0.0f, 1.0f);
      chunk->SetWeatherState(wetness, weather_time);
    }
    LastChunkWeatherUpdateSec = weather_time;
  }
}

std::string UWorld::DominantBiomeIdAt(const glm::vec3 &position) const
{
  const BiomeEnvironmentSample sample = SampleBiomeEnvironmentAt(position);
  return BiomeIdToString(DominantBiome(sample.BiomeWeights));
}

UWorld::CaveBiomeIds UWorld::CaveBiomeAt(const glm::vec3 &position) const
{
  const int surface = SampleBiomeEnvironmentAt(position).SurfaceHeight;
  if (position.y > static_cast<float>(surface - 5))
  {
    return {};
  }
  const auto &settings = GetProceduralSettings();
  const UBiomeSampler sampler(settings.Seed, settings.Tuning,
                              settings.WorldGenProfileVersion);
  const glm::ivec3 cell(glm::floor(position));
  return {sampler.At3DKey(cell.x, cell.y, cell.z, surface, settings.SeaLevel,
                          settings.MaxHeight),
          BiomeIdToString(sampler.At3D(cell.x, cell.y, cell.z, surface,
                                       settings.SeaLevel,
                                       settings.MaxHeight))};
}

bool UWorld::IsNightTime() const
{
  // 1.0 = full day, 0.0 = deep night (EnvironmentStateData.DayNightFactor).
  return EnvironmentStateData.DayNightFactor < 0.5f;
}

BiomeEnvironmentSample
UWorld::SampleBiomeEnvironmentAt(const glm::vec3 &position) const
{
  const int world_x = static_cast<int>(std::floor(position.x));
  const int world_z = static_cast<int>(std::floor(position.z));
  const std::shared_ptr<const WorldGenPack> pack = UWorldGenPack::GetSnapshot();
  if (WeatherBiomeCachePackSnapshot != pack.get())
  {
    WeatherBiomeSampleCache.clear();
    WeatherBiomeCachePackSnapshot = pack.get();
    CachedWeatherBiomeSampleValid = false;
  }
  const uint64_t cache_key =
      (static_cast<uint64_t>(static_cast<uint32_t>(world_x)) << 32) |
      static_cast<uint32_t>(world_z);
  const auto cached = WeatherBiomeSampleCache.find(cache_key);
  if (cached != WeatherBiomeSampleCache.end())
  {
    CachedWeatherBiomeColumn = glm::ivec2(world_x, world_z);
    CachedWeatherBiomeSample = cached->second;
    CachedWeatherBiomeSampleAge = 0;
    CachedWeatherBiomeSampleValid = true;
    return cached->second;
  }
  if (CachedWeatherBiomeSampleValid &&
      CachedWeatherBiomeColumn == glm::ivec2(world_x, world_z) &&
      ++CachedWeatherBiomeSampleAge < 60)
  {
    return CachedWeatherBiomeSample;
  }
  CachedWeatherBiomeSampleAge = 0;
  BiomeEnvironmentSample result;
  result.SurfaceHeight = static_cast<int>(std::floor(position.y));
  if (const std::optional<int> surface = FindHighestSolidY(world_x, world_z))
  {
    result.SurfaceHeight = *surface;
  }

  const ClimateSample climate =
      SampleClimate(world_x, world_z, ProceduralTemplate.Seed);
  result.Temperature = climate.temperature;
  result.Moisture = climate.moisture;

  if (pack && pack->BiomeMode == WorldGenBiomeMode::Image)
  {
    const BiomeId biome = UWorldGenPack::BiomeAtImage(world_x, world_z);
    result.BiomeWeights.SetWeight(BiomeHandleForId(biome), 1.0f);
  }
  else
  {
    UBiomeSampler sampler(ProceduralTemplate.Seed, ProceduralTemplate.Tuning,
                          ProceduralTemplate.WorldGenProfileVersion);
    result.BiomeWeights = sampler.WeightsAt(
        world_x, world_z, result.SurfaceHeight, ProceduralTemplate.SeaLevel,
        ProceduralTemplate.MaxHeight);
  }
  result.BiomeWeights.Normalize();

  float total_weight = 0.0f;
  float temperature_offset = 0.0f;
  float precipitation_multiplier = 0.0f;
  float wind_exposure = 0.0f;
  for (const BiomeBlendEntry &entry : result.BiomeWeights.entries)
  {
    if (entry.weight <= 0.0f)
    {
      continue;
    }
    const BiomeKey *key = pack && pack->BiomeRegistry
                              ? pack->BiomeRegistry->Key(entry.biome)
                              : nullptr;
    const std::string biome_key = key ? *key : BiomeKeyForHandle(entry.biome);
    BiomeWeatherProfile profile;
    if (pack)
    {
      const auto definition = pack->Biomes.find(biome_key);
      if (definition != pack->Biomes.end() &&
          definition->second.Weather.Defined)
      {
        profile = definition->second.Weather;
      }
    }
    if (!profile.Defined)
    {
      if (biome_key == "desert")
      {
        profile = {0.14f, 0.12f, 1.25f, true};
      }
      else if (biome_key == "savanna")
      {
        profile = {0.08f, 0.38f, 1.15f, true};
      }
      else if (biome_key == "tundra" || biome_key == "cold_steppe" ||
               biome_key == "snowy_slopes" || biome_key == "jagged_peaks")
      {
        profile = {-0.16f, 0.9f, 1.1f, true};
      }
      else if (biome_key == "forest" || biome_key == "lush_caves")
      {
        profile = {0.0f, 1.15f, 0.8f, true};
      }
      else if (biome_key == "ocean")
      {
        profile = {0.0f, 1.1f, 1.2f, true};
      }
    }
    temperature_offset += profile.TemperatureOffset * entry.weight;
    precipitation_multiplier += profile.PrecipitationMultiplier * entry.weight;
    wind_exposure += profile.WindExposure * entry.weight;
    total_weight += entry.weight;
  }
  if (total_weight > 0.0f)
  {
    result.Temperature =
        std::clamp(result.Temperature + temperature_offset, 0.0f, 1.0f);
    result.PrecipitationMultiplier = precipitation_multiplier / total_weight;
    result.WindExposure = wind_exposure / total_weight;
  }
  CachedWeatherBiomeColumn = glm::ivec2(world_x, world_z);
  CachedWeatherBiomeSample = result;
  CachedWeatherBiomeSampleValid = true;
  if (WeatherBiomeSampleCache.size() >= 8192)
  {
    WeatherBiomeSampleCache.erase(WeatherBiomeSampleCache.begin());
  }
  WeatherBiomeSampleCache.emplace(cache_key, result);
  return result;
}

WeatherSample UWorld::SampleWeatherAt(const glm::vec3 &position) const
{
  const WeatherAutoRuntime &runtime = EnvironmentSettingsData.WeatherRuntime;
  if (IsWeatherAutoEnabled() && !runtime.ManualOverride)
  {
    UWeatherFrontField field(WorldSeed);
    field.SetSimulationTimeSec(runtime.FieldSimulationTimeSec);
    const BiomeEnvironmentSample biome = SampleBiomeEnvironmentAt(position);
    const PackClimateConfig *climate = nullptr;
    const std::shared_ptr<const WorldGenPack> pack =
        UWorldGenPack::GetSnapshot();
    if (pack)
    {
      climate = &pack->Climate;
    }
    const float lapse = climate ? climate->TemperatureLapsePerBlock : 0.00135f;
    const WeatherAutoSettings &auto_settings =
        EnvironmentSettingsData.WeatherAuto;
    WeatherSample result = field.SampleAt(
        position, biome, static_cast<float>(ProceduralTemplate.SeaLevel), lapse,
        auto_settings.PrecipFraction, auto_settings.PrecipHeavyFraction,
        auto_settings.MinPrecipMinutes, auto_settings.MinDryMinutes,
        auto_settings.EpisodeMinMinutes, auto_settings.EpisodeMaxMinutes,
        auto_settings.TransitionSeconds);
    if (EnvironmentStateData.CloudCoverageOverride >= 0.0f)
    {
      result.CloudCoverage =
          Clamp01(EnvironmentStateData.CloudCoverageOverride);
      result.SkyLightAttenuation =
          std::clamp(1.0f - result.CloudCoverage * 0.28f -
                         result.PrecipitationIntensity * 0.12f,
                     0.55f, 1.0f);
    }
    return result;
  }

  WeatherSample result;
  result.CloudCoverage = EnvironmentStateData.CloudCoverage;
  result.PrecipitationIntensity = EnvironmentStateData.PrecipitationIntensity;
  result.SnowFraction =
      EnvironmentStateData.Weather == WeatherType::Snow ||
              EnvironmentStateData.TargetWeather == WeatherType::Snow
          ? 1.0f
          : 0.0f;
  result.WindDirection = EnvironmentStateData.WindDirection;
  result.WindStrength = EnvironmentStateData.WindStrength;
  result.FogFactor = EnvironmentStateData.WeatherFogMultiplier;
  result.SkyLightAttenuation = EnvironmentStateData.WeatherSkyAttenuation;
  result.SurfaceWetness = EnvironmentStateData.SurfaceWetness;
  return result;
}

double UWorld::GetWeatherSimulationTimeSec() const
{
  return EnvironmentSettingsData.WeatherRuntime.WeatherSimulationTimeSec;
}

void UWorld::UpdateChunkWeatherState(glm::ivec3 chunk_coord,
                                     const WeatherSample &weather)
{
  const double weather_time = GetWeatherSimulationTimeSec();
  if (!std::isfinite(weather_time) || weather_time < 1.0)
  {
    return;
  }
  UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return;
  }
  const double elapsed =
      std::max(0.0, weather_time - chunk->GetWeatherLastUpdateSec());
  if (elapsed < 1.0)
  {
    return;
  }
  const float target_wetness = std::clamp(weather.SurfaceWetness, 0.0f, 1.0f);
  const float time_constant =
      target_wetness > chunk->GetSurfaceWetness() ? 3.0f : 8.0f;
  const float blend = static_cast<float>(
      1.0 - std::exp(-elapsed / static_cast<double>(time_constant)));
  const float wetness = chunk->GetSurfaceWetness() +
                        (target_wetness - chunk->GetSurfaceWetness()) *
                            std::clamp(blend, 0.0f, 1.0f);
  chunk->SetWeatherState(wetness, weather_time);
}

UWorld::WeatherCoverageFieldRequest
UWorld::MakeWeatherCoverageFieldRequest() const
{
  WeatherCoverageFieldRequest request;
  request.seed = WorldSeed;
  request.simulation_time_sec =
      EnvironmentSettingsData.WeatherRuntime.FieldSimulationTimeSec;
  if (EnvironmentStateData.CloudCoverageOverride >= 0.0f)
  {
    request.uniform = true;
    request.uniform_value = static_cast<uint8_t>(std::clamp(
        std::lround(Clamp01(EnvironmentStateData.CloudCoverageOverride) *
                    255.0f),
        0l, 255l));
  }
  else if (!IsWeatherAutoEnabled() ||
           EnvironmentSettingsData.WeatherRuntime.ManualOverride)
  {
    request.uniform = true;
    request.uniform_value = static_cast<uint8_t>(std::clamp(
        std::lround(EnvironmentStateData.CloudCoverage * 255.0f), 0l, 255l));
  }
  return request;
}

void ComputeWeatherCoverageField(const WeatherCoverageFieldRequest &request,
                                 const glm::vec2 &center, float world_size,
                                 int resolution,
                                 std::vector<uint8_t> &out_pixels)
{
  if (resolution <= 0 || !std::isfinite(world_size) || world_size <= 0.0f)
  {
    out_pixels.clear();
    return;
  }
  out_pixels.resize(static_cast<size_t>(resolution) * resolution);
  if (request.uniform)
  {
    std::fill(out_pixels.begin(), out_pixels.end(), request.uniform_value);
    return;
  }
  UWeatherFrontField field(request.seed);
  field.SetSimulationTimeSec(request.simulation_time_sec);
  const float step = world_size / static_cast<float>(resolution);
  const float half = world_size * 0.5f;
  for (int y = 0; y < resolution; ++y)
  {
    for (int x = 0; x < resolution; ++x)
    {
      const glm::vec2 world_xz =
          center + glm::vec2((static_cast<float>(x) + 0.5f) * step - half,
                             (static_cast<float>(y) + 0.5f) * step - half);
      const float coverage = field.SampleCloudCoverageAt(world_xz);
      out_pixels[static_cast<size_t>(y) * resolution + x] =
          static_cast<uint8_t>(
              std::clamp(std::lround(coverage * 255.0f), 0l, 255l));
    }
  }
}

void UWorld::ComputeWeatherCoverageField(
    const WeatherCoverageFieldRequest &request, const glm::vec2 &center,
    float world_size, int resolution, std::vector<uint8_t> &out_pixels)
{
  cutum::ComputeWeatherCoverageField(request, center, world_size, resolution,
                                     out_pixels);
}

void UWorld::BuildWeatherCoverageField(const glm::vec2 &center,
                                       float world_size, int resolution,
                                       std::vector<uint8_t> &out_pixels) const
{
  ComputeWeatherCoverageField(MakeWeatherCoverageFieldRequest(), center,
                              world_size, resolution, out_pixels);
}

void UWorld::RebuildAllLightingDirtyMeshes()
{
  if (BlockRegistry)
  {
    GetLightingPipeline().RelightAllLoadedChunks(BlockWorld, *BlockRegistry);
  }
  InvalidateBlockMesh();
}

IULightingPipeline &UWorld::GetLightingPipeline()
{
  if (!LightingPipeline)
  {
    LightingMode mode = GraphicsQualityProfile::ResolveLightingMode(Render);
    const RenderBackendCaps caps = GetActiveRenderBackendCaps();
    const RenderBackendSelection sel = URenderBackendFactory::Select(caps);
    if (sel.Mesher == MesherBackendKind::GpuGreedy ||
        sel.Mesher == MesherBackendKind::AndroidHybridGpu)
    {
      mode = LightingMode::Full;
    }
    LightingPipeline = ULightingPipelineFactory::Create(mode);
  }
  BlockWorld.SetLightingConfigurationIdentity(
      static_cast<uint64_t>(LightingPipeline->GetMode()));
  return *LightingPipeline;
}

const IULightingPipeline &UWorld::GetLightingPipeline() const
{
  return const_cast<UWorld *>(this)->GetLightingPipeline();
}

void UWorld::RefreshSceneLightSampleBeforePaint(glm::ivec3 cell)
{
  if (!MeshService || !BlockRegistry || !RequiresLightingLitGate())
    return;
  const auto coord = UChunkManager::WorldToChunk(cell);
  const auto focus = UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const auto domain = RequiredWorldDomain::ForRenderDistance(
      GetRequiredPresentationRadius(), true);
  if (std::max(std::abs(coord.x - focus.x), std::abs(coord.z - focus.z)) >=
      domain.data)
    return;
  if (!SceneLightRefreshBeforePaint)
    SceneLightRefreshBeforePaint = std::make_unique<SceneLightRefresh>();
  SceneLightRefreshBeforePaint->BeginFrame(
      MeshService->GetCache().GetCaptureStore().WorldEpoch(),
      StreamingFrameEpoch);
  const auto result =
      SceneLightRefreshBeforePaint->Refresh(BlockWorld, *BlockRegistry, coord);
  if (result.status == SceneLightRefresh::Status::Refreshed)
  {
    const bool physical = MeshService->GetCache().GetCaptureStore().LightInputsPolicy() ==
                          MeshLightInputs::PhysicalField;
    const auto retain_retry = [&]() noexcept
    {
      if (!BlockEmissionRefreshPending)
      {
        BlockEmissionRefreshCursor.reset();
        BlockEmissionRefreshSweepStarted = false;
      }
      BlockEmissionRefreshSweepUnsettled = true;
      BlockEmissionRefreshPending = true;
    };
    try
    {
      NoteChunkSliceLightCalculationSettled(coord);
      if (physical)
      {
        if (!MeshService->GetCache().RequestPublishedLightRefresh(BlockWorld, *BlockRegistry, coord) &&
            MeshService->GetCache().HasDrawableGreedyMesh(coord))
          retain_retry();
      }
      else if (result.changed)
      {
        MeshService->QueueMeshDependencyInvalidations(
            BlockWorld, {coord}, "required_scene_light_refresh");
        if (BlockWorld.GetChunkManager().HasChunk(coord))
          MeshService->MarkDirtyPriority(coord);
      }
    }
    catch (const std::bad_alloc &)
    {
      if (!physical) throw;
      retain_retry();
    }
    InvalidateChunkSliceRenderReadyMemo();
  }
  if (result.elapsed_ms > 0 &&
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    CubatariumLogInfo(
        "SceneLightRefresh",
        "frame_epoch=" + std::to_string(StreamingFrameEpoch) + " coord=(" +
            std::to_string(coord.x) + "," + std::to_string(coord.y) + "," +
            std::to_string(coord.z) +
            ") status=" + std::to_string(static_cast<int>(result.status)) +
            " changed=" + std::to_string(result.changed) + " attempts=" +
            std::to_string(SceneLightRefreshBeforePaint->AttemptCount()) +
            " elapsed_ms=" + std::to_string(result.elapsed_ms));
}

SceneLightSample UWorld::RequestSceneLightSample(glm::ivec3 cell,
                                                 SceneLightConsumer consumer,
                                                 uint64_t consumer_identity)
{
  const auto policy = GetLightingPipeline().GetMode() == LightingMode::Flat
                          ? SceneLightPolicy::Flat
                          : SceneLightPolicy::Physical;
  if (policy == SceneLightPolicy::Physical && MeshService &&
      BlockWorld.GetVerticalProfile().ContainsY(cell.y))
  {
    const auto coord = UChunkManager::WorldToChunk(cell);
    const auto focus =
        UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
    const auto domain = RequiredWorldDomain::ForRenderDistance(
        GetRequiredPresentationRadius(), true);
    // Visible creatures are bounded by render/fog distance. Keep their solve's
    // neighboring data inputs inside the same required data lease; a stray
    // off-screen request must not allocate a remote world column.
    if (std::max(std::abs(coord.x - focus.x), std::abs(coord.z - focus.z)) <
        domain.data)
      GetRenderDemandStore().RequestLightSample(
          coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
          StreamingFrameEpoch, 8);
  }
  RefreshSceneLightSampleBeforePaint(cell);
  const auto sample = BlockWorld.SampleSceneLight(cell, policy);
  if (UJobStageTrace::VisualBlackTraceEnabled() && MeshService)
  {
    const auto *actor = consumer == SceneLightConsumer::Creature
                            ? GetCreature(consumer_identity)
                            : nullptr;
    const auto velocity =
        actor ? actor->GetLocomotionFacts().actualVelocity : glm::vec3(0);
    const auto coord = UChunkManager::WorldToChunk(cell);
    const auto packed = sample.packed.value_or(0);
    CubatariumLogInfo(
        "SceneLightSample",
        "world_epoch=" +
            std::to_string(
                MeshService->GetCache().GetCaptureStore().WorldEpoch()) +
            " frame_epoch=" + std::to_string(StreamingFrameEpoch) +
            " consumer=" +
            (consumer == SceneLightConsumer::FirstPersonItem ? "fp_item"
             : consumer == SceneLightConsumer::Creature      ? "creature"
                                                             : "item") +
            " consumer_identity=" + std::to_string(consumer_identity) +
            " velocity=(" + std::to_string(velocity.x) + "," +
            std::to_string(velocity.y) + "," + std::to_string(velocity.z) +
            ")" + " cell=(" + std::to_string(cell.x) + "," +
            std::to_string(cell.y) + "," + std::to_string(cell.z) +
            ") coord=(" + std::to_string(coord.x) + "," +
            std::to_string(coord.y) + "," + std::to_string(coord.z) +
            ") physical=" +
            std::to_string(policy == SceneLightPolicy::Physical ? 1 : 0) +
            " resident=" +
            std::to_string(BlockWorld.GetChunkManager().HasChunk(coord) ? 1
                                                                        : 0) +
            " state=" + std::to_string(static_cast<int>(sample.state)) +
            " ready=" + std::to_string(sample.IsReady() ? 1 : 0) +
            " sky=" + std::to_string(UnpackSky(packed)) +
            " block_light=" + std::to_string(UnpackBlock(packed)) +
            " field_incarnation=" + std::to_string(sample.field_incarnation) +
            " field_revision=" + std::to_string(sample.field_revision));
  }
  return sample;
}

bool UWorld::RequiresLightingLitGate() const
{
  return GetLightingPipeline().RequiresLitGate();
}

bool UWorld::AllowsAsyncLighting() const
{
  return GetLightingPipeline().AllowsAsyncRelight();
}

void UWorld::RelightTerrainColumn(int world_x, int world_z, int min_y,
                                  int max_y, bool priority_mesh,
                                  bool include_skylight,
                                  bool include_block_light)
{
  if (LightingRelightDeferred || !BlockRegistry)
  {
    return;
  }
  const auto ground = UChunkManager::WorldToChunk({world_x, 0, world_z});
  if (auto *watch = ColumnWorldPass::observer)
  {
    ++watch->solves;
    watch->sync = ColumnWorldPass::Sync(ColumnRecords, min_y, max_y,
        GetLightingPipeline().GetMode() == LightingMode::Full,
        EnterLitGateActive && include_skylight);
    watch->valid &= watch->sync.has_value();
  }
  NotePendingLightBeforeMesh(ground, min_y, max_y, "sync_column");
  const auto t0 = std::chrono::high_resolution_clock::now();
  std::vector<glm::ivec3> relit_chunks;
  GetLightingPipeline().RelightColumnWithFrontier(
      BlockWorld, *BlockRegistry, world_x, world_z, min_y, max_y,
      include_block_light, include_skylight, &relit_chunks);
  // Era51: enter rim OpenSky — missing neighbors inject daytime sky (enter
  // only).
  if (EnterLitGateActive && include_skylight)
  {
    std::vector<glm::ivec3> changed_light_chunks;
    ApplyEnterOpenSkyBoundary(BlockWorld, *BlockRegistry, world_x, world_z,
                              min_y, max_y, &changed_light_chunks,
                              "relight_terrain_column");
    for (const glm::ivec3 changed : changed_light_chunks)
    {
      if (std::find(relit_chunks.begin(), relit_chunks.end(), changed) ==
          relit_chunks.end())
      {
        relit_chunks.push_back(changed);
      }
    }
    if (MeshService && !changed_light_chunks.empty())
    {
      MeshService->QueueMeshDependencyInvalidations(
          BlockWorld, changed_light_chunks, "enter_open_sky_boundary");
    }
    const glm::ivec3 primary =
        UChunkManager::WorldToChunk(glm::ivec3(world_x, 0, world_z));
    const glm::ivec2 primary_col(primary.x, primary.z);
    const uint64_t open_sky_event =
        EnterVisualGateCtrl.NoteOpenSkyApplied(primary_col);
    NoteOpenSkyRepairTargets(primary_col, min_y, max_y, open_sky_event);
  }
  const glm::ivec3 primary_chunk =
      UChunkManager::WorldToChunk(glm::ivec3(world_x, 0, world_z));
  if (auto *watch = ColumnWorldPass::observer)
  {
    watch->chunks = relit_chunks.size();
    watch->valid &= watch->sync && watch->chunks <= watch->sync->sections;
  }
  MarkRelitChunksForMesh(relit_chunks, priority_mesh,
                         {glm::ivec2(primary_chunk.x, primary_chunk.z)});
  const auto t1 = std::chrono::high_resolution_clock::now();
  PhysicsTelemetryData.FullRelightMs =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void UWorld::NoteOpenSkyRepairTargets(glm::ivec2 column, int min_y, int max_y,
                                      uint64_t event_id)
{
  if (!MeshService || event_id == 0 || max_y < min_y)
  {
    return;
  }
  const int min_cy =
      std::max(FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
               FloorDiv(min_y, CHUNK_SIZE));
  const int max_cy = std::max(min_cy, FloorDiv(max_y, CHUNK_SIZE));
  UChunkRenderDemandStore &demand = GetRenderDemandStore();
  const uint64_t world_epoch =
      MeshService->GetCache().GetCaptureStore().WorldEpoch();
  for (int cy = min_cy; cy <= max_cy; ++cy)
  {
    const glm::ivec3 coord(column.x, cy, column.y);
    const UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(coord);
    if (!chunk)
    {
      continue;
    }
    UChunkMeshCache::LitApplyMeshProbe probe{};
    MeshService->FillLitApplyMeshProbe(coord, probe);
    if (!probe.has_drawable || !probe.fully_dark)
    {
      continue;
    }
    demand.BindIdentity(coord, world_epoch, chunk->GetIncarnation());
    const MeshPublishRevs published =
        MeshService->GetCache().GetMeshPublishRevs(coord);
    demand.NotePublishedRevs(coord, published.geom_rev, published.light_rev);
    demand.NoteOpenSkyRepairRequired(coord, event_id,
                                     chunk->GetLightFieldRevision());
  }
}

void UWorld::RelightPlayerEdit(const std::vector<glm::ivec3> &block_positions,
                               int min_world_y)
{
  if (LightingRelightDeferred || !BlockRegistry || block_positions.empty())
  {
    return;
  }
  IULightingPipeline &lighting = GetLightingPipeline();
  if (!lighting.AllowsAsyncRelight())
  {
    const RelightFrontierOutcome outcome = lighting.RelightBlocksAroundAllEx(
        BlockWorld, *BlockRegistry, block_positions, min_world_y,
        ProceduralTemplate.MaxHeight, true, kRelightFrontierIterationsEdit);
    std::vector<glm::ivec2> primary_grounds;
    primary_grounds.reserve(block_positions.size());
    for (const glm::ivec3 &pos : block_positions)
    {
      const glm::ivec3 chunk = UChunkManager::WorldToChunk(pos);
      primary_grounds.push_back(glm::ivec2(chunk.x, chunk.z));
    }
    MarkRelitChunksForMesh(outcome.relit_chunks, true, primary_grounds);
    return;
  }
  // Keep at most one chunk's worth of edit positions in one async request.
  // The synchronous path below can finish the caller's whole batch.
  if (ProceduralTemplate.AsyncRelight && HasAsyncRelightAdmissionRoom() &&
      block_positions.size() <= CHUNK_VOLUME)
  {
    if (EnqueueAsyncPlayerRelight(block_positions, min_world_y))
      return;
  }
  const auto t0 = std::chrono::high_resolution_clock::now();
  const int max_y = ProceduralTemplate.MaxHeight;
  const RelightFrontierOutcome outcome = lighting.RelightBlocksAroundAllEx(
      BlockWorld, *BlockRegistry, block_positions, min_world_y, max_y, true,
      kRelightFrontierIterationsEdit);
  std::vector<glm::ivec2> primary_grounds;
  primary_grounds.reserve(block_positions.size());
  for (const glm::ivec3 &pos : block_positions)
  {
    const glm::ivec3 chunk = UChunkManager::WorldToChunk(pos);
    primary_grounds.push_back(glm::ivec2(chunk.x, chunk.z));
  }
  MarkRelitChunksForMesh(outcome.relit_chunks, true, primary_grounds);
  PlayerRelightMeshBurstFrames = 3;
  if (outcome.frontier_unfinished && Persistence)
  {
    for (const glm::ivec3 &pos : block_positions)
    {
      Persistence->EnqueueTerrainColumnRelight(pos.x, pos.z, false,
                                               ProceduralTemplate.MinHeight, -1,
                                               __FUNCTION__, this);
    }
  }
  const auto t1 = std::chrono::high_resolution_clock::now();
  PhysicsTelemetryData.FullRelightMs =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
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
  const auto found = NoSurfaceCache.find(coord);
  if (allow_reuse && found != NoSurfaceCache.end() &&
      found->second.CanReuseInputs(BlockWorld, catalog, StreamingFrameEpoch))
    return found->second.proof && found->second.proof->Matches(found->second.inputs);

  const auto inputs = BlockWorld.CaptureGeometryRenderInputs(coord, catalog);
  if (!inputs.valid)
    return false;
  if (found != NoSurfaceCache.end() && found->second.inputs.Matches(inputs))
  {
    if (allow_reuse)
      found->second.RememberResidentInputs(BlockWorld, StreamingFrameEpoch);
    return found->second.proof && found->second.proof->Matches(inputs);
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
    const auto &shadow = GetVisualObligationShadowCounters();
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
      auto &shadow = GetVisualObligationShadowCounters();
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
  if (ShouldDrawProvisionalLightPreview(chunk_coord))
  {
    return memo(true, /*provisional_preview=*/true);
  }
  // P0 sticky: live lit GPU always draws until a lit replacement binds —
  // must win even when CPU SoftDefer/empty left Satisfying false.
  if (MeshService->GetCache().HasLiveGpuDraw(chunk_coord) &&
      !MeshService->GetCache().ChunkHasFullyDarkFace(chunk_coord))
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
        EffectiveLitRingOrBaseline(kVisualStageLitDrawableHoriz));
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

FocusColumnVisualClass ClassifyFocusColumnVisual(const UWorld &world,
                                                 glm::ivec3 focus_ground,
                                                 int dx, int dz)
{
  const glm::ivec3 ground(focus_ground.x + dx, 0, focus_ground.z + dz);
  const ColumnRenderableState state =
      world.GetColumnRenderableState(glm::ivec2(ground.x, ground.z));
  // A partial terrain column can already contain solid, camera-band slices.
  // GetColumnRenderableState reports those as MissingMesh so the resident
  // slices can be revealed progressively; do not hide that FirstMesh debt
  // behind the column-wide generation bit. Keep the generation gate for
  // incomplete columns that have no resident visual hole.
  if (!world.IsTerrainColumnCompleteFast(ground) &&
      state.reason != ColumnRenderableState::BlockReason::MissingMesh)
  {
    return FocusColumnVisualClass::TerrainIncomplete;
  }
  bool face_debt = false;
  if (const ColumnRecord *rec =
          world.GetColumnRecords().Find(glm::ivec2(ground.x, ground.z)))
  {
    face_debt = ColumnHasFaceDebt(rec->face_debt_mask);
  }
  if (state.draw_ok && face_debt)
  {
    return FocusColumnVisualClass::FaceDebt;
  }
  using Reason = ColumnRenderableState::BlockReason;
  switch (state.reason)
  {
  case Reason::PendingLight:
    if (!state.draw_ok)
      return FocusColumnVisualClass::PendingLight;
    break;
  case Reason::StickyRemesh:
    if (!state.draw_ok)
      return FocusColumnVisualClass::StickyRemesh;
    break;
  case Reason::StaleDark:
    if (!state.draw_ok)
      return FocusColumnVisualClass::StaleDark;
    break;
  case Reason::MissingMesh:
    // A current empty publication waiting only for peer coverage is FaceDebt,
    // not missing FirstMesh work. Keep genuinely unresolved slices in the
    // bounded repair demand until every resident solid slice is meshed.
    if (ShouldClassifyMissingMeshAsFaceDebt(face_debt,
                                            state.stable_face_debt_only))
    {
      return FocusColumnVisualClass::FaceDebt;
    }
    return FocusColumnVisualClass::MissingMesh;
  case Reason::GpuInFlight:
    return FocusColumnVisualClass::GpuInFlight;
  case Reason::NotLoaded:
    if (!state.draw_ok)
      return FocusColumnVisualClass::NotLoaded;
    break;
  case Reason::NotReadyState:
    if (!state.draw_ok)
      return FocusColumnVisualClass::NotReadyState;
    break;
  case Reason::None:
    break;
  }

  if (face_debt)
  {
    return FocusColumnVisualClass::FaceDebt;
  }
  return FocusColumnVisualClass::Ready;
}

bool TraceMeshOwners()
{
  static const bool enabled = IsEnvironmentFlagEnabled("CUBATARIUM_MESH_OWNER_TRACE");
  return enabled;
}

// Diagnostic tags only. Never use these summaries to validate an input or
// to skip a calculation. Compare geometry separately from sampled lighting.
void LogMeshOwnerRelightResult(uint64_t epoch, const RelightComputeResult &result,
                               int changed, int certificates)
{
  const auto &spec = result.retry_spec;
  if (!epoch || !TraceMeshOwners() || !spec.column_center_only ||
      spec.block_positions.empty())
    return;
  uint64_t geometry = 14695981039346656037ull;
  uint64_t light = geometry;
  const auto mix = [](uint64_t &tag, uint64_t value)
  { tag = (tag ^ value) * 1099511628211ull; };
  for (const auto &stamp : result.read_set)
  {
    mix(geometry, stamp.coord.x);
    mix(geometry, stamp.coord.y);
    mix(geometry, stamp.coord.z);
    mix(geometry, stamp.incarnation);
    mix(geometry, static_cast<uint64_t>(stamp.missingEvidence));
    mix(geometry, stamp.readsContent);
    if (stamp.readsContent)
    {
      mix(geometry, static_cast<uint64_t>(stamp.contentInput));
      mix(geometry, stamp.content);
    }
    mix(light, stamp.readsLight);
    if (stamp.readsLight)
    {
      mix(light, stamp.lightIncarnation);
      mix(light, stamp.light);
    }
  }
  const auto pos = UChunkManager::WorldToChunk(spec.block_positions.front());
  CubatariumLogInfo("MeshOwnerResult",
      "epoch=" + std::to_string(epoch) +
      " column=" + std::to_string(pos.x) + "," + std::to_string(pos.z) +
      " job=" + std::to_string(result.job_id) +
      " band=" + std::to_string(spec.min_world_y) + "," + std::to_string(spec.max_world_y) +
      " inputs=" + std::to_string(result.read_set.size()) +
      " geometry=" + std::to_string(geometry) + " light=" + std::to_string(light) +
      " unknown=" + std::to_string(result.unknown_input_chunks) +
      " complete=" + std::to_string(result.inputs_complete) +
      " outputs=" + std::to_string(result.chunks.size()) +
      " stale=" + std::to_string(changed < 0) +
      " changed=" + std::to_string(changed) +
      " certificates=" + std::to_string(certificates));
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

bool IsUnfinishedFocusColumnVisual(FocusColumnVisualClass visual_class)
{
  switch (visual_class)
  {
  case FocusColumnVisualClass::PendingLight:
  case FocusColumnVisualClass::StickyRemesh:
  case FocusColumnVisualClass::StaleDark:
  case FocusColumnVisualClass::MissingMesh:
  case FocusColumnVisualClass::NotLoaded:
  case FocusColumnVisualClass::NotReadyState:
  case FocusColumnVisualClass::FaceDebt:
    return true;
  case FocusColumnVisualClass::Ready:
  case FocusColumnVisualClass::TerrainIncomplete:
  case FocusColumnVisualClass::GpuInFlight:
  case FocusColumnVisualClass::Count:
    return false;
  }
  return false;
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
  if (cache.valid && cache.focus == focus_ground_chunk &&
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
  if (cache.valid && cache.focus == focus_ground_chunk &&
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

int UWorld::PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground_horiz,
                                             int radius_chunks)
{
  if (!Persistence || radius_chunks < 0)
  {
    return 0;
  }
  return Persistence->PromoteNearTerrainColumnRelights(focus_ground_horiz,
                                                       radius_chunks);
}

int UWorld::PromotePendingLightRelightsNear(glm::ivec3 focus_ground_horiz,
                                            int radius_chunks)
{
  if (!Persistence || PendingLightBeforeMesh.empty() || radius_chunks < 0)
  {
    return 0;
  }
  glm::ivec3 nearest_hole{};
  const bool nearest_missing_hole =
      MeshService &&
      MeshService->FindNearestMissingGreedyMesh(BlockWorld, focus_ground_horiz,
                                                radius_chunks, nearest_hole);
  int promoted = 0;
  for (const auto &entry : PendingLightBeforeMesh)
  {
    const int dx = std::abs(entry.first.x - focus_ground_horiz.x);
    const int dz = std::abs(entry.first.y - focus_ground_horiz.z);
    if (std::max(dx, dz) > radius_chunks)
    {
      continue;
    }
    // Job already running — do not requeue while flying (Keys-ghost risk).
    // Idle: clear InFlight for the whole focus. Underfeet-only clear left
    // pendf~40 stuck with relight_drain≈0 while wall~22ms (manual 083042):
    if (IsAsyncRelightColumnInFlight(entry.first))
      continue;
    Persistence->EnqueueTerrainColumnRelight(
        entry.first.x * CHUNK_SIZE, entry.first.y * CHUNK_SIZE,
        /*priority=*/true, entry.second.min_y, entry.second.max_y, __FUNCTION__,
        this);
    ++promoted;
  }

  return promoted;
}

void UWorld::PromotePendingLightBeforeMesh(
    const std::vector<glm::ivec3> &relit_chunks, bool priority_mesh)
{
  if (relit_chunks.empty() || PendingLightBeforeMesh.empty())
  {
    return;
  }
  std::unordered_set<glm::ivec2, GroundColumnHash> grounds;
  grounds.reserve(relit_chunks.size());
  for (const glm::ivec3 &coord : relit_chunks)
  {
    grounds.insert(glm::ivec2(coord.x, coord.z));
  }
  for (const glm::ivec2 &ground_xz : grounds)
  {
    const auto it = PendingLightBeforeMesh.find(ground_xz);
    if (it == PendingLightBeforeMesh.end())
    {
      continue;
    }
    const glm::ivec3 ground(ground_xz.x, 0, ground_xz.y);
    if (priority_mesh)
    {
      MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
          ground, it->second.min_y, it->second.max_y, true,
          MeshRevisionBumpReason::PriorityWorldCoreCommit);
    }
    else
    {
      MeshService->MarkTerrainChunkMeshDirtySeamed(
          ground, it->second.min_y, it->second.max_y, true,
          MeshRevisionBumpReason::PendingLightColumnRecovery);
    }
    SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
  }
}

void UWorld::ApplyEditFastRelight(
    const std::vector<glm::ivec3> &block_positions, PhysicsEditInvalidations *batch)
{
  if (LightingRelightDeferred || !BlockRegistry || block_positions.empty())
  {
    return;
  }
  // Drop dig-era inflight meshes before light mutate — otherwise a late Apply
  // can paint dig faces dark after place Immediate (manual 092611).
  if (MeshService)
  {
    MeshService->InvalidateEditMeshNeighborhood(block_positions, batch);
  }
  const auto t0 = std::chrono::high_resolution_clock::now();
  // Incremental remove+flood (no chunk Clear). Immediate after this samples
  // correct sky/block light day/night/torch; SoftDefer must not freeze a
  // wrong bake until MarkRelit (manual 222250 sticky ~48s; night torch stale).
  GetLightingPipeline().RelightBlocksAroundEdit(BlockWorld, *BlockRegistry,
                                                block_positions);
  const auto t1 = std::chrono::high_resolution_clock::now();
  PhysicsTelemetryData.FastRelightMs =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void UWorld::UpdateEditRelightTelemetry()
{
  if (Persistence)
  {
    PhysicsTelemetryData.PendingBackgroundRelights = static_cast<uint64_t>(
        Persistence->GetPendingTerrainColumnRelightCount());
  }
}

void UWorld::TickPlayerRelightMeshBurst()
{
  if (PlayerRelightMeshBurstFrames > 0)
  {
    --PlayerRelightMeshBurstFrames;
  }
}

RelightRequestAdmission UWorld::MakeRelightAdmission(const RelightJobSpec &input, uint64_t job_id,
    const RelightJobSpec *predecessor, RelightRequestAdmission::Path path) const noexcept
{
  RelightRequestAdmission out;
  if (!AsyncRelight || !job_id) return out;
  const auto clock=BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  const auto world_epoch=GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  if (predecessor)
  {
    const auto &prior=predecessor->GetAdmission();
    if (!prior.Matches(this,AsyncRelight.get(),clock,world_epoch,predecessor->job_id) ||
        job_id<=predecessor->job_id || path==RelightRequestAdmission::Path::NewWorld ||
        path==RelightRequestAdmission::Path::Generic) return out;
    out=prior;
    out.PredecessorId=predecessor->job_id;
  }
  else
  {
    if (path!=RelightRequestAdmission::Path::NewWorld) return out;
    out.World=this;out.Builder=AsyncRelight.get();out.Clock=clock;
    out.WorldEpoch=world_epoch;out.RootId=job_id;out.Limit=kAsyncRelightRequestLimit;
  }
  const auto profile = BlockWorld.GetVerticalProfile();
  out.MinY = profile.MinY;
  out.MaxY = profile.MaxY;
  out.Input = RelightCaptureInputDomain::Read(profile, input);
  out.JobId=job_id;out.Epoch=AsyncRelight->SubmitEpoch();out.Kind=path;
  return out;
}

void UWorld::EnsureAsyncRelightBuilder()
{
  if (!AsyncRelight)
  {
    const std::size_t threads = static_cast<std::size_t>(
        std::clamp(ProceduralTemplate.RelightThreadCount, 1, 8));
    AsyncRelight = std::make_unique<UAsyncRelightBuilder>(threads);
  }
}

bool UWorld::EnqueueAsyncPlayerRelight(
    const std::vector<glm::ivec3> &block_positions, int min_world_y)
{
  if (!HasAsyncRelightAdmissionRoom())
  {
    return false;
  }
  EnsureAsyncRelightBuilder();
  RelightJobSpec spec;
  spec.block_positions = block_positions;
  spec.min_world_y = min_world_y;
  spec.max_world_y = ProceduralTemplate.MaxHeight;
  spec.include_skylight = true;
  spec.include_block_light = true;
  spec.frontier_iterations = kRelightFrontierIterationsEdit;
  spec.job_id = ++NextAsyncRelightJobId;
  spec.Admission = MakeRelightAdmission(spec, spec.job_id, nullptr,
      RelightRequestAdmission::Path::NewWorld);
  AccumulateRelightEnqueueTimings(
      PhysicsTelemetryData,
      AsyncRelight->EnqueueWorldJob(BlockWorld, std::move(spec), *BlockRegistry));
  return true;
}

bool UWorld::HasAsyncRelightJobIdRoom() const
{
  // Never reuse a world-owned job identity. A producer without another ID
  // keeps its request; player edits can use the existing synchronous path.
  return NextAsyncRelightJobId != (std::numeric_limits<uint64_t>::max)();
}

RelightCaptureInputDomain UWorld::ReadDeferredRelightInput(uint64_t job_id) const noexcept
{
  const auto *job = DeferredRelightRetries.FindJob(job_id);
  if (!job || !AsyncRelight || !MeshService)
    return {};
  const auto &source = job->GetAdmission();
  if (!source.Matches(this, AsyncRelight.get(),
                      BlockWorld.GetChunkManager().GetInputRevisionIdentity(),
                      MeshService->GetCache().GetCaptureStore().WorldEpoch(), job_id))
    return {};
  const auto *input = source.InputFor(BlockWorld.GetVerticalProfile());
  if (!input || input->positions != job->block_positions.size() ||
      input->air != job->known_air_output_sections.size() ||
      input->samples != job->light_sample_output_sections.size())
    return {};
  return *input;
}

std::optional<RelightOwnerInputs> UWorld::ReadRelightOwnerInputs() const
{
  // Main thread owns deferred and returned jobs. Lock builder owners in
  // InspectStorage order to see each worker transfer on just one side.
  RelightOwnerInputs out;
  const auto *builder = AsyncRelight.get();
  if (!MeshService) return std::nullopt;
  const auto clock = BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  const auto epoch = MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const auto profile = BlockWorld.GetVerticalProfile();
  if (!profile.IsValid() || !clock) return std::nullopt;
  const auto add = [&](const RelightQueueInputs &inputs, size_t count,
                       RelightInputTotals &target) {
    if (!inputs.Current(this, builder, clock, epoch, profile, count)) return false;
    target.Join(inputs.Inputs());
    return true;
  };
  if (!add(DeferredRelightRetries.Inputs, DeferredRelightRetries.Size(), out.obligations))
    return std::nullopt;
  if (ReturnedRelightResult)
  {
    const auto &result = *ReturnedRelightResult;
    const auto &source = result.retry_spec.GetAdmission();
    const auto *input = source.InputFor(profile);
    if (!input || !source.Matches(this,builder,clock,epoch,result.job_id) ||
        result.retry_spec.job_id != result.job_id || source.BuilderEpoch()!=result.submitEpoch)
      return std::nullopt;
    out.obligations.Retain(*input);
  }
  if (builder)
  {
    std::lock_guard<std::mutex> active(builder->InFlightMutex);
    std::lock_guard<std::mutex> discarded(builder->DiscardedSourcesMutex);
    std::lock_guard<std::mutex> workers(builder->CaptureStorageMutex);
    if (builder->InFlight.size()!=builder->RetryObligations.size() ||
        !add(builder->ActiveInputs,builder->RetryObligations.size(),out.obligations) ||
        !add(builder->DiscardedInputs,builder->DiscardedJobs.size(),out.obligations) ||
        !add(builder->OverflowInputs,builder->OverflowJobs.size(),out.obligations) ||
        !add(builder->CompletedInputs,builder->Completed.Size(),out.completed))
      return std::nullopt;
    out.workers = builder->WorkerInputs;
  }
  if (!out.PhysicalUpper().Upper()) return std::nullopt;
  return out;
}

bool UWorld::HasAsyncRelightAdmissionRoom() const
{
  if (!BlockRegistry || !HasAsyncRelightJobIdRoom())
    return false;
  const size_t queued = DeferredRelightRetries.Size() + ReturnedRelightResult.has_value() +
      (AsyncRelight ? AsyncRelight->GetOutstandingRequestCount() : 0);
  return queued < kAsyncRelightRequestLimit;
}

bool UWorld::EnqueueAsyncTerrainColumnRelight(
    int world_x, int world_z, int min_y, int max_y, bool include_skylight,
    bool include_block_light, bool finalize_pending_gate,
    bool visible_draw_gate_repair, const char *audit_source)
{
  if (!HasAsyncRelightAdmissionRoom())
  {
    return false;
  }
  const glm::ivec3 chunk =
      UChunkManager::WorldToChunk(glm::ivec3(world_x, min_y, world_z));
  const glm::ivec2 col(chunk.x, chunk.z);
  NotePendingLightBeforeMesh(glm::ivec3(col.x, 0, col.y), min_y, max_y,
                             audit_source);
  const auto trace = [&](const char *outcome, uint64_t job = 0,
                         const ChunkInputStamp *missing = nullptr)
  {
    if (!StreamingFrameEpoch || !TraceMeshOwners())
      return;
    std::string line = "epoch=" + std::to_string(StreamingFrameEpoch) +
        " column=" + std::to_string(col.x) + "," + std::to_string(col.y) +
        " band=" + std::to_string(min_y) + "," + std::to_string(max_y) +
        " outcome=" + outcome + " job=" + std::to_string(job) +
        " finalize=" + std::to_string(finalize_pending_gate) +
        " visible=" + std::to_string(visible_draw_gate_repair) +
        " source=" + (audit_source ? audit_source : "unspecified");
    if (missing)
      line += " missing=" + std::to_string(missing->coord.x) + "," +
          std::to_string(missing->coord.y) + "," + std::to_string(missing->coord.z);
    CubatariumLogInfo("MeshOwnerCapture", line);
  };
  if (IsAsyncRelightColumnInFlight(col))
  {
    trace("inflight");
    return true;
  }
  std::vector<glm::ivec3> output_sections;
  std::vector<glm::ivec3> air_outputs;
  std::vector<glm::ivec3> sample_outputs;
  size_t resident_sample_outputs = 0;
  std::shared_ptr<const RelightComputeResult> transient;
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  for (int cy = FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE); ++cy)
  {
    const glm::ivec3 coord(col.x, cy, col.y);
    const bool in_band =
        cy >= FloorDiv(min_y, CHUNK_SIZE) && cy <= FloorDiv(max_y, CHUNK_SIZE);
    const bool leased =
        MeshService &&
        GetRenderDemandStore().HasLightSampleDemand(
            coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(),
            StreamingFrameEpoch);
    const bool needs_sample =
        leased &&
        !BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog);
    const bool has_geometry = BlockWorld.GetChunkManager().HasChunk(coord);
    if (has_geometry)
    {
      if (!in_band && !needs_sample)
        continue;
    }
    else
    {
      if (!leased || (!in_band && !needs_sample) ||
          !BlockWorld.IsKnownAbsentAirChunk(coord))
        continue;
      air_outputs.push_back(coord);
    }
    if (needs_sample)
    {
      sample_outputs.push_back(coord);
      resident_sample_outputs += has_geometry ? 1 : 0;
    }
    output_sections.push_back(coord);
    if (!transient)
    {
      if (include_skylight && BlockWorld.GetLightCalculationState(
              coord, LightDomain::Sky, catalog) == LightCalculationState::Transient)
        transient = BlockWorld.GetRecordedLightInputContext(coord, LightDomain::Sky);
      else if (include_block_light && BlockWorld.GetLightCalculationState(
                   coord, LightDomain::Block, catalog) == LightCalculationState::Transient)
        transient = BlockWorld.GetRecordedLightInputContext(coord, LightDomain::Block);
    }
  }
  if (transient && !output_sections.empty() &&
      BlockWorld.LightCalculationsStillCurrent(
          output_sections, include_skylight, include_block_light, catalog,
          true))
  {
    // A multi-column calculation shares one read set across all outputs.
    // An unknown input of a different output need not block this column.
    // Only the normal snapshot/validation path may establish new coverage.
    ColumnRelightInputs inputs{col, FloorDiv(min_y, CHUNK_SIZE),
                               FloorDiv(max_y, CHUNK_SIZE), include_skylight};
    for (const auto sample : sample_outputs)
      inputs.IncludeSample(sample.y);
    const ChunkInputStamp *missing = nullptr;
    for (const auto &stamp : transient->read_set)
    {
      if (stamp.incarnation || stamp.missingEvidence != MissingChunkEvidence::Unknown)
        continue;
      missing = &stamp;
      if (inputs.Contains(stamp.coord))
        break;
    }
    const bool narrower = missing && !inputs.Contains(missing->coord);
    if (missing && (narrower || StreamingFrameEpoch % 64 == 0) &&
        IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      CubatariumLogInfo("RelightAudit", "column_inputs column=(" +
          std::to_string(col.x) + "," + std::to_string(col.y) +
          ") missing=(" + std::to_string(missing->coord.x) + "," +
          std::to_string(missing->coord.y) + "," + std::to_string(missing->coord.z) +
          ") band=" + std::to_string(inputs.bottom) + ":" +
          std::to_string(inputs.top) + " retry=" + std::to_string(narrower));
    if (!narrower)
    {
      // The same unknown geometry will produce the same lower bound. Preserve
      // obligations and wait for a dependency/evidence change instead of
      // occupying a worker every time the FIFO re-admits this column.
      std::vector<glm::ivec3> complete;
      for (const auto &coord : output_sections)
        if (BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog))
          complete.push_back(coord);
      if (!complete.empty())
        MarkRelitChunksForMesh(complete, true, {col}, finalize_pending_gate,
                               false, true);
      ClearPendingLightBeforeMesh(col);
      ReleaseInactiveAsyncRelightColumn(col);
      trace("wait_inputs", 0, missing);
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
        CubatariumLogInfo("RelightAudit", "pending wait_inputs column=(" +
                                              std::to_string(col.x) + "," +
                                              std::to_string(col.y) +
                                              ") band=" + std::to_string(min_y) +
                                              ":" + std::to_string(max_y));
      return true;
    }
  }
  EnsureAsyncRelightBuilder();
  RelightJobSpec spec;
  spec.block_positions = {glm::ivec3(world_x, min_y, world_z)};
  spec.min_world_y = min_y;
  spec.max_world_y = max_y;
  spec.include_skylight = include_skylight;
  spec.include_block_light = include_block_light;
  spec.frontier_iterations = kRelightFrontierIterationsColumn;
  spec.finalize_pending_gate = finalize_pending_gate;
  spec.visible_draw_gate_repair = visible_draw_gate_repair;
  spec.column_center_only = true;
  spec.follows_terrain_column_lifetime = true;
  spec.known_air_output_sections = std::move(air_outputs);
  spec.light_sample_output_sections = std::move(sample_outputs);
  if (DeferredRelightRetries.ContainsColumnRequest(spec) ||
      AsyncRelight->HasDeferredColumnRequest(spec))
  {
    trace("deferred");
    return true;
  }
  spec.job_id = ++NextAsyncRelightJobId;
  trace("builder", spec.job_id);
  spec.Admission = MakeRelightAdmission(spec, spec.job_id, nullptr,
      RelightRequestAdmission::Path::NewWorld);
  AsyncRelightColumnsInFlight[col] = spec.job_id;
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    std::string sample_ys = "[";
    for (const auto &target : spec.light_sample_output_sections)
    {
      if (sample_ys.size() > 1)
        sample_ys += ",";
      sample_ys += std::to_string(target.y);
    }
    sample_ys += "]";
    CubatariumLogInfo(
        "RelightAudit",
        "job_submit job=" + std::to_string(spec.job_id) + " column=(" +
            std::to_string(col.x) + "," + std::to_string(col.y) + ") band=" +
            std::to_string(min_y) + ":" + std::to_string(max_y) + " source=" +
            std::string(audit_source ? audit_source : "unspecified") +
            " sky=" + std::to_string(include_skylight) +
            " block=" + std::to_string(include_block_light) +
            " finalize=" + std::to_string(finalize_pending_gate) + " visible=" +
            std::to_string(visible_draw_gate_repair) + " air_requested=" +
            std::to_string(spec.known_air_output_sections.size()) +
            " samples_requested=" +
            std::to_string(spec.light_sample_output_sections.size()) +
            " resident_samples_requested=" +
            std::to_string(resident_sample_outputs) +
            " sample_ys=" + sample_ys);
  }
  AccumulateRelightEnqueueTimings(
      PhysicsTelemetryData,
      AsyncRelight->EnqueueWorldJob(BlockWorld, std::move(spec), *BlockRegistry));
  PhysicsTelemetryData.RelightCaptureFullN =
      AsyncRelight->GetLastCaptureFullChunks();
  PhysicsTelemetryData.RelightCaptureNeighborLightN =
      AsyncRelight->GetLastCaptureNeighborLightChunks();
  return true;
}

bool UWorld::EnqueueAsyncChunkSkylightRelight(glm::ivec3 chunk_coord,
                                              int frontier_iterations)
{
  return EnqueueAsyncChunkRelight(chunk_coord, true, false, frontier_iterations);
}

bool UWorld::EnqueueAsyncChunkRelight(glm::ivec3 chunk_coord,
                                      bool include_skylight,
                                      bool include_block_light,
                                      int frontier_iterations)
{
  if (!include_skylight && !include_block_light)
    return true;
  if (!HasAsyncRelightAdmissionRoom())
    return false;
  EnsureAsyncRelightBuilder();
  const glm::ivec3 origin = chunk_coord * CHUNK_SIZE;
  RelightJobSpec spec;
  spec.block_positions = {origin};
  spec.min_world_y = origin.y;
  spec.max_world_y =
      std::min(ProceduralTemplate.MaxHeight, origin.y + CHUNK_SIZE - 1);
  spec.include_skylight = include_skylight;
  spec.include_block_light = include_block_light;
  spec.frontier_iterations = frontier_iterations;
  spec.job_id = ++NextAsyncRelightJobId;
  spec.Admission = MakeRelightAdmission(spec, spec.job_id, nullptr,
      RelightRequestAdmission::Path::NewWorld);
  AccumulateRelightEnqueueTimings(
      PhysicsTelemetryData,
      AsyncRelight->EnqueueWorldJob(BlockWorld, std::move(spec), *BlockRegistry));
  return true;
}

void UWorld::TraceRelightWatchdog()
{
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_WATCHDOG"))
  {
    static double s_last_report_ms = 0.0;
    const double now_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    if (now_ms - s_last_report_ms >= 5000.0)
    {
      s_last_report_ms = now_ms;
      CubatariumLogInfo(
          "RelightStall",
          "watchdog inflight=" +
              std::to_string(AsyncRelight->GetInFlightCount()) +
              " oldest_inflight_ms=" +
              std::to_string(AsyncRelight->GetOldestInFlightAgeMs()) +
              " completed=" + std::to_string(AsyncRelight->GetCompletedSize()) +
              " queued=" + std::to_string(AsyncRelight->GetQueuedJobCount()) +
              " running=" + std::to_string(AsyncRelight->GetRunningJobCount()) +
              " workers=" + std::to_string(AsyncRelight->GetWorkerCount()) +
              " fifo=" + std::to_string(PhysicsTelemetryData.RelightFifoN) +
              " apply_prev=" +
              std::to_string(PhysicsTelemetryData.RelightApplyNPrev) +
              " pending_cols=" +
              std::to_string(
                  Persistence
                      ? Persistence->GetPendingTerrainColumnRelightCount()
                      : -1) +
              " capture_stop=" +
              std::to_string(PhysicsTelemetryData.RelightCaptureStopReason) +
              " inflight_scan=" +
              std::to_string(PhysicsTelemetryData.RelightCaptureInflightScanN) +
              " world_inflight_set=" +
              std::to_string(AsyncRelightColumnsInFlight.size()) +
              " deferred_ring=" +
              std::to_string(
                  MeshService ? MeshService->GetCache().GetRemeshDeferredCount()
                              : -1));
      // PERF-0.30 convergence census: sample open demand records so a frozen
      // stop state can be attributed (which class blocks, which domain is
      // behind, retained/orphan flags).
      // PERF-0.30 convergence census: classify the exact rules that hold
      // stop convergence back, with sample coords per class.
      {
        UChunkRenderDemandStore::StopBlockerCensus census;
        GetRenderDemandStore().CountStopBlockers(
            now_ms,
            [this](const glm::ivec3 &peer_coord)
            {
              return BlockWorld.GetChunkManager().GetChunk(peer_coord) !=
                     nullptr;
            },
            [this](const glm::ivec3 &coord)
            {
              return !MayMeshColumn(glm::ivec3(coord.x, 0, coord.z),
                                    /*underfeet_preview=*/false);
            },
            census);
        for (int i = 0; i < 9; ++i)
        {
          if (census.counts[i] <= 0)
          {
            continue;
          }
          std::string samples;
          for (const glm::ivec3 &c : census.samples[i])
          {
            samples += " (" + std::to_string(c.x) + "," + std::to_string(c.y) +
                       "," + std::to_string(c.z) + ")";
          }
          CubatariumLogInfo(
              "RelightStall",
              "blocker_census " +
                  std::string(
                      UChunkRenderDemandStore::StopBlockerCensus::kNames[i]) +
                  " n=" + std::to_string(census.counts[i]) + samples);
        }
      }
      {
        std::vector<UChunkRenderDemandStore::UnsatisfiedSample> samples;
        GetRenderDemandStore().SampleUnsatisfiedRecords(6, samples);
        for (const auto &s : samples)
        {
          CubatariumLogInfo(
              "RelightStall",
              "demand_sample coord=(" + std::to_string(s.coord.x) + "," +
                  std::to_string(s.coord.y) + "," + std::to_string(s.coord.z) +
                  ") des_g=" + std::to_string(s.desired_geom) +
                  " pub_g=" + std::to_string(s.published_geom) +
                  " des_l=" + std::to_string(s.desired_light) +
                  " pub_l=" + std::to_string(s.published_light) +
                  " des_c=" + std::to_string(s.desired_coverage) + " pub_c=" +
                  std::to_string(s.published_coverage) + " debt=0x" +
                  [&s]()
                  {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "%02x", s.face_debt_mask);
                    return std::string(buf);
                  }() +
                  " retained=" + std::to_string(s.retained ? 1 : 0) +
                  " orphan=" + std::to_string(s.orphan ? 1 : 0));
        }
      }
    }
  }
}

ColumnRelightInstallDomain ColumnRelightInstallDomain::Read(const UWorld &world)
{
  const auto *streaming = world.GetStreamingService();
  if (!streaming) return {};
  const auto inputs = world.ReadRelightOwnerInputs();
  if (!inputs) return {};
  return {world.GetColumnRecords().ReadBirthSource(),
          streaming->ReadColumnRelightProducerSource(world), *inputs,
          world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
          UWorld::kAsyncRelightRequestLimit};
}

std::optional<ColumnRelightInstallDomain::Limits>
ColumnRelightInstallDomain::Upper(const UWorld &world, int cap) const
{
  if (!Same(Read(world))) return std::nullopt;
  return Price(world.GetColumnRecords(), cap);
}

void ColumnRelightInstallDomain::Witness::Examine(
    const UWorld &owner, const RelightComputeResult &result) noexcept
{
  ++examined;
  max_chunks = result.chunks.size();
  max_sources = result.retry_spec.block_positions.size();
  const auto &job = result.retry_spec.GetAdmission();
  const auto *input = job.InputFor(owner.GetBlockWorld().GetVerticalProfile());
  valid &= source && world == &owner && input &&
           job.Matches(&owner, source->producer.builder, source->producer.clock,
                       source->mesh_epoch, result.job_id) &&
           result.job_id == result.retry_spec.job_id && result.submitEpoch == job.BuilderEpoch() &&
           result.submitEpoch == source->producer.submit_epoch &&
           input->positions == max_sources && max_chunks <= input->targets &&
           Input::Add(outputs, max_chunks, outputs) && Input::Add(grounds, max_sources, grounds);
}

int UWorld::DrainAsyncRelightResults(int max_per_frame, bool priority_mesh,
                                     bool enqueue_background_frontier)
{
  if (!AsyncRelight || !BlockRegistry || ShutdownPrepared ||
      DeferredRelightRetries.IsSuspended() ||
      (ReturnedRelightResult && LightingPipeline && !LightingPipeline->RequiresLitGate()))
  {
    return 0;
  }
  if (ColumnFrameObservation::Path())
    ColumnFrameObservation::Read(*this, ColumnFrameObservation::Relight, max_per_frame, 0,
                                 DeferredRelightRetries.FrontJobId());
  using Install = ColumnRelightInstallDomain;
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  if (audit_relight)
  {
    CubatariumLogInfo(
        "RelightAudit",
        "drain cap=" + std::to_string(max_per_frame) +
            " inflight=" + std::to_string(AsyncRelight->GetInFlightCount()) +
            " queued=" + std::to_string(AsyncRelight->GetQueuedJobCount()) +
            " running=" + std::to_string(AsyncRelight->GetRunningJobCount()) +
            " completed=" + std::to_string(AsyncRelight->GetCompletedSize()));
  }
  // Opt-in convergence watchdog (CUBATARIUM_RELIGHT_WATCHDOG=1). Unlike the
  // per-drain audit it emits nothing while the pipeline makes progress, so it
  // does not perturb the timing of the state it reports: once per interval it
  // logs the raw pool counters so a frozen apply/depth state can be told
  // apart from slow compute, starved workers, or undrained completed work.
  TraceRelightWatchdog();
  const auto t0 = std::chrono::high_resolution_clock::now();
  const double miss_reserved_ms =
      static_cast<double>(URuntimeTuning::Get().MissReservedMs);
  int applied = 0;
  AsyncRelight->TransferOverflowJobs(DeferredRelightRetries);
  AsyncRelight->TransferDiscardedJobs(DeferredRelightRetries);
  if (!LightingPipeline || LightingPipeline->RequiresLitGate())
  {
    const int free_slots = std::max(
        0, AsyncRelight->GetMaxPipelineDepth() - AsyncRelight->GetInFlightCount());
    bool inline_available = !ReturnedRelightResult;
    DeferredRelightRetries.Drain(
        static_cast<size_t>(std::max(0, std::min(max_per_frame, free_slots))),
        [&](const RelightJobSpec &original)
        {
          if (!HasAsyncRelightJobIdRoom())
            return false;
          const auto job_id = NextAsyncRelightJobId + 1;
          auto indexed = AsyncRelightColumnsInFlight.end();
          bool inserted = false;
          if (original.column_center_only && !original.block_positions.empty())
          {
            const auto center = UChunkManager::WorldToChunk(original.block_positions.front());
            // Prepare the fallible index before the builder can accept a new
            // executable owner. A later allocation failure must not retain
            // the original retry alongside an already accepted successor.
            const auto entry = AsyncRelightColumnsInFlight.try_emplace(
                glm::ivec2(center.x, center.z), 0);
            indexed = entry.first;
            inserted = entry.second;
          }
          try
          {
            // Spend at most one synchronous retry from this drain's reserve.
            // Expired or uncertain budgets leave the regular worker path open.
            using Clock = RelightRetryTiming::Clock;
            Clock::time_point deadline{};
            if (inline_available && original.retry_timing.stale_reads >= RelightRetryTiming::InlineAfter)
            {
              const auto now = Clock::now();
              const double elapsed = std::chrono::duration<double, std::milli>(
                  std::chrono::high_resolution_clock::now() - t0).count();
              const double remaining = std::min(miss_reserved_ms - elapsed,
                                                 UFrameDeadline::Get().RemainingMs());
              if (remaining > 0.0)
                deadline = now + std::chrono::duration_cast<Clock::duration>(
                    std::chrono::duration<double, std::milli>(remaining));
              inline_available = false;
            }
            if (!AsyncRelight->SubmitWorldDeferredJob(BlockWorld, original, job_id, *BlockRegistry,
                    MakeRelightAdmission(original, job_id, &original,
                        RelightRequestAdmission::Path::DeferredSuccessor), deadline))
            {
              if (inserted)
                AsyncRelightColumnsInFlight.erase(indexed);
              return false;
            }
          }
          catch (...)
          {
            if (inserted)
              AsyncRelightColumnsInFlight.erase(indexed);
            throw;
          }
          NextAsyncRelightJobId = job_id;
          if (indexed != AsyncRelightColumnsInFlight.end())
            indexed->second = job_id;
          return true;
        });
  }
  const bool moving =
      LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold;
  const bool enter_pass = EnterFovLitPassActive;
  const int vb_no_ticket_n = PhysicsTelemetryData.VisibleBlackNoTicketN;
  const int vb_focus_n = PhysicsTelemetryData.VisibleBlackFocusN;
  const int vb_stalled_n = PhysicsTelemetryData.VisibleBlackStalledN;
  const bool consume_mode =
      IsTicketedVbConsumeMode(vb_no_ticket_n, vb_focus_n, vb_stalled_n, moving,
                              PhysicsTelemetryData.PendingLightFocus) ||
      ShouldConsumeUnlitTicketedVbStand(
          moving, vb_focus_n, vb_no_ticket_n,
          static_cast<int>(PhysicsTelemetryData.ChunkMeshedUnlitHidden),
          PhysicsTelemetryData.PendingLightFocus);
  const int relight_apply_cap = Install::ApplyCap(max_per_frame, moving, vb_no_ticket_n);
  const glm::ivec3 pl_focus_chunk =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int pl_focus_n = CountPendingLightBeforeMeshNear(
      glm::ivec3(pl_focus_chunk.x, 0, pl_focus_chunk.z),
      GetStreamingFocusRadius());
  const bool defer_side = ShouldDeferHeavyApplySideEffects(
                              PhysicsTelemetryData.RelightApplyMsPrev,
                              PhysicsTelemetryData.RelightApplyNPrev) &&
                          !ShouldSkipDeferHeavyApplyUnderPl(pl_focus_n) &&
                          !consume_mode;
  const double unit_ms_prev =
      PhysicsTelemetryData.RelightApplyNPrev > 0
          ? (PhysicsTelemetryData.RelightApplyMsPrev /
             static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
          : PhysicsTelemetryData.RelightApplyMsPrev;
  const double light_unit_ms_prev =
      PhysicsTelemetryData.RelightApplyNPrev > 0 &&
              PhysicsTelemetryData.RelightApplyLightMsPrev > 0.0
          ? (PhysicsTelemetryData.RelightApplyLightMsPrev /
             static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
          : 0.0;
  const double install_unit_ms_prev =
      PhysicsTelemetryData.RelightApplyNPrev > 0 &&
              PhysicsTelemetryData.RelightApplyInstallMsPrev > 0.0
          ? (PhysicsTelemetryData.RelightApplyInstallMsPrev /
             static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
          : 0.0;
  const int ready_at_start = Install::Ready(AsyncRelight->GetCompletedSize(),
                                            ReturnedRelightResult.has_value());
  const int fifo_soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
  const double cap_unit_raw = RelightApplyCapUnitMs(
      unit_ms_prev, light_unit_ms_prev, install_unit_ms_prev);
  const double cap_unit_prev = RelightSmoothCapUnitMs(
      PhysicsTelemetryData.RelightCapUnitEma, cap_unit_raw);
  bool throughput_mode = ShouldUseThroughputApplyCap(
      consume_mode, defer_side, enter_pass, miss_reserved_ms, unit_ms_prev,
      light_unit_ms_prev, install_unit_ms_prev, ready_at_start,
      PhysicsTelemetryData.RelightFifoN, fifo_soft_cap,
      PhysicsTelemetryData.PendingLightFocus,
      PhysicsTelemetryData.PendingLightN);
  if (throughput_mode)
  {
    PhysicsTelemetryData.RelightThroughputHoldN = 5;
  }
  else if (!enter_pass && PhysicsTelemetryData.RelightThroughputHoldN > 0)
  {
    throughput_mode = true;
    --PhysicsTelemetryData.RelightThroughputHoldN;
  }
  double slice_ms =
      RelightThroughputSliceMs(miss_reserved_ms, consume_mode, moving,
                               throughput_mode, cap_unit_prev, ready_at_start);
  if (vb_no_ticket_n >= 20 && moving)
  {
    // Audit16 S7: no independent 6ms floor — widen via throughput slice policy.
    slice_ms = std::max(slice_ms,
                        miss_reserved_ms > 0.0 ? miss_reserved_ms : slice_ms);
  }
  // G1: widen slice before earned_cap so cheap/backlog math sees repair debt.
  if (PhysicsTelemetryData.VisibleBlackFullyDarkRepairN >= 20)
  {
    slice_ms = std::max(slice_ms,
                        miss_reserved_ms > 0.0 ? miss_reserved_ms : slice_ms);
  }
  const int earned_cap_base = EarnedRelightApplyCap(
      relight_apply_cap, slice_ms, 0.0, unit_ms_prev, throughput_mode,
      vb_stalled_n, light_unit_ms_prev, install_unit_ms_prev, ready_at_start,
      PhysicsTelemetryData.RelightFifoN, fifo_soft_cap,
      PhysicsTelemetryData.PendingLightN, consume_mode, moving,
      PhysicsTelemetryData.VisibleBlackFullyDarkRepairN);
  int earned_cap = (PhysicsTelemetryData.DirtyFmN == 0 &&
                    PhysicsTelemetryData.ColumnLoadedNoMeshN > 0)
                       ? std::max(earned_cap_base, 2)
                       : earned_cap_base;
  if (vb_focus_n >= 20 && PhysicsTelemetryData.DarkFaceStaleNearN >= 40)
  {
    earned_cap = std::max(earned_cap, 3);
  }
  if (PhysicsTelemetryData.VisibleBlackFullyDarkRepairN >= 20)
  {
    earned_cap = std::max(earned_cap, 3);
  }
  // I15-A4: consume_mode earns +1 apply slice on cruise/stop drain.
  if (consume_mode)
  {
    earned_cap = Install::Earned(earned_cap, relight_apply_cap);
  }
  // RateMatch R0: DrainUpTo(1) loop so MissReservedMs slice can stop mid-budget
  // (DrainCompleted(N) would MarkRelit all N before any early-out).
  PhysicsTelemetryData.RelightApplyPolicyMs +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - t0)
          .count();
  bool stopped_by_time = false;
  bool stopped_by_cap = false;
  int examined = 0;
  while (examined < relight_apply_cap)
  {
    if (examined > 0 && std::chrono::duration<double, std::milli>(
                            std::chrono::high_resolution_clock::now() - t0)
                                .count() >= slice_ms)
    {
      stopped_by_time = true;
      break;
    }
    const auto drain_t0 = std::chrono::high_resolution_clock::now();
    if (!ReturnedRelightResult)
    {
      try
      {
        auto batch = AsyncRelight->DrainCompleted(/*max_per_frame=*/1);
        if (batch.empty())
          break;
        static_assert(std::is_nothrow_move_constructible_v<RelightComputeResult>);
        ReturnedRelightResult.emplace(std::move(batch.front()));
      }
      catch (const std::bad_alloc &)
      {
        // The ring allocates its return buffer before removing the head.
        break;
      }
    }
    const auto merge_t0 = std::chrono::high_resolution_clock::now();
    PhysicsTelemetryData.RelightDrainCompletedMs +=
        std::chrono::duration<double, std::milli>(merge_t0 - drain_t0).count();
    const RelightComputeResult &result = *ReturnedRelightResult;
    ++examined; // Rejected work consumes drain budget as well.
    if (Install::observer) Install::observer->Examine(*this, result);
    const auto validation_started = std::chrono::high_resolution_clock::now();
    bool reject_stale = false;
    const ChunkInputStamp *stale_input = nullptr;
    RelightInputValidation input_validation = RelightInputValidation::Current;
    if (result.work_token.world_epoch != 0 &&
        result.work_token.world_epoch != AsyncRelight->SubmitEpoch())
    {
      reject_stale = true;
    }
    if (!reject_stale)
    {
      try
      {
        input_validation = ValidateRelightInputs(result, BlockWorld,
            BlockRegistry->GetDefinitionsCatalogSnapshot(),
            /*require_known_inputs=*/false, &stale_input);
      }
      catch (const std::bad_alloc &)
      {
        break;
      }
      reject_stale =
          input_validation != RelightInputValidation::Current;
    }
    PhysicsTelemetryData.RelightApplyValidationMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - validation_started)
            .count();
    if (reject_stale)
    {
      if (Install::observer) ++Install::observer->rejected;
      LogMeshOwnerRelightResult(StreamingFrameEpoch, result, -1, 0);
      if (audit_relight)
      {
        std::string reason = "input_validation=" +
                             std::to_string(static_cast<int>(input_validation));
        if (stale_input)
        {
          const auto now = BlockWorld.CaptureInputStamp(
              stale_input->coord, stale_input->readsLight,
              stale_input->readsContent);
          reason =
              "input=(" + std::to_string(stale_input->coord.x) + "," +
              std::to_string(stale_input->coord.y) + "," +
              std::to_string(stale_input->coord.z) +
              ") incarnation=" + std::to_string(stale_input->incarnation) +
              "->" + std::to_string(now.incarnation) +
              " content=" + std::to_string(stale_input->content) + "->" +
              std::to_string(now.content) +
              " light=" + std::to_string(stale_input->light) + "->" +
              std::to_string(now.light) + " field_incarnation=" +
              std::to_string(stale_input->lightIncarnation) + "->" +
              std::to_string(now.lightIncarnation) +
              " sky_rev=" + std::to_string(stale_input->skyLight) + "->" +
              std::to_string(now.skyLight) +
              " block_rev=" + std::to_string(stale_input->blockLight) + "->" +
              std::to_string(now.blockLight) + " absence=" +
              std::to_string(static_cast<int>(stale_input->missingEvidence)) +
              "->" + std::to_string(static_cast<int>(now.missingEvidence));
        }
        CubatariumLogInfo("RelightAudit",
                          "retry job=" + std::to_string(result.job_id) + " " +
                              reason);
      }
      // Keep the original until either the retry queue or builder owns the
      // same band, domains, target lists and finalization flags.
      if (!HasAsyncRelightJobIdRoom())
        break;
      try
      {
        auto retry = result.retry_spec;
        if (input_validation == RelightInputValidation::ReadSet)
        {
          const auto now = RelightRetryTiming::Clock::now();
          retry.retry_timing.RejectReadSet(now);
          if (retry.retry_timing.not_before > now)
          {
            if (audit_relight)
              CubatariumLogInfo("RelightAudit", "stale_deferred job=" + std::to_string(retry.job_id) +
                  " stale_reads=" + std::to_string(retry.retry_timing.stale_reads) +
                  " last_compute_ms=" + std::to_string(retry.retry_timing.last_compute_ms));
            // Transfer the exact predecessor. Allocate a fresh ID only when
            // the next capture can acquire a slot.
            DeferredRelightRetries.AppendOwned(std::move(retry));
            ReturnedRelightResult.reset();
            continue;
          }
        }
        else
          retry.retry_timing = {}; // Epoch or configuration change starts a new series.
        const auto successor = NextAsyncRelightJobId + 1;
        retry.job_id = successor;
        retry.Admission = MakeRelightAdmission(retry, successor, &result.retry_spec,
            RelightRequestAdmission::Path::ReturnedSuccessor);
        if (audit_relight)
        {
          std::string column = "unknown";
          if (!retry.block_positions.empty())
          {
            const auto chunk = UChunkManager::WorldToChunk(retry.block_positions.front());
            column = "(" + std::to_string(chunk.x) + "," + std::to_string(chunk.z) + ")";
          }
          CubatariumLogInfo(
              "RelightAudit",
              "job_submit job=" + std::to_string(successor) + " column=" + column +
                  " band=" + std::to_string(retry.min_world_y) + ":" + std::to_string(retry.max_world_y) +
                  " source=stale_retry sky=" + std::to_string(retry.include_skylight) +
                  " block=" + std::to_string(retry.include_block_light) +
                  " finalize=" + std::to_string(retry.finalize_pending_gate) +
                  " visible=" + std::to_string(retry.visible_draw_gate_repair));
        }
        auto indexed = AsyncRelightColumnsInFlight.end();
        bool inserted = false;
        if (retry.column_center_only && !retry.block_positions.empty())
        {
          const auto center = UChunkManager::WorldToChunk(retry.block_positions.front());
          const auto entry = AsyncRelightColumnsInFlight.try_emplace(glm::ivec2(center.x, center.z), 0);
          indexed = entry.first;
          inserted = entry.second;
        }
        try
        {
          AccumulateRelightEnqueueTimings(PhysicsTelemetryData,
              AsyncRelight->EnqueueWorldJob(BlockWorld, std::move(retry), *BlockRegistry));
        }
        catch (...)
        {
          if (inserted)
            AsyncRelightColumnsInFlight.erase(indexed);
          throw;
        }
        if (indexed != AsyncRelightColumnsInFlight.end())
          indexed->second = successor;
        NextAsyncRelightJobId = successor;
      }
      catch (const std::bad_alloc &)
      {
        break;
      }
      ReturnedRelightResult.reset();
      continue;
    }
    struct ApplyPreparation
    {
      LightChangeSet changes;
      std::vector<glm::ivec3> stale_mesh, first_mesh;
      std::unordered_map<glm::ivec2, glm::ivec2, GroundColumnHash> boundary_bands;
      std::vector<std::shared_ptr<SectionLightVolume>> resident_volumes;
      std::shared_ptr<const RelightComputeResult> proof;
      int air_outputs{0};
    };
    std::optional<ApplyPreparation> prepared;
    try
    {
      auto &work = prepared.emplace();
      work.changes.changed_coords.reserve(result.chunks.size());
      work.stale_mesh.reserve(result.chunks.size());
      work.first_mesh.reserve(result.chunks.size());
      std::unordered_set<glm::ivec3, IVec3Hash> computed_coords;
      computed_coords.reserve(result.chunks.size());
      for (const auto &computed : result.chunks)
        computed_coords.insert(computed.coord);
      auto &chunks = BlockWorld.GetChunkManager();
      for (size_t index = 0; index < result.chunks.size(); ++index)
      {
        const auto &computed = result.chunks[index];
        const auto *chunk = chunks.GetChunk(computed.coord);
        if (!chunk)
        {
          ++work.air_outputs;
          InstallComputedLight(BlockWorld, computed, result.include_skylight,
                               result.include_block_light);
          continue;
        }
        if (computed.padded_light)
        {
          if (!ComputedLightInteriorMatches(computed, result.include_skylight, result.include_block_light))
            continue;
          if (work.resident_volumes.empty())
            work.resident_volumes.resize(result.chunks.size());
          work.resident_volumes[index] = std::make_shared<SectionLightVolume>();
        }
        if (!Persistence)
          continue;
        // Geometry outside this result still needs boundary repair when a
        // resident face changes. Prepare its map before taking the delta.
        const uint8_t boundary_mask = ChangedLightBoundaryMask(chunk->GetLightData(),
            computed.light_packed, result.include_skylight, result.include_block_light);
        const std::array<glm::ivec3, 6> offsets = {
            glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0), glm::ivec3(0, 0, -1),
            glm::ivec3(0, 0, 1), glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0)};
        constexpr std::array<uint8_t, 6> face_bits = {
            kHorizontalLightBoundaryXNegative, kHorizontalLightBoundaryXPositive,
            kHorizontalLightBoundaryZNegative, kHorizontalLightBoundaryZPositive,
            kVerticalLightBoundaryYNegative, kVerticalLightBoundaryYPositive};
        for (size_t face = 0; face < offsets.size(); ++face)
        {
          if ((boundary_mask & face_bits[face]) == 0)
            continue;
          const auto adjacent = OffsetChunkForRepair(computed.coord, offsets[face]);
          if (!adjacent || !RepairChunkBlockOrigin(*adjacent)) continue;
          const auto neighbor = *adjacent;
          if (computed_coords.count(neighbor) || !chunks.HasChunk(neighbor))
            continue;
          const auto band = BlockWorld.GetVerticalProfile().SliceBounds(neighbor.y, CHUNK_SIZE);
          if (!band)
            continue;
          const auto [low, high] = *band;
          const auto [entry, inserted] = work.boundary_bands.emplace(
              glm::ivec2(neighbor.x, neighbor.z), glm::ivec2(low, high));
          if (!inserted)
          {
            entry->second.x = std::min(entry->second.x, low);
            entry->second.y = std::max(entry->second.y, high);
          }
        }
      }
      // The async snapshots read geometry. Resident field writes preserve
      // those stamps, so prepare the context before changing their light.
      work.proof = BlockWorld.PrepareLightCalculation(
          result, BlockRegistry->GetDefinitionsCatalogSnapshot());
    }
    catch (const std::bad_alloc &)
    {
      // Computed AIR fields staged so far have no new proof. Keep the exact
      // result and leave the resident light, mesh and neighbor deltas intact.
      break;
    }
    if (!prepared->proof)
      break; // Revalidate on the next turn if AIR evidence has changed.

    auto &[light_changes, stale_mesh_coords, ownerless_first_mesh_coords,
           boundary_dependency_bands, resident_volumes, proof_context, air_outputs] = *prepared;
    struct EndRelightApply
    {
      bool &active;
      ~EndRelightApply() { active = false; }
    } end_apply{ApplyingReturnedRelight};
    ApplyingReturnedRelight = true;
    ++applied;

    int audit_unsatisfied_solid_n = 0;
    int audit_ownerless_solid_n = 0;
    for (size_t index = 0; index < result.chunks.size(); ++index)
    {
      const auto &chunk_data = result.chunks[index];
      ++PhysicsTelemetryData.RelightLightChunksN;
      if (UChunk *chunk =
              BlockWorld.GetChunkManager().GetChunk(chunk_data.coord))
      {
        if (audit_relight)
        {
          const auto &before = chunk->GetLightData();
          uint64_t sky_changed_n = 0;
          uint64_t block_changed_n = 0;
          int first_changed_index = -1;
          uint8_t first_before = 0;
          uint8_t first_after = 0;
          std::array<uint64_t, 6> boundary_sky_changed{};
          std::array<uint64_t, 6> boundary_block_changed{};
          std::string boundary_samples;
          int boundary_sample_n = 0;
          for (int i = 0; i < CHUNK_VOLUME; ++i)
          {
            const uint8_t old_packed = before[static_cast<size_t>(i)];
            const uint8_t new_packed =
                chunk_data.light_packed[static_cast<size_t>(i)];
            const int local_x = i % CHUNK_SIZE;
            const int local_y = (i / CHUNK_SIZE) % CHUNK_SIZE;
            const int local_z = i / (CHUNK_SIZE * CHUNK_SIZE);
            bool relevant_changed = false;
            const bool sky_changed = result.include_skylight &&
                                     (old_packed & 0x0F) != (new_packed & 0x0F);
            const bool block_changed = result.include_block_light &&
                                       (old_packed >> 4) != (new_packed >> 4);
            if (result.include_skylight &&
                (old_packed & 0x0F) != (new_packed & 0x0F))
            {
              ++sky_changed_n;
              relevant_changed = true;
            }
            if (result.include_block_light &&
                (old_packed >> 4) != (new_packed >> 4))
            {
              ++block_changed_n;
              relevant_changed = true;
            }
            if (first_changed_index < 0 && relevant_changed)
            {
              first_changed_index = i;
              first_before = old_packed;
              first_after = new_packed;
            }
            if (!sky_changed && !block_changed)
            {
              continue;
            }
            const std::array<bool, 6> on_boundary = {
                local_x == 0, local_x == CHUNK_SIZE - 1,
                local_y == 0, local_y == CHUNK_SIZE - 1,
                local_z == 0, local_z == CHUNK_SIZE - 1};
            const glm::ivec3 world_pos = chunk_data.coord * CHUNK_SIZE +
                                         glm::ivec3(local_x, local_y, local_z);
            for (size_t face = 0; face < on_boundary.size(); ++face)
            {
              if (!on_boundary[face])
              {
                continue;
              }
              if (sky_changed)
              {
                ++boundary_sky_changed[face];
              }
              if (block_changed)
              {
                ++boundary_block_changed[face];
              }
              if (boundary_sample_n < 12)
              {
                if (!boundary_samples.empty())
                {
                  boundary_samples += ";";
                }
                boundary_samples += "(" + std::to_string(world_pos.x) + "," +
                                    std::to_string(world_pos.y) + "," +
                                    std::to_string(world_pos.z) +
                                    ")=" + std::to_string(old_packed) + "->" +
                                    std::to_string(new_packed);
                ++boundary_sample_n;
              }
            }
          }
          if (sky_changed_n > 0 || block_changed_n > 0)
          {
            const int local_x = first_changed_index % CHUNK_SIZE;
            const int local_y = (first_changed_index / CHUNK_SIZE) % CHUNK_SIZE;
            const int local_z = first_changed_index / (CHUNK_SIZE * CHUNK_SIZE);
            const glm::ivec3 first_world =
                chunk_data.coord * CHUNK_SIZE +
                glm::ivec3(local_x, local_y, local_z);
            CubatariumLogInfo(
                "RelightAudit",
                "light_delta job=" + std::to_string(result.job_id) +
                    " coord=(" + std::to_string(chunk_data.coord.x) + "," +
                    std::to_string(chunk_data.coord.y) + "," +
                    std::to_string(chunk_data.coord.z) +
                    ") sky_voxels=" + std::to_string(sky_changed_n) +
                    " block_voxels=" + std::to_string(block_changed_n) +
                    " first=(" + std::to_string(first_world.x) + "," +
                    std::to_string(first_world.y) + "," +
                    std::to_string(first_world.z) +
                    ") packed=" + std::to_string(first_before) + "->" +
                    std::to_string(first_after) +
                    " boundary_sky=" + std::to_string(boundary_sky_changed[0]) +
                    "," + std::to_string(boundary_sky_changed[1]) + "," +
                    std::to_string(boundary_sky_changed[2]) + "," +
                    std::to_string(boundary_sky_changed[3]) + "," +
                    std::to_string(boundary_sky_changed[4]) + "," +
                    std::to_string(boundary_sky_changed[5]) +
                    " boundary_block=" +
                    std::to_string(boundary_block_changed[0]) + "," +
                    std::to_string(boundary_block_changed[1]) + "," +
                    std::to_string(boundary_block_changed[2]) + "," +
                    std::to_string(boundary_block_changed[3]) + "," +
                    std::to_string(boundary_block_changed[4]) + "," +
                    std::to_string(boundary_block_changed[5]) +
                    " boundary_samples=" +
                    (boundary_samples.empty() ? "none" : boundary_samples));
          }
        }
        const bool installed = chunk_data.padded_light
            ? (!resident_volumes.empty() && resident_volumes[index] &&
               chunk->ReplaceComputedLightVolume(*chunk_data.padded_light,
                   result.include_skylight, result.include_block_light,
                   std::move(resident_volumes[index])))
            : InstallComputedLight(*chunk, chunk_data.light_packed,
                                   result.include_skylight, result.include_block_light);
        if (installed)
        {
          light_changes.Add(chunk_data.coord);
        }
        else
        {
          ++PhysicsTelemetryData.RelightLightSkipN;
          // A result can validate the current field without changing its
          // light bytes. If a resident mesh still contains an older light
          // revision, it still needs a replacement even when another slice
          // in this same column result was the one with a byte delta.
          if (MeshService && MeshService->HasGreedyMesh(chunk_data.coord) &&
              MeshService->GetCache().GetMeshedLightRevision(
                  chunk_data.coord) != chunk->GetLightFieldRevision())
          {
            stale_mesh_coords.push_back(chunk_data.coord);
          }
        }
        if (MeshService && chunk->GetNonAirCount() > 0 &&
            !MeshService->HasDrawableGreedyMesh(chunk_data.coord) &&
            !MeshService->HasMeshSatisfyingColumnReady(chunk_data.coord))
        {
          if (!HasMeshOrFirstMeshOwner(chunk_data.coord))
          {
            // A validated light result can settle an unchanged slice without
            // including it in changed_coords. If that solid slice has never
            // published a satisfying mesh, carry its geometry obligation
            // through the relight handoff instead of dropping its last owner.
            ownerless_first_mesh_coords.push_back(chunk_data.coord);
          }
        }
        if (audit_relight)
        {
          const glm::ivec2 column(chunk_data.coord.x, chunk_data.coord.z);
          const bool drawable =
              MeshService &&
              MeshService->HasDrawableGreedyMesh(chunk_data.coord);
          const bool provisional_light_preview =
              MeshService && MeshService->GetCache().HasProvisionalLightPreview(
                                 chunk_data.coord);
          const bool satisfying =
              MeshService &&
              MeshService->HasMeshSatisfyingColumnReady(chunk_data.coord);
          const bool dirty =
              MeshService &&
              MeshService->GetCache().IsChunkMeshDirty(chunk_data.coord);
          const bool mesh_inflight =
              MeshService &&
              MeshService->HasInflightMeshBuild(chunk_data.coord);
          const bool gpu_pending =
              MeshService && MeshService->IsPendingGpuApply(chunk_data.coord);
          const bool gpu_extract =
              MeshService &&
              MeshService->IsGpuExtractInFlight(chunk_data.coord);
          const bool capture_pending =
              MeshService &&
              MeshService->GetCache().HasPendingCaptureWork(chunk_data.coord);
          int32_t dirty_queue_index = -1;
          int32_t dirty_queue_size = 0;
          const uint8_t dirty_queue_kind =
              MeshService
                  ? MeshService->GetCache().GetDirtyQueueTrace(
                        chunk_data.coord, dirty_queue_index, dirty_queue_size)
                  : 0;
          const uint64_t dirty_queue_age_frames =
              MeshService ? MeshService->GetCache().GetDirtyQueueAgeFrames(
                                chunk_data.coord)
                          : 0;
          const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
          const bool first_mesh_ticket =
              flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh);
          const bool relight_ticket =
              flow_scheduler.Contains(column,
                                      ColumnWorkKind::RelightThenMesh) ||
              flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight);
          const bool mesh_owner = dirty || mesh_inflight || gpu_pending ||
                                  gpu_extract || capture_pending ||
                                  first_mesh_ticket;
          if (chunk->GetNonAirCount() > 0 && !drawable && !satisfying)
          {
            ++audit_unsatisfied_solid_n;
            if (!mesh_owner)
            {
              ++audit_ownerless_solid_n;
            }
          }
          const MeshPublishRevs published =
              MeshService
                  ? MeshService->GetCache().GetMeshPublishRevs(chunk_data.coord)
                  : MeshPublishRevs{};
          const ChunkRenderDemandRecord *demand =
              GetRenderDemandStore().Find(chunk_data.coord);
          const uint64_t settled_rev = demand ? demand->settled_light_rev : 0;
          const bool has_settled = demand && demand->has_settled_light;
          const uint64_t meshed_light =
              MeshService ? MeshService->GetCache().GetMeshedLightRevision(
                                chunk_data.coord)
                          : 0;
          CubatariumLogInfo(
              "RelightAudit",
              "slice job=" + std::to_string(result.job_id) + " coord=(" +
                  std::to_string(chunk_data.coord.x) + "," +
                  std::to_string(chunk_data.coord.y) + "," +
                  std::to_string(chunk_data.coord.z) +
                  ") non_air=" + std::to_string(chunk->GetNonAirCount()) +
                  " installed=" + std::to_string(installed) + " drawable=" +
                  std::to_string(drawable) + " provisional_light_preview=" +
                  std::to_string(provisional_light_preview) +
                  " satisfying=" + std::to_string(satisfying) +
                  " dirty=" + std::to_string(dirty) +
                  " mesh_inflight=" + std::to_string(mesh_inflight) +
                  " gpu_pending=" + std::to_string(gpu_pending) +
                  " gpu_extract=" + std::to_string(gpu_extract) +
                  " capture_pending=" + std::to_string(capture_pending) +
                  " raa_pending=" +
                  std::to_string(MeshService &&
                                 MeshService->IsRemeshAfterApplyPending(
                                     chunk_data.coord)) +
                  " mesh_revision=" +
                  std::to_string(
                      MeshService
                          ? MeshService->GetChunkMeshRevision(chunk_data.coord)
                          : 0) +
                  " active_source_revision=" +
                  std::to_string(
                      MeshService
                          ? MeshService->GetCache().GetInflightSourceRevision(
                                chunk_data.coord)
                          : 0) +
                  " scheduled_this_frame=" +
                  std::to_string(MeshService &&
                                 MeshService->GetCache().WasScheduledThisFrame(
                                     chunk_data.coord)) +
                  " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
                  std::to_string(dirty_queue_index) + "/" +
                  std::to_string(dirty_queue_size) + " dirty_age_frames=" +
                  std::to_string(dirty_queue_age_frames) +
                  " first_mesh_ticket=" + std::to_string(first_mesh_ticket) +
                  " relight_ticket=" + std::to_string(relight_ticket) +
                  " field_light_rev=" +
                  std::to_string(chunk->GetLightFieldRevision()) +
                  " settled=" + std::to_string(has_settled) + ":" +
                  std::to_string(settled_rev) +
                  " published=" + std::to_string(published.geom_rev) + ":" +
                  std::to_string(published.light_rev) +
                  " meshed_light_rev=" + std::to_string(meshed_light));
        }
      }
    }
    // Record provenance only after every selected channel has been installed.
    const int certificate_sections = BlockWorld.PublishLightCalculation(result, proof_context);
    LogMeshOwnerRelightResult(StreamingFrameEpoch, result,
                               static_cast<int>(light_changes.changed_coords.size()),
                               certificate_sections);
    int air_complete = 0;
    if (audit_relight && air_outputs)
      for (const auto &data : result.chunks)
        if (!BlockWorld.GetChunkManager().HasChunk(data.coord) &&
            BlockWorld.HasCompleteLightSamplingCalculation(
                data.coord, BlockRegistry->GetDefinitionsCatalogSnapshot()))
          ++air_complete;
    if (audit_relight)
      CubatariumLogInfo(
          "RelightAudit",
          "calculation_certificate job=" + std::to_string(result.job_id) +
              " sections=" + std::to_string(certificate_sections) +
              " air_outputs=" + std::to_string(air_outputs) +
              " air_complete=" + std::to_string(air_complete) +
              " include_sky=" + std::to_string(result.include_skylight) +
              " include_block=" + std::to_string(result.include_block_light) +
              " inputs_complete=" + std::to_string(result.inputs_complete) +
              " input_checks=" +
              std::to_string(
                  BlockWorld.GetLightInputValidationStats().requests) +
              " input_memo_hits=" +
              std::to_string(
                  BlockWorld.GetLightInputValidationStats().memo_hits) +
              " input_walks=" +
              std::to_string(BlockWorld.GetLightInputValidationStats()
                                 .dependency_validations) +
              " input_epoch_resets=" +
              std::to_string(
                  BlockWorld.GetLightInputValidationStats().epoch_resets));
    for (const auto &data : result.chunks)
    {
      NoteChunkSliceLightCalculationSettled(data.coord);
      if (MeshService &&
          MeshService->GetCache().HasProvisionalLightPreview(data.coord) &&
          BlockWorld.HasCompleteLightSamplingCalculation(
              data.coord, BlockRegistry->GetDefinitionsCatalogSnapshot()) &&
          !MeshService->IsChunkMeshDirty(data.coord) &&
          !MeshService->HasInflightMeshBuild(data.coord) &&
          !MeshService->IsPendingGpuApply(data.coord) &&
          !MeshService->IsGpuExtractInFlight(data.coord) &&
          !MeshService->GetCache().HasPendingCaptureWork(data.coord) &&
          std::find(stale_mesh_coords.begin(), stale_mesh_coords.end(),
                    data.coord) == stale_mesh_coords.end())
        stale_mesh_coords.push_back(data.coord);
    }
    for (const auto &dependency : boundary_dependency_bands)
    {
      Persistence->EnqueueBoundaryDependencyRelight(
          *this, dependency.first.x * CHUNK_SIZE,
          dependency.first.y * CHUNK_SIZE, dependency.second.x,
          dependency.second.y);
    }
    const auto light_t1 = std::chrono::high_resolution_clock::now();
    const double merge_ms =
        std::chrono::duration<double, std::milli>(light_t1 - merge_t0).count();
    PhysicsTelemetryData.RelightMergeLightMs += merge_ms;
    PhysicsTelemetryData.RelightApplyLightMs += merge_ms;
    const auto &sources = result.retry_spec.block_positions;
    std::vector<glm::ivec2> primary_grounds;
    primary_grounds.reserve(sources.size());
    for (const glm::ivec3 &pos : sources)
    {
      const glm::ivec3 chunk = UChunkManager::WorldToChunk(pos);
      primary_grounds.push_back(glm::ivec2(chunk.x, chunk.z));
    }
    const bool defer_side_iter =
        ShouldDeferHeavyApplySideEffects(
            PhysicsTelemetryData.RelightApplyMsPrev,
            PhysicsTelemetryData.RelightApplyNPrev) &&
        !ShouldSkipDeferHeavyApplyUnderPl(pl_focus_n) && !consume_mode;
    const bool primary_only_apply = consume_mode || defer_side_iter;
    // No-delta light does not advance geometry merely because a column is
    // dark or owns a coarse repair ticket. Only concrete stale publications
    // and missing executable first-mesh work require this handoff.
    const bool force_unchanged_relit =
        !stale_mesh_coords.empty() || !ownerless_first_mesh_coords.empty();
    std::vector<glm::ivec3> relit_coords;
    // Reconcile proven coverage on a no-op; hand off geometry only for
    // specific stale publications or genuinely missing executable work.
    if (!light_changes.any_changed() && !force_unchanged_relit)
    {
      for (const glm::ivec2 &g : primary_grounds)
      {
        ReleaseInactiveAsyncRelightColumn(g);
        if (result.finalize_pending_gate && ClearPendingLightBeforeMesh(g) &&
            HasCurrentColumnLightCoverage(g, result.retry_spec.min_world_y,
                                          result.retry_spec.max_world_y))
        {
          SetColumnEmergeState(glm::ivec3(g.x, 0, g.y),
                               ColumnEmergeState::LitReady);
        }
      }
    }
    else
    {
      relit_coords = light_changes.changed_coords;
      for (const glm::ivec3 &coord : stale_mesh_coords)
      {
        if (std::find(relit_coords.begin(), relit_coords.end(), coord) ==
            relit_coords.end())
        {
          relit_coords.push_back(coord);
        }
      }
      for (const glm::ivec3 &coord : ownerless_first_mesh_coords)
      {
        if (std::find(relit_coords.begin(), relit_coords.end(), coord) ==
            relit_coords.end())
        {
          relit_coords.push_back(coord);
        }
      }
      if (light_changes.any_changed() && MeshService)
      {
        MeshService->QueueMeshDependencyInvalidations(
            BlockWorld, light_changes.changed_coords, "relight_light_change");
      }
      if (!light_changes.any_changed() && relit_coords.empty())
      {
        for (const RelightChunkLightData &chunk_data : result.chunks)
        {
          if (BlockWorld.GetChunkManager().GetChunk(chunk_data.coord))
          {
            relit_coords.push_back(chunk_data.coord);
          }
        }
      }
      // ColdFix P0: primary_only only under defer (not forever on moving).
      if (Install::observer) Install::observer->Plan(relit_coords.size(), primary_grounds.size());
      MarkRelitChunksForMesh(relit_coords, /*priority_mesh=*/true,
                             primary_grounds, result.finalize_pending_gate,
                             /*primary_only=*/primary_only_apply,
                             result.visible_draw_gate_repair);
      for (const glm::ivec3 &coord : ownerless_first_mesh_coords)
      {
        const bool owner_before = HasMeshOrFirstMeshOwner(coord);
        if (!owner_before)
        {
          // A no-delta relight may leave a FirstMesh target with geom_rev=0.
          // The install planner can be throttled or shadow-deduped before it
          // owns Dirty, while a bounded column ticket can be rejected at queue
          // capacity. This exact slice has settled lighting and no executable
          // owner, so install the dirty owner directly at every distance.
          EnsureVisualRepairDirtyPriority(coord);
        }
        if (audit_relight && MeshService)
        {
          const glm::ivec2 column(coord.x, coord.z);
          const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
          const MeshPublishRevs published =
              MeshService->GetCache().GetMeshPublishRevs(coord);
          const auto &cache = MeshService->GetCache();
          int32_t dirty_queue_index = -1;
          int32_t dirty_queue_size = 0;
          const uint8_t dirty_queue_kind = cache.GetDirtyQueueTrace(
              coord, dirty_queue_index, dirty_queue_size);
          CubatariumLogInfo(
              "RelightAudit",
              "first_mesh_repair job=" + std::to_string(result.job_id) +
                  " coord=(" + std::to_string(coord.x) + "," +
                  std::to_string(coord.y) + "," + std::to_string(coord.z) +
                  ") action=" + (owner_before ? "preserve_owner" : "ensure") +
                  " resident=" +
                  std::to_string(BlockWorld.GetChunkManager().HasChunk(coord)) +
                  " admit=" +
                  std::to_string(cache.ShouldAdmitDirtyCoord(coord)) +
                  " enter_lit=" + std::to_string(cache.IsEnterLitQuiesce()) +
                  " enter_gpu=" +
                  std::to_string(cache.IsEnterGpuQuiesceDrain()) +
                  " terminal_held=" +
                  std::to_string(cache.IsEnterTerminalHeld(coord)) +
                  " dirty=" + std::to_string(cache.IsChunkMeshDirty(coord)) +
                  " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
                  std::to_string(dirty_queue_index) + "/" +
                  std::to_string(dirty_queue_size) + " dirty_age_frames=" +
                  std::to_string(cache.GetDirtyQueueAgeFrames(coord)) +
                  " inflight=" +
                  std::to_string(cache.HasInflightMeshBuild(coord)) + " raa=" +
                  std::to_string(cache.IsRemeshAfterApplyPending(coord)) +
                  " gpu_pending=" +
                  std::to_string(MeshService->IsPendingGpuApply(coord)) +
                  " gpu_extract=" +
                  std::to_string(MeshService->IsGpuExtractInFlight(coord)) +
                  " scheduled=" +
                  std::to_string(cache.WasScheduledThisFrame(coord)) +
                  " first_mesh=" +
                  std::to_string(flow_scheduler.Contains(
                      column, ColumnWorkKind::FirstMesh)) +
                  " mesh_revision=" +
                  std::to_string(MeshService->GetChunkMeshRevision(coord)) +
                  " published_geom=" + std::to_string(published.geom_rev));
        }
      }
      ++PhysicsTelemetryData.RelightApplyToMarkRelitN;
    }
    if (audit_relight && MeshService)
    {
      const auto &flow_scheduler = GetColumnFlowExecutor().Scheduler();
      const uint64_t current_world_epoch =
          MeshService->GetCache().GetCaptureStore().WorldEpoch();
      for (const RelightChunkLightData &chunk_data : result.chunks)
      {
        UChunk *chunk = BlockWorld.GetChunkManager().GetChunk(chunk_data.coord);
        if (!chunk || chunk->GetNonAirCount() == 0)
        {
          continue;
        }
        const glm::ivec2 column(chunk_data.coord.x, chunk_data.coord.z);
        const glm::ivec2 block_key(column.x * CHUNK_SIZE,
                                   column.y * CHUNK_SIZE);
        const ChunkRenderDemandRecord *demand =
            GetRenderDemandStore().Find(chunk_data.coord);
        const MeshPublishRevs published =
            MeshService->GetCache().GetMeshPublishRevs(chunk_data.coord);
        const uint64_t field_light_rev = chunk->GetLightFieldRevision();
        const uint64_t meshed_light_rev =
            MeshService->GetCache().GetMeshedLightRevision(chunk_data.coord);
        const bool drawable =
            MeshService->HasDrawableGreedyMesh(chunk_data.coord);
        const bool provisional_light_preview =
            MeshService->GetCache().HasProvisionalLightPreview(
                chunk_data.coord);
        const bool satisfying =
            MeshService->HasMeshSatisfyingColumnReady(chunk_data.coord);
        const bool settled_current =
            ChunkSliceHasCurrentLightSettlement(*this, chunk_data.coord);
        if (satisfying && settled_current &&
            meshed_light_rev >= field_light_rev)
        {
          continue;
        }
        const bool queued =
            Persistence && Persistence->IsTerrainColumnRelightQueued(block_key);
        const auto queue_info =
            Persistence
                ? Persistence->GetTerrainColumnRelightQueueInfo(block_key)
                : UWorldPersistence::TerrainColumnRelightQueueInfo{};
        const bool first_mesh =
            flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh);
        const bool relight_flow =
            flow_scheduler.Contains(column, ColumnWorkKind::RelightThenMesh) ||
            flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight);
        const bool has_repair_ticket =
            GetColumnFlowExecutor().HasRepairTicket(column);
        const bool markrelit_input =
            std::find(relit_coords.begin(), relit_coords.end(),
                      chunk_data.coord) != relit_coords.end();
        const bool primary_source =
            std::find(primary_grounds.begin(), primary_grounds.end(), column) !=
            primary_grounds.end();
        const bool light_changed =
            std::find(light_changes.changed_coords.begin(),
                      light_changes.changed_coords.end(),
                      chunk_data.coord) != light_changes.changed_coords.end();
        const bool stale_mesh_input =
            std::find(stale_mesh_coords.begin(), stale_mesh_coords.end(),
                      chunk_data.coord) != stale_mesh_coords.end();
        int32_t dirty_queue_index = -1;
        int32_t dirty_queue_size = 0;
        const uint8_t dirty_queue_kind =
            MeshService->GetCache().GetDirtyQueueTrace(
                chunk_data.coord, dirty_queue_index, dirty_queue_size);
        const uint64_t dirty_queue_age_frames =
            MeshService->GetCache().GetDirtyQueueAgeFrames(chunk_data.coord);
        CubatariumLogInfo(
            "RelightAudit",
            "slice_handoff job=" + std::to_string(result.job_id) + " coord=(" +
                std::to_string(chunk_data.coord.x) + "," +
                std::to_string(chunk_data.coord.y) + "," +
                std::to_string(chunk_data.coord.z) +
                ") non_air=" + std::to_string(chunk->GetNonAirCount()) +
                " installed=" + std::to_string(light_changed) +
                " stale_mesh_input=" + std::to_string(stale_mesh_input) +
                " primary_source=" + std::to_string(primary_source) +
                " primary_only=" + std::to_string(primary_only_apply) +
                " finalize=" + std::to_string(result.finalize_pending_gate) +
                " draw_gate=" +
                std::to_string(result.visible_draw_gate_repair) +
                " markrelit_input=" + std::to_string(markrelit_input) +
                " settled_current=" + std::to_string(settled_current) +
                " demand_identity=" +
                std::to_string(demand ? demand->world_epoch : 0) + ":" +
                std::to_string(demand ? demand->incarnation : 0) + "/" +
                std::to_string(current_world_epoch) + ":" +
                std::to_string(chunk->GetIncarnation()) + " settled=" +
                std::to_string(demand && demand->has_settled_light) + ":" +
                std::to_string(demand ? demand->settled_light_rev : 0) +
                " field_light_rev=" + std::to_string(field_light_rev) +
                " desired_published_light=" +
                std::to_string(demand ? demand->desired_light_rev : 0) + ":" +
                std::to_string(demand ? demand->published_light_rev : 0) +
                " mesh_published=" + std::to_string(published.geom_rev) + ":" +
                std::to_string(published.light_rev) + " mesh_revision=" +
                std::to_string(
                    MeshService->GetChunkMeshRevision(chunk_data.coord)) +
                " meshed_light_rev=" + std::to_string(meshed_light_rev) +
                " drawable=" + std::to_string(drawable) +
                " provisional_light_preview=" +
                std::to_string(provisional_light_preview) +
                " satisfying=" + std::to_string(satisfying) + " dirty=" +
                std::to_string(
                    MeshService->IsChunkMeshDirty(chunk_data.coord)) +
                " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
                std::to_string(dirty_queue_index) + "/" +
                std::to_string(dirty_queue_size) + " dirty_age_frames=" +
                std::to_string(dirty_queue_age_frames) + " mesh_inflight=" +
                std::to_string(
                    MeshService->HasInflightMeshBuild(chunk_data.coord)) +
                " raa_pending=" +
                std::to_string(
                    MeshService->IsRemeshAfterApplyPending(chunk_data.coord)) +
                " active_source_revision=" +
                std::to_string(
                    MeshService->GetCache().GetInflightSourceRevision(
                        chunk_data.coord)) +
                " scheduled_this_frame=" +
                std::to_string(MeshService->GetCache().WasScheduledThisFrame(
                    chunk_data.coord)) +
                " gpu_pending=" +
                std::to_string(
                    MeshService->IsPendingGpuApply(chunk_data.coord)) +
                " pending_light=" +
                std::to_string(IsPendingLightBeforeMesh(column)) +
                " relight_queued=" + std::to_string(queued) +
                " queue=" + std::to_string(queue_info.keyed) + ":" +
                std::to_string(queue_info.queue_index) + "/" +
                std::to_string(queue_info.queue_size) + ":" +
                std::to_string(queue_info.min_world_y) + ":" +
                std::to_string(queue_info.max_world_y) + " async_inflight=" +
                std::to_string(IsAsyncRelightColumnInFlight(column)) +
                " first_mesh_ticket=" + std::to_string(first_mesh) +
                " relight_flow_ticket=" + std::to_string(relight_flow) +
                " repair_ticket=" + std::to_string(has_repair_ticket) +
                " defer_until_lit=" +
                std::to_string(MeshService->GetCache().IsDeferMeshUntilLit(
                    chunk_data.coord)));
      }
    }
    const auto install_t1 = std::chrono::high_resolution_clock::now();
    PhysicsTelemetryData.RelightApplyInstallMs +=
        std::chrono::duration<double, std::milli>(install_t1 - light_t1)
            .count();
    ++PhysicsTelemetryData.RelightApplyN;
    if (result.finalize_pending_gate)
    {
      ++PhysicsTelemetryData.RelightApplyFinalN;
    }
    else
    {
      ++PhysicsTelemetryData.RelightApplyPartialN;
    }
    if (audit_relight)
    {
      int ownerless_mesh_repair_owned_n = 0;
      if (MeshService)
      {
        for (const glm::ivec3 &coord : ownerless_first_mesh_coords)
        {
          if (HasMeshOrFirstMeshOwner(coord))
          {
            ++ownerless_mesh_repair_owned_n;
          }
        }
      }
      CubatariumLogInfo(
          "RelightAudit",
          "apply job=" + std::to_string(result.job_id) + " source_count=" +
              std::to_string(sources.size()) +
              " chunks=" + std::to_string(result.chunks.size()) + " changed=" +
              std::to_string(light_changes.changed_coords.size()) +
              " stale_mesh=" + std::to_string(stale_mesh_coords.size()) +
              " unsatisfied_solid=" +
              std::to_string(audit_unsatisfied_solid_n) + " ownerless_solid=" +
              std::to_string(audit_ownerless_solid_n) + " first_mesh_repair=" +
              std::to_string(ownerless_first_mesh_coords.size()) + ":" +
              std::to_string(ownerless_mesh_repair_owned_n) +
              " force_unchanged=" + std::to_string(force_unchanged_relit) +
              " finalize=" + std::to_string(result.finalize_pending_gate) +
              " draw_gate=" + std::to_string(result.visible_draw_gate_repair) +
              " submit_epoch=" + std::to_string(result.submitEpoch));
    }
    // Ensure inflight tracking clears even when MarkRelit only remeshed
    // neighbors (primary already erased inside MarkRelit).
    for (const glm::ivec2 &g : primary_grounds)
    {
      ReleaseInactiveAsyncRelightColumn(g);
    }
    if (priority_mesh && !defer_side_iter && !consume_mode)
    {
      PlayerRelightMeshBurstFrames = 3;
    }
    if (enqueue_background_frontier && result.frontier_unfinished &&
        Persistence && !defer_side_iter && !consume_mode)
    {
      for (const glm::ivec3 &pos : sources)
      {
        Persistence->TryEnqueueTerrainColumnRelight(
            *this, pos.x, pos.z, /*priority=*/false,
            ProceduralTemplate.MinHeight, /*max_y=*/-1);
      }
    }
    ReturnedRelightResult.reset();
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - t0)
            .count();
    if (ShouldStopRelightApplySlice(
            elapsed_ms, applied, slice_ms, enter_pass, throughput_mode,
            earned_cap, unit_ms_prev, vb_stalled_n, light_unit_ms_prev,
            install_unit_ms_prev, ready_at_start,
            PhysicsTelemetryData.RelightFifoN, fifo_soft_cap,
            PhysicsTelemetryData.PendingLightN))
    {
      stopped_by_cap = applied >= earned_cap;
      stopped_by_time = elapsed_ms >= slice_ms && !stopped_by_cap;
      break;
    }
  }
  const auto t1 = std::chrono::high_resolution_clock::now();
  if (applied > 0 || AsyncRelight->HasPendingWork())
  {
    PhysicsTelemetryData.FullRelightMs =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
  }
  const double frame_unit_ms =
      applied > 0
          ? PhysicsTelemetryData.FullRelightMs / static_cast<double>(applied)
          : unit_ms_prev;
  PhysicsTelemetryData.ApplyBinding = static_cast<int>(ClassifyApplyBinding(
      applied, ready_at_start, stopped_by_time, stopped_by_cap, frame_unit_ms,
      slice_ms, earned_cap));
  if (applied > 0)
  {
    const double sample = RelightApplyCapUnitMs(
        frame_unit_ms,
        PhysicsTelemetryData.RelightApplyLightMs / static_cast<double>(applied),
        PhysicsTelemetryData.RelightApplyInstallMs /
            static_cast<double>(applied));
    PhysicsTelemetryData.RelightCapUnitEma =
        RelightSmoothCapUnitMs(PhysicsTelemetryData.RelightCapUnitEma, sample);
  }
  PhysicsTelemetryData.AsyncRelightInflight =
      static_cast<uint64_t>(AsyncRelight->GetInFlightCount());
  PhysicsTelemetryData.MarkRelitToFmDirtyN =
      PhysicsTelemetryData.FmDirtyEnqueueFromMarkRelitN;
  if (applied > 0 && vb_focus_n >= 20 &&
      (PhysicsTelemetryData.GpuFinishN > 0 ||
       PhysicsTelemetryData.MarkRelitToFmDirtyN > 0 ||
       PhysicsTelemetryData.MarkRelitChainProgressFrames > 0))
  {
    PhysicsTelemetryData.PostRelightApplyMeshDrainFloor = 14;
  }
  if (PhysicsTelemetryData.MarkRelitToFmDirtyN > 0 &&
      PhysicsTelemetryData.MissCompletionStuckFrames > 30)
  {
    PhysicsTelemetryData.PostRelightApplyMeshDrainFloor =
        std::max(PhysicsTelemetryData.PostRelightApplyMeshDrainFloor, 14);
  }
  PhysicsTelemetryData.RelightDiscardedLate =
      AsyncRelight->GetDiscardedLateCount();
  AsyncRelight->TransferDiscardedJobs(DeferredRelightRetries);
  return applied;
}

void UWorld::DrainAsyncRelightResults()
{
  DrainAsyncRelightResults(4, true, true);
}

bool UWorld::HasPendingAsyncRelightWork() const
{
  // Flat mode does not wait for full-light obligations. Keep them deferred so
  // a later return to Full can recapture their exact AIR/sample targets.
  return ((!LightingPipeline || LightingPipeline->RequiresLitGate()) &&
          (ReturnedRelightResult || !DeferredRelightRetries.Empty())) ||
         (AsyncRelight && AsyncRelight->HasPendingWork());
}

int UWorld::GetAsyncRelightInFlightCount() const
{
  return AsyncRelight ? AsyncRelight->GetInFlightCount() : 0;
}

size_t UWorld::GetRelightCompletedSize() const
{
  return AsyncRelight ? AsyncRelight->GetCompletedSize() : 0;
}

size_t UWorld::GetRelightCompletedCapacity() const
{
  return AsyncRelight ? AsyncRelight->GetCompletedCapacity() : 0;
}

uint64_t UWorld::GetRelightCompletedDiscardedOverflow() const
{
  return AsyncRelight ? AsyncRelight->GetCompletedDiscardedOverflow() : 0;
}

void UWorld::SetRelightCompletedCapacity(size_t cap)
{
  EnsureAsyncRelightBuilder();
  if (AsyncRelight)
  {
    const auto slots = cap > 0 ? cap : static_cast<size_t>(AsyncRelight->GetMaxPipelineDepth());
    AsyncRelight->SetCompletedCapacity(slots);
  }
}

bool UWorld::IsAsyncRelightColumnInFlight(glm::ivec2 ground_xz) const
{
  if (ReturnedRelightResult && !ApplyingReturnedRelight &&
      (!LightingPipeline || LightingPipeline->RequiresLitGate()))
  {
    const auto &request = ReturnedRelightResult->retry_spec;
    if (request.column_center_only && !request.block_positions.empty())
    {
      const auto center = UChunkManager::WorldToChunk(request.block_positions.front());
      if (glm::ivec2(center.x, center.z) == ground_xz)
        return true;
    }
  }
  const auto it = AsyncRelightColumnsInFlight.find(ground_xz);
  return it != AsyncRelightColumnsInFlight.end() && AsyncRelight &&
         AsyncRelight->HasInFlightJob(it->second);
}

void UWorld::ReleaseInactiveAsyncRelightColumn(glm::ivec2 column)
{
  if (!IsAsyncRelightColumnInFlight(column))
    AsyncRelightColumnsInFlight.erase(column);
}

bool UWorld::IsTerrainColumnRelightQueued(glm::ivec2 ground_xz) const
{
  return Persistence &&
         Persistence->IsTerrainColumnRelightQueued(ground_xz * CHUNK_SIZE);
}

void UWorld::PopulateRendererRelightQueueTrace(
    glm::ivec2 chunk_column, VisualBlackTraceRecord &trace) const
{
  if (Persistence)
  {
    const glm::ivec2 block_key = chunk_column * CHUNK_SIZE;
    const auto queue = Persistence->GetTerrainColumnRelightQueueInfo(block_key);
    trace.relight_queue_kind =
        queue.deferred_visible && !queue.keyed
            ? 6
            : (queue.deferred_far && !queue.keyed
                   ? 7
                   : (!queue.keyed
                          ? 0
                          : (!queue.in_deque ? 3 : (queue.priority ? 1 : 2))));
    trace.relight_y_band_defined = queue.y_band_defined ? 1 : 0;
    trace.relight_queue_index = queue.queue_index;
    trace.relight_queue_size = queue.queue_size;
    trace.relight_band_min_y = queue.min_world_y;
    trace.relight_band_max_y = queue.max_world_y;
  }
  const auto &flow = GetColumnFlowExecutor().Scheduler();
  trace.column_flow_ticket_flags =
      (flow.Contains(chunk_column, ColumnWorkKind::RelightThenMesh) ? 1u << 0
                                                                    : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::FirstMesh) ? 1u << 1 : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::RemeshSeam) ? 1u << 2 : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::PromoteRelight) ? 1u << 3
                                                                   : 0u);
}

void UWorld::ReconcileAsyncRelightColumnInFlight()
{
  for (auto it = AsyncRelightColumnsInFlight.begin();
       it != AsyncRelightColumnsInFlight.end();)
  {
    if (!AsyncRelight || !AsyncRelight->HasInFlightJob(it->second))
      it = AsyncRelightColumnsInFlight.erase(it);
    else
      ++it;
  }
}

uint64_t UWorld::GetRelightDiscardedLateCount() const
{
  return AsyncRelight ? AsyncRelight->GetDiscardedLateCount() : 0;
}

uint64_t UWorld::GetMeshDiscardedLateCount() const
{
  return MeshService ? MeshService->GetMeshDiscardedLateCount() : 0;
}

uint64_t UWorld::GetMeshDiscardedLateEpochCount() const
{
  return MeshService ? MeshService->GetMeshDiscardedLateEpochCount() : 0;
}

uint64_t UWorld::GetMeshDiscardedLateJobMismatchCount() const
{
  return MeshService ? MeshService->GetMeshDiscardedLateJobMismatchCount() : 0;
}

bool UWorld::HasPersistedTerrainOnDisk(const std::string &world_folder_path)
{
  return UWorldPersistence::HasPersistedTerrainOnDisk(world_folder_path);
}

UChunkStorageService &UWorld::GetChunkStorage()
{
  return Persistence->GetChunkStorage();
}

const UChunkStorageService &UWorld::GetChunkStorage() const
{
  return Persistence->GetChunkStorage();
}

const std::string &UWorld::GetWorldFolderPath() const
{
  return Persistence->GetWorldFolderPath();
}

void UWorld::SetWorldFolderPath(const std::string &path)
{
  Persistence->SetWorldFolderPath(path);
}

void UWorld::GenerateUsers()
{
  AddUser("Username");
  ApplySpawnToCamera();
}

std::string UWorld::GetWorldName() const { return WorldName; }

void UWorld::SetWorldName(const std::string &value) { WorldName = value; }

glm::vec3 UWorld::GetSpawnPoint() const { return SpawnPoint; }

glm::ivec3 UWorld::GetEnterWarmupFocusBlock() const
{
  // A saved world may be resumed far from its original spawn point. The enter
  // gate must prepare the user's actual view before the first in-game frame;
  // otherwise the spawn ring is warmed while the restored camera looks into a
  // column that has not yet been loaded or generated.
  if (const auto user = GetCurrentUser())
  {
    return WorldPosToBlock(user->GetPosition());
  }
  if (!CurrentUserName.empty())
  {
    if (const auto user = const_cast<UWorld *>(this)->GetUser(CurrentUserName))
    {
      return WorldPosToBlock(user->GetPosition());
    }
  }
  for (const auto &entry : Users)
  {
    if (entry.second)
    {
      return WorldPosToBlock(entry.second->GetPosition());
    }
  }
  return WorldPosToBlock(SpawnPoint);
}

bool UWorld::UsesEnterWarmupFocus() const
{
  if (EnterLitGateActive)
  {
    return true;
  }
  if (CoopSession && CoopSession->IsEnterVisualWarmupActive())
  {
    return true;
  }
  return false;
}

glm::ivec3 UWorld::GetPreferredLoadFocusBlock() const
{
  if (UsesEnterWarmupFocus())
  {
    return GetEnterWarmupFocusBlock();
  }
  if (auto user = GetCurrentUser())
  {
    return WorldPosToBlock(user->GetPosition());
  }
  if (!CurrentUserName.empty())
  {
    if (auto user = const_cast<UWorld *>(this)->GetUser(CurrentUserName))
    {
      return WorldPosToBlock(user->GetPosition());
    }
  }
  for (const auto &entry : Users)
  {
    if (entry.second)
    {
      return WorldPosToBlock(entry.second->GetPosition());
    }
  }
  return WorldPosToBlock(SpawnPoint);
}

void UWorld::SetSpawnPoint(glm::vec3 value) { SpawnPoint = value; }

void UWorld::SetTerrainParams(uint32_t Seed, const std::string &terrainType)
{
  WorldSeed = Seed;
  TerrainType = terrainType;
  ProceduralSettings settings;
  settings.Seed = Seed;
  settings.Generator = ProceduralGeneratorFromString(terrainType);
  ResolveProceduralDefaults(settings);
  ApplyGeneratorTierDefaults(settings);
  SetProceduralSettings(settings);
  if (BlockRegistry)
  {
    Streaming->EnsureStreamer(BlockWorld, *BlockRegistry, WorldSeed,
                              ProceduralTemplate);
  }
}

void UWorld::SetProceduralSettings(const ProceduralSettings &settings,
                                   bool rebuildPipeline)
{
  CachedWeatherBiomeSampleValid = false;
  WeatherBiomeSampleCache.clear();
  ProceduralTemplate = settings;
  BlockWorld.SetVerticalProfile(settings.GetVerticalProfile());
  WorldSeed = settings.Seed;
  TerrainType = ProceduralGeneratorToString(settings.Generator);
  MaxLoadOpsPerFrame = settings.MaxLoadOpsPerFrame;
  MaxUnloadOpsPerFrame = settings.MaxUnloadOpsPerFrame;
  if (BlockRegistry)
  {
    Streaming->EnsureStreamer(BlockWorld, *BlockRegistry, WorldSeed,
                              ProceduralTemplate);
  }
  if (rebuildPipeline)
  {
    RebuildWorldGenPipeline();
  }
}

void UWorld::SetWorldGenSets(const WorldGenSets &sets)
{
  WorldGenInputs.AssignCopy(sets);
  RebuildResolvedObjectFeatures();
  RebuildWorldGenPipeline();
}

void UWorld::SaveWorldGenSetsToDisk()
{
  if (GetWorldFolderPath().empty())
  {
    return;
  }
  Persistence->SaveWorldData(*this, GetWorldFolderPath() + "/world_data.json");
}

void UWorld::RebuildResolvedObjectFeatures()
{
  if (UObjectFeatureConfigStorage::IsLoaded())
  {
    const ObjectFeatureConfig &global = UObjectFeatureConfigStorage::Get();
    WorldGenInputs.UpgradeSettings(global,ProceduralTemplate.WorldGenProfileVersion);
    WorldGenInputs.RebuildResolved(global,ProceduralTemplate.WorldGenProfileVersion);
  }
}

void UWorld::RebuildWorldGenPipeline()
{
  if (!BlockRegistry)
  {
    WorldGen.reset();
    return;
  }
  RebuildResolvedObjectFeatures();
  RebuildWorldGenPipelineFromResolvedSources();
}

void UWorld::RebuildWorldGenPipelineFromResolvedSources()
{
  WorldGenContext ctx{BlockWorld, *BlockRegistry, ProceduralTemplate,
                      ObjectLibrary};
  ctx.WorldgenOwnerPackId = WorldgenOwnerPackId;
  const auto &resolved=GetResolvedObjectFeatures();
  if (!resolved.Vegetation.empty() ||
      !resolved.GroundCover.empty() ||
      !resolved.Decoration.empty() ||
      !resolved.Structures.empty())
  {
    ctx.ObjectFeatures = &resolved;
  }
  ctx.OnColumnMeshDirty = WorldColumnMeshDirtyCallback{this};
  WorldGen = UProceduralWorldGenFactory::Create(ctx);
}

void UWorld::SetRenderDistanceChunks(int distance)
{
  RenderDistanceChunks = distance;
  EffectiveRenderDistance = distance;
  if (Streaming->HasStreamer())
  {
    Streaming->SetRenderDistance(distance);
  }
  MeshService->SetRenderDistanceChunks(distance);
}

void UWorld::SetChunkWriteFormat(ChunkWriteFormat format)
{
  Persistence->SetChunkWriteFormat(format);
}

ChunkWriteFormat UWorld::GetChunkWriteFormat() const
{
  return Persistence->GetChunkWriteFormat();
}

void UWorld::InitStreamerCallbacks()
{
  Streaming->InitStreamerCallbacks(*this);
}

void UWorld::SubscribeChunkPopulationInvalidation()
{
  BlockWorld.GetChunkManager().OnChunkBecameNonAir = WorldPopulationInvalidationCallback{this};
}

void UWorld::DrainChunkPopulationInvalidations()
{
  if (!MeshService)
  {
    return;
  }
  const auto became = ChunkPopulationPending_.DrainUpTo(512);
  for (const glm::ivec3 &coord : became)
  {
    for (const glm::ivec3 &delta :
         {glm::ivec3(1, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(0, 1, 0),
          glm::ivec3(0, -1, 0), glm::ivec3(0, 0, 1), glm::ivec3(0, 0, -1)})
    {
      const auto neighbor = OffsetChunkForRepair(coord, delta);
      if (neighbor && BlockWorld.GetChunkManager().HasChunk(*neighbor))
      {
        MeshService->QueueMeshDependencyInvalidation(
            *neighbor, MeshRevisionBumpReason::NeighborBecamePopulated);
      }
    }
  }
}

void UWorld::TickAsyncChunkSystems()
{
  DrainChunkPopulationInvalidations();
  if (CoopSession && CoopSession->Active && CoopSession->BlocksStreamingTick())
  {
    return;
  }
  (void)DrainPendingBlockEmissionRefresh();
  const int pending_bg =
      Persistence ? Persistence->GetPendingTerrainColumnRelightCount() : 0;
  const int drain_budget_base =
      ColumnStreamingDriver::BaseApply(pending_bg, GetAsyncRelightInFlightCount());
  const glm::ivec3 focus_ground =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  const int focus_radius = GetStreamingFocusRadius();
  const bool near_pending_light = HasPendingLightBeforeMeshNear(
      glm::ivec3(focus_ground.x, 0, focus_ground.z), focus_radius);
  const bool underfeet_pending_light = HasPendingLightBeforeMeshNear(
      glm::ivec3(focus_ground.x, 0, focus_ground.z),
      /*radius=*/1);
  // Near awaiting first light: apply results faster so mesh gate clears.
  // Underfeet: even more aggressive — empty feet at high FPS was
  // relight_drain≈0. Apply-result budget (cheap) — not Capture count. Keep
  // moderate so MarkRelit cannot flood Dirty in one frame after a Capture hitch
  // (manual 220018).
  int drain_budget =
      near_pending_light ? std::max(drain_budget_base, 8) : drain_budget_base;
  if (underfeet_pending_light)
  {
    drain_budget = std::max(drain_budget, 12);
  }
  const int pending_light_focus_n = CountPendingLightBeforeMeshNear(
      glm::ivec3(focus_ground.x, 0, focus_ground.z), focus_radius);
  if (pending_light_focus_n > 30)
  {
    drain_budget = std::max(drain_budget, 16);
  }
  else if (pending_light_focus_n > 15)
  {
    drain_budget = std::max(drain_budget, 12);
  }
  else if (pending_light_focus_n > 8)
  {
    drain_budget = std::max(drain_budget, 10);
  }
  else if (pending_light_focus_n > 0)
  {
    drain_budget = std::max(drain_budget, 8);
  }
  const bool moving =
      LastMovementSpeed > ProceduralTemplate.MovementPrefetchThreshold;
  const int vb_no_ticket_n = PhysicsTelemetryData.VisibleBlackNoTicketN;
  if (vb_no_ticket_n > 20)
  {
    drain_budget = std::max(drain_budget, moving ? 10 : 14);
  }
  else if (vb_no_ticket_n > 8)
  {
    drain_budget = std::max(drain_budget, moving ? 8 : 10);
  }
  else if (vb_no_ticket_n > 0)
  {
    drain_budget = std::max(drain_budget, moving ? 6 : 8);
  }
  const int vb_focus_n = PhysicsTelemetryData.VisibleBlackFocusN;
  if (vb_focus_n > 60)
  {
    drain_budget = std::max(drain_budget, moving ? 10 : 12);
  }
  else if (vb_focus_n > 45)
  {
    // FZ2.2-C4a: idle VB steady debt — faster Apply drain.
    drain_budget = std::max(drain_budget, moving ? 10 : 16);
  }
  else if (vb_focus_n > 40)
  {
    drain_budget = std::max(drain_budget, moving ? 8 : 10);
  }
  // FZ2.4-P0b: standing plateau — raise Apply drain when nt=0 but PL/VB debt.
  if (ShouldSuppressPendingLightNote(vb_no_ticket_n, pending_light_focus_n,
                                     vb_focus_n))
  {
    drain_budget = std::max(drain_budget, moving ? 12 : ColumnStreamingDriver::TickApply);
    ++PhysicsTelemetryData.RelightApplyPlateauBoostN;
  }
  // RateMatch R0 / lit-drain: high-PL cruise floors Apply at 4 when PL≥16
  // (thresh was >30; vb≤50 gate removed so mid LitDrawable PL debt still
  // drains).
  const bool high_pl_cruise =
      ShouldUseHighPlCruiseApplyFloor(moving, pending_light_focus_n);
  const int ready_for_floor =
      AsyncRelight ? static_cast<int>(AsyncRelight->GetCompletedSize()) : 0;
  drain_budget = CruiseRelightApplyBudget(
      moving, PhysicsTelemetryData.RelightApplyMsPrev, drain_budget,
      PhysicsTelemetryData.RelightFifoPinDropNPrev == 0,
      near_pending_light || underfeet_pending_light,
      PhysicsTelemetryData.RelightApplyNPrev);
  if (high_pl_cruise && ShouldRaiseApplyBudgetOnlyWhenReady(ready_for_floor) &&
      !ShouldKillProducerBoostOnSimHot(PhysicsTelemetryData.SimMsPrev))
  {
    drain_budget = std::max(drain_budget, HighPlCruiseApplyFloorN());
  }
  {
    const double apply_unit_prev =
        PhysicsTelemetryData.RelightApplyNPrev > 0
            ? (PhysicsTelemetryData.RelightApplyMsPrev /
               static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
            : PhysicsTelemetryData.RelightApplyMsPrev;
    const double light_unit_prev =
        PhysicsTelemetryData.RelightApplyNPrev > 0 &&
                PhysicsTelemetryData.RelightApplyLightMsPrev > 0.0
            ? (PhysicsTelemetryData.RelightApplyLightMsPrev /
               static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
            : 0.0;
    const double install_unit_prev =
        PhysicsTelemetryData.RelightApplyNPrev > 0 &&
                PhysicsTelemetryData.RelightApplyInstallMsPrev > 0.0
            ? (PhysicsTelemetryData.RelightApplyInstallMsPrev /
               static_cast<double>(PhysicsTelemetryData.RelightApplyNPrev))
            : 0.0;
    drain_budget = ClampCruiseDrainToReadyCheap(
        drain_budget, ready_for_floor,
        RelightApplyCapUnitMs(apply_unit_prev, light_unit_prev,
                              install_unit_prev));
  }
  // Give near first-light columns priority in the apply stage.
  const bool priority_mesh = near_pending_light ||
                             underfeet_pending_light ||
                             (MeshService && MeshService->GetDirtyCount() < 48);
  const auto relight_t0 = std::chrono::high_resolution_clock::now();
  const int applied =
      DrainAsyncRelightResults(drain_budget, priority_mesh, true);
  const double apply_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - relight_t0)
          .count();
  PhysicsTelemetryData.RelightApplyMs += apply_ms;
  PhysicsTelemetryData.RelightDrainMs += apply_ms;
  if (applied > 0)
  {
    const double dt =
        WallFrameDeltaSec > 0.0 ? WallFrameDeltaSec : (1.0 / 60.0);
    PhysicsTelemetryData.RelightCompletedPerSec = applied / dt;
  }
  else
  {
    PhysicsTelemetryData.RelightCompletedPerSec = 0.0;
  }
  Streaming->TickAsyncChunkSystems(*this);
}

void UWorld::TickMeshEmerge()
{
  if (!BlockRegistry)
  {
    return;
  }
  UFrameStageWatchdog::Scope stage("streaming.world_tick_mesh_emerge");
  {
    UFrameStageWatchdog::Scope tick_stage("streaming.world_streaming_tick");
    Streaming->TickMeshEmerge(*this);
  }
  const auto player_burst_t0 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope burst_stage(
        "streaming.player_relight_mesh_burst");
    TickPlayerRelightMeshBurst();
  }
  PhysicsTelemetryData.MeshEmergePlayerRelightBurstMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - player_burst_t0)
          .count();
}

void UWorld::RefreshStreamerSettings()
{
  Streaming->RefreshStreamerSettings(ProceduralTemplate, MaxLoadOpsPerFrame,
                                     MaxUnloadOpsPerFrame);
}

void UWorld::SetStreamingEnabled(bool enabled)
{
  Streaming->SetStreamingEnabled(enabled);
}

bool UWorld::IsStreamingEnabled() const
{
  return Streaming->IsStreamingEnabled();
}

void UWorld::LoadInitialStreamingChunks()
{
  Persistence->LoadInitialTerrainColumns(*this, SpawnPoint,
                                         RenderDistanceChunks);
  CachedBlockCount = BlockWorld.CountNonAir();
  InitialMeshIntake::Enqueue(BlockWorld.GetChunkManager(),*MeshService);
}

void UWorld::GenerateWorldBlocks()
{
  if (!BlockRegistry)
  {
    return;
  }
  if (HasPersistedSave || LoadedFromChunkSave)
  {
    std::cerr << "GenerateWorldBlocks: skipped (persisted world on disk)"
              << std::endl;
    return;
  }
  if (!WorldGen)
  {
    RebuildWorldGenPipeline();
  }
  if (!WorldGen)
  {
    return;
  }

  const int patchRadiusBlocks = std::max(1, RenderDistanceChunks) * CHUNK_SIZE;
  if (IsStreamingEnabled())
  {
    WorldGen->GenerateSpawnPatch(0, 0, patchRadiusBlocks);
  }
  else
  {
    WorldGen->GenerateFullPatch(0, 0, patchRadiusBlocks);
  }
  if (BlockRegistry)
  {
    SpawnPoint =
        WorldGen->ResolvePlayerSpawnPosition(BlockWorld, *BlockRegistry);
  }
  else
  {
    SpawnPoint = WorldGen->DefaultSpawnPosition(0, 0);
  }

  RebuildBlockMesh();
}

void UWorld::SetBlockDefinitionStorage(
    std::shared_ptr<UBlockDefinitionStorage> definitions)
{
  BlockDefinitions = std::move(definitions);
  if (BlockRegistry)
  {
    BlockRegistry->SetDefinitions(BlockDefinitions);
  }
  else if (TextureCubeInstance)
  {
    BlockRegistry =
        std::make_unique<UBlockRegistry>(TextureCubeInstance, BlockDefinitions);
    if (BlockMergeRegistry)
    {
      BlockRegistry->SetMergeRegistry(BlockMergeRegistry);
    }
    Collision.SetBlockRegistry(BlockRegistry.get());
  }
}

void UWorld::SetBlockMergeRegistry(
    std::shared_ptr<UBlockMergeRegistry> merge_registry)
{
  BlockMergeRegistry = std::move(merge_registry);
  if (BlockRegistry)
  {
    BlockRegistry->SetMergeRegistry(BlockMergeRegistry);
  }
}

void UWorld::OnBlockRegistryChanged()
{
  RefreshBlockRegistry();
  RebuildWorldGenPipeline();
  RebuildBlockMesh();
  if (OnBlockRegistryChangedCallback)
  {
    OnBlockRegistryChangedCallback();
  }
}

void UWorld::OnBlockRegistryEmissionChanged(const BlockEmissionPublication &publication) noexcept
{
  if (publication.Status != BlockEmissionPublicationStatus::Published || !BlockDefinitions ||
      publication.CurrentCatalog != BlockDefinitions->GetCatalogSnapshot() ||
      !SameGeometryCatalog(publication.PreviousCatalog, publication.CurrentCatalog))
    return;
  // No allocation follows publication before its executable retry owner exists.
  // New scalar updates coalesce onto current full authority; no emitter history
  // or old catalog is retained here. Full certificates reject their old catalog.
  BlockEmissionRefreshPending = true;
  BlockEmissionRefreshCursor.reset();
  BlockEmissionRefreshSweepStarted = false;
  BlockEmissionRefreshSweepUnsettled = false;
  InvalidateChunkSliceRenderReadyMemo();
}

bool UWorld::DrainPendingBlockEmissionRefresh() noexcept
try
{
  if (!BlockEmissionRefreshPending) return true;
  if (DrainingBlockEmissionRefresh || LightingRelightDeferred || !MeshService || !BlockRegistry)
    return false;
  DrainingBlockEmissionRefresh = true;
  struct Guard { bool &value; ~Guard() { value = false; } } guard{DrainingBlockEmissionRefresh};
  const auto catalog = BlockRegistry->GetDefinitionsCatalogSnapshot();
  if (!catalog) return false;
  const bool needs_light = RequiresLightingLitGate();
  auto &chunks = BlockWorld.GetChunkManager();
  if (!BlockEmissionRefreshSweepStarted)
  {
    BlockEmissionRefreshGeometryRevision = chunks.GetGeometryInputRevision();
    BlockEmissionRefreshSweepStarted = true;
    BlockEmissionRefreshSweepUnsettled = false;
  }
  SceneLightRefresh refresh;
  refresh.BeginFrame(MeshService->GetCache().GetCaptureStore().WorldEpoch(), 1);
  const bool physical = MeshService->GetCache().GetCaptureStore().LightInputsPolicy() ==
                        MeshLightInputs::PhysicalField;
  const bool wrapped = chunks.VisitResidentChunks(
      BlockEmissionRefreshCursor, SceneLightRefresh::DefaultMaxAttempts,
      [&](const UChunk &chunk)
      {
        const auto coord = chunk.GetCoord();
        if (!needs_light)
        {
          // Flat/legacy keeps its catalog dependency. Admit each resident
          // rebuild before retiring this bounded sweep; never clear the cache
          // and drop its successor work.
          MeshService->MarkDirtyPriority(coord);
          return;
        }
        (void)refresh.Refresh(BlockWorld, *BlockRegistry, coord);
        if (catalog != BlockRegistry->GetDefinitionsCatalogSnapshot() ||
            !BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog))
        {
          BlockEmissionRefreshSweepUnsettled = true;
          GetRenderDemandStore().RequestLightSample(
              coord, MeshService->GetCache().GetCaptureStore().WorldEpoch(), StreamingFrameEpoch, 8);
          return;
        }
        NoteChunkSliceLightCalculationSettled(coord);
        if (physical)
        {
          // A refusal keeps the same world-owned sweep alive. Existing cache
          // refresh owns atlas/binding delivery without creating geometry debt.
          if (!MeshService->GetCache().RequestPublishedLightRefresh(BlockWorld, *BlockRegistry, coord) &&
              MeshService->GetCache().HasDrawableGreedyMesh(coord))
            BlockEmissionRefreshSweepUnsettled = true;
        }
        else
          MeshService->MarkDirtyPriority(coord);
      });
  InvalidateChunkSliceRenderReadyMemo();
  if (catalog != BlockRegistry->GetDefinitionsCatalogSnapshot())
  {
    BlockEmissionRefreshCursor.reset();
    BlockEmissionRefreshSweepStarted = false;
    return false;
  }
  if (wrapped)
  {
    const bool complete = !BlockEmissionRefreshSweepUnsettled &&
        BlockEmissionRefreshGeometryRevision == chunks.GetGeometryInputRevision();
    BlockEmissionRefreshSweepStarted = false;
    if (complete) BlockEmissionRefreshPending = false;
  }
  return !BlockEmissionRefreshPending;
}
catch (...)
{
  // Publication has already committed. The inline owner survives allocation
  // or admission refusal and the ordinary world tick retries current authority.
  return false;
}

void UWorld::OnBlockRegistryRuntimeOverlayChanged(
    const RuntimeOverlayFlushResult *flush)
{
  RefreshBlockRegistry();
  RebuildWorldGenPipeline();
  std::vector<BlockId> affected_ids;
  if (flush)
  {
    affected_ids = flush->RemovedBlockIds;
    affected_ids.reserve(affected_ids.size() +
                         flush->PatchedDescriptors.size());
    for (const MergedCubeDesc &desc : flush->PatchedDescriptors)
    {
      affected_ids.push_back(desc.Id);
    }
  }
  WorldMeshDirtyPolicy::MarkRuntimeOverlayMeshDirty(*this, BlockWorld,
                                                    *MeshService, affected_ids);
  if (OnBlockRegistryChangedCallback)
  {
    OnBlockRegistryChangedCallback();
  }
}

void UWorld::OnCreatureCatalogChanged()
{
  ReloadAllCreatureVisuals();
  if (OnCreatureCatalogChangedCallback)
  {
    OnCreatureCatalogChangedCallback();
  }
}

void UWorld::ReloadAllCreatureVisuals()
{
  Environment.ReloadAllCreatureVisuals();
}

void UWorld::WaitForPendingMeshJobs() { MeshService->WaitForAsyncMeshIdle(); }

void UWorld::WaitForPendingRelightJobs()
{
  if (AsyncRelight)
  {
    AsyncRelight->WaitIdle();
  }
}

bool UWorld::WaitForPendingRelightJobsFor(
    const std::chrono::milliseconds timeout)
{
  if (!AsyncRelight)
  {
    return true;
  }
  if (timeout.count() <= 0)
  {
    // Cancel-only / zero-budget: never block unboundedly on WaitIdle().
    return !AsyncRelight->HasPendingWork();
  }
  return AsyncRelight->WaitIdleFor(timeout);
}

void UWorld::CancelAsyncRelightWork()
{
  if (!AsyncRelight)
  {
    return;
  }
  AsyncRelight->CancelPending();
  AsyncRelightColumnsInFlight.clear();
  // Preserve exact requests without starting workers during quiesce.
  AsyncRelight->TransferDiscardedJobs(DeferredRelightRetries);
  AsyncRelight->TransferOverflowJobs(DeferredRelightRetries);
}

void UWorld::QuiesceBackgroundWork(
    const std::chrono::milliseconds async_timeout)
{
  DeferredRelightRetries.Suspend();
  if (BackgroundQuiesceFinished)
  {
    return;
  }
  AllowProceduralFill = false;
  if (Streaming)
  {
    Streaming->QuiesceBackgroundWork(*this, async_timeout);
  }
  CancelAsyncRelightWork();
  if (MeshService)
  {
    MeshService->CancelAsyncInFlightKeepDirty();
  }
  (void)WaitForPendingRelightJobsFor(async_timeout);
  if (MeshService)
  {
    (void)MeshService->WaitForAsyncMeshIdleFor(async_timeout);
  }
  BackgroundQuiesceFinished = true;
}

bool UWorld::TryFinalizeShutdownAfterQuiesce()
{
  if (!BackgroundQuiesceFinished)
    return false;
  auto *scheduler = Streaming ? Streaming->GetChunkScheduler() : nullptr;
  if (scheduler && !scheduler->WaitForWorkersIdle(std::chrono::milliseconds(0)))
    return false;
  PrepareForShutdown();
  return true;
}

void UWorld::PrepareForShutdownFast(FastGenerationExitObservation *observation)
{
  // Harness / flight-sim: skip Quiesce waits entirely — cancel + abandon only.
  if (ShutdownPrepared)
  {
    return;
  }
  ShutdownPrepared = true;
  if (Persistence)
  {
    Persistence->TraceAsyncChunkIoShutdownState();
  }
  if (CoopSession && CoopSession->Active)
  {
    CoopSession->Cancel();
  }
  AllowProceduralFill = false;
  if (Streaming && Streaming->HasStreamer())
  {
    Streaming->GetStreamer()->SetEnabled(false);
  }
  if (BlockPhysicsService)
  {
    BlockPhysicsService->ClearFluidQueue();
  }
  CancelAsyncRelightWork();
  if (Streaming)
  {
    Streaming->AbandonWorkersForProcessExit(std::chrono::milliseconds(0), observation);
  }
  if (MeshService)
  {
    MeshService->CancelAsyncMeshWork();
    (void)MeshService->WaitForAsyncMeshIdleFor(std::chrono::milliseconds(50));
    MeshService->CancelAsyncMeshWork();
  }
  BackgroundQuiesceFinished = true;
  std::cerr << "[Shutdown] PrepareForShutdownFast: done (no join waits)"
            << std::endl;
}

void UWorld::PrepareForShutdown()
{
  if (ShutdownPrepared)
  {
    return;
  }
  ShutdownPrepared = true;
  if (CoopSession && CoopSession->Active)
  {
    CoopSession->Cancel();
  }

  using clock = std::chrono::high_resolution_clock;
  const auto t0 = clock::now();
  auto phase_ms = [&](const char *phase)
  {
    const double ms =
        std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    std::cerr << "[Shutdown] phase=" << phase << " elapsed_ms=" << ms
              << std::endl;
  };

  // Quit path already ran budgeted TickBackgroundQuiesce; do not reset the
  // latch and re-enter 10s WaitIdle (hangs after "World saved.").
  if (!BackgroundQuiesceFinished)
  {
    QuiesceBackgroundWork(std::chrono::milliseconds(2000));
    phase_ms("quiesce");
  }
  else
  {
    AllowProceduralFill = false;
    if (Streaming && Streaming->HasStreamer())
    {
      Streaming->GetStreamer()->SetEnabled(false);
    }
    phase_ms("quiesce_skip");
  }

  CancelAsyncRelightWork();
  phase_ms("cancel_relight");
  if (BlockPhysicsService)
  {
    BlockPhysicsService->ClearFluidQueue();
    phase_ms("clear_fluid_queue");
  }
  (void)ShutdownFluidSummaryWorker(2000);
  phase_ms("fluid_summary_worker");
  if (Streaming)
  {
    Streaming->StopChunkGenerationAndJoin();
    phase_ms("generation_joined");
  }
  if (MeshService)
  {
    MeshService->CancelAsyncMeshWork();
    (void)MeshService->WaitForAsyncMeshIdleFor(std::chrono::milliseconds(50));
    // Workers may Push Completed after Cancel epoch bump — drop residual RAM.
    MeshService->CancelAsyncMeshWork();
  }
  phase_ms("mesh_idle");
  const double total_ms =
      std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  std::cerr << "[Shutdown] PrepareForShutdown: done elapsed_ms=" << total_ms
            << std::endl;
}

void UWorld::RefreshBlockRegistry()
{
  // Drain in-flight mesh/relight readers before swapping catalogs. Do not call
  // QuiesceBackgroundWork here: it permanently disables the streamer and sets
  // BackgroundQuiesceFinished, which breaks create/load cooperative paths.
  CancelAsyncRelightWork();
  if (MeshService)
  {
    MeshService->CancelAsyncInFlightKeepDirty();
    const auto mesh_wait = BackgroundQuiesceFinished
                               ? std::chrono::milliseconds(50)
                               : std::chrono::milliseconds(1000);
    (void)MeshService->WaitForAsyncMeshIdleFor(mesh_wait);
  }
  if (Streaming)
  {
    // Save/quit paths already quiesce workers before RefreshBlockRegistry().
    // Avoid re-entering a long wait here, which can look like a hang after
    // "World saved." or during save init.
    if (BackgroundQuiesceFinished)
    {
      Streaming->CancelChunkGeneration();
    }
    else
    {
      Streaming->PauseChunkGeneration(std::chrono::milliseconds(10000));
    }
  }
  if (BlockRegistry)
  {
    if (BlockMergeRegistry)
    {
      BlockRegistry->SetMergeRegistry(BlockMergeRegistry);
      if (BlockDefinitions)
      {
        BlockMergeRegistry->PopulateBlockDefinitionStorage(*BlockDefinitions);
      }
    }
    if (BlockDefinitions)
    {
      BlockRegistry->SetDefinitions(BlockDefinitions);
      BlockWorld.SetFluidDefinitions(BlockDefinitions.get());
    }
    BlockRegistry->Reload();
  }
  // A failed normal replacement must not discard the typed publication's
  // durable obligation. A successful replacement restarts it on current full
  // authority rather than assuming a later caller already admitted rebuilds.
  BlockEmissionRefreshCursor.reset();
  BlockEmissionRefreshSweepStarted = false;
}

void UWorld::RebuildBlockMesh()
{
  if (!BlockRegistry)
  {
    return;
  }
  MeshService->RebuildAll(BlockWorld, *BlockRegistry);
  CachedBlockCount = BlockWorld.CountNonAir();
  BlockWorldReady = CachedBlockCount > 0;
}

bool UWorld::TryAbandonTerrainForWorldReplace()
{
  if (Streaming && !Streaming->TryRetireTerrainWorkForWorldReplace())
    return false;

  if (HasActiveCooperativeOperation())
  {
    CancelCooperativeOperation();
  }
  if (Persistence && !Persistence->TryRetireTerrainWritesForWorldReplace(*this))
    return false;
  GetColumnFlowExecutor().RetireWorld(this);

  if (MeshService)
  {
    MeshService->CancelAsyncMeshWork();
    (void)MeshService->WaitForAsyncMeshIdleFor(std::chrono::milliseconds(2000));
  }
  CancelAsyncRelightWork();

  // Outstanding requests belong to the retired world, not its replacement.
  ReturnedRelightResult.reset();
  DeferredRelightRetries.Clear();
  if (Persistence)
  {
    Persistence->ClearPendingRelights("world_replacement");
  }
  PendingLightBeforeMesh.clear();
  PendingLightAfterMeshCursor.reset();
  PendingLightRepairScan.clear();
  StickyRemeshAfterLight.clear();
  ServiceStickyRemeshFirst = false;
  BlockWorld.Clear();
  BlockEmissionRefreshPending = false;
  BlockEmissionRefreshCursor.reset();
  BlockEmissionRefreshSweepStarted = false;
  if (MeshService)
  {
    MeshService->GetCache().MarkAllDirty();
  }
  GetRenderDemandStore().Clear();
  ColumnRecords.Clear();
  ResetColumnHistoryWindows();
  decltype(ColumnEmergeStates){}.swap(ColumnEmergeStates);
  ColumnLightingTelemetryN = 0;
  ColumnMeshingTelemetryN = 0;
  ColumnRenderReadyTelemetryN = 0;
  NextColumnEmergeTelemetrySampleMs = 0.0;
  LastColumnEmergeTelemetrySampleMs = 0.0;
  ResetFluidSurfacePackReuseCache();
  ModifiedChunks.clear();
  BlockWorldReady = false;
  CachedBlockCount = 0;
  return true;
}

bool UWorld::IsReasonablePlayerPosition(const glm::vec3 &position) const
{
  if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
      !std::isfinite(position.z))
  {
    return false;
  }
  const auto &profile = BlockWorld.GetVerticalProfile();
  if (!profile.IsValid() || position.y < profile.MinimumEyeY() ||
      position.y > std::max(kMaxReasonablePlayerY,
                            static_cast<float>(profile.MaxY) + 0.5f))
  {
    return false;
  }
  if (!IsInsideHardWorldBorder(position, WorldBorder))
  {
    return false;
  }
  return true;
}

void UWorld::SanitizeUserPosition(const std::shared_ptr<UUser> &user)
{
  if (!user)
  {
    return;
  }
  glm::vec3 pos = user->GetPosition();
  // Phase 4: soft border clamp before hard sanitize teleport.
  if (ClampToSoftWorldBorder(pos, WorldBorder))
  {
    user->SetPosition(pos);
  }
  if (!IsReasonablePlayerPosition(user->GetPosition()))
  {
    user->SetPosition(SpawnPoint);
    user->SetCameraOrientation(-90.0f, 0.0f);
  }
  if (std::abs(user->GetCameraPitch()) > 89.0f)
  {
    user->SetCameraOrientation(user->GetCameraYaw(), 0.0f);
  }
}

std::optional<int> UWorld::FindHighestSolidY(int x, int z) const
{
  return Collision.FindHighestSolidY(x, z);
}

std::optional<float> UWorld::QueryGroundFeetYColumn(int worldX,
                                                    int worldZ) const
{
  return Collision.QueryGroundFeetYColumn(worldX, worldZ);
}

std::optional<float> UWorld::QueryGroundFeetYUnder(int worldX, int worldZ,
                                                   float referenceFeetY) const
{
  return Collision.QueryGroundFeetYUnder(worldX, worldZ, referenceFeetY);
}

bool UWorld::IsValidStandCell(const glm::ivec3 &cell,
                              const PlayerCapsule &cap) const
{
  return Collision.IsValidStandCell(cell, cap);
}

bool UWorld::IsValidStandFootprint(const glm::vec3 &eyePos,
                                   const PlayerCapsule &cap, float feetY) const
{
  return Collision.IsValidStandFootprint(eyePos, cap, feetY);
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
    UWorldItemSystem::Instance().ForEachRenderItemMotion(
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
  RequiredPublicationRepairScan.Drain(
      center, radius, FloorDiv(ProceduralTemplate.MinHeight, CHUNK_SIZE),
      FloorDiv(ProceduralTemplate.MaxHeight, CHUNK_SIZE), 256,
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
        if (admitted < 4 && !HasStablePublishedFaceDebt(coord))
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

void UWorld::MarkSpawnAreaPreparedByCooperativeLoad()
{
  SpawnAreaPreparedByCooperativeLoad = true;
}

bool UWorld::ConsumeSpawnAreaPreparedByCooperativeLoad()
{
  const bool prepared = SpawnAreaPreparedByCooperativeLoad;
  SpawnAreaPreparedByCooperativeLoad = false;
  return prepared;
}

void UWorld::ClearSpawnAreaPreparedByCooperativeLoad()
{
  SpawnAreaPreparedByCooperativeLoad = false;
}

void UWorld::ResetPhysicsRuntimeState()
{
  if (BlockPhysicsService)
  {
    BlockPhysicsService->ResetRuntimeState();
  }
  if (ChunkDirtyService)
  {
    ChunkDirtyService->ClearPendingQueues();
  }
}

void UWorld::FinalizePlayerAfterWorldLoad()
{
  ResetPhysicsRuntimeState();
  ResetMeshLoadDiagnostics();
  BlockCounter.MarkNeedsRecount();
  bool has_terrain_chunks = false;
  BlockWorld.GetChunkManager().ForEachChunk([&](const UChunk &)
                                            { has_terrain_chunks = true; });
  BlockWorldReady = has_terrain_chunks || CachedBlockCount > 0;
  PhysicsSuspendFrames = 3;

  if (CurrentUserName.empty() && !Users.empty())
  {
    SetCurrentUserName(Users.begin()->first);
  }
  if (Environment.GetControlledCreatureId() == 0)
  {
    if (Environment.GetPlayerCreatureId() != 0)
    {
      SetControlledCreature(Environment.GetPlayerCreatureId());
    }
    else if (auto user = GetCurrentUser())
    {
      if (user->GetPlayerCreatureId() != 0)
      {
        Environment.SetPlayerCreatureId(user->GetPlayerCreatureId());
        SetControlledCreature(Environment.GetPlayerCreatureId());
      }
    }
  }

  if (auto user = GetCurrentUser())
  {
    SanitizeUserPosition(user);
    if (BlockWorldReady)
    {
      EnsurePlayerOnGround();
    }
    else
    {
      ApplySpawnToCamera();
    }
  }
  else
  {
    ApplySpawnToCamera();
  }

  if (ViewBinding)
  {
    ViewBinding->ResetCurrentCameraVerticalPhysics(*this);
  }
}

void UWorld::Create(const std::string &world_name)
{
  UNullProgressSink sink;
  BeginCooperativeCreate(world_name);
  while (!TickCooperativeCreate(sink, 64))
  {
  }
}

void UWorld::CreateHeadless(const std::string &world_name)
{
  UNullProgressSink sink;
  BeginCooperativeCreate(world_name, /*prepare_visuals=*/false);
  while (!TickCooperativeCreate(sink, 64))
  {
  }
}

void UWorld::ApplyGameModeLocomotionPolicy()
{
  ForEachCreature(
      [this](UCreature &creature)
      {
        const CreatureDefinition *def =
            GetCreatureDefinition(creature.GetTypeId());
        if (!def)
        {
          return;
        }
        CreatureLocomotionCapabilities caps = def->locomotion;
        if (!ModePolicy::AllowsFlight(GameMode, def->habitat))
        {
          caps.canFly = false;
          if (creature.GetMovementMode() == CreatureMovementMode::Flying &&
              def->habitat == CreatureHabitat::Terrestrial)
          {
            creature.GetLocomotion().SetMode(CreatureMovementMode::Walking);
          }
        }
        creature.SetCapabilities(caps);
      });
  if (GameMode == WorldGameMode::Survival)
  {
    if (auto camera = GetCurrentCameraView())
    {
      CreatureHabitat habitat = CreatureHabitat::Terrestrial;
      if (UCreature *controlled = GetControlledCreature())
      {
        if (const CreatureDefinition *def =
                GetCreatureDefinition(controlled->GetTypeId()))
        {
          habitat = def->habitat;
        }
      }
      if (!ModePolicy::AllowsFlight(GameMode, habitat))
      {
        camera->SetFreeMove(false);
      }
    }
  }
}

void UWorld::Load(const std::string &world_folder_path)
{
  UNullProgressSink sink;
  BeginCooperativeLoad(world_folder_path);
  while (!TickCooperativeLoad(sink, 64))
  {
  }
}

void UWorld::RequireOwnershipWrite() const
{
  if (OwnershipWriteBlocked)
    throw std::runtime_error("Save blocked: ownership load is incomplete. Original files preserved.");
}

void UWorld::Save(const std::string &world_folder_path)
{
  RequireOwnershipWrite();
  // A synchronous full save is always explicit: flush terrain files too.
  const ScopedDurableTerrainWrites durable_terrain;
  UNullProgressSink sink;
  // The world may be closed right after an explicit save.
  if (Streaming)
    Streaming->ServeAllTerrainShoreSeals(*this);
  BeginCooperativeSave(world_folder_path);
  while (!TickCooperativeSave(sink, 64))
  {
  }
  if (!GetCooperativeSaveError().empty())
    throw std::runtime_error(GetCooperativeSaveError());
}

void UWorld::SaveSessionSnapshotMetadataOnly(
    const std::string &world_folder_path)
{
  RequireOwnershipWrite();
  if (GetSaveBlockingUnresolvedTerrainColumn())
    throw std::runtime_error("Cannot save unread terrain; saved files and "
                             "local edits were preserved");
  if (world_folder_path.empty())
  {
    return;
  }
  (void)LoadOwnershipBundle(world_folder_path);
  std::filesystem::create_directories(world_folder_path);
  std::filesystem::create_directories(world_folder_path + "/chunks");
  SetWorldFolderPath(world_folder_path);
  Persistence->PrepareBlockIdTableForSave(*this, world_folder_path);
  std::error_code marker_error;
  if (!GetChunkStorage().WriteStorageMarker(world_folder_path, &marker_error))
    throw std::filesystem::filesystem_error("Cannot save the storage marker",
                                            world_folder_path, marker_error);
  SaveUsers(world_folder_path + "/users.pending.json");
  SaveCreatures(world_folder_path + "/creatures.pending.json");
  PublishOwnershipSave(world_folder_path);
  SaveWorldData(world_folder_path + "/world_data.json");
  SaveMovementDiagnostics(world_folder_path + "/movement_diagnostics.json");
  // Metadata-only writes cannot acknowledge or clear unsaved terrain edits.
}

void UWorld::SaveSessionSnapshot(const std::string &world_folder_path,
                                 const bool skip_quiesce)
{
  RequireOwnershipWrite();
  if (GetSaveBlockingUnresolvedTerrainColumn())
    throw std::runtime_error("Cannot save unread terrain; saved files and "
                             "local edits were preserved");
  if (world_folder_path.empty())
  {
    return;
  }
  if (!skip_quiesce)
  {
    if (CoopSession && CoopSession->Active)
    {
      CoopSession->Cancel();
    }
    QuiesceBackgroundWork(std::chrono::milliseconds(2000));
  }
  // Draining pending reads can discover a fault after the entry check.
  if (GetSaveBlockingUnresolvedTerrainColumn())
    throw std::runtime_error("Cannot save unread terrain; saved files and "
                             "local edits were preserved");
  if (Persistence && !Persistence->IsAsyncChunkIoQuiescent())
    throw std::runtime_error(
        "Pending terrain I/O must finish before saving a session snapshot");
  RefreshBlockRegistry();
  (void)LoadOwnershipBundle(world_folder_path);
  std::filesystem::create_directories(world_folder_path);
  std::filesystem::create_directories(world_folder_path + "/chunks");
  SetWorldFolderPath(world_folder_path);
  Persistence->PrepareBlockIdTableForSave(*this, world_folder_path);

  if (BlockRegistry)
  {
    std::unordered_set<glm::ivec3, IVec3Hash> grounds;
    BlockWorld.GetChunkManager().ForEachTerrainDataColumn(
        [&](glm::ivec3 column)
        {
          if (IsSessionTerrainColumnSaveCandidate(*this, column,
                                           ProceduralTemplate.MaxHeight,
                                           ProceduralTemplate.MinHeight))
            grounds.insert(column);
        });
    for (const glm::ivec3 &modified : ModifiedChunks)
    {
      grounds.insert(glm::ivec3(modified.x, 0, modified.z));
    }
    for (const glm::ivec3 &ground : grounds)
    {
      if (IsTerrainColumnQuarantined(ground))
        continue; // Its files are in quarantine; nothing resident is complete.
      if (!IsTerrainChunkComplete(
              BlockWorld, ground, ProceduralTemplate.MaxHeight,
              kNoTerrainChunkSlice, ProceduralTemplate.MinHeight) ||
          !GetChunkStorage().SaveTerrainColumn(
              ground, BlockWorld, world_folder_path, *BlockRegistry,
              ProceduralTemplate.MaxHeight, ProceduralTemplate.MinHeight))
        throw std::runtime_error(
            "Terrain save failed or incomplete; local edits were preserved");
    }
  }

  std::error_code marker_error;
  if (!GetChunkStorage().WriteStorageMarker(world_folder_path, &marker_error))
    throw std::filesystem::filesystem_error("Cannot save the storage marker",
                                            world_folder_path, marker_error);
  SaveUsers(world_folder_path + "/users.pending.json");
  SaveCreatures(world_folder_path + "/creatures.pending.json");
  PublishOwnershipSave(world_folder_path);
  SaveWorldData(world_folder_path + "/world_data.json");
  for (auto it = ModifiedChunks.begin(); it != ModifiedChunks.end();)
    if (IsTerrainColumnQuarantined(*it))
      ++it;
    else
      it = ModifiedChunks.erase(it);
  // Quit path must not recreate the chunk scheduler (join while populate
  // finishes). Autosave / menu save still resume streaming.
  if (!BackgroundQuiesceFinished)
  {
    EnsureStreamingActiveAfterBackgroundQuiesce();
  }
}

void UWorld::PersistWorldMetadata()
{
  RequireOwnershipWrite();
  const std::string &folder = GetWorldFolderPath();
  if (folder.empty())
  {
    return;
  }
  SaveWorldData(folder + "/world_data.json");
}

bool UWorld::RequestWorldMetadataSave() noexcept
{
  if (OwnershipWriteBlocked)
    return false;
  if (!Persistence || WorldName.empty() || GetWorldFolderPath().empty())
    return false;
  Persistence->RequestWorldMetadataSave();
  return true;
}

std::error_code UWorld::TickWorldMetadataSave(std::chrono::steady_clock::time_point now)
{
  return Persistence ? Persistence->TickWorldMetadataSave(*this, now) : std::error_code{};
}

void UWorld::SuspendWorldMetadataSave() noexcept
{
  if (Persistence)
    Persistence->SuspendWorldMetadataSave();
}

void UWorld::BeginCooperativeLoad(const std::string &world_folder_path)
{
  if (!CoopSession)
  {
    CoopSession = std::make_unique<UWorldCooperativeSession>();
  }
  CoopSession->BeginLoad(*this, world_folder_path);
}

bool UWorld::TickCooperativeLoad(IUProgressSink &sink, int chunkBudget)
{
  if (!CoopSession)
  {
    return true;
  }
  try
  {
    return CoopSession->Tick(*this, sink, chunkBudget);
  }
  catch (...)
  {
    // The entity phase can succeed before a later terrain or metadata failure.
    OwnershipWriteBlocked = true;
    throw;
  }
}

bool UWorld::ForceCapEnterGameLoad(IUProgressSink &sink)
{
  if (!CoopSession)
  {
    return true;
  }
  return CoopSession->ForceCapEnterGameVisual(*this, sink);
}

void UWorld::BeginCooperativeSave(const std::string &world_folder_path,
                                  bool resume_streaming_after_save)
{
  if (!CoopSession)
  {
    CoopSession = std::make_unique<UWorldCooperativeSession>();
  }
  CoopSession->BeginSave(*this, world_folder_path, resume_streaming_after_save);
}

bool UWorld::TickCooperativeSave(IUProgressSink &sink, int chunkBudget)
{
  if (!CoopSession)
  {
    return true;
  }
  return CoopSession->Tick(*this, sink, chunkBudget);
}

void UWorld::BeginCooperativeStagedSave(const std::string &staging_folder)
{
  if (!CoopSession)
    CoopSession = std::make_unique<UWorldCooperativeSession>();
  CoopSession->BeginStagedSave(*this, staging_folder);
}

bool UWorld::TickCooperativeStagedSave(IUProgressSink &sink, int chunkBudget,
                                       WorldSaveRelocation &relocation)
{
  return CoopSession->Tick(*this, sink, chunkBudget, &relocation);
}

bool UWorld::CanCommitCooperativeStagedSave() const
{
  return CoopSession && CoopSession->CanCommitStagedSave(*this);
}

void UWorld::CommitCooperativeStagedSave(std::string destination) noexcept
{
  CoopSession->CommitStagedSave(*this, std::move(destination));
}

const std::string &UWorld::GetCooperativeSaveError() const
{
  static const std::string empty;
  return CoopSession ? CoopSession->SaveError() : empty;
}

std::error_code UWorld::GetCooperativeSaveErrorCode() const
{
  return CoopSession ? CoopSession->SaveErrorCode() : std::error_code{};
}

bool UWorld::IsCooperativeSaveBlockedByUnreadableTerrain() const
{
  return IsUnreadableTerrainSaveError(GetCooperativeSaveErrorCode());
}

std::optional<glm::ivec3> UWorld::GetSaveBlockingUnresolvedTerrainColumn() const
{
  std::optional<glm::ivec3> blocking;
  BlockWorld.GetChunkManager().ForEachUnresolvedTerrainColumnRead([&](glm::ivec3 column) {
    if (!blocking && !QuarantinedTerrain.Contains(column))
      blocking = column;
  });
  return blocking;
}

size_t UWorld::QuarantineUnreadableTerrainColumns(std::string *quarantine_folder,
                                                  std::string *error)
{
  const auto &folder = GetWorldFolderPath();
  if (folder.empty() || !CoopSession || !IsCooperativeSaveBlockedByUnreadableTerrain())
    return 0;
  const auto approved = CoopSession->UnreadableColumnForQuarantine(folder);
  if (!approved || !BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(*approved) ||
      QuarantinedTerrain.Contains(*approved) || GetChunkStorage().IsColumnSavePending(*approved))
  {
    if (error)
      *error = "The damaged area changed. Retry the save.";
    return 0;
  }
  if (QuarantinedTerrain.Full())
  {
    if (error)
      *error = "Too many damaged areas in one session.";
    return 0;
  }
  const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
  const std::string destination =
      UChunkStorageService::QuarantineRoot(folder) + "/unreadable-" + std::to_string(stamp);
  size_t slices = 0;
  if (!GetChunkStorage().MoveTerrainColumnToQuarantine(folder, *approved, destination,
                                                       &slices, error))
    return 0;
  QuarantinedTerrain.Add(*approved);
  CubatariumLogInfo("Save", "quarantined_unreadable_column column=(" +
                                std::to_string(approved->x) + "," + std::to_string(approved->z) +
                                ") slices=" + std::to_string(slices) + " folder=" + destination);
  if (quarantine_folder)
    *quarantine_folder = destination;
  return 1;
}

bool UWorld::IsCooperativeSaveDiskFull() const
{
  return GetCooperativeSaveErrorCode() == std::errc::no_space_on_device;
}

void UWorld::BeginCooperativeCreate(const std::string &world_name,
                                    const bool prepare_visuals)
{
  PlayerDead = false;
  HardcoreDead = false;
  if (!CoopSession)
  {
    CoopSession = std::make_unique<UWorldCooperativeSession>();
  }
  CoopSession->BeginCreate(*this, world_name, prepare_visuals);
}

bool UWorld::TickCooperativeCreate(IUProgressSink &sink, int columnBudget)
{
  if (!CoopSession)
  {
    return true;
  }
  return CoopSession->Tick(*this, sink, columnBudget);
}

bool UWorld::HasActiveCooperativeOperation() const
{
  return CoopSession && CoopSession->Active;
}

void UWorld::CancelCooperativeOperation()
{
  if (CoopSession && CoopSession->Active)
  {
    CoopSession->Cancel();
  }
}

bool UWorld::BlocksAsyncRelightDrain() const
{
  return CoopSession && CoopSession->Active &&
         CoopSession->BlocksStreamingTick();
}

void UWorld::BeginBackgroundQuiesce(UBackgroundQuiesceState &state)
{
  if(Streaming)Streaming->NoteTerrainLifecycleTransition();
  DeferredRelightRetries.Suspend();
  state = UBackgroundQuiesceState{};
  BackgroundQuiesceFinished = false;
}

bool UWorld::TickBackgroundQuiesce(UBackgroundQuiesceState &state,
                                   const std::chrono::milliseconds step_timeout,
                                   IUProgressSink *sink)
{
  if(Streaming)Streaming->NoteTerrainLifecycleTransition();
  auto report = [&](const char *phase_id, float fraction, const char *message)
  {
    if (sink)
    {
      sink->Report(phase_id, fraction, message);
    }
  };

  switch (state.phase)
  {
  case UBackgroundQuiesceState::Phase::Start:
    AllowProceduralFill = false;
    if (CoopSession)
    {
      CoopSession->CancelBackgroundWorkers();
    }
    report("start", 0.05f, "Stopping background work...");
    state.phase = UBackgroundQuiesceState::Phase::StreamingOff;
    return false;

  case UBackgroundQuiesceState::Phase::StreamingOff:
    AllowProceduralFill = false;
    if (Streaming && Streaming->HasStreamer())
    {
      Streaming->GetStreamer()->SetEnabled(false);
    }
    if (Streaming)
    {
      // Let active generation unwind while I/O and the save make progress.
      Streaming->CancelChunkGeneration("shutdown_quiesce");
    }
    report("streaming", 0.15f, "Stopping streaming...");
    state.phase = UBackgroundQuiesceState::Phase::DrainIo;
    return false;

  case UBackgroundQuiesceState::Phase::DrainIo:
  {
    bool drained = true;
    if (Persistence)
    {
      drained = Persistence->TickDrainAsyncChunkIo(*this, 8);
      if (!drained)
      {
        drained = Persistence->AbortAsyncChunkIoFor(*this, step_timeout);
      }
    }
    const float frac =
        0.3f +
        0.05f * static_cast<float>(state.drainIoPasses) /
            static_cast<float>(UBackgroundQuiesceState::kMaxDrainIoPasses);
    report("drain_io", std::min(0.35f, frac), "Flushing chunk IO...");
    if (drained ||
        ++state.drainIoPasses >= UBackgroundQuiesceState::kMaxDrainIoPasses)
    {
      if (Persistence && !drained)
      {
        (void)Persistence->AbortAsyncChunkIoFor(*this, step_timeout);
      }
      state.phase = UBackgroundQuiesceState::Phase::CancelWorkers;
    }
    return false;
  }

  case UBackgroundQuiesceState::Phase::CancelWorkers:
    CancelAsyncRelightWork();
    if (MeshService)
    {
      MeshService->CancelAsyncInFlightKeepDirty();
    }
    report("cancel", 0.35f, "Cancelling pending jobs...");
    state.phase = UBackgroundQuiesceState::Phase::WaitRelight;
    return false;

  case UBackgroundQuiesceState::Phase::WaitRelight:
  {
    const bool idle = WaitForPendingRelightJobsFor(step_timeout);
    const float frac =
        0.35f + 0.3f * static_cast<float>(state.waitRelightPasses) /
                    static_cast<float>(UBackgroundQuiesceState::kMaxWaitPasses);
    report("relight", std::min(0.65f, frac), "Waiting for relight jobs...");
    if (idle ||
        ++state.waitRelightPasses >= UBackgroundQuiesceState::kMaxWaitPasses)
    {
      state.phase = UBackgroundQuiesceState::Phase::WaitMesh;
    }
    return false;
  }

  case UBackgroundQuiesceState::Phase::WaitMesh:
  {
    const bool idle =
        MeshService ? MeshService->WaitForAsyncMeshIdleFor(step_timeout) : true;
    const float frac =
        0.65f + 0.25f * static_cast<float>(state.waitMeshPasses) /
                    static_cast<float>(UBackgroundQuiesceState::kMaxWaitPasses);
    report("mesh", std::min(0.9f, frac), "Waiting for mesh jobs...");
    if (idle ||
        ++state.waitMeshPasses >= UBackgroundQuiesceState::kMaxWaitPasses)
    {
      state.phase = UBackgroundQuiesceState::Phase::Finalize;
    }
    return false;
  }

  case UBackgroundQuiesceState::Phase::Finalize:
    if (MeshService)
    {
      MeshService->CancelAsyncMeshWork();
      (void)MeshService->WaitForAsyncMeshIdleFor(
          std::chrono::milliseconds(100));
    }
    if (Persistence)
    {
      (void)Persistence->AbortAsyncChunkIoFor(*this,
                                              std::chrono::milliseconds(0));
    }
    BackgroundQuiesceFinished = true;
    report("done", 1.f, "Background work stopped.");
    state.phase = UBackgroundQuiesceState::Phase::Done;
    return true;

  case UBackgroundQuiesceState::Phase::Done:
    return true;
  }
  return true;
}

bool UWorld::TryAddFluidObject(glm::ivec3 blockPos, BlockId liquidId)
{
  return UWorldFluidFacade::TryAddFluidObject(*this, blockPos, liquidId);
}

void UWorld::ApplyBreakSiteFluidFlood(
    glm::ivec3 blockPos, std::vector<glm::ivec3> &mesh_touch_blocks)
{
  UWorldFluidFacade::ApplyBreakSiteFluidFlood(*this, blockPos,
                                              mesh_touch_blocks);
}

std::optional<size_t> UWorld::GetFreeTerrainColumnsForEdit() const
{
  const auto *streamer = Streaming->GetStreamer();
  if (!Streaming->IsStreamingEnabled() || !streamer || !streamer->IsEnabled())
    return std::nullopt;
  const size_t limit = streamer->GetTerrainColumnAdmissionLimit();
  const size_t resident = BlockWorld.GetChunkManager().GetResidentTerrainColumnCount();
  return limit - std::min(limit, resident);
}

bool UWorld::CanEditTerrainAt(glm::ivec3 block_pos) const
{
  const auto free = GetFreeTerrainColumnsForEdit();
  return !free || *free > 0 || BlockWorld.GetChunkManager().HasResidentTerrainColumn(
                                    UChunkManager::WorldToChunk(block_pos));
}

bool UWorld::AddObject(const std::string type_id, const glm::vec3 &position)
{
  if (!BlockRegistry)
  {
    return false;
  }
  const BlockId Id = BlockRegistry->GetIdByTypeName(type_id);
  if (Id == BLOCK_AIR)
  {
    std::cerr << "World::AddObject: Unknown block type '" << type_id << "'"
              << std::endl;
    return false;
  }
  const glm::ivec3 blockPos = WorldPosToBlock(position);
  const BlockId existing = BlockWorld.GetBlock(blockPos);
  if (BlockRegistry->IsLiquid(Id))
  {
    return TryAddFluidObject(blockPos, Id);
  }
  else if (existing != BLOCK_AIR && !BlockRegistry->IsLiquid(existing))
  {
    if (BlockRegistry->BlocksMovement(existing))
    {
      return false;
    }
  }
  if (!CanEditTerrainAt(blockPos))
    return false;
  {
    const auto source=BlockWorld.GetChunkManager().BeginTerrainProducerInput(
        GetFreeTerrainColumnsForEdit()?TerrainCreationProducerKind::PublicEdit:TerrainCreationProducerKind::Unsupported,uint64_t{1});
    BlockWorld.SetBlock(blockPos, Id);
  }
  if (BlockWorld.GetBlock(blockPos) != Id)
  {
    return false;
  }
  const glm::ivec3 edited_chunk = UChunkManager::WorldToChunk(blockPos);
  UJobStageTrace::NoteBlockEdit(edited_chunk.x, edited_chunk.y, edited_chunk.z);
  ++CachedBlockCount;
  BlockWorldReady = true;
  ++PhysicsTelemetryData.PlaceCompleteN;
  const int emission = BlockRegistry ? BlockRegistry->GetLightEmission(Id) : 0;
  if (emission > 0)
  {
    ++PhysicsTelemetryData.PlaceEmissionN;
  }
  PhysicsTelemetryData.EditLightEmission =
      std::max(PhysicsTelemetryData.EditLightEmission, emission);
  const auto edit_t0 = std::chrono::high_resolution_clock::now();
  ApplyEditFastRelight({blockPos});
  // Face-neighbor Immediate + light ring so side-wall underside air that lost
  // skylight still remeshes neighbors (manual absolute-black under place).
  MarkBlockChunkDirty(blockPos, /*sync_neighbor_chunks=*/true,
                      /*sync_light_ring=*/true);
  // Place Immediate remesh'es placed slice only; enqueue lower missing column
  // slices for DigSeam drain (manual 110751: top invisible, place no heal).
  if (MeshService)
  {
    const glm::ivec3 ground_col(FloorDiv(blockPos.x, CHUNK_SIZE), 0,
                                FloorDiv(blockPos.z, CHUNK_SIZE));
    MeshService->MarkMissingSlicesDirtyPriority(BlockWorld, ground_col,
                                                ProceduralTemplate.MinHeight,
                                                blockPos.y + CHUNK_SIZE);
    MeshService->EnqueueColumnMissingDigSeamBelow(BlockWorld, blockPos, 4,
                                                  ProceduralTemplate.MinHeight);
    // Era23 I-P1: SoftDefer empty / !Drawable under place → FirstMesh + Dirty
    // same tick (collision already via MarkBlockChunkDirty). No Imm flood.
    const glm::ivec3 place_chunk = UChunkManager::WorldToChunk(blockPos);
    const bool drawable = MeshService->HasDrawableGreedyMesh(place_chunk);
    const bool soft_empty =
        MeshService->HasGreedyMesh(place_chunk) && !drawable;
    if (ShouldForceFirstMeshOnPlaceHole(soft_empty || !drawable,
                                        /*near_or_underfeet=*/true))
    {
      MeshService->MarkDirtyPriority(
          place_chunk, MeshRevisionBumpReason::PriorityWorldCoreRepair);
      ColumnWorkItem item{};
      item.column = glm::ivec2(place_chunk.x, place_chunk.z);
      item.kind = ColumnWorkKind::FirstMesh;
      item.priority = 110;
      item.cy = place_chunk.y;
      if (auto *watch = ColumnWorldPass::observer)
        watch->placement = ColumnWorldPass::Direct(ColumnRecords, ColumnWorldPass::Source::Placement);
      ColumnWorldPass::Note(ColumnWorldPass::Source::Placement);
      GetColumnFlowExecutor().EnqueueForWorld(*this, item);
    }
  }
  PhysicsTelemetryData.EditToFirstMeshMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - edit_t0)
          .count();
  UpdateEditRelightTelemetry();
  PlayerRelightMeshBurstFrames = 5;
  PublishBlockPhysicsEvent(blockPos);
  PublishNeighborPhysicsEvents(blockPos);
  if (BlockRegistry && BlockRegistry->IsLiquid(Id) && PhysicsFlags.EnableFluids)
  {
    EnqueueFluidFrontierAt(*this, blockPos);
    MarkBlockChunkDirty(blockPos);
    for (const glm::ivec3 &offset : NEIGHBOR_OFFSETS)
    {
      MarkBlockChunkDirty(blockPos + offset);
    }
  }
  return true;
}

bool UWorld::PlaceObject(const std::string &prefab_name,
                         glm::ivec3 anchorWorldPos)
{
  if (!ObjectLibrary || !BlockRegistry)
  {
    return false;
  }
  const auto prefab = ObjectLibrary->GetShared(prefab_name);
  if (!prefab)
  {
    return false;
  }

  const auto free=GetFreeTerrainColumnsForEdit();
  if (free && prefab->voxels.size() > *free)
  {
    // Use the same resolved voxels and occupied-cell policy as placement.
    // Check the whole operation before creating any new terrain columns.
    const auto &chunks = BlockWorld.GetChunkManager();
    std::unordered_set<glm::ivec3, IVec3Hash> new_columns;
    bool fits = true;
    PlaceObjectAt(BlockWorld, *BlockRegistry, *prefab, anchorWorldPos, true, {},
                  [&](glm::ivec3 pos, BlockId) {
      if (!fits)
        return;
      auto column = UChunkManager::WorldToChunk(pos);
      column.y = 0;
      if (chunks.HasResidentTerrainColumn(column))
        return;
      if (new_columns.size() < *free)
        new_columns.insert(column);
      else if (new_columns.count(column) == 0)
        fits = false;
    });
    if (!fits)
      return false;
  }

  const ObjectPlacementStats stats = [&] {
    const auto source=BlockWorld.GetChunkManager().BeginTerrainProducerInput(
        free?TerrainCreationProducerKind::PublicEdit:TerrainCreationProducerKind::Unsupported,
        free?std::optional<uint64_t>{std::min(uint64_t(prefab->voxels.size()),uint64_t(*free))}:std::nullopt);
    return PlaceObjectAt(BlockWorld, *BlockRegistry, *prefab, anchorWorldPos, true);
  }();
  if (stats.placedCount == 0)
  {
    return false;
  }
  std::vector<glm::ivec3> placed_blocks;
  placed_blocks.reserve(prefab->voxels.size());
  int max_emission = 0;
  for (const auto &voxel : prefab->voxels)
  {
    const glm::ivec3 worldPos = anchorWorldPos + voxel.offset - prefab->anchor;
    const BlockId blockId =
        ResolveObjectVoxelPlacementId(voxel, *BlockRegistry);
    if (BlockWorld.GetBlock(worldPos) != blockId)
    {
      continue;
    }
    placed_blocks.push_back(worldPos);
    max_emission =
        std::max(max_emission, BlockRegistry->GetLightEmission(blockId));
  }
  if (!placed_blocks.empty())
  {
    ApplyEditFastRelight(placed_blocks);
    for (const glm::ivec3 &worldPos : placed_blocks)
    {
      MarkBlockChunkDirty(worldPos, /*sync_neighbor_chunks=*/true,
                          /*sync_light_ring=*/max_emission > 0);
    }
    UpdateEditRelightTelemetry();
    if (max_emission > 0)
    {
      PhysicsTelemetryData.EditLightEmission =
          std::max(PhysicsTelemetryData.EditLightEmission, max_emission);
      PlayerRelightMeshBurstFrames = 5;
    }
  }
  return true;
}

bool UWorld::CanPlaceObject(const std::string &prefab_name,
                            glm::ivec3 anchorWorldPos) const
{
  if (!ObjectLibrary || !BlockRegistry)
  {
    return false;
  }
  const WorldObjectDefinition *prefab = ObjectLibrary->Get(prefab_name);
  if (!prefab)
  {
    return false;
  }
  return CanPlaceObjectAt(BlockWorld, *prefab, anchorWorldPos);
}

std::optional<glm::ivec3>
UWorld::FindObjectAnchorFromView(const glm::vec3 &position,
                                 const glm::vec3 &front) const
{
  const auto hit =
      RaycastSolidBlocks(BlockWorld, *BlockRegistry, position, front);
  if (!hit)
  {
    return std::nullopt;
  }
  glm::ivec3 normal = hit->faceNormal;
  if (normal == glm::ivec3(0))
  {
    const glm::vec3 toCamera = position - BlockCenter(hit->blockPos);
    if (std::abs(toCamera.x) >= std::abs(toCamera.y) &&
        std::abs(toCamera.x) >= std::abs(toCamera.z))
    {
      normal.x = toCamera.x > 0.0f ? 1 : -1;
    }
    else if (std::abs(toCamera.y) >= std::abs(toCamera.z))
    {
      normal.y = toCamera.y > 0.0f ? 1 : -1;
    }
    else
    {
      normal.z = toCamera.z > 0.0f ? 1 : -1;
    }
  }
  return hit->blockPos + normal;
}

bool UWorld::AddUser(const std::string &Name, CreatureId savedId)
{
  if (Users.find(Name) != Users.end())
    return false;

  if (Name.empty())
    return false;

  Users[Name] = std::make_shared<UUser>();
  auto user = Users[Name];
  const glm::vec3 eyeOffset = ResolveControlledDefaultEyeOffset();
  const glm::vec3 bodyOrigin = BodyOriginFromEye(SpawnPoint, eyeOffset);
  std::string speciesId = "human";
  if (const auto &creature_definitions = GetCreatureDefinitionStorage())
  {
    const std::string controlled =
        creature_definitions->GetControlledDefaultSpeciesId();
    if (!controlled.empty())
    {
      speciesId = controlled;
    }
  }
  const CreatureId pid = savedId
      ? Environment.SpawnCreature(speciesId, bodyOrigin, "", CreatureSpawnSource::CreativeManual, savedId)
      : SpawnCreature(speciesId, bodyOrigin);
  user->SetPlayerCreatureId(pid);
  if (UPlayer *player = dynamic_cast<UPlayer *>(GetCreature(pid)))
  {
    player->BindUser(user);
    player->SetHumanAppearance(user->GetHumanAppearance());
    if (!user->GetSelectedSkinId().empty())
    {
      player->SetSkinId(user->GetSelectedSkinId());
      if (const CreatureDefinition *def = GetCreatureDefinition(speciesId))
      {
        player->SetVisual(CreateCreatureVisual(*def));
      }
    }
    UCreatureInventory &inv = player->GetInventory();
    if (ModePolicy::ShouldInitCreativeDefaults(GameMode))
    {
      inv.InitCreativeDefaults();
    }
    inv.EnsureDefaultHotbar();
  }
  if (Users.size() == 1)
  {
    Environment.SetPlayerCreatureId(pid);
    Environment.SetControlledCreatureId(pid);
  }
  if (!ViewBinding)
  {
    return false;
  }
  const size_t viewId = ViewBinding->CreateUserCamera(SpawnPoint);
  user->SetViewId(viewId);
  if (Users.size() == 1)
  {
    SetCurrentUserName(Name);
    ViewBinding->SetActiveCamera(viewId);
  }

  return true;
}

void UWorld::DelUser(const std::string &Name)
{
  if (Users.find(Name) == Users.end())
    return;

  Users.erase(Name);
}

std::shared_ptr<UUser> UWorld::GetUser(const std::string &Name)
{
  auto I = Users.find(Name);
  return (I != Users.end()) ? I->second : nullptr;
}

const std::string &UWorld::GetCurrentUserName() const
{
  return CurrentUserName;
}

std::shared_ptr<UUser> UWorld::GetCurrentUser()
{
  return GetUser(CurrentUserName);
}

std::shared_ptr<UUser> UWorld::GetCurrentUser() const
{
  return const_cast<UWorld *>(this)->GetUser(CurrentUserName);
}

UCreatureInventory *
UWorld::GetPlayerInventory(const std::shared_ptr<UUser> &user)
{
  if (!user || user->GetPlayerCreatureId() == 0)
  {
    return nullptr;
  }
  if (UCreature *creature = GetCreature(user->GetPlayerCreatureId()))
  {
    return &creature->GetInventory();
  }
  return nullptr;
}

const UCreatureInventory *
UWorld::GetPlayerInventory(const std::shared_ptr<UUser> &user) const
{
  return const_cast<UWorld *>(this)->GetPlayerInventory(user);
}

void UWorld::EnsurePlayerHotbarCount(const std::shared_ptr<UUser> &user,
                                     size_t barCount)
{
  if (UCreatureInventory *inv = GetPlayerInventory(user))
  {
    inv->EnsureHotbarCount(barCount);
  }
}

bool UWorld::SetCurrentUserName(const std::string &Name)
{
  if (Users.find(Name) == Users.end())
    return false;
  CurrentUserName = Name;
  if (auto user = GetCurrentUser())
  {
    if (user->GetPlayerCreatureId() != 0)
    {
      Environment.SetPlayerCreatureId(user->GetPlayerCreatureId());
      SetControlledCreature(Environment.GetPlayerCreatureId());
    }
  }
  ApplyUserToCamera(GetCurrentUser());
  if (auto user = GetCurrentUser(); user && ViewBinding)
  {
    ViewBinding->SetActiveCamera(user->GetViewId());
  }
  return true;
}

bool UWorld::CheckPositionFree(const glm::vec3 &position, float size) const
{
  return Collision.CheckPositionFree(position, size);
}

std::optional<glm::vec3>
UWorld::FindNearestFreeCubePosition(const glm::vec3 &position,
                                    const glm::vec3 &front,
                                    const PlayerCapsule &cap) const
{
  return Collision.FindNearestFreeCubePosition(position, front, cap);
}

bool UWorld::AddObjectByView(const glm::vec3 &position, const glm::vec3 &front)
{
  return UBlockPlacementService::AddObjectByView(*this, position, front);
}

bool UWorld::PlaceActiveObjectByView(const glm::vec3 &position,
                                     const glm::vec3 &front)
{
  return UBlockPlacementService::PlaceActiveObjectByView(*this, position,
                                                         front);
}

bool UWorld::GetControlledViewRay(glm::vec3 &eye, glm::vec3 &forward) const
{
  auto camera = GetCurrentCameraView();
  if (!camera)
    return false;
  eye = camera->GetPosition();
  forward = camera->GetFront();
  return true;
}

bool UWorld::ReplaceBlockAt(glm::ivec3 pos, const std::string &type)
{
  if (!BlockRegistry)
    return false;
  const auto id =
      type == "air" ? BLOCK_AIR : BlockRegistry->GetIdByTypeName(type);
  if (type != "air" && id == BLOCK_AIR)
    return false;
  const auto old = BlockWorld.GetBlock(pos);
  if (old == id)
    return true;
  if (!CanEditTerrainAt(pos))
    return false;
  BlockWorld.SetBlock(pos, id);
  if (BlockWorld.GetBlock(pos) != id)
    return false;
  ApplyEditFastRelight({pos});
  MarkBlockChunkDirty(pos, true, true);
  UpdateEditRelightTelemetry();
  PublishBlockPhysicsEvent(pos);
  PublishNeighborPhysicsEvents(pos);
  return true;
}

bool UWorld::HasPlantEditRoom() const
{
  return !LightingRelightDeferred && ProceduralTemplate.AsyncRelight &&
         HasAsyncRelightAdmissionRoom();
}

bool UWorld::ReplacePlantAt(glm::ivec3 pos, BlockId id)
{
  if (!BlockRegistry || !HasPlantEditRoom())
    return false;
  const BlockId old = BlockWorld.GetBlock(pos);
  const auto soft = [&](BlockId block)
  {
    return block == BLOCK_AIR || (!BlockRegistry->IsSolid(block) &&
                                  BlockRegistry->GetLightEmission(block) == 0);
  };
  const bool floods = BlockRegistry->IsLiquid(id);
  if (old == id || !soft(old) || !soft(id) || !CanEditTerrainAt(pos))
    return false;
  // Water plants stand in for the water of their cell. Anywhere else a new
  // source would flow.
  if (floods && !BlockRegistry->IsLiquid(
                    BlockWorld.GetBlock(pos + glm::ivec3(0, 1, 0))))
    return false;
  BlockWorld.SetBlock(pos, id);
  if (BlockWorld.GetBlock(pos) != id)
    return false;
  RelightPlayerEdit({pos}, ProceduralTemplate.MinHeight);
  if (ChunkDirtyService)
    ChunkDirtyService->MarkVisualRemesh(*this, pos);
  if (MeshService && (floods || BlockRegistry->IsLiquid(old)))
    MeshService->NotifyFluidSurfaceDirtyAtBlock(BlockWorld, BlockRegistry.get(),
                                                pos);
  return true;
}

bool UWorld::DelBlockAt(glm::ivec3 blockPos)
{
  if (!BlockRegistry)
  {
    return false;
  }
  if (BlockWorld.GetBlock(blockPos) == BLOCK_AIR)
  {
    return false;
  }
  const int removed_emission =
      BlockRegistry->GetLightEmission(BlockWorld.GetBlock(blockPos));
  PhysicsTelemetryData.EditLightEmission =
      std::max(PhysicsTelemetryData.EditLightEmission, removed_emission);
  BlockWorld.SetBlock(blockPos, BLOCK_AIR);
  const glm::ivec3 edited_chunk = UChunkManager::WorldToChunk(blockPos);
  UJobStageTrace::NoteBlockEdit(edited_chunk.x, edited_chunk.y, edited_chunk.z);
  if (CachedBlockCount > 0)
  {
    --CachedBlockCount;
  }
  const std::vector<glm::ivec3> broken_above =
      BreakUnsupportedBlocksAbove(BlockWorld, *BlockRegistry, blockPos);
  std::vector<glm::ivec3> broken_cluster =
      BreakUnsupportedVegetationCluster(BlockWorld, *BlockRegistry, blockPos);
  std::vector<glm::ivec3> mesh_touch_blocks;
  mesh_touch_blocks.reserve(1 + broken_above.size() + broken_cluster.size());
  mesh_touch_blocks.push_back(blockPos);
  mesh_touch_blocks.insert(mesh_touch_blocks.end(), broken_above.begin(),
                           broken_above.end());
  mesh_touch_blocks.insert(mesh_touch_blocks.end(), broken_cluster.begin(),
                           broken_cluster.end());
  ApplyBreakSiteFluidFlood(blockPos, mesh_touch_blocks);
  const auto edit_t0 = std::chrono::high_resolution_clock::now();
  ApplyEditFastRelight(mesh_touch_blocks);
  // Face-neighbor Immediate so newly exposed sides are not left dark while
  // Dirty neighbors wait behind mesh_async≈42 (manual 230913).
  MarkBlocksChunkDirtyBatch(mesh_touch_blocks, /*sync_neighbor_chunks=*/true,
                            /*sync_light_ring=*/removed_emission > 0,
                            PhysicsTelemetryData.BreakCompleteN > 0);
  PhysicsTelemetryData.EditToFirstMeshMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - edit_t0)
          .count();
  UpdateEditRelightTelemetry();
  PlayerRelightMeshBurstFrames = 5;
  PublishBlockPhysicsEvent(blockPos);
  PublishNeighborPhysicsEvents(blockPos);
  for (const glm::ivec3 &above_pos : broken_above)
  {
    if (CachedBlockCount > 0)
    {
      --CachedBlockCount;
    }
    PublishBlockPhysicsEvent(above_pos);
    PublishNeighborPhysicsEvents(above_pos);
  }
  for (const glm::ivec3 &cluster_pos : broken_cluster)
  {
    if (CachedBlockCount > 0)
    {
      --CachedBlockCount;
    }
    PublishBlockPhysicsEvent(cluster_pos);
    PublishNeighborPhysicsEvents(cluster_pos);
  }
  if (ViewBinding)
  {
    ViewBinding->RefreshIntersectionFromCurrentView(*this);
  }
  return true;
}

bool UWorld::DelObjectByView(const glm::vec3 &position, const glm::vec3 &front)
{
  // Player instant delete (creative Delete key): only within block reach of
  // the eye, along the same ray as the outline.
  const float len = glm::length(front);
  if (!BlockRegistry || !(len > 1.0e-6f))
  {
    return false;
  }
  PlayerAimRay ray;
  ray.Origin = position;
  ray.Dir = front / len;
  ray.Eye = position;
  if (auto camera = GetCurrentCameraView())
  {
    ray.Eye = camera->GetPosition();
  }
  const auto hit = RaycastAimBlock(ray, GetPlayerBlockReach(),
                                   BlockRaycastTargetMode::Pointable);
  if (!hit)
  {
    return false;
  }
  return DelBlockAt(hit->blockPos);
}

void UWorld::StartBreakSession(glm::ivec3 blockPos, float pendingWearDelta,
                               std::string pendingToolId)
{
  if (!BreakService)
  {
    BreakService = std::make_unique<UBlockBreakService>();
  }
  BreakService->Start(blockPos, pendingWearDelta, std::move(pendingToolId));
  if (auto *actor = GetControlledCreature())
  {
    const auto &inv = actor->GetInventory();
    const auto *entry = inv.GetActiveEntryRef();
    BreakService->BindSource(
        actor->GetId(), inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex(),
        entry ? entry->instanceId : 0);
  }
}

void UWorld::CancelBreakSession()
{
  if (BreakService)
  {
    BreakService->Cancel();
  }
}

void UWorld::TickBreakSession(float dt, float durationSeconds)
{
  if (BreakService)
  {
    BreakService->Tick(dt, durationSeconds);
  }
}

bool UWorld::CompleteBreakSession()
{
  if (!BreakService)
  {
    return false;
  }
  return BreakService->Complete(*this);
}

float UWorld::GetBreakProgress() const
{
  return BreakService ? BreakService->GetProgress() : 0.f;
}

std::optional<glm::ivec3> UWorld::GetBreakSessionBlockPos() const
{
  return BreakService ? BreakService->GetBlockPos() : std::nullopt;
}

void UWorld::PostBlockLandingAudio(const glm::ivec3 &blockPos) const
{
  UAudioEvent landing;
  landing.Kind = AudioEventKind::Place;
  landing.X = static_cast<float>(blockPos.x);
  landing.Y = static_cast<float>(blockPos.y);
  landing.Z = static_cast<float>(blockPos.z);
  landing.MaterialId = ResolveAudioMaterialAt(blockPos);
  UAudioApi::Post(landing);
}

std::uint32_t UWorld::ResolveAudioMaterialAt(const glm::ivec3 &blockPos) const
{
  const UMaterialSoundMap *materialMap = GetAudioMaterialMap();
  if (!materialMap)
  {
    return 0;
  }
  const BlockId id = BlockWorld.GetBlock(blockPos);
  if (id == 0)
  {
    return 0;
  }
  const std::string &blockName = BlockRegistry->GetTypeNameById(id);
  std::string digGroupsCsv;
  if (BlockDefinitions)
  {
    const auto catalog = BlockDefinitions->GetCatalogSnapshot();
    auto it = catalog->ById.find(id);
    if (it != catalog->ById.end())
    {
      for (const auto &group : it->second.DigGroups)
      {
        digGroupsCsv += group.first;
        digGroupsCsv += ',';
      }
    }
  }
  return materialMap->ResolveMaterial(blockName, digGroupsCsv);
}

FluidColumnSurface UWorld::FindFluidColumnSurfaceAt(int bx, int bz,
                                                    int hintY) const
{
  return Collision.FindFluidColumnSurfaceAt(bx, bz, hintY);
}

FluidColumnSurface UWorld::FindFluidColumnSurface(const glm::vec3 &eye) const
{
  return Collision.FindFluidColumnSurfaceEye(eye);
}

bool UWorld::HasNearbyFluidSurface(glm::ivec3 cameraBlock,
                                   int radiusBlocks) const
{
  if (!BlockRegistry)
  {
    return false;
  }
  // Called 4+ times per frame with the same arguments (fog pass, streaming
  // pressure, mesh emerge, ...); every call scans a column grid through the
  // block registry (~7% of the main thread). Memoize per streaming epoch.
  using Memo=detail::FluidSurfaceMemo;
  auto &memo=detail::CallingWorldThreadState().FluidMemos;
  auto &next_slot=detail::CallingWorldThreadState().NextFluidMemo;
  for (const Memo &entry : memo)
  {
    if (entry.valid && entry.owner == this &&
        entry.epoch == StreamingFrameEpoch && entry.block == cameraBlock &&
        entry.radius == radiusBlocks)
    {
      return entry.value;
    }
  }
  const bool value =
      HasFluidSurfaceNear(BlockWorld, *BlockRegistry, cameraBlock.x,
                          cameraBlock.z, cameraBlock.y, radiusBlocks);
  memo[next_slot++ % 4] = {true,        this,         StreamingFrameEpoch,
                           cameraBlock, radiusBlocks, value};
  return value;
}

bool UWorld::IsCameraInsideFluid(const glm::vec3 &eye, BlockId *outFluid) const
{
  const FluidColumnSurface column = FindFluidColumnSurface(eye);
  if (!ContainsFluidAtHeight(column, eye.y))
  {
    return false;
  }
  if (outFluid)
  {
    *outFluid = column.fluidId;
  }
  return true;
}

SampledFluidState
UWorld::SampleFluidPhysicsVolume(const CollisionVolume &vol) const
{
  return Collision.SampleFluidPhysicsVolume(vol);
}

bool UWorld::IsFoliageFluidBlock(BlockId id) const
{
  if (!BlockRegistry || id == BLOCK_AIR)
  {
    return false;
  }
  const BlockMovementPhysics mov = BlockRegistry->Physics(id).Movement;
  return mov.Occupancy < 1.0f && mov.SinkSpeed == 0.0f &&
         mov.RiseSpeed == 0.0f && mov.DragHorizontal == 0.0f;
}

SampledFluidState UWorld::SampleFluidPhysics(const glm::vec3 &eyePos,
                                             const PlayerCapsule &cap) const
{
  return SampleFluidPhysicsVolume(CollisionVolumeFromEye(eyePos, cap));
}

bool UWorld::CheckBlockCollisionVolume(const CollisionVolume &vol) const
{
  return Collision.CheckBlockCollisionVolume(vol);
}

bool UWorld::CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                          CreatureId skipCreatureId) const
{
  return Collision.CheckCreatureCollisionVolume(vol, skipCreatureId);
}

bool UWorld::CheckCollisionVolume(const CollisionVolume &vol,
                                  CreatureId skipCreatureId) const
{
  return Collision.CheckCollisionVolume(vol, skipCreatureId);
}

bool UWorld::CheckCollision(const glm::vec3 &eyePos,
                            const PlayerCapsule &cap) const
{
  return CheckCollision(eyePos, cap, GetMovementCollisionSkipId());
}

bool UWorld::CheckCollision(const glm::vec3 &eyePos, const PlayerCapsule &cap,
                            CreatureId skipCreatureId) const
{
  return Collision.CheckCollision(eyePos, cap, skipCreatureId);
}

bool UWorld::DepenetrateEye(glm::vec3 &eyePos, const PlayerCapsule &cap,
                            CreatureId skipCreatureId) const
{
  return Collision.DepenetrateEye(eyePos, cap, skipCreatureId);
}

bool UWorld::DepenetrateCreatureBodyXZ(glm::vec3 &bodyOrigin,
                                       const glm::vec3 &sizeBlocks,
                                       CreatureId skipCreatureId) const
{
  return Collision.DepenetrateCreatureBodyXZ(bodyOrigin, sizeBlocks,
                                             skipCreatureId);
}

bool UWorld::DepenetrateBlockBodyXZ(glm::vec3 &bodyOrigin,
                                    const glm::vec3 &sizeBlocks) const
{
  return Collision.DepenetrateBlockBodyXZ(bodyOrigin, sizeBlocks);
}

bool UWorld::HasGroundSupportVolume(const CollisionVolume &vol,
                                    float feetY) const
{
  return Collision.HasGroundSupportVolume(vol, feetY);
}

bool UWorld::HasBodySupport(const CollisionVolume &vol) const
{
  return Collision.HasBodySupport(vol);
}

bool UWorld::HasGroundSupport(const glm::vec3 &eyePos,
                              const PlayerCapsule &cap) const
{
  return Collision.HasGroundSupport(eyePos, cap);
}

glm::vec3 UWorld::ResolveMovementBody(const glm::vec3 &bodyOrigin,
                                      const glm::vec3 &delta,
                                      const glm::vec3 &currentSizeBlocks,
                                      CreatureId skipCreatureId) const
{
  return Collision.ResolveMovementBody(bodyOrigin, delta, currentSizeBlocks,
                                       skipCreatureId);
}

glm::vec3 UWorld::ResolveMovement(const glm::vec3 &eyePos,
                                  const glm::vec3 &delta,
                                  const PlayerCapsule &cap,
                                  CreatureId skipCreatureId) const
{
  return Collision.ResolveMovement(eyePos, delta, cap, skipCreatureId);
}

UWorldCollision::StepUpProbe UWorld::ProbeStepUp(const glm::vec3 &eyePos,
                                                 const glm::vec3 &horiz,
                                                 const PlayerCapsule &cap,
                                                 float maxTriggerDistance) const
{
  return Collision.ProbeStepUp(eyePos, horiz, cap, maxTriggerDistance);
}

bool UWorld::GetStepUpLanding(const glm::vec3 &eyePos, const glm::vec3 &horiz,
                              const PlayerCapsule &cap,
                              float maxTriggerDistance,
                              glm::vec3 &outLanding) const
{
  return Collision.GetStepUpLanding(eyePos, horiz, cap, maxTriggerDistance,
                                    outLanding);
}

bool UWorld::TryStepUp(glm::vec3 &eyePos, const glm::vec3 &horiz,
                       const PlayerCapsule &cap, float maxTriggerDistance) const
{
  return Collision.TryStepUp(eyePos, horiz, cap, maxTriggerDistance);
}

void UWorld::LoadUsers(const std::string &file_name)
{
  try { Persistence->LoadUsers(*this, file_name); }
  catch (...) { OwnershipWriteBlocked = true; throw; }
}

void UWorld::SaveUsers(const std::string &file_name)
{
  Persistence->SaveUsers(*this, file_name);
}

void UWorld::LoadWorldData(const std::string &file_name)
{
  Persistence->LoadWorldData(*this, file_name);
}

void UWorld::SaveWorldData(const std::string &file_name)
{
  Persistence->SaveWorldData(*this, file_name);
}

void UWorld::SaveMovementDiagnostics(const std::string &file_name) const
{
  UMovementDiagnosticsRecorder::SaveToFile(*this, file_name);
}

void UWorld::ConfigurePhysicsServices()
{
  BlockPhysicsService = std::make_unique<UWorldBlockPhysicsService>(BlockWorld);
  BlockWorld.GetChunkManager().OnTerrainRetired = [this](std::optional<glm::ivec3> section)
  { BlockPhysicsService->RetireBlockWork(section); };
  MovementPhysicsService = std::make_unique<UWorldMovementPhysicsService>();
  BreakService = std::make_unique<UBlockBreakService>();
  ChunkDirtyService = std::make_unique<UWorldChunkDirtyService>();
  if (BlockPhysicsService)
  {
    BlockPhysicsService->SetBudgets(PhysicsBudgetConfig);
    UPhysicsProfileFactory::ConfigureService(
        ActivePhysicsProfile, *BlockPhysicsService, PhysicsFlags);
  }
  if (ChunkDirtyService)
  {
    ChunkDirtyService->SetBudgets(PhysicsBudgetConfig);
  }
  Collision.SetTelemetry(&PhysicsTelemetryData);
}

void UWorld::SetPhysicsProfile(PhysicsProfile profile)
{
  ActivePhysicsProfile = profile;
  if (BlockPhysicsService)
  {
    UPhysicsProfileFactory::ConfigureService(
        ActivePhysicsProfile, *BlockPhysicsService, PhysicsFlags);
  }
}

void UWorld::SetPhysicsFeatureFlags(const PhysicsFeatureFlags &flags)
{
  PhysicsFlags = flags;
  Collision.SetBroadphaseEnabled(flags.EnableCollisionBroadphase);
  Collision.SetCollisionDdaEnabled(flags.EnableCollisionDda);
  Collision.SetTelemetry(&PhysicsTelemetryData);
  if (BlockPhysicsService)
  {
    UPhysicsProfileFactory::ConfigureService(
        ActivePhysicsProfile, *BlockPhysicsService, PhysicsFlags);
  }
}

void UWorld::SetPhysicsBudgets(const PhysicsBudgets &budgets)
{
  PhysicsBudgetConfig = budgets;
  if (BlockPhysicsService)
  {
    BlockPhysicsService->SetBudgets(budgets);
  }
  if (ChunkDirtyService)
  {
    ChunkDirtyService->SetBudgets(budgets);
  }
}

void UWorld::UpdatePhysicsQueueStats(const BlockUpdateQueueStats &blockStats,
                                     const FluidUpdateSetStats &fluidStats)
{
  PhysicsTelemetryData.BlockQueueDepth = blockStats.Depth;
  PhysicsTelemetryData.LiquidQueueDepth = fluidStats.Depth;
  PhysicsTelemetryData.DeferredUpdates = blockStats.Deferred;
  PhysicsTelemetryData.DroppedUpdates = blockStats.Dropped + fluidStats.Dropped;
  PhysicsTelemetryData.PurgedUpdates = blockStats.Purged;
}

void UWorld::AccumulateFallingStats(const FallingBlocksStats &stats)
{
  PhysicsTelemetryData.DeferredUpdates += stats.Deferred;
  PhysicsTelemetryData.DroppedUpdates += stats.Dropped;
}

void UWorld::AccumulateFluidStats(const FluidSpreadStats &stats)
{
  PhysicsTelemetryData.DeferredUpdates += stats.Candidates - stats.Applied;
  PhysicsTelemetryData.DroppedUpdates += 0;
  (void)stats;
}

bool UWorld::IsWithinLiquidUpdateRadius(glm::ivec3 blockPos) const
{
  const glm::ivec3 chunkCoord = UChunkManager::WorldToChunk(blockPos);
  const glm::ivec3 focus = MovementDiag.feetChunk;
  const int radius = std::max({std::abs(chunkCoord.x - focus.x),
                               std::abs(chunkCoord.y - focus.y),
                               std::abs(chunkCoord.z - focus.z)});
  return radius <= PhysicsBudgetConfig.LiquidUpdateRadiusChunks;
}

void UWorld::MarkFluidRegionDirty(glm::ivec3 center, int block_radius)
{
  UWorldFluidFacade::MarkFluidRegionDirty(*this, center, block_radius);
}

void UWorld::MarkFluidChangeDirty(glm::ivec3 blockPos)
{
  // Simulation path: always budgeted remesh (async when enabled). Use
  // MarkBlockChunkDirty for player-driven edits that need instant feedback.
  MarkBlockChunkDirtyFromPhysics(blockPos);
}

void UWorld::MarkFluidFloodMeshDirty(
    glm::ivec3 blockPos, const std::vector<glm::ivec3> &filled_blocks)
{
  UWorldFluidFacade::MarkFluidFloodMeshDirty(*this, blockPos, filled_blocks);
}

void UWorld::TryEnqueueFluidAt(glm::ivec3 blockPos)
{
  if (!BlockPhysicsService || !BlockRegistry || !PhysicsFlags.EnableFluids)
  {
    return;
  }
  const UBlockDefinitionStorage *definitions = BlockRegistry->GetDefinitions();
  if (definitions == nullptr)
  {
    return;
  }
  const BlockId block_id = BlockWorld.GetBlock(blockPos);
  if (!BlockRegistry->IsLiquid(block_id) &&
      !UFluidSpreadSystem::CanReceiveFluid(BlockWorld, *definitions, blockPos))
  {
    return;
  }
  // This is a speculative neighbour wake. Keep the viscosity admission
  // check on the same clock as TickBlock. Changed cells and explicit player
  // edits use ForceEnqueueFluidAt and stay queued through their next phase.
  if (!UFluidSpreadSystem::HasSpreadTargetForTick(
          BlockWorld, *definitions, blockPos,
          BlockPhysicsService->GetFluidStepTick(), ProceduralTemplate.MinHeight))
  {
    return;
  }
  BlockPhysicsService->PublishFluid(blockPos);
}

void UWorld::ForceEnqueueFluidAt(glm::ivec3 blockPos)
{
  if (!BlockPhysicsService || !BlockRegistry || !PhysicsFlags.EnableFluids)
  {
    return;
  }
  BlockPhysicsService->PublishFluid(blockPos);
}

void UWorld::WakeFluidFrontier(glm::ivec3 blockPos, int radius_blocks)
{
  if (!BlockRegistry || !PhysicsFlags.EnableFluids || !BlockPhysicsService)
  {
    return;
  }
  BlockPhysicsService->PublishFluid(blockPos);
  const int clamped_radius = std::max(0, radius_blocks);
  for (int dx = -clamped_radius; dx <= clamped_radius; ++dx)
  {
    for (int dy = -clamped_radius; dy <= clamped_radius; ++dy)
    {
      for (int dz = -clamped_radius; dz <= clamped_radius; ++dz)
      {
        if (dx == 0 && dy == 0 && dz == 0)
        {
          continue;
        }
        const glm::ivec3 pos(blockPos.x + dx, blockPos.y + dy, blockPos.z + dz);
        if (BlockRegistry->IsLiquid(BlockWorld.GetBlock(pos)))
        {
          TryEnqueueFluidAt(pos);
        }
      }
    }
  }
}

void UWorld::TrySeedFallingAt(glm::ivec3 blockPos)
{
  if (!BlockPhysicsService || !BlockRegistry || !PhysicsFlags.EnableFalling)
  {
    return;
  }
  if (!BlockRegistry->IsFallingBlock(BlockWorld.GetBlock(blockPos)))
  {
    return;
  }
  const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(blockPos);
  BlockPhysicsService->PublishSupportLost(
      blockPos, chunk_coord, PhysicsTickCounter, ++PhysicsEventOrderCounter);
}

void UWorld::PublishBlockPhysicsEvent(glm::ivec3 blockPos)
{
  if (!BlockPhysicsService)
  {
    return;
  }
  const glm::ivec3 chunkCoord = UChunkManager::WorldToChunk(blockPos);
  BlockPhysicsService->PublishBlockChanged(
      blockPos, chunkCoord, PhysicsTickCounter, ++PhysicsEventOrderCounter);
}

void UWorld::PublishNeighborPhysicsEvents(glm::ivec3 blockPos)
{
  if (!BlockPhysicsService)
  {
    return;
  }
  for (const glm::ivec3 &offset : NEIGHBOR_OFFSETS)
  {
    const glm::ivec3 pos = blockPos + offset;
    const glm::ivec3 chunkCoord = UChunkManager::WorldToChunk(pos);
    BlockPhysicsService->PublishNeighborChanged(
        pos, chunkCoord, PhysicsTickCounter, ++PhysicsEventOrderCounter);
  }
  const glm::ivec3 above(blockPos.x, blockPos.y + 1, blockPos.z);
  const glm::ivec3 aboveChunk = UChunkManager::WorldToChunk(above);
  BlockPhysicsService->PublishSupportLost(above, aboveChunk, PhysicsTickCounter,
                                          ++PhysicsEventOrderCounter);
}

bool UWorld::IsCollisionReadyAtFeet(const glm::ivec3 &feetBlock) const
{
  if (!PhysicsFlags.EnableCollisionReadinessGate || !Streaming ||
      !Streaming->HasStreamer())
  {
    return true;
  }
  if (BlockRegistry)
  {
    for (int dy = 0; dy <= 2; ++dy)
    {
      const BlockId id = BlockWorld.GetBlock(
          glm::ivec3(feetBlock.x, feetBlock.y + dy, feetBlock.z));
      if (BlockRegistry->IsLiquid(id))
      {
        return true;
      }
    }
  }
  if (const auto *streamer = Streaming->GetStreamer())
  {
    return streamer->IsCollisionReady(
        feetBlock, PhysicsBudgetConfig.CollisionSafetyRadiusChunks);
  }
  return false;
}

void UWorld::DoMovement()
{
  {
    using clock = std::chrono::high_resolution_clock;
    const auto t0 = clock::now();
    TickEnvironment(static_cast<float>(WallFrameDeltaSec));
    PhysicsTelemetryData.TickEnvMs =
        std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  }
  ++PhysicsTickCounter;
  if (MovementPhysicsService)
  {
    using clock = std::chrono::high_resolution_clock;
    const auto t_begin = clock::now();
    MovementPhysicsService->TickMovement(*this);
    const auto t_after_move = clock::now();

    double block_ms = 0.0;
    double drain_ms = 0.0;
    if (BlockPhysicsService)
    {
      const auto tb = clock::now();
      BlockPhysicsService->TickBlockPhysics(*this);
      block_ms =
          std::chrono::duration<double, std::milli>(clock::now() - tb).count();
    }
    if (ChunkDirtyService)
    {
      const auto tb = clock::now();
      ChunkDirtyService->DrainRebuildQueues(*this);
      drain_ms =
          std::chrono::duration<double, std::milli>(clock::now() - tb).count();
    }

    const auto t_end = clock::now();
    PhysicsTelemetryData.MovementStepMs =
        std::chrono::duration<double, std::milli>(t_after_move - t_begin)
            .count();
    PhysicsTelemetryData.BlockStepMs = block_ms;
    PhysicsTelemetryData.DrainStepMs = drain_ms;
    PhysicsTelemetryData.SimulationStepsThisFrame = 1;
    PhysicsTelemetryData.PhysicsStepMs =
        std::chrono::duration<double, std::milli>(t_end - t_begin).count();
    DurationDoMovementMks = static_cast<uint64_t>(
        std::chrono::duration<double, std::micro>(t_end - t_begin).count());
    return;
  }
  RunLegacyPhysicsFrame();
}

void UWorld::SetWallFrameDelta(double seconds)
{
  WallFrameDeltaSec = seconds > 0.0 ? seconds : 0.0;
}

void UWorld::UpdateFrameHitchDiagnostics(double draw_scene_mks,
                                         double view_update_mks)
{
  DurationDrawSceneMks = static_cast<uint64_t>(draw_scene_mks);
  DurationViewUpdateMks = static_cast<uint64_t>(view_update_mks);
  const double sim_ms =
      (DurationDoMovementMks + view_update_mks + draw_scene_mks) / 1000.0;
  const double wall_ms =
      WallFrameDeltaSec > 0.0 ? WallFrameDeltaSec * 1000.0 : sim_ms;
  const double frameMs = std::max(sim_ms, wall_ms);
  MovementDiag.hitchDetected = frameMs > 50.0 ||
                               PhysicsTelemetryData.PhysicsStepMs > 50.0 ||
                               MovementDiag.deltaTime > 0.1f;
  MovementDiag.simMs = sim_ms;
  PhysicsTelemetryData.SimMsPrev = sim_ms;
  MovementDiag.swapWaitMs = LastSwapWaitMs;
  MovementDiag.unaccountedMs = wall_ms - sim_ms - LastSwapWaitMs;
}

void UWorld::ResetMeshLoadDiagnostics()
{
  FramesSinceLoad = 0;
  MeshBacklogClearedLatch = false;
  MeshLoadDiagActive = true;
}

void UWorld::TickMeshLoadDiagnostics()
{
  if (!MeshLoadDiagActive)
  {
    return;
  }
  if (FramesSinceLoad < 600 || MeshService->HasPendingDirty() ||
      MeshService->HasPendingAsyncMeshWork())
  {
    ++FramesSinceLoad;
  }
  if (!MeshBacklogClearedLatch && !MeshService->HasPendingDirty() &&
      !MeshService->HasPendingAsyncMeshWork())
  {
    MeshBacklogClearedLatch = true;
  }
  if (MeshBacklogClearedLatch && FramesSinceLoad >= 600 &&
      !MeshService->HasPendingDirty())
  {
    MeshLoadDiagActive = false;
  }
}

void UWorld::UpdateStreaming()
{
  UFrameStageWatchdog::Scope stage("streaming.coordinator_update");
  Streaming->UpdateStreaming(*this, *MeshService, Render, RenderDistanceChunks,
                             EffectiveRenderDistance, EffectiveFogStartRatio,
                             AltitudeParams, LastCameraPosition,
                             LastMovementSpeed, LastMovementDirXz);
}

size_t UWorld::GetRenderInstanceCount() const
{
  if (Render.GreedyMeshing)
  {
    return MeshService->GetGreedyVertexCount();
  }
  return MeshService->GetInstanceCount();
}

uint64_t UWorld::GetDurationDoMovementMks() const
{
  return DurationDoMovementMks;
}

void UWorld::InvalidateBlockMesh()
{
  if (BlockRegistry)
  {
    MeshService->MarkAllDirtyFromWorld(BlockWorld);
  }
}

void UWorld::SetRenderSettings(const RenderSettings &settings)
{
  LightingMode new_mode = GraphicsQualityProfile::ResolveLightingMode(settings);
  // D1.4: Desktop GPU stack must not consume Flat lighting results.
  {
    const RenderBackendCaps caps = GetActiveRenderBackendCaps();
    const RenderBackendSelection sel = URenderBackendFactory::Select(caps);
    if (sel.Mesher == MesherBackendKind::GpuGreedy ||
        sel.Mesher == MesherBackendKind::AndroidHybridGpu)
    {
      new_mode = LightingMode::Full;
    }
  }
  const LightingMode old_mode =
      LightingPipeline ? LightingPipeline->GetMode() : LightingMode::Full;
  if (old_mode != new_mode)
  {
    // Old full-light work cannot be retried as if it computed the new mode.
    CancelAsyncRelightWork();
  }
  Render = settings;
  BlockWorld.SetLightingConfigurationIdentity(static_cast<uint64_t>(new_mode));
  MeshService->SetRenderSettings(settings);
  if (!LightingPipeline || old_mode != new_mode)
  {
    LightingPipeline = ULightingPipelineFactory::Create(new_mode);
    if (old_mode != new_mode)
    {
      if (!LightingPipeline->RequiresLitGate())
      {
        LightingPipeline->FillAllLoadedChunks(BlockWorld);
        PendingLightBeforeMesh.clear();
        PendingLightAfterMeshCursor.reset();
        PendingLightRepairScan.clear();
      }
      else if (BlockRegistry)
      {
        LightingPipeline->RelightAllLoadedChunks(BlockWorld, *BlockRegistry);
      }
      InvalidateBlockMesh();
    }
  }
}

UWorldMeshService &UWorld::GetMeshService() { return *MeshService; }

const UWorldMeshService &UWorld::GetMeshService() const { return *MeshService; }

void UWorld::MarkColumnMeshDirty(int world_x, int world_z, int min_y, int max_y)
{
  MeshService->MarkColumnMeshDirty(world_x, world_z, min_y, max_y);
}

void UWorld::MarkTerrainChunkMeshDirty(glm::ivec3 groundChunkCoord, int min_y,
                                       int max_y)
{
  MeshService->MarkTerrainChunkMeshDirty(groundChunkCoord, min_y, max_y);
}

void UWorld::MarkTerrainChunkMeshDirtySeamed(glm::ivec3 groundChunkCoord,
                                             int min_y, int max_y,
                                             bool include_horizontal_neighbors)
{
  MeshService->MarkTerrainChunkMeshDirtySeamed(groundChunkCoord, min_y, max_y,
                                               include_horizontal_neighbors);
}

void UWorld::MarkBlocksChunkDirtyBatch(
    const std::vector<glm::ivec3> &block_positions, bool sync_neighbor_chunks,
    bool sync_light_ring, bool collect_break_diag)
{
  MeshService->MarkBlocksChunkDirtyBatchFromEdit(
      BlockWorld, BlockRegistry.get(), block_positions, ModifiedChunks,
      sync_neighbor_chunks, sync_light_ring, collect_break_diag,
      &PhysicsTelemetryData);
  if (ChunkDirtyService)
  {
    for (const glm::ivec3 &pos : block_positions)
    {
      ChunkDirtyService->MarkCollisionRebuild(*this, pos);
    }
  }
}

void UWorld::MarkBlockChunkDirty(glm::ivec3 blockPos, bool sync_neighbor_chunks,
                                 bool sync_light_ring, PhysicsImmediateBatch *batch)
{
  MeshService->MarkBlockChunkDirtyFromEdit(
      BlockWorld, BlockRegistry.get(), blockPos, ModifiedChunks,
      sync_neighbor_chunks, sync_light_ring, batch);
  // Player/world edits remesh immediately but used to leave ChunkOccupancyMask
  // stale — visible stone with walk-through collision (prefab buildings).
  if (ChunkDirtyService)
  {
    ChunkDirtyService->MarkCollisionRebuild(*this, blockPos);
  }
}

void UWorld::MarkBlockChunkDirtyFromPhysics(glm::ivec3 blockPos)
{
  if (ChunkDirtyService)
  {
    ChunkDirtyService->MarkVisualRemesh(*this, blockPos);
    // Pure fluid cells do not change solid occupancy — skip collision rebuild.
    const BlockId id = BlockWorld.GetBlock(blockPos);
    const bool needs_collision = !BlockRegistry ||
                                 !BlockRegistry->IsLiquid(id) ||
                                 BlockRegistry->BlocksMovement(id);
    if (needs_collision)
    {
      ChunkDirtyService->MarkCollisionRebuild(*this, blockPos);
    }
    if (MeshService)
    {
      MeshService->NotifyFluidSurfaceDirtyAtBlock(
          BlockWorld, BlockRegistry.get(), blockPos);
    }
    return;
  }
  MarkBlockChunkDirty(blockPos);
}

MemberCallbackStorageSnapshot UWorld::InspectStoredEnterCallback(bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorld*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::EnterTelemetry,MeshService?&MeshService->GetCache().EnterVoidTelemLitReadyFn:nullptr,self.MakeStoredSyncEnterVisualGateQuiesceFlags0(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
