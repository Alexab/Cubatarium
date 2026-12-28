#include "World/Math/BlockTypes.h"
#include "World/Mesh/Contracts/MeshCaptureToken.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Core/BlockWorld.h"
#include <chrono>
#include <future>
#include <glm/glm.hpp>
#include <iostream>
#include <string_view>

namespace cutum
{
struct MeshCaptureWorkerTestAccess
{
  static UJobThreadPool &Pool(UMeshCaptureWorker &worker) { return *worker.Pool; }
};
}

namespace
{
using namespace std::chrono_literals;
using namespace cutum;

bool Expect(bool condition, const char *message)
{
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

class WorkerGate
{
public:
  explicit WorkerGate(UMeshCaptureWorker &worker)
      : pool(MeshCaptureWorkerTestAccess::Pool(worker))
  {
    auto resume = release.get_future().share();
    pool.Enqueue([this, resume] {
      entered.set_value();
      resume.wait();
    });
    if (entered.get_future().wait_for(5s) != std::future_status::ready)
      std::abort();
  }
  ~WorkerGate() { Open(); }
  void Open()
  {
    if (opened)
      return;
    opened = true;
    release.set_value();
    if (!pool.WaitIdleFor(5s))
      std::abort();
  }

private:
  UJobThreadPool &pool;
  std::promise<void> entered;
  std::promise<void> release;
  bool opened{false};
};

WorkToken WorkAt(glm::ivec3 coord, uint64_t id = 1)
{
  WorkToken token;
  token.world_epoch = 1;
  token.coord = coord;
  token.domain = WorkDomain::MeshCapture;
  token.generation = id;
  return token;
}

bool ProveOriginalAdmissionGap()
{
  const glm::ivec3 coord(0);
  UBlockWorld world;
  world.GetChunkManager().EnsureChunk(coord);
  DependencyStamp deps;
  deps.content_revision = 1;
  for (size_t prefix = 0; prefix < 12; ++prefix)
  {
    UMeshCaptureWorker worker(1);
    WorkerGate gate(worker);
    auto band = world.ReadChunkBandForCapture(coord, {1, 1, 1});
    if (!Expect(band.has_value(), "original admission captures a real section"))
      return false;
    bool threw = false;
    {
      observation::Scope allocate(prefix);
      try
      {
        worker.Enqueue(std::move(*band), WorkAt(coord), deps);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
    }
    gate.Open();
    if (threw && worker.IsInFlight(coord))
    {
      if (!Expect(worker.DrainCompleted(8).empty() && worker.GetInFlightCount() == 1,
                  "original admission leaves an inflight entry with no executable job"))
        return false;
      std::cout << "capture_worker_original threw=1 phantom_inflight=1 delivered=0 prefix=" << prefix << '\n';
      return true;
    }
  }
  return Expect(false, "original allocation sweep must reproduce orphaned admission");
}

std::unique_ptr<UPipelineCreditGuard> ReserveSnapshot()
{
  const bool acquired = UPipelineAdmission::Get().TryAcquireSnapshotBytes(kEstimatedChunkSnapshotBytes);
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot, kEstimatedChunkSnapshotBytes, acquired);
  if (!acquired)
    std::abort();
  return std::make_unique<UPipelineCreditGuard>(std::move(credit));
}

bool ValidateAdmissionPrefix(UBlockWorld &world, size_t prefix, size_t &attempts)
{
  const glm::ivec3 coord(0);
  UMeshCaptureWorker worker(1);
  WorkerGate gate(worker);
  DependencyStamp deps;
  deps.content_revision = 1;
  auto band = world.ReadChunkBandForCapture(coord, {1, 1, 9});
  auto credit = ReserveSnapshot();
  bool accepted = false;
  observation::Counts counts;
  {
    observation::Scope allocate(prefix);
    accepted = worker.Enqueue(std::move(*band), WorkAt(coord, 9), deps, std::move(credit));
    counts = observation::Snapshot();
  }
  const bool fail = prefix != SIZE_MAX;
  auto &admission = UPipelineAdmission::Get();
  if (!Expect(accepted != fail && (counts.refusals > 0) == fail &&
                  worker.HasCapture(coord) != fail && worker.IsInFlight(coord) != fail &&
                  admission.SnapshotPendingBytes() == (fail ? 0 : kEstimatedChunkSnapshotBytes),
              "fresh queue admission retains exactly one packet and credit on success"))
    return false;
  if (fail)
  {
    band = world.ReadChunkBandForCapture(coord, {1, 1, 9});
    if (!Expect(worker.Enqueue(std::move(*band), WorkAt(coord, 9), deps, ReserveSnapshot()),
                "the identical capture has no phantom inflight owner on retry"))
      return false;
  }
  gate.Open();
  const auto delivered = worker.DrainCompleted(8);
  const bool ok = Expect(delivered.size() == 1 && delivered.front().token.generation == 9 &&
                             delivered.front().snapshot.coord == coord && delivered.front().credit &&
                             delivered.front().credit->Held() && !worker.HasCapture(coord),
                         "the worker emits the exact capture and transfers the original byte credit");
  if (!fail)
  {
    attempts = counts.attempts;
    std::cout << "capture_worker_admission prefixes=" << attempts << " peak=" << counts.peak << '\n';
  }
  return ok;
}

bool ValidateDeliveryAndCancellation(UBlockWorld &world)
{
  UMeshCaptureWorker worker(1);
  WorkerGate gate(worker);
  const glm::ivec3 first(0), second(1, 0, 0);
  auto &admission = UPipelineAdmission::Get();
  auto &pool = MeshCaptureWorkerTestAccess::Pool(worker);
  pool.SetMaxPendingJobCount(1);
  DependencyStamp deps;
  deps.content_revision = 1;
  const auto submit = [&](glm::ivec3 coord, uint64_t tag) {
    auto band = world.ReadChunkBandForCapture(coord, {1, 1, tag});
    return band && worker.Enqueue(std::move(*band), WorkAt(coord, tag), deps, ReserveSnapshot());
  };
  if (!Expect(submit(first, 5) && !submit(second, 6) && !worker.HasCapture(second) &&
                  admission.SnapshotPendingBytes() == kEstimatedChunkSnapshotBytes,
              "a full execution queue leaves the accepted peer intact"))
    return false;
  worker.CancelCoord(first);
  if (!Expect(!worker.HasCapture(first) && pool.GetPendingJobCount() == 0 &&
                  admission.SnapshotPendingBytes() == 0 && submit(second, 7),
              "coordinate cancellation frees its queue slot and credit immediately"))
    return false;
  {
    observation::Scope allocate(0);
    gate.Open();
    if (!Expect(observation::Snapshot().attempts == 0,
                "worker completion performs no allocation after admission"))
      return false;
  }
  if (!Expect(!worker.IsInFlight(second) && worker.HasCapture(second) &&
                  !submit(second, 8) && admission.SnapshotPendingBytes() == kEstimatedChunkSnapshotBytes,
              "the ready packet coalesces a duplicate until delivery"))
    return false;
  bool refused = false;
  {
    observation::Scope allocate(0);
    try
    {
      (void)worker.DrainCompleted(8);
    }
    catch (const std::bad_alloc &)
    {
      refused = true;
    }
  }
  if (!Expect(refused && worker.DrainCompleted(-1).empty() && worker.HasCapture(second) &&
                  admission.SnapshotPendingBytes() == kEstimatedChunkSnapshotBytes,
              "output-vector refusal and a negative limit preserve the ready packet"))
    return false;
  const auto generation = worker.Generation();
  worker.CancelPending();
  if (!Expect(worker.Generation() == generation + 1 && worker.DrainCompleted(8).empty() &&
                  !worker.HasCapture(second) && admission.SnapshotPendingBytes() == 0,
              "generation cancellation retires a ready packet and its byte credit"))
    return false;
  std::cout << "capture_worker_delivery completion_allocations=0 pool_refusal=1 cancel_queued=1 cancel_ready=1\n";
  return true;
}

bool ValidateOutstandingLimit(UBlockWorld &world)
{
  UMeshCaptureWorker worker(1);
  WorkerGate gate(worker);
  auto &admission = UPipelineAdmission::Get();
  const auto limit = UMeshCaptureWorker::kMaxOutstanding;
  DependencyStamp deps;
  deps.content_revision = 1;
  const auto coord = [](size_t index) { return glm::ivec3(static_cast<int>(index), 0, 0); };
  const auto submit = [&](size_t index) {
    auto band = world.ReadChunkBandForCapture(coord(index), {1, 1, index + 1});
    return band && worker.Enqueue(std::move(*band), WorkAt(coord(index), index + 1), deps,
                                  ReserveSnapshot());
  };
  for (size_t i = 0; i <= limit; ++i)
    world.GetChunkManager().EnsureChunk(coord(i));
  for (size_t i = 0; i < limit; ++i)
    if (!Expect(submit(i), "worker accepts each distinct capture below the limit"))
      return false;
  if (!Expect(!submit(limit) && worker.GetInFlightCount() == static_cast<int>(limit) &&
                  admission.SnapshotPendingBytes() == limit * kEstimatedChunkSnapshotBytes,
              "the full pending set refuses a new packet without dropping an owner"))
    return false;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto full = worker.InspectDispatchStorage();
  if (!Expect(full && full->workers == 1 && full->active == 1 && full->pending == limit &&
              full->packets == limit && !full->ready && full->inlineSize && full->queueBytes,
              "each pending dispatch refers to its own retained packet")) return false;
  worker.CancelCoord(coord(1));
  const auto fewer = worker.InspectDispatchStorage();
  if (!Expect(fewer && fewer->pending == limit - 1 && fewer->packets == limit - 1 &&
              submit(1) && worker.InspectDispatchStorage().has_value(),
              "replacement at same coordinate uses fresh packet identity")) return false;
#endif
  gate.Open();
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto ready = worker.InspectDispatchStorage();
  if (!Expect(ready && ready->packets == limit && ready->ready == limit &&
              !ready->active && !ready->pending, "ready packets outlive dispatch")) return false;
#endif
  if (!Expect(worker.GetInFlightCount() == 0 && !submit(limit) &&
                  admission.SnapshotPendingBytes() == limit * kEstimatedChunkSnapshotBytes,
              "ready packets consume the same outstanding allowance"))
    return false;
  worker.CancelCoord(coord(0));
  if (!Expect(submit(limit), "retiring a ready packet frees one place for a new capture"))
    return false;
  worker.CancelPending();
  if (!Expect(admission.SnapshotPendingBytes() == 0 && worker.DrainCompleted(1).empty(),
              "cancelling a saturated cohort retires every reservation exactly once"))
    return false;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  {
    WorkerGate blocker(worker);
    auto &pool = MeshCaptureWorkerTestAccess::Pool(worker);
    pool.Enqueue([] {});
    if (!Expect(!worker.InspectDispatchStorage(), "foreign pending target rejected")) return false;
    worker.CancelPending();
    const auto retired = worker.InspectDispatchStorage();
    if (!Expect(retired && !retired->pending && !retired->ready && !retired->packets,
                "all queued owners retired")) return false;
  }
  std::cout << "dispatch pending=" << full->pending << " ready=" << ready->ready
            << " inline=" << full->inlineSize << " replacement=1 foreign_rejected=1 retired=1\n";
#endif
  std::cout << "capture_worker_outstanding limit=" << limit << " queued_and_ready=1 retry_after_cancel=1\n";
  return true;
}
} // namespace

int main(int argc, char **argv)
{
  using cutum::UMeshCaptureWorker;
  static_assert(UMeshCaptureWorker::kWorkerCaptureEnabled);
  if (argc == 2 && std::string_view(argv[1]) == "--baseline")
    return ProveOriginalAdmissionGap() ? 0 : 1;
  UBlockWorld world;
  world.GetChunkManager().EnsureChunk(glm::ivec3(0));
  world.GetChunkManager().EnsureChunk(glm::ivec3(1, 0, 0));
  size_t prefixes = 0;
  if (!ValidateAdmissionPrefix(world, SIZE_MAX, prefixes))
    return 1;
  for (size_t prefix = 0; prefix < prefixes; ++prefix)
    if (!ValidateAdmissionPrefix(world, prefix, prefixes))
      return 1;
  return ValidateDeliveryAndCancellation(world) && ValidateOutstandingLimit(world) ? 0 : 1;
}
