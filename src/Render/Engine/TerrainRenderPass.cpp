#include "Render/Engine/TerrainRenderPass.h"

#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Diagnostics/DiagnosticCameraStep.h"
#include "Core/FrameDeadline.h"
#include "Core/Platform/Log.h"
#include "Gpu/DesktopCompute.h"
#include "Gpu/GlIncludes.h"
#include "Gpu/RenderBackendCaps.h"
#include "Render/Backend/AndroidGpuPolicy.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/Frustum.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Render/Diagnostics/GeometryForensicProbes.h"
#include "Render/Diagnostics/WestTransparentPacketObservation.h"
#include "Render/Diagnostics/WestWetPacketObservation.h"
#include "Render/Engine/AnimationClock.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/FluidUnderwaterFogLogic.h"
#include "Render/Engine/FullTransparentFieldAudit.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/IUFluidSurfaceProvider.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/RenderStoredCallbacks.h"
#include "Render/Engine/RenderThreadState.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Engine/UnderwaterFogPass.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Lighting/RetainedSectionLightDraw.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GpuMeshSlotAllocator.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Mesh/IUChunkCull.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Pipeline/GreedyDrawCategory.h"
#include "Render/Pipeline/GreedyTransparentSort.h"
#include "Render/Pipeline/OpaqueDepthCapture.h"
#include "Render/Pipeline/RenderTextureUnits.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/ScopedPhase.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Physics/FluidKindPresetUtil.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

namespace cutum
{

using namespace render_diagnostics;

namespace
{

float EnvironmentSkyLightScale(const WorldEnvironmentState &env)
{
  return SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                                  env.PrecipitationIntensity);
}

struct LightPreviewUniforms
{
  float OverrideValue{0.0f};
  float Fade{0.0f};
};

long long gLightPreviewRawToggles = 0;
long long gLightPreviewShownToggles = 0;

LightPreviewUniforms ComputeLightPreviewUniforms(
    const IUWorldRenderReadModel *world, glm::ivec3 coord)
{
  using State = detail::LightPreviewState;
  auto &states = detail::CallingRenderThreadState().PreviewStates();
  auto &lastEpoch = detail::CallingRenderThreadState().PreviewEpoch;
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
    return out;
  }
  if (states.size() > 8192)
  {
    states.clear();
  }
  const bool firstSight = states.find(coord) == states.end();
  State &state = states[coord];
  if (firstSight)
  {
    state.shown = raw;
    state.raw = raw;
    state.last_change = now;
  }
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
  out.OverrideValue = preview ? 1.0f : 0.0f;
  constexpr double kFadeSeconds = 0.6;
  if (!preview && state.fade_start >= 0.0)
  {
    const double t = (now - state.fade_start) / kFadeSeconds;
    out.Fade = t >= 1.0 ? 0.0f : static_cast<float>(1.0 - t);
  }
  static const bool noFade = std::getenv("CUBA_NO_PREVIEW_FADE") != nullptr;
  if (noFade)
  {
    out.Fade = 0.0f;
  }
  (void)lastEpoch;
  return out;
}

void SetLightPreviewUniforms(const std::shared_ptr<UShaderProgram> &shader,
                             const IUWorldRenderReadModel *world,
                             glm::ivec3 coord)
{
  const LightPreviewUniforms u = ComputeLightPreviewUniforms(world, coord);
  shader->SetFloat("uLightPreviewOverride", u.OverrideValue);
  shader->SetFloat("uLightPreviewFade", u.Fade);
}

void ApplyGreedyEnvironmentUniformsToShader(
    const std::shared_ptr<UShaderProgram> &shader,
    const WorldEnvironmentState *env, const WorldLightingSettings *lighting)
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
  struct Cached
  {
    GLuint Program{0};
    const UShaderProgram *Owner{nullptr};
    bool Valid[9]{};
    float Value[9]{};
  };
  static Cached cache[8];
  const GLuint program = shader->GetProgramID();
  Cached *slot = nullptr;
  for (Cached &entry : cache)
  {
    if (entry.Owner == shader.get() && entry.Program == program)
    {
      slot = &entry;
      break;
    }
    if (!slot && entry.Program == 0)
    {
      slot = &entry;
    }
  }
  if (!slot)
  {
    slot = &cache[0];
  }
  if (slot->Owner != shader.get() || slot->Program != program)
  {
    slot->Owner = shader.get();
    slot->Program = program;
    std::fill(std::begin(slot->Valid), std::end(slot->Valid), false);
  }
  for (int i = 0; i < 9; ++i)
  {
    if (!slot->Valid[i] || slot->Value[i] != values[i])
    {
      shader->SetFloat(kNames[i], values[i]);
      slot->Value[i] = values[i];
      slot->Valid[i] = true;
    }
  }
}

void BindGreedyVertexAttributes(uintptr_t baseOffset)
{
  constexpr GLsizei kStride = static_cast<GLsizei>(sizeof(GreedyMeshVertex));
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride,
                        reinterpret_cast<void *>(baseOffset));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(
      1, 1, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset +
                               offsetof(GreedyMeshVertex, faceIndex)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(
      2, 2, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset + offsetof(GreedyMeshVertex, u)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(
      3, 1, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset +
                               offsetof(GreedyMeshVertex, skyLight)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(
      4, 1, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset +
                               offsetof(GreedyMeshVertex, blockLight)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(
      5, 1, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset +
                               offsetof(GreedyMeshVertex, wetness)));
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(
      6, 1, GL_FLOAT, GL_FALSE, kStride,
      reinterpret_cast<void *>(baseOffset +
                               offsetof(GreedyMeshVertex, lightPreview)));
  glEnableVertexAttribArray(6);
}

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
  GLint samples{};
  GLint clipOrigin{GL_LOWER_LEFT};
  GLint clipDepth{GL_NEGATIVE_ONE_TO_ONE};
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
      !std::isfinite(depth[0]) || !std::isfinite(depth[1]) ||
      depth[0] == depth[1])
  {
    return;
  }
  const glm::dmat4 exactInput(vp);
  const double determinant = glm::determinant(exactInput);
  if (!std::isfinite(determinant) || determinant == 0.0)
  {
    return;
  }
  const glm::mat4 inverse(glm::inverse(exactInput));
  for (int col = 0; col != 4; ++col)
  {
    for (int row = 0; row != 4; ++row)
    {
      if (!std::isfinite(inverse[col][row]))
      {
        return;
      }
    }
  }
  shader.SetVec4("uSurfaceViewport",
                 glm::vec4(viewport[0], viewport[1], viewport[2], viewport[3]));
  shader.SetVec2("uSurfaceDepthRange", glm::vec2(depth[0], depth[1]));
  shader.SetMat4("uSurfaceInverseMvp", inverse);
  shader.SetInt("uSurfacePointMode", 1);
}
#endif

uint64_t OpaqueDrawFingerprint(const std::vector<GreedyBatchRef> &refs)
{
  uint64_t h = refs.size();
  for (const GreedyBatchRef &r : refs)
  {
    h ^= (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
         (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
         static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z));
    h ^= static_cast<uint64_t>(r.batchIndex) * 0x9e3779b97f4a7c15ull;
    h ^= static_cast<uint64_t>(r.blockId) * 0xbf58476d1ce4e5b9ull;
  }
  return h;
}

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

void NoteM483DrawState(IUWorldRenderReadModel *worldReadModel,
                       const glm::vec3 &camPos)
{
  if (!detail::CallingRenderThreadState().GpuCurrent.valid ||
      !UJobStageTrace::VisualBlackTraceEnabled() || !worldReadModel)
  {
    return;
  }
  VisualBlackTraceRecord trace{};
  trace.sample_kind = 17;
  trace.frame_epoch = worldReadModel->GetStreamingFrameEpoch();
  trace.cx = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.x;
  trace.cy = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.y;
  trace.cz = detail::CallingRenderThreadState().GpuCurrent.chunk_coord.z;
  trace.camera_x = static_cast<int32_t>(std::floor(camPos.x));
  trace.camera_y = static_cast<int32_t>(std::floor(camPos.y));
  trace.camera_z = static_cast<int32_t>(std::floor(camPos.z));
  trace.renderer_pixel_voxel_hit_x = -2701;
  trace.renderer_pixel_voxel_hit_y = 52;
  trace.renderer_pixel_voxel_hit_z = 75;
  trace.renderer_pixel_voxel_hit_block_id = 573;
  trace.renderer_pixel_voxel_mesh_ray_gpu_batch_index =
      detail::CallingRenderThreadState().GpuCurrent.batch_index;
  trace.renderer_pixel_voxel_mesh_ray_gpu_command_slot =
      detail::CallingRenderThreadState().GpuCurrent.command_slot;
  trace.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
  CopyGpuOpaqueDrawStateWitness(detail::CallingRenderThreadState().GpuCurrent,
                                trace);
  UJobStageTrace::NoteVisualBlack(trace);
}

} // namespace

void GetLightPreviewDebounceCounters(long long &raw_toggles,
                                     long long &shown_toggles)
{
  raw_toggles = gLightPreviewRawToggles;
  shown_toggles = gLightPreviewShownToggles;
}

UTerrainRenderPass::UTerrainRenderPass()
{
  GreedyGpuOpaque_.passId = GreedyGpuPassId::Opaque;
  GreedyGpuCutout_.passId = GreedyGpuPassId::Cutout;
  GreedyGpuTransparent_.passId = GreedyGpuPassId::Transparent;
}

UTerrainRenderPass::~UTerrainRenderPass() { DestroyRegionalWeatherTexture(); }

void UTerrainRenderPass::UnbindPhysicalLight(
    IUWorldRenderReadModel *worldReadModel)
{
  if (PhysicalLightPublicationBound_ && worldReadModel)
  {
    if (auto *mesh = worldReadModel->TryGetMeshService())
    {
      mesh->GetCache().SetPrepareRenderLightFn({});
    }
    PhysicalLightPublicationBound_ = false;
  }
  if (SectionLightOwner_)
  {
    SectionLightOwner_->Reset();
  }
  detail::CallingRenderThreadState().CpuWitnesses().clear();
  BoundLightProbe_.reset();
}

void UTerrainRenderPass::EnsureRenderBackendsBound(
    const RenderSettings &render, UWorld *worldInstance,
    IUWorldRenderReadModel *worldReadModel,
    std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider)
{
  if (!URenderBackendFactory::IsBound(RenderBackends_))
  {
    RenderBackendCaps caps = GetActiveRenderBackendCaps();
    if (!caps.ProbeCompleted)
    {
      caps = DetectRenderBackendCaps();
    }
    AndroidGpuAllowlistConfig allowlist =
        LoadAndroidGpuAllowlist("assets/config/android_gpu.json");
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    {
      const AndroidGpuAllowlistConfig fromAssets =
          LoadAndroidGpuAllowlist("config/android_gpu.json");
      if (!fromAssets.AllowRenderers.empty())
      {
        allowlist = fromAssets;
      }
    }
#endif
    ApplyAndroidGpuPolicy(caps, render.AndroidGpuEnabled, &allowlist);
    SetActiveRenderBackendCaps(caps);
    URenderBackendFactory::BindOnce(RenderBackends_, caps);
  }
  if (!fluidSurfaceProvider)
  {
    fluidSurfaceProvider =
        CreateFluidSurfaceProvider(GetActiveRenderBackendCaps());
  }
  if (worldInstance && worldReadModel && RenderBackends_.Store)
  {
    bool preferPatch = RenderBackends_.Store->SupportsMultiDrawIndirect();
    static const char *const preferPatchEnv =
        std::getenv("CUBATARIUM_PREFER_GPU_STORE_PATCH");
    if (const char *env = preferPatchEnv)
    {
      if (env[0] == '0')
      {
        preferPatch = false;
      }
      else if (env[0] == '1')
      {
        preferPatch = true;
      }
    }
    if (auto *mesh = worldReadModel->TryGetMeshService())
    {
      mesh->SetPreferGpuStorePatch(preferPatch);
    }
  }
  if (auto *meshPtr =
          (worldInstance && worldReadModel) ? worldReadModel->TryGetMeshService()
                                            : nullptr)
  {
    auto &mesh = *meshPtr;
    mesh.SetCullBackend(RenderBackends_.Cull.get());
    mesh.SetMesherBackend(RenderBackends_.Mesher.get());
    if (GetActiveRenderBackendCaps().ProbeCompleted)
    {
      const bool physical = worldReadModel->IsPhysicalLightingEnabled();
      if (physical && !PhysicalLightPublicationBound_)
      {
        SectionLightOwner_ = std::make_shared<SectionRenderLightBindings>();
        const std::weak_ptr<SectionRenderLightBindings> owner =
            SectionLightOwner_;
        mesh.GetCache().SetPrepareRenderLightFn(
            RenderPrepareLightCallback{owner});
        PhysicalLightPublicationBound_ = true;
      }
      else if (!physical && PhysicalLightPublicationBound_)
      {
        mesh.GetCache().SetPrepareRenderLightFn({});
        SectionLightOwner_->Reset();
        PhysicalLightPublicationBound_ = false;
      }
    }
  }
}

IUMeshGpuStore &UTerrainRenderPass::MeshStore(
    const RenderSettings &render, UWorld *worldInstance,
    IUWorldRenderReadModel *worldReadModel,
    std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider)
{
  EnsureRenderBackendsBound(render, worldInstance, worldReadModel,
                            fluidSurfaceProvider);
  return *RenderBackends_.Store;
}

void UTerrainRenderPass::RemoveCoord(
    glm::ivec3 coord, const RenderSettings &render, UWorld *worldInstance,
    IUWorldRenderReadModel *worldReadModel,
    std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider)
{
  IUMeshGpuStore &store =
      MeshStore(render, worldInstance, worldReadModel, fluidSurfaceProvider);
  store.RemoveCoord(GreedyGpuOpaque_, coord);
  store.RemoveCoord(GreedyGpuCutout_, coord);
  store.RemoveCoord(GreedyGpuTransparent_, coord);
}

void UTerrainRenderPass::InspectTerrainGpuBuffers(
    TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::TerrainScratch, GreedyMeshVbo_.Id());
  out.Add(TerrainGpuBufferRole::TerrainScratch, GreedyMeshEbo_.Id());
  GreedyGpuOpaque_.InspectGpuBuffers(out);
  GreedyGpuCutout_.InspectGpuBuffers(out);
  GreedyGpuTransparent_.InspectGpuBuffers(out);
  CrossGpuBackend_.InspectGpuBuffers(CrossGpuPass_, out);
  if (const auto *greedy =
          dynamic_cast<const UGpuGreedyMesher *>(RenderBackends_.Mesher.get()))
  {
    greedy->InspectGpuBuffers(out);
  }
  if (const auto *mdi =
          dynamic_cast<const UMdiVertexPoolStore *>(RenderBackends_.Store.get()))
  {
    mdi->InspectGpuBuffers(out);
  }
}

void UTerrainRenderPass::InspectRenderImages(RenderImageCensus &out) const
{
  if (SectionLightOwner_)
  {
    SectionLightOwner_->InspectRenderImages(out);
  }
  if (RegionalWeatherTex_ != 0)
  {
    out.Add(RenderImageRole::CloudField, GL_TEXTURE_2D, RegionalWeatherTex_);
  }
}

void UTerrainRenderPass::DestroyRegionalWeatherTexture()
{
  if (RegionalWeatherTex_ != 0)
  {
    glDeleteTextures(1, &RegionalWeatherTex_);
    RegionalWeatherTex_ = 0;
  }
  RegionalWeatherGridSize_ = 0;
  RegionalWeatherValid_ = false;
  RegionalWeatherCachedOwner_ = nullptr;
}

