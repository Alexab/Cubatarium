#include "App/Diagnostics/DiagnosticCameraStep.h"
#include "Render/Engine/RenderStoredCallbacks.h"
#include "Core/Memory/RootStorageSource.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Diagnostics/GeometryForensicProbes.h"
#include "Render/Engine/GpuPassTimer.h"
#include "Render/Engine/RenderThreadState.h"
#include "Render/Mesh/PackedDrawRange.h"
#include "Render/Lighting/RetainedSectionLightDraw.h"
#include <map>
#include <tuple>
#include <fstream>
#include "App/Platform/Log.h"
#include "App/Settings/GraphicsQualityProfile.h"
#include "Blocks/BlockCatalogQueries.h"
#include "World/Physics/FluidKindPresetUtil.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Player/User.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/CreatureVisibility.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Pose/CreaturePoseParams.h"
#include "Pose/IUCreaturePosePresenter.h"
#include "Render/Backend/AndroidGpuPolicy.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Backend/DesktopCompute.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Camera/Frustum.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Render/Effects/InfluenceFxSystem.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/FluidUnderwaterFogLogic.h"
#include "Render/Engine/FullTransparentFieldAudit.h"
#include "Render/Diagnostics/WestWetPacketObservation.h"
#include "Render/Diagnostics/WestTransparentPacketObservation.h"
#include "Render/Engine/FramebufferSurfaceCell.h"
#include "Render/Engine/PixelProbeSection.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/HorizonFogColor.h"
#include "Render/Engine/IUFluidSurfaceProvider.h"
#include "Render/Engine/IUMeshGpuStore.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/RgbReferenceMaterialCapture.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/GlIncludes.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GpuMeshSlotAllocator.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Mesh/IUChunkCull.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/PackedQuadGeometry.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Pipeline/GlVertexBufferScope.h"
#include "Render/Pipeline/GreedyDrawCategory.h"
#include "Render/Pipeline/GreedyTransparentPipeline.h"
#include "Render/Pipeline/GreedyTransparentSort.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Diagnostics/ScopedPhase.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Physics/LiquidDebugTrace.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/View/DistanceFog.h"
#include "World/View/ViewRayMath.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

using namespace render_diagnostics;

namespace
{
float EnvironmentSkyLightScale(const UWorld::EnvironmentState &env)
{
  return SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                                  env.PrecipitationIntensity);
}

/// Per-chunk eased exit from the provisional light preview. The preview shows
/// dark/unsettled meshes at an ambient floor; snapping from that floor to the
/// real baked light read as a brightness blink on whole groups of blocks. The
/// returned fade is 1 right after the chunk leaves preview and eases to 0.
struct LightPreviewUniforms
{
  float override_value{0.0f};
  float fade{0.0f};
};

long long gLightPreviewRawToggles = 0;
long long gLightPreviewShownToggles = 0;

LightPreviewUniforms ComputeLightPreviewUniforms(const UWorld *world,
                                                 glm::ivec3 coord)
{
  using State=detail::LightPreviewState;
  auto &states=detail::CallingRenderThreadState().PreviewStates();
  auto &last_epoch=detail::CallingRenderThreadState().PreviewEpoch;
  LightPreviewUniforms out;
  if (!world)
  {
    return out;
  }
  static const auto t0 = std::chrono::steady_clock::now();
  const double now =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
          .count();
  const bool raw = world->ShouldDrawProvisionalLightPreview(coord);
  const auto found = states.find(coord);
  if (!raw && found == states.end())
  {
    return out; // never previewed: nothing to ease
  }
  if (states.size() > 8192)
  {
    states.clear();
  }
  const bool first_sight = states.find(coord) == states.end();
  State &state = states[coord];
  if (first_sight)
  {
    state.shown = raw;
    state.raw = raw;
    state.last_change = now;
  }
  // The preview policy follows repair ownership, which flips on and off while
  // light/mesh work is scheduled around a chunk. Showing every flip makes the
  // dark faces of the chunk (the only ones the preview changes) blink between
  // their real level and the ambient floor. Debounce: a change must persist
  // before it is applied and may not follow the previous change too quickly.
  // A chunk that was never drawn before takes the raw value immediately.
  if (raw != state.raw)
  {
    ++gLightPreviewRawToggles;
    state.raw = raw;
  }
  if (raw == state.shown)
  {
    state.pending_since = -1.0;
  }
  else
  {
    if (state.pending_since < 0.0)
    {
      state.pending_since = now;
    }
    constexpr double kPersistSeconds = 0.5;
    constexpr double kMinDwellSeconds = 0.75;
    if (now - state.pending_since >= kPersistSeconds &&
        now - state.last_change >= kMinDwellSeconds)
    {
      state.shown = raw;
      state.last_change = now;
      state.pending_since = -1.0;
      ++gLightPreviewShownToggles;
      state.fade_start = raw ? -1.0 : now;
    }
  }
  const bool preview = state.shown;
  out.override_value = preview ? 1.0f : 0.0f;
  constexpr double kFadeSeconds = 0.6;
  if (!preview && state.fade_start >= 0.0)
  {
    const double t = (now - state.fade_start) / kFadeSeconds;
    out.fade = t >= 1.0 ? 0.0f : static_cast<float>(1.0 - t);
  }
  static const bool no_fade = std::getenv("CUBA_NO_PREVIEW_FADE") != nullptr;
  if (no_fade)
  {
    out.fade = 0.0f;
  }
  (void)last_epoch;
  return out;
}

void SetLightPreviewUniforms(const std::shared_ptr<UShaderProgram> &shader,
                             const UWorld *world, glm::ivec3 coord)
{
  const LightPreviewUniforms u = ComputeLightPreviewUniforms(world, coord);
  shader->SetFloat("uLightPreviewOverride", u.override_value);
  shader->SetFloat("uLightPreviewFade", u.fade);
}

void ApplyGreedyEnvironmentUniformsToShader(
    const std::shared_ptr<UShaderProgram> &shader,
    const UWorld::EnvironmentState *env,
    const UWorld::LightingSettings *lighting)
{
  static constexpr const char *kNames[9] = {
      "uEnvFogMultiplier",  "uEnvMinAmbient",      "uEnvDayFactor",
      "uEnvNightFactor",    "uEnvSkyLightScale",   "uEnvLightDebug",
      "uEnvLightDebugMode", "uEnvPrecipIntensity", "uEnvWetness"};
  float values[9];
  if (env && lighting)
  {
    values[0] = env->WeatherFogMultiplier;
    values[1] = lighting->MinAmbient;
    values[2] = env->DayNightFactor;
    values[3] = env->MoonNightFactor;
    values[4] = EnvironmentSkyLightScale(*env);
    values[5] = lighting->DebugEnabled ? 1.0f : 0.0f;
    values[6] = static_cast<float>(lighting->DebugMode);
    values[7] = std::clamp(env->PrecipitationIntensity, 0.0f, 1.0f);
    values[8] = std::clamp(env->SurfaceWetness, 0.0f, 1.0f);
  }
  else
  {
    const float defaults[9] = {1.0f, 0.12f, 1.0f, 0.0f, 1.0f,
                               0.0f, 0.0f,  0.0f, 0.0f};
    std::copy(defaults, defaults + 9, values);
  }
  // This runs once per drawn chunk, but only the weather values vary between
  // chunks (and often not at all). Every SetFloat builds a std::string and
  // hashes it (profile: ~8% of the main thread), so only upload values that
  // changed since this program last received them. These uniforms are written
  // nowhere else.
  struct Cached
  {
    GLuint program{0};
    const UShaderProgram *owner{nullptr};
    bool valid[9]{};
    float value[9]{};
  };
  static Cached cache[8];
  const GLuint program = shader->GetProgramID();
  Cached *slot = nullptr;
  for (Cached &entry : cache)
  {
    if (entry.owner == shader.get() && entry.program == program)
    {
      slot = &entry;
      break;
    }
  }
  if (!slot)
  {
    static size_t next_slot = 0;
    slot = &cache[next_slot++ % 8];
    *slot = Cached{};
    slot->owner = shader.get();
    slot->program = program;
  }
  for (int i = 0; i < 9; ++i)
  {
    if (!slot->valid[i] || slot->value[i] != values[i])
    {
      shader->SetFloat(kNames[i], values[i]);
      slot->valid[i] = true;
      slot->value[i] = values[i];
    }
  }
}

} // namespace

void UGeometryEngine::ApplyGreedyEnvironmentUniforms(
    const std::shared_ptr<UShaderProgram> &shader)
{
  if (WorldInstance)
  {
    UWorld::EnvironmentState local_env = WorldInstance->GetEnvironmentState();
    if (const auto camera = WorldInstance->GetCurrentUserCamera())
    {
      const WeatherSample local_weather =
          WorldInstance->SampleWeatherAt(camera->GetRenderPosition());
      local_env.Cloudiness = local_weather.CloudCoverage;
      local_env.CloudCoverage = local_weather.CloudCoverage;
      local_env.PrecipitationIntensity = local_weather.PrecipitationIntensity;
      local_env.WindStrength = local_weather.WindStrength;
      local_env.WindDirection = local_weather.WindDirection;
      local_env.WeatherFogMultiplier = local_weather.FogFactor;
      local_env.WeatherSkyAttenuation = local_weather.SkyLightAttenuation;
      local_env.SurfaceWetness = local_weather.SurfaceWetness;
    }
    ApplyGreedyEnvironmentUniformsToShader(
        shader, &local_env, &WorldInstance->GetLightingSettings());
    return;
  }
  ApplyGreedyEnvironmentUniformsToShader(shader, nullptr, nullptr);
}

void UGeometryEngine::ApplyGreedyChunkWeatherUniforms(
    const std::shared_ptr<UShaderProgram> &shader, glm::ivec3 chunk_coord)
{
  if (!shader || !WorldInstance)
  {
    return;
  }
  const uint64_t epoch = WorldInstance->GetStreamingFrameEpoch();
  // Weather varies smoothly: resample each chunk every 8 streaming epochs
  // instead of every frame (SampleWeatherAt + state update were ~6% of the
  // main thread with ~1000 chunks drawn).
  const uint64_t frame = epoch >> 3;
  if (!ChunkWeatherFrameValid || CachedChunkWeatherFrame != frame)
  {
    ChunkWeatherSamplesForFrame.clear();
    CachedChunkWeatherFrame = frame;
    ChunkWeatherFrameValid = true;
  }
  auto weather_it = ChunkWeatherSamplesForFrame.find(chunk_coord);
  if (weather_it == ChunkWeatherSamplesForFrame.end())
  {
    const glm::vec3 sample_position =
        glm::vec3(chunk_coord * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE / 2));
    const WeatherSample weather =
        WorldInstance->SampleWeatherAt(sample_position);
    WorldInstance->UpdateChunkWeatherState(chunk_coord, weather);
    weather_it =
        ChunkWeatherSamplesForFrame.emplace(chunk_coord, weather).first;
  }
  const WeatherSample &weather = weather_it->second;

  // The base environment is copied once per streaming epoch into a scratch
  // object; only the weather fields below differ per chunk. Copying the whole
  // (string/vector holding) state for every drawn chunk allocated each time.
  auto &local_env=detail::CallingRenderThreadState().Environment();
  auto &scratch_epoch=detail::CallingRenderThreadState().EnvironmentEpoch;
  auto &scratch_owner=detail::CallingRenderThreadState().EnvironmentOwner;
  if (scratch_epoch != epoch || scratch_owner != WorldInstance.get())
  {
    local_env = WorldInstance->GetEnvironmentState();
    scratch_epoch = epoch;
    scratch_owner = WorldInstance.get();
  }
  local_env.Cloudiness = weather.CloudCoverage;
  local_env.CloudCoverage = weather.CloudCoverage;
  local_env.PrecipitationIntensity = weather.PrecipitationIntensity;
  local_env.WindStrength = weather.WindStrength;
  local_env.WindDirection = weather.WindDirection;
  local_env.WeatherFogMultiplier = weather.FogFactor;
  local_env.WeatherSkyAttenuation = weather.SkyLightAttenuation;
  local_env.SurfaceWetness = weather.SurfaceWetness;
  if (const UChunk *chunk =
          WorldInstance->GetBlockWorld().GetChunkManager().GetChunk(
              chunk_coord))
  {
    local_env.SurfaceWetness = chunk->GetSurfaceWetness();
  }
  ApplyGreedyEnvironmentUniformsToShader(shader, &local_env,
                                         &WorldInstance->GetLightingSettings());
}

UGeometryEngine::UGeometryEngine(
    std::shared_ptr<UWorld> world,
    std::shared_ptr<UTextureBaseStorage> texture_base_storage,
    std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
    std::shared_ptr<UTextRenderer> text_renderer)
    : WorldInstance(world),
      WorldRenderReadModel(std::make_unique<UWorldRenderReadAdapter>(world)),
      TextureBaseStorageInstance(texture_base_storage),
      TextureCubeStorageInstance(texture_cube_storage),
      textRenderer(text_renderer), skyColor(0.5f, 0.7f, 1.0f, 1.0f),
      BaseSkyColor(0.5f, 0.7f, 1.0f), useGradientSky(true)
{
  GreedyGpuOpaque.passId = GreedyGpuPassId::Opaque;
  GreedyGpuCutout.passId = GreedyGpuPassId::Cutout;
  GreedyGpuTransparent.passId = GreedyGpuPassId::Transparent;
}

UGeometryEngine::~UGeometryEngine()
{
  if (WorldInstance && PhysicalLightPublicationBound_)
    WorldInstance->GetMeshService().GetCache().SetPrepareRenderLightFn({});
  DestroyCubeBuffers();
  DestroyFaceQuadBuffers();
  DestroyGreedyMeshBuffers();
  if (SectionLightOwner)
    SectionLightOwner->Reset();
  detail::CallingRenderThreadState().CpuWitnesses().clear();
  BoundLightProbe_.reset();
  FluidMap().DestroyGpuResources();
  OpaqueDepthCapture.DestroyGpuResources();
  WeatherPass.DestroyGpuResources();
  BlockCrackPass.DestroyGpuResources();
  BlockBreakFx.DestroyGpuResources();
  InfluenceFx.DestroyGpuResources();
  DestroyPreviewBuffers();
  DestroyOutlineBuffers();
  DestroyOutlineHaloBuffers();
  if (crosshairVAO)
    glDeleteVertexArrays(1, &crosshairVAO);
  if (crosshairVBO)
    glDeleteBuffers(1, &crosshairVBO);
  if (chargeBarVAO)
    glDeleteVertexArrays(1, &chargeBarVAO);
  if (chargeBarVBO)
    glDeleteBuffers(1, &chargeBarVBO);
  chargeBarVAO = chargeBarVBO = 0;
  CreatureDraw_.DestroyBuffers();
  CreatureMeshGpuCache::Instance().DestroyAll();
  OverlayQuad.Reset();
  SkyGradientPass_.InvalidateGpuResources();
}

void UGeometryEngine::SetCreatureTextureStorage(
    std::shared_ptr<UCreatureTextureStorage> storage)
{
  CreatureTextureStorage = std::move(storage);
}

std::shared_ptr<SectionRenderLightBinding> RenderPrepareLightCallback::operator()(uint64_t epoch,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light)const {
  const auto live=owner.lock();return live?live->PrepareForWorld(epoch,geometry,light):nullptr;
}
auto UGeometryEngine::MakeStoredPackedSwitchCallback()
{
  return [this](glm::ivec3 coord)
          {
            MeshStore().RemoveCoord(GreedyGpuOpaque, coord);
            MeshStore().RemoveCoord(GreedyGpuCutout, coord);
            MeshStore().RemoveCoord(GreedyGpuTransparent, coord);
          };
}

void UGeometryEngine::EnsureRenderBackendsBound()
{
  if (!URenderBackendFactory::IsBound(RenderBackends))
  {
    RenderBackendCaps caps = GetActiveRenderBackendCaps();
    if (!caps.ProbeCompleted)
    {
      // Bind before GL probe (tests / early init): keep platform defaults.
      caps = DetectRenderBackendCaps();
    }
    AndroidGpuAllowlistConfig allowlist =
        LoadAndroidGpuAllowlist("assets/config/android_gpu.json");
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    // Prefer APK-extracted assets root when present.
    {
      const AndroidGpuAllowlistConfig from_assets =
          LoadAndroidGpuAllowlist("config/android_gpu.json");
      if (!from_assets.AllowRenderers.empty())
      {
        allowlist = from_assets;
      }
    }
#endif
    ApplyAndroidGpuPolicy(caps, Render.AndroidGpuEnabled, &allowlist);
    SetActiveRenderBackendCaps(caps);
    URenderBackendFactory::BindOnce(RenderBackends, caps);
  }
  if (!FluidSurfaceProvider)
  {
    FluidSurfaceProvider =
        CreateFluidSurfaceProvider(GetActiveRenderBackendCaps());
  }
  if (WorldInstance && RenderBackends.Store)
  {
    bool prefer_patch = RenderBackends.Store->SupportsMultiDrawIndirect();
    static const char *const prefer_patch_env =
        std::getenv("CUBATARIUM_PREFER_GPU_STORE_PATCH");
    if (const char *env = prefer_patch_env)
    {
      if (env[0] == '0')
      {
        prefer_patch = false;
      }
      else if (env[0] == '1')
      {
        prefer_patch = true;
      }
    }
    WorldInstance->GetMeshService().SetPreferGpuStorePatch(prefer_patch);
  }
  if (WorldInstance)
  {
    auto &mesh = WorldInstance->GetMeshService();
    mesh.SetCullBackend(RenderBackends.Cull.get());
    mesh.SetMesherBackend(RenderBackends.Mesher.get());
    if (GetActiveRenderBackendCaps().ProbeCompleted)
    {
      const bool physical =
          WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
      if (physical && !PhysicalLightPublicationBound_)
      {
        SectionLightOwner = std::make_shared<SectionRenderLightBindings>();
        const std::weak_ptr<SectionRenderLightBindings> owner =
            SectionLightOwner;
        mesh.GetCache().SetPrepareRenderLightFn(
            RenderPrepareLightCallback{owner});
        PhysicalLightPublicationBound_ = true;
      }
      else if (!physical && PhysicalLightPublicationBound_)
      {
        mesh.GetCache().SetPrepareRenderLightFn({});
        SectionLightOwner->Reset();
        PhysicalLightPublicationBound_ = false;
      }
    }
    // R03: bind before first packed CommitGpuMeshResult (not only first draw).
    if (!PackedRepresentationSwitchBound_ && RenderBackends.Store)
    {
      mesh.GetCache().SetOnPackedRepresentationSwitchFn(
          MakeStoredPackedSwitchCallback());
      PackedRepresentationSwitchBound_ = true;
    }
  }
}

IUMeshGpuStore &UGeometryEngine::MeshStore()
{
  EnsureRenderBackendsBound();
  return *RenderBackends.Store;
}

void UGeometryEngine::InspectTerrainGpuBuffers(TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::TerrainScratch, greedyMeshVBO);
  out.Add(TerrainGpuBufferRole::TerrainScratch, greedyMeshEBO);
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.VertexBuffer());
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.IndexBuffer());
  GreedyGpuOpaque.InspectGpuBuffers(out);
  GreedyGpuCutout.InspectGpuBuffers(out);
  GreedyGpuTransparent.InspectGpuBuffers(out);
  CrossGpuBackend.InspectGpuBuffers(CrossGpuPass, out);
  if (const auto *greedy = dynamic_cast<const UGpuGreedyMesher *>(RenderBackends.Mesher.get()))
    greedy->InspectGpuBuffers(out);
  if (const auto *mdi = dynamic_cast<const UMdiVertexPoolStore *>(RenderBackends.Store.get()))
    mdi->InspectGpuBuffers(out);
}

void UGeometryEngine::InspectGeometryGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GeometryCubeVertices, cubeVBO);
  out.Add(Role::GeometryCubeIndices, cubeEBO);
  out.Add(Role::GeometryCubeInstances, instanceVBO);
  out.Add(Role::GeometryFaceVertices, faceVBO);
  out.Add(Role::GeometryFaceIndices, faceEBO);
  out.Add(Role::GeometryFaceInstances, instanceBlockVBO);
  out.Add(Role::GeometryPreviewVertices, previewVBO);
  out.Add(Role::GeometryPreviewIndices, previewEBO);
  out.Add(Role::GeometryOutlineVertices, outlineVBO);
  out.Add(Role::GeometryOutlineIndices, outlineEBO);
  out.Add(Role::GeometryOutlineVertices, outlineHaloVBO);
  out.Add(Role::GeometryOutlineIndices, outlineHaloEBO);
  out.Add(Role::GeometryCrosshairVertices, crosshairVBO);
  out.Add(Role::GeometryChargeVertices, chargeBarVBO);
}

void UGeometryEngine::InspectEffectsGpuBuffers(TerrainGpuBufferCensus &out) const
{
  SkyGradientPass_.InspectGpuBuffers(out);
  BlockCrackPass.InspectGpuBuffers(out);
  BlockBreakFx.InspectGpuBuffers(out);
  InfluenceFx.InspectGpuBuffers(out);
  WeatherPass.InspectGpuBuffers(out);
}

void UGeometryEngine::InspectRenderImages(RenderImageCensus &out) const
{
  if (TextureCubeStorageInstance)
    TextureCubeStorageInstance->InspectRenderImages(out);
  if (CreatureTextureStorage)
    CreatureTextureStorage->InspectRenderImages(out);
  if (SectionLightOwner)
    SectionLightOwner->InspectRenderImages(out);
  OpaqueDepthCapture.InspectRenderImages(out);
  WeatherPass.InspectRenderImages(out);
  SkyGradientPass_.InspectRenderImages(out);
  if (FluidSurfaceProvider)
    FluidSurfaceProvider->Map().InspectRenderImages(out);
}

bool UGeometryEngine::InitEngine()
{
  // Initialize UShaderManager
  shaderManager = std::make_shared<UShaderManager>();
  if (!shaderManager->Initialize())
  {
    std::cerr << "Failed to initialize UShaderManager" << std::endl;
    return false;
  }

  if (!InitShaders())
    return false;

  // Bind once, after shader validation has selected the session backend.
  EnsureRenderBackendsBound();

  // Initialize static cube buffers
  if (!InitCubeBuffers())
  {
    std::cerr << "Failed to initialize cube buffers" << std::endl;
    return false;
  }

  BlockBatchesValid = false;

  InitPreviewBuffers();

  if (!CreatureDraw_.InitBuffers(*shaderManager))
  {
    std::cerr << "Failed to initialize creature draw pass" << std::endl;
    return false;
  }

  if (!InitOutlineBuffers())
  {
    std::cerr << "Failed to initialize outline buffers" << std::endl;
    return false;
  }

  return true;
}

bool UGeometryEngine::InitShaders()
{
  // Create shaders through UShaderManager
  defaultShader = shaderManager->CreateShader("default", "shaders/vshader.glsl",
                                              "shaders/fshader.glsl");
  if (!defaultShader || !defaultShader->IsValid())
  {
    std::cerr << "Failed to create default shader" << std::endl;
    return false;
  }

  skyShader = shaderManager->CreateShader("sky", "shaders/vshader.glsl",
                                          "shaders/fshader_sky.glsl");
  if (!skyShader || !skyShader->IsValid())
  {
    std::cerr << "Failed to create sky shader" << std::endl;
    return false;
  }

  uiShader = shaderManager->CreateShader("ui", "shaders/vshader_2d.glsl",
                                         "shaders/fshader_2d.glsl");
  if (!uiShader || !uiShader->IsValid())
  {
    std::cerr << "Failed to create UI shader" << std::endl;
    return false;
  }

  TextShader = shaderManager->CreateShader("text", "shaders/vshader_text.glsl",
                                           "shaders/fshader_text.glsl");
  if (!TextShader || !TextShader->IsValid())
  {
    std::cerr << "Failed to create text shader" << std::endl;
    return false;
  }

  // Instanced cube shader (legacy block path — passthrough UV from cube VAO)
  instancedShader = shaderManager->CreateShader(
      "instanced", "shaders/vshader_instanced.glsl", "shaders/fshader.glsl");
  if (!instancedShader || !instancedShader->IsValid())
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    std::cerr
        << "Failed to create instanced shader from files, trying inline sources"
        << std::endl;
    const char *instancedVS = R"(
 #version 330 core
 layout (location = 0) in vec3 aPos;
 layout (location = 1) in vec2 aTexCoord;
 layout (location = 2) in mat4 instanceMVP;
 out vec2 TexCoord;
 void main()
 {
     gl_Position = instanceMVP * vec4(aPos, 1.0);
     TexCoord = aTexCoord;
 }
 )";
    const char *commonFS = R"(
 #version 330 core
 in vec2 TexCoord;
 out vec4 FragColor;
 uniform sampler2D texture0;
 void main()
 {
     FragColor = texture(texture0, TexCoord);
 }
 )";
    instancedShader = shaderManager->CreateShaderFromStrings(
        "instanced", instancedVS, commonFS);
    if (!instancedShader || !instancedShader->IsValid())
    {
      std::cerr << "Failed to create instanced shader" << std::endl;
      return false;
    }
#endif
  }

  if (!instancedShader || !instancedShader->IsValid())
  {
    std::cerr << "Failed to create instanced shader" << std::endl;
    return false;
  }

  instancedFaceShader = shaderManager->CreateShader(
      "instanced_face", "shaders/vshader_instanced_face.glsl",
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
      "shaders/fshader_instanced_face.glsl");
#else
      "shaders/fshader.glsl");
#endif
  // The former inline fallback for this program never compiled (invalid
  // `inset.X` swizzle, caught by tools/validate_shaders.py), so a missing file
  // shader already failed here; the shipped file shader is validated offline.
  if (!instancedFaceShader || !instancedFaceShader->IsValid())
  {
    std::cerr << "Failed to create instanced face shader" << std::endl;
    return false;
  }

  greedyShader = shaderManager->CreateShader(
      "greedy", "shaders/vshader_greedy.glsl", "shaders/fshader_greedy.glsl");
  if (!greedyShader || !greedyShader->IsValid())
  {
    std::cerr << "Failed to create greedy mesh shader" << std::endl;
    return false;
  }

  // Packed vertex pulling is the desktop compute/SSBO path. CPU GL3.3 and
  // GLES must not require its desktop430 shader (nor a missing GLES asset).
  packedGreedyShader.reset();
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  auto packed_caps = GetActiveRenderBackendCaps();
  if (CanUseDesktopPacked(packed_caps))
  {
    packedGreedyShader = shaderManager->CreateShader(
        "packed_greedy", "shaders/vshader_packed_greedy.glsl",
        "shaders/fshader_greedy.glsl");
    if (!packedGreedyShader || !packedGreedyShader->IsValid())
    {
      packedGreedyShader.reset();
      packed_caps.ForceCpuBackends = true;
      SetActiveRenderBackendCaps(packed_caps);
      CubatariumLogInfo("RenderBackend",
                        "Packed greedy shader failed, using CPU backends for this context");
    }
  }
#endif

  crossInstancedShader = shaderManager->CreateShader(
      "cross_instanced", "shaders/vshader_cross_instanced.glsl",
      "shaders/fshader_greedy.glsl");
  if (!crossInstancedShader || !crossInstancedShader->IsValid())
  {
    std::cerr << "Failed to create cross instanced shader" << std::endl;
    return false;
  }

  outlineShader = shaderManager->CreateShader("outline", "shaders/vshader.glsl",
                                              "shaders/fshader_2d.glsl");
  if (!outlineShader || !outlineShader->IsValid())
  {
    std::cerr << "Failed to create outline shader" << std::endl;
    return false;
  }

  overlayShader =
      shaderManager->CreateShader("overlay", "shaders/vshader_overlay.glsl",
                                  "shaders/fshader_overlay.glsl");
  if (!overlayShader || !overlayShader->IsValid())
  {
    std::cerr << "Failed to create overlay shader" << std::endl;
    return false;
  }

  if (!WeatherPass.InitShaders(shaderManager))
  {
    return false;
  }

  // Cosmetic pass: crack falls back to wireframe when the shader is absent.
  if (!BlockCrackPass.InitShader(shaderManager))
  {
    std::cerr << "Textured block crack disabled (shader load failed)"
              << std::endl;
  }
  if (!BlockBreakFx.InitShaders(shaderManager))
  {
    std::cerr << "Block break debris disabled (shader load failed)"
              << std::endl;
  }
  if (!InfluenceFx.InitShaders(shaderManager))
  {
    std::cerr << "Influence FX disabled (shader load failed)" << std::endl;
  }

  return true;
}

