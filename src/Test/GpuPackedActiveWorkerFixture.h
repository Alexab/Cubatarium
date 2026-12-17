#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Test/CatalogQueueOwnersCommon.h"
#include "Test/GpuPackedHostPhaseFixture.h"
#include <condition_variable>

namespace cutum::gpu_packed_active_worker_fixture
{
namespace packed = gpu_packed_host_phase_fixture;
using packed::Check;
using packed::Driver;
using packed::Witness;

inline uint64_t NowNs()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <class Value>
uintptr_t Address(const Value *pointer)
{
  return reinterpret_cast<uintptr_t>(pointer);
}

struct VectorBacking
{
  uintptr_t id{};
  size_t capacity{}, element_bytes{}, bytes{};

  bool operator==(const VectorBacking &other) const
  {
    return id == other.id && capacity == other.capacity &&
           element_bytes == other.element_bytes && bytes == other.bytes;
  }
};

template <class Element>
VectorBacking ObserveVector(const std::vector<Element> &values)
{
  StlSourceStorage storage;
  storage.VectorBacking(values);
  return {Address(values.data()), values.capacity(), sizeof(Element), storage.bytes.requested};
}

using GeometryAllocations = std::array<VectorBacking, 3>;

inline GeometryAllocations ObserveGeometry(const MeshBuildResult &mesh)
{
  if (mesh.batches.size() != 1)
    return {};
  const auto &batch = mesh.batches.front();
  return {ObserveVector(mesh.batches), ObserveVector(batch.vertices), ObserveVector(batch.indices)};
}

struct WorkerReceipt
{
  uintptr_t worker{}, snapshot{}, catalog{}, geometry_catalog{}, world_geometry{}, retry_owner{}, cross_owner{};
  uint64_t job{}, world_epoch{}, capture_generation{}, source_revision{}, submit_epoch{}, hold_ns{};
  glm::ivec3 coord{0};
  size_t snapshot_bytes{}, task_bytes{}, task_allocations{}, geometry_bytes{}, cross_bytes{}, cross_entries{};
  GeometryAllocations geometry;
  observation::Counts allocations;
  UPipelineAdmission::ReservationSnapshot credits{};
  bool render_light_present{}, result_credit_present{};
};

inline WorkerReceipt ReadWorkerReceipt(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                                       const MeshBuildResult &mesh)
{
  WorkerReceipt receipt;
  receipt.worker = Address(&builder);
  receipt.snapshot = Address(&snapshot);
  receipt.snapshot_bytes = sizeof(snapshot);
  receipt.catalog = Address(mesh.InputCatalog.get());
  receipt.geometry_catalog = Address(mesh.GeometryInputs.catalog.get());
  receipt.world_geometry = Address(snapshot.worldGeometryIdentity.get());
  receipt.retry_owner = Address(mesh.RetryAllowed.get());
  receipt.job = mesh.jobId;
  receipt.world_epoch = mesh.sourceWorldEpoch;
  receipt.capture_generation = mesh.sourceCaptureGeneration;
  receipt.source_revision = mesh.sourceRevision;
  receipt.submit_epoch = mesh.submitEpoch;
  receipt.coord = mesh.coord;
  receipt.cross_owner = Address(&mesh.crossCenters);
  receipt.cross_entries = mesh.crossCenters.size();
  receipt.geometry = ObserveGeometry(mesh);
  StlSourceStorage cross, geometry;
  cross.Hash(mesh.crossCenters);
  receipt.cross_bytes = cross.bytes.requested;
  AddMeshCpuBacking(geometry, mesh.batches, mesh.crossCenters);
  receipt.geometry_bytes = geometry.bytes.requested;
  receipt.render_light_present = snapshot.renderLight || mesh.RenderLight;
  receipt.result_credit_present = bool(mesh.ResultCredit);
  const auto task = builder.InspectTaskStorage();
  receipt.task_bytes = task.live_bytes;
  receipt.task_allocations = task.live_allocations;
  receipt.allocations = observation::Snapshot();
  receipt.credits = UPipelineAdmission::Get().ReadReservations();
  return receipt;
}

class WorkerHold
{
public:
  explicit WorkerHold(UAsyncMeshBuilder &builder) : Builder(builder)
  {
    if (Current || packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire))
      std::abort();
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&Observe, std::memory_order_release);
  }

  ~WorkerHold()
  {
    Release();
    if (!Builder.WaitIdleFor(std::chrono::seconds(5)))
      std::abort();
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  bool Wait(WorkerReceipt &out)
  {
    std::unique_lock lock(Mutex);
    if (!Gate.wait_for(lock, std::chrono::seconds(5), [&] { return Entered; }))
      return false;
    out = Receipt;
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
  std::mutex Mutex;
  std::condition_variable Gate;
  WorkerReceipt Receipt;
  bool Entered{};
  uint64_t Released{};
  static inline WorkerHold *Current{};

  static void Observe(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                      const MeshBuildResult &mesh) noexcept
  {
    auto &self = *Current;
    if (&self.Builder != &builder)
      return;
    auto receipt = ReadWorkerReceipt(builder, snapshot, mesh);

    std::unique_lock lock(self.Mutex);
    if (self.Entered)
      std::abort();
    receipt.hold_ns = NowNs();
    self.Receipt = receipt;
    self.Entered = true;
    self.Gate.notify_all();
    if (!self.Gate.wait_for(lock, std::chrono::seconds(10), [&] { return self.Released != 0; }))
      std::abort();
  }
};

struct ReleaseStart
{
  catalog_queue_test::Gate &gate;
  ~ReleaseStart() { gate.Release(); }
};

struct RenderObserver
{
  packed_host_phase::Sink previous{packed_host_phase::Observe};
  void *previous_context{packed_host_phase::Context};
  explicit RenderObserver(Driver &driver)
  {
    packed_host_phase::Context = &driver;
    packed_host_phase::Observe = &Driver::Record;
  }
  ~RenderObserver()
  {
    packed_host_phase::Observe = previous;
    packed_host_phase::Context = previous_context;
  }
};

inline void WriteCoord(std::ostream &out, glm::ivec3 coord)
{
  out << '[' << coord.x << ',' << coord.y << ',' << coord.z << ']';
}

inline void WriteGeometry(std::ostream &out, const GeometryAllocations &values)
{
  static constexpr std::array<const char *, 3> kinds{"batches", "vertices", "indices"};
  out << '[';
  for (size_t i = 0; i < values.size(); ++i)
  {
    if (i)
      out << ',';
    const auto &value = values[i];
    out << "{\"kind\":\"" << kinds[i] << "\",\"id\":" << value.id
        << ",\"capacity\":" << value.capacity << ",\"element_bytes\":" << value.element_bytes
        << ",\"bytes\":" << value.bytes << '}';
  }
  out << ']';
}

inline void WriteHeld(std::ostream &out, const WorkerReceipt &held, size_t earlier_task, size_t upper)
{
  out << "{\"worker\":" << held.worker << ",\"job\":" << held.job << ",\"coord\":";
  WriteCoord(out, held.coord);
  out << ",\"world_epoch\":" << held.world_epoch
      << ",\"capture_generation\":" << held.capture_generation
      << ",\"source_revision\":" << held.source_revision << ",\"submit_epoch\":" << held.submit_epoch
      << ",\"snapshot_id\":" << held.snapshot << ",\"snapshot_bytes\":" << held.snapshot_bytes
      << ",\"task_bytes\":" << held.task_bytes << ",\"task_allocations\":" << held.task_allocations
      << ",\"source_upper\":" << upper << ",\"geometry_bytes\":" << held.geometry_bytes
      << ",\"cross_owner\":" << held.cross_owner << ",\"cross_bytes\":" << held.cross_bytes
      << ",\"cross_entries\":" << held.cross_entries << ",\"allocations\":";
  WriteGeometry(out, held.geometry);
  out << ",\"catalog\":" << held.catalog << ",\"geometry_catalog\":" << held.geometry_catalog
      << ",\"world_geometry\":" << held.world_geometry
      << ",\"render_light_present\":" << (held.render_light_present ? "true" : "false")
      << ",\"result_credit_present\":" << (held.result_credit_present ? "true" : "false")
      << ",\"retry_owner\":" << held.retry_owner << ",\"third_party_task_bytes\":" << earlier_task
      << ",\"hold_ns\":" << held.hold_ns << ",\"allocation_epoch\":" << held.allocations.epoch
      << ",\"live_bytes\":" << held.allocations.live << ",\"attempts\":" << held.allocations.attempts
      << ",\"blocks\":" << held.allocations.blocks << ",\"work_slots\":" << held.credits.work_slots
      << ",\"snapshot_reservation_bytes\":" << held.credits.snapshot_bytes << '}';
}

inline void WritePhase(Driver &driver, const Witness &row, uint64_t begin_ns, uint64_t end_ns)
{
  auto &out = driver.Output;
  out << "{\"begin_ns\":" << begin_ns << ",\"end_ns\":" << end_ns
      << ",\"allocation_epoch\":" << row.start.epoch << ",\"start_live\":" << row.start.live
      << ",\"stop_live\":" << row.stop.live << ",\"peak_live\":" << row.stop.peak
      << ",\"start_attempts\":" << row.start.attempts << ",\"stop_attempts\":" << row.stop.attempts
      << ",\"start_refusals\":" << row.start.refusals << ",\"stop_refusals\":" << row.stop.refusals
      << ",\"receipt\":";
  driver.Write(row, false);
  out << '}';
}

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings, const std::filesystem::path &output_path)
{
  std::error_code directory_error;
  if (!output_path.parent_path().empty())
    std::filesystem::create_directories(output_path.parent_path(), directory_error);
  expect(!directory_error, "the active-worker receipt directory is available");
  std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
  expect(output.is_open(), "the active-worker fixture opens its dedicated JSONL receipt");

  const glm::ivec3 packed_coord(0), worker_coord(2, 0, 0);
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.ReadReservations();
  const auto source_upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
  expect(source_upper.supported && !source_upper.overflow && source_upper.requested > 0,
         "the running stock mesher uses the pinned requested source envelope");
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, gpu_packed_async_range_fixture::kSolid);
  world.SetBlock(worker_coord * CHUNK_SIZE + glm::ivec3(4), gpu_packed_async_range_fixture::kSolid);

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
  {
    catalog_queue_test::Gate initial;
    const ReleaseStart release_initial{initial};
    CacheAccess::GateOneCpuWorker(cache, initial);
    initial.Release();
    expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "the single mesh worker is ready");
  }
  CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + 2);
  auto &builder = CacheAccess::ActiveWorkerBuilder(cache);
  auto &pipeline = *cache.GetGpuMeshPipeline();
  auto &allocator = pipeline.GetAllocator();
  UFlatLightingPipeline flat;
  const auto admit_packed = [&] {
    cache.MarkDirtyPriority(packed_coord);
    flat.FillAllLoadedChunks(world);
    auto capture = CacheAccess::CaptureOwned(cache, world, packed_coord);
    auto &demand = cache.GetRenderDemandStore();
    const auto &chunk = *world.GetChunkManager().GetChunk(packed_coord);
    demand.NoteDemand(packed_coord, capture.sourceRevision, chunk.GetLightFieldRevision(),
                      0, 1.0, capture.sourceWorldEpoch, chunk.GetIncarnation());
    demand.NoteLightCalculationSettled(packed_coord, capture.sourceWorldEpoch, chunk.GetIncarnation(),
                                      chunk.GetLightFieldRevision(), chunk.GetBlockIdRevision());
    expect(CacheAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(capture), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "the cache's one worker admits each real packed A request");
    cache.DrainAsyncMeshResults(world, registry, 1);
    expect(cache.GetPendingGpuAppliesCount() == 1, "one actual deferred packed payload reaches the cache");
  };

  admit_packed();
  for (int step = 0; step < 8 && cache.GetPendingGpuAppliesCount(); ++step)
  {
    CacheAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const auto *previous = allocator.GetSlot(packed_coord);
  const auto previous_count = cache.GetPublishCount(packed_coord);
  expect(previous && previous->still_live_draw && previous_count == 1 && cache.HasLiveGpuDraw(packed_coord),
         "the actual packed predecessor is drawn before staging its successor");
  const auto previous_index = static_cast<int>(previous->OffsetQuads / UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
  const auto previous_generation = previous->generation;
  const auto previous_faces = gpu_packed_kick_fixture::ReadFaces(allocator, previous_index);

  gpu_packed_async_range_fixture::BuildTopWindow(world, packed_coord);
  admit_packed();
  gpu_packed_sync_finish_fixture::FinishProbe finish(
      gpu_packed_sync_finish_fixture::FinishProbe::Mode::ObserveRanges, 0);
  const auto &a = CacheAccess::PackedRangePending(cache);
  const auto a_job = a.stageTrace.job_id;
  CacheAccess::KickOnly(cache, registry);
  expect(CacheAccess::AdvancePackedToKicked(cache, registry), "A owns an actual driver quad fence");
  glFinish();
  const auto staging = a.ticket.slotKey;
  const auto palette = a.ticket.blockPalette.data();
  const auto a_capture = a.snapshot.sourceCaptureGeneration;
  const auto a_world = a.snapshot.sourceWorldEpoch;
  cache.MarkDirtyPriority(worker_coord);
  auto b = CacheAccess::CaptureOwned(cache, world, worker_coord);
  const auto b_revision = b.sourceRevision;
  const auto b_world = b.sourceWorldEpoch;
  const auto b_capture = b.sourceCaptureGeneration;
  const auto b_catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto b_world_geometry = b.worldGeometryIdentity;
  const auto earlier_task = builder.InspectTaskStorage();
  const auto before_b = credits.ReadReservations();
  expect(a_job && a_capture && a_world && b_capture && b_revision && b_world == a_world &&
             b.coord != a.coord && !b.renderLight && b_catalog && b_world_geometry &&
             earlier_task.live_bytes == 0 && earlier_task.live_allocations == 0,
         "the independent B capture shares the current source identifiers with no extra field or worker roots");

  Driver driver(output);
  driver.expect = expect;
  driver.pipeline = &pipeline;
  driver.job = a_job;
  driver.SeedTicket(a.ticket);
  WorkerReceipt held;
  GeometryAllocations completion_allocations;
  uintptr_t completion_credit_id{};
  size_t completion_credit_bytes{}, completion_count{};
  uint64_t release_ns{};
  std::array<uint64_t, 2> phase_begin{}, phase_end{};
  std::optional<observation::Scope> observed;
  {
    WorkerHold hold(builder);
    catalog_queue_test::Gate start;
    const ReleaseStart release_start{start};
    CacheAccess::HoldActiveWorkerStart(builder, start);
    expect(builder.EnqueueDetailed(std::move(b), registry, true) == MeshEnqueueResult::Accepted,
           "the real forced-stock B task is queued before the allocation epoch opens");
    observed.emplace();
    start.Release();
    expect(hold.Wait(held), "the owning stock worker reaches the live post-geometry pre-credit seam");
    const auto named_geometry = held.geometry[0].bytes + held.geometry[1].bytes +
                                held.geometry[2].bytes + held.cross_bytes;
    expect(held.worker == Address(&builder) && held.job != a_job && held.job &&
               held.coord == worker_coord && held.world_epoch == b_world &&
               held.capture_generation == b_capture && held.source_revision == b_revision &&
               held.catalog == Address(b_catalog.get()) && held.geometry_catalog == held.catalog &&
               held.world_geometry == Address(b_world_geometry.get()) &&
               !held.render_light_present && !held.result_credit_present &&
               held.cross_entries == 0 && held.geometry[0].id && held.geometry[1].id && held.geometry[2].id &&
               named_geometry == held.geometry_bytes && held.geometry_bytes == held.allocations.live &&
               held.allocations.active && held.geometry_bytes <= source_upper.requested &&
               held.task_allocations == 1 && held.task_bytes >= held.snapshot_bytes &&
               held.credits.result_bytes == before_b.result_bytes &&
               held.credits.gpu_pending_bytes == before_b.gpu_pending_bytes &&
               held.credits.snapshot_bytes == before_b.snapshot_bytes + held.snapshot_bytes &&
               held.credits.work_slots == before_b.work_slots + 1,
           "the one live B task has only its counted inline capture and disjoint named pre-credit geometry");
    {
      const RenderObserver render(driver);
      phase_begin[0] = NowNs();
      CacheAccess::DrainPacked(cache, world, registry);
      phase_end[0] = NowNs();
      expect(driver.used == 1 && driver.witness[0].after.outcome == packed_host_phase::Outcome::AllocationDeferred,
             "the actual ordinary Finish defers on its first live range allocation");
      const auto after_refusal = gpu_packed_kick_fixture::ReadFaces(allocator, previous_index);
      expect(cache.GetPendingGpuAppliesCount() == 1 && &CacheAccess::PackedRangePending(cache) == &a &&
                 a.stageTrace.job_id == a_job && a.ticket.blockPalette.data() == palette &&
                 allocator.OwnsStagingSlot(staging) && pipeline.OwnsReadbackSlot(a.ticket) &&
                 cache.GetPublishCount(packed_coord) == previous_count &&
                 allocator.GetSlot(packed_coord) == previous && previous->generation == previous_generation &&
                 previous->still_live_draw &&
                 std::memcmp(previous_faces.data(), after_refusal.data(), sizeof(previous_faces)) == 0,
             "the failed range leaves A's actual pending ticket and old packed draw unchanged");
      {
        std::lock_guard allocation_lock(observation::StateMutex);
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
           "A retries that same ticket and publishes one current successor while B remains held");
    const auto &first = driver.witness[0];
    const auto &second = driver.witness[1];
    for (const auto &witness : {&first, &second})
    {
      expect(witness->after.range_kind == packed_host_phase::RangeKind::Ordinary &&
                 witness->before.worker == held.worker && witness->before.world_epoch == held.world_epoch &&
                 witness->before.worker_in_flight == 1 && witness->before.worker_completed == 0 &&
                 witness->before.worker_ready.requested == 0 && witness->before.worker_task_bytes == held.task_bytes &&
                 witness->start.epoch == held.allocations.epoch && witness->stop.epoch == held.allocations.epoch &&
                 witness->start.active && witness->start.live == held.allocations.live &&
                 witness->before.staging_index == staging.Index() &&
                 witness->before.staging_generation == staging.Generation() &&
                 witness->before.candidate.id == Address(palette),
             "both real Finish boundaries observe the same A and concurrently held B on one allocation epoch");
    }
    expect(first.stop.refusals == first.start.refusals + 1 &&
               first.stop.attempts == first.start.attempts + 1 &&
               first.stop.max_request == 32 * sizeof(GpuBlockDrawRange) &&
               first.stop.live == first.start.live && first.stop.peak == first.start.live &&
               second.stop.refusals == second.start.refusals &&
               second.stop.peak - second.start.live == 120 * sizeof(GpuBlockDrawRange),
           "A's real constant-worker allocation deltas distinguish refusal from successful range growth");
    driver.ValidateTransfer(second);

    release_ns = hold.Release();
    expect(held.hold_ns < phase_begin[0] && phase_end[0] < phase_begin[1] &&
               phase_end[1] < release_ns && builder.WaitIdleFor(std::chrono::seconds(5)),
           "the actual B gate spans both render phases and then its owner completes");
    {
      const auto completed = builder.DrainCompleted(1);
      completion_count = completed.size();
      expect(completion_count == 1, "one real finished B result reaches the caller");
      const auto &result = completed.front();
      completion_allocations = ObserveGeometry(result);
      completion_credit_id = Address(result.ResultCredit.get());
      completion_credit_bytes = credits.ResultPendingBytes() - baseline.result_bytes;
      expect(result.jobId == held.job && result.coord == held.coord &&
                 result.sourceWorldEpoch == held.world_epoch &&
                 result.sourceCaptureGeneration == held.capture_generation &&
                 result.sourceRevision == held.source_revision && !result.GpuExtractPending &&
                 !result.PendingSnapshot && result.ResultCredit && result.ResultCredit->Held() &&
                 completion_credit_bytes && completion_allocations == held.geometry,
             "the same B geometry allocations now belong to one actual credited CPU result");
    }
  }

  const auto retired_task = builder.InspectTaskStorage();
  const auto retired_queue = builder.GetRetryStorageSnapshot();
  const auto retired_credit = credits.ReadReservations();
  expect(retired_task.live_bytes == earlier_task.live_bytes &&
             retired_task.live_allocations == earlier_task.live_allocations &&
             retired_queue.in_flight_count == 0 && retired_queue.completed_count == 0 &&
             retired_credit.result_bytes == baseline.result_bytes &&
             retired_credit.snapshot_bytes == baseline.snapshot_bytes &&
             retired_credit.gpu_pending_bytes == baseline.gpu_pending_bytes &&
             retired_credit.work_slots == baseline.work_slots,
         "real worker task, both result owners and their reservations retire to the original census");
  cache_owner.reset();
  const auto retired_allocation = observation::Snapshot();
  observed.reset();
  expect(retired_allocation.active && retired_allocation.epoch == held.allocations.epoch &&
             retired_allocation.live == 0 && retired_allocation.blocks == 0,
         "the same ordinary allocation epoch reaches zero after releasing the observed owners");

  output << "{\"schema\":\"packed-active-worker-overlap.v1\",\"packed_coord\":";
  WriteCoord(output, packed_coord);
  output << ",\"held\":";
  WriteHeld(output, held, earlier_task.live_bytes, source_upper.requested);
  output << ",\"phases\":[";
  WritePhase(driver, driver.witness[0], phase_begin[0], phase_end[0]);
  output << ',';
  WritePhase(driver, driver.witness[1], phase_begin[1], phase_end[1]);
  output << "],\"retired\":{\"release_ns\":" << release_ns
         << ",\"allocation_epoch\":" << retired_allocation.epoch
         << ",\"job\":" << held.job << ",\"coord\":";
  WriteCoord(output, held.coord);
  output << ",\"world_epoch\":" << held.world_epoch
         << ",\"capture_generation\":" << held.capture_generation << ",\"source_revision\":" << held.source_revision
         << ",\"completion_count\":" << completion_count << ",\"completion_credit_id\":" << completion_credit_id
         << ",\"completion_credit_bytes\":" << completion_credit_bytes << ",\"completion_allocations\":";
  WriteGeometry(output, completion_allocations);
  output << ",\"task_bytes\":" << retired_task.live_bytes << ",\"task_allocations\":" << retired_task.live_allocations
         << ",\"in_flight\":" << retired_queue.in_flight_count << ",\"completed\":" << retired_queue.completed_count
         << ",\"result_bytes\":" << retired_credit.result_bytes
         << ",\"snapshot_bytes\":" << retired_credit.snapshot_bytes << ",\"gpu_bytes\":" << retired_credit.gpu_pending_bytes
         << ",\"work_slots\":" << retired_credit.work_slots << ",\"baseline_result_bytes\":" << baseline.result_bytes
         << ",\"baseline_snapshot_bytes\":" << baseline.snapshot_bytes
         << ",\"baseline_gpu_bytes\":" << baseline.gpu_pending_bytes
         << ",\"baseline_work_slots\":" << baseline.work_slots
         << ",\"live_bytes\":" << retired_allocation.live << ",\"live_blocks\":" << retired_allocation.blocks << "}}\n";
  output.flush();
  expect(output.good(), "the dedicated active-worker receipt was written");
  std::cout << "packed_active_worker_observer atomic_sink_bytes=" << sizeof(packed_host_phase::ObserveStockCpuWorker)
            << " fixture_selection_pointer_bytes=" << sizeof(void *)
            << " worker_receipt_bytes=" << sizeof(WorkerReceipt)
            << " hold_gate_bytes=" << sizeof(WorkerHold)
            << " render_recorder_bytes=" << sizeof(Driver) << '\n';
}
} // namespace cutum::gpu_packed_active_worker_fixture
