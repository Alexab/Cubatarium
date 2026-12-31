#include "Core/Diagnostics/DiagnosticCameraStep.h"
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
#include "Core/Platform/Log.h"
#include "Core/Settings/GraphicsQualityProfile.h"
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
#include "Gpu/RenderBackendCaps.h"
#include "Gpu/DesktopCompute.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Camera/Frustum.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Render/Effects/InfluenceFxSystem.h"
#include "Render/Engine/BiomeDebugOverlayPass.h"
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
#include "Render/Engine/OpaquePackedExclusion.h"
#include "Render/Engine/RgbReferenceMaterialCapture.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Gpu/GlIncludes.h"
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
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Diagnostics/ScopedPhase.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/View/DistanceFog.h"
#include "World/View/ViewRayMath.h"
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

UGeometryEngine::UGeometryEngine(
    std::shared_ptr<UWorld> world,
    std::shared_ptr<UTextureBaseStorage> texture_base_storage,
    std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
    std::shared_ptr<UTextRenderer> text_renderer)
    : WorldInstance(world),
      WorldRenderReadModel(CreateWorldRenderReadModel(world)),
      TextureBaseStorageInstance(texture_base_storage),
      TextureCubeStorageInstance(texture_cube_storage),
      textRenderer(text_renderer), skyColor(0.5f, 0.7f, 1.0f, 1.0f),
      BaseSkyColor(0.5f, 0.7f, 1.0f), useGradientSky(true)
{
}

UGeometryEngine::~UGeometryEngine()
{
  TerrainPass_.UnbindPhysicalLight(
      WorldInstance ? WorldRenderReadModel.get() : nullptr);
  DestroyCubeBuffers();
  DestroyFaceQuadBuffers();
  DestroyGreedyMeshBuffers();
  FluidMap().DestroyGpuResources();
  OpaqueDepthCapture.DestroyGpuResources();
  WeatherPass.DestroyGpuResources();
  BlockCrackPass.DestroyGpuResources();
  BlockBreakFx.DestroyGpuResources();
  InfluenceFx.DestroyGpuResources();
  LegacyHudPass_.DestroyGpuResources();
  SelectionOutlinePass_.DestroyGpuResources();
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
    TerrainPass_.RemoveCoord(coord, Render, WorldInstance.get(),
                             WorldRenderReadModel.get(), FluidSurfaceProvider);
  };
}

void UGeometryEngine::SyncTerrainPassHost()
{
  TerrainPassHost host;
  host.WorldInstance = WorldInstance.get();
  host.WorldReadModel = WorldRenderReadModel.get();
  host.Render = &Render;
  host.AnimationClock = &AnimationClock;
  host.UnderwaterFog = &UnderwaterFogPass_;
  host.OpaqueDepth = &OpaqueDepthCapture;
  host.FluidMap = &FluidMap();
  host.FluidProvider = FluidSurfaceProvider.get();
  host.GreedyShader = greedyShader;
  host.PackedGreedyShader = packedGreedyShader;
  host.CrossInstancedShader = crossInstancedShader;
  host.OpaquePackedTrace = &LastOpaquePackedDrawTrace;
  host.CaptureBoundLight = CaptureBoundLight_;
  host.BoundLightCaptures = &BoundLightCaptures_;
  TerrainPass_.SetHost(host);
}

void UGeometryEngine::EnsureRenderBackendsBound()
{
  TerrainPass_.EnsureRenderBackendsBound(Render, WorldInstance.get(),
                                         WorldRenderReadModel.get(),
                                         FluidSurfaceProvider);
  // R03: bind before first packed CommitGpuMeshResult (not only first draw).
  if (auto *mesh_ptr =
          WorldInstance ? WorldRenderReadModel->TryGetMeshService() : nullptr)
  {
    if (!PackedRepresentationSwitchBound_ && TerrainPass_.Backends().Store)
    {
      mesh_ptr->GetCache().SetOnPackedRepresentationSwitchFn(
          MakeStoredPackedSwitchCallback());
      PackedRepresentationSwitchBound_ = true;
    }
  }
}

IUMeshGpuStore &UGeometryEngine::MeshStore()
{
  EnsureRenderBackendsBound();
  return *TerrainPass_.Backends().Store;
}

