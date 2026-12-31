#pragma once

#include "Render/Mesh/GpuPackedHostPhase.h"
#include "Test/CatalogQueueOwnersCommon.h"
#include "Diagnostics/MemoryAccounting/CatalogConstructionComposition.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace running_mesh_catalog_join_fixture
{
using namespace cutum;
using catalog_queue_test::Gate;
using catalog_queue_test::Json;
using catalog_queue_test::Require;

inline uint64_t NowNs()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline uint64_t ThreadId()
{
#if defined(_WIN32)
  return ::GetCurrentThreadId();
#else
  return 0;
#endif
}

template <class T> uintptr_t Address(const T *value)
{
  return reinterpret_cast<uintptr_t>(value);
}

struct CensusRow
{
  CatalogStorageCensus storage;
  size_t catalog_handles{};

  size_t Catalogs() const { return storage.Objects(CatalogObjectKind::Blocks); }
  size_t Wrappers() const { return storage.Objects(CatalogObjectKind::BlockStorage); }
};

inline CensusRow Census(const CatalogRuntimeDomain &observer)
{
  const auto result = observer.Catalogs();
  Require(observer.Supported() && result.unordered_model_supported,
          "the catalog visitor uses the pinned, supported requested-byte profile");
  return {result, observer.Counts.catalog_handles};
}

inline std::array<size_t, 7> ByteTerms(const CensusRow &row)
{
  const auto &s = row.storage;
  return {s.object_bytes, s.vector_bytes, s.map_value_bytes, s.text_bytes,
          s.diagnostic_bytes, s.known_storage_bytes, s.msvc_unordered_extra_bytes};
}

inline bool SameFootprint(const CensusRow &left, const CensusRow &right)
{
  const auto &a = left.storage;
  const auto &b = right.storage;
  return left.Catalogs() == right.Catalogs() && left.Wrappers() == right.Wrappers() &&
         a.shared_owners == b.shared_owners && ByteTerms(left) == ByteTerms(right) &&
         a.strings == b.strings && a.vector_allocations == b.vector_allocations &&
         a.tables == b.tables && a.lists == b.lists && a.tree_tables == b.tree_tables;
}

inline Json ReportCensus(const CensusRow &row)
{
  const auto &s = row.storage;
  const auto upper = BoundRetainedCatalogRequests(s);
  Require(upper.supported && !upper.overflow && !upper.decoder_request_bytes &&
              !s.msvc_list_extra_bytes && !s.msvc_tree_extra_bytes,
          "the fixture's named catalog source upper is supported and contains no other backing");
  const auto named_payload = s.known_storage_bytes + s.msvc_unordered_extra_bytes;
  const auto alignment = 39 * (s.strings + s.vector_allocations + s.tables + s.lists + s.tree_tables);
  const auto control = 64 * s.shared_owners;
  Require(named_payload + alignment + control == upper.requested_heap_upper,
          "named payload and separate source allowances agree with the existing retained bound");
  return {{"catalogs", row.Catalogs()}, {"storage_wrappers", row.Wrappers()},
          {"catalog_handles", row.catalog_handles}, {"shared_owners", s.shared_owners},
          {"object_bytes", s.object_bytes}, {"vector_bytes", s.vector_bytes},
          {"map_value_bytes", s.map_value_bytes}, {"text_bytes", s.text_bytes},
          {"diagnostic_bytes", s.diagnostic_bytes}, {"known_bytes", s.known_storage_bytes},
          {"unordered_extra_bytes", s.msvc_unordered_extra_bytes},
          {"named_payload_backing_bytes", named_payload}, {"strings", s.strings},
          {"vector_allocations", s.vector_allocations}, {"tables", s.tables}, {"lists", s.lists},
          {"tree_tables", s.tree_tables}, {"alignment_upper_bytes", alignment},
          {"control_upper_bytes", control}, {"requested_source_upper_bytes", upper.requested_heap_upper},
          {"unordered_model_supported", s.unordered_model_supported}, {"overflow", s.overflow},
          {"source_upper_supported", upper.supported}, {"source_upper_overflow", upper.overflow}};
}

struct TableLayout
{
  size_t entries{}, buckets{};
};

template <class Table> TableLayout LayoutTable(const Table &table)
{
  return {table.size(), table.bucket_count()};
}

template <class Table> constexpr size_t TableNodeBytes()
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  return sizeof(std::_List_node<typename Table::value_type, void *>);
#else
  return 0;
#endif
}

