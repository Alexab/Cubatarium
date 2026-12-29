#pragma once

#include "Core/Memory/AllocationCountingResource.h"

#include <array>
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

struct JobThreadPoolSnapshot;

/// Strict priority ordering for CPU-bound engine subsystems sharing one
/// USharedCpuJobPool (lower numeric value = higher priority).
enum class JobPriority : uint8_t
{
  Relight = 0,
  MeshCapture = 1,
  MeshBuild = 2,
  ChunkGeneration = 3,
  Count = 4
};

struct SharedQueuedJob
{
  std::function<void()> Run;
  uint64_t Tag{0};
};

/// Isolated per-subsystem queue lane hosted by a USharedCpuJobPool. Each lane
/// keeps its own pending deque, allocation accounting, tag cancellation, idle
/// condition, and concurrency ceiling so no single subsystem can starve higher
/// priority lanes or pollute another subsystem's pending-job census.
struct SharedJobLane
{
  JobPriority Priority{JobPriority::ChunkGeneration};
  std::size_t MaxConcurrentJobs{1};
  std::size_t MaxPendingJobs{256};
  std::atomic<uint64_t> RejectedEnqueues{0};
  UAllocationCountingResource QueueMemory;
  std::pmr::deque<SharedQueuedJob> Jobs{&QueueMemory};
  std::size_t ActiveJobs{0};
  bool Stopping{false};
  std::string WorkerJobKind{"Worker"};
  std::condition_variable IdleCv;
};

/// Consolidated CPU worker pool shared across Relight, MeshCapture, MeshBuild,
/// and ChunkGeneration with priority lanes and per-lane concurrency ceilings.
/// AsyncChunkIO intentionally stays on its own dedicated IO pools.
class USharedCpuJobPool
{
public:
  struct WorkerStorageSnapshot
  {
    std::size_t workers{0};
    std::size_t thread_slots{0};
    std::size_t thread_bytes{0};
  };

  explicit USharedCpuJobPool(std::size_t threadCount = 0);
  ~USharedCpuJobPool();

  USharedCpuJobPool(const USharedCpuJobPool &) = delete;
  USharedCpuJobPool &operator=(const USharedCpuJobPool &) = delete;

  std::shared_ptr<SharedJobLane> RegisterLane(JobPriority priority,
                                              std::size_t logicalWorkerCap,
                                              const char *workerJobKind);
  void DrainAndUnregisterLane(const std::shared_ptr<SharedJobLane> &lane);
  void ShutdownLaneForProcessExit(const std::shared_ptr<SharedJobLane> &lane,
                                  std::chrono::milliseconds timeout);
  void ShutdownForProcessExit(std::chrono::milliseconds timeout);

  void Enqueue(const std::shared_ptr<SharedJobLane> &lane,
               std::function<void()> job);
  void EnqueueBatch(const std::shared_ptr<SharedJobLane> &lane,
                    std::vector<std::function<void()>> jobs);
  bool TryEnqueue(const std::shared_ptr<SharedJobLane> &lane,
                  std::function<void()> job, uint64_t tag = 0);

  void WaitLaneIdle(const std::shared_ptr<SharedJobLane> &lane);
  bool WaitLaneIdleFor(const std::shared_ptr<SharedJobLane> &lane,
                       std::chrono::milliseconds timeout);
  void CancelLanePending(const std::shared_ptr<SharedJobLane> &lane);
  std::size_t CancelLanePendingIf(const std::shared_ptr<SharedJobLane> &lane,
                                  const std::function<bool(uint64_t)> &cancel);

  std::size_t GetLanePendingCount(
      const std::shared_ptr<SharedJobLane> &lane) const;
  std::size_t GetLaneActiveCount(
      const std::shared_ptr<SharedJobLane> &lane) const;
  JobThreadPoolSnapshot
  GetLaneSnapshot(const std::shared_ptr<SharedJobLane> &lane) const;
  UAllocationCountingResource::Snapshot
  GetLaneQueueAllocationSnapshot(
      const std::shared_ptr<SharedJobLane> &lane) const;
  std::size_t
  GetLaneMaxPending(const std::shared_ptr<SharedJobLane> &lane) const;
  void SetLaneMaxPending(const std::shared_ptr<SharedJobLane> &lane,
                         std::size_t cap);

  template <class Visit, class Finish>
  void InspectLanePendingJobs(const std::shared_ptr<SharedJobLane> &lane,
                              Visit &&visit, Finish &&finish) const
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    for (const auto &job : lane->Jobs)
    {
      visit(job.Run);
    }
    finish(JobThreadPoolSnapshot{lane->Jobs.size(), lane->ActiveJobs,
                                 lane->MaxConcurrentJobs},
           lane->QueueMemory.GetSnapshot().live_bytes);
  }

  std::size_t GetWorkerCount() const noexcept { return WorkerCount; }
  WorkerStorageSnapshot GetWorkerStorageSnapshot() const;

private:
  struct WorkerEntry
  {
    USharedCpuJobPool *Owner;
    void operator()() const { Owner->WorkerLoop(); }
  };

  std::shared_ptr<SharedJobLane> PickRunnableLaneLocked();
  bool HasRunnableLaneLocked() const noexcept;
  bool AllLanesIdleLocked() const noexcept;
  void WorkerLoop();

  std::vector<std::thread> Workers;
  std::size_t WorkerCount{0};
  mutable std::mutex PoolMutex;
  std::condition_variable PoolCv;
  std::condition_variable AllIdleCv;
  std::vector<std::shared_ptr<SharedJobLane>> Lanes;
  std::array<std::size_t, static_cast<std::size_t>(JobPriority::Count)>
      RoundRobinCursor{};
  bool Stop{false};
};

} // namespace cutum
