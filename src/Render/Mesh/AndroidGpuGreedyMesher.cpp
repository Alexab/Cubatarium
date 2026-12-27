#include "Render/Mesh/AndroidGpuGreedyMesher.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Gl/ComputeProgram.h"
#include "Render/Gl/ComputeScratchBuffers.h"
#include "Render/GlIncludes.h"
#include "Render/Mesh/FaceMaskComputeSource.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "Render/Mesh/GreedyFaceBatchBuilder.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/MeshLightSampling.h"
#include "glog/logging.h"
#include <cstring>
#include <unordered_map>
#include <vector>

namespace cutum
{
namespace
{

struct AndroidMaskState
{
  UComputeProgram Program;
  GLuint OccSsbo{0};
  GLuint MaskSsbo{0};
  const void *OwnerContext{nullptr};
  bool InitAttempted{false};

  void Destroy()
  {
    const void *current = CurrentComputeContext();
    if (OwnerContext && current == OwnerContext)
    {
      if (OccSsbo != 0)
      {
        glDeleteBuffers(1, &OccSsbo);
      }
      if (MaskSsbo != 0)
      {
        glDeleteBuffers(1, &MaskSsbo);
      }
      Program.Destroy();
    }
    else
    {
      // Context was already torn down; detach handles without issuing GL calls.
      (void)Program.Release();
    }
    OccSsbo = 0;
    MaskSsbo = 0;
    OwnerContext = nullptr;
    InitAttempted = false;
  }
};

AndroidMaskState &MaskState()
{
  static AndroidMaskState s;
  return s;
}

bool EnsureAndroidMaskCompute()
{
  auto &s = MaskState();
  const void *current = CurrentComputeContext();
  if (!current)
  {
    return false;
  }
  if (s.OwnerContext && s.OwnerContext != current)
  {
    s.Destroy();
  }
  if (s.InitAttempted)
  {
    return s.Program.Valid();
  }
  s.InitAttempted = true;
  s.OwnerContext = current;
  const RenderBackendCaps &caps = GetActiveRenderBackendCaps();
  if (!caps.HasCompute || !caps.HasSsbo)
  {
    return false;
  }
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  const auto source = FaceMaskComputeSource(true);
#else
  const auto source =
      FaceMaskComputeSource(caps.Platform == RenderPlatformKind::Android);
#endif
  if (!s.Program.CompileSource(source.c_str()))
    return false;
  glGenBuffers(1, &s.OccSsbo);
  glGenBuffers(1, &s.MaskSsbo);
  return s.Program.Valid() && s.OccSsbo != 0 && s.MaskSsbo != 0;
}

bool TryGpuFaceMaskExtract(const ChunkMeshSnapshot &snapshot,
                           UBlockRegistry &registry,
                           std::vector<uint32_t> &out_masks)
{
  if (!EnsureAndroidMaskCompute())
  {
    return false;
  }
  auto &s = MaskState();
  std::vector<uint32_t> occ_words;
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  BuildPaddedFaceVisibility(snapshot, registry, catalog.get(), occ_words);
  const uint32_t volume = static_cast<uint32_t>(CHUNK_VOLUME);
  out_masks.assign(volume, 0);

  glBindBuffer(GL_SHADER_STORAGE_BUFFER, s.OccSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(occ_words.size() * sizeof(uint32_t)),
               occ_words.data(), GL_DYNAMIC_DRAW);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, s.MaskSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(volume * sizeof(uint32_t)), nullptr,
               GL_DYNAMIC_READ);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, s.OccSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, s.MaskSsbo);
  glUseProgram(s.Program.Program());
  glUniform1ui(glGetUniformLocation(s.Program.Program(), "volume"), volume);
  glUniform1ui(glGetUniformLocation(s.Program.Program(), "side"),
               static_cast<uint32_t>(CHUNK_SIZE));
  glUniform1ui(glGetUniformLocation(s.Program.Program(), "pad"),
               static_cast<uint32_t>(kGpuFaceVisibilityPad));
  glDispatchCompute((volume + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

  glBindBuffer(GL_SHADER_STORAGE_BUFFER, s.MaskSsbo);
  void *mapped =
      glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0,
                       static_cast<GLsizeiptr>(volume * sizeof(uint32_t)),
                       GL_MAP_READ_BIT);
  if (mapped)
  {
    std::memcpy(out_masks.data(), mapped, volume * sizeof(uint32_t));
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
  }
  else
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                       static_cast<GLsizeiptr>(volume * sizeof(uint32_t)),
                       out_masks.data());
#else
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    glUseProgram(0);
    return false;
#endif
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  glUseProgram(0);
  // Pack-time / deferred main-thread readback only — not cruise hot-path
  // gpu_mask_readback telemetry (UGpuGreedyMesher counter stays 0).
  return true;
}