void UGeometryEngine::Paint(int width_size, int height_size,
                            double view_duration)
{
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().GpuDrawCmds = 0;
    WorldInstance->GetPhysicsTelemetryMutable().GpuCullIndirect = 0.0;
    WorldInstance->GetPhysicsTelemetryMutable().GpuMeshVboDispatch = 0;
  }
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    camera->ResolveRenderCamera(*WorldInstance,
                                static_cast<float>(camera->GetDeltaTime()));
    AnimationClock.Tick(static_cast<float>(camera->GetDeltaTime()));
  }
  if (DiagnosticAnimationSeconds >= 0.0f)
    CubatariumLogInfo("OpticsSample", "animation_seconds=" +
        std::to_string(SampleAnimationSeconds(AnimationClock.ElapsedSeconds())) +
        " epoch=" + std::to_string(WorldInstance->GetStreamingFrameEpoch()));
  (void)view_duration;
  UGpuPassTimer::Get().BeginFrame("prepare");
  DrawCubeGeometry();
  UGpuPassTimer::Get().Mark("screen");
  if (WorldInstance)
  {
    WorldInstance->UpdateFrameHitchDiagnostics(DurationDrawSceneMks,
                                               view_duration);
  }
  const auto post_begin = std::chrono::high_resolution_clock::now();
  if (OverlayTintAlpha > 0.01f)
  {
    RenderFluidOverlay(width_size, height_size);
  }
  RenderWeatherOverlay(width_size, height_size);
  if (ShowCrosshair && DiagnosticAnimationSeconds < 0.0f)
  {
    bool drawCrosshair = true;
    if (WorldInstance)
    {
      if (auto camera = WorldInstance->GetCurrentUserCamera())
      {
        // Isometric aims with the OS cursor; center crosshair is misleading.
        drawCrosshair = !camera->IsIsometricProjection();
      }
    }
    if (drawCrosshair)
    {
      RenderCrosshair(width_size, height_size);
    }
  }
  // Render simple text
  if (ShowHud)
  {
    RenderSimpleText(width_size, height_size);
    RenderActiveObjectPreview(width_size, height_size);
    RenderHotbarLabels(width_size, height_size);
  }

  // Disable performance UI text rendering
  if (ShowPerformance && DiagnosticAnimationSeconds < 0.0f)
  {
    RenderPerformanceText(width_size, height_size, view_duration);
  }
  if (WorldInstance)
  {
    WorldInstance->SetLastPostSceneMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - post_begin)
            .count());
  }
  UGpuPassTimer::Get().EndFrame();
}


void UGeometryEngine::DrawCubeGeometry()
{
  CUBA_ZONE("DrawCubeGeometry");
  detail::CallingRenderThreadState().DiagnosticCenterPixelProbe = DiagnosticPixelProbePending_;
  DiagnosticPixelProbePending_ = false;
  ResetOpaqueDrawWitness();
  auto t_begin = std::chrono::high_resolution_clock::now();
  double filter_ms = 0.0;
  double opaque_ms = 0.0;
  double depth_ms = 0.0;
  double transparent_ms = 0.0;
  double overlays_ms = 0.0;

  auto camera = WorldRenderReadModel
                    ? WorldRenderReadModel->GetCurrentUserCamera()
                    : WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  double entities_ms = 0.0;
  const auto draw_world_entities = [&]()
  {
    if (!WorldInstance)
      return;
    UScopedPhase entities_phase(&entities_ms);
    CUBA_ZONE("Scene.Entities");
    UGlStateScope restore(kGlMaskDrawCubeRestore | GlStateBit::DepthMask |
                          GlStateBit::DepthFunc);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    CreatureDraw_.Render(*WorldInstance, *this, Render);

    // Blended particles are visible through glass and water but must not
    // become opaque occluders in the depth copy used by BehindShell.
    glDepthMask(GL_FALSE);
    const glm::mat4 view = camera->GetViewMatrix();
    const glm::mat4 view_proj = camera->GetProjection() * view;
    const glm::mat4 view_inv = glm::inverse(view);
    const float dt = static_cast<float>(camera->GetDeltaTime());
    BlockBreakFx.UpdateAndRender(*WorldInstance, dt, view_proj,
                                 glm::normalize(glm::vec3(view_inv[0])),
                                 glm::normalize(glm::vec3(view_inv[1])));
    SetInfluenceFxWorld(WorldInstance.get());
    UInfluenceFxSystem::Get().RegisterSink();
    InfluenceFx.UpdateAndRender(view_proj, dt);
  };

  // IsChunkSliceRenderReady is also sampled during the world streaming tick.
  // That tick can publish a relight or mesh after the first sample, so the
  // tick-scoped memo must not carry a stale rejection into this render frame.
  if (WorldInstance)
  {
    WorldInstance->InvalidateChunkSliceRenderReadyMemo();
  }

  UGlStateScope glGuard(kGlMaskDrawCubeRestore);

  // Ensure instanced resources are ready
  if (cubeVAO == 0)
  {
    if (!InitCubeBuffers())
    {
      std::cerr << "DrawCubeGeometry: cube buffers not initialized"
                << std::endl;
      return;
    }
  }

  const auto &textures = TextureCubeStorageInstance->GetTextures();
  UWorldMeshService *mesh_service =
      WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService()
                           : &WorldInstance->GetMeshService();
  if (!mesh_service)
  {
    return;
  }
  if (WorldInstance && UJobStageTrace::VisualBlackTraceEnabled())
  {
    const auto cell = WorldPosToBlock(camera->GetRenderPosition());
    const auto coord = UChunkManager::WorldToChunk(cell);
    const auto local = UChunkManager::WorldToLocal(cell);
    auto &world = WorldInstance->GetBlockWorld();
    const auto volume = world.GetCurrentLightSamplingVolume(coord);
    const auto field = world.GetChunkManager().GetSectionLightField(coord);
    const uint8_t packed =
        volume
            ? volume
                  ->cells[SectionLightVolume::Index(local.x, local.y, local.z)]
            : 0;
    CubatariumLogInfo(
        "CameraLightSample",
        "world_epoch=" +
            std::to_string(
                mesh_service->GetCache().GetCaptureStore().WorldEpoch()) +
            " frame_epoch=" +
            std::to_string(WorldInstance->GetStreamingFrameEpoch()) +
            " cell=(" + std::to_string(cell.x) + "," + std::to_string(cell.y) +
            "," + std::to_string(cell.z) + ")" + " coord=(" +
            std::to_string(coord.x) + "," + std::to_string(coord.y) + "," +
            std::to_string(coord.z) + ")" + " physical=" +
            std::to_string(WorldInstance->RequiresLightingLitGate() ? 1 : 0) +
            " resident=" +
            std::to_string(world.GetChunkManager().HasChunk(coord) ? 1 : 0) +
            " ready=" + std::to_string(volume ? 1 : 0) +
            " sky=" + std::to_string(UnpackSky(packed)) + " block_light=" +
            std::to_string(UnpackBlock(packed)) + " field_incarnation=" +
            std::to_string(field ? field->GetIncarnation() : 0));
    if (!volume && WorldInstance->RequiresLightingLitGate())
      for (const auto domain : {LightDomain::Sky, LightDomain::Block})
      {
        const auto context = world.GetRecordedLightInputContext(coord, domain);
        const ChunkInputStamp *stale = nullptr;
        const auto validation =
            context
                ? ValidateRelightInputs(*context, world,
                                        WorldInstance->GetBlockRegistry()
                                            .GetDefinitionsCatalogSnapshot(),
                                        true, &stale)
                : RelightInputValidation::MissingContext;
        const auto stamp_words = [](const ChunkInputStamp &stamp)
        {
          return std::to_string(stamp.incarnation) + ":" +
                 std::to_string(stamp.content) + ":" +
                 std::to_string(static_cast<int>(stamp.missingEvidence));
        };
        CubatariumLogInfo(
            "CameraLightInputFailure",
            "frame_epoch=" +
                std::to_string(WorldInstance->GetStreamingFrameEpoch()) +
                " coord=(" + std::to_string(coord.x) + "," +
                std::to_string(coord.y) + "," + std::to_string(coord.z) +
                ") domain=" +
                std::to_string(domain == LightDomain::Sky ? 0 : 1) +
                " validation=" + std::to_string(static_cast<int>(validation)) +
                " unknown_inputs=" +
                std::to_string(context ? context->unknown_input_chunks : 0) +
                " stale_coord=(" + std::to_string(stale ? stale->coord.x : 0) +
                "," + std::to_string(stale ? stale->coord.y : 0) + "," +
                std::to_string(stale ? stale->coord.z : 0) + ") captured=" +
                (stale ? stamp_words(*stale) : "none") + " current=" +
                (stale ? stamp_words(world.CaptureInputStamp(
                             stale->coord, stale->readsLight,
                             stale->readsContent))
                       : "none"));
      }
  }
  static bool logged_first_paint_diag = false;
  if (!logged_first_paint_diag && WorldInstance)
  {
    logged_first_paint_diag = true;
    LogWorldLoadDiag("first_paint", *WorldInstance,
                     camera->GetRenderPosition());
  }
  const uint64_t meshRevision = mesh_service->GetMeshRevision();
  const bool useGreedyMesh = Render.UseFaceQuadDraw();
  const bool useBatchCache = Render.BatchCache && !useGreedyMesh;

  if (useGreedyMesh)
  {
    // Shared ready memo across opaque+transparent (World also memos per frame).
    UChunkMeshCache &mesh_cache = mesh_service->GetCache();
    mesh_cache.BeginGpuPassDirtyFrame();
    std::unordered_map<int64_t, bool> ready_cache;
    auto filter_render_ready_refs =
        [&](const std::vector<GreedyBatchRef> &in, uint8_t renderer_path)
    {
      std::vector<GreedyBatchRef> out;
      out.reserve(in.size());
      for (const GreedyBatchRef &ref : in)
      {
        // P2: per-cy slice key (not column xz alone).
        const int64_t key =
            (static_cast<int64_t>(ref.chunkCoord.x) << 42) ^
            ((static_cast<int64_t>(ref.chunkCoord.y) & 0x3ffll) << 32) ^
            (static_cast<int64_t>(ref.chunkCoord.z) & 0xffffffffll);
        auto it = ready_cache.find(key);
        bool ready = false;
        if (it != ready_cache.end())
        {
          ready = it->second;
        }
        else
        {
          ready = WorldInstance->IsChunkSliceRenderReady(ref.chunkCoord);
          ready_cache.emplace(key, ready);
          const GreedyMeshBatch *batch = mesh_cache.TryGetGreedyBatch(ref);
          const uint32_t index_count =
              batch ? static_cast<uint32_t>(batch->indices.size()) : 0u;
          NoteRendererGateCandidate(*WorldInstance, mesh_cache, ref.chunkCoord,
                                    camera->GetRenderPosition(), renderer_path,
                                    index_count, 0u, ready);
        }
        if (ready)
        {
          out.push_back(ref);
        }
      }
      return out;
    };
    const UWorldMeshService::GreedyDrawSnapshot draw =
        mesh_service->PrepareGreedyDraw(WorldInstance->GetBlockWorld(),
                                        WorldInstance->GetBlockRegistry(),
                                        camera);
    std::vector<GreedyBatchRef> filtered_opaque;
    std::vector<GreedyBatchRef> filtered_transparent;
    {
      UScopedPhase filter_phase(&filter_ms);
      CUBA_ZONE("Scene.FilterReady");
      filtered_opaque = filter_render_ready_refs(draw.opaqueCutoutRefs, 1u);
      filtered_transparent = filter_render_ready_refs(draw.transparentRefs, 2u);
    }
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.OpaqueRefsCpuVis =
          static_cast<uint64_t>(draw.opaqueCutoutRefs.size());
      phys.OpaqueRefsRenderReady =
          static_cast<uint64_t>(filtered_opaque.size());
    }
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs = filtered_opaque;
    if (!useBatchCache || !BlockBatchesValid ||
        opaqueCutoutRefs.size() != CachedInstanceCount ||
        draw.meshRevision != CachedMeshRevision)
    {
      CachedInstanceCount = opaqueCutoutRefs.size();
      CachedMeshRevision = draw.meshRevision;
      BlockBatchesValid = true;
    }
    const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();
    OpaquePixelProbeCapture pixel_probe_capture{};
    const uint64_t pixel_probe_frame_epoch =
        WorldInstance->GetStreamingFrameEpoch();
    PrepareFramePixelProbe(pixel_probe_capture, *camera, pixel_probe_frame_epoch);
    auto full_transparency = BeginFullTransparentField(
        *WorldInstance, camera->GetViewMatrix(), camera->GetProjection(),
        camera->GetRenderPosition(), pixel_probe_capture);
    const full_transparent_field::Scope full_transparency_scope(full_transparency.get());
    auto west_wet_packet_frame = west_wet_packet::Enabled()
        ? west_wet_packet::Begin(
              *WorldInstance, FluidSurfaceProvider ? &FluidSurfaceProvider->Map() : nullptr,
              FluidSurfaceProvider ? FluidSurfaceProvider->BackendName() : "absent",
              *camera, pixel_probe_capture.probe_id,
              WorldInstance->GetLightingPipeline().GetMode()==LightingMode::Flat)
        : std::unique_ptr<west_wet_packet::Frame>{};
    west_wet_packet::Scope west_wet_packet_scope(west_wet_packet_frame.get());
    {
      UScopedPhase opaque_phase(&opaque_ms);
      UGpuPassTimer::Get().Mark("opaque");
      CUBA_ZONE("Scene.OpaqueDraw");
      detail::CallingRenderThreadState().CaptureGpu =
          pixel_probe_capture.probe_id != 0 &&
          PixelProbeGpuDrawStateWindowContains(camera->GetRenderPosition());
      CaptureBoundLight_ = pixel_probe_capture.probe_id != 0 &&
                           BoundSectionLightProbeRequested();
      BoundLightCaptures_ = 0;
      ProbeGridScope gridScope(CaptureBoundLight_, *camera, pixel_probe_capture);
      detail::CallingRenderThreadState().CpuWitnesses().clear();
      DrawGreedyOpaqueBatches(draw.cache, opaqueCutoutRefs, vp,
                              camera->GetRenderPosition(), textures,
                              draw.meshRevision, draw.cullRevision);
      detail::CallingRenderThreadState().CaptureGpu = false;
      pixel_probe_capture.light_cap_reached = BoundLightCaptures_ >= 512;
      CaptureBoundLight_ = false;
      {
        double cross_ms = 0.0;
        UScopedPhase cross_phase(&cross_ms);
        UGpuPassTimer::Get().Mark("cross");
        DrawCrossInstancedBatches(draw.crossBatches, vp, textures,
                                  draw.meshRevision, draw.cullRevision);
        if (WorldInstance)
        {
          WorldInstance->GetPhysicsTelemetryMutable().SceneOpaqueCrossMs =
              cross_ms;
        }
      }
    }
    if (pixel_probe_capture.probe_id != 0)
    {
      CaptureOpaquePixelProbe(pixel_probe_capture);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      WriteFragments(pixel_probe_capture,WorldInstance->GetStreamingFrameEpoch(), GreedyGpuOpaque,
                     camera->GetProjection() * camera->GetViewMatrix());
#endif
    }
    west_wet_packet_scope.AfterOpaque();
    UGpuPassTimer::Get().Mark("entities");
    // ShellDepth writes the nearest qualifying transparent surface. Draw
    // actors against solids first so that the shell blends over them and
    // opaque actors also reject transparent fragments behind their bodies.
    draw_world_entities();
    west_transparent_packet::Scope west_transparent_packet_scope;
    // Skip full-FB depth copy when nothing transparent needs soft particles.
    if (!filtered_transparent.empty())
    {
      UScopedPhase depth_phase(&depth_ms);
      UGpuPassTimer::Get().Mark("depth_copy");
      CUBA_ZONE("Scene.DepthCapture");
      OpaqueDepthCapture.CaptureFromDefaultFramebuffer(camera->GetProjection());
    }
    GLboolean blendWasEnabled;
    glGetBooleanv(GL_BLEND, &blendWasEnabled);
    GLboolean cullWasEnabled;
    glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
    {
      UScopedPhase transparent_phase(&transparent_ms);
      UGpuPassTimer::Get().Mark("transparent");
      CUBA_ZONE("Scene.Transparent");
      GreedyTransparentDrawContext tctx{draw.cache,
                                        filtered_transparent,
                                        vp,
                                        draw.meshRevision,
                                        draw.cullRevision,
                                        camera->GetRenderPosition(),
                                        WorldInstance->GetBlockRegistry(),
                                        textures};
      detail::CallingRenderThreadState().CaptureFluid =
          pixel_probe_capture.probe_id != 0;
      UGreedyTransparentPipeline::Draw(*this, tctx);
      detail::CallingRenderThreadState().CaptureFluid = false;
    }
    if (UJobStageTrace::VisualBlackTraceEnabled())
    {
      const glm::mat4 coverage_view = camera->GetViewMatrix();
      const glm::mat4 coverage_projection = camera->GetProjection();
      const glm::mat4 coverage_vp = coverage_projection * coverage_view;
      NoteFrustumCoverageGaps(
          *WorldInstance, UnderwaterFogPass_, draw.cache,
          Frustum::FromViewProjection(coverage_vp), camera->GetRenderPosition(),
          draw.opaqueCutoutRefs, draw.transparentRefs, filtered_opaque,
          filtered_transparent, GreedyGpuOpaque, GreedyGpuCutout,
          GreedyGpuTransparent,
          dynamic_cast<UMdiVertexPoolStore *>(&MeshStore()), textures,
          coverage_vp, coverage_view, coverage_projection, pixel_probe_capture,
          LastOpaquePackedDrawTrace);
    }
    west_transparent_packet_scope.Finish();
    west_wet_packet_scope.Finish();
    if (full_transparency && !full_transparency->Logged)
      FinishFullTransparentField(*WorldInstance, *full_transparency, pixel_probe_capture);
    if (cullWasEnabled)
    {
      glEnable(GL_CULL_FACE);
    }
    else
    {
      glDisable(GL_CULL_FACE);
    }
    if (!blendWasEnabled)
    {
      glDisable(GL_BLEND);
    }
  }
  else
  {
    const auto &blockInstances = mesh_service->PrepareFaceInstances(
        WorldInstance->GetBlockWorld(), WorldInstance->GetBlockRegistry(), camera);
    // Borrow only for this call. Batches retain values, never cache pointers.
    std::vector<const BlockInstance *> ready;
    ready.reserve(blockInstances.size());
    for (const auto &instance : blockInstances)
    {
      const glm::vec3 pos(instance.model[3]);
      const auto chunk = UChunkManager::WorldToChunk(glm::ivec3(glm::floor(pos)));
      if (WorldInstance->GetColumnRenderableState({chunk.x, chunk.z}).draw_ok)
        ready.push_back(&instance);
    }
    PrepareRenderBatchesFromBlocks(ready, textures, meshRevision, useBatchCache);
    glm::mat4 dummy_mvp = camera->GetMvpMatrix();
    RenderBatches(dummy_mvp);
    draw_world_entities();
  }

  {
    UScopedPhase overlays_phase(&overlays_ms);
    UGpuPassTimer::Get().Mark("overlays");
    CUBA_ZONE("Scene.Overlays");
    RenderSelectionOutline();
    RenderBlockCrackOverlay();
    RenderBiomeDebugOverlay();
    if (WorldInstance)
      CreatureDraw_.DrawCreatureLabels(camera->GetProjection() * camera->GetViewMatrix(),
                                       *this);
  }

  overlays_ms += entities_ms;

  // Active object preview disabled to avoid per-frame resource churn

  auto t_end = std::chrono::high_resolution_clock::now();
  DurationDrawSceneMks =
      std::chrono::duration<double, std::micro>(t_end - t_begin).count();
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.SceneFilterReadyMs = filter_ms;
    phys.SceneOpaqueDrawMs = opaque_ms;
    phys.SceneDepthCaptureMs = depth_ms;
    phys.SceneTransparentMs = transparent_ms;
    phys.SceneOverlaysMs = overlays_ms;
    const double total_ms = DurationDrawSceneMks / 1000.0;
    const double accounted =
        filter_ms + opaque_ms + depth_ms + transparent_ms + overlays_ms;
    phys.SceneSelfMs = std::max(0.0, total_ms - accounted);
  }
}

void UGeometryEngine::ShowTransientMessage(const std::string &msg,
                                           double seconds)
{
  TransientMessage = msg;
  TransientMessageUntil =
      std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count() +
      seconds;
}

GLuint UGeometryEngine::InspectBlockGpuTexture(BlockId block_id,
                                               bool *map_has_entry) const
{
  if (!TextureCubeStorageInstance)
  {
    if (map_has_entry)
    {
      *map_has_entry = false;
    }
    return 0;
  }
  const auto &textures = TextureCubeStorageInstance->GetTextures();
  const auto it = textures.find(static_cast<size_t>(block_id));
  if (it == textures.end())
  {
    if (map_has_entry)
    {
      *map_has_entry = false;
    }
    return 0;
  }
  if (map_has_entry)
  {
    *map_has_entry = true;
  }
  return it->second.GetTextureId();
}

void UGeometryEngine::SetRenderSettings(const RenderSettings &settings)
{
  Render = settings;
  SetGradientSky(Render.GradientSky);
  BlockBatchesValid = false;
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  DestroyFaceQuadBuffers();
}

bool UGeometryEngine::PrepareRenderBatchesFromBlocks(
    const std::vector<const BlockInstance *> &instances,
    const std::map<size_t, UTextureCube> &textures, uint64_t revision, bool allowReuse)
{
  // Culling and column readiness may change independently of mesh revision.
  if (allowReuse && BlockBatchesValid && CachedInstanceCount == instances.size() &&
      CachedMeshRevision == revision)
  {
    struct Cursor
    {
      const RenderBatch *batch;
      size_t next{};
    };
    std::unordered_map<size_t, Cursor> cursors;
    for (const auto &batch : renderBatches)
      cursors.emplace(batch.blockTypeId, Cursor{&batch});
    const auto matches = [&](const BlockInstance *instance) {
      const auto id = static_cast<size_t>(instance->Id);
      const auto found = cursors.find(id);
      if (found == cursors.end())
        return false;
      auto &cursor = found->second;
      const auto &batch = *cursor.batch;
      const auto i = cursor.next++;
      if (i == 0)
      {
        const auto texture = textures.find(id);
        if (texture == textures.end() || texture->second.GetTextureId() != batch.textureID)
          return false;
      }
      return i < batch.ModelMatrices.size() && batch.ModelMatrices[i] == instance->model &&
             batch.faceIndices[i] == static_cast<float>(instance->faceIndex) &&
             batch.quadSizes[i] == instance->quadSize;
    };
    if (std::all_of(instances.begin(), instances.end(), matches) &&
        std::all_of(cursors.begin(), cursors.end(), [](const auto &entry) {
          return entry.second.next == entry.second.batch->ModelMatrices.size();
        }))
      return false;
  }

  BlockBatchesValid = false;
  renderBatches.clear();
  std::unordered_map<size_t, RenderBatch> batchMap;
  size_t retained = 0;
  for (const auto *instance : instances)
  {
    const auto id = static_cast<size_t>(instance->Id);
    auto &batch = batchMap[id];
    if (batch.ModelMatrices.empty())
    {
      const auto texture = textures.find(id);
      if (texture == textures.end())
        continue;
      batch.blockTypeId = id;
      batch.textureID = texture->second.GetTextureId();
    }
    batch.ModelMatrices.push_back(instance->model);
    batch.faceIndices.push_back(static_cast<float>(instance->faceIndex));
    batch.quadSizes.push_back(instance->quadSize);
    ++retained;
  }
  for (auto &pair : batchMap)
    if (!pair.second.ModelMatrices.empty())
      renderBatches.push_back(std::move(pair.second));
  CachedInstanceCount = retained;
  CachedMeshRevision = revision;
  BlockBatchesValid = true;
  return true;
}

void UGeometryEngine::RenderBatches(const glm::mat4 &mvp_matrix)
{
  for (const auto &batch : renderBatches)
  {
    DrawBatch(batch, mvp_matrix);
  }
}

void UGeometryEngine::DrawBatch(const RenderBatch &batch,
                                const glm::mat4 &mvp_matrix)
{
  if (batch.ModelMatrices.empty())
  {
    if (VerboseLogging)
      std::cout << "DrawBatch: Empty batch, skipping" << std::endl;
    return;
  }

  if (VerboseLogging)
    std::cout << "DrawBatch: Drawing " << batch.ModelMatrices.size()
              << " instances" << std::endl;

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
    return;

  struct BlockDrawInstance
  {
    glm::mat4 model;
    float faceIndex;
    float pad[3];
  };
  static_assert(sizeof(BlockDrawInstance) == sizeof(glm::mat4) + 4 * sizeof(float));
  const auto count = batch.ModelMatrices.size();
  const bool drawFaceQuads = Render.UseFaceQuadDraw() && batch.faceIndices.size() == count;
  const auto stride = drawFaceQuads ? sizeof(BlockDrawInstance) : sizeof(glm::mat4);
  if (count > static_cast<size_t>(std::numeric_limits<GLsizei>::max()) ||
      count > static_cast<size_t>(std::numeric_limits<GLsizeiptr>::max()) / stride)
    return;
  const GLsizei indexCount = drawFaceQuads ? 6 : 36;
  GLuint vao = drawFaceQuads ? faceVAO : cubeVAO;

  std::shared_ptr<UShaderProgram> activeShader = instancedShader;
  if (drawFaceQuads)
  {
    if (faceVAO == 0 && !InitFaceQuadBuffers())
    {
      return;
    }
    vao = faceVAO;
    activeShader = instancedFaceShader;
  }
  else if (!instancedShader)
  {
    return;
  }

  if (!activeShader || !activeShader->IsValid())
  {
    return;
  }

  const GlVertexBufferScope restore;
  glBindTexture(GL_TEXTURE_2D, batch.textureID);
  activeShader->Use();
  activeShader->SetInt("texture0", 0);
  if (drawFaceQuads && batch.blockTypeId != 0 && TextureCubeStorageInstance)
  {
    SetBlockAnimUniforms(activeShader, static_cast<BlockId>(batch.blockTypeId),
                         TextureCubeStorageInstance->GetTextures());
  }

  const auto vp = camera->GetProjection() * camera->GetViewMatrix();
  const auto bytes = static_cast<GLsizeiptr>(count * stride);
  // Stream directly into the new store. Never issue a draw against an
  // earlier store after a failed allocation, or a partially written batch.
  glBindBuffer(GL_ARRAY_BUFFER, drawFaceQuads ? instanceBlockVBO : instanceVBO);
  glBufferData(GL_ARRAY_BUFFER, bytes, nullptr, GL_DYNAMIC_DRAW);
  if (glGetError() != GL_NO_ERROR)
  {
    activeShader->Unuse();
    return;
  }
  // The replacement store exists even if mapping or drawing later fails.
  (drawFaceQuads ? FaceStoreCount : CubeStoreCount) = count;
  auto *output = static_cast<unsigned char *>(
      glMapBufferRange(GL_ARRAY_BUFFER, 0, bytes, GL_MAP_WRITE_BIT));
  if (!output)
  {
    glGetError();
    activeShader->Unuse();
    return;
  }
  if (drawFaceQuads)
  {
    for (size_t i = 0; i < count; ++i)
    {
      const BlockDrawInstance instance{batch.ModelMatrices[i], batch.faceIndices[i], {}};
      std::memcpy(output + i * stride, &instance, sizeof(instance));
    }
  }
  else
  {
    for (size_t i = 0; i < count; ++i)
    {
      const auto mvp = vp * batch.ModelMatrices[i];
      std::memcpy(output + i * stride, &mvp, sizeof(mvp));
    }
  }

  const bool ready = glUnmapBuffer(GL_ARRAY_BUFFER) == GL_TRUE;
  if (drawFaceQuads && ready)
    activeShader->SetMat4("uVP", vp);
  if (glGetError() == GL_NO_ERROR && ready)
  {
    glBindVertexArray(vao);
    glDrawElementsInstanced(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, 0,
                            static_cast<GLsizei>(count));
  }

  activeShader->Unuse();
}

