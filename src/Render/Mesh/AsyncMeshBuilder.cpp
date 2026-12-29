#include "World/Math/ChunkRepairEnvelope.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/CrossInstanceCollector.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/GreedyMesher.h"
#include "Render/Mesh/GpuPackedHostPhase.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/MeshLightSampling.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include <algorithm>
#include <iterator>
#include <memory>
#include <new>
#include <unordered_set>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace cutum
{

namespace
{
std::size_t ResolveMeshWorkerCount(std::size_t thread_count)
{
  return ComputeWorkerThreadCount(JobPoolKind::MeshBuild, thread_count);
}

template <class Task>
struct MeshTaskDispatch
{
  // Destroy the task allocation before releasing either admission lease.
  std::shared_ptr<UPipelineAdmission> work_slot;
  std::shared_ptr<UPipelineCreditGuard> snapshot_credit;
  std::shared_ptr<Task> task;

  void operator()() const { (*task)(); }
};

// The task type is local to EnqueueDetailed. Publish its stateless reader
// once, without retaining any builder, job or catalog.
using MeshDispatchReader = size_t (*)(const std::function<void()> *);
std::atomic<MeshDispatchReader> ReadMeshDispatch{nullptr};

std::size_t EstimateMeshResultBytes(const MeshBuildResult &result)
{
  std::size_t bytes = sizeof(MeshBuildResult);
  for (const GreedyMeshBatch &batch : result.batches)
  {
    bytes += batch.vertices.capacity() * sizeof(GreedyMeshVertex);
    bytes += batch.indices.capacity() * sizeof(uint32_t);
  }
  if (result.PendingSnapshot)
  {
    bytes += sizeof(ChunkMeshSnapshot);
  }
  for (const auto &entry : result.crossCenters)
  {
    bytes += entry.second.capacity() * sizeof(CrossInstanceGpu);
  }
  return bytes + result.batches.capacity() * sizeof(GreedyMeshBatch);
}

#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
// Single-element append has capacity <= 1.5 times its new size. During
// growth the old capacity is also live and is smaller than the new size.
// The bound is additive across vectors when their element counts partition
// the same input. A large request consumes at least the alignment threshold.
void AddAppendStorageUpper(StlSourceStorage &out, size_t elements, size_t width)
{
  const size_t payload = (elements + elements + elements / 2) * width;
  out.Add(payload);
  out.Add((payload / std::_Big_allocation_threshold) * std::_Non_user_size);
}

template <class Value>
void AddHashInsertStorageUpper(StlSourceStorage &out, size_t entries)
{
  using Node = std::_List_node<Value, void *>;
  static_assert(sizeof(Node) < std::_Big_allocation_threshold);
  out.Add((entries + 1) * sizeof(Node));  // Includes the sentinel.
  // The default load factor is one. Growth below 512 buckets is at most
  // 8x, reaching 64 then 512. Further growth rounds to a power of two.
  size_t buckets = 512;
  while (buckets < entries)
    buckets *= 2;
  out.Buffer(buckets, 2 * sizeof(void *));
  out.Buffer(buckets, 2 * sizeof(void *));  // Allows for an overlapping old table.
}
#endif
} // namespace

void AddMeshCpuBacking(StlSourceStorage &storage, const std::vector<GreedyMeshBatch> &batches,
                      const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &cross_centers) noexcept
{
  storage.VectorBacking(batches);
  for (const auto &batch : batches)
  {
    storage.VectorBacking(batch.vertices);
    storage.VectorBacking(batch.indices);
  }
  storage.Hash(cross_centers);
  for (const auto &cross : cross_centers)
    storage.VectorBacking(cross.second);
}

void AddMeshResultBacking(StlSourceStorage &storage, const MeshBuildResult &result) noexcept
{
  AddMeshCpuBacking(storage, result.batches, result.crossCenters);
  if (result.PendingSnapshot)
    storage.Add(sizeof(ChunkMeshSnapshot));
  if (result.ResultCredit)
    storage.Add(sizeof(UPipelineCreditGuard));
}

NameStorageEnvelope UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper() noexcept
{
  StlSourceStorage storage;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // Every base or waterlogged quad consumes at least one distinct mask cell
  // for one face direction. The cross collector emits at most one per voxel.
  constexpr size_t max_quads = 2 * 6 * CHUNK_VOLUME;
  constexpr size_t max_crosses = CHUNK_VOLUME;
  static_assert(max_quads >= 512);  // The mesher initially reserves 512 quads.
  AddAppendStorageUpper(storage, max_quads, sizeof(GreedyQuad));
  AddAppendStorageUpper(storage, 4 * max_quads, sizeof(GreedyMeshVertex));
  AddAppendStorageUpper(storage, 6 * max_quads, sizeof(uint32_t));
  AddAppendStorageUpper(storage, max_crosses, sizeof(CrossInstanceGpu));
  AddHashInsertStorageUpper<std::pair<const BlockId, GreedyMeshBatch>>(storage, max_quads);
  AddHashInsertStorageUpper<std::pair<const BlockId, std::vector<CrossInstanceGpu>>>(storage, max_crosses);
  // The result reserves exactly one array slot per grouping node and moves
  // its vertex/index vectors. Those buffers were included above.
  storage.Buffer(max_quads, sizeof(GreedyMeshBatch));
#endif
  return storage.bytes;
}

UAsyncMeshBuilder::UAsyncMeshBuilder(
    std::size_t thread_count, std::shared_ptr<USharedCpuJobPool> shared_pool)
    : WorkerCount(static_cast<int>(
          shared_pool
              ? std::min(ResolveMeshWorkerCount(thread_count),
                         shared_pool->GetWorkerCount())
              : ResolveMeshWorkerCount(thread_count))),
      Pool(std::move(shared_pool), JobPriority::MeshBuild,
           ResolveMeshWorkerCount(thread_count), "MeshBuild")
{
  const int slots = URuntimeTuning::Get().MeshCompletedSlots;
  const std::size_t cap =
      slots > 0 ? static_cast<std::size_t>(slots)
                : static_cast<std::size_t>(WorkerCount * kPipelineSlotsPerWorker);
  Completed.SetCapacity(cap);
}

namespace
{
constexpr int kCrossScanBelow = 2;
constexpr int kCrossScanAbove = 4;

int MaxSolidLocalYSnapshot(const ChunkMeshSnapshot &snapshot,
                           const UBlockRegistry &registry)
{
  int max_y = 0;
  for (int ly = 0; ly < CHUNK_SIZE; ++ly)
  {
    for (int lz = 0; lz < CHUNK_SIZE; ++lz)
    {
      for (int lx = 0; lx < CHUNK_SIZE; ++lx)
      {
        const BlockId id = snapshot.GetBlockLocal(glm::ivec3(lx, ly, lz));
        if (id == BLOCK_AIR ||
            registry.GetRenderStyle(id) == BlockRenderStyle::Cross)
        {
          continue;
        }
        max_y = std::max(max_y, ly);
      }
    }
  }
  return max_y;
}

} // namespace

bool UAsyncMeshBuilder::Enqueue(ChunkMeshSnapshot snapshot,
                                UBlockRegistry &registry, bool force_cpu)
{
  return EnqueueDetailed(std::move(snapshot), registry, force_cpu) ==
         MeshEnqueueResult::Accepted;
}

MeshEnqueueResult
UAsyncMeshBuilder::EnqueueDetailed(ChunkMeshSnapshot snapshot,
                                   UBlockRegistry &registry, bool force_cpu)
try
{
  GeometryWorkObservation::NoteMeshSubmit();
  const glm::ivec3 coord = snapshot.coord;
  auto &admission = UPipelineAdmission::Get();
  // Audit R12: shared mesh/relight/gen concurrency envelope.
  if (!admission.TryAcquireWorkSlot())
  {
    return MeshEnqueueResult::WorkSlotRejected;
  }
  auto release_slot = [](UPipelineAdmission *owner) noexcept { owner->ReleaseWorkSlot(); };
  std::unique_ptr<UPipelineAdmission, decltype(release_slot)> reserved_slot(&admission, release_slot);
  std::shared_ptr<UPipelineAdmission> work_slot(std::move(reserved_slot));
  // Q7: snapshot credit reserved before worker enqueue (JobAdmissionLifetimeTest).
  if (!admission.TryAcquireSnapshotBytes(sizeof(ChunkMeshSnapshot)))
  {
    return MeshEnqueueResult::SnapshotBudgetRejected;
  }
  // std::function is copyable; the last queued/running closure owns the lease.
  UPipelineCreditGuard reserved_snapshot(
      PipelineCreditKind::Snapshot, sizeof(ChunkMeshSnapshot), true);
  auto snapshot_credit =
      std::make_shared<UPipelineCreditGuard>(std::move(reserved_snapshot));
  const uint64_t submitEpoch = Epoch.load(std::memory_order_acquire);
  const uint64_t jobId =
      NextJobId.fetch_add(1, std::memory_order_relaxed);
  JobStageSpan stage_trace{};
  stage_trace.cx = coord.x;
  stage_trace.cy = coord.y;
  stage_trace.cz = coord.z;
  stage_trace.job_id = jobId;
  stage_trace.created_ms = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now()
                                   .time_since_epoch())
                               .count();
  // A capture can precede its demand record. Trace the same world as the
  // worker result even when the demand is absent or belongs to another slice.
  stage_trace.world_epoch = snapshot.sourceWorldEpoch;
  stage_trace.source_geom_rev = snapshot.sourceRevision;
  stage_trace.source_light_rev =
      snapshot.inputStampsValid ? snapshot.inputStamps[0].light : 0;
  if (snapshot.inputStampsValid)
  {
    stage_trace.incarnation = snapshot.inputStamps[0].incarnation;
  }
  if (const ChunkRenderDemandRecord *demand =
          RenderDemandStore ? RenderDemandStore->Find(coord) : nullptr;
      demand && (!stage_trace.world_epoch || demand->world_epoch == stage_trace.world_epoch) &&
      (!stage_trace.incarnation || demand->incarnation == stage_trace.incarnation))
  {
    stage_trace.attempt_id = demand->active_attempt_id;
    (void)StampChunkRenderDemandTrace(stage_trace, *RenderDemandStore, coord);
  }
  const auto retry_allowed = std::make_shared<std::atomic<bool>>(true);
  // Keep the definitions catalog alive for the whole job even if Reload swaps
  // Active mid-flight. Registry maps are separately mutex-protected.
  auto catalogKeep = registry.GetDefinitionsCatalogSnapshot();
  // The worker checks its identity under this lock. Reserve a map entry first,
  // then publish the new identity only after the pool accepts its closure.
  std::unique_lock<std::mutex> submission_lock(InFlightMutex);
  {
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    // Existing keys may coalesce even at saturation. The sum conservatively
    // bounds the union (a key may occur in more than one store); new keys
    // require room before publishing any executable owner. Completion moves
    // an existing key into retry storage, never invents a new coordinate.
    if (!TrackedJobs.count(coord) && !DiscardedRetries.count(coord) &&
        TrackedJobs.size() + DiscardedRetries.size() >=
            kMaxOwnedCoordinates)
      return MeshEnqueueResult::RetryCapacityRejected;
  }
  const auto [owner, inserted] = TrackedJobs.try_emplace(coord);

  auto run = [this, snapshot = std::move(snapshot), registryPtr = &registry,
           catalogKeep = std::move(catalogKeep), jobId, submitEpoch, force_cpu,
           stage_trace, retry_allowed]() mutable
          {
        const auto job_coord = snapshot.coord;
        const auto obsolete_locked = [&]() {
          if (Epoch.load(std::memory_order_acquire) != submitEpoch)
            return JobTerminalReason::SubmissionEpochChanged;
          const auto it = TrackedJobs.find(job_coord);
          return it == TrackedJobs.end() || it->second.id != jobId || it->second.overflow_retry
                     ? JobTerminalReason::JobIdentityReplaced
                     : JobTerminalReason::None;
        };
        const auto reject_obsolete = [&]() {
          JobTerminalReason reason;
          {
            std::lock_guard<std::mutex> lock(InFlightMutex);
            reason = obsolete_locked();
          }
          if (reason == JobTerminalReason::None) return false;
          NoteObsoleteJob(job_coord, stage_trace, reason, retry_allowed);
          return true;
        };
        const auto retry_result = [&]() {
          {
            std::lock_guard<std::mutex> lock(InFlightMutex);
            MarkOverflowRetryLocked(job_coord, jobId);
          }
          UJobStageTrace::NoteTerminal(stage_trace, JobStage::Retired,
                                       JobTerminalReason::ResultMemoryBudgetRejected);
        };
        std::optional<JobStageSpan> evicted;
        try
        {
          if (reject_obsolete()) return;
          const auto worker_started = std::chrono::steady_clock::now();
          stage_trace.stage = JobStage::Started;
          GeometryWorkObservation::NoteMeshWorkerStart();
          stage_trace.elapsed_ms = std::chrono::duration<double, std::milli>(
                                       worker_started.time_since_epoch())
                                       .count() -
                                   stage_trace.created_ms;
          UJobStageTrace::Note(stage_trace);
          MeshBuildResult result;
          result.coord = snapshot.coord;
          result.sourceRevision = snapshot.sourceRevision;
          result.sourceWorldEpoch = snapshot.sourceWorldEpoch;
          result.sourceCaptureGeneration = snapshot.sourceCaptureGeneration;
          result.lightInputs = snapshot.lightInputs;
          result.jobId = jobId;
          result.submitEpoch = submitEpoch;
          result.RetryAllowed = retry_allowed;
          result.InputStamps = snapshot.inputStamps;
          result.InputLightHaloSignatures = snapshot.lightHaloSignatures;
          result.CertifiedPaddedLight = snapshot.certifiedPaddedLight;
          result.InputStampsValid = snapshot.inputStampsValid;
          result.InputCatalog = catalogKeep;
          result.GeometryInputs = snapshot.GeometryRenderInputs(catalogKeep);
          result.RenderLight = snapshot.renderLight;
          result.BoundaryOverlay = snapshot.boundaryOverlay;
          result.ProvisionalLightPreview = snapshot.provisionalLightPreview;
          const BlockDefinitionCatalog *pinned = catalogKeep.get();

          auto *gpu_mesher = Mesher;
          // Q4: WorkerCompute GPU-extract eligibility from pinned catalog.
          const bool defer_gpu =
              !force_cpu && gpu_mesher &&
              gpu_mesher->CanDeferGpuExtract(snapshot, *registryPtr, pinned);
          if (defer_gpu)
          {
            // GPF1: defer opaque-solid chunks to main-thread GPU emit.
            result.GpuExtractPending = true;
            result.PendingSnapshot =
                std::make_unique<ChunkMeshSnapshot>(std::move(snapshot));
            CollectCrossInstancesFromSnapshot(*result.PendingSnapshot, *registryPtr,
                                              pinned, result.crossCenters);
          }
          else
          {
            std::unordered_map<BlockId, GreedyMeshBatch> byBlockId;
            // Q4: WorkerCompute uses pinned catalog for faces/liquid/movement/cross
            // and GPU-extract eligibility (above).
            const auto quads =
                !force_cpu && Mesher
                    ? Mesher->BuildChunkMesh(snapshot, *registryPtr, pinned)
                    : UGreedyMesher::BuildChunkMesh(snapshot, *registryPtr, pinned);
            for (const GreedyQuad &q : quads)
            {
              GreedyMeshBatch &batch = byBlockId[q.Id];
              batch.blockId = q.Id;
              batch.Transparent = CatalogIsTransparent(pinned, q.Id);
              batch.AlphaCutout =
                  CatalogGetRenderStyle(pinned, q.Id) == BlockRenderStyle::Cutout;
              const size_t base_vertex = batch.vertices.size();
              AppendGreedyQuad(q, snapshot.coord, batch.vertices, batch.indices);
              for (size_t i = base_vertex; i < batch.vertices.size(); ++i)
              {
                ApplyVertexLight(batch.vertices[i], q.LightPacked);
                if (result.ProvisionalLightPreview)
                {
                  batch.vertices[i].lightPreview = 1.0f;
                }
              }
            }
            CollectCrossInstancesFromSnapshot(snapshot, *registryPtr, pinned,
                                              result.crossCenters);
            result.batches.reserve(byBlockId.size());
            if (force_cpu)
            {
              if (const auto observer = packed_host_phase::ObserveStockTransient.load(std::memory_order_acquire))
              {
                observer({*this, snapshot, result, quads, byBlockId});
                if (reject_obsolete()) return;
              }
            }
            for (auto &entry : byBlockId)
            {
              entry.second.blockId = entry.first;
              result.batches.push_back(std::move(entry.second));
            }
          }
          stage_trace.stage = JobStage::Built;
          stage_trace.stage_ms = std::chrono::duration<double, std::milli>(
                                     std::chrono::steady_clock::now() -
                                     worker_started)
                                     .count();
          stage_trace.elapsed_ms =
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now().time_since_epoch())
                  .count() -
              stage_trace.created_ms;
          result.stageTrace = stage_trace;
          UJobStageTrace::Note(stage_trace);
          const std::size_t result_bytes = EstimateMeshResultBytes(result);
          if (reject_obsolete()) return;
          if (force_cpu)
          {
            if (const auto observer = packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire))
            {
              observer(*this, snapshot, result);
              // The optional observer can yield while cancellation remains
              // available. Revalidate ownership before acquiring the credit.
              if (reject_obsolete()) return;
            }
          }
          auto &pipe_adm = UPipelineAdmission::Get();
          UPipelineCreditGuard credit(PipelineCreditKind::Result, result_bytes,
                                     pipe_adm.TryAcquireResultBytes(result_bytes));
          if (!credit.Held())
          {
            retry_result();
            return;
          }
          result.ResultCredit = std::make_unique<UPipelineCreditGuard>(std::move(credit));

          JobTerminalReason obsolete;
          {
            // Cancel and completion publication share ownership locking. A late
            // cancelled result cannot displace a protected completed job.
            std::lock_guard<std::mutex> lock(InFlightMutex);
            obsolete = obsolete_locked();
            if (obsolete == JobTerminalReason::None)
              Completed.PushRetiringOldest(std::move(result), [&](const MeshBuildResult &victim) {
                MarkOverflowRetryLocked(victim.coord, victim.jobId);
                evicted = victim.stageTrace;
              });
          }
          if (obsolete != JobTerminalReason::None)
          {
            NoteObsoleteJob(job_coord, stage_trace, obsolete, retry_allowed);
            return;
          }
        }
        catch (const std::bad_alloc &)
        {
          retry_result();
          return;
        }
        if (evicted)
          UJobStageTrace::NoteTerminal(*evicted, JobStage::Retired,
                                       JobTerminalReason::CompletedQueueOverflow);
          };
  bool queued = false;
  try
  {
    using Task = decltype(run);
    using Dispatch = MeshTaskDispatch<Task>;
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    static_assert(!std::_Is_large<std::_Func_impl_no_alloc<Dispatch, void>>);
    static const bool registered = [] {
      ReadMeshDispatch.store([](const std::function<void()> *fn) -> size_t {
        if (fn)
        {
          const auto *job = fn->target<Dispatch>();
          if (!job || !job->task || job->work_slot.get() != &UPipelineAdmission::Get() ||
              !job->snapshot_credit || !job->snapshot_credit->Held()) return 0;
        }
        return sizeof(std::_Ref_count_obj_alloc3<Task, USharedCountingAllocator<Task>>);
      }, std::memory_order_release);
      return true;
    }();
    (void)registered;
#endif
    auto task = std::allocate_shared<Task>(USharedCountingAllocator<Task>{TaskMemory}, std::move(run));
    queued = Pool.TryEnqueue(Dispatch{std::move(work_slot), std::move(snapshot_credit), std::move(task)}, jobId);
  }
  catch (const std::bad_alloc &)
  {
    if (inserted)
      TrackedJobs.erase(owner);
    return MeshEnqueueResult::AllocationRejected;
  }
  if (!queued)
  {
    if (inserted)
      TrackedJobs.erase(owner);
    submission_lock.unlock();
    UJobStageTrace::NoteTerminal(stage_trace, JobStage::Cancelled,
                                 JobTerminalReason::WorkerPoolRejected);
    return MeshEnqueueResult::WorkerPoolRejected;
  }
  if (owner->second.overflow_retry)
    --OverflowRetryCount;
  if (owner->second.retry_allowed)
    owner->second.retry_allowed->store(false, std::memory_order_relaxed);
  owner->second = {jobId, retry_allowed};
  {
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    DiscardedRetries.erase(coord);
  }
  submission_lock.unlock();
  GeometryWorkObservation::NoteMeshAccepted();
  return MeshEnqueueResult::Accepted;
}
catch (const std::bad_alloc &)
{
  return MeshEnqueueResult::AllocationRejected;
}

