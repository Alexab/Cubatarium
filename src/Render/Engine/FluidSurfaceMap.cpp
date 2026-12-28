#include "Render/Engine/FluidSurfaceMap.h"

#include "Blocks/BlockRegistry.h"
#include "World/Streaming/OceanCruisePolicy.h"

#include "Render/Engine/FluidSurfaceMapLogic.h"
#include "Core/FrameDeadline.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Pipeline/RenderTextureUnits.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Mesh/WorldMeshService.h"
#include "Render/Diagnostics/WestWetProgress.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/Math/GridMath.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <new>
#include <optional>
#include <vector>

#include "Gpu/GlIncludes.h"
#include "glog/logging.h"

namespace cutum
{

void UFluidSurfaceMap::InspectRenderImages(RenderImageCensus &out) const
{
  for (const auto name : {SurfaceYTex, FluidIndexTex, FluidBottomTex})
    out.Add(RenderImageRole::FluidSurfaces, GL_TEXTURE_2D, name);
  for (const auto &names : {MediumHandles, MediumPrior})
    for (const auto name : names)
      out.Add(RenderImageRole::FluidSurfaces, GL_TEXTURE_3D, name);
}

namespace
{
struct FluidMediumUnpack
{
  GLenum Active{};
  GLint Texture{}, Pbo{}, Alignment{}, Row{}, Height{}, Pixels{}, Rows{}, Images{}, Swap{};

  FluidMediumUnpack()
  {
    GLint active{};
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    Active = static_cast<GLenum>(active);
    glActiveTexture(RenderTextureUnitEnum(RenderTextureUnit::FluidMedium));
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &Texture);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &Pbo);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &Alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &Row);
    glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &Height);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &Pixels);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &Rows);
    glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &Images);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glGetIntegerv(GL_UNPACK_SWAP_BYTES, &Swap);
#endif
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glPixelStorei(GL_UNPACK_SWAP_BYTES, 0);
#endif
  }

  ~FluidMediumUnpack()
  {
    glBindTexture(GL_TEXTURE_3D, static_cast<GLuint>(Texture));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(Pbo));
    glPixelStorei(GL_UNPACK_ALIGNMENT, Alignment);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, Row);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, Height);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, Pixels);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, Rows);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, Images);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glPixelStorei(GL_UNPACK_SWAP_BYTES, Swap);
#endif
    glActiveTexture(Active);
  }
};
} // namespace

void UFluidSurfaceMap::CollectMediumRetirement()
{
  if (!MediumRetirementFence)
    return;
  const auto status = glClientWaitSync(MediumRetirementFence, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
  if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED)
    return;
  glDeleteSync(MediumRetirementFence);
  MediumRetirementFence = nullptr;
  glDeleteTextures(2, MediumPrior.data());
  MediumPrior.fill(0);
}

UFluidSurfaceMap::MediumUpload UFluidSurfaceMap::UploadMediumPage()
{
  if (glGetError() != GL_NO_ERROR)
    return MediumUpload::Refused;
  const auto &domain = Medium.GetDomain();
  const bool replacement = !MediumHandles[0] || MediumExtent != domain.Extent;
  if (replacement && MediumRetirementFence)
    return MediumUpload::Refused;
  auto names = MediumHandles;
  if (replacement)
    names.fill(0);
  bool ok = false, attemptedExistingTag = false;
  {
    FluidMediumUnpack saved;
    if (replacement)
    {
      std::vector<uint32_t> zeros;
      try
      {
        zeros.resize(static_cast<size_t>(domain.Count));
      }
      catch (const std::bad_alloc &)
      {
        return MediumUpload::Refused;
      }
      catch (const std::length_error &)
      {
        return MediumUpload::Refused;
      }
      glGenTextures(2, names.data());
      const auto make_texture = [&](GLuint name, GLint format,
                                    GLenum dataType, glm::ivec3 shape,
                                    const void *initial)
      {
        glBindTexture(GL_TEXTURE_3D, name);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexImage3D(GL_TEXTURE_3D, 0, format, shape.x, shape.y, shape.z, 0,
                     GL_RED_INTEGER, dataType, initial);
      };
      if (names[0] && names[1])
      {
        make_texture(names[0], GL_R16UI, GL_UNSIGNED_SHORT,
                     domain.Extent * CHUNK_SIZE, nullptr);
        make_texture(names[1], GL_R32UI, GL_UNSIGNED_INT, domain.Extent, zeros.data());
      }
    }
    if (names[0] && names[1] && glGetError() == GL_NO_ERROR)
    {
      const auto page = Medium.UploadPage();
      bool bytes_ok = true;

      {
        glBindTexture(GL_TEXTURE_3D, names[0]);
        const auto offset = Medium.PhysicalPage(page) * CHUNK_SIZE;
        glTexSubImage3D(GL_TEXTURE_3D, 0, offset.x, offset.y, offset.z,
                        CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE, GL_RED_INTEGER,
                        GL_UNSIGNED_SHORT, Medium.GetCells().data());
        bytes_ok = glGetError() == GL_NO_ERROR;
      }
      if (bytes_ok)
      {
        const auto tag = Medium.UploadTag();
        attemptedExistingTag = !replacement;
        glBindTexture(GL_TEXTURE_3D, names[1]);
        glTexSubImage3D(GL_TEXTURE_3D, 0, page.x, page.y, page.z, 1, 1, 1,
                        GL_RED_INTEGER, GL_UNSIGNED_INT, &tag);
        ok = glGetError() == GL_NO_ERROR;
      }
    }
  }
  if (!ok || glGetError() != GL_NO_ERROR)
  {
    if (replacement)
      glDeleteTextures(2, names.data());
    return attemptedExistingTag ? MediumUpload::Uncertain : MediumUpload::Refused;
  }
  if (!replacement)
    return MediumUpload::Success;
  if (MediumHandles[0])
  {
    const auto fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence)
    {
      glDeleteTextures(2, names.data());
      return MediumUpload::Refused;
    }
    MediumRetirementFence = fence;
    MediumPrior = MediumHandles;
  }
  MediumHandles = names;
  MediumExtent = domain.Extent;
  return MediumUpload::Success;
}

