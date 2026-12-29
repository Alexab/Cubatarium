#pragma once

#include "Core/Jobs/CompletedJobQueue.h"
#include "Core/Jobs/SharedCpuJobPool.h"
#include "Core/Memory/AllocationCountingResource.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cutum
{

/// Default cap on queued (not yet running) jobs per pool. Worker count is
/// unified via ComputeWorkerThreadCount(JobPoolKind, override); queue depth is
/// separate.
constexpr std::size_t kDefaultMaxPendingJobsPerPool = 256;

struct JobThreadPoolSnapshot
{
  std::size_t pending{0};
  std::size_t active{0};
  std::size_t workers{0};
};

class UJobThreadPool
{
public:
  // Called on the worker thread for an exception escaping a job, before it is
  // rethrown (which still terminates the process). The default reporter
  // writes to stderr; the application installs one that reaches the log.
  using WorkerExceptionReporter = void (*)(const char *job_kind,
                                           uint64_t job_tag,
                                           const char *what) noexcept;
  using WorkerJobKindRegistrar = void (*)(const char *job_kind);
  static void
  SetWorkerExceptionReporter(WorkerExceptionReporter reporter) noexcept;
  static void
  SetWorkerJobKindRegistrar(WorkerJobKindRegistrar registrar) noexcept;
  static void ReportWorkerException(const char *job_kind, uint64_t job_tag,
                                    const char *what) noexcept;
  static void NotifyWorkerJobKind(const char *job_kind);

  struct WorkerStorageSnapshot
  {
    std::size_t workers{0};
    std::size_t thread_slots{0};
    std::size_t thread_bytes{0};
  };
  struct StackStorageSnapshot
  {
    bool observed{false};
    std::size_t reservation_bytes{0};
    std::size_t committed_bytes{0};
  };
  // Calling thread's native stack allocation. Committed bytes are a point
  // sample, not maximum stack usage or a process-memory measurement.
  static StackStorageSnapshot GetCurrentThreadStackStorage();
  // Ordinary C++ request carried by one MSVC std::thread until its entry
  // returns. Zero means the launch implementation has no supported profile.
  static std::size_t GetWorkerLaunchRequestBytes() noexcept;

  WorkerStorageSnapshot GetWorkerStorageSnapshot() const
  {
    if (SharedPool && SharedLane)
    {
      return {0, 0, 0};
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    return {Workers.size(), Workers.capacity(),
            Workers.capacity() * sizeof(std::thread)};
  }

  /// Standalone mode: spawns its own OS worker threads (used for IO pools and
  /// isolated unit tests).
  explicit UJobThreadPool(std::size_t threadCount = 0,
                          const char *worker_job_kind = "Worker");

  /// Shared-lane mode: binds a priority lane onto an existing USharedCpuJobPool
  /// without spawning any new OS threads.
  UJobThreadPool(std::shared_ptr<USharedCpuJobPool> sharedPool,
                 JobPriority priority, std::size_t logicalWorkerCap,
                 const char *worker_job_kind = "Worker");

  ~UJobThreadPool();

  UJobThreadPool(const UJobThreadPool &) = delete;
  UJobThreadPool &operator=(const UJobThreadPool &) = delete;

  /// Lossless legacy submission; no queue cap. New bounded producers must
  /// handle TryEnqueue(false) without discarding their demand.
  void Enqueue(std::function<void()> job);
  // Admission is owned by the caller. Publish a prepared batch together.
  void EnqueueBatch(std::vector<std::function<void()>> jobs);
  /// Returns false if the pending queue is at MaxPendingJobs (job not queued).
  bool TryEnqueue(std::function<void()> job, uint64_t tag = 0);
  void WaitIdle();
  bool WaitIdleFor(std::chrono::milliseconds timeout);
  void CancelPendingJobs();
  /// Cancel selected queued jobs; running closures retain their normal owner.
  std::size_t CancelPendingJobsIf(const std::function<bool(uint64_t)> &cancel);
  /// Stop workers for process exit: wait up to timeout, then detach leftovers
  /// so destructors never block forever on late ChunkPopulate/carve.
  void ShutdownForProcessExit(std::chrono::milliseconds timeout);
  std::size_t GetPendingJobCount() const;
  std::size_t GetActiveJobCount() const;
  JobThreadPoolSnapshot GetSnapshot() const
  {
    if (SharedPool && SharedLane)
    {
      return SharedPool->GetLaneSnapshot(SharedLane);
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    return JobThreadPoolSnapshot{Jobs.size(), ActiveJobs, Workers.size()};
  }

  // The visitor may read queued closures, which cannot move until it returns.
  // It must not submit work or otherwise reenter this pool.
  template <class Visit, class Finish>
  void InspectPendingJobs(Visit &&visit, Finish &&finish) const
  {
    if (SharedPool && SharedLane)
    {
      SharedPool->InspectLanePendingJobs(SharedLane, std::forward<Visit>(visit),
                                         std::forward<Finish>(finish));
      return;
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    for (const auto &job : Jobs)
    {
      visit(job.Run);
    }
    finish(JobThreadPoolSnapshot{Jobs.size(), ActiveJobs, Workers.size()},
           QueueMemory.GetSnapshot().live_bytes);
  }

  // Queue node/map allocations only. Serialized with all deque mutations;
  // callable payloads, workers and upstream allocator overhead are separate.
  UAllocationCountingResource::Snapshot GetQueueAllocationSnapshot() const
  {
    if (SharedPool && SharedLane)
    {
      return SharedPool->GetLaneQueueAllocationSnapshot(SharedLane);
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    return QueueMemory.GetSnapshot();
  }

  std::size_t GetWorkerCount() const
  {
    if (SharedPool && SharedLane)
    {
      return SharedLane->MaxConcurrentJobs;
    }
    return Workers.size();
  }

  std::size_t GetMaxPendingJobCount() const
  {
    if (SharedPool && SharedLane)
    {
      return SharedPool->GetLaneMaxPending(SharedLane);
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    return MaxPendingJobs;
  }

  uint64_t GetRejectedEnqueueCount() const
  {
    if (SharedPool && SharedLane)
    {
      return SharedLane->RejectedEnqueues.load(std::memory_order_relaxed);
    }
    return RejectedEnqueues.load(std::memory_order_relaxed);
  }

  void SetMaxPendingJobCount(std::size_t cap)
  {
    if (SharedPool && SharedLane)
    {
      SharedPool->SetLaneMaxPending(SharedLane, cap);
      return;
    }
    std::lock_guard<std::mutex> lock(QueueMutex);
    MaxPendingJobs = cap > 0 ? cap : kDefaultMaxPendingJobsPerPool;
  }

private:
  struct WorkerEntry
  {
    UJobThreadPool *Owner;
    void operator()() const { Owner->WorkerLoop(); }
  };
  void WorkerLoop();

  std::shared_ptr<USharedCpuJobPool> SharedPool;
  std::shared_ptr<SharedJobLane> SharedLane;

  std::vector<std::thread> Workers;
  mutable std::mutex QueueMutex;
  std::condition_variable QueueCv;
  struct QueuedJob
  {
    std::function<void()> Run;
    uint64_t Tag{0};
  };
  UAllocationCountingResource QueueMemory;
  std::pmr::deque<QueuedJob> Jobs{&QueueMemory};
  std::size_t ActiveJobs{0};
  std::size_t MaxPendingJobs{kDefaultMaxPendingJobsPerPool};
  std::atomic<uint64_t> RejectedEnqueues{0};
  bool Stop{false};
  std::string WorkerJobKind;
};

} // namespace cutum
