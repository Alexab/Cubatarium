#include "World/Lighting/AsyncRelightBuilder.h"

#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Lighting/RelightRetryQueue.h"
#include "World/Streaming/DependencyStampBuilder.h"
#include "Core/Platform/Log.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <nlohmann/json.hpp>
#include <optional>
#include <thread>
#include <type_traits>

namespace cutum
{

namespace
{
std::size_t ResolveRelightWorkerCount(std::size_t thread_count)
{
  return ComputeWorkerThreadCount(JobPoolKind::Relight, thread_count);
}

std::mutex gRelightCaptureMutex;

bool TraceRelightStorage()
{
  static const bool enabled =
      IsEnvironmentFlagEnabledUncached("CUBATARIUM_ASYNC_RELIGHT_STORAGE_DIAGNOSTICS");
  return enabled;
}

bool TraceRelightWorkingStorage()
{
  static const bool enabled =
      IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  return enabled;
}

bool TrackRelightCaptureStorage()
{
  static const bool enabled = TraceRelightStorage() || TraceRelightWorkingStorage() ||
      IsEnvironmentFlagEnabledUncached("CUBATARIUM_RELIGHT_CENSUS");
  return enabled;
}

std::vector<RelightJobSpec> TakeRetrySpecs(std::list<RelightJobSpec> &source)
{
  static_assert(std::is_nothrow_move_constructible_v<RelightJobSpec>);
  std::vector<RelightJobSpec> out;
  try
  {
    out.reserve(source.size());
  }
  catch (const std::bad_alloc &)
  {
    return {};
  }
  for (auto &spec : source)
    out.push_back(std::move(spec));
  source.clear();
  return out;
}
} // namespace

// The pool's callable shares this owner. Cancellation of a queued callable
// retires its snapshot before releasing the work slot or its byte sample.
struct UAsyncRelightBuilder::WorkSlot
{
  explicit WorkSlot(UAsyncRelightBuilder &owner) : Owner(owner) {}
  static std::shared_ptr<WorkSlot> TryAcquire(UAsyncRelightBuilder &owner)
  {
    auto &admission = UPipelineAdmission::Get();
    if (!admission.TryAcquireWorkSlot())
      return {};
    try
    {
      return std::make_shared<WorkSlot>(owner);
    }
    catch (...)
    {
      admission.ReleaseWorkSlot();
      throw;
    }
  }
  ~WorkSlot()
  {
    ReleaseCapture();
    if (Input)
    {
      std::lock_guard<std::mutex> lock(Owner.CaptureStorageMutex);
      Owner.WorkerInputs.Release(*Input);
    }
    UPipelineAdmission::Get().ReleaseWorkSlot();
  }

  void BindInput(const RelightCaptureInputDomain &input)
  {
    std::lock_guard<std::mutex> lock(Owner.CaptureStorageMutex);
    Input = input;
    Owner.WorkerInputs.Retain(input);
  }

  void RetainCapture(UChunkRelightSnapshot &&capture)
  {
    snapshot.emplace(std::move(capture));
    if (!TrackRelightCaptureStorage())
      return;
    backing = snapshot->InspectBackingStorage();
    std::lock_guard<std::mutex> lock(Owner.CaptureStorageMutex);
    if (backing.supported && backing.requested > SIZE_MAX - Owner.CaptureBytes)
      backing.supported = false;
    ++Owner.CaptureCount;
    if (backing.supported)
      Owner.CaptureBytes += backing.requested;
    else
      ++Owner.CaptureUnmodeled;
    Owner.CapturePeakBytes = std::max(Owner.CapturePeakBytes, Owner.CaptureBytes);
    Owner.CapturePeakCount = std::max(Owner.CapturePeakCount, Owner.CaptureCount);
  }

  void ReleaseCapture()
  {
    if (!snapshot)
      return;
    if (!TrackRelightCaptureStorage())
    {
      snapshot.reset();
      return;
    }
    std::lock_guard<std::mutex> lock(Owner.CaptureStorageMutex);
    snapshot.reset();
    --Owner.CaptureCount;
    if (backing.supported)
      Owner.CaptureBytes -= backing.requested;
    else
      --Owner.CaptureUnmodeled;
  }

