#include "Core/Jobs/CompletedJobQueue.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Jobs/SharedCpuJobPool.h"
#include "Test/OrdinaryNewObservation.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace
{

constexpr const char *kTestName = "job_thread_pool_stress_test";

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << kTestName << " FAIL: " << msg << "\n";
    std::exit(1);
  }
}

void StressJobThreadPoolConcurrency()
{
  cutum::UJobThreadPool pool(4, "StressPool");
  std::atomic<uint64_t> accepted{0};
  std::atomic<uint64_t> executed{0};
  std::atomic<uint64_t> cancelled{0};
  std::atomic<uint64_t> rejected{0};
  std::atomic<bool> stopMutators{false};

  // Concurrent cap mutator + reader (previously unsynchronized on MaxPendingJobs).
  std::thread capMutator(
      [&]()
      {
        std::size_t step = 0;
        while (!stopMutators.load(std::memory_order_relaxed))
        {
          const std::size_t nextCap = 16 + ((step * 17) % 128);
          pool.SetMaxPendingJobCount(nextCap);
          const std::size_t observed = pool.GetMaxPendingJobCount();
          Expect(observed >= 16 && observed <= 256, "observed cap in range");
          ++step;
        }
      });

  // Concurrent tag-based canceller.
  std::thread canceller(
      [&]()
      {
        uint64_t mod = 0;
        while (!stopMutators.load(std::memory_order_relaxed))
        {
          const uint64_t target = (mod++ % 5) + 1;
          const std::size_t dropped = pool.CancelPendingJobsIf(
              [target](uint64_t tag) { return tag != 0 && (tag % 7) == target; });
          cancelled.fetch_add(dropped, std::memory_order_relaxed);
          std::this_thread::yield();
        }
      });

  constexpr int kProducers = 4;
  constexpr int kJobsPerProducer = 600;
  std::vector<std::thread> producers;
  producers.reserve(kProducers);
  for (int p = 0; p < kProducers; ++p)
  {
    producers.emplace_back(
        [&, p]()
        {
          for (int i = 0; i < kJobsPerProducer; ++i)
          {
            const uint64_t tag = static_cast<uint64_t>((p + 1) * 1000 + i);
            if (pool.TryEnqueue(
                    [&]()
                    { executed.fetch_add(1, std::memory_order_relaxed); },
                    tag))
            {
              accepted.fetch_add(1, std::memory_order_relaxed);
            }
            else
            {
              rejected.fetch_add(1, std::memory_order_relaxed);
            }
          }
        });
  }

  for (auto &t : producers)
  {
    t.join();
  }
  stopMutators.store(true, std::memory_order_relaxed);
  capMutator.join();
  canceller.join();

  Expect(pool.WaitIdleFor(std::chrono::seconds(10)), "stress pool drained");
  const auto snap = pool.GetSnapshot();
  Expect(snap.pending == 0 && snap.active == 0, "stress pool completely idle");
  Expect(executed.load() + cancelled.load() == accepted.load(),
         "every accepted job was either executed or cancelled exactly once");
  Expect(accepted.load() + rejected.load() ==
             static_cast<uint64_t>(kProducers * kJobsPerProducer),
         "every submission attempt accounted");
  Expect(pool.GetRejectedEnqueueCount() == rejected.load(),
         "rejected counter matches caller count");
}