bool UTerrainRenderPass::EnsureRegionalWeatherMap(const glm::vec3 &cameraPos)
{
  if (!Host_.WorldInstance || !Host_.WorldReadModel ||
      !Host_.WorldReadModel->HasRegionalWeather())
  {
    return false;
  }
  const int camChunkX = static_cast<int>(std::floor(cameraPos.x / 16.0f));
  const int camChunkZ = static_cast<int>(std::floor(cameraPos.z / 16.0f));
  const int renderDistance =
      std::clamp(Host_.WorldReadModel->GetEffectiveRenderDistance(), 2, 60);
  const int fillRadius = std::clamp(renderDistance + 2, 4, 62);
  const int gridSize = fillRadius * 2 + 1;
  const glm::ivec2 originChunk(camChunkX - fillRadius, camChunkZ - fillRadius);
  const uint64_t bucket = Host_.WorldReadModel->GetStreamingFrameEpoch() >> 3;
  const void *owner = Host_.WorldReadModel->GetOwnerIdentity();
  const bool needTexture = RegionalWeatherTex_ == 0;
  const bool sizeChanged = needTexture || RegionalWeatherGridSize_ != gridSize;
  const bool needRefresh =
      sizeChanged || !RegionalWeatherValid_ ||
      RegionalWeatherCachedOwner_ != owner ||
      RegionalWeatherOriginChunk_ != originChunk ||
      RegionalWeatherCachedBucket_ != bucket;
  if (!needRefresh)
  {
    return true;
  }

  if (needTexture)
  {
    glGenTextures(1, &RegionalWeatherTex_);
    if (RegionalWeatherTex_ == 0)
    {
      return false;
    }
  }

  const size_t pixelCount =
      static_cast<size_t>(gridSize) * static_cast<size_t>(gridSize);
  RegionalWeatherPixels_.resize(pixelCount * 4u);
  const auto &blockWorld = Host_.WorldReadModel->GetBlockWorld();
  const UChunkManager &cm = blockWorld.GetChunkManager();
  const WorldVerticalProfile &vertical = blockWorld.GetVerticalProfile();
  const int minCy =
      UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MinY, 0)).y;
  const int maxCy =
      UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MaxY, 0)).y;
  const bool updateChunkStates = (bucket & 3u) == 0u;
  const auto toByte = [](float value) noexcept -> uint8_t
  {
    const float clamped =
        std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    return static_cast<uint8_t>(std::lround(clamped * 255.0f));
  };

  for (int gz = 0; gz < gridSize; ++gz)
  {
    const int cz = originChunk.y + gz;
    for (int gx = 0; gx < gridSize; ++gx)
    {
      const int cx = originChunk.x + gx;
      const glm::vec3 samplePos(static_cast<float>(cx * CHUNK_SIZE + CHUNK_SIZE / 2),
                                64.0f,
                                static_cast<float>(cz * CHUNK_SIZE + CHUNK_SIZE / 2));
      const WeatherSample sample = Host_.WorldReadModel->SampleWeatherAt(samplePos);
      float effectiveWetness = sample.SurfaceWetness;
      if (cm.HasResidentGeometryColumn(glm::ivec3(cx, 0, cz)))
      {
        bool foundWetness = false;
        for (int cy = maxCy; cy >= minCy; --cy)
        {
          const glm::ivec3 coord(cx, cy, cz);
          const UChunk *chunk = cm.GetChunk(coord);
          if (!chunk)
          {
            continue;
          }
          if (updateChunkStates)
          {
            Host_.WorldReadModel->UpdateChunkWeatherState(coord, sample);
          }
          if (!foundWetness)
          {
            effectiveWetness = chunk->GetSurfaceWetness();
            foundWetness = true;
            if (!updateChunkStates)
            {
              break;
            }
          }
        }
      }
      const float skyScale = SkyLightScaleFromWeather(
          sample.SkyLightAttenuation, sample.PrecipitationIntensity);
      const size_t offset =
          (static_cast<size_t>(gz) * static_cast<size_t>(gridSize) +
           static_cast<size_t>(gx)) *
          4u;
      RegionalWeatherPixels_[offset + 0] = toByte(sample.FogFactor / 3.0f);
      RegionalWeatherPixels_[offset + 1] = toByte(skyScale);
      RegionalWeatherPixels_[offset + 2] = toByte(sample.PrecipitationIntensity);
      RegionalWeatherPixels_[offset + 3] = toByte(effectiveWetness);
    }
  }

  GLint prevUnpack = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpack);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glActiveTexture(RenderTextureUnitEnum(RenderTextureUnit::RegionalWeather));
  glBindTexture(GL_TEXTURE_2D, RegionalWeatherTex_);
  if (sizeChanged)
  {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gridSize, gridSize, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, RegionalWeatherPixels_.data());
  }
  else
  {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, gridSize, gridSize, GL_RGBA,
                    GL_UNSIGNED_BYTE, RegionalWeatherPixels_.data());
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpack);
  glActiveTexture(GL_TEXTURE0);

  RegionalWeatherGridSize_ = gridSize;
  RegionalWeatherOriginChunk_ = originChunk;
  RegionalWeatherCachedBucket_ = bucket;
  RegionalWeatherCachedOwner_ = owner;
  RegionalWeatherValid_ = true;
  return true;
}

bool UTerrainRenderPass::InitGreedyMeshBuffers()
{
  if (GreedyMeshVao_)
  {
    return true;
  }
  GreedyMeshVao_.Create();
  GreedyMeshVbo_.Create();
  GreedyMeshEbo_.Create();

  glBindVertexArray(GreedyMeshVao_.Id());
  glBindBuffer(GL_ARRAY_BUFFER, GreedyMeshVbo_.Id());
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, GreedyMeshEbo_.Id());
  BindGreedyVertexAttributes(0);
  glBindVertexArray(0);
  return static_cast<bool>(GreedyMeshVao_);
}

void UTerrainRenderPass::DestroyGreedyMeshBuffers()
{
  if (RenderBackends_.Store)
  {
    RenderBackends_.Store->DestroyAll(GreedyGpuOpaque_, GreedyGpuCutout_,
                                      GreedyGpuTransparent_);
  }
  CrossGpuBackend_.DestroyAll(CrossGpuPass_);
  DestroyRegionalWeatherTexture();
  GreedyMeshEbo_.Reset();
  GreedyMeshVbo_.Reset();
  GreedyMeshVao_.Reset();
}

void UTerrainRenderPass::ResetWorldRenderState()
{
  if (RenderBackends_.Store)
  {
    RenderBackends_.Store->DestroyAll(GreedyGpuOpaque_, GreedyGpuCutout_,
                                      GreedyGpuTransparent_);
  }
  CachedTransparentSortedRefs_.clear();
  CachedTransparentSortRevision_ = 0;
  CachedTransparentMeshRevision_ = 0;
  CachedTransparentRefFingerprint_ = 0;
  CachedOpaqueSortedRefs_.clear();
  CachedOpaqueDrawFingerprint_ = 0;
  CachedOpaqueRawFingerprint_ = 0;
  CachedOpaqueMeshRevision_ = 0;
  CachedOpaqueCullRevision_ = 0;
  CachedOpaqueContentEpoch_ = 0;
  CachedOpaqueHasCutout_ = false;
  CachedOpaqueRawValid_ = false;
  CachedOpaqueCullInputKey_ = {};
  CachedOpaqueCullFocusValid_ = false;
  CachedOpaqueCmdOnValid_ = false;
  CachedOpaqueCullVbValid_ = false;
  CachedOpaqueCullVbDeltaStreak_ = 0;
  CachedTransparentCullInputKey_ = {};
  CachedTransparentCullFocusValid_ = false;
  CachedTransparentCmdOnValid_ = false;
  CachedTransparentPrevCmdReorderN_ = 0;
  CrossGpuBackend_.DestroyPass(CrossGpuPass_);
  DestroyRegionalWeatherTexture();
  PreparedTransparentTextures_ = nullptr;
  PreparedTransparentCache_ = nullptr;
}

void UTerrainRenderPass::ApplyFogUniforms(
    const std::shared_ptr<UShaderProgram> &shader, const glm::vec3 &cameraPos,
    bool applyBelowSurfaceFog)
{
  if (!Host_.UnderwaterFog || !Host_.FluidMap)
  {
    return;
  }
  Host_.UnderwaterFog->ApplyUniforms(
      shader, cameraPos, *Host_.FluidMap, applyBelowSurfaceFog,
      Host_.WorldInstance ? Host_.WorldReadModel : nullptr);
}

void UTerrainRenderPass::ApplyGreedyEnvironmentUniforms(
    const std::shared_ptr<UShaderProgram> &shader)
{
  if (!shader || !shader->IsValid())
  {
    return;
  }
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    WorldEnvironmentState localEnv = Host_.WorldReadModel->GetEnvironmentState();
    if (const auto camera = Host_.WorldReadModel->GetCurrentUserCamera())
    {
      const WeatherSample localWeather =
          Host_.WorldReadModel->SampleWeatherAt(camera->GetRenderPosition());
      localEnv.Cloudiness = localWeather.CloudCoverage;
      localEnv.CloudCoverage = localWeather.CloudCoverage;
      localEnv.PrecipitationIntensity = localWeather.PrecipitationIntensity;
      localEnv.WindStrength = localWeather.WindStrength;
      localEnv.WindDirection = localWeather.WindDirection;
      localEnv.WeatherFogMultiplier = localWeather.FogFactor;
      localEnv.WeatherSkyAttenuation = localWeather.SkyLightAttenuation;
      localEnv.SurfaceWetness = localWeather.SurfaceWetness;
    }
    ApplyGreedyEnvironmentUniformsToShader(
        shader, &localEnv, &Host_.WorldReadModel->GetLightingSettings());
    return;
  }
  ApplyGreedyEnvironmentUniformsToShader(shader, nullptr, nullptr);
}

void UTerrainRenderPass::ApplyGreedyChunkWeatherUniforms(
    const std::shared_ptr<UShaderProgram> &shader, glm::ivec3 chunkCoord)
{
  if (!shader || !shader->IsValid() || !Host_.WorldInstance ||
      !Host_.WorldReadModel)
  {
    return;
  }
  const uint64_t epoch = Host_.WorldReadModel->GetStreamingFrameEpoch();
  const uint64_t frame = epoch >> 3;
  if (!ChunkWeatherFrameValid_ || CachedChunkWeatherFrame_ != frame)
  {
    ChunkWeatherSamplesForFrame_.clear();
    CachedChunkWeatherFrame_ = frame;
    ChunkWeatherFrameValid_ = true;
  }
  auto weatherIt = ChunkWeatherSamplesForFrame_.find(chunkCoord);
  if (weatherIt == ChunkWeatherSamplesForFrame_.end())
  {
    const glm::vec3 samplePos =
        glm::vec3(chunkCoord * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE / 2));
    const WeatherSample sample = Host_.WorldReadModel->SampleWeatherAt(samplePos);
    Host_.WorldReadModel->UpdateChunkWeatherState(chunkCoord, sample);
    weatherIt = ChunkWeatherSamplesForFrame_.emplace(chunkCoord, sample).first;
  }
  const WeatherSample &weather = weatherIt->second;

  auto &localEnv = detail::CallingRenderThreadState().Environment();
  auto &scratchEpoch = detail::CallingRenderThreadState().EnvironmentEpoch;
  auto &scratchOwner = detail::CallingRenderThreadState().EnvironmentOwner;
  if (scratchEpoch != epoch ||
      scratchOwner != Host_.WorldReadModel->GetOwnerIdentity())
  {
    localEnv = Host_.WorldReadModel->GetEnvironmentState();
    scratchEpoch = epoch;
    scratchOwner = Host_.WorldReadModel->GetOwnerIdentity();
  }
  localEnv.Cloudiness = weather.CloudCoverage;
  localEnv.CloudCoverage = weather.CloudCoverage;
  localEnv.PrecipitationIntensity = weather.PrecipitationIntensity;
  localEnv.WindStrength = weather.WindStrength;
  localEnv.WindDirection = weather.WindDirection;
  localEnv.WeatherFogMultiplier = weather.FogFactor;
  localEnv.WeatherSkyAttenuation = weather.SkyLightAttenuation;
  float effectiveWetness = weather.SurfaceWetness;
  if (const UChunk *chunk =
          Host_.WorldReadModel->GetBlockWorld().GetChunkManager().GetChunk(
              chunkCoord))
  {
    effectiveWetness = chunk->GetSurfaceWetness();
  }
  localEnv.SurfaceWetness = effectiveWetness;
  ApplyGreedyEnvironmentUniformsToShader(
      shader, &localEnv, &Host_.WorldReadModel->GetLightingSettings());
}

void UTerrainRenderPass::SetGreedyShaderMode(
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

void UTerrainRenderPass::SetBlockAnimUniforms(
    const std::shared_ptr<UShaderProgram> &shader, BlockId blockId,
    const std::map<size_t, UTextureCube> &textures,
    const BlockDefinitionCatalog *catalog)
{
  int frameCount = 1;
  const auto texIt = textures.find(static_cast<size_t>(blockId));
  if (texIt != textures.end())
  {
    frameCount = static_cast<int>(texIt->second.GetNumTextureFrames());
  }
  if (frameCount < 1)
  {
    frameCount = 1;
  }

  const float materialTimeSec = SampleAnimationSeconds(
      Host_.AnimationClock ? Host_.AnimationClock->ElapsedSeconds() : 0.0f);
  const float materialTimePhase = std::fmod(materialTimeSec, 100.0f) / 100.0f;
  int frame = 0;
  if (frameCount > 1 && Host_.WorldInstance && Host_.WorldReadModel)
  {
    const BlockAnimationSpec anim =
        Host_.WorldReadModel->GetBlockRegistry().Animation(blockId);
    const int frametimeTicks = std::max(1, anim.FrametimeTicks);
    const float frameDuration = static_cast<float>(frametimeTicks) / 20.0f;
    if (frameDuration > 0.0f)
    {
      frame = static_cast<int>(materialTimeSec / frameDuration) % frameCount;
      if (frame < 0)
      {
        frame = 0;
      }
    }
  }

  float textureVariation = 0.0f;
  bool waterMaterial = false;
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    std::shared_ptr<const BlockDefinitionCatalog> ownedCatalog;
    const BlockDefinitionCatalog *resolvedCatalog = catalog;
    if (!resolvedCatalog)
    {
      ownedCatalog = Host_.WorldReadModel->GetBlockRegistry()
                         .GetDefinitionsCatalogSnapshot();
      resolvedCatalog = ownedCatalog.get();
    }
    if (const BlockDefinition *definition =
            FindCatalogDefinition(resolvedCatalog, blockId))
    {
      textureVariation = definition->Render.TextureVariation;
      waterMaterial = IsWaterFluidDefinition(definition);
    }
  }

  struct BlockAnimLocCache
  {
    GLuint program{0};
    const UShaderProgram *owner{nullptr};
    GLint animFrame{-1};
    GLint animFrameCount{-1};
    GLint materialSeed{-1};
    GLint materialTimePhase{-1};
    GLint textureVariation{-1};
    GLint waterMaterial{-1};
  };
  static BlockAnimLocCache locCache[8];
  const GLuint prog = shader->GetProgramID();
  BlockAnimLocCache *slot = nullptr;
  for (BlockAnimLocCache &entry : locCache)
  {
    if (entry.owner == shader.get() && entry.program == prog)
    {
      slot = &entry;
      break;
    }
    if (!slot && entry.program == 0)
    {
      slot = &entry;
    }
  }
  if (!slot)
  {
    slot = &locCache[0];
  }
  if (slot->owner != shader.get() || slot->program != prog)
  {
    slot->owner = shader.get();
    slot->program = prog;
    slot->animFrame = shader->GetUniformLocation("uAnimFrame");
    slot->animFrameCount = shader->GetUniformLocation("uAnimFrameCount");
    slot->materialSeed = shader->GetUniformLocation("uMaterialSeed");
    slot->materialTimePhase = shader->GetUniformLocation("uMaterialTimePhase");
    slot->textureVariation = shader->GetUniformLocation("uTextureVariation");
    slot->waterMaterial = shader->GetUniformLocation("uWaterMaterial");
  }
  if (slot->animFrame >= 0) glUniform1i(slot->animFrame, frame);
  if (slot->animFrameCount >= 0) glUniform1i(slot->animFrameCount, frameCount);
  if (slot->materialSeed >= 0)
    glUniform1i(slot->materialSeed, static_cast<int>(blockId));
  if (slot->materialTimePhase >= 0)
    glUniform1f(slot->materialTimePhase, materialTimePhase);
  if (slot->textureVariation >= 0)
    glUniform1f(slot->textureVariation, textureVariation);
  if (slot->waterMaterial >= 0)
    glUniform1i(slot->waterMaterial, waterMaterial ? 1 : 0);
}