void UAsyncMeshBuilder::MarkOverflowRetryLocked(glm::ivec3 coord, uint64_t id) noexcept
{
  const auto owner = TrackedJobs.find(coord);
  if (owner == TrackedJobs.end() || owner->second.id != id || owner->second.overflow_retry)
    return;
  owner->second.retry_allowed->store(false, std::memory_order_relaxed);
  owner->second.retry_allowed.reset();
  owner->second.overflow_retry = true;
  ++OverflowRetryCount;
}

void UAsyncMeshBuilder::SetCompletedCapacity(std::size_t cap)
{
  std::vector<JobStageSpan> terminal_spans;
  {
    std::lock_guard<std::mutex> owner_lock(InFlightMutex);
    Completed.SetCapacityRetiring(cap,
        [&](std::size_t count, const auto &) { terminal_spans.resize(count); },
        [&](std::size_t index, const MeshBuildResult &dropped) noexcept {
          terminal_spans[index] = dropped.stageTrace;
          MarkOverflowRetryLocked(dropped.coord, dropped.jobId);
        });
  }
  for (const auto &span : terminal_spans)
    UJobStageTrace::NoteTerminal(
        span, JobStage::Retired, JobTerminalReason::CompletedQueueCapacityReduced);
}

std::vector<MeshBuildResult> UAsyncMeshBuilder::DrainCompleted(
    int maxPerFrame, DrainPreparationStorage *storage)
{
  if (storage)
    *storage = {};
  if (maxPerFrame <= 0)
    return {};

  struct TerminalEvent
  {
    std::size_t offset;
    JobTerminalReason reason;
  };
  std::vector<TerminalEvent> terminal_events;
  std::vector<MeshBuildResult> drained;
  {
    std::lock_guard<std::mutex> owner_lock(InFlightMutex);
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    const uint64_t current_epoch = Epoch.load(std::memory_order_acquire);
    try
    {
      drained = Completed.DrainUpTo(static_cast<std::size_t>(maxPerFrame),
          [&](std::size_t count, const auto &item_at) {
            std::optional<decltype(DiscardedRetries)> staged;
            for (std::size_t i = 0; i < count; ++i)
            {
              const auto &result = item_at(i);
              const auto owner = TrackedJobs.find(result.coord);
              const bool matches =
                  owner != TrackedJobs.end() && owner->second.id == result.jobId &&
                  !owner->second.overflow_retry;
              const bool stale_epoch = result.submitEpoch != current_epoch;
              if (matches && !stale_epoch)
                continue;
              terminal_events.push_back({i, stale_epoch
                  ? JobTerminalReason::SubmissionEpochChanged
                  : JobTerminalReason::JobIdentityReplaced});
              // A newer owner or explicit retirement already took over.
              if ((!matches && owner != TrackedJobs.end()) ||
                  (result.RetryAllowed &&
                   !result.RetryAllowed->load(std::memory_order_relaxed)) ||
                  DiscardedRetries.count(result.coord))
                continue;
              if (!staged)
                staged.emplace(&DiscardedMemory);
              staged->try_emplace(result.coord, result.jobId);
            }
            if (staged)
            {
              if (storage)
                storage->staged = staged->size();
              DiscardedRetries.reserve(DiscardedRetries.size() + staged->size());
              DiscardedRetries.merge(*staged);
            }
            if (storage)
            {
              storage->stale = terminal_events.size();
              storage->retry_buckets_after = DiscardedRetries.bucket_count();
            }
          },
          [&](size_t take, size_t capacity, size_t constructed, size_t ready_count,
              const auto &read_at) noexcept {
            if (!storage)
              return;
            StlSourceStorage slots, ready, inactive, task_allocator;
            slots.Buffer(capacity, sizeof(MeshBuildResult));
            for (size_t i = 0; i < constructed; ++i)
              AddMeshResultBacking(i < ready_count ? ready : inactive, read_at(i));
            task_allocator.SharedObject<UConcurrentAllocationCountingResource>();
            storage->ring_slots = slots.bytes;
            storage->ready_backing = ready.bytes;
            storage->inactive_backing = inactive.bytes;
            storage->task_allocator = task_allocator.bytes;
            storage->take = take;
            storage->slot_capacity = capacity;
            storage->ready = ready_count;
            storage->inactive = constructed - ready_count;
            storage->terminal_event_bytes = sizeof(TerminalEvent);
            storage->retry_entries = DiscardedRetries.size();
            storage->retry_buckets_before = DiscardedRetries.bucket_count();
            storage->job_table_bytes = JobMemory.GetSnapshot().live_bytes;
            storage->retry_table_bytes = DiscardedMemory.GetSnapshot().live_bytes;
            storage->mesh_task_bytes = TaskMemory->GetSnapshot().live_bytes;
            storage->first_job = read_at(0).jobId;
            storage->last_job = read_at(take - 1).jobId;
          });
      if (storage)
        storage->prepared = !drained.empty();
    }
    catch (const std::bad_alloc &)
    {
      // Preparation did not consume the FIFO prefix. Try it on the next pass.
      return {};
    }
    for (const auto &result : drained)
    {
      const auto owner = TrackedJobs.find(result.coord);
      if (owner != TrackedJobs.end() && owner->second.id == result.jobId &&
          !owner->second.overflow_retry)
        TrackedJobs.erase(owner);
    }
  }
  if (terminal_events.empty())
    return drained;

  std::size_t kept = 0;
  auto event = terminal_events.begin();
  for (std::size_t i = 0; i < drained.size(); ++i)
  {
    if (event != terminal_events.end() && event->offset == i)
    {
      DiscardedLate.fetch_add(1, std::memory_order_relaxed);
      auto &counter = event->reason == JobTerminalReason::SubmissionEpochChanged
          ? DiscardedLateEpoch : DiscardedLateJobMismatch;
      counter.fetch_add(1, std::memory_order_relaxed);
      UJobStageTrace::NoteTerminal(drained[i].stageTrace, JobStage::Retired, event->reason);
      ++event;
      continue;
    }
    if (kept != i)
      drained[kept] = std::move(drained[i]);
    ++kept;
  }
  drained.erase(drained.begin() + kept, drained.end());
  return drained;
}