  void ReportWorkingStorage(const RelightComputeResult &result)
  {
    constexpr unsigned max_samples = 8;
    if (!TraceRelightWorkingStorage() || !backing.supported || !backing.requested ||
        !result.inputs_complete || result.chunks.empty() ||
        Owner.WorkingStorageSamples.load(std::memory_order_relaxed) >= max_samples)
      return;

    const auto cohort = Owner.InspectStorage();
    if (!cohort.completed || result.submitEpoch != Owner.SubmitEpoch())
      return;
    StlSourceStorage output;
    result.AddOutputStorage(output);
    auto total = output.bytes;
    for (const auto term : {cohort.capture_backing, cohort.completed_slots, cohort.completed_backing})
    {
      total.supported &= term.supported;
      total.overflow |= term.overflow;
      NameStorageAdd(total, term.requested);
    }
    if (!total.supported || total.overflow || !output.bytes.requested ||
        !cohort.captures || cohort.capture_backing.requested < backing.requested ||
        !cohort.completed_backing.requested || !cohort.completed_slots.requested)
      return;

    unsigned samples = Owner.WorkingStorageSamples.load(std::memory_order_relaxed);
    do
    {
      if (samples >= max_samples)
        return;
    } while (!Owner.WorkingStorageSamples.compare_exchange_weak(
        samples, samples + 1, std::memory_order_relaxed));

    try
    {
      const nlohmann::json row{
          {"schema", "relight-working-storage.v1"}, {"job_id", result.job_id}, {"epoch", result.submitEpoch},
          {"captures", cohort.captures}, {"capture_requested_bytes", cohort.capture_backing.requested},
          {"own_capture_requested_bytes", backing.requested}, {"working_output_count", result.chunks.size()},
          {"working_output_requested_bytes", output.bytes.requested}, {"ready_count", cohort.completed},
          {"ready_backing_requested_bytes", cohort.completed_backing.requested},
          {"ready_slot_requested_bytes", cohort.completed_slots.requested}, {"combined_requested_bytes", total.requested}};
      CubatariumLogInfo("RelightWorkingStorage", row.dump());
    }
    catch (const std::bad_alloc &)
    {
      // Observation cannot change the completed result's ownership.
    }
  }

  void FinishCapture(const RelightComputeResult &result)
  {
    ReportWorkingStorage(result);
    if (!TraceRelightStorage())
    {
      ReleaseCapture();
      return;
    }
    CubatariumLogInfo("AsyncRelightStorage", "computed");
    const auto domain = snapshot->InspectCaptureDomain();
    ReleaseCapture();
    CubatariumLogInfo("AsyncRelightStorage", "before publish");
    StlSourceStorage output;
    result.AddOutputStorage(output);
    const auto &spec = result.retry_spec;
    const auto &profile = result.input_profile;
    const int low = std::max(spec.min_world_y, profile.MinY);
    const int high = std::min(spec.max_world_y, profile.MaxY);
    const int band_sections = high < low ? 0 : FloorDiv(high, CHUNK_SIZE) - FloorDiv(low, CHUNK_SIZE) + 1;
    const int profile_sections = profile.IsValid() ? profile.MaxChunkY(CHUNK_SIZE) - profile.MinChunkY(CHUNK_SIZE) + 1 : 0;
    CubatariumLogInfo("AsyncRelightStorage",
                     "job=" + std::to_string(result.job_id) +
                         " epoch=" + std::to_string(result.submitEpoch) +
                         " snapshot_bytes=" + std::to_string(backing.requested) +
                         " result_bytes=" + std::to_string(output.bytes.requested) +
                         " supported=" + std::to_string(backing.supported && output.bytes.supported) +
                         " sources=" + std::to_string(spec.block_positions.size()) +
                         " column_only=" + std::to_string(spec.column_center_only) +
                         " band_sections=" + std::to_string(band_sections) +
                         " profile_sections=" + std::to_string(profile_sections) +
                         " skylight=" + std::to_string(spec.include_skylight) +
                         " air_targets=" + std::to_string(spec.known_air_output_sections.size()) +
                         " sample_targets=" + std::to_string(spec.light_sample_output_sections.size()) +
                         " targets=" + std::to_string(domain.targets) +
                         " immediate_reads=" + std::to_string(domain.immediate_reads) +
                         " sky_reads=" + std::to_string(domain.sky_reads) +
                         " stamp_slots=" + std::to_string(domain.stamp_capacity) +
                         " outputs=" + std::to_string(result.chunks.size()) +
                         " output_slots=" + std::to_string(result.chunks.capacity()) +
                         " certificate=" + std::to_string(bool(result.content_certificate)) +
                         " sky_queue_bytes=" + std::to_string(result.sky_flood_work.peak_queue_requested_bytes) +
                         " block_queue_bytes=" + std::to_string(result.block_flood_work.peak_queue_requested_bytes));
  }