UTerrainRenderPass::ShaderPassSetup UTerrainRenderPass::BeginTerrainShaderPass(
    const std::shared_ptr<UShaderProgram> &shader, const glm::mat4 &vp,
    bool alphaCutout, bool transparentPass, GreedyShaderMode mode,
    float shellAlphaThreshold, bool bindOpaqueDepthGuard,
    bool useSurfaceSectionLight)
{
  ShaderPassSetup setup;
  if (Host_.WorldReadModel)
  {
    if (auto camera = Host_.WorldReadModel->GetCurrentUserCamera())
    {
      setup.CameraPos = camera->GetRenderPosition();
    }
  }

  shader->Use();
  shader->SetMat4("mvp_matrix", vp);
  shader->SetInt("texture0", 0);
  SetGreedyShaderMode(shader, alphaCutout, transparentPass, mode,
                      shellAlphaThreshold);

  if (bindOpaqueDepthGuard)
  {
    shader->SetFloat(
        "uDebugTransparentFragmentMarker",
        transparentPass && mode == GreedyShaderMode::TransparentColor &&
                DebugTransparentFragmentMarkerEnabled(setup.CameraPos)
            ? 1.0f
            : 0.0f);
    shader->SetFloat("uDebugFluidFragmentMarker", 0.0f);
    setup.OpaqueDepthGuard = transparentPass &&
                             mode != GreedyShaderMode::ShellDepthPrepass &&
                             !DebugDisableOpaqueDepthGuard();
    if (setup.OpaqueDepthGuard && Host_.OpaqueDepth)
    {
      Host_.OpaqueDepth->Bind();
    }
    shader->SetFloat("uLightPreviewOverride", 0.0f);
    shader->SetFloat("uLightPreviewFade", 0.0f);
    if (Host_.OpaqueDepth)
    {
      Host_.OpaqueDepth->ApplyShaderUniforms(shader, setup.OpaqueDepthGuard);
    }
  }

  if (Host_.WorldReadModel)
  {
    if (auto camera = Host_.WorldReadModel->GetCurrentUserCamera())
    {
      setup.CameraPos = camera->GetRenderPosition();
      const float submerged =
          Host_.UnderwaterFog ? Host_.UnderwaterFog->GetUnderwaterFogSubmerged()
                              : 0.0f;
      ApplyFogUniforms(shader, setup.CameraPos,
                       ShouldApplyBelowSurfaceFogToPass(
                           transparentPass, /*alpha_cutout=*/false,
                           submerged > 0.5f));
    }
  }
  ApplyGreedyEnvironmentUniforms(shader);
  setup.RegionalWeatherMapBound = EnsureRegionalWeatherMap(setup.CameraPos);
  shader->SetInt("uRegionalWeatherMap",
                 RenderTextureUnitIndex(RenderTextureUnit::RegionalWeather));
  if (setup.RegionalWeatherMapBound && RegionalWeatherTex_ != 0 &&
      RegionalWeatherGridSize_ > 0)
  {
    glActiveTexture(RenderTextureUnitEnum(RenderTextureUnit::RegionalWeather));
    glBindTexture(GL_TEXTURE_2D, RegionalWeatherTex_);
    shader->SetInt("uUseRegionalWeatherMap", 1);
    shader->SetVec2("uRegionalWeatherOriginChunk",
                    glm::vec2(RegionalWeatherOriginChunk_));
    const float invSize = 1.0f / static_cast<float>(RegionalWeatherGridSize_);
    shader->SetVec2("uRegionalWeatherInvSize", glm::vec2(invSize, invSize));
  }
  else
  {
    shader->SetInt("uUseRegionalWeatherMap", 0);
  }

  setup.PhysicalLight = Host_.WorldInstance && Host_.WorldReadModel &&
                        Host_.WorldReadModel->IsPhysicalLightingEnabled();
  if (useSurfaceSectionLight)
  {
    shader->SetBool("uUseSurfaceSectionLight", setup.PhysicalLight);
    if (setup.PhysicalLight && SectionLightOwner_)
    {
      SectionLightOwner_->CollectRetired();
      setup.PhysicalLightBound = SectionLightOwner_->Bind(7, 8);
      if (setup.PhysicalLightBound)
      {
        const auto incarnation = SectionLightOwner_->ShaderIncarnation();
        glUniform2uiv(
            shader->GetUniformLocation("uSectionLightTableIncarnation"), 1,
            incarnation.data());
      }
    }
  }
  else
  {
    shader->SetBool("uUseSectionLight", setup.PhysicalLight);
    shader->SetBool("uOverrideSectionLightHandle", setup.PhysicalLight);
    shader->SetInt("uSectionLightAtlas", 7);
    shader->SetInt("uSectionLightBindings", 8);
    if (setup.PhysicalLight && SectionLightOwner_)
    {
      SectionLightOwner_->CollectRetired();
      setup.PhysicalLightBound = SectionLightOwner_->Bind(7, 8);
      const auto incarnation = SectionLightOwner_->ShaderIncarnation();
      glUniform2uiv(shader->GetUniformLocation("uSectionLightTableIncarnation"),
                    1, incarnation.data());
    }
  }
  glActiveTexture(GL_TEXTURE0);
  return setup;
}

bool UTerrainRenderPass::RefreshSurfaceLight(
    const std::shared_ptr<SectionRenderLightBinding> &binding)
{
  if (!binding || !binding->IsLive())
  {
    return false;
  }
  if (FrameRefreshedLight_.insert(binding.get()).second &&
      Host_.WorldReadModel && SectionLightOwner_)
  {
    const auto field =
        Host_.WorldReadModel->GetBlockWorld()
            .GetChunkManager()
            .GetSectionLightField(binding->GeometryInputs().coord);
    const auto &previous = binding->LightSnapshot();
    if (field && (field->GetIncarnation() != previous.FieldIncarnation() ||
                  field->GetRevision() != previous.FieldRevision()))
    {
      const auto current =
          Host_.WorldReadModel->GetBlockWorld().CaptureRenderLightSnapshot(
              binding->GeometryInputs().coord);
      if (current && current->MatchesGeometry(binding->GeometryInputs()))
      {
        (void)SectionLightOwner_->Refresh(binding, binding->WorldEpoch(),
                                          *current);
      }
    }
  }
  return true;
}

bool UTerrainRenderPass::PrepareDirectSurfaceLight(
    const GreedyGpuPassCache &cache, const GreedyGpuBatch &batch,
    bool transparentPass, bool physicalLight,
    std::array<uint32_t, 4> *observeWords)
{
  Host_.GreedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!transparentPass && activeProbeGrid && activeProbeGrid->probe->fragments)
  {
    glUniform1ui(activeProbeGrid->probe->fragments->batchLocation,
                 GLuint(&batch - cache.batches.data()));
  }
#endif
  if (!physicalLight)
  {
    return true;
  }
  if (!RefreshSurfaceLight(batch.renderLightBinding))
  {
    return false;
  }
  const auto words = SectionLightOwner_->PrepareDraw(batch.renderLightBinding);
  if (!words)
  {
    return false;
  }
  if (observeWords)
  {
    *observeWords = *words;
  }
  glUniform4uiv(
      Host_.GreedyShader->GetUniformLocation("uSurfaceSectionLightHandle"), 1,
      words->data());
  glActiveTexture(GL_TEXTURE0);
  return true;
}

void UTerrainRenderPass::NoteSurfaceSubmit(unsigned path,
                                           const GreedyGpuBatch &batch,
                                           bool physicalLight)
{
  if (physicalLight && ++SurfacePhysicalDrawCounts_[path] == 1)
  {
    CubatariumLogInfo(
        "SectionLightSurface",
        "first_physical_cpu_submit path=" + std::to_string(path) + " coord=(" +
            std::to_string(batch.chunkCoord.x) + "," +
            std::to_string(batch.chunkCoord.y) + "," +
            std::to_string(batch.chunkCoord.z) + ")");
  }
}

void UTerrainRenderPass::CaptureCpuBoundLight(const GreedyGpuBatch &batch,
                                              const glm::vec3 &cameraPos,
                                              bool physicalLight,
                                              std::optional<uint32_t> row,
                                              uint32_t commandBuffer)
{
  if (!Host_.CaptureBoundLight || !physicalLight || !Host_.BoundLightCaptures ||
      *Host_.BoundLightCaptures >= 512 || !Host_.WorldReadModel)
  {
    return;
  }
  const auto origin = batch.chunkCoord * CHUNK_SIZE;
  const auto delta = glm::max(
      glm::max(glm::vec3(origin) - glm::vec3(0.5f) - cameraPos,
               cameraPos - (glm::vec3(origin) + glm::vec3(15.5f))),
      glm::vec3(0.0f));
  if (activeProbeGrid ? !activeProbeGrid->Includes(glm::vec3(origin))
                      : ((batch.blockId != 560 && batch.blockId != 376) ||
                         glm::dot(delta, delta) > 32.0f * 32.0f))
  {
    return;
  }
  const auto &binding = batch.renderLightBinding;
  if (!binding || !binding->IsLive() || !binding->LightSnapshot().Volume())
  {
    return;
  }
  std::array<uint32_t, 5> command{};
  if (row)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!commandBuffer)
    {
      return;
    }
    GLint previous = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
    glBindBuffer(GL_COPY_READ_BUFFER, commandBuffer);
    GLint64 size = 0;
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
    const auto offset = GLintptr(*row) * sizeof(command);
    if (size >= offset + static_cast<GLint64>(sizeof(command)))
    {
      glGetBufferSubData(GL_COPY_READ_BUFFER, offset, sizeof(command),
                         command.data());
    }
    glBindBuffer(GL_COPY_READ_BUFFER, GLuint(previous));
    if (size < offset + static_cast<GLint64>(sizeof(command)) ||
        command[0] != uint32_t(batch.indexCountGl) || command[1] != 1 ||
        command[2] != batch.eboByteOffset / sizeof(uint32_t) ||
        command[3] != batch.vboByteOffset / sizeof(GreedyMeshVertex) ||
        command[4] != *row)
    {
      return;
    }
#else
    return;
#endif
  }
  ++(*Host_.BoundLightCaptures);
  if (!BoundLightProbe_)
  {
    BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
  }
  const auto &snapshot = binding->LightSnapshot();
  auto capture =
      std::make_shared<BoundSectionLightCapture>(BoundLightProbe_->Capture(
          Host_.GreedyShader->GetProgramID(), binding->ShaderWords(), origin,
          *snapshot.Volume(), row));
  capture->frame_epoch = Host_.WorldReadModel->GetStreamingFrameEpoch();
  capture->world_epoch = binding->WorldEpoch();
  capture->field_incarnation = snapshot.FieldIncarnation();
  capture->field_revision = snapshot.FieldRevision();
  capture->geometry_incarnation =
      binding->GeometryInputs().stamps[0].incarnation;
  capture->geometry_content = binding->GeometryInputs().stamps[0].content;
  capture->indirect_buffer = commandBuffer;
  capture->indirect_command = command;
  capture->geometry_command = {
      uint32_t(batch.indexCountGl),
      uint32_t(batch.eboByteOffset / sizeof(uint32_t)),
      uint32_t(batch.vboByteOffset / sizeof(GreedyMeshVertex))};
  detail::CallingRenderThreadState().CpuWitnesses()[{
      batch.chunkCoord.x, batch.chunkCoord.y, batch.chunkCoord.z,
      batch.batchIndex, batch.blockId}] = {binding, capture};
}