bool UAsyncMeshBuilder::IsInFlight(glm::ivec3 coord) const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  const auto owner = TrackedJobs.find(coord);
  return owner != TrackedJobs.end() && !owner->second.overflow_retry;
}

bool UAsyncMeshBuilder::OwnsJobOrRetry(glm::ivec3 coord) const
{
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  if (TrackedJobs.count(coord))
    return true;
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  return DiscardedRetries.count(coord) != 0;
}

int UAsyncMeshBuilder::GetInFlightCount() const
{
  int tracked = 0;
  {
    std::lock_guard<std::mutex> lock(InFlightMutex);
    tracked = static_cast<int>(TrackedJobs.size() - OverflowRetryCount);
  }
  // ForgetInflight erases tracking while the worker is still Active/Pending —
  // schedule must count real pool depth or Completed fills with vertex RAM.
  const int pool = static_cast<int>(Pool.GetActiveJobCount() +
                                    Pool.GetPendingJobCount());
  return std::max(tracked, pool);
}

bool UAsyncMeshBuilder::HasPendingWork() const
{
  if (!Completed.Empty())
  {
    return true;
  }
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  if (!TrackedJobs.empty())
    return true;
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  return !DiscardedRetries.empty();
}

bool UAsyncMeshBuilder::HasInflightInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  if (radius_chunks < 0)
  {
    return false;
  }
  // Era53 / Enter SoT: only near Completed blocks spawn ring — far pool depth
  // must not sticky-block IsSpawnMeshRingReady / mesh warmup forever.
  if (Completed.Any(
          [&](const MeshBuildResult &result)
          {
            const auto horiz =
                std::max(ChunkRepairAxisDistance(result.coord.x, center_ground_chunk.x),
                         ChunkRepairAxisDistance(result.coord.z, center_ground_chunk.z));
            return horiz <= radius_chunks;
          }))
  {
    return true;
  }
  std::lock_guard<std::mutex> lock(InFlightMutex);
  for (const auto &kv : TrackedJobs)
  {
    if (kv.second.overflow_retry)
      continue;
    const glm::ivec3 &coord = kv.first;
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_ground_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_ground_chunk.z));
    if (horiz <= radius_chunks)
    {
      return true;
    }
  }
  return false;
}

