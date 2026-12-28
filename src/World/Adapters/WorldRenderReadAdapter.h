#ifndef WORLD_RENDER_READ_ADAPTER_H
#define WORLD_RENDER_READ_ADAPTER_H

#include "World/Interfaces/IURenderTelemetrySink.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include <memory>

namespace cutum
{

class UWorld;

/// Bridges UWorld to IUWorldRenderReadModel and IURenderTelemetrySink so Render
/// never includes World/Core/World.h. Supports both shared ownership (used by
/// UGeometryEngine) and non-owning stack views (used by App and test fixtures).
class UWorldRenderReadAdapter : public IUWorldRenderReadModel,
                                public IURenderTelemetrySink
{
public:
  explicit UWorldRenderReadAdapter(std::shared_ptr<UWorld> world);
  explicit UWorldRenderReadAdapter(UWorld &world) noexcept;
  explicit UWorldRenderReadAdapter(const UWorld &world) noexcept;

  // IUWorldRenderReadModel
  const void *GetOwnerIdentity() const noexcept override;
  std::shared_ptr<UCamera> GetCurrentUserCamera() const override;
  ViewerPose GetViewerPose() const override;
  std::string GetWorldName() const override;
  std::string GetWorldFolderPath() const override;
  const std::string &GetCurrentUserName() const override;
  std::shared_ptr<UUser> GetCurrentUser() const override;
  UWorldMeshService *TryGetMeshService() const override;
  uint64_t GetStreamingFrameEpoch() const override;
  glm::ivec3 GetPreferredLoadFocusBlock() const override;

  bool IsBlockWorldReady() const override;
  const UBlockWorld &GetBlockWorld() const override;
  UBlockWorld &GetBlockWorldMutable() override;
  const UBlockRegistry &GetBlockRegistry() const override;
  UBlockRegistry &GetBlockRegistryMutable() override;
  const ProceduralSettings &GetProceduralSettings() const override;
  std::optional<int> FindHighestSolidY(int x, int z) const override;
  float GetAltitudeAboveTerrain() const override;
  bool IsCameraInsideFluid(const glm::vec3 &eye) const override;
  bool HasNearbyFluidSurface(glm::ivec3 cameraBlock) const override;
  FluidColumnSurface
  FindFluidColumnSurface(const glm::vec3 &eye) const override;
  SampledFluidState SampleFluidPhysics(const glm::vec3 &eyePos,
                                       const PlayerCapsule &cap) const override;

  const WorldEnvironmentState &GetEnvironmentState() const override;
  const WorldLightingSettings &GetLightingSettings() const override;
  std::string GetWeatherName() const override;
  bool HasRegionalWeather() const override;
  WeatherSample SampleWeatherAt(const glm::vec3 &pos) const override;
  WeatherCoverageFieldRequest MakeWeatherCoverageFieldRequest() const override;
  int GetEffectiveRenderDistance() const override;
  int GetEffectiveFogRenderDistance() const override;
  float GetEffectiveFogStartRatio() const override;
  float GetEffectiveFogEndMarginBlocks(float baseMargin) const override;
  float GetPresentedFogHorizonBlocks() const override;
  float GetPresentedFogStartBlocks() const override;
  bool GetNearWaterUnfinishedFog() const override;

  const IULightingPipeline *GetLightingPipeline() const override;
  IULightingPipeline *GetLightingPipelineMutable() override;
  bool RequiresLightingLitGate() const override;
  bool IsEnterLitGateActive() const override;
  bool IsEnterFovLitPassActive() const override;
  bool IsChunkSliceRenderReady(glm::ivec3 coord) const override;
  bool IsColumnDrawOk(glm::ivec2 ground_xz) const override;
  bool ShouldDrawProvisionalLightPreview(glm::ivec3 coord) const override;
  SceneLightSample RequestSceneLightSample(glm::ivec3 cell,
                                           SceneLightConsumer consumer,
                                           uint64_t consumer_identity) override;
  WorldItemDrawLight RequestItemDrawLight(glm::vec3 position,
                                          uint64_t instance) override;

  bool HasBreakSession() const override;
  std::optional<glm::ivec3> GetBreakSessionBlockPos() const override;
  float GetBreakProgress() const override;
  bool IsBreakTargetInReach() const override;
  glm::ivec3 GetBreakBlockPos() const override;
  bool HasPlaceTarget() const override;
  glm::ivec3 GetPlaceBlockPos() const override;
  bool IsHoldingPlaceableBlock() const override;
  size_t GetCachedBlockCount() const override;
  size_t GetRenderInstanceCount() const override;
  double GetWallFrameDelta() const override;
  double GetLastSwapWaitMs() const override;
  float GetLastMovementSpeed() const override;
  double GetLastMovementFrameMs() const override;
  int GetLastFluidMapDirtyChunks() const override;
  const PhysicsTelemetry &GetPhysicsTelemetry() const override;
  const PhysicsFeatureFlags &GetPhysicsFeatureFlags() const override;
  PhysicsProfile GetPhysicsProfile() const override;
  const WorldMovementDiagnostics &GetMovementDiagnostics() const override;

  const UCreature *GetControlledCreature() const override;
  CreatureId GetControlledCreatureId() const override;
  uint64_t GetCreatureGeneration() const override;
  const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const override;
  const UItemDefinitionStorage *GetItemDefinitionStorage() const override;
  const UCreaturePosePresenterRegistry *
  GetPosePresenterRegistry() const override;
  std::string
  ResolveAnimationTypeId(const UCreature &creature) const override;
  std::shared_ptr<const ResolvedCreatureAppearance>
  GetResolvedAppearanceShared(const UCreature &creature) const override;
  std::optional<float> QueryGroundFeetYUnder(int gx, int gz,
                                             float refFeetY) const override;
  void ForEachCreature(const std::function<void(UCreature &)> &fn) override;
  void DrawWorldItems(CreatureDrawQueue &queue, const glm::mat4 &viewProj,
                      bool frustum_culling, glm::vec3 camera,
                      float max_distance, bool local_light) override;
  bool ResolveCarryContacts(const UCreature &actor, glm::vec3 &right,
                            glm::vec3 &left) override;

  IURenderTelemetrySink *GetTelemetrySink() override;
  void EnsureDefaultCelestialBodies() override;
  void RefreshSceneLightSampleBeforePaint(glm::ivec3 cameraBlock) override;
  void RefreshSkyVisualStateForRender() override;
  void InvalidateChunkSliceRenderReadyMemo() override;
  void UpdateChunkWeatherState(glm::ivec3 chunk_coord,
                               const WeatherSample &weather) override;
  void ResolveActiveCameraRenderPose(IUWorldCameraView &camera,
                                     float dt) override;
  void ApplyCreatureHitFlash(CreatureId id, float strength) override;

  // IURenderTelemetrySink
  void ResetGpuDrawFrameCounters() override;
  void RecordUnderfeetOpaquePresent(bool present) override;
  void RecordFluidMapStats(double cpu_ms, double gpu_ms,
                           int dirty_chunks_pending,
                           bool full_rebuild) override;
  void RecordPostSceneMs(double ms) override;
  void UpdateFrameHitchDiagnostics(uint64_t draw_scene_mks,
                                   double view_duration_ms) override;
  PhysicsTelemetry &GetRenderFrameTelemetrySink() override;

private:
  std::shared_ptr<UWorld> OwnedWorld;
  UWorld *MutableWorld{nullptr};
  const UWorld *ConstWorld{nullptr};
};

} // namespace cutum

#endif
