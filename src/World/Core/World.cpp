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
#include "Game/Crafting/WorldCraftingService.h"
#include "Game/Economy/ResourceEconomy.h"
#include "Game/Economy/TradeService.h"
#include "Game/Fishing/FishingService.h"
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
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/EncounterSpawner.h"
#include "World/Poi/WorldPoiRegistry.h"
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

namespace cutum
{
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

constexpr float kMaxReasonablePlayerY = 512.0f;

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
      Environment(*this), ItemSystem(std::make_unique<UWorldItemSystem>()),
      Collision(BlockWorld, &Environment),
      LightingPipeline(ULightingPipelineFactory::Create(LightingMode::Full))
{
  ColumnRecords.BindBirthSource(this,&BlockWorld.GetChunkManager(),BlockWorld.GetChunkManager().GetInputRevisionIdentity(),&StreamingFrameEpoch);
  Collision.SetBlockStateStore(&BlockStates);
  BlockStates.SetOnBlockStateChanged(
      [this](const glm::ivec3 &pos, BlockStateKind kind, uint64_t)
      {
        if (kind == BlockStateKind::Door)
          SyncDoorStateVisual(pos);
      });
  if (TextureCubeInstance)
  {
    BlockRegistry =
        std::make_unique<UBlockRegistry>(TextureCubeInstance, BlockDefinitions);
    Collision.SetBlockRegistry(BlockRegistry.get());
  }
  MeshService->GetCache().SetRepairGuardWorld(&BlockWorld);
  MeshService->GetCache().SetSharedCpuJobPoolProvider(
      [](void *ctx) -> std::shared_ptr<USharedCpuJobPool>
      { return static_cast<UWorld *>(ctx)->EnsureSharedCpuJobPool(); },
      this);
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
  if (Streaming)
  {
    Streaming->GetColumnFlowExecutor().RetireWorld(this);
  }
}

UColumnFlowExecutor &UWorld::GetColumnFlowExecutor()
{
  return Streaming->GetColumnFlowExecutor();
}

const UColumnFlowExecutor &UWorld::GetColumnFlowExecutor() const
{
  return Streaming->GetColumnFlowExecutor();
}

UWorldItemSystem &UWorld::GetItemSystem() { return *ItemSystem; }

const UWorldItemSystem &UWorld::GetItemSystem() const { return *ItemSystem; }

UWorldCraftingService &UWorld::GetCraftingService()
{
  if (!CraftingService)
  {
    CraftingService = std::make_unique<UWorldCraftingService>();
  }
  return *CraftingService;
}

const UWorldCraftingService &UWorld::GetCraftingService() const
{
  if (!CraftingService)
  {
    CraftingService = std::make_unique<UWorldCraftingService>();
  }
  return *CraftingService;
}

UWorldPoiRegistry &UWorld::GetPoiRegistry()
{
  if (!PoiRegistry)
  {
    PoiRegistry = std::make_unique<UWorldPoiRegistry>();
  }
  return *PoiRegistry;
}

const UWorldPoiRegistry &UWorld::GetPoiRegistry() const
{
  if (!PoiRegistry)
  {
    PoiRegistry = std::make_unique<UWorldPoiRegistry>();
  }
  return *PoiRegistry;
}

UChunkDormantBotStore &UWorld::GetDormantBotStore()
{
  if (!DormantBotStore)
  {
    DormantBotStore = std::make_unique<UChunkDormantBotStore>();
  }
  return *DormantBotStore;
}

const UChunkDormantBotStore &UWorld::GetDormantBotStore() const
{
  if (!DormantBotStore)
  {
    DormantBotStore = std::make_unique<UChunkDormantBotStore>();
  }
  return *DormantBotStore;
}

UEncounterSpawner &UWorld::GetEncounterSpawner()
{
  if (!EncounterSpawner)
  {
    EncounterSpawner = std::make_unique<UEncounterSpawner>();
  }
  return *EncounterSpawner;
}

const UEncounterSpawner &UWorld::GetEncounterSpawner() const
{
  if (!EncounterSpawner)
  {
    EncounterSpawner = std::make_unique<UEncounterSpawner>();
  }
  return *EncounterSpawner;
}

UTradeService &UWorld::GetTradeService()
{
  if (!TradeService)
  {
    TradeService = std::make_unique<UTradeService>();
  }
  return *TradeService;
}

const UTradeService &UWorld::GetTradeService() const
{
  if (!TradeService)
  {
    TradeService = std::make_unique<UTradeService>();
  }
  return *TradeService;
}

UFishingService &UWorld::GetFishingService()
{
  if (!FishingService)
  {
    FishingService = std::make_unique<UFishingService>();
  }
  return *FishingService;
}

const UFishingService &UWorld::GetFishingService() const
{
  if (!FishingService)
  {
    FishingService = std::make_unique<UFishingService>();
  }
  return *FishingService;
}

UChunkRenderDemandStore &UWorld::GetRenderDemandStore()
{
  return MeshService->GetCache().GetRenderDemandStore();
}

const UChunkRenderDemandStore &UWorld::GetRenderDemandStore() const
{
  return MeshService->GetCache().GetRenderDemandStore();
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
    const RenderBackendSelection sel = SelectRenderBackend(caps);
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
  Atmosphere.ClearBiomeSampleCache();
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
  if (Streaming)
  {
    Streaming->ResetStreamerForWorldChange();
  }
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
  if (auto camera = GetCurrentCameraView())
  {
    CreatureHabitat habitat = CreatureHabitat::Terrestrial;
    CreatureLocomotionCapabilities camCaps =
        camera->GetLocomotionController().GetCapabilities();
    if (UCreature *controlled = GetControlledCreature())
    {
      if (const CreatureDefinition *def =
              GetCreatureDefinition(controlled->GetTypeId()))
      {
        habitat = def->habitat;
        camCaps = def->locomotion;
      }
    }
    const bool allowFlight = ModePolicy::AllowsFlight(GameMode, habitat);
    camCaps.canFly = allowFlight;
    camera->GetLocomotionController().SetCapabilities(camCaps);
    if (!allowFlight)
    {
      camera->SetFreeMove(false);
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

void UWorld::StartBreakSessionForCreature(CreatureId actorId,
                                          glm::ivec3 blockPos,
                                          float pendingWearDelta,
                                          std::string pendingToolId)
{
  if (!BreakService)
  {
    BreakService = std::make_unique<UBlockBreakService>();
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    StartBreakSession(blockPos, pendingWearDelta, std::move(pendingToolId));
    return;
  }
  BreakService->StartForCreature(actorId, blockPos, pendingWearDelta,
                                 std::move(pendingToolId));
  if (UCreature *actor = GetCreature(actorId))
  {
    const auto &inv = actor->GetInventory();
    const auto *entry = inv.GetActiveEntryRef();
    BreakService->BindSourceForCreature(
        actorId, inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex(),
        entry ? entry->instanceId : 0);
  }
}

void UWorld::CancelBreakSessionForCreature(CreatureId actorId)
{
  if (!BreakService)
  {
    return;
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    BreakService->Cancel();
    return;
  }
  BreakService->CancelForCreature(actorId);
}

void UWorld::TickBreakSessionForCreature(CreatureId actorId, float dt,
                                         float durationSeconds)
{
  if (!BreakService)
  {
    return;
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    BreakService->Tick(dt, durationSeconds);
    return;
  }
  BreakService->TickForCreature(actorId, dt, durationSeconds);
}

bool UWorld::CompleteBreakSessionForCreature(CreatureId actorId)
{
  if (!BreakService)
  {
    return false;
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    return BreakService->Complete(*this);
  }
  return BreakService->CompleteForCreature(*this, actorId);
}

float UWorld::GetBreakProgressForCreature(CreatureId actorId) const
{
  if (!BreakService)
  {
    return 0.f;
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    return BreakService->GetProgress();
  }
  return BreakService->GetProgressForCreature(actorId);
}

std::optional<glm::ivec3>
UWorld::GetBreakSessionBlockPosForCreature(CreatureId actorId) const
{
  if (!BreakService)
  {
    return std::nullopt;
  }
  if (actorId == 0 || actorId == GetControlledCreatureId())
  {
    return BreakService->GetBlockPos();
  }
  return BreakService->GetBlockPosForCreature(actorId);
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
  using clock = std::chrono::high_resolution_clock;
  const auto t_begin = clock::now();
  SimulationTick.RunPhysicsFrame(*this);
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
      std::chrono::duration<double, std::milli>(t_after_move - t_begin).count();
  PhysicsTelemetryData.BlockStepMs = block_ms;
  PhysicsTelemetryData.DrainStepMs = drain_ms;
  PhysicsTelemetryData.SimulationStepsThisFrame = 1;
  PhysicsTelemetryData.PhysicsStepMs =
      std::chrono::duration<double, std::milli>(t_end - t_begin).count();
  FrameTimings.DurationDoMovementMks = static_cast<uint64_t>(
      std::chrono::duration<double, std::micro>(t_end - t_begin).count());
}

void UWorld::SetWallFrameDelta(double seconds)
{
  WallFrameDeltaSec = seconds > 0.0 ? seconds : 0.0;
}

void UWorld::UpdateFrameHitchDiagnostics(double draw_scene_mks,
                                         double view_update_mks)
{
  FrameTimings.DurationDrawSceneMks = static_cast<uint64_t>(draw_scene_mks);
  FrameTimings.DurationViewUpdateMks = static_cast<uint64_t>(view_update_mks);
  const double sim_ms =
      (FrameTimings.DurationDoMovementMks + view_update_mks + draw_scene_mks) /
      1000.0;
  const double wall_ms =
      WallFrameDeltaSec > 0.0 ? WallFrameDeltaSec * 1000.0 : sim_ms;
  const double frameMs = std::max(sim_ms, wall_ms);
  MovementDiag.hitchDetected = frameMs > 50.0 ||
                               PhysicsTelemetryData.PhysicsStepMs > 50.0 ||
                               MovementDiag.deltaTime > 0.1f;
  MovementDiag.simMs = sim_ms;
  PhysicsTelemetryData.SimMsPrev = sim_ms;
  MovementDiag.swapWaitMs = FrameTimings.LastSwapWaitMs;
  MovementDiag.unaccountedMs = wall_ms - sim_ms - FrameTimings.LastSwapWaitMs;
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
  return FrameTimings.DurationDoMovementMks;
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
    const RenderBackendSelection sel = SelectRenderBackend(caps);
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

void UWorld::SetActiveDialogNpc(CreatureId npcId, CreatureId playerId)
{
  if (npcId == 0 || playerId == 0)
    return;
  ActiveDialogNpcs[npcId] = playerId;
}

void UWorld::ClearActiveDialogNpc(CreatureId npcId)
{
  if (npcId == 0)
    ActiveDialogNpcs.clear();
  else
    ActiveDialogNpcs.erase(npcId);
}

CreatureId UWorld::GetDialogPartnerForNpc(CreatureId npcId) const noexcept
{
  const auto it = ActiveDialogNpcs.find(npcId);
  return it == ActiveDialogNpcs.end() ? 0 : it->second;
}

void UWorld::PushHudMessage(std::string message)
{
  if (message.empty())
    return;
  if (PendingHudMessages.size() >= 16)
    PendingHudMessages.erase(PendingHudMessages.begin());
  PendingHudMessages.push_back(std::move(message));
}

std::string UWorld::ConsumePendingHudMessage()
{
  if (PendingHudMessages.empty())
    return {};
  std::string msg = std::move(PendingHudMessages.front());
  PendingHudMessages.erase(PendingHudMessages.begin());
  return msg;
}

void UWorld::SyncDoorStateVisual(const glm::ivec3 &basePos)
{
  if (SyncingDoorVisual || !BlockRegistry)
    return;
  DoorBlockState *door = BlockStates.GetDoorMutable(basePos);
  if (!door)
    return;

  struct Guard
  {
    bool &Flag;
    ~Guard() { Flag = false; }
  } guard{SyncingDoorVisual};
  SyncingDoorVisual = true;

  const auto isDoorBlockName = [](const std::string &n) -> bool
  {
    return n == "wooden_door" || n == "wooden_door_upper" ||
           n == "wooden_gate" || n == "trapdoor";
  };

  if (door->Open)
  {
    const std::string lowerName =
        BlockRegistry->GetTypeNameById(BlockWorld.GetBlock(basePos));
    if (door->SavedLowerBlock.empty() && isDoorBlockName(lowerName))
      door->SavedLowerBlock = lowerName;
    if (door->DoubleTall)
    {
      const glm::ivec3 upperPos = basePos + glm::ivec3(0, 1, 0);
      const std::string upperName =
          BlockRegistry->GetTypeNameById(BlockWorld.GetBlock(upperPos));
      if (door->SavedUpperBlock.empty())
      {
        if (upperName == "wooden_door_upper" || upperName == "wooden_door")
          door->SavedUpperBlock = upperName;
        else
          door->DoubleTall = false;
      }
      if (door->DoubleTall && isDoorBlockName(upperName))
        ReplaceBlockAt(upperPos, "air");
    }
    if (isDoorBlockName(lowerName))
      ReplaceBlockAt(basePos, "air");
  }
  else
  {
    // Do not slam the doorway shut on top of a player or bot standing inside.
    const CollisionVolume lowerVol{BlockCenter(basePos), glm::vec3(0.45f)};
    bool occupied = CheckCreatureCollisionVolume(lowerVol, 0);
    if (!occupied && door->DoubleTall && !door->SavedUpperBlock.empty())
    {
      const CollisionVolume upperVol{BlockCenter(basePos + glm::ivec3(0, 1, 0)),
                                     glm::vec3(0.45f)};
      occupied = CheckCreatureCollisionVolume(upperVol, 0);
    }
    if (occupied)
    {
      BlockStates.DeferDoorClose(basePos, 0.75f);
      return;
    }
    if (!door->SavedLowerBlock.empty() &&
        BlockWorld.GetBlock(basePos) == BLOCK_AIR)
    {
      ReplaceBlockAt(basePos, door->SavedLowerBlock);
    }
    if (door->DoubleTall && !door->SavedUpperBlock.empty())
    {
      const glm::ivec3 upperPos = basePos + glm::ivec3(0, 1, 0);
      if (BlockWorld.GetBlock(upperPos) == BLOCK_AIR)
        ReplaceBlockAt(upperPos, door->SavedUpperBlock);
    }
  }
}

} // namespace cutum