void UGeometryEngine::SetBlockAnimUniforms(
    const std::shared_ptr<UShaderProgram> &shader, BlockId blockId,
    const std::map<size_t, UTextureCube> &textures)
{
  int FrameCount = 1;
  const auto texIt = textures.find(static_cast<size_t>(blockId));
  if (texIt != textures.end())
  {
    FrameCount = static_cast<int>(texIt->second.GetNumTextureFrames());
  }
  if (FrameCount < 1)
  {
    FrameCount = 1;
  }

  const float materialTimeSec = SampleAnimationSeconds(AnimationClock.ElapsedSeconds());
  const float materialTimePhase = std::fmod(materialTimeSec, 100.0f) / 100.0f;
  int frame = 0;
  if (FrameCount > 1 && WorldInstance)
  {
    const BlockAnimationSpec &anim =
        WorldInstance->GetBlockRegistry().Animation(blockId);
    const int frametimeTicks = std::max(1, anim.FrametimeTicks);
    const float frameDuration = static_cast<float>(frametimeTicks) / 20.0f;
    if (frameDuration > 0.0f)
    {
      frame = static_cast<int>(materialTimeSec / frameDuration) % FrameCount;
      if (frame < 0)
      {
        frame = 0;
      }
    }
  }

  shader->SetInt("uAnimFrame", frame);
  shader->SetInt("uAnimFrameCount", FrameCount);
  shader->SetInt("uMaterialSeed", static_cast<int>(blockId));
  shader->SetFloat("uMaterialTimePhase", materialTimePhase);
  float textureVariation = 0.0f;
  bool waterMaterial = false;
  if (WorldInstance)
  {
    const auto catalog =
        WorldInstance->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
    if (const BlockDefinition *definition =
            FindCatalogDefinition(catalog.get(), blockId))
    {
      textureVariation = definition->Render.TextureVariation;
      waterMaterial = IsWaterFluidDefinition(definition);
    }
  }
  shader->SetFloat("uTextureVariation", textureVariation);
  shader->SetInt("uWaterMaterial", waterMaterial ? 1 : 0);
}

UFluidSurfaceMap *UGeometryEngine::BorrowFluidMediumForStreaming(const UWorld *world)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)world;
  return nullptr;
#else
  // Both desktop providers own the same paged volume. The mesh store and
  // column scan backend do not determine the medium along the camera ray.
  if (!world || WorldInstance.get() != world || !FluidSurfaceProvider || !RenderBackends.Store)
    return nullptr;
  return &FluidSurfaceProvider->Map();
#endif
}

void UGeometryEngine::PrepareFrameRendering()
{
  if (!WorldInstance)
  {
    return;
  }
  WorldInstance->EnsureDefaultCelestialBodies();
  if (const auto camera = WorldInstance->GetCurrentUserCamera())
    WorldInstance->RefreshSceneLightSampleBeforePaint(
        WorldPosToBlock(camera->GetRenderPosition()));
  WorldInstance->RefreshSkyVisualStateForRender();
  glm::mat3 inv_view_rot(1.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    inv_view_rot = glm::transpose(glm::mat3(camera->GetViewMatrix()));
  }
  FluidMap().ClearLastFrameStats();
  WeatherSample camera_weather;
  const auto weather_camera = WorldInstance->GetCurrentUserCamera();
  if (weather_camera)
  {
    camera_weather =
        WorldInstance->SampleWeatherAt(weather_camera->GetRenderPosition());
  }
  SetProbeFluidMap(&FluidMap());
  UnderwaterFogPass_.Update(*WorldInstance, Render, FluidMap(), BaseSkyColor,
                            inv_view_rot, &camera_weather,
                            BorrowFluidMediumForStreaming(WorldInstance.get()) != nullptr);
  skyColor = glm::vec4(UnderwaterFogPass_.GetSkyTint(), 1.0f);
  OverlayTintColor = UnderwaterFogPass_.GetOverlayTintColor();
  OverlayTintAlpha = UnderwaterFogPass_.GetOverlayTintAlpha();
  OverlayBlockId = UnderwaterFogPass_.GetOverlayBlockId();
  const FluidSurfaceMapFrameStats &fluid_stats = FluidMap().GetLastFrameStats();
  WorldInstance->SetLastFluidMapCpuMs(fluid_stats.CpuMs);
  WorldInstance->SetLastFluidMapGpuMs(fluid_stats.GpuMs);
  WorldInstance->SetLastFluidMapDirtyChunks(fluid_stats.DirtyChunksPending);
  WorldInstance->SetLastFluidMapFullRebuild(fluid_stats.FullRebuild);
}

PerformancePreset UGeometryEngine::EffectiveWeatherPreset() const
{
  if (!WorldInstance)
  {
    return Render.Preset;
  }
  // When SwapBuffers stalls (Wall ≪ Sim), cut weather/sky GPU cost.
  if (WorldInstance->GetLastSwapWaitMs() > 40.0 ||
      WorldInstance->GetWallFrameDelta() * 1000.0 > 50.0)
  {
    return PerformancePreset::Fast;
  }
  return Render.Preset;
}

void UGeometryEngine::ApplyFogUniforms(
    const std::shared_ptr<UShaderProgram> &shader, const glm::vec3 &cameraPos,
    bool applyBelowSurfaceFog)
{
  UnderwaterFogPass_.ApplyUniforms(shader, cameraPos, FluidMap(),
                                   applyBelowSurfaceFog,
                                   WorldInstance.get());
}

void UGeometryEngine::SetGreedyShaderMode(
    const std::shared_ptr<UShaderProgram> &shader, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, float shellAlphaThreshold)
{
  shader->SetInt("uAlphaCutout", alphaCutout ? 1 : 0);
  if (transparentPass)
  {
    shader->SetInt("uGreedyShaderMode", GreedyShaderModeToUniform(mode));
    shader->SetFloat("uShellAlphaThreshold", shellAlphaThreshold);
  }
  else
  {
    shader->SetInt("uGreedyShaderMode", 0);
    shader->SetFloat("uShellAlphaThreshold", 0.0f);
  }
}


namespace
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
void BindGreedySurfacePoint(UShaderProgram &shader, const glm::mat4 &vp,
                            bool enrolled)
{
  static const bool disabled = []
  {
    const auto *value = std::getenv("CUBA_DISABLE_GREEDY_SURFACE_RESOLVER");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  if (!enrolled || disabled)
  {
    shader.SetInt("uSurfacePointMode", 0);
    return;
  }
  shader.SetInt("uSurfacePointMode", 2);
  std::array<GLint, 4> viewport{};
  std::array<GLfloat, 2> depth{};
  GLint samples{}, clipOrigin{GL_LOWER_LEFT}, clipDepth{GL_NEGATIVE_ONE_TO_ONE};
  glGetIntegerv(GL_VIEWPORT, viewport.data());
  glGetFloatv(GL_DEPTH_RANGE, depth.data());
  glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
  if (GLEW_VERSION_4_5 || GLEW_ARB_clip_control)
  {
    glGetIntegerv(GL_CLIP_ORIGIN, &clipOrigin);
    glGetIntegerv(GL_CLIP_DEPTH_MODE, &clipDepth);
  }
  if (viewport[2] <= 0 || viewport[3] <= 0 || samples ||
      clipOrigin != GL_LOWER_LEFT || clipDepth != GL_NEGATIVE_ONE_TO_ONE ||
      glIsEnabled(GL_DEPTH_CLAMP) || glIsEnabled(GL_POLYGON_OFFSET_FILL) ||
      !std::isfinite(depth[0]) || !std::isfinite(depth[1]) || depth[0] == depth[1])
    return;
  const glm::dmat4 exactInput(vp);
  const double determinant = glm::determinant(exactInput);
  if (!std::isfinite(determinant) || determinant == 0.0)
    return;
  const glm::mat4 inverse(glm::inverse(exactInput));
  for (int col = 0; col != 4; ++col)
    for (int row = 0; row != 4; ++row)
      if (!std::isfinite(inverse[col][row]))
        return;
  shader.SetVec4("uSurfaceViewport", glm::vec4(viewport[0], viewport[1], viewport[2], viewport[3]));
  shader.SetVec2("uSurfaceDepthRange", glm::vec2(depth[0], depth[1]));
  shader.SetMat4("uSurfaceInverseMvp", inverse);
  shader.SetInt("uSurfacePointMode", 1);
}
#endif
} // namespace

void UGeometryEngine::DrawGreedyGpuBatches(
    GreedyGpuPassCache &cache, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, float shellAlphaThreshold)
{
  if (cache.batches.empty())
  {
    return;
  }
  if (greedyMeshVAO == 0 && !InitGreedyMeshBuffers())
  {
    return;
  }
  if (!greedyShader || !greedyShader->IsValid())
  {
    return;
  }

  glm::vec3 camera_position(0.0f);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
    }
  }
  if(!west_transparent_guard::AllowProgramUse(greedyShader->GetProgramID()))return;
  greedyShader->Use();
  greedyShader->SetMat4("mvp_matrix", vp);
  greedyShader->SetInt("texture0", 0);
  SetGreedyShaderMode(greedyShader, transparentPass ? alphaCutout : false,
                      transparentPass, mode, shellAlphaThreshold);
  const auto set_alpha_cutout_for_batch = [&](bool material_alpha_cutout)
  {
    const bool enabled = ShouldUseGreedyAlphaCutout(
        transparentPass, alphaCutout, material_alpha_cutout);
    greedyShader->SetInt("uAlphaCutout", enabled ? 1 : 0);
  };
  greedyShader->SetFloat(
      "uDebugTransparentFragmentMarker",
      transparentPass && mode == GreedyShaderMode::TransparentColor &&
              DebugTransparentFragmentMarkerEnabled(camera_position)
          ? 1.0f
          : 0.0f);
  greedyShader->SetFloat("uDebugFluidFragmentMarker", 0.0f);
  const bool opaqueDepthGuard = transparentPass &&
                                mode != GreedyShaderMode::ShellDepthPrepass &&
                                !DebugDisableOpaqueDepthGuard();
  if (opaqueDepthGuard)
  {
    OpaqueDepthCapture.Bind();
  }
  greedyShader->SetFloat("uLightPreviewOverride", 0.0f);
  greedyShader->SetFloat("uLightPreviewFade", 0.0f);
  OpaqueDepthCapture.ApplyShaderUniforms(greedyShader, opaqueDepthGuard);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    camera_position = camera->GetRenderPosition();
    // alphaCutout here is shader discard mode (GPF5 merges solid+cutout), not
    // a dedicated cutout-only pass — still apply underwater fog to opaque.
    // Submerged camera: the transparent (fluid) pass needs the underwater fog
    // uniforms as well, or the water plane stays raw above a fogged floor.
    ApplyFogUniforms(
        greedyShader, camera_position,
        cutum::ShouldApplyBelowSurfaceFogToPass(
            transparentPass, /*alpha_cutout=*/false,
            UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
  }
  ApplyGreedyEnvironmentUniforms(greedyShader);
  glActiveTexture(GL_TEXTURE0);

  glBindVertexArray(greedyMeshVAO);
  const GLsizei kStride = static_cast<GLsizei>(sizeof(GreedyMeshVertex));
  uint64_t draw_cmds = 0;
  uint64_t fluid_draw_calls = 0;
  uint64_t fluid_draw_indices = 0;
  const bool fluid_trace = transparentPass &&
                           FluidRenderTraceEnabled(camera_position) &&
                           WorldInstance != nullptr;
  const bool fluid_marker = transparentPass &&
                            mode == GreedyShaderMode::TransparentColor &&
                            DebugFluidFragmentMarkerEnabled(camera_position) &&
                            WorldInstance != nullptr;
  IUMeshGpuStore &store = MeshStore();
  const bool use_mdi = store.SupportsMultiDrawIndirect() &&
                       cache.usesVertexPool && cache.poolVbo != 0 &&
                       cache.poolEbo != 0;
  west_transparent_packet::Backend(transparentPass,store.BackendName(),use_mdi);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  BindGreedySurfacePoint(*greedyShader, vp,
      !use_mdi && WorldInstance && RenderBackends.Mesher &&
      std::strcmp(store.BackendName(), "cpu_staging") == 0 &&
      std::strcmp(RenderBackends.Mesher->BackendName(), "cpu_greedy") == 0);
#endif
  const bool physical_light =
      WorldInstance &&
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  greedyShader->SetBool("uUseSurfaceSectionLight", physical_light);
  greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
  SectionLightDrawTable::DisableAttribute();
  if (physical_light)
  {
    if (!SectionLightOwner || !SectionLightOwner->Bind(7, 8))
    {
      glBindVertexArray(0);
      glActiveTexture(GL_TEXTURE0);
      greedyShader->Unuse();
      return;
    }
    SectionLightOwner->CollectRetired();
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(
        greedyShader->GetUniformLocation("uSectionLightTableIncarnation"), 1,
        incarnation.data());
    glActiveTexture(GL_TEXTURE0);
  }
  std::unordered_set<const SectionRenderLightBinding *> refreshed_light;
  const auto refresh_surface_light =
      [&](const std::shared_ptr<SectionRenderLightBinding> &binding)
  {
    if (!binding || !binding->IsLive())
      return false;
    if (refreshed_light.insert(binding.get()).second)
    {
      const auto field =
          WorldInstance->GetBlockWorld().GetChunkManager().GetSectionLightField(
              binding->GeometryInputs().coord);
      const auto &previous = binding->LightSnapshot();
      if (field && (field->GetIncarnation() != previous.FieldIncarnation() ||
                    field->GetRevision() != previous.FieldRevision()))
      {
        const auto current =
            WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
                binding->GeometryInputs().coord);
        if (current && current->MatchesGeometry(binding->GeometryInputs()))
          (void)SectionLightOwner->Refresh(binding, binding->WorldEpoch(),
                                           *current);
      }
    }
    return true;
  };
  const auto prepare_direct_surface_light = [&](const GreedyGpuBatch &batch,
                                                 std::array<uint32_t, 4> *observe_words = nullptr)
  {
    greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!transparentPass && activeProbeGrid && activeProbeGrid->probe->fragments)
      glUniform1ui(activeProbeGrid->probe->fragments->batchLocation,
                   GLuint(&batch - cache.batches.data()));
#endif
    if (!physical_light)
      return true;
    if (!refresh_surface_light(batch.renderLightBinding))
      return false;
    const auto words = SectionLightOwner->PrepareDraw(batch.renderLightBinding);
    if (!words)
      return false;
    if (observe_words)
      *observe_words = *words;
    glUniform4uiv(
        greedyShader->GetUniformLocation("uSurfaceSectionLightHandle"), 1,
        words->data());
    glActiveTexture(GL_TEXTURE0);
    return true;
  };
  std::vector<SectionLightDrawTable::Words> light_rows;
  std::vector<uint8_t> resident_light_rows;
  if (physical_light && use_mdi && store.SupportsDrawLightRows() &&
      cache.batches.size() <= SectionLightDrawTable::MaxRows)
  {
    light_rows.resize(cache.batches.size());
    resident_light_rows.resize(cache.batches.size());
    for (size_t n = 0; n < cache.batches.size(); ++n)
    {
      const auto &binding = cache.batches[n].renderLightBinding;
      if (refresh_surface_light(binding) &&
          SectionLightOwner->IsResident(binding))
      {
        light_rows[n] = binding->ShaderWords();
        resident_light_rows[n] = 1;
      }
    }
  }
  bool light_draw_table_bound = false;
  const auto note_surface_submit =
      [&](unsigned path, const GreedyGpuBatch &batch)
  {
    if (physical_light && ++SurfacePhysicalDrawCounts_[path] == 1)
      CubatariumLogInfo(
          "SectionLightSurface",
          "first_physical_cpu_submit path=" + std::to_string(path) +
              " coord=(" + std::to_string(batch.chunkCoord.x) + "," +
              std::to_string(batch.chunkCoord.y) + "," +
              std::to_string(batch.chunkCoord.z) + ")");
  };
  const auto capture_cpu_light = [&](const GreedyGpuBatch &batch,
                                     std::optional<uint32_t> row,
                                     uint32_t command_buffer = 0)
  {
    if (!CaptureBoundLight_ || !physical_light || BoundLightCaptures_ >= 512)
      return;
    const auto origin = batch.chunkCoord * CHUNK_SIZE;
    const auto delta = glm::max(
        glm::max(glm::vec3(origin) - glm::vec3(.5f) - camera_position,
                 camera_position - (glm::vec3(origin) + glm::vec3(15.5f))),
        glm::vec3(0.0f));
    if (activeProbeGrid ? !activeProbeGrid->Includes(glm::vec3(origin))
                        : ((batch.blockId != 560 && batch.blockId != 376) ||
                           glm::dot(delta, delta) > 32.0f * 32.0f))
      return;
    const auto &binding = batch.renderLightBinding;
    if (!binding || !binding->IsLive() || !binding->LightSnapshot().Volume())
      return;
    std::array<uint32_t, 5> command{};
    if (row)
    {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      if (!command_buffer)
        return;
      GLint previous = 0;
      glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
      glBindBuffer(GL_COPY_READ_BUFFER, command_buffer);
      GLint64 size = 0;
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
      const auto offset = GLintptr(*row) * sizeof(command);
      if (size >= offset + sizeof(command))
        glGetBufferSubData(GL_COPY_READ_BUFFER, offset, sizeof(command),
                           command.data());
      glBindBuffer(GL_COPY_READ_BUFFER, GLuint(previous));
      // Match the GPU-consumed command to this exact indexed geometry and
      // its instanced handle row. Culled commands cannot manufacture a draw.
      if (size < offset + sizeof(command) ||
          command[0] != uint32_t(batch.indexCountGl) || command[1] != 1 ||
          command[2] != batch.eboByteOffset / sizeof(uint32_t) ||
          command[3] != batch.vboByteOffset / sizeof(GreedyMeshVertex) ||
          command[4] != *row)
        return;
#else
      return;
#endif
    }
    ++BoundLightCaptures_;
    if (!BoundLightProbe_)
      BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
    const auto &snapshot = binding->LightSnapshot();
    auto capture =
        std::make_shared<BoundSectionLightCapture>(BoundLightProbe_->Capture(
            greedyShader->GetProgramID(), binding->ShaderWords(), origin,
            *snapshot.Volume(), row));
    capture->frame_epoch = WorldInstance->GetStreamingFrameEpoch();
    capture->world_epoch = binding->WorldEpoch();
    capture->field_incarnation = snapshot.FieldIncarnation();
    capture->field_revision = snapshot.FieldRevision();
    capture->geometry_incarnation =
        binding->GeometryInputs().stamps[0].incarnation;
    capture->geometry_content = binding->GeometryInputs().stamps[0].content;
    capture->indirect_buffer = command_buffer;
    capture->indirect_command = command;
    capture->geometry_command = {
        uint32_t(batch.indexCountGl),
        uint32_t(batch.eboByteOffset / sizeof(uint32_t)),
        uint32_t(batch.vboByteOffset / sizeof(GreedyMeshVertex))};
    detail::CallingRenderThreadState().CpuWitnesses()[{batch.chunkCoord.x, batch.chunkCoord.y,
                                 batch.chunkCoord.z, batch.batchIndex,
                                 batch.blockId}] = {binding, capture};
  };
  const bool regional_weather =
      WorldInstance && WorldInstance->HasRegionalWeather();
  const auto is_fluid_block = [&](BlockId block_id)
  {
    return fluid_trace && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              block_id) == BlockRenderStyle::Fluid;
  };
  const auto note_fluid_single_submit =
      [&](const GreedyGpuBatch &batch, uint8_t submit_path)
  {
    if (!is_fluid_block(batch.blockId))
    {
      return;
    }
    ++fluid_draw_calls;
    fluid_draw_indices +=
        static_cast<uint64_t>(std::max(batch.indexCountGl, 0));
    if (WorldInstance)
    {
      NoteFluidGpuDrawWitness(cache, batch, camera_position,
                              WorldInstance->GetStreamingFrameEpoch(), mode,
                              detail::CallingRenderThreadState().FluidPassOrdinal, submit_path,
                              use_mdi);
    }
  };
  const auto note_fluid_group_submit =
      [&](BlockId block_id, size_t begin, size_t end, uint8_t submit_path)
  {
    if (!is_fluid_block(block_id))
    {
      return;
    }
    ++fluid_draw_calls;
    for (size_t index = begin; index < end; ++index)
    {
      fluid_draw_indices +=
          static_cast<uint64_t>(std::max(cache.batches[index].indexCountGl, 0));
    }
    if (WorldInstance)
    {
      for (size_t index = begin; index < end; ++index)
      {
        const GreedyGpuBatch &batch = cache.batches[index];
        if (!is_fluid_block(batch.blockId))
        {
          continue;
        }
        NoteFluidGpuDrawWitness(cache, batch, camera_position,
                                WorldInstance->GetStreamingFrameEpoch(), mode,
                                detail::CallingRenderThreadState().FluidPassOrdinal, submit_path,
                                use_mdi);
        break;
      }
    }
  };
  const bool generic_gpu_draw_state_window =
      !transparentPass && mode == GreedyShaderMode::TransparentColor &&
      detail::CallingRenderThreadState().CaptureGpu && WorldInstance != nullptr;
  glm::vec3 draw_witness_camera_position(0.0f);
  bool gpu_draw_witness_window = !transparentPass &&
                                 mode == GreedyShaderMode::TransparentColor &&
                                 PixelProbeGpuRangeWitnessEnabled();
  if (gpu_draw_witness_window && WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      draw_witness_camera_position = camera->GetRenderPosition();
    }
    else
    {
      gpu_draw_witness_window = false;
    }
  }
  else
  {
    gpu_draw_witness_window = false;
  }
  if (gpu_draw_witness_window)
  {
    const glm::vec3 delta =
        draw_witness_camera_position - glm::vec3(-2693.6f, 70.0f, 55.9646f);
    gpu_draw_witness_window = glm::dot(delta, delta) <= 64.0f;
  }
  const auto is_m483_draw_witness_batch = [&](size_t batch_index)
  {
    return gpu_draw_witness_window && batch_index < cache.batches.size() &&
           IsM483DrawStateTarget(cache.batches[batch_index], batch_index,
                                 draw_witness_camera_position);
  };
  const auto note_m483_draw_state = [&]()
  {
    if (!detail::CallingRenderThreadState().GpuCurrent.valid ||
        !UJobStageTrace::VisualBlackTraceEnabled() || !WorldInstance)
    {
      return;
    }
    VisualBlackTraceRecord trace{};
    trace.sample_kind = 17;
    trace.frame_epoch = WorldInstance->GetStreamingFrameEpoch();
    trace.cx = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.x;
    trace.cy = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.y;
    trace.cz = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.z;
    trace.camera_x =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.x));
    trace.camera_y =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.y));
    trace.camera_z =
        static_cast<int32_t>(std::floor(draw_witness_camera_position.z));
    trace.renderer_pixel_voxel_hit_x = -2701;
    trace.renderer_pixel_voxel_hit_y = 52;
    trace.renderer_pixel_voxel_hit_z = 75;
    trace.renderer_pixel_voxel_hit_block_id = 573;
    trace.renderer_pixel_voxel_mesh_ray_gpu_batch_index =
        detail::CallingRenderThreadState().GpuCurrent.batch_index;
    trace.renderer_pixel_voxel_mesh_ray_gpu_command_slot =
        detail::CallingRenderThreadState().GpuCurrent.command_slot;
    trace.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
    CopyGpuOpaqueDrawStateWitness(detail::CallingRenderThreadState().GpuCurrent, trace);
    UJobStageTrace::NoteVisualBlack(trace);
  };
  if (use_mdi)
  {
    // Local indices + baseVertex: attribs at buffer origin once.
    glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cache.poolEbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, nullptr);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(
        1, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, faceIndex)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(
        2, 2, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, u)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(
        3, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, skyLight)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(
        4, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, blockLight)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(
        5, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, wetness)));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(
        6, 1, GL_FLOAT, GL_FALSE, kStride,
        reinterpret_cast<void *>(offsetof(GreedyMeshVertex, lightPreview)));
    glEnableVertexAttribArray(6);

    if (!light_rows.empty() && cache.LightDrawTable.Prepare(light_rows))
      light_draw_table_bound = cache.LightDrawTable.BindAttribute();
    if (!light_draw_table_bound)
      SectionLightDrawTable::DisableAttribute();
    glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);

    std::vector<DrawElementsIndirectCommand> cmds;
    size_t i = 0;
    while (i < cache.batches.size())
    {
      const GreedyGpuBatch &head = cache.batches[i];
      if (!head.pooled || head.indexCountGl <= 0)
      {
        ++i;
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(head.blockId));
      if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
      {
        ++i;
        continue;
      }

      const LightPreviewUniforms light_preview =
          ComputeLightPreviewUniforms(WorldInstance.get(), head.chunkCoord);
      size_t j = i + 1;
      const bool table_light =
          physical_light && light_draw_table_bound && resident_light_rows[i];
      while ((!physical_light || table_light) && j < cache.batches.size() &&
             cache.batches[j].pooled &&
             (!physical_light || resident_light_rows[j]) &&
             cache.batches[j].indexCountGl > 0 &&
             cache.batches[j].blockId == head.blockId &&
             cache.batches[j].AlphaCutout == head.AlphaCutout &&
             (!regional_weather ||
              cache.batches[j].chunkCoord == head.chunkCoord) &&
             (!WorldInstance ||
              [&]
              {
                const LightPreviewUniforms other = ComputeLightPreviewUniforms(
                    WorldInstance.get(), cache.batches[j].chunkCoord);
                return other.override_value == light_preview.override_value &&
                       std::abs(other.fade - light_preview.fade) < 1e-3f;
              }()))
      {
        ++j;
      }

      if (physical_light && !table_light && !prepare_direct_surface_light(head))
      {
        TraceSurfaceDrawState(greedyShader, cache, i,
            WorldInstance->GetStreamingFrameEpoch(), 4,
            &WorldInstance->GetMeshService().GetCache());
        i = j;
        continue;
      }
      greedyShader->SetBool("uUseSurfaceSectionLightDrawTable", table_light);

      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, head.chunkCoord);
      }
      SetBlockAnimUniforms(greedyShader, head.blockId, textures);
      set_alpha_cutout_for_batch(head.AlphaCutout);
      const bool head_is_fluid =
          WorldInstance->GetBlockRegistry().GetRenderStyle(head.blockId) ==
          BlockRenderStyle::Fluid;
      greedyShader->SetFloat("uDebugFluidFragmentMarker",
                             fluid_marker && head_is_fluid ? 1.0f : 0.0f);
      // The active water texture (mt_water, id 575) already carries its own
      // alpha (0.42) — the earlier 0.75 multiplier stacked on it and made
      // the water nearly invisible. Keep fluid batches at native alpha.
      greedyShader->SetFloat("uFluidAlpha", 1.0f);
      greedyShader->SetFloat("uLightPreviewOverride",
                             light_preview.override_value);
      greedyShader->SetFloat("uLightPreviewFade", light_preview.fade);
      glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
      // P2: prefer GPU-resident 1:1 cmd table (instanceCount from compact).
      size_t witness_batch_index = cache.batches.size();
      if (gpu_draw_witness_window)
      {
        for (size_t k = i; k < j; ++k)
        {
          if (is_m483_draw_witness_batch(k))
          {
            witness_batch_index = k;
            break;
          }
        }
      }
      const bool has_draw_witness_batch =
          witness_batch_index < cache.batches.size();
      if (has_draw_witness_batch)
      {
        CaptureGpuOpaqueDrawState(cache, witness_batch_index, 1, vp);
      }
      const bool capture_generic_draw_state =
          generic_gpu_draw_state_window &&
          head.blockId == static_cast<BlockId>(573);
      GpuOpaqueDrawStateWitness generic_draw_state{};
      if (capture_generic_draw_state)
      {
        CaptureGpuOpaqueDrawState(cache, i, 1, vp);
        generic_draw_state = detail::CallingRenderThreadState().GpuCurrent;
      }
      const bool gpu_range_submitted =
          [&] {
            for (size_t n = i; n < j; ++n)
              TraceSurfaceDrawState(greedyShader, cache, n,
                  WorldInstance ? WorldInstance->GetStreamingFrameEpoch() : 0, 0,
                  WorldInstance ? &WorldInstance->GetMeshService().GetCache() : nullptr);
            return store.SubmitIndirectCommandsGpuRange(cache, i, j);
          }();
      if (has_draw_witness_batch)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = gpu_range_submitted;
      }
      if (gpu_range_submitted)
      {
        if (table_light)
          for (size_t n = i; n < j; ++n)
            capture_cpu_light(cache.batches[n], uint32_t(n),
                              cache.IndirectCmdsBuffer);
        note_surface_submit(table_light ? 0u : 1u, head);
        if (capture_generic_draw_state)
        {
          AppendGpuOpaqueDrawStateRangeWitness(
              generic_draw_state, cache, i, j,
              WorldInstance->GetStreamingFrameEpoch(), 1, true);
        }
        ++draw_cmds;
        note_fluid_group_submit(head.blockId, i, j, 1u);
      }
      else
      {
        const size_t cpu_command_count =
            store.BuildIndirectCommandsRange(cache, i, j, cmds);
        bool cpu_range_submitted = false;
        if (cpu_command_count > 0)
        {
          if (has_draw_witness_batch)
          {
            CaptureGpuOpaqueDrawState(cache, witness_batch_index, 2, vp);
          }
          if (capture_generic_draw_state)
          {
            CaptureGpuOpaqueDrawState(cache, i, 2, vp);
            generic_draw_state = detail::CallingRenderThreadState().GpuCurrent;
          }
          cpu_range_submitted = store.SubmitIndirectCommands(cmds);
          if (has_draw_witness_batch)
          {
            detail::CallingRenderThreadState().GpuCurrent.submitted = cpu_range_submitted;
          }
        }
        if (cpu_command_count > 0 && cpu_range_submitted)
        {
          note_surface_submit(table_light ? 0u : 1u, head);
          if (capture_generic_draw_state)
          {
            AppendGpuOpaqueDrawStateRangeWitness(
                generic_draw_state, cache, i, j,
                WorldInstance->GetStreamingFrameEpoch(), 2, true);
          }
          NoteGpuHotPathFallback();
          ++draw_cmds;
          note_fluid_group_submit(head.blockId, i, j, 2u);
        }
        else
        {
          NoteGpuHotPathFallback();
          for (size_t k = i; k < j; ++k)
          {
            const GreedyGpuBatch &gpu = cache.batches[k];
            if (gpu.drawInstanceCount == 0)
            {
              continue;
            }
            if (!prepare_direct_surface_light(gpu))
              continue;
            set_alpha_cutout_for_batch(gpu.AlphaCutout);
            const GLint base_vertex = static_cast<GLint>(
                gpu.vboByteOffset / sizeof(GreedyMeshVertex));
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
            // GLES 3.1 core has no glDrawElementsBaseVertex (desktop MDI
            // fallback only). Staging store avoids this path at runtime.
            (void)base_vertex;
            continue;
#else
            if (has_draw_witness_batch && k == witness_batch_index)
            {
              CaptureGpuOpaqueDrawState(cache, k, 3, vp);
            }
            GpuOpaqueDrawStateWitness single_draw_state{};
            if (capture_generic_draw_state)
            {
              CaptureGpuOpaqueDrawState(cache, k, 3, vp);
              single_draw_state = detail::CallingRenderThreadState().GpuCurrent;
            }
            glDrawElementsBaseVertex(
                GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
                reinterpret_cast<void *>(gpu.eboByteOffset), base_vertex);
            capture_cpu_light(gpu, std::nullopt);
            note_surface_submit(2, gpu);
            if (capture_generic_draw_state)
            {
              AppendGpuOpaqueDrawStateRangeWitness(
                  single_draw_state, cache, k, k + 1u,
                  WorldInstance->GetStreamingFrameEpoch(), 3, true);
            }
            note_fluid_single_submit(gpu, 3u);
            if (has_draw_witness_batch && k == witness_batch_index)
            {
              detail::CallingRenderThreadState().GpuCurrent.submitted = true;
            }
            ++draw_cmds;
#endif
          }
        }
      }
      if (has_draw_witness_batch)
      {
        note_m483_draw_state();
      }
      i = j;
    }

    // Non-pooled leftovers (should be rare when usesVertexPool).
    for (size_t gpu_index = 0; gpu_index < cache.batches.size(); ++gpu_index)
    {
      const GreedyGpuBatch &gpu = cache.batches[gpu_index];
      if (gpu.pooled || gpu.indexCountGl <= 0)
      {
        continue;
      }
      if (gpu.vbo == 0 || gpu.ebo == 0)
      {
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
      if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
      {
        continue;
      }
      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, gpu.chunkCoord);
      }
      SetLightPreviewUniforms(greedyShader, WorldInstance.get(),
                              gpu.chunkCoord);
      SetBlockAnimUniforms(greedyShader, gpu.blockId, textures);
      set_alpha_cutout_for_batch(gpu.AlphaCutout);
      greedyShader->SetFloat(
          "uDebugFluidFragmentMarker",
          fluid_marker && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              gpu.blockId) == BlockRenderStyle::Fluid
              ? 1.0f
              : 0.0f);
      glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
      glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.ebo);
      glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, nullptr);
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(
          1, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, faceIndex)));
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(
          2, 2, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, u)));
      glEnableVertexAttribArray(2);
      glVertexAttribPointer(
          3, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, skyLight)));
      glEnableVertexAttribArray(3);
      glVertexAttribPointer(
          4, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, blockLight)));
      glEnableVertexAttribArray(4);
      glVertexAttribPointer(
          5, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, wetness)));
      glEnableVertexAttribArray(5);
      glVertexAttribPointer(
          6, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(offsetof(GreedyMeshVertex, lightPreview)));
      glEnableVertexAttribArray(6);
      const bool witness_target = is_m483_draw_witness_batch(gpu_index);
      if (witness_target)
      {
        CaptureGpuOpaqueDrawState(cache, gpu_index, 4, vp);
      }
      if (!prepare_direct_surface_light(gpu))
        continue;
      west_transparent_packet::Draw transparent_packet_draw(gpu.blockId,gpu.chunkCoord,gpu.batchIndex,transparentPass,greedyShader->GetProgramID(),gpu.vbo,gpu.ebo,0,0,gpu.indexCountGl,store.BackendName(),gpu.renderLightBinding.get());
      if(!transparent_packet_draw.SafeForDraw()){transparent_packet_draw.Refuse();continue;}
      glDrawElements(GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT, nullptr);
      transparent_packet_draw.Finish();
      capture_cpu_light(gpu, std::nullopt);
      note_surface_submit(2, gpu);
      note_fluid_single_submit(gpu, 4u);
      if (witness_target)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = true;
        note_m483_draw_state();
      }
      NoteGpuHotPathFallback();
      ++draw_cmds;
    }
  }
  else
  {
    for (size_t gpu_index = 0; gpu_index < cache.batches.size(); ++gpu_index)
    {
      const GreedyGpuBatch &gpu = cache.batches[gpu_index];
      if (regional_weather)
      {
        ApplyGreedyChunkWeatherUniforms(greedyShader, gpu.chunkCoord);
      }
      SetBlockAnimUniforms(greedyShader, gpu.blockId, textures);
      set_alpha_cutout_for_batch(gpu.AlphaCutout);
      greedyShader->SetFloat(
          "uDebugFluidFragmentMarker",
          fluid_marker && WorldInstance->GetBlockRegistry().GetRenderStyle(
                              gpu.blockId) == BlockRenderStyle::Fluid
              ? 1.0f
              : 0.0f);
      if (gpu.indexCountGl <= 0)
      {
        continue;
      }
      const GLuint vbo = gpu.pooled ? cache.poolVbo : gpu.vbo;
      const GLuint ebo = gpu.pooled ? cache.poolEbo : gpu.ebo;
      if (vbo == 0 || ebo == 0)
      {
        continue;
      }
      const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
      if (texIt == textures.end())
      {
        continue;
      }
      const GLuint textureId = texIt->second.GetTextureId();
      if (textureId == 0)
      {
        continue;
      }
      SetLightPreviewUniforms(greedyShader, WorldInstance.get(),
                              gpu.chunkCoord);
      glBindTexture(GL_TEXTURE_2D, textureId);
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
      glVertexAttribPointer(
          0, 3, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>(gpu.pooled ? gpu.vboByteOffset : 0));
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(
          1, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, faceIndex)));
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(
          2, 2, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, u)));
      glEnableVertexAttribArray(2);
      glVertexAttribPointer(
          3, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, skyLight)));
      glEnableVertexAttribArray(3);
      glVertexAttribPointer(
          4, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, blockLight)));
      glEnableVertexAttribArray(4);
      glVertexAttribPointer(
          5, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, wetness)));
      glEnableVertexAttribArray(5);
      glVertexAttribPointer(
          6, 1, GL_FLOAT, GL_FALSE, kStride,
          reinterpret_cast<void *>((gpu.pooled ? gpu.vboByteOffset : 0) +
                                   offsetof(GreedyMeshVertex, lightPreview)));
      glEnableVertexAttribArray(6);
      const bool witness_target = is_m483_draw_witness_batch(gpu_index);
      if (witness_target)
      {
        CaptureGpuOpaqueDrawState(cache, gpu_index, 4, vp);
      }
      std::array<uint32_t, 4> observed_words{};
      auto *field_witness = full_transparent_field::Active ? &observed_words : nullptr;
      if (!prepare_direct_surface_light(gpu, field_witness))
        continue;
      west_wet_packet::Draw west_wet_draw(
          gpu.blockId, gpu.chunkCoord, transparentPass, greedyShader->GetProgramID(),
          vbo, ebo, gpu.pooled ? gpu.vboByteOffset : 0,
          gpu.pooled ? gpu.eboByteOffset : 0, gpu.indexCountGl, store.BackendName());
      west_transparent_packet::Draw transparent_packet_draw(gpu.blockId,gpu.chunkCoord,gpu.batchIndex,transparentPass,greedyShader->GetProgramID(),vbo,ebo,gpu.pooled?gpu.vboByteOffset:0,gpu.pooled?gpu.eboByteOffset:0,gpu.indexCountGl,store.BackendName(),gpu.renderLightBinding.get());
      if(!transparent_packet_draw.SafeForDraw()){transparent_packet_draw.Refuse();continue;}
      glDrawElements(
          GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
          reinterpret_cast<void *>(gpu.pooled ? gpu.eboByteOffset : 0));
      transparent_packet_draw.Finish();
      west_wet_draw.Finish();
      capture_cpu_light(gpu, std::nullopt);
      if (field_witness)
        RecordFullTransparentDraw(*WorldInstance, gpu, gpu_index, transparentPass, mode,
                                  observed_words, greedyShader->GetProgramID(), vbo, ebo,
                                  store.BackendName(), vp, BoundLightProbe_);
      note_surface_submit(2, gpu);
      note_fluid_single_submit(gpu, 5u);
      if (witness_target)
      {
        detail::CallingRenderThreadState().GpuCurrent.submitted = true;
        note_m483_draw_state();
      }
      NoteGpuHotPathFallback();
      ++draw_cmds;
    }
  }

  if (cache.usesVertexPool)
  {
    cache.VertexPool.SignalDrawComplete();
  }
  if (light_draw_table_bound)
    cache.LightDrawTable.SignalDrawComplete();
  SectionLightDrawTable::DisableAttribute();

  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.GpuDrawCmds += draw_cmds;
    if (fluid_trace)
    {
      phys.FluidDrawCallN += fluid_draw_calls;
      phys.FluidSubmittedIndexCapacityN += fluid_draw_indices;
      if (mode == GreedyShaderMode::ShellDepthPrepass)
      {
        phys.FluidShellDepthCallN += fluid_draw_calls;
      }
      else if (mode == GreedyShaderMode::TransparentColor)
      {
        phys.FluidColorPassCallN += fluid_draw_calls;
      }
    }
    phys.GpuCullMs = WorldInstance->GetMeshService().GetLastGpuCullMs();
  }

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  if (opaqueDepthGuard)
  {
    glActiveTexture(GL_TEXTURE0);
  }
  greedyShader->Unuse();
}

