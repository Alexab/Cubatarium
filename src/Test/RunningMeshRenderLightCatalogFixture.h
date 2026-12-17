#pragma once

#include "Test/RunningMeshCatalogJoinFixture.h"

namespace cutum::running_mesh_render_light_catalog_fixture
{
using namespace running_mesh_catalog_join_fixture;

using WeakCatalog = std::weak_ptr<const BlockDefinitionCatalog>;

template <class Left, class Right>
bool SameOwner(const Left &left, const Right &right)
{
  return !left.owner_before(right) && !right.owner_before(left);
}

struct Owner
{
  uintptr_t snapshot{}, volume{}, world_geometry{}, field{}, result_field{}, material{}, geometry{}, active{};
  uint64_t job{}, epoch{}, revision{}, worker_thread{}, hold_ns{}, inspect_ns{};
  uint64_t field_incarnation{}, field_revision{};
  glm::ivec3 coord{0};
  bool source_and_result_share_field{}, result_and_geometry_share_material{}, pre_result_credit{};
};

class Observation
{
public:
  Observation(UAsyncMeshBuilder &builder, const std::shared_ptr<UBlockDefinitionStorage> &definitions,
              const WeakCatalog &field, const WeakCatalog &material)
      : Builder(builder), Definitions(definitions), Field(field), Material(material)
  {
    Require(!Current && !packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire),
            "the running render-light catalog observer is exclusive");
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&Observe, std::memory_order_release);
  }

  ~Observation()
  {
    Held.Release();
    Inspected.Release();
    Require(Builder.WaitIdleFor(std::chrono::seconds(10)), "the owning callback retires before its observer");
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  Gate Held, Inspected;
  Owner owner;
  CatalogLayout field_layout, material_layout, active_layout;
  CensusRow field_only, material_only, active_only, joined, aliases, omitted;
  CatalogRuntimeDomain weak_visitor;

private:
  UAsyncMeshBuilder &Builder;
  const std::shared_ptr<UBlockDefinitionStorage> &Definitions;
  const WeakCatalog &Field;
  const WeakCatalog &Material;
  static inline Observation *Current{};

  static void Observe(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                      const MeshBuildResult &result) noexcept
  {
    auto &self = *Current;
    if (&builder != &self.Builder)
      return;
    try
    {
      self.Inspect(snapshot, result);
    }
    catch (const std::exception &error)
    {
      Require(false, error.what());
    }
  }

  void Inspect(const ChunkMeshSnapshot &snapshot, const MeshBuildResult &result)
  {
    Require(!owner.hold_ns && snapshot.lightInputs == MeshLightInputs::Baked &&
                result.lightInputs == MeshLightInputs::Baked && snapshot.renderLight && result.RenderLight &&
                result.InputCatalog && result.GeometryInputs.catalog && snapshot.worldGeometryIdentity &&
                !result.batches.empty() && !result.ResultCredit && !result.PendingSnapshot,
            "one actual Baked stock worker owns geometry and old render light before result credit");
    const auto &light = *snapshot.renderLight;
    const auto &result_light = *result.RenderLight;
    const auto &a = light.GeometryInputs().catalog;
    const auto &b = result.InputCatalog;
    Require(a && b && a.get() != b.get() && !SameOwner(a, b) && SameOwner(a, Field) &&
                SameOwner(b, Material) && a == result_light.GeometryInputs().catalog &&
                SameOwner(a, result_light.GeometryInputs().catalog) &&
                light.Volume() && light.Volume() == result_light.Volume() &&
                SameOwner(light.Volume(), result_light.Volume()) &&
                light.FieldIncarnation() == result_light.FieldIncarnation() &&
                light.FieldRevision() == result_light.FieldRevision() &&
                b == result.GeometryInputs.catalog && SameOwner(b, result.GeometryInputs.catalog) &&
                snapshot.worldGeometryIdentity == result.GeometryInputs.world_geometry_identity,
            "borrowed snapshot and result share certified field A and material B through their typed roots");
    owner.snapshot = Address(&snapshot);
    owner.world_geometry = Address(snapshot.worldGeometryIdentity.get());
    owner.volume = Address(light.Volume().get());
    owner.field = Address(a.get());
    owner.result_field = Address(result_light.GeometryInputs().catalog.get());
    owner.material = Address(b.get());
    owner.geometry = Address(result.GeometryInputs.catalog.get());
    owner.job = result.jobId;
    owner.epoch = result.submitEpoch;
    owner.revision = result.sourceRevision;
    owner.coord = result.coord;
    owner.worker_thread = ThreadId();
    owner.field_incarnation = light.FieldIncarnation();
    owner.field_revision = light.FieldRevision();
    owner.source_and_result_share_field = SameOwner(a, result_light.GeometryInputs().catalog);
    owner.result_and_geometry_share_material = SameOwner(b, result.GeometryInputs.catalog);
    owner.pre_result_credit = !result.ResultCredit;
    owner.hold_ns = NowNs();
    Held.Pause();

    field_layout = LayoutCatalog(*a);
    material_layout = LayoutCatalog(*b);
    {
      const auto active = Definitions->GetCatalogSnapshot();
      Require(active && active.get() != a.get() && active.get() != b.get() &&
                  !SameOwner(active, a) && !SameOwner(active, b),
              "the same storage has actually published a third distinct catalog C");
      owner.active = Address(active.get());
      active_layout = LayoutCatalog(*active);
    }

    CatalogRuntimeDomain a_only, b_only, c_only, omitted_a, duplicates;
    a_only.MeshSnapshot(snapshot);
    b_only.BlockCatalog(b);
    b_only.Geometry(result.GeometryInputs);
    c_only.BlockStorage(Definitions);
    field_only = Census(a_only);
    material_only = Census(b_only);
    active_only = Census(c_only);

    weak_visitor.MeshSnapshot(snapshot);
    weak_visitor.MeshResult(result);
    weak_visitor.BlockStorage(Definitions);
    joined = Census(weak_visitor);
    omitted_a.BlockCatalog(b);
    omitted_a.Geometry(result.GeometryInputs);
    omitted_a.BlockStorage(Definitions);
    omitted = Census(omitted_a);
    duplicates.MeshResult(result);
    duplicates.BlockStorage(Definitions);
    duplicates.MeshSnapshot(snapshot);
    duplicates.MeshResult(result);
    duplicates.MeshSnapshot(snapshot);
    duplicates.BlockStorage(Definitions);
    duplicates.BlockCatalog(a);
    duplicates.BlockCatalog(b);
    aliases = Census(duplicates);
    owner.inspect_ns = NowNs();
    Inspected.Pause();
  }
};

