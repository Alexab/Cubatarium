#include "Render/Engine/MdiCullDiagnostics.h"

#include "Gpu/GlIncludes.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include <atomic>
#include <chrono>

namespace cutum
{
namespace
{

uint64_t gCullStatsReadback = 0;
uint64_t gCullStatsSyncReadN = 0;
std::atomic<bool> gCullStatsReadbackOnce{false};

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

} // namespace

UMdiCullDiagnostics::~UMdiCullDiagnostics() { DestroyGpuResources(); }

void UMdiCullDiagnostics::DestroyGpuResources()
{
  DestroyCullStatsAsyncRing();
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (CullGpuTimeRing_.Initialized)
  {
    glDeleteQueries(GpuTimestampQueryRing::kSlots, CullGpuTimeRing_.Queries);
    CullGpuTimeRing_.Initialized = false;
  }
#endif
}

void UMdiCullDiagnostics::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  for (const auto name : CullStatsAsync_.Staging)
  {
    out.Add(TerrainGpuBufferRole::MdiScratch, name);
  }
}

void UMdiCullDiagnostics::ResetFrameCounters()
{
  LastCullOpaqueTotal = 0;
  LastCullOpaqueOn = 0;
  LastCpuAabbWouldOn = 0;
  LastCullSubmitCpuMs = 0.0;
  LastCullTotalMs = 0.0;
  LastCullAabbProbeCpuMs = 0.0;
  LastCullFallbackCpuMs = 0.0;
  LastCullSetupCpuMs = 0.0;
  LastCullQueryPollCpuMs = 0.0;
  LastCullPostSubmitCpuMs = 0.0;
  LastCullStatsPollCpuMs = 0.0;
  LastCullStatsFencePollCpuMs = 0.0;
  LastCullStatsBufferReadCpuMs = 0.0;
  LastCullStatsArmCpuMs = 0.0;
  LastCullBatchStateCpuMs = 0.0;
  LastCullPostSubmitOtherCpuMs = 0.0;
  LastCullGpuExecMs_ = -1.0;
}

void UMdiCullDiagnostics::InitCullGpuTimingIfNeeded()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  CullGpuTimingAvailable_ = false;
  return;
#else
  if (CullGpuTimeRing_.Initialized)
  {
    return;
  }
  glGenQueries(GpuTimestampQueryRing::kSlots, CullGpuTimeRing_.Queries);
  CullGpuTimeRing_.Initialized = true;
  CullGpuTimingAvailable_ = true;
#endif
}

void UMdiCullDiagnostics::BeginCullGpuTimestamp()
{
  InitCullGpuTimingIfNeeded();
}

void UMdiCullDiagnostics::EndCullGpuTimestamp(uint64_t frameId)
{
  (void)frameId;
  PollCullGpuTimestampRing();
}

void UMdiCullDiagnostics::EnsureCullStatsAsyncRing()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return;
#else
  if (CullStatsAsync_.Initialized)
  {
    return;
  }
  glGenBuffers(CullStatsAsyncRing::kSlots, CullStatsAsync_.Staging);
  for (int i = 0; i < CullStatsAsyncRing::kSlots; ++i)
  {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, CullStatsAsync_.Staging[i]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(uint32_t), nullptr,
                 GL_DYNAMIC_READ);
    CullStatsAsync_.Fence[i] = nullptr;
    CullStatsAsync_.Pending[i] = false;
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  CullStatsAsync_.WriteIdx = 0;
  CullStatsAsync_.Initialized = true;
#endif
}

