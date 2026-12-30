#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Gpu/GlIncludes.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "glog/logging.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace cutum
{
void UMdiVertexPoolStore::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  for (const auto name : {IndirectBuffer, MappedVbo})
    out.Add(Role::MdiScratch, name);
  Culler_.InspectGpuBuffers(out);
  CullDiagnostics_.InspectGpuBuffers(out);
}

UMdiVertexPoolStore::~UMdiVertexPoolStore()
{
  if (IndirectBuffer != 0)
  {
    glDeleteBuffers(1, &IndirectBuffer);
    IndirectBuffer = 0;
  }
  if (MappedVbo != 0)
  {
    glDeleteBuffers(1, &MappedVbo);
    MappedVbo = 0;
  }
  Culler_.DestroyGpuResources();
  CullDiagnostics_.DestroyGpuResources();
}

bool UMdiVertexPoolStore::SupportsDrawLightRows() const
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return false;
#else
  return AllowBaseInstance && (GLEW_VERSION_4_2 || GLEW_ARB_base_instance);
#endif
}

size_t UMdiVertexPoolStore::BuildIndirectCommandsRange(
    const GreedyGpuPassCache &cache, size_t begin, size_t end,
    std::vector<DrawElementsIndirectCommand> &out)
{
  out.clear();
  if (!cache.usesVertexPool || cache.poolVbo == 0 || cache.poolEbo == 0)
  {
    return 0;
  }
  if (begin >= end || end > cache.batches.size())
  {
    return 0;
  }
  out.reserve(end - begin);
  for (size_t i = begin; i < end; ++i)
  {
    const GreedyGpuBatch &gpu = cache.batches[i];
    if (!gpu.pooled || gpu.indexCountGl <= 0)
    {
      continue;
    }
    DrawElementsIndirectCommand cmd;
    cmd.count = static_cast<uint32_t>(gpu.indexCountGl);
    cmd.instanceCount = gpu.drawInstanceCount > 0 ? gpu.drawInstanceCount : 0;
    if (cmd.instanceCount == 0)
    {
      continue;
    }
    cmd.firstIndex =
        static_cast<uint32_t>(gpu.eboByteOffset / sizeof(uint32_t));
    cmd.baseVertex =
        static_cast<int32_t>(gpu.vboByteOffset / sizeof(GreedyMeshVertex));
    cmd.baseInstance = SupportsDrawLightRows() ? static_cast<uint32_t>(i) : 0;
    out.push_back(cmd);
  }
  return out.size();
}

size_t UMdiVertexPoolStore::BuildIndirectCommands(
    const GreedyGpuPassCache &cache,
    std::vector<DrawElementsIndirectCommand> &out)
{
  return BuildIndirectCommandsRange(cache, 0, cache.batches.size(), out);
}

bool UMdiVertexPoolStore::SubmitIndirectCommands(
    const std::vector<DrawElementsIndirectCommand> &cmds)
{
  LastDrawCmds = 0;
  if (cmds.empty())
  {
    return false;
  }

#if defined(GL_DRAW_INDIRECT_BUFFER)
  const size_t bytes = cmds.size() * sizeof(DrawElementsIndirectCommand);
  if (IndirectBuffer == 0)
  {
    glGenBuffers(1, &IndirectBuffer);
  }
  glBindBuffer(GL_DRAW_INDIRECT_BUFFER, IndirectBuffer);
  if (bytes > IndirectCapacityBytes)
  {
    glBufferData(GL_DRAW_INDIRECT_BUFFER, static_cast<GLsizeiptr>(bytes),
                 cmds.data(), GL_DYNAMIC_DRAW);
    IndirectCapacityBytes = bytes;
  }
  else
  {
    glBufferSubData(GL_DRAW_INDIRECT_BUFFER, 0, static_cast<GLsizeiptr>(bytes),
                    cmds.data());
  }

#if defined(GL_ARB_multi_draw_indirect) || defined(glMultiDrawElementsIndirect)
  glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr,
                              static_cast<GLsizei>(cmds.size()), 0);