void StressPipelineAdmissionConcurrency()
{
  auto &adm = cutum::UPipelineAdmission::Get();
  const auto initial = adm.ReadReservations();
  std::atomic<bool> stopMutators{false};

  std::thread capMutator(
      [&]()
      {
        std::size_t step = 0;
        while (!stopMutators.load(std::memory_order_relaxed))
        {
          adm.SetSnapshotCap(64 * 1024 + (step % 8) * 64 * 1024);
          adm.SetResultCap(128 * 1024 + (step % 8) * 128 * 1024);
          adm.SetGpuCap(256 * 1024 + (step % 8) * 256 * 1024);
          adm.SetWorkSlotCap(1 + (step % 8));
          const auto snap = adm.ReadReservations();
          Expect(snap.work_slot_limit >= 1 && snap.work_slot_limit <= 8,
                 "atomic work slot cap valid");
          ++step;
        }
      });

  constexpr int kWorkers = 6;
  constexpr int kIterations = 2000;
  std::vector<std::thread> workers;
  workers.reserve(kWorkers);
  for (int w = 0; w < kWorkers; ++w)
  {
    workers.emplace_back(
        [&]()
        {
          for (int i = 0; i < kIterations; ++i)
          {
            if (adm.TryAcquireSnapshotBytes(32 * 1024))
            {
              adm.ReleaseSnapshotBytes(32 * 1024);
            }
            if (adm.TryAcquireResultBytes(64 * 1024))
            {
              adm.ReleaseResultBytes(64 * 1024);
            }
            if (adm.TryAcquireGpuPendingBytes(128 * 1024))
            {
              adm.ReleaseGpuPendingBytes(128 * 1024);
            }
            if (adm.TryAcquireWorkSlot())
            {
              adm.ReleaseWorkSlot();
            }
          }
        });
  }

  for (auto &t : workers)
  {
    t.join();
  }
  stopMutators.store(true, std::memory_order_relaxed);
  capMutator.join();

  // Restore original caps and verify zero leaked credits.
  adm.SetSnapshotCap(initial.snapshot_limit);
  adm.SetResultCap(initial.result_limit);
  adm.SetGpuCap(initial.gpu_pending_limit);
  adm.SetWorkSlotCap(initial.work_slot_limit);
  const auto after = adm.ReadReservations();
  Expect(after.snapshot_bytes == initial.snapshot_bytes &&
             after.result_bytes == initial.result_bytes &&
             after.gpu_pending_bytes == initial.gpu_pending_bytes &&
             after.work_slots == initial.work_slots,
         "pipeline admission reservations balanced after concurrent stress");
}

void VerifyRankedDrainScratchReuseAndConcurrency()
{
  // Steady-state ranked drains reuse RankScratchStorage (only the returned
  // result vector allocates; 0 allocations for RankedOffset scratch).
  {
    cutum::UCompletedJobQueue<int> q;
    q.SetCapacity(32);
    for (int i = 0; i < 32; ++i)
    {
      q.PushDropOldest(31 - i);
    }
    const auto warmup =
        q.DrainBestByKeyUpTo(8, [](int v) { return v; });
    Expect(warmup.size() == 8 && warmup.front() == 0 && warmup.back() == 7,
           "warmup ranked drain order");

    for (int cycle = 0; cycle < 10; ++cycle)
    {
      for (int i = 0; i < 8; ++i)
      {
        q.PushDropOldest(100 - cycle * 8 - i);
      }
      observation::Counts counts;
      std::vector<int> batch;
      {
        observation::Scope scope;
        batch = q.DrainBestByKeyUpTo(8, [](int v) { return v; });
        counts = observation::Snapshot();
      }
      Expect(batch.size() == 8, "steady ranked drain batch size");
      for (std::size_t i = 1; i < batch.size(); ++i)
      {
        Expect(batch[i - 1] <= batch[i], "steady ranked drain sorted");
      }
      // Exactly 1 allocation for the returned std::vector<int>, 0 for scratch.
      Expect(counts.attempts == 1,
             "steady ranked drain performs zero RankedOffset scratch allocations");
    }
  }

  // Concurrent producers + consumer with ranked drain & EraseIf.
  {
    cutum::UCompletedJobQueue<int> q;
    q.SetCapacity(64);
    std::atomic<bool> done{false};
    std::atomic<uint64_t> drainedCount{0};
    std::thread producer(
        [&]()
        {
          for (int i = 0; i < 4000; ++i)
          {
            int value = i;
            q.PushDropOldest(std::move(value));
            if ((i % 200) == 0)
            {
              (void)q.EraseIf([](int v) { return (v % 13) == 0; });
            }
          }
          done.store(true, std::memory_order_release);
        });
    while (!done.load(std::memory_order_acquire) || !q.Empty())
    {
      const auto batch =
          q.DrainBestByKeyUpTo(12, [](int v) { return -v; });
      for (std::size_t i = 1; i < batch.size(); ++i)
      {
        Expect(batch[i - 1] >= batch[i], "concurrent ranked drain descending");
      }
      drainedCount.fetch_add(batch.size(), std::memory_order_relaxed);
    }
    producer.join();
    Expect(drainedCount.load() > 0 && q.Empty(),
           "concurrent ranked drain completed cleanly");
  }
}