bool QuadsToBatches(const std::vector<GreedyQuad> &quads,
                    UBlockRegistry &registry, glm::ivec3 coord,
                    std::vector<GreedyMeshBatch> &out_batches,
                    const BlockDefinitionCatalog *catalog)
{
  return BuildGreedyFaceBatches(quads, registry, coord, out_batches, catalog);
}

} // namespace

UAndroidGpuGreedyMesher::UAndroidGpuGreedyMesher() = default;
UAndroidGpuGreedyMesher::~UAndroidGpuGreedyMesher() { MaskState().Destroy(); }

void UAndroidGpuGreedyMesher::ResetGpuResources() { MaskState().Destroy(); }

std::vector<GreedyQuad>
UAndroidGpuGreedyMesher::BuildChunkMesh(const UBlockWorld &world,
                                        glm::ivec3 chunk_coord,
                                        UBlockRegistry &registry,
                                        const BlockDefinitionCatalog *catalog)
{
  return Cpu.BuildChunkMesh(world, chunk_coord, registry, catalog);
}

std::vector<GreedyQuad>
UAndroidGpuGreedyMesher::BuildChunkMesh(const ChunkMeshSnapshot &snapshot,
                                        UBlockRegistry &registry,
                                        const BlockDefinitionCatalog *catalog)
{
  return Cpu.BuildChunkMesh(snapshot, registry, catalog);
}

bool UAndroidGpuGreedyMesher::CanDeferGpuExtract(
    const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
    const BlockDefinitionCatalog *catalog) const
{
  const RenderBackendCaps &caps = GetActiveRenderBackendCaps();
  if (!caps.AllowAndroidGpu)
  {
    return false;
  }
  if (catalog)
  {
    return SnapshotIsGpuExtractEligible(snapshot, catalog);
  }
  return SnapshotIsGpuExtractEligible(snapshot, registry);
}

bool UAndroidGpuGreedyMesher::TryExtractOpaqueToBatches(
    const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
    glm::ivec3 coord, std::vector<GreedyMeshBatch> &out_batches,
    bool deferred_no_gpu_readback, bool /*greedy_merge_rects*/,
    const BlockDefinitionCatalog *catalog)
{
  out_batches.clear();
  const bool eligible =
      catalog ? SnapshotIsGpuExtractEligible(snapshot, catalog)
              : SnapshotIsGpuExtractEligible(snapshot, registry);
  if (!eligible)
  {
    return false;
  }

  std::vector<GreedyQuad> quads;
  if (!deferred_no_gpu_readback)
  {
    // Main-thread: GLES/GL compute mask → decode → strict merge.
    std::vector<uint32_t> masks;
    if (TryGpuFaceMaskExtract(snapshot, registry, masks))
    {
      quads = MergeOpaqueQuadsStrict(DecodeFaceMasks(snapshot, registry, masks));
    }
  }
  if (quads.empty())
  {
    // Worker / compute-fail fallback: CPU extract (no GL).
    quads = MergeOpaqueQuadsStrict(ExtractOpaqueFacesCpu(snapshot, registry));
  }
  return QuadsToBatches(quads, registry, coord, out_batches, catalog);
}

} // namespace cutum