void UTerrainRenderPass::DrawGreedyMdiLoop(
    GreedyGpuPassCache &cache, IUMeshGpuStore &store, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, const std::map<size_t, UTextureCube> &textures,
    const BlockDefinitionCatalog *blockCatalog, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, bool physicalLight,
    bool regionalWeather, bool fluidTrace, bool fluidMarker,
    bool genericDrawWindow, bool gpuDrawWitnessWindow,
    const glm::vec3 &drawWitnessCamPos, bool &lightDrawTableBound,
    uint64_t &drawCmds, uint64_t &fluidDrawCalls, uint64_t &fluidDrawIndices)
{
  auto &shader = Host_.GreedyShader;
  const auto setAlphaCutout = [&](bool materialAlphaCutout)
  {
    const bool enabled = ShouldUseGreedyAlphaCutout(
        transparentPass, alphaCutout, materialAlphaCutout);
    shader->SetInt("uAlphaCutout", enabled ? 1 : 0);
  };
  const auto isFluidBlock = [&](BlockId blockId)
  {
    return fluidTrace && Host_.WorldReadModel &&
           Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(blockId) ==
               BlockRenderStyle::Fluid;
  };
  const auto noteFluidSingle = [&](const GreedyGpuBatch &batch,
                                   uint8_t submitPath)
  {
    if (!isFluidBlock(batch.blockId))
    {
      return;
    }
    ++fluidDrawCalls;
    fluidDrawIndices += static_cast<uint64_t>(std::max(batch.indexCountGl, 0));
    if (Host_.WorldInstance && Host_.WorldReadModel)
    {
      NoteFluidGpuDrawWitness(
          cache, batch, cameraPos,
          Host_.WorldReadModel->GetStreamingFrameEpoch(), mode,
          detail::CallingRenderThreadState().FluidPassOrdinal, submitPath, true);
    }
  };
  const auto noteFluidGroup = [&](BlockId blockId, size_t begin, size_t end,
                                  uint8_t submitPath)
  {
    if (!isFluidBlock(blockId))
    {
      return;
    }
    ++fluidDrawCalls;
    for (size_t idx = begin; idx < end; ++idx)
    {
      fluidDrawIndices +=
          static_cast<uint64_t>(std::max(cache.batches[idx].indexCountGl, 0));
    }
    if (Host_.WorldInstance && Host_.WorldReadModel)
    {
      for (size_t idx = begin; idx < end; ++idx)
      {
        const GreedyGpuBatch &batch = cache.batches[idx];
        if (!isFluidBlock(batch.blockId))
        {
          continue;
        }
        NoteFluidGpuDrawWitness(
            cache, batch, cameraPos,
            Host_.WorldReadModel->GetStreamingFrameEpoch(), mode,
            detail::CallingRenderThreadState().FluidPassOrdinal, submitPath,
            true);
        break;
      }
    }
  };
  const auto isWitnessBatch = [&](size_t batchIndex)
  {
    return gpuDrawWitnessWindow && batchIndex < cache.batches.size() &&
           IsM483DrawStateTarget(cache.batches[batchIndex], batchIndex,
                                 drawWitnessCamPos);
  };

  glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cache.poolEbo);
  BindGreedyVertexAttributes(0);

  if (!FrameLightRows_.empty() && cache.LightDrawTable.Prepare(FrameLightRows_))
  {
    lightDrawTableBound = cache.LightDrawTable.BindAttribute();
  }
  if (!lightDrawTableBound)
  {
    SectionLightDrawTable::DisableAttribute();
  }
  glBindBuffer(GL_ARRAY_BUFFER, cache.poolVbo);

  auto &cmds = FrameIndirectCmds_;
  cmds.clear();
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

    const LightPreviewUniforms lightPreview =
        (!physicalLight && Host_.WorldInstance)
            ? ComputeLightPreviewUniforms(Host_.WorldReadModel, head.chunkCoord)
            : LightPreviewUniforms{};
    size_t j = i + 1;
    const bool tableLight =
        physicalLight && lightDrawTableBound && FrameResidentLightRows_[i];
    while ((!physicalLight || tableLight) && j < cache.batches.size() &&
           cache.batches[j].pooled &&
           (!physicalLight || FrameResidentLightRows_[j]) &&
           cache.batches[j].indexCountGl > 0 &&
           cache.batches[j].blockId == head.blockId &&
           cache.batches[j].AlphaCutout == head.AlphaCutout &&
           (!regionalWeather || cache.batches[j].chunkCoord == head.chunkCoord) &&
           (physicalLight || !Host_.WorldInstance ||
            [&]
            {
              const LightPreviewUniforms other = ComputeLightPreviewUniforms(
                  Host_.WorldReadModel, cache.batches[j].chunkCoord);
              return other.OverrideValue == lightPreview.OverrideValue &&
                     std::abs(other.Fade - lightPreview.Fade) < 1e-3f;
            }()))
    {
      ++j;
    }

    if (physicalLight && !tableLight &&
        !PrepareDirectSurfaceLight(cache, head, transparentPass, physicalLight))
    {
      TraceSurfaceDrawState(
          shader, cache, i, Host_.WorldReadModel->GetStreamingFrameEpoch(), 4,
          &Host_.WorldReadModel->TryGetMeshService()->GetCache());
      i = j;
      continue;
    }
    shader->SetBool("uUseSurfaceSectionLightDrawTable", tableLight);
    if (regionalWeather)
    {
      ApplyGreedyChunkWeatherUniforms(shader, head.chunkCoord);
    }
    SetBlockAnimUniforms(shader, head.blockId, textures, blockCatalog);
    setAlphaCutout(head.AlphaCutout);
    const bool headIsFluid =
        Host_.WorldReadModel &&
        Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(head.blockId) ==
            BlockRenderStyle::Fluid;
    shader->SetFloat("uDebugFluidFragmentMarker",
                     fluidMarker && headIsFluid ? 1.0f : 0.0f);
    shader->SetFloat("uFluidAlpha", 1.0f);
    if (!physicalLight)
    {
      shader->SetFloat("uLightPreviewOverride", lightPreview.OverrideValue);
      shader->SetFloat("uLightPreviewFade", lightPreview.Fade);
    }
    glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());

    size_t witnessBatchIndex = cache.batches.size();
    if (gpuDrawWitnessWindow)
    {
      for (size_t k = i; k < j; ++k)
      {
        if (isWitnessBatch(k))
        {
          witnessBatchIndex = k;
          break;
        }
      }
    }
    const bool hasWitnessBatch = witnessBatchIndex < cache.batches.size();
    if (hasWitnessBatch)
    {
      CaptureGpuOpaqueDrawState(cache, witnessBatchIndex, 1, vp);
    }
    const bool captureGenericDrawState =
        genericDrawWindow && head.blockId == static_cast<BlockId>(573);
    GpuOpaqueDrawStateWitness genericDrawState{};
    if (captureGenericDrawState)
    {
      CaptureGpuOpaqueDrawState(cache, i, 1, vp);
      genericDrawState = detail::CallingRenderThreadState().GpuCurrent;
    }
    for (size_t n = i; n < j; ++n)
    {
      TraceSurfaceDrawState(
          shader, cache, n,
          Host_.WorldInstance ? Host_.WorldReadModel->GetStreamingFrameEpoch()
                              : 0,
          0,
          Host_.WorldInstance
              ? &Host_.WorldReadModel->TryGetMeshService()->GetCache()
              : nullptr);
    }
    const bool gpuRangeSubmitted =
        store.SubmitIndirectCommandsGpuRange(cache, i, j);
    if (hasWitnessBatch)
    {
      detail::CallingRenderThreadState().GpuCurrent.submitted =
          gpuRangeSubmitted;
    }
    if (gpuRangeSubmitted)
    {
      if (tableLight)
      {
        for (size_t n = i; n < j; ++n)
        {
          CaptureCpuBoundLight(cache.batches[n], cameraPos, physicalLight,
                               uint32_t(n), cache.IndirectCmdsBuffer);
        }
      }
      NoteSurfaceSubmit(tableLight ? 0u : 1u, head, physicalLight);
      if (captureGenericDrawState)
      {
        AppendGpuOpaqueDrawStateRangeWitness(
            genericDrawState, cache, i, j,
            Host_.WorldReadModel->GetStreamingFrameEpoch(), 1, true);
      }
      ++drawCmds;
      noteFluidGroup(head.blockId, i, j, 1u);
    }
    else
    {
      const size_t cpuCmdCount =
          store.BuildIndirectCommandsRange(cache, i, j, cmds);
      bool cpuRangeSubmitted = false;
      if (cpuCmdCount > 0)
      {
        if (hasWitnessBatch)
        {
          CaptureGpuOpaqueDrawState(cache, witnessBatchIndex, 2, vp);
        }
        if (captureGenericDrawState)
        {
          CaptureGpuOpaqueDrawState(cache, i, 2, vp);
          genericDrawState = detail::CallingRenderThreadState().GpuCurrent;
        }
        cpuRangeSubmitted = store.SubmitIndirectCommands(cmds);
        if (hasWitnessBatch)
        {
          detail::CallingRenderThreadState().GpuCurrent.submitted =
              cpuRangeSubmitted;
        }
      }
      if (cpuCmdCount > 0 && cpuRangeSubmitted)
      {
        NoteSurfaceSubmit(tableLight ? 0u : 1u, head, physicalLight);
        if (captureGenericDrawState)
        {
          AppendGpuOpaqueDrawStateRangeWitness(
              genericDrawState, cache, i, j,
              Host_.WorldReadModel->GetStreamingFrameEpoch(), 2, true);
        }
        NoteGpuHotPathFallback();
        ++drawCmds;
        noteFluidGroup(head.blockId, i, j, 2u);
      }
      else
      {
        NoteGpuHotPathFallback();
        for (size_t k = i; k < j; ++k)
        {
          const GreedyGpuBatch &gpu = cache.batches[k];
          if (gpu.drawInstanceCount == 0 ||
              !PrepareDirectSurfaceLight(cache, gpu, transparentPass,
                                         physicalLight))
          {
            continue;
          }
          setAlphaCutout(gpu.AlphaCutout);
          const GLint baseVertex =
              static_cast<GLint>(gpu.vboByteOffset / sizeof(GreedyMeshVertex));
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
          (void)baseVertex;
          continue;
#else
          if (hasWitnessBatch && k == witnessBatchIndex)
          {
            CaptureGpuOpaqueDrawState(cache, k, 3, vp);
          }
          GpuOpaqueDrawStateWitness singleDrawState{};
          if (captureGenericDrawState)
          {
            CaptureGpuOpaqueDrawState(cache, k, 3, vp);
            singleDrawState = detail::CallingRenderThreadState().GpuCurrent;
          }
          glDrawElementsBaseVertex(
              GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
              reinterpret_cast<void *>(gpu.eboByteOffset), baseVertex);
          CaptureCpuBoundLight(gpu, cameraPos, physicalLight, std::nullopt);
          NoteSurfaceSubmit(2, gpu, physicalLight);
          if (captureGenericDrawState)
          {
            AppendGpuOpaqueDrawStateRangeWitness(
                singleDrawState, cache, k, k + 1u,
                Host_.WorldReadModel->GetStreamingFrameEpoch(), 3, true);
          }
          noteFluidSingle(gpu, 3u);
          if (hasWitnessBatch && k == witnessBatchIndex)
          {
            detail::CallingRenderThreadState().GpuCurrent.submitted = true;
          }
          ++drawCmds;
#endif
        }
      }
    }
    if (hasWitnessBatch)
    {
      NoteM483DrawState(Host_.WorldReadModel, drawWitnessCamPos);
    }
    i = j;
  }

  for (size_t gpuIndex = 0; gpuIndex < cache.batches.size(); ++gpuIndex)
  {
    const GreedyGpuBatch &gpu = cache.batches[gpuIndex];
    if (gpu.pooled || gpu.indexCountGl <= 0 || gpu.vbo == 0 || gpu.ebo == 0)
    {
      continue;
    }
    const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
    if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
    {
      continue;
    }
    if (regionalWeather)
    {
      ApplyGreedyChunkWeatherUniforms(shader, gpu.chunkCoord);
    }
    if (!physicalLight)
    {
      SetLightPreviewUniforms(
          shader, Host_.WorldInstance ? Host_.WorldReadModel : nullptr,
          gpu.chunkCoord);
    }
    SetBlockAnimUniforms(shader, gpu.blockId, textures, blockCatalog);
    setAlphaCutout(gpu.AlphaCutout);
    shader->SetFloat(
        "uDebugFluidFragmentMarker",
        fluidMarker && Host_.WorldReadModel &&
                Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(
                    gpu.blockId) == BlockRenderStyle::Fluid
            ? 1.0f
            : 0.0f);
    glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
    glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.ebo);
    BindGreedyVertexAttributes(0);
    const bool witnessTarget = isWitnessBatch(gpuIndex);
    if (witnessTarget)
    {
      CaptureGpuOpaqueDrawState(cache, gpuIndex, 4, vp);
    }
    if (!PrepareDirectSurfaceLight(cache, gpu, transparentPass, physicalLight))
    {
      continue;
    }
    west_transparent_packet::Draw packetDraw(
        gpu.blockId, gpu.chunkCoord, gpu.batchIndex, transparentPass,
        shader->GetProgramID(), gpu.vbo, gpu.ebo, 0, 0, gpu.indexCountGl,
        store.BackendName(), gpu.renderLightBinding.get());
    if (!packetDraw.SafeForDraw())
    {
      packetDraw.Refuse();
      continue;
    }
    glDrawElements(GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT, nullptr);
    packetDraw.Finish();
    CaptureCpuBoundLight(gpu, cameraPos, physicalLight, std::nullopt);
    NoteSurfaceSubmit(2, gpu, physicalLight);
    noteFluidSingle(gpu, 4u);
    if (witnessTarget)
    {
      detail::CallingRenderThreadState().GpuCurrent.submitted = true;
      NoteM483DrawState(Host_.WorldReadModel, drawWitnessCamPos);
    }
    NoteGpuHotPathFallback();
    ++drawCmds;
  }
}

void UTerrainRenderPass::DrawGreedyDirectLoop(
    GreedyGpuPassCache &cache, IUMeshGpuStore &store, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, const std::map<size_t, UTextureCube> &textures,
    const BlockDefinitionCatalog *blockCatalog, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, bool physicalLight,
    bool regionalWeather, bool fluidTrace, bool fluidMarker,
    bool gpuDrawWitnessWindow, const glm::vec3 &drawWitnessCamPos,
    uint64_t &drawCmds, uint64_t &fluidDrawCalls, uint64_t &fluidDrawIndices)
{
  auto &shader = Host_.GreedyShader;
  for (size_t gpuIndex = 0; gpuIndex < cache.batches.size(); ++gpuIndex)
  {
    const GreedyGpuBatch &gpu = cache.batches[gpuIndex];
    if (regionalWeather)
    {
      ApplyGreedyChunkWeatherUniforms(shader, gpu.chunkCoord);
    }
    SetBlockAnimUniforms(shader, gpu.blockId, textures, blockCatalog);
    const bool cutoutOn = ShouldUseGreedyAlphaCutout(
        transparentPass, alphaCutout, gpu.AlphaCutout);
    shader->SetInt("uAlphaCutout", cutoutOn ? 1 : 0);
    shader->SetFloat(
        "uDebugFluidFragmentMarker",
        fluidMarker && Host_.WorldReadModel &&
                Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(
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
    if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
    {
      continue;
    }
    if (!physicalLight)
    {
      SetLightPreviewUniforms(
          shader, Host_.WorldInstance ? Host_.WorldReadModel : nullptr,
          gpu.chunkCoord);
    }
    glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    BindGreedyVertexAttributes(gpu.pooled ? gpu.vboByteOffset : 0);
    const bool witnessTarget =
        gpuDrawWitnessWindow && gpuIndex < cache.batches.size() &&
        IsM483DrawStateTarget(cache.batches[gpuIndex], gpuIndex,
                              drawWitnessCamPos);
    if (witnessTarget)
    {
      CaptureGpuOpaqueDrawState(cache, gpuIndex, 4, vp);
    }
    std::array<uint32_t, 4> observedWords{};
    auto *fieldWitness =
        full_transparent_field::Active ? &observedWords : nullptr;
    if (!PrepareDirectSurfaceLight(cache, gpu, transparentPass, physicalLight,
                                   fieldWitness))
    {
      continue;
    }
    west_wet_packet::Draw westWetDraw(
        gpu.blockId, gpu.chunkCoord, transparentPass, shader->GetProgramID(),
        vbo, ebo, gpu.pooled ? gpu.vboByteOffset : 0,
        gpu.pooled ? gpu.eboByteOffset : 0, gpu.indexCountGl,
        store.BackendName());
    west_transparent_packet::Draw packetDraw(
        gpu.blockId, gpu.chunkCoord, gpu.batchIndex, transparentPass,
        shader->GetProgramID(), vbo, ebo, gpu.pooled ? gpu.vboByteOffset : 0,
        gpu.pooled ? gpu.eboByteOffset : 0, gpu.indexCountGl,
        store.BackendName(), gpu.renderLightBinding.get());
    if (!packetDraw.SafeForDraw())
    {
      packetDraw.Refuse();
      continue;
    }
    glDrawElements(
        GL_TRIANGLES, gpu.indexCountGl, GL_UNSIGNED_INT,
        reinterpret_cast<void *>(gpu.pooled ? gpu.eboByteOffset : 0));
    packetDraw.Finish();
    westWetDraw.Finish();
    CaptureCpuBoundLight(gpu, cameraPos, physicalLight, std::nullopt);
    if (fieldWitness && Host_.WorldInstance)
    {
      RecordFullTransparentDraw(*Host_.WorldInstance, gpu, gpuIndex,
                                transparentPass, mode, observedWords,
                                shader->GetProgramID(), vbo, ebo,
                                store.BackendName(), vp, BoundLightProbe_);
    }
    NoteSurfaceSubmit(2, gpu, physicalLight);
    if (fluidTrace && Host_.WorldReadModel &&
        Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(gpu.blockId) ==
            BlockRenderStyle::Fluid)
    {
      ++fluidDrawCalls;
      fluidDrawIndices +=
          static_cast<uint64_t>(std::max(gpu.indexCountGl, 0));
      if (Host_.WorldInstance)
      {
        NoteFluidGpuDrawWitness(
            cache, gpu, cameraPos,
            Host_.WorldReadModel->GetStreamingFrameEpoch(), mode,
            detail::CallingRenderThreadState().FluidPassOrdinal, 5u, false);
      }
    }
    if (witnessTarget)
    {
      detail::CallingRenderThreadState().GpuCurrent.submitted = true;
      NoteM483DrawState(Host_.WorldReadModel, drawWitnessCamPos);
    }
    NoteGpuHotPathFallback();
    ++drawCmds;
  }
}

void UTerrainRenderPass::DrawGreedyGpuBatches(
    GreedyGpuPassCache &cache, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool alphaCutout,
    bool transparentPass, GreedyShaderMode mode, float shellAlphaThreshold)
{
  if (cache.batches.empty())
  {
    return;
  }
  if (!GreedyMeshVao_ && !InitGreedyMeshBuffers())
  {
    return;
  }
  if (!Host_.GreedyShader || !Host_.GreedyShader->IsValid())
  {
    return;
  }
  if (!west_transparent_guard::AllowProgramUse(
          Host_.GreedyShader->GetProgramID()))
  {
    return;
  }

  const ShaderPassSetup setup = BeginTerrainShaderPass(
      Host_.GreedyShader, vp, transparentPass ? alphaCutout : false,
      transparentPass, mode, shellAlphaThreshold,
      /*bindOpaqueDepthGuard=*/true, /*useSurfaceSectionLight=*/true);
  Host_.GreedyShader->SetBool("uUseSurfaceSectionLightDrawTable", false);
  glBindVertexArray(GreedyMeshVao_.Id());
  SectionLightDrawTable::DisableAttribute();

  if (setup.PhysicalLight && !setup.PhysicalLightBound)
  {
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    Host_.GreedyShader->Unuse();
    return;
  }

  IUMeshGpuStore &store = *RenderBackends_.Store;
  const bool useMdi = store.SupportsMultiDrawIndirect() &&
                      cache.usesVertexPool && cache.poolVbo != 0 &&
                      cache.poolEbo != 0;
  west_transparent_packet::Backend(transparentPass, store.BackendName(), useMdi);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  BindGreedySurfacePoint(
      *Host_.GreedyShader, vp,
      !useMdi && Host_.WorldInstance && RenderBackends_.Mesher &&
          std::strcmp(store.BackendName(), "cpu_staging") == 0 &&
          std::strcmp(RenderBackends_.Mesher->BackendName(), "cpu_greedy") == 0);
#endif

  const auto blockCatalog =
      Host_.WorldInstance && Host_.WorldReadModel
          ? Host_.WorldReadModel->GetBlockRegistry()
                .GetDefinitionsCatalogSnapshot()
          : std::shared_ptr<const BlockDefinitionCatalog>{};
  FrameRefreshedLight_.clear();
  FrameLightRows_.clear();
  FrameResidentLightRows_.clear();
  if (setup.PhysicalLight && useMdi && store.SupportsDrawLightRows() &&
      cache.batches.size() <= SectionLightDrawTable::MaxRows)
  {
    FrameLightRows_.resize(cache.batches.size());
    FrameResidentLightRows_.assign(cache.batches.size(), 0);
    for (size_t n = 0; n < cache.batches.size(); ++n)
    {
      const auto &binding = cache.batches[n].renderLightBinding;
      if (RefreshSurfaceLight(binding) &&
          SectionLightOwner_->IsResident(binding))
      {
        FrameLightRows_[n] = binding->ShaderWords();
        FrameResidentLightRows_[n] = 1;
      }
    }
  }

  uint64_t drawCmds = 0;
  uint64_t fluidDrawCalls = 0;
  uint64_t fluidDrawIndices = 0;
  const bool fluidTrace = transparentPass &&
                          FluidRenderTraceEnabled(setup.CameraPos) &&
                          Host_.WorldInstance != nullptr;
  const bool fluidMarker = transparentPass &&
                           mode == GreedyShaderMode::TransparentColor &&
                           DebugFluidFragmentMarkerEnabled(setup.CameraPos) &&
                           Host_.WorldInstance != nullptr;
  const bool regionalWeather =
      !setup.RegionalWeatherMapBound && Host_.WorldInstance &&
      Host_.WorldReadModel && Host_.WorldReadModel->HasRegionalWeather();
  const bool genericDrawWindow =
      !transparentPass && mode == GreedyShaderMode::TransparentColor &&
      detail::CallingRenderThreadState().CaptureGpu &&
      Host_.WorldInstance != nullptr;
  glm::vec3 drawWitnessCamPos(0.0f);
  bool gpuDrawWitnessWindow = !transparentPass &&
                              mode == GreedyShaderMode::TransparentColor &&
                              PixelProbeGpuRangeWitnessEnabled();
  if (gpuDrawWitnessWindow && Host_.WorldInstance && Host_.WorldReadModel)
  {
    if (auto camera = Host_.WorldReadModel->GetCurrentUserCamera())
    {
      drawWitnessCamPos = camera->GetRenderPosition();
      const glm::vec3 delta =
          drawWitnessCamPos - glm::vec3(-2693.6f, 70.0f, 55.9646f);
      gpuDrawWitnessWindow = glm::dot(delta, delta) <= 64.0f;
    }
    else
    {
      gpuDrawWitnessWindow = false;
    }
  }
  else
  {
    gpuDrawWitnessWindow = false;
  }

  bool lightDrawTableBound = false;
  if (useMdi)
  {
    DrawGreedyMdiLoop(cache, store, vp, setup.CameraPos, textures,
                      blockCatalog.get(), alphaCutout, transparentPass, mode,
                      setup.PhysicalLight, regionalWeather, fluidTrace,
                      fluidMarker, genericDrawWindow, gpuDrawWitnessWindow,
                      drawWitnessCamPos, lightDrawTableBound, drawCmds,
                      fluidDrawCalls, fluidDrawIndices);
  }
  else
  {
    DrawGreedyDirectLoop(cache, store, vp, setup.CameraPos, textures,
                         blockCatalog.get(), alphaCutout, transparentPass, mode,
                         setup.PhysicalLight, regionalWeather, fluidTrace,
                         fluidMarker, gpuDrawWitnessWindow, drawWitnessCamPos,
                         drawCmds, fluidDrawCalls, fluidDrawIndices);
  }

  if (cache.usesVertexPool)
  {
    cache.VertexPool.SignalDrawComplete();
  }
  if (lightDrawTableBound)
  {
    cache.LightDrawTable.SignalDrawComplete();
  }
  SectionLightDrawTable::DisableAttribute();

  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    auto &phys =
        Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
    phys.GpuDrawCmds += drawCmds;
    if (fluidTrace)
    {
      phys.FluidDrawCallN += fluidDrawCalls;
      phys.FluidSubmittedIndexCapacityN += fluidDrawIndices;
      if (mode == GreedyShaderMode::ShellDepthPrepass)
      {
        phys.FluidShellDepthCallN += fluidDrawCalls;
      }
      else if (mode == GreedyShaderMode::TransparentColor)
      {
        phys.FluidColorPassCallN += fluidDrawCalls;
      }
    }
    phys.GpuCullMs = Host_.WorldReadModel->TryGetMeshService()
                         ? Host_.WorldReadModel->TryGetMeshService()
                               ->GetLastGpuCullMs()
                         : 0.0;
  }

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  if (setup.OpaqueDepthGuard)
  {
    glActiveTexture(GL_TEXTURE0);
  }
  Host_.GreedyShader->Unuse();
}

void UTerrainRenderPass::WarmupGreedyGpuFromWorld(
    const std::map<size_t, UTextureCube> &textures, size_t &cachedInstanceCount,
    uint64_t &cachedMeshRevision, bool &blockBatchesValid)
{
  if (!Host_.WorldInstance || !Host_.WorldReadModel)
  {
    return;
  }
  auto camera = Host_.WorldReadModel->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }
  UWorldMeshService *meshService = Host_.WorldReadModel->TryGetMeshService();
  if (!meshService)
  {
    return;
  }
  const UWorldMeshService::GreedyDrawSnapshot draw =
      meshService->PrepareGreedyDraw(
          Host_.WorldReadModel->GetBlockWorldMutable(),
          Host_.WorldReadModel->GetBlockRegistryMutable(), camera);
  auto filterReady = [&](const std::vector<GreedyBatchRef> &in)
  {
    std::unordered_map<int64_t, bool> readyCache;
    std::vector<GreedyBatchRef> out;
    out.reserve(in.size());
    for (const GreedyBatchRef &ref : in)
    {
      const int64_t key =
          (static_cast<int64_t>(ref.chunkCoord.x) << 42) ^
          ((static_cast<int64_t>(ref.chunkCoord.y) & 0x3ffll) << 32) ^
          (static_cast<int64_t>(ref.chunkCoord.z) & 0xffffffffll);
      auto it = readyCache.find(key);
      bool ready = false;
      if (it != readyCache.end())
      {
        ready = it->second;
      }
      else
      {
        ready = Host_.WorldReadModel->IsChunkSliceRenderReady(ref.chunkCoord);
        readyCache.emplace(key, ready);
      }
      if (ready)
      {
        out.push_back(ref);
      }
    }
    return out;
  };
  const std::vector<GreedyBatchRef> filteredOpaque =
      filterReady(draw.opaqueCutoutRefs);
  const std::vector<GreedyBatchRef> filteredTransparent =
      filterReady(draw.transparentRefs);
  const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();

  DrawGreedyOpaqueBatches(draw.cache, filteredOpaque, vp,
                          camera->GetRenderPosition(), textures,
                          draw.meshRevision, draw.cullRevision);
  DrawCrossInstancedBatches(draw.crossBatches, vp, textures, draw.meshRevision,
                            draw.cullRevision);

  GreedyTransparentDrawContext tctx{draw.cache,
                                    filteredTransparent,
                                    vp,
                                    draw.meshRevision,
                                    draw.cullRevision,
                                    camera->GetRenderPosition(),
                                    Host_.WorldReadModel->GetBlockRegistry(),
                                    textures};
  PrepareTransparent(tctx);

  cachedInstanceCount = filteredOpaque.size();
  cachedMeshRevision = draw.meshRevision;
  blockBatchesValid = true;
}