void UGeometryEngine::InspectTerrainGpuBuffers(TerrainGpuBufferCensus &out) const
{
  TerrainPass_.InspectTerrainGpuBuffers(out);
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.VertexBuffer());
  out.Add(TerrainGpuBufferRole::OverlayQuad, OverlayQuad.IndexBuffer());
}

void UGeometryEngine::InspectGeometryGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GeometryCubeVertices, cubeVBO.Id());
  out.Add(Role::GeometryCubeIndices, cubeEBO.Id());
  out.Add(Role::GeometryCubeInstances, instanceVBO.Id());
  out.Add(Role::GeometryFaceVertices, faceVBO.Id());
  out.Add(Role::GeometryFaceIndices, faceEBO.Id());
  out.Add(Role::GeometryFaceInstances, instanceBlockVBO.Id());
  LegacyHudPass_.InspectGpuBuffers(out);
  SelectionOutlinePass_.InspectGpuBuffers(out);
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
  TerrainPass_.InspectRenderImages(out);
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
    if (auto *sink = WorldRenderReadModel->GetTelemetrySink())
      sink->ResetGpuDrawFrameCounters();
  }
  if (auto camera = WorldRenderReadModel->GetCurrentUserCamera())
  {
    WorldRenderReadModel->ResolveActiveCameraRenderPose(
        *camera, static_cast<float>(camera->GetDeltaTime()));
    AnimationClock.Tick(static_cast<float>(camera->GetDeltaTime()));
  }
  if (DiagnosticAnimationSeconds >= 0.0f)
    CubatariumLogInfo("OpticsSample", "animation_seconds=" +
        std::to_string(SampleAnimationSeconds(AnimationClock.ElapsedSeconds())) +
        " epoch=" + std::to_string(WorldRenderReadModel->GetStreamingFrameEpoch()));
  (void)view_duration;
  UGpuPassTimer::Get().BeginFrame("prepare");
  DrawCubeGeometry();
  UGpuPassTimer::Get().Mark("screen");
  if (auto *sink = WorldInstance ? WorldRenderReadModel->GetTelemetrySink() : nullptr)
  {
    sink->UpdateFrameHitchDiagnostics(DurationDrawSceneMks, view_duration);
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
      if (auto camera = WorldRenderReadModel->GetCurrentUserCamera())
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
  if (auto *sink = WorldInstance ? WorldRenderReadModel->GetTelemetrySink() : nullptr)
  {
    sink->RecordPostSceneMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - post_begin)
            .count());
  }
  UGpuPassTimer::Get().EndFrame();
}

