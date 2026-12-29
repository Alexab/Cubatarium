#include "Core/Jobs/SharedCpuJobPool.h"

#include "Core/Jobs/CatalogThreadLifetime.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/NativeThreadStack.h"

#include <algorithm>
#include <exception>

namespace cutum
{

USharedCpuJobPool::USharedCpuJobPool(std::size_t threadCount)
{
  if (threadCount == 0)
  {
    threadCount = ComputeWorkerThreadCount(JobPoolKind::SharedCpu);
  }
  WorkerCount = threadCount;
  Workers.reserve(threadCount);
  CatalogThreadLifetime::Launch(threadCount);
  try
  {
    for (std::size_t i = 0; i < threadCount; ++i)
    {
      Workers.emplace_back(WorkerEntry{this});
    }
  }
  catch (...)
  {
    {
      std::lock_guard<std::mutex> lock(PoolMutex);
      Stop = true;
    }
    PoolCv.notify_all();
    for (auto &worker : Workers)
    {
      if (worker.joinable())
      {
        worker.join();
      }
    }
    CatalogThreadLifetime::Retire(threadCount);
    throw;
  }
}

USharedCpuJobPool::~USharedCpuJobPool()
{
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    if (Stop && Workers.empty())
    {
      return;
    }
    Stop = true;
  }
  PoolCv.notify_all();
  for (std::thread &worker : Workers)
  {
    if (worker.joinable())
    {
      worker.join();
    }
  }
  CatalogThreadLifetime::Retire(Workers.size());
  Workers.clear();
}

std::shared_ptr<SharedJobLane>
USharedCpuJobPool::RegisterLane(JobPriority priority,
                                std::size_t logicalWorkerCap,
                                const char *workerJobKind)
{
  auto lane = std::make_shared<SharedJobLane>();
  lane->Priority = priority;
  const std::size_t requested = logicalWorkerCap > 0 ? logicalWorkerCap : 1;
  lane->MaxConcurrentJobs =
      std::max<std::size_t>(1, std::min(requested, WorkerCount));
  lane->MaxPendingJobs = kDefaultMaxPendingJobsPerPool;
  lane->WorkerJobKind = workerJobKind ? workerJobKind : "Worker";
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    Lanes.push_back(lane);
  }
  return lane;
}

void USharedCpuJobPool::DrainAndUnregisterLane(
    const std::shared_ptr<SharedJobLane> &lane)
{
  if (!lane)
  {
    return;
  }
  std::unique_lock<std::mutex> lock(PoolMutex);
  lane->Stopping = true;
  if (!Stop)
  {
    lane->IdleCv.wait(lock, [&]()
                      { return lane->Jobs.empty() && lane->ActiveJobs == 0; });
  }
  Lanes.erase(std::remove(Lanes.begin(), Lanes.end(), lane), Lanes.end());
}

void USharedCpuJobPool::ShutdownLaneForProcessExit(
    const std::shared_ptr<SharedJobLane> &lane,
    const std::chrono::milliseconds timeout)
{
  if (!lane)
  {
    return;
  }
  bool laneIdle = false;
  {
    std::unique_lock<std::mutex> lock(PoolMutex);
    lane->Stopping = true;
    lane->Jobs.clear();
    laneIdle = lane->IdleCv.wait_for(
        lock, timeout, [&]()
        { return lane->Jobs.empty() && lane->ActiveJobs == 0; });
    if (laneIdle)
    {
      Lanes.erase(std::remove(Lanes.begin(), Lanes.end(), lane), Lanes.end());
    }
  }
  if (!laneIdle)
  {
    ShutdownForProcessExit(std::chrono::milliseconds(0));
  }
}

void USharedCpuJobPool::ShutdownForProcessExit(
    const std::chrono::milliseconds timeout)
{
  bool idle = false;
  {
    std::unique_lock<std::mutex> lock(PoolMutex);
    if (Stop && Workers.empty())
    {
      return;
    }
    Stop = true;
    for (auto &lane : Lanes)
    {
      lane->Stopping = true;
      lane->Jobs.clear();
    }
    PoolCv.notify_all();
    idle = AllIdleCv.wait_for(lock, timeout,
                              [this]() { return AllLanesIdleLocked(); });
  }
  for (std::thread &worker : Workers)
  {
    if (!worker.joinable())
    {
      continue;
    }
    if (idle)
    {
      worker.join();
    }
    else
    {
      worker.detach();
    }
  }
  CatalogThreadLifetime::Retire(Workers.size(), idle);
  Workers.clear();
}

