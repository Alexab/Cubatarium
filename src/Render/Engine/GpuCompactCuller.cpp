#include "Render/Engine/GpuCompactCuller.h"

#include "Gpu/GlIncludes.h"
#include "Render/Backend/GpuHotPathFallback.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Render/Engine/MdiCullDiagnostics.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "glog/logging.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

namespace cutum
{
namespace
{

enum class GpuCullMode
{
  Aabb,
  Sphere,
  Cpu
};

class UScopedElapsedTimer
{
public:
  explicit UScopedElapsedTimer(double &elapsedMs)
      : ElapsedMs_(elapsedMs), Begin_(std::chrono::steady_clock::now())
  {
  }

  ~UScopedElapsedTimer() { Stop(); }

  void Stop()
  {
    if (!Active_)
    {
      return;
    }
    ElapsedMs_ += std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - Begin_)
                      .count();
    Active_ = false;
  }

private:
  double &ElapsedMs_;
  std::chrono::steady_clock::time_point Begin_;
  bool Active_{true};
};

GpuCullMode ResolveGpuCullMode()
{
  static const char *const env = std::getenv("CUBATARIUM_GPU_CULL_MODE");
  if (!env || !*env)
  {
    return GpuCullMode::Aabb;
  }
  const std::string v(env);
  if (v == "sphere")
  {
    return GpuCullMode::Sphere;
  }
  if (v == "cpu")
  {
    return GpuCullMode::Cpu;
  }
  return GpuCullMode::Aabb;
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
// Matches Frustum::IntersectsChunkAABB plane skips (near/top/bottom = 2,3,4).
const char *kCompactCullAabbCompute = R"(#version 430
layout(local_size_x = 64) in;
struct DrawCmd {
  uint count;
  uint instanceCount;
  uint firstIndex;
  int baseVertex;
  uint baseInstance;
};
layout(std430, binding = 0) readonly buffer AabbMinBuf { vec4 aabbMin[]; };
layout(std430, binding = 4) readonly buffer AabbMaxBuf { vec4 aabbMax[]; };
layout(std430, binding = 1) buffer Cmds { DrawCmd cmds[]; };
layout(std430, binding = 2) writeonly buffer Vis { uint vis[]; };
layout(std430, binding = 5) buffer Stats { uint visibleCount; };
layout(std140, binding = 3) uniform FrustumUBO {
  vec4 planes[6];
  vec4 camPosMaxDist;
  uint batchCount;
  uint horizontalDist;
  uint _pad1;
  uint _pad2;
};

bool aabbInFrustum(vec3 bmin, vec3 bmax, vec3 cam, float maxDist,
                   bool horiz) {
  if (cam.x >= bmin.x && cam.x <= bmax.x &&
      cam.y >= bmin.y && cam.y <= bmax.y &&
      cam.z >= bmin.z && cam.z <= bmax.z) {
    return true;
  }
  if (maxDist > 0.0) {
    vec3 c = (bmin + bmax) * 0.5;
    float d = horiz ? length(vec2(c.x - cam.x, c.z - cam.z))
                    : length(c - cam);
    if (d <= maxDist) {
      return true;
    }
  }
  for (int i = 0; i < 6; ++i) {
    if (i == 2 || i == 3 || i == 4) continue;
    vec3 n = planes[i].xyz;
    vec3 p = bmin;
    if (n.x >= 0.0) p.x = bmax.x;
    if (n.y >= 0.0) p.y = bmax.y;
    if (n.z >= 0.0) p.z = bmax.z;
    if (dot(n, p) + planes[i].w < 0.0) {
      return false;
    }
  }
  return true;
}

void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= batchCount) {
    return;
  }
  vec3 bmin = aabbMin[i].xyz;
  vec3 bmax = aabbMax[i].xyz;
  const bool ok =
      aabbInFrustum(bmin, bmax, camPosMaxDist.xyz, camPosMaxDist.w,
                    horizontalDist != 0u) &&
      cmds[i].count > 0u;
  cmds[i].instanceCount = ok ? 1u : 0u;
  vis[i] = ok ? 1u : 0u;
  if (ok) {
    atomicAdd(visibleCount, 1u);
  }
}
)";

