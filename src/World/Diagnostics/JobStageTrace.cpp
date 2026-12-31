#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/VisualBlackCompactStorage.h"
#include "World/Streaming/VisibleBlackAttribution.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cutum
{
namespace
{

std::atomic<uint64_t> LatestCameraBandPeakFrameEpoch{0};
std::atomic<uint64_t> LatestScreenRayTraceFrameEpoch{0};
std::atomic<uint64_t> LatestVisualHoleEventFrameEpoch{0};
std::atomic<uint64_t> LatestStalledVisualBlackFrameEpoch{0};
std::atomic<uint64_t> LatestStreamingFrameEpoch{0};
std::atomic<bool> JobTraceEnabled{true};
// -1 = auto (VisualBlackTraceEnabled), 0 = disabled, 1 = enabled.
std::atomic<int8_t> CullDecisionTraceMode{-1};
// -1 = env default, 0 = disabled, 1 = enabled (test overrides).
std::atomic<int8_t> VisibilityLatencyMode{-1};
std::atomic<int8_t> VisualBlackTraceMode{-1};

struct Ring
{
  std::array<JobStageSpan, UJobStageTrace::kRingCapacity> slots{};
  size_t write{0};
  size_t count{0};
  std::mutex mu;
};

Ring &GetRing()
{
  static Ring r;
  return r;
}

struct VisualChunkKey
{
  int32_t cx{0};
  int32_t cy{0};
  int32_t cz{0};

  bool operator==(const VisualChunkKey &other) const
  {
    return cx == other.cx && cy == other.cy && cz == other.cz;
  }
};

struct VisualChunkKeyHash
{
  size_t operator()(const VisualChunkKey &key) const
  {
    size_t h = static_cast<uint32_t>(key.cx);
    h ^= static_cast<size_t>(static_cast<uint32_t>(key.cy)) +
         0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= static_cast<size_t>(static_cast<uint32_t>(key.cz)) +
         0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
  }
};

bool VisibilityLatencyEnabled()
{
  const int8_t mode = VisibilityLatencyMode.load(std::memory_order_relaxed);
  if (mode >= 0)
  {
    return mode != 0;
  }
  static const bool enabled = []() {
    const char *env = std::getenv("CUBATARIUM_VISIBILITY_AUDIT");
    return env != nullptr && env[0] != '\0' && env[0] != '0';
  }();
  return enabled;
}

double VisibilityTraceNowMs()
{
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct LatencyAccumulator
{
  static constexpr size_t kMaxSamples =
      UJobStageTrace::kLatencyAccumulatorWindowCapacity;
  std::vector<double> Samples;
  size_t WriteIndex{0};
  uint64_t TotalCount{0};
  double TotalMs{0.0};
  double MaxMs{0.0};

  void Add(double value)
  {
    if (value < 0.0)
    {
      return;
    }
    ++TotalCount;
    TotalMs += value;
    if (value > MaxMs)
    {
      MaxMs = value;
    }
    if (Samples.size() < kMaxSamples)
    {
      if (Samples.size() == Samples.capacity() &&
          Samples.capacity() < kMaxSamples)
      {
        const size_t nextCap =
            (std::min)(kMaxSamples, (std::max)(size_t{64}, Samples.capacity() * 2));
        Samples.reserve(nextCap);
      }
      Samples.push_back(value);
    }
    else
    {
      Samples[WriteIndex % kMaxSamples] = value;
    }
    ++WriteIndex;
  }

  VisibilityLatencyMetric Finalize() const
  {
    VisibilityLatencyMetric result;
    result.count = TotalCount;
    result.totalMs = TotalMs;
    result.maxMs = MaxMs;
    if (Samples.empty())
    {
      return result;
    }
    std::vector<double> sorted = Samples;
    std::sort(sorted.begin(), sorted.end());
    result.medianMs = sorted[sorted.size() / 2];
    const size_t p95Idx = static_cast<size_t>(
        (std::max)(0.0, std::ceil(sorted.size() * 0.95) - 1.0));
    result.p95Ms = sorted[(std::min)(p95Idx, sorted.size() - 1)];
    return result;
  }
};

template <typename Key, typename Value, typename Hash = std::hash<Key>>
struct BoundedFifoMap
{
  std::unordered_map<Key, Value, Hash> Entries;
  std::deque<Key> Order;

  void InsertOrAssign(const Key &key, const Value &value, size_t capacity)
  {
    auto it = Entries.find(key);
    if (it != Entries.end())
    {
      it->second = value;
      return;
    }
    Entries.emplace(key, value);
    Order.push_back(key);
    while (Entries.size() > capacity && !Order.empty())
    {
      const Key oldest = Order.front();
      Order.pop_front();
      Entries.erase(oldest);
    }
    if (Order.size() > capacity * 4)
    {
      std::deque<Key> compacted;
      for (const Key &k : Order)
      {
        if (Entries.find(k) != Entries.end())
        {
          compacted.push_back(k);
        }
      }
      Order.swap(compacted);
    }
  }

  auto Find(const Key &key) { return Entries.find(key); }
  auto End() { return Entries.end(); }
  size_t Erase(const Key &key) { return Entries.erase(key); }
  void Erase(typename std::unordered_map<Key, Value, Hash>::iterator it)
  {
    Entries.erase(it);
  }
  size_t Size() const noexcept { return Entries.size(); }
  void Clear()
  {
    Entries.clear();
    Order.clear();
  }
};

struct DemandLatencyState
{
  double createdMs{0.0};
  double lightSettledMs{0.0};
};

struct VisibilityLatencyState
{
  static constexpr size_t kMaxDeferredColumns = 16384;
  std::mutex mu;
  BoundedFifoMap<uint64_t, DemandLatencyState> attempts;
  BoundedFifoMap<VisualChunkKey, double, VisualChunkKeyHash> edits;
  BoundedFifoMap<uint64_t, double> meshBuiltElapsed;
  LatencyAccumulator demandToPublish;
  LatencyAccumulator demandToLightSettled;
  LatencyAccumulator lightSettledToPublish;
  LatencyAccumulator editToPublish;
  LatencyAccumulator meshCreatedToAdmitted;
  LatencyAccumulator meshCreatedToStarted;
  LatencyAccumulator meshBuild;
  LatencyAccumulator meshBuiltToPublish;
  LatencyAccumulator meshCreatedToPublish;
  uint64_t attemptsCreated{0};
  uint64_t attemptsTerminalWithoutPublish{0};
  uint64_t attemptsRetained{0};
  uint64_t attemptsRejected{0};
  uint64_t attemptsCancelled{0};
  uint64_t attemptsOrphanCancelled{0};
  uint64_t attemptsSupersededCancelled{0};
  uint64_t attemptsReminted{0};
  uint64_t meshJobsTerminalWithoutPublish{0};
  uint64_t relightSoftCapDeferred{0};
  uint64_t relightVisibleReplacementDeferred{0};
  uint64_t relightFarthestTrimDeferred{0};
  uint64_t relightOtherDeferred{0};
  std::unordered_set<VisualChunkKey, VisualChunkKeyHash> relightDeferredColumns;
};

VisibilityLatencyState &GetVisibilityLatencyState()
{
  static VisibilityLatencyState state;
  return state;
}

void NoteVisibilityJob(const JobStageSpan &span)
{
  if (!VisibilityLatencyEnabled())
  {
    return;
  }
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  switch (span.stage)
  {
  case JobStage::Admitted:
    state.meshCreatedToAdmitted.Add(span.elapsed_ms);
    break;
  case JobStage::Started:
    state.meshCreatedToStarted.Add(span.elapsed_ms);
    break;
  case JobStage::Built:
    state.meshBuild.Add(span.stage_ms);
    if (span.job_id != 0)
    {
      state.meshBuiltElapsed.InsertOrAssign(span.job_id, span.elapsed_ms, 8192);
    }
    break;
  case JobStage::Published:
    state.meshCreatedToPublish.Add(span.elapsed_ms);
    if (span.job_id != 0)
    {
      const auto built = state.meshBuiltElapsed.Find(span.job_id);
      if (built != state.meshBuiltElapsed.End())
      {
        state.meshBuiltToPublish.Add(span.elapsed_ms - built->second);
        state.meshBuiltElapsed.Erase(built);
      }
    }
    break;
  case JobStage::Retired:
  case JobStage::Cancelled:
    ++state.meshJobsTerminalWithoutPublish;
    if (span.job_id != 0)
    {
      state.meshBuiltElapsed.Erase(span.job_id);
    }
    break;
  default:
    break;
  }
}

void NoteVisibilityDemand(const DemandTransitionSpan &span)
{
  if (!VisibilityLatencyEnabled())
  {
    return;
  }
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  const uint64_t attempt = span.attempt_id;
  if (span.kind == DemandTransitionKind::AttemptCreated && attempt != 0)
  {
    state.attempts.InsertOrAssign(attempt,
                                  DemandLatencyState{span.event_ms, 0.0}, 8192);
    ++state.attemptsCreated;
    return;
  }
  if (span.kind == DemandTransitionKind::LightCalculationSettled && attempt != 0)
  {
    const auto it = state.attempts.Find(attempt);
    if (it != state.attempts.End())
    {
      if (it->second.lightSettledMs <= 0.0)
      {
        state.demandToLightSettled.Add(span.event_ms - it->second.createdMs);
      }
      it->second.lightSettledMs = span.event_ms;
    }
    return;
  }
  if (span.kind == DemandTransitionKind::InstallPublished)
  {
    if (attempt != 0)
    {
      const auto it = state.attempts.Find(attempt);
      if (it != state.attempts.End())
      {
        state.demandToPublish.Add(span.event_ms - it->second.createdMs);
        if (it->second.lightSettledMs > 0.0)
        {
          state.lightSettledToPublish.Add(span.event_ms -
                                          it->second.lightSettledMs);
        }
        state.attempts.Erase(it);
      }
    }
    const VisualChunkKey key{span.cx, span.cy, span.cz};
    const auto edit = state.edits.Find(key);
    if (edit != state.edits.End())
    {
      state.editToPublish.Add(span.event_ms - edit->second);
      state.edits.Erase(edit);
    }
    return;
  }
  if (span.kind == DemandTransitionKind::AttemptReminted)
  {
    const uint64_t previous_attempt = span.previous_attempt_id;
    if (previous_attempt != 0 && state.attempts.Erase(previous_attempt) != 0)
    {
      ++state.attemptsTerminalWithoutPublish;
      ++state.attemptsReminted;
    }
    return;
  }
  if ((span.kind == DemandTransitionKind::InstallRetained ||
       span.kind == DemandTransitionKind::InstallRejected ||
       span.kind == DemandTransitionKind::InstallCancelled) &&
      attempt != 0 && state.attempts.Erase(attempt) != 0)
  {
    ++state.attemptsTerminalWithoutPublish;
    if (span.kind == DemandTransitionKind::InstallRetained)
    {
      ++state.attemptsRetained;
    }
    else if (span.kind == DemandTransitionKind::InstallRejected)
    {
      ++state.attemptsRejected;
    }
    else
    {
      ++state.attemptsCancelled;
      if (span.result == 16)
      {
        ++state.attemptsOrphanCancelled;
      }
      else if (span.result == 3)
      {
        ++state.attemptsSupersededCancelled;
      }
    }
  }
}

struct VisualChunkWatches
{
  static constexpr size_t kCapacity = 1024;
  std::unordered_set<VisualChunkKey, VisualChunkKeyHash> chunks;
  std::deque<VisualChunkKey> order;
  std::mutex mu;
};

VisualChunkWatches &GetVisualChunkWatches()
{
  static VisualChunkWatches watches;
  return watches;
}

struct OpenSkyLifecycleWatches
{
  // Retain the first startup targets in this session even after the regular
  // visible-chunk watch set rolls forward during a long flight.
  static constexpr size_t kCapacity = 4096;
  std::unordered_set<VisualChunkKey, VisualChunkKeyHash> chunks;
  std::mutex mu;
};

OpenSkyLifecycleWatches &GetOpenSkyLifecycleWatches()
{
  static OpenSkyLifecycleWatches watches;
  return watches;
}

bool IsOpenSkyLifecycleChunkWatched(int32_t cx, int32_t cy, int32_t cz)
{
  auto &watches = GetOpenSkyLifecycleWatches();
  std::lock_guard<std::mutex> lock(watches.mu);
  return watches.chunks.count({cx, cy, cz}) != 0;
}

struct CameraBandPeakWatch
{
  uint64_t expires_after_frame{0};
  uint8_t peak_kind{0};
};

struct CameraBandPeakWatches
{
  std::unordered_map<VisualChunkKey, CameraBandPeakWatch,
                     VisualChunkKeyHash>
      chunks;
  std::mutex mu;
};

CameraBandPeakWatches &GetCameraBandPeakWatches()
{
  static CameraBandPeakWatches watches;
  return watches;
}

bool IsVisualChunkWatched(int32_t cx, int32_t cy, int32_t cz)
{
  auto &watches = GetVisualChunkWatches();
  {
    std::lock_guard<std::mutex> lock(watches.mu);
    if (watches.chunks.count({cx, cy, cz}) != 0)
    {
      return true;
    }
  }
  return IsOpenSkyLifecycleChunkWatched(cx, cy, cz);
}

template <typename T, size_t Capacity>
struct LazySpanRing
{
  std::vector<T> slots;
  size_t write{0};
  size_t count{0};
  std::mutex mu;

  void Push(const T &item)
  {
    std::lock_guard<std::mutex> lock(mu);
    if (slots.size() < Capacity)
    {
      if (slots.size() == slots.capacity() && slots.capacity() < Capacity)
      {
        const size_t nextCap =
            (std::min)(Capacity, (std::max)(size_t{64}, slots.capacity() * 2));
        slots.reserve(nextCap);
      }
      slots.push_back(item);
    }
    else
    {
      slots[write % Capacity] = item;
    }
    ++write;
    if (count < Capacity)
    {
      ++count;
    }
  }

  void ForEachNewest(size_t max_n, void (*fn)(const T &, void *), void *ctx)
  {
    if (!fn)
    {
      return;
    }
    std::lock_guard<std::mutex> lock(mu);
    const size_t n = (max_n < count) ? max_n : count;
    const size_t sz = slots.size();
    for (size_t i = 0; i < n; ++i)
    {
      const size_t abs = (write + sz - 1 - i) % sz;
      fn(slots[abs], ctx);
    }
  }

  void ClearAndRelease()
  {
    std::lock_guard<std::mutex> lock(mu);
    std::vector<T>().swap(slots);
    write = 0;
    count = 0;
  }

  size_t AllocatedBytes()
  {
    std::lock_guard<std::mutex> lock(mu);
    return slots.capacity() * sizeof(T);
  }
};

using WatchedJobRing =
    LazySpanRing<JobStageSpan, UJobStageTrace::kVisualLifecycleRingCapacity>;
using OpenSkyLifecycleRing =
    LazySpanRing<JobStageSpan, UJobStageTrace::kOpenSkyLifecycleRingCapacity>;
using DemandTransitionRing =
    LazySpanRing<DemandTransitionSpan,
                 UJobStageTrace::kDemandTransitionRingCapacity>;
using OpenSkyDemandTransitionRing =
    LazySpanRing<DemandTransitionSpan,
                 UJobStageTrace::kOpenSkyDemandTransitionRingCapacity>;

DemandTransitionRing &GetDemandTransitionRing()
{
  static DemandTransitionRing r;
  return r;
}

WatchedJobRing &GetWatchedJobRing()
{
  static WatchedJobRing r;
  return r;
}

OpenSkyLifecycleRing &GetOpenSkyLifecycleRing()
{
  static OpenSkyLifecycleRing r;
  return r;
}

OpenSkyDemandTransitionRing &GetOpenSkyDemandTransitionRing()
{
  static OpenSkyDemandTransitionRing r;
  return r;
}

struct CullDecisionRing
{
  std::array<JobStageSpan, UJobStageTrace::kCullDecisionRingCapacity> slots{};
  size_t write{0};
  size_t count{0};
  std::mutex mu;
};

CullDecisionRing &GetCullDecisionRing()
{
  static CullDecisionRing r;
  return r;
}

// Lazily allocated, compact typed ring storage for visual-black trace classes.
// Allocates zero heap bytes when tracing is unused and grows on demand up to
// Capacity without overshooting.
template <typename CompactRecord, size_t Capacity,
          CompactRecord (*PackFn)(const VisualBlackTraceRecord &),
          VisualBlackTraceRecord (*UnpackFn)(const CompactRecord &)>
struct CompactVisualTraceRing
{
  std::vector<CompactRecord> slots;
  size_t write{0};
  size_t count{0};
  std::mutex mu;

  void Push(const VisualBlackTraceRecord &record)
  {
    CompactRecord packed = PackFn(record);
    std::lock_guard<std::mutex> lock(mu);
    if (slots.size() < Capacity)
    {
      if (slots.size() == slots.capacity() && slots.capacity() < Capacity)
      {
        const size_t nextCap =
            (std::min)(Capacity, (std::max)(size_t{64}, slots.capacity() * 2));
        slots.reserve(nextCap);
      }
      slots.push_back(std::move(packed));
    }
    else
    {
      slots[write % Capacity] = std::move(packed);
    }
    ++write;
    if (count < Capacity)
    {
      ++count;
    }
  }

  void ForEachNewest(size_t max_n,
                     void (*fn)(const VisualBlackTraceRecord &, void *),
                     void *ctx)
  {
    std::lock_guard<std::mutex> lock(mu);
    const size_t n = (max_n < count) ? max_n : count;
    const size_t sz = slots.size();
    for (size_t i = 0; i < n; ++i)
    {
      const size_t abs = (write + sz - 1 - i) % sz;
      const VisualBlackTraceRecord unpacked = UnpackFn(slots[abs]);
      fn(unpacked, ctx);
    }
  }

  void ClearAndRelease()
  {
    std::lock_guard<std::mutex> lock(mu);
    std::vector<CompactRecord>().swap(slots);
    write = 0;
    count = 0;
  }

  void ClearRetaining()
  {
    std::lock_guard<std::mutex> lock(mu);
    slots.clear();
    write = 0;
    count = 0;
  }

  size_t AllocatedBytes()
  {
    std::lock_guard<std::mutex> lock(mu);
    size_t total = slots.capacity() * sizeof(CompactRecord);
    for (const CompactRecord &item : slots)
    {
      total += trace_compact::ExtraAllocatedBytes(item);
    }
    return total;
  }
};

template <size_t Capacity>
using VisualSliceTraceRing = CompactVisualTraceRing<
    trace_compact::CompactVisualSliceRecord, Capacity,
    trace_compact::PackCompactVisualSliceRecord,
    trace_compact::UnpackCompactVisualSliceRecord>;

template <size_t Capacity>
using PixelProbeTraceRing = CompactVisualTraceRing<
    trace_compact::CompactPixelProbeRecord, Capacity,
    trace_compact::PackCompactPixelProbeRecord,
    trace_compact::UnpackCompactPixelProbeRecord>;

template <size_t Capacity>
using ScreenRayTraceRing = CompactVisualTraceRing<
    trace_compact::CompactScreenRayRecord, Capacity,
    trace_compact::PackCompactScreenRayRecord,
    trace_compact::UnpackCompactScreenRayRecord>;

template <size_t Capacity>
using FirstMeshFlowTraceRing = CompactVisualTraceRing<
    trace_compact::CompactFirstMeshFlowRecord, Capacity,
    trace_compact::PackCompactFirstMeshFlowRecord,
    trace_compact::UnpackCompactFirstMeshFlowRecord>;

template <size_t Capacity>
using FirstMeshFrontierTraceRing = CompactVisualTraceRing<
    trace_compact::CompactFirstMeshFrontierRecord, Capacity,
    trace_compact::PackCompactFirstMeshFrontierRecord,
    trace_compact::UnpackCompactFirstMeshFrontierRecord>;

template <size_t Capacity>
using FluidDrawWitnessTraceRing = CompactVisualTraceRing<
    trace_compact::CompactFluidDrawWitnessRecord, Capacity,
    trace_compact::PackCompactFluidDrawWitnessRecord,
    trace_compact::UnpackCompactFluidDrawWitnessRecord>;

template <size_t Capacity>
using GpuDrawStateTraceRing = CompactVisualTraceRing<
    trace_compact::CompactGpuDrawStateRecord, Capacity,
    trace_compact::PackCompactGpuDrawStateRecord,
    trace_compact::UnpackCompactGpuDrawStateRecord>;

VisualSliceTraceRing<UJobStageTrace::kVisualBlackTraceRingCapacity> &
GetVisualBlackTraceRing()
{
  static VisualSliceTraceRing<UJobStageTrace::kVisualBlackTraceRingCapacity> r;
  return r;
}

PixelProbeTraceRing<UJobStageTrace::kVisualPixelTraceRingCapacity> &
GetVisualPixelTraceRing()
{
  static PixelProbeTraceRing<UJobStageTrace::kVisualPixelTraceRingCapacity> r;
  return r;
}

GpuDrawStateTraceRing<UJobStageTrace::kGpuDrawStateTraceRingCapacity> &
GetGpuDrawStateTraceRing()
{
  static GpuDrawStateTraceRing<
      UJobStageTrace::kGpuDrawStateTraceRingCapacity> r;
  return r;
}

FluidDrawWitnessTraceRing<
    UJobStageTrace::kFluidDrawWitnessTraceRingCapacity> &
GetFluidDrawWitnessTraceRing()
{
  static FluidDrawWitnessTraceRing<
      UJobStageTrace::kFluidDrawWitnessTraceRingCapacity> r;
  return r;
}

ScreenRayTraceRing<UJobStageTrace::kScreenRayTraceRingCapacity> &
GetScreenRayTraceRing()
{
  static ScreenRayTraceRing<UJobStageTrace::kScreenRayTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kRendererGateTraceRingCapacity> &
GetRendererGateTraceRing()
{
  static VisualSliceTraceRing<UJobStageTrace::kRendererGateTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kFrustumCoverageTraceRingCapacity> &
GetFrustumCoverageTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kFrustumCoverageTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kFrustumProbeSummaryTraceRingCapacity> &
GetFrustumProbeSummaryTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kFrustumProbeSummaryTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<
    UJobStageTrace::kCameraBandPeakRenderProbeTraceRingCapacity> &
GetCameraBandPeakRenderProbeTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kCameraBandPeakRenderProbeTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kVisualBlackAttributionTraceRingCapacity> &
GetVisualBlackAttributionTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kVisualBlackAttributionTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kVisualRepairTraceRingCapacity> &
GetVisualRepairTraceRing()
{
  static VisualSliceTraceRing<UJobStageTrace::kVisualRepairTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kMeshScheduleTraceRingCapacity> &
GetMeshScheduleTraceRing()
{
  static VisualSliceTraceRing<UJobStageTrace::kMeshScheduleTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kPriorityRemeshTraceRingCapacity> &
GetPriorityRemeshTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kPriorityRemeshTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kWatchedMeshScheduleTraceRingCapacity> &
GetWatchedMeshScheduleTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kWatchedMeshScheduleTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kCameraBandPeakTraceRingCapacity> &
GetCameraBandNoDrawablePeakTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kCameraBandPeakTraceRingCapacity> r;
  return r;
}

VisualSliceTraceRing<UJobStageTrace::kCameraBandPeakTraceRingCapacity> &
GetCameraBandUnownedPeakTraceRing()
{
  static VisualSliceTraceRing<
      UJobStageTrace::kCameraBandPeakTraceRingCapacity> r;
  return r;
}

FirstMeshFrontierTraceRing<UJobStageTrace::kFirstMeshFrontierTraceRingCapacity> &
GetFirstMeshFrontierTraceRing()
{
  static FirstMeshFrontierTraceRing<
      UJobStageTrace::kFirstMeshFrontierTraceRingCapacity> r;
  return r;
}

FirstMeshFlowTraceRing<256> &GetTerrainIncompleteTraceRing()
{
  static FirstMeshFlowTraceRing<256> r;
  return r;
}

FirstMeshFlowTraceRing<8192> &GetFirstMeshFlowTraceRing()
{
  static FirstMeshFlowTraceRing<8192> r;
  return r;
}

FirstMeshFrontierTraceRing<
    UJobStageTrace::kCameraBandPeakScheduleTraceRingCapacity> &
GetCameraBandPeakScheduleTraceRing()
{
  static FirstMeshFrontierTraceRing<
      UJobStageTrace::kCameraBandPeakScheduleTraceRingCapacity> r;
  return r;
}

template <typename RingType>
void PushVisualTrace(RingType &ring, const VisualBlackTraceRecord &record)
{
  ring.Push(record);
}

template <typename RingType>
void ForEachVisualTraceNewest(
    RingType &ring, size_t max_n,
    void (*fn)(const VisualBlackTraceRecord &, void *), void *ctx)
{
  ring.ForEachNewest(max_n, fn, ctx);
}

struct CameraBandPeakFrameDispatch
{
  uint64_t frame_epoch{0};
  void (*fn)(const VisualBlackTraceRecord &, void *){nullptr};
  void *ctx{nullptr};
};

void DispatchCameraBandPeakFrameRecord(const VisualBlackTraceRecord &record,
                                       void *opaque)
{
  auto *dispatch = static_cast<CameraBandPeakFrameDispatch *>(opaque);
  if (dispatch && dispatch->fn && record.frame_epoch == dispatch->frame_epoch)
  {
    dispatch->fn(record, dispatch->ctx);
  }
}

} // namespace

void UJobStageTrace::SetJobTraceEnabled(bool enabled) noexcept
{
  if (JobTraceEnabled.load(std::memory_order_relaxed) != enabled)
  {
    JobTraceEnabled.store(enabled, std::memory_order_relaxed);
  }
}

bool UJobStageTrace::IsJobTraceEnabled() noexcept
{
  return JobTraceEnabled.load(std::memory_order_relaxed);
}

void UJobStageTrace::SetCullDecisionTraceEnabled(bool enabled) noexcept
{
  const int8_t target = enabled ? 1 : 0;
  if (CullDecisionTraceMode.load(std::memory_order_relaxed) != target)
  {
    CullDecisionTraceMode.store(target, std::memory_order_relaxed);
  }
}

bool UJobStageTrace::IsCullDecisionTraceEnabled() noexcept
{
  const int8_t mode = CullDecisionTraceMode.load(std::memory_order_relaxed);
  if (mode >= 0)
  {
    return mode != 0;
  }
  return VisualBlackTraceEnabled();
}

void UJobStageTrace::SetVisibilityLatencyEnabledForTest(int8_t mode) noexcept
{
  VisibilityLatencyMode.store(mode, std::memory_order_relaxed);
}

void UJobStageTrace::SetVisualBlackTraceEnabledForTest(int8_t mode) noexcept
{
  VisualBlackTraceMode.store(mode, std::memory_order_relaxed);
}

size_t UJobStageTrace::GetEstimatedTraceRingBytes() noexcept
{
  size_t total = 0;
  total += GetWatchedJobRing().AllocatedBytes();
  total += GetOpenSkyLifecycleRing().AllocatedBytes();
  total += GetDemandTransitionRing().AllocatedBytes();
  total += GetOpenSkyDemandTransitionRing().AllocatedBytes();
  total += GetVisualBlackTraceRing().AllocatedBytes();
  total += GetVisualPixelTraceRing().AllocatedBytes();
  total += GetGpuDrawStateTraceRing().AllocatedBytes();
  total += GetFluidDrawWitnessTraceRing().AllocatedBytes();
  total += GetScreenRayTraceRing().AllocatedBytes();
  total += GetRendererGateTraceRing().AllocatedBytes();
  total += GetFrustumCoverageTraceRing().AllocatedBytes();
  total += GetFrustumProbeSummaryTraceRing().AllocatedBytes();
  total += GetCameraBandPeakRenderProbeTraceRing().AllocatedBytes();
  total += GetVisualBlackAttributionTraceRing().AllocatedBytes();
  total += GetVisualRepairTraceRing().AllocatedBytes();
  total += GetMeshScheduleTraceRing().AllocatedBytes();
  total += GetPriorityRemeshTraceRing().AllocatedBytes();
  total += GetWatchedMeshScheduleTraceRing().AllocatedBytes();
  total += GetCameraBandNoDrawablePeakTraceRing().AllocatedBytes();
  total += GetCameraBandUnownedPeakTraceRing().AllocatedBytes();
  total += GetFirstMeshFrontierTraceRing().AllocatedBytes();
  total += GetTerrainIncompleteTraceRing().AllocatedBytes();
  total += GetFirstMeshFlowTraceRing().AllocatedBytes();
  total += GetCameraBandPeakScheduleTraceRing().AllocatedBytes();
  return total;
}

void UJobStageTrace::ResetForTest()
{
  JobTraceEnabled.store(true, std::memory_order_relaxed);
  CullDecisionTraceMode.store(-1, std::memory_order_relaxed);
  VisibilityLatencyMode.store(-1, std::memory_order_relaxed);
  VisualBlackTraceMode.store(-1, std::memory_order_relaxed);
  LatestCameraBandPeakFrameEpoch.store(0, std::memory_order_relaxed);
  LatestScreenRayTraceFrameEpoch.store(0, std::memory_order_relaxed);
  LatestVisualHoleEventFrameEpoch.store(0, std::memory_order_relaxed);
  LatestStalledVisualBlackFrameEpoch.store(0, std::memory_order_relaxed);
  LatestStreamingFrameEpoch.store(0, std::memory_order_relaxed);
  {
    auto &r = GetRing();
    std::lock_guard<std::mutex> lock(r.mu);
    r.write = 0;
    r.count = 0;
  }
  {
    auto &r = GetCullDecisionRing();
    std::lock_guard<std::mutex> lock(r.mu);
    r.write = 0;
    r.count = 0;
  }
  GetWatchedJobRing().ClearAndRelease();
  GetOpenSkyLifecycleRing().ClearAndRelease();
  GetDemandTransitionRing().ClearAndRelease();
  GetOpenSkyDemandTransitionRing().ClearAndRelease();
  GetVisualBlackTraceRing().ClearAndRelease();
  GetVisualPixelTraceRing().ClearAndRelease();
  GetGpuDrawStateTraceRing().ClearAndRelease();
  GetFluidDrawWitnessTraceRing().ClearAndRelease();
  GetScreenRayTraceRing().ClearAndRelease();
  GetRendererGateTraceRing().ClearAndRelease();
  GetFrustumCoverageTraceRing().ClearAndRelease();
  GetFrustumProbeSummaryTraceRing().ClearAndRelease();
  GetCameraBandPeakRenderProbeTraceRing().ClearAndRelease();
  GetVisualBlackAttributionTraceRing().ClearAndRelease();
  GetVisualRepairTraceRing().ClearAndRelease();
  GetMeshScheduleTraceRing().ClearAndRelease();
  GetPriorityRemeshTraceRing().ClearAndRelease();
  GetWatchedMeshScheduleTraceRing().ClearAndRelease();
  GetCameraBandNoDrawablePeakTraceRing().ClearAndRelease();
  GetCameraBandUnownedPeakTraceRing().ClearAndRelease();
  GetFirstMeshFrontierTraceRing().ClearAndRelease();
  GetTerrainIncompleteTraceRing().ClearAndRelease();
  GetFirstMeshFlowTraceRing().ClearAndRelease();
  GetCameraBandPeakScheduleTraceRing().ClearAndRelease();
  {
    auto &w = GetVisualChunkWatches();
    std::lock_guard<std::mutex> lock(w.mu);
    w.chunks.clear();
    w.order.clear();
  }
  {
    auto &w = GetOpenSkyLifecycleWatches();
    std::lock_guard<std::mutex> lock(w.mu);
    w.chunks.clear();
  }
  {
    auto &w = GetCameraBandPeakWatches();
    std::lock_guard<std::mutex> lock(w.mu);
    w.chunks.clear();
  }
  ResetVisibilityLatencySummary();
}

void UJobStageTrace::Note(const JobStageSpan &span)
{
  NoteVisibilityJob(span);
  const bool job_trace_enabled =
      JobTraceEnabled.load(std::memory_order_relaxed);
  const bool visual_trace_enabled = VisualBlackTraceEnabled();
  if (!job_trace_enabled && !visual_trace_enabled)
  {
    return;
  }
  JobStageSpan stamped_span = span;
  if (stamped_span.frame_epoch == 0)
  {
    stamped_span.frame_epoch =
        LatestStreamingFrameEpoch.load(std::memory_order_relaxed);
  }
  if (job_trace_enabled)
  {
    auto &r = GetRing();
    std::lock_guard<std::mutex> lock(r.mu);
    r.slots[r.write % kRingCapacity] = stamped_span;
    ++r.write;
    if (r.count < kRingCapacity)
    {
      ++r.count;
    }
  }
  if (!visual_trace_enabled ||
      !IsVisualChunkWatched(stamped_span.cx, stamped_span.cy,
                            stamped_span.cz))
  {
    return;
  }

  GetWatchedJobRing().Push(stamped_span);
  if (IsOpenSkyLifecycleChunkWatched(stamped_span.cx, stamped_span.cy,
                                     stamped_span.cz))
  {
    GetOpenSkyLifecycleRing().Push(stamped_span);
  }
}

void UJobStageTrace::NoteTerminal(JobStageSpan span,
                                  JobStage terminal_stage,
                                  JobTerminalReason reason)
{
  if (!JobTraceEnabled.load(std::memory_order_relaxed) &&
      !VisualBlackTraceEnabled() && !VisibilityLatencyEnabled())
  {
    return;
  }
  span.stage = terminal_stage;
  span.terminal_reason = reason;
  span.stage_ms = 0.0;
  if (span.created_ms > 0.0)
  {
    const double now_ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now()
                                  .time_since_epoch())
                              .count();
    span.elapsed_ms = now_ms - span.created_ms;
  }
  Note(span);
}

void UJobStageTrace::WatchVisualChunk(int32_t cx, int32_t cy, int32_t cz)
{
  if (!VisualBlackTraceEnabled())
  {
    return;
  }
  auto &watches = GetVisualChunkWatches();
  std::lock_guard<std::mutex> lock(watches.mu);
  const VisualChunkKey key{cx, cy, cz};
  if (!watches.chunks.insert(key).second)
  {
    return;
  }
  watches.order.push_back(key);
  if (watches.order.size() > VisualChunkWatches::kCapacity)
  {
    watches.chunks.erase(watches.order.front());
    watches.order.pop_front();
  }
}

void UJobStageTrace::WatchOpenSkyLifecycleChunk(int32_t cx, int32_t cy,
                                                int32_t cz)
{
  if (!VisualBlackTraceEnabled())
  {
    return;
  }
  WatchVisualChunk(cx, cy, cz);
  auto &watches = GetOpenSkyLifecycleWatches();
  std::lock_guard<std::mutex> lock(watches.mu);
  if (watches.chunks.size() < OpenSkyLifecycleWatches::kCapacity)
  {
    watches.chunks.insert({cx, cy, cz});
  }
}

void UJobStageTrace::WatchCameraBandPeakChunk(int32_t cx, int32_t cy,
                                              int32_t cz,
                                              uint64_t frame_epoch,
                                              uint8_t peak_kind)
{
  if (!VisualBlackTraceEnabled() || frame_epoch == 0)
  {
    return;
  }
  WatchVisualChunk(cx, cy, cz);
  constexpr uint64_t kWatchWindowFrames = 64;
  auto &watches = GetCameraBandPeakWatches();
  std::lock_guard<std::mutex> lock(watches.mu);
  CameraBandPeakWatch &watch = watches.chunks[{cx, cy, cz}];
  watch.expires_after_frame =
      std::max(watch.expires_after_frame, frame_epoch + kWatchWindowFrames);
  watch.peak_kind = peak_kind;
}

bool UJobStageTrace::IsCameraBandPeakChunkWatched(
    int32_t cx, int32_t cy, int32_t cz, uint64_t frame_epoch,
    uint8_t *peak_kind)
{
  if (!VisualBlackTraceEnabled() || frame_epoch == 0)
  {
    return false;
  }
  auto &watches = GetCameraBandPeakWatches();
  std::lock_guard<std::mutex> lock(watches.mu);
  const auto it = watches.chunks.find({cx, cy, cz});
  if (it == watches.chunks.end())
  {
    return false;
  }
  if (frame_epoch > it->second.expires_after_frame)
  {
    watches.chunks.erase(it);
    return false;
  }
  if (peak_kind)
  {
    *peak_kind = it->second.peak_kind;
  }
  return true;
}

void UJobStageTrace::ForEachCameraBandPeakChunkWatched(
    uint64_t frame_epoch,
    void (*fn)(int32_t, int32_t, int32_t, uint8_t, void *), void *ctx)
{
  if (!VisualBlackTraceEnabled() || frame_epoch == 0 || !fn)
  {
    return;
  }
  std::vector<std::pair<VisualChunkKey, CameraBandPeakWatch>> active;
  auto &watches = GetCameraBandPeakWatches();
  {
    std::lock_guard<std::mutex> lock(watches.mu);
    for (auto it = watches.chunks.begin(); it != watches.chunks.end();)
    {
      if (frame_epoch > it->second.expires_after_frame)
      {
        it = watches.chunks.erase(it);
        continue;
      }
      active.emplace_back(it->first, it->second);
      ++it;
    }
  }
  for (const auto &entry : active)
  {
    fn(entry.first.cx, entry.first.cy, entry.first.cz,
       entry.second.peak_kind, ctx);
  }
}

bool UJobStageTrace::IsVisualChunkWatched(int32_t cx, int32_t cy, int32_t cz)
{
  return ::cutum::IsVisualChunkWatched(cx, cy, cz);
}

void UJobStageTrace::NoteCullDecision(int32_t cx, int32_t cy, int32_t cz,
                                      uint8_t cull_decision,
                                      uint64_t attempt_id,
                                      uint64_t published_rev)
{
  if (!IsCullDecisionTraceEnabled())
  {
    return;
  }
  JobStageSpan span{};
  span.cx = cx;
  span.cy = cy;
  span.cz = cz;
  span.cull_decision = cull_decision;
  span.attempt_id = attempt_id;
  span.published_rev = published_rev;
  span.stage = JobStage::Published;
  span.outcome = cull_decision != 0 ? 1 : 0;
  auto &r = GetCullDecisionRing();
  std::lock_guard<std::mutex> lock(r.mu);
  r.slots[r.write % kCullDecisionRingCapacity] = span;
  ++r.write;
  if (r.count < kCullDecisionRingCapacity)
  {
    ++r.count;
  }
}

size_t UJobStageTrace::Size()
{
  auto &r = GetRing();
  std::lock_guard<std::mutex> lock(r.mu);
  return r.count;
}

bool UJobStageTrace::Get(size_t newest_index, JobStageSpan &out)
{
  auto &r = GetRing();
  std::lock_guard<std::mutex> lock(r.mu);
  if (newest_index >= r.count)
  {
    return false;
  }
  // newest_index 0 = most recent
  const size_t abs =
      (r.write + kRingCapacity - 1 - newest_index) % kRingCapacity;
  out = r.slots[abs];
  return true;
}

void UJobStageTrace::ForEachNewest(size_t max_n,
                                   void (*fn)(const JobStageSpan &, void *),
                                   void *ctx)
{
  if (!fn)
  {
    return;
  }
  auto &r = GetRing();
  std::lock_guard<std::mutex> lock(r.mu);
  const size_t n = (max_n < r.count) ? max_n : r.count;
  for (size_t i = 0; i < n; ++i)
  {
    const size_t abs = (r.write + kRingCapacity - 1 - i) % kRingCapacity;
    fn(r.slots[abs], ctx);
  }
}

void UJobStageTrace::ForEachCullDecisionNewest(
    size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx)
{
  if (!fn)
  {
    return;
  }
  auto &r = GetCullDecisionRing();
  std::lock_guard<std::mutex> lock(r.mu);
  const size_t n = (max_n < r.count) ? max_n : r.count;
  for (size_t i = 0; i < n; ++i)
  {
    const size_t abs = (r.write + kCullDecisionRingCapacity - 1 - i) %
                       kCullDecisionRingCapacity;
    fn(r.slots[abs], ctx);
  }
}

bool UJobStageTrace::VisualBlackTraceEnabled()
{
  const int8_t mode = VisualBlackTraceMode.load(std::memory_order_relaxed);
  if (mode >= 0)
  {
    return mode != 0;
  }
  static const bool enabled = []() {
    const char *env = std::getenv("CUBA_VISUAL_BLACK_TRACE");
    return env != nullptr && env[0] != '\0' && env[0] != '0';
  }();
  return enabled;
}

bool UJobStageTrace::HasCameraBandPeakTraceForFrame(uint64_t frame_epoch)
{
  return frame_epoch != 0 &&
         LatestCameraBandPeakFrameEpoch.load(std::memory_order_acquire) ==
             frame_epoch;
}

bool UJobStageTrace::HasScreenRayTraceForFrame(uint64_t frame_epoch)
{
  return frame_epoch != 0 &&
         LatestScreenRayTraceFrameEpoch.load(std::memory_order_acquire) ==
             frame_epoch;
}

void UJobStageTrace::MarkVisualHoleEventForFrame(uint64_t frame_epoch)
{
  if (frame_epoch != 0)
  {
    LatestVisualHoleEventFrameEpoch.store(
        frame_epoch, std::memory_order_release);
  }
}

uint64_t UJobStageTrace::GetLatestVisualHoleEventFrameEpoch()
{
  return LatestVisualHoleEventFrameEpoch.load(std::memory_order_acquire);
}

bool UJobStageTrace::HasStalledVisualBlackTraceForFrame(
    uint64_t frame_epoch)
{
  return frame_epoch != 0 &&
         LatestStalledVisualBlackFrameEpoch.load(std::memory_order_acquire) ==
             frame_epoch;
}

void UJobStageTrace::ForEachCameraBandPeakTraceForFrame(
    uint64_t frame_epoch,
    void (*fn)(const VisualBlackTraceRecord &, void *), void *ctx)
{
  if (frame_epoch == 0 || !fn)
  {
    return;
  }
  CameraBandPeakFrameDispatch dispatch{frame_epoch, fn, ctx};
  ForEachVisualTraceNewest(GetCameraBandNoDrawablePeakTraceRing(),
                           kCameraBandPeakTraceRingCapacity,
                           DispatchCameraBandPeakFrameRecord, &dispatch);
  ForEachVisualTraceNewest(GetCameraBandUnownedPeakTraceRing(),
                           kCameraBandPeakTraceRingCapacity,
                           DispatchCameraBandPeakFrameRecord, &dispatch);
}

void UJobStageTrace::NoteVisualBlack(const VisualBlackTraceRecord &record)
{
  // Renderer/focus samples are emitted at frame rate. Keep renderer candidates,
  // repair admission, repair scans, general mesh scheduling, and priority
  // remesh scheduling in separate rings so one workload cannot overwrite
  // another class of evidence.
  if (record.sample_kind == 1 && record.focus_state == 1)
  {
    // These focus slices have neither a satisfying mesh nor a concrete work
    // owner. Watch their subsequent lifecycle transitions so a bounded
    // focus-state sample can be joined to any later demand cancellation,
    // re-admission, mesh schedule, or worker/GPU handoff.
    WatchVisualChunk(record.cx, record.cy, record.cz);
  }
  if (record.sample_kind == 9 &&
      record.renderer_pixel_opaque_surface_valid != 0 &&
      (record.renderer_pixel_opaque_preview_shader_override != 0 ||
       record.renderer_pixel_opaque_vertex_light_preview > 0.0f))
  {
    // Pixel probe coordinates identify the opaque depth-hit chunk. The
    // generic cx/cy/cz may instead identify the sea-plane intersection, so
    // watch the explicit opaque coordinates for subsequent lifecycle events.
    WatchVisualChunk(record.renderer_pixel_opaque_chunk_x,
                     record.renderer_pixel_opaque_chunk_y,
                     record.renderer_pixel_opaque_chunk_z);
  }
  if ((record.sample_kind == 12 || record.sample_kind == 13) &&
      record.frame_epoch != 0)
  {
    LatestCameraBandPeakFrameEpoch.store(record.frame_epoch,
                                          std::memory_order_release);
    WatchCameraBandPeakChunk(record.cx, record.cy, record.cz,
                             record.frame_epoch, record.sample_kind);
  }
  if (record.sample_kind == 10 && record.frame_epoch != 0)
  {
    LatestScreenRayTraceFrameEpoch.store(record.frame_epoch,
                                         std::memory_order_release);
  }
  if (record.sample_kind == 0 && record.frame_epoch != 0 &&
      record.cause == static_cast<uint8_t>(
                          VisibleBlackCause::FullyDarkStalledTicket))
  {
    LatestStalledVisualBlackFrameEpoch.store(record.frame_epoch,
                                             std::memory_order_release);
    // Census samples are selected before the downstream renderer/scheduler
    // traces are drained. Keep their exact slices watched so later demand and
    // worker/GPU transitions can explain whether this was a persistent owner
    // gap or a short handoff within the same rendered frame.
    WatchVisualChunk(record.cx, record.cy, record.cz);
  }
  if (record.sample_kind == 0)
  {
    // Per-column census attribution is the evidence behind the aggregate VB
    // counter. Give it its own ring so renderer/focus samples cannot evict it.
    PushVisualTrace(GetVisualBlackAttributionTraceRing(), record);
  }
  else if (record.sample_kind == 2)
  {
    PushVisualTrace(GetRendererGateTraceRing(), record);
  }
  else if (record.sample_kind == 8)
  {
    PushVisualTrace(GetFrustumCoverageTraceRing(), record);
  }
  else if (record.sample_kind == 9)
  {
    PushVisualTrace(GetVisualPixelTraceRing(), record);
  }
  else if (record.sample_kind == 10)
  {
    PushVisualTrace(GetScreenRayTraceRing(), record);
  }
  else if (record.sample_kind == 3 || record.sample_kind == 5)
  {
    PushVisualTrace(GetVisualRepairTraceRing(), record);
  }
  else if (record.sample_kind == 7)
  {
    PushVisualTrace(GetPriorityRemeshTraceRing(), record);
  }
  else if (record.sample_kind == 11)
  {
    PushVisualTrace(GetWatchedMeshScheduleTraceRing(), record);
  }
  else if (record.sample_kind == 12)
  {
    PushVisualTrace(GetCameraBandNoDrawablePeakTraceRing(), record);
  }
  else if (record.sample_kind == 13)
  {
    PushVisualTrace(GetCameraBandUnownedPeakTraceRing(), record);
  }
  else if (record.sample_kind == 14)
  {
    PushVisualTrace(GetFirstMeshFrontierTraceRing(), record);
  }
  else if (record.sample_kind == 15)
  {
    PushVisualTrace(GetFrustumProbeSummaryTraceRing(), record);
  }
  else if (record.sample_kind == 16)
  {
    PushVisualTrace(GetCameraBandPeakRenderProbeTraceRing(), record);
  }
  else if (record.sample_kind == 17)
  {
    PushVisualTrace(GetGpuDrawStateTraceRing(), record);
  }
  else if (record.sample_kind == 19)
  {
    PushVisualTrace(GetFluidDrawWitnessTraceRing(), record);
  }
  else if (record.sample_kind == 20)
  {
    PushVisualTrace(GetTerrainIncompleteTraceRing(), record);
  }
  else if (record.sample_kind == 21 || record.sample_kind == 22)
  {
    PushVisualTrace(GetFirstMeshFlowTraceRing(), record);
  }
  else if (record.sample_kind == 18)
  {
    NoteCameraBandPeakSchedule(record);
  }
  else if (record.sample_kind == 4 || record.sample_kind == 6)
  {
    PushVisualTrace(GetMeshScheduleTraceRing(), record);
  }
  else
  {
    PushVisualTrace(GetVisualBlackTraceRing(), record);
  }
}

void UJobStageTrace::NoteCameraBandPeakSchedule(
    const VisualBlackTraceRecord &record)
{
  if (!VisualBlackTraceEnabled() || record.frame_epoch == 0)
  {
    return;
  }
  PushVisualTrace(GetCameraBandPeakScheduleTraceRing(), record);
}

void UJobStageTrace::ResetCameraBandPeakTrace(uint8_t sample_kind)
{
  if (sample_kind == 12)
  {
    GetCameraBandNoDrawablePeakTraceRing().ClearRetaining();
  }
  else if (sample_kind == 13)
  {
    GetCameraBandUnownedPeakTraceRing().ClearRetaining();
  }
}

void UJobStageTrace::ForEachVisualBlackNewest(
    size_t max_n, void (*fn)(const VisualBlackTraceRecord &, void *), void *ctx)
{
  if (!fn)
  {
    return;
  }
  // Class groups are emitted separately; use frame_epoch to join their
  // records because their bounded rings have independent write sequences.
  ForEachVisualTraceNewest(GetVisualBlackAttributionTraceRing(), max_n, fn,
                           ctx);
  ForEachVisualTraceNewest(GetRendererGateTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetFrustumCoverageTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetFrustumProbeSummaryTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetCameraBandPeakRenderProbeTraceRing(), max_n, fn,
                           ctx);
  ForEachVisualTraceNewest(GetVisualRepairTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetMeshScheduleTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetPriorityRemeshTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetWatchedMeshScheduleTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetCameraBandNoDrawablePeakTraceRing(), max_n, fn,
                           ctx);
  ForEachVisualTraceNewest(GetCameraBandUnownedPeakTraceRing(), max_n, fn,
                           ctx);
  ForEachVisualTraceNewest(GetFirstMeshFrontierTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetCameraBandPeakScheduleTraceRing(), max_n, fn,
                           ctx);
  ForEachVisualTraceNewest(GetGpuDrawStateTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetFluidDrawWitnessTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetTerrainIncompleteTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetFirstMeshFlowTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetVisualPixelTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetScreenRayTraceRing(), max_n, fn, ctx);
  ForEachVisualTraceNewest(GetVisualBlackTraceRing(), max_n, fn, ctx);
}

void UJobStageTrace::ForEachWatchedNewest(
    size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx)
{
  GetWatchedJobRing().ForEachNewest(max_n, fn, ctx);
}

void UJobStageTrace::ForEachOpenSkyLifecycleNewest(
    size_t max_n, void (*fn)(const JobStageSpan &, void *), void *ctx)
{
  GetOpenSkyLifecycleRing().ForEachNewest(max_n, fn, ctx);
}

void UJobStageTrace::NoteDemandTransition(const DemandTransitionSpan &span)
{
  NoteVisibilityDemand(span);
  if (!VisualBlackTraceEnabled() ||
      !IsVisualChunkWatched(span.cx, span.cy, span.cz))
  {
    return;
  }
  DemandTransitionSpan stamped_span = span;
  if (stamped_span.frame_epoch == 0)
  {
    stamped_span.frame_epoch =
        LatestStreamingFrameEpoch.load(std::memory_order_relaxed);
  }
  GetDemandTransitionRing().Push(stamped_span);
  if (IsOpenSkyLifecycleChunkWatched(stamped_span.cx, stamped_span.cy,
                                     stamped_span.cz))
  {
    GetOpenSkyDemandTransitionRing().Push(stamped_span);
  }
}

void UJobStageTrace::NoteBlockEdit(int32_t cx, int32_t cy, int32_t cz,
                                   double event_ms)
{
  if (!VisibilityLatencyEnabled())
  {
    return;
  }
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  // A second edit before publication retargets the outstanding visible result.
  state.edits.InsertOrAssign({cx, cy, cz},
                             event_ms > 0.0 ? event_ms : VisibilityTraceNowMs(),
                             1024);
}

void UJobStageTrace::NoteRelightDeferred(int32_t cx, int32_t cz,
                                         RelightDeferralReason reason)
{
  if (!VisibilityLatencyEnabled())
  {
    return;
  }
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  switch (reason)
  {
  case RelightDeferralReason::SoftCapOverflow:
    ++state.relightSoftCapDeferred;
    break;
  case RelightDeferralReason::VisibleExactReplacement:
    ++state.relightVisibleReplacementDeferred;
    break;
  case RelightDeferralReason::FarthestTrim:
    ++state.relightFarthestTrimDeferred;
    break;
  case RelightDeferralReason::Other:
    ++state.relightOtherDeferred;
    break;
  }
  if (state.relightDeferredColumns.size() <
      VisibilityLatencyState::kMaxDeferredColumns)
  {
    state.relightDeferredColumns.insert({cx, 0, cz});
  }
}

VisibilityLatencySummary UJobStageTrace::GetVisibilityLatencySummary()
{
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  VisibilityLatencySummary result;
  result.demandToPublish = state.demandToPublish.Finalize();
  result.demandToLightSettled = state.demandToLightSettled.Finalize();
  result.lightSettledToPublish = state.lightSettledToPublish.Finalize();
  result.editToPublish = state.editToPublish.Finalize();
  result.meshCreatedToAdmitted = state.meshCreatedToAdmitted.Finalize();
  result.meshCreatedToStarted = state.meshCreatedToStarted.Finalize();
  result.meshBuild = state.meshBuild.Finalize();
  result.meshBuiltToPublish = state.meshBuiltToPublish.Finalize();
  result.meshCreatedToPublish = state.meshCreatedToPublish.Finalize();
  result.attemptsCreated = state.attemptsCreated;
  result.attemptsTerminalWithoutPublish = state.attemptsTerminalWithoutPublish;
  result.attemptsRetained = state.attemptsRetained;
  result.attemptsRejected = state.attemptsRejected;
  result.attemptsCancelled = state.attemptsCancelled;
  result.attemptsOrphanCancelled = state.attemptsOrphanCancelled;
  result.attemptsSupersededCancelled = state.attemptsSupersededCancelled;
  result.attemptsReminted = state.attemptsReminted;
  result.meshJobsTerminalWithoutPublish = state.meshJobsTerminalWithoutPublish;
  result.relightSoftCapDeferred = state.relightSoftCapDeferred;
  result.relightVisibleReplacementDeferred =
      state.relightVisibleReplacementDeferred;
  result.relightFarthestTrimDeferred = state.relightFarthestTrimDeferred;
  result.relightOtherDeferred = state.relightOtherDeferred;
  result.relightUniqueDeferredColumns = state.relightDeferredColumns.size();
  result.pendingAttempts = state.attempts.Size();
  result.pendingEdits = state.edits.Size();
  return result;
}

void UJobStageTrace::ResetVisibilityLatencySummary()
{
  auto &state = GetVisibilityLatencyState();
  std::lock_guard<std::mutex> lock(state.mu);
  state.attempts.Clear();
  state.edits.Clear();
  state.meshBuiltElapsed.Clear();
  state.relightDeferredColumns.clear();
  state.demandToPublish = {};
  state.demandToLightSettled = {};
  state.lightSettledToPublish = {};
  state.editToPublish = {};
  state.meshCreatedToAdmitted = {};
  state.meshCreatedToStarted = {};
  state.meshBuild = {};
  state.meshBuiltToPublish = {};
  state.meshCreatedToPublish = {};
  state.attemptsCreated = 0;
  state.attemptsTerminalWithoutPublish = 0;
  state.attemptsRetained = 0;
  state.attemptsRejected = 0;
  state.attemptsCancelled = 0;
  state.attemptsOrphanCancelled = 0;
  state.attemptsSupersededCancelled = 0;
  state.attemptsReminted = 0;
  state.meshJobsTerminalWithoutPublish = 0;
  state.relightSoftCapDeferred = 0;
  state.relightVisibleReplacementDeferred = 0;
  state.relightFarthestTrimDeferred = 0;
  state.relightOtherDeferred = 0;
}

void UJobStageTrace::SetStreamingFrameEpoch(uint64_t frame_epoch)
{
  LatestStreamingFrameEpoch.store(frame_epoch, std::memory_order_relaxed);
}

uint64_t UJobStageTrace::GetStreamingFrameEpoch()
{
  return LatestStreamingFrameEpoch.load(std::memory_order_relaxed);
}

void UJobStageTrace::NoteMeshRevisionBump(
    DemandTransitionSpan span, uint64_t revision_before,
    uint64_t revision_after, MeshRevisionBumpReason reason,
    uint32_t owner_flags)
{
  if (!VisualBlackTraceEnabled() ||
      !IsVisualChunkWatched(span.cx, span.cy, span.cz))
  {
    return;
  }
  span.kind = DemandTransitionKind::MeshRevisionBumped;
  span.mesh_revision_before = revision_before;
  span.mesh_revision_after = revision_after;
  span.mesh_revision_bump_reason = reason;
  span.mesh_owner_flags = owner_flags;
  if (span.frame_epoch == 0)
  {
    span.frame_epoch =
        LatestStreamingFrameEpoch.load(std::memory_order_relaxed);
  }
  span.event_ms = std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count();
  GetDemandTransitionRing().Push(span);
  if (IsOpenSkyLifecycleChunkWatched(span.cx, span.cy, span.cz))
  {
    GetOpenSkyDemandTransitionRing().Push(span);
  }
}

void UJobStageTrace::ForEachDemandTransitionNewest(
    size_t max_n, void (*fn)(const DemandTransitionSpan &, void *), void *ctx)
{
  GetDemandTransitionRing().ForEachNewest(max_n, fn, ctx);
}

void UJobStageTrace::ForEachOpenSkyDemandTransitionNewest(
    size_t max_n, void (*fn)(const DemandTransitionSpan &, void *), void *ctx)
{
  GetOpenSkyDemandTransitionRing().ForEachNewest(max_n, fn, ctx);
}

const char *UJobStageTrace::StageName(JobStage s)
{
  switch (s)
  {
  case JobStage::Created:
    return "created";
  case JobStage::Admitted:
    return "admitted";
  case JobStage::Started:
    return "started";
  case JobStage::Built:
    return "built";
  case JobStage::Uploaded:
    return "uploaded";
  case JobStage::Published:
    return "published";
  case JobStage::Retired:
    return "retired";
  case JobStage::Cancelled:
    return "cancelled";
  case JobStage::GpuQueued:
    return "gpu_queued";
  case JobStage::GpuKicked:
    return "gpu_kicked";
  case JobStage::GpuCountersReady:
    return "gpu_counters_ready";
  case JobStage::GpuReady:
    return "gpu_ready";
  case JobStage::AwaitingLight:
    return "awaiting_light";
  default:
    return "unknown";
  }
}

const char *UJobStageTrace::DemandTransitionName(DemandTransitionKind kind)
{
  switch (kind)
  {
  case DemandTransitionKind::AttemptCreated:
    return "attempt_created";
  case DemandTransitionKind::TargetAdvanced:
    return "target_advanced";
  case DemandTransitionKind::StageAdvanced:
    return "stage_advanced";
  case DemandTransitionKind::InstallPublished:
    return "install_published";
  case DemandTransitionKind::InstallRetained:
    return "install_retained";
  case DemandTransitionKind::InstallRejected:
    return "install_rejected";
  case DemandTransitionKind::InstallCancelled:
    return "install_cancelled";
  case DemandTransitionKind::StaleInstallIgnored:
    return "stale_install_ignored";
  case DemandTransitionKind::PublishedRevisionAdvanced:
    return "published_revision_advanced";
  case DemandTransitionKind::AttemptReminted:
    return "attempt_reminted";
  case DemandTransitionKind::MeshRevisionBumped:
    return "mesh_revision_bumped";
  case DemandTransitionKind::IdentityReset:
    return "identity_reset";
  case DemandTransitionKind::LightCalculationSettled:
    return "light_calculation_settled";
  case DemandTransitionKind::StaleLightRemeshQueued:
    return "stale_light_remesh_queued";
  case DemandTransitionKind::StaleLightRemeshDirtyAdmitted:
    return "stale_light_remesh_dirty_admitted";
  case DemandTransitionKind::OpenSkyRepairPublished:
    return "open_sky_repair_published";
  }
  return "unknown";
}

const char *UJobStageTrace::MeshRevisionBumpReasonName(
    MeshRevisionBumpReason reason)
{
  switch (reason)
  {
  case MeshRevisionBumpReason::Unknown:
    return "unknown";
  case MeshRevisionBumpReason::MarkDirtyEnqueued:
    return "mark_dirty_enqueued";
  case MeshRevisionBumpReason::PriorityEnterSoftDefer:
    return "priority_enter_soft_defer";
  case MeshRevisionBumpReason::PriorityEnterFirstMesh:
    return "priority_enter_first_mesh";
  case MeshRevisionBumpReason::PriorityFullyDarkRemesh:
    return "priority_fully_dark_remesh";
  case MeshRevisionBumpReason::PriorityDirtyEnqueued:
    return "priority_dirty_enqueued";
  case MeshRevisionBumpReason::InvalidatedInFlight:
    return "invalidated_inflight";
  case MeshRevisionBumpReason::InvalidatePublishedLightRetry:
    return "invalidate_published_light_retry";
  case MeshRevisionBumpReason::InvalidateOrphanedBuild:
    return "invalidate_orphaned_build";
  case MeshRevisionBumpReason::InvalidateImmediateRebuild:
    return "invalidate_immediate_rebuild";
  case MeshRevisionBumpReason::InvalidateDeferredEdit:
    return "invalidate_deferred_edit";
  case MeshRevisionBumpReason::InvalidateImmediateEdit:
    return "invalidate_immediate_edit";
  case MeshRevisionBumpReason::InvalidateSynchronousBuild:
    return "invalidate_synchronous_build";
  case MeshRevisionBumpReason::InvalidateEditNeighborhood:
    return "invalidate_edit_neighborhood";
  case MeshRevisionBumpReason::MissingHoleSeamNeighbor:
    return "missing_hole_seam_neighbor";
  case MeshRevisionBumpReason::MarkRelitInstall:
    return "mark_relit_install";
  case MeshRevisionBumpReason::FaceDebtCallback:
    return "face_debt_callback";
  case MeshRevisionBumpReason::SoftDeferVisibilitySeam:
    return "soft_defer_visibility_seam";
  case MeshRevisionBumpReason::SettledDrawGateRepair:
    return "settled_draw_gate_repair";
  case MeshRevisionBumpReason::VisualRebuildQueue:
    return "visual_rebuild_queue";
  case MeshRevisionBumpReason::FluidWorldGeometry:
    return "fluid_world_geometry";
  case MeshRevisionBumpReason::TerrainColumnInvalidation:
    return "terrain_column_invalidation";
  case MeshRevisionBumpReason::TerrainChunkEmergence:
    return "terrain_chunk_emergence";
  case MeshRevisionBumpReason::BlockRegistryInvalidation:
    return "block_registry_invalidation";
  case MeshRevisionBumpReason::PostLightMeshFinalize:
    return "post_light_mesh_finalize";
  case MeshRevisionBumpReason::WorldStreamingColumnCommit:
    return "world_streaming_column_commit";
  case MeshRevisionBumpReason::WorldStreamingLitFinalize:
    return "world_streaming_lit_finalize";
  case MeshRevisionBumpReason::RelitOrphanGround:
    return "relit_orphan_ground";
  case MeshRevisionBumpReason::FirstDrawableSeaSeam:
    return "first_drawable_sea_seam";
  case MeshRevisionBumpReason::SurfaceDarkRepairSeam:
    return "surface_dark_repair_seam";
  case MeshRevisionBumpReason::PersistenceTerrainLoad:
    return "persistence_terrain_load";
  case MeshRevisionBumpReason::StreamerCommitSeaSeam:
    return "streamer_commit_sea_seam";
  case MeshRevisionBumpReason::PendingLightColumnRecovery:
    return "pending_light_column_recovery";
  case MeshRevisionBumpReason::NeighborBecamePopulated:
    return "neighbor_became_populated";
  case MeshRevisionBumpReason::PriorityWorldStreamingRepair:
    return "priority_world_streaming_repair";
  case MeshRevisionBumpReason::PriorityChunkEmergeRepair:
    return "priority_chunk_emerge_repair";
  case MeshRevisionBumpReason::PriorityWorldCoreRepair:
    return "priority_world_core_repair";
  case MeshRevisionBumpReason::PriorityRelitInstallRepair:
    return "priority_relit_install_repair";
  case MeshRevisionBumpReason::PriorityWorldStreamingCommit:
    return "priority_world_streaming_commit";
  case MeshRevisionBumpReason::PriorityWorldCoreCommit:
    return "priority_world_core_commit";
  case MeshRevisionBumpReason::FaceDebtMaterialRetry:
    return "face_debt_material_retry";
  case MeshRevisionBumpReason::PriorityLightDependencyRepair:
    return "priority_light_dependency_repair";
  }
  return "unknown";
}

const char *UJobStageTrace::TerminalReasonName(JobTerminalReason reason)
{
  switch (reason)
  {
  case JobTerminalReason::None:
    return "none";
  case JobTerminalReason::StaleInputStamp:
    return "stale_input_stamp";
  case JobTerminalReason::StaleCatalog:
    return "stale_catalog";
  case JobTerminalReason::StaleGeometryInput:
    return "stale_geometry_input";
  case JobTerminalReason::StaleLightInput:
    return "stale_light_input";
  case JobTerminalReason::ChunkNotResident:
    return "chunk_not_resident";
  case JobTerminalReason::NoActiveOwner:
    return "no_active_owner";
  case JobTerminalReason::SupersededByNewerRevision:
    return "superseded_by_newer_revision";
  case JobTerminalReason::CurrentRevisionAdvanced:
    return "current_revision_advanced";
  case JobTerminalReason::DarkMeshRejected:
    return "dark_mesh_rejected";
  case JobTerminalReason::GpuAdmissionDeferred:
    return "gpu_admission_deferred";
  case JobTerminalReason::PublicationRejected:
    return "publication_rejected";
  case JobTerminalReason::SoftDeferPriorGpuRetained:
    return "softdefer_prior_gpu_retained";
  case JobTerminalReason::SoftDeferPriorMeshRetained:
    return "softdefer_prior_mesh_retained";
  case JobTerminalReason::SoftDeferRetryRequired:
    return "softdefer_retry_required";
  case JobTerminalReason::SoftDeferFirstMeshHeld:
    return "softdefer_first_mesh_held";
  case JobTerminalReason::ResultMemoryBudgetRejected:
    return "result_memory_budget_rejected";
  case JobTerminalReason::CompletedQueueOverflow:
    return "completed_queue_overflow";
  case JobTerminalReason::CompletedQueueCapacityReduced:
    return "completed_queue_capacity_reduced";
  case JobTerminalReason::SubmissionEpochChanged:
    return "submission_epoch_changed";
  case JobTerminalReason::JobIdentityReplaced:
    return "job_identity_replaced";
  case JobTerminalReason::WorkerPoolRejected:
    return "worker_pool_rejected";
  case JobTerminalReason::GpuPipelineFailed:
    return "gpu_pipeline_failed";
  }
  return "unknown";
}

} // namespace cutum
