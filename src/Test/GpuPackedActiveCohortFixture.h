#pragma once

#include "Test/GpuPackedActiveWorkerFixture.h"
#if defined(_WIN32)
#include <windows.h>
#endif

namespace cutum::gpu_packed_active_cohort_fixture
{
namespace single = gpu_packed_active_worker_fixture;
namespace packed = gpu_packed_host_phase_fixture;
using packed::Check;
using packed::Driver;
using single::Address;
using single::GeometryAllocations;
using single::NowNs;
using single::WorkerReceipt;
using single::WriteCoord;
using single::WriteGeometry;
using ReservationSnapshot = UPipelineAdmission::ReservationSnapshot;
using TaskSnapshot = UAllocationCountingResource::Snapshot;

inline uint64_t OsThread()
{
#if defined(_WIN32)
  return ::GetCurrentThreadId();
#else
  return 0;
#endif
}

struct HeldOwner
{
  WorkerReceipt receipt;
  uint64_t thread{};
};

class CohortHold
{
public:
  CohortHold(UAsyncMeshBuilder &builder, const std::array<glm::ivec3, 2> &coordinates)
      : Builder(builder), Coordinates(coordinates)
  {
    if (Current || packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire))
      std::abort();
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&Observe, std::memory_order_release);
  }

  ~CohortHold()
  {
    Release();
    if (!Builder.WaitIdleFor(std::chrono::seconds(5)))
      std::abort();
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  bool Wait(std::array<HeldOwner, 2> &out)
  {
    std::unique_lock lock(Mutex);
    if (!Gate.wait_for(lock, std::chrono::seconds(5), [&] { return Owners[0].thread && Owners[1].thread; }))
      return false;
    out = Owners;
    return true;
  }

  uint64_t Release()
  {
    std::lock_guard lock(Mutex);
    if (!Released)
    {
      Released = NowNs();
      Gate.notify_all();
    }
    return Released;
  }

private:
  UAsyncMeshBuilder &Builder;
  std::array<glm::ivec3, 2> Coordinates;
  std::mutex Mutex;
  std::condition_variable Gate;
  std::array<HeldOwner, 2> Owners{};
  uint64_t Released{};
  static inline CohortHold *Current{};

  static void Observe(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                      const MeshBuildResult &mesh) noexcept
  {
    auto &self = *Current;
    if (&builder != &self.Builder)
      return;
    const auto origin = std::find(self.Coordinates.begin(), self.Coordinates.end(), mesh.coord);
    if (origin == self.Coordinates.end())
      std::abort();
    HeldOwner held{single::ReadWorkerReceipt(builder, snapshot, mesh), OsThread()};
    std::unique_lock lock(self.Mutex);
    auto &target = self.Owners[static_cast<size_t>(origin - self.Coordinates.begin())];
    if (target.thread || !held.thread)
      std::abort();
    held.receipt.hold_ns = NowNs();
    target = held;
    self.Gate.notify_all();
    if (!self.Gate.wait_for(lock, std::chrono::seconds(10), [&] { return self.Released != 0; }))
      std::abort();
  }
};

struct TaskCharge
{
  size_t bytes{}, allocations{};
};

struct Handoff
{
  uintptr_t credit_id{};
  size_t credit_bytes{};
  GeometryAllocations geometry;
};

inline void WriteHeld(std::ostream &out, const HeldOwner &owner, const TaskCharge &task, size_t source_upper)
{
  const auto &h = owner.receipt;
  out << "{\"owner_thread\":" << owner.thread << ",\"worker\":" << h.worker << ",\"job\":" << h.job
      << ",\"coord\":";
  WriteCoord(out, h.coord);
  out << ",\"world_epoch\":" << h.world_epoch << ",\"capture_generation\":" << h.capture_generation
      << ",\"source_revision\":" << h.source_revision << ",\"submit_epoch\":" << h.submit_epoch
      << ",\"snapshot_id\":" << h.snapshot << ",\"snapshot_bytes\":" << h.snapshot_bytes
      << ",\"task_bytes\":" << task.bytes << ",\"task_allocations\":" << task.allocations
      << ",\"source_upper\":" << source_upper << ",\"geometry_bytes\":" << h.geometry_bytes
      << ",\"cross_owner\":" << h.cross_owner << ",\"cross_bytes\":" << h.cross_bytes
      << ",\"cross_entries\":" << h.cross_entries << ",\"allocations\":";
  WriteGeometry(out, h.geometry);
  out << ",\"catalog\":" << h.catalog << ",\"geometry_catalog\":" << h.geometry_catalog
      << ",\"world_geometry\":" << h.world_geometry
      << ",\"render_light_present\":" << (h.render_light_present ? "true" : "false")
      << ",\"result_credit_present\":" << (h.result_credit_present ? "true" : "false")
      << ",\"retry_owner\":" << h.retry_owner << ",\"hold_ns\":" << h.hold_ns
      << ",\"allocation_epoch\":" << h.allocations.epoch << '}';
}