const char *kCompactCullSphereCompute = R"(#version 430
layout(local_size_x = 64) in;
struct DrawCmd {
  uint count;
  uint instanceCount;
  uint firstIndex;
  int baseVertex;
  uint baseInstance;
};
layout(std430, binding = 0) readonly buffer Spheres { vec4 spheres[]; };
layout(std430, binding = 1) buffer Cmds { DrawCmd cmds[]; };
layout(std430, binding = 2) writeonly buffer Vis { uint vis[]; };
layout(std430, binding = 5) buffer Stats { uint visibleCount; };
layout(std140, binding = 3) uniform FrustumUBO {
  vec4 planes[6];
  vec4 camPosMaxDist;
  uint batchCount;
  uint horizontalDist;
  uint _pad1;
  uint _pad2;
};

bool sphereInFrustum(vec3 c, float r) {
  for (int i = 0; i < 6; ++i) {
    if (i == 2 || i == 3 || i == 4) continue;
    if (dot(planes[i].xyz, c) + planes[i].w < -r) {
      return false;
    }
  }
  return true;
}

void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= batchCount) {
    return;
  }
  vec4 a = spheres[i];
  vec3 c = a.xyz;
  float r = a.w;
  float maxDist = camPosMaxDist.w;
  bool inDist = true;
  if (maxDist > 0.0) {
    vec3 cam = camPosMaxDist.xyz;
    float d = horizontalDist != 0u
                  ? length(vec2(c.x - cam.x, c.z - cam.z))
                  : length(c - cam);
    inDist = d <= maxDist + r;
  }
  const bool ok = sphereInFrustum(c, r) && inDist && cmds[i].count > 0u;
  cmds[i].instanceCount = ok ? 1u : 0u;
  vis[i] = ok ? 1u : 0u;
  if (ok) {
    atomicAdd(visibleCount, 1u);
  }
}
)";
#endif

struct FailOpenProbeResult
{
  uint64_t AabbOn{0};
  uint64_t Eligible{0};
  bool AnyDegenerate{false};
  bool Probed{false};
};

