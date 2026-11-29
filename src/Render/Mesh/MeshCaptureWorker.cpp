#include "Render/Mesh/MeshCaptureWorker.h"

namespace cutum
{

UMeshCaptureWorker::UMeshCaptureWorker(std::size_t thread_count)
{
  Pool = std::make_unique<UJobThreadPool>(thread_count > 0 ? thread_count : 1);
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
    if (Pool->TryEnqueue([this, coord, id] {
          std::lock_guard<std::mutex> lock(Mutex);
          const auto owner = Captures_.find(coord);
          if (owner != Captures_.end() && owner->second.packet->job_id == id)
          {
            Ready_.push_back(coord);
            owner->second.ready = true;
          }
        }, id))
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