inline void RequireSum(const CensusRow &combined, const CensusRow &left, const CensusRow &right)
{
  const auto totals = ByteTerms(combined);
  const auto first = ByteTerms(left);
  const auto second = ByteTerms(right);
  for (size_t i = 0; i < totals.size(); ++i)
    Require(first[i] <= SIZE_MAX - second[i] && totals[i] == first[i] + second[i],
            "each distinct catalog contributes one named byte subtotal");
}

inline void WriteExclusive(const std::filesystem::path &path, const Json &report)
{
#if defined(_WIN32)
  const auto payload = report.dump(2) + '\n';
  Require(payload.size() <= MAXDWORD, "the receipt fits one file write");
  const auto file = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  Require(file != INVALID_HANDLE_VALUE, "open a fresh running render-light catalog receipt");
  DWORD written{};
  const auto stored = ::WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
  const auto closed = ::CloseHandle(file);
  Require(stored && closed && written == payload.size(), "write the complete catalog receipt");
#else
  (void)path;
  (void)report;
  Require(false, "the running render-light catalog receipt pins the Windows MSVC profile");
#endif
}

inline void Run(const std::filesystem::path &report)
{
  std::error_code error;
  if (!report.parent_path().empty())
    std::filesystem::create_directories(report.parent_path(), error);
  Require(!error, "create the receipt parent directory");
  const auto already_written = std::filesystem::exists(report, error);
  Require(!error && !already_written && ThreadId(),
          "use a fresh output in the Windows named-source profile");

  const auto publisher_thread = ThreadId();
  const glm::ivec3 coord(0);
  const glm::ivec3 cell(4, 5, 4);
  constexpr uint64_t revision = 72;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  const auto field = catalog_queue_test::Publish(definitions, 50);
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  catalog_queue_test::Scene(world, definitions.get());
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  {
    auto light = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Require(light.inputs_complete && light.chunks.size() == 1 && light.chunks[0].padded_light,
            "the real RQ01 relight solver returns the padded field for A");
    world.GetChunkManager().GetChunk(coord)->ReplaceComputedLightVolume(*light.chunks[0].padded_light, true, true);
    Require(world.RecordLightCalculation(light, definitions->GetCatalogSnapshot()) == 1,
            "install the current physical light calculation before material replacement");
  }
  const auto sample = world.SampleSceneLight(cell, SceneLightPolicy::Physical);
  auto capture = ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr, MeshLightInputs::Baked);
  Require(sample.state == SceneLightState::Computed && sample.IsReady() && sample.field_incarnation &&
              sample.field_revision && capture.renderLight && capture.renderLight->Volume() &&
              SameOwner(capture.renderLight->GeometryInputs().catalog, field) &&
              capture.renderLight->FieldIncarnation() == sample.field_incarnation &&
              capture.renderLight->FieldRevision() == sample.field_revision,
          "the actual Baked snapshot retains the previously current physical field A");
  const auto field_address = Address(capture.renderLight->GeometryInputs().catalog.get());
  const auto volume_address = Address(capture.renderLight->Volume().get());
  const std::weak_ptr<const SectionLightVolume> volume = capture.renderLight->Volume();
  const auto world_geometry = Address(capture.worldGeometryIdentity.get());
  const auto material = catalog_queue_test::Publish(definitions, 51);
  const auto material_address = Address(definitions->GetCatalogSnapshot().get());
  Require(field_address && material_address && field_address != material_address,
          "field A and material publication B each have an actual source identity");
  catalog_queue_test::ReleaseReads();

  UAsyncMeshBuilder builder(1);
  const auto before = Reservations(builder);
  const auto late_before = builder.GetDiscardedLateCount();
  const auto late_epoch_before = builder.GetDiscardedLateEpochCount();
  Require(builder.GetWorkerCount() == 1 && !before.tracked && !before.completed &&
              !before.tasks.live_allocations,
          "start with an idle single-worker builder");
  Observation observation(builder, definitions, field, material);
  Require(builder.EnqueueDetailed(std::move(capture), registry, true) == MeshEnqueueResult::Accepted,
          "the real builder admits one Baked stock CPU job under material B");
  observation.Held.Wait();
  const auto &owner = observation.owner;
  const auto held = Reservations(builder);
  Require(owner.snapshot && owner.world_geometry == world_geometry && owner.volume == volume_address &&
              owner.coord == coord && owner.job && owner.epoch && owner.revision == revision &&
              owner.worker_thread && owner.worker_thread != publisher_thread &&
              owner.field == field_address && owner.result_field == field_address &&
              owner.material == material_address && owner.geometry == material_address &&
              owner.field_incarnation == sample.field_incarnation && owner.field_revision == sample.field_revision &&
              held.tracked == 1 && !held.completed && held.tasks.live_allocations == before.tasks.live_allocations + 1 &&
              held.tasks.live_bytes >= sizeof(ChunkMeshSnapshot) &&
              held.admission.work_slots == before.admission.work_slots + 1 &&
              held.admission.snapshot_bytes == before.admission.snapshot_bytes + sizeof(ChunkMeshSnapshot) &&
              held.admission.result_bytes == before.admission.result_bytes &&
              held.admission.gpu_pending_bytes == before.admission.gpu_pending_bytes,
          "the owning worker holds the initial field, material and pre-credit reservations");

  world.Clear();
  const auto active = catalog_queue_test::Publish(definitions, 52);
  const auto publish_ns = NowNs();
  const auto active_address = Address(definitions->GetCatalogSnapshot().get());
  catalog_queue_test::ReleaseReads();
  const bool field_held = !field.expired();
  const bool material_held = !material.expired();
  Require(field_held && material_held && !volume.expired() && !active.expired() && active_address != field_address &&
              active_address != material_address,
          "retiring the live field and publishing C leaves the two captured catalogs with the worker");
  observation.Held.Release();
  observation.Inspected.Wait();

  const auto &a = observation.field_only;
  const auto &b = observation.material_only;
  const auto &c = observation.active_only;
  const auto &joint = observation.joined;
  const auto &aliases = observation.aliases;
  const auto &omitted = observation.omitted;
  Require(owner.hold_ns < publish_ns && publish_ns < owner.inspect_ns && owner.active == active_address &&
              observation.field_layout.catalog == field_address && observation.material_layout.catalog == material_address &&
              observation.active_layout.catalog == active_address && observation.field_layout.display_uniform &&
              observation.material_layout.display_uniform && observation.active_layout.display_uniform &&
              observation.field_layout.display_fill_byte == 'y' && observation.material_layout.display_fill_byte == 'z' &&
              observation.active_layout.display_fill_byte == 'a',
          "field A, material B and active C each join the authored catalog used in their actual phase");
  Require(a.Catalogs() == 1 && !a.Wrappers() && a.catalog_handles == 1 &&
              b.Catalogs() == 1 && !b.Wrappers() && b.catalog_handles == 2 &&
              c.Catalogs() == 1 && c.Wrappers() == 1 && !c.catalog_handles &&
              joint.Catalogs() == 3 && joint.Wrappers() == 1 && joint.catalog_handles == 4 &&
              joint.storage.shared_owners == a.storage.shared_owners + b.storage.shared_owners + c.storage.shared_owners &&
              omitted.Catalogs() == 2 && omitted.Wrappers() == 1 && omitted.catalog_handles == 2 &&
              aliases.catalog_handles == 6 && SameFootprint(joint, aliases) && !SameFootprint(joint, omitted),
          "actual A/B/C roots each charge once, omission loses A and repeated handles do not multiply backing");
  RequireSum(omitted, b, c);
  RequireSum(joint, a, omitted);

  builder.CancelPending();
  const auto cancel_ns = NowNs();
  const auto cancelled = Reservations(builder);
  const bool field_after_cancel = !field.expired();
  const bool material_after_cancel = !material.expired();
  const bool volume_after_cancel = !volume.expired();
  auto retained_owners = ReportReservations(held);
  retained_owners["tracked_jobs"] = 0;
  Require(owner.inspect_ns < cancel_ns && field_after_cancel && material_after_cancel && volume_after_cancel &&
              ReportReservations(cancelled) == retained_owners,
          "cancel retires permission while the real worker still owns A, B and admission credits");
  const auto release_ns = NowNs();
  observation.Inspected.Release();
  Require(builder.WaitIdleFor(std::chrono::seconds(10)), "wait for the canceled running task to retire");
  const auto idle_ns = NowNs();
  const auto after = Reservations(builder);
  const auto completed = builder.DrainCompleted(1).size();
  const auto retry_debt = builder.SnapshotDiscardedRetries().size() + builder.SnapshotOverflowRetries().size();
  const auto late = builder.GetDiscardedLateCount() - late_before;
  const auto late_epoch = builder.GetDiscardedLateEpochCount() - late_epoch_before;
  const bool field_expired = field.expired();
  const bool material_expired = material.expired();
  const bool volume_expired = volume.expired();
  const bool active_alive = !active.expired() && Address(definitions->GetCatalogSnapshot().get()) == active_address;
  CatalogRuntimeDomain idle_observer;
  idle_observer.BlockStorage(definitions);
  const auto idle = Census(idle_observer);
  const bool weak_visitor_alive = observation.weak_visitor.Catalogs().Objects(CatalogObjectKind::Blocks) == 3;
  Require(cancel_ns < release_ns && release_ns < idle_ns && field_expired && material_expired && volume_expired &&
              active_alive && weak_visitor_alive && SameFootprint(idle, c) && !completed && !retry_debt &&
              late == 1 && late_epoch == 1 && ReportReservations(after) == ReportReservations(before),
          "after idle both old pointees expire, C remains live and no result, retry or work credit escapes");

  auto layout = ReportLayout(observation.material_layout, observation.active_layout);
  layout.erase("previous");
  layout.erase("current");
  layout["field_a"] = ReportCatalogLayout(observation.field_layout);
  layout["material_b"] = ReportCatalogLayout(observation.material_layout);
  layout["active_c"] = ReportCatalogLayout(observation.active_layout);
  WriteExclusive(report, {
      {"schema", "catalog-running-mesh-render-light-join.v1"}, {"status", "PASS"},
      {"owner", {{"builder", Address(&builder)}, {"definitions", Address(definitions.get())},
                 {"snapshot", owner.snapshot}, {"volume", owner.volume}, {"world_geometry", owner.world_geometry},
                 {"coord", {owner.coord.x, owner.coord.y, owner.coord.z}}, {"job", owner.job},
                 {"submit_epoch", owner.epoch}, {"source_revision", owner.revision}, {"light_inputs", "Baked"},
                 {"field_a", owner.field}, {"result_field_a", owner.result_field}, {"material_b", owner.material},
                 {"geometry_b", owner.geometry}, {"active_c", owner.active},
                 {"source_and_result_share_field", owner.source_and_result_share_field},
                 {"result_and_geometry_share_material", owner.result_and_geometry_share_material},
                 {"pre_result_credit", owner.pre_result_credit},
                 {"worker_thread", owner.worker_thread}, {"publisher_thread", publisher_thread},
                 {"hold_ns", owner.hold_ns}, {"publish_ns", publish_ns}, {"inspect_ns", owner.inspect_ns},
                 {"cancel_ns", cancel_ns}, {"release_ns", release_ns}, {"idle_ns", idle_ns}}},
      {"field_before_replacement", {{"state", "Computed"}, {"cell", {cell.x, cell.y, cell.z}}, {"packed", *sample.packed},
                                     {"incarnation", owner.field_incarnation}, {"revision", owner.field_revision}}},
      {"layout", std::move(layout)},
      {"rows", {{"field_only", ReportCensus(a)}, {"material_only", ReportCensus(b)},
                {"active_only", ReportCensus(c)}, {"union", ReportCensus(joint)},
                {"aliases", ReportCensus(aliases)}, {"omitted_field", ReportCensus(omitted)},
                {"final_active", ReportCensus(idle)}}},
      {"reservations", {{"before", ReportReservations(before)}, {"held", ReportReservations(held)},
                        {"cancelled_while_held", ReportReservations(cancelled)}, {"after", ReportReservations(after)}}},
      {"retirement", {{"field_held", field_held}, {"material_held", material_held},
                       {"field_after_cancel", field_after_cancel}, {"material_after_cancel", material_after_cancel},
                       {"volume_after_cancel", volume_after_cancel}, {"volume_expired", volume_expired},
                       {"field_expired", field_expired}, {"material_expired", material_expired},
                       {"active_alive", active_alive}, {"weak_visitor_alive", weak_visitor_alive},
                       {"late_completed", completed}, {"late_discard_delta", late},
                       {"late_epoch_discard_delta", late_epoch}, {"retry_debt", retry_debt}}},
  });
  std::cout << "running_baked_render_light_catalogs=3 status=PASS\n";
}
} // namespace cutum::running_mesh_render_light_catalog_fixture
