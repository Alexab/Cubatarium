#pragma once

#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "Test/RunningMeshCatalogJoinFixture.h"
#include "Test/RunningMeshRenderLightCatalogFixture.h"
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"

namespace cutum
{
// This CPU-only executable shares the existing cache fixture access. The
// real cache selects its own builder and admits the real captured input.
struct ChunkMeshCaptureAdmissionTestAccess
{
  static nlohmann::json DeferredRemesh();
  static nlohmann::json DirtyBacking();
  static nlohmann::json Reconcile(int selected);
  static nlohmann::json RepairDrains();
  static nlohmann::json DirtyRebuild(int selected);
  static nlohmann::json DirtyRetire(int selected);
  static nlohmann::json DirtyResident(int selected);
  static nlohmann::json DirtyHistory(int selected);
  static nlohmann::json DirtySettings(int selected);
  static UAsyncMeshBuilder &Builder(UChunkMeshCache &cache)
  {
    cache.EnsureAsyncBuilder();
    return *cache.AsyncBuilder;
  }

  static MeshEnqueueResult Schedule(UChunkMeshCache &cache,
                                    ChunkMeshSnapshot snapshot, UBlockRegistry &registry)
  {
    return cache.TryScheduleCpuMesh(std::move(snapshot), registry, true);
  }
};

namespace two_world_catalog_owner_join_fixture
{
using namespace running_mesh_catalog_join_fixture;
using running_mesh_render_light_catalog_fixture::SameOwner;
using running_mesh_render_light_catalog_fixture::WriteExclusive;

constexpr uint64_t Revision = 73;
inline const glm::ivec3 Section{0, 0, 0};

struct WorldRow
{
  UWorld &world;
  UChunkMeshCache &cache;
  UAsyncMeshBuilder &builder;

  explicit WorldRow(UWorld &owner)
      : world(owner), cache(owner.GetMeshService().GetCache()),
        builder(ChunkMeshCaptureAdmissionTestAccess::Builder(cache))
  {}

  ChunkMeshSnapshot Capture() const
  {
    const auto &store = cache.GetCaptureStore();
    auto capture = ChunkMeshSnapshot::Capture(world.GetBlockWorld(), Section, Revision,
                                               nullptr, nullptr, store.LightInputsPolicy());
    capture.sourceWorldEpoch = store.WorldEpoch();
    capture.sourceCaptureGeneration = store.CapturePolicyGeneration();
    return capture;
  }
};

inline void Prepare(UWorld &world, const std::shared_ptr<UBlockDefinitionStorage> &definitions,
                    const std::shared_ptr<SectionRenderLightBindings> &bindings)
{
  world.SetBlockDefinitionStorage(definitions);
  world.SetStreamingEnabled(false);
  catalog_queue_test::Scene(world.GetBlockWorld(), definitions.get());
  auto render = world.GetRenderSettings();
  render.Lighting = LightingMode::Full;
  render.GreedyMeshing = true;
  render.AsyncMeshing = true;
  render.GpuPackedMeshing = false;
  world.SetRenderSettings(render);
  auto &mesh = world.GetMeshService();
  auto &cache = mesh.GetCache();
  const std::weak_ptr<SectionRenderLightBindings> light_owner(bindings);
  cache.SetPrepareRenderLightFn([light_owner](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                                               const SectionRenderLightSnapshot &light)
      -> std::shared_ptr<SectionRenderLightBinding>
  {
    const auto live = light_owner.lock();
    return live ? live->PrepareForWorld(epoch, geometry, light) : nullptr;
  });
  mesh.RebuildDirtyChunksWithStats(world.GetBlockWorld(), world.GetBlockRegistry(), 0, 0);
  Require(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
          "ordinary rebuild selects the live PhysicalField capture policy before admission");
}

struct WorkerRow
{
  Gate held;
  std::weak_ptr<const BlockDefinitionCatalog> catalog;
  uintptr_t snapshot{}, geometry{}, result{};
  uint64_t thread{}, job{}, epoch{}, world_epoch{}, capture_generation{}, time{};
  CatalogStorageCensus local_census;
  size_t catalog_handles{};
};

class WorkerObservation
{
public:
  WorkerObservation(WorldRow &first, WorldRow &second) : Worlds{&first, &second}
  {
    Require(!Current && !packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire),
            "one isolated two-world stock worker observer");
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&Observe, std::memory_order_release);
  }