bool UFluidSurfaceMap::ClearMediumTag(glm::ivec3 page)
{
  if (glGetError() != GL_NO_ERROR)
    return false;
  bool written = false;
  {
    FluidMediumUnpack saved;
    const uint32_t zero = 0;
    glBindTexture(GL_TEXTURE_3D, MediumHandles[1]);
    glTexSubImage3D(GL_TEXTURE_3D, 0, page.x, page.y, page.z, 1, 1, 1,
                    GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    written = glGetError() == GL_NO_ERROR;
  }
  const bool restored = glGetError() == GL_NO_ERROR;
  return written && restored;
}

void UFluidSurfaceMap::AdvanceMedium(const UBlockWorld &world,
                                    const UBlockRegistry &registry,
                                    UChunkMeshCache &cache, glm::ivec3 eye,
                                    uint64_t frameEpoch)
{
  if (!MediumMode || MediumTextureEdge <= 0 ||
      !UFrameDeadline::Get().BudgetMs() ||
      UFrameDeadline::Get().RemainingMs() < FluidSurfaceCpuBudget::kColumnEstimateMs ||
      !Medium.MatchesDomain(world, registry, cache.GetCaptureStore().WorldEpoch(),
                            eye, cache.GetRenderDistanceChunks(), MediumTextureEdge))
    return;
  Medium.Advance(world, cache.ShareEarlyFluidSurfaceBudget(frameEpoch));
}

void UFluidSurfaceMap::PrepareMedium(const UBlockWorld &world,
                                    const UBlockRegistry &registry,
                                    const UChunkMeshCache &cache,
                                    glm::ivec3 eye, bool wanted)
{
  MediumQualified = false;
  MediumMode = wanted;
  CollectMediumRetirement();
  if (!wanted)
  {
    Medium.Reset();
    return;
  }
  if (MediumTextureEdge < 0)
  {
    GLint edge{}, fragmentUnits{};
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &edge);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &fragmentUnits);
    MediumTextureEdge = fragmentUnits > RenderTextureUnitIndex(RenderTextureUnit::FluidMediumTags) ? edge : 0;
  }
  if (!MediumTextureEdge ||
      !Medium.RefreshDomain(world, registry, cache.GetCaptureStore().WorldEpoch(),
                            eye, cache.GetRenderDistanceChunks(), MediumTextureEdge))
    return;
  if (Medium.NeedsTagRemap())
  {
    // Tags stay in camera-relative order. Republish only the ready overlap
    // under the new generation, leaving all other cells unreachable. On a
    // failed transfer the whole view stays unqualified until a full retry.
    const auto &domain = Medium.GetDomain();
    if (!MediumHandles[1] || MediumExtent != domain.Extent || glGetError() != GL_NO_ERROR)
      return;
    std::vector<uint32_t> tags;
    try
    {
      tags.resize(static_cast<size_t>(domain.Count));
    }
    catch (const std::bad_alloc &)
    {
      return;
    }
    catch (const std::length_error &)
    {
      return;
    }
    for (int i = 0; i < domain.Count; ++i)
      tags[i] = Medium.PageTag(i);
    {
      FluidMediumUnpack saved;
      glBindTexture(GL_TEXTURE_3D, MediumHandles[1]);
      glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, domain.Extent.x,
                      domain.Extent.y, domain.Extent.z, GL_RED_INTEGER,
                      GL_UNSIGNED_INT, tags.data());
    }
    if (glGetError() != GL_NO_ERROR)
      return;
    Medium.AcceptTagRemap();
  }
  // Pending indices cannot be sampled until the physical zero tag is accepted.
  // Very large burst debt remains unavailable and keeps its exact cursor.
  for (int n = 0; n < kMaxChunkUpdatesPerFrame && Medium.HasPendingClears(); ++n)
  {
    if (!MediumHandles[1] || !ClearMediumTag(Medium.FrontClearPage()))
      break;
    Medium.AcceptClear();
  }
  if (Medium.CanUpload(world))
  {
    const auto submitted = UploadMediumPage();
    if (submitted == MediumUpload::Uncertain ||
        (submitted == MediumUpload::Success && !Medium.Publish(world)))
      Medium.RefuseUncertainPublication();
  }
  MediumQualified = MediumHandles[0] && MediumExtent == Medium.GetDomain().Extent &&
                    !Medium.HasPendingClears();
}