void UTerrainRenderPass::DrawCrossInstancedBatches(
    const std::vector<CrossInstanceBatch> &batches, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
    uint64_t cullRevision)
{
  if (batches.empty())
  {
    CrossGpuBackend_.DestroyPass(CrossGpuPass_);
    return;
  }
  if (!Host_.CrossInstancedShader || !Host_.CrossInstancedShader->IsValid() ||
      !Host_.WorldReadModel)
  {
    return;
  }

  auto &renderReadyCache = FrameCrossReadyCache_;
  renderReadyCache.clear();
  auto isSliceReady = [&](glm::ivec3 chunk) -> bool
  {
    const auto it = renderReadyCache.find(chunk);
    if (it != renderReadyCache.end())
    {
      return it->second;
    }
    const bool ready = Host_.WorldReadModel->IsChunkSliceRenderReady(chunk);
    renderReadyCache.emplace(chunk, ready);
    return ready;
  };
  auto &instanceSelection = FrameCrossSelection_;
  instanceSelection.clear();
  size_t totalInstances = 0;
  for (const CrossInstanceBatch &batch : batches)
  {
    totalInstances += batch.instances.size();
  }
  instanceSelection.reserve(totalInstances);
  bool anyReady = false;
  for (const CrossInstanceBatch &batch : batches)
  {
    size_t covered = 0;
    for (const CrossLightRange &range : batch.lightRanges)
    {
      if (range.first > covered)
      {
        const size_t gapEnd = std::min(range.first, batch.instances.size());
        for (size_t n = covered; n < gapEnd; ++n)
        {
          const auto &inst = batch.instances[n];
          const glm::ivec3 chunk = UChunkManager::WorldToChunk(
              glm::ivec3(static_cast<int>(std::floor(inst.center.x)),
                         static_cast<int>(std::floor(inst.center.y)),
                         static_cast<int>(std::floor(inst.center.z))));
          const bool ready = isSliceReady(chunk);
          anyReady = anyReady || ready;
          instanceSelection.push_back(ready ? 1 : 0);
        }
        covered = gapEnd;
      }
      const size_t rangeEnd =
          std::min(range.first + range.count, batch.instances.size());
      if (rangeEnd <= covered)
      {
        continue;
      }
      const size_t span = rangeEnd - covered;
      if (range.binding)
      {
        const bool ready = isSliceReady(range.binding->GeometryInputs().coord);
        anyReady = anyReady || ready;
        instanceSelection.insert(instanceSelection.end(), span, ready ? 1 : 0);
      }
      else
      {
        for (size_t n = covered; n < rangeEnd; ++n)
        {
          const auto &inst = batch.instances[n];
          const glm::ivec3 chunk = UChunkManager::WorldToChunk(
              glm::ivec3(static_cast<int>(std::floor(inst.center.x)),
                         static_cast<int>(std::floor(inst.center.y)),
                         static_cast<int>(std::floor(inst.center.z))));
          const bool ready = isSliceReady(chunk);
          anyReady = anyReady || ready;
          instanceSelection.push_back(ready ? 1 : 0);
        }
      }
      covered = rangeEnd;
    }
    for (size_t n = covered; n < batch.instances.size(); ++n)
    {
      const auto &inst = batch.instances[n];
      const glm::ivec3 chunk = UChunkManager::WorldToChunk(
          glm::ivec3(static_cast<int>(std::floor(inst.center.x)),
                     static_cast<int>(std::floor(inst.center.y)),
                     static_cast<int>(std::floor(inst.center.z))));
      const bool ready = isSliceReady(chunk);
      anyReady = anyReady || ready;
      instanceSelection.push_back(ready ? 1 : 0);
    }
  }
  if (!anyReady)
  {
    CrossGpuBackend_.DestroyPass(CrossGpuPass_);
    return;
  }
  const auto blockCatalog = Host_.WorldReadModel->GetBlockRegistry()
                                .GetDefinitionsCatalogSnapshot();
  const bool canReuseCrossPass =
      (CrossGpuPass_.meshRevision || CrossGpuPass_.cullRevision ||
       !CrossGpuPass_.batches.empty()) &&
      CrossGpuPass_.meshRevision == meshRevision &&
      CrossGpuPass_.cullRevision == cullRevision &&
      instanceSelection == CrossGpuPass_.instanceSelection;
  if (!canReuseCrossPass)
  {
    auto &filteredBatches = FrameCrossFilteredBatches_;
    filteredBatches.clear();
    if (filteredBatches.capacity() < batches.size())
    {
      filteredBatches.reserve(batches.size());
    }
    size_t selOffset = 0;
    for (const CrossInstanceBatch &batch : batches)
    {
      CrossInstanceBatch fb;
      fb.blockId = batch.blockId;
      fb.shape = batch.shape;
      if (const BlockDefinition *definition =
              FindCatalogDefinition(blockCatalog.get(), batch.blockId))
      {
        fb.shape = definition->Render.DecorShape;
      }
      fb.instances.reserve(batch.instances.size());
      fb.lightRanges.reserve(batch.lightRanges.size());
      size_t covered = 0;
      for (const CrossLightRange &range : batch.lightRanges)
      {
        if (range.first > covered)
        {
          const size_t gapEnd = std::min(range.first, batch.instances.size());
          for (size_t n = covered; n < gapEnd; ++n)
          {
            if (instanceSelection[selOffset + n])
            {
              AppendCrossInstance(fb, batch.instances[n], nullptr);
            }
          }
          covered = gapEnd;
        }
        const size_t rangeEnd =
            std::min(range.first + range.count, batch.instances.size());
        if (rangeEnd <= covered)
        {
          continue;
        }
        if (range.binding)
        {
          if (instanceSelection[selOffset + covered])
          {
            const size_t dstFirst = fb.instances.size();
            const size_t span = rangeEnd - covered;
            fb.instances.insert(fb.instances.end(),
                                batch.instances.begin() +
                                    static_cast<std::ptrdiff_t>(covered),
                                batch.instances.begin() +
                                    static_cast<std::ptrdiff_t>(rangeEnd));
            if (!fb.lightRanges.empty() &&
                fb.lightRanges.back().binding == range.binding &&
                fb.lightRanges.back().first + fb.lightRanges.back().count ==
                    dstFirst)
            {
              fb.lightRanges.back().count += span;
            }
            else
            {
              fb.lightRanges.push_back({dstFirst, span, range.binding});
            }
          }
        }
        else
        {
          for (size_t n = covered; n < rangeEnd; ++n)
          {
            if (instanceSelection[selOffset + n])
            {
              AppendCrossInstance(fb, batch.instances[n], nullptr);
            }
          }
        }
        covered = rangeEnd;
      }
      for (size_t n = covered; n < batch.instances.size(); ++n)
      {
        if (instanceSelection[selOffset + n])
        {
          AppendCrossInstance(fb, batch.instances[n], nullptr);
        }
      }
      selOffset += batch.instances.size();
      if (!fb.instances.empty())
      {
        filteredBatches.push_back(std::move(fb));
      }
    }
    if (filteredBatches.empty())
    {
      CrossGpuBackend_.DestroyPass(CrossGpuPass_);
      return;
    }
    if (!CrossGpuBackend_.RefreshPass(CrossGpuPass_, filteredBatches,
                                      meshRevision, cullRevision, meshRevision,
                                      cullRevision, instanceSelection))
    {
      return;
    }
  }
  if (Host_.WorldInstance)
  {
    Host_.WorldReadModel->GetTelemetrySink()
        ->GetRenderFrameTelemetrySink()
        .CrossBatchCount = CrossGpuPass_.batches.size();
  }
  if (CrossGpuPass_.batches.empty())
  {
    return;
  }

  if (Host_.WorldInstance && Host_.WorldReadModel->IsPhysicalLightingEnabled() &&
      SectionLightOwner_)
  {
    FrameRefreshedLight_.clear();
    for (const CrossGpuBatch &gpu : CrossGpuPass_.batches)
    {
      for (const auto &range : gpu.lightRanges)
      {
        (void)RefreshSurfaceLight(range.binding);
      }
    }
  }

  const UGlStateScope cullGuard(static_cast<GlStateMask>(GlStateBit::CullFace));
  glDisable(GL_CULL_FACE);

  const ShaderPassSetup setup = BeginTerrainShaderPass(
      Host_.CrossInstancedShader, vp, /*alphaCutout=*/true,
      /*transparentPass=*/false, GreedyShaderMode::TransparentColor, 0.0f,
      /*bindOpaqueDepthGuard=*/false, /*useSurfaceSectionLight=*/false);
  const GLint lightHandleLoc =
      setup.PhysicalLight && setup.PhysicalLightBound
          ? Host_.CrossInstancedShader->GetUniformLocation("uSectionLightHandle")
          : -1;

  for (const CrossGpuBatch &gpu : CrossGpuPass_.batches)
  {
    if (gpu.instanceCount == 0 || gpu.instanceVbo == 0 || gpu.vao == 0)
    {
      continue;
    }
    const auto texIt = textures.find(static_cast<size_t>(gpu.blockId));
    if (texIt == textures.end() || texIt->second.GetTextureId() == 0)
    {
      continue;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texIt->second.GetTextureId());
    SetBlockAnimUniforms(Host_.CrossInstancedShader, gpu.blockId, textures,
                         blockCatalog.get());
    Host_.CrossInstancedShader->SetInt("uDecorShape",
                                       static_cast<int>(gpu.shape));
    if (setup.PhysicalLight)
    {
      if (!setup.PhysicalLightBound || !SectionLightOwner_)
      {
        continue;
      }
      bool allUploadedWordsMatch =
          !gpu.lightRanges.empty() &&
          gpu.uploadedLightWords.size() == gpu.lightRanges.size();
      size_t expectedOffset = 0;
      if (allUploadedWordsMatch)
      {
        for (size_t idx = 0; idx < gpu.lightRanges.size(); ++idx)
        {
          const auto &range = gpu.lightRanges[idx];
          if (range.first != expectedOffset || !range.binding ||
              !range.binding->IsLive())
          {
            allUploadedWordsMatch = false;
            break;
          }
          const auto words = SectionLightOwner_->PrepareDraw(range.binding);
          if (!words || *words != gpu.uploadedLightWords[idx])
          {
            allUploadedWordsMatch = false;
            break;
          }
          expectedOffset += range.count;
        }
        if (expectedOffset != gpu.instanceCount)
        {
          allUploadedWordsMatch = false;
        }
      }
      if (allUploadedWordsMatch)
      {
        Host_.CrossInstancedShader->SetBool("uOverrideSectionLightHandle",
                                            false);
        if (CrossGpuBackend_.DrawRange(gpu, 0, gpu.instanceCount) &&
            ++CrossPhysicalDrawCount_ == 1)
        {
          const auto &firstRange = gpu.lightRanges.front();
          const auto coord = firstRange.binding->GeometryInputs().coord;
          CubatariumLogInfo(
              "SectionLightCross",
              "first_physical_draw coord=(" + std::to_string(coord.x) + "," +
                  std::to_string(coord.y) + "," + std::to_string(coord.z) +
                  ") count=" + std::to_string(gpu.instanceCount) +
                  " revision=" +
                  std::to_string(
                      firstRange.binding->LightSnapshot().FieldRevision()));
        }
        continue;
      }
      Host_.CrossInstancedShader->SetBool("uOverrideSectionLightHandle", true);
      for (const auto &range : gpu.lightRanges)
      {
        if (!range.binding || !range.binding->IsLive())
        {
          continue;
        }
        const auto words = SectionLightOwner_->PrepareDraw(range.binding);
        if (!words)
        {
          continue;
        }
        if (lightHandleLoc >= 0)
        {
          glUniform4uiv(lightHandleLoc, 1, words->data());
        }
        if (CrossGpuBackend_.DrawRange(gpu, range.first, range.count) &&
            ++CrossPhysicalDrawCount_ == 1)
        {
          const auto coord = range.binding->GeometryInputs().coord;
          CubatariumLogInfo(
              "SectionLightCross",
              "first_physical_draw coord=(" + std::to_string(coord.x) + "," +
                  std::to_string(coord.y) + "," + std::to_string(coord.z) +
                  ") count=" + std::to_string(range.count) + " revision=" +
                  std::to_string(
                      range.binding->LightSnapshot().FieldRevision()));
        }
      }
    }
    else
    {
      CrossGpuBackend_.DrawRange(gpu, 0, gpu.instanceCount);
    }
  }
  glBindVertexArray(0);
  Host_.CrossInstancedShader->Unuse();
}

