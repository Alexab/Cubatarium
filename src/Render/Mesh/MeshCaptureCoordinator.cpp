#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "World/Mesh/Contracts/MeshCaptureToken.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include <algorithm>
#include <chrono>
#include <new>
#include <sstream>
#include <utility>
#include <vector>

namespace cutum
{
using namespace mesh_cache_detail;
void UChunkMeshCache::EnsureAsyncBuilder()
{
  if (!AsyncBuilder)
  {
    std::shared_ptr<USharedCpuJobPool> sharedPool =
        SharedPoolProvider ? SharedPoolProvider(SharedPoolProviderCtx)
                           : nullptr;
    AsyncBuilder = std::make_unique<UAsyncMeshBuilder>(0, std::move(sharedPool));
    AsyncBuilder->SetRenderDemandStore(RenderDemandStore);
  }
  if (AsyncBuilder && MesherBackend)
  {
    AsyncBuilder->SetMesher(MesherBackend);
  }
}

void UChunkMeshCache::EnsureCaptureWorker()
{
  if (!CaptureWorker)
  {
    std::shared_ptr<USharedCpuJobPool> sharedPool =
        SharedPoolProvider ? SharedPoolProvider(SharedPoolProviderCtx)
                           : nullptr;
    CaptureWorker =
        std::make_unique<UMeshCaptureWorker>(1, std::move(sharedPool));
  }
}

WorkToken UChunkMeshCache::MakeCaptureWorkToken(glm::ivec3 coord) const
{
  WorkToken token;
  token.world_epoch = CaptureStore.WorldEpoch();
  token.coord = coord;
  token.domain = WorkDomain::MeshCapture;
  token.generation = NextCaptureId_.fetch_add(1, std::memory_order_relaxed);
  return token;
}

UChunkMeshCache::SnapshotAcquireDeferReason UChunkMeshCache::SubmitWorkerCapture(
    const UBlockWorld &world, const UBlockRegistry *registry, glm::ivec3 coord,
    uint64_t source_revision)
{
  if (PendingCaptureSet_.count(coord) || PendingCaptureReady_.count(coord) ||
      PendingCaptureSet_.size() + PendingCaptureReady_.size() >= kMaxPendingCaptureSet)
    return SnapshotAcquireDeferReason::RefreshCountBudget;
  EnsureCaptureWorker();
  if (CaptureWorker->GetInFlightCount() >= kWorkerInflightCap)
    return SnapshotAcquireDeferReason::RefreshCountBudget;
  if (!CaptureStore.TryAcquireSnapshotCredit())
    return SnapshotAcquireDeferReason::PipelineBytes;
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot, kEstimatedChunkSnapshotBytes, true);

  WorkToken work = MakeCaptureWorkToken(coord);
  work.chunk_incarnation = ChunkIncarnationAtBridge(world, coord);
  const MeshCaptureToken token{work.world_epoch, source_revision, work.generation,
                               CaptureStore.LightInputsPolicy(),
                               CaptureStore.CapturePolicyGeneration()};
  auto band = world.ReadChunkBandForCapture(coord, token, CaptureStore.GetNeighborDrawableFn(),
                                           CaptureStore.GetNeighborDrawableCtx());
  if (!band)
    return SnapshotAcquireDeferReason::MissingCaptureBand;
  DependencyStamp deps;
  deps.content_revision = source_revision;
  deps.mesh_light_inputs = token.light_inputs;
  deps.capture_policy_generation = token.capture_policy_generation;
  if (registry != nullptr)
    deps = BuildCaptureDependencyStampBridge(world, coord, source_revision, *registry,
                                          token.light_inputs, token.capture_policy_generation);

  auto owned = std::make_unique<UPipelineCreditGuard>(std::move(credit));
  const auto pending = PendingCaptureSet_.try_emplace(
      coord, PendingCaptureEntry{source_revision, 0, work.generation}).first;
  if (!CaptureWorker->Enqueue(std::move(*band), work, deps, std::move(owned)))
  {
    PendingCaptureSet_.erase(pending);
    return SnapshotAcquireDeferReason::AllocationRefused;
  }
  return SnapshotAcquireDeferReason::None;
}