  ~WorkerObservation()
  {
    for (auto &row : rows)
      row.held.Release();
    for (const auto *world : Worlds)
      Require(world->builder.WaitIdleFor(std::chrono::seconds(10)), "worker retires before observer");
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  std::array<WorkerRow, 2> rows;

private:
  std::array<WorldRow *, 2> Worlds;
  static inline WorkerObservation *Current{};

  static void Observe(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &capture,
                      const MeshBuildResult &result) noexcept
  {
    if (!Current)
      return;
    auto &self = *Current;
    for (size_t i = 0; i < self.Worlds.size(); ++i)
    {
      if (&self.Worlds[i]->builder != &builder)
        continue;
      try { self.Inspect(i, capture, result); }
      catch (const std::exception &error) { Require(false, error.what()); }
      return;
    }
  }

  void Inspect(size_t index, const ChunkMeshSnapshot &capture, const MeshBuildResult &result)
  {
    auto &row = rows[index];
    Require(!row.time && result.InputCatalog && result.GeometryInputs.catalog == result.InputCatalog &&
                SameOwner(result.GeometryInputs.catalog, result.InputCatalog) && !result.ResultCredit &&
                !capture.renderLight && !result.RenderLight && !result.batches.empty() &&
                result.coord == Section && result.sourceRevision == Revision && result.jobId && result.submitEpoch &&
                result.lightInputs == MeshLightInputs::PhysicalField && capture.inputStampsValid &&
                capture.worldGeometryIdentity && capture.worldGeometryIdentity == result.GeometryInputs.world_geometry_identity &&
                result.sourceWorldEpoch == capture.sourceWorldEpoch && result.sourceCaptureGeneration == capture.sourceCaptureGeneration,
            "actual pre-credit mesh capture/result are held on their owning worker");
    CatalogRuntimeDomain observed;
    observed.MeshSnapshot(capture);
    observed.MeshResult(result);
    const auto local = Census(observed);
    Require(local.Catalogs() == 1 && local.catalog_handles == 2,
            "the worker observes its material and geometry roots once");
    row.catalog = result.InputCatalog;
    row.local_census = local.storage;
    row.catalog_handles = local.catalog_handles;
    row.snapshot = Address(&capture);
    row.geometry = Address(capture.worldGeometryIdentity.get());
    row.result = Address(&result);
    row.thread = ThreadId();
    row.job = result.jobId;
    row.epoch = result.submitEpoch;
    row.world_epoch = result.sourceWorldEpoch;
    row.capture_generation = result.sourceCaptureGeneration;
    row.time = NowNs();
    row.held.Pause();
  }
};

struct Graph
{
  CensusRow catalogs;
  size_t worlds{}, caches{}, builders{}, active_workers{}, task_allocations{}, task_bytes{};
  std::vector<uintptr_t> builder_ids;
  std::vector<uintptr_t> world_ids;
  std::vector<CatalogRuntimeDomain::PoolRow> selected_mesh_pools;
  std::vector<CatalogRuntimeDomain::PoolRow> auxiliary_pools;
};

inline Graph Sample(const std::shared_ptr<UBlockDefinitionStorage> &definitions,
                    const WorldRow &first, const WorkerRow *first_worker,
                    const WorldRow *second = nullptr, const WorkerRow *second_worker = nullptr)
{
  CatalogApplicationDomain members;
  CatalogRuntimeDomain catalogs;
  CatalogRuntimeDomain selected;
  size_t task_allocations = 0, task_bytes = 0;
  const auto add = [&](const WorldRow &world, const WorkerRow *worker)
  {
    const auto previous_count = members.member_worlds.size();
    const auto first_pool = members.pools.size();
    members.World(&world.world);
    if (members.member_worlds.size() == previous_count)
      return;
    const auto previous_selected = selected.pools.size();
    world.builder.InspectJobPools(selected);
    Require(selected.pools.size() == previous_selected + 1,
            "each real world supplies one distinct selected mesh builder pool");
    const auto &direct = selected.pools.back();
    const auto member = std::find_if(members.pools.begin() + first_pool, members.pools.end(),
                                     [&](const auto &pool) { return pool.identity == direct.identity; });
    Require(member != members.pools.end() && direct.kind == "mesh" && member->kind == direct.kind &&
                direct.worker_cap == member->worker_cap && direct.state.workers == member->state.workers &&
                !direct.state.pending && !member->state.pending &&
                direct.state.active == member->state.active && direct.state.active == (worker ? 1u : 0u),
            "selected builder pool joins the actual world visitor and its own idle or held worker");
    Require(world.world.GetBlockRegistry().GetDefinitionsCatalogSnapshot() == definitions->GetCatalogSnapshot(),
            "the actual world registry joins the same current definitions storage");
    // Use a separate block-catalog footprint, while the production visitor
    // establishes world/pool membership. Per-world non-catalog terms may differ.
    catalogs.BlockStorage(definitions);
    world.cache.InspectCatalogRoots(catalogs);
    world.cache.InspectCompletedCatalogRoots(catalogs);
    if (worker)
    {
      // The worker proved the identity while owning the snapshot/result.
      // The caller borrows only that weak typed catalog during this census.
      const auto catalog = worker->catalog.lock();
      Require(catalog && catalogs.Supported(), "selected running catalog is live for the join");
      catalogs.BlockCatalog(catalog);
    }
    const auto storage = world.builder.InspectTaskStorage();
    Require(storage.live_allocations == (worker ? 1u : 0u) &&
                (worker ? storage.live_bytes >= sizeof(ChunkMeshSnapshot) : storage.live_bytes == 0),
            "selected builder task allocation agrees with its own worker gate");
    task_allocations += storage.live_allocations;
    task_bytes += storage.live_bytes;
  };
  add(first, first_worker);
  if (second)
    add(*second, second_worker);
  Require(members.Supported(), "actual supplied-world membership is supported");
  std::vector<uintptr_t> builder_ids, world_ids;
  size_t active_workers = 0;
  for (const auto &pool : selected.pools)
  {
    builder_ids.push_back(Address(pool.identity));
    active_workers += pool.state.active;
  }
  std::vector<CatalogRuntimeDomain::PoolRow> auxiliary_pools;
  for (const auto &pool : members.pools)
  {
    if (std::find(builder_ids.begin(), builder_ids.end(), Address(pool.identity)) != builder_ids.end())
      continue;
    Require(!pool.state.pending && !pool.state.active,
            "all additional pools visited from the actual worlds remain idle");
    auxiliary_pools.push_back(pool);
  }
  for (const auto *world : members.member_worlds)
    world_ids.push_back(Address(world));
  using Kind = CatalogRuntimeDomain::Kind;
  return {Census(catalogs), members.objects[size_t(Kind::World)], members.objects[size_t(Kind::MeshCache)],
          selected.pools.size(), active_workers, task_allocations, task_bytes, std::move(builder_ids),
          std::move(world_ids), std::move(selected.pools), std::move(auxiliary_pools)};
}

inline bool SameAuxiliaryPoolTopology(const Graph &left, const Graph &right)
{
  return std::equal(left.auxiliary_pools.begin(), left.auxiliary_pools.end(),
                    right.auxiliary_pools.begin(), right.auxiliary_pools.end(),
                    [](const auto &a, const auto &b) {
    return a.identity == b.identity && a.kind == b.kind && a.worker_cap == b.worker_cap &&
           a.state.workers == b.state.workers;
  });
}

inline Json DescribePools(const std::vector<CatalogRuntimeDomain::PoolRow> &pools)
{
  auto rows = Json::array();
  for (const auto &pool : pools)
    rows.push_back({{"identity", Address(pool.identity)}, {"kind", pool.kind},
                    {"worker_cap", pool.worker_cap}, {"workers", pool.state.workers},
                    {"active", pool.state.active}, {"pending", pool.state.pending}});
  return rows;
}

inline Json Describe(const Graph &graph)
{
  return {{"catalogs", ReportCensus(graph.catalogs)}, {"worlds", graph.worlds}, {"caches", graph.caches},
          {"builders", graph.builders}, {"builder_pool_ids", graph.builder_ids}, {"world_ids", graph.world_ids},
          {"active_workers", graph.active_workers}, {"task_allocations", graph.task_allocations},
          {"task_bytes", graph.task_bytes}, {"actual_pool_count", graph.builders + graph.auxiliary_pools.size()},
          {"selected_mesh_pools", DescribePools(graph.selected_mesh_pools)},
          {"auxiliary_pools", DescribePools(graph.auxiliary_pools)}};
}

inline Json DescribeWorker(const WorldRow &world, const WorkerRow &worker, uintptr_t pool_id)
{
  return {{"world", Address(&world.world)}, {"cache", Address(&world.cache)}, {"builder", Address(&world.builder)},
          {"builder_pool", pool_id},
          {"worker_thread", worker.thread}, {"job", worker.job}, {"submit_epoch", worker.epoch},
          {"world_epoch", worker.world_epoch}, {"capture_generation", worker.capture_generation},
          {"snapshot", worker.snapshot}, {"world_geometry", worker.geometry}, {"result", worker.result},
          {"hold_ns", worker.time}, {"local_catalogs", ReportCensus({worker.local_census, worker.catalog_handles})},
          {"actual_workers", world.builder.GetWorkerCount()}, {"completed_capacity", world.builder.GetCompletedCapacity()}};
}

inline bool CoversBoth(const Graph &graph)
{
  return graph.worlds == 2 && graph.caches == 2 && graph.builders == 2 && graph.builder_ids.size() == 2 &&
         graph.builder_ids[0] != graph.builder_ids[1] && graph.world_ids.size() == 2 &&
         graph.world_ids[0] != graph.world_ids[1] && graph.task_allocations == 2 && graph.active_workers == 2;
}

inline Json DescribeAdmission(const UPipelineAdmission::ReservationSnapshot &row)
{
  return {{"work_slots", row.work_slots}, {"snapshot_bytes", row.snapshot_bytes},
          {"result_bytes", row.result_bytes}, {"gpu_bytes", row.gpu_pending_bytes},
          {"work_slot_limit", row.work_slot_limit}, {"snapshot_limit", row.snapshot_limit},
          {"result_limit", row.result_limit}, {"gpu_limit", row.gpu_pending_limit}};
}

inline bool MatchesAdmission(const UPipelineAdmission::ReservationSnapshot &row,
                             const UPipelineAdmission::ReservationSnapshot &baseline, size_t held)
{
  return row.work_slots == baseline.work_slots + held &&
         row.snapshot_bytes == baseline.snapshot_bytes + held * sizeof(ChunkMeshSnapshot) &&
         row.result_bytes == baseline.result_bytes && row.gpu_pending_bytes == baseline.gpu_pending_bytes &&
         row.work_slot_limit == baseline.work_slot_limit && row.snapshot_limit == baseline.snapshot_limit &&
         row.result_limit == baseline.result_limit && row.gpu_pending_limit == baseline.gpu_pending_limit;
}

inline Json CancelAndRetire(WorldRow &world, WorkerRow &worker,
                            const UPipelineAdmission::ReservationSnapshot &baseline, size_t held_count)
{
  const auto old_epoch_drops = world.builder.GetDiscardedLateEpochCount();
  const auto old_total_drops = world.builder.GetDiscardedLateCount();
  const bool tracked_before = world.builder.IsInFlight(Section);
  const bool owns_before = world.builder.OwnsJobOrRetry(Section);
  Require(held_count && tracked_before && owns_before, "the held worker has permission before cancellation");

  world.cache.CancelAsyncMeshWork();
  const auto canceled_at = NowNs();
  const auto tracked = world.builder.IsInFlight(Section);
  const auto owns = world.builder.OwnsJobOrRetry(Section);
  const auto inflight = world.cache.GetAsyncBuilderInFlightCount();
  const auto held_tasks = world.builder.InspectTaskStorage();
  const auto held_admission = UPipelineAdmission::Get().ReadReservations();
  CatalogRuntimeDomain pool;
  world.builder.InspectJobPools(pool);
  Require(!tracked && !owns && inflight == 1 && held_tasks.live_allocations == 1 &&
              held_tasks.live_bytes >= sizeof(ChunkMeshSnapshot) && pool.Supported() &&
              pool.pools.size() == 1 && pool.pools[0].state.active == 1 && !pool.pools[0].state.pending &&
              MatchesAdmission(held_admission, baseline, held_count),
          "cancellation revokes tracking while the held task and its admission remain live");

  worker.held.Release();
  Require(world.builder.WaitIdleFor(std::chrono::seconds(10)), "canceled owning worker reaches idle");
  const auto idle_at = NowNs();
  const auto idle_inflight = world.cache.GetAsyncBuilderInFlightCount();
  const auto idle_tasks = world.builder.InspectTaskStorage();
  const auto idle_admission = UPipelineAdmission::Get().ReadReservations();
  const auto epoch_drops = world.builder.GetDiscardedLateEpochCount() - old_epoch_drops;
  const auto total_drops = world.builder.GetDiscardedLateCount() - old_total_drops;
  Require(!idle_inflight && !idle_tasks.live_allocations && !idle_tasks.live_bytes &&
              !world.builder.IsInFlight(Section) && !world.builder.OwnsJobOrRetry(Section) &&
              MatchesAdmission(idle_admission, baseline, held_count - 1) &&
              epoch_drops == 1 && total_drops == 1 &&
              world.builder.DrainCompleted(1).empty() && world.builder.SnapshotDiscardedRetries().empty() &&
              world.builder.SnapshotOverflowRetries().empty() && world.cache.GetPublishCount(Section) == 0,
          "the idle worker releases task and credits with no result, retry or publication");

  return {{"world", Address(&world.world)}, {"job", worker.job},
          {"tracked_before_cancel", tracked_before}, {"owns_job_or_retry_before_cancel", owns_before},
          {"after_cancel_while_held", {{"time_ns", canceled_at}, {"tracked", tracked},
                                      {"owns_job_or_retry", owns}, {"builder_inflight_count", inflight},
                                      {"task_allocations", held_tasks.live_allocations}, {"task_bytes", held_tasks.live_bytes},
                                      {"pool", DescribePools(pool.pools)[0]},
                                      {"admission", DescribeAdmission(held_admission)}}},
          {"after_idle", {{"time_ns", idle_at}, {"builder_inflight_count", idle_inflight},
                          {"task_allocations", idle_tasks.live_allocations}, {"task_bytes", idle_tasks.live_bytes},
                          {"late_epoch_drop_delta", epoch_drops}, {"late_drop_delta", total_drops},
                          {"admission", DescribeAdmission(idle_admission)}}}};
}

inline void Run(const std::filesystem::path &report)
{
  Require(ThreadId() && !std::filesystem::exists(report), "use a fresh pinned Windows Release receipt");
  if (!report.parent_path().empty())
    std::filesystem::create_directories(report.parent_path());
  const auto publisher = ThreadId();
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  const auto previous = catalog_queue_test::Publish(definitions, 20);
  const auto previous_catalog = Address(definitions->GetCatalogSnapshot().get());
  auto texture_bases = std::make_shared<UTextureBaseStorage>();
  auto textures = std::make_shared<UTextureCubeStorage>(texture_bases);
  auto first_bindings = std::make_shared<SectionRenderLightBindings>();
  auto second_bindings = std::make_shared<SectionRenderLightBindings>();
  UWorld first(textures, nullptr), second(textures, nullptr);
  Prepare(first, definitions, first_bindings);
  Prepare(second, definitions, second_bindings);
  WorldRow a(first), b(second);
  catalog_queue_test::ReleaseReads();
  const auto baseline = UPipelineAdmission::Get().ReadReservations();
  Require(!baseline.work_slots && !baseline.snapshot_bytes && !baseline.result_bytes && !baseline.gpu_pending_bytes &&
              baseline.work_slot_limit == 8 && baseline.snapshot_limit == 96u * 1024 * 1024 &&
              baseline.result_limit == 128u * 1024 * 1024 && baseline.gpu_pending_limit == 256u * 1024 * 1024,
          "the two-world fixture retains the existing process admission defaults");
  Require(a.builder.GetWorkerCount() && b.builder.GetWorkerCount() &&
              a.builder.GetCompletedCapacity() == 6u * a.builder.GetWorkerCount() &&
              b.builder.GetCompletedCapacity() == 6u * b.builder.GetWorkerCount(),
          "reuse the current default completed capacity of six per worker");
  const auto before = Sample(definitions, a, nullptr, &b);
  Require(before.catalogs.Catalogs() == 1 && before.catalogs.Wrappers() == 1 &&
              before.worlds == 2 && before.builders == 2 && !before.active_workers &&
              !before.task_allocations && !before.task_bytes,
          "two real idle membership roots start with only A");
  WorkerObservation held(a, b);
  Require(ChunkMeshCaptureAdmissionTestAccess::Schedule(a.cache, a.Capture(), first.GetBlockRegistry()) ==
              MeshEnqueueResult::Accepted, "world one accepts actual captured CPU geometry");
  held.rows[0].held.Wait();
  Require(ChunkMeshCaptureAdmissionTestAccess::Schedule(b.cache, b.Capture(), second.GetBlockRegistry()) ==
              MeshEnqueueResult::Accepted, "world two accepts actual captured CPU geometry");
  held.rows[1].held.Wait();
  const auto &worker_a = held.rows[0];
  const auto &worker_b = held.rows[1];
  Require(worker_a.thread && worker_b.thread && worker_a.thread != publisher && worker_b.thread != publisher &&
              worker_a.thread != worker_b.thread && worker_a.snapshot != worker_b.snapshot &&
              worker_a.geometry != worker_b.geometry && worker_a.result != worker_b.result &&
              worker_a.world_epoch == a.cache.GetCaptureStore().WorldEpoch() &&
              worker_b.world_epoch == b.cache.GetCaptureStore().WorldEpoch() &&
              worker_a.capture_generation == a.cache.GetCaptureStore().CapturePolicyGeneration() &&
              worker_b.capture_generation == b.cache.GetCaptureStore().CapturePolicyGeneration() &&
              SameOwner(previous, worker_a.catalog) && SameOwner(previous, worker_b.catalog),
          "independent world, builder, worker and snapshot identities share exactly one prior catalog");
  Require(a.cache.GetAsyncBuilderInFlightCount() == 1 && b.cache.GetAsyncBuilderInFlightCount() == 1,
          "both actual tracked jobs are live before ordinary catalog replacement");
  const auto both_admission = UPipelineAdmission::Get().ReadReservations();
  Require(MatchesAdmission(both_admission, baseline, 2), "the same process bank retains two actual work/snapshot credits");

  const auto current = catalog_queue_test::Publish(definitions, 21);
  const auto publish = NowNs();
  const auto current_catalog = Address(definitions->GetCatalogSnapshot().get());
  catalog_queue_test::ReleaseReads();
  Require(worker_a.time < publish && worker_b.time < publish && !previous.expired() &&
              !current.expired() && previous_catalog != current_catalog,
          "ordinary publication B replaces A only after both real jobs are held");
  const auto joint = Sample(definitions, a, &worker_a, &b, &worker_b);
  const auto omit_b = Sample(definitions, a, &worker_a);
  const auto duplicate_a = Sample(definitions, a, &worker_a, &a, &worker_a);
  Require(CoversBoth(joint) && joint.catalogs.Catalogs() == 2 && joint.catalogs.Wrappers() == 1 &&
              joint.catalogs.catalog_handles == 2 && joint.catalogs.storage.shared_owners == 3 &&
              SameFootprint(joint.catalogs, omit_b.catalogs) && SameFootprint(omit_b.catalogs, duplicate_a.catalogs) &&
              !CoversBoth(omit_b) && !CoversBoth(duplicate_a) && omit_b.task_allocations == 1 &&
              omit_b.worlds == 1 && omit_b.caches == 1 && omit_b.builders == 1 &&
              omit_b.builder_ids == std::vector<uintptr_t>{joint.builder_ids[0]} &&
              omit_b.world_ids == std::vector<uintptr_t>{joint.world_ids[0]} &&
              omit_b.active_workers == 1 && joint.task_bytes >= 2 * sizeof(ChunkMeshSnapshot) &&
              duplicate_a.builder_ids == omit_b.builder_ids && duplicate_a.world_ids == omit_b.world_ids &&
              SameAuxiliaryPoolTopology(omit_b, duplicate_a),
          "omission or duplicate world cannot satisfy membership even with unchanged shared catalog bytes");

  Require(before.builder_ids == joint.builder_ids && before.world_ids == joint.world_ids &&
              SameAuxiliaryPoolTopology(before, joint),
          "ordinary publication changes held work without changing supplied pools");
  const auto worker_a_json = DescribeWorker(a, worker_a, joint.builder_ids[0]);
  const auto worker_b_json = DescribeWorker(b, worker_b, joint.builder_ids[1]);
  const auto first_cancellation = CancelAndRetire(a, held.rows[0], baseline, 2);
  const auto after_a = UPipelineAdmission::Get().ReadReservations();
  const auto one = Sample(definitions, a, nullptr, &b, &worker_b);
  Require(MatchesAdmission(after_a, baseline, 1) && b.cache.GetAsyncBuilderInFlightCount() == 1 &&
              !previous.expired() && !current.expired() && SameFootprint(one.catalogs, joint.catalogs) &&
              one.builder_ids == joint.builder_ids && one.world_ids == joint.world_ids &&
              SameAuxiliaryPoolTopology(one, joint) &&
              one.active_workers == 1 && one.task_allocations == 1 && one.task_bytes < joint.task_bytes,
          "retirement of world one's worker does not retire world two's work or shared old A");

  const auto second_cancellation = CancelAndRetire(b, held.rows[1], baseline, 1);
  const auto after_b = UPipelineAdmission::Get().ReadReservations();
  const auto none = Sample(definitions, a, nullptr, &b);
  Require(MatchesAdmission(after_b, baseline, 0) && previous.expired() && !current.expired() &&
              Address(definitions->GetCatalogSnapshot().get()) == current_catalog &&
              none.catalogs.Catalogs() == 1 && none.catalogs.Wrappers() == 1 &&
              !none.catalogs.catalog_handles && !none.active_workers && !none.task_allocations && !none.task_bytes &&
              none.builder_ids == joint.builder_ids && none.world_ids == joint.world_ids &&
              SameAuxiliaryPoolTopology(none, joint),
          "last selected worker retires A pointee and all task credits, with B current");

  WriteExclusive(report, {{"schema", "s4.02.c06.two-world-stock-owner-join.v1"}, {"status", "PASS"},
      {"old_catalog", previous_catalog}, {"current_catalog", current_catalog}, {"definition_storage", Address(definitions.get())},
      {"pipeline_admission", Address(&UPipelineAdmission::Get())}, {"publisher_thread", publisher}, {"publish_ns", publish},
      {"snapshot_bytes_per_worker", sizeof(ChunkMeshSnapshot)}, {"workers", {worker_a_json, worker_b_json}},
      {"phases", {{"before", Describe(before)}, {"both_held", Describe(joint)},
                  {"first_retired", Describe(one)}, {"both_retired", Describe(none)}}},
      {"controls", {{"omit_second", Describe(omit_b)}, {"duplicate_first", Describe(duplicate_a)}, {"same_catalog_bytes", true}}},
      {"admission", {{"before", DescribeAdmission(baseline)}, {"both_held", DescribeAdmission(both_admission)},
                     {"first_retired", DescribeAdmission(after_a)}, {"both_retired", DescribeAdmission(after_b)}}},
      {"cancellations", {first_cancellation, second_cancellation}},
      {"previous_alive_after_first_cancel", true}, {"previous_weak_expired", true}, {"current_active", true},
      {"scope", "Two supplied actual worlds, cache-owned workers, and a separate block-catalog sum. Process cap and weak control reclamation remain unmeasured."}});
  std::cout << "two_world_catalog_owner_join worlds=2 active_old_jobs=2 status=PASS\n";
}
} // namespace two_world_catalog_owner_join_fixture
} // namespace cutum