#else
  for (size_t i = 0; i < cmds.size(); ++i)
  {
    glDrawElementsIndirect(
        GL_TRIANGLES, GL_UNSIGNED_INT,
        reinterpret_cast<void *>(i * sizeof(DrawElementsIndirectCommand)));
  }
#endif
  LastDrawCmds = cmds.size();
  glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
  return true;
#else
  (void)cmds;
  LOG_FIRST_N(WARNING, 1)
      << "[MdiStore] DrawIndirect unavailable — use per-batch draws";
  return false;
#endif
}

bool UMdiVertexPoolStore::SubmitIndirectCommandsGpuRange(
    const GreedyGpuPassCache &cache, size_t begin, size_t end)
{
  LastDrawCmds = 0;
#if !defined(GL_DRAW_INDIRECT_BUFFER) || defined(__ANDROID__) ||               \
    defined(CUBATARIUM_GLES)
  (void)cache;
  (void)begin;
  (void)end;
  return false;
#else
  if (!cache.GpuCompactActive || cache.IndirectCmdsBuffer == 0 ||
      begin >= end || end > cache.batches.size())
  {
    return false;
  }
  const GLsizei count = static_cast<GLsizei>(end - begin);
  glBindBuffer(GL_DRAW_INDIRECT_BUFFER, cache.IndirectCmdsBuffer);
#if defined(GL_ARB_multi_draw_indirect) || defined(glMultiDrawElementsIndirect)
  glMultiDrawElementsIndirect(
      GL_TRIANGLES, GL_UNSIGNED_INT,
      reinterpret_cast<void *>(begin * sizeof(DrawElementsIndirectCommand)),
      count, 0);
#else
  for (GLsizei i = 0; i < count; ++i)
  {
    glDrawElementsIndirect(
        GL_TRIANGLES, GL_UNSIGNED_INT,
        reinterpret_cast<void *>((begin + static_cast<size_t>(i)) *
                                 sizeof(DrawElementsIndirectCommand)));
  }
#endif
  LastDrawCmds = static_cast<uint64_t>(count);
  glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
  return true;
#endif
}

bool UMdiVertexPoolStore::TrySubmitMultiDraw(const GreedyGpuPassCache &cache)
{
  if (SubmitIndirectCommandsGpuRange(cache, 0, cache.batches.size()))
  {
    return true;
  }
  std::vector<DrawElementsIndirectCommand> cmds;
  if (BuildIndirectCommands(cache, cmds) == 0)
  {
    return false;
  }
  return SubmitIndirectCommands(cmds);
}

void UMdiVertexPoolStore::RebuildIndirectCmdTable(GreedyGpuPassCache &cache)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)cache;
  return;
#else
#ifndef NDEBUG
  assert(cache.passId != GreedyGpuPassId::Unknown);
