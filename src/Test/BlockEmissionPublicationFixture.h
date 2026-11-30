#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "Test/OrdinaryNewObservation.h"
#include "Core/Memory/StlSourceStorage.h"
#include "WorldGen/Core/CatalogConstructionComposition.h"
#include "WorldGen/Core/MergePublicationEnvelope.h"
#include <cstdio>
#include <optional>
#include <nlohmann/json.hpp>
#include <array>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace cutum::block_emission_publication_fixture
{
inline void Check(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline BlockDefinition StartDefinition()
{
  BlockDefinition definition;
  definition.Name = "emission_publication_fixture";
  definition.DisplayName = "Retained emission publication fixture";
  definition.Id = 8;
  definition.Lighting.Emission = 14;
  definition.Render.Style = BlockRenderStyle::Cutout;
  definition.Render.Transparent = true;
  definition.Animation.FrameCount = 2;
  definition.Physics.FluidPermeable = false;
  return definition;
}

inline void CheckStorage()
{
  UBlockDefinitionStorage storage;
  const auto empty = storage.GetCatalogSnapshot();
  const auto definition = StartDefinition();
  const auto id = definition.Id;
  storage.ReplaceAll({{id, definition}}, {{definition.Name, id}});
  const auto original = storage.GetCatalogSnapshot();
  const UBlockDefinitionStorage shared(storage);
  const auto detached = std::make_shared<BlockDefinitionCatalog>(*original);
  auto assigned = std::make_shared<BlockDefinitionCatalog>();
  *assigned = *original;
  Check(GeometryCatalogRevision({}) == 0 && !SameGeometryCatalog({}, {}) &&
            !SameGeometryCatalog(original, empty) && !SameGeometryCatalog(original, detached) &&
            !SameGeometryCatalog(original, assigned) && SameGeometryCatalog(original, shared.GetCatalogSnapshot()),
        "default, ordinary and detached catalogs have independent geometry identity; shared immutable copies alias");
  Check(storage.GetByIdFast(id)->Lighting.Emission == 14, "warm the full catalog TLS reader");
  Check(storage.TryReplaceEmission(original, id, 16).Status == BlockEmissionPublicationStatus::Unsupported &&
            storage.TryReplaceEmission(original, BLOCK_AIR, 6).Status == BlockEmissionPublicationStatus::Unsupported &&
            storage.TryReplaceEmission(original, 77, 6).Status == BlockEmissionPublicationStatus::Unsupported,
        "invalid emission and absent/air inputs cannot change the active catalog");
  const auto unchanged = storage.TryReplaceEmission(original, id, 14);
  Check(unchanged.Status == BlockEmissionPublicationStatus::Unchanged &&
            unchanged.PreviousCatalog == original && unchanged.CurrentCatalog == original &&
            storage.GetCatalogSnapshot() == original,
        "same scalar returns exact current identity without publication");

  std::mutex mutex;
  std::condition_variable cv;
  int ready = 0;
  bool go = false;
  std::array<BlockEmissionPublication, 2> results{};
  const auto submit = [&](size_t slot, int emission) {
    {
      std::unique_lock lock(mutex);
      ++ready;
      cv.notify_all();
      cv.wait(lock, [&] { return go; });
    }
    results[slot] = storage.TryReplaceEmission(original, id, emission);
  };
  std::thread first(submit, 0, 6);
  std::thread second(submit, 1, 9);
  {
    std::unique_lock lock(mutex);
    cv.wait(lock, [&] { return ready == 2; });
    go = true;
  }
  cv.notify_all();
  first.join();
  second.join();

  const auto &winner =
      results[results[0].Status == BlockEmissionPublicationStatus::Published ? 0 : 1];
  const auto &loser = &winner == &results[0] ? results[1] : results[0];
  const auto current = storage.GetCatalogSnapshot();
  Check(winner.Status == BlockEmissionPublicationStatus::Published &&
            loser.Status == BlockEmissionPublicationStatus::Conflict &&
            winner.PreviousCatalog == original && winner.CurrentCatalog == current &&
            winner.Id == id && winner.PreviousEmission == 14 && current != original &&
            SameGeometryCatalog(original, current),
        "one concurrent publication inherits lineage and the other loses its exact predecessor");
  Check(original->ById.at(id).Lighting.Emission == 14 &&
            current->ById.at(id).Lighting.Emission == winner.Emission &&
            storage.GetByIdFast(id)->Lighting.Emission == winner.Emission &&
            current->ById.at(id).Render.Style == definition.Render.Style &&
            current->ById.at(id).Render.Transparent == definition.Render.Transparent &&
            current->ById.at(id).Animation.FrameCount == definition.Animation.FrameCount &&
            current->ById.at(id).Physics.FluidPermeable == definition.Physics.FluidPermeable &&
            current->NameToId == original->NameToId,
        "old input remains immutable, new full value reaches a warmed reader, and material and names are preserved");
  Check(storage.TryReplaceEmission(original, id, 11).Status == BlockEmissionPublicationStatus::Conflict &&
            storage.GetCatalogSnapshot() == current,
        "a retained stale predecessor cannot write");

  auto replacement = current->ById.at(id);
  replacement.Render.Style = BlockRenderStyle::Cross;
  storage.ReplaceAll({{id, replacement}}, {{definition.Name, id}});
  const auto replaced = storage.GetCatalogSnapshot();
  Check(!SameGeometryCatalog(current, replaced) &&
            replaced->ById.at(id).Render.Style == BlockRenderStyle::Cross,
        "general source replacement changes geometry identity");
  UBlockDefinitionStorage::ReleaseThreadReads();
}

inline size_t CheckCommittedOverlay(const std::filesystem::path &scratch)
{
  auto placeholder = std::make_shared<UPlaceholderTextureCache>(
      scratch, 16, glm::vec3(0.4f));
  UBlockMergeRegistry merge;
  UBlockDefinitionStorage storage;
  merge.Rebuild({}, placeholder, 16);
  auto definition = StartDefinition();
  definition.Id = BLOCK_AIR;
  merge.RegisterRuntimeBlock(definition, {});
  const auto initial_flush = merge.FlushRuntimeOverlay();
  Check(initial_flush.PatchedDescriptors.size() == 1 && initial_flush.RemovedBlockIds.empty(),
        "ordinary registration commits one real runtime descriptor");
  const auto id = initial_flush.PatchedDescriptors.front().Id;
  merge.PopulateBlockDefinitionStorage(storage);
  const auto before_pending = storage.GetCatalogSnapshot();
  Check(id != BLOCK_AIR && merge.RegisterRuntimeBlock(definition, {}) == id &&
            merge.UpdateCommittedRuntimeEmission(storage, id, 6).Status ==
                BlockEmissionPublicationStatus::Unsupported &&
            storage.GetCatalogSnapshot() == before_pending,
        "a pending overlay refuses the scalar edit even for its already resolved ID");
  const auto flush = merge.FlushRuntimeOverlay();
  Check(flush.PatchedDescriptors.size() == 1 && flush.PatchedDescriptors.front().Id == id,
        "normal flush restores the committed fixed runtime descriptor");
  merge.PopulateBlockDefinitionStorage(storage);
  const auto original = storage.GetCatalogSnapshot();
  const auto *descriptor_owner = merge.GetCubeDescriptors().data();
  Check(id != BLOCK_AIR && original->ById.at(id).Lighting.Emission == 14,
        "actual resolved runtime ID owns initial emission");
  const auto check_descriptors = [&] {
    const auto &descriptors = merge.GetCubeDescriptors();
    const auto &before = flush.PatchedDescriptors.front();
    Check(descriptors.size() == 1 && descriptors.data() == descriptor_owner &&
              descriptors.front().Id == before.Id && descriptors.front().Name == before.Name &&
              descriptors.front().Stems == before.Stems &&
              descriptors.front().AnimFrames == before.AnimFrames,
          "scalar update preserves the exact existing descriptor backing and material identity");
  };

  size_t refusals = 0;
  BlockEmissionPublication publication;
  constexpr size_t fixture_attempt_limit = 64;
  for (; refusals < fixture_attempt_limit; ++refusals)
  {
    bool refused = false;
    {
      observation::Scope allocation(refusals);
      try { publication = merge.UpdateCommittedRuntimeEmission(storage, id, 6); }
      catch (const std::bad_alloc &) { refused = true; }
    }
    if (!refused)
      break;
    Check(observation::State.refusals && !observation::State.live && !observation::State.blocks &&
              storage.GetCatalogSnapshot() == original && original->ById.at(id).Lighting.Emission == 14,
          "each actual allocation refusal leaves the old authoritative owner and releases candidate storage");
    check_descriptors();
  }
  Check(refusals && refusals < fixture_attempt_limit &&
            publication.Status == BlockEmissionPublicationStatus::Published &&
            publication.PreviousEmission == 14 && publication.Emission == 6 &&
            publication.PreviousCatalog == original &&
            publication.CurrentCatalog == storage.GetCatalogSnapshot() &&
            SameGeometryCatalog(original, publication.CurrentCatalog),
        "retry commits the exact scalar once with its original lineage");
  check_descriptors();
  const auto done = merge.UpdateCommittedRuntimeEmission(storage, id, 6);
  Check(done.Status == BlockEmissionPublicationStatus::Unchanged &&
            done.CurrentCatalog == publication.CurrentCatalog,
        "both committed source records now accept the same emission as a no-op");

  auto conflicting = publication.CurrentCatalog->ById;
  conflicting.at(id).Lighting.Emission = 9;
  storage.ReplaceAll(std::move(conflicting), publication.CurrentCatalog->NameToId);
  const auto mismatched = storage.GetCatalogSnapshot();
  Check(merge.UpdateCommittedRuntimeEmission(storage, id, 3).Status == BlockEmissionPublicationStatus::Conflict &&
            storage.GetCatalogSnapshot() == mismatched,
        "divergent storage returns a conflict without changing the committed merge");
  merge.PopulateBlockDefinitionStorage(storage);
  const auto repopulated = storage.GetCatalogSnapshot();
  Check(repopulated->ById.at(id).Lighting.Emission == 6 &&
            !SameGeometryCatalog(repopulated, publication.CurrentCatalog),
        "ordinary repopulation sees the committed merged scalar with fresh geometry identity");
  merge.Rebuild({}, placeholder, 16);
  merge.PopulateBlockDefinitionStorage(storage);
  Check(storage.GetCatalogSnapshot()->ById.at(merge.LookupBlockName(definition.Name)).Lighting.Emission == 6,
        "ordinary merge rebuild sees the committed authored runtime scalar");
  return refusals;
}

inline void Run(const std::filesystem::path &scratch)
{
  std::filesystem::create_directories(scratch);
  CheckStorage();
  const auto refusals = CheckCommittedOverlay(scratch);
  std::cout << "block_emission_publication catalog_bytes=" << sizeof(BlockDefinitionCatalog)
            << " storage_bytes=" << sizeof(UBlockDefinitionStorage)
            << " clone_refusals=" << refusals << " competing_writers=2 winners=1"
            << " exact_predecessor=1 descriptor_retained=1 rebuild_scalar=6 status=PASS\n";
}

// C05 scoped actual request measurement. All formatter/census allocations run
// outside the active interval; the production clone is the only measured edit.
using CloneJson = nlohmann::json;
inline CloneJson CloneCounts(const observation::Counts &s)
{
  return {{"epoch", s.epoch}, {"live", s.live}, {"blocks", s.blocks}, {"peak", s.peak},
          {"attempts", s.attempts}, {"refusals", s.refusals}, {"max_request", s.max_request}};
}
inline CatalogStorageCensus CloneCensus(
    const std::shared_ptr<const BlockDefinitionCatalog> &first,
    const std::shared_ptr<const BlockDefinitionCatalog> &second = {})
{
  // Inspector is destroyed on return; it cannot accidentally retain a weak
  // control or strong catalog through the lifetime measurements below.
  detail::CatalogStorageInspector inspector;
  inspector.Blocks(first); inspector.Blocks(second);
  return inspector.Result;
}
inline CloneJson CloneSource(const CatalogStorageCensus &s)
{
  const auto bound = BoundRetainedCatalogRequests(s);
  return {{"catalogs", s.Objects(CatalogObjectKind::Blocks)}, {"shared_owners", s.shared_owners},
          {"known_bytes", s.known_storage_bytes}, {"unordered_extra_bytes", s.msvc_unordered_extra_bytes},
          {"requested_source_upper", bound.requested_heap_upper}, {"supported", bound.supported},
          {"overflow", bound.overflow}};
}
struct CloneMeasurementOwners
{
  UBlockMergeRegistry merge;
  std::optional<UBlockDefinitionStorage> storage;
  std::shared_ptr<UPlaceholderTextureCache> placeholder;
  BlockId id{BLOCK_AIR};
  const MergedCubeDesc *descriptor{};

  void Prepare(const std::filesystem::path &scratch, bool observe_old)
  {
    UBlockDefinitionStorage::ReleaseThreadReads();
    placeholder = std::make_shared<UPlaceholderTextureCache>(scratch, 16, glm::vec3(.4f));
    merge.Rebuild({}, placeholder, 16);
    auto definition = StartDefinition(); definition.Id = BLOCK_AIR;
    merge.RegisterRuntimeBlock(definition, {});
    const auto flush = merge.FlushRuntimeOverlay();
    Check(flush.PatchedDescriptors.size() == 1 && flush.RemovedBlockIds.empty(),
          "clone measurement uses the existing committed runtime definition");
    id = flush.PatchedDescriptors.front().Id;
    descriptor = merge.GetCubeDescriptors().data();
    storage.emplace();
    if (observe_old)
    {
      observation::Scope baseline;
      merge.PopulateBlockDefinitionStorage(*storage);
    }
    else merge.PopulateBlockDefinitionStorage(*storage);
    Check(id != BLOCK_AIR && storage->GetByIdFast(id)->Lighting.Emission == 14,
          "warm the real old catalog TLS outside the clone interval");
  }
  void CheckDescriptor() const
  {
    const auto &descriptors = merge.GetCubeDescriptors();
    Check(descriptors.size() == 1 && descriptors.data() == descriptor && descriptors.front().Id == id,
          "typed clone never replaces the source texture descriptor backing");
  }
};
struct CloneMeasuredWindow
{
  CloneMeasuredWindow()
  {
    const auto before = observation::Snapshot();
    Check(!before.active && before.epoch && before.live && before.blocks,
          "clone measurement reuses the old live owner's allocation epoch");
    std::lock_guard lock(observation::StateMutex);
    auto &s = observation::State;
    s.peak = s.live; s.attempts = s.refusals = s.max_request = 0;
    s.fail_after = s.max_single = SIZE_MAX; s.active = true;
  }
  ~CloneMeasuredWindow()
  {
    std::lock_guard lock(observation::StateMutex);
    observation::State.active = false;
  }
};
inline bool CloneWriteExclusive(const std::filesystem::path &path, const CloneJson &report)
{
  FILE *file = nullptr;
#ifdef _WIN32
  if (_wfopen_s(&file, path.c_str(), L"wbx") != 0) return false;
#else
  file = std::fopen(path.c_str(), "wbx");
#endif
  if (!file) return false;
  const auto text = report.dump(2) + "\n";
  const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  return std::fclose(file) == 0 && written;
}
inline int RunCloneMeasurement(const std::filesystem::path &scratch,
                                const std::filesystem::path &report_path)
{
  CloneJson report{{"schema", "block-emission-clone-measurement.v1"}, {"status", "FAIL"},
    {"refusals", CloneJson::array()}, {"lifetime", CloneJson::array()},
    {"scope", "One actual committed runtime emission catalog clone and its exact allocation-failure prefixes. C05 whole/C06/E12 remain OPEN; ordinary requested bytes are not RSS, committed heap or a process cap."}};
  try
  {
    Check(!std::filesystem::exists(report_path), "clone measurement report must be fresh");
    size_t coallocation = 0;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    coallocation = sizeof(std::_Ref_count_obj2<BlockDefinitionCatalog>);
#endif
    Check(StlSourceStorage::SupportedProfile() && coallocation,
          "clone measurement requires the existing pinned default MSVC shared/STL profile");
    report["layout"] = {{"catalog_bytes", sizeof(BlockDefinitionCatalog)},
                         {"storage_bytes", sizeof(UBlockDefinitionStorage)},
                         {"make_shared_catalog_request", coallocation},
                         {"profile", "StlSourceStorage::SupportedProfile/default make_shared"}};
    std::filesystem::create_directories(scratch);
    CloneMeasurementOwners owner;
    owner.Prepare(scratch / "single-clone", true);
    const auto entry = observation::Snapshot();
    auto old = owner.storage->GetCatalogSnapshot();
    std::weak_ptr<const BlockDefinitionCatalog> weak_old = old;
    const auto old_source = CloneCensus(old);
    const auto old_bound = BoundRetainedCatalogRequests(old_source);
    // Source charge is fixed BEFORE the measured clone. This existing broader
    // production definition-publication envelope covers its catalog copy and
    // deep-copy/node/bucket construction, including transient staging. It is
    // conservative for the typed clone, which makes no manifest/texture edit.
    const auto clone_domain = InspectDefinitionPublication(owner.merge);
    const auto clone_bound = BoundDefinitionPublication(clone_domain);
    const auto overlap_bound = ComposeCatalogConstruction(old_bound,
        clone_bound.requested_heap_upper, clone_bound.supported, clone_bound.overflow);
    Check(old_bound.supported && !old_bound.overflow && clone_bound.supported &&
              !clone_bound.overflow && overlap_bound.supported && !overlap_bound.overflow &&
              clone_bound.shared_blocks_bytes == coallocation && entry.live <= old_bound.requested_heap_upper,
          "predeclared source charge supports this actual old owner and production clone");
    report["source_before_clone"] = {{"old_catalog", CloneSource(old_source)},
      {"clone_domain_rows", clone_domain.rows}, {"clone_domain_copied_heap_upper", clone_domain.copied_heap_upper},
      {"clone_additional_upper", clone_bound.requested_heap_upper},
      {"old_plus_clone_source_upper", overlap_bound.requested_heap_upper},
      {"charge", "Existing BoundDefinitionPublication from the same committed Merge; a conservative construction superclass, never fitted to the observed peak."}};
    BlockEmissionPublication publication;
    {
      CloneMeasuredWindow measured;
      publication = owner.merge.UpdateCommittedRuntimeEmission(*owner.storage, owner.id, 6);
    }
    const auto normal = observation::Snapshot();
    Check(publication.Status == BlockEmissionPublicationStatus::Published && normal.epoch == entry.epoch &&
              normal.attempts && !normal.refusals && normal.live > entry.live &&
              normal.peak <= overlap_bound.requested_heap_upper &&
              normal.peak - entry.live <= clone_bound.requested_heap_upper &&
              publication.PreviousCatalog == old && publication.CurrentCatalog != old &&
              publication.CurrentCatalog == owner.storage->GetCatalogSnapshot() &&
              SameGeometryCatalog(old, publication.CurrentCatalog) && old->ById.at(owner.id).Lighting.Emission == 14 &&
              publication.CurrentCatalog->ById.at(owner.id).Lighting.Emission == 6,
          "actual same-epoch old+new clone peak fits the independent source construction charge");
    owner.CheckDescriptor();
    {
      const auto no_op = owner.merge.UpdateCommittedRuntimeEmission(*owner.storage, owner.id, 6);
      Check(no_op.Status == BlockEmissionPublicationStatus::Unchanged && no_op.CurrentCatalog == publication.CurrentCatalog,
            "both committed authored records agree with the actual clone");
    }
    const auto pair = CloneCensus(old, publication.CurrentCatalog);
    Check(pair.Objects(CatalogObjectKind::Blocks) == 2 && pair.shared_owners == 2,
          "old and new catalog owners are distinct although their geometry lineage is equal");
    report["measurement"] = {{"entry", CloneCounts(entry)}, {"at_clone_return", CloneCounts(normal)},
      {"clone_peak_delta", normal.peak - entry.live}, {"clone_live_delta", normal.live - entry.live},
      {"old", reinterpret_cast<uintptr_t>(old.get())},
      {"current", reinterpret_cast<uintptr_t>(publication.CurrentCatalog.get())},
      {"geometry_lineage", old->GeometryRevision()}, {"two_catalogs", CloneSource(pair)},
      {"historical_entry_peak_not_added", true},
      {"outside_interval", "Merge setup, TLS warmup, owner census and JSON; unchanged Merge/storage wrapper/placeholder backings are outside this catalog-only window."}};
    const auto life = [&](const char *stage, bool expired) {
      report["lifetime"].push_back({{"stage", stage}, {"weak_expired", expired},
                                  {"allocation", CloneCounts(observation::Snapshot())}});
    };
    old.reset(); life("old_local_released_receipt_and_TLS_retain", weak_old.expired());
    Check(!weak_old.expired() && observation::Snapshot().live == normal.live,
          "receipt and TLS still pin the old immutable payload");
    publication.PreviousCatalog.reset(); life("old_receipt_released_TLS_retains", weak_old.expired());
    Check(!weak_old.expired() && observation::Snapshot().live == normal.live,
          "old TLS alone retains the old payload after receipt release");
    UBlockDefinitionStorage::ReleaseThreadReads();
    const auto expired_old = observation::Snapshot();
    life("old_TLS_released_weak_shell_remains", weak_old.expired());
    Check(weak_old.expired() && normal.live - expired_old.live == entry.live - coallocation,
          "old payload retires only after actual receipt/TLS release; weak control retains its coallocation");
    weak_old.reset();
    const auto old_control_released = observation::Snapshot();
    Check(expired_old.live - old_control_released.live == coallocation,
          "old weak-only coallocation is charged until its last weak owner leaves");
    std::weak_ptr<const BlockDefinitionCatalog> weak_current = publication.CurrentCatalog;
    publication = {};
    Check(!weak_current.expired(), "production storage retains current owner after receipt release");
    owner.storage.reset();
    const auto weak_only = observation::Snapshot();
    life("current_storage_and_receipt_released_weak_shell_only", weak_current.expired());
    Check(weak_current.expired() && weak_only.live == coallocation && weak_only.blocks == 1,
          "actual remaining ordinary request equals the pinned make_shared coallocation size");
    weak_current.reset();
    const auto retired = observation::Snapshot();
    Check(!retired.live && !retired.blocks, "both catalog allocations retire in the same observed epoch");
    report["retired"] = CloneCounts(retired);
    report["weak_scope"] = "expired means the catalog pointee/destructor/payload retired; weak-only make_shared dead-object/control storage is reported separately, not declared freed early.";

    for (size_t prefix = 0; prefix < normal.attempts; ++prefix)
    {
      CloneMeasurementOwners trial;
      trial.Prepare(scratch / ("prefix-" + std::to_string(prefix)), false);
      const auto prior = trial.storage->GetCatalogSnapshot();
      bool refused = false;
      BlockEmissionPublication failed;
      {
        observation::Scope allocation(prefix);
        try { failed = trial.merge.UpdateCommittedRuntimeEmission(*trial.storage, trial.id, 6); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      const auto counts = observation::Snapshot();
      trial.CheckDescriptor();
      const auto no_op = trial.merge.UpdateCommittedRuntimeEmission(*trial.storage, trial.id, 14);
      const bool passed = refused && counts.refusals && counts.attempts == prefix + 1 &&
          !counts.live && !counts.blocks && counts.peak <= clone_bound.requested_heap_upper &&
          trial.storage->GetCatalogSnapshot() == prior && prior->ById.at(trial.id).Lighting.Emission == 14 &&
          !failed.PreviousCatalog && !failed.CurrentCatalog &&
          no_op.Status == BlockEmissionPublicationStatus::Unchanged && no_op.CurrentCatalog == prior;
      report["refusals"].push_back({{"prefix", prefix}, {"passed", passed}, {"allocation", CloneCounts(counts)},
                                  {"exact_prior_catalog", trial.storage->GetCatalogSnapshot() == prior},
                                  {"committed_merge_unchanged", no_op.Status == BlockEmissionPublicationStatus::Unchanged}});
      UBlockDefinitionStorage::ReleaseThreadReads();
      Check(passed, "a real typed-clone allocation prefix lost rollback or exceeded the fixed source charge");
    }
    report["refusal_prefix_count"] = normal.attempts;
    report["status"] = "PASS_SCOPED_C05_CLONE_MEASUREMENT_WHOLE_C05_OPEN";
  }
  catch (const std::exception &error)
  {
    UBlockDefinitionStorage::ReleaseThreadReads();
    report["failure"] = error.what();
  }
  const bool written = CloneWriteExclusive(report_path, report);
  std::cout << report.at("status").get<std::string>() << " " << report_path << '\n';
  return written && report.at("status") == "PASS_SCOPED_C05_CLONE_MEASUREMENT_WHOLE_C05_OPEN" ? 0 : 1;
}

} // namespace cutum::block_emission_publication_fixture