void UChunkMeshCache::CommitCompletedCapture(
    const UBlockWorld &world, const UBlockRegistry *registry,
    UMeshCaptureWorker::CompletedCapture &done)
{
  const glm::ivec3 coord = done.token.coord;
  const auto pending = PendingCaptureSet_.find(coord);
  if (pending == PendingCaptureSet_.end() || pending->second.capture_id != done.token.generation)
    return;
  const bool current = done.world_epoch == CaptureStore.WorldEpoch() &&
      done.token.chunk_incarnation != 0 &&
      done.token.chunk_incarnation == ChunkIncarnationAtBridge(world, coord) &&
      done.source_revision == pending->second.source_revision &&
      done.source_revision == MeshRevisions.Current(coord) &&
      done.snapshot.InputsStillValid(world) &&
      (registry == nullptr || IsCaptureDependencyStillValidBridge(
          done.deps, BuildCaptureDependencyStampBridge(world, coord, done.source_revision, *registry,
              CaptureStore.LightInputsPolicy(), CaptureStore.CapturePolicyGeneration())));
  if (!current)
  {
    PendingCaptureSet_.erase(pending);
    return;
  }

  const auto [ready, inserted] = PendingCaptureReady_.try_emplace(coord, done.source_revision);
  try
  {
    if (!CaptureStore.TryCommitRetaining(coord, done.source_revision, done.world_epoch,
                                        done.snapshot, &done.deps, done.credit))
    {
      if (inserted)
        PendingCaptureReady_.erase(ready);
      PendingCaptureSet_.erase(pending);
      return;
    }
  }
  catch (const std::bad_alloc &)
  {
    if (inserted)
      PendingCaptureReady_.erase(ready);
    throw;
  }
  ready->second = done.source_revision;
  PendingCaptureSet_.erase(pending);
  ++LastMeshScheduleRetryAfterCaptureN_;
}

bool UChunkMeshCache::CaptureAndCommitOnMain(
    const UBlockWorld &world, const UBlockRegistry *registry, glm::ivec3 coord,
    uint64_t source_revision, SnapshotAcquireDeferReason *defer_reason)
{
  if (defer_reason)
  {
    *defer_reason = SnapshotAcquireDeferReason::None;
  }
  const auto deferred = [&](SnapshotAcquireDeferReason reason)
  {
    if (defer_reason)
    {
      *defer_reason = reason;
    }
    return false;
  };
  // Q7: same reserve-before-allocate as CaptureAndStore — never allocate band
  // when snapshot credits are exhausted.
  if (!CaptureStore.TryAcquireSnapshotCredit())
  {
    return deferred(SnapshotAcquireDeferReason::PipelineBytes);
  }
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot,
                              kEstimatedChunkSnapshotBytes, true);

  WorkToken work_token = MakeCaptureWorkToken(coord);
  work_token.chunk_incarnation = ChunkIncarnationAtBridge(world, coord);
  const MeshCaptureToken token{
      work_token.world_epoch, source_revision, work_token.generation,
      CaptureStore.LightInputsPolicy(), CaptureStore.CapturePolicyGeneration()};
  const auto band_read_t0 = std::chrono::steady_clock::now();
  auto band = world.ReadChunkBandForCapture(
      coord, token, CaptureStore.GetNeighborDrawableFn(),
      CaptureStore.GetNeighborDrawableCtx());
  LogSlowMeshCaptureStage("read_chunk_band", coord, band_read_t0);
  if (!band)
  {
    return deferred(SnapshotAcquireDeferReason::MissingCaptureBand);
  }
  DependencyStamp deps;
  deps.mesh_light_inputs = CaptureStore.LightInputsPolicy();
  deps.capture_policy_generation = CaptureStore.CapturePolicyGeneration();
  deps.content_revision = source_revision;
  if (registry != nullptr)
  {
    const auto dependency_check_t0 = std::chrono::steady_clock::now();
    deps = BuildCaptureDependencyStampBridge(
        world, coord, source_revision, *registry,
        CaptureStore.LightInputsPolicy(),
        CaptureStore.CapturePolicyGeneration());
    const DependencyStamp current = BuildCaptureDependencyStampBridge(
        world, coord, source_revision, *registry,
        CaptureStore.LightInputsPolicy(),
        CaptureStore.CapturePolicyGeneration());
    if (!IsCaptureDependencyStillValidBridge(deps, current))
    {
      if (!HasDrawableGreedyMesh(coord) && !Dirty.Contains(coord))
      {
        Dirty.MarkDirtyPriority(coord);
      }
      LogSlowMeshCaptureStage("dependency_stamp_validation", coord,
                              dependency_check_t0);
      return deferred(SnapshotAcquireDeferReason::DependencyChanged);
    }
    LogSlowMeshCaptureStage("dependency_stamp_validation", coord,
                            dependency_check_t0);
  }
  // Audit R12: move credit into Store entry (lifetime until eviction).
  auto owned = std::make_unique<UPipelineCreditGuard>(std::move(credit));
  const auto store_commit_t0 = std::chrono::steady_clock::now();
  if (!CaptureStore.TryCommit(coord, source_revision, work_token.world_epoch,
                              std::move(*band), &deps, std::move(owned)))
  {
    LogSlowMeshCaptureStage("store_commit", coord, store_commit_t0);
    return deferred(SnapshotAcquireDeferReason::StoreCommitRejected);
  }
  LogSlowMeshCaptureStage("store_commit", coord, store_commit_t0);
  return true;
}