FailOpenProbeResult ProbeAndRepairFailOpenAabb(
    GreedyGpuPassCache &cache, const Frustum &frustum,
    const glm::vec3 &cameraPos, float maxCullDistance, bool horizontalDistance,
    int probePeriod, bool forceProbe, UMdiCullDiagnostics &diagnostics)
{
  FailOpenProbeResult result{};
  ++cache.FailOpenProbeTick;
  result.Probed = ShouldProbeFailOpenAabb(
      cache.FailOpenProbeTick, cache.GpuCompactActive,
      cache.ConsecutiveFailOpenN, probePeriod > 0 ? probePeriod : 6,
      forceProbe);
  if (result.Probed)
  {
    UScopedElapsedTimer aabbProbeTimer(diagnostics.LastCullAabbProbeCpuMs);
    for (const GreedyGpuBatch &b : cache.batches)
    {
      if (!b.pooled || b.indexCountGl <= 0)
      {
        continue;
      }
      ++result.Eligible;
      if (BatchCullAabbDegenerate(b.cullAabbMin, b.cullAabbMax))
      {
        result.AnyDegenerate = true;
      }
      const glm::vec3 bmin(b.cullAabbMin[0], b.cullAabbMin[1],
                           b.cullAabbMin[2]);
      const glm::vec3 bmax(b.cullAabbMax[0], b.cullAabbMax[1],
                           b.cullAabbMax[2]);
      if (frustum.IntersectsChunkAABB(bmin, bmax, cameraPos, maxCullDistance,
                                      horizontalDistance))
      {
        ++result.AabbOn;
      }
    }
    diagnostics.LastCpuAabbWouldOn = result.AabbOn;
    diagnostics.LastCullOpaqueTotal = result.Eligible;
  }
  else
  {
    UScopedElapsedTimer aabbProbeTimer(diagnostics.LastCullAabbProbeCpuMs);
    for (const GreedyGpuBatch &b : cache.batches)
    {
      if (b.pooled && b.indexCountGl > 0)
      {
        ++result.Eligible;
      }
    }
    diagnostics.LastCullOpaqueTotal = result.Eligible;
    diagnostics.LastCpuAabbWouldOn = cache.LastGoodCullOn;
    result.AabbOn = cache.LastGoodCullOn > 0 ? cache.LastGoodCullOn : 1;
  }

  if (result.Probed && ShouldFailOpenGpuCompactCull(
                           result.AabbOn, result.Eligible, result.AnyDegenerate))
  {
    UScopedElapsedTimer aabbRepairTimer(diagnostics.LastCullAabbProbeCpuMs);
    bool repaired = false;
    for (GreedyGpuBatch &b : cache.batches)
    {
      if (!b.pooled || b.indexCountGl <= 0)
      {
        continue;
      }
      if (BatchCullAabbDegenerate(b.cullAabbMin, b.cullAabbMax))
      {
        FillChunkCullFields(b.chunkCoord, b.cullSphere, b.cullAabbMin,
                            b.cullAabbMax);
        repaired = true;
      }
    }
    if (repaired)
    {
      result.AabbOn = 0;
      result.AnyDegenerate = false;
      for (const GreedyGpuBatch &b : cache.batches)
      {
        if (!b.pooled || b.indexCountGl <= 0)
        {
          continue;
        }
        if (BatchCullAabbDegenerate(b.cullAabbMin, b.cullAabbMax))
        {
          result.AnyDegenerate = true;
        }
        const glm::vec3 bmin(b.cullAabbMin[0], b.cullAabbMin[1],
                             b.cullAabbMin[2]);
        const glm::vec3 bmax(b.cullAabbMax[0], b.cullAabbMax[1],
                             b.cullAabbMax[2]);
        if (frustum.IntersectsChunkAABB(bmin, bmax, cameraPos, maxCullDistance,
                                        horizontalDistance))
        {
          ++result.AabbOn;
        }
      }
      diagnostics.LastCpuAabbWouldOn = result.AabbOn;
      cache.GpuCompactActive = false;
    }
  }
  return result;
}

} // namespace

UGpuCompactCuller::~UGpuCompactCuller() { DestroyGpuResources(); }

void UGpuCompactCuller::DestroyGpuResources()
{
  if (CullProgram_ != 0)
  {
    glDeleteProgram(CullProgram_);
    CullProgram_ = 0;
  }
  if (CullFrustumUbo_ != 0)
  {
    glDeleteBuffers(1, &CullFrustumUbo_);
    CullFrustumUbo_ = 0;
  }
  if (CullStatsSsbo_ != 0)
  {
    glDeleteBuffers(1, &CullStatsSsbo_);
    CullStatsSsbo_ = 0;
  }
  CullInitAttempted_ = false;
}

void UGpuCompactCuller::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  for (const auto name : {CullFrustumUbo_, CullStatsSsbo_})
  {
    out.Add(TerrainGpuBufferRole::MdiScratch, name);
  }
}