void UGeometryEngine::ResetWorldRenderState()
{
  FluidMap().DestroyGpuResources();
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  BlockBatchesValid = false;
  CachedMeshRevision = 0;
  CachedInstanceCount = 0;
  PreparedTransparentTextures = nullptr;
  glm::vec3 sky_tint = BaseSkyColor;
  glm::vec3 fog_color(0.05f, 0.15f, 0.35f);
  if (WorldInstance)
  {
    WorldInstance->RefreshSkyVisualStateForRender();
    const UWorld::EnvironmentState &env = WorldInstance->GetEnvironmentState();
    HorizonFogColorInput color_in;
    color_in.base_sky = BaseSkyColor;
    color_in.day = env.DayNightFactor;
    color_in.moon = env.MoonNightFactor;
    color_in.weather_atten = env.WeatherSkyAttenuation;
    color_in.cloudiness = env.Cloudiness;
    color_in.precip = env.PrecipitationIntensity;
    color_in.celestial_bodies = &env.CelestialBodies;
    const AtmosphericSkyColors atmospheric =
        ComputeAtmosphericSkyColors(color_in);
    sky_tint = atmospheric.sky_tint;
    fog_color = atmospheric.fog_color;
    if (Render.DistanceFog)
    {
      const DistanceFogParams distance_fog = ComputeDistanceFog(
          WorldInstance->GetEffectiveFogRenderDistance(), atmospheric.fog_color,
          Render.DistanceFogStartRatio,
          WorldInstance->GetEffectiveFogStartRatio(), Render.DistanceFogDensity,
          WorldInstance->GetEffectiveFogEndMarginBlocks(
              Render.DistanceFogEndMarginBlocks),
          WorldInstance->GetPresentedFogHorizonBlocks(),
          WorldInstance->GetPresentedFogStartBlocks());
      fog_color = distance_fog.Color;
    }
  }
  UnderwaterFogPass_.ResetAtmosphericColors(sky_tint, fog_color);
}

void UGeometryEngine::WarmupGreedyGpuFromWorld()
{
  if (!WorldInstance || !TextureCubeStorageInstance ||
      !Render.UseFaceQuadDraw())
  {
    return;
  }
  auto camera = WorldRenderReadModel
                    ? WorldRenderReadModel->GetCurrentUserCamera()
                    : WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  UWorldMeshService *mesh_service =
      WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService()
                           : &WorldInstance->GetMeshService();
  if (!mesh_service)
  {
    return;
  }
  const UWorldMeshService::GreedyDrawSnapshot draw =
      mesh_service->PrepareGreedyDraw(WorldInstance->GetBlockWorld(),
                                      WorldInstance->GetBlockRegistry(),
                                      camera);
  auto filter_render_ready_refs = [&](const std::vector<GreedyBatchRef> &in)
  {
    std::unordered_map<int64_t, bool> ready_cache;
    std::vector<GreedyBatchRef> out;
    out.reserve(in.size());
    for (const GreedyBatchRef &ref : in)
    {
      const int64_t key =
          (static_cast<int64_t>(ref.chunkCoord.x) << 42) ^
          ((static_cast<int64_t>(ref.chunkCoord.y) & 0x3ffll) << 32) ^
          (static_cast<int64_t>(ref.chunkCoord.z) & 0xffffffffll);
      auto it = ready_cache.find(key);
      bool ready = false;
      if (it != ready_cache.end())
      {
        ready = it->second;
      }
      else
      {
        ready = WorldInstance->IsChunkSliceRenderReady(ref.chunkCoord);
        ready_cache.emplace(key, ready);
      }
      if (ready)
      {
        out.push_back(ref);
      }
    }
    return out;
  };
  const std::vector<GreedyBatchRef> filtered_opaque =
      filter_render_ready_refs(draw.opaqueCutoutRefs);
  const std::vector<GreedyBatchRef> filtered_transparent =
      filter_render_ready_refs(draw.transparentRefs);
  const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();
  const auto &textures = TextureCubeStorageInstance->GetTextures();

  DrawGreedyOpaqueBatches(draw.cache, filtered_opaque, vp,
                          camera->GetRenderPosition(), textures,
                          draw.meshRevision, draw.cullRevision);
  DrawCrossInstancedBatches(draw.crossBatches, vp, textures, draw.meshRevision,
                            draw.cullRevision);

  GreedyTransparentDrawContext tctx{draw.cache,
                                    filtered_transparent,
                                    vp,
                                    draw.meshRevision,
                                    draw.cullRevision,
                                    camera->GetRenderPosition(),
                                    WorldInstance->GetBlockRegistry(),
                                    textures};
  PrepareTransparent(tctx);

  CachedInstanceCount = filtered_opaque.size();
  CachedMeshRevision = draw.meshRevision;
  BlockBatchesValid = true;
}

