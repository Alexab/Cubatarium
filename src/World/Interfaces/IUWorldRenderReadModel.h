#ifndef IU_WORLD_RENDER_READ_MODEL_H
#define IU_WORLD_RENDER_READ_MODEL_H

#include "Creatures/Player/PlayerCapsule.h"
#include "World/Atmosphere/WorldAtmosphereTypes.h"
#include "World/Collision/WorldCollision.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Diagnostics/WorldMovementDiagnostics.h"
#include "World/Environment/WeatherField.h"
#include "World/Interfaces/IURenderTelemetrySink.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/SceneLightSample.h"
#include "World/Physics/PhysicsProfile.h"
#include "World/Physics/PhysicsTelemetry.h"
#include "World/View/IUWorldCameraView.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>

namespace cutum
{

class CreatureDrawQueue;
class IULightingPipeline;
class UBlockRegistry;
class UBlockWorld;
class UCamera;
class UCreature;
class UCreaturePosePresenterRegistry;
class UItemDefinitionStorage;
class UUser;
class UWorld;
class UWorldMeshService;
struct CreatureDefinition;
struct ResolvedCreatureAppearance;

/// Read-only render facade over UWorld plus narrow frame-preparation and
/// telemetry hooks so Render passes never include World/Core/World.h.
class IUWorldRenderReadModel
{
public:
  virtual ~IUWorldRenderReadModel() = default;

  // Identity, camera, user, mesh service
  virtual const void *GetOwnerIdentity() const noexcept = 0;
  virtual std::shared_ptr<UCamera> GetCurrentUserCamera() const = 0;
  virtual ViewerPose GetViewerPose() const = 0;
  virtual std::string GetWorldName() const = 0;
  virtual std::string GetWorldFolderPath() const = 0;
  virtual const std::string &GetCurrentUserName() const = 0;
  virtual std::shared_ptr<UUser> GetCurrentUser() const = 0;
  virtual UWorldMeshService *TryGetMeshService() const = 0;
  virtual uint64_t GetStreamingFrameEpoch() const = 0;
  virtual glm::ivec3 GetPreferredLoadFocusBlock() const = 0;

  // BlockWorld, registry, procedural settings, fluids
  virtual bool IsBlockWorldReady() const = 0;
  virtual const UBlockWorld &GetBlockWorld() const = 0;
  virtual UBlockWorld &GetBlockWorldMutable() = 0;
  virtual const UBlockRegistry &GetBlockRegistry() const = 0;
  virtual UBlockRegistry &GetBlockRegistryMutable() = 0;
  virtual const ProceduralSettings &GetProceduralSettings() const = 0;
  virtual std::optional<int> FindHighestSolidY(int x, int z) const = 0;
  virtual float GetAltitudeAboveTerrain() const = 0;
  virtual bool IsCameraInsideFluid(const glm::vec3 &eye) const = 0;
  virtual bool HasNearbyFluidSurface(glm::ivec3 cameraBlock) const = 0;
  virtual FluidColumnSurface
  FindFluidColumnSurface(const glm::vec3 &eye) const = 0;
  virtual SampledFluidState
  SampleFluidPhysics(const glm::vec3 &eyePos,
                     const PlayerCapsule &cap) const = 0;

  // Atmosphere, weather, fog
  virtual const WorldEnvironmentState &GetEnvironmentState() const = 0;
  virtual const WorldLightingSettings &GetLightingSettings() const = 0;
  virtual std::string GetWeatherName() const = 0;
  virtual bool HasRegionalWeather() const = 0;
  virtual WeatherSample SampleWeatherAt(const glm::vec3 &pos) const = 0;
  virtual WeatherCoverageFieldRequest
  MakeWeatherCoverageFieldRequest() const = 0;
  virtual int GetEffectiveRenderDistance() const = 0;
  virtual int GetEffectiveFogRenderDistance() const = 0;
  virtual float GetEffectiveFogStartRatio() const = 0;
  virtual float GetEffectiveFogEndMarginBlocks(float baseMargin) const = 0;
  virtual float GetPresentedFogHorizonBlocks() const = 0;
  virtual float GetPresentedFogStartBlocks() const = 0;
  virtual bool GetNearWaterUnfinishedFog() const = 0;