void UChunkMeshCache::DrainCaptureWorkerCommits(const UBlockWorld &world,
                                                const UBlockRegistry *registry,
                                                int max_per_frame)
{
  if (!CaptureWorker || !WorkerCaptureEnabled_)
  {
    return;
  }
  if (max_per_frame <= 0)
  {
    return;
  }
  // Q8: soft shared deadline — capture commit is not FirstMesh floor work.
  if (UFrameDeadline::ShouldDeferProducer(/*critical_progress=*/false))
  {
    return;
  }
  try
  {
    CaptureWorker->ConsumeCompleted(max_per_frame, [&](auto &done) {
      CommitCompletedCapture(world, registry, done);
    });
  }
  catch (const std::bad_alloc &)
  {
    // The worker retains the packet and its byte reservation for the next drain.
  }
  LastMeshWorkerInflightN_ = CaptureWorker->GetInFlightCount();
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
}

bool UChunkMeshCache::IsWorkerCaptureSaturated() const
{
  if (!CaptureWorker || !WorkerCaptureEnabled_)
  {
    return false;
  }
  return CaptureWorker->GetInFlightCount() >= kWorkerInflightCap ||
         PendingCaptureSet_.size() + PendingCaptureReady_.size() >=
             (kMaxPendingCaptureSet * 3) / 4;
}

int UChunkMeshCache::GetPendingCaptureCount() const
{
  return static_cast<int>(PendingCaptureSet_.size());
}

bool UChunkMeshCache::HasPendingCaptureWork(glm::ivec3 chunk_coord) const
{
  return PendingCaptureSet_.count(chunk_coord) > 0 ||
         PendingCaptureReady_.count(chunk_coord) > 0;
}

void UChunkMeshCache::AgePendingCaptureEntries()
{
  LastMeshPendingCaptureStaleN_ = 0;
  LastMeshPendingCaptureMaxAge_ = 0;
  for (auto it = PendingCaptureSet_.begin(); it != PendingCaptureSet_.end();)
  {
    ++it->second.age_frames;
    LastMeshPendingCaptureMaxAge_ =
        std::max(LastMeshPendingCaptureMaxAge_, it->second.age_frames);
    int horiz = 999;
    if (MeshFocusValid)
    {
      horiz = std::max(std::abs(it->first.x - MeshFocusGroundChunk.x),
                       std::abs(it->first.z - MeshFocusGroundChunk.z));
    }
    if (it->second.age_frames > kPendingCaptureStaleFrames &&
        horiz > MeshFocusRadiusChunks + 2)
    {
      if (CaptureWorker)
        CaptureWorker->CancelCoord(it->first);
      PendingCaptureReady_.erase(it->first);
      ++LastMeshPendingCaptureStaleN_;
      it = PendingCaptureSet_.erase(it);
    }
    else
    {
      ++it;
    }
  }
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
}