bool UTerrainRenderPass::ApplyOpaqueMdiCompactCull(
    UMdiVertexPoolStore &mdi, const UChunkMeshCache &cache, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, uint64_t meshRevision, uint64_t cullRevision,
    bool drawSetStable)
{
  const Frustum frustum = Frustum::FromViewProjection(vp);
  const float maxCullDistance = cache.MaxCullDistance();
  const bool horizontalCull = cache.UseHorizontalCullDistance();

  mdi.SetCullStatsReadbackEnabled(false);
  float moveSpd = 0.0f;
  bool focusMissing = false;
  bool vbEdge = false;
  int missHoriz = 0;
  int vbFocusN = 0;
  int vbStalledN = 0;
  int vbNoTicketN = 0;
  glm::ivec2 focusXZ(0);
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    const auto &pt = Host_.WorldReadModel->GetPhysicsTelemetry();
    moveSpd = pt.MovementSpeed;
    focusMissing = pt.FocusMissingMesh != 0;
    missHoriz = pt.MissHoriz;
    vbFocusN = pt.VisibleBlackFocusN;
    vbStalledN = pt.VisibleBlackStalledN;
    vbNoTicketN = pt.VisibleBlackNoTicketN;
    if (CachedOpaqueCullVbValid_ && vbFocusN != CachedOpaqueCullVbFocusN_)
    {
      ++CachedOpaqueCullVbDeltaStreak_;
    }
    else if (CachedOpaqueCullVbValid_)
    {
      CachedOpaqueCullVbDeltaStreak_ = 0;
    }
    vbEdge = OpaqueCullVbEdgeBlocks(
        vbFocusN, CachedOpaqueCullVbFocusN_, vbStalledN,
        CachedOpaqueCullVbStalledN_, vbNoTicketN, missHoriz,
        CachedOpaqueCullVbValid_, CachedOpaqueCullVbDeltaStreak_);
    focusXZ = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
  }
  CachedOpaqueCullVbFocusN_ = vbFocusN;
  CachedOpaqueCullVbStalledN_ = vbStalledN;
  CachedOpaqueCullVbValid_ = Host_.WorldInstance != nullptr;
  const uint64_t opaqueCmdOn = CachedOpaqueCmdOnValid_ ? CachedOpaqueCmdOn_ : 0;
  const uint64_t opaqueCmdOnPrev =
      CachedOpaqueCmdOnValid_ ? CachedOpaqueCmdOnPrev_ : 1;
  const bool focusUnchanged =
      CachedOpaqueCullFocusValid_ && focusXZ == CachedOpaqueCullFocusXZ_;
  const CullInputKey opaqueCullKey = MakeCullInputKey(
      CullPassId::OpaqueGpuCompact, meshRevision, cullRevision, cameraPos, vp,
      maxCullDistance, horizontalCull, GreedyGpuOpaque_.GpuCompactActive);
  const bool lightCruiseSkip =
      focusUnchanged &&
      ShouldSkipOpaqueCullLightCruise(
          drawSetStable, CachedOpaqueCullInputKey_, opaqueCullKey,
          GreedyGpuOpaque_.IndirectCullReady, GreedyGpuOpaque_.GpuCompactActive,
          moveSpd, focusMissing, vbEdge, missHoriz);
  const uint32_t cullParity = OpaqueCullFrameParity_++;
  const bool compactReuse = ShouldReuseOpaqueCullCompact(
      drawSetStable, CachedOpaqueCullInputKey_, opaqueCullKey,
      GreedyGpuOpaque_.GpuCompactActive, focusUnchanged, focusMissing, vbEdge,
      opaqueCmdOn, opaqueCmdOnPrev, cullParity, missHoriz);
  const bool stableSkip = ShouldSkipOpaqueCullStable(
      drawSetStable, CachedOpaqueCullInputKey_, opaqueCullKey,
      GreedyGpuOpaque_.IndirectCullReady, GreedyGpuOpaque_.GpuCompactActive,
      focusMissing, vbEdge, missHoriz);
  const bool doSkip =
      stableSkip || lightCruiseSkip || compactReuse ||
      ShouldDeferOpaqueCompactCullForDeadline(
          UFrameDeadline::Get().RemainingMs(), GreedyGpuOpaque_.GpuCompactActive,
          focusMissing, vbEdge,
          CullInputKeyAllowsCacheReuse(CachedOpaqueCullInputKey_, opaqueCullKey),
          missHoriz);
  if (!doSkip)
  {
    const bool forceAabbProbe =
        OpaqueCullUnderfeetMissBlocks(focusMissing, missHoriz) || vbEdge;
    const int aabbProbePeriod = (moveSpd > 1.5f && !forceAabbProbe) ? 10 : 3;
    const bool ok = mdi.ApplyGpuCompactCull(
        GreedyGpuOpaque_, frustum, cameraPos, maxCullDistance, horizontalCull,
        aabbProbePeriod, forceAabbProbe);
    if (!ok && Host_.WorldInstance && Host_.WorldReadModel)
    {
      Host_.WorldReadModel->GetTelemetrySink()
          ->GetRenderFrameTelemetrySink()
          .GpuCompactFailOpenN++;
    }
    CachedOpaqueCullInputKey_ = opaqueCullKey;
    CachedOpaqueCullInputKey_.resultValid = GreedyGpuOpaque_.GpuCompactActive;
    CachedOpaqueCullFocusXZ_ = focusXZ;
    CachedOpaqueCullFocusValid_ = true;
    const uint64_t cmdOn = mdi.LastCullOpaqueOn();
    CachedOpaqueCmdOnPrev_ =
        CachedOpaqueCmdOnValid_ ? CachedOpaqueCmdOn_ : cmdOn;
    CachedOpaqueCmdTotal_ = mdi.LastCullOpaqueTotal();
    CachedOpaqueAabbWouldOn_ = mdi.LastCpuAabbWouldOn();
    CachedOpaqueCmdOn_ = cmdOn;
    CachedOpaqueCmdOnValid_ = true;
    return true;
  }
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    Host_.WorldReadModel->GetTelemetrySink()
        ->GetRenderFrameTelemetrySink()
        .OpaqueCullSkippedN++;
  }
  return false;
}

void UTerrainRenderPass::RecordOpaquePoolAndCullTelemetry(
    UMdiVertexPoolStore *mdi, const glm::vec3 &cameraPos,
    bool opaqueCullSubmitted)
{
  if (!Host_.WorldInstance || !Host_.WorldReadModel)
  {
    return;
  }
  const size_t used = GreedyGpuOpaque_.VertexPool.UsedBytes() +
                      GreedyGpuCutout_.VertexPool.UsedBytes() +
                      GreedyGpuTransparent_.VertexPool.UsedBytes();
  const size_t cap = GreedyGpuOpaque_.VertexPool.CapacityBytes() +
                     GreedyGpuCutout_.VertexPool.CapacityBytes() +
                     GreedyGpuTransparent_.VertexPool.CapacityBytes();
  auto &phys =
      Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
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
      GreedyGpuOpaque_.VertexPool.ConsumeUnsyncUploads() +
      GreedyGpuCutout_.VertexPool.ConsumeUnsyncUploads() +
      GreedyGpuTransparent_.VertexPool.ConsumeUnsyncUploads();
  phys.PoolFenceWaitMs = GreedyGpuOpaque_.VertexPool.ConsumeFenceWaitMs() +
                         GreedyGpuCutout_.VertexPool.ConsumeFenceWaitMs() +
                         GreedyGpuTransparent_.VertexPool.ConsumeFenceWaitMs();
  phys.PoolRetiredReclaimedN =
      GreedyGpuOpaque_.VertexPool.ConsumeRetiredReclaimedN() +
      GreedyGpuCutout_.VertexPool.ConsumeRetiredReclaimedN() +
      GreedyGpuTransparent_.VertexPool.ConsumeRetiredReclaimedN();
  phys.PoolFenceTimeoutN =
      GreedyGpuOpaque_.VertexPool.ConsumeFenceTimeoutN() +
      GreedyGpuCutout_.VertexPool.ConsumeFenceTimeoutN() +
      GreedyGpuTransparent_.VertexPool.ConsumeFenceTimeoutN();
  phys.PoolReserveBumpN =
      GreedyGpuOpaque_.VertexPool.ConsumeReserveBumpN() +
      GreedyGpuCutout_.VertexPool.ConsumeReserveBumpN() +
      GreedyGpuTransparent_.VertexPool.ConsumeReserveBumpN();
  phys.PublicationIncompleteMaterialN = ConsumePublicationIncompleteMaterialN();
  phys.PublicationOomRetainN = ConsumePublicationOomRetainN();
  phys.PublicationMaterialBlockIdFlipN =
      static_cast<int>(ConsumePublicationMaterialBlockIdFlipN());
  phys.PublicationOverloadRetainN =
      phys.PublicationIncompleteMaterialN + phys.PublicationOomRetainN;
  phys.PubVerChangedWithoutFreshN = ConsumePubVerChangedWithoutFreshN();
  phys.PassMeshRevLagMax = ConsumePassMeshRevLagMax();
  phys.CullStatsSyncReadN = ConsumeCullStatsSyncReadN();
  phys.PoolRetiredPendingN = static_cast<int>(
      GreedyGpuOpaque_.VertexPool.RetiredSlotCount() +
      GreedyGpuOpaque_.VertexPool.PendingRetireCount() +
      GreedyGpuCutout_.VertexPool.RetiredSlotCount() +
      GreedyGpuCutout_.VertexPool.PendingRetireCount() +
      GreedyGpuTransparent_.VertexPool.RetiredSlotCount() +
      GreedyGpuTransparent_.VertexPool.PendingRetireCount());
  phys.PoolFreeSlotN =
      static_cast<int>(GreedyGpuOpaque_.VertexPool.FreeSlotCount() +
                       GreedyGpuCutout_.VertexPool.FreeSlotCount() +
                       GreedyGpuTransparent_.VertexPool.FreeSlotCount());
  if (mdi)
  {
    phys.OpaqueCmdTotal = CachedOpaqueCmdOnValid_ ? CachedOpaqueCmdTotal_ : 0;
    phys.OpaqueCmdOn = CachedOpaqueCmdOnValid_ ? CachedOpaqueCmdOn_ : 0;
    phys.CpuAabbWouldOn =
        CachedOpaqueCmdOnValid_ ? CachedOpaqueAabbWouldOn_ : 0;
    phys.ChunkMeshedCulled0 = phys.OpaqueCmdTotal > phys.OpaqueCmdOn
                                  ? phys.OpaqueCmdTotal - phys.OpaqueCmdOn
                                  : 0;
    if (phys.ChunkMeshedCulled0 > 0)
    {
      const glm::ivec3 fc = UChunkManager::WorldToChunk(
          glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                     static_cast<int>(std::floor(cameraPos.y)),
                     static_cast<int>(std::floor(cameraPos.z))));
      UJobStageTrace::NoteCullDecision(fc.x, fc.y, fc.z, 1);
    }
    phys.GpuCullIndirect = 1.0;
  }
  if (mdi && opaqueCullSubmitted)
  {
    phys.CullSubmitCpuMs = mdi->LastCullSubmitCpuMs();
    phys.OpaqueMdiCullTotalMs = mdi->LastCullTotalMs();
    phys.OpaqueMdiCullAabbProbeCpuMs = mdi->LastCullAabbProbeCpuMs();
    phys.OpaqueMdiCullFallbackCpuMs = mdi->LastCullFallbackCpuMs();
    phys.OpaqueMdiCullSetupCpuMs = mdi->LastCullSetupCpuMs();
    phys.OpaqueMdiCullQueryPollCpuMs = mdi->LastCullQueryPollCpuMs();
    phys.OpaqueMdiCullPostSubmitCpuMs = mdi->LastCullPostSubmitCpuMs();
    phys.OpaqueMdiCullStatsPollCpuMs = mdi->LastCullStatsPollCpuMs();
    phys.OpaqueMdiCullStatsFencePollCpuMs = mdi->LastCullStatsFencePollCpuMs();
    phys.OpaqueMdiCullStatsBufferReadCpuMs =
        mdi->LastCullStatsBufferReadCpuMs();
    phys.OpaqueMdiCullStatsArmCpuMs = mdi->LastCullStatsArmCpuMs();
    phys.OpaqueMdiCullBatchStateCpuMs = mdi->LastCullBatchStateCpuMs();
    phys.OpaqueMdiCullPostSubmitOtherCpuMs =
        mdi->LastCullPostSubmitOtherCpuMs();
    const double attributed =
        phys.OpaqueMdiCullAabbProbeCpuMs + phys.OpaqueMdiCullFallbackCpuMs +
        phys.OpaqueMdiCullSetupCpuMs + phys.OpaqueMdiCullQueryPollCpuMs +
        phys.CullSubmitCpuMs + phys.OpaqueMdiCullPostSubmitCpuMs;
    phys.OpaqueMdiCullUnattributedCpuMs =
        (std::max)(0.0, phys.OpaqueMdiCullTotalMs - attributed);
    if (mdi->CullGpuTimingAvailable())
    {
      phys.CullGpuExecMs = mdi->LastCullGpuExecMs();
    }
  }
}

void UTerrainRenderPass::RecordOpaqueBackendTelemetry(double packedMs,
                                                      size_t packedDrawn)
{
  if (!Host_.WorldInstance || !Host_.WorldReadModel)
  {
    return;
  }
  auto &phys =
      Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
  phys.SceneOpaquePackedMs = packedMs;
  phys.OpaqueGpuPackedN = static_cast<uint64_t>(packedDrawn);
  phys.OpaqueDrawN = phys.OpaqueCmdOn + phys.OpaqueGpuPackedN;
  if (RenderBackends_.Mesher)
  {
    phys.BackendMesher = RenderBackends_.Mesher->BackendName();
  }
  if (RenderBackends_.Store)
  {
    phys.BackendStore = RenderBackends_.Store->BackendName();
  }
  if (RenderBackends_.Cull)
  {
    phys.BackendCull = RenderBackends_.Cull->BackendName();
  }
  if (Host_.FluidProvider)
  {
    phys.BackendFluid = Host_.FluidProvider->BackendName();
    phys.GpuFluidScanOn = PreferGpuFluidColumnScan() ? 1.0 : 0.0;
  }
  const bool fullLight = Host_.WorldReadModel->IsPhysicalLightingEnabled();
  phys.BackendLightingMode =
      !fullLight
          ? "flat"
          : ((phys.BackendMesher.find("gpu_") != std::string::npos ||
              phys.BackendMesher.find("android_gpu") == 0)
                 ? "gpu_full"
                 : "full");
  const RenderBackendCaps &caps = GetActiveRenderBackendCaps();
  phys.CapsHasCompute = caps.HasCompute ? 1.0 : 0.0;
  phys.CapsHasSsbo = caps.HasSsbo ? 1.0 : 0.0;
  phys.CapsProbeCompleted = caps.ProbeCompleted ? 1.0 : 0.0;
  phys.AndroidGpuUserPref =
      (Host_.Render && Host_.Render->AndroidGpuEnabled) ? 1.0 : 0.0;
  phys.AndroidGpuEffective = caps.AllowAndroidGpu ? 1.0 : 0.0;
  phys.AndroidGpuDenyReason = caps.AndroidGpuDenyReason;
  phys.GlVersion = caps.GlVersion;
  phys.GlRenderer = caps.GlRenderer;
}