inline Json ReportTable(const TableLayout &table)
{
  return {{"entries", table.entries}, {"buckets", table.buckets}};
}

struct TextLayout
{
  size_t size{}, capacity{};
  bool external{};
};

inline TextLayout LayoutText(const std::string &text)
{
  const auto data = Address(text.data()), object = Address(&text);
  return {text.size(), text.capacity(), data < object || data - object >= sizeof(text)};
}

inline Json ReportText(const TextLayout &text)
{
  return {{"size", text.size}, {"capacity", text.capacity}, {"external", text.external}};
}

struct CatalogLayout
{
  uintptr_t catalog{};
  BlockId block{};
  TableLayout by_id, names, dig;
  size_t types_size{}, types_capacity{};
  TextLayout definition_name, display_name, name_key;
  std::array<char, 5> definition_name_value{}, name_key_value{};
  unsigned display_fill_byte{};
  bool display_uniform{};
};

inline CatalogLayout LayoutCatalog(const BlockDefinitionCatalog &catalog)
{
  Require(catalog.ById.size() == 1 && catalog.NameToId.size() == 1,
          "the actual A/B catalog each owns one authored definition and name mapping");
  const auto &block = *catalog.ById.begin();
  const auto &named = *catalog.NameToId.begin();
  const auto &definition = block.second;
  Require(block.first == 8 && named.second == block.first &&
              definition.Name == "stone" && named.first == "stone" &&
              definition.DisplayName.size() == 4096 && definition.DigGroups.empty() &&
              definition.Types.empty(),
          "actual catalog leaves use the existing stone display-name fixture");
  CatalogLayout layout;
  layout.catalog = Address(&catalog);
  layout.block = block.first;
  layout.by_id = LayoutTable(catalog.ById);
  layout.names = LayoutTable(catalog.NameToId);
  layout.dig = LayoutTable(definition.DigGroups);
  layout.types_size = definition.Types.size();
  layout.types_capacity = definition.Types.capacity();
  layout.definition_name = LayoutText(definition.Name);
  layout.display_name = LayoutText(definition.DisplayName);
  layout.name_key = LayoutText(named.first);
  std::copy_n(definition.Name.begin(), layout.definition_name_value.size(), layout.definition_name_value.begin());
  std::copy_n(named.first.begin(), layout.name_key_value.size(), layout.name_key_value.begin());
  const char fill = definition.DisplayName.front();
  layout.display_fill_byte = static_cast<unsigned char>(fill);
  layout.display_uniform = std::all_of(definition.DisplayName.begin(), definition.DisplayName.end(),
                                       [fill](char value) { return value == fill; });
  return layout;
}

inline Json ReportCatalogLayout(const CatalogLayout &layout)
{
  return {{"catalog", layout.catalog}, {"block_id", layout.block},
          {"by_id", ReportTable(layout.by_id)}, {"name_to_id", ReportTable(layout.names)},
          {"dig_groups", ReportTable(layout.dig)},
          {"types_size", layout.types_size}, {"types_capacity", layout.types_capacity},
          {"definition_name", ReportText(layout.definition_name)}, {"display_name", ReportText(layout.display_name)},
          {"name_key", ReportText(layout.name_key)},
          {"definition_name_value", std::string(layout.definition_name_value.begin(), layout.definition_name_value.end())},
          {"name_key_value", std::string(layout.name_key_value.begin(), layout.name_key_value.end())},
          {"display_fill_byte", layout.display_fill_byte}, {"display_uniform", layout.display_uniform}};
}