#endif
  // Resolve shader mode before packing aabb vs sphere primary buffer.
  (void)Culler_.EnsureCullProgram();
  const size_t n = cache.batches.size();
  if (n == 0 || !cache.usesVertexPool)
  {
    cache.GpuCompactActive = false;
    cache.IndirectCullReady = false;
    return;
  }
  std::vector<DrawElementsIndirectCommand> cmds(n);
  cache.IndirectUsesLightRows = SupportsDrawLightRows();
  std::vector<float> spheres(n * 4);
  std::vector<float> aabb_min(n * 4, 0.f);
  std::vector<float> aabb_max(n * 4, 0.f);
  for (size_t i = 0; i < n; ++i)
  {
    const GreedyGpuBatch &b = cache.batches[i];
    DrawElementsIndirectCommand &cmd = cmds[i];
    if (!b.pooled || b.indexCountGl <= 0)
    {
      cmd = {};
    }
    else
    {
      cmd.count = static_cast<uint32_t>(b.indexCountGl);
      cmd.instanceCount = 1;
      cmd.firstIndex =
          static_cast<uint32_t>(b.eboByteOffset / sizeof(uint32_t));
      cmd.baseVertex =
          static_cast<int32_t>(b.vboByteOffset / sizeof(GreedyMeshVertex));
      cmd.baseInstance = SupportsDrawLightRows() ? static_cast<uint32_t>(i) : 0;
    }
    spheres[i * 4 + 0] = b.cullSphere[0];
    spheres[i * 4 + 1] = b.cullSphere[1];
    spheres[i * 4 + 2] = b.cullSphere[2];
    spheres[i * 4 + 3] = b.cullSphere[3];
    aabb_min[i * 4 + 0] = b.cullAabbMin[0];
    aabb_min[i * 4 + 1] = b.cullAabbMin[1];
    aabb_min[i * 4 + 2] = b.cullAabbMin[2];
    aabb_max[i * 4 + 0] = b.cullAabbMax[0];
    aabb_max[i * 4 + 1] = b.cullAabbMax[1];
    aabb_max[i * 4 + 2] = b.cullAabbMax[2];
  }

  const size_t cmd_bytes = n * sizeof(DrawElementsIndirectCommand);
  const size_t sphere_bytes = n * 4 * sizeof(float);
  const size_t vis_bytes = n * sizeof(uint32_t);

  if (cache.IndirectCmdsBuffer == 0)
  {
    glGenBuffers(1, &cache.IndirectCmdsBuffer);
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, cache.IndirectCmdsBuffer);
  if (cmd_bytes > cache.IndirectCmdCapacity)
  {
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(cmd_bytes),
                 cmds.data(), GL_DYNAMIC_DRAW);
    cache.IndirectCmdCapacity = cmd_bytes;
  }
  else
  {
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                    static_cast<GLsizeiptr>(cmd_bytes), cmds.data());
  }

  // BatchSphereSsbo: spheres (legacy) or aabbMin (default AABB mode).
  if (cache.BatchSphereSsbo == 0)
  {
    glGenBuffers(1, &cache.BatchSphereSsbo);
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, cache.BatchSphereSsbo);
  const void *primary = Culler_.IsSphereMode()
                            ? static_cast<const void *>(spheres.data())
                            : static_cast<const void *>(aabb_min.data());
  if (sphere_bytes > cache.BatchSphereCapacity)
  {
    glBufferData(GL_SHADER_STORAGE_BUFFER,
                 static_cast<GLsizeiptr>(sphere_bytes), primary,
                 GL_DYNAMIC_DRAW);
    cache.BatchSphereCapacity = sphere_bytes;
  }
  else
  {
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                    static_cast<GLsizeiptr>(sphere_bytes), primary);
  }

  if (!Culler_.IsSphereMode())
  {
    if (cache.CullAabbMaxSsbo == 0)
    {
      glGenBuffers(1, &cache.CullAabbMaxSsbo);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, cache.CullAabbMaxSsbo);
    if (sphere_bytes > cache.CullAabbMaxCapacity)
    {
      glBufferData(GL_SHADER_STORAGE_BUFFER,
                   static_cast<GLsizeiptr>(sphere_bytes), aabb_max.data(),
                   GL_DYNAMIC_DRAW);
      cache.CullAabbMaxCapacity = sphere_bytes;
    }
    else
    {
      glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                      static_cast<GLsizeiptr>(sphere_bytes), aabb_max.data());
    }
  }

  if (cache.CullVisSsbo == 0)
  {
    glGenBuffers(1, &cache.CullVisSsbo);
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, cache.CullVisSsbo);
  if (vis_bytes > cache.CullVisCapacity)
  {
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(vis_bytes),
                 nullptr, GL_DYNAMIC_DRAW);
    cache.CullVisCapacity = vis_bytes;
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  ++cache.batchTableRevision;
  cache.GpuCompactActive = true;
  cache.IndirectCullReady = false;
  cache.CompactVisCpuSynced = false;
#endif
}