void UFluidSurfaceMap::BindMedium(const std::shared_ptr<UShaderProgram> &shader,
                                  bool allowed,
                                  const IUWorldRenderReadModel *world) const
{
  if (!shader)
    return;
  using Unit = RenderTextureUnit;
  shader->SetInt("uFluidMediumPathMode", MediumMode && allowed ? 1 : 0);
  shader->SetInt("uFluidMediumPages", RenderTextureUnitIndex(Unit::FluidMedium));
  shader->SetInt("uFluidMediumPageTags", RenderTextureUnitIndex(Unit::FluidMediumTags));
  if (!MediumMode || !allowed)
    return;
  auto *mesh_service = world ? world->TryGetMeshService() : nullptr;
  const bool qualified = MediumQualified && !Medium.HasPendingClears() &&
      world && mesh_service && world->IsBlockWorldReady() &&
      Medium.QualificationStillCurrent(world->GetBlockWorld(), world->GetBlockRegistry(),
          mesh_service->GetCache().GetCaptureStore().WorldEpoch());
  const auto &domain = Medium.GetDomain();
  shader->SetIVec3("uFluidMediumOrigin", domain.Origin * CHUNK_SIZE);
  shader->SetIVec3("uFluidMediumCellOffset",
                   qualified ? Medium.PhysicalPage(glm::ivec3(0)) * CHUNK_SIZE : glm::ivec3(0));
  shader->SetIVec3("uFluidMediumSections", qualified ? domain.Extent : glm::ivec3(0));
  const GLint tag = shader->GetUniformLocation("uFluidMediumTag");
  if (tag >= 0)
    glUniform1ui(tag, qualified ? Medium.CurrentTag() : 0);
  glActiveTexture(RenderTextureUnitEnum(Unit::FluidMedium));
  glBindSampler(RenderTextureUnitIndex(Unit::FluidMedium), 0);
  glBindTexture(GL_TEXTURE_3D, qualified ? MediumHandles[0] : 0);
  glActiveTexture(RenderTextureUnitEnum(Unit::FluidMediumTags));
  glBindSampler(RenderTextureUnitIndex(Unit::FluidMediumTags), 0);
  glBindTexture(GL_TEXTURE_3D, qualified ? MediumHandles[1] : 0);
  glActiveTexture(GL_TEXTURE0);
  if (qualified && tag >= 0)
  {
    LOG_FIRST_N(INFO, 1) << "[FluidMedium] Bound 3D pages, tag=" << Medium.CurrentTag()
                         << " sections=" << domain.Extent.x << 'x' << domain.Extent.y
                         << 'x' << domain.Extent.z;
  }
}

namespace
{

void PatchGroundChunkStaging(std::vector<float> &surfaceStaging,
                             std::vector<uint8_t> &fluidIndexStaging,
                             std::vector<float> &fluidBottomStaging,
                             int sizeBlocks, glm::ivec2 originBlock,
                             glm::ivec3 groundChunk,
                             const FluidSurfaceColumnSlice *slice,
                             UBlockRegistry &registry)
{
  PatchFluidSurfaceStagingChunk(surfaceStaging, fluidIndexStaging,
                                fluidBottomStaging, sizeBlocks, originBlock,
                                groundChunk, slice, registry,
                                UFluidSurfaceMap::kNoSurfaceSentinel);
}

bool GroundChunkIntersectsWindow(glm::ivec3 groundChunk, glm::ivec2 originBlock,
                                 int sizeBlocks)
{
  const int chunkMinX = groundChunk.x * CHUNK_SIZE;
  const int chunkMinZ = groundChunk.z * CHUNK_SIZE;
  const int chunkMaxX = chunkMinX + CHUNK_SIZE;
  const int chunkMaxZ = chunkMinZ + CHUNK_SIZE;
  const int windowMaxX = originBlock.x + sizeBlocks;
  const int windowMaxZ = originBlock.y + sizeBlocks;
  return chunkMaxX > originBlock.x && chunkMinX < windowMaxX &&
         chunkMaxZ > originBlock.y && chunkMinZ < windowMaxZ;
}

int AppendColdSeedChunks(std::vector<glm::ivec3> &pending, int cx, int cz,
                         int render_dist, int &seed_gz, int &seed_gx, int max_n)
{
  if (max_n <= 0 || seed_gz == INT32_MAX)
  {
    return 0;
  }
  int added = 0;
  const int gz_end = cz + render_dist;
  const int gx_end = cx + render_dist;
  while (seed_gz <= gz_end && added < max_n)
  {
    while (seed_gx <= gx_end && added < max_n)
    {
      pending.emplace_back(seed_gx, 0, seed_gz);
      ++added;
      ++seed_gx;
    }
    if (seed_gx > gx_end)
    {
      ++seed_gz;
      seed_gx = cx - render_dist;
    }
  }
  if (seed_gz > gz_end)
  {
    seed_gz = INT32_MAX;
    seed_gx = INT32_MAX;
  }
  return added;
}

void ExtractChunkTexels(const std::vector<float> &surfaceStaging,
                        const std::vector<uint8_t> &fluidIndexStaging,
                        const std::vector<float> &fluidBottomStaging,
                        int sizeBlocks, glm::ivec2 originBlock,
                        glm::ivec3 groundChunk, float *outSurface,
                        uint8_t *outIndex, float *outBottom)
{
  for (int localZ = 0; localZ < CHUNK_SIZE; ++localZ)
  {
    for (int localX = 0; localX < CHUNK_SIZE; ++localX)
    {
      const int bx = groundChunk.x * CHUNK_SIZE + localX;
      const int bz = groundChunk.z * CHUNK_SIZE + localZ;
      const int dx = bx - originBlock.x;
      const int dz = bz - originBlock.y;
      const size_t dst = static_cast<size_t>(localZ) * CHUNK_SIZE + localX;
      if (dx < 0 || dz < 0 || dx >= sizeBlocks || dz >= sizeBlocks)
      {
        outSurface[dst] = UFluidSurfaceMap::kNoSurfaceSentinel;
        outIndex[dst] = 0;
        outBottom[dst] = UFluidSurfaceMap::kNoSurfaceSentinel;
        continue;
      }
      const size_t src = static_cast<size_t>(dz) * sizeBlocks + dx;
      outSurface[dst] = surfaceStaging[src];
      outIndex[dst] = fluidIndexStaging[src];
      outBottom[dst] = fluidBottomStaging[src];
    }
  }
}

int ChebyshevChunkDist(glm::ivec3 ground, int cx, int cz)
{
  return std::max(std::abs(ground.x - cx), std::abs(ground.z - cz));
}

void SortGroundChunksNearFirst(std::vector<glm::ivec3> &chunks, int cx, int cz)
{
  std::sort(chunks.begin(), chunks.end(),
            [cx, cz](const glm::ivec3 &a, const glm::ivec3 &b)
            {
              const int da = ChebyshevChunkDist(a, cx, cz);
              const int db = ChebyshevChunkDist(b, cx, cz);
              if (da != db)
              {
                return da < db;
              }
              if (a.z != b.z)
              {
                return a.z < b.z;
              }
              return a.x < b.x;
            });
}

int ChunkUpdateBudget(int pending, double last_wall_ms, bool cruise_throttle,
                      bool enter_throttle = false)
{
  // Manual 201036/192304: burst=32 cold scans → 400–800ms fluid_map_cpu.
  // After a hitch frame, catch up slower so wall does not stack.
  // Also throttle when pending is already above baseline (cold full_rebuild
  // start) — do not wait for wall>40 before leaving the 16→24→32 ramp.
  const bool hitching = last_wall_ms > UFluidSurfaceMap::kWallThrottleMs ||
                        pending > UFluidSurfaceMap::kMaxChunkUpdatesPerFrame;
  int baseline = hitching ? UFluidSurfaceMap::kMaxChunkUpdatesHitch
                          : UFluidSurfaceMap::kMaxChunkUpdatesPerFrame;
  int burst = hitching ? UFluidSurfaceMap::kMaxChunkUpdatesHitchBurst
                       : UFluidSurfaceMap::kMaxChunkUpdatesBurst;
  if (enter_throttle)
  {
    baseline = std::min(baseline, 8);
    burst = std::min(burst, 12);
  }
  else if (cruise_throttle)
  {
    baseline = std::min(baseline, UFluidSurfaceMap::kMaxChunkUpdatesHitch);
    burst = std::min(burst, UFluidSurfaceMap::kMaxChunkUpdatesHitchBurst);
  }
  if (pending <= baseline)
  {
    return baseline;
  }
  if (hitching)
  {
    return burst;
  }
  if (pending <= 32)
  {
    return 16;
  }
  if (pending <= 96)
  {
    return 24;
  }
  return burst;
}

int NearFluidDirtyCount(const std::unordered_set<glm::ivec3, IVec3Hash> &dirty,
                        int cx, int cz)
{
  int near = 0;
  for (const glm::ivec3 &ground : dirty)
  {
    if (ChebyshevChunkDist(ground, cx, cz) <= 1)
    {
      ++near;
    }
  }
  return near;
}

int FluidDirtyBudget(int pending, int near_pending, double last_wall_ms,
                     bool cruise_throttle, bool enter_throttle = false)
{
  // Always cover the underfeet water ring when possible; shrink on hitch /
  // cold pending backlog (same gate as ChunkUpdateBudget).
  const bool hitching = last_wall_ms > UFluidSurfaceMap::kWallThrottleMs ||
                        pending > UFluidSurfaceMap::kMaxChunkUpdatesPerFrame;
  const int near_cap = hitching ? 4 : 9;
  return std::max(
      ChunkUpdateBudget(pending, last_wall_ms, cruise_throttle, enter_throttle),
      std::min(near_pending, near_cap));
}

} // namespace

