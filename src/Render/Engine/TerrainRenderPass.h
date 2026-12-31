#pragma once

#include "Core/Settings/RenderSettings.h"
#include "Gpu/GlHandle.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Camera/CullInputKey.h"
#include "Render/Engine/CrossGpuBackend.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/IUMeshGpuStore.h"
#include "Render/Engine/OpaquePackedExclusion.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Pipeline/GreedyShaderMode.h"
#include "Render/Pipeline/IUGreedyTransparentBackend.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class BoundSectionLightProbe;
class IUFluidSurfaceProvider;
class UAnimationClock;
class UChunkMeshCache;
class UFluidSurfaceMap;
class UMdiVertexPoolStore;
class UOpaqueDepthCapture;
class UShaderProgram;
class UTextureCube;
class UUnderwaterFogPass;
class UWorld;
class TerrainGpuBufferCensus;
class RenderImageCensus;
struct BlockDefinitionCatalog;
struct PackedOpaqueDrawTrace;

struct TerrainPassHost
{
  UWorld *WorldInstance{nullptr};
  IUWorldRenderReadModel *WorldReadModel{nullptr};
  const RenderSettings *Render{nullptr};
  UAnimationClock *AnimationClock{nullptr};
  UUnderwaterFogPass *UnderwaterFog{nullptr};
  UOpaqueDepthCapture *OpaqueDepth{nullptr};
  UFluidSurfaceMap *FluidMap{nullptr};
  IUFluidSurfaceProvider *FluidProvider{nullptr};
  std::shared_ptr<UShaderProgram> GreedyShader;
  std::shared_ptr<UShaderProgram> PackedGreedyShader;
  std::shared_ptr<UShaderProgram> CrossInstancedShader;
  std::vector<PackedOpaqueDrawTrace> *OpaquePackedTrace{nullptr};
  bool CaptureBoundLight{false};
  size_t *BoundLightCaptures{nullptr};
};

class UTerrainRenderPass : public IUGreedyTransparentBackend
{
public:
  UTerrainRenderPass();
  ~UTerrainRenderPass() override;

  void SetHost(const TerrainPassHost &host) { Host_ = host; }

  void EnsureRenderBackendsBound(
      const RenderSettings &render, UWorld *worldInstance,
      IUWorldRenderReadModel *worldReadModel,
      std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider);
  IUMeshGpuStore &MeshStore(
      const RenderSettings &render, UWorld *worldInstance,
      IUWorldRenderReadModel *worldReadModel,
      std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider);
  void RemoveCoord(glm::ivec3 coord, const RenderSettings &render,
                   UWorld *worldInstance,
                   IUWorldRenderReadModel *worldReadModel,
                   std::unique_ptr<IUFluidSurfaceProvider> &fluidSurfaceProvider);

  bool InitGreedyMeshBuffers();
  void DestroyGreedyMeshBuffers();
  void ResetWorldRenderState();
  void UnbindPhysicalLight(IUWorldRenderReadModel *worldReadModel);

  void WarmupGreedyGpuFromWorld(
      const std::map<size_t, UTextureCube> &textures,
      size_t &cachedInstanceCount, uint64_t &cachedMeshRevision,
      bool &blockBatchesValid);

  void DrawGreedyOpaqueBatches(
      const UChunkMeshCache &cache,
      const std::vector<GreedyBatchRef> &opaqueCutoutRefs, const glm::mat4 &vp,
      const glm::vec3 &cameraPos,
      const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
      uint64_t cullRevision);

  void DrawCrossInstancedBatches(
      const std::vector<CrossInstanceBatch> &batches, const glm::mat4 &vp,
      const std::map<size_t, UTextureCube> &textures, uint64_t meshRevision,
      uint64_t cullRevision);

