#pragma once

#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "World/Streaming/WorkToken.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Jobs/PipelineAdmission.h"
#include <atomic>
#include <chrono>
#include <glm/glm.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{

/// TD-ARCH-046: optional async capture hop (M10 default = off).
/// Main ReadChunkBandForCapture → Commit directly; worker is passthrough only.
class UMeshCaptureWorker
{
public:
  /// M10: default path commits on main; enable only for integration tests.
#if defined(CUBATARIUM_CAPTURE_WORKER_FIXTURE)
  static constexpr bool kWorkerCaptureEnabled = true;
#else
  static constexpr bool kWorkerCaptureEnabled = false;
#endif

  explicit UMeshCaptureWorker(
      std::size_t thread_count = 1,
      std::shared_ptr<USharedCpuJobPool> shared_pool = nullptr);
  ~UMeshCaptureWorker();

  UMeshCaptureWorker(const UMeshCaptureWorker &) = delete;
  UMeshCaptureWorker &operator=(const UMeshCaptureWorker &) = delete;

  bool IsEnabled() const { return kWorkerCaptureEnabled; }
  template<class Inspector> void InspectJobPools(Inspector &out) const
  {if(Pool)out.Pool("capture",*Pool,1);}

  bool Enqueue(ChunkMeshSnapshot &&band, WorkToken token,
               const DependencyStamp &deps,
               std::unique_ptr<UPipelineCreditGuard> credit = {});

  struct CompletedCapture
  {
    WorkToken token{};
    DependencyStamp deps{};
    uint64_t source_revision{0};
    uint64_t world_epoch{0};
    uint64_t job_id{0};
    ChunkMeshSnapshot snapshot;
    std::unique_ptr<UPipelineCreditGuard> credit;
  };

  static constexpr size_t kMaxOutstanding = 64;
  struct DispatchStorage
  {
    size_t workers{}, pending{}, active{}, ready{}, packets{}, queueBytes{}, inlineSize{};
  };
  std::optional<DispatchStorage> InspectDispatchStorage() const;

  // The consumer does not reenter this worker. If it throws, the exact
  // completed packet stays at the head for the next delivery attempt.
  template <class Consumer>
  void ConsumeCompleted(int limit, Consumer &&consume)
  {
    std::lock_guard<std::mutex> lock(Mutex);
    while (limit > 0 && !Ready_.empty())
    {
      consume(*Captures_.find(Ready_.front())->second.packet);
      PopReady();
      --limit;
    }
  }
  std::vector<CompletedCapture> DrainCompleted(int max_per_frame);
  void PumpUntilIdle(std::chrono::milliseconds max_wait);
  bool HasCapture(glm::ivec3 coord) const;
  bool IsInFlight(glm::ivec3 coord) const;
  int GetInFlightCount() const;
  void CancelPending();
  void CancelCoord(glm::ivec3 coord);
  uint64_t Generation() const
  {
    return Generation_.load(std::memory_order_acquire);
  }

private:
  friend struct MeshCaptureWorkerTestAccess;
  struct Dispatch
  {
    UMeshCaptureWorker *owner;
    glm::ivec3 coord;
    uint64_t id;
    void operator()() const;
  };
  struct CaptureOwner
  {
    std::unique_ptr<CompletedCapture> packet;
    bool ready{false};
  };

  void Shutdown();
  void PopReady();

  mutable std::mutex Mutex;
  std::unordered_map<glm::ivec3, CaptureOwner, IVec3Hash> Captures_;
  std::vector<glm::ivec3> Ready_;
  uint64_t NextJobId_{1};
  std::atomic<uint64_t> Generation_{1};
  bool Accepting_{true};
  /// Pool last — destroyed first while callback state remains valid (M08).
  std::unique_ptr<UJobThreadPool> Pool;
};

} // namespace cutum