void UTerrainRenderPass::DrawGreedyOpaqueBatches(
    const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaqueCutoutRefs, const glm::mat4 &vp,
    const glm::vec3 &cameraPos, const std::map<size_t, UTextureCube> &textures,
    uint64_t meshRevision, uint64_t cullRevision)
{
  if (Host_.OpaquePackedTrace)
  {
    Host_.OpaquePackedTrace->clear();
  }
  IUMeshGpuStore &store = *RenderBackends_.Store;
  const bool mdiIndirectCull = store.SupportsMultiDrawIndirect();
  const std::vector<GreedyBatchRef> &uploadRefs = opaqueCutoutRefs;

  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    const glm::ivec3 focusBlock =
        Host_.WorldReadModel->GetPreferredLoadFocusBlock();
    const glm::ivec3 focusChunk = UChunkManager::WorldToChunk(focusBlock);
    bool underfeetInDraw = false;
    for (const GreedyBatchRef &ref : uploadRefs)
    {
      if (ref.chunkCoord.x == focusChunk.x && ref.chunkCoord.z == focusChunk.z)
      {
        underfeetInDraw = true;
        break;
      }
    }
    if (auto *sink = Host_.WorldReadModel->GetTelemetrySink())
    {
      sink->RecordUnderfeetOpaquePresent(underfeetInDraw);
    }
  }

  auto &opaqueDraw = FrameOpaqueDrawRefs_;
  const uint64_t rawFp = OpaqueDrawFingerprint(uploadRefs);
  const uint64_t contentEpoch = cache.GetGreedyCacheContentEpoch();
  const bool rawStable =
      CachedOpaqueRawValid_ && rawFp == CachedOpaqueRawFingerprint_ &&
      meshRevision == CachedOpaqueMeshRevision_ &&
      cullRevision == CachedOpaqueCullRevision_ &&
      contentEpoch == CachedOpaqueContentEpoch_;
  bool hasCutout = false;
  bool drawSetStable = false;
  constexpr uint64_t kBlockIdSortRev = 1;
  auto byBlockId = [](const GreedyBatchRef &ra, const GreedyBatchRef &rb)
  { return ra.blockId < rb.blockId; };
  if (rawStable)
  {
    opaqueDraw = CachedOpaqueSortedRefs_;
    hasCutout = CachedOpaqueHasCutout_;
    drawSetStable = !opaqueDraw.empty();
  }
  else
  {
    auto &solid = FrameSolidRefs_;
    auto &cutout = FrameCutoutRefs_;
    solid.clear();
    cutout.clear();
    if (solid.capacity() < uploadRefs.size())
    {
      solid.reserve(uploadRefs.size());
    }
    if (cutout.capacity() < uploadRefs.size())
    {
      cutout.reserve(uploadRefs.size());
    }
    for (const GreedyBatchRef &ref : uploadRefs)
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
    hasCutout = !cutout.empty();
    opaqueDraw.clear();
    if (opaqueDraw.capacity() < solid.size() + cutout.size())
    {
      opaqueDraw.reserve(solid.size() + cutout.size());
    }
    opaqueDraw.insert(opaqueDraw.end(), solid.begin(), solid.end());
    opaqueDraw.insert(opaqueDraw.end(), cutout.begin(), cutout.end());
    if (!opaqueDraw.empty())
    {
      const uint64_t drawFp = OpaqueDrawFingerprint(opaqueDraw);
      drawSetStable = drawFp == CachedOpaqueDrawFingerprint_ &&
                      !CachedOpaqueSortedRefs_.empty() &&
                      CachedOpaqueSortedRefs_.size() == opaqueDraw.size();
      if (drawSetStable)
      {
        opaqueDraw = CachedOpaqueSortedRefs_;
      }
      else
      {
        std::sort(opaqueDraw.begin(), opaqueDraw.end(), byBlockId);
        CachedOpaqueSortedRefs_ = opaqueDraw;
        CachedOpaqueDrawFingerprint_ = drawFp;
        CachedOpaqueCullInputKey_ = {};
        CachedOpaqueCullFocusValid_ = false;
        CachedOpaqueCmdOnValid_ = false;
        CachedOpaqueCullVbValid_ = false;
        CachedOpaqueCullVbDeltaStreak_ = 0;
      }
    }
    else
    {
      CachedOpaqueSortedRefs_.clear();
      CachedOpaqueDrawFingerprint_ = 0;
      CachedOpaqueCullInputKey_ = {};
      CachedOpaqueCullFocusValid_ = false;
      CachedOpaqueCmdOnValid_ = false;
      CachedOpaqueCullVbValid_ = false;
      CachedOpaqueCullVbDeltaStreak_ = 0;
    }
    CachedOpaqueRawFingerprint_ = rawFp;
    CachedOpaqueMeshRevision_ = meshRevision;
    CachedOpaqueCullRevision_ = cullRevision;
    CachedOpaqueContentEpoch_ = contentEpoch;
    CachedOpaqueHasCutout_ = hasCutout;
    CachedOpaqueRawValid_ = true;
  }
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    Host_.WorldReadModel->GetTelemetrySink()
        ->GetRenderFrameTelemetrySink()
        .OpaqueMdiEligible = static_cast<uint64_t>(opaqueDraw.size());
  }

  auto *mdi =
      mdiIndirectCull ? dynamic_cast<UMdiVertexPoolStore *>(&store) : nullptr;

  bool opaqueCullSubmitted = false;
  if (!opaqueDraw.empty())
  {
    const bool enterDiet =
        Host_.WorldInstance && Host_.WorldReadModel &&
        Host_.WorldReadModel->IsEnterLitGateActive();
    const bool syncOnlyEnter = UGreedyVertexPool::SyncRequested();
    GreedyGpuOpaque_.VertexPool.SetMaxUnsyncUploadsPerFrame(
        enterDiet ? (syncOnlyEnter ? 0 : 32) : 64);
    GreedyGpuOpaque_.VertexPool.BeginUploadFrame();

    std::optional<UGlStateScope> cutoutCullGuard;
    if (hasCutout)
    {
      cutoutCullGuard.emplace(static_cast<GlStateMask>(GlStateBit::CullFace));
      glDisable(GL_CULL_FACE);
    }
    double refreshMs = 0.0;
    double cullMs = 0.0;
    double gpuDrawMs = 0.0;
    {
      UScopedPhase refreshPhase(&refreshMs);
      store.RefreshPassRefs(GreedyGpuOpaque_, cache, opaqueDraw, meshRevision,
                            cullRevision, kBlockIdSortRev);
    }
    if (mdi)
    {
      UScopedPhase cullPhase(&cullMs);
      opaqueCullSubmitted =
          ApplyOpaqueMdiCompactCull(*mdi, cache, vp, cameraPos, meshRevision,
                                    cullRevision, drawSetStable);
    }
    {
      UScopedPhase gpuDrawPhase(&gpuDrawMs);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      std::optional<FragmentScope> fragments;
      if (activeProbeGrid && Host_.GreedyShader &&
          Host_.GreedyShader->IsValid())
      {
        fragments.emplace(*activeProbeGrid->probe,
                          Host_.GreedyShader->GetProgramID());
      }
#endif
      DrawGreedyGpuBatches(GreedyGpuOpaque_, vp, textures, true, false,
                           GreedyShaderMode::TransparentColor, 0.0f);
    }
    if (Host_.WorldInstance && Host_.WorldReadModel)
    {
      auto &phys = Host_.WorldReadModel->GetTelemetrySink()
                       ->GetRenderFrameTelemetrySink();
      phys.SceneOpaqueRefreshMs = refreshMs;
      phys.SceneOpaqueCullMs = cullMs;
      phys.SceneOpaqueGpuDrawMs = gpuDrawMs;
    }
  }
  if (hasCutout &&
      (!GreedyGpuCutout_.batches.empty() || GreedyGpuCutout_.poolVbo != 0))
  {
    store.DestroyPass(GreedyGpuCutout_);
  }
  RecordOpaquePoolAndCullTelemetry(mdi, cameraPos, opaqueCullSubmitted);

  const auto &packedOpaqueRefs = cache.GetGpuPackedOpaqueRefs();
  const glm::ivec3 camChunk = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(cameraPos.x)),
                 static_cast<int>(std::floor(cameraPos.y)),
                 static_cast<int>(std::floor(cameraPos.z))));
  const int packedRadius =
      (Host_.WorldInstance && Host_.WorldReadModel)
          ? Host_.WorldReadModel->GetEffectiveRenderDistance()
          : 4;
  const bool mdiActiveWithOpaqueDraw =
      mdi && store.SupportsMultiDrawIndirect() && !opaqueDraw.empty();
  FilterPackedOpaqueFallbackInto(
      FramePackedExclusion_, packedOpaqueRefs, GreedyGpuOpaque_,
      GreedyGpuCutout_, camChunk, packedRadius, mdiActiveWithOpaqueDraw);
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    auto &phys =
        Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
    phys.PassPackedWithoutMdiResidentN +=
        FramePackedExclusion_.WithoutMdiResidentCount;
    phys.PassDualBackendSameCoordN +=
        FramePackedExclusion_.DualBackendSameCoordCount;
  }
  size_t packedOpaqueDrawn = 0;
  double packedMs = 0.0;
  {
    UScopedPhase packedPhase(&packedMs);
    if (!FramePackedExclusion_.DrawRefs.empty())
    {
      packedOpaqueDrawn = DrawPackedGpuMeshes(
          cache, FramePackedExclusion_.DrawRefs, vp, textures, false,
          GreedyShaderMode::TransparentColor, 0.0f);
    }
  }
  RecordOpaqueBackendTelemetry(packedMs, packedOpaqueDrawn);
}

size_t UTerrainRenderPass::DrawPackedGpuMeshes(
    const UChunkMeshCache &cache,
    const std::vector<GpuPackedChunkRef> &chunkRefs, const glm::mat4 &vp,
    const std::map<size_t, UTextureCube> &textures, bool transparentPass,
    GreedyShaderMode mode, float shellAlpha)
{
  const bool captureOpaqueTrace = !transparentPass &&
                                  UJobStageTrace::VisualBlackTraceEnabled() &&
                                  Host_.OpaquePackedTrace != nullptr;
  const auto getOpaqueTrace = [&](glm::ivec3 coord) -> PackedOpaqueDrawTrace *
  {
    if (!captureOpaqueTrace)
    {
      return nullptr;
    }
    auto &traces = *Host_.OpaquePackedTrace;
    const auto it = std::find_if(traces.begin(), traces.end(),
                                 [&](const PackedOpaqueDrawTrace &entry)
                                 { return entry.coord == coord; });
    if (it != traces.end())
    {
      return &*it;
    }
    PackedOpaqueDrawTrace trace{};
    trace.coord = coord;
    trace.selected = 1;
    traces.push_back(trace);
    return &traces.back();
  };
  if (captureOpaqueTrace)
  {
    for (const GpuPackedChunkRef &chunk : chunkRefs)
    {
      (void)getOpaqueTrace(chunk.chunkCoord);
    }
  }
  const UGpuMeshPipeline *pipeline = cache.GetGpuMeshPipeline();
  if (pipeline && pipeline->IsReady() && !chunkRefs.empty())
  {
    west_transparent_packet::Unsupported(transparentPass,
                                         "unsupported_packed_renderer_scope");
  }
  if (!pipeline || !pipeline->IsReady() || chunkRefs.empty() ||
      !Host_.PackedGreedyShader || !Host_.PackedGreedyShader->IsValid())
  {
    return 0;
  }
  if (!GreedyMeshVao_ && !InitGreedyMeshBuffers())
  {
    return 0;
  }
  if (captureOpaqueTrace)
  {
    for (PackedOpaqueDrawTrace &trace : *Host_.OpaquePackedTrace)
    {
      trace.draw_path_ready = 1;
    }
  }

  const ShaderPassSetup setup = BeginTerrainShaderPass(
      Host_.PackedGreedyShader, vp, /*alphaCutout=*/false, transparentPass,
      mode, shellAlpha, /*bindOpaqueDepthGuard=*/true,
      /*useSurfaceSectionLight=*/true);
  if (setup.PhysicalLight && !setup.PhysicalLightBound)
  {
    Host_.PackedGreedyShader->Unuse();
    glActiveTexture(GL_TEXTURE0);
    return 0;
  }
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0,
                   pipeline->GetAllocator().GetQuadSsbo());
  glBindVertexArray(GreedyMeshVao_.Id());

  size_t packedDrawChunks = 0;
  uint64_t fluidDrawCalls = 0;
  uint64_t fluidDrawIndices = 0;
  const bool fluidTrace = transparentPass &&
                          FluidRenderTraceEnabled(setup.CameraPos) &&
                          Host_.WorldInstance != nullptr;
  const bool fluidMarker = transparentPass &&
                           mode == GreedyShaderMode::TransparentColor &&
                           DebugFluidFragmentMarkerEnabled(setup.CameraPos) &&
                           Host_.WorldInstance != nullptr;
  const auto blockCatalog =
      Host_.WorldInstance && Host_.WorldReadModel
          ? Host_.WorldReadModel->GetBlockRegistry()
                .GetDefinitionsCatalogSnapshot()
          : std::shared_ptr<const BlockDefinitionCatalog>{};

  const bool packedRegionalWeather =
      !setup.RegionalWeatherMapBound && Host_.WorldInstance &&
      Host_.WorldReadModel && Host_.WorldReadModel->HasRegionalWeather();
  const bool traceGateCandidate = UJobStageTrace::VisualBlackTraceEnabled();
  const GLint packedLightHandleLoc =
      setup.PhysicalLight
          ? Host_.PackedGreedyShader->GetUniformLocation(
                "uSurfaceSectionLightHandle")
          : -1;
  const GLint packedChunkOriginLoc =
      Host_.PackedGreedyShader->GetUniformLocation("chunkOrigin");
  const GLint packedAlphaCutoutLoc =
      Host_.PackedGreedyShader->GetUniformLocation("uAlphaCutout");
  const GLint packedFluidMarkerLoc =
      Host_.PackedGreedyShader->GetUniformLocation("uDebugFluidFragmentMarker");
  bool hasPackedBlockState = false;
  BlockId lastPackedBlockId = BLOCK_AIR;
  GLuint lastPackedTexId = 0;
  int lastPackedAlphaCutout = -1;
  float lastPackedFluidMarker = -1.0f;
  if (setup.PhysicalLight)
  {
    FrameRefreshedLight_.clear();
  }
  for (const GpuPackedChunkRef &chunk : chunkRefs)
  {
    PackedOpaqueDrawTrace *trace =
        captureOpaqueTrace ? getOpaqueTrace(chunk.chunkCoord) : nullptr;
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
    if (Host_.WorldInstance && Host_.WorldReadModel &&
        !Host_.WorldReadModel->IsChunkSliceRenderReady(chunk.chunkCoord))
    {
      NoteRendererGateCandidate(
          *Host_.WorldInstance, cache, chunk.chunkCoord, setup.CameraPos,
          transparentPass ? 4u : 3u, 0u, slot->QuadCount, false);
      continue;
    }
    if (trace)
    {
      trace->slice_ready = 1;
    }
    if (packedRegionalWeather)
    {
      ApplyGreedyChunkWeatherUniforms(Host_.PackedGreedyShader,
                                      chunk.chunkCoord);
    }
    if (Host_.WorldInstance && traceGateCandidate)
    {
      NoteRendererGateCandidate(
          *Host_.WorldInstance, cache, chunk.chunkCoord, setup.CameraPos,
          transparentPass ? 4u : 3u, 0u, slot->QuadCount, true);
    }
    std::optional<std::array<uint32_t, 4>> directLightWords;
    if (setup.PhysicalLight)
    {
      const auto &binding = chunk.renderLightBinding;
      if (!RefreshSurfaceLight(binding))
      {
        continue;
      }
      const auto words = SectionLightOwner_->PrepareDraw(binding);
      if (!words)
      {
        continue;
      }
      directLightWords = words;
      if (packedLightHandleLoc >= 0)
      {
        glUniform4uiv(packedLightHandleLoc, 1, words->data());
      }
      glActiveTexture(GL_TEXTURE0);
    }
    ++packedDrawChunks;
    const glm::ivec3 origin = chunk.chunkCoord * CHUNK_SIZE;
    if (packedChunkOriginLoc >= 0)
    {
      glUniform3i(packedChunkOriginLoc, origin.x, origin.y, origin.z);
    }
    if (!setup.PhysicalLight)
    {
      SetLightPreviewUniforms(
          Host_.PackedGreedyShader,
          Host_.WorldInstance ? Host_.WorldReadModel : nullptr,
          chunk.chunkCoord);
    }
    for (const GpuBlockDrawRange &range : chunk.blockRanges)
    {
      if (range.Transparent != transparentPass)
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
      const GLuint textureId = texIt->second.GetTextureId();
      if (textureId == 0)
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
      if (!hasPackedBlockState || range.blockId != lastPackedBlockId)
      {
        SetBlockAnimUniforms(Host_.PackedGreedyShader, range.blockId, textures,
                             blockCatalog.get());
        lastPackedBlockId = range.blockId;
        hasPackedBlockState = true;
      }
      const bool fluidRange =
          (fluidTrace || fluidMarker) && Host_.WorldInstance &&
          Host_.WorldReadModel &&
          Host_.WorldReadModel->GetBlockRegistry().GetRenderStyle(
              range.blockId) == BlockRenderStyle::Fluid;
      const float markerVal = fluidMarker && fluidRange ? 1.0f : 0.0f;
      if (packedFluidMarkerLoc >= 0 && markerVal != lastPackedFluidMarker)
      {
        glUniform1f(packedFluidMarkerLoc, markerVal);
        lastPackedFluidMarker = markerVal;
      }
      if (textureId != lastPackedTexId)
      {
        glBindTexture(GL_TEXTURE_2D, textureId);
        lastPackedTexId = textureId;
      }
      const GLint first =
          static_cast<GLint>((slot->OffsetQuads + range.quadOffset) * 6u);
      const GLsizei count = static_cast<GLsizei>(range.quadCount * 6u);
      if (count <= 0)
      {
        continue;
      }
      const int cutoutVal =
          ShouldUseGreedyAlphaCutout(transparentPass, false, range.AlphaCutout)
              ? 1
              : 0;
      if (packedAlphaCutoutLoc >= 0 && cutoutVal != lastPackedAlphaCutout)
      {
        glUniform1i(packedAlphaCutoutLoc, cutoutVal);
        lastPackedAlphaCutout = cutoutVal;
      }
      GLint drawnQuadBuffer = 0;
      if (trace)
      {
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0, &drawnQuadBuffer);
      }
      std::shared_ptr<BoundSectionLightCapture> boundCapture;
      const auto delta = glm::max(
          glm::max(glm::vec3(origin) - glm::vec3(0.5f) - setup.CameraPos,
                   setup.CameraPos - (glm::vec3(origin) + glm::vec3(15.5f))),
          glm::vec3(0.0f));
      if (Host_.CaptureBoundLight && trace && directLightWords &&
          Host_.BoundLightCaptures && *Host_.BoundLightCaptures < 512 &&
          (activeProbeGrid ? activeProbeGrid->Includes(glm::vec3(origin))
                           : ((range.blockId == 560 || range.blockId == 376) &&
                              glm::dot(delta, delta) <= 32.0f * 32.0f)))
      {
        ++(*Host_.BoundLightCaptures);
        if (!BoundLightProbe_)
        {
          BoundLightProbe_ = std::make_unique<BoundSectionLightProbe>();
        }
        const auto &binding = chunk.renderLightBinding;
        const auto &snapshot = binding->LightSnapshot();
        boundCapture = std::make_shared<BoundSectionLightCapture>(
            BoundLightProbe_->Capture(Host_.PackedGreedyShader->GetProgramID(),
                                      *directLightWords, origin,
                                      *snapshot.Volume()));
        boundCapture->frame_epoch =
            Host_.WorldReadModel->GetStreamingFrameEpoch();
        boundCapture->world_epoch = binding->WorldEpoch();
        boundCapture->field_incarnation = snapshot.FieldIncarnation();
        boundCapture->field_revision = snapshot.FieldRevision();
        boundCapture->geometry_incarnation =
            binding->GeometryInputs().stamps[0].incarnation;
        boundCapture->geometry_content =
            binding->GeometryInputs().stamps[0].content;
      }
      glDrawArrays(GL_TRIANGLES, first, count);
      if (setup.PhysicalLight && ++PackedPhysicalDrawCount_ == 1)
      {
        CubatariumLogInfo("SectionLightSurface",
                          "first_physical_packed_draw coord=(" +
                              std::to_string(chunk.chunkCoord.x) + "," +
                              std::to_string(chunk.chunkCoord.y) + "," +
                              std::to_string(chunk.chunkCoord.z) + ")");
      }
      if (trace && drawnQuadBuffer > 0)
      {
        trace->drawn_ranges.push_back(
            {static_cast<uint32_t>(drawnQuadBuffer),
             static_cast<uint64_t>(slot->OffsetQuads) + range.quadOffset,
             range.quadCount, static_cast<int32_t>(range.blockId),
             slot->generation, boundCapture});
      }
      if (fluidTrace && fluidRange)
      {
        ++fluidDrawCalls;
        fluidDrawIndices += static_cast<uint64_t>(count);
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
  Host_.PackedGreedyShader->Unuse();
  if (fluidTrace && Host_.WorldReadModel)
  {
    auto &phys =
        Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
    phys.FluidDrawCallN += fluidDrawCalls;
    phys.FluidSubmittedIndexCapacityN += fluidDrawIndices;
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      phys.FluidShellDepthCallN += fluidDrawCalls;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      phys.FluidColorPassCallN += fluidDrawCalls;
    }
  }
  if (auto *paint = full_transparent_field::Active;
      paint && packedDrawChunks && !paint->Refusal)
  {
    paint->Refusal = "packed_draw_in_fixed_cpu_staging_profile";
  }
  return packedDrawChunks;
}