bool UAsyncMeshBuilder::FindFirstUndrawableInflightInHorizontalBand(
    glm::ivec3 center_ground_chunk, int radius_chunks, int min_cy, int max_cy,
    const std::function<bool(glm::ivec3)> &has_drawable,
    glm::ivec3 &out_coord, bool &out_completed) const
{
  if (radius_chunks < 0 || min_cy > max_cy || !has_drawable)
  {
    return false;
  }
  const auto blocks = [&](glm::ivec3 coord)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_ground_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_ground_chunk.z));
    return horiz <= radius_chunks && coord.y >= min_cy && coord.y <= max_cy &&
           !has_drawable(coord);
  };
  // Completed work is first because it is ready to be drained/applied now.
  if (Completed.Any(
          [&](const MeshBuildResult &result)
          {
            if (!blocks(result.coord))
            {
              return false;
            }
            out_coord = result.coord;
            out_completed = true;
            return true;
          }))
  {
    return true;
  }
  std::lock_guard<std::mutex> lock(InFlightMutex);
  for (const auto &entry : TrackedJobs)
  {
    if (entry.second.overflow_retry || !blocks(entry.first))
    {
      continue;
    }
    out_coord = entry.first;
    out_completed = false;
    return true;
  }
  return false;
}

std::optional<UAsyncMeshBuilder::DispatchStorage> UAsyncMeshBuilder::InspectDispatchStorage() const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  const auto read = ReadMeshDispatch.load(std::memory_order_acquire);
  DispatchStorage out{};
  bool valid = true;
  Pool.InspectPendingJobs([&](const std::function<void()> &fn) {
    if (!read || !read(&fn)) valid = false;
  }, [&](JobThreadPoolSnapshot state, size_t bytes) {
    // New submissions are excluded. Running jobs destroy their task before
    // either lease, so earlier credit samples cover the later live tasks.
    const auto credits = UPipelineAdmission::Get().ReadReservations();
    const auto storage = TaskMemory->GetSnapshot();
    out.workers = state.workers;
    out.pending = state.pending;
    out.active = state.active;
    out.queueBytes = bytes;
    out.tasks = storage.live_allocations;
    out.taskBytes = storage.live_bytes;
    const auto width = read ? read(nullptr) : 0;
    if (!state.workers || state.active > state.workers || out.tasks < state.pending ||
        out.tasks - state.pending > state.active || out.tasks > credits.work_slots ||
        out.tasks > credits.work_slot_limit || out.tasks > credits.snapshot_bytes / sizeof(ChunkMeshSnapshot) ||
        (out.tasks && (width < sizeof(ChunkMeshSnapshot) || out.tasks > SIZE_MAX / width)) ||
        out.tasks * width != out.taskBytes) valid = false;
    else out.snapshotReservation = out.tasks * sizeof(ChunkMeshSnapshot);
  });
  if (!valid) return std::nullopt;
  return out;
}