void UFluidSurfaceMap::EnsureGpuResources()
{
  if (SurfaceYTex == 0)
  {
    glGenTextures(1, &SurfaceYTex);
  }
  if (FluidIndexTex == 0)
  {
    glGenTextures(1, &FluidIndexTex);
  }
  if (FluidBottomTex == 0)
  {
    glGenTextures(1, &FluidBottomTex);
  }
}

void UFluidSurfaceMap::DestroyGpuResources()
{
  if (MediumRetirementFence)
    glDeleteSync(MediumRetirementFence);
  if (MediumHandles[0])
    glDeleteTextures(2, MediumHandles.data());
  if (MediumPrior[0])
    glDeleteTextures(2, MediumPrior.data());
  MediumRetirementFence = nullptr;
  MediumHandles.fill(0);
  MediumPrior.fill(0);
  MediumExtent = glm::ivec3(0);
  MediumTextureEdge = -1;
  Medium.ResetOrdered();
  MediumMode = MediumQualified = false;
  if (SurfaceYTex != 0)
  {
    glDeleteTextures(1, &SurfaceYTex);
    SurfaceYTex = 0;
  }
  if (FluidIndexTex != 0)
  {
    glDeleteTextures(1, &FluidIndexTex);
    FluidIndexTex = 0;
  }
  if (FluidBottomTex != 0)
  {
    glDeleteTextures(1, &FluidBottomTex);
    FluidBottomTex = 0;
  }
  Valid = false;
  SizeBlocks = 0;
  GpuSizeBlocks = 0;
  NeedFullGpuUpload = false;
  PendingGpuGroundChunks.clear();
  PendingRebuildGroundChunks.clear();
  SurfaceStaging.clear();
  FluidIndexStaging.clear();
  FluidBottomStaging.clear();
}

void UFluidSurfaceMap::QueueGpuChunk(glm::ivec3 groundChunk)
{
  PendingGpuGroundChunks.insert(groundChunk);
}