bool UGpuCompactCuller::EnsureCullProgram()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return false;
#else
  const GpuCullMode mode = ResolveGpuCullMode();
  const bool wantSphere = mode == GpuCullMode::Sphere;
  if (CullInitAttempted_ && CullProgram_ != 0 &&
      CullProgramIsSphere_ == wantSphere)
  {
    return true;
  }
  if (CullProgram_ != 0 && CullProgramIsSphere_ != wantSphere)
  {
    glDeleteProgram(CullProgram_);
    CullProgram_ = 0;
    CullInitAttempted_ = false;
  }
  if (CullInitAttempted_)
  {
    return CullProgram_ != 0;
  }
  CullInitAttempted_ = true;
  const char *src =
      wantSphere ? kCompactCullSphereCompute : kCompactCullAabbCompute;
  const GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok)
  {
    char log[512];
    glGetShaderInfoLog(sh, 512, nullptr, log);
    LOG(WARNING) << "[MdiStore] compact cull compile failed: " << log;
    glDeleteShader(sh);
    return false;
  }
  CullProgram_ = glCreateProgram();
  glAttachShader(CullProgram_, sh);
  glLinkProgram(CullProgram_);
  glDeleteShader(sh);
  glGetProgramiv(CullProgram_, GL_LINK_STATUS, &ok);
  if (!ok)
  {
    LOG(WARNING) << "[MdiStore] compact cull link failed";
    glDeleteProgram(CullProgram_);
    CullProgram_ = 0;
    return false;
  }
  if (CullFrustumUbo_ == 0)
  {
    glGenBuffers(1, &CullFrustumUbo_);
  }
  if (CullStatsSsbo_ == 0)
  {
    glGenBuffers(1, &CullStatsSsbo_);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, CullStatsSsbo_);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(uint32_t), nullptr,
                 GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  }
  CullProgramIsSphere_ = wantSphere;
  return true;
#endif
}

void UGpuCompactCuller::ApplyFrustumInstanceCull(
    GreedyGpuPassCache &cache, const Frustum &frustum,
    const glm::vec3 &cameraPos, float maxCullDistance, bool horizontalDistance,
    UMdiCullDiagnostics &diagnostics)
{
  UScopedElapsedTimer fallbackTimer(diagnostics.LastCullFallbackCpuMs);
  uint64_t on = 0;
  uint64_t total = 0;
  for (GreedyGpuBatch &b : cache.batches)
  {
    if (!b.pooled || b.indexCountGl <= 0)
    {
      b.drawInstanceCount = 0;
      continue;
    }
    ++total;
    const glm::vec3 bmin(b.cullAabbMin[0], b.cullAabbMin[1], b.cullAabbMin[2]);
    const glm::vec3 bmax(b.cullAabbMax[0], b.cullAabbMax[1], b.cullAabbMax[2]);
    const bool vis = frustum.IntersectsChunkAABB(
        bmin, bmax, cameraPos, maxCullDistance, horizontalDistance);
    b.drawInstanceCount = vis ? 1u : 0u;
    if (vis)
    {
      ++on;
    }
  }
  diagnostics.LastCullOpaqueTotal = total;
  diagnostics.LastCullOpaqueOn = on;
  diagnostics.LastCpuAabbWouldOn = on;
  cache.IndirectCullReady = true;
  cache.GpuCompactActive = false;
  cache.CompactVisCpuSynced = true;
}

bool UGpuCompactCuller::SyncCompactVisToCpu(GreedyGpuPassCache &cache)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)cache;
  return false;
#else
  NoteGpuHotPathFallback();
  if (!cache.GpuCompactActive || cache.CompactVisCpuSynced ||
      cache.CullVisSsbo == 0 || cache.batches.empty())
  {
    return cache.CompactVisCpuSynced;
  }
  const size_t n = cache.batches.size();
  std::vector<uint32_t> vis(n, 0);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, cache.CullVisSsbo);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                     static_cast<GLsizeiptr>(n * sizeof(uint32_t)), vis.data());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  for (size_t i = 0; i < n; ++i)
  {
    cache.batches[i].drawInstanceCount = vis[i] ? 1u : 0u;
  }
  cache.CompactVisCpuSynced = true;
  return true;
#endif
}