static void LogCameraLightDiagnostic(IUWorldRenderReadModel &read_model,
                                     UWorldMeshService &mesh_service,
                                     const glm::vec3 &camera_render_pos)
{
  const auto cell = WorldPosToBlock(camera_render_pos);
  const auto coord = UChunkManager::WorldToChunk(cell);
  const auto local = UChunkManager::WorldToLocal(cell);
  auto &world = read_model.GetBlockWorld();
  const auto volume = world.GetCurrentLightSamplingVolume(coord);
  const auto field = world.GetChunkManager().GetSectionLightField(coord);
  const uint8_t packed =
      volume
          ? volume->cells[SectionLightVolume::Index(local.x, local.y, local.z)]
          : 0;
  CubatariumLogInfo(
      "CameraLightSample",
      "world_epoch=" +
          std::to_string(
              mesh_service.GetCache().GetCaptureStore().WorldEpoch()) +
          " frame_epoch=" +
          std::to_string(read_model.GetStreamingFrameEpoch()) + " cell=(" +
          std::to_string(cell.x) + "," + std::to_string(cell.y) + "," +
          std::to_string(cell.z) + ")" + " coord=(" + std::to_string(coord.x) +
          "," + std::to_string(coord.y) + "," + std::to_string(coord.z) + ")" +
          " physical=" +
          std::to_string(read_model.RequiresLightingLitGate() ? 1 : 0) +
          " resident=" +
          std::to_string(world.GetChunkManager().HasChunk(coord) ? 1 : 0) +
          " ready=" + std::to_string(volume ? 1 : 0) +
          " sky=" + std::to_string(UnpackSky(packed)) +
          " block_light=" + std::to_string(UnpackBlock(packed)) +
          " field_incarnation=" +
          std::to_string(field ? field->GetIncarnation() : 0));
  if (!volume && read_model.RequiresLightingLitGate())
  {
    for (const auto domain : {LightDomain::Sky, LightDomain::Block})
    {
      const auto context = world.GetRecordedLightInputContext(coord, domain);
      const ChunkInputStamp *stale = nullptr;
      const auto validation =
          context
              ? ValidateRelightInputs(*context, world,
                                      read_model.GetBlockRegistry()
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
          "frame_epoch=" + std::to_string(read_model.GetStreamingFrameEpoch()) +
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

  auto camera = WorldRenderReadModel ? WorldRenderReadModel->GetCurrentUserCamera() : nullptr;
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
    CreatureDraw_.Render(*WorldRenderReadModel, *this, Render);

    // Blended particles are visible through glass and water but must not
    // become opaque occluders in the depth copy used by BehindShell.
    glDepthMask(GL_FALSE);
    const glm::mat4 view = camera->GetViewMatrix();
    const glm::mat4 view_proj = camera->GetProjection() * view;
    const glm::mat4 view_inv = glm::inverse(view);
    const float dt = static_cast<float>(camera->GetDeltaTime());
    BlockBreakFx.UpdateAndRender(*WorldRenderReadModel, dt, view_proj,
                                 glm::normalize(glm::vec3(view_inv[0])),
                                 glm::normalize(glm::vec3(view_inv[1])));
    SetInfluenceFxWorld(WorldRenderReadModel.get());
    UInfluenceFxSystem::Get().RegisterSink();
    InfluenceFx.UpdateAndRender(view_proj, dt);
  };

  // IsChunkSliceRenderReady is also sampled during the world streaming tick.
  // That tick can publish a relight or mesh after the first sample, so the
  // tick-scoped memo must not carry a stale rejection into this render frame.
  if (WorldInstance)
  {
    WorldRenderReadModel->InvalidateChunkSliceRenderReadyMemo();
  }

  UGlStateScope glGuard(kGlMaskDrawCubeRestore);

  // Ensure instanced resources are ready
  if (!cubeVAO)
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
      WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService() : nullptr;
  if (!mesh_service)
  {
    return;
  }
  if (WorldInstance && UJobStageTrace::VisualBlackTraceEnabled())
  {
    LogCameraLightDiagnostic(*WorldRenderReadModel, *mesh_service,
                             camera->GetRenderPosition());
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
    auto &ready_cache = FrameReadyCache_;
    ready_cache.clear();
    auto filter_render_ready_refs =
        [&](const std::vector<GreedyBatchRef> &in, uint8_t renderer_path,
            std::vector<GreedyBatchRef> &out)
    {
      out.clear();
      if (out.capacity() < in.size())
      {
        out.reserve(in.size());
      }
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
          ready = WorldRenderReadModel->IsChunkSliceRenderReady(ref.chunkCoord);
          ready_cache.emplace(key, ready);
          if (!ready || UJobStageTrace::VisualBlackTraceEnabled())
          {
            const GreedyMeshBatch *batch = mesh_cache.TryGetGreedyBatch(ref);
            const uint32_t index_count =
                batch ? static_cast<uint32_t>(batch->indices.size()) : 0u;
            NoteRendererGateCandidate(*WorldInstance, mesh_cache, ref.chunkCoord,
                                      camera->GetRenderPosition(), renderer_path,
                                      index_count, 0u, ready);
          }
        }
        if (ready)
        {
          out.push_back(ref);
        }
      }
    };
    const UWorldMeshService::GreedyDrawSnapshot draw =
        mesh_service->PrepareGreedyDraw(WorldRenderReadModel->GetBlockWorldMutable(),
                                        WorldRenderReadModel->GetBlockRegistryMutable(),
                                        camera);
    auto &filtered_opaque = FrameFilteredOpaque_;
    auto &filtered_transparent = FrameFilteredTransparent_;
    {
      UScopedPhase filter_phase(&filter_ms);
      CUBA_ZONE("Scene.FilterReady");
      filter_render_ready_refs(draw.opaqueCutoutRefs, 1u, filtered_opaque);
      filter_render_ready_refs(draw.transparentRefs, 2u, filtered_transparent);
    }
    {
      auto &phys = WorldRenderReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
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
        WorldRenderReadModel->GetStreamingFrameEpoch();
    PrepareFramePixelProbe(pixel_probe_capture, *camera, pixel_probe_frame_epoch);
    auto full_transparency = BeginFullTransparentField(
        *WorldInstance, camera->GetViewMatrix(), camera->GetProjection(),
        camera->GetRenderPosition(), pixel_probe_capture);
    const full_transparent_field::Scope full_transparency_scope(full_transparency.get());
    auto west_wet_packet_frame = west_wet_packet::Enabled()
        ? west_wet_packet::Begin(
              *WorldRenderReadModel, FluidSurfaceProvider ? &FluidSurfaceProvider->Map() : nullptr,
              FluidSurfaceProvider ? FluidSurfaceProvider->BackendName() : "absent",
              *camera, pixel_probe_capture.probe_id,
              !WorldRenderReadModel->IsPhysicalLightingEnabled())
        : std::unique_ptr<west_wet_packet::Frame>{};
    west_wet_packet::Scope west_wet_packet_scope(west_wet_packet_frame.get());
    EnsureRenderBackendsBound();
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
      SyncTerrainPassHost();
      TerrainPass_.DrawGreedyOpaqueBatches(draw.cache, opaqueCutoutRefs, vp,
                                           camera->GetRenderPosition(), textures,
                                           draw.meshRevision, draw.cullRevision);
      detail::CallingRenderThreadState().CaptureGpu = false;
      pixel_probe_capture.light_cap_reached = BoundLightCaptures_ >= 512;
      CaptureBoundLight_ = false;
      SyncTerrainPassHost();
      {
        double cross_ms = 0.0;
        {
          UScopedPhase cross_phase(&cross_ms);
          UGpuPassTimer::Get().Mark("cross");
          TerrainPass_.DrawCrossInstancedBatches(draw.crossBatches, vp, textures,
                                                 draw.meshRevision,
                                                 draw.cullRevision);
        }
        if (WorldInstance)
        {
          WorldRenderReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink().SceneOpaqueCrossMs =
              cross_ms;
        }
      }
    }
    if (pixel_probe_capture.probe_id != 0)
    {
      CaptureOpaquePixelProbe(pixel_probe_capture);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      WriteFragments(pixel_probe_capture,WorldRenderReadModel->GetStreamingFrameEpoch(), TerrainPass_.OpaquePass(),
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
    {
      const UGlStateScope transparentStateGuard(GlStateBit::Blend |
                                                GlStateBit::CullFace);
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
                                          WorldRenderReadModel->GetBlockRegistry(),
                                          textures};
        detail::CallingRenderThreadState().CaptureFluid =
            pixel_probe_capture.probe_id != 0;
        SyncTerrainPassHost();
        UGreedyTransparentPipeline::Draw(TerrainPass_, tctx);
        detail::CallingRenderThreadState().CaptureFluid = false;
      }
      if (UJobStageTrace::VisualBlackTraceEnabled())
      {
        const glm::mat4 coverage_view = camera->GetViewMatrix();
        const glm::mat4 coverage_projection = camera->GetProjection();
        const glm::mat4 coverage_vp = coverage_projection * coverage_view;
        NoteFrustumCoverageGaps(
            *WorldInstance, UnderwaterFogPass_, draw.cache,
            Frustum::FromViewProjection(coverage_vp),
            camera->GetRenderPosition(), draw.opaqueCutoutRefs,
            draw.transparentRefs, filtered_opaque, filtered_transparent,
            TerrainPass_.OpaquePass(), TerrainPass_.CutoutPass(),
            TerrainPass_.TransparentPass(),
            dynamic_cast<UMdiVertexPoolStore *>(&MeshStore()), textures,
            coverage_vp, coverage_view, coverage_projection,
            pixel_probe_capture, LastOpaquePackedDrawTrace);
      }
      west_transparent_packet_scope.Finish();
      west_wet_packet_scope.Finish();
      if (full_transparency && !full_transparency->Logged)
        FinishFullTransparentField(*WorldInstance, *full_transparency,
                                   pixel_probe_capture);
    }
  }
  else
  {
    const auto &blockInstances = mesh_service->PrepareFaceInstances(
        WorldRenderReadModel->GetBlockWorldMutable(), WorldRenderReadModel->GetBlockRegistryMutable(), camera);
    // Borrow only for this call. Batches retain values, never cache pointers.
    std::vector<const BlockInstance *> ready;
    ready.reserve(blockInstances.size());
    for (const auto &instance : blockInstances)
    {
      const glm::vec3 pos(instance.model[3]);
      const auto chunk = UChunkManager::WorldToChunk(glm::ivec3(glm::floor(pos)));
      if (WorldRenderReadModel->IsColumnDrawOk({chunk.x, chunk.z}))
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
    auto &phys = WorldRenderReadModel->GetTelemetrySink()->GetRenderFrameTelemetrySink();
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
  LegacyHudPass_.ShowTransientMessage(msg, seconds);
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
  MeshStore().DestroyAll(TerrainPass_.OpaquePass(), TerrainPass_.CutoutPass(),
                         TerrainPass_.TransparentPass());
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

  auto camera = WorldRenderReadModel->GetCurrentUserCamera();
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
  GLuint vao = drawFaceQuads ? faceVAO.Id() : cubeVAO.Id();

  std::shared_ptr<UShaderProgram> activeShader = instancedShader;
  if (drawFaceQuads)
  {
    if (!faceVAO && !InitFaceQuadBuffers())
    {
      return;
    }
    vao = faceVAO.Id();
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
  glBindBuffer(GL_ARRAY_BUFFER,
               drawFaceQuads ? instanceBlockVBO.Id() : instanceVBO.Id());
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
    const std::map<size_t, UTextureCube> &textures,
    const BlockDefinitionCatalog *catalog)
{
  SyncTerrainPassHost();
  TerrainPass_.SetBlockAnimUniforms(shader, blockId, textures, catalog);
}

UFluidSurfaceMap *UGeometryEngine::BorrowFluidMediumForStreaming(const UWorld *world)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)world;
  return nullptr;
#else
  // Both desktop providers own the same paged volume. The mesh store and
  // column scan backend do not determine the medium along the camera ray.
  if (!world || WorldInstance.get() != world || !FluidSurfaceProvider ||
      !TerrainPass_.Backends().Store)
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
  WorldRenderReadModel->EnsureDefaultCelestialBodies();
  if (const auto camera = WorldRenderReadModel->GetCurrentUserCamera())
    WorldRenderReadModel->RefreshSceneLightSampleBeforePaint(
        WorldPosToBlock(camera->GetRenderPosition()));
  WorldRenderReadModel->RefreshSkyVisualStateForRender();
  glm::mat3 inv_view_rot(1.0f);
  if (auto camera = WorldRenderReadModel->GetCurrentUserCamera())
  {
    inv_view_rot = glm::transpose(glm::mat3(camera->GetViewMatrix()));
  }
  FluidMap().ClearLastFrameStats();
  WeatherSample camera_weather;
  const auto weather_camera = WorldRenderReadModel->GetCurrentUserCamera();
  if (weather_camera)
  {
    camera_weather =
        WorldRenderReadModel->SampleWeatherAt(weather_camera->GetRenderPosition());
  }
  SetProbeFluidMap(&FluidMap());
  UnderwaterFogPass_.Update(*WorldRenderReadModel, Render, FluidMap(), BaseSkyColor,
                            inv_view_rot, &camera_weather,
                            BorrowFluidMediumForStreaming(WorldInstance.get()) != nullptr);
  skyColor = glm::vec4(UnderwaterFogPass_.GetSkyTint(), 1.0f);
  OverlayTintColor = UnderwaterFogPass_.GetOverlayTintColor();
  OverlayTintAlpha = UnderwaterFogPass_.GetOverlayTintAlpha();
  OverlayBlockId = UnderwaterFogPass_.GetOverlayBlockId();
  const FluidSurfaceMapFrameStats &fluid_stats = FluidMap().GetLastFrameStats();
  if (auto *sink = WorldRenderReadModel->GetTelemetrySink())
    sink->RecordFluidMapStats(fluid_stats.CpuMs, fluid_stats.GpuMs,
                              fluid_stats.DirtyChunksPending,
                              fluid_stats.FullRebuild);
}

PerformancePreset UGeometryEngine::EffectiveWeatherPreset() const
{
  if (!WorldInstance)
  {
    return Render.Preset;
  }
  // When SwapBuffers stalls (Wall ≪ Sim), cut weather/sky GPU cost.
  if (WorldRenderReadModel->GetLastSwapWaitMs() > 40.0 ||
      WorldRenderReadModel->GetWallFrameDelta() * 1000.0 > 50.0)
  {
    return PerformancePreset::Fast;
  }
  return Render.Preset;
}

void UGeometryEngine::ResetWorldRenderState()
{
  FluidMap().DestroyGpuResources();
  EnsureRenderBackendsBound();
  TerrainPass_.ResetWorldRenderState();
  BlockBatchesValid = false;
  CachedMeshRevision = 0;
  CachedInstanceCount = 0;
  OpaqueDepthCapture.DestroyGpuResources();
}

void UGeometryEngine::WarmupGreedyGpuFromWorld()
{
  if (!WorldInstance || !TextureCubeStorageInstance)
  {
    return;
  }
  EnsureRenderBackendsBound();
  SyncTerrainPassHost();
  TerrainPass_.WarmupGreedyGpuFromWorld(
      TextureCubeStorageInstance->GetTextures(), CachedInstanceCount,
      CachedMeshRevision, BlockBatchesValid);
  BlockCrackPass.Preload();
  if (WorldRenderReadModel)
  {
    CreatureDraw_.WarmupResidentCreatures(*WorldRenderReadModel, *this);
  }
}

void UGeometryEngine::PrepareTransparent(
    const GreedyTransparentDrawContext &ctx)
{
  EnsureRenderBackendsBound();
  SyncTerrainPassHost();
  TerrainPass_.PrepareTransparent(ctx);
}

void UGeometryEngine::DrawPreparedTransparent(GreedyShaderMode mode,
                                              float shellAlpha)
{
  SyncTerrainPassHost();
  TerrainPass_.DrawPreparedTransparent(mode, shellAlpha);
}

bool UGeometryEngine::InitGreedyMeshBuffers()
{
  return TerrainPass_.InitGreedyMeshBuffers();
}

void UGeometryEngine::DestroyGreedyMeshBuffers()
{
  TerrainPass_.DestroyGreedyMeshBuffers();
}
void UGeometryEngine::DrawSkyGradient()
{
  if (!WorldInstance)
  {
    return;
  }

  WorldRenderReadModel->EnsureDefaultCelestialBodies();
  WorldRenderReadModel->RefreshSkyVisualStateForRender();

  float horizon_boost = 0.0f;
  WorldEnvironmentState env = WorldRenderReadModel->GetEnvironmentState();

  glm::mat3 inv_view_rot(1.0f);
  glm::mat4 inv_projection(1.0f);
  glm::vec3 camera_pos(0.0f);
  if (auto camera = WorldRenderReadModel->GetCurrentUserCamera())
  {
    const glm::mat3 view_rot = glm::mat3(camera->GetViewMatrix());
    inv_view_rot = glm::transpose(view_rot);
    camera_pos = camera->GetRenderPosition();
    inv_projection = glm::inverse(camera->GetProjection());
  }
  const WeatherSample sky_weather = WorldRenderReadModel->SampleWeatherAt(camera_pos);
  env.CloudCoverage = sky_weather.CloudCoverage;
  env.Cloudiness = sky_weather.CloudCoverage;
  env.PrecipitationIntensity = sky_weather.PrecipitationIntensity;
  env.WindStrength = sky_weather.WindStrength;
  env.WindDirection = sky_weather.WindDirection;
  horizon_boost = std::clamp(
      env.Cloudiness * 0.14f + env.PrecipitationIntensity * 0.1f, 0.0f, 0.35f);
  if (Render.AltitudeAdaptiveFog)
  {
    const float altitude = WorldRenderReadModel->GetAltitudeAboveTerrain();
    const float threshold =
        static_cast<float>(std::max(1, Render.AltitudeFogThresholdBlocks));
    horizon_boost += std::clamp(altitude / (threshold * 2.0f), 0.0f, 0.25f);
  }

  SkyGradientPass_.Draw(skyShader, skyColor, *WorldRenderReadModel, UnderwaterFogPass_,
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

  auto camera = WorldRenderReadModel->GetCurrentUserCamera();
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

  WeatherPass.Render(ctx, *WorldRenderReadModel);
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
  LegacyHudPass_.SetOverlayMargins(left, right, top);
}

void UGeometryEngine::RenderPerformanceText(int width_size, int height_size,
                                            double view_duration)
{
  if (!WorldRenderReadModel)
  {
    return;
  }
  PerformanceOverlayTimings timings;
  timings.DrawSceneMks = DurationDrawSceneMks;
  timings.WeatherStreakMks = DurationWeatherStreakMks;
  timings.WeatherParticleMks = DurationWeatherParticleMks;
  timings.SkyGradientMks = DurationSkyGradientMks;
  timings.ActiveWeatherParticles = WeatherPass.GetActiveParticleCount();
  timings.CreatureStats = CreatureDraw_.GetStats();
  LegacyHudPass_.RenderPerformanceText(textRenderer, *WorldRenderReadModel,
                                       width_size, height_size, view_duration,
                                       timings);
}

void UGeometryEngine::RenderCrosshair(int width_size, int height_size)
{
  LegacyHudPass_.RenderCrosshair(uiShader, width_size, height_size);
}

void UGeometryEngine::RenderSimpleText(int width_size, int height_size)
{
  if (!WorldInstance || !WorldRenderReadModel)
  {
    return;
  }
  LegacyHudPass_.RenderSimpleText(textRenderer, *WorldRenderReadModel,
                                  width_size, height_size);
}

void UGeometryEngine::RenderGameplayFeedback(int width, int height)
{
  LegacyHudPass_.RenderGameplayFeedback(
      textRenderer, uiShader, WorldInstance ? WorldRenderReadModel.get() : nullptr,
      width, height, DiagnosticAnimationSeconds);
}

void UGeometryEngine::RenderHotbarLabels(int width_size, int height_size)
{
  if (!WorldInstance || !WorldRenderReadModel)
  {
    return;
  }
  LegacyHudPass_.RenderHotbarLabels(textRenderer, *WorldRenderReadModel,
                                    width_size, height_size);
}

bool UGeometryEngine::InitPreviewBuffers()
{
  return LegacyHudPass_.InitPreviewBuffers(TextureCubeStorageInstance);
}

void UGeometryEngine::DestroyPreviewBuffers()
{
  LegacyHudPass_.DestroyPreviewBuffers();
}

void UGeometryEngine::RenderActiveObjectPreview(int width_size, int height_size)
{
  LegacyHudPass_.RenderActiveObjectPreview(
      defaultShader, WorldInstance ? WorldRenderReadModel.get() : nullptr,
      TextureCubeStorageInstance, width_size, height_size);
}

// Initialize static cube geometry buffers
bool UGeometryEngine::InitCubeBuffers()
{
  if (cubeVAO)
    return true;
  const GlVertexBufferScope restore;

  float cube_shift = 1.0f / 6.0f;
  const float vertices[] = {
      // Face 0 (NEAR)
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

  if (!cubeVAO.Create() || !cubeVBO.Create() || !cubeEBO.Create() ||
      !instanceVBO.Create())
  {
    DestroyCubeBuffers();
    return false;
  }

  glBindVertexArray(cubeVAO.Id());
  glBindBuffer(GL_ARRAY_BUFFER, cubeVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubeEBO.Id());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        reinterpret_cast<void *>(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  glBindBuffer(GL_ARRAY_BUFFER, instanceVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  const std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, sizeof(glm::mat4),
                          reinterpret_cast<void *>(i * vec4Size));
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
  if (faceVAO)
    return true;
  const GlVertexBufferScope restore;

  const float vertices[] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f,
  };
  const unsigned int indices[] = {0, 1, 2, 0, 2, 3};

  if (!faceVAO.Create() || !faceVBO.Create() || !faceEBO.Create() ||
      !instanceBlockVBO.Create())
  {
    DestroyFaceQuadBuffers();
    return false;
  }

  glBindVertexArray(faceVAO.Id());
  glBindBuffer(GL_ARRAY_BUFFER, faceVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, faceEBO.Id());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        reinterpret_cast<void *>(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  constexpr std::size_t kStride = sizeof(glm::mat4) + sizeof(float) * 4;
  glBindBuffer(GL_ARRAY_BUFFER, instanceBlockVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
  const std::size_t vec4Size = sizeof(glm::vec4);
  for (int i = 0; i < 4; ++i)
  {
    glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kStride,
                          reinterpret_cast<void *>(i * vec4Size));
    glEnableVertexAttribArray(2 + i);
    glVertexAttribDivisor(2 + i, 1);
  }
  glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, kStride,
                        reinterpret_cast<void *>(sizeof(glm::mat4)));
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
    instanceBlockVBO.Reset();
    FaceStoreCount = 0;
  }
  faceEBO.Reset();
  faceVBO.Reset();
  faceVAO.Reset();
}

void UGeometryEngine::DestroyCubeBuffers()
{
  cubeEBO.Reset();
  cubeVBO.Reset();
  if (instanceVBO)
  {
    instanceVBO.Reset();
    CubeStoreCount = 0;
  }
  cubeVAO.Reset();
}
bool UGeometryEngine::InitOutlineBuffers()
{
  return SelectionOutlinePass_.InitOutlineBuffers();
}

void UGeometryEngine::DestroyOutlineBuffers()
{
  SelectionOutlinePass_.DestroyOutlineBuffers();
}

void UGeometryEngine::DrawBoxWireframe(const glm::mat4 &mvp,
                                       const glm::vec4 &color)
{
  SelectionOutlinePass_.DrawBoxWireframe(outlineShader, mvp, color);
}

void UGeometryEngine::RenderBlockCrackOverlay()
{
  if (!WorldInstance || !WorldRenderReadModel)
  {
    return;
  }
  SelectionOutlinePass_.RenderBlockCrackOverlay(
      outlineShader, *WorldRenderReadModel, BlockCrackPass);
}

bool UGeometryEngine::InitOutlineHaloBuffers()
{
  return SelectionOutlinePass_.InitOutlineHaloBuffers();
}

void UGeometryEngine::DestroyOutlineHaloBuffers()
{
  SelectionOutlinePass_.DestroyOutlineHaloBuffers();
}

void UGeometryEngine::DrawOutlineHalo(const glm::mat4 &viewProj,
                                      const glm::ivec3 &cell, float widthPx,
                                      const glm::vec4 &color)
{
  SelectionOutlinePass_.DrawOutlineHalo(outlineShader, viewProj, cell, widthPx,
                                        color);
}

void UGeometryEngine::RenderChargeBar(int width_size, int height_size)
{
  LegacyHudPass_.RenderChargeBar(
      uiShader, WorldInstance ? WorldRenderReadModel.get() : nullptr,
      width_size, height_size);
}

void UGeometryEngine::RenderSelectionOutline()
{
  if (!WorldRenderReadModel)
  {
    return;
  }
  SelectionOutlinePass_.RenderSelectionOutline(
      outlineShader, *WorldRenderReadModel, LegacyHudPass_.GetOverlayUiScale());
}

void UGeometryEngine::RenderBiomeDebugOverlay()
{
  if (!WorldInstance || !WorldRenderReadModel)
  {
    return;
  }
  UBiomeDebugOverlayPass::Render(*WorldRenderReadModel, outlineShader,
                                 SelectionOutlinePass_);
}

MemberCallbackStorageSnapshot UGeometryEngine::InspectStoredLightCallbacks(UWorld &world,const AllocatorSourcePhase &phase,bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UGeometryEngine*>(this);known=known && WorldInstance.get()==&world;
  const auto *mesh_service = WorldRenderReadModel ? WorldRenderReadModel->TryGetMeshService() : nullptr;
  if (!mesh_service) return out;
  const auto &cache = mesh_service->GetCache(); const auto &fn = cache.PrepareRenderLight;
  const auto &sectionLightOwner = TerrainPass_.GetSectionLightOwner();
  CallbackStorageSnapshot prepare;prepare.cell=reinterpret_cast<uintptr_t>(&fn);prepare.capture_inline=sizeof(RenderPrepareLightCallback);prepare.present=bool(fn);prepare.supported=known;
  if(fn){const auto *target=fn.target<RenderPrepareLightCallback>();
    if(!target || !sectionLightOwner || target->owner.owner_before(sectionLightOwner) || sectionLightOwner.owner_before(target->owner))prepare.supported=false;
    else {prepare.requests=KnownCallbackRequestBytes<RenderPrepareLightCallback>(fn);prepare.owner=reinterpret_cast<uintptr_t>(sectionLightOwner.get());
      const auto address=reinterpret_cast<uintptr_t>(target),cell=reinterpret_cast<uintptr_t>(&fn);
      if((address>=cell && address-cell<sizeof(fn))!=(prepare.requests==0))prepare.supported=false;
      out.held_root=CaptureWeakRootStorage(target->owner,phase,known);prepare.supported=prepare.supported && out.held_root.supported;}
  }
  out.Set(MemberCallbackCell::PrepareLight,prepare);
  SetReferenceMemberCallback(out,MemberCallbackCell::PackedSwitch,&cache.OnPackedRepresentationSwitch,self.MakeStoredPackedSwitchCallback(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
