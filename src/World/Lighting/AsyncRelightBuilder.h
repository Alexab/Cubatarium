#pragma once

#include "Core/Jobs/JobThreadPool.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/LightSampleDeliveryBudget.h"
#include "World/Lighting/RelightInputTotals.h"
#include "World/Lighting/RelightQueueInputs.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <list>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UBlockRegistry;
class UBlockWorld;
class RelightRetryQueue;

struct AsyncRelightEnqueueTimings
{
  double capture_lock_wait_ms{0.0};
  double snapshot_copy_ms{0.0};
  double dependency_stamp_ms{0.0};
  double submit_setup_ms{0.0};
  double queue_submit_ms{0.0};
};

class UAsyncRelightBuilder
{
public:
  static constexpr std::size_t kMaxCompletedSlots = 128;

  explicit UAsyncRelightBuilder(
      std::size_t thread_count = 2,
      std::shared_ptr<USharedCpuJobPool> shared_pool = nullptr);

  void Enqueue(UChunkRelightSnapshot snapshot, const UBlockRegistry &registry);
  AsyncRelightEnqueueTimings EnqueueJob(const UBlockWorld &world,
                                        RelightJobSpec spec,
                                        const UBlockRegistry &registry);
  /// A missing shared slot leaves the caller's deferred request in place.
  /// Once a slot is acquired, the normal builder owns execution and retry.
  bool SubmitDeferredJob(const UBlockWorld &world, const RelightJobSpec &request,
                         uint64_t job_id, const UBlockRegistry &registry);
  bool HasDeferredColumnRequest(const RelightJobSpec &request) const;
  std::vector<RelightComputeResult> DrainCompleted(int max_per_frame);
  template<class Inspector> void InspectCompletedCatalogRoots(Inspector &out) const
  {Completed.InspectValues([&](const auto &result){out.RelightResult(result);});}
  bool HasPendingWork() const;
  /// Accepted, cancelled and overflowed requests each own one retry node.
  std::size_t GetOutstandingRequestCount() const;
  int GetInFlightCount() const;
  bool HasInFlightJob(uint64_t job_id) const;
  /// Diagnostic watchdog input: age of the oldest in-flight submission
  /// (steady ms), 0 when nothing is in flight.
  double GetOldestInFlightAgeMs() const;
  /// Main thread only. Includes recent complete-input deliveries and current
  /// in-flight/completed age; this is a bounded forecast, not readiness.
  double GetLightSampleHorizonSeconds() const;
  std::size_t GetQueuedJobCount() const { return Pool.GetPendingJobCount(); }
  std::size_t GetRunningJobCount() const { return Pool.GetActiveJobCount(); }
  int GetWorkerCount() const { return WorkerCount; }
  template<class Inspector> void InspectJobPools(Inspector &out) const
  {out.Pool("relight",Pool,4);}
  int GetMaxPipelineDepth() const
  {
    return WorkerCount * kPipelineSlotsPerWorker;
  }
  void WaitIdle();
  bool WaitIdleFor(std::chrono::milliseconds timeout);
  void CancelPending();
  /// Transfers exact retry obligations once, including jobs cancelled in queue.
  std::vector<RelightJobSpec> TakeDiscardedJobs();
  std::vector<RelightJobSpec> TakeOverflowJobs();
  void TransferDiscardedJobs(RelightRetryQueue &destination);
  void TransferOverflowJobs(RelightRetryQueue &destination);
  /// Source block positions from jobs discarded by CancelPending / late epoch.
  std::vector<glm::ivec3> TakeDiscardedSourcePositions();
  uint64_t GetDiscardedLateCount() const
  {
    return DiscardedLate.load(std::memory_order_relaxed);
  }
  uint64_t SubmitEpoch() const
  {
    return Epoch.load(std::memory_order_acquire);
  }
  std::size_t GetCompletedSize() const { return Completed.Size(); }
  std::size_t GetCompletedCapacity() const { return Completed.Capacity(); }
  uint64_t GetCompletedDiscardedOverflow() const
  {
    return Completed.DiscardedOverflow();
  }
  void SetCompletedCapacity(std::size_t cap);
  /// Source block positions from Completed overflow drops (re-enqueue relight).
  std::vector<glm::ivec3> TakeOverflowSourcePositions();