void UMdiCullDiagnostics::DestroyCullStatsAsyncRing()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!CullStatsAsync_.Initialized)
  {
    return;
  }
  for (int i = 0; i < CullStatsAsyncRing::kSlots; ++i)
  {
    if (CullStatsAsync_.Fence[i])
    {
      glDeleteSync(static_cast<GLsync>(CullStatsAsync_.Fence[i]));
      CullStatsAsync_.Fence[i] = nullptr;
    }
    CullStatsAsync_.Pending[i] = false;
  }
  glDeleteBuffers(CullStatsAsyncRing::kSlots, CullStatsAsync_.Staging);
  for (int i = 0; i < CullStatsAsyncRing::kSlots; ++i)
  {
    CullStatsAsync_.Staging[i] = 0;
  }
  CullStatsAsync_.Initialized = false;
#endif
}

void UMdiCullDiagnostics::PollCullStatsAsyncRing()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return;
#else
  UScopedElapsedTimer pollTimer(LastCullStatsPollCpuMs);
  if (!CullStatsAsync_.Initialized)
  {
    return;
  }
  for (int i = 0; i < CullStatsAsyncRing::kSlots; ++i)
  {
    if (!CullStatsAsync_.Pending[i])
    {
      continue;
    }
    auto *fence = static_cast<GLsync>(CullStatsAsync_.Fence[i]);
    if (!fence)
    {
      CullStatsAsync_.Pending[i] = false;
      continue;
    }
    GLenum r = GL_WAIT_FAILED;
    {
      UScopedElapsedTimer fencePollTimer(LastCullStatsFencePollCpuMs);
      r = glClientWaitSync(fence, 0, 0);
    }
    if (r == GL_TIMEOUT_EXPIRED)
    {
      continue;
    }
    if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED)
    {
      uint32_t visible = 0;
      {
        UScopedElapsedTimer bufferReadTimer(LastCullStatsBufferReadCpuMs);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, CullStatsAsync_.Staging[i]);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(uint32_t),
                           &visible);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
      }
      ++gCullStatsReadback;
      StagedCullStatsVisible_ = visible;
      StagedCullStatsValid_ = true;
    }
    glDeleteSync(fence);
    CullStatsAsync_.Fence[i] = nullptr;
    CullStatsAsync_.Pending[i] = false;
  }
#endif
}

void UMdiCullDiagnostics::ArmCullStatsAsyncSample(GLuint cullStatsSsbo,
                                                  GreedyGpuPassId passId)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)cullStatsSsbo;
  (void)passId;
  return;
#else
  UScopedElapsedTimer armTimer(LastCullStatsArmCpuMs);
  if (cullStatsSsbo == 0)
  {
    return;
  }
  EnsureCullStatsAsyncRing();
  if (!CullStatsAsync_.Initialized)
  {
    return;
  }
  int slot = -1;
  for (int offset = 0; offset < CullStatsAsyncRing::kSlots; ++offset)
  {
    const int candidate =
        (CullStatsAsync_.WriteIdx + offset) % CullStatsAsyncRing::kSlots;
    if (!CullStatsAsync_.Pending[candidate])
    {
      slot = candidate;
      break;
    }
  }
  if (slot < 0)
  {
    return;
  }
  glBindBuffer(GL_COPY_READ_BUFFER, cullStatsSsbo);
  glBindBuffer(GL_COPY_WRITE_BUFFER, CullStatsAsync_.Staging[slot]);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                  GL_BUFFER_UPDATE_BARRIER_BIT);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                      sizeof(uint32_t));
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  CullStatsAsync_.Fence[slot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  CullStatsAsync_.Pending[slot] = CullStatsAsync_.Fence[slot] != nullptr;
  CullStatsAsync_.PassIds[slot] = passId;
  CullStatsAsync_.FrameIds[slot] = CullGpuTimeRing_.NextSubmission;
  CullStatsAsync_.WriteIdx = (slot + 1) % CullStatsAsyncRing::kSlots;
#endif
}

void UMdiCullDiagnostics::PollCullGpuTimestampRing()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  LastCullGpuExecMs_ = -1.0;
  CullGpuTimingAvailable_ = false;
  return;