inline Json ReportLayout(const CatalogLayout &previous, const CatalogLayout &current)
{
  using ById = decltype(BlockDefinitionCatalog::ById);
  using Names = decltype(BlockDefinitionCatalog::NameToId);
  using Dig = decltype(BlockDefinition::DigGroups);
  return {{"catalog_bytes", sizeof(BlockDefinitionCatalog)}, {"storage_bytes", sizeof(UBlockDefinitionStorage)},
          {"by_id_value_bytes", sizeof(ById::value_type)}, {"by_id_node_bytes", TableNodeBytes<ById>()},
          {"name_value_bytes", sizeof(Names::value_type)}, {"name_node_bytes", TableNodeBytes<Names>()},
          {"dig_value_bytes", sizeof(Dig::value_type)}, {"dig_node_bytes", TableNodeBytes<Dig>()},
          {"bucket_entry_bytes", 2 * sizeof(void *)}, {"types_element_bytes", sizeof(std::string)},
          {"text_element_bytes", sizeof(char)},
          {"previous", ReportCatalogLayout(previous)}, {"current", ReportCatalogLayout(current)}};
}

struct ReservationRow
{
  UPipelineAdmission::ReservationSnapshot admission;
  UAllocationCountingResource::Snapshot tasks;
  size_t tracked{}, completed{};
};

inline ReservationRow Reservations(const UAsyncMeshBuilder &builder)
{
  const auto queue = builder.GetRetryStorageSnapshot();
  return {UPipelineAdmission::Get().ReadReservations(), builder.InspectTaskStorage(),
          queue.in_flight_count, queue.completed_count};
}

inline Json ReportReservations(const ReservationRow &row)
{
  return {{"work_slots", row.admission.work_slots}, {"snapshot_bytes", row.admission.snapshot_bytes},
          {"result_bytes", row.admission.result_bytes}, {"gpu_bytes", row.admission.gpu_pending_bytes},
          {"task_bytes", row.tasks.live_bytes}, {"task_allocations", row.tasks.live_allocations},
          {"tracked_jobs", row.tracked}, {"completed", row.completed}};
}

struct RunningOwner
{
  uintptr_t builder{}, snapshot{}, world_geometry{}, result_catalog{}, geometry_catalog{}, current_catalog{};
  uint64_t job{}, submit_epoch{}, source_revision{}, worker_thread{}, hold_ns{}, inspect_ns{};
  glm::ivec3 coord{0};
  bool same_shared_owner{}, render_light_present{}, result_credit_present{};
};

class JoinObservation
{
public:
  JoinObservation(UAsyncMeshBuilder &builder, const std::shared_ptr<UBlockDefinitionStorage> &definitions,
                  const std::weak_ptr<const BlockDefinitionCatalog> &previous)
      : Builder(builder), Definitions(definitions), Previous(previous)
  {
    Require(!Current && !packed_host_phase::ObserveStockCpuWorker.load(std::memory_order_acquire),
            "one opted-in owning mesh callback is installed");
    Current = this;
    packed_host_phase::ObserveStockCpuWorker.store(&Observe, std::memory_order_release);
  }

  ~JoinObservation()
  {
    Held.Release();
    Inspected.Release();
    Require(Builder.WaitIdleFor(std::chrono::seconds(10)), "catalog callback owner retires before observer");
    packed_host_phase::ObserveStockCpuWorker.store(nullptr, std::memory_order_release);
    Current = nullptr;
  }