bool UFluidSurfaceMap::RefreshStaging(UBlockWorld &world,
                                      UBlockRegistry &registry,
                                      UChunkMeshCache &cache,
                                      glm::ivec3 cameraBlockXZ, int scanHintY,
                                      double lastWallMs, bool cruise_throttle,
                                      bool enter_throttle, uint64_t streamingFrameEpoch)
{
  LastFrameStats = FluidSurfaceMapFrameStats{};
  if (auto *row = west_wet_progress::Active)
  {
    ++row->RefreshCalls;
    row->RefreshSharedBudgetMs = UFrameDeadline::Get().BudgetMs();
    row->RefreshSharedRemainingMs = UFrameDeadline::Get().RemainingMs();
    const auto active = cache.PendingCpuFluidSurfaceGround();
    row->HadActiveBefore = active.has_value();
    row->ActiveBefore = active.value_or(glm::ivec3(0));
  }
  const auto cpu_begin = std::chrono::high_resolution_clock::now();

  const int renderDistChunks = cache.GetRenderDistanceChunks();
  const int sizeBlocks = (2 * renderDistChunks + 1) * CHUNK_SIZE;
  const int cx = FloorDiv(cameraBlockXZ.x, CHUNK_SIZE);
  const int cz = FloorDiv(cameraBlockXZ.z, CHUNK_SIZE);
  const glm::ivec2 originBlock((cx - renderDistChunks) * CHUNK_SIZE,
                               (cz - renderDistChunks) * CHUNK_SIZE);

  const bool sizeChanged = sizeBlocks != SizeBlocks;
  const bool windowMoved = ShouldRefreshFluidSurfaceWindow(
      WindowOriginBlock.x, WindowOriginBlock.y, originBlock.x, originBlock.y);
  const bool revisionChanged = LastMeshRevision != cache.GetMeshRevision();
  const auto &fluidSurfaceDirty = cache.GetFluidSurfaceDirtyGroundChunks();

  const bool cooperativeCpu = !PreferGpuFluidColumnScan();
  auto *earlyBudget = cooperativeCpu
                          ? cache.GetEarlyFluidSurfaceBudget(streamingFrameEpoch)
                          : nullptr;
  std::optional<FluidSurfaceCpuBudget> localBudget;
  auto &cpuBudget = earlyBudget ? *earlyBudget : localBudget.emplace();

  auto finish_cpu = [&]()
  {
    LastFrameStats.CpuMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - cpu_begin)
            .count();
    if (earlyBudget)
    {
      if (auto *row = west_wet_progress::Active)
      {
        ++row->RefreshesUsingEarlyBudget;
        row->CombinedColumns = cpuBudget.ColumnsStarted();
      }
    }
    LastFrameStats.DirtyChunksPending =
        static_cast<int>(fluidSurfaceDirty.size()) +
        static_cast<int>(PendingGpuGroundChunks.size()) +
        static_cast<int>(PendingRebuildGroundChunks.size());
  };

  auto patch_one = [&](glm::ivec3 groundChunk, int hintY) -> bool
  {
    const auto step = cache.AdvanceFluidSurfaceSlice(
        world, registry, groundChunk, hintY, cpuBudget);
    if (!step.Slice)
    {
      return false;
    }
    // A refused upload-debt allocation must leave the CPU result retryable.
    try
    {
      QueueGpuChunk(groundChunk);
    }
    catch (const std::bad_alloc &)
    {
      if (auto *row = west_wet_progress::ForGround(groundChunk))
        ++row->StageRefusal;
      if (!cooperativeCpu)
      {
        throw;
      }
      return false;
    }
    PatchGroundChunkStaging(SurfaceStaging, FluidIndexStaging,
                            FluidBottomStaging, SizeBlocks, WindowOriginBlock,
                            groundChunk, step.Slice, registry);
    if (step.State == FluidSurfaceSliceState::Completed)
    {
      cache.AcknowledgeFluidSurfaceStaging(groundChunk);
    }
    return true;
  };

  auto drain_pending_rebuild = [&](int budget) -> int
  {
    if (PendingRebuildGroundChunks.empty() || budget <= 0)
    {
      return 0;
    }
    SortGroundChunksNearFirst(PendingRebuildGroundChunks, cx, cz);
    if (const auto active = cache.PendingCpuFluidSurfaceGround())
    {
      const auto it = std::find(PendingRebuildGroundChunks.begin(),
                                PendingRebuildGroundChunks.end(), *active);
      if (it != PendingRebuildGroundChunks.end())
      {
        std::rotate(PendingRebuildGroundChunks.begin(), it, it + 1);
      }
    }
    const int take =
        std::min(budget, static_cast<int>(PendingRebuildGroundChunks.size()));
    int completed = 0;
    for (; completed < take; ++completed)
    {
      if (!patch_one(PendingRebuildGroundChunks[static_cast<size_t>(completed)],
                     PendingRebuildScanHintY))
      {
        break;
      }
    }
    PendingRebuildGroundChunks.erase(
        PendingRebuildGroundChunks.begin(),
        PendingRebuildGroundChunks.begin() + completed);
    return completed;
  };

  auto drain_dirty_in_window = [&](int budget) -> int
  {
    if (budget <= 0 || fluidSurfaceDirty.empty())
    {
      return 0;
    }
    std::vector<glm::ivec3> dirtyInWindow;
    dirtyInWindow.reserve(fluidSurfaceDirty.size());
    for (const glm::ivec3 &groundChunk : fluidSurfaceDirty)
    {
      if (GroundChunkIntersectsWindow(groundChunk, WindowOriginBlock,
                                      SizeBlocks))
      {
        dirtyInWindow.push_back(groundChunk);
      }
    }
    SortGroundChunksNearFirst(dirtyInWindow, cx, cz);
    // Underfeet/water ring (r<=1) before far columns so surface does not
    // trail opaque terrain by many frames when dirty backlog is large.
    int processed = 0;
    int left = budget;
    if (const auto active = cache.PendingCpuFluidSurfaceGround())
    {
      const auto it = std::find(dirtyInWindow.begin(), dirtyInWindow.end(), *active);
      if (it != dirtyInWindow.end())
      {
        if (!patch_one(*it, scanHintY))
        {
          return 0;
        }
        dirtyInWindow.erase(it);
        ++processed;
        --left;
      }
    }
    for (const glm::ivec3 &groundChunk : dirtyInWindow)
    {
      if (left <= 0)
      {
        break;
      }
      if (ChebyshevChunkDist(groundChunk, cx, cz) > 1)
      {
        continue;
      }
      if (!patch_one(groundChunk, scanHintY))
      {
        return processed;
      }
      ++processed;
      --left;
    }
    for (const glm::ivec3 &groundChunk : dirtyInWindow)
    {
      if (left <= 0)
      {
        break;
      }
      if (ChebyshevChunkDist(groundChunk, cx, cz) <= 1)
      {
        continue;
      }
      if (!patch_one(groundChunk, scanHintY))
      {
        return processed;
      }
      ++processed;
      --left;
    }
    return processed;
  };

  auto drain_cpu_rebuild_tick = [&](int budget)
  {
    int completed = 0;
    const auto active = cache.PendingCpuFluidSurfaceGround();
    if (active && std::find(PendingRebuildGroundChunks.begin(),
                            PendingRebuildGroundChunks.end(), *active) !=
                      PendingRebuildGroundChunks.end())
    {
      // Finish the already-owned cold tile before considering a different key.
      completed = drain_pending_rebuild(std::min(1, budget));
      if (completed == 0)
      {
        return 0;
      }
    }
    // A newly dirty underfoot tile must get its turn between cold tiles.
    completed += drain_dirty_in_window(budget - completed);
    completed += drain_pending_rebuild(budget - completed);
    return completed;
  };

  // Continue a budgeted full/scroll rebuild from a previous frame.
  if ((!PendingRebuildGroundChunks.empty() ||
       (cooperativeCpu && ColdSeedGz_ != INT32_MAX)) &&
      !sizeChanged && !windowMoved && SizeBlocks == sizeBlocks)
  {
    if (ColdSeedGz_ != INT32_MAX &&
        (!cooperativeCpu || PendingRebuildGroundChunks.empty()))
    {
      AppendColdSeedChunks(
          PendingRebuildGroundChunks, ColdSeedCx_, ColdSeedCz_,
          ColdSeedRenderDist_, ColdSeedGz_, ColdSeedGx_,
          ChunkUpdateBudget(0, lastWallMs, cruise_throttle, enter_throttle));
    }
    const int pending = static_cast<int>(PendingRebuildGroundChunks.size()) +
                        static_cast<int>(fluidSurfaceDirty.size());
    const int near_dirty = NearFluidDirtyCount(fluidSurfaceDirty, cx, cz);
    const int budget = FluidDirtyBudget(pending, near_dirty, lastWallMs,
                                        cruise_throttle, enter_throttle);
    int processed = 0;
    if (cooperativeCpu)
    {
      processed = drain_cpu_rebuild_tick(budget);
    }
    else
    {
      processed = drain_pending_rebuild(budget);
      // Near dirty must not wait for the entire window rebuild to finish.
      processed += drain_dirty_in_window(budget - processed);
    }
    LastFrameStats.DirtyChunksProcessed = processed;
    LastFrameStats.FullRebuild = !PendingRebuildGroundChunks.empty() ||
                                 (cooperativeCpu && ColdSeedGz_ != INT32_MAX);
    if (!LastFrameStats.FullRebuild && !cooperativeCpu)
    {
      NeedFullGpuUpload = true;
    }
    LastCameraBlockXZ = glm::ivec2(cameraBlockXZ.x, cameraBlockXZ.z);
    LastMeshRevision = cache.GetMeshRevision();
    finish_cpu();
    return true;
  }
  const bool restartColdSeed = cooperativeCpu && ColdSeedGz_ != INT32_MAX;
  if (sizeChanged || windowMoved)
  {
    if (const auto active = cache.PendingCpuFluidSurfaceGround();
        active && (sizeChanged || restartColdSeed ||
                   !GroundChunkIntersectsWindow(*active, originBlock, sizeBlocks)))
    {
      cache.CancelCpuFluidSurfaceBuild();
    }
    if (cooperativeCpu && !sizeChanged && !restartColdSeed)
    {
      PendingRebuildGroundChunks.erase(
          std::remove_if(PendingRebuildGroundChunks.begin(),
                         PendingRebuildGroundChunks.end(),
                         [&](glm::ivec3 key) {
                           return !GroundChunkIntersectsWindow(key, originBlock,
                                                               sizeBlocks);
                         }),
          PendingRebuildGroundChunks.end());
    }
    else
    {
      PendingRebuildGroundChunks.clear();
    }
    ColdSeedGz_ = INT32_MAX;
    ColdSeedGx_ = INT32_MAX;
  }

  if (!sizeChanged && !windowMoved && Valid)
  {
    if (!fluidSurfaceDirty.empty())
    {
      const int near_dirty = NearFluidDirtyCount(fluidSurfaceDirty, cx, cz);
      const int budget = FluidDirtyBudget(
          static_cast<int>(fluidSurfaceDirty.size()), near_dirty, lastWallMs,
          cruise_throttle, enter_throttle);
      const int processed = drain_dirty_in_window(budget);
      LastFrameStats.DirtyChunksProcessed = processed;
      LastCameraBlockXZ = glm::ivec2(cameraBlockXZ.x, cameraBlockXZ.z);
      LastMeshRevision = cache.GetMeshRevision();
      finish_cpu();
      return true;
    }
    if (!revisionChanged)
    {
      finish_cpu();
      return true;
    }
    LastMeshRevision = cache.GetMeshRevision();
    finish_cpu();
    return true;
  }

  // Window scroll: reuse overlapping staging and patch only new strips.
  if (!sizeChanged && windowMoved && Valid && SizeBlocks == sizeBlocks)
  {
    const glm::ivec2 oldOrigin = WindowOriginBlock;
    ScrollFluidSurfaceStagingWindow(SurfaceStaging, FluidIndexStaging,
                                    FluidBottomStaging, SizeBlocks, oldOrigin,
                                    originBlock, kNoSurfaceSentinel);
    WindowOriginBlock = originBlock;
    OriginBlockXZ = glm::vec2(static_cast<float>(originBlock.x),
                              static_cast<float>(originBlock.y));
    InvSizeBlocks =
        glm::vec2(1.0f / static_cast<float>(std::max(SizeBlocks, 1)),
                  1.0f / static_cast<float>(std::max(SizeBlocks, 1)));
    PendingGpuGroundChunks.clear();
    PendingRebuildScanHintY = scanHintY;
    if (restartColdSeed)
    {
      // Preserve already-staged overlap while recovering the unseeded keys.
      ColdSeedCx_ = cx;
      ColdSeedCz_ = cz;
      ColdSeedRenderDist_ = renderDistChunks;
      ColdSeedGz_ = cz - renderDistChunks;
      ColdSeedGx_ = cx - renderDistChunks;
      AppendColdSeedChunks(
          PendingRebuildGroundChunks, cx, cz, renderDistChunks,
          ColdSeedGz_, ColdSeedGx_,
          ChunkUpdateBudget(0, lastWallMs, cruise_throttle, enter_throttle));
    }
    else
    {
      for (int gz = cz - renderDistChunks; gz <= cz + renderDistChunks; ++gz)
      {
        for (int gx = cx - renderDistChunks; gx <= cx + renderDistChunks; ++gx)
        {
          const glm::ivec3 groundChunk(gx, 0, gz);
          if (!FluidSurfaceChunkNeedsStripPatch(groundChunk, oldOrigin,
                                                originBlock, SizeBlocks))
          {
            continue;
          }
          PendingRebuildGroundChunks.push_back(groundChunk);
        }
      }
    }
    const int budget =
        ChunkUpdateBudget(static_cast<int>(PendingRebuildGroundChunks.size()),
                          lastWallMs, cruise_throttle, enter_throttle);
    const int processed = cooperativeCpu ? drain_cpu_rebuild_tick(budget)
                                         : drain_pending_rebuild(budget);
    LastFrameStats.DirtyChunksProcessed = processed;
    LastFrameStats.FullRebuild = !PendingRebuildGroundChunks.empty() ||
                                 (cooperativeCpu && ColdSeedGz_ != INT32_MAX);
    // The CPU staging window has moved, but the existing GPU texels are still
    // in the old window coordinates. Upload the shifted overlap immediately;
    // newly exposed strips continue to be patched from the budgeted rebuild.
    NeedFullGpuUpload = true;
    LastCameraBlockXZ = glm::ivec2(cameraBlockXZ.x, cameraBlockXZ.z);
    LastMeshRevision = cache.GetMeshRevision();
    finish_cpu();
    return true;
  }

  LastFrameStats.FullRebuild = true;
  SizeBlocks = sizeBlocks;
  WindowOriginBlock = originBlock;
  OriginBlockXZ = glm::vec2(static_cast<float>(originBlock.x),
                            static_cast<float>(originBlock.y));
  InvSizeBlocks = glm::vec2(1.0f / static_cast<float>(std::max(SizeBlocks, 1)),
                            1.0f / static_cast<float>(std::max(SizeBlocks, 1)));

  const size_t texelCount =
      static_cast<size_t>(SizeBlocks) * static_cast<size_t>(SizeBlocks);
  SurfaceStaging.assign(texelCount, kNoSurfaceSentinel);
  FluidIndexStaging.assign(texelCount, 0);
  FluidBottomStaging.assign(texelCount, kNoSurfaceSentinel);
  PendingGpuGroundChunks.clear();
  PendingRebuildGroundChunks.clear();
  PendingRebuildScanHintY = scanHintY;
  // FZ2-R5: seed at most budget chunks on first cold frame — rest multi-frame.
  ColdSeedCx_ = cx;
  ColdSeedCz_ = cz;
  ColdSeedRenderDist_ = renderDistChunks;
  ColdSeedGz_ = cz - renderDistChunks;
  ColdSeedGx_ = cx - renderDistChunks;
  const int seed_budget =
      ChunkUpdateBudget(0, lastWallMs, cruise_throttle, enter_throttle);
  AppendColdSeedChunks(PendingRebuildGroundChunks, cx, cz, renderDistChunks,
                       ColdSeedGz_, ColdSeedGx_, seed_budget);
  const int budget =
      ChunkUpdateBudget(static_cast<int>(PendingRebuildGroundChunks.size()),
                        lastWallMs, cruise_throttle, enter_throttle);
  const int processed = cooperativeCpu ? drain_cpu_rebuild_tick(budget)
                                       : drain_pending_rebuild(budget);
  LastFrameStats.DirtyChunksProcessed = processed;
  LastFrameStats.FullRebuild = !PendingRebuildGroundChunks.empty() ||
                               (cooperativeCpu && ColdSeedGz_ != INT32_MAX);
  NeedFullGpuUpload = !LastFrameStats.FullRebuild;
  LastCameraBlockXZ = glm::ivec2(cameraBlockXZ.x, cameraBlockXZ.z);
  LastMeshRevision = cache.GetMeshRevision();
  finish_cpu();
  return true;
}