uint8_t
UChunkMeshCache::ComputeNeighborShellFaceMask(glm::ivec3 coord,
                                              glm::ivec3 neighbor_coord) const
{
  const glm::ivec3 delta = neighbor_coord - coord;
  if (delta.y != 0)
  {
    return 0;
  }
  if (delta.x == 1 && delta.z == 0)
  {
    return 1u << 1;
  }
  if (delta.x == -1 && delta.z == 0)
  {
    return 1u << 0;
  }
  if (delta.z == 1 && delta.x == 0)
  {
    return 1u << 5;
  }
  if (delta.z == -1 && delta.x == 0)
  {
    return 1u << 4;
  }
  return 0;
}

UChunkMeshCache::SnapshotAcquireResult
UChunkMeshCache::TryAcquireSnapshotForSchedule(const UBlockWorld &world,
                                               UBlockRegistry &registry,
                                               glm::ivec3 coord,
                                               uint64_t source_revision)
try
{
  SnapshotAcquireResult out;
  const auto store_lookup_t0 = std::chrono::steady_clock::now();
  auto cached = CaptureStore.TryGet(world, coord, source_revision);
  LogSlowMeshCaptureStage("store_lookup", coord, store_lookup_t0);
  if (cached)
  {
    ++LastMeshCaptureStoreHitN;
    if (!Dirty.IsFirstMesh(coord) && HasDrawableGreedyMesh(coord))
    {
      uint8_t face_mask = 0;
      for (const glm::ivec3 &dirty_coord : Dirty.Pending())
      {
        if (dirty_coord == coord)
        {
          continue;
        }
        face_mask |= ComputeNeighborShellFaceMask(coord, dirty_coord);
      }
      if (face_mask != 0)
      {
        if (auto refreshed = CaptureStore.RefreshIncrementalShell(
                world, coord, source_revision, face_mask))
        {
          if (!refreshed->inputStampsValid)
          {
            out.kind = SnapshotAcquireKind::Deferred;
            out.deferReason = SnapshotAcquireDeferReason::DependencyChanged;
            return out;
          }
          // A29 U3: shell residual publish shares ArtifactManifest gate.
          {
            const PublicationValidation xv = ValidateCrossOrShellPublication(
                refreshed->sourceRevision,
                refreshed->inputStampsValid ? refreshed->sourceRevision : 0ull,
                refreshed->inputStampsValid, source_revision,
                refreshed->inputStampsValid ? refreshed->sourceRevision : 0ull);
            if (xv != PublicationValidation::Ok)
            {
              out.kind = SnapshotAcquireKind::Deferred;
              out.deferReason = SnapshotAcquireDeferReason::PublicationRejected;
              return out;
            }
          }
          out.kind = SnapshotAcquireKind::Ready;
          out.snapshot = std::move(*refreshed);
          return out;
        }
        out.deferReason = SnapshotAcquireDeferReason::DependencyChanged;
        return out;
      }
    }
    out.kind = SnapshotAcquireKind::Ready;
    out.snapshot = std::move(*cached);
    return out;
  }
  if (WorkerCaptureEnabled_)
  {
    if (PendingCaptureSet_.count(coord))
    {
      DrainCaptureWorkerCommits(world, &registry);
      if (auto hit = CaptureStore.TryGet(world, coord, source_revision))
      {
        ++LastMeshCaptureStoreHitN;
        out.kind = SnapshotAcquireKind::Ready;
        out.snapshot = std::move(*hit);
        PendingCaptureReady_.erase(coord);
        return out;
      }
      if (PendingCaptureSet_.count(coord))
      {
        out.kind = SnapshotAcquireKind::PendingCapture;
        return out;
      }
    }
    // A ready marker may have outlived its store entry or source revision.
    PendingCaptureReady_.erase(coord);
    const auto reason = SubmitWorkerCapture(world, &registry, coord, source_revision);
    if (reason == SnapshotAcquireDeferReason::None)
      out.kind = SnapshotAcquireKind::PendingCapture;
    else
      out.deferReason = reason;
    return out;
  }
  // A42b: LightRepair remesh has an independent reserve; a focus FirstMesh miss
  // may also own one reserved count slot for this scheduling tick.
  // SoftDeferAllowsLightRepairRemesh: drawable + LightRepair / FD / StaleVL.
  const bool is_light_repair =
      Dirty.IsPriorityRemesh(coord) ||
      (IsLightRepairRemesh && IsLightRepairRemesh(coord));
  const bool light_repair_remesh = AllowsLightRepairCaptureReserveBridge(
      HasDrawableGreedyMesh(coord), is_light_repair,
      ChunkHasFullyDarkFace(coord), ChunkHasStaleDarkFaces(coord, world));
  if (Dirty.IsFirstMesh(coord) && FirstMeshCaptureReserveLeft > 0)
  {
    --FirstMeshCaptureReserveLeft;
  }
  else if (CaptureRefreshBudgetLeft > 0)
  {
    --CaptureRefreshBudgetLeft;
  }
  else if (light_repair_remesh && LightRepairCaptureReserveLeft > 0)
  {
    --LightRepairCaptureReserveLeft;
  }
  else
  {
    out.kind = SnapshotAcquireKind::Deferred;
    out.deferReason = SnapshotAcquireDeferReason::RefreshCountBudget;
    return out;
  }
  SnapshotAcquireDeferReason defer_reason = SnapshotAcquireDeferReason::None;
  const auto main_capture_t0 = std::chrono::steady_clock::now();
  if (CaptureAndCommitOnMain(world, &registry, coord, source_revision,
                             &defer_reason))
  {
    LogSlowMeshCaptureStage("main_capture_total", coord, main_capture_t0);
    const auto committed_lookup_t0 = std::chrono::steady_clock::now();
    auto committed = CaptureStore.TryGet(world, coord, source_revision);
    LogSlowMeshCaptureStage("committed_store_lookup", coord,
                            committed_lookup_t0);
    if (committed)
    {
      out.kind = SnapshotAcquireKind::Ready;
      out.snapshot = std::move(*committed);
      return out;
    }
    defer_reason = SnapshotAcquireDeferReason::DependencyChanged;
  }
  else
  {
    LogSlowMeshCaptureStage("main_capture_total", coord, main_capture_t0);
  }
  out.kind = SnapshotAcquireKind::Deferred;
  out.deferReason = defer_reason;
  return out;
}
catch (const std::bad_alloc &)
{
  // The scheduler still owns the request. The temporary capture credit
  // unwinds with the attempted snapshot, and a later tick can retry.
  return {SnapshotAcquireKind::Deferred, SnapshotAcquireDeferReason::AllocationRefused, {}};
}