  // Lighting & render readiness
  virtual const IULightingPipeline *GetLightingPipeline() const = 0;
  virtual IULightingPipeline *GetLightingPipelineMutable() = 0;
  virtual bool RequiresLightingLitGate() const = 0;
  virtual bool IsEnterLitGateActive() const = 0;
  virtual bool IsEnterFovLitPassActive() const = 0;
  virtual bool IsChunkSliceRenderReady(glm::ivec3 coord) const = 0;
  virtual bool IsColumnDrawOk(glm::ivec2 ground_xz) const = 0;
  virtual bool ShouldDrawProvisionalLightPreview(glm::ivec3 coord) const = 0;
  virtual SceneLightSample
  RequestSceneLightSample(glm::ivec3 cell, SceneLightConsumer consumer,
                          uint64_t consumer_identity = 0) = 0;
  virtual WorldItemDrawLight RequestItemDrawLight(glm::vec3 position,
                                                  uint64_t instance = 0) = 0;

  // Interaction, HUD, diagnostics read-only views
  virtual bool HasBreakSession() const = 0;
  virtual std::optional<glm::ivec3> GetBreakSessionBlockPos() const = 0;
  virtual float GetBreakProgress() const = 0;
  virtual bool IsBreakTargetInReach() const = 0;
  virtual glm::ivec3 GetBreakBlockPos() const = 0;
  virtual bool HasPlaceTarget() const = 0;
  virtual glm::ivec3 GetPlaceBlockPos() const = 0;
  virtual bool IsHoldingPlaceableBlock() const = 0;
  virtual size_t GetCachedBlockCount() const = 0;
  virtual size_t GetRenderInstanceCount() const = 0;
  virtual double GetWallFrameDelta() const = 0;
  virtual double GetLastSwapWaitMs() const = 0;
  virtual float GetLastMovementSpeed() const = 0;
  virtual double GetLastMovementFrameMs() const = 0;
  virtual int GetLastFluidMapDirtyChunks() const = 0;
  virtual const PhysicsTelemetry &GetPhysicsTelemetry() const = 0;
  virtual const PhysicsFeatureFlags &GetPhysicsFeatureFlags() const = 0;
  virtual PhysicsProfile GetPhysicsProfile() const = 0;
  virtual const WorldMovementDiagnostics &GetMovementDiagnostics() const = 0;

  // Creatures & world items presentation read-only access
  virtual const UCreature *GetControlledCreature() const = 0;
  virtual CreatureId GetControlledCreatureId() const = 0;
  virtual uint64_t GetCreatureGeneration() const = 0;
  virtual const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const = 0;
  virtual const UItemDefinitionStorage *GetItemDefinitionStorage() const = 0;
  virtual const UCreaturePosePresenterRegistry *
  GetPosePresenterRegistry() const = 0;
  virtual std::string ResolveAnimationTypeId(const UCreature &creature) const = 0;
  virtual std::shared_ptr<const ResolvedCreatureAppearance>
  GetResolvedAppearanceShared(const UCreature &creature) const = 0;
  virtual std::optional<float> QueryGroundFeetYUnder(int gx, int gz,
                                                     float refFeetY) const = 0;
  virtual void
  ForEachCreature(const std::function<void(UCreature &)> &fn) = 0;
  virtual void DrawWorldItems(CreatureDrawQueue &queue,
                              const glm::mat4 &viewProj, bool frustum_culling,
                              glm::vec3 camera, float max_distance,
                              bool local_light) = 0;
  virtual bool ResolveCarryContacts(const UCreature &actor, glm::vec3 &right,
                                    glm::vec3 &left) = 0;

  // Scoped frame-preparation & presentation callbacks
  virtual IURenderTelemetrySink *GetTelemetrySink() = 0;
  virtual void EnsureDefaultCelestialBodies() = 0;
  virtual void RefreshSceneLightSampleBeforePaint(glm::ivec3 cameraBlock) = 0;
  virtual void RefreshSkyVisualStateForRender() = 0;
  virtual void InvalidateChunkSliceRenderReadyMemo() = 0;
  virtual void UpdateChunkWeatherState(glm::ivec3 chunk_coord,
                                       const WeatherSample &weather) = 0;
  virtual void ResolveActiveCameraRenderPose(IUWorldCameraView &camera,
                                             float dt) = 0;
  virtual void ApplyCreatureHitFlash(CreatureId id, float strength) = 0;
};

std::unique_ptr<IUWorldRenderReadModel>
CreateWorldRenderReadModel(std::shared_ptr<UWorld> world);

} // namespace cutum

#endif
