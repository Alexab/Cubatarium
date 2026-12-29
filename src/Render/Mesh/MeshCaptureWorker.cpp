#include "Render/Mesh/MeshCaptureWorker.h"
#include "Core/Memory/CallbackStorageSource.h"

namespace cutum
{

UMeshCaptureWorker::UMeshCaptureWorker(
    std::size_t thread_count, std::shared_ptr<USharedCpuJobPool> shared_pool)
{
  const std::size_t cap = thread_count > 0 ? thread_count : 1;
  Pool = std::make_unique<UJobThreadPool>(
      std::move(shared_pool), JobPriority::MeshCapture, cap, "MeshCapture");
}

UMeshCaptureWorker::~UMeshCaptureWorker() { Shutdown(); }

void UMeshCaptureWorker::Shutdown()
{
  {
    std::lock_guard<std::mutex> lock(Mutex);
    Accepting_ = false;
  }
  CancelPending();
  Pool->WaitIdle();
}

bool UMeshCaptureWorker::Enqueue(ChunkMeshSnapshot &&band, WorkToken token,
                                 const DependencyStamp &deps,
                                 std::unique_ptr<UPipelineCreditGuard> credit)
try
{
  std::lock_guard<std::mutex> lock(Mutex);
  const auto coord = token.coord;
  if (!Accepting_ || Captures_.size() >= kMaxOutstanding || Captures_.count(coord))
    return false;

  // Reserve completion indexing before a job can be observed by the pool.
  Ready_.reserve(kMaxOutstanding);
  auto packet = std::make_unique<CompletedCapture>();
  const uint64_t id = NextJobId_++;
  packet->token = token;
  packet->deps = deps;
  packet->source_revision = deps.content_revision;
  packet->world_epoch = token.world_epoch;
  packet->job_id = id;
  packet->snapshot = std::move(band);
  packet->credit = std::move(credit);
  const auto slot = Captures_.try_emplace(coord, CaptureOwner{std::move(packet)}).first;
  try
  {
    if (Pool->TryEnqueue(Dispatch{this, coord, id}, id))
      return true;
  }
  catch (const std::bad_alloc &)
  {
    // Retire the staged packet and its credit below.
  }
  Captures_.erase(slot);
  return false;
}
catch (const std::bad_alloc &)
{
  return false;
}

void UMeshCaptureWorker::Dispatch::operator()() const
{
  std::lock_guard<std::mutex> lock(owner->Mutex);
  const auto entry = owner->Captures_.find(coord);
  if (entry != owner->Captures_.end() && entry->second.packet->job_id == id)
  {
    owner->Ready_.push_back(coord);
    entry->second.ready = true;
  }
}

std::optional<UMeshCaptureWorker::DispatchStorage> UMeshCaptureWorker::InspectDispatchStorage() const
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // The only production submission above moves inline from the deque into
  // the worker stack. Neither wrapper owns a second copy of the packet.
  static_assert(!std::_Is_large<std::_Func_impl_no_alloc<Dispatch, void>>);
  std::lock_guard<std::mutex> lock(Mutex);
  DispatchStorage out{};
  out.inlineSize = sizeof(Dispatch);
  out.ready = Ready_.size();
  out.packets = Captures_.size();
  if (out.packets > kMaxOutstanding || out.ready > out.packets) return std::nullopt;
  bool valid = true;
  Pool->InspectPendingJobs([&](const std::function<void()> &fn) {
    const auto cell = InspectKnownOwnerCallback<Dispatch>(fn, this, true);
    const auto *job = fn.target<Dispatch>();
    if (!cell.supported || cell.requests || !job) { valid = false; return; }
    const auto entry = Captures_.find(job->coord);
    if (entry == Captures_.end() || entry->second.ready ||
        entry->second.packet->job_id != job->id) valid = false;
  }, [&](JobThreadPoolSnapshot state, size_t bytes) {
    out.workers = state.workers;
    out.active = state.active;
    out.pending = state.pending;
    out.queueBytes = bytes;
  });
  // A cancelled or just published job can still occupy a worker.
  const size_t waiting = out.packets - out.ready;
  if (!valid || !out.workers || out.active > out.workers ||
      out.pending > waiting || waiting - out.pending > out.active) return std::nullopt;
  return out;
#else
  return std::nullopt;
#endif
}

void UMeshCaptureWorker::PumpUntilIdle(std::chrono::milliseconds max_wait)
{
  if (max_wait.count() > 0)
    (void)Pool->WaitIdleFor(max_wait);
}

void UMeshCaptureWorker::PopReady()
{
  Captures_.erase(Ready_.front());
  Ready_.erase(Ready_.begin());
}

std::vector<UMeshCaptureWorker::CompletedCapture>
UMeshCaptureWorker::DrainCompleted(int max_per_frame)
{
  std::vector<CompletedCapture> out;
  std::lock_guard<std::mutex> lock(Mutex);
  const int count = std::min(max_per_frame, static_cast<int>(Ready_.size()));
  if (count <= 0)
    return out;
  out.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
  {
    out.push_back(std::move(*Captures_.find(Ready_.front())->second.packet));
    PopReady();
  }
  return out;
}

bool UMeshCaptureWorker::HasCapture(glm::ivec3 coord) const
{
  std::lock_guard<std::mutex> lock(Mutex);
  return Captures_.count(coord) > 0;
}

bool UMeshCaptureWorker::IsInFlight(glm::ivec3 coord) const
{
  std::lock_guard<std::mutex> lock(Mutex);
  const auto it = Captures_.find(coord);
  return it != Captures_.end() && !it->second.ready;
}

int UMeshCaptureWorker::GetInFlightCount() const
{
  std::lock_guard<std::mutex> lock(Mutex);
  return static_cast<int>(Captures_.size() - Ready_.size());
}

void UMeshCaptureWorker::CancelPending()
{
  std::lock_guard<std::mutex> lock(Mutex);
  Generation_.fetch_add(1, std::memory_order_release);
  Pool->CancelPendingJobs();
  Captures_.clear();
  Ready_.clear();
}

void UMeshCaptureWorker::CancelCoord(glm::ivec3 coord)
{
  std::lock_guard<std::mutex> lock(Mutex);
  const auto it = Captures_.find(coord);
  if (it == Captures_.end())
    return;
  if (it->second.ready)
    Ready_.erase(std::find(Ready_.begin(), Ready_.end(), coord));
  else
  {
    const auto id = it->second.packet->job_id;
    Pool->CancelPendingJobsIf([id](uint64_t queued) { return queued == id; });
  }
  Captures_.erase(it);
}

} // namespace cutum
