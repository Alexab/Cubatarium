#include "World/Adapters/WorldRenderReadAdapter.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Visual/CarryPresentation.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Mesh/WorldMeshService.h"

namespace cutum
{

namespace
{

const std::string &EmptyString()
{
  static const std::string kEmpty;
  return kEmpty;
}

const WorldEnvironmentState &EmptyEnvironmentState()
{
  static const WorldEnvironmentState kEmpty{};
  return kEmpty;
}

const WorldLightingSettings &EmptyLightingSettings()
{
  static const WorldLightingSettings kEmpty{};
  return kEmpty;
}

const ProceduralSettings &EmptyProceduralSettings()
{
  static const ProceduralSettings kEmpty{};
  return kEmpty;
}

const PhysicsTelemetry &EmptyPhysicsTelemetry()
{
  static const PhysicsTelemetry kEmpty{};
  return kEmpty;
}

PhysicsTelemetry &DummyMutablePhysicsTelemetry()
{
  static thread_local PhysicsTelemetry kDummy{};
  return kDummy;
}

const PhysicsFeatureFlags &EmptyPhysicsFeatureFlags()
{
  static const PhysicsFeatureFlags kEmpty{};
  return kEmpty;
}

const WorldMovementDiagnostics &EmptyMovementDiagnostics()
{
  static const WorldMovementDiagnostics kEmpty{};
  return kEmpty;
}

} // namespace

UWorldRenderReadAdapter::UWorldRenderReadAdapter(std::shared_ptr<UWorld> world)
    : OwnedWorld(std::move(world)), MutableWorld(OwnedWorld.get()),
      ConstWorld(OwnedWorld.get())
{
}

UWorldRenderReadAdapter::UWorldRenderReadAdapter(UWorld &world) noexcept
    : MutableWorld(&world), ConstWorld(&world)
{
}

UWorldRenderReadAdapter::UWorldRenderReadAdapter(const UWorld &world) noexcept
    : MutableWorld(nullptr), ConstWorld(&world)
{
}

const void *UWorldRenderReadAdapter::GetOwnerIdentity() const noexcept
{
  return ConstWorld;
}

std::shared_ptr<UCamera> UWorldRenderReadAdapter::GetCurrentUserCamera() const
{
  return ConstWorld ? ConstWorld->GetCurrentUserCamera() : nullptr;
}

ViewerPose UWorldRenderReadAdapter::GetViewerPose() const
{
  if (const auto view =
          ConstWorld ? ConstWorld->GetCurrentCameraView() : nullptr)
  {
    return view->CaptureViewerPose();
  }
  return ViewerPose{};
}

std::string UWorldRenderReadAdapter::GetWorldName() const
{
  return ConstWorld ? ConstWorld->GetWorldName() : std::string{};
}

std::string UWorldRenderReadAdapter::GetWorldFolderPath() const
{
  return ConstWorld ? ConstWorld->GetWorldFolderPath() : std::string{};
}

const std::string &UWorldRenderReadAdapter::GetCurrentUserName() const
{
  return ConstWorld ? ConstWorld->GetCurrentUserName() : EmptyString();
}

std::shared_ptr<UUser> UWorldRenderReadAdapter::GetCurrentUser() const
{
  return ConstWorld ? ConstWorld->GetCurrentUser() : nullptr;
}

UWorldMeshService *UWorldRenderReadAdapter::TryGetMeshService() const
{
  return MutableWorld ? &MutableWorld->GetMeshService() : nullptr;
}

uint64_t UWorldRenderReadAdapter::GetStreamingFrameEpoch() const
{
  return ConstWorld ? ConstWorld->GetStreamingFrameEpoch() : 0;
}

glm::ivec3 UWorldRenderReadAdapter::GetPreferredLoadFocusBlock() const
{
  return ConstWorld ? ConstWorld->GetPreferredLoadFocusBlock()
                    : glm::ivec3(0);
}

bool UWorldRenderReadAdapter::IsBlockWorldReady() const
{
  return ConstWorld ? ConstWorld->IsBlockWorldReady() : false;
}

const UBlockWorld &UWorldRenderReadAdapter::GetBlockWorld() const
{
  return ConstWorld->GetBlockWorld();
}

UBlockWorld &UWorldRenderReadAdapter::GetBlockWorldMutable()
{
  return MutableWorld->GetBlockWorld();
}

const UBlockRegistry &UWorldRenderReadAdapter::GetBlockRegistry() const
{
  return ConstWorld->GetBlockRegistry();
}

UBlockRegistry &UWorldRenderReadAdapter::GetBlockRegistryMutable()
{
  return MutableWorld->GetBlockRegistry();
}

const ProceduralSettings &
UWorldRenderReadAdapter::GetProceduralSettings() const
{
  return ConstWorld ? ConstWorld->GetProceduralSettings()
                    : EmptyProceduralSettings();
}

std::optional<int> UWorldRenderReadAdapter::FindHighestSolidY(int x,
                                                              int z) const
{
  return ConstWorld ? ConstWorld->FindHighestSolidY(x, z) : std::nullopt;
}

float UWorldRenderReadAdapter::GetAltitudeAboveTerrain() const
{
  return ConstWorld ? ConstWorld->GetAltitudeAboveTerrain() : 0.0f;
}

bool UWorldRenderReadAdapter::IsCameraInsideFluid(const glm::vec3 &eye) const
{
  return ConstWorld ? ConstWorld->IsCameraInsideFluid(eye) : false;
}

bool UWorldRenderReadAdapter::HasNearbyFluidSurface(
    glm::ivec3 cameraBlock) const
{
  return ConstWorld ? ConstWorld->HasNearbyFluidSurface(cameraBlock) : false;
}

FluidColumnSurface
UWorldRenderReadAdapter::FindFluidColumnSurface(const glm::vec3 &eye) const
{
  return ConstWorld ? ConstWorld->FindFluidColumnSurface(eye)
                    : FluidColumnSurface{};
}

SampledFluidState
UWorldRenderReadAdapter::SampleFluidPhysics(const glm::vec3 &eyePos,
                                            const PlayerCapsule &cap) const
{
  return ConstWorld ? ConstWorld->SampleFluidPhysics(eyePos, cap)
                    : SampledFluidState{};
}

const WorldEnvironmentState &
UWorldRenderReadAdapter::GetEnvironmentState() const
{
  return ConstWorld ? ConstWorld->GetEnvironmentState()
                    : EmptyEnvironmentState();
}

const WorldLightingSettings &
UWorldRenderReadAdapter::GetLightingSettings() const
{
  return ConstWorld ? ConstWorld->GetLightingSettings()
                    : EmptyLightingSettings();
}

std::string UWorldRenderReadAdapter::GetWeatherName() const
{
  return ConstWorld ? ConstWorld->GetWeatherName() : std::string{};
}

bool UWorldRenderReadAdapter::HasRegionalWeather() const
{
  return ConstWorld ? ConstWorld->HasRegionalWeather() : false;
}

WeatherSample
UWorldRenderReadAdapter::SampleWeatherAt(const glm::vec3 &pos) const
{
  return ConstWorld ? ConstWorld->SampleWeatherAt(pos) : WeatherSample{};
}

WeatherCoverageFieldRequest
UWorldRenderReadAdapter::MakeWeatherCoverageFieldRequest() const
{
  return ConstWorld ? ConstWorld->MakeWeatherCoverageFieldRequest()
                    : WeatherCoverageFieldRequest{};
}

int UWorldRenderReadAdapter::GetEffectiveRenderDistance() const
{
  return ConstWorld ? ConstWorld->GetEffectiveRenderDistance() : 0;
}

int UWorldRenderReadAdapter::GetEffectiveFogRenderDistance() const
{
  return ConstWorld ? ConstWorld->GetEffectiveFogRenderDistance() : 0;
}

float UWorldRenderReadAdapter::GetEffectiveFogStartRatio() const
{
  return ConstWorld ? ConstWorld->GetEffectiveFogStartRatio() : 0.0f;
}

float UWorldRenderReadAdapter::GetEffectiveFogEndMarginBlocks(
    float baseMargin) const
{
  return ConstWorld ? ConstWorld->GetEffectiveFogEndMarginBlocks(baseMargin)
                    : baseMargin;
}

float UWorldRenderReadAdapter::GetPresentedFogHorizonBlocks() const
{
  return ConstWorld ? ConstWorld->GetPresentedFogHorizonBlocks() : 0.0f;
}

float UWorldRenderReadAdapter::GetPresentedFogStartBlocks() const
{
  return ConstWorld ? ConstWorld->GetPresentedFogStartBlocks() : 0.0f;
}

bool UWorldRenderReadAdapter::GetNearWaterUnfinishedFog() const
{
  return ConstWorld ? ConstWorld->GetNearWaterUnfinishedFog() : false;
}

const IULightingPipeline *UWorldRenderReadAdapter::GetLightingPipeline() const
{
  return ConstWorld ? &ConstWorld->GetLightingPipeline() : nullptr;
}

IULightingPipeline *UWorldRenderReadAdapter::GetLightingPipelineMutable()
{
  return MutableWorld ? &MutableWorld->GetLightingPipeline() : nullptr;
}

bool UWorldRenderReadAdapter::RequiresLightingLitGate() const
{
  return ConstWorld ? ConstWorld->RequiresLightingLitGate() : false;
}

bool UWorldRenderReadAdapter::IsEnterLitGateActive() const
{
  return ConstWorld ? ConstWorld->IsEnterLitGateActive() : false;
}

bool UWorldRenderReadAdapter::IsEnterFovLitPassActive() const
{
  return ConstWorld ? ConstWorld->IsEnterFovLitPassActive() : false;
}

bool UWorldRenderReadAdapter::IsChunkSliceRenderReady(glm::ivec3 coord) const
{
  return ConstWorld ? ConstWorld->IsChunkSliceRenderReady(coord) : false;
}

bool UWorldRenderReadAdapter::IsColumnDrawOk(glm::ivec2 ground_xz) const
{
  return ConstWorld ? ConstWorld->GetColumnRenderableState(ground_xz).draw_ok
                    : false;
}

bool UWorldRenderReadAdapter::ShouldDrawProvisionalLightPreview(
    glm::ivec3 coord) const
{
  return ConstWorld ? ConstWorld->ShouldDrawProvisionalLightPreview(coord)
                    : false;
}

SceneLightSample UWorldRenderReadAdapter::RequestSceneLightSample(
    glm::ivec3 cell, SceneLightConsumer consumer, uint64_t consumer_identity)
{
  return MutableWorld ? MutableWorld->RequestSceneLightSample(
                            cell, consumer, consumer_identity)
                      : SceneLightSample{};
}

WorldItemDrawLight
UWorldRenderReadAdapter::RequestItemDrawLight(glm::vec3 position,
                                              uint64_t instance)
{
  return MutableWorld
             ? UWorldItemSystem::RequestDrawLight(*MutableWorld, position,
                                                  instance)
             : WorldItemDrawLight{};
}

bool UWorldRenderReadAdapter::HasBreakSession() const
{
  return ConstWorld ? ConstWorld->HasBreakSession() : false;
}

std::optional<glm::ivec3>
UWorldRenderReadAdapter::GetBreakSessionBlockPos() const
{
  return ConstWorld ? ConstWorld->GetBreakSessionBlockPos() : std::nullopt;
}

float UWorldRenderReadAdapter::GetBreakProgress() const
{
  return ConstWorld ? ConstWorld->GetBreakProgress() : 0.0f;
}

bool UWorldRenderReadAdapter::IsBreakTargetInReach() const
{
  return ConstWorld ? ConstWorld->IsBreakTargetInReach() : false;
}

glm::ivec3 UWorldRenderReadAdapter::GetBreakBlockPos() const
{
  return ConstWorld ? ConstWorld->GetBreakBlockPos() : glm::ivec3(0);
}

bool UWorldRenderReadAdapter::HasPlaceTarget() const
{
  return ConstWorld ? ConstWorld->HasPlaceTarget() : false;
}

glm::ivec3 UWorldRenderReadAdapter::GetPlaceBlockPos() const
{
  return ConstWorld ? ConstWorld->GetPlaceBlockPos() : glm::ivec3(0);
}

bool UWorldRenderReadAdapter::IsHoldingPlaceableBlock() const
{
  return ConstWorld ? ConstWorld->IsHoldingPlaceableBlock() : false;
}

size_t UWorldRenderReadAdapter::GetCachedBlockCount() const
{
  return ConstWorld ? ConstWorld->GetCachedBlockCount() : 0;
}

size_t UWorldRenderReadAdapter::GetRenderInstanceCount() const
{
  return ConstWorld ? ConstWorld->GetRenderInstanceCount() : 0;
}

double UWorldRenderReadAdapter::GetWallFrameDelta() const
{
  return ConstWorld ? ConstWorld->GetWallFrameDelta() : 0.0;
}

double UWorldRenderReadAdapter::GetLastSwapWaitMs() const
{
  return ConstWorld ? ConstWorld->GetLastSwapWaitMs() : 0.0;
}

float UWorldRenderReadAdapter::GetLastMovementSpeed() const
{
  return ConstWorld ? ConstWorld->GetLastMovementSpeed() : 0.0f;
}

double UWorldRenderReadAdapter::GetLastMovementFrameMs() const
{
  return ConstWorld ? ConstWorld->GetLastMovementFrameMs() : 0.0;
}

int UWorldRenderReadAdapter::GetLastFluidMapDirtyChunks() const
{
  return ConstWorld ? ConstWorld->GetLastFluidMapDirtyChunks() : 0;
}

const PhysicsTelemetry &UWorldRenderReadAdapter::GetPhysicsTelemetry() const
{
  return ConstWorld ? ConstWorld->GetPhysicsTelemetry()
                    : EmptyPhysicsTelemetry();
}

const PhysicsFeatureFlags &
UWorldRenderReadAdapter::GetPhysicsFeatureFlags() const
{
  return ConstWorld ? ConstWorld->GetPhysicsFeatureFlags()
                    : EmptyPhysicsFeatureFlags();
}

PhysicsProfile UWorldRenderReadAdapter::GetPhysicsProfile() const
{
  return ConstWorld ? ConstWorld->GetPhysicsProfile() : PhysicsProfile{};
}

const WorldMovementDiagnostics &
UWorldRenderReadAdapter::GetMovementDiagnostics() const
{
  return ConstWorld ? ConstWorld->GetMovementDiagnostics()
                    : EmptyMovementDiagnostics();
}

const UCreature *UWorldRenderReadAdapter::GetControlledCreature() const
{
  return ConstWorld ? ConstWorld->GetControlledCreature() : nullptr;
}

CreatureId UWorldRenderReadAdapter::GetControlledCreatureId() const
{
  return ConstWorld ? ConstWorld->GetControlledCreatureId() : 0;
}

uint64_t UWorldRenderReadAdapter::GetCreatureGeneration() const
{
  return ConstWorld ? ConstWorld->GetCreatureGeneration() : 0;
}

const CreatureDefinition *
UWorldRenderReadAdapter::GetCreatureDefinition(const std::string &typeId) const
{
  return ConstWorld ? ConstWorld->GetCreatureDefinition(typeId) : nullptr;
}

const UItemDefinitionStorage *
UWorldRenderReadAdapter::GetItemDefinitionStorage() const
{
  return ConstWorld ? ConstWorld->GetItemDefinitionStorage() : nullptr;
}

const UCreaturePosePresenterRegistry *
UWorldRenderReadAdapter::GetPosePresenterRegistry() const
{
  return ConstWorld ? &ConstWorld->GetPosePresenterRegistry() : nullptr;
}

std::string
UWorldRenderReadAdapter::ResolveAnimationTypeId(const UCreature &creature) const
{
  return ConstWorld ? ConstWorld->ResolveAnimationTypeId(creature)
                    : std::string{};
}

std::shared_ptr<const ResolvedCreatureAppearance>
UWorldRenderReadAdapter::GetResolvedAppearanceShared(
    const UCreature &creature) const
{
  return ConstWorld ? ConstWorld->GetResolvedAppearanceShared(creature)
                    : nullptr;
}

std::optional<float>
UWorldRenderReadAdapter::QueryGroundFeetYUnder(int gx, int gz,
                                               float refFeetY) const
{
  return ConstWorld ? ConstWorld->QueryGroundFeetYUnder(gx, gz, refFeetY)
                    : std::nullopt;
}

void UWorldRenderReadAdapter::ForEachCreature(
    const std::function<void(UCreature &)> &fn)
{
  if (MutableWorld)
  {
    MutableWorld->ForEachCreature(fn);
  }
}

void UWorldRenderReadAdapter::DrawWorldItems(CreatureDrawQueue &queue,
                                             const glm::mat4 &viewProj,
                                             bool frustum_culling,
                                             glm::vec3 camera,
                                             float max_distance,
                                             bool local_light)
{
  if (MutableWorld)
  {
    UWorldItemSystem::Instance().Draw(*MutableWorld, queue, viewProj,
                                      frustum_culling, camera, max_distance,
                                      local_light);
  }
}

bool UWorldRenderReadAdapter::ResolveCarryContacts(const UCreature &actor,
                                                   glm::vec3 &right,
                                                   glm::vec3 &left)
{
  return MutableWorld
             ? cutum::ResolveCarryContacts(*MutableWorld, actor, right, left)
             : false;
}

IURenderTelemetrySink *UWorldRenderReadAdapter::GetTelemetrySink()
{
  return MutableWorld ? this : nullptr;
}

void UWorldRenderReadAdapter::EnsureDefaultCelestialBodies()
{
  if (MutableWorld)
  {
    MutableWorld->EnsureDefaultCelestialBodies();
  }
}

void UWorldRenderReadAdapter::RefreshSceneLightSampleBeforePaint(
    glm::ivec3 cameraBlock)
{
  if (MutableWorld)
  {
    MutableWorld->RefreshSceneLightSampleBeforePaint(cameraBlock);
  }
}

void UWorldRenderReadAdapter::RefreshSkyVisualStateForRender()
{
  if (MutableWorld)
  {
    MutableWorld->RefreshSkyVisualStateForRender();
  }
}

void UWorldRenderReadAdapter::InvalidateChunkSliceRenderReadyMemo()
{
  if (MutableWorld)
  {
    MutableWorld->InvalidateChunkSliceRenderReadyMemo();
  }
}

void UWorldRenderReadAdapter::UpdateChunkWeatherState(
    glm::ivec3 chunk_coord, const WeatherSample &weather)
{
  if (MutableWorld)
  {
    MutableWorld->UpdateChunkWeatherState(chunk_coord, weather);
  }
}

void UWorldRenderReadAdapter::ResolveActiveCameraRenderPose(
    IUWorldCameraView &camera, float dt)
{
  if (ConstWorld)
  {
    camera.ResolveRenderCamera(*ConstWorld, dt);
  }
}

void UWorldRenderReadAdapter::ApplyCreatureHitFlash(CreatureId id,
                                                    float strength)
{
  if (MutableWorld)
  {
    if (UCreature *creature = MutableWorld->GetCreature(id))
    {
      creature->AddHitFlash(strength);
    }
  }
}

void UWorldRenderReadAdapter::ResetGpuDrawFrameCounters()
{
  if (MutableWorld)
  {
    auto &tele = MutableWorld->GetPhysicsTelemetryMutable();
    tele.GpuDrawCmds = 0;
    tele.GpuCullIndirect = 0.0;
    tele.GpuMeshVboDispatch = 0;
  }
}

void UWorldRenderReadAdapter::RecordUnderfeetOpaquePresent(bool present)
{
  if (!MutableWorld)
  {
    return;
  }
  auto &phys = MutableWorld->GetPhysicsTelemetryMutable();
  phys.UnderfeetOpaquePresent = present ? 1 : 0;
  phys.UnderfeetOpaquePresentRaw = present ? 1 : 0;
  phys.UnderfeetOpaquePresentLatched = present ? 1 : 0;
  if (present)
  {
    phys.UnderfeetHasMesh = 1;
    if (phys.UnderfeetReason ==
            static_cast<int>(
                ColumnRenderableState::BlockReason::NotReadyState) ||
        phys.UnderfeetReason ==
            static_cast<int>(ColumnRenderableState::BlockReason::NotLoaded))
    {
      phys.UnderfeetReason =
          static_cast<int>(ColumnRenderableState::BlockReason::None);
    }
  }
}

void UWorldRenderReadAdapter::RecordFluidMapStats(double cpu_ms, double gpu_ms,
                                                  int dirty_chunks_pending,
                                                  bool full_rebuild)
{
  if (MutableWorld)
  {
    MutableWorld->SetLastFluidMapCpuMs(cpu_ms);
    MutableWorld->SetLastFluidMapGpuMs(gpu_ms);
    MutableWorld->SetLastFluidMapDirtyChunks(dirty_chunks_pending);
    MutableWorld->SetLastFluidMapFullRebuild(full_rebuild);
  }
}

void UWorldRenderReadAdapter::RecordPostSceneMs(double ms)
{
  if (MutableWorld)
  {
    MutableWorld->SetLastPostSceneMs(ms);
  }
}

void UWorldRenderReadAdapter::UpdateFrameHitchDiagnostics(
    uint64_t draw_scene_mks, double view_duration_ms)
{
  if (MutableWorld)
  {
    MutableWorld->UpdateFrameHitchDiagnostics(draw_scene_mks, view_duration_ms);
  }
}

PhysicsTelemetry &UWorldRenderReadAdapter::GetRenderFrameTelemetrySink()
{
  return MutableWorld ? MutableWorld->GetPhysicsTelemetryMutable()
                      : DummyMutablePhysicsTelemetry();
}

std::unique_ptr<IUWorldRenderReadModel>
CreateWorldRenderReadModel(std::shared_ptr<UWorld> world)
{
  return std::make_unique<UWorldRenderReadAdapter>(std::move(world));
}

} // namespace cutum