  UAsyncRelightBuilder &Owner;
  std::optional<RelightCaptureInputDomain> Input;
  std::optional<UChunkRelightSnapshot> snapshot;
  NameStorageEnvelope backing;
};

// The slot already pins the snapshot and its builder. Read diagnostics
// before FinishCapture releases it, without copying them into the queue.
struct UAsyncRelightBuilder::Dispatch
{
  const UBlockRegistry *registry;
  uint64_t job_id, submit_epoch;
  std::shared_ptr<WorkSlot> work_slot;
  bool from_world, audit_relight;

  void operator()() const
  {
    const auto &snapshot = *work_slot->snapshot;
    const int captured_full_n = snapshot.GetCapturedFullChunks();
    const int captured_neighbor_light_n = snapshot.GetCapturedNeighborLightChunks();
    const int captured_geometry_halo_n = snapshot.GetCapturedGeometryHaloChunks();
    const int captured_sky_context_n = snapshot.GetCapturedSkyContextChunks();
    const double sky_context_capture_ms = snapshot.GetSkyContextCaptureMs();
    const bool measure = audit_relight || snapshot.GetJobSpec().retry_timing.stale_reads;
    const auto compute_started = measure ? std::chrono::steady_clock::now()
                                               : std::chrono::steady_clock::time_point{};
    if (audit_relight)
    {
      CubatariumLogInfo("RelightAudit",
                        "worker_start job=" + std::to_string(job_id));
    }
    RelightComputeResult result = work_slot->snapshot->Compute(*registry);
    const double compute_ms = !measure ? 0.0 :
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - compute_started)
            .count();
    if (result.retry_spec.retry_timing.stale_reads)
      result.retry_spec.retry_timing.last_compute_ms = static_cast<float>(compute_ms);
    result.job_id = job_id;
    result.submitEpoch = submit_epoch;
    work_slot->FinishCapture(result);
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "worker_done job=" + std::to_string(job_id) +
              " compute_ms=" + std::to_string(compute_ms) + " full=" +
              std::to_string(captured_full_n) + " neighbor_light=" +
              std::to_string(captured_neighbor_light_n) +
              " geometry_halo=" + std::to_string(captured_geometry_halo_n) +
              " inputs_complete=" + std::to_string(result.inputs_complete) +
              " unknown_inputs=" +
              std::to_string(result.unknown_input_chunks) +
              " sky_context=" + std::to_string(captured_sky_context_n) +
              " sky_context_ms=" + std::to_string(sky_context_capture_ms) +
              " chunks=" + std::to_string(result.chunks.size()) +
              " read_set=" + std::to_string(result.read_set.size()) +
              " frontier_unfinished=" +
              std::to_string(result.frontier_unfinished) +
              " sky_seed_candidates=" +
              std::to_string(result.sky_flood_work.candidate_seeds) +
              " sky_seeds=" +
              std::to_string(result.sky_flood_work.queued_seeds) +
              " sky_neighbor_visits=" +
              std::to_string(result.sky_flood_work.neighbor_visits) +
              " sky_saturated_tiles=" +
              std::to_string(result.sky_flood_work.saturated_tiles) +
              " block_seeds=" +
              std::to_string(result.block_flood_work.queued_seeds) +
              " block_neighbor_visits=" +
              std::to_string(result.block_flood_work.neighbor_visits));
      unsigned reported_unknown = 0;
      for (const auto &stamp : result.read_set)
        if ((stamp.readsContent || stamp.readsLight) &&
            !stamp.incarnation &&
            stamp.missingEvidence != MissingChunkEvidence::KnownAir)
        {
          CubatariumLogInfo("RelightUnknownInput",
                            "job=" + std::to_string(job_id) + " coord=(" +
                                std::to_string(stamp.coord.x) + "," +
                                std::to_string(stamp.coord.y) + "," +
                                std::to_string(stamp.coord.z) + ")");
          if (++reported_unknown == 8)
            break;
        }
    }
    work_slot->Owner.PublishResult(std::move(result));
  }
};

void UAsyncRelightBuilder::Submit(Dispatch job, bool run_inline)
{
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  static_assert(!std::_Is_large<std::_Func_impl_no_alloc<Dispatch, void>>);
#endif
  const auto id = job.job_id, epoch = job.submit_epoch;
  try
  {
    // Inline still owns a slot and publishes to the same epoch-checked
    // completion queue. Only the worker scheduling step changes.
    if (run_inline)
    {
      job();
      return;
    }
    if (Pool.TryEnqueue(std::move(job))) return;
  }
  catch (const std::bad_alloc &) {} // The retry node is already registered.
  ReturnUnsubmittedJob(id, epoch);
}