int UChunkMeshCache::ComputeCaptureRetryBudget(int max_schedule_per_frame,
                                               int scheduled_ok) const
{
  const int ready_n = static_cast<int>(PendingCaptureReady_.size());
  if (ready_n <= 0)
  {
    return 0;
  }
  const int deficit = std::max(0, ready_n - std::max(0, scheduled_ok));
  const int budget = std::max(max_schedule_per_frame, deficit);
  return std::min(ready_n, budget);
}

bool UChunkMeshCache::ShouldDeferNewCaptureEnqueue(int first_mesh_cap) const
{
  if (first_mesh_cap <= 0)
  {
    return false;
  }
  return static_cast<int>(PendingCaptureReady_.size()) > first_mesh_cap;
}

int UChunkMeshCache::RetryPendingCaptures(UBlockWorld &world,
                                          UBlockRegistry &registry,
                                          int max_per_frame, int &scheduled)
{
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return 0;
  }
  DrainCaptureWorkerCommits(world, &registry);
  if (PendingCaptureReady_.empty() || max_per_frame <= 0)
  {
    return 0;
  }
  std::vector<std::pair<glm::ivec3, uint64_t>> pending;
  try
  {
    pending.reserve(PendingCaptureReady_.size());
    for (const auto &entry : PendingCaptureReady_)
      pending.emplace_back(entry.first, entry.second);
  }
  catch (const std::bad_alloc &)
  {
    return 0;
  }
  if (MeshFocusValid)
  {
    std::sort(pending.begin(), pending.end(),
              [this](const auto &a, const auto &b)
              {
                const int ha =
                    MeshScheduleBudget::Horizontal(a.first, MeshFocusGroundChunk);
                const int hb =
                    MeshScheduleBudget::Horizontal(b.first, MeshFocusGroundChunk);
                return ha < hb;
              });
  }
  int retried = 0;
  for (const auto &[coord, capture_revision] : pending)
  {
    if (retried >= max_per_frame)
    {
      break;
    }
    if (AsyncBuilder->IsInFlight(coord) || ScheduledThisFrame_.count(coord) > 0)
    {
      continue;
    }
    std::optional<ChunkMeshSnapshot> hit;
    try
    {
      hit = CaptureStore.TryGet(world, coord, capture_revision);
      if (!hit || (!Dirty.Contains(coord) && HasDrawableGreedyMesh(coord)))
      {
        PendingCaptureReady_.erase(coord);
        continue;
      }
      if (!Dirty.Contains(coord))
        Dirty.MarkDirtyPriority(coord);
    }
    catch (const std::bad_alloc &)
    {
      // The ready entry remains available to the next scheduling tick.
      break;
    }
    const auto snap_t0 = std::chrono::high_resolution_clock::now();
    ChunkMeshSnapshot snapshot = std::move(*hit);
    LastMeshSnapshotMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - snap_t0)
            .count();
    const bool force_cpu = CpuMeshRecovery.count(snapshot.coord) != 0;
    if (TryScheduleCpuMesh(std::move(snapshot), registry, force_cpu) != MeshEnqueueResult::Accepted)
    {
      continue; // Keep Dirty and PendingCaptureReady for retry.
    }
    Dirty.Erase(coord);
    PendingCaptureReady_.erase(coord);
    ++scheduled;
    ++retried;
  }
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
  return retried;
}