  int GetLastCaptureFullChunks() const { return LastCaptureFullN; }
  int GetLastCaptureNeighborLightChunks() const
  {
    return LastCaptureNeighborLightN;
  }

  struct StorageSnapshot
  {
    NameStorageEnvelope capture_backing, completed_slots, completed_backing, retry_storage;
    size_t captures{0}, capture_peak_bytes{0}, capture_peak_count{0};
    size_t completed{0}, retries{0};
  };
  StorageSnapshot InspectStorage() const;
  RelightInputTotals ReadWorkerInputs() const;
  struct DispatchStorage
  {
    size_t workers{}, active{}, precaptured{}, world{}, inputs{}, queueBytes{}, inlineSize{};
  };
  std::optional<DispatchStorage> InspectDispatchStorage() const;

private:
  friend class UWorld;
  friend class UAsyncRelightDriver;
  AsyncRelightEnqueueTimings EnqueueWorldJob(const UBlockWorld &world,
      RelightJobSpec spec, const UBlockRegistry &registry);
  bool SubmitWorldDeferredJob(const UBlockWorld &world, const RelightJobSpec &request,
      uint64_t job_id, const UBlockRegistry &registry, RelightRequestAdmission admission,
      RelightRetryTiming::Clock::time_point deadline);
  AsyncRelightEnqueueTimings EnqueueJobImpl(const UBlockWorld &world,
      RelightJobSpec spec, const UBlockRegistry &registry);
  bool SubmitDeferredJobImpl(const UBlockWorld &world, const RelightJobSpec &request,
      uint64_t job_id, const UBlockRegistry &registry, RelightRequestAdmission admission,
      RelightRetryTiming::Clock::time_point deadline = {});
  friend struct AsyncRelightLifecycleTestAccess;
  struct WorkSlot;
  struct Dispatch;
  void Submit(Dispatch job, bool run_inline = false);
  AsyncRelightEnqueueTimings EnqueueWithSlot(const UBlockWorld &world,
      RelightJobSpec spec, const UBlockRegistry &registry, std::shared_ptr<WorkSlot> work_slot,
      RelightRetryTiming::Clock::time_point deadline = {});
  void RegisterJob(RelightJobSpec spec, uint64_t submit_epoch, int64_t submitted_ms);
  void PublishResult(RelightComputeResult &&result);
  // InFlightMutex protects both accepted and overflow retry nodes.
  void RecordOverflowLocked(const RelightComputeResult &dropped) noexcept;
  void ReturnUnsubmittedJob(uint64_t job_id, uint64_t submit_epoch);

  static constexpr int kPipelineSlotsPerWorker = 8;

  int WorkerCount{1};
  // Completed must outlive Pool (destroy order = reverse declaration).
  UCompletedJobQueue<RelightComputeResult> Completed;
  mutable std::mutex InFlightMutex;
  struct TrackedJob
  {
    uint64_t epoch;
    int64_t submitted_ms;
    std::list<RelightJobSpec>::iterator retry;
  };
  // The exact retry exists from admission. Splicing allows the worker to
  // retire a completed victim without asking the allocator for another owner.
  std::list<RelightJobSpec> RetryObligations;
  std::unordered_map<uint64_t, TrackedJob> InFlight;
  std::list<RelightJobSpec> OverflowJobs;
  LightSampleDeliveryBudget SampleDeliveryBudget;
  std::atomic<uint64_t> NextJobId{1};
  std::atomic<uint64_t> Epoch{1};
  std::atomic<uint64_t> DiscardedLate{0};
  mutable std::mutex DiscardedSourcesMutex;
  std::list<RelightJobSpec> DiscardedJobs;
  RelightQueueInputs ActiveInputs, DiscardedInputs, OverflowInputs, CompletedInputs;
  // Counts captures from queue admission until their backing is destroyed.
  // WorkSlot updates these only while storage diagnostics are enabled.
  mutable std::mutex CaptureStorageMutex;
  RelightInputTotals WorkerInputs;
  size_t CaptureCount{0}, CaptureBytes{0}, CaptureUnmodeled{0};
  size_t CapturePeakBytes{0}, CapturePeakCount{0};
  std::atomic<unsigned> WorkingStorageSamples{0};
  int LastCaptureFullN{0};
  int LastCaptureNeighborLightN{0};
  // Join before destroying any state captured by callbacks.
  UJobThreadPool Pool;
};

} // namespace cutum