void UFluidSurfaceMap::UploadFullGpu()
{
  EnsureGpuResources();
  if (SizeBlocks <= 0)
  {
    Valid = false;
    return;
  }

  const bool reallocate = GpuSizeBlocks != SizeBlocks;
  glBindTexture(GL_TEXTURE_2D, SurfaceYTex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  if (reallocate)
  {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, SizeBlocks, SizeBlocks, 0, GL_RED,
                 GL_FLOAT, SurfaceStaging.data());
  }
  else
  {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SizeBlocks, SizeBlocks, GL_RED,
                    GL_FLOAT, SurfaceStaging.data());
  }

  glBindTexture(GL_TEXTURE_2D, FluidIndexTex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  if (reallocate)
  {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, SizeBlocks, SizeBlocks, 0, GL_RED,
                 GL_UNSIGNED_BYTE, FluidIndexStaging.data());
  }
  else
  {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SizeBlocks, SizeBlocks, GL_RED,
                    GL_UNSIGNED_BYTE, FluidIndexStaging.data());
  }

  glBindTexture(GL_TEXTURE_2D, FluidBottomTex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  if (reallocate)
  {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, SizeBlocks, SizeBlocks, 0, GL_RED,
                 GL_FLOAT, FluidBottomStaging.data());
  }
  else
  {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SizeBlocks, SizeBlocks, GL_RED,
                    GL_FLOAT, FluidBottomStaging.data());
  }

  glBindTexture(GL_TEXTURE_2D, 0);
  if (auto *row = west_wet_progress::Active; row && PendingGpuGroundChunks.count({1,0,3}))
    ++row->FullUploadsOfStagedTile;
  GpuSizeBlocks = SizeBlocks;
  Valid = true;
  NeedFullGpuUpload = false;
  PendingGpuGroundChunks.clear();
}