void UAsyncMeshBuilder::WaitIdle() { Pool.WaitIdle(); }

bool UAsyncMeshBuilder::WaitIdleFor(const std::chrono::milliseconds timeout)
{
  return Pool.WaitIdleFor(timeout);
}

namespace
{
struct CancelledMeshCompletion
{
  // Retire all payload before refunding its result reservation.
  std::unique_ptr<UPipelineCreditGuard> credit;
  std::vector<GreedyMeshBatch> batches;
  decltype(MeshBuildResult::crossCenters) cross_centers;
  std::unique_ptr<ChunkMeshSnapshot> snapshot;
  std::optional<SectionRenderLightSnapshot> render_light;
  std::shared_ptr<const BlockDefinitionCatalog> input_catalog;
  std::shared_ptr<const BlockDefinitionCatalog> geometry_catalog;
  std::shared_ptr<const uint64_t> world_geometry_identity;
  std::shared_ptr<std::atomic<bool>> retry_allowed;
  JobStageSpan span;
  uint64_t submit_epoch{0};
};

template<class Predicate>
std::vector<CancelledMeshCompletion> RetireCompletedMeshes(
    UCompletedJobQueue<MeshBuildResult> &queue, Predicate &&selected)
{
  std::vector<CancelledMeshCompletion> cancelled;
  queue.RetireIf(std::forward<Predicate>(selected),
      [&](std::size_t count) { cancelled.resize(count); },
      [&](std::size_t index, MeshBuildResult &result) noexcept {
        auto &receipt = cancelled[index];
        receipt.credit = std::move(result.ResultCredit);
        receipt.batches.swap(result.batches);
        receipt.cross_centers.swap(result.crossCenters);
        receipt.snapshot = std::move(result.PendingSnapshot);
        receipt.render_light = std::move(result.RenderLight);
        result.RenderLight.reset();
        receipt.input_catalog = std::move(result.InputCatalog);
        receipt.geometry_catalog = std::move(result.GeometryInputs.catalog);
        receipt.world_geometry_identity = std::move(result.GeometryInputs.world_geometry_identity);
        receipt.retry_allowed = std::move(result.RetryAllowed);
        receipt.span = result.stageTrace;
        receipt.submit_epoch = result.submitEpoch;
      });
  return cancelled;
}
} // namespace