std::optional<UAsyncRelightBuilder::DispatchStorage> UAsyncRelightBuilder::InspectDispatchStorage() const
{
  DispatchStorage out{};
  out.inlineSize = sizeof(Dispatch);
  bool valid = true;
  Pool.InspectPendingJobs([&](const std::function<void()> &fn) {
    const auto *job = fn.target<Dispatch>();
    if (!job || !job->registry || !job->work_slot || &job->work_slot->Owner != this ||
        !job->work_slot->snapshot || !job->work_slot->Input)
    {
      valid = false;
      return;
    }
    if (job->from_world) ++out.world;
    else ++out.precaptured;
  }, [&](JobThreadPoolSnapshot state, size_t bytes) {
    // Cancellation destroys pending slots under the same queue -> capture
    // lock order. A running slot may retire before the worker goes idle.
    const auto credits = UPipelineAdmission::Get().ReadReservations();
    const auto inputs = ReadWorkerInputs();
    out.workers = state.workers;
    out.active = state.active;
    out.queueBytes = bytes;
    out.inputs = inputs.Count();
    if (!state.workers || state.active > state.workers || out.world + out.precaptured != state.pending ||
        out.inputs < state.pending || out.inputs - state.pending > state.active ||
        out.inputs > credits.work_slots || out.inputs > credits.work_slot_limit) valid = false;
  });
  if (!valid) return std::nullopt;
  return out;
}

UAsyncRelightBuilder::UAsyncRelightBuilder(
    std::size_t thread_count, std::shared_ptr<USharedCpuJobPool> shared_pool)
    : WorkerCount(static_cast<int>(
          shared_pool
              ? std::min(ResolveRelightWorkerCount(thread_count),
                         shared_pool->GetWorkerCount())
              : ResolveRelightWorkerCount(thread_count))),
      Pool(std::move(shared_pool), JobPriority::Relight,
           ResolveRelightWorkerCount(thread_count), "Relight")
{
  const int slots = URuntimeTuning::Get().RelightCompletedSlots;
  const std::size_t cap =
      slots > 0 ? static_cast<std::size_t>(slots)
                : static_cast<std::size_t>(WorkerCount * kPipelineSlotsPerWorker);
  SetCompletedCapacity(cap);
}

void UAsyncRelightBuilder::Enqueue(UChunkRelightSnapshot snapshot,
                                   const UBlockRegistry &registry)
{
  snapshot.Data.Spec.Admission = {};
  const uint64_t submit_epoch = Epoch.load(std::memory_order_acquire);
  const uint64_t job_id = snapshot.GetJobId() > 0
                              ? snapshot.GetJobId()
                              : NextJobId.fetch_add(1, std::memory_order_relaxed);
  auto work_slot = WorkSlot::TryAcquire(*this);
  if (!work_slot)
  {
    auto retry = snapshot.GetJobSpec();
    retry.job_id = job_id;
    std::lock_guard<std::mutex> lock(DiscardedSourcesMutex);
    auto next = DiscardedInputs;
    next.Retain(retry.GetAdmission());
    DiscardedJobs.push_back(std::move(retry));
    DiscardedInputs = next;
    return;
  }
  work_slot->BindInput(snapshot.GetAdmittedInputDomain());
  WorkToken work_token = snapshot.GetWorkToken();
  work_token.world_epoch = submit_epoch;
  work_token.domain = WorkDomain::Relight;
  work_token.generation = job_id;
  snapshot.SetSubmitContext(work_token, snapshot.GetDependencyStamp());
  auto retry = snapshot.GetJobSpec();
  retry.job_id = job_id;
  snapshot.SetInputCatalog(registry.GetDefinitionsCatalogSnapshot());
  work_slot->RetainCapture(std::move(snapshot));
  RegisterJob(std::move(retry), submit_epoch,
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count());

  Submit({&registry, job_id, submit_epoch, std::move(work_slot), false, false});
}

AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJob(
    const UBlockWorld &world, RelightJobSpec spec,
    const UBlockRegistry &registry)
{
  spec.Admission = {};
  return EnqueueJobImpl(world, std::move(spec), registry);
}

AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueWorldJob(
    const UBlockWorld &world, RelightJobSpec spec,
    const UBlockRegistry &registry)
{
  return EnqueueJobImpl(world, std::move(spec), registry);
}

AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJobImpl(
    const UBlockWorld &world, RelightJobSpec spec,
    const UBlockRegistry &registry)
{
  auto work_slot = WorkSlot::TryAcquire(*this);
  if (work_slot)
    return EnqueueWithSlot(world, std::move(spec), registry, std::move(work_slot));

  if (!spec.job_id)
    spec.job_id = NextJobId.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(DiscardedSourcesMutex);
  auto next = DiscardedInputs;
  next.Retain(spec.GetAdmission());
  DiscardedJobs.push_back(std::move(spec));
  DiscardedInputs = next;
  return {};
}