void UFluidSurfaceMap::UploadDirtyChunkGpu(glm::ivec3 groundChunk)
{
  EnsureGpuResources();
  if (!Valid || SizeBlocks <= 0 || GpuSizeBlocks != SizeBlocks)
  {
    NeedFullGpuUpload = true;
    return;
  }

  const int bx0 = groundChunk.x * CHUNK_SIZE;
  const int bz0 = groundChunk.z * CHUNK_SIZE;
  const int dx = bx0 - WindowOriginBlock.x;
  const int dz = bz0 - WindowOriginBlock.y;
  if (dx < 0 || dz < 0 || dx + CHUNK_SIZE > SizeBlocks ||
      dz + CHUNK_SIZE > SizeBlocks)
  {
    return;
  }

  float surfacePatch[CHUNK_SIZE * CHUNK_SIZE];
  uint8_t indexPatch[CHUNK_SIZE * CHUNK_SIZE];
  float bottomPatch[CHUNK_SIZE * CHUNK_SIZE];
  ExtractChunkTexels(SurfaceStaging, FluidIndexStaging, FluidBottomStaging,
                     SizeBlocks, WindowOriginBlock, groundChunk, surfacePatch,
                     indexPatch, bottomPatch);

  glBindTexture(GL_TEXTURE_2D, SurfaceYTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, dx, dz, CHUNK_SIZE, CHUNK_SIZE, GL_RED,
                  GL_FLOAT, surfacePatch);

  glBindTexture(GL_TEXTURE_2D, FluidIndexTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, dx, dz, CHUNK_SIZE, CHUNK_SIZE, GL_RED,
                  GL_UNSIGNED_BYTE, indexPatch);

  glBindTexture(GL_TEXTURE_2D, FluidBottomTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, dx, dz, CHUNK_SIZE, CHUNK_SIZE, GL_RED,
                  GL_FLOAT, bottomPatch);

  glBindTexture(GL_TEXTURE_2D, 0);
  if (auto *row = west_wet_progress::ForGround(groundChunk))
    ++row->DirtyUploads;
}