  void DrawGreedyGpuBatches(GreedyGpuPassCache &cache, const glm::mat4 &vp,
                            const std::map<size_t, UTextureCube> &textures,
                            bool alphaCutout, bool transparentPass,
                            GreedyShaderMode mode, float shellAlphaThreshold);

  size_t DrawPackedGpuMeshes(
      const UChunkMeshCache &cache,
      const std::vector<GpuPackedChunkRef> &chunkRefs, const glm::mat4 &vp,
      const std::map<size_t, UTextureCube> &textures, bool transparentPass,
      GreedyShaderMode mode, float shellAlpha);

  void PrepareTransparent(const GreedyTransparentDrawContext &ctx) override;
  void DrawPreparedTransparent(GreedyShaderMode mode,
                               float shellAlpha) override;

  void ApplyFogUniforms(const std::shared_ptr<UShaderProgram> &shader,
                        const glm::vec3 &cameraPos,
                        bool applyBelowSurfaceFog = true);
  void ApplyGreedyEnvironmentUniforms(
      const std::shared_ptr<UShaderProgram> &shader);
  void ApplyGreedyChunkWeatherUniforms(
      const std::shared_ptr<UShaderProgram> &shader, glm::ivec3 chunkCoord);
  void SetGreedyShaderMode(const std::shared_ptr<UShaderProgram> &shader,
                           bool alphaCutout, bool transparentPass,
                           GreedyShaderMode mode, float shellAlphaThreshold);
  void SetBlockAnimUniforms(const std::shared_ptr<UShaderProgram> &shader,
                            BlockId blockId,
                            const std::map<size_t, UTextureCube> &textures,
                            const BlockDefinitionCatalog *catalog = nullptr);

  template <class Inspector>
  void InspectCatalogRoots(Inspector &out) const
  {
    GreedyGpuOpaque_.InspectCatalogRoots(out);
    GreedyGpuCutout_.InspectCatalogRoots(out);
    GreedyGpuTransparent_.InspectCatalogRoots(out);
    CrossGpuPass_.InspectCatalogRoots(out);
  }
  void InspectTerrainGpuBuffers(TerrainGpuBufferCensus &out) const;
  void InspectRenderImages(RenderImageCensus &out) const;

  const std::shared_ptr<SectionRenderLightBindings> &
  GetSectionLightOwner() const noexcept
  {
    return SectionLightOwner_;
  }
  const GreedyGpuPassCache &OpaquePass() const noexcept
  {
    return GreedyGpuOpaque_;
  }
  GreedyGpuPassCache &OpaquePass() noexcept { return GreedyGpuOpaque_; }
  const GreedyGpuPassCache &CutoutPass() const noexcept
  {
    return GreedyGpuCutout_;
  }
  GreedyGpuPassCache &CutoutPass() noexcept { return GreedyGpuCutout_; }
  const GreedyGpuPassCache &TransparentPass() const noexcept
  {
    return GreedyGpuTransparent_;
  }
  GreedyGpuPassCache &TransparentPass() noexcept
  {
    return GreedyGpuTransparent_;
  }
  const URenderBackendBundle &Backends() const noexcept
  {
    return RenderBackends_;
  }
  URenderBackendBundle &Backends() noexcept { return RenderBackends_; }
  bool IsPhysicalLightBound() const noexcept
  {
    return PhysicalLightPublicationBound_;
  }

private:
  struct ShaderPassSetup
  {
    glm::vec3 CameraPos{0.0f};
    bool PhysicalLight{false};
    bool PhysicalLightBound{false};
    bool OpaqueDepthGuard{false};
    bool RegionalWeatherMapBound{false};
  };

  bool EnsureRegionalWeatherMap(const glm::vec3 &cameraPos);
  void DestroyRegionalWeatherTexture();

  ShaderPassSetup BeginTerrainShaderPass(
      const std::shared_ptr<UShaderProgram> &shader, const glm::mat4 &vp,
      bool alphaCutout, bool transparentPass, GreedyShaderMode mode,
      float shellAlphaThreshold, bool bindOpaqueDepthGuard,
      bool useSurfaceSectionLight);