void UAsyncMeshBuilder::CancelPending()
{
  std::vector<CancelledMeshCompletion> cancelled;
  {
    std::lock_guard<std::mutex> lock(InFlightMutex);
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    // Workers publish under this lock. Prepare every cancellation record before
    // revoking any owner, so an allocation failure leaves cancellation pending.
    cancelled = RetireCompletedMeshes(Completed, [](const MeshBuildResult &) noexcept { return true; });
    Epoch.fetch_add(1, std::memory_order_acq_rel);
    // Cancellation retires these jobs. KeepDirty transfers their obligations
    // at the cache owner before calling us; late workers must not recreate them.
    for (const auto &entry : TrackedJobs)
      if (entry.second.retry_allowed)
        entry.second.retry_allowed->store(false, std::memory_order_relaxed);
    TrackedJobs.clear();
    OverflowRetryCount = 0;
    DiscardedRetries.clear();
  }
  Pool.CancelPendingJobs();
  const uint64_t current_epoch = Epoch.load(std::memory_order_acquire);
  for (const auto &result : cancelled)
  {
    if (result.submit_epoch != current_epoch)
    {
      DiscardedLate.fetch_add(1, std::memory_order_relaxed);
      DiscardedLateEpoch.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

void UAsyncMeshBuilder::ForgetInflight(const glm::ivec3 coord)
{
  uint64_t retired_id = 0;
  {
    std::lock_guard<std::mutex> lock(InFlightMutex);
    const auto current = TrackedJobs.find(coord);
    if (current != TrackedJobs.end())
    {
      if (current->second.overflow_retry)
        --OverflowRetryCount;
      else
      {
        retired_id = current->second.id;
        current->second.retry_allowed->store(false, std::memory_order_relaxed);
      }
      TrackedJobs.erase(current);
    }
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    DiscardedRetries.erase(coord);
  }
  if (retired_id == 0) return;
  Pool.CancelPendingJobsIf([&](uint64_t id) { return id == retired_id; });
  Completed.EraseIf([&](const MeshBuildResult &result) {
    if (result.jobId != retired_id) return false;
    UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Retired,
                                JobTerminalReason::JobIdentityReplaced);
    return true;
  });
}

void UAsyncMeshBuilder::NoteObsoleteJob(glm::ivec3 coord,
                                       const JobStageSpan &span,
                                       JobTerminalReason reason,
                                       const std::shared_ptr<std::atomic<bool>> &retry_allowed)
{
  DiscardedLate.fetch_add(1, std::memory_order_relaxed);
  if (reason == JobTerminalReason::SubmissionEpochChanged)
    DiscardedLateEpoch.fetch_add(1, std::memory_order_relaxed);
  else
    DiscardedLateJobMismatch.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> owner_lock(InFlightMutex);
    const auto current = TrackedJobs.find(coord);
    if (retry_allowed->load(std::memory_order_relaxed) &&
        (current == TrackedJobs.end() || current->second.id == span.job_id))
    {
      std::lock_guard<std::mutex> debt_lock(DiscardedMutex);
      DiscardedRetries.try_emplace(coord, span.job_id);
    }
  }
  UJobStageTrace::NoteTerminal(span, JobStage::Retired, reason);
}

void UAsyncMeshBuilder::CancelPendingOutsideHorizontalRadius(glm::ivec3 focus,
                                                            int keep_radius)
{
  if (keep_radius < 0) { CancelPending(); return; }
  std::unordered_set<uint64_t> protected_jobs;
  const auto outside = [&](glm::ivec3 coord)
  {
    return std::max(ChunkRepairAxisDistance(coord.x, focus.x),
                    ChunkRepairAxisDistance(coord.z, focus.z)) > keep_radius;
  };
  const std::function<bool(uint64_t)> cancel_pool =
      [&](uint64_t id) { return !protected_jobs.count(id); };
  std::vector<CancelledMeshCompletion> cancelled;
  {
    std::lock_guard<std::mutex> lock(InFlightMutex);
    std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
    for (const auto &[coord, job] : TrackedJobs)
      if (!outside(coord) && !job.overflow_retry)
        protected_jobs.insert(job.id);

    cancelled = RetireCompletedMeshes(Completed, [&](const MeshBuildResult &result) noexcept
    { return !protected_jobs.count(result.jobId); });

    for (auto it = TrackedJobs.begin(); it != TrackedJobs.end();)
    {
      if (!outside(it->first))
      {
        ++it;
      }
      else
      {
        if (it->second.overflow_retry)
          --OverflowRetryCount;
        else
          it->second.retry_allowed->store(false, std::memory_order_relaxed);
        it = TrackedJobs.erase(it);
      }
    }
    // Already-produced retries have the same cancellation boundary as jobs.
    // Protected retries remain owned even when overflow retired their CPU job.
    for (auto it = DiscardedRetries.begin(); it != DiscardedRetries.end();)
      it = outside(it->first) ? DiscardedRetries.erase(it) : std::next(it);
  }
  Pool.CancelPendingJobsIf(cancel_pool);
  for (const auto &result : cancelled)
    UJobStageTrace::NoteTerminal(result.span, JobStage::Cancelled,
                                 JobTerminalReason::JobIdentityReplaced);
}

std::vector<UAsyncMeshBuilder::RetryReceipt> UAsyncMeshBuilder::SnapshotOverflowRetries() const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  if (OverflowRetryCount == 0)
    return {};
  std::vector<RetryReceipt> retries;
  try
  {
    retries.reserve(OverflowRetryCount);
  }
  catch (const std::bad_alloc &)
  {
    return {};
  }
  for (const auto &entry : TrackedJobs)
    if (entry.second.overflow_retry)
      retries.push_back({entry.first, entry.second.id});
  return retries;
}