bool UFluidSurfaceMap::Update(UBlockWorld &world, UBlockRegistry &registry,
                              UChunkMeshCache &cache, glm::ivec3 cameraBlockXZ,
                              int scanHintY, uint64_t meshRevision,
                              double lastWallMs, bool cruise_throttle,
                              bool enter_throttle, uint64_t streamingFrameEpoch)
{
  (void)meshRevision;
  if (!RefreshStaging(world, registry, cache, cameraBlockXZ, scanHintY,
                      lastWallMs, cruise_throttle, enter_throttle, streamingFrameEpoch))
  {
    Valid = false;
    return false;
  }

  const auto gpu_begin = std::chrono::high_resolution_clock::now();
  if (NeedFullGpuUpload || GpuSizeBlocks != SizeBlocks || !Valid)
  {
    UploadFullGpu();
  }
  else if (!PendingGpuGroundChunks.empty())
  {
    const int cx = FloorDiv(cameraBlockXZ.x, CHUNK_SIZE);
    const int cz = FloorDiv(cameraBlockXZ.z, CHUNK_SIZE);
    std::vector<glm::ivec3> pending;
    pending.reserve(PendingGpuGroundChunks.size());
    for (const glm::ivec3 &groundChunk : PendingGpuGroundChunks)
    {
      pending.push_back(groundChunk);
    }
    SortGroundChunksNearFirst(pending, cx, cz);
    const int budget =
        ChunkUpdateBudget(static_cast<int>(pending.size()), lastWallMs,
                          cruise_throttle, enter_throttle);
    int uploaded = 0;
    for (const glm::ivec3 &groundChunk : pending)
    {
      if (uploaded >= budget)
      {
        break;
      }
      if (!PreferGpuFluidColumnScan() &&
          cache.GetFluidSurfaceDirtyGroundChunks().count(groundChunk))
      {
        continue;
      }
      UploadDirtyChunkGpu(groundChunk);
      PendingGpuGroundChunks.erase(groundChunk);
      ++uploaded;
    }
    Valid = true;
  }

  LastFrameStats.GpuMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - gpu_begin)
          .count();
  LastFrameStats.DirtyChunksPending =
      static_cast<int>(cache.GetFluidSurfaceDirtyGroundChunks().size()) +
      static_cast<int>(PendingGpuGroundChunks.size()) +
      static_cast<int>(PendingRebuildGroundChunks.size());
  if (auto *row = west_wet_progress::Active)
  {
    const auto active = cache.PendingCpuFluidSurfaceGround();
    row->HadActiveAfter = active.has_value();
    row->ActiveAfter = active.value_or(glm::ivec3(0));
  }
  return Valid;
}

void UFluidSurfaceMap::Bind(int surfaceYUnit, int fluidIndexUnit,
                            int fluidBottomUnit) const
{
  if (!Valid)
  {
    return;
  }
  glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + surfaceYUnit));
  glBindTexture(GL_TEXTURE_2D, SurfaceYTex);
  glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + fluidIndexUnit));
  glBindTexture(GL_TEXTURE_2D, FluidIndexTex);
  glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + fluidBottomUnit));
  glBindTexture(GL_TEXTURE_2D, FluidBottomTex);
  glActiveTexture(GL_TEXTURE0);
}

} // namespace cutum
