#ifndef GEOMETRYENGINE_H
#define GEOMETRYENGINE_H

#include "Core/Memory/MemberCallbackStorage.h"
#include "Core/Memory/RootStorageSource.h"

#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureRenderStats.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Game/Interfaces/IUGameContent.h"
#include "Render/Engine/CreatureDrawPass.h"

// GLEW will be included in .cpp file after GLFW initialization
// Forward declaration for OpenGL Types
typedef unsigned int GLuint;
typedef float GLfloat;
typedef int GLint;

#include "App/Settings/RenderSettings.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Blocks/BlockBreakFxPass.h"
#include "Render/Blocks/BlockCrackOverlayPass.h"
#include "Render/Camera/CullInputKey.h"
#include "Render/Effects/InfluenceFxPass.h"
#include "Render/Engine/AnimationClock.h"
#include "Render/Engine/CrossGpuBackend.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/IUFluidSurfaceProvider.h"
#include "Render/Engine/RenderOverlayQuad.h"
#include "Render/Engine/IUMeshGpuStore.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/SkyGradientPass.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/UnderwaterFogPass.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Pipeline/GreedyShaderMode.h"
#include "Render/Pipeline/IUGreedyTransparentBackend.h"
#include "Render/Pipeline/OpaqueDepthCapture.h"
#include "Render/Primitives/CubeGL.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "Render/Weather/WeatherRenderPass.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Math/GridMath.h"
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{

class IUGameContent;
class UCreatureTextureStorage;
class UWorld;
class BoundSectionLightProbe;
struct BoundSectionLightCapture;

// Structure for batch rendering
struct RenderBatch
{
  GLuint textureID; // Replace QOpenGLTexture with GLuint
  size_t blockTypeId{0};
  std::vector<glm::mat4> ModelMatrices; // Per-instance model (blocks)
  std::vector<float> faceIndices;
  std::vector<glm::vec2> quadSizes;
};

/// Per-chunk evidence for the last opaque packed fallback submission. The
/// pixel probe uses this to distinguish packed residency from actual draw
/// calls for a ray-mapped chunk.
struct PackedDrawRangeWitness
{
  uint32_t quad_buffer{0};
  uint64_t first_quad{0};
  uint32_t quad_count{0};
  int32_t material_id{-1};
  uint64_t slot_generation{0};
  std::shared_ptr<const BoundSectionLightCapture> bound_light;
};

struct PackedOpaqueDrawTrace
{
  std::vector<PackedDrawRangeWitness> drawn_ranges;
  glm::ivec3 coord{0};
  uint8_t selected{0};
  uint8_t draw_path_ready{0};
  uint8_t slot_present{0};
  uint8_t slice_ready{0};
  uint16_t opaque_range_count{0};
  uint16_t texture_ready_range_count{0};
  uint16_t draw_call_count{0};
  uint16_t missing_texture_entry_count{0};
  uint16_t zero_texture_id_range_count{0};
  int32_t first_opaque_range_block_id{-1};
  int32_t first_missing_texture_block_id{-1};
  int32_t first_zero_texture_id_block_id{-1};
  uint32_t slot_quad_count{0};
  uint32_t opaque_range_quad_count{0};
  uint32_t drawn_quad_count{0};
  uint32_t drawn_index_count{0};
};

class UGeometryEngine : public IUGreedyTransparentBackend
{
public:
  template<class Inspector> void InspectCatalogDomain(Inspector &out) const {
    out.TextureBases(TextureBaseStorageInstance);out.TextureCubes(TextureCubeStorageInstance);out.World(WorldInstance.get());
  }
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const {
    GreedyGpuOpaque.InspectCatalogRoots(out);GreedyGpuCutout.InspectCatalogRoots(out);
    GreedyGpuTransparent.InspectCatalogRoots(out);CrossGpuPass.InspectCatalogRoots(out);
  }
  void InspectTerrainGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectActorGpuBuffers(class TerrainGpuBufferCensus &out) const { CreatureDraw_.InspectGpuBuffers(out); }
  void InspectGeometryGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectEffectsGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectRenderImages(class RenderImageCensus &out) const;
  MemberCallbackStorageSnapshot InspectStoredLightCallbacks(UWorld &world,const AllocatorSourcePhase &phase,bool known) const noexcept;
  const UWorld *GetWorldForStorage() const noexcept {return WorldInstance.get();}
  const std::shared_ptr<UWorld> &GetWorldRootForStorage() const noexcept {return WorldInstance;}
  const std::shared_ptr<SectionRenderLightBindings> &GetSectionLightRootForStorage() const noexcept {return SectionLightOwner;}
  UGeometryEngine(std::shared_ptr<UWorld> world,
                  std::shared_ptr<UTextureBaseStorage> texture_base_storage,
                  std::shared_ptr<UTextureCubeStorage> texture_cube_storage,
                  std::shared_ptr<UTextRenderer> text_renderer = nullptr);
  virtual ~UGeometryEngine();

  bool InitEngine();
  bool InitShaders();

  /// Distance-fog pass state (smoothed fog color etc.); the creature pass
  /// reads it so mobs fade into the same horizon color as the terrain.
  const UUnderwaterFogPass &GetUnderwaterFogPass() const
  {
    return UnderwaterFogPass_;
  }

  void Paint(int width_size, int height_size, double view_duration);
  /// Opt-in diagnostic capture, consumed by the next opaque render.
  void RequestDiagnosticPixelProbe() { DiagnosticPixelProbePending_ = true; }

  // Methods for sky color management
  void SetSkyColor(float r, float g, float b, float a = 1.0f);
  void SetSkyColor(const glm::vec4 &color); // Replace QVector4D with glm::vec4
  glm::vec4 GetSkyColor() const;            // Replace QVector4D with glm::vec4
  void SetGradientSky(bool useGradient);
  bool IsGradientSky() const;
  void DrawSkyGradient();
  void WarmupGreedyGpuFromWorld();
  void ResetWorldRenderState();

  // Debug/Logging
  void SetVerboseLogging(bool enabled) { VerboseLogging = enabled; }

  // HUD toggles
  void SetShowHud(bool enabled) { ShowHud = enabled; }
  void SetShowCrosshair(bool enabled) { ShowCrosshair = enabled; }
  /// Effective GUI scale (auto * user) for the crosshair and charge bar.
  void SetOverlayUiScale(float scale)
  {
    OverlayUiScale = scale > 0.f && scale < 8.f ? scale : 1.f;
  }
  void SetShowPerformance(bool enabled) { ShowPerformance = enabled; }
  bool GetShowHud() const { return ShowHud; }
  bool GetShowCrosshair() const { return ShowCrosshair; }
  bool GetShowPerformance() const { return ShowPerformance; }
  void SetOverlayMargins(int left, int right, int top);

  void ShowTransientMessage(const std::string &msg, double seconds);
  void RenderGameplayFeedback(int width, int height);

  /// Debug: GL texture id for block greedy/cross draw (0 if missing).
  GLuint InspectBlockGpuTexture(BlockId block_id,
                                bool *map_has_entry = nullptr) const;

  /// Unit cube wireframe (1x1 centered) with given MVP and color.
  void DrawBoxWireframe(const glm::mat4 &mvp, const glm::vec4 &color);

  void
  SetCreatureTextureStorage(std::shared_ptr<UCreatureTextureStorage> storage);
  void SetGameContent(const IUGameContent *content) { GameContent = content; }
  const IUGameContent *GetGameContent() const { return GameContent; }
  std::shared_ptr<UCreatureTextureStorage> GetCreatureTextureStorage() const
  {
    return CreatureTextureStorage;
  }
  void SetRenderSettings(const RenderSettings &settings);
  const RenderSettings &GetRenderSettings() const { return Render; }
  UTextRenderer *GetTextRenderer() const { return textRenderer.get(); }
  const std::shared_ptr<UWorld> &GetWorld() const { return WorldInstance; }
  void InvalidateBlockBatchCache() { BlockBatchesValid = false; }
  const CreatureRenderStats &GetCreatureRenderStats() const
  {
    return CreatureDraw_.GetStats();
  }
  void InspectVisualAssets(VisualAssetCensus &census) const
  {
    CreatureDraw_.InspectVisualAssets(census);
  }
  CreatureDrawQueue &GetCreatureDrawQueue()
  {
    return CreatureDraw_.GetDrawQueue();
  }
  std::shared_ptr<UShaderManager> GetShaderManager() const
  {
    return shaderManager;
  }

  /// Updates sky tint and fluid fog state from the camera; call before glClear.
  void PrepareFrameRendering();
  UFluidSurfaceMap *BorrowFluidMediumForStreaming(const UWorld *world);

  /// Drop weather/sky quality when present stall (swap_wait) is high.
  PerformancePreset EffectiveWeatherPreset() const;

  void PrepareTransparent(const GreedyTransparentDrawContext &ctx) override;
  void DrawPreparedTransparent(GreedyShaderMode mode,
                               float shellAlpha) override;

private:
  auto MakeStoredPackedSwitchCallback();
  friend struct CallbackRootSourceProbe;
  friend struct GeometryGpuStorageProbe;
  friend struct DynamicMeshStorage;
  friend struct EffectsGpuStorageProbe;

  bool DiagnosticPixelProbePending_{false};
  // Static cube geometry (one VAO/VBO/EBO reused for all cubes)
  bool InitCubeBuffers();
  void DestroyCubeBuffers();
  bool InitFaceQuadBuffers();
  void DestroyFaceQuadBuffers();
  bool InitGreedyMeshBuffers();
  void DestroyGreedyMeshBuffers();
  void SetBlockAnimUniforms(const std::shared_ptr<UShaderProgram> &shader,
                            BlockId blockId,
                            const std::map<size_t, UTextureCube> &textures);
  void ApplyFogUniforms(const std::shared_ptr<UShaderProgram> &shader,
                        const glm::vec3 &cameraPos,
                        bool applyBelowSurfaceFog = true);
  void ApplyGreedyEnvironmentUniforms(
      const std::shared_ptr<UShaderProgram> &shader);
  void ApplyGreedyChunkWeatherUniforms(
      const std::shared_ptr<UShaderProgram> &shader,
      glm::ivec3 chunk_coord);
  void RenderFluidOverlay(int width, int height);
  void RenderWeatherOverlay(int width, int height);
  GLuint cubeVAO = 0;
  GLuint cubeVBO = 0;
  GLuint cubeEBO = 0;
  GLuint faceVAO = 0;
  GLuint faceVBO = 0;
  GLuint faceEBO = 0;
  GLuint greedyMeshVAO = 0;
  GLuint greedyMeshVBO = 0;
  GLuint greedyMeshEBO = 0;
  GLuint instanceVBO = 0;      // instance buffer for per-instance MVP (cubes)
  GLuint instanceBlockVBO = 0; // interleaved model + faceIndex (blocks)
  size_t CubeStoreCount{}, FaceStoreCount{};
  GLuint cubeDrawVAO = 0;      // VAO used for DrawCube path (UCubeGL VBO/EBO)
  GLuint previewVAO = 0, previewVBO = 0, previewEBO = 0; // Preview cube buffers
  GLuint previewTexture = 0;                             // Preview texture
  GLuint outlineVAO = 0, outlineVBO = 0, outlineEBO = 0;
  GLuint crosshairVAO = 0, crosshairVBO = 0;
  /// Contrast halo around the selection outline (thin prisms on the 12 cube
  /// edges, rebuilt per draw so the width stays a few pixels at any range).
  GLuint outlineHaloVAO = 0, outlineHaloVBO = 0, outlineHaloEBO = 0;
  /// Throw / bow charge bar under the crosshair (or the iso cursor).
  GLuint chargeBarVAO = 0, chargeBarVBO = 0;
  /// Effective GUI scale for screen-space overlays (crosshair, charge bar).
  float OverlayUiScale{1.f};
  bool EnsureCubeDrawVAO();
  bool InitOutlineHaloBuffers();
  void DestroyOutlineHaloBuffers();
  void DrawOutlineHalo(const glm::mat4 &viewProj, const glm::ivec3 &cell,
                       float widthPx, const glm::vec4 &color);
  bool InitOutlineBuffers();
  void DestroyOutlineBuffers();
  void RenderSelectionOutline();
  void RenderBlockCrackOverlay();
  void RenderBiomeDebugOverlay();

  void DrawCubeGeometry();
  void DrawCube(std::shared_ptr<UCube> icube,
                GLuint texture); // Replace QOpenGLTexture with GLuint
  void DrawSkyGradientSimple();  // Simple version without VBO

  // New optimized methods
  bool PrepareRenderBatchesFromBlocks(
      const std::vector<const BlockInstance *> &instances,
      const std::map<size_t, UTextureCube> &textures, uint64_t revision, bool allowReuse);
  void RenderBatches(
      const glm::mat4 &mvp_matrix); // Replace QMatrix4x4 with glm::mat4
  void
  DrawBatch(const RenderBatch &batch,
            const glm::mat4 &mvp_matrix); // Replace QMatrix4x4 with glm::mat4
  // Methods for text rendering
  void RenderPerformanceText(int width_size, int height_size,
                             double view_duration);

  // Method for crosshair rendering
  void RenderCrosshair(int width_size, int height_size);
  // Throw / bow charge bar (HUD); nothing while not charging.
  void RenderChargeBar(int width_size, int height_size);

  // Method for simple 2D text rendering
  void RenderSimpleText(int width_size, int height_size);

private:
  // OpenGL uniform locations and values
  GLint alphaUniformLocation;
  GLfloat alpha;

  // UI helpers
  void RenderActiveObjectPreview(int width_size, int height_size);
  void RenderHotbarLabels(int width_size, int height_size);
  bool InitPreviewBuffers();
  void DestroyPreviewBuffers();

  std::shared_ptr<UShaderManager> shaderManager; // Replace QOpenGLShaderProgram
  std::shared_ptr<UShaderProgram> defaultShader;
  std::shared_ptr<UShaderProgram> skyShader;  // Shader for sky
  std::shared_ptr<UShaderProgram> uiShader;   // Shader for UI elements
  std::shared_ptr<UShaderProgram> TextShader; // Shader for text
  std::shared_ptr<UShaderProgram>
      instancedShader; // Instanced cubes (legacy blocks)
  std::shared_ptr<UShaderProgram>
      instancedFaceShader; // Instanced greedy face quads
  std::shared_ptr<UShaderProgram>
      greedyShader; // Greedy world mesh (UV in fragment shader)
  std::shared_ptr<UShaderProgram>
      packedGreedyShader; // GPU packed-quad vertex pulling path
  std::shared_ptr<UShaderProgram>
      crossInstancedShader; // Instanced cross vegetation sprites
  std::shared_ptr<UShaderProgram> overlayShader;
  std::shared_ptr<UShaderProgram>
      outlineShader; // Shader for block selection outline
  RenderOverlayQuad OverlayQuad;

  std::shared_ptr<UTextureBaseStorage> TextureBaseStorageInstance;
  std::shared_ptr<UTextureCubeStorage> TextureCubeStorageInstance;
  std::shared_ptr<UCreatureTextureStorage> CreatureTextureStorage;
  std::shared_ptr<UWorld> WorldInstance;
  std::unique_ptr<IUWorldRenderReadModel> WorldRenderReadModel;
  const IUGameContent *GameContent{nullptr};
  std::shared_ptr<UTextRenderer> textRenderer;

  // performance data
  double DurationDrawSceneMks;
  double DurationWeatherStreakMks{0.0};
  double DurationWeatherParticleMks{0.0};
  double DurationSkyGradientMks{0.0};

  // Sky color
  glm::vec4 skyColor; // Replace QVector4D with glm::vec4
  glm::vec3 BaseSkyColor{0.5f, 0.7f, 1.0f};
  std::unique_ptr<IUFluidSurfaceProvider> FluidSurfaceProvider;
  UFluidSurfaceMap &FluidMap()
  {
    if (!FluidSurfaceProvider)
    {
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
      FluidSurfaceProvider = std::make_unique<UCpuFluidSurfaceMap>();
#else
      FluidSurfaceProvider = std::make_unique<UGpuFluidSurfaceMap>();
#endif
    }
    return FluidSurfaceProvider->Map();
  }
  UUnderwaterFogPass UnderwaterFogPass_;
  USkyGradientPass SkyGradientPass_;
  UOpaqueDepthCapture OpaqueDepthCapture;
  UWeatherRenderPass WeatherPass;
  UBlockCrackOverlayPass BlockCrackPass;
  UBlockBreakFxPass BlockBreakFx;
  UInfluenceFxPass InfluenceFx;
  glm::vec3 OverlayTintColor{0.0f};
  float OverlayTintAlpha{0.0f};
  BlockId OverlayBlockId{BLOCK_AIR};
  bool useGradientSky; // Use gradient sky

  // Logging
  bool VerboseLogging = false;

  // HUD toggles
  bool ShowHud = true;
  bool ShowCrosshair = true;
  bool ShowPerformance = false;
  int OverlayMarginLeft{10};
  int OverlayMarginRight{10};
  int OverlayMarginTop{30};
  int OverlayMarginBottom{20};

  // Rendering optimization
  std::vector<RenderBatch> renderBatches;
  size_t CachedInstanceCount{0};
  uint64_t CachedMeshRevision{0};
  bool BlockBatchesValid{false};
  RenderSettings Render;
  UAnimationClock AnimationClock;

  UCreatureDrawPass CreatureDraw_;
  URenderBackendBundle RenderBackends;
  UCrossGpuBackend CrossGpuBackend;
  GreedyGpuPassCache GreedyGpuOpaque;
  GreedyGpuPassCache GreedyGpuCutout;
  GreedyGpuPassCache GreedyGpuTransparent;
  std::vector<PackedOpaqueDrawTrace> LastOpaquePackedDrawTrace;
  CrossGpuPassCache CrossGpuPass;
  std::shared_ptr<SectionRenderLightBindings> SectionLightOwner;
  std::unique_ptr<BoundSectionLightProbe> BoundLightProbe_;
  bool CaptureBoundLight_{false};
  size_t BoundLightCaptures_{0};
  bool PhysicalLightPublicationBound_{false};
  uint64_t CrossPhysicalDrawCount_{0};
  uint64_t PackedPhysicalDrawCount_{0};
  std::array<uint64_t, 3> SurfacePhysicalDrawCounts_{};
  std::vector<GreedyBatchRef> CachedTransparentSortedRefs;
  uint64_t CachedTransparentSortRevision{0};
  uint64_t CachedTransparentMeshRevision{0};
  uint64_t CachedTransparentRefFingerprint{0};
  /// Phase 5.1 T4: skip opaque by_block_id sort when draw set unchanged.
  std::vector<GreedyBatchRef> CachedOpaqueSortedRefs;
  uint64_t CachedOpaqueDrawFingerprint{0};
  /// Phase 5.3.4 / audit M06: skip ApplyGpuCompactCull when CullInputKey stable.
  CullInputKey CachedOpaqueCullInputKey{};
  glm::ivec2 CachedOpaqueCullFocusXZ{0};
  bool CachedOpaqueCullFocusValid{false};
  uint32_t OpaqueCullFrameParity{0};
  uint64_t CachedOpaqueCmdTotal{0};
  uint64_t CachedOpaqueAabbWouldOn{0};
  uint64_t CachedOpaqueCmdOn{0};
  uint64_t CachedOpaqueCmdOnPrev{0};
  bool CachedOpaqueCmdOnValid{false};
  /// Phase 5.7R4: prior-frame VB for cull vb_edge transition (not plateau).
  int CachedOpaqueCullVbFocusN{0};
  int CachedOpaqueCullVbStalledN{0};
  bool CachedOpaqueCullVbValid{false};
  int CachedOpaqueCullVbDeltaStreak{0};
  /// Phase 5.7R7.2 / audit M06: transparent compact-cull reuse caches.
  CullInputKey CachedTransparentCullInputKey{};
  glm::ivec2 CachedTransparentCullFocusXZ{0};
  bool CachedTransparentCullFocusValid{false};
  uint32_t TransparentCullFrameParity{0};
  uint64_t CachedTransparentCmdOn{0};
  uint64_t CachedTransparentCmdOnPrev{0};
  bool CachedTransparentCmdOnValid{false};
  /// Sysreset v4 hitch C: prior-frame transparent_cmd_reorder_n for resort skip.
  int CachedTransparentPrevCmdReorderN{0};
  glm::mat4 PreparedTransparentVp{};
  const std::map<size_t, UTextureCube> *PreparedTransparentTextures{nullptr};
  IUMeshGpuStore &MeshStore();
  void EnsureRenderBackendsBound();
  bool PackedRepresentationSwitchBound_{false};
  std::unordered_map<glm::ivec3, WeatherSample, IVec3Hash>
      ChunkWeatherSamplesForFrame;
  uint64_t CachedChunkWeatherFrame{0};
  bool ChunkWeatherFrameValid{false};
  void DrawGreedyOpaqueBatches(
      const UChunkMeshCache &cache,
      const std::vector<GreedyBatchRef> &opaqueCutoutRefs, const glm::mat4 &vp,
      const glm::vec3 &cameraPos,
      const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
      uint64_t cullRevision);
  void DrawCrossInstancedBatches(const std::vector<CrossInstanceBatch> &batches,
                                 const glm::mat4 &vp,
                                 const std::map<size_t, UTextureCube> &textures,
                                 uint64_t meshRevision, uint64_t cullRevision);
  void SetGreedyShaderMode(const std::shared_ptr<UShaderProgram> &shader,
                           bool alphaCutout, bool transparentPass,
                           GreedyShaderMode mode, float shellAlphaThreshold);
  void DrawGreedyGpuBatches(GreedyGpuPassCache &cache,
                            const glm::mat4 &vp,
                            const std::map<size_t, UTextureCube> &textures,
                            bool alphaCutout, bool transparentPass,
                            GreedyShaderMode mode, float shellAlphaThreshold);
  size_t DrawPackedGpuMeshes(const UChunkMeshCache &cache,
                             const std::vector<GpuPackedChunkRef> &chunk_refs,
                             const glm::mat4 &vp,
                             const std::map<size_t, UTextureCube> &textures,
                             bool transparent_pass, GreedyShaderMode mode,
                             float shell_alpha);

  const UChunkMeshCache *PreparedTransparentCache{nullptr};

  std::string TransientMessage;
  double TransientMessageUntil{0.0};
};

} // namespace cutum

#endif // GEOMETRYENGINE_H