bool UAsyncRelightBuilder::SubmitDeferredJob(const UBlockWorld &world,
    const RelightJobSpec &request, uint64_t job_id, const UBlockRegistry &registry)
{
  return SubmitDeferredJobImpl(world,request,job_id,registry,{});
}

bool UAsyncRelightBuilder::SubmitWorldDeferredJob(const UBlockWorld &world,
    const RelightJobSpec &request, uint64_t job_id, const UBlockRegistry &registry,
    RelightRequestAdmission admission, RelightRetryTiming::Clock::time_point deadline)
{
  return SubmitDeferredJobImpl(world, request, job_id, registry, std::move(admission), deadline);
}

bool UAsyncRelightBuilder::SubmitDeferredJobImpl(const UBlockWorld &world,
    const RelightJobSpec &request, uint64_t job_id, const UBlockRegistry &registry,
    RelightRequestAdmission admission, RelightRetryTiming::Clock::time_point deadline)
{
  auto work_slot = WorkSlot::TryAcquire(*this);
  if (!work_slot)
    return false;
  auto spec = request;
  spec.job_id = job_id;
  spec.Admission = std::move(admission);
  EnqueueWithSlot(world, std::move(spec), registry, std::move(work_slot), deadline);
  return true;
}

bool UAsyncRelightBuilder::HasDeferredColumnRequest(const RelightJobSpec &request) const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  std::lock_guard<std::mutex> discarded_lock(DiscardedSourcesMutex);
  return ContainsColumnRelightRequest(DiscardedJobs, request) ||
         ContainsColumnRelightRequest(OverflowJobs, request);
}

AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueWithSlot(
    const UBlockWorld &world, RelightJobSpec spec, const UBlockRegistry &registry,
    std::shared_ptr<WorkSlot> work_slot, RelightRetryTiming::Clock::time_point deadline)
{
  AsyncRelightEnqueueTimings timings;
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto capture_started = std::chrono::steady_clock::now();
  const uint64_t submit_epoch = Epoch.load(std::memory_order_acquire);
  const uint64_t job_id =
      spec.job_id > 0 ? spec.job_id
                      : NextJobId.fetch_add(1, std::memory_order_relaxed);
  spec.job_id = job_id;

  auto snapshot = [&] {
    const auto lock_wait_started = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> capture_lock(gRelightCaptureMutex);
    const auto lock_acquired = std::chrono::steady_clock::now();
    const auto profile = world.GetVerticalProfile();
    const auto *planned = spec.GetAdmission().InputFor(profile);
    work_slot->BindInput(planned ? *planned : RelightCaptureInputDomain::Read(profile, spec));
    auto captured = UChunkRelightSnapshot::Capture(world, spec);
    const auto snapshot_captured = std::chrono::steady_clock::now();
    timings.capture_lock_wait_ms =
        std::chrono::duration<double, std::milli>(lock_acquired -
                                                  lock_wait_started)
            .count();
    timings.snapshot_copy_ms =
        std::chrono::duration<double, std::milli>(snapshot_captured -
                                                  lock_acquired)
            .count();
    return captured;
  }();
  LastCaptureFullN = snapshot.GetCapturedFullChunks();
  LastCaptureNeighborLightN = snapshot.GetCapturedNeighborLightChunks();
  WorkToken work_token;
  work_token.world_epoch = submit_epoch;
  work_token.domain = WorkDomain::Relight;
  work_token.generation = job_id;
  DependencyStamp deps;
  const auto dependency_started = std::chrono::steady_clock::now();
  if (!spec.block_positions.empty())
  {
    const glm::ivec3 chunk =
        UChunkManager::WorldToChunk(spec.block_positions.front());
    work_token.coord = chunk;
    work_token.chunk_incarnation = ChunkIncarnationAt(world, chunk);
    deps = BuildRelightDependencyStamp(world, chunk, registry);
  }
  const auto dependency_complete = std::chrono::steady_clock::now();
  timings.dependency_stamp_ms =
      std::chrono::duration<double, std::milli>(dependency_complete -
                                                dependency_started)
          .count();
  snapshot.SetSubmitContext(work_token, deps);
  const double capture_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - capture_started)
                                .count();
  const int captured_full_n = snapshot.GetCapturedFullChunks();
  const int captured_neighbor_light_n =
      snapshot.GetCapturedNeighborLightChunks();
  const int captured_geometry_halo_n = snapshot.GetCapturedGeometryHaloChunks();
  const int captured_sky_context_n = snapshot.GetCapturedSkyContextChunks();
  const double sky_context_capture_ms = snapshot.GetSkyContextCaptureMs();
  if (audit_relight)
  {
    const glm::ivec3 source = spec.block_positions.empty()
                                  ? glm::ivec3(-1)
                                  : spec.block_positions.front();
    CubatariumLogInfo(
        "RelightAudit",
        "snapshot job=" + std::to_string(job_id) + " source=(" +
            std::to_string(source.x) + "," + std::to_string(source.y) + "," +
            std::to_string(source.z) +
            ") band=" + std::to_string(spec.min_world_y) + ":" +
            std::to_string(spec.max_world_y) +
            " capture_ms=" + std::to_string(capture_ms) +
            " full=" + std::to_string(captured_full_n) +
            " neighbor_light=" + std::to_string(captured_neighbor_light_n) +
            " geometry_halo=" + std::to_string(captured_geometry_halo_n) +
            " sky_context=" + std::to_string(captured_sky_context_n) +
            " sky_context_ms=" + std::to_string(sky_context_capture_ms) +
            " finalize=" + std::to_string(spec.finalize_pending_gate) +
            " draw_gate=" + std::to_string(spec.visible_draw_gate_repair));
  }

  snapshot.SetInputCatalog(registry.GetDefinitionsCatalogSnapshot());
  work_slot->RetainCapture(std::move(snapshot));
  const auto retry_timing = spec.retry_timing;
  RegisterJob(std::move(spec), submit_epoch,
      std::chrono::duration_cast<std::chrono::milliseconds>(
          capture_started.time_since_epoch()).count());

  const auto submit_started = std::chrono::steady_clock::now();
  const bool run_inline = retry_timing.FitsInline(submit_started, deadline) && !GetCompletedSize();
  Submit({&registry, job_id, submit_epoch, std::move(work_slot), true, audit_relight}, run_inline);
  const auto submit_complete = std::chrono::steady_clock::now();
  timings.queue_submit_ms =
      std::chrono::duration<double, std::milli>(submit_complete -
                                                submit_started)
          .count();
  timings.submit_setup_ms =
      std::chrono::duration<double, std::milli>(submit_started -
                                                dependency_complete)
          .count();
  return timings;
}