MeshEnqueueResult UChunkMeshCache::TryScheduleCpuMesh(
    ChunkMeshSnapshot &&snapshot, UBlockRegistry &registry, bool force_cpu)
{
  const auto coord = snapshot.coord;
  const auto revision = snapshot.sourceRevision;
  bool new_active = false;
  bool new_scheduled = false;
  bool new_watch = false;
  auto result = MeshEnqueueResult::AllocationRejected;
  try
  {
    const auto active = ActiveMeshSourceRevision.try_emplace(coord, revision);
    new_active = active.second;
    new_scheduled = ScheduledThisFrame_.insert(coord).second;
    auto watch = FmDirtyGpuWatchAge_.end();
    if (Dirty.IsFirstMesh(coord))
    {
      const auto entry = FmDirtyGpuWatchAge_.try_emplace(coord, 0);
      watch = entry.first;
      new_watch = entry.second;
    }
    result = AsyncBuilder->EnqueueDetailed(std::move(snapshot), registry, force_cpu);
    if (result == MeshEnqueueResult::Accepted)
    {
      active.first->second = revision;
      if (watch != FmDirtyGpuWatchAge_.end())
        watch->second = 0;
      ObserveAdmittedMeshSnapshotStorage();
      return result;
    }
  }
  catch (const std::bad_alloc &)
  {
    // The caller still owns Dirty and the cached capture.
  }
  if (new_watch)
    FmDirtyGpuWatchAge_.erase(coord);
  if (new_scheduled)
    ScheduledThisFrame_.erase(coord);
  if (new_active)
    ActiveMeshSourceRevision.erase(coord);
  return result;
}

void UChunkMeshCache::ObserveAdmittedMeshSnapshotStorage() noexcept
{
  constexpr unsigned max_samples = 8;
  static const bool enabled = IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  if (!enabled || MeshTaskStorageSamples == max_samples || !MeshFocusFrameEpoch ||
      MeshFocusFrameEpoch == LastMeshTaskStorageSampleFrame || !CaptureStore.Size())
    return;
  try
  {
    // The owner thread keeps the cache stable while the task resource is sampled.
    const auto tasks = AsyncBuilder->InspectTaskStorage();
    if (!tasks.live_allocations)
      return;
    const auto cache = CaptureStore.InspectStorage();
    if (!cache.backing.supported || cache.backing.overflow)
      return;
    const auto slot_limit = UPipelineAdmission::Get().ReadReservations().work_slot_limit;
    std::ostringstream out;
    out << "{\"schema\":\"mesh-task-snapshot-storage.v1\""
        << ",\"frame_epoch\":" << MeshFocusFrameEpoch
        << ",\"capture_world_epoch\":" << CaptureStore.WorldEpoch()
        << ",\"snapshot_bytes\":" << sizeof(ChunkMeshSnapshot)
        << ",\"work_slot_limit\":" << slot_limit
        << ",\"task_count\":" << tasks.live_allocations
        << ",\"task_requested_bytes\":" << tasks.live_bytes
        << ",\"capture_cache_entries\":" << cache.entries
        << ",\"capture_cache_credits\":" << cache.credits
        << ",\"capture_cache_requested_bytes\":" << cache.backing.requested << "}";
    CubatariumLogInfo("MeshTaskSnapshotStorage", out.str());
    LastMeshTaskStorageSampleFrame = MeshFocusFrameEpoch;
    ++MeshTaskStorageSamples;
  }
  catch (const std::exception &)
  {
    // A diagnostic failure leaves the already admitted task and its source intact.
  }
}