void UGeometryEngine::DrawCrossInstancedBatches(
    const std::vector<CrossInstanceBatch> &batches, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
    uint64_t cullRevision)
{
  if (batches.empty())
  {
    CrossGpuBackend.DestroyPass(CrossGpuPass);
    return;
  }
  if (!crossInstancedShader || !crossInstancedShader->IsValid())
  {
    return;
  }

  std::unordered_map<glm::ivec3, bool, IVec3Hash> render_ready_cache;
  auto is_slice_render_ready = [&](glm::ivec3 chunk) -> bool
  {
    const auto it = render_ready_cache.find(chunk);
    if (it != render_ready_cache.end())
    {
      return it->second;
    }
    const bool ready = WorldInstance->IsChunkSliceRenderReady(chunk);
    render_ready_cache.emplace(chunk, ready);
    return ready;
  };
  std::vector<CrossInstanceBatch> filtered_batches;
  filtered_batches.reserve(batches.size());
  std::vector<uint8_t> instance_selection;
  const auto block_catalog =
      WorldInstance->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  for (const CrossInstanceBatch &batch : batches)
  {
    auto fb = FilterCrossInstances(
        batch,
        [&](const CrossInstanceGpu &inst)
        {
          const glm::ivec3 chunk = UChunkManager::WorldToChunk(
              glm::ivec3(static_cast<int>(std::floor(inst.center.x)),
                         static_cast<int>(std::floor(inst.center.y)),
                         static_cast<int>(std::floor(inst.center.z))));
          const bool ready = is_slice_render_ready(chunk);
          instance_selection.push_back(ready ? 1 : 0);
          return ready;
        });
    if (const BlockDefinition *definition =
            FindCatalogDefinition(block_catalog.get(), batch.blockId))
      fb.shape = definition->Render.DecorShape;
    if (!fb.instances.empty())
    {
      filtered_batches.push_back(std::move(fb));
    }
  }
  if (filtered_batches.empty())
  {
    CrossGpuBackend.DestroyPass(CrossGpuPass);
    return;
  }
  if (!CrossGpuBackend.RefreshPass(CrossGpuPass, filtered_batches,
                                   /*candidate*/ meshRevision, cullRevision,
                                   /*expected live desire*/ meshRevision,
                                   cullRevision, instance_selection))
    return; // Retain buffers for retry, but do not draw an obsolete selection.
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().CrossBatchCount =
        CrossGpuPass.batches.size();
  }
  if (CrossGpuPass.batches.empty())
  {
    return;
  }

  GLboolean cullWasEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
  glDisable(GL_CULL_FACE);

  crossInstancedShader->Use();
  crossInstancedShader->SetMat4("mvp_matrix", vp);
  crossInstancedShader->SetInt("texture0", 0);
  SetGreedyShaderMode(crossInstancedShader, true, false,
                      GreedyShaderMode::TransparentColor, 0.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    // Submerged camera: underwater plants fog with the scene (W3.2) — the
    // shader still excludes cross quads while the camera is above water.
    ApplyFogUniforms(
        crossInstancedShader, camera->GetRenderPosition(),
        cutum::ShouldApplyBelowSurfaceFogToPass(
            /*transparent_pass=*/false, /*alpha_cutout=*/false,
            UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
  }
  ApplyGreedyEnvironmentUniforms(crossInstancedShader);
  const bool physical_light =
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  crossInstancedShader->SetBool("uUseSectionLight", physical_light);
  crossInstancedShader->SetBool("uOverrideSectionLightHandle", physical_light);
  // Sampler types must use distinct units even when the physical branch is
  // disabled by Flat policy; GL validates active sampler aliases at draw.
  crossInstancedShader->SetInt("uSectionLightAtlas", 7);
  crossInstancedShader->SetInt("uSectionLightBindings", 8);
  bool physical_bound = false;
  if (physical_light && SectionLightOwner)
  {
    SectionLightOwner->CollectRetired();
    physical_bound = SectionLightOwner->Bind(7, 8);
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(crossInstancedShader->GetUniformLocation(
                      "uSectionLightTableIncarnation"),
                  1, incarnation.data());
  }
  glActiveTexture(GL_TEXTURE0);

  for (const CrossGpuBatch &gpu : CrossGpuPass.batches)
  {
    if (gpu.instanceCount == 0 || gpu.instanceVbo == 0 || gpu.vao == 0)
    {
      continue;
    }
    const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
    if (texIt == textures.end())
    {
      continue;
    }
    const GLuint textureId = texIt->second.GetTextureId();
    if (textureId == 0)
    {
      continue;
    }
    glBindTexture(GL_TEXTURE_2D, textureId);
    SetBlockAnimUniforms(crossInstancedShader, gpu.blockId, textures);
    crossInstancedShader->SetInt("uDecorShape", static_cast<int>(gpu.shape));
    if (physical_light)
    {
      if (!physical_bound)
        continue;
      for (const auto &range : gpu.lightRanges)
      {
        if (!range.binding || !range.binding->IsLive())
          continue;
        const auto current =
            WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
                range.binding->GeometryInputs().coord);
        const auto words = PrepareRetainedSectionLightDraw(
            *SectionLightOwner, range.binding, current);
        if (!words)
          continue;
        glUniform4uiv(
            crossInstancedShader->GetUniformLocation("uSectionLightHandle"), 1,
            words->data());
        // The fallback page is transient. Draw this artifact before preparing
        // another range; never persist its handle in the instance VBO.
        if (CrossGpuBackend.DrawRange(gpu, range.first, range.count) &&
            ++CrossPhysicalDrawCount_ == 1)
        {
          const auto coord = range.binding->GeometryInputs().coord;
          CubatariumLogInfo(
              "SectionLightCross",
              "first_physical_draw coord=(" + std::to_string(coord.x) + "," +
                  std::to_string(coord.y) + "," + std::to_string(coord.z) +
                  ") count=" + std::to_string(range.count) +
                  " revision=" +
                  std::to_string(range.binding->LightSnapshot().FieldRevision()));
        }
      }
    }
    else
      CrossGpuBackend.DrawRange(gpu, 0, gpu.instanceCount);
  }
  glBindVertexArray(0);
  crossInstancedShader->Unuse();

  if (cullWasEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
}

void UGeometryEngine::DrawGreedyOpaqueBatches(
    const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, const std::map<size_t, UTextureCube> &textures,
    uint64_t meshRevision, uint64_t cullRevision)
{
  LastOpaquePackedDrawTrace.clear();
  if (WorldInstance && !PackedRepresentationSwitchBound_)
  {
    WorldInstance->GetMeshService()
        .GetCache()
        .SetOnPackedRepresentationSwitchFn(
            MakeStoredPackedSwitchCallback());
    PackedRepresentationSwitchBound_ = true;
  }
  IUMeshGpuStore &store = MeshStore();
  const bool mdi_indirect_cull = store.SupportsMultiDrawIndirect();

  // V2 / Closeout D hard lock: always use caller-filtered slice-ready refs.
  // CollectAll must not bypass IsChunkSliceRenderReady. Opaque must NEVER
  // gate on ColumnEmergeState::RenderReady (settle telem ≠ draw residency).
  // Empty refs means nothing ready — do not re-expand from the pool.
  // Frustum cull still runs via ApplyGpuCompactCull on this gated set.
  std::vector<GreedyBatchRef> upload_refs = opaqueCutoutRefs;

  if (WorldInstance)
  {
    const glm::ivec3 focus_block = WorldInstance->GetPreferredLoadFocusBlock();
    const glm::ivec3 focus_chunk = UChunkManager::WorldToChunk(focus_block);
    bool underfeet_in_draw = false;
    for (const GreedyBatchRef &ref : upload_refs)
    {
      if (ref.chunkCoord.x == focus_chunk.x &&
          ref.chunkCoord.z == focus_chunk.z)
      {
        underfeet_in_draw = true;
        break;
      }
    }
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresent =
        underfeet_in_draw ? 1 : 0;
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresentRaw =
        underfeet_in_draw ? 1 : 0;
    WorldInstance->GetPhysicsTelemetryMutable().UnderfeetOpaquePresentLatched =
        underfeet_in_draw ? 1 : 0;
    // Post-draw reconcile: streaming sampled underfeet before opaque pass.
    if (underfeet_in_draw)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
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

  std::vector<GreedyBatchRef> solid;
  std::vector<GreedyBatchRef> cutout;
  solid.reserve(upload_refs.size());
  cutout.reserve(upload_refs.size());
  for (const GreedyBatchRef &ref : upload_refs)
  {
    const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    if (batch->AlphaCutout)
    {
      cutout.push_back(ref);
    }
    else
    {
      solid.push_back(ref);
    }
  }
  // GPF5: one opaque MDI pass for solid+cutout (alphaCutout shader path).
  std::vector<GreedyBatchRef> opaque_draw;
  opaque_draw.reserve(solid.size() + cutout.size());
  opaque_draw.insert(opaque_draw.end(), solid.begin(), solid.end());
  opaque_draw.insert(opaque_draw.end(), cutout.begin(), cutout.end());
  if (WorldInstance)
  {
    WorldInstance->GetPhysicsTelemetryMutable().OpaqueMdiEligible =
        static_cast<uint64_t>(opaque_draw.size());
  }
  // Sort by blockId so MDI can MultiDraw contiguous same-texture runs.
  // sort_revision=1 invalidates pre-sort pool layouts (was always 0).
  // Phase 5.1 T4: skip std::sort when opaque_draw fingerprint unchanged.
  constexpr uint64_t kBlockIdSortRev = 1;
  auto by_block_id = [](const GreedyBatchRef &ra, const GreedyBatchRef &rb)
  {
    // Perf-root P2: blockId cached on ref — no GreedyCache.find per compare.
    return ra.blockId < rb.blockId;
  };
  auto opaque_draw_fingerprint = [](const std::vector<GreedyBatchRef> &refs)
  {
    uint64_t h = refs.size();
    for (const GreedyBatchRef &r : refs)
    {
      h ^=
          (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
          (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
          static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z));
      h ^= static_cast<uint64_t>(r.batchIndex) * 0x9e3779b97f4a7c15ull;
      h ^= static_cast<uint64_t>(r.blockId) * 0xbf58476d1ce4e5b9ull;
    }
    return h;
  };

  auto *mdi =
      mdi_indirect_cull ? dynamic_cast<UMdiVertexPoolStore *>(&store) : nullptr;
  const Frustum frustum = Frustum::FromViewProjection(vp);
  // Must match ChunkMeshCache::RebuildVisible (distance admit). 0 = plane-only
  // and false-negatives hide terrain while cross (built with MaxCullDistance)
  // remains.
  const float max_cull_distance = cache.MaxCullDistance();
  const bool horizontal_cull = cache.UseHorizontalCullDistance();

  bool opaque_cull_submitted = false;
  if (!opaque_draw.empty())
  {
    // Phase 5.2.1: Begin only on opaque here. Transparent Begin moves to
    // PrepareTransparent; cutout pass is destroyed below. RefreshPassRefs
    // MeshRevAbsorb early-out skips upload — Begin is a counter reset only.
    // Phase 5.4.4 EnterUnsyncDiet: soft cap while lit-gate. Cap 32 (8 starved
    // soft_force enter → holes_rate regress on fly).
    {
      const bool enter_diet =
          WorldInstance && WorldInstance->IsEnterLitGateActive();
      const bool sync_only_enter = UGreedyVertexPool::SyncRequested();
      GreedyGpuOpaque.VertexPool.SetMaxUnsyncUploadsPerFrame(
          enter_diet ? (sync_only_enter ? 0 : 32) : 64);
    }
    GreedyGpuOpaque.VertexPool.BeginUploadFrame();
    const uint64_t draw_fp = opaque_draw_fingerprint(opaque_draw);
    const bool draw_set_stable =
        draw_fp == CachedOpaqueDrawFingerprint &&
        !CachedOpaqueSortedRefs.empty() &&
        CachedOpaqueSortedRefs.size() == opaque_draw.size();
    if (draw_set_stable)
    {
      opaque_draw = CachedOpaqueSortedRefs;
    }
    else
    {
      std::sort(opaque_draw.begin(), opaque_draw.end(), by_block_id);
      CachedOpaqueSortedRefs = opaque_draw;
      CachedOpaqueDrawFingerprint = draw_fp;
      CachedOpaqueCullInputKey = {};
      CachedOpaqueCullFocusValid = false;
      CachedOpaqueCmdOnValid = false;
      CachedOpaqueCullVbValid = false;
      CachedOpaqueCullVbDeltaStreak = 0;
    }
    GLboolean cullWasEnabled = GL_TRUE;
    if (!cutout.empty())
    {
      glGetBooleanv(GL_CULL_FACE, &cullWasEnabled);
      glDisable(GL_CULL_FACE);
    }
    double refresh_ms = 0.0;
    double cull_ms = 0.0;
    double gpu_draw_ms = 0.0;
    {
      UScopedPhase refresh_phase(&refresh_ms);
      store.RefreshPassRefs(GreedyGpuOpaque, cache, opaque_draw, meshRevision,
                            cullRevision, kBlockIdSortRev);
    }
    if (mdi)
    {
      UScopedPhase cull_phase(&cull_ms);
      // Keep exact GPU CullStats reads out of the frame path. The fence is
      // polled with timeout=0, but glGetBufferSubData can still stall the CPU.
      // LastCullOpaqueOn falls back to the CPU AABB estimate for reuse policy;
      // exact readback remains available through the explicit one-shot request.
      mdi->SetCullStatsReadbackEnabled(false);
      // Phase 5.3.4 / audit M06: CullInputKey-gated skip + light-cruise +
      // reuse.
      float move_spd = 0.0f;
      bool focus_missing = false;
      bool vb_edge = false;
      int miss_horiz = 0;
      int vb_focus_n = 0;
      int vb_stalled_n = 0;
      int vb_no_ticket_n = 0;
      glm::ivec2 focus_xz(0);
      if (WorldInstance)
      {
        const auto &pt = WorldInstance->GetPhysicsTelemetry();
        move_spd = pt.MovementSpeed;
        focus_missing = pt.FocusMissingMesh != 0;
        miss_horiz = pt.MissHoriz;
        vb_focus_n = pt.VisibleBlackFocusN;
        vb_stalled_n = pt.VisibleBlackStalledN;
        vb_no_ticket_n = pt.VisibleBlackNoTicketN;
        // Phase 5.7R5: ΔVB hysteresis (|Δ|≥4 or streak≥2) — not micro flicker.
        if (CachedOpaqueCullVbValid && vb_focus_n != CachedOpaqueCullVbFocusN)
        {
          ++CachedOpaqueCullVbDeltaStreak;
        }
        else if (CachedOpaqueCullVbValid)
        {
          CachedOpaqueCullVbDeltaStreak = 0;
        }
        vb_edge = OpaqueCullVbEdgeBlocks(
            vb_focus_n, CachedOpaqueCullVbFocusN, vb_stalled_n,
            CachedOpaqueCullVbStalledN, vb_no_ticket_n, miss_horiz,
            CachedOpaqueCullVbValid, CachedOpaqueCullVbDeltaStreak);
        focus_xz = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
      }
      CachedOpaqueCullVbFocusN = vb_focus_n;
      CachedOpaqueCullVbStalledN = vb_stalled_n;
      CachedOpaqueCullVbValid = WorldInstance != nullptr;
      const uint64_t opaque_cmd_on =
          CachedOpaqueCmdOnValid ? CachedOpaqueCmdOn : 0;
      const uint64_t opaque_cmd_on_prev =
          CachedOpaqueCmdOnValid ? CachedOpaqueCmdOnPrev : 1;
      const bool focus_unchanged =
          CachedOpaqueCullFocusValid && focus_xz == CachedOpaqueCullFocusXZ;
      const CullInputKey opaque_cull_key =
          MakeCullInputKey(CullPassId::OpaqueGpuCompact, meshRevision,
                           cullRevision, cameraPos, vp, max_cull_distance,
                           horizontal_cull, GreedyGpuOpaque.GpuCompactActive);
      const bool light_cruise_skip =
          focus_unchanged &&
          ShouldSkipOpaqueCullLightCruise(
              draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
              GreedyGpuOpaque.IndirectCullReady,
              GreedyGpuOpaque.GpuCompactActive, move_spd, focus_missing,
              vb_edge, miss_horiz);
      const uint32_t cull_parity = OpaqueCullFrameParity++;
      const bool compact_reuse = ShouldReuseOpaqueCullCompact(
          draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
          GreedyGpuOpaque.GpuCompactActive, focus_unchanged, focus_missing,
          vb_edge, opaque_cmd_on, opaque_cmd_on_prev, cull_parity, miss_horiz);
      const bool stable_skip = ShouldSkipOpaqueCullStable(
          draw_set_stable, CachedOpaqueCullInputKey, opaque_cull_key,
          GreedyGpuOpaque.IndirectCullReady, GreedyGpuOpaque.GpuCompactActive,
          focus_missing, vb_edge, miss_horiz);
      const bool do_skip =
          stable_skip || light_cruise_skip || compact_reuse ||
          ShouldDeferOpaqueCompactCullForDeadline(
              UFrameDeadline::Get().RemainingMs(),
              GreedyGpuOpaque.GpuCompactActive, focus_missing, vb_edge,
              CullInputKeyAllowsCacheReuse(CachedOpaqueCullInputKey,
                                           opaque_cull_key),
              miss_horiz);
      if (!do_skip)
      {
        // Phase 5.7R7.2: cruise spd>1.5 → probe period 10; underfeet/VB force.
        const bool force_aabb_probe =
            OpaqueCullUnderfeetMissBlocks(focus_missing, miss_horiz) || vb_edge;
        const int aabb_probe_period =
            (move_spd > 1.5f && !force_aabb_probe) ? 10 : 3;
        const bool ok = mdi->ApplyGpuCompactCull(
            GreedyGpuOpaque, frustum, cameraPos, max_cull_distance,
            horizontal_cull, aabb_probe_period, force_aabb_probe);
        if (!ok && WorldInstance)
        {
          WorldInstance->GetPhysicsTelemetryMutable().GpuCompactFailOpenN++;
        }
        CachedOpaqueCullInputKey = opaque_cull_key;
        CachedOpaqueCullInputKey.resultValid = GreedyGpuOpaque.GpuCompactActive;
        CachedOpaqueCullFocusXZ = focus_xz;
        CachedOpaqueCullFocusValid = true;
        const uint64_t cmd_on = mdi->LastCullOpaqueOn();
        CachedOpaqueCmdOnPrev =
            CachedOpaqueCmdOnValid ? CachedOpaqueCmdOn : cmd_on;
        CachedOpaqueCmdTotal = mdi->LastCullOpaqueTotal();
        CachedOpaqueAabbWouldOn = mdi->LastCpuAabbWouldOn();
        CachedOpaqueCmdOn = cmd_on;
        opaque_cull_submitted = true;
        CachedOpaqueCmdOnValid = true;
      }
      else if (WorldInstance)
      {
        WorldInstance->GetPhysicsTelemetryMutable().OpaqueCullSkippedN++;
      }
    }
    {
      UScopedPhase gpu_draw_phase(&gpu_draw_ms);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      std::optional<FragmentScope> fragments;
      if (activeProbeGrid && greedyShader && greedyShader->IsValid())
        fragments.emplace(*activeProbeGrid->probe, greedyShader->GetProgramID());
#endif
      DrawGreedyGpuBatches(GreedyGpuOpaque, vp, textures, true, false,
                           GreedyShaderMode::TransparentColor, 0.0f);
    }
    if (!cutout.empty() && cullWasEnabled)
    {
      glEnable(GL_CULL_FACE);
    }
    if (WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.SceneOpaqueRefreshMs = refresh_ms;
      phys.SceneOpaqueCullMs = cull_ms;
      phys.SceneOpaqueGpuDrawMs = gpu_draw_ms;
    }
  }
  else
  {
    CachedOpaqueSortedRefs.clear();
    CachedOpaqueDrawFingerprint = 0;
    CachedOpaqueCullInputKey = {};
    CachedOpaqueCullFocusValid = false;
    CachedOpaqueCmdOnValid = false;
    CachedOpaqueCullVbValid = false;
    CachedOpaqueCullVbDeltaStreak = 0;
  }
  if (!cutout.empty())
  {
    MeshStore().DestroyPass(GreedyGpuCutout);
  }
  if (WorldInstance)
  {
    const size_t used = GreedyGpuOpaque.VertexPool.UsedBytes() +
                        GreedyGpuCutout.VertexPool.UsedBytes() +
                        GreedyGpuTransparent.VertexPool.UsedBytes();
    const size_t cap = GreedyGpuOpaque.VertexPool.CapacityBytes() +
                       GreedyGpuCutout.VertexPool.CapacityBytes() +
                       GreedyGpuTransparent.VertexPool.CapacityBytes();
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.CullSubmitCpuMs = 0.0;
    phys.CullGpuExecMs = -1.0;
    phys.OpaqueMdiCullTotalMs = 0.0;
    phys.OpaqueMdiCullAabbProbeCpuMs = 0.0;
    phys.OpaqueMdiCullFallbackCpuMs = 0.0;
    phys.OpaqueMdiCullSetupCpuMs = 0.0;
    phys.OpaqueMdiCullQueryPollCpuMs = 0.0;
    phys.OpaqueMdiCullPostSubmitCpuMs = 0.0;
    phys.OpaqueMdiCullStatsPollCpuMs = 0.0;
    phys.OpaqueMdiCullStatsFencePollCpuMs = 0.0;
    phys.OpaqueMdiCullStatsBufferReadCpuMs = 0.0;
    phys.OpaqueMdiCullStatsArmCpuMs = 0.0;
    phys.OpaqueMdiCullBatchStateCpuMs = 0.0;
    phys.OpaqueMdiCullPostSubmitOtherCpuMs = 0.0;
    phys.OpaqueMdiCullUnattributedCpuMs = 0.0;
    phys.GpuPoolUsedMb = static_cast<double>(used) / (1024.0 * 1024.0);
    phys.GpuPoolCapMb = static_cast<double>(cap) / (1024.0 * 1024.0);
    phys.VertexPoolFill =
        cap > 0 ? static_cast<double>(used) / static_cast<double>(cap) : 0.0;
    phys.PoolUnsyncUploads =
        GreedyGpuOpaque.VertexPool.ConsumeUnsyncUploads() +
        GreedyGpuCutout.VertexPool.ConsumeUnsyncUploads() +
        GreedyGpuTransparent.VertexPool.ConsumeUnsyncUploads();
    phys.PoolFenceWaitMs = GreedyGpuOpaque.VertexPool.ConsumeFenceWaitMs() +
                           GreedyGpuCutout.VertexPool.ConsumeFenceWaitMs() +
                           GreedyGpuTransparent.VertexPool.ConsumeFenceWaitMs();
    phys.PoolRetiredReclaimedN =
        GreedyGpuOpaque.VertexPool.ConsumeRetiredReclaimedN() +
        GreedyGpuCutout.VertexPool.ConsumeRetiredReclaimedN() +
        GreedyGpuTransparent.VertexPool.ConsumeRetiredReclaimedN();
    phys.PoolFenceTimeoutN =
        GreedyGpuOpaque.VertexPool.ConsumeFenceTimeoutN() +
        GreedyGpuCutout.VertexPool.ConsumeFenceTimeoutN() +
        GreedyGpuTransparent.VertexPool.ConsumeFenceTimeoutN();
    phys.PoolReserveBumpN =
        GreedyGpuOpaque.VertexPool.ConsumeReserveBumpN() +
        GreedyGpuCutout.VertexPool.ConsumeReserveBumpN() +
        GreedyGpuTransparent.VertexPool.ConsumeReserveBumpN();
    phys.PublicationIncompleteMaterialN =
        ConsumePublicationIncompleteMaterialN();
    phys.PublicationOomRetainN = ConsumePublicationOomRetainN();
    phys.PublicationMaterialBlockIdFlipN =
        static_cast<int>(ConsumePublicationMaterialBlockIdFlipN());
    phys.PublicationOverloadRetainN =
        phys.PublicationIncompleteMaterialN + phys.PublicationOomRetainN;
    phys.PubVerChangedWithoutFreshN = ConsumePubVerChangedWithoutFreshN();
    phys.PassMeshRevLagMax = ConsumePassMeshRevLagMax();
    phys.CullStatsSyncReadN = ConsumeCullStatsSyncReadN();
    phys.PoolRetiredPendingN =
        static_cast<int>(GreedyGpuOpaque.VertexPool.RetiredSlotCount() +
                         GreedyGpuOpaque.VertexPool.PendingRetireCount() +
                         GreedyGpuCutout.VertexPool.RetiredSlotCount() +
                         GreedyGpuCutout.VertexPool.PendingRetireCount() +
                         GreedyGpuTransparent.VertexPool.RetiredSlotCount() +
                         GreedyGpuTransparent.VertexPool.PendingRetireCount());
    phys.PoolFreeSlotN =
        static_cast<int>(GreedyGpuOpaque.VertexPool.FreeSlotCount() +
                         GreedyGpuCutout.VertexPool.FreeSlotCount() +
                         GreedyGpuTransparent.VertexPool.FreeSlotCount());
    if (mdi)
    {
      // The transparent pass shares this store. During opaque reuse its
      // LastCull* values can still describe transparent draws from last frame.
      phys.OpaqueCmdTotal = CachedOpaqueCmdOnValid ? CachedOpaqueCmdTotal : 0;
      phys.OpaqueCmdOn = CachedOpaqueCmdOnValid ? CachedOpaqueCmdOn : 0;
      phys.CpuAabbWouldOn = CachedOpaqueCmdOnValid ? CachedOpaqueAabbWouldOn : 0;
      phys.ChunkMeshedCulled0 = phys.OpaqueCmdTotal > phys.OpaqueCmdOn
                                    ? phys.OpaqueCmdTotal - phys.OpaqueCmdOn
                                    : 0;
      // A36 S1: one bounded cull span per frame when opaque cull excludes
      // draws.
      if (phys.ChunkMeshedCulled0 > 0)
      {
        const glm::ivec3 fc = UChunkManager::WorldToChunk(
            glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                       static_cast<int>(std::floor(cameraPos.y)),
                       static_cast<int>(std::floor(cameraPos.z))));
        UJobStageTrace::NoteCullDecision(fc.x, fc.y, fc.z,
                                         /*cull_decision=*/1);
      }
      phys.GpuCullIndirect = 1.0;
    }
    // A reused draw list has no fresh opaque cull cost to attribute.
    if (mdi && opaque_cull_submitted)
    {
      phys.CullSubmitCpuMs = mdi->LastCullSubmitCpuMs();
      phys.OpaqueMdiCullTotalMs = mdi->LastCullTotalMs();
      phys.OpaqueMdiCullAabbProbeCpuMs = mdi->LastCullAabbProbeCpuMs();
      phys.OpaqueMdiCullFallbackCpuMs = mdi->LastCullFallbackCpuMs();
      phys.OpaqueMdiCullSetupCpuMs = mdi->LastCullSetupCpuMs();
      phys.OpaqueMdiCullQueryPollCpuMs = mdi->LastCullQueryPollCpuMs();
      phys.OpaqueMdiCullPostSubmitCpuMs = mdi->LastCullPostSubmitCpuMs();
      phys.OpaqueMdiCullStatsPollCpuMs = mdi->LastCullStatsPollCpuMs();
      phys.OpaqueMdiCullStatsFencePollCpuMs =
          mdi->LastCullStatsFencePollCpuMs();
      phys.OpaqueMdiCullStatsBufferReadCpuMs =
          mdi->LastCullStatsBufferReadCpuMs();
      phys.OpaqueMdiCullStatsArmCpuMs = mdi->LastCullStatsArmCpuMs();
      phys.OpaqueMdiCullBatchStateCpuMs = mdi->LastCullBatchStateCpuMs();
      phys.OpaqueMdiCullPostSubmitOtherCpuMs =
          mdi->LastCullPostSubmitOtherCpuMs();
      const double mdi_cull_attributed =
          phys.OpaqueMdiCullAabbProbeCpuMs + phys.OpaqueMdiCullFallbackCpuMs +
          phys.OpaqueMdiCullSetupCpuMs + phys.OpaqueMdiCullQueryPollCpuMs +
          phys.CullSubmitCpuMs + phys.OpaqueMdiCullPostSubmitCpuMs;
      phys.OpaqueMdiCullUnattributedCpuMs =
          (std::max)(0.0, phys.OpaqueMdiCullTotalMs - mdi_cull_attributed);
      if (mdi->CullGpuTimingAvailable())
      {
        phys.CullGpuExecMs = mdi->LastCullGpuExecMs();
      }
    }
  }

  // A published packed mesh can replace its last MDI batch at any RD.
  // Keep the per-draw ordered light fallback when permanent slots run out.
  const auto &packed_opaque_refs = cache.GetGpuPackedOpaqueRefs();
  std::vector<GpuPackedChunkRef> packed_opaque_draw;
  const std::vector<GpuPackedChunkRef> *packed_to_draw = &packed_opaque_refs;
  const glm::ivec3 cam_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                 static_cast<int>(std::floor(cameraPos.y)),
                 static_cast<int>(std::floor(cameraPos.z))));
  const int packed_radius = WorldInstance ? WorldInstance->GetEffectiveRenderDistance() : 4;
  const auto packed_near = [&](const glm::ivec3 &coord)
  {
    return InPackedDrawRange(coord, cam_chunk, packed_radius);
  };
  auto mdi_has_drawable_batch = [&](const glm::ivec3 &coord) -> bool
  {
    const auto has_executable_batch = [&](const GreedyGpuPassCache &pass)
    {
      for (const GreedyGpuBatch &gpu : pass.batches)
      {
        if (gpu.chunkCoord != coord || gpu.indexCountGl <= 0)
        {
          continue;
        }
        if (gpu.pooled && pass.poolVbo != 0 && pass.poolEbo != 0)
        {
          return true;
        }
        if (!gpu.pooled && gpu.vbo != 0 && gpu.ebo != 0)
        {
          return true;
        }
      }
      return false;
    };
    return has_executable_batch(GreedyGpuOpaque) ||
           has_executable_batch(GreedyGpuCutout);
  };
  auto note_dual_if_packed_and_mdi = [&](const glm::ivec3 &coord)
  {
    if (!WorldInstance || !mdi_has_drawable_batch(coord))
    {
      return;
    }
    ++WorldInstance->GetPhysicsTelemetryMutable().PassDualBackendSameCoordN;
  };
  if (mdi && store.SupportsMultiDrawIndirect() && !opaque_draw.empty() &&
      !packed_opaque_refs.empty())
  {
    packed_opaque_draw.reserve(packed_opaque_refs.size());
    for (const GpuPackedChunkRef &pref : packed_opaque_refs)
    {
      if (!packed_near(pref.chunkCoord))
      {
        continue;
      }
      bool found = false;
      // CPU refs are not proof that the current mesh is resident on the GPU.
      // Keep the packed predecessor visible until an executable MDI batch has
      // actually been published for this chunk.
      found = mdi_has_drawable_batch(pref.chunkCoord);
      if (!found)
      {
        packed_opaque_draw.push_back(pref);
        // Renamed meaning (audit S3): packed drawn while absent from MDI
        // resident and CPU opaque_draw — not proof of stale dual-draw.
        if (WorldInstance)
        {
          ++WorldInstance->GetPhysicsTelemetryMutable()
                .PassPackedWithoutMdiResidentN;
        }
      }
    }
    packed_to_draw = &packed_opaque_draw;
  }
  else if (!packed_opaque_refs.empty())
  {
    // Apply the same representation check when the MDI draw path is inactive.
    // Merely retaining a stale batch record cannot suppress packed fallback.
    packed_opaque_draw.reserve(packed_opaque_refs.size());
    for (const GpuPackedChunkRef &pref : packed_opaque_refs)
    {
      if (!packed_near(pref.chunkCoord))
      {
        continue;
      }
      if (mdi_has_drawable_batch(pref.chunkCoord))
      {
        continue;
      }
      packed_opaque_draw.push_back(pref);
    }
    packed_to_draw = &packed_opaque_draw;
  }
  // Honest dual-draw: any packed we still schedule while MDI resident owns it.
  for (const GpuPackedChunkRef &pref : *packed_to_draw)
  {
    note_dual_if_packed_and_mdi(pref.chunkCoord);
  }
  size_t packed_opaque_drawn = 0;
  double packed_ms = 0.0;
  {
    UScopedPhase packed_phase(&packed_ms);
    if (!packed_to_draw->empty())
    {
      packed_opaque_drawn =
          DrawPackedGpuMeshes(cache, *packed_to_draw, vp, textures, false,
                              GreedyShaderMode::TransparentColor, 0.0f);
    }
  }
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.SceneOpaquePackedMs = packed_ms;
    phys.OpaqueGpuPackedN = static_cast<uint64_t>(packed_opaque_drawn);
    phys.OpaqueDrawN = phys.OpaqueCmdOn + phys.OpaqueGpuPackedN;
    // A packed-only world can skip every conventional greedy batch.
    // Report the selected backends even when that pass never runs.
    if (RenderBackends.Mesher)
    {
      phys.BackendMesher = RenderBackends.Mesher->BackendName();
    }
    if (RenderBackends.Store)
    {
      phys.BackendStore = RenderBackends.Store->BackendName();
    }
    if (RenderBackends.Cull)
    {
      phys.BackendCull = RenderBackends.Cull->BackendName();
    }
    if (FluidSurfaceProvider)
    {
      phys.BackendFluid = FluidSurfaceProvider->BackendName();
      phys.GpuFluidScanOn = PreferGpuFluidColumnScan() ? 1.0 : 0.0;
    }
    {
      const LightingMode mode = WorldInstance->GetLightingPipeline().GetMode();
      phys.BackendLightingMode =
          mode == LightingMode::Flat
              ? "flat"
              : ((phys.BackendMesher.find("gpu_") != std::string::npos ||
                  phys.BackendMesher.find("android_gpu") == 0)
                     ? "gpu_full"
                     : "full");
    }
    {
      const RenderBackendCaps &caps = GetActiveRenderBackendCaps();
      phys.CapsHasCompute = caps.HasCompute ? 1.0 : 0.0;
      phys.CapsHasSsbo = caps.HasSsbo ? 1.0 : 0.0;
      phys.CapsProbeCompleted = caps.ProbeCompleted ? 1.0 : 0.0;
      phys.AndroidGpuUserPref = Render.AndroidGpuEnabled ? 1.0 : 0.0;
      phys.AndroidGpuEffective = caps.AllowAndroidGpu ? 1.0 : 0.0;
      phys.AndroidGpuDenyReason = caps.AndroidGpuDenyReason;
      phys.GlVersion = caps.GlVersion;
      phys.GlRenderer = caps.GlRenderer;
    }
  }
}