void UAsyncRelightBuilder::RegisterJob(RelightJobSpec spec, uint64_t submit_epoch,
                                      int64_t submitted_ms)
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  const uint64_t job_id = spec.job_id;
  const auto existing = InFlight.find(job_id);
  if (existing != InFlight.end())
  {
    ActiveInputs.Release(existing->second.retry->GetAdmission());
    ActiveInputs.Retain(spec.GetAdmission());
    *existing->second.retry = std::move(spec);
    existing->second.epoch = submit_epoch;
    existing->second.submitted_ms = submitted_ms;
    return;
  }
  auto next = ActiveInputs;
  next.Retain(spec.GetAdmission());
  RetryObligations.push_back(std::move(spec));
  const auto retry = std::prev(RetryObligations.end());
  try
  {
    InFlight.emplace(job_id, TrackedJob{submit_epoch, submitted_ms, retry});
    ActiveInputs = next;
  }
  catch (...)
  {
    RetryObligations.erase(retry);
    throw;
  }
}

void UAsyncRelightBuilder::ReturnUnsubmittedJob(uint64_t job_id, uint64_t submit_epoch)
{
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  const auto pending = InFlight.find(job_id);
  if (pending == InFlight.end() || pending->second.epoch != submit_epoch)
    return; // Cancellation already transferred this exact submission.
  std::lock_guard<std::mutex> debt_lock(DiscardedSourcesMutex);
  DiscardedInputs.Retain(pending->second.retry->GetAdmission());
  ActiveInputs.Release(pending->second.retry->GetAdmission());
  DiscardedJobs.splice(DiscardedJobs.end(), RetryObligations, pending->second.retry);
  InFlight.erase(pending);
}