#else
  if (!CullGpuTimeRing_.Initialized)
  {
    LastCullGpuExecMs_ = -1.0;
    return;
  }
  for (int readIdx = 0; readIdx < GpuTimestampQueryRing::kSlots; ++readIdx)
  {
    if (!CullGpuTimeRing_.Pending[readIdx])
    {
      continue;
    }
    GLuint available = 0;
    glGetQueryObjectuiv(CullGpuTimeRing_.Queries[readIdx],
                        GL_QUERY_RESULT_AVAILABLE, &available);
    if (!available)
    {
      continue;
    }
    GLuint64 elapsedNs = 0;
    glGetQueryObjectui64v(CullGpuTimeRing_.Queries[readIdx], GL_QUERY_RESULT,
                          &elapsedNs);
    const size_t pass = static_cast<size_t>(CullGpuTimeRing_.PassIds[readIdx]);
    if (pass < 4 &&
        CullGpuTimeRing_.FrameIds[readIdx] > ReadyCullGpuSequence_[pass])
    {
      ReadyCullGpuMs_[pass] = static_cast<double>(elapsedNs) / 1.0e6;
      ReadyCullGpuSequence_[pass] = CullGpuTimeRing_.FrameIds[readIdx];
    }
    CullGpuTimeRing_.Pending[readIdx] = false;
  }
#endif
}

int UMdiCullDiagnostics::PrepareTimestampSlotForPass(GreedyGpuPassId passId)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)passId;
  return -1;
#else
  InitCullGpuTimingIfNeeded();
  PollCullGpuTimestampRing();
  const size_t timingPass = static_cast<size_t>(passId);
  if (timingPass < 4)
  {
    LastCullGpuExecMs_ = ReadyCullGpuMs_[timingPass];
    ReadyCullGpuMs_[timingPass] = -1.0;
  }
  if (!CullGpuTimingAvailable_)
  {
    return -1;
  }
  for (int offset = 0; offset < GpuTimestampQueryRing::kSlots; ++offset)
  {
    const int candidate =
        (CullGpuTimeRing_.WriteIdx + offset) % GpuTimestampQueryRing::kSlots;
    if (!CullGpuTimeRing_.Pending[candidate])
    {
      return candidate;
    }
  }
  return -1;
#endif
}

void UMdiCullDiagnostics::BeginTimestampQuery(int slot)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (slot >= 0 && slot < GpuTimestampQueryRing::kSlots)
  {
    glBeginQuery(GL_TIME_ELAPSED, CullGpuTimeRing_.Queries[slot]);
  }
#else
  (void)slot;
#endif
}

void UMdiCullDiagnostics::EndTimestampQuery(int slot, GreedyGpuPassId passId)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (slot >= 0 && slot < GpuTimestampQueryRing::kSlots)
  {
    glEndQuery(GL_TIME_ELAPSED);
    CullGpuTimeRing_.FrameIds[slot] = CullGpuTimeRing_.NextSubmission++;
    CullGpuTimeRing_.PassIds[slot] = passId;
    CullGpuTimeRing_.Pending[slot] = true;
    CullGpuTimeRing_.WriteIdx = (slot + 1) % GpuTimestampQueryRing::kSlots;
  }
#else
  (void)slot;
  (void)passId;
#endif
}

bool UMdiCullDiagnostics::ConsumeStatsReadbackEnabled()
{
  return CullStatsReadbackEnabled_ ||
         gCullStatsReadbackOnce.exchange(false, std::memory_order_relaxed);
}

uint64_t ConsumeGpuCullStatsReadbackCount()
{
  const uint64_t v = gCullStatsReadback;
  gCullStatsReadback = 0;
  return v;
}

uint64_t ConsumeCullStatsSyncReadN()
{
  const uint64_t v = gCullStatsSyncReadN;
  gCullStatsSyncReadN = 0;
  return v;
}

void RequestCullStatsReadbackOnce()
{
  gCullStatsReadbackOnce.store(true, std::memory_order_relaxed);
}

} // namespace cutum