bool UAsyncMeshBuilder::OwnsOverflowRetry(const RetryReceipt &retry) const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  const auto owner = TrackedJobs.find(retry.coord);
  return owner != TrackedJobs.end() && owner->second.overflow_retry && owner->second.id == retry.job_id;
}

void UAsyncMeshBuilder::AcknowledgeOverflowRetry(const RetryReceipt &retry)
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  const auto owner = TrackedJobs.find(retry.coord);
  if (owner != TrackedJobs.end() && owner->second.overflow_retry && owner->second.id == retry.job_id)
  {
    TrackedJobs.erase(owner);
    --OverflowRetryCount;
  }
}

std::vector<glm::ivec3> UAsyncMeshBuilder::TakeOverflowCoords()
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  if (OverflowRetryCount == 0)
    return {};
  std::vector<glm::ivec3> out;
  try
  {
    out.reserve(OverflowRetryCount);
  }
  catch (const std::bad_alloc &)
  {
    return {};
  }
  for (auto it = TrackedJobs.begin(); it != TrackedJobs.end();)
  {
    if (!it->second.overflow_retry)
    {
      ++it;
      continue;
    }
    out.push_back(it->first);
    it = TrackedJobs.erase(it);
  }
  OverflowRetryCount = 0;
  return out;
}