void UMdiVertexPoolStore::RefreshPassRefs(
    GreedyGpuPassCache &cache, const UChunkMeshCache &meshCache,
    const std::vector<GreedyBatchRef> &refs, uint64_t mesh_revision,
    uint64_t cull_revision, uint64_t sort_revision, bool consume_dirty)
{
  const bool geometry_refresh = !(cache.meshRevision == mesh_revision &&
                                  cache.sortRevision == sort_revision);
  // Single write path: parent RefreshPassRefs → GreedyVertexPool::Allocate
  // (glMapBufferRange). Do not stage a second MappedVbo copy (draw uses pool).
  UCpuStagingGpuStore::RefreshPassRefs(cache, meshCache, refs, mesh_revision,
                                       cull_revision, sort_revision,
                                       consume_dirty);
  const bool cull_ssbo_stale =
      cache.usesVertexPool && !refs.empty() && !cache.GpuCompactActive;
  if ((geometry_refresh || cull_ssbo_stale) && cache.usesVertexPool &&
      !refs.empty())
  {
    ++MappedUploadFrames;
    RebuildIndirectCmdTable(cache);
  }
}

void UMdiVertexPoolStore::ApplyFrustumInstanceCull(GreedyGpuPassCache &cache,
                                                   const Frustum &frustum,
                                                   const glm::vec3 &camera_pos,
                                                   float max_cull_distance,
                                                   bool horizontal_distance)
{
  Culler_.ApplyFrustumInstanceCull(cache, frustum, camera_pos,
                                   max_cull_distance, horizontal_distance,
                                   CullDiagnostics_);
}

bool UMdiVertexPoolStore::SyncCompactVisToCpu(GreedyGpuPassCache &cache)
{
  return Culler_.SyncCompactVisToCpu(cache);
}

bool UMdiVertexPoolStore::ApplyGpuCompactCull(
    GreedyGpuPassCache &cache, const Frustum &frustum,
    const glm::vec3 &camera_pos, float max_cull_distance,
    bool horizontal_distance, int probe_period, bool force_probe)
{
  return Culler_.ApplyGpuCompactCull(
      cache, frustum, camera_pos, max_cull_distance, horizontal_distance,
      probe_period, force_probe, CullDiagnostics_,
      [this](GreedyGpuPassCache &target) { RebuildIndirectCmdTable(target); });
}

void *UMdiVertexPoolStore::MapBucket(MeshGpuBucketHandle handle, size_t bytes)
{
  MappedHandle = handle;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (bytes == 0)
  {
    StagingScratch.clear();
    MappedPtr = nullptr;
    return nullptr;
  }
  if (MappedVbo == 0)
  {
    glGenBuffers(1, &MappedVbo);
  }
  glBindBuffer(GL_ARRAY_BUFFER, MappedVbo);
  if (bytes > MappedVboCapacity)
  {
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr,
                 GL_DYNAMIC_DRAW);
    MappedVboCapacity = bytes;
  }
  MappedPtr =
      glMapBufferRange(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(bytes),
                       GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
  if (MappedPtr)
  {
    StagingScratch.clear();
    return MappedPtr;
  }
  // Fallback CPU scratch if map fails.
#endif
  StagingScratch.resize(bytes);
  MappedPtr = StagingScratch.empty() ? nullptr : StagingScratch.data();
  return MappedPtr;
}

void UMdiVertexPoolStore::UnmapBucket(MeshGpuBucketHandle handle)
{
  (void)handle;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (MappedVbo != 0 && MappedPtr && StagingScratch.empty())
  {
    glBindBuffer(GL_ARRAY_BUFFER, MappedVbo);
    glUnmapBuffer(GL_ARRAY_BUFFER);
  }
  else if (MappedVbo != 0 && !StagingScratch.empty())
  {
    // Mapped failed earlier — upload scratch.
    glBindBuffer(GL_ARRAY_BUFFER, MappedVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(StagingScratch.size()),
                    StagingScratch.data());
  }
#endif
  MappedPtr = nullptr;
}

void UMdiVertexPoolStore::FlipBucketOwnership(MeshGpuBucketHandle handle)
{
  (void)handle;
  MappedHandle = {};
  StagingScratch.clear();
  MappedPtr = nullptr;
}

} // namespace cutum
