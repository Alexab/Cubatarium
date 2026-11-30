#pragma once

#include "Render/Mesh/GreedyMesher.h"
#include "Test/GpuPackedActiveWorkerFixture.h"

namespace cutum::gpu_packed_stock_transient_fixture
{
namespace single = gpu_packed_active_worker_fixture;
namespace packed = gpu_packed_host_phase_fixture;
using packed::Check;
using packed::Driver;
using single::Address;
using single::NowNs;
using single::VectorBacking;
using single::WorkerReceipt;

struct HashBacking
{
  uintptr_t id{};
  size_t entries{}, buckets{}, node_element_bytes{}, node_bytes{}, bucket_element_bytes{}, bucket_bytes{}, bytes{};
};

template <class Hash>
HashBacking ObserveHash(const Hash &table)
{
  HashBacking row;
  row.id = Address(&table);
  row.entries = table.size();
  row.buckets = table.bucket_count();
  StlSourceStorage storage;
  storage.Hash(table);
  row.bytes = storage.bytes.requested;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  row.node_element_bytes = sizeof(std::_List_node<typename Hash::value_type, void *>);
  row.bucket_element_bytes = 2 * sizeof(void *);
  NameStorageEnvelope source;
  row.node_bytes = (row.entries + 1) * NameStorageBufferRequest(1, row.node_element_bytes, source);
  row.bucket_bytes = NameStorageBufferRequest(row.buckets, row.bucket_element_bytes, source);
#endif
  return row;
}

struct HeldScratch
{
  WorkerReceipt worker;
  VectorBacking quads;
  HashBacking material_hash, cross_hash;
  uintptr_t material_entry{};
  BlockId material{};
  size_t quads_size{}, result_batch_size{}, vertices_size{}, indices_size{};
};

class ScratchHold
{
public:
  ScratchHold(UAsyncMeshBuilder &builder, glm::ivec3 coord) : Builder(builder), Coord(coord)
  {
    if (Current || packed_host_phase::ObserveStockTransient.load(std::memory_order_acquire) ||
        packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire))
      std::abort();
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&ObserveAfterMove, std::memory_order_release);
    packed_host_phase::ObserveStockTransient.store(&ObserveBeforeMove, std::memory_order_release);
  }

  ~ScratchHold()
  {
    Release();
    if (!Builder.WaitIdleFor(std::chrono::seconds(5)))
      std::abort();
    packed_host_phase::ObserveStockTransient.store(nullptr, std::memory_order_release);
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  bool Wait(HeldScratch &out)
  {
    std::unique_lock lock(Mutex);
    if (!Gate.wait_for(lock, std::chrono::seconds(5), [&] { return Before.worker.hold_ns != 0; }))
      return false;
    out = Before;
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

  WorkerReceipt AfterMove()
  {
    std::lock_guard lock(Mutex);
    return After;
  }

private:
  UAsyncMeshBuilder &Builder;
  glm::ivec3 Coord;
  std::mutex Mutex;
  std::condition_variable Gate;
  HeldScratch Before;
  WorkerReceipt After;
  uint64_t Released{};
  static inline ScratchHold *Current{};

  static void ObserveBeforeMove(const packed_host_phase::StockTransientView &view) noexcept
  {
    auto &self = *Current;
    if (&view.builder != &self.Builder)
      return;
    if (view.result.coord != self.Coord || view.material_batches.size() != 1)
      std::abort();
    const auto &material = *view.material_batches.begin();
    HeldScratch held;
    held.worker = single::ReadWorkerReceipt(view.builder, view.snapshot, view.result);
    held.worker.geometry = {single::ObserveVector(view.result.batches),
                            single::ObserveVector(material.second.vertices),
                            single::ObserveVector(material.second.indices)};
    held.worker.geometry_bytes = held.worker.geometry[0].bytes + held.worker.geometry[1].bytes +
                                 held.worker.geometry[2].bytes + held.worker.cross_bytes;
    held.quads = single::ObserveVector(view.quads);
    held.quads_size = view.quads.size();
    held.material_hash = ObserveHash(view.material_batches);
    held.cross_hash = ObserveHash(view.result.crossCenters);
    held.material = material.first;
    held.material_entry = Address(&material);
    held.result_batch_size = view.result.batches.size();
    held.vertices_size = material.second.vertices.size();
    held.indices_size = material.second.indices.size();

    std::unique_lock lock(self.Mutex);
    if (self.Before.worker.hold_ns)
      std::abort();
    held.worker.hold_ns = NowNs();
    self.Before = held;
    self.Gate.notify_all();
    if (!self.Gate.wait_for(lock, std::chrono::seconds(10), [&] { return self.Released != 0; }))
      std::abort();
  }

  static void ObserveAfterMove(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                               const MeshBuildResult &result) noexcept
  {
    auto &self = *Current;
    if (&self.Builder != &builder)
      return;
    auto after = single::ReadWorkerReceipt(builder, snapshot, result);
    after.hold_ns = NowNs();
    std::lock_guard lock(self.Mutex);
    if (after.coord != self.Coord || self.After.hold_ns || !self.Released)
      std::abort();
    self.After = after;
  }
};

inline void WriteHash(std::ostream &out, const HashBacking &hash)
{
  out << "{\"id\":" << hash.id << ",\"entries\":" << hash.entries << ",\"buckets\":" << hash.buckets
      << ",\"node_element_bytes\":" << hash.node_element_bytes << ",\"node_bytes\":" << hash.node_bytes
      << ",\"bucket_element_bytes\":" << hash.bucket_element_bytes << ",\"bucket_bytes\":" << hash.bucket_bytes
      << ",\"bytes\":" << hash.bytes << '}';
}

inline void WriteScratch(std::ostream &out, const HeldScratch &held)
{
  const auto &quad = held.quads;
  out << "{\"boundary\":\"stock_after_batch_reserve_before_material_move\",\"quads\":{\"id\":"
      << quad.id << ",\"size\":" << held.quads_size << ",\"capacity\":" << quad.capacity
      << ",\"element_bytes\":" << quad.element_bytes << ",\"bytes\":" << quad.bytes << "},\"material_hash\":";
  WriteHash(out, held.material_hash);
  out << ",\"cross_hash\":";
  WriteHash(out, held.cross_hash);
  out << ",\"material_id\":" << held.material << ",\"material_entry\":" << held.material_entry
      << ",\"result_batch_size\":" << held.result_batch_size
      << ",\"vertices_size\":" << held.vertices_size << ",\"indices_size\":" << held.indices_size << '}';
}

inline void WriteMoved(std::ostream &out, const WorkerReceipt &moved,
                       const observation::Counts &before_release)
{
  out << "{\"time_ns\":" << moved.hold_ns << ",\"allocation_epoch\":" << moved.allocations.epoch
      << ",\"job\":" << moved.job << ",\"geometry_bytes\":" << moved.geometry_bytes
      << ",\"live_bytes\":" << moved.allocations.live << ",\"release_live_bytes\":" << before_release.live
      << ",\"release_attempts\":" << before_release.attempts << ",\"attempts\":" << moved.allocations.attempts
      << ",\"cross_owner\":" << moved.cross_owner << ",\"cross_bytes\":" << moved.cross_bytes
      << ",\"cross_entries\":" << moved.cross_entries << ",\"allocations\":";
  single::WriteGeometry(out, moved.geometry);
  out << ",\"result_credit_present\":" << (moved.result_credit_present ? "true" : "false")
      << ",\"task_bytes\":" << moved.task_bytes << ",\"task_allocations\":" << moved.task_allocations << '}';
}

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings, const std::filesystem::path &output_path)
{
  std::error_code directory_error;
  if (!output_path.parent_path().empty())
    std::filesystem::create_directories(output_path.parent_path(), directory_error);
  expect(!directory_error, "the stock transient receipt directory is available");
  std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
  expect(output.is_open(), "the fixture owns its dedicated stock transient JSONL receipt");

  const glm::ivec3 packed_coord(0), worker_coord(2, 0, 0);
  constexpr size_t checkerboard_quads = CHUNK_VOLUME / 2 * 6;
  const auto solid = gpu_packed_async_range_fixture::kSolid;
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.ReadReservations();
  const auto upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
  expect(upper.supported && !upper.overflow && upper.requested && baseline.work_slot_limit,
         "the dense fixture uses the pinned stock source envelope and the existing admission policy");
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, solid);
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        if ((x + y + z) % 2 == 0)
          world.SetBlock(worker_coord * CHUNK_SIZE + glm::ivec3(x, y, z), solid);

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
    const single::ReleaseStart release_initial{initial};
    CacheAccess::GateOneCpuWorker(cache, initial);
    initial.Release();
    expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "the one experimental worker is ready");
  }
  CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + 2);
  auto &builder = CacheAccess::ActiveWorkerBuilder(cache);
  auto &pipeline = *cache.GetGpuMeshPipeline();
  auto &allocator = pipeline.GetAllocator();
  const auto worker_count = builder.GetWorkerCount();
  expect(worker_count == 1, "the test uses the existing single experimental worker slot");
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
           "the same real cache admits each actual packed A payload");
    cache.DrainAsyncMeshResults(world, registry, 1);
    expect(cache.GetPendingGpuAppliesCount() == 1, "one actual packed A packet reaches the cache");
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
             cache.HasLiveGpuDraw(packed_coord), "one actual packed predecessor stays published");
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
  expect(CacheAccess::AdvancePackedToKicked(cache, registry), "the A ticket has its real driver quad fence");
  glFinish();
  const auto staging = pending.ticket.slotKey;
  const auto *palette = pending.ticket.blockPalette.data();
  cache.MarkDirtyPriority(worker_coord);
  auto b = CacheAccess::CaptureOwned(cache, world, worker_coord);
  const auto b_revision = b.sourceRevision;
  const auto b_capture = b.sourceCaptureGeneration;
  const auto b_catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto b_world_geometry = b.worldGeometryIdentity;
  const auto earlier_task = builder.InspectTaskStorage();
  const auto before_b = credits.ReadReservations();
  expect(packed_job && world_epoch && b.sourceWorldEpoch == world_epoch && b_revision && b_capture &&
             b.coord != pending.coord && b_catalog && b_world_geometry && !b.renderLight &&
             earlier_task.live_bytes == 0 && earlier_task.live_allocations == 0,
         "the dense B capture identifies the same live cache source and no third task");

  Driver driver(output);
  driver.expect = expect;
  driver.pipeline = &pipeline;
  driver.job = packed_job;
  driver.SeedTicket(pending.ticket);
  HeldScratch held;
  WorkerReceipt moved;
  single::GeometryAllocations completion_geometry;
  uintptr_t completion_credit_id{};
  size_t completion_credit_bytes{}, completion_count{};
  uint64_t release_ns{};
  std::array<uint64_t, 2> phase_begin{}, phase_end{};
  std::array<size_t, 2> phase_work_limits{};
  observation::Counts before_release;
  std::optional<observation::Scope> observed;
  {
    ScratchHold hold(builder, worker_coord);
    catalog_queue_test::Gate start;
    const single::ReleaseStart release_start{start};
    CacheAccess::HoldActiveWorkerStart(builder, start);
    expect(builder.EnqueueDetailed(std::move(b), registry, true) == MeshEnqueueResult::Accepted,
           "the actual dense stock task and inline capture are allocated before the ordinary epoch");
    observed.emplace();
    start.Release();
    expect(hold.Wait(held), "the owning stock worker reaches the reserved output before moving material batches");
    const auto &worker = held.worker;
    std::array<uintptr_t, 7> identities{
        held.quads.id, held.material_hash.id, held.cross_hash.id, held.material_entry,
        worker.geometry[0].id, worker.geometry[1].id, worker.geometry[2].id};
    std::sort(identities.begin(), identities.end());
    const auto transient_bytes = held.quads.bytes + held.material_hash.bytes;
    expect(worker.worker == Address(&builder) && worker.job && worker.job != packed_job &&
               worker.coord == worker_coord && worker.world_epoch == world_epoch &&
               worker.capture_generation == b_capture && worker.source_revision == b_revision &&
               worker.catalog == Address(b_catalog.get()) && worker.geometry_catalog == worker.catalog &&
               worker.world_geometry == Address(b_world_geometry.get()) && worker.snapshot &&
               worker.retry_owner && !worker.render_light_present && !worker.result_credit_present,
           "the held owner is the independent pre-credit dense B job on the same builder, world and catalog");
    expect(held.quads_size == checkerboard_quads && held.quads.capacity >= held.quads_size &&
               held.material == solid && held.material_hash.entries == 1 && held.material_hash.buckets &&
               held.cross_hash.entries == 0 && held.cross_hash.id == worker.cross_owner &&
               held.cross_hash.bytes == worker.cross_bytes &&
               held.cross_hash.bytes == held.cross_hash.node_bytes + held.cross_hash.bucket_bytes &&
               held.material_hash.bytes == held.material_hash.node_bytes + held.material_hash.bucket_bytes &&
               held.result_batch_size == 0 && worker.geometry[0].capacity == 1 &&
               held.vertices_size == 4 * held.quads_size && held.indices_size == 6 * held.quads_size &&
               identities.front() && std::adjacent_find(identities.begin(), identities.end()) == identities.end() &&
               worker.allocations.active && worker.allocations.live == worker.geometry_bytes + transient_bytes &&
               transient_bytes && worker.allocations.live <= upper.requested,
           "actual quads, one material hash, stream backing, empty cross hash and reserved output coexist once");
    expect(worker.task_allocations == 1 && worker.task_bytes >= worker.snapshot_bytes &&
               worker.credits.result_bytes == before_b.result_bytes &&
               worker.credits.gpu_pending_bytes == before_b.gpu_pending_bytes &&
               worker.credits.snapshot_bytes == before_b.snapshot_bytes + worker.snapshot_bytes &&
               worker.credits.work_slots == before_b.work_slots + 1 &&
               worker.credits.work_slot_limit == baseline.work_slot_limit,
           "the actual dense task and inline capture are named once under current work-slot policy");
    {
      const single::RenderObserver observer(driver);
      phase_work_limits[0] = credits.ReadReservations().work_slot_limit;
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
             "first range allocation refusal preserves the exact A ticket and predecessor bytes");
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = SIZE_MAX;
      }
      phase_work_limits[1] = credits.ReadReservations().work_slot_limit;
      phase_begin[1] = NowNs();
      CacheAccess::DrainPacked(cache, world, registry);
      phase_end[1] = NowNs();
    }
    expect(driver.used == 2 && driver.witness[1].after.outcome == packed_host_phase::Outcome::Ready &&
               driver.witness[1].has_delivery && cache.GetPendingGpuAppliesCount() == 0 &&
               cache.GetPublishCount(packed_coord) == previous_count + 1 &&
               cache.HasLiveGpuDraw(packed_coord) && cache.IsPublishedMeshCurrentForInputs(packed_coord, world) &&
               !previous->allocated && glGetError() == GL_NO_ERROR,
           "A publishes the same ticket exactly once while B remains held inside its build");
    const auto &refused = driver.witness[0];
    const auto &ready = driver.witness[1];
    for (const auto *phase : {&refused, &ready})
      expect(phase->after.range_kind == packed_host_phase::RangeKind::Ordinary &&
                 phase->before.worker == worker.worker && phase->before.world_epoch == worker.world_epoch &&
                 phase->before.worker_in_flight == 1 && phase->before.worker_completed == 0 &&
                 phase->before.worker_ready.requested == 0 && phase->before.worker_task_bytes == worker.task_bytes &&
                 phase->start.active && phase->start.epoch == worker.allocations.epoch &&
                 phase->stop.epoch == worker.allocations.epoch && phase->start.live == worker.allocations.live &&
                 phase->before.staging_index == staging.Index() && phase->before.staging_generation == staging.Generation() &&
                 phase->before.candidate.id == Address(palette),
             "both actual Finish boundaries observe the same dense held epoch and exact A ticket");
    expect(refused.stop.refusals == refused.start.refusals + 1 &&
               refused.stop.attempts == refused.start.attempts + 1 &&
               refused.stop.max_request == 32 * sizeof(GpuBlockDrawRange) &&
               refused.stop.live == refused.start.live && refused.stop.peak == refused.start.live &&
               ready.stop.refusals == ready.start.refusals &&
               ready.stop.peak - ready.start.live == 120 * sizeof(GpuBlockDrawRange),
           "the existing ordinary range prefix and successful growth are isolated over the dense live heap");
    driver.ValidateTransfer(ready);
    const auto &published_ranges = CacheAccess::PublishedPackedRanges(cache, packed_coord);
    expect(Address(published_ranges.data()) == ready.delivery.range_id &&
               single::ObserveVector(published_ranges).bytes == ready.delivery.range.requested,
           "the same newly measured A range remains owned by its publication when B is released");

    before_release = observation::Snapshot();
    release_ns = hold.Release();
    expect(worker.hold_ns < phase_begin[0] && phase_end[0] < phase_begin[1] &&
               phase_end[1] < release_ns && builder.WaitIdleFor(std::chrono::seconds(5)),
           "the exact stock boundary covers both packed phases before the material move and completion");
    moved = hold.AfterMove();
    expect(moved.hold_ns > release_ns && moved.job == worker.job && moved.coord == worker.coord &&
               moved.snapshot == worker.snapshot && moved.cross_owner == worker.cross_owner &&
               moved.cross_bytes == worker.cross_bytes && moved.cross_entries == worker.cross_entries &&
               moved.geometry == worker.geometry && moved.geometry_bytes == worker.geometry_bytes &&
               !moved.result_credit_present && moved.task_bytes == worker.task_bytes &&
               moved.task_allocations == worker.task_allocations && moved.allocations.active &&
               moved.allocations.epoch == before_release.epoch && before_release.epoch == worker.allocations.epoch &&
               moved.allocations.live >= moved.geometry_bytes + ready.delivery.range.requested &&
               before_release.live == moved.allocations.live + transient_bytes,
           "the actual material move preserves geometry buffers and retires only the prior quads and material hash");
    {
      const auto completed = builder.DrainCompleted(1);
      completion_count = completed.size();
      expect(completion_count == 1, "the real dense CPU result reaches one completion handoff");
      const auto &result = completed.front();
      completion_geometry = single::ObserveGeometry(result);
      completion_credit_id = Address(result.ResultCredit.get());
      completion_credit_bytes = credits.ResultPendingBytes() - baseline.result_bytes;
      expect(result.jobId == worker.job && result.coord == worker.coord &&
                 result.sourceWorldEpoch == worker.world_epoch && result.sourceCaptureGeneration == worker.capture_generation &&
                 result.sourceRevision == worker.source_revision && !result.GpuExtractPending &&
                 !result.PendingSnapshot && result.ResultCredit && result.ResultCredit->Held() &&
                 completion_credit_bytes && completion_geometry == moved.geometry,
             "the same geometry sets persist through the dense worker result credit and actual handoff");
    }
  }

  const auto retired_task = builder.InspectTaskStorage();
  const auto retired_queue = builder.GetRetryStorageSnapshot();
  const auto retired_credit = credits.ReadReservations();
  expect(retired_task.live_bytes == earlier_task.live_bytes &&
             retired_task.live_allocations == earlier_task.live_allocations &&
             retired_queue.in_flight_count == 0 && retired_queue.completed_count == 0 &&
             retired_credit.result_bytes == baseline.result_bytes && retired_credit.snapshot_bytes == baseline.snapshot_bytes &&
             retired_credit.gpu_pending_bytes == baseline.gpu_pending_bytes && retired_credit.work_slots == baseline.work_slots &&
             before_b.work_slot_limit == baseline.work_slot_limit &&
             phase_work_limits[0] == baseline.work_slot_limit && phase_work_limits[1] == baseline.work_slot_limit &&
             retired_credit.work_slot_limit == baseline.work_slot_limit,
         "the exact worker/task owners and reservations retire under the unchanged work-slot policy");
  cache_owner.reset();
  const auto retired_memory = observation::Snapshot();
  observed.reset();
  expect(retired_memory.active && retired_memory.epoch == held.worker.allocations.epoch &&
             retired_memory.live == 0 && retired_memory.blocks == 0,
         "the same ordinary allocation epoch reaches zero after cache and worker retirement");

  output << "{\"schema\":\"packed-stock-transient.v1\",\"packed_coord\":";
  single::WriteCoord(output, packed_coord);
  output << ",\"held\":";
  single::WriteHeld(output, held.worker, earlier_task.live_bytes, upper.requested);
  output << ",\"transient\":";
  WriteScratch(output, held);
  output << ",\"cardinality\":{\"admission\":" << Address(&credits) << ",\"mesh_workers\":" << worker_count
         << ",\"work_slot_limit_before\":" << before_b.work_slot_limit
         << ",\"work_slot_limit_held\":" << held.worker.credits.work_slot_limit
         << ",\"work_slot_limit_refusal\":" << phase_work_limits[0] << ",\"work_slot_limit_retry\":" << phase_work_limits[1]
         << ",\"work_slot_limit_after\":" << retired_credit.work_slot_limit
         << ",\"running_stock\":" << driver.witness[0].before.worker_in_flight
         << ",\"work_slots_before\":" << before_b.work_slots
         << ",\"work_slots_held\":" << held.worker.credits.work_slots << ",\"work_slots_after\":" << retired_credit.work_slots
         << ",\"per_worker_upper\":" << upper.requested << "},\"phases\":[";
  single::WritePhase(driver, driver.witness[0], phase_begin[0], phase_end[0]);
  output << ',';
  single::WritePhase(driver, driver.witness[1], phase_begin[1], phase_end[1]);
  output << "],\"after_move\":";
  WriteMoved(output, moved, before_release);
  const auto &worker = held.worker;
  output << ",\"retired\":{\"release_ns\":" << release_ns << ",\"allocation_epoch\":" << retired_memory.epoch
         << ",\"job\":" << worker.job << ",\"coord\":";
  single::WriteCoord(output, worker.coord);
  output << ",\"world_epoch\":" << worker.world_epoch
         << ",\"capture_generation\":" << worker.capture_generation << ",\"source_revision\":" << worker.source_revision
         << ",\"completion_count\":" << completion_count << ",\"completion_credit_id\":" << completion_credit_id
         << ",\"completion_credit_bytes\":" << completion_credit_bytes << ",\"completion_allocations\":";
  single::WriteGeometry(output, completion_geometry);
  output << ",\"task_bytes\":" << retired_task.live_bytes << ",\"task_allocations\":" << retired_task.live_allocations
         << ",\"in_flight\":" << retired_queue.in_flight_count << ",\"completed\":" << retired_queue.completed_count
         << ",\"result_bytes\":" << retired_credit.result_bytes
         << ",\"snapshot_bytes\":" << retired_credit.snapshot_bytes << ",\"gpu_bytes\":" << retired_credit.gpu_pending_bytes
         << ",\"work_slots\":" << retired_credit.work_slots << ",\"baseline_result_bytes\":" << baseline.result_bytes
         << ",\"baseline_snapshot_bytes\":" << baseline.snapshot_bytes << ",\"baseline_gpu_bytes\":" << baseline.gpu_pending_bytes
         << ",\"baseline_work_slots\":" << baseline.work_slots
         << ",\"live_bytes\":" << retired_memory.live << ",\"live_blocks\":" << retired_memory.blocks << "}}\n";
  output.flush();
  expect(output.good(), "the dedicated stock transient receipt was written");
  std::cout << "packed_stock_transient_observer new_atomic_sink_bytes=" << sizeof(packed_host_phase::ObserveStockTransient)
            << " existing_atomic_sink_bytes=" << sizeof(packed_host_phase::ObserveStockCpuWorker)
            << " fixture_selector_bytes=" << sizeof(void *) << " held_scratch_bytes=" << sizeof(HeldScratch)
            << " hold_gate_bytes=" << sizeof(ScratchHold) << " render_recorder_bytes=" << sizeof(Driver) << '\n';
}
} // namespace cutum::gpu_packed_stock_transient_fixture