  Gate Held, Inspected;
  RunningOwner owner;
  CensusRow previous_only, current_only, joined, aliases, omitted;
  CatalogLayout previous_layout, current_layout;
  CatalogRuntimeDomain retained_weak_visitor;

private:
  UAsyncMeshBuilder &Builder;
  const std::shared_ptr<UBlockDefinitionStorage> &Definitions;
  const std::weak_ptr<const BlockDefinitionCatalog> &Previous;
  static inline JoinObservation *Current{};

  static void Observe(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
                      const MeshBuildResult &mesh) noexcept
  {
    auto &self = *Current;
    if (&builder != &self.Builder)
      return;
    try
    {
      self.Inspect(builder, snapshot, mesh);
    }
    catch (const std::exception &error)
    {
      Require(false, error.what());
    }
  }

  void Inspect(const UAsyncMeshBuilder &builder, const ChunkMeshSnapshot &snapshot,
               const MeshBuildResult &mesh)
  {
    Require(!owner.hold_ns && mesh.InputCatalog && mesh.GeometryInputs.catalog,
            "one real pre-credit CPU result supplies its captured material root");
    owner.builder = Address(&builder);
    owner.snapshot = Address(&snapshot);
    owner.world_geometry = Address(snapshot.worldGeometryIdentity.get());
    owner.result_catalog = Address(mesh.InputCatalog.get());
    owner.geometry_catalog = Address(mesh.GeometryInputs.catalog.get());
    owner.job = mesh.jobId;
    owner.submit_epoch = mesh.submitEpoch;
    owner.source_revision = mesh.sourceRevision;
    owner.worker_thread = ThreadId();
    owner.coord = mesh.coord;
    owner.same_shared_owner = !mesh.InputCatalog.owner_before(Previous) &&
                              !Previous.owner_before(mesh.InputCatalog) &&
                              !mesh.InputCatalog.owner_before(mesh.GeometryInputs.catalog) &&
                              !mesh.GeometryInputs.catalog.owner_before(mesh.InputCatalog);
    owner.render_light_present = snapshot.renderLight || mesh.RenderLight;
    owner.result_credit_present = bool(mesh.ResultCredit);
    owner.hold_ns = NowNs();
    Held.Pause();

    previous_layout = LayoutCatalog(*mesh.InputCatalog);
    {
      const auto active = Definitions->GetCatalogSnapshot();
      Require(bool(active), "the same definitions storage supplies its actual current catalog");
      owner.current_catalog = Address(active.get());
      current_layout = LayoutCatalog(*active);
    }
    Require(owner.current_catalog && owner.current_catalog != owner.result_catalog &&
                !owner.render_light_present && !owner.result_credit_present && owner.same_shared_owner &&
                owner.geometry_catalog == owner.result_catalog,
            "the old captured material and the current publication are distinct real catalog owners");
    CatalogRuntimeDomain old_observer, current_observer, alias_observer, omission_observer;
    old_observer.BlockCatalog(mesh.InputCatalog);
    previous_only = Census(old_observer);
    current_observer.BlockStorage(Definitions);
    current_only = Census(current_observer);
    retained_weak_visitor.BlockStorage(Definitions);
    retained_weak_visitor.MeshResult(mesh);
    joined = Census(retained_weak_visitor);
    alias_observer.BlockStorage(Definitions);
    alias_observer.MeshResult(mesh);
    alias_observer.BlockStorage(Definitions);
    alias_observer.MeshResult(mesh);
    alias_observer.BlockCatalog(mesh.InputCatalog);
    alias_observer.Geometry(mesh.GeometryInputs);
    aliases = Census(alias_observer);
    omission_observer.BlockStorage(Definitions);
    omitted = Census(omission_observer);
    owner.inspect_ns = NowNs();
    Inspected.Pause();
  }
};
} // namespace running_mesh_catalog_join_fixture