void UChunkMeshCache::AgeFmDirtyGpuWatchFrames()
{
  constexpr int kOrphanRequeueAge = 16;
  for (auto it = FmDirtyGpuWatchAge_.begin(); it != FmDirtyGpuWatchAge_.end();)
  {
    ++it->second;
    const glm::ivec3 coord = it->first;
    if (it->second > kFmDirtyGpuWatchMaxAgeFrames)
    {
      ++FmDirtyGpuWatchTimeoutDelta_;
      it = FmDirtyGpuWatchAge_.erase(it);
      continue;
    }
    // R4.5.2: orphan watch with no pipeline owner — requeue Dirty, clear stall.
    if (it->second >= kOrphanRequeueAge && !IsPendingGpuApply(coord) &&
        !IsPendingGpuQueued(coord) &&
        !(AsyncBuilder && AsyncBuilder->IsInFlight(coord)) &&
        !Dirty.Contains(coord) && !HasDrawableGreedyMesh(coord))
    {
      MarkDirtyPriority(coord);
      it = FmDirtyGpuWatchAge_.erase(it);
      continue;
    }
    ++it;
  }
}

int UChunkMeshCache::GetFmDirtyGpuWatchMaxAge() const
{
  int max_age = 0;
  for (const auto &kv : FmDirtyGpuWatchAge_)
  {
    max_age = std::max(max_age, kv.second);
  }
  return max_age;
}

void UChunkMeshCache::SetWitnessSwapGrace(glm::ivec2 prior_xz, int frames)
{
  if (frames <= 0)
  {
    return;
  }
  WitnessSwapGrace_.prior_xz = prior_xz;
  WitnessSwapGrace_.frames_left = frames;
}

void UChunkMeshCache::TickWitnessSwapGrace()
{
  if (WitnessSwapGrace_.frames_left > 0)
  {
    --WitnessSwapGrace_.frames_left;
  }
}

bool UChunkMeshCache::HasWitnessSwapGraceAt(glm::ivec2 coord_xz) const
{
  return IsWitnessSwapGraceActiveBridge(WitnessSwapGrace_, coord_xz);
}

int UChunkMeshCache::CountProvisionalLightPreviewsNear(
    glm::ivec3 focus_chunk, int radius_chunks, int min_cy, int max_cy,
    const std::function<bool(glm::ivec3)> &is_dynamic_preview,
    std::size_t *out_scanned_entries) const
{
  if (out_scanned_entries)
  {
    *out_scanned_entries = 0;
  }
  if (radius_chunks < 0 || max_cy < min_cy)
  {
    return 0;
  }
  int count = 0;
  for (const auto &[coord, mesh] : GreedyCache)
  {
    if (out_scanned_entries)
    {
      ++*out_scanned_entries;
    }
    if (coord.y < min_cy || coord.y > max_cy)
    {
      continue;
    }
    const int horiz = std::max(std::abs(coord.x - focus_chunk.x),
                               std::abs(coord.z - focus_chunk.z));
    if (horiz <= radius_chunks && HasDrawableGreedyMesh(coord))
    {
      if (mesh.ProvisionalLightPreview ||
          (is_dynamic_preview && is_dynamic_preview(coord)))
      {
        ++count;
      }
    }
  }
  return count;
}

bool UChunkMeshCache::TryConsumeFmDirtyGpuWatch(glm::ivec3 coord)
{
  if (FmDirtyGpuWatchAge_.erase(coord) > 0)
  {
    ++FmDirtyToGpuFinishMatchN_;
    return true;
  }
  return false;
}


} // namespace cutum