  bool ApplyOpaqueMdiCompactCull(UMdiVertexPoolStore &mdi,
                                 const UChunkMeshCache &cache,
                                 const glm::mat4 &vp,
                                 const glm::vec3 &cameraPos,
                                 uint64_t meshRevision, uint64_t cullRevision,
                                 bool drawSetStable);
  void RecordOpaquePoolAndCullTelemetry(UMdiVertexPoolStore *mdi,
                                        const glm::vec3 &cameraPos,
                                        bool opaqueCullSubmitted);
  void RecordOpaqueBackendTelemetry(double packedMs, size_t packedDrawn);

  bool RefreshSurfaceLight(
      const std::shared_ptr<SectionRenderLightBinding> &binding);
  bool PrepareDirectSurfaceLight(
      const GreedyGpuPassCache &cache, const GreedyGpuBatch &batch,
      bool transparentPass, bool physicalLight,
      std::array<uint32_t, 4> *observeWords = nullptr);
  void CaptureCpuBoundLight(const GreedyGpuBatch &batch,
                            const glm::vec3 &cameraPos, bool physicalLight,
                            std::optional<uint32_t> row,
                            uint32_t commandBuffer = 0);
  void NoteSurfaceSubmit(unsigned path, const GreedyGpuBatch &batch,
                         bool physicalLight);

  void DrawGreedyMdiLoop(GreedyGpuPassCache &cache, IUMeshGpuStore &store,
                         const glm::mat4 &vp, const glm::vec3 &cameraPos,
                         const std::map<size_t, UTextureCube> &textures,
                         const BlockDefinitionCatalog *blockCatalog,
                         bool alphaCutout, bool transparentPass,
                         GreedyShaderMode mode, bool physicalLight,
                         bool regionalWeather, bool fluidTrace,
                         bool fluidMarker, bool genericDrawWindow,
                         bool gpuDrawWitnessWindow,
                         const glm::vec3 &drawWitnessCamPos,
                         bool &lightDrawTableBound, uint64_t &drawCmds,
                         uint64_t &fluidDrawCalls, uint64_t &fluidDrawIndices);
  void DrawGreedyDirectLoop(GreedyGpuPassCache &cache, IUMeshGpuStore &store,
                            const glm::mat4 &vp, const glm::vec3 &cameraPos,
                            const std::map<size_t, UTextureCube> &textures,
                            const BlockDefinitionCatalog *blockCatalog,
                            bool alphaCutout, bool transparentPass,
                            GreedyShaderMode mode, bool physicalLight,
                            bool regionalWeather, bool fluidTrace,
                            bool fluidMarker, bool gpuDrawWitnessWindow,
                            const glm::vec3 &drawWitnessCamPos,
                            uint64_t &drawCmds, uint64_t &fluidDrawCalls,
                            uint64_t &fluidDrawIndices);

  TerrainPassHost Host_{};
  UGlVao GreedyMeshVao_;
  UGlBuffer GreedyMeshVbo_;
  UGlBuffer GreedyMeshEbo_;
  URenderBackendBundle RenderBackends_;
  UCrossGpuBackend CrossGpuBackend_;
  GreedyGpuPassCache GreedyGpuOpaque_;
  GreedyGpuPassCache GreedyGpuCutout_;
  GreedyGpuPassCache GreedyGpuTransparent_;
  CrossGpuPassCache CrossGpuPass_;
  std::shared_ptr<SectionRenderLightBindings> SectionLightOwner_;
  std::unique_ptr<BoundSectionLightProbe> BoundLightProbe_;
  bool PhysicalLightPublicationBound_{false};
  uint64_t CrossPhysicalDrawCount_{0};
  uint64_t PackedPhysicalDrawCount_{0};
  std::array<uint64_t, 3> SurfacePhysicalDrawCounts_{};