void USharedCpuJobPool::Enqueue(const std::shared_ptr<SharedJobLane> &lane,
                                std::function<void()> job)
{
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    lane->Jobs.push_back({std::move(job), 0});
  }
  PoolCv.notify_one();
}

void USharedCpuJobPool::EnqueueBatch(const std::shared_ptr<SharedJobLane> &lane,
                                     std::vector<std::function<void()>> jobs)
{
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    const auto first = lane->Jobs.size();
    try
    {
      for (auto &job : jobs)
      {
        lane->Jobs.push_back({std::move(job), 0});
      }
    }
    catch (...)
    {
      while (lane->Jobs.size() > first)
      {
        lane->Jobs.pop_back();
      }
      throw;
    }
  }
  PoolCv.notify_all();
}

bool USharedCpuJobPool::TryEnqueue(const std::shared_ptr<SharedJobLane> &lane,
                                   std::function<void()> job, uint64_t tag)
{
  {
    std::lock_guard<std::mutex> lock(PoolMutex);
    if (Stop || lane->Stopping || lane->Jobs.size() >= lane->MaxPendingJobs)
    {
      lane->RejectedEnqueues.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    lane->Jobs.push_back({std::move(job), tag});
  }
  PoolCv.notify_one();
  return true;
}

void USharedCpuJobPool::WaitLaneIdle(const std::shared_ptr<SharedJobLane> &lane)
{
  std::unique_lock<std::mutex> lock(PoolMutex);
  lane->IdleCv.wait(lock, [&]()
                    { return lane->Jobs.empty() && lane->ActiveJobs == 0; });
}

bool USharedCpuJobPool::WaitLaneIdleFor(
    const std::shared_ptr<SharedJobLane> &lane,
    const std::chrono::milliseconds timeout)
{
  std::unique_lock<std::mutex> lock(PoolMutex);
  return lane->IdleCv.wait_for(
      lock, timeout, [&]()
      { return lane->Jobs.empty() && lane->ActiveJobs == 0; });
}

void USharedCpuJobPool::CancelLanePending(
    const std::shared_ptr<SharedJobLane> &lane)
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  lane->Jobs.clear();
  if (lane->ActiveJobs == 0)
  {
    lane->IdleCv.notify_all();
    if (AllLanesIdleLocked())
    {
      AllIdleCv.notify_all();
    }
  }
}

std::size_t USharedCpuJobPool::CancelLanePendingIf(
    const std::shared_ptr<SharedJobLane> &lane,
    const std::function<bool(uint64_t)> &cancel)
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  const auto before = lane->Jobs.size();
  lane->Jobs.erase(
      std::remove_if(lane->Jobs.begin(), lane->Jobs.end(),
                     [&](const SharedQueuedJob &job)
                     { return cancel(job.Tag); }),
      lane->Jobs.end());
  if (lane->Jobs.empty() && lane->ActiveJobs == 0)
  {
    lane->IdleCv.notify_all();
    if (AllLanesIdleLocked())
    {
      AllIdleCv.notify_all();
    }
  }
  return before - lane->Jobs.size();
}

std::size_t USharedCpuJobPool::GetLanePendingCount(
    const std::shared_ptr<SharedJobLane> &lane) const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return lane->Jobs.size();
}

std::size_t USharedCpuJobPool::GetLaneActiveCount(
    const std::shared_ptr<SharedJobLane> &lane) const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return lane->ActiveJobs;
}

JobThreadPoolSnapshot USharedCpuJobPool::GetLaneSnapshot(
    const std::shared_ptr<SharedJobLane> &lane) const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return JobThreadPoolSnapshot{lane->Jobs.size(), lane->ActiveJobs,
                               lane->MaxConcurrentJobs};
}

UAllocationCountingResource::Snapshot
USharedCpuJobPool::GetLaneQueueAllocationSnapshot(
    const std::shared_ptr<SharedJobLane> &lane) const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return lane->QueueMemory.GetSnapshot();
}