std::vector<UAsyncMeshBuilder::RetryReceipt> UAsyncMeshBuilder::SnapshotDiscardedRetries() const
{
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  try
  {
    std::vector<RetryReceipt> retries;
    retries.reserve(DiscardedRetries.size());
    for (const auto &[coord, id] : DiscardedRetries)
      retries.push_back({coord, id});
    return retries;
  }
  catch (const std::bad_alloc &)
  {
    return {};
  }
}

bool UAsyncMeshBuilder::OwnsDiscardedRetry(const RetryReceipt &retry) const
{
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  const auto owner = DiscardedRetries.find(retry.coord);
  return owner != DiscardedRetries.end() && owner->second == retry.job_id;
}

void UAsyncMeshBuilder::AcknowledgeDiscardedRetry(const RetryReceipt &retry)
{
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  const auto owner = DiscardedRetries.find(retry.coord);
  if (owner != DiscardedRetries.end() && owner->second == retry.job_id)
    DiscardedRetries.erase(owner);
}

std::vector<glm::ivec3> UAsyncMeshBuilder::TakeDiscardedCoords()
{
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  if (DiscardedRetries.empty())
    return {};
  try
  {
    std::vector<glm::ivec3> out;
    out.reserve(DiscardedRetries.size());
    for (const auto &entry : DiscardedRetries)
      out.push_back(entry.first);
    decltype(DiscardedRetries){&DiscardedMemory}.swap(DiscardedRetries);
    return out;
  }
  catch (const std::bad_alloc &)
  {
    return {};
  }
}

UAsyncMeshBuilder::RetryStorageSnapshot UAsyncMeshBuilder::GetRetryStorageSnapshot() const
{
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  std::lock_guard<std::mutex> discarded_lock(DiscardedMutex);
  const auto completed = Completed.GetStorageSnapshot();
  return {OverflowRetryCount, DiscardedRetries.size(), TrackedJobs.size() - OverflowRetryCount,
          JobMemory.GetSnapshot(), DiscardedMemory.GetSnapshot(), completed.count, completed.slots};
}

} // namespace cutum