bool UGpuCompactCuller::ApplyGpuCompactCull(
    GreedyGpuPassCache &cache, const Frustum &frustum,
    const glm::vec3 &cameraPos, float maxCullDistance, bool horizontalDistance,
    int probePeriod, bool forceProbe, UMdiCullDiagnostics &diagnostics,
    const std::function<void(GreedyGpuPassCache &)> &rebuildIndirectTable)
{
  diagnostics.ResetFrameCounters();
  UScopedElapsedTimer totalTimer(diagnostics.LastCullTotalMs);

  const FailOpenProbeResult probe = ProbeAndRepairFailOpenAabb(
      cache, frustum, cameraPos, maxCullDistance, horizontalDistance,
      probePeriod, forceProbe, diagnostics);

  if (probe.Probed && ShouldFailOpenGpuCompactCull(
                          probe.AabbOn, probe.Eligible, probe.AnyDegenerate))
  {
    ++cache.ConsecutiveFailOpenN;
    if (!ShouldThrottleFailOpenGpuCompact(cache.ConsecutiveFailOpenN) &&
        cache.LastGoodCullOn > 0 && cache.GpuCompactActive)
    {
      diagnostics.LastCullOpaqueOn = cache.LastGoodCullOn;
      diagnostics.LastCullOpaqueTotal = probe.Eligible;
      return true;
    }
    ApplyFrustumInstanceCull(cache, frustum, cameraPos, maxCullDistance,
                             horizontalDistance, diagnostics);
    if (diagnostics.LastCullOpaqueOn == 0 && probe.Eligible > 0)
    {
      for (GreedyGpuBatch &b : cache.batches)
      {
        if (b.pooled && b.indexCountGl > 0)
        {
          b.drawInstanceCount = 1;
        }
      }
      diagnostics.LastCullOpaqueOn = probe.Eligible;
      diagnostics.LastCpuAabbWouldOn = probe.Eligible;
      cache.IndirectCullReady = true;
      cache.GpuCompactActive = false;
    }
    cache.ConsecutiveFailOpenN = 0;
    return false;
  }
  cache.ConsecutiveFailOpenN = 0;

  if (ResolveGpuCullMode() == GpuCullMode::Cpu)
  {
    ApplyFrustumInstanceCull(cache, frustum, cameraPos, maxCullDistance,
                             horizontalDistance, diagnostics);
    return false;
  }

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)rebuildIndirectTable;
  ApplyFrustumInstanceCull(cache, frustum, cameraPos, maxCullDistance,
                           horizontalDistance, diagnostics);
  return false;
#else
  UScopedElapsedTimer setupTimer(diagnostics.LastCullSetupCpuMs);
  if (!EnsureCullProgram() || cache.batches.empty())
  {
    if (!cache.batches.empty() && !cache.GpuCompactActive &&
        rebuildIndirectTable)
    {
      rebuildIndirectTable(cache);
    }
    if (!cache.GpuCompactActive)
    {
      setupTimer.Stop();
      ApplyFrustumInstanceCull(cache, frustum, cameraPos, maxCullDistance,
                               horizontalDistance, diagnostics);
    }
    return cache.GpuCompactActive;
  }
  if (!cache.GpuCompactActive || cache.IndirectCmdsBuffer == 0 ||
      cache.BatchSphereSsbo == 0 || cache.CullVisSsbo == 0 ||
      (!CullProgramIsSphere_ && cache.CullAabbMaxSsbo == 0))
  {
    if (rebuildIndirectTable)
    {
      rebuildIndirectTable(cache);
    }
  }
  if (!cache.GpuCompactActive)
  {
    setupTimer.Stop();
    ApplyFrustumInstanceCull(cache, frustum, cameraPos, maxCullDistance,
                             horizontalDistance, diagnostics);
    return false;
  }

#ifndef NDEBUG
  assert(cache.passId != GreedyGpuPassId::Unknown);
  assert(cache.batchTableRevision > 0);
  if (!CullProgramIsSphere_)
  {
    assert(cache.CullAabbMaxSsbo != 0);
    assert(cache.BatchSphereSsbo != 0);
  }