size_t UGeometryEngine::DrawPackedGpuMeshes(
    const UChunkMeshCache &cache,
    const std::vector<GpuPackedChunkRef> &chunk_refs, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool transparent_pass,
    GreedyShaderMode mode, float shell_alpha)
{
  const bool capture_opaque_packed_trace =
      !transparent_pass && UJobStageTrace::VisualBlackTraceEnabled();
  const auto get_opaque_trace = [&](glm::ivec3 coord) -> PackedOpaqueDrawTrace *
  {
    if (!capture_opaque_packed_trace)
    {
      return nullptr;
    }
    const auto it = std::find_if(LastOpaquePackedDrawTrace.begin(),
                                 LastOpaquePackedDrawTrace.end(),
                                 [&](const PackedOpaqueDrawTrace &entry)
                                 { return entry.coord == coord; });
    if (it != LastOpaquePackedDrawTrace.end())
    {
      return &*it;
    }
    PackedOpaqueDrawTrace trace{};
    trace.coord = coord;
    trace.selected = 1;
    LastOpaquePackedDrawTrace.push_back(trace);
    return &LastOpaquePackedDrawTrace.back();
  };
  if (capture_opaque_packed_trace)
  {
    for (const GpuPackedChunkRef &chunk : chunk_refs)
    {
      (void)get_opaque_trace(chunk.chunkCoord);
    }
  }
  const UGpuMeshPipeline *pipeline = cache.GetGpuMeshPipeline();
  if (pipeline && pipeline->IsReady() && !chunk_refs.empty())
    west_transparent_packet::Unsupported(transparent_pass,"unsupported_packed_renderer_scope");
  if (!pipeline || !pipeline->IsReady() || chunk_refs.empty())
  {
    return 0;
  }
  if (!packedGreedyShader || !packedGreedyShader->IsValid())
  {
    return 0;
  }
  if (greedyMeshVAO == 0 && !InitGreedyMeshBuffers())
  {
    return 0;
  }
  if (capture_opaque_packed_trace)
  {
    for (PackedOpaqueDrawTrace &trace : LastOpaquePackedDrawTrace)
    {
      trace.draw_path_ready = 1;
    }
  }

  glm::vec3 camera_position(0.0f);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
    }
  }
  packedGreedyShader->Use();
  packedGreedyShader->SetMat4("mvp_matrix", vp);
  packedGreedyShader->SetInt("texture0", 0);
  SetGreedyShaderMode(packedGreedyShader, false, transparent_pass, mode,
                      shell_alpha);
  packedGreedyShader->SetFloat(
      "uDebugTransparentFragmentMarker",
      transparent_pass && mode == GreedyShaderMode::TransparentColor &&
              DebugTransparentFragmentMarkerEnabled(camera_position)
          ? 1.0f
          : 0.0f);
  packedGreedyShader->SetFloat("uDebugFluidFragmentMarker", 0.0f);
  const bool opaque_depth_guard = transparent_pass &&
                                  mode != GreedyShaderMode::ShellDepthPrepass &&
                                  !DebugDisableOpaqueDepthGuard();
  if (opaque_depth_guard)
  {
    OpaqueDepthCapture.Bind();
  }
  OpaqueDepthCapture.ApplyShaderUniforms(packedGreedyShader,
                                         opaque_depth_guard);
  if (WorldInstance)
  {
    if (auto camera = WorldInstance->GetCurrentUserCamera())
    {
      camera_position = camera->GetRenderPosition();
      ApplyFogUniforms(
          packedGreedyShader, camera_position,
          cutum::ShouldApplyBelowSurfaceFogToPass(
              transparent_pass, false,
              UnderwaterFogPass_.GetUnderwaterFogSubmerged() > 0.5f));
    }
    ApplyGreedyEnvironmentUniforms(packedGreedyShader);
  }
  packedGreedyShader->SetFloat("uLightPreviewOverride", 0.0f);
  packedGreedyShader->SetFloat("uLightPreviewFade", 0.0f);
  const bool physical_light =
      WorldInstance &&
      WorldInstance->GetLightingPipeline().GetMode() == LightingMode::Full;
  packedGreedyShader->SetBool("uUseSurfaceSectionLight", physical_light);
  if (physical_light)
  {
    if (!SectionLightOwner)
    {
      packedGreedyShader->Unuse();
      glActiveTexture(GL_TEXTURE0);
      return 0;
    }
    SectionLightOwner->CollectRetired();
    if (!SectionLightOwner->Bind(7, 8))
    {
      packedGreedyShader->Unuse();
      glActiveTexture(GL_TEXTURE0);
      return 0;
    }
    const auto incarnation = SectionLightOwner->ShaderIncarnation();
    glUniform2uiv(
        packedGreedyShader->GetUniformLocation("uSectionLightTableIncarnation"),
        1, incarnation.data());
  }
  glActiveTexture(GL_TEXTURE0);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0,
                   pipeline->GetAllocator().GetQuadSsbo());
  glBindVertexArray(greedyMeshVAO);

  size_t packed_draw_chunks = 0;
  uint64_t fluid_draw_calls = 0;
  uint64_t fluid_draw_indices = 0;
  const bool fluid_trace = transparent_pass &&
                           FluidRenderTraceEnabled(camera_position) &&
                           WorldInstance != nullptr;
  const bool fluid_marker = transparent_pass &&
                            mode == GreedyShaderMode::TransparentColor &&
                            DebugFluidFragmentMarkerEnabled(camera_position) &&
                            WorldInstance != nullptr;
  for (const GpuPackedChunkRef &chunk : chunk_refs)
  {
    PackedOpaqueDrawTrace *trace = capture_opaque_packed_trace
                                       ? get_opaque_trace(chunk.chunkCoord)
                                       : nullptr;
    const GpuMeshSlot *slot =
        pipeline->GetAllocator().GetSlot(chunk.chunkCoord);
    if (!slot || slot->QuadCount == 0)
    {
      continue;
    }
    if (trace)
    {
      trace->slot_present = 1;
      trace->slot_quad_count = slot->QuadCount;
    }
    if (WorldInstance &&
        !WorldInstance->IsChunkSliceRenderReady(chunk.chunkCoord))
    {
      NoteRendererGateCandidate(
          *WorldInstance, cache, chunk.chunkCoord,
          WorldInstance->GetCurrentUserCamera()
              ? WorldInstance->GetCurrentUserCamera()->GetRenderPosition()
              : glm::vec3(0.0f),
          transparent_pass ? 4u : 3u, 0u, slot->QuadCount, false);
      continue;
    }
    if (trace)
    {
      trace->slice_ready = 1;
    }
    if (WorldInstance && WorldInstance->HasRegionalWeather())
    {
      ApplyGreedyChunkWeatherUniforms(packedGreedyShader, chunk.chunkCoord);
    }
    if (WorldInstance)
    {
      NoteRendererGateCandidate(
          *WorldInstance, cache, chunk.chunkCoord,
          WorldInstance->GetCurrentUserCamera()
              ? WorldInstance->GetCurrentUserCamera()->GetRenderPosition()
              : glm::vec3(0.0f),
          transparent_pass ? 4u : 3u, 0u, slot->QuadCount, true);
    }
    std::optional<std::array<uint32_t, 4>> direct_light_words;
    if (physical_light)
    {
      const auto &binding = chunk.renderLightBinding;
      if (!binding || !binding->IsLive())
        continue;
      const auto current =
          WorldInstance->GetBlockWorld().CaptureRenderLightSnapshot(
              binding->GeometryInputs().coord);
      const auto words = PrepareRetainedSectionLightDraw(
          *SectionLightOwner, binding, current);
      if (!words)
        continue;
      direct_light_words = words;
      glUniform4uiv(
          packedGreedyShader->GetUniformLocation("uSurfaceSectionLightHandle"),
          1, words->data());
      // Ordered fallback is transient. Submit all this artifact's ranges
      // before preparing a different chunk's physical field.
      glActiveTexture(GL_TEXTURE0);
    }
    ++packed_draw_chunks;
    const glm::ivec3 origin = chunk.chunkCoord * CHUNK_SIZE;
    packedGreedyShader->SetIVec3("chunkOrigin", origin);
    SetLightPreviewUniforms(packedGreedyShader, WorldInstance.get(),
                            chunk.chunkCoord);
    for (const GpuBlockDrawRange &range : chunk.blockRanges)
    {
      if (range.Transparent != transparent_pass)
      {
        continue;
      }
      if (trace)
      {
        ++trace->opaque_range_count;
        trace->opaque_range_quad_count += range.quadCount;
        if (trace->first_opaque_range_block_id < 0)
        {
          trace->first_opaque_range_block_id = range.blockId;
        }
      }
      const auto texIt = textures.find(static_cast<size_t>(range.blockId));
      if (texIt == textures.end())
      {
        if (trace)
        {
          ++trace->missing_texture_entry_count;
          if (trace->first_missing_texture_block_id < 0)
          {
            trace->first_missing_texture_block_id = range.blockId;
          }
        }
        continue;
      }
      const GLuint texture_id = texIt->second.GetTextureId();
      if (texture_id == 0)
      {
        if (trace)
        {
          ++trace->zero_texture_id_range_count;
          if (trace->first_zero_texture_id_block_id < 0)
          {
            trace->first_zero_texture_id_block_id = range.blockId;
          }
        }
        continue;
      }
      if (trace)
      {
        ++trace->texture_ready_range_count;
      }
      SetBlockAnimUniforms(packedGreedyShader, range.blockId, textures);
      const bool fluid_range = (fluid_trace || fluid_marker) && WorldInstance &&
                               WorldInstance->GetBlockRegistry().GetRenderStyle(
                                   range.blockId) == BlockRenderStyle::Fluid;
      packedGreedyShader->SetFloat("uDebugFluidFragmentMarker",
                                   fluid_marker && fluid_range ? 1.0f : 0.0f);
      glBindTexture(GL_TEXTURE_2D, texture_id);
      const GLint first =
          static_cast<GLint>((slot->OffsetQuads + range.quadOffset) * 6u);
      const GLsizei count = static_cast<GLsizei>(range.quadCount * 6u);
      if (count <= 0)
      {
        continue;
      }
      packedGreedyShader->SetInt(
          "uAlphaCutout",
          ShouldUseGreedyAlphaCutout(transparent_pass, false, range.AlphaCutout)
              ? 1
              : 0);
      GLint drawn_quad_buffer = 0;
      if (trace)
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0,
                        &drawn_quad_buffer);
      std::shared_ptr<BoundSectionLightCapture> bound_capture;
      // The independent floor reference has a32-block ray domain. Its AABB
      // can intersect at most6^3sections and two declared materials: a fixed
      // 512range cap bounds retained bytes below4.1MiB plus one32KiB transfer.
      const auto delta = glm::max(
          glm::max(glm::vec3(origin) - glm::vec3(.5f) - camera_position,
                   camera_position - (glm::vec3(origin) + glm::vec3(15.5f))),
          glm::vec3(0.0f));
      if (CaptureBoundLight_ && trace && direct_light_words &&
          BoundLightCaptures_ < 512 &&
          (activeProbeGrid ? activeProbeGrid->Includes(glm::vec3(origin))
                           : ((range.blockId == 560 || range.blockId == 376) &&
                              glm::dot(delta, delta) <= 32.0f * 32.0f)))
      {
        ++BoundLightCaptures_;
        if (!BoundLightProbe_)
          BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
        const auto &binding = chunk.renderLightBinding;
        const auto &snapshot = binding->LightSnapshot();
        bound_capture = std::make_shared<BoundSectionLightCapture>(
            BoundLightProbe_->Capture(packedGreedyShader->GetProgramID(),
                                      *direct_light_words, origin,
                                      *snapshot.Volume()));
        bound_capture->frame_epoch = WorldInstance->GetStreamingFrameEpoch();
        bound_capture->world_epoch = binding->WorldEpoch();
        bound_capture->field_incarnation = snapshot.FieldIncarnation();
        bound_capture->field_revision = snapshot.FieldRevision();
        bound_capture->geometry_incarnation =
            binding->GeometryInputs().stamps[0].incarnation;
        bound_capture->geometry_content =
            binding->GeometryInputs().stamps[0].content;
      }
      glDrawArrays(GL_TRIANGLES, first, count);
      if (physical_light && ++PackedPhysicalDrawCount_ == 1)
        CubatariumLogInfo("SectionLightSurface",
                          "first_physical_packed_draw coord=(" +
                              std::to_string(chunk.chunkCoord.x) + "," +
                              std::to_string(chunk.chunkCoord.y) + "," +
                              std::to_string(chunk.chunkCoord.z) + ")");
      if (trace && drawn_quad_buffer > 0)
        trace->drawn_ranges.push_back(
            {static_cast<uint32_t>(drawn_quad_buffer),
             static_cast<uint64_t>(slot->OffsetQuads) + range.quadOffset,
             range.quadCount, static_cast<int32_t>(range.blockId),
             slot->generation, bound_capture});
      if (fluid_trace && fluid_range)
      {
        ++fluid_draw_calls;
        fluid_draw_indices += static_cast<uint64_t>(count);
      }
      if (trace)
      {
        ++trace->draw_call_count;
        trace->drawn_quad_count += range.quadCount;
        trace->drawn_index_count += static_cast<uint32_t>(count);
      }
    }
  }

  glBindVertexArray(0);
  packedGreedyShader->Unuse();
  if (fluid_trace)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.FluidDrawCallN += fluid_draw_calls;
    phys.FluidSubmittedIndexCapacityN += fluid_draw_indices;
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      phys.FluidShellDepthCallN += fluid_draw_calls;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      phys.FluidColorPassCallN += fluid_draw_calls;
    }
  }
  if (auto *paint = full_transparent_field::Active; paint && packed_draw_chunks && !paint->Refusal)
    paint->Refusal = "packed_draw_in_fixed_cpu_staging_profile";
  return packed_draw_chunks;
}

namespace
{

uint64_t TransparentRefListFingerprint(const std::vector<GreedyBatchRef> &refs)
{
  uint64_t h = refs.size();
  for (const GreedyBatchRef &r : refs)
  {
    h ^= (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
         (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
         static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z));
    h ^= static_cast<uint64_t>(r.batchIndex) * 0x9e3779b97f4a7c15ull;
  }
  return h;
}

} // namespace

void UGeometryEngine::PrepareTransparent(
    const GreedyTransparentDrawContext &ctx)
{
  PreparedTransparentCache = &ctx.cache;
  const auto catalog = ctx.blockRegistry.GetDefinitionsCatalogSnapshot();
  const bool fluid_trace = FluidRenderTraceEnabled(ctx.cameraPos);
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.FluidTransparentRefN = 0;
    phys.FluidTransparentIndexN = 0;
    phys.FluidGpuBatchN = 0;
    phys.FluidGpuIndexN = 0;
    phys.FluidPackedRangeN = 0;
    phys.FluidPackedQuadN = 0;
    phys.FluidDrawCallN = 0;
    phys.FluidSubmittedIndexCapacityN = 0;
    phys.FluidShellDepthCallN = 0;
    phys.FluidColorPassCallN = 0;
  }
  std::vector<GreedyBatchRef> filtered;
  filtered.reserve(ctx.transparentRefs.size());
  for (const GreedyBatchRef &ref : ctx.transparentRefs)
  {
    const GreedyMeshBatch *batch = ctx.cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    const auto style = CatalogGetRenderStyle(catalog.get(), batch->blockId);
    if (style == BlockRenderStyle::Cross)
    {
      continue;
    }
    if (fluid_trace && style == BlockRenderStyle::Fluid && WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      ++phys.FluidTransparentRefN;
      phys.FluidTransparentIndexN += batch->indices.size();
    }
    filtered.push_back(ref);
  }
  if (filtered.empty())
  {
    MeshStore().ClearPass(GreedyGpuTransparent);
    PreparedTransparentTextures = nullptr;
    CachedTransparentSortedRefs.clear();
    CachedTransparentSortRevision = 0;
    CachedTransparentMeshRevision = 0;
    CachedTransparentRefFingerprint = 0;
    CachedTransparentCullFocusValid = false;
    CachedTransparentCullInputKey = {};
    CachedTransparentCmdOnValid = false;
    if (WorldInstance)
    {
      auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
      phys.TransparentSortRevChanged = 0;
      phys.TransparentUploadFullN = 0;
      phys.TransparentCmdReorderN = 0;
      phys.TransparentOrderOnlyFailReason = 0;
      phys.TransparentBatchN = 0;
    }
    return;
  }
  const uint64_t sortRevision = GreedyTransparentSortRevision(ctx.cameraPos);
  const uint64_t refFingerprint = TransparentRefListFingerprint(filtered);
  const bool mesh_and_refs_stable =
      ctx.meshRevision == CachedTransparentMeshRevision &&
      refFingerprint == CachedTransparentRefFingerprint;
  const bool sort_inputs_unchanged =
      sortRevision == CachedTransparentSortRevision && mesh_and_refs_stable &&
      !CachedTransparentSortedRefs.empty();
  const bool skip_full_resort = ShouldSkipTransparentFullResort(
      mesh_and_refs_stable, !CachedTransparentSortedRefs.empty(),
      CachedTransparentPrevCmdReorderN,
      sortRevision == CachedTransparentSortRevision);
  if ((sort_inputs_unchanged || skip_full_resort) &&
      !CachedTransparentSortedRefs.empty())
  {
    filtered = CachedTransparentSortedRefs;
  }
  else
  {
    SortTransparentGreedyBatches(filtered, ctx.cache, ctx.cameraPos, catalog.get());
    CachedTransparentSortedRefs = filtered;
    CachedTransparentSortRevision = sortRevision;
    CachedTransparentMeshRevision = ctx.meshRevision;
    CachedTransparentRefFingerprint = refFingerprint;
  }
  GreedyGpuRefreshTelem refresh_telem;
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.TransparentSortRevChanged =
        sortRevision != GreedyGpuTransparent.sortRevision ? 1 : 0;
  }
  UGreedyGpuBackend::BindRefreshTelem(&refresh_telem);
  // Phase 5.2.1: opaque path no longer Begins transparent pool.
  // Phase 5.4.4 EnterUnsyncDiet for transparent pool (see opaque Begin).
  {
    const bool enter_diet =
        WorldInstance && WorldInstance->IsEnterLitGateActive();
    const bool sync_only_enter = UGreedyVertexPool::SyncRequested();
    GreedyGpuTransparent.VertexPool.SetMaxUnsyncUploadsPerFrame(
        enter_diet ? (sync_only_enter ? 0 : 32) : 64);
  }
  GreedyGpuTransparent.VertexPool.BeginUploadFrame();
  MeshStore().RefreshPassRefs(GreedyGpuTransparent, ctx.cache, filtered,
                              ctx.meshRevision, ctx.cullRevision, sortRevision,
                              /*consume_dirty=*/false);
  UGreedyGpuBackend::BindRefreshTelem(nullptr);
  if (WorldInstance)
  {
    auto &phys = WorldInstance->GetPhysicsTelemetryMutable();
    phys.TransparentUploadFullN = refresh_telem.UploadFullN;
    phys.TransparentCmdReorderN = refresh_telem.CmdReorderN;
    phys.TransparentOrderOnlyFailReason = refresh_telem.OrderOnlyFailReason;
    phys.TransparentBatchN =
        static_cast<int>(GreedyGpuTransparent.batches.size());
    CachedTransparentPrevCmdReorderN = refresh_telem.CmdReorderN;
    if (fluid_trace)
    {
      for (const GreedyGpuBatch &batch : GreedyGpuTransparent.batches)
      {
        if (CatalogGetRenderStyle(catalog.get(), batch.blockId) !=
            BlockRenderStyle::Fluid)
        {
          continue;
        }
        ++phys.FluidGpuBatchN;
        phys.FluidGpuIndexN +=
            static_cast<uint64_t>(std::max(batch.indexCountGl, 0));
      }
      for (const GpuPackedChunkRef &chunk :
           ctx.cache.GetGpuPackedTransparentRefs())
      {
        for (const GpuBlockDrawRange &range : chunk.blockRanges)
        {
          if (!range.Transparent ||
              CatalogGetRenderStyle(catalog.get(), range.blockId) !=
                  BlockRenderStyle::Fluid)
          {
            continue;
          }
          ++phys.FluidPackedRangeN;
          phys.FluidPackedQuadN += range.quadCount;
        }
      }
    }
  }
  if (auto *mdi = dynamic_cast<UMdiVertexPoolStore *>(&MeshStore()))
  {
    const Frustum frustum = Frustum::FromViewProjection(ctx.viewProjection);
    // Phase 5.7R7.2 / audit M06: transparent compact reuse via CullInputKey.
    float move_spd = 0.0f;
    bool focus_missing = false;
    bool vb_edge = false;
    int miss_horiz = 0;
    glm::ivec2 focus_xz(0);
    if (WorldInstance)
    {
      const auto &pt = WorldInstance->GetPhysicsTelemetry();
      move_spd = pt.MovementSpeed;
      focus_missing = pt.FocusMissingMesh != 0;
      miss_horiz = pt.MissHoriz;
      vb_edge = OpaqueCullVbEdgeBlocks(
          pt.VisibleBlackFocusN, CachedOpaqueCullVbFocusN,
          pt.VisibleBlackStalledN, CachedOpaqueCullVbStalledN,
          pt.VisibleBlackNoTicketN, miss_horiz, CachedOpaqueCullVbValid,
          CachedOpaqueCullVbDeltaStreak);
      focus_xz = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
    }
    const uint64_t transp_cmd_on =
        CachedTransparentCmdOnValid ? CachedTransparentCmdOn : 0;
    const uint64_t transp_cmd_on_prev =
        CachedTransparentCmdOnValid ? CachedTransparentCmdOnPrev : 1;
    const bool focus_unchanged = CachedTransparentCullFocusValid &&
                                 focus_xz == CachedTransparentCullFocusXZ;
    const bool draw_set_stable =
        sort_inputs_unchanged && !CachedTransparentSortedRefs.empty();
    const CullInputKey transparent_cull_key = MakeCullInputKey(
        CullPassId::TransparentGpuCompact, ctx.meshRevision, ctx.cullRevision,
        ctx.cameraPos, ctx.viewProjection, ctx.cache.MaxCullDistance(),
        ctx.cache.UseHorizontalCullDistance(),
        GreedyGpuTransparent.GpuCompactActive);
    const uint32_t transp_parity = TransparentCullFrameParity++;
    const bool transp_reuse = ShouldReuseOpaqueCullCompact(
        draw_set_stable, CachedTransparentCullInputKey, transparent_cull_key,
        GreedyGpuTransparent.GpuCompactActive, focus_unchanged, focus_missing,
        vb_edge, transp_cmd_on, transp_cmd_on_prev, transp_parity, miss_horiz);
    if (!transp_reuse)
    {
      const bool force_aabb_probe =
          OpaqueCullUnderfeetMissBlocks(focus_missing, miss_horiz) || vb_edge;
      const int aabb_probe_period =
          (move_spd > 1.5f && !force_aabb_probe) ? 10 : 3;
      mdi->ApplyGpuCompactCull(GreedyGpuTransparent, frustum, ctx.cameraPos,
                               ctx.cache.MaxCullDistance(),
                               ctx.cache.UseHorizontalCullDistance(),
                               aabb_probe_period, force_aabb_probe);
      CachedTransparentCullInputKey = transparent_cull_key;
      CachedTransparentCullInputKey.resultValid =
          GreedyGpuTransparent.GpuCompactActive;
      CachedTransparentCullFocusXZ = focus_xz;
      CachedTransparentCullFocusValid = true;
      const uint64_t cmd_on = mdi->LastCullOpaqueOn();
      CachedTransparentCmdOnPrev =
          CachedTransparentCmdOnValid ? CachedTransparentCmdOn : cmd_on;
      CachedTransparentCmdOn = cmd_on;
      CachedTransparentCmdOnValid = true;
      if (WorldInstance)
      {
        WorldInstance->GetPhysicsTelemetryMutable().CullSubmitCpuMs +=
            mdi->LastCullSubmitCpuMs();
      }
    }
  }
  PreparedTransparentVp = ctx.viewProjection;
  PreparedTransparentTextures = &ctx.textures;
}

void UGeometryEngine::DrawPreparedTransparent(GreedyShaderMode mode,
                                              float shellAlpha)
{
  west_transparent_packet::Pass(mode,shellAlpha);
  if (auto *paint = full_transparent_field::Active)
    ++paint->PassIndex;
  if (!PreparedTransparentTextures || GreedyGpuTransparent.batches.empty())
  {
    return;
  }
  const uint8_t previous_witness_pass_ordinal =
      detail::CallingRenderThreadState().FluidPassOrdinal;
  if (detail::CallingRenderThreadState().CaptureFluid && WorldInstance)
  {
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 0;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      auto &last_witness_frame_epoch=detail::CallingRenderThreadState().TransparentEpoch;
      auto &color_pass_ordinal=detail::CallingRenderThreadState().TransparentOrdinal;
      const uint64_t frame_epoch = WorldInstance->GetStreamingFrameEpoch();
      if (last_witness_frame_epoch != frame_epoch)
      {
        last_witness_frame_epoch = frame_epoch;
        color_pass_ordinal = 0;
      }
      color_pass_ordinal = static_cast<uint8_t>(
          std::min<unsigned int>(color_pass_ordinal + 1u, 2u));
      detail::CallingRenderThreadState().FluidPassOrdinal = color_pass_ordinal;
    }
    else
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 255;
    }
  }
  const bool kAlphaCutout =
      !GetActiveRenderBackendCaps().PreferSinglePassTransparent;
  DrawGreedyGpuBatches(GreedyGpuTransparent, PreparedTransparentVp,
                       *PreparedTransparentTextures, kAlphaCutout, true, mode,
                       shellAlpha);
  detail::CallingRenderThreadState().FluidPassOrdinal = previous_witness_pass_ordinal;
  if (PreparedTransparentCache)
  {
    DrawPackedGpuMeshes(*PreparedTransparentCache,
                        PreparedTransparentCache->GetGpuPackedTransparentRefs(),
                        PreparedTransparentVp, *PreparedTransparentTextures,
                        true, mode, shellAlpha);
  }
}

bool UGeometryEngine::InitGreedyMeshBuffers()
{
  if (greedyMeshVAO != 0)
  {
    return true;
  }

  glGenVertexArrays(1, &greedyMeshVAO);
  glGenBuffers(1, &greedyMeshVBO);
  glGenBuffers(1, &greedyMeshEBO);

  glBindVertexArray(greedyMeshVAO);
  glBindBuffer(GL_ARRAY_BUFFER, greedyMeshVBO);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, greedyMeshEBO);

  constexpr GLsizei kStride = static_cast<GLsizei>(sizeof(GreedyMeshVertex));
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, faceIndex)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, u)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, skyLight)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, blockLight)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, wetness)));
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)(offsetof(GreedyMeshVertex, lightPreview)));
  glEnableVertexAttribArray(6);
  glBindVertexArray(0);
  return greedyMeshVAO != 0;
}

void UGeometryEngine::DestroyGreedyMeshBuffers()
{
  MeshStore().DestroyAll(GreedyGpuOpaque, GreedyGpuCutout,
                         GreedyGpuTransparent);
  CrossGpuBackend.DestroyAll(CrossGpuPass);
  if (greedyMeshEBO)
  {
    glDeleteBuffers(1, &greedyMeshEBO);
    greedyMeshEBO = 0;
  }
  if (greedyMeshVBO)
  {
    glDeleteBuffers(1, &greedyMeshVBO);
    greedyMeshVBO = 0;
  }
  if (greedyMeshVAO)
  {
    glDeleteVertexArrays(1, &greedyMeshVAO);
    greedyMeshVAO = 0;
  }
}

void UGeometryEngine::DrawSkyGradient()
{
  if (!WorldInstance)
  {
    return;
  }

  WorldInstance->EnsureDefaultCelestialBodies();
  WorldInstance->RefreshSkyVisualStateForRender();

  float horizon_boost = 0.0f;
  UWorld::EnvironmentState env = WorldInstance->GetEnvironmentState();

  glm::mat3 inv_view_rot(1.0f);
  glm::mat4 inv_projection(1.0f);
  glm::vec3 camera_pos(0.0f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    const glm::mat3 view_rot = glm::mat3(camera->GetViewMatrix());
    inv_view_rot = glm::transpose(view_rot);
    camera_pos = camera->GetRenderPosition();
    inv_projection = glm::inverse(camera->GetProjection());
  }
  const WeatherSample sky_weather = WorldInstance->SampleWeatherAt(camera_pos);
  env.CloudCoverage = sky_weather.CloudCoverage;
  env.Cloudiness = sky_weather.CloudCoverage;
  env.PrecipitationIntensity = sky_weather.PrecipitationIntensity;
  env.WindStrength = sky_weather.WindStrength;
  env.WindDirection = sky_weather.WindDirection;
  horizon_boost = std::clamp(
      env.Cloudiness * 0.14f + env.PrecipitationIntensity * 0.1f, 0.0f, 0.35f);
  if (Render.AltitudeAdaptiveFog)
  {
    const float altitude = WorldInstance->GetAltitudeAboveTerrain();
    const float threshold =
        static_cast<float>(std::max(1, Render.AltitudeFogThresholdBlocks));
    horizon_boost += std::clamp(altitude / (threshold * 2.0f), 0.0f, 0.25f);
  }

  SkyGradientPass_.Draw(skyShader, skyColor, *WorldInstance, UnderwaterFogPass_,
                        env, Render, EffectiveWeatherPreset(),
                        SampleAnimationSeconds(AnimationClock.ElapsedSeconds()), inv_view_rot,
                        camera_pos, inv_projection, horizon_boost);
  DurationSkyGradientMks = SkyGradientPass_.GetLastDrawMs();
}