std::vector<RelightComputeResult>
UAsyncRelightBuilder::DrainCompleted(int max_per_frame)
{
  // ColdSupply S0: honor Apply budget (Enter/Cruise). DrainAll made Enter×64
  // and Cruise ladder no-ops while MarkRelit hitch still scaled with ready N.
  if (max_per_frame <= 0)
  {
    return {};
  }
  // The queue reserves this batch before removing any entry. Reuse it so a
  // second allocation cannot lose delivery after the entries leave the ring.
  static_assert(std::is_nothrow_move_assignable_v<RelightComputeResult>);
  std::vector<RelightComputeResult> drained;
  std::vector<RelightComputeResult>::iterator kept_end;
  {
    std::lock_guard<std::mutex> lock(InFlightMutex);
    drained = Completed.DrainUpTo(static_cast<std::size_t>(max_per_frame));
    for (const auto &result : drained)
      CompletedInputs.Release(result.retry_spec.GetAdmission());
    const uint64_t current_epoch = Epoch.load(std::memory_order_acquire);
    kept_end = std::remove_if(drained.begin(), drained.end(), [&](const RelightComputeResult &result)
    {
      if (result.submitEpoch != current_epoch)
      {
        DiscardedLate.fetch_add(1, std::memory_order_relaxed);
        // Cancel already transferred this obligation. A late completion must
        // neither duplicate it nor erase a successor reusing the same ID.
        return true;
      }
      const auto submitted = InFlight.find(result.job_id);
      if (submitted != InFlight.end() && submitted->second.epoch == result.submitEpoch)
      {
        if (result.inputs_complete && !result.chunks.empty())
        {
          const double now_ms = std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now().time_since_epoch()).count();
          SampleDeliveryBudget.Observe(now_ms, now_ms - submitted->second.submitted_ms);
        }
        ActiveInputs.Release(submitted->second.retry->GetAdmission());
        RetryObligations.erase(submitted->second.retry);
        InFlight.erase(submitted);
      }
      return false;
    });
  }
  drained.erase(kept_end, drained.end());
  return drained;
}

RelightInputTotals UAsyncRelightBuilder::ReadWorkerInputs() const
{
  std::lock_guard<std::mutex> lock(CaptureStorageMutex);
  return WorkerInputs;
}

UAsyncRelightBuilder::StorageSnapshot UAsyncRelightBuilder::InspectStorage() const
{
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  std::lock_guard<std::mutex> discarded_lock(DiscardedSourcesMutex);
  std::lock_guard<std::mutex> capture_lock(CaptureStorageMutex);
  StorageSnapshot out;
  out.captures = CaptureCount;
  out.capture_backing = {CaptureBytes, TrackRelightCaptureStorage() && CaptureUnmodeled == 0, false};
  out.capture_peak_bytes = CapturePeakBytes;
  out.capture_peak_count = CapturePeakCount;
  StlSourceStorage slots;
  StlSourceStorage completed;
  Completed.InspectStorage([&](size_t count) { slots.Buffer(count, sizeof(RelightComputeResult)); },
                           [&](const RelightComputeResult &result) {
                             ++out.completed;
                             result.AddOutputStorage(completed);
                           });
  out.completed_slots = slots.bytes;
  out.completed_backing = completed.bytes;
  StlSourceStorage retries;
  retries.Hash(InFlight);
  const auto add_retries = [&](const std::list<RelightJobSpec> &jobs) {
    out.retries += jobs.size();
    retries.List(jobs);
    for (const auto &job : jobs)
      job.AddBackingStorage(retries);
  };
  add_retries(RetryObligations);
  add_retries(DiscardedJobs);
  add_retries(OverflowJobs);
  out.retry_storage = retries.bytes;
  return out;
}

bool UAsyncRelightBuilder::HasPendingWork() const
{
  if (!Completed.Empty())
  {
    return true;
  }
  std::lock_guard<std::mutex> lock(InFlightMutex);
  if (!InFlight.empty() || !OverflowJobs.empty()) return true;
  // Admission refusal has no executable owner, but its undelivered exact
  // request must still prevent a false quiescent/readiness observation.
  std::lock_guard<std::mutex> discarded_lock(DiscardedSourcesMutex);
  return !DiscardedJobs.empty();
}

std::size_t UAsyncRelightBuilder::GetOutstandingRequestCount() const
{
  std::lock_guard<std::mutex> owner_lock(InFlightMutex);
  std::lock_guard<std::mutex> discarded_lock(DiscardedSourcesMutex);
  return RetryObligations.size() + OverflowJobs.size() + DiscardedJobs.size();
}

double UAsyncRelightBuilder::GetLightSampleHorizonSeconds() const
{
  const double now_ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
  return SampleDeliveryBudget.HorizonSeconds(now_ms, GetOldestInFlightAgeMs());
}

int UAsyncRelightBuilder::GetInFlightCount() const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  return static_cast<int>(InFlight.size());
}

bool UAsyncRelightBuilder::HasInFlightJob(uint64_t job_id) const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  return InFlight.count(job_id) != 0;
}

double UAsyncRelightBuilder::GetOldestInFlightAgeMs() const
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  if (InFlight.empty())
  {
    return 0.0;
  }
  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t oldest = now_ms;
  for (const auto &entry : InFlight)
  {
    oldest = std::min(oldest, entry.second.submitted_ms);
  }
  return static_cast<double>(now_ms - oldest);
}

void UAsyncRelightBuilder::WaitIdle() { Pool.WaitIdle(); }