std::size_t USharedCpuJobPool::GetLaneMaxPending(
    const std::shared_ptr<SharedJobLane> &lane) const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return lane->MaxPendingJobs;
}

void USharedCpuJobPool::SetLaneMaxPending(
    const std::shared_ptr<SharedJobLane> &lane, std::size_t cap)
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  lane->MaxPendingJobs = cap > 0 ? cap : kDefaultMaxPendingJobsPerPool;
}

USharedCpuJobPool::WorkerStorageSnapshot
USharedCpuJobPool::GetWorkerStorageSnapshot() const
{
  std::lock_guard<std::mutex> lock(PoolMutex);
  return {Workers.size(), Workers.capacity(),
          Workers.capacity() * sizeof(std::thread)};
}

bool USharedCpuJobPool::HasRunnableLaneLocked() const noexcept
{
  for (const auto &lane : Lanes)
  {
    if (!lane->Jobs.empty() && lane->ActiveJobs < lane->MaxConcurrentJobs)
    {
      return true;
    }
  }
  return false;
}

bool USharedCpuJobPool::AllLanesIdleLocked() const noexcept
{
  for (const auto &lane : Lanes)
  {
    if (!lane->Jobs.empty() || lane->ActiveJobs != 0)
    {
      return false;
    }
  }
  return true;
}

std::shared_ptr<SharedJobLane> USharedCpuJobPool::PickRunnableLaneLocked()
{
  const std::size_t laneCount = Lanes.size();
  if (laneCount == 0)
  {
    return {};
  }
  constexpr std::size_t kPriorityCount =
      static_cast<std::size_t>(JobPriority::Count);
  for (std::size_t prio = 0; prio < kPriorityCount; ++prio)
  {
    const JobPriority target = static_cast<JobPriority>(prio);
    const std::size_t start = RoundRobinCursor[prio] % laneCount;
    for (std::size_t step = 0; step < laneCount; ++step)
    {
      const std::size_t idx = (start + step) % laneCount;
      const auto &lane = Lanes[idx];
      if (lane->Priority == target && !lane->Jobs.empty() &&
          lane->ActiveJobs < lane->MaxConcurrentJobs)
      {
        RoundRobinCursor[prio] = (idx + 1) % laneCount;
        return lane;
      }
    }
  }
  return {};
}

void USharedCpuJobPool::WorkerLoop()
{
  const NativeThreadStackOwner nativeStack(NativeThreadKind::JobPool);
  const char *lastJobKind = nullptr;
  for (;;)
  {
    std::shared_ptr<SharedJobLane> lane;
    SharedQueuedJob job;
    {
      std::unique_lock<std::mutex> lock(PoolMutex);
      PoolCv.wait(lock, [this]()
                  { return Stop || HasRunnableLaneLocked(); });
      lane = PickRunnableLaneLocked();
      if (!lane)
      {
        if (Stop)
        {
          return;
        }
        continue;
      }
      job = std::move(lane->Jobs.front());
      lane->Jobs.pop_front();
      ++lane->ActiveJobs;
    }

    const char *kind = lane->WorkerJobKind.c_str();
    if (kind != lastJobKind)
    {
      UJobThreadPool::NotifyWorkerJobKind(kind);
      lastJobKind = kind;
    }

    try
    {
      job.Run();
    }
    catch (const std::exception &error)
    {
      UJobThreadPool::ReportWorkerException(kind, job.Tag, error.what());
      throw;
    }
    catch (...)
    {
      UJobThreadPool::ReportWorkerException(kind, job.Tag,
                                            "non-standard exception");
      throw;
    }

    // Idle includes release of closure-owned snapshot/work-slot credits.
    job.Run = {};

    {
      std::lock_guard<std::mutex> lock(PoolMutex);
      --lane->ActiveJobs;
      const bool laneIdle = lane->Jobs.empty() && lane->ActiveJobs == 0;
      const bool laneHasMore =
          !lane->Jobs.empty() && lane->ActiveJobs < lane->MaxConcurrentJobs;
      if (laneIdle)
      {
        lane->IdleCv.notify_all();
        if (AllLanesIdleLocked())
        {
          AllIdleCv.notify_all();
        }
      }
      if (laneHasMore)
      {
        PoolCv.notify_one();
      }
    }
  }
}

} // namespace cutum