inline void WriteSettled(std::ostream &out, uint64_t time_ns, uint64_t render_thread,
                         const HeldOwner &shared, const observation::Counts &memory,
                         const TaskSnapshot &task, const TaskSnapshot &before_task,
                         const ReservationSnapshot &credit, const ReservationSnapshot &before_credit)
{
  out << "{\"time_ns\":" << time_ns << ",\"allocation_epoch\":" << memory.epoch
      << ",\"live_bytes\":" << memory.live << ",\"attempts\":" << memory.attempts
      << ",\"blocks\":" << memory.blocks << ",\"task_bytes\":" << task.live_bytes
      << ",\"task_allocations\":" << task.live_allocations << ",\"third_party_task_bytes\":" << before_task.live_bytes
      << ",\"third_party_task_allocations\":" << before_task.live_allocations << ",\"work_slots\":" << credit.work_slots
      << ",\"snapshot_reservation_bytes\":" << credit.snapshot_bytes << ",\"result_reservation_bytes\":" << credit.result_bytes
      << ",\"gpu_reservation_bytes\":" << credit.gpu_pending_bytes << ",\"pre_cohort_work_slots\":" << before_credit.work_slots
      << ",\"pre_cohort_snapshot_bytes\":" << before_credit.snapshot_bytes
      << ",\"pre_cohort_result_bytes\":" << before_credit.result_bytes
      << ",\"pre_cohort_gpu_bytes\":" << before_credit.gpu_pending_bytes
      << ",\"shared_catalog\":" << shared.receipt.catalog << ",\"shared_world_geometry\":" << shared.receipt.world_geometry
      << ",\"render_thread\":" << render_thread << '}';
}