static void TestRunningMeshCatalogJoin(const char *path)
{
  using namespace running_mesh_catalog_join_fixture;
  const std::filesystem::path output(path);
  std::error_code directory_error;
  if (!output.parent_path().empty())
    std::filesystem::create_directories(output.parent_path(), directory_error);
  Require(!directory_error && ThreadId(), "the Windows named-profile fixture can write its receipt");
  const auto publisher_thread = ThreadId();

  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  const auto previous = catalog_queue_test::Publish(definitions, 20);
  const auto previous_catalog = Address(definitions->GetCatalogSnapshot().get());
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  catalog_queue_test::Scene(world, definitions.get());
  UAsyncMeshBuilder builder(1);
  const auto before = Reservations(builder);
  const auto late_before = builder.GetDiscardedLateCount();
  const auto late_epoch_before = builder.GetDiscardedLateEpochCount();
  const glm::ivec3 coord(0);
  constexpr uint64_t revision = 71;
  auto capture = ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr,
                                            MeshLightInputs::PhysicalField);
  Require(previous_catalog && !previous.expired() && builder.GetWorkerCount() == 1 &&
              before.tracked == 0 && before.completed == 0 && before.tasks.live_allocations == 0 &&
              capture.worldGeometryIdentity && !capture.renderLight,
          "start with one live old publication and a distinct uncredited work slot");
  const auto world_geometry = Address(capture.worldGeometryIdentity.get());
  catalog_queue_test::ReleaseReads();

  JoinObservation observation(builder, definitions, previous);
  Require(builder.EnqueueDetailed(std::move(capture), registry, true) == MeshEnqueueResult::Accepted,
          "the real builder accepts the forced stock CPU job");
  observation.Held.Wait();
  const auto &owner = observation.owner;
  const auto held = Reservations(builder);
  Require(owner.builder == Address(&builder) && owner.snapshot && owner.world_geometry == world_geometry &&
              owner.coord == coord && owner.job && owner.submit_epoch && owner.source_revision == revision &&
              owner.worker_thread && owner.worker_thread != publisher_thread &&
              owner.result_catalog == previous_catalog && owner.geometry_catalog == previous_catalog &&
              owner.same_shared_owner && !owner.render_light_present && !owner.result_credit_present,
          "an actual separate worker holds the exact original catalog before result admission");
  Require(held.tracked == 1 && held.completed == 0 && held.tasks.live_allocations == before.tasks.live_allocations + 1 &&
              held.tasks.live_bytes >= sizeof(ChunkMeshSnapshot) &&
              held.admission.work_slots == before.admission.work_slots + 1 &&
              held.admission.snapshot_bytes == before.admission.snapshot_bytes + sizeof(ChunkMeshSnapshot) &&
              held.admission.result_bytes == before.admission.result_bytes &&
              held.admission.gpu_pending_bytes == before.admission.gpu_pending_bytes,
          "held real task and inline capture retain only their pre-result reservations");

  const auto current = catalog_queue_test::Publish(definitions, 21);
  const auto publish_ns = NowNs();
  const auto current_catalog = Address(definitions->GetCatalogSnapshot().get());
  catalog_queue_test::ReleaseReads();
  const bool old_live_while_held = !previous.expired();
  Require(old_live_while_held && !current.expired() && current_catalog != previous_catalog,
          "replacing Active preserves the old catalog only through its running owner");
  observation.Held.Release();
  observation.Inspected.Wait();

  const auto &old_row = observation.previous_only;
  const auto &current_row = observation.current_only;
  const auto &union_row = observation.joined;
  const auto &alias_row = observation.aliases;
  const auto &omission_row = observation.omitted;
  Require(owner.current_catalog == current_catalog &&
              owner.hold_ns < publish_ns && publish_ns < owner.inspect_ns &&
              observation.previous_layout.catalog == previous_catalog &&
              observation.current_layout.catalog == current_catalog &&
              observation.previous_layout.display_fill_byte == 'u' &&
              observation.current_layout.display_fill_byte == 'v' &&
              observation.previous_layout.display_uniform && observation.current_layout.display_uniform,
          "both exact publications are identified in the stable held-worker phase");
  Require(old_row.Catalogs() == 1 && old_row.Wrappers() == 0 &&
              current_row.Catalogs() == 1 && current_row.Wrappers() == 1 &&
              union_row.Catalogs() == 2 && union_row.Wrappers() == 1 &&
              old_row.catalog_handles == 1 && current_row.catalog_handles == 0 &&
              union_row.catalog_handles == 2 && alias_row.catalog_handles == 3 &&
              union_row.storage.shared_owners == old_row.storage.shared_owners + current_row.storage.shared_owners,
          "the typed running and current inputs each contribute exactly one distinct catalog");
  const auto old_terms = ByteTerms(old_row);
  const auto current_terms = ByteTerms(current_row);
  const auto union_terms = ByteTerms(union_row);
  for (size_t i = 0; i < union_terms.size(); ++i)
    Require(current_terms[i] <= SIZE_MAX - old_terms[i] && union_terms[i] == current_terms[i] + old_terms[i],
            "the actual previous catalog contributes one independently counted byte subtotal");
  Require(SameFootprint(union_row, alias_row) && SameFootprint(current_row, omission_row),
          "repeated typed aliases charge once and omitting the running owner loses exactly one catalog");

  const auto dispatch = [&](size_t pending, size_t active, size_t live) {
    const auto row = builder.InspectDispatchStorage();
    Require(row && row->workers == 1 && row->pending == pending && row->active == active &&
                row->tasks == live && row->taskBytes == live * held.tasks.live_bytes &&
                row->snapshotReservation == live * sizeof(ChunkMeshSnapshot),
            "dispatch storage matches actual queued and running tasks through cancellation");
    return Json{{"pending", row->pending}, {"active", row->active}, {"tasks", row->tasks},
                {"task_bytes", row->taskBytes}, {"snapshot_reservation", row->snapshotReservation}};
  };
  const auto running_dispatch = dispatch(0, 1, 1);
  auto second = ChunkMeshSnapshot::Capture(world, glm::ivec3(1, 0, 0), revision + 1,
                                            nullptr, nullptr, MeshLightInputs::PhysicalField);
  Require(builder.EnqueueDetailed(std::move(second), registry, true) == MeshEnqueueResult::Accepted,
          "the sole worker remains held while the next mesh waits");
  catalog_queue_test::ReleaseReads();
  const auto queued_dispatch = dispatch(1, 1, 2);
  const auto queued = Reservations(builder);
  Require(queued.tracked == 2 && queued.admission.work_slots == held.admission.work_slots + 1 &&
              queued.admission.snapshot_bytes == held.admission.snapshot_bytes + sizeof(ChunkMeshSnapshot),
          "the second dispatch holds one additional slot and snapshot");
  builder.CancelPending();
  const auto cancel_ns = NowNs();
  const auto cancelled = Reservations(builder);
  const auto cancelled_dispatch = dispatch(0, 1, 1);
  const bool old_live_after_cancel = !previous.expired();
  Require(old_live_after_cancel && owner.inspect_ns < cancel_ns && cancelled.tracked == 0 &&
              cancelled.completed == held.completed &&
              cancelled.tasks.live_bytes == held.tasks.live_bytes &&
              cancelled.tasks.live_allocations == held.tasks.live_allocations &&
              cancelled.admission.work_slots == held.admission.work_slots &&
              cancelled.admission.snapshot_bytes == held.admission.snapshot_bytes &&
              cancelled.admission.result_bytes == held.admission.result_bytes &&
              cancelled.admission.gpu_pending_bytes == held.admission.gpu_pending_bytes,
          "cancellation removes tracked permission while the real callback still owns A and the reservations");
  const auto release_ns = NowNs();
  observation.Inspected.Release();
  Require(builder.WaitIdleFor(std::chrono::seconds(10)), "the actual stock task exits after cancellation");
  const auto idle_ns = NowNs();
  const auto late_completed = builder.DrainCompleted(1).size();
  const auto late_epoch_discard_delta = builder.GetDiscardedLateEpochCount() - late_epoch_before;
  const auto late_discard_delta = builder.GetDiscardedLateCount() - late_before;
  const auto retry_debt = builder.SnapshotDiscardedRetries().size() + builder.SnapshotOverflowRetries().size();
  const auto after = Reservations(builder);
  const auto idle_dispatch = dispatch(0, 0, 0);
  const bool old_expired_after_idle = previous.expired();
  const bool current_alive = !current.expired() && Address(definitions->GetCatalogSnapshot().get()) == current_catalog;
  const bool weak_visitor_alive = observation.retained_weak_visitor.Catalogs().Objects(CatalogObjectKind::Blocks) == 2;
  CatalogRuntimeDomain final_observer;
  final_observer.BlockStorage(definitions);
  const auto final_current = Census(final_observer);
  Require(cancel_ns < release_ns && release_ns < idle_ns && old_expired_after_idle &&
              current_alive && weak_visitor_alive && SameFootprint(current_row, final_current) &&
              late_completed == 0 && late_epoch_discard_delta == 1 && late_discard_delta == 1 &&
              retry_debt == 0 && ReportReservations(before) == ReportReservations(after),
          "canceled old payload retires with no late result or debt while the weak visitor and current B remain");

  catalog_queue_test::WriteReport(path, {
      {"schema", "catalog-running-mesh-owner-join.v1"}, {"status", "PASS"},
      {"dispatch", {running_dispatch, queued_dispatch, cancelled_dispatch, idle_dispatch}},
      {"queued", ReportReservations(queued)},
      {"owner", {{"builder", owner.builder}, {"definitions", Address(definitions.get())},
                 {"job", owner.job}, {"submit_epoch", owner.submit_epoch}, {"source_revision", owner.source_revision},
                 {"coord", {owner.coord.x, owner.coord.y, owner.coord.z}}, {"snapshot_id", owner.snapshot},
                 {"world_geometry", owner.world_geometry}, {"worker_thread", owner.worker_thread},
                 {"publisher_thread", publisher_thread}, {"previous_catalog", previous_catalog},
                 {"result_catalog", owner.result_catalog}, {"geometry_catalog", owner.geometry_catalog},
                 {"current_catalog", current_catalog}, {"same_shared_owner", owner.same_shared_owner},
                 {"render_light_present", owner.render_light_present}, {"result_credit_present", owner.result_credit_present},
                 {"hold_ns", owner.hold_ns}, {"publish_ns", publish_ns}, {"inspect_ns", owner.inspect_ns},
                 {"cancel_ns", cancel_ns}, {"release_ns", release_ns}, {"idle_ns", idle_ns}}},
      {"layout", ReportLayout(observation.previous_layout, observation.current_layout)},
      {"rows", {{"previous_only", ReportCensus(old_row)}, {"current_only", ReportCensus(current_row)},
                {"union", ReportCensus(union_row)}, {"aliases", ReportCensus(alias_row)},
                {"omitted", ReportCensus(omission_row)}, {"final_current", ReportCensus(final_current)}}},
      {"reservations", {{"before", ReportReservations(before)}, {"held", ReportReservations(held)},
                        {"cancelled_while_held", ReportReservations(cancelled)}, {"after", ReportReservations(after)}}},
      {"retirement", {{"old_live_while_held", old_live_while_held}, {"old_live_after_cancel", old_live_after_cancel},
                      {"old_expired_after_idle", old_expired_after_idle}, {"current_alive", current_alive},
                      {"weak_visitor_alive", weak_visitor_alive}, {"late_completed", late_completed},
                      {"late_epoch_discard_delta", late_epoch_discard_delta}, {"late_discard_delta", late_discard_delta},
                      {"retry_debt", retry_debt}}},
  });
}