void VerifySharedCpuJobPoolPriorityAndIsolation()
{
  // 1. Strict priority ordering across lanes on a 1-worker shared pool:
  // Relight (0) must run before MeshBuild (2), which must run before
  // ChunkGeneration (3), even when enqueued in reverse order while blocked.
  {
    auto shared = std::make_shared<cutum::USharedCpuJobPool>(1);
    cutum::UJobThreadPool relightLane(shared, cutum::JobPriority::Relight, 1,
                                      "Relight");
    cutum::UJobThreadPool meshLane(shared, cutum::JobPriority::MeshBuild, 1,
                                   "MeshBuild");
    cutum::UJobThreadPool genLane(shared, cutum::JobPriority::ChunkGeneration,
                                  1, "ChunkGen");

    std::promise<void> gateEntered;
    std::promise<void> gateRelease;
    auto releaseFuture = gateRelease.get_future().share();
    relightLane.Enqueue(
        [&]()
        {
          gateEntered.set_value();
          releaseFuture.wait();
        });
    Expect(gateEntered.get_future().wait_for(std::chrono::seconds(5)) ==
               std::future_status::ready,
           "shared pool worker parked on gate");

    std::mutex orderMutex;
    std::vector<int> order;
    const auto record = [&](int id)
    {
      std::lock_guard<std::mutex> lock(orderMutex);
      order.push_back(id);
    };

    genLane.Enqueue([&]() { record(3); });
    meshLane.Enqueue([&]() { record(2); });
    relightLane.Enqueue([&]() { record(0); });

    // InspectPendingJobs on each lane sees ONLY that lane's jobs.
    std::size_t genSeen = 0;
    genLane.InspectPendingJobs([&](const auto &) { ++genSeen; },
                               [](auto, auto) {});
    Expect(genSeen == 1, "gen lane inspects only its own queued jobs");

    gateRelease.set_value();
    Expect(relightLane.WaitIdleFor(std::chrono::seconds(5)) &&
               meshLane.WaitIdleFor(std::chrono::seconds(5)) &&
               genLane.WaitIdleFor(std::chrono::seconds(5)),
           "all priority lanes drained");
    Expect(order == std::vector<int>({0, 2, 3}),
           "shared pool executes Relight before MeshBuild before ChunkGen");
  }

  // 2. Per-lane concurrency cap prevents ChunkGen from starving Relight.
  {
    auto shared = std::make_shared<cutum::USharedCpuJobPool>(4);
    cutum::UJobThreadPool genLane(shared, cutum::JobPriority::ChunkGeneration,
                                  2, "ChunkGen");
    cutum::UJobThreadPool relightLane(shared, cutum::JobPriority::Relight, 2,
                                      "Relight");
    Expect(genLane.GetWorkerCount() == 2 && relightLane.GetWorkerCount() == 2,
           "lane logical worker counts reflect configured caps");

    std::atomic<int> genParked{0};
    std::promise<void> releaseGen;
    auto genFuture = releaseGen.get_future().share();
    for (int i = 0; i < 6; ++i)
    {
      genLane.Enqueue(
          [&]()
          {
            genParked.fetch_add(1, std::memory_order_relaxed);
            genFuture.wait();
          });
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (genParked.load(std::memory_order_relaxed) < 2 &&
           std::chrono::steady_clock::now() < deadline)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(genParked.load() == 2 && genLane.GetActiveJobCount() == 2 &&
               genLane.GetPendingJobCount() == 4,
           "ChunkGen lane enforces MaxConcurrentJobs == 2");

    // Relight still executes immediately on the remaining 2 shared OS threads!
    std::atomic<int> relightDone{0};
    for (int i = 0; i < 4; ++i)
    {
      relightLane.Enqueue([&]()
                          { relightDone.fetch_add(1, std::memory_order_relaxed); });
    }
    Expect(relightLane.WaitIdleFor(std::chrono::seconds(5)) &&
               relightDone.load() == 4,
           "Relight runs immediately while ChunkGen is saturated");

    // Cancelling genLane pending jobs only affects genLane.
    genLane.CancelPendingJobs();
    Expect(genLane.GetPendingJobCount() == 0, "genLane pending cancelled");
    releaseGen.set_value();
    Expect(genLane.WaitIdleFor(std::chrono::seconds(5)),
           "genLane drains cleanly after release");
  }

  // 3. Multi-lane concurrent stress across 4 priority lanes on 4 shared OS
  // threads.
  {
    auto shared = std::make_shared<cutum::USharedCpuJobPool>(4);
    cutum::UJobThreadPool relight(shared, cutum::JobPriority::Relight, 3,
                                  "Relight");
    cutum::UJobThreadPool capture(shared, cutum::JobPriority::MeshCapture, 1,
                                  "MeshCapture");
    cutum::UJobThreadPool mesh(shared, cutum::JobPriority::MeshBuild, 4,
                               "MeshBuild");
    cutum::UJobThreadPool gen(shared, cutum::JobPriority::ChunkGeneration, 2,
                              "ChunkGeneration");

    std::atomic<uint64_t> ran{0};
    std::atomic<uint64_t> accepted{0};
    std::atomic<uint64_t> cancelled{0};
    auto runLane = [&](cutum::UJobThreadPool &lane, uint64_t baseTag)
    {
      for (uint64_t i = 0; i < 400; ++i)
      {
        if (lane.TryEnqueue(
                [&]() { ran.fetch_add(1, std::memory_order_relaxed); },
                baseTag + i))
        {
          accepted.fetch_add(1, std::memory_order_relaxed);
        }
        if ((i % 40) == 0)
        {
          cancelled.fetch_add(
              lane.CancelPendingJobsIf(
                  [](uint64_t tag) { return (tag % 5) == 0; }),
              std::memory_order_relaxed);
        }
      }
    };
    std::thread t1(runLane, std::ref(relight), 1000);
    std::thread t2(runLane, std::ref(capture), 2000);
    std::thread t3(runLane, std::ref(mesh), 3000);
    std::thread t4(runLane, std::ref(gen), 4000);
    t1.join();
    t2.join();
    t3.join();
    t4.join();

    Expect(relight.WaitIdleFor(std::chrono::seconds(10)) &&
               capture.WaitIdleFor(std::chrono::seconds(10)) &&
               mesh.WaitIdleFor(std::chrono::seconds(10)) &&
               gen.WaitIdleFor(std::chrono::seconds(10)),
           "multi-lane stress drained all lanes");
    Expect(ran.load() + cancelled.load() == accepted.load(),
           "multi-lane stress exact job accounting");
  }
}

} // namespace

int main()
{
  StressJobThreadPoolConcurrency();
  StressPipelineAdmissionConcurrency();
  VerifyRankedDrainScratchReuseAndConcurrency();
  VerifySharedCpuJobPoolPriorityAndIsolation();
  std::cout << kTestName << " OK\n";
  return 0;
}