inline void WriteHandoff(std::ostream &out, const HeldOwner &held, const Handoff &handoff)
{
  const auto &h = held.receipt;
  out << "{\"job\":" << h.job << ",\"coord\":";
  WriteCoord(out, h.coord);
  out << ",\"world_epoch\":" << h.world_epoch << ",\"capture_generation\":" << h.capture_generation
      << ",\"source_revision\":" << h.source_revision << ",\"completion_credit_id\":" << handoff.credit_id
      << ",\"completion_credit_bytes\":" << handoff.credit_bytes << ",\"completion_allocations\":";
  WriteGeometry(out, handoff.geometry);
  out << '}';
}

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings, const std::filesystem::path &output_path)
{
  std::error_code directory_error;
  if (!output_path.parent_path().empty())
    std::filesystem::create_directories(output_path.parent_path(), directory_error);
  expect(!directory_error, "the cohort receipt directory is available");
  std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
  expect(output.is_open(), "the cohort owns its dedicated JSONL receipt");

  const auto render_thread = OsThread();
  const glm::ivec3 packed_coord(0);
  const std::array<glm::ivec3, 2> origins{glm::ivec3(2, 0, 0), glm::ivec3(-2, 0, 0)};
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.ReadReservations();
  const auto source_upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
  expect(render_thread && source_upper.supported && !source_upper.overflow && source_upper.requested,
         "the cohort has the pinned Windows requested-heap profile and an actual render thread");

  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  const auto solid = gpu_packed_async_range_fixture::kSolid;
  world.SetBlock({8, 8, 8}, solid);
  for (auto origin : origins)
    world.SetBlock(origin * CHUNK_SIZE + glm::ivec3(4), solid);

  UGpuGreedyMesher backend;
  std::optional<UChunkMeshCache> cache_owner(std::in_place);
  auto &cache = *cache_owner;
  cache.SetMesherBackend(&backend);
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMeshRebuildFocus(packed_coord, 4, 1);
  CacheAccess::PrepareActiveCohortWorkers(cache);
  CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + 2);
  auto &builder = CacheAccess::ActiveWorkerBuilder(cache);
  auto &pipeline = *cache.GetGpuMeshPipeline();
  auto &allocator = pipeline.GetAllocator();
  expect(builder.GetWorkerCount() == 2, "the test pool supplies two existing experimental worker slots");
  UFlatLightingPipeline flat;
  const auto admit_packed = [&] {
    cache.MarkDirtyPriority(packed_coord);
    flat.FillAllLoadedChunks(world);
    auto captured = CacheAccess::CaptureOwned(cache, world, packed_coord);
    auto &demand = cache.GetRenderDemandStore();
    const auto &chunk = *world.GetChunkManager().GetChunk(packed_coord);
    demand.NoteDemand(packed_coord, captured.sourceRevision, chunk.GetLightFieldRevision(),
                      0, 1.0, captured.sourceWorldEpoch, chunk.GetIncarnation());
    demand.NoteLightCalculationSettled(packed_coord, captured.sourceWorldEpoch, chunk.GetIncarnation(),
                                      chunk.GetLightFieldRevision(), chunk.GetBlockIdRevision());
    expect(CacheAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(captured), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "the actual two-worker cache admits the real packed job");
    cache.DrainAsyncMeshResults(world, registry, 1);
    expect(cache.GetPendingGpuAppliesCount() == 1, "one packed cache packet is pending");
  };
  admit_packed();
  for (int step = 0; step < 8 && cache.GetPendingGpuAppliesCount(); ++step)
  {
    CacheAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const auto previous_count = cache.GetPublishCount(packed_coord);
  const auto *previous = allocator.GetSlot(packed_coord);
  expect(previous_count == 1 && previous && previous->still_live_draw &&
             cache.HasLiveGpuDraw(packed_coord), "one packed predecessor stays published");
  const auto prior_index = static_cast<int>(previous->OffsetQuads / UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
  const auto prior_generation = previous->generation;
  const auto prior_faces = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
  gpu_packed_async_range_fixture::BuildTopWindow(world, packed_coord);
  admit_packed();
  gpu_packed_sync_finish_fixture::FinishProbe finish(
      gpu_packed_sync_finish_fixture::FinishProbe::Mode::ObserveRanges, 0);
  const auto &pending = CacheAccess::PackedRangePending(cache);
  const auto packed_job = pending.stageTrace.job_id;
  const auto world_epoch = pending.snapshot.sourceWorldEpoch;
  CacheAccess::KickOnly(cache, registry);
  expect(CacheAccess::AdvancePackedToKicked(cache, registry),
         "the pending packed ticket has a real quad fence");
  glFinish();
  const auto staging = pending.ticket.slotKey;
  const auto *palette = pending.ticket.blockPalette.data();

  std::array<ChunkMeshSnapshot, 2> captures;
  std::array<uint64_t, 2> revisions{}, generations{};
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  uintptr_t world_geometry{};
  for (size_t i = 0; i < origins.size(); ++i)
  {
    cache.MarkDirtyPriority(origins[i]);
    captures[i] = CacheAccess::CaptureOwned(cache, world, origins[i]);
    revisions[i] = captures[i].sourceRevision;
    generations[i] = captures[i].sourceCaptureGeneration;
    const auto token = Address(captures[i].worldGeometryIdentity.get());
    expect(catalog && token && (i == 0 || token == world_geometry) &&
               captures[i].sourceWorldEpoch == world_epoch && world_epoch &&
               revisions[i] && generations[i] && !captures[i].renderLight,
           "the distinct stock captures pin one known current shared catalog and world token");
    world_geometry = token;
  }
  const auto before_task = builder.InspectTaskStorage();
  const auto before_credit = credits.ReadReservations();
  expect(!before_task.live_bytes && !before_task.live_allocations,
         "no earlier task backing contaminates the isolated cohort");
  Driver driver(output);
  driver.expect = expect;
  driver.pipeline = &pipeline;
  driver.job = packed_job;
  driver.SeedTicket(pending.ticket);

  std::array<HeldOwner, 2> held;
  std::array<TaskCharge, 2> charges;
  std::array<Handoff, 2> handoffs;
  std::array<uint64_t, 2> phase_begin{}, phase_end{};
  TaskSnapshot settled_task;
  ReservationSnapshot settled_credit{};
  observation::Counts settled_memory;
  size_t completed_before_drain{};
  uint64_t settled_ns{}, release_ns{};
  std::optional<observation::Scope> observed;
  {
    CohortHold hold(builder, origins);
    catalog_queue_test::Gate first_start, second_start;
    const single::ReleaseStart release_first{first_start}, release_second{second_start};
    CacheAccess::HoldActiveWorkerStart(builder, first_start);
    CacheAccess::HoldActiveWorkerStart(builder, second_start);
    auto task_before_enqueue = before_task;
    for (size_t i = 0; i < origins.size(); ++i)
    {
      expect(builder.EnqueueDetailed(std::move(captures[i]), registry, true) == MeshEnqueueResult::Accepted,
             "each stock task is truly queued before either begins and before observation");
      const auto now = builder.InspectTaskStorage();
      expect(now.live_bytes > task_before_enqueue.live_bytes &&
                 now.live_allocations == task_before_enqueue.live_allocations + 1,
             "each exact enqueue adds one independently identified counted task");
      charges[i] = {now.live_bytes - task_before_enqueue.live_bytes,
                    now.live_allocations - task_before_enqueue.live_allocations};
      task_before_enqueue = now;
    }
    observed.emplace();
    first_start.Release();
    second_start.Release();
    expect(hold.Wait(held), "both owner threads reach the real pre-credit boundary");
    settled_memory = observation::Snapshot();
    settled_task = builder.InspectTaskStorage();
    settled_credit = credits.ReadReservations();
    settled_ns = NowNs();

    const auto &first = held[0].receipt;
    const auto &second = held[1].receipt;
    expect(held[0].thread != held[1].thread && held[0].thread != render_thread &&
               held[1].thread != render_thread && first.job && second.job && packed_job &&
               first.job != second.job && first.job != packed_job && second.job != packed_job &&
               first.snapshot != second.snapshot && first.retry_owner != second.retry_owner &&
               first.cross_owner != second.cross_owner,
           "two distinct actual worker execution threads and job-owned captures form the cohort");
    std::array<uintptr_t, 6> geometry_ids{};
    size_t geometry_bytes = 0, snapshot_bytes = 0;
    for (size_t i = 0; i < held.size(); ++i)
    {
      const auto &worker = held[i].receipt;
      size_t named = worker.cross_bytes;
      for (size_t j = 0; j < worker.geometry.size(); ++j)
      {
        geometry_ids[i * worker.geometry.size() + j] = worker.geometry[j].id;
        named += worker.geometry[j].bytes;
      }
      expect(worker.worker == Address(&builder) && worker.coord == origins[i] &&
                 worker.world_epoch == world_epoch && worker.capture_generation == generations[i] &&
                 worker.source_revision == revisions[i] && worker.hold_ns && worker.hold_ns < settled_ns &&
                 worker.catalog == Address(catalog.get()) && worker.geometry_catalog == worker.catalog &&
                 worker.world_geometry == world_geometry && !worker.render_light_present &&
                 !worker.result_credit_present && !worker.cross_entries && worker.allocations.active &&
                 worker.allocations.epoch == settled_memory.epoch && worker.snapshot && worker.retry_owner &&
                 worker.geometry_bytes == named && named && named <= source_upper.requested &&
                 charges[i].bytes >= worker.snapshot_bytes && charges[i].allocations == 1,
             "each typed owning-thread packet identifies its exact job, capture, aliases and disjoint named children");
      geometry_bytes += named;
      snapshot_bytes += worker.snapshot_bytes;
    }
    std::sort(geometry_ids.begin(), geometry_ids.end());
    expect(geometry_ids.front() && std::adjacent_find(geometry_ids.begin(), geometry_ids.end()) == geometry_ids.end() &&
               settled_memory.active && settled_memory.live == geometry_bytes &&
               settled_task.live_bytes == charges[0].bytes + charges[1].bytes &&
               settled_task.live_allocations == charges[0].allocations + charges[1].allocations &&
               settled_credit.work_slots == before_credit.work_slots + held.size() &&
               settled_credit.snapshot_bytes == before_credit.snapshot_bytes + snapshot_bytes &&
               settled_credit.result_bytes == before_credit.result_bytes &&
               settled_credit.gpu_pending_bytes == before_credit.gpu_pending_bytes,
           "the both-held census equals the exact geometry union and two tracked PMR task allocations");
    {
      const single::RenderObserver render(driver);
      phase_begin[0] = NowNs();
      CacheAccess::DrainPacked(cache, world, registry);
      phase_end[0] = NowNs();
      const auto prior_after = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
      expect(driver.used == 1 && driver.witness[0].after.outcome == packed_host_phase::Outcome::AllocationDeferred &&
                 cache.GetPendingGpuAppliesCount() == 1 && &CacheAccess::PackedRangePending(cache) == &pending &&
                 pending.stageTrace.job_id == packed_job && pending.ticket.blockPalette.data() == palette &&
                 allocator.OwnsStagingSlot(staging) && pipeline.OwnsReadbackSlot(pending.ticket) &&
                 cache.GetPublishCount(packed_coord) == previous_count && allocator.GetSlot(packed_coord) == previous &&
                 previous->generation == prior_generation && previous->still_live_draw &&
                 std::memcmp(prior_faces.data(), prior_after.data(), sizeof(prior_faces)) == 0,
             "the actual first range refusal preserves the same ticket and packed predecessor bytes");
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = SIZE_MAX;
      }
      phase_begin[1] = NowNs();
      CacheAccess::DrainPacked(cache, world, registry);
      phase_end[1] = NowNs();
    }
    expect(driver.used == 2 && driver.witness[1].after.outcome == packed_host_phase::Outcome::Ready &&
               driver.witness[1].has_delivery && cache.GetPendingGpuAppliesCount() == 0 &&
               cache.GetPublishCount(packed_coord) == previous_count + 1 &&
               cache.HasLiveGpuDraw(packed_coord) && cache.IsPublishedMeshCurrentForInputs(packed_coord, world) &&
               !previous->allocated && glGetError() == GL_NO_ERROR,
           "one same-ticket packed successor reaches current publication while the two workers remain held");
    const auto &refused = driver.witness[0];
    const auto &ready = driver.witness[1];
    for (const auto *phase : {&refused, &ready})
      expect(phase->after.range_kind == packed_host_phase::RangeKind::Ordinary &&
                 phase->before.worker == Address(&builder) && phase->before.world_epoch == world_epoch &&
                 phase->before.worker_in_flight == held.size() && phase->before.worker_completed == 0 &&
                 phase->before.worker_ready.requested == 0 && phase->before.worker_task_bytes == settled_task.live_bytes &&
                 phase->start.active && phase->start.epoch == settled_memory.epoch &&
                 phase->stop.epoch == settled_memory.epoch && phase->start.live == settled_memory.live &&
                 phase->before.staging_index == staging.Index() && phase->before.staging_generation == staging.Generation() &&
                 phase->before.candidate.id == Address(palette),
             "each packed phase observes both workers and the original ticket in the same live allocation epoch");
    expect(refused.stop.refusals == refused.start.refusals + 1 &&
               refused.stop.attempts == refused.start.attempts + 1 &&
               refused.stop.max_request == 32 * sizeof(GpuBlockDrawRange) &&
               refused.stop.live == refused.start.live && refused.stop.peak == refused.start.live &&
               ready.stop.refusals == ready.start.refusals &&
               ready.stop.peak - ready.start.live == 120 * sizeof(GpuBlockDrawRange),
           "refusal and ready ranges have the accepted actual differentials over the unreset held heap");
    driver.ValidateTransfer(ready);

    release_ns = hold.Release();
    expect(settled_ns < phase_begin[0] && phase_end[0] < phase_begin[1] &&
               phase_end[1] < release_ns && builder.WaitIdleFor(std::chrono::seconds(5)),
           "both holds cover both packed phases before the two CPU tasks complete");
    completed_before_drain = builder.GetCompletedSize();
    expect(completed_before_drain == held.size(), "both actual CPU owners enter the completion queue");
    for (size_t i = 0; i < held.size(); ++i)
    {
      const auto before_result_bytes = credits.ResultPendingBytes();
      size_t index{};
      {
        const auto drained = builder.DrainCompleted(1);
        expect(drained.size() == 1, "one real owner is handed off per completion drain");
        const auto &result = drained.front();
        const auto origin = std::find(origins.begin(), origins.end(), result.coord);
        expect(origin != origins.end(), "the drained result belongs to an observed cohort coordinate");
        index = static_cast<size_t>(origin - origins.begin());
        const auto &source = held[index].receipt;
        auto &handoff = handoffs[index];
        expect(!handoff.credit_id && result.jobId == source.job && result.sourceWorldEpoch == source.world_epoch &&
                   result.sourceCaptureGeneration == source.capture_generation &&
                   result.sourceRevision == source.source_revision && !result.GpuExtractPending &&
                   !result.PendingSnapshot && result.ResultCredit && result.ResultCredit->Held(),
               "the handed-off result preserves its exact original CPU job and owns one new real credit");
        handoff.geometry = single::ObserveGeometry(result);
        handoff.credit_id = Address(result.ResultCredit.get());
        expect(handoff.geometry == source.geometry, "each handed-off CPU result preserves its exact live geometry allocations");
      }
      const auto after_result_bytes = credits.ResultPendingBytes();
      expect(before_result_bytes > after_result_bytes, "retiring this exact caller-owned result refunds its credit");
      handoffs[index].credit_bytes = before_result_bytes - after_result_bytes;
    }
  }
  const auto retired_task = builder.InspectTaskStorage();
  const auto retired_queue = builder.GetRetryStorageSnapshot();
  const auto retired_credit = credits.ReadReservations();
  expect(handoffs[0].credit_id && handoffs[1].credit_id && handoffs[0].credit_id != handoffs[1].credit_id &&
             retired_task.live_bytes == before_task.live_bytes && retired_task.live_allocations == before_task.live_allocations &&
             retired_queue.in_flight_count == 0 && retired_queue.completed_count == 0 &&
             retired_credit.result_bytes == baseline.result_bytes && retired_credit.snapshot_bytes == baseline.snapshot_bytes &&
             retired_credit.gpu_pending_bytes == baseline.gpu_pending_bytes && retired_credit.work_slots == baseline.work_slots,
         "both distinct result owners, task allocations and reservations retire to the original census");
  cache_owner.reset();
  const auto retired_memory = observation::Snapshot();
  observed.reset();
  expect(retired_memory.active && retired_memory.epoch == settled_memory.epoch &&
             retired_memory.live == 0 && retired_memory.blocks == 0,
         "the same ordinary allocation epoch reaches zero after retiring the exact cache and cohort");

  output << "{\"schema\":\"packed-active-cohort.v1\",\"packed_coord\":";
  WriteCoord(output, packed_coord);
  output << ",\"holds\":[";
  WriteHeld(output, held[0], charges[0], source_upper.requested);
  output << ',';
  WriteHeld(output, held[1], charges[1], source_upper.requested);
  output << "],\"settled\":";
  WriteSettled(output, settled_ns, render_thread, held[0], settled_memory, settled_task, before_task,
               settled_credit, before_credit);
  output << ",\"phases\":[";
  single::WritePhase(driver, driver.witness[0], phase_begin[0], phase_end[0]);
  output << ',';
  single::WritePhase(driver, driver.witness[1], phase_begin[1], phase_end[1]);
  output << "],\"retired\":{\"release_ns\":" << release_ns << ",\"allocation_epoch\":" << retired_memory.epoch
         << ",\"completion_count\":" << handoffs.size() << ",\"completed_before_drain\":" << completed_before_drain
         << ",\"handoffs\":[";
  WriteHandoff(output, held[0], handoffs[0]);
  output << ',';
  WriteHandoff(output, held[1], handoffs[1]);
  output << "],\"task_bytes\":" << retired_task.live_bytes << ",\"task_allocations\":" << retired_task.live_allocations
         << ",\"in_flight\":" << retired_queue.in_flight_count << ",\"completed\":" << retired_queue.completed_count
         << ",\"result_bytes\":" << retired_credit.result_bytes
         << ",\"snapshot_bytes\":" << retired_credit.snapshot_bytes << ",\"gpu_bytes\":" << retired_credit.gpu_pending_bytes
         << ",\"work_slots\":" << retired_credit.work_slots << ",\"baseline_result_bytes\":" << baseline.result_bytes
         << ",\"baseline_snapshot_bytes\":" << baseline.snapshot_bytes
         << ",\"baseline_gpu_bytes\":" << baseline.gpu_pending_bytes << ",\"baseline_work_slots\":" << baseline.work_slots
         << ",\"live_bytes\":" << retired_memory.live << ",\"live_blocks\":" << retired_memory.blocks << "}}\n";
  output.flush();
  expect(output.good(), "the dedicated two-thread cohort receipt was written");
  std::cout << "packed_active_cohort_observer atomic_sink_bytes=" << sizeof(packed_host_phase::ObserveStockCpuWorker)
            << " fixture_selection_pointer_bytes=" << sizeof(void *) << " held_owner_bytes=" << sizeof(HeldOwner)
            << " hold_gate_bytes=" << sizeof(CohortHold) << " render_recorder_bytes=" << sizeof(Driver) << '\n';
}
} // namespace cutum::gpu_packed_active_cohort_fixture