void UGeometryEngine::RenderFluidOverlay(int width, int height)
{
  (void)width;
  (void)height;
  if (!overlayShader || OverlayBlockId == BLOCK_AIR ||
      !TextureCubeStorageInstance)
  {
    return;
  }
  if (!OverlayQuad.Initialize())
  {
    return;
  }
  const auto &textures = TextureCubeStorageInstance->GetTextures();
  const auto texIt = textures.find(static_cast<size_t>(OverlayBlockId));
  if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  overlayShader->Use();
  overlayShader->SetInt("texture0", 0);
  SetBlockAnimUniforms(overlayShader, OverlayBlockId, textures);
  overlayShader->SetVec3("uTintColor", OverlayTintColor);
  overlayShader->SetFloat("uTintAlpha", OverlayTintAlpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
  glBindVertexArray(OverlayQuad.VertexArray());
  glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
  overlayShader->Unuse();
}

void UGeometryEngine::RenderWeatherOverlay(int width, int height)
{
  if (!WorldInstance || width <= 0 || height <= 0 || !OverlayQuad.Initialize())
  {
    return;
  }

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  const glm::mat4 view = camera->GetViewMatrix();
  const glm::mat4 proj = camera->GetProjection();
  const glm::mat4 view_proj = proj * view;
  const glm::mat3 view_rot = glm::mat3(view);
  const glm::vec3 camera_right = glm::normalize(glm::vec3(view_rot[0]));
  const glm::vec3 camera_up = glm::normalize(glm::vec3(view_rot[1]));

  WeatherRenderContext ctx;
  ctx.Width = width;
  ctx.Height = height;
  ctx.OverlayVao = OverlayQuad.VertexArray();
  ctx.ViewProj = view_proj;
  ctx.CameraPos = camera->GetRenderPosition();
  ctx.CameraRight = camera_right;
  ctx.CameraUp = camera_up;
  ctx.ElapsedSec = SampleAnimationSeconds(AnimationClock.ElapsedSeconds());
  ctx.DeltaSec = static_cast<float>(camera->GetDeltaTime());
  ctx.Preset = EffectiveWeatherPreset();

  WeatherPass.Render(ctx, *WorldInstance);
  DurationWeatherStreakMks = WeatherPass.GetLastStreakMs();
  DurationWeatherParticleMks = WeatherPass.GetLastParticleMs();
}

// Methods for sky color management
void UGeometryEngine::SetSkyColor(float r, float g, float b, float a)
{
  BaseSkyColor = glm::vec3(r, g, b);
  UnderwaterFogPass_.ResetSkyTint(BaseSkyColor);
  skyColor = glm::vec4(r, g, b, a);
}

void UGeometryEngine::SetSkyColor(const glm::vec4 &color)
{
  BaseSkyColor = glm::vec3(color);
  UnderwaterFogPass_.ResetSkyTint(BaseSkyColor);
  skyColor = color;
}

glm::vec4 UGeometryEngine::GetSkyColor() const { return skyColor; }

void UGeometryEngine::SetGradientSky(bool useGradient)
{
  useGradientSky = useGradient;
}

bool UGeometryEngine::IsGradientSky() const { return useGradientSky; }

void UGeometryEngine::SetOverlayMargins(int left, int right, int top)
{
  OverlayMarginLeft = std::max(10, left);
  OverlayMarginRight = std::max(10, right);
  OverlayMarginTop = std::max(30, top);
}

namespace
{

struct OverlaySection
{
  const char *Title{nullptr};
  std::vector<std::string> Lines;
};

size_t OverlaySectionLineCount(const OverlaySection &section)
{
  if (section.Lines.empty())
  {
    return 0;
  }
  return 1 + section.Lines.size();
}

void AppendOverlaySection(std::vector<std::string> &out,
                          const OverlaySection &section)
{
  if (section.Lines.empty())
  {
    return;
  }
  out.emplace_back(section.Title);
  out.insert(out.end(), section.Lines.begin(), section.Lines.end());
}

size_t CountOverlayLines(const std::vector<OverlaySection> &sections)
{
  size_t total = 0;
  for (const OverlaySection &section : sections)
  {
    total += OverlaySectionLineCount(section);
  }
  return total;
}

} // namespace

void UGeometryEngine::RenderPerformanceText(int width_size, int height_size,
                                            double view_duration)
{
  if (!textRenderer)
  {
    return;
  }

  textRenderer->SetWindowSize(width_size, height_size);

  constexpr float kScale = 0.7f;
  constexpr float kLineHeight = 18.0f;
  const glm::vec3 textColor(1.0f, 1.0f, 0.0f);

  const PhysicsTelemetry &phys = WorldInstance->GetPhysicsTelemetry();
  const double sim_ms = phys.PhysicsStepMs + (view_duration / 1000.0) +
                        (DurationDrawSceneMks / 1000.0);
  const double wall_ms = WorldInstance->GetWallFrameDelta() * 1000.0;
  const double sim_fps = sim_ms > 0.0 ? 1000.0 / sim_ms : 0.0;
  const double wall_fps = wall_ms > 0.0 ? 1000.0 / wall_ms : sim_fps;

  const size_t blockCount = WorldInstance->GetCachedBlockCount();
  const size_t drawCount = WorldInstance->GetRenderInstanceCount();
  const auto &md = WorldInstance->GetMovementDiagnostics();

  OverlaySection frame{
      "Frame:",
      {"Wall FPS: " + std::to_string(wall_fps).substr(0, 6),
       "Sim FPS: " + std::to_string(sim_fps).substr(0, 6),
       "Swap: " +
           std::to_string(WorldInstance->GetLastSwapWaitMs()).substr(0, 6) +
           " ms",
       "Blocks: " + std::to_string(blockCount) +
           " draw: " + std::to_string(drawCount)}};

  OverlaySection timing{
      "Timing:",
      {"Phys: " + std::to_string(phys.PhysicsStepMs).substr(0, 6) + " ms" +
           " steps: " + std::to_string(phys.SimulationStepsThisFrame),
       "Move: " + std::to_string(phys.MovementStepMs).substr(0, 6) + " ms" +
           " Block: " + std::to_string(phys.BlockStepMs).substr(0, 6) + " ms" +
           " Drain: " + std::to_string(phys.DrainStepMs).substr(0, 6) + " ms",
       "Scene: " + std::to_string(DurationDrawSceneMks / 1000.0).substr(0, 6) +
           " ms" + " View: " +
           std::to_string(view_duration / 1000.0).substr(0, 6) + " ms",
       "Weather: streak " +
           std::to_string(DurationWeatherStreakMks).substr(0, 5) + " ms" +
           " particle " +
           std::to_string(DurationWeatherParticleMks).substr(0, 5) + " ms" +
           " sky " + std::to_string(DurationSkyGradientMks).substr(0, 5) +
           " ms" +
           " n=" + std::to_string(WeatherPass.GetActiveParticleCount())}};

  OverlaySection streaming{"Streaming:", {}};
  streaming.Lines.push_back(
      "Flat: " + std::to_string(md.flatRebuildMs).substr(0, 5) + " ms" +
      " Greedy: " + std::to_string(md.greedyCacheEntries) +
      " Dirty: " + std::to_string(md.dirtyChunksPending) +
      " MeshAsync: " + std::to_string(md.asyncMeshInFlight) +
      " GenQ: " + std::to_string(md.genQueuePending) + "/" +
      std::to_string(md.genInFlight));
  streaming.Lines.push_back(
      "Populate: " + std::to_string(md.populateMsLast).substr(0, 5) + " ms" +
      " ema " + std::to_string(md.populateMsEma).substr(0, 5) + " (t " +
      std::to_string(md.populateTerrainMs).substr(0, 4) + " c " +
      std::to_string(md.populateCarveMs).substr(0, 4) + " p " +
      std::to_string(md.populatePostMs).substr(0, 4) + ")");
  streaming.Lines.push_back(
      "Relight: bg=" + std::to_string(md.pendingBgRelights) +
      " inflight=" + std::to_string(md.asyncRelightInflight) +
      " late=" + std::to_string(md.relightDiscardedLate));
  streaming.Lines.push_back(
      "rebuilt: " + std::to_string(md.meshRebuildsThisFrame) +
      " hitch: " + (md.hitchDetected ? "yes" : "no"));
  if (md.streamingGenMs > 0.01 || md.meshRebuildMs > 0.01 ||
      md.streamingIoMs > 0.01)
  {
    streaming.Lines.push_back(
        "Gen: " + std::to_string(md.streamingGenMs).substr(0, 5) + " ms" +
        " Mesh: " + std::to_string(md.meshRebuildMs).substr(0, 5) + " ms" +
        " IO: " + std::to_string(md.streamingIoMs).substr(0, 5) + " ms");
  }

  OverlaySection physics{"Physics:", {}};
  {
    const bool collision_ready =
        md.feetChunkLoaded && !md.feetInUnloadList && !md.fallThroughSuspected;
    physics.Lines.push_back(
        std::string("Phys: ") +
        cutum::ToString(WorldInstance->GetPhysicsProfile()) +
        " CollReady: " + (collision_ready ? "yes" : "no"));
    physics.Lines.push_back(
        "BlockQ: " + std::to_string(md.physicsBlockQueueDepth) +
        " LiqQ: " + std::to_string(md.physicsLiquidQueueDepth) +
        " Purged: " + std::to_string(md.physicsPurgedUpdates));
    physics.Lines.push_back(
        "RemeshQ: " + std::to_string(md.physicsVisualRemeshBacklog) +
        " CollQ: " + std::to_string(md.physicsCollisionRebuildBacklog));
    physics.Lines.push_back(
        "BP rej: " + std::to_string(md.physicsCollisionBroadphaseRejects) +
        " fb: " + std::to_string(md.physicsCollisionBroadphaseFallbacks) +
        " wait: " +
        std::to_string(md.physicsCollisionReadyWaitMs).substr(0, 6) + "ms");
    if (WorldInstance->GetPhysicsFeatureFlags().LiquidDebugTrace)
    {
      std::vector<cutum::LiquidDebugEntry> liquid_trace;
      cutum::ULiquidDebugTrace::Instance().CopyRecent(liquid_trace);
      const size_t start =
          liquid_trace.size() > 3 ? liquid_trace.size() - 3 : 0;
      for (size_t i = start; i < liquid_trace.size(); ++i)
      {
        const cutum::LiquidDebugEntry &entry = liquid_trace[i];
        physics.Lines.push_back(
            "Liq " + std::string(entry.Reason) + " (" +
            std::to_string(entry.From.x) + "," + std::to_string(entry.From.y) +
            "," + std::to_string(entry.From.z) + ")->(" +
            std::to_string(entry.To.x) + "," + std::to_string(entry.To.y) +
            "," + std::to_string(entry.To.z) + ")");
      }
    }
  }

  OverlaySection world{"World:", {}};
  world.Lines.push_back("Weather: " + WorldInstance->GetWeatherName());
  {
    // Camera block + chunk coordinates on the debug overlay: user bug
    // reports reference screen positions, so the position must be visible
    // in every captured frame (water audit follow-up request).
    const glm::vec3 camera_pos = [&]()
    {
      if (auto camera = WorldInstance->GetCurrentUserCamera())
      {
        return camera->GetRenderPosition();
      }
      return glm::vec3(0.0f);
    }();
    const glm::ivec3 eye_block(WorldCoordToBlockIndex(camera_pos.x),
                               WorldCoordToBlockIndex(camera_pos.y),
                               WorldCoordToBlockIndex(camera_pos.z));
    const glm::ivec3 eye_chunk = UChunkManager::WorldToChunk(eye_block);
    world.Lines.push_back(
        "Pos: (" + std::to_string(eye_block.x) + "," +
        std::to_string(eye_block.y) + "," + std::to_string(eye_block.z) +
        ") chunk (" + std::to_string(eye_chunk.x) + "," +
        std::to_string(eye_chunk.y) + "," + std::to_string(eye_chunk.z) + ")");
  }
  {
    float temperature = 0.0f;
    float moisture = 0.0f;
    const ProceduralSettings settings = WorldInstance->GetProceduralSettings();
    ComputeBiomeClimate(md.feetBlock.x, md.feetBlock.z, settings.Seed,
                        temperature, moisture);
    const float localHeightNorm =
        std::clamp(static_cast<float>(md.feetBlock.y - settings.SeaLevel) /
                       static_cast<float>(
                           std::max(1, settings.MaxHeight - settings.SeaLevel)),
                   0.0f, 1.0f);
    const BiomeId biome = ClassifyBiome(temperature, moisture, localHeightNorm);
    world.Lines.push_back(std::string("Biome: ") + BiomeIdToString(biome) +
                          " T:" + std::to_string(temperature).substr(0, 4) +
                          " M:" + std::to_string(moisture).substr(0, 4));
  }

  OverlaySection creatures{
      "Creatures:",
      {"Creatures: " + std::to_string(CreatureDraw_.GetStats().CreaturesDrawn) +
       "/" + std::to_string(CreatureDraw_.GetStats().CreaturesConsidered) +
       " culled: " + std::to_string(CreatureDraw_.GetStats().CreaturesCulled) +
       " draws: " + std::to_string(CreatureDraw_.GetStats().CreatureDrawCalls) +
       " bone uploads: " +
       std::to_string(CreatureDraw_.GetStats().CreatureBoneMatrixUploads)}};

  OverlaySection safety{"Safety:", {}};
  if (md.fallThroughSuspected || md.feetInUnloadList)
  {
    safety.Lines.push_back(
        "Dt: " + std::to_string(md.deltaTime).substr(0, 5) +
        " yDrop: " + std::to_string(md.playerYDrop).substr(0, 5));
    safety.Lines.push_back(std::string("Feet chunk: ") +
                           (md.feetChunkLoaded ? "OK" : "MISSING") +
                           (md.feetIsAir ? " AIR" : " SOLID") +
                           " unloads: " + std::to_string(md.streamingUnloads));
    if (md.fallThroughSuspected)
    {
      safety.Lines.emplace_back("!! fall-through suspected !!");
    }
  }

  std::vector<OverlaySection> rightSections = {
      std::move(frame), std::move(timing), std::move(streaming)};
  std::vector<OverlaySection> leftSections = {
      std::move(physics), std::move(world), std::move(creatures),
      std::move(safety)};

  const float availH = static_cast<float>(height_size) -
                       static_cast<float>(OverlayMarginTop) -
                       static_cast<float>(OverlayMarginBottom);
  const size_t maxLines =
      availH > 0.0f ? static_cast<size_t>(availH / kLineHeight) : 0;
  const size_t totalLines =
      CountOverlayLines(rightSections) + CountOverlayLines(leftSections);
  const bool useDualColumn = totalLines > maxLines && maxLines > 0;

  if (!useDualColumn)
  {
    leftSections.insert(leftSections.begin(),
                        std::make_move_iterator(rightSections.begin()),
                        std::make_move_iterator(rightSections.end()));
    rightSections.clear();
    rightSections.swap(leftSections);
  }
  else
  {
    while (CountOverlayLines(rightSections) > maxLines &&
           rightSections.size() > 1)
    {
      leftSections.insert(leftSections.begin(),
                          std::move(rightSections.back()));
      rightSections.pop_back();
    }
  }

  auto renderColumn =
      [&](const std::vector<OverlaySection> &sections, bool rightAlign)
  {
    std::vector<std::string> lines;
    for (const OverlaySection &section : sections)
    {
      AppendOverlaySection(lines, section);
    }
    if (maxLines > 0 && lines.size() > maxLines)
    {
      lines.resize(maxLines);
    }

    float y =
        static_cast<float>(height_size) - static_cast<float>(OverlayMarginTop);
    for (const std::string &line : lines)
    {
      const glm::vec2 textSize = textRenderer->GetTextSize(line, kScale);
      const float x = rightAlign ? static_cast<float>(width_size) - textSize.x -
                                       static_cast<float>(OverlayMarginRight)
                                 : static_cast<float>(OverlayMarginLeft);
      textRenderer->RenderText(line, x, y, kScale, textColor);
      y -= kLineHeight;
    }
  };

  if (useDualColumn)
  {
    renderColumn(leftSections, false);
  }
  renderColumn(rightSections, true);
}

void UGeometryEngine::RenderCrosshair(int width_size, int height_size)
{
  if (!uiShader || !uiShader->IsValid())
  {
    std::cerr << "UI shader is not valid" << std::endl;
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  // Используем UI шейдер
  uiShader->Use();

  // Set screen size
  uiShader->SetVec2("screenSize", glm::vec2(width_size, height_size));

  // Inverted-colour crosshair: white with ONE_MINUS_DST_COLOR reads on both
  // bright sky and dark caves (the old fixed yellow vanished on sand/snow).
  uiShader->SetVec4("color", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ZERO);
  struct RestoreBlendFunc
  {
    const GLint *Saved;
    ~RestoreBlendFunc()
    {
      glBlendFuncSeparate(Saved[0], Saved[1], Saved[2], Saved[3]);
    }
  } restoreBlendFunc{savedBlend};

  // Size follows the GUI scale (auto * user), rounded to whole pixels.
  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  const float centerX = std::floor(static_cast<float>(width_size) * 0.5f);
  const float centerY = std::floor(static_cast<float>(height_size) * 0.5f);
  const float crosshairSize = std::round(10.0f * scale);
  const float lineThickness = std::max(2.0f, std::round(2.0f * scale));
  const float halfThick = lineThickness * 0.5f;

  // Inverting the same pixel twice restores the background. Split the
  // vertical strip at the horizontal one so the center stays visible.
  const float vertices[] = {
      centerX - crosshairSize, centerY - halfThick,     centerX + crosshairSize,
      centerY - halfThick,     centerX - crosshairSize, centerY + halfThick,
      centerX + crosshairSize, centerY + halfThick,
      centerX - halfThick,     centerY - crosshairSize, centerX + halfThick,
      centerY - crosshairSize, centerX - halfThick,     centerY - halfThick,
      centerX + halfThick,     centerY - halfThick,
      centerX - halfThick,     centerY + halfThick,     centerX + halfThick,
      centerY + halfThick,     centerX - halfThick,     centerY + crosshairSize,
      centerX + halfThick,     centerY + crosshairSize,
  };

  const GlVertexBufferScope restore;
  if (!crosshairVAO)
  {
    glGenVertexArrays(1, &crosshairVAO);
    glGenBuffers(1, &crosshairVBO);
    if (crosshairVAO && crosshairVBO)
    {
      glBindVertexArray(crosshairVAO);
      glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
      glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
      glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
      glEnableVertexAttribArray(0);
    }
    const auto error = glGetError();
    if (!crosshairVAO || !crosshairVBO || error != GL_NO_ERROR)
    {
      glDeleteVertexArrays(1, &crosshairVAO);
      glDeleteBuffers(1, &crosshairVBO);
      crosshairVAO = crosshairVBO = 0;
      uiShader->Unuse();
      return;
    }
  }
  else
  {
    glBindVertexArray(crosshairVAO);
    glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    if (glGetError() != GL_NO_ERROR)
    {
      uiShader->Unuse();
      return;
    }
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);

  // Отключаем шейдер
  uiShader->Unuse();
}

void UGeometryEngine::RenderSimpleText(int width_size, int height_size)
{
  if (!textRenderer || !WorldInstance)
  {
    if (!textRenderer)
    {
      std::cerr << "TextRenderer is not available" << std::endl;
    }
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(width_size, height_size);

  const float scale = 0.8f;
  const glm::vec3 helpColor(1.0f, 1.0f, 1.0f);
  const glm::vec3 headerColor(0.0f, 1.0f, 1.0f);

  const std::string header = WorldInstance->GetCurrentUserName() + " [" +
                             WorldInstance->GetWorldName() + "]";
  textRenderer->RenderTextCentered(
      header, static_cast<float>(height_size) - 28.0f, scale, headerColor);

  const std::vector<std::string> helpLines = {
      "WASD - Movement",
      "Ctrl - Sprint (hold)",
      "Space - Jump / Fly up",
      "Shift - Crouch / Fly down",
      "2xSpace - Toggle flight",
      "0-9 / mouse wheel - Active hotbar; Alt - Free cursor",
      "Classic: mouse look, hold LMB break, RMB place/use slot",
      "Cubatarium: RMB drag look, LMB tap place/use slot / hold break",
      "Creative: Delete - Instant break, F8 - Weather",
  };

  constexpr float helpX = 20.0f;
  float y = 20.0f;
  for (const std::string &line : helpLines)
  {
    textRenderer->RenderText(line, helpX, y, scale, helpColor);
    y += 20.0f;
  }

  const UWorld::EnvironmentState &env = WorldInstance->GetEnvironmentState();
  std::vector<std::string> weatherLines;
  weatherLines.push_back(
      "Weather: " + UWorld::WeatherTypeToString(env.Weather) + " -> " +
      UWorld::WeatherTypeToString(env.TargetWeather));
  weatherLines.push_back(
      "Precip: " + std::to_string(env.PrecipitationIntensity).substr(0, 4) +
      " Overlay: " +
      (WorldInstance->GetLightingSettings().WeatherOverlayEnabled ? "on"
                                                                  : "off") +
      " Particles: " +
      (WorldInstance->GetLightingSettings().WeatherParticlesEnabled ? "on"
                                                                    : "off"));
  float weatherY = static_cast<float>(height_size) - 52.0f;
  for (const std::string &line : weatherLines)
  {
    const glm::vec2 textSize = textRenderer->GetTextSize(line, 0.75f);
    const float weatherX = static_cast<float>(width_size) - textSize.x - 16.0f;
    textRenderer->RenderText(line, weatherX, weatherY, 0.75f,
                             glm::vec3(0.9f, 0.95f, 1.0f));
    weatherY -= 18.0f;
  }
}

void UGeometryEngine::RenderGameplayFeedback(int width, int height)
{
  // ShowHud controls the legacy help panel. The current HUD is independent
  // of that switch and is explicitly hidden in benchmark captures.
  if (DiagnosticAnimationSeconds >= 0.0f)
    return;
  RenderChargeBar(width, height);
  const double now = std::chrono::duration<double>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
  if (textRenderer && !TransientMessage.empty() && now < TransientMessageUntil)
  {
    UGlStateScope glGuard(kGlMaskOverlay2D);
    glDisable(GL_DEPTH_TEST);
    textRenderer->SetWindowSize(width, height);
    const glm::vec3 statusColor(1.0f, 0.85f, 0.2f);
    const float uiScale = std::clamp(OverlayUiScale, .5f, 4.f);
    textRenderer->RenderTextCentered(TransientMessage, 8.f * uiScale,
                                     uiScale, statusColor);
  }
}

void UGeometryEngine::RenderHotbarLabels(int width_size, int height_size)
{
  if (!textRenderer || !WorldInstance)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(width_size, height_size);
  auto user = WorldInstance->GetCurrentUser();
  if (!user)
  {
    return;
  }

  constexpr int kPreviewSize = 80;
  constexpr int kPreviewMargin = 10;
  const float labelX = static_cast<float>(kPreviewMargin + kPreviewSize + 8);
  const float previewBottom =
      static_cast<float>(height_size - kPreviewSize - kPreviewMargin);
  const float labelScale = 0.75f;

  const float blockY =
      previewBottom + static_cast<float>(kPreviewSize) * 0.5f - 6.0f;
  std::string activeBlock;
  if (UCreature *controlled = WorldInstance->GetControlledCreature())
  {
    activeBlock = controlled->GetInventory().GetActiveBlockTypeName();
  }
  textRenderer->RenderText(activeBlock, labelX, blockY, labelScale,
                           glm::vec3(1.0f, 1.0f, 1.0f));

  std::string prefabName;
  if (UCreature *controlled = WorldInstance->GetControlledCreature())
  {
    prefabName = controlled->GetInventory().GetActiveObjectName();
  }
  if (!prefabName.empty())
  {
    textRenderer->RenderText(
        "UObject: " + prefabName, static_cast<float>(kPreviewMargin),
        previewBottom - 18.0f, labelScale, glm::vec3(0.85f, 1.0f, 0.85f));
  }
}

bool UGeometryEngine::InitPreviewBuffers()
{
  if (previewVAO)
    return true;
  const GlVertexBufferScope restore;
  // Create a simple cube for preview (smaller scale)
  float scale = 0.3f; // Smaller cube for preview
  float cube_shift = 1.0f / 6.0f;
  float vertices[] = {
      // positions                   // texture coordinates
      // Face 0 (NEAR) - coordinates 0.0 - 1/6, V flipped for sides
      -scale, -scale, scale, 0.0f, 1.0f, scale, -scale, scale,
      cube_shift * 1.0f, 1.0f, -scale, scale, scale, 0.0f, 0.0f, scale, scale,
      scale, cube_shift * 1.0f, 0.0f,

      // Face 1 (RIGHT) - coordinates 1/6 - 2/6
      scale, -scale, scale, cube_shift * 1.0f, 1.0f, scale, -scale, -scale,
      cube_shift * 2.0f, 1.0f, scale, scale, scale, cube_shift * 1.0f, 0.0f,
      scale, scale, -scale, cube_shift * 2.0f, 0.0f,

      // Face 2 (FAR) - coordinates 2/6 - 3/6
      scale, -scale, -scale, cube_shift * 2.0f, 1.0f, -scale, -scale, -scale,
      cube_shift * 3.0f, 1.0f, scale, scale, -scale, cube_shift * 2.0f, 0.0f,
      -scale, scale, -scale, cube_shift * 3.0f, 0.0f,

      // Face 3 (LEFT) - coordinates 3/6 - 4/6
      -scale, -scale, -scale, cube_shift * 3.0f, 1.0f, -scale, -scale, scale,
      cube_shift * 4.0f, 1.0f, -scale, scale, -scale, cube_shift * 3.0f, 0.0f,
      -scale, scale, scale, cube_shift * 4.0f, 0.0f,

      // Face 4 (TOP) - coordinates 4/6 - 5/6
      -scale, scale, scale, cube_shift * 4.0f, 0.0f, scale, scale, scale,
      cube_shift * 5.0f, 0.0f, -scale, scale, -scale, cube_shift * 4.0f, 1.0f,
      scale, scale, -scale, cube_shift * 5.0f, 1.0f,

      // Face 5 (BOTTOM) - coordinates 5/6 - 1.0
      -scale, -scale, -scale, cube_shift * 5.0f, 0.0f, scale, -scale, -scale,
      1.0f, 0.0f, -scale, -scale, scale, cube_shift * 5.0f, 1.0f, scale, -scale,
      scale, 1.0f, 1.0f};

  unsigned int indices[] = {0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,
                            8,  9,  10, 10, 9,  11, 12, 13, 14, 14, 13, 15,
                            16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23};

  glGenVertexArrays(1, &previewVAO);
  glGenBuffers(1, &previewVBO);
  glGenBuffers(1, &previewEBO);
  if (!previewVAO || !previewVBO || !previewEBO)
  {
    DestroyPreviewBuffers();
    return false;
  }

  glBindVertexArray(previewVAO);
  glBindBuffer(GL_ARRAY_BUFFER, previewVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, previewEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  // Vertex attributes
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyPreviewBuffers();
    return false;
  }

  // Load a default texture for preview (prefer "stone", else first available)
  if (TextureCubeStorageInstance)
  {
    const auto &texMap = TextureCubeStorageInstance->GetTextures();
    GLuint texId = 0;
    for (const auto &kv : texMap)
    {
      const UTextureCube &tc = kv.second;
      if (tc.GetName() == std::string("stone"))
      {
        texId = tc.GetTexture();
        break;
      }
    }
    if (texId == 0 && !texMap.empty())
    {
      texId = texMap.begin()->second.GetTexture();
    }
    previewTexture = texId;
  }
  return true;
}

void UGeometryEngine::DestroyPreviewBuffers()
{
  if (previewVAO)
  {
    glDeleteVertexArrays(1, &previewVAO);
    previewVAO = 0;
  }
  if (previewVBO)
  {
    glDeleteBuffers(1, &previewVBO);
    previewVBO = 0;
  }
  if (previewEBO)
  {
    glDeleteBuffers(1, &previewEBO);
    previewEBO = 0;
  }
  // Note: previewTexture is managed by UTextureCubeStorage, don't delete it
}

void UGeometryEngine::RenderActiveObjectPreview(int width_size, int height_size)
{
  if (!defaultShader || !defaultShader->IsValid() || !InitPreviewBuffers())
    return;

  // Save current state
  GLint prevViewport[4];
  glGetIntegerv(GL_VIEWPORT, prevViewport);

  // Set viewport for preview (top-right corner)
  int previewSize = 80; // 80x80 pixels
  int x = 10;
  int y = height_size - previewSize - 10;
  glViewport(x, y, previewSize, previewSize);

  // Enable depth testing for 3D effect
  glEnable(GL_DEPTH_TEST);

  // Create orthographic projection for preview
  glm::mat4 projection = glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);

  // Create view matrix (look at cube from slightly above and to the side)
  glm::mat4 view = glm::lookAt(glm::vec3(2.0f, 2.0f, 2.0f), // eye position
                               glm::vec3(0.0f, 0.0f, 0.0f), // center
                               glm::vec3(0.0f, 1.0f, 0.0f)  // up
  );

  // Model matrix (identity for centered cube)
  glm::mat4 model = glm::mat4(1.0f);

  // Combine matrices
  glm::mat4 mvp = projection * view * model;

  // Use shader
  defaultShader->Use();
  defaultShader->SetMat4("mvp_matrix", mvp);
  defaultShader->SetInt("texture0", 0);

  // Pick texture by Active block Name if available
  GLuint texId = previewTexture;
  if (WorldInstance && TextureCubeStorageInstance)
  {
    std::string activeName;
    if (UCreature *controlled = WorldInstance->GetControlledCreature())
    {
      activeName = controlled->GetInventory().GetActiveBlockTypeName();
    }
    if (!activeName.empty())
    {
      const auto &texMap = TextureCubeStorageInstance->GetTextures();
      for (const auto &kv : texMap)
      {
        const UTextureCube &tc = kv.second;
        if (tc.GetName() == activeName)
        {
          texId = tc.GetTexture();
          break;
        }
      }
    }
  }

  // Bind chosen texture (fallback to previewTexture if not found)
  if (texId)
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texId);
  }

  // Draw preview cube
  glBindVertexArray(previewVAO);
  glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, 0);
  glBindVertexArray(0);

  // Restore viewport
  glViewport(prevViewport[0], prevViewport[1], prevViewport[2],
             prevViewport[3]);
  glDisable(GL_DEPTH_TEST);

  defaultShader->Unuse();
}

// Initialize static cube geometry buffers
bool UGeometryEngine::InitCubeBuffers()
{
  if (cubeVAO != 0)
    return true;
  const GlVertexBufferScope restore;

  float cube_shift = 1.0f / 6.0f;
  const float vertices[] = {
      // positions              // texcoords
      // Face 0 (NEAR) — V flipped for side faces (Y maps to texture V)
      -0.5f, -0.5f, 0.5f, 0.0f, 1.0f, 0.5f, -0.5f, 0.5f, cube_shift * 1.0f,
      1.0f, -0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f, cube_shift * 1.0f,
      0.0f,

      // Face 1 (RIGHT)
      0.5f, -0.5f, 0.5f, cube_shift * 1.0f, 1.0f, 0.5f, -0.5f, -0.5f,
      cube_shift * 2.0f, 1.0f, 0.5f, 0.5f, 0.5f, cube_shift * 1.0f, 0.0f, 0.5f,
      0.5f, -0.5f, cube_shift * 2.0f, 0.0f,

      // Face 2 (FAR)
      0.5f, -0.5f, -0.5f, cube_shift * 2.0f, 1.0f, -0.5f, -0.5f, -0.5f,
      cube_shift * 3.0f, 1.0f, 0.5f, 0.5f, -0.5f, cube_shift * 2.0f, 0.0f,
      -0.5f, 0.5f, -0.5f, cube_shift * 3.0f, 0.0f,

      // Face 3 (LEFT)
      -0.5f, -0.5f, -0.5f, cube_shift * 3.0f, 1.0f, -0.5f, -0.5f, 0.5f,
      cube_shift * 4.0f, 1.0f, -0.5f, 0.5f, -0.5f, cube_shift * 3.0f, 0.0f,
      -0.5f, 0.5f, 0.5f, cube_shift * 4.0f, 0.0f,

      // Face 4 (TOP)
      -0.5f, 0.5f, 0.5f, cube_shift * 4.0f, 0.0f, 0.5f, 0.5f, 0.5f,
      cube_shift * 5.0f, 0.0f, -0.5f, 0.5f, -0.5f, cube_shift * 4.0f, 1.0f,
      0.5f, 0.5f, -0.5f, cube_shift * 5.0f, 1.0f,

      // Face 5 (BOTTOM)
      -0.5f, -0.5f, -0.5f, cube_shift * 5.0f, 0.0f, 0.5f, -0.5f, -0.5f, 1.0f,
      0.0f, -0.5f, -0.5f, 0.5f, cube_shift * 5.0f, 1.0f, 0.5f, -0.5f, 0.5f,
      1.0f, 1.0f};

  const unsigned int indices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,  8,  9,  10, 10, 9,  11,
      12, 13, 14, 14, 13, 15, 16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23};

  glGenVertexArrays(1, &cubeVAO);
  glGenBuffers(1, &cubeVBO);
  glGenBuffers(1, &cubeEBO);
  glGenBuffers(1, &instanceVBO);
  if (!cubeVAO || !cubeVBO || !cubeEBO || !instanceVBO)
  {
    DestroyCubeBuffers();
    return false;
  }

  glBindVertexArray(cubeVAO);
  glBindBuffer(GL_ARRAY_BUFFER, cubeVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubeEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  // Attributes: position (0), texcoord (1)
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  // Instance attribute: mat4 (locations 2,3,4,5)
  glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, sizeof(glm::mat4),
                          (void *)(i * vec4Size));
    glEnableVertexAttribArray(2 + i);
    glVertexAttribDivisor(2 + i, 1);
  }

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyCubeBuffers();
    return false;
  }
  return true;
}

