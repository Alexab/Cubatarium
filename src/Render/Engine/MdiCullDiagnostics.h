#pragma once

#include "Render/Engine/GreedyGpuBackend.h"
#include <cstdint>

typedef unsigned int GLuint;

namespace cutum
{

class TerrainGpuBufferCensus;

/// GPU timestamp query ring, async CullStats readback ring, and per-frame CPU
/// timing counters for MDI GPU compact culling.
class UMdiCullDiagnostics
{
public:
  ~UMdiCullDiagnostics();

  void DestroyGpuResources();
  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;

  void ResetFrameCounters();

  void InitCullGpuTimingIfNeeded();
  void BeginCullGpuTimestamp();
  void EndCullGpuTimestamp(uint64_t frameId);
  void PollCullGpuTimestampRing();

  /// Polls older submissions, consumes ready exec ms for passId, and returns
  /// the query slot to record (or -1 if unavailable).
  int PrepareTimestampSlotForPass(GreedyGpuPassId passId);
  void BeginTimestampQuery(int slot);
  void EndTimestampQuery(int slot, GreedyGpuPassId passId);

  void EnsureCullStatsAsyncRing();
  void DestroyCullStatsAsyncRing();
  void PollCullStatsAsyncRing();
  void ArmCullStatsAsyncSample(GLuint cullStatsSsbo, GreedyGpuPassId passId);

  bool ConsumeStatsReadbackEnabled();

  void SetCullStatsReadbackEnabled(bool enabled)
  {
    CullStatsReadbackEnabled_ = enabled;
  }

  uint64_t LastCullOpaqueTotal{0};
  uint64_t LastCullOpaqueOn{0};
  uint64_t LastCpuAabbWouldOn{0};
  double LastCullSubmitCpuMs{0.0};
  double LastCullTotalMs{0.0};
  double LastCullAabbProbeCpuMs{0.0};
  double LastCullFallbackCpuMs{0.0};
  double LastCullSetupCpuMs{0.0};
  double LastCullQueryPollCpuMs{0.0};
  double LastCullPostSubmitCpuMs{0.0};
  double LastCullStatsPollCpuMs{0.0};
  double LastCullStatsFencePollCpuMs{0.0};
  double LastCullStatsBufferReadCpuMs{0.0};
  double LastCullStatsArmCpuMs{0.0};
  double LastCullBatchStateCpuMs{0.0};
  double LastCullPostSubmitOtherCpuMs{0.0};

  double LastCullGpuExecMs() const { return LastCullGpuExecMs_; }
  bool CullGpuTimingAvailable() const { return CullGpuTimingAvailable_; }
  bool StagedCullStatsValid() const { return StagedCullStatsValid_; }
  uint64_t StagedCullStatsVisible() const { return StagedCullStatsVisible_; }

private:
  struct GpuTimestampQueryRing
  {
    static constexpr int kSlots = 8;
    GLuint Queries[kSlots]{};
    int WriteIdx{0};
    uint64_t FrameIds[kSlots]{};
    bool Pending[kSlots]{};
    GreedyGpuPassId PassIds[kSlots]{};
    uint64_t NextSubmission{1};
    bool Initialized{false};
  };

  struct CullStatsAsyncRing
  {
    static constexpr int kSlots = 4;
    GLuint Staging[kSlots]{};
    void *Fence[kSlots]{};
    bool Pending[kSlots]{};
    uint64_t FrameIds[kSlots]{};
    GreedyGpuPassId PassIds[kSlots]{};
    int WriteIdx{0};
    bool Initialized{false};
  };

  GpuTimestampQueryRing CullGpuTimeRing_{};
  CullStatsAsyncRing CullStatsAsync_{};
  bool CullGpuTimingAvailable_{false};
  double LastCullGpuExecMs_{-1.0};
  double ReadyCullGpuMs_[4]{-1.0, -1.0, -1.0, -1.0};
  uint64_t ReadyCullGpuSequence_[4]{};
  bool CullStatsReadbackEnabled_{false};
  bool StagedCullStatsValid_{false};
  uint64_t StagedCullStatsVisible_{0};
};

/// Period consume of completed CullStats readbacks (async or legacy).
uint64_t ConsumeGpuCullStatsReadbackCount();
/// Q8: blocking SubData / ClientWaitSync count (should stay ~0 on HUD path).
uint64_t ConsumeCullStatsSyncReadN();
/// Arm one upcoming ApplyGpuCompactCull for an async CullStats sample.
void RequestCullStatsReadbackOnce();

} // namespace cutum