void UTerrainRenderPass::PrepareTransparent(
    const GreedyTransparentDrawContext &ctx)
{
  PreparedTransparentCache_ = &ctx.cache;
  const auto catalog = ctx.blockRegistry.GetDefinitionsCatalogSnapshot();
  const bool fluidTrace = FluidRenderTraceEnabled(ctx.cameraPos);
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    auto &phys =
        Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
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
    if (fluidTrace && style == BlockRenderStyle::Fluid && Host_.WorldInstance &&
        Host_.WorldReadModel)
    {
      auto &phys = Host_.WorldReadModel->GetTelemetrySink()
                       ->GetRenderFrameTelemetrySink();
      ++phys.FluidTransparentRefN;
      phys.FluidTransparentIndexN += batch->indices.size();
    }
    filtered.push_back(ref);
  }
  IUMeshGpuStore &store = *RenderBackends_.Store;
  if (filtered.empty())
  {
    store.ClearPass(GreedyGpuTransparent_);
    PreparedTransparentTextures_ = nullptr;
    CachedTransparentSortedRefs_.clear();
    CachedTransparentSortRevision_ = 0;
    CachedTransparentMeshRevision_ = 0;
    CachedTransparentRefFingerprint_ = 0;
    CachedTransparentCullFocusValid_ = false;
    CachedTransparentCullInputKey_ = {};
    CachedTransparentCmdOnValid_ = false;
    if (Host_.WorldInstance && Host_.WorldReadModel)
    {
      auto &phys = Host_.WorldReadModel->GetTelemetrySink()
                       ->GetRenderFrameTelemetrySink();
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
  const bool meshAndRefsStable =
      ctx.meshRevision == CachedTransparentMeshRevision_ &&
      refFingerprint == CachedTransparentRefFingerprint_;
  const bool sortInputsUnchanged =
      sortRevision == CachedTransparentSortRevision_ && meshAndRefsStable &&
      !CachedTransparentSortedRefs_.empty();
  const bool skipFullResort = ShouldSkipTransparentFullResort(
      meshAndRefsStable, !CachedTransparentSortedRefs_.empty(),
      CachedTransparentPrevCmdReorderN_,
      sortRevision == CachedTransparentSortRevision_);
  if ((sortInputsUnchanged || skipFullResort) &&
      !CachedTransparentSortedRefs_.empty())
  {
    filtered = CachedTransparentSortedRefs_;
  }
  else
  {
    SortTransparentGreedyBatches(filtered, ctx.cache, ctx.cameraPos,
                                 catalog.get());
    CachedTransparentSortedRefs_ = filtered;
    CachedTransparentSortRevision_ = sortRevision;
    CachedTransparentMeshRevision_ = ctx.meshRevision;
    CachedTransparentRefFingerprint_ = refFingerprint;
  }
  GreedyGpuRefreshTelem refreshTelem;
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    Host_.WorldReadModel->GetTelemetrySink()
        ->GetRenderFrameTelemetrySink()
        .TransparentSortRevChanged =
        sortRevision != GreedyGpuTransparent_.sortRevision ? 1 : 0;
  }
  UGreedyGpuBackend::BindRefreshTelem(&refreshTelem);
  {
    const bool enterDiet = Host_.WorldInstance && Host_.WorldReadModel &&
                           Host_.WorldReadModel->IsEnterLitGateActive();
    const bool syncOnlyEnter = UGreedyVertexPool::SyncRequested();
    GreedyGpuTransparent_.VertexPool.SetMaxUnsyncUploadsPerFrame(
        enterDiet ? (syncOnlyEnter ? 0 : 32) : 64);
  }
  GreedyGpuTransparent_.VertexPool.BeginUploadFrame();
  store.RefreshPassRefs(GreedyGpuTransparent_, ctx.cache, filtered,
                        ctx.meshRevision, ctx.cullRevision, sortRevision,
                        /*consume_dirty=*/false);
  UGreedyGpuBackend::BindRefreshTelem(nullptr);
  if (Host_.WorldInstance && Host_.WorldReadModel)
  {
    auto &phys =
        Host_.WorldReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
    phys.TransparentUploadFullN = refreshTelem.UploadFullN;
    phys.TransparentCmdReorderN = refreshTelem.CmdReorderN;
    phys.TransparentOrderOnlyFailReason = refreshTelem.OrderOnlyFailReason;
    phys.TransparentBatchN =
        static_cast<int>(GreedyGpuTransparent_.batches.size());
    CachedTransparentPrevCmdReorderN_ = refreshTelem.CmdReorderN;
    if (fluidTrace)
    {
      for (const GreedyGpuBatch &batch : GreedyGpuTransparent_.batches)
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
  if (auto *mdi = dynamic_cast<UMdiVertexPoolStore *>(&store))
  {
    const Frustum frustum = Frustum::FromViewProjection(ctx.viewProjection);
    float moveSpd = 0.0f;
    bool focusMissing = false;
    bool vbEdge = false;
    int missHoriz = 0;
    glm::ivec2 focusXZ(0);
    if (Host_.WorldInstance && Host_.WorldReadModel)
    {
      const auto &pt = Host_.WorldReadModel->GetPhysicsTelemetry();
      moveSpd = pt.MovementSpeed;
      focusMissing = pt.FocusMissingMesh != 0;
      missHoriz = pt.MissHoriz;
      vbEdge = OpaqueCullVbEdgeBlocks(
          pt.VisibleBlackFocusN, CachedOpaqueCullVbFocusN_,
          pt.VisibleBlackStalledN, CachedOpaqueCullVbStalledN_,
          pt.VisibleBlackNoTicketN, missHoriz, CachedOpaqueCullVbValid_,
          CachedOpaqueCullVbDeltaStreak_);
      focusXZ = glm::ivec2(pt.FocusChunkX, pt.FocusChunkZ);
    }
    const uint64_t transpCmdOn =
        CachedTransparentCmdOnValid_ ? CachedTransparentCmdOn_ : 0;
    const uint64_t transpCmdOnPrev =
        CachedTransparentCmdOnValid_ ? CachedTransparentCmdOnPrev_ : 1;
    const bool focusUnchanged = CachedTransparentCullFocusValid_ &&
                                focusXZ == CachedTransparentCullFocusXZ_;
    const bool drawSetStable =
        sortInputsUnchanged && !CachedTransparentSortedRefs_.empty();
    const CullInputKey transparentCullKey = MakeCullInputKey(
        CullPassId::TransparentGpuCompact, ctx.meshRevision, ctx.cullRevision,
        ctx.cameraPos, ctx.viewProjection, ctx.cache.MaxCullDistance(),
        ctx.cache.UseHorizontalCullDistance(),
        GreedyGpuTransparent_.GpuCompactActive);
    const uint32_t transpParity = TransparentCullFrameParity_++;
    const bool transpReuse = ShouldReuseOpaqueCullCompact(
        drawSetStable, CachedTransparentCullInputKey_, transparentCullKey,
        GreedyGpuTransparent_.GpuCompactActive, focusUnchanged, focusMissing,
        vbEdge, transpCmdOn, transpCmdOnPrev, transpParity, missHoriz);
    if (!transpReuse)
    {
      const bool forceAabbProbe =
          OpaqueCullUnderfeetMissBlocks(focusMissing, missHoriz) || vbEdge;
      const int aabbProbePeriod = (moveSpd > 1.5f && !forceAabbProbe) ? 10 : 3;
      mdi->ApplyGpuCompactCull(GreedyGpuTransparent_, frustum, ctx.cameraPos,
                               ctx.cache.MaxCullDistance(),
                               ctx.cache.UseHorizontalCullDistance(),
                               aabbProbePeriod, forceAabbProbe);
      CachedTransparentCullInputKey_ = transparentCullKey;
      CachedTransparentCullInputKey_.resultValid =
          GreedyGpuTransparent_.GpuCompactActive;
      CachedTransparentCullFocusXZ_ = focusXZ;
      CachedTransparentCullFocusValid_ = true;
      const uint64_t cmdOn = mdi->LastCullOpaqueOn();
      CachedTransparentCmdOnPrev_ =
          CachedTransparentCmdOnValid_ ? CachedTransparentCmdOn_ : cmdOn;
      CachedTransparentCmdOn_ = cmdOn;
      CachedTransparentCmdOnValid_ = true;
      if (Host_.WorldInstance && Host_.WorldReadModel)
      {
        Host_.WorldReadModel->GetTelemetrySink()
            ->GetRenderFrameTelemetrySink()
            .CullSubmitCpuMs += mdi->LastCullSubmitCpuMs();
      }
    }
  }
  PreparedTransparentVp_ = ctx.viewProjection;
  PreparedTransparentTextures_ = &ctx.textures;
}

void UTerrainRenderPass::DrawPreparedTransparent(GreedyShaderMode mode,
                                                 float shellAlpha)
{
  west_transparent_packet::Pass(mode, shellAlpha);
  if (auto *paint = full_transparent_field::Active)
  {
    ++paint->PassIndex;
  }
  if (!PreparedTransparentTextures_ || GreedyGpuTransparent_.batches.empty())
  {
    return;
  }
  const uint8_t prevOrdinal =
      detail::CallingRenderThreadState().FluidPassOrdinal;
  if (detail::CallingRenderThreadState().CaptureFluid && Host_.WorldInstance &&
      Host_.WorldReadModel)
  {
    if (mode == GreedyShaderMode::ShellDepthPrepass)
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 0;
    }
    else if (mode == GreedyShaderMode::TransparentColor)
    {
      auto &lastEpoch = detail::CallingRenderThreadState().TransparentEpoch;
      auto &colorOrdinal =
          detail::CallingRenderThreadState().TransparentOrdinal;
      const uint64_t frameEpoch =
          Host_.WorldReadModel->GetStreamingFrameEpoch();
      if (lastEpoch != frameEpoch)
      {
        lastEpoch = frameEpoch;
        colorOrdinal = 0;
      }
      colorOrdinal = static_cast<uint8_t>(
          std::min<unsigned int>(colorOrdinal + 1u, 2u));
      detail::CallingRenderThreadState().FluidPassOrdinal = colorOrdinal;
    }
    else
    {
      detail::CallingRenderThreadState().FluidPassOrdinal = 255;
    }
  }
  const bool alphaCutout =
      !GetActiveRenderBackendCaps().PreferSinglePassTransparent;
  DrawGreedyGpuBatches(GreedyGpuTransparent_, PreparedTransparentVp_,
                       *PreparedTransparentTextures_, alphaCutout, true, mode,
                       shellAlpha);
  detail::CallingRenderThreadState().FluidPassOrdinal = prevOrdinal;
  if (PreparedTransparentCache_)
  {
    DrawPackedGpuMeshes(*PreparedTransparentCache_,
                        PreparedTransparentCache_->GetGpuPackedTransparentRefs(),
                        PreparedTransparentVp_, *PreparedTransparentTextures_,
                        true, mode, shellAlpha);
  }
}

} // namespace cutum