bool UGeometryEngine::InitFaceQuadBuffers()
{
  if (faceVAO != 0)
    return true;
  const GlVertexBufferScope restore;

  const float vertices[] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f,
  };
  const unsigned int indices[] = {0, 1, 2, 0, 2, 3};

  glGenVertexArrays(1, &faceVAO);
  glGenBuffers(1, &faceVBO);
  glGenBuffers(1, &faceEBO);
  glGenBuffers(1, &instanceBlockVBO);
  if (!faceVAO || !faceVBO || !faceEBO || !instanceBlockVBO)
  {
    DestroyFaceQuadBuffers();
    return false;
  }

  glBindVertexArray(faceVAO);
  glBindBuffer(GL_ARRAY_BUFFER, faceVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, faceEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  constexpr std::size_t kStride = sizeof(glm::mat4) + sizeof(float) * 4;
  glBindBuffer(GL_ARRAY_BUFFER, instanceBlockVBO);
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kStride,
                          (void *)(i * vec4Size));
    glEnableVertexAttribArray(2 + i);
    glVertexAttribDivisor(2 + i, 1);
  }
  glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, kStride,
                        (void *)sizeof(glm::mat4));
  glEnableVertexAttribArray(6);
  glVertexAttribDivisor(6, 1);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyFaceQuadBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyFaceQuadBuffers()
{
  if (instanceBlockVBO)
  {
    glDeleteBuffers(1, &instanceBlockVBO);
    instanceBlockVBO = 0;
    FaceStoreCount = 0;
  }
  if (faceEBO)
  {
    glDeleteBuffers(1, &faceEBO);
    faceEBO = 0;
  }
  if (faceVBO)
  {
    glDeleteBuffers(1, &faceVBO);
    faceVBO = 0;
  }
  if (faceVAO)
  {
    glDeleteVertexArrays(1, &faceVAO);
    faceVAO = 0;
  }
}

void UGeometryEngine::DestroyCubeBuffers()
{
  if (cubeEBO)
  {
    glDeleteBuffers(1, &cubeEBO);
    cubeEBO = 0;
  }
  if (cubeVBO)
  {
    glDeleteBuffers(1, &cubeVBO);
    cubeVBO = 0;
  }
  if (instanceVBO)
  {
    glDeleteBuffers(1, &instanceVBO);
    instanceVBO = 0;
    CubeStoreCount = 0;
  }
  if (cubeVAO)
  {
    glDeleteVertexArrays(1, &cubeVAO);
    cubeVAO = 0;
  }
}

namespace
{
constexpr float kOutlineHalf = 0.5f + 0.005f;
constexpr float kOutlineVertices[] = {
  -kOutlineHalf, -kOutlineHalf,  kOutlineHalf,  kOutlineHalf, -kOutlineHalf,  kOutlineHalf,
  -kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,  kOutlineHalf,
  -kOutlineHalf, -kOutlineHalf, -kOutlineHalf,  kOutlineHalf, -kOutlineHalf, -kOutlineHalf,
  -kOutlineHalf,  kOutlineHalf, -kOutlineHalf,  kOutlineHalf,  kOutlineHalf, -kOutlineHalf,
};
constexpr unsigned kOutlineIndices[] = {
    0, 1, 1, 3, 3, 2, 2, 0, 4, 5, 5, 7, 7, 6, 6, 4, 0, 4, 1, 5, 2, 6, 3, 7,
};
} // namespace

bool UGeometryEngine::InitOutlineBuffers()
{
  if (outlineVAO != 0)
  {
    return true;
  }
  const GlVertexBufferScope restore;

  glGenVertexArrays(1, &outlineVAO);
  glGenBuffers(1, &outlineVBO);
  glGenBuffers(1, &outlineEBO);
  if (!outlineVAO || !outlineVBO || !outlineEBO)
  {
    DestroyOutlineBuffers();
    return false;
  }

  glBindVertexArray(outlineVAO);
  glBindBuffer(GL_ARRAY_BUFFER, outlineVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kOutlineVertices), kOutlineVertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kOutlineIndices), kOutlineIndices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyOutlineBuffers()
{
  if (outlineEBO)
  {
    glDeleteBuffers(1, &outlineEBO);
    outlineEBO = 0;
  }
  if (outlineVBO)
  {
    glDeleteBuffers(1, &outlineVBO);
    outlineVBO = 0;
  }
  if (outlineVAO)
  {
    glDeleteVertexArrays(1, &outlineVAO);
    outlineVAO = 0;
  }
}

void UGeometryEngine::DrawBoxWireframe(const glm::mat4 &mvp,
                                       const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid())
  {
    if (!InitOutlineBuffers())
    {
      return;
    }
  }
  if (outlineVAO == 0 && !InitOutlineBuffers())
  {
    return;
  }

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  glLineWidth(2.5f);

  outlineShader->Use();
  outlineShader->SetMat4("mvp_matrix", mvp);
  outlineShader->SetVec4("color", color);

  glBindVertexArray(outlineVAO);
  glDrawElements(GL_LINES, 24, GL_UNSIGNED_INT, 0);
  glBindVertexArray(0);

  outlineShader->Unuse();

  glLineWidth(previousLineWidth);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{

void DrawBlockOutline(UShaderProgram *shader, GLuint vao, const glm::mat4 &mvp,
                      const glm::vec4 &color,
                      NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *issue = nullptr)
{
  if (!shader || !shader->IsValid() || vao == 0)
  {
    return;
  }
  shader->Use();
  shader->SetMat4("mvp_matrix", mvp);
  shader->SetVec4("color", color);
  glBindVertexArray(vao);
  constexpr GLenum drawMode = GL_LINES;
  constexpr auto indexCount = std::size(kOutlineIndices);
  glDrawElements(drawMode, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT, 0);
  if (issue)
  {
    ++issue->Issues;
    issue->DrawMode = drawMode;
    issue->IndexCount = indexCount;
    GLint program = 0, vertexArray = 0, elementBuffer = 0, depthFunc = 0;
    GLboolean depthWrite = GL_FALSE;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elementBuffer);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    glGetFloatv(GL_LINE_WIDTH, &issue->LineWidth);
    issue->Program = static_cast<GLuint>(program);
    issue->VertexArray = static_cast<GLuint>(vertexArray);
    issue->ElementBuffer = static_cast<GLuint>(elementBuffer);
    issue->DepthFunc = static_cast<GLenum>(depthFunc);
    issue->DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    issue->DepthWrite = depthWrite == GL_TRUE;
    if (issue->Program == shader->GetProgramID())
    {
      const GLint mvpLocation = glGetUniformLocation(issue->Program, "mvp_matrix");
      const GLint colorLocation = glGetUniformLocation(issue->Program, "color");
      issue->UniformsPresent = mvpLocation >= 0 && colorLocation >= 0;
      if (issue->UniformsPresent)
      {
        glGetUniformfv(issue->Program, mvpLocation, glm::value_ptr(issue->BoundMvp));
        glGetUniformfv(issue->Program, colorLocation, glm::value_ptr(issue->BoundColor));
      }
    }
  }
  glBindVertexArray(0);
  shader->Unuse();
}

} // namespace

void UGeometryEngine::RenderBlockCrackOverlay()
{
  if (!WorldInstance || !WorldInstance->HasBreakSession())
  {
    return;
  }
  const std::optional<glm::ivec3> blockPos =
      WorldInstance->GetBreakSessionBlockPos();
  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!blockPos || !camera)
  {
    return;
  }

  const glm::mat4 view = camera->GetViewMatrix();
  const glm::mat4 proj = camera->GetProjection();
  BlockCrackOverlayRequest crack_request;
  crack_request.ViewProj = proj * view;
  crack_request.BlockPos = *blockPos;
  crack_request.Progress = WorldInstance->GetBreakProgress();
  if (BlockCrackPass.Render(crack_request))
  {
    return;
  }

  // TD-BB-004: wireframe stand-in while destroy_stage textures are unavailable.
  if (!outlineShader || !outlineShader->IsValid() || outlineVAO == 0)
  {
    return;
  }

  const float progress = WorldInstance->GetBreakProgress();
  const glm::mat4 viewProj = proj * view;
  const glm::mat4 mvp =
      viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos));

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glLineWidth(1.5f + progress * 4.0f);

  const float alpha = 0.35f + progress * 0.55f;
  DrawBlockOutline(outlineShader.get(), outlineVAO, mvp,
                   glm::vec4(0.25f, 0.25f, 0.25f, alpha));

  if (progress > 0.35f)
  {
    const glm::mat4 inset =
        viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.92f));
    DrawBlockOutline(outlineShader.get(), outlineVAO, inset,
                     glm::vec4(0.1f, 0.1f, 0.1f, alpha * 0.85f));
  }

  glLineWidth(previousLineWidth);
  glDisable(GL_BLEND);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{
// Twelve cube edges as index pairs into kOutlineVertices.
constexpr int kHaloEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0},
                                   {4, 5}, {5, 7}, {7, 6}, {6, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
constexpr size_t kHaloVertexFloats = 12 * 8 * 3;
constexpr size_t kHaloIndexCount = 12 * 36;
} // namespace

bool UGeometryEngine::InitOutlineHaloBuffers()
{
  if (outlineHaloVAO != 0)
  {
    return true;
  }
  const GlVertexBufferScope restore;
  glGenVertexArrays(1, &outlineHaloVAO);
  glGenBuffers(1, &outlineHaloVBO);
  glGenBuffers(1, &outlineHaloEBO);
  if (!outlineHaloVAO || !outlineHaloVBO || !outlineHaloEBO)
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  // Box topology per edge prism (8 corners -> 12 triangles).
  static constexpr unsigned kBox[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5,
                                        0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6,
                                        0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
  unsigned indices[kHaloIndexCount];
  for (unsigned e = 0; e < 12; ++e)
  {
    for (unsigned i = 0; i < 36; ++i)
    {
      indices[e * 36 + i] = e * 8 + kBox[i];
    }
  }
  glBindVertexArray(outlineHaloVAO);
  glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO);
  glBufferData(GL_ARRAY_BUFFER, kHaloVertexFloats * sizeof(float), nullptr,
               GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineHaloEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  return true;
}

void UGeometryEngine::DestroyOutlineHaloBuffers()
{
  if (outlineHaloEBO)
  {
    glDeleteBuffers(1, &outlineHaloEBO);
  }
  if (outlineHaloVBO)
  {
    glDeleteBuffers(1, &outlineHaloVBO);
  }
  if (outlineHaloVAO)
  {
    glDeleteVertexArrays(1, &outlineHaloVAO);
  }
  outlineHaloVAO = outlineHaloVBO = outlineHaloEBO = 0;
}

void UGeometryEngine::DrawOutlineHalo(const glm::mat4 &viewProj,
                                      const glm::ivec3 &cell, float widthPx,
                                      const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid() || !InitOutlineHaloBuffers())
  {
    return;
  }
  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  if (viewport[2] <= 0 || viewport[3] <= 0)
  {
    return;
  }
  // World units per pixel at the block: project a unit step along the
  // camera's screen-right axis (works for perspective and isometric).
  const glm::vec3 center = BlockCenter(cell);
  const glm::vec3 right =
      glm::normalize(glm::vec3(viewProj[0][0], viewProj[1][0], viewProj[2][0]));
  const glm::vec4 a = viewProj * glm::vec4(center, 1.0f);
  const glm::vec4 b = viewProj * glm::vec4(center + right, 1.0f);
  if (a.w <= 1e-4f || b.w <= 1e-4f)
  {
    return;
  }
  const glm::vec2 ndc =
      glm::vec2(b) / b.w - glm::vec2(a) / a.w;
  const float pixelsPerUnit =
      glm::length(ndc * glm::vec2(viewport[2], viewport[3]) * 0.5f);
  if (!(pixelsPerUnit > 1e-3f) || !std::isfinite(pixelsPerUnit))
  {
    return;
  }
  const float half =
      std::clamp(widthPx * 0.5f / pixelsPerUnit, 0.002f, 0.08f);

  float vertices[kHaloVertexFloats];
  for (int e = 0; e < 12; ++e)
  {
    const glm::vec3 p0(kOutlineVertices[kHaloEdges[e][0] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 2]);
    const glm::vec3 p1(kOutlineVertices[kHaloEdges[e][1] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 2]);
    // Axis-aligned prism around the edge, extended at the ends so corners
    // close.
    const glm::vec3 lo = glm::min(p0, p1) - glm::vec3(half);
    const glm::vec3 hi = glm::max(p0, p1) + glm::vec3(half);
    for (int c = 0; c < 8; ++c)
    {
      const glm::vec3 v((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y,
                        (c & 4) ? hi.z : lo.z);
      float *out = vertices + (e * 8 + c) * 3;
      out[0] = v.x;
      out[1] = v.y;
      out[2] = v.z;
    }
  }

  GLboolean depthMask = GL_TRUE;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
  const GLboolean blend = glIsEnabled(GL_BLEND);
  const GLboolean offset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
  GLfloat offsetFactor = 0.f, offsetUnits = 0.f;
  glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &offsetFactor);
  glGetFloatv(GL_POLYGON_OFFSET_UNITS, &offsetUnits);
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);

  {
    const GlVertexBufferScope restore;
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -1.0f);
    outlineShader->Use();
    outlineShader->SetMat4("mvp_matrix",
                           viewProj * glm::translate(glm::mat4(1.0f), center));
    outlineShader->SetVec4("color", color);
    glBindVertexArray(outlineHaloVAO);
    glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(kHaloIndexCount),
                   GL_UNSIGNED_INT, nullptr);
    if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
      ++audit->Outline.HaloDraws;
  }

  glPolygonOffset(offsetFactor, offsetUnits);
  if (!offset)
  {
    glDisable(GL_POLYGON_OFFSET_FILL);
  }
  glBlendFuncSeparate(savedBlend[0], savedBlend[1], savedBlend[2],
                      savedBlend[3]);
  if (!blend)
  {
    glDisable(GL_BLEND);
  }
  glDepthMask(depthMask);
}

void UGeometryEngine::RenderChargeBar(int width_size, int height_size)
{
  if (!WorldInstance || !uiShader || !uiShader->IsValid())
  {
    return;
  }
  const UCreature *actor = WorldInstance->GetControlledCreature();
  if (!actor)
  {
    return;
  }
  const bool throwing = actor->CarryHandCount > 0 && actor->ThrowCharge > 0.f;
  const bool bow = actor->BowCharge > 0.f;
  if (!throwing && !bow)
  {
    return;
  }
  const float charge =
      std::clamp(throwing ? actor->ThrowCharge : actor->BowCharge, 0.f, 1.f);

  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  float cx = std::floor(static_cast<float>(width_size) * 0.5f);
  float cy = std::floor(static_cast<float>(height_size) * 0.5f);
  if (auto camera = WorldInstance->GetCurrentUserCamera())
  {
    // Isometric aims with the cursor: keep the bar next to it.
    if (camera->IsIsometricProjection() && camera->HasPointerScreenPos())
    {
      cx = std::floor(camera->GetPointerScreenX());
      cy = std::floor(static_cast<float>(height_size) -
                      camera->GetPointerScreenY());
    }
  }
  const float w = std::round(56.0f * scale);
  const float h = std::max(3.0f, std::round(5.0f * scale));
  const float x0 = cx - w * 0.5f;
  const float y1 = cy - std::round(20.0f * scale); // below the crosshair
  const float y0 = y1 - h;
  const float fill = x0 + 1.0f + (w - 2.0f) * charge;
  // Two strips: track, then fill (inset by one pixel).
  const float vertices[] = {x0,          y0,        x0 + w,     y0,
                            x0,          y1,        x0 + w,     y1,
                            x0 + 1.0f,   y0 + 1.0f, fill,       y0 + 1.0f,
                            x0 + 1.0f,   y1 - 1.0f, fill,       y1 - 1.0f};

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  const GlVertexBufferScope restore;
  if (!chargeBarVAO)
  {
    glGenVertexArrays(1, &chargeBarVAO);
    glGenBuffers(1, &chargeBarVBO);
    if (!chargeBarVAO || !chargeBarVBO)
    {
      if (chargeBarVAO)
        glDeleteVertexArrays(1, &chargeBarVAO);
      if (chargeBarVBO)
        glDeleteBuffers(1, &chargeBarVBO);
      chargeBarVAO = chargeBarVBO = 0;
      return;
    }
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glEnableVertexAttribArray(0);
  }
  else
  {
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
  }
  if (glGetError() != GL_NO_ERROR)
  {
    return;
  }
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  uiShader->Use();
  uiShader->SetVec2("screenSize", glm::vec2(width_size, height_size));
  uiShader->SetVec4("color", glm::vec4(0.0f, 0.0f, 0.0f, 0.55f));
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  // Full charge turns from white to warm yellow.
  const glm::vec4 fillColor =
      charge >= 0.999f ? glm::vec4(1.0f, 0.85f, 0.2f, 0.95f)
                       : glm::vec4(1.0f, 1.0f, 1.0f, 0.9f);
  uiShader->SetVec4("color", fillColor);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  uiShader->Unuse();
  glBlendFuncSeparate(savedBlend[0], savedBlend[1], savedBlend[2],
                      savedBlend[3]);
}

void UGeometryEngine::RenderSelectionOutline()
{
  if (!outlineShader || !outlineShader->IsValid() || outlineVAO == 0)
  {
    return;
  }

  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  const glm::mat4 viewProj = camera->GetProjection() * camera->GetViewMatrix();
  auto *audit = UNaturalWornBodyFieldAuditScope::Current;
  if (audit)
  {
    auto &outline = audit->Outline;
    ++outline.Passes;
    outline.WorldEpoch = WorldInstance->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    outline.FrameEpoch = WorldInstance->GetStreamingFrameEpoch();
    outline.SourceVertexArray = outlineVAO;
    outline.SourceElementBuffer = outlineEBO;
    std::copy_n(kOutlineVertices, std::size(kOutlineVertices), outline.Positions.begin());
    std::copy_n(kOutlineIndices, std::size(kOutlineIndices), outline.Indices.begin());
  }

  GLboolean cullFaceEnabled;
  glGetBooleanv(GL_CULL_FACE, &cullFaceEnabled);
  GLfloat previousLineWidth = 1.0f;
  glGetFloatv(GL_LINE_WIDTH, &previousLineWidth);

  glDisable(GL_CULL_FACE);
  constexpr float selectionLinePx = 2.0f;
  glLineWidth(selectionLinePx);

  const auto draw = [&](const glm::ivec3 &cell, const glm::vec4 &color, bool breakTarget)
  {
    const auto center = BlockCenter(cell);
    const auto mvp = viewProj * glm::translate(glm::mat4(1.0f), center);
    NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *issue = nullptr;
    if (audit)
    {
      auto &outline = audit->Outline;
      if (breakTarget)
        outline.BreakTarget = true;
      else
        outline.PlaceTarget = true;
      const size_t order = outline.IssueCount++;
      if (order < outline.Issues.size())
      {
        issue = &outline.Issues[order];
        issue->Order = order;
        issue->BreakTarget = breakTarget;
        issue->Cell = cell;
        issue->Block = WorldInstance->GetBlockWorld().GetBlock(cell);
        issue->Low = center - glm::vec3(kOutlineHalf);
        issue->High = center + glm::vec3(kOutlineHalf);
        issue->SubmittedMvp = mvp;
        issue->SubmittedColor = color;
        issue->BeforeBody = audit->Torso.Admissions == 0 && audit->Worn.Admissions == 0 &&
                            audit->LegacyWorn.Admissions == 0 &&
                            audit->BodyPrefix.Body.empty();
      }
    }
    DrawBlockOutline(outlineShader.get(), outlineVAO, mvp, color, issue);
  };
  // Only what the player can act on: the break target within reach, and the
  // green placement cell only while a placeable block is in hand.
  const bool showBreak = WorldInstance->IsBreakTargetInReach();
  const bool hasPlaceCell = WorldInstance->HasPlaceTarget();
  const bool holdingBlock = WorldInstance->IsHoldingPlaceableBlock();
  const bool showPlace = hasPlaceCell && holdingBlock;
  if (audit)
  {
    audit->Outline.BreakInReach = showBreak;
    audit->Outline.HasPlaceCell = hasPlaceCell;
    audit->Outline.HoldingBlock = holdingBlock;
  }
  // One thin, see-through band drawn as geometry: glLineWidth is ignored by
  // core profiles. Each edge blends twice (near and far side), so the colours
  // below look about twice as dense. A faint light rim keeps the dark frame
  // readable on dark blocks. Depth writes stay off for the line pass below.
  const float frameScale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  const float frameWidth = 1.5f * frameScale;
  if (showBreak)
  {
    const auto cell = WorldInstance->GetBreakBlockPos();
    // A subpixel rim can share all its samples with the dark core on
    // pixel-aligned edges. Leave at least one pixel on each side of both
    // the prism and the requested line, even at small UI scales.
    const float rimWidth = std::max(frameWidth, selectionLinePx) +
                           std::max(2.0f, frameScale);
    DrawOutlineHalo(viewProj, cell, rimWidth,
                    glm::vec4(1.0f, 1.0f, 1.0f, 0.12f));
    DrawOutlineHalo(viewProj, cell, frameWidth, glm::vec4(0.0f, 0.0f, 0.0f, 0.38f));
  }
  if (showPlace)
  {
    DrawOutlineHalo(viewProj, WorldInstance->GetPlaceBlockPos(), frameWidth,
                    glm::vec4(0.45f, 0.8f, 0.45f, 0.38f));
  }
  const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
  GLint lineBlend[4] = {GL_ONE, GL_ZERO, GL_ONE, GL_ZERO};
  glGetIntegerv(GL_BLEND_SRC_RGB, &lineBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &lineBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &lineBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &lineBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  if (showBreak)
  {
    draw(WorldInstance->GetBreakBlockPos(), glm::vec4(0.0f, 0.0f, 0.0f, 0.6f), true);
  }

  if (showPlace)
  {
    draw(WorldInstance->GetPlaceBlockPos(), glm::vec4(0.45f, 0.8f, 0.45f, 0.6f), false);
  }
  glBlendFuncSeparate(lineBlend[0], lineBlend[1], lineBlend[2], lineBlend[3]);
  if (!blendEnabled)
  {
    glDisable(GL_BLEND);
  }

  glLineWidth(previousLineWidth);
  if (cullFaceEnabled)
  {
    glEnable(GL_CULL_FACE);
  }
  else
  {
    glDisable(GL_CULL_FACE);
  }
}

namespace
{

glm::vec4 BiomeDebugColor(BiomeId biome)
{
  const float hue = static_cast<float>(BiomeIndex(biome)) * 0.618033988f;
  return glm::vec4(0.45f + 0.45f * std::sin(hue),
                   0.45f + 0.45f * std::sin(hue + 2.094f),
                   0.45f + 0.45f * std::sin(hue + 4.188f), 0.55f);
}

} // namespace

void UGeometryEngine::RenderBiomeDebugOverlay()
{
  if (!WorldInstance)
  {
    return;
  }
  const ProceduralSettings settings = WorldInstance->GetProceduralSettings();
  if (!settings.DebugWorldGenOverlay)
  {
    return;
  }
  auto camera = WorldInstance->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }
  const glm::vec3 camPos = camera->GetRenderPosition();
  const int centerX = static_cast<int>(std::floor(camPos.x));
  const int centerZ = static_cast<int>(std::floor(camPos.z));
  constexpr int kRadius = 12;
  constexpr int kStep = 2;
  const glm::mat4 mvp = camera->GetMvpMatrix();

  for (int dx = -kRadius; dx <= kRadius; dx += kStep)
  {
    for (int dz = -kRadius; dz <= kRadius; dz += kStep)
    {
      const int worldX = centerX + dx;
      const int worldZ = centerZ + dz;
      const std::optional<int> surfaceY =
          WorldInstance->FindHighestSolidY(worldX, worldZ);
      if (!surfaceY)
      {
        continue;
      }
      float temperature = 0.0f;
      float moisture = 0.0f;
      ComputeBiomeClimate(worldX, worldZ, settings.Seed, temperature, moisture);
      const float localHeightNorm =
          std::clamp(static_cast<float>(*surfaceY - settings.SeaLevel) /
                         static_cast<float>(std::max(1, settings.MaxHeight -
                                                            settings.SeaLevel)),
                     0.0f, 1.0f);
      const BiomeId biome =
          ClassifyBiome(temperature, moisture, localHeightNorm);
      const glm::vec4 color = BiomeDebugColor(biome);
      glm::mat4 model(1.0f);
      model =
          glm::translate(model, glm::vec3(static_cast<float>(worldX) + 0.5f,
                                          static_cast<float>(*surfaceY) + 0.08f,
                                          static_cast<float>(worldZ) + 0.5f));
      model = glm::scale(model, glm::vec3(0.92f, 0.04f, 0.92f));
      DrawBoxWireframe(mvp * model, color);
    }
  }
}

void GetLightPreviewDebounceCounters(long long &raw_toggles,
                                     long long &shown_toggles)
{
  raw_toggles = gLightPreviewRawToggles;
  shown_toggles = gLightPreviewShownToggles;
}

MemberCallbackStorageSnapshot UGeometryEngine::InspectStoredLightCallbacks(UWorld &world,const AllocatorSourcePhase &phase,bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UGeometryEngine*>(this);known=known && WorldInstance.get()==&world;
  const auto &cache=world.GetMeshService().GetCache();const auto &fn=cache.PrepareRenderLight;
  CallbackStorageSnapshot prepare;prepare.cell=reinterpret_cast<uintptr_t>(&fn);prepare.capture_inline=sizeof(RenderPrepareLightCallback);prepare.present=bool(fn);prepare.supported=known;
  if(fn){const auto *target=fn.target<RenderPrepareLightCallback>();
    if(!target || !SectionLightOwner || target->owner.owner_before(SectionLightOwner) || SectionLightOwner.owner_before(target->owner))prepare.supported=false;
    else {prepare.requests=KnownCallbackRequestBytes<RenderPrepareLightCallback>(fn);prepare.owner=reinterpret_cast<uintptr_t>(SectionLightOwner.get());
      const auto address=reinterpret_cast<uintptr_t>(target),cell=reinterpret_cast<uintptr_t>(&fn);
      if((address>=cell && address-cell<sizeof(fn))!=(prepare.requests==0))prepare.supported=false;
      out.held_root=CaptureWeakRootStorage(target->owner,phase,known);prepare.supported=prepare.supported && out.held_root.supported;}
  }
  out.Set(MemberCallbackCell::PrepareLight,prepare);
  SetReferenceMemberCallback(out,MemberCallbackCell::PackedSwitch,&cache.OnPackedRepresentationSwitch,self.MakeStoredPackedSwitchCallback(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