  std::vector<GreedyBatchRef> CachedTransparentSortedRefs_;
  uint64_t CachedTransparentSortRevision_{0};
  uint64_t CachedTransparentMeshRevision_{0};
  uint64_t CachedTransparentRefFingerprint_{0};
  std::vector<GreedyBatchRef> CachedOpaqueSortedRefs_;
  uint64_t CachedOpaqueDrawFingerprint_{0};
  uint64_t CachedOpaqueRawFingerprint_{0};
  uint64_t CachedOpaqueMeshRevision_{0};
  uint64_t CachedOpaqueCullRevision_{0};
  uint64_t CachedOpaqueContentEpoch_{0};
  bool CachedOpaqueHasCutout_{false};
  bool CachedOpaqueRawValid_{false};
  CullInputKey CachedOpaqueCullInputKey_{};
  glm::ivec2 CachedOpaqueCullFocusXZ_{0};
  bool CachedOpaqueCullFocusValid_{false};
  uint32_t OpaqueCullFrameParity_{0};
  uint64_t CachedOpaqueCmdTotal_{0};
  uint64_t CachedOpaqueAabbWouldOn_{0};
  uint64_t CachedOpaqueCmdOn_{0};
  uint64_t CachedOpaqueCmdOnPrev_{0};
  bool CachedOpaqueCmdOnValid_{false};
  int CachedOpaqueCullVbFocusN_{0};
  int CachedOpaqueCullVbStalledN_{0};
  bool CachedOpaqueCullVbValid_{false};
  int CachedOpaqueCullVbDeltaStreak_{0};
  CullInputKey CachedTransparentCullInputKey_{};
  glm::ivec2 CachedTransparentCullFocusXZ_{0};
  bool CachedTransparentCullFocusValid_{false};
  uint32_t TransparentCullFrameParity_{0};
  uint64_t CachedTransparentCmdOn_{0};
  uint64_t CachedTransparentCmdOnPrev_{0};
  bool CachedTransparentCmdOnValid_{false};
  int CachedTransparentPrevCmdReorderN_{0};

  glm::mat4 PreparedTransparentVp_{1.0f};
  const std::map<size_t, UTextureCube> *PreparedTransparentTextures_{nullptr};
  const UChunkMeshCache *PreparedTransparentCache_{nullptr};

  unsigned int RegionalWeatherTex_{0};
  int RegionalWeatherGridSize_{0};
  glm::ivec2 RegionalWeatherOriginChunk_{0, 0};
  uint64_t RegionalWeatherCachedBucket_{0};
  const void *RegionalWeatherCachedOwner_{nullptr};
  bool RegionalWeatherValid_{false};
  std::vector<uint8_t> RegionalWeatherPixels_;

  std::unordered_map<glm::ivec3, WeatherSample, IVec3Hash>
      ChunkWeatherSamplesForFrame_;
  uint64_t CachedChunkWeatherFrame_{0};
  bool ChunkWeatherFrameValid_{false};

  std::vector<GreedyBatchRef> FrameSolidRefs_;
  std::vector<GreedyBatchRef> FrameCutoutRefs_;
  std::vector<GreedyBatchRef> FrameOpaqueDrawRefs_;
  std::unordered_map<glm::ivec3, bool, IVec3Hash> FrameCrossReadyCache_;
  std::vector<uint8_t> FrameCrossSelection_;
  std::vector<CrossInstanceBatch> FrameCrossFilteredBatches_;
  PackedOpaqueExclusionResult FramePackedExclusion_;
  std::vector<SectionLightDrawTable::Words> FrameLightRows_;
  std::vector<uint8_t> FrameResidentLightRows_;
  std::unordered_set<const SectionRenderLightBinding *> FrameRefreshedLight_;
  std::vector<DrawElementsIndirectCommand> FrameIndirectCmds_;
};

} // namespace cutum