#endif

  struct FrustumUboData
  {
    float Planes[6][4];
    float CamPosMaxDist[4];
    uint32_t BatchCount;
    uint32_t HorizontalDist;
    uint32_t Pad[2];
  } ubo{};
  for (int i = 0; i < 6; ++i)
  {
    ubo.Planes[i][0] = frustum.planes[static_cast<size_t>(i)].x;
    ubo.Planes[i][1] = frustum.planes[static_cast<size_t>(i)].y;
    ubo.Planes[i][2] = frustum.planes[static_cast<size_t>(i)].z;
    ubo.Planes[i][3] = frustum.planes[static_cast<size_t>(i)].w;
  }
  ubo.CamPosMaxDist[0] = cameraPos.x;
  ubo.CamPosMaxDist[1] = cameraPos.y;
  ubo.CamPosMaxDist[2] = cameraPos.z;
  ubo.CamPosMaxDist[3] = maxCullDistance;
  ubo.BatchCount = static_cast<uint32_t>(cache.batches.size());
  ubo.HorizontalDist = horizontalDistance ? 1u : 0u;

  const uint32_t zero = 0;
  if (CullStatsSsbo_ != 0)
  {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, CullStatsSsbo_);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(uint32_t), &zero);
  }

  glBindBuffer(GL_UNIFORM_BUFFER, CullFrustumUbo_);
  glBufferData(GL_UNIFORM_BUFFER, sizeof(ubo), &ubo, GL_DYNAMIC_DRAW);
  glBindBufferBase(GL_UNIFORM_BUFFER, 3, CullFrustumUbo_);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, cache.BatchSphereSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, cache.IndirectCmdsBuffer);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, cache.CullVisSsbo);
  if (CullStatsSsbo_ != 0)
  {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, CullStatsSsbo_);
  }
  if (!CullProgramIsSphere_ && cache.CullAabbMaxSsbo != 0)
  {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, cache.CullAabbMaxSsbo);
  }
  glUseProgram(CullProgram_);
  setupTimer.Stop();

  const uint32_t n = ubo.BatchCount;
  UScopedElapsedTimer queryPollTimer(diagnostics.LastCullQueryPollCpuMs);
  const int gpuSlot = diagnostics.PrepareTimestampSlotForPass(cache.passId);
  queryPollTimer.Stop();

  const auto submitT0 = std::chrono::steady_clock::now();
  diagnostics.BeginTimestampQuery(gpuSlot);
  glDispatchCompute((n + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);
  diagnostics.EndTimestampQuery(gpuSlot, cache.passId);
  glUseProgram(0);
  diagnostics.LastCullSubmitCpuMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitT0)
          .count();

  UScopedElapsedTimer postSubmitTimer(diagnostics.LastCullPostSubmitCpuMs);
  diagnostics.PollCullStatsAsyncRing();
  const bool statsEnabled = diagnostics.ConsumeStatsReadbackEnabled();
  if (statsEnabled)
  {
    diagnostics.ArmCullStatsAsyncSample(CullStatsSsbo_, cache.passId);
  }
  if (statsEnabled && diagnostics.StagedCullStatsValid())
  {
    diagnostics.LastCullOpaqueOn = diagnostics.StagedCullStatsVisible();
  }
  else
  {
    diagnostics.LastCullOpaqueOn = diagnostics.LastCpuAabbWouldOn;
  }

  {
    UScopedElapsedTimer batchStateTimer(diagnostics.LastCullBatchStateCpuMs);
    for (GreedyGpuBatch &b : cache.batches)
    {
      b.drawInstanceCount = (b.pooled && b.indexCountGl > 0) ? 1u : 0u;
    }
  }
  cache.IndirectCullReady = true;
  cache.GpuCompactActive = true;
  cache.CompactVisCpuSynced = false;
  if (diagnostics.LastCullOpaqueOn > 0)
  {
    cache.LastGoodCullOn = diagnostics.LastCullOpaqueOn;
  }
  postSubmitTimer.Stop();
  const double postSubmitAttributedMs = diagnostics.LastCullStatsPollCpuMs +
                                        diagnostics.LastCullStatsArmCpuMs +
                                        diagnostics.LastCullBatchStateCpuMs;
  diagnostics.LastCullPostSubmitOtherCpuMs = (std::max)(
      0.0, diagnostics.LastCullPostSubmitCpuMs - postSubmitAttributedMs);
  return true;
#endif
}

} // namespace cutum