bool UAsyncRelightBuilder::WaitIdleFor(const std::chrono::milliseconds timeout)
{
  return Pool.WaitIdleFor(timeout);
}

void UAsyncRelightBuilder::CancelPending()
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  SampleDeliveryBudget.Reset();
  Epoch.fetch_add(1, std::memory_order_acq_rel);
  Pool.CancelPendingJobs();
  {
    std::lock_guard<std::mutex> src_lock(DiscardedSourcesMutex);
    DiscardedInputs.TransferFrom(ActiveInputs);
    DiscardedJobs.splice(DiscardedJobs.end(), RetryObligations);
    InFlight.clear();
  }
  const uint64_t current_epoch = Epoch.load(std::memory_order_acquire);
  const std::size_t removed = Completed.EraseIf([&](const RelightComputeResult &result) {
    if (result.submitEpoch == current_epoch) return false;
    CompletedInputs.Release(result.retry_spec.GetAdmission());
    return true;
  });
  DiscardedLate.fetch_add(removed, std::memory_order_relaxed);
}

std::vector<glm::ivec3> UAsyncRelightBuilder::TakeDiscardedSourcePositions()
{
  std::vector<glm::ivec3> out;
  for (auto &spec : TakeDiscardedJobs())
    out.insert(out.end(), spec.block_positions.begin(), spec.block_positions.end());
  return out;
}

std::vector<RelightJobSpec> UAsyncRelightBuilder::TakeDiscardedJobs()
{
  std::lock_guard<std::mutex> lock(DiscardedSourcesMutex);
  auto taken = TakeRetrySpecs(DiscardedJobs);
  if (DiscardedJobs.empty()) DiscardedInputs = {};
  return taken;
}

void UAsyncRelightBuilder::PublishResult(RelightComputeResult &&result)
{
  static_assert(std::is_nothrow_move_constructible_v<RelightComputeResult>);
  static_assert(std::is_nothrow_move_assignable_v<RelightComputeResult>);
  std::lock_guard<std::mutex> lock(InFlightMutex);
  if (result.submitEpoch != Epoch.load(std::memory_order_acquire))
  {
    // A cancelled result cannot displace an accepted result in a newer epoch.
    DiscardedLate.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  try
  {
    CompletedInputs.Retain(result.retry_spec.GetAdmission());
    Completed.PushRetiringOldest(std::move(result), [this](const auto &dropped) noexcept {
      RecordOverflowLocked(dropped);
    });
  }
  catch (const std::bad_alloc &)
  {
    // A lossless ring that cannot grow keeps its ready results. The incoming
    // result still owns its admission record and can transfer it to retry.
    RecordOverflowLocked(result);
  }
}

void UAsyncRelightBuilder::SetCompletedCapacity(std::size_t cap)
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  Completed.SetCapacityRetiring((std::min)(cap, kMaxCompletedSlots), [this](const auto &dropped) noexcept {
    RecordOverflowLocked(dropped);
  });
}

void UAsyncRelightBuilder::RecordOverflowLocked(const RelightComputeResult &dropped) noexcept
{
  CompletedInputs.Release(dropped.retry_spec.GetAdmission());
  const auto found = InFlight.find(dropped.job_id);
  if (found == InFlight.end() ||
      found->second.epoch != dropped.submitEpoch)
    return; // Already transferred by cancel, or belongs to an older epoch.
  OverflowInputs.Retain(found->second.retry->GetAdmission());
  ActiveInputs.Release(found->second.retry->GetAdmission());
  OverflowJobs.splice(OverflowJobs.end(), RetryObligations, found->second.retry);
  InFlight.erase(found);
}

std::vector<glm::ivec3> UAsyncRelightBuilder::TakeOverflowSourcePositions()
{
  std::vector<glm::ivec3> out;
  for (auto &spec : TakeOverflowJobs())
    out.insert(out.end(), spec.block_positions.begin(), spec.block_positions.end());
  return out;
}

std::vector<RelightJobSpec> UAsyncRelightBuilder::TakeOverflowJobs()
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  auto taken = TakeRetrySpecs(OverflowJobs);
  if (OverflowJobs.empty()) OverflowInputs = {};
  return taken;
}

void UAsyncRelightBuilder::TransferDiscardedJobs(RelightRetryQueue &destination)
{
  std::lock_guard<std::mutex> lock(DiscardedSourcesMutex);
  destination.AppendOwned(DiscardedJobs, DiscardedInputs);
}

void UAsyncRelightBuilder::TransferOverflowJobs(RelightRetryQueue &destination)
{
  std::lock_guard<std::mutex> lock(InFlightMutex);
  destination.AppendOwned(OverflowJobs, OverflowInputs);
}

} // namespace cutum
