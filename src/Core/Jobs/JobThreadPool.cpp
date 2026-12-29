#include "Core/Jobs/JobThreadPool.h"
#include "Core/Jobs/CatalogThreadLifetime.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Memory/NativeThreadStack.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <exception>
#include <thread>
#include <tuple>

namespace cutum
{

std::size_t UJobThreadPool::GetWorkerLaunchRequestBytes() noexcept
{
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // The pinned STL _Start allocates tuple<decay_t<Callable>> via make_unique.
  return sizeof(std::tuple<WorkerEntry>);
#else
  return 0;
#endif
}

UJobThreadPool::StackStorageSnapshot
UJobThreadPool::GetCurrentThreadStackStorage()
{
  const auto stack = ReadCurrentNativeStack();
  return {stack.observed, stack.reserved, stack.committed};
}

UJobThreadPool::UJobThreadPool(std::size_t threadCount,
                               const char *worker_job_kind)
    : WorkerJobKind(worker_job_kind ? worker_job_kind : "Worker")
{
  if (threadCount == 0)
  {
    threadCount = ComputeWorkerThreadCount(JobPoolKind::ChunkGeneration);
  }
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
    // A partially constructed pool has no destructor. Retire already-started
    // workers before vector<thread> unwinds or referenced members disappear.
    {
      std::lock_guard<std::mutex> lock(QueueMutex);
      Stop = true;
    }
    QueueCv.notify_all();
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

UJobThreadPool::UJobThreadPool(std::shared_ptr<USharedCpuJobPool> sharedPool,
                               JobPriority priority,
                               std::size_t logicalWorkerCap,
                               const char *worker_job_kind)
    : SharedPool(std::move(sharedPool)),
      WorkerJobKind(worker_job_kind ? worker_job_kind : "Worker")
{
  if (SharedPool)
  {
    SharedLane = SharedPool->RegisterLane(priority, logicalWorkerCap,
                                          WorkerJobKind.c_str());
    return;
  }
  const std::size_t count =
      logicalWorkerCap > 0
          ? logicalWorkerCap
          : ComputeWorkerThreadCount(JobPoolKind::ChunkGeneration);
  Workers.reserve(count);
  CatalogThreadLifetime::Launch(count);
  try
  {
    for (std::size_t i = 0; i < count; ++i)
    {
      Workers.emplace_back(WorkerEntry{this});
    }
  }
  catch (...)
  {
    {
      std::lock_guard<std::mutex> lock(QueueMutex);
      Stop = true;
    }
    QueueCv.notify_all();
    for (auto &worker : Workers)
    {
      if (worker.joinable())
      {
        worker.join();
      }
    }
    CatalogThreadLifetime::Retire(count);
    throw;
  }
}

UJobThreadPool::~UJobThreadPool()
{
  if (SharedPool && SharedLane)
  {
    SharedPool->DrainAndUnregisterLane(SharedLane);
    SharedLane.reset();
    SharedPool.reset();
    return;
  }
  {
    std::lock_guard<std::mutex> lock(QueueMutex);
    if (Stop && Workers.empty())
    {
      return;
    }
    Stop = true;
  }
  QueueCv.notify_all();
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

void UJobThreadPool::ShutdownForProcessExit(
    const std::chrono::milliseconds timeout)
{
  if (SharedPool && SharedLane)
  {
    SharedPool->ShutdownLaneForProcessExit(SharedLane, timeout);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(QueueMutex);
    if (Stop && Workers.empty())
    {
      return;
    }
    Stop = true;
    Jobs.clear();
  }
  QueueCv.notify_all();
  const bool idle = WaitIdleFor(timeout);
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
      // Process is exiting; do not block forever on carve/populate.
      worker.detach();
    }
  }
  CatalogThreadLifetime::Retire(Workers.size(), idle);
  Workers.clear();
}

void UJobThreadPool::Enqueue(std::function<void()> job)
{
  if (SharedPool && SharedLane)
  {
    SharedPool->Enqueue(SharedLane, std::move(job));
    return;
  }
  // Legacy callers (including persistence) have no retry protocol. Preserve
  // their lossless contract; bounded producers must use TryEnqueue explicitly.
  {
    std::lock_guard<std::mutex> lock(QueueMutex);
    Jobs.push_back({std::move(job), 0});
  }
  QueueCv.notify_one();
}

void UJobThreadPool::EnqueueBatch(std::vector<std::function<void()>> jobs)
{
  if (SharedPool && SharedLane)
  {
    SharedPool->EnqueueBatch(SharedLane, std::move(jobs));
    return;
  }
  {
    std::lock_guard<std::mutex> lock(QueueMutex);
    const auto first = Jobs.size();
    try
    {
      for (auto &job : jobs)
      {
        Jobs.push_back({std::move(job), 0});
      }
    }
    catch (...)
    {
      while (Jobs.size() > first)
      {
        Jobs.pop_back();
      }
      throw;
    }
  }
  QueueCv.notify_all();
}

bool UJobThreadPool::TryEnqueue(std::function<void()> job, uint64_t tag)
{
  if (SharedPool && SharedLane)
  {
    return SharedPool->TryEnqueue(SharedLane, std::move(job), tag);
  }
  {
    std::lock_guard<std::mutex> lock(QueueMutex);
    if (Stop || Jobs.size() >= MaxPendingJobs)
    {
      RejectedEnqueues.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    Jobs.push_back({std::move(job), tag});
  }
  QueueCv.notify_one();
  return true;
}

void UJobThreadPool::WaitIdle()
{
  if (SharedPool && SharedLane)
  {
    SharedPool->WaitLaneIdle(SharedLane);
    return;
  }
  std::unique_lock<std::mutex> lock(QueueMutex);
  QueueCv.wait(lock, [this] { return Jobs.empty() && ActiveJobs == 0; });
}

bool UJobThreadPool::WaitIdleFor(const std::chrono::milliseconds timeout)
{
  if (SharedPool && SharedLane)
  {
    return SharedPool->WaitLaneIdleFor(SharedLane, timeout);
  }
  std::unique_lock<std::mutex> lock(QueueMutex);
  return QueueCv.wait_for(lock, timeout,
                          [this] { return Jobs.empty() && ActiveJobs == 0; });
}

void UJobThreadPool::CancelPendingJobs()
{
  if (SharedPool && SharedLane)
  {
    SharedPool->CancelLanePending(SharedLane);
    return;
  }
  std::lock_guard<std::mutex> lock(QueueMutex);
  Jobs.clear();
}

std::size_t UJobThreadPool::CancelPendingJobsIf(
    const std::function<bool(uint64_t)> &cancel)
{
  if (SharedPool && SharedLane)
  {
    return SharedPool->CancelLanePendingIf(SharedLane, cancel);
  }
  std::lock_guard<std::mutex> lock(QueueMutex);
  const auto before = Jobs.size();
  Jobs.erase(std::remove_if(Jobs.begin(), Jobs.end(),
                            [&](const QueuedJob &job)
                            { return cancel(job.Tag); }),
             Jobs.end());
  if (Jobs.empty() && ActiveJobs == 0)
  {
    QueueCv.notify_all();
  }
  return before - Jobs.size();
}

std::size_t UJobThreadPool::GetPendingJobCount() const
{
  if (SharedPool && SharedLane)
  {
    return SharedPool->GetLanePendingCount(SharedLane);
  }
  std::lock_guard<std::mutex> lock(QueueMutex);
  return Jobs.size();
}

std::size_t UJobThreadPool::GetActiveJobCount() const
{
  if (SharedPool && SharedLane)
  {
    return SharedPool->GetLaneActiveCount(SharedLane);
  }
  std::lock_guard<std::mutex> lock(QueueMutex);
  return ActiveJobs;
}

namespace
{

std::atomic<UJobThreadPool::WorkerExceptionReporter> &
WorkerExceptionReporterSlot() noexcept
{
  static std::atomic<UJobThreadPool::WorkerExceptionReporter> reporter{nullptr};
  return reporter;
}

std::atomic<UJobThreadPool::WorkerJobKindRegistrar> &
WorkerJobKindRegistrarSlot() noexcept
{
  static std::atomic<UJobThreadPool::WorkerJobKindRegistrar> registrar{nullptr};
  return registrar;
}

} // namespace

void UJobThreadPool::SetWorkerExceptionReporter(
    WorkerExceptionReporter reporter) noexcept
{
  WorkerExceptionReporterSlot().store(reporter, std::memory_order_release);
}

void UJobThreadPool::SetWorkerJobKindRegistrar(
    WorkerJobKindRegistrar registrar) noexcept
{
  WorkerJobKindRegistrarSlot().store(registrar, std::memory_order_release);
}

void UJobThreadPool::NotifyWorkerJobKind(const char *job_kind)
{
  if (const auto registrar =
          WorkerJobKindRegistrarSlot().load(std::memory_order_acquire))
  {
    registrar(job_kind ? job_kind : "Worker");
  }
}

void UJobThreadPool::ReportWorkerException(const char *job_kind,
                                           uint64_t job_tag,
                                           const char *what) noexcept
{
  job_kind = job_kind ? job_kind : "Worker";
  what = what ? what : "unknown exception";
  if (const auto reporter =
          WorkerExceptionReporterSlot().load(std::memory_order_acquire))
  {
    reporter(job_kind, job_tag, what);
    return;
  }
  std::fprintf(
      stderr,
      "[JobThreadPool] ERROR: unhandled exception in %s job (tag %llu): %s\n",
      job_kind, static_cast<unsigned long long>(job_tag), what);
  std::fflush(stderr);
}

void UJobThreadPool::WorkerLoop()
{
  const NativeThreadStackOwner nativeStack(NativeThreadKind::JobPool);
  NotifyWorkerJobKind(WorkerJobKind.c_str());
  for (;;)
  {
    QueuedJob job;
    {
      std::unique_lock<std::mutex> lock(QueueMutex);
      QueueCv.wait(lock, [this] { return Stop || !Jobs.empty(); });
      if (Stop && Jobs.empty())
      {
        return;
      }
      job = std::move(Jobs.front());
      Jobs.pop_front();
      ++ActiveJobs;
    }
    try
    {
      job.Run();
    }
    catch (const std::exception &error)
    {
      ReportWorkerException(WorkerJobKind.c_str(), job.Tag, error.what());
      throw;
    }
    catch (...)
    {
      ReportWorkerException(WorkerJobKind.c_str(), job.Tag,
                            "non-standard exception");
      throw;
    }
    // Idle includes release of closure-owned snapshot/work-slot credits.
    job.Run = {};
    {
      std::lock_guard<std::mutex> lock(QueueMutex);
      --ActiveJobs;
      if (Jobs.empty() && ActiveJobs == 0)
      {
        QueueCv.notify_all();
      }
    }
  }
}

} // namespace cutum
