#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "Test/OrdinaryNewObservation.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogConstructionComposition.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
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

inline int CheckHistory(const char *path)
{
  using Storage=DefinitionPublicationStorage;
  if(std::filesystem::exists(path)) return 2;
  nlohmann::json result;
  try
  {
    UBlockDefinitionStorage::ReleaseThreadReads();
    const auto base=Storage::Read();
    Check(base.Current(),"baseline");
    auto invalid=base;
    Check(invalid.Add(0)&&!invalid.Known(),"unknown upper");
    auto saturated=base;
    saturated.upper=SIZE_MAX;
    Check(!saturated.Add(1)&&!saturated.Known(),"overflow");
    std::shared_ptr<const BlockDefinitionCatalog> escaped;
    {
      UBlockDefinitionStorage storage;
      auto empty=storage.GetCatalogSnapshot();
      const auto first=Storage::Read();
      Check(first.count==base.count+1&&first.upper==base.upper+empty->RetainedPublicationSourceUpper()&&
            !base.Current(),"initial publication");
      const auto d=StartDefinition();
      storage.ReplaceAll({{d.Id,d}},{{d.Name,d.Id}});
      empty.reset();
      auto original=storage.GetCatalogSnapshot();
      const auto before=Storage::Read();
      Check(!first.Current()&&before.count==base.count+1&&before.upper==base.upper+original->RetainedPublicationSourceUpper(),"replacement");
      {
        UBlockDefinitionStorage alias(storage);
        BlockDefinitionCatalog detached(*original),assigned;
        assigned=detached;
        Check(storage.GetById(d.Id)&&storage.GetByName(d.Name)&&storage.GetByIdFast(d.Id)&&
              !detached.RetainedPublicationSourceUpper()&&!assigned.RetainedPublicationSourceUpper()&&before.Current(),"aliases and detached copies");
        auto changed=storage.TryReplaceEmission(original,d.Id,6);
        escaped=storage.GetCatalogSnapshot();
        const auto both=Storage::Read();
        Check(changed.Status==BlockEmissionPublicationStatus::Published&&SameGeometryCatalog(escaped,original)&&
              !before.Current()&&both.count==base.count+2&&both.upper==before.upper+escaped->RetainedPublicationSourceUpper(),"distinct emission versions");
        Check(storage.TryReplaceEmission(original,d.Id,5).Status==BlockEmissionPublicationStatus::Conflict&&
              storage.TryReplaceEmission(escaped,d.Id,6).Status==BlockEmissionPublicationStatus::Unchanged&&both.Current(),"conflict and unchanged");
        result={{"old",before.upper-base.upper},{"new",both.upper-before.upper},{"both",both.upper-base.upper}};
        original.reset();
      }
      const auto tls=Storage::Read();
      Check(tls.count==base.count+2,"thread references retain predecessor");
      UBlockDefinitionStorage::ReleaseThreadReads();
      Check(!tls.Current()&&Storage::Read().count==base.count+1,"release TLS");
    }
    Storage::State held;
    size_t attempts{};
    {observation::Scope deny(0);held=Storage::Read();attempts=observation::Snapshot().attempts;}
    Check(held.Current()&&!attempts&&held.count==base.count+1&&held.upper==base.upper+escaped->RetainedPublicationSourceUpper(),"external owner only");
    escaped.reset();
    const auto end=Storage::Read();
    Check(!held.Current()&&end.Current()&&end.count==base.count&&end.upper==base.upper,"last release");
    result["query_attempts"]=attempts;
    result["end_delta"]=end.upper-base.upper;
    result["status"]="PASS";
  }
  catch(const std::exception &error){result["status"]="FAIL";result["exception"]=error.what();}
  std::ofstream out(path);out<<result.dump(2);out.close();return out&&result["status"]=="PASS"?0:1;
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
  Check(!loser.PreviousCatalog && !loser.CurrentCatalog,
        "a competing conflict never exposes candidate ownership");
  if (StlSourceStorage::SupportedProfile())
  {
    const auto bound = BoundDefinitionPublication(InspectDefinitionClonePublication(*original));
    const auto transfer = BoundPreparedDefinitionPublication(original->ById, original->NameToId);
    Check(bound.supported && !bound.overflow && transfer.supported && !transfer.overflow &&
              original->RetainedPublicationSourceUpper() == transfer.retained_catalog_upper &&
              current->RetainedPublicationSourceUpper() == bound.requested_heap_upper,
          "the winning version owns the declared clone source and the prior keeps its prepared transfer source");
  }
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
struct PreparedTransferInputs
{
  static constexpr BlockId Id = 41;
  decltype(BlockDefinitionCatalog::ById) byId;
  decltype(BlockDefinitionCatalog::NameToId) names;

  PreparedTransferInputs()
  {
    BlockDefinition definition;
    definition.Id = Id;
    definition.Name = "prepared_definition_with_external_name";
    definition.DisplayName.assign(8193, 'd');
    definition.Types.reserve(17);
    definition.Types.emplace_back(129, 't');
    definition.DigGroups.reserve(512);
    definition.DigGroups.emplace(std::string(91, 'g'), 3);
    // This policy cannot enter the clone source profile. Pure moves retain it.
    definition.DigGroups.max_load_factor(std::numeric_limits<float>::infinity());
    byId.reserve(1024);
    names.reserve(2048);
    names.emplace(definition.Name, Id);
    names.emplace("prepared_name_without_definition", Id + 1);
    byId.emplace(Id, std::move(definition));
  }
};

inline int RunPreparedSource(const std::filesystem::path &reportPath)
{
  CloneJson report{{"schema", "block-definition-prepared-source.v1"},
                   {"status", "FAIL"}, {"refusals", CloneJson::array()}};
  try
  {
    Check(!std::filesystem::exists(reportPath), "prepared source report must be fresh");
    const auto empty = BoundInitialDefinitionCatalog();
    Check(empty.supported && !empty.overflow &&
              empty.requested_heap_upper == 792 && empty.shared_blocks_bytes == 160,
          "the initial allocation recipe must be qualified before the transfer case");
    const auto emptyMaps = empty.requested_heap_upper - empty.shared_blocks_bytes;

    // Measure the same move construction used to materialize the by-value
    // operands. Those four new empty-map allocations belong to the caller.
    observation::Counts materialized;
    {
      PreparedTransferInputs caller;
      std::optional<decltype(caller.byId)> ids;
      std::optional<decltype(caller.names)> names;
      {
        observation::Scope allocation;
        ids.emplace(std::move(caller.byId));
        names.emplace(std::move(caller.names));
        materialized = observation::Snapshot();
      }
      Check(caller.byId.empty() && caller.names.empty() &&
                ids->size() == 1 && names->size() == 2,
            "argument materialization transfers both complete input tables");
    }
    Check(materialized.attempts == 4 && materialized.blocks == 4 &&
              materialized.peak == emptyMaps && materialized.live == emptyMaps &&
              !materialized.refusals && !observation::Snapshot().live && !observation::Snapshot().blocks,
          "the separate caller materialization owns exactly the four moved-from requests");
    report["caller_materialization"] = CloneCounts(materialized);

    std::optional<UBlockDefinitionStorage> storage;
    std::optional<PreparedTransferInputs> prepared;
    observation::Counts oldRequests, entry;
    {
      observation::Scope allocation;
      storage.emplace();
      oldRequests = observation::Snapshot();
      prepared.emplace();
      entry = observation::Snapshot();
    }
    auto old = storage->GetCatalogSnapshot();
    const auto &input = prepared->byId.at(PreparedTransferInputs::Id);
    const auto *nameEntry = &*prepared->names.find(input.Name);
    const auto idBuckets = prepared->byId.bucket_count();
    const auto nameBuckets = prepared->names.bucket_count();
    const auto digBuckets = input.DigGroups.bucket_count();
    PreparedDefinitionPublicationEnvelope declared;
    {
      CloneMeasuredWindow allocation;
      declared = BoundPreparedDefinitionPublication(prepared->byId, prepared->names);
    }
    const auto preflight = observation::Snapshot();
    Check(declared.supported && !declared.overflow && !preflight.attempts &&
              oldRequests.live == empty.requested_heap_upper && old->ById.empty() &&
              old->RetainedPublicationSourceUpper() == empty.requested_heap_upper &&
              entry.live == oldRequests.live + declared.arguments_backing_upper &&
              declared.additional_requests_upper == empty.requested_heap_upper &&
              declared.retained_catalog_upper == declared.arguments_backing_upper + empty.shared_blocks_bytes,
          "the preexisting arguments and initial owner match their independent source declarations");
    report["source"] = {{"arguments_backing_upper", declared.arguments_backing_upper},
        {"additional_requests_upper", declared.additional_requests_upper},
        {"retained_catalog_upper", declared.retained_catalog_upper},
        {"old_initial_upper", old->RetainedPublicationSourceUpper()}, {"preflight", CloneCounts(preflight)},
        {"catalog_bytes", sizeof(BlockDefinitionCatalog)}, {"coallocation_bytes", empty.shared_blocks_bytes},
        {"old_initial", CloneCounts(oldRequests)}, {"entry_before_argument_materialization", CloneCounts(entry)}};

    // Capture all pointer operands before the actual public ReplaceAll call.
    const auto *display = input.DisplayName.data();
    const auto *types = input.Types.data();
    const auto *group = &*input.DigGroups.begin();
    const auto displayCapacity = input.DisplayName.capacity();
    const auto typeCapacity = input.Types.capacity();
    {
      CloneMeasuredWindow allocation;
      storage->ReplaceAll(std::move(prepared->byId), std::move(prepared->names));
    }
    const auto call = observation::Snapshot();
    auto current = storage->GetCatalogSnapshot();
    const auto &output = current->ById.at(PreparedTransferInputs::Id);
    const auto outName = current->NameToId.find(output.Name);
    const bool identity = &output == &input && outName != current->NameToId.end() && &*outName == nameEntry &&
        output.DisplayName.data() == display && output.Types.data() == types &&
        &*output.DigGroups.begin() == group && output.DisplayName.capacity() == displayCapacity &&
        output.Types.capacity() == typeCapacity && current->ById.bucket_count() == idBuckets &&
        current->NameToId.bucket_count() == nameBuckets && output.DigGroups.bucket_count() == digBuckets;
    const bool shape = current->ById.size() == 1 && current->NameToId.size() == 2 &&
        current->NameToId.at("prepared_name_without_definition") == PreparedTransferInputs::Id + 1 &&
        old->ById.empty() && old != current && !SameGeometryCatalog(old, current) &&
        std::isinf(output.DigGroups.max_load_factor()) && !InspectDefinitionClonePublication(*current).supported;
    const bool phase = call.epoch == entry.epoch && call.attempts == materialized.attempts + 5 &&
        call.peak == entry.live + materialized.live + declared.additional_requests_upper &&
        call.live == entry.live + materialized.live + empty.shared_blocks_bytes &&
        prepared->byId.empty() && prepared->names.empty() && !call.refusals;
    const auto tag = current->RetainedPublicationSourceUpper();
    report["call"] = {{"combined_public_call", CloneCounts(call)}, {"normal_identity_verified", identity},
        {"normal_payload_verified", shape}, {"normal_phase_verified", phase},
        {"additional_body_attempts", call.attempts - materialized.attempts},
        {"by_id_buckets", idBuckets}, {"name_to_id_buckets", nameBuckets}, {"dig_buckets", digBuckets},
        {"display_capacity", displayCapacity}, {"types_capacity", typeCapacity}, {"actual_tag", tag}};
    Check(identity && shape && phase,
          "normal replacement transfers prepared backings and new request phases exactly");
    Check(tag == declared.retained_catalog_upper,
          "prepared replacement is missing the declared entry-transfer source upper");

    prepared.reset();
    const auto pair = observation::Snapshot();
    Check(pair.live == oldRequests.live + declared.retained_catalog_upper,
          "the old and transferred catalogs coexist without any remaining moved-from map backing");
    old.reset();
    const auto currentOnly = observation::Snapshot();
    Check(currentOnly.live == declared.retained_catalog_upper,
          "current catalog retains the input backing once plus its own coallocation");
    current.reset();
    storage.reset();
    const auto retired = observation::Snapshot();
    Check(!retired.live && !retired.blocks, "both catalog owners retire in the same observed epoch");
    report["retirement"] = {{"both_versions", CloneCounts(pair)},
                            {"current_only", CloneCounts(currentOnly)}, {"retired", CloneCounts(retired)}};

    for (size_t prefix = 0; prefix < call.attempts; ++prefix)
    {
      UBlockDefinitionStorage target;
      auto previous = target.GetCatalogSnapshot();
      std::optional<PreparedTransferInputs> arguments(std::in_place);
      bool refused = false;
      {
        observation::Scope allocation(prefix);
        try { target.ReplaceAll(std::move(arguments->byId), std::move(arguments->names)); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      const auto failed = observation::Snapshot();
      arguments.reset();
      const auto clean = observation::Snapshot();
      report["refusals"].push_back({{"prefix", prefix}, {"entered_body", prefix >= materialized.attempts},
          {"attempt", CloneCounts(failed)}, {"after_argument_release", CloneCounts(clean)}});
      Check(refused && failed.attempts == prefix + 1 && failed.refusals == 1 &&
                !clean.live && !clean.blocks && target.GetCatalogSnapshot() == previous &&
                previous->RetainedPublicationSourceUpper() == empty.requested_heap_upper,
            "the actual refusal preserves prior publication and releases new requests");
    }

    UBlockDefinitionStorage retry;
    PreparedTransferInputs retryInputs;
    const auto retrySource = BoundPreparedDefinitionPublication(retryInputs.byId, retryInputs.names);
    retry.ReplaceAll(std::move(retryInputs.byId), std::move(retryInputs.names));
    const auto retryTag = retry.GetCatalogSnapshot()->RetainedPublicationSourceUpper();
    Check(retrySource.supported && !retrySource.overflow &&
              retrySource.retained_catalog_upper == declared.retained_catalog_upper && retryTag == tag,
          "the same prepared source retries after all actual refusal prefixes");
    report["retry_tag"] = retryTag;
    report["status"] = "PASS_SCOPED_PREPARED_DEFINITION_SOURCE";
  }
  catch (const std::exception &error)
  {
    report["failure"] = error.what();
  }
  const bool written = CloneWriteExclusive(reportPath, report);
  std::cout << report.at("status").get<std::string>() << " " << reportPath << std::endl;
  return written && report.at("status") == "PASS_SCOPED_PREPARED_DEFINITION_SOURCE" ? 0 : 1;
}

inline int RunInitialSource(const std::filesystem::path &reportPath)
{
  CloneJson report{{"schema", "block-definition-initial-source.v2"},
                   {"status", "FAIL"}, {"refusals", CloneJson::array()}};
  try
  {
    Check(!std::filesystem::exists(reportPath), "initial catalog report must be fresh");
    CatalogCandidateEnvelope source;
    {
      observation::Scope allocation(0);
      source = BoundInitialDefinitionCatalog();
    }
    const auto preflight = observation::Snapshot();
    report["source"] = {{"supported", source.supported}, {"overflow", source.overflow},
      {"requested_heap_upper", source.requested_heap_upper}, {"preflight", CloneCounts(preflight)},
      {"catalog_bytes", sizeof(BlockDefinitionCatalog)}, {"storage_bytes", sizeof(UBlockDefinitionStorage)},
      {"coallocation_bytes", source.shared_blocks_bytes}};
    Check(source.supported && !source.overflow && !preflight.attempts &&
              source.shared_blocks_bytes >= sizeof(BlockDefinitionCatalog) &&
              source.requested_heap_upper > source.shared_blocks_bytes,
          "the pinned initial catalog source formula and ABI must be qualified before construction");

    std::optional<UBlockDefinitionStorage> storage, alias;
    observation::Counts made, shared;
    {
      observation::Scope allocation;
      storage.emplace();
      made = observation::Snapshot();
      alias.emplace(*storage);
      shared = observation::Snapshot();
    }
    auto initial = storage->GetCatalogSnapshot();
    const auto tag = initial->RetainedPublicationSourceUpper();
    const bool shape = initial->ById.empty() && initial->NameToId.empty() &&
        initial->ById.bucket_count() == 8 && initial->NameToId.bucket_count() == 8;
    const bool exactOwner = alias->GetCatalogSnapshot() == initial;
    const bool exactRequests = made.attempts == 5 && made.blocks == 5 && !made.refusals &&
        made.live == source.requested_heap_upper && made.peak == source.requested_heap_upper;
    const bool aliasNoRequests = shared.attempts == made.attempts && shared.live == made.live &&
        shared.peak == made.peak && shared.blocks == made.blocks && !shared.refusals;
    report["initial"] = {{"normal_shape_verified", shape}, {"ordinary_requests_verified", exactRequests},
      {"alias_same_owner", exactOwner}, {"alias_zero_requests", aliasNoRequests}, {"retained_source_upper", tag},
      {"by_id_buckets", initial->ById.bucket_count()}, {"name_to_id_buckets", initial->NameToId.bucket_count()},
      {"made", CloneCounts(made)}, {"with_alias", CloneCounts(shared)}};
    Check(shape && exactRequests && exactOwner && aliasNoRequests,
          "default storage makes only the pinned empty allocation and a copied storage aliases it");
    Check(tag == source.requested_heap_upper,
          "initial empty catalog is missing the declared source upper");

    {
      BlockDefinitionCatalog raw, detached(*initial), assigned;
      assigned = *initial;
      const bool unqualified = !raw.RetainedPublicationSourceUpper() &&
          !detached.RetainedPublicationSourceUpper() && !assigned.RetainedPublicationSourceUpper();
      report["raw_and_copy_unqualified"] = unqualified;
      Check(unqualified, "raw catalogs and detached copies do not gain a factory tag");
    }

    std::weak_ptr<const BlockDefinitionCatalog> weak = initial;
    initial.reset();
    storage.reset();
    const auto aliasOnly = observation::Snapshot();
    Check(!weak.expired() && aliasOnly.live == made.live && aliasOnly.blocks == made.blocks,
          "the storage alias retains the exact initial owner");
    alias.reset();
    const auto weakOnly = observation::Snapshot();
    Check(weak.expired() && weakOnly.live == source.shared_blocks_bytes && weakOnly.blocks == 1,
          "last strong release retires empty map backing and leaves one weak coallocation");
    weak.reset();
    const auto retired = observation::Snapshot();
    Check(!retired.live && !retired.blocks, "last weak release retires the initial allocation");
    report["retirement"] = {{"alias_only", CloneCounts(aliasOnly)}, {"weak_only", CloneCounts(weakOnly)},
                             {"retired", CloneCounts(retired)}};

    for (size_t prefix = 0; prefix < made.attempts; ++prefix)
    {
      std::optional<UBlockDefinitionStorage> target;
      bool refused = false;
      {
        observation::Scope allocation(prefix);
        try { target.emplace(); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      const auto counts = observation::Snapshot();
      report["refusals"].push_back({{"prefix", prefix}, {"allocation", CloneCounts(counts)},
                                   {"factory_result_absent", !target}});
      Check(refused && !target && counts.attempts == prefix + 1 && counts.refusals == 1 &&
                !counts.live && !counts.blocks && counts.peak <= source.requested_heap_upper,
            "every actual default allocation refusal retires the incomplete candidate");
    }
    {
      observation::Scope allocation;
      storage.emplace();
    }
    const auto retry = observation::Snapshot();
    const auto retryTag = storage->GetCatalogSnapshot()->RetainedPublicationSourceUpper();
    storage.reset();
    const auto retryRetired = observation::Snapshot();
    report["retry"] = {{"retained_source_upper", retryTag}, {"allocation", CloneCounts(retry)},
                        {"retired", CloneCounts(retryRetired)}};
    Check(retryTag == source.requested_heap_upper && retry.live == made.live && retry.peak == made.peak &&
              retry.blocks == made.blocks && retry.attempts == made.attempts && !retry.refusals &&
              !retryRetired.live && !retryRetired.blocks,
          "default construction retries with the same declared source and retires cleanly");
    report["status"] = "PASS_SCOPED_INITIAL_DEFINITION_SOURCE";
  }
  catch (const std::exception &error)
  {
    report["failure"] = error.what();
  }
  const bool written = CloneWriteExclusive(reportPath, report);
  std::cout << report.at("status").get<std::string>() << " " << reportPath << std::endl;
  return written && report.at("status") == "PASS_SCOPED_INITIAL_DEFINITION_SOURCE" ? 0 : 1;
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

inline DefinitionPublicationInput IndependentCloneInput(const BlockDefinitionCatalog &catalog)
{
  // Read confirmed copy operands individually, without the producer wrapper.
  detail::CatalogStorageInspector inspector;
  inspector.Map(catalog.ById);
  inspector.Map(catalog.NameToId);
  for (const auto &entry : catalog.ById)
    inspector.Definition(entry.second);
  for (const auto &entry : catalog.NameToId)
    inspector.Text(entry.first);
  auto overflow = inspector.Result.overflow;
  const auto heap = detail::MergeCensusUpper(inspector.Result, overflow);
  return {catalog.ById.size(), heap, inspector.Result.unordered_model_supported,
          overflow, catalog.NameToId.size()};
}

inline int RunCloneSource(const std::filesystem::path &scratch,
                          const std::filesystem::path &reportPath)
{
  CloneJson report{{"schema", "block-emission-exact-clone-source.v1"},
                   {"status", "FAIL"}, {"steps", CloneJson::array()}};
  try
  {
    Check(!std::filesystem::exists(reportPath), "exact clone source report must be fresh");
    Check(StlSourceStorage::SupportedProfile(), "exact clone source requires the pinned MSVC profile");
    std::filesystem::create_directories(scratch);
    CloneMeasurementOwners owner;
    owner.Prepare(scratch, false);
    auto byId = owner.storage->GetCatalogSnapshot()->ById;
    auto names = owner.storage->GetCatalogSnapshot()->NameToId;
    const auto extraId = static_cast<BlockId>(owner.id == 8 ? 9 : 8);
    const auto orphanId = static_cast<BlockId>(owner.id == 10 ? 11 : 10);
    BlockDefinition extra;
    extra.Id = extraId;
    extra.Name = "unrelated_definition_with_external_name";
    extra.DisplayName = std::string(8193, 'd');
    extra.DisplayName.reserve(32768);
    extra.Types.reserve(64);
    extra.Types.emplace_back(129, 't');
    extra.DigGroups.reserve(1024);
    extra.DigGroups.emplace(std::string(97, 'g'), 3);
    names.emplace(extra.Name, extraId);
    names.emplace("orphan_name_without_definition", orphanId);
    byId.emplace(extraId, std::move(extra));
    byId.reserve(1024);
    names.reserve(2048);
    const auto transfer = BoundPreparedDefinitionPublication(byId, names);
    owner.storage->ReplaceAll(std::move(byId), std::move(names));
    UBlockDefinitionStorage::ReleaseThreadReads();

    std::array<std::shared_ptr<const BlockDefinitionCatalog>, 4> versions;
    versions[0] = owner.storage->GetCatalogSnapshot();
    const UBlockDefinitionStorage originalStorage(*owner.storage);
    DefinitionPublicationInput preflight;
    { observation::Scope zero(0); preflight = InspectDefinitionClonePublication(*versions[0]); }
    Check(preflight.supported && !preflight.overflow && !observation::Snapshot().attempts,
          "the clone input inspection makes no ordinary allocation request");
    const auto initialTag = versions[0]->RetainedPublicationSourceUpper();
    report["prepared_predecessor_retained_source_upper"] = initialTag;
    Check(transfer.supported && !transfer.overflow && initialTag == transfer.retained_catalog_upper,
          "direct predecessor carries its own prepared source without implying a clone source");
    const auto mergeOnly = BoundDefinitionPublication(InspectDefinitionPublication(owner.merge));
    report["merge_only_upper"] = mergeOnly.requested_heap_upper;
    report["source_preflight_zero_requests"] = true;
    report["layout"] = {{"catalog_bytes", sizeof(BlockDefinitionCatalog)},
                         {"coallocation_bytes", mergeOnly.shared_blocks_bytes}};
    // Storage and the first predecessor are entry owners outside the new-request epoch.
    // Keep all three successful clone owners in one observed epoch.
    const std::array<int, 3> emissions{{6, 9, 3}};
    size_t firstAttempts = 0;
    for (size_t step = 0; step < emissions.size(); ++step)
    {
      const auto &old = *versions[step];
      const auto oldTag = old.RetainedPublicationSourceUpper();
      const auto reference = IndependentCloneInput(old);
      const auto upper = BoundDefinitionPublication(reference);
      const auto source = InspectDefinitionClonePublication(old);
      Check(source.rows == 2 && source.reserve_rows == 3 && source.supported && !source.overflow &&
                source.rows == reference.rows && source.reserve_rows == reference.reserve_rows &&
                source.copied_heap_upper == reference.copied_heap_upper && upper.supported &&
                !upper.overflow && upper.requested_heap_upper > mergeOnly.requested_heap_upper,
            "exact predecessor backing covers both maps and unrelated deep data");
      const auto entryLive = step ? observation::Snapshot().live : 0;
      BlockEmissionPublication publication;
      if (step == 0)
      {
        observation::Scope measured;
        publication = owner.merge.UpdateCommittedRuntimeEmission(*owner.storage, owner.id, emissions[step]);
      }
      else
      {
        CloneMeasuredWindow measured;
        publication = owner.merge.UpdateCommittedRuntimeEmission(*owner.storage, owner.id, emissions[step]);
      }
      const auto counts = observation::Snapshot();
      if (step == 0) firstAttempts = counts.attempts;
      versions[step + 1] = publication.CurrentCatalog;
      const auto &current = versions[step + 1];
      Check(publication.Status == BlockEmissionPublicationStatus::Published && current &&
                publication.PreviousCatalog == versions[step] && current != versions[step] &&
                current == owner.storage->GetCatalogSnapshot() && SameGeometryCatalog(versions[step], current) &&
                old.ById.at(owner.id).Lighting.Emission == (step ? emissions[step - 1] : 14) &&
                current->ById.at(owner.id).Lighting.Emission == emissions[step] &&
                old.RetainedPublicationSourceUpper() == oldTag &&
                current->ById.bucket_count() == old.ById.bucket_count() &&
                current->NameToId.bucket_count() == old.NameToId.bucket_count() &&
                current->NameToId == old.NameToId && current->ById.count(orphanId) == 0 &&
                current->ById.at(extraId).DisplayName == old.ById.at(extraId).DisplayName &&
                current->ById.at(extraId).Types == old.ById.at(extraId).Types &&
                current->ById.at(extraId).DigGroups == old.ById.at(extraId).DigGroups &&
                current->ById.at(extraId).DigGroups.bucket_count() == old.ById.at(extraId).DigGroups.bucket_count() &&
                counts.attempts && !counts.refusals && counts.live > entryLive &&
                counts.peak >= entryLive && counts.peak - entryLive <= upper.requested_heap_upper,
            "committed clone keeps exact lineage, deep payload and bounded requests");
      report["steps"].push_back({{"old_tag", oldTag}, {"candidate_tag", current->RetainedPublicationSourceUpper()},
        {"rows", source.rows}, {"reserve_rows", source.reserve_rows}, {"copied_heap_upper", source.copied_heap_upper},
        {"supported", source.supported}, {"overflow", source.overflow}, {"declared_upper", upper.requested_heap_upper},
        {"by_id_buckets", old.ById.bucket_count()}, {"name_buckets", old.NameToId.bucket_count()},
        {"dig_buckets", old.ById.at(extraId).DigGroups.bucket_count()}, {"entry_measured_live", entryLive},
        {"allocation", CloneCounts(counts)}, {"emission", emissions[step]}, {"normal_payload_verified", true}});
      Check(current->RetainedPublicationSourceUpper() == upper.requested_heap_upper,
            "committed clone is missing the declared exact-predecessor source upper");
    }
    Check(versions[1]->RetainedPublicationSourceUpper() > versions[2]->RetainedPublicationSourceUpper() &&
              versions[2]->RetainedPublicationSourceUpper() == versions[3]->RetainedPublicationSourceUpper(),
          "copy source capacity can shrink, then equal inputs keep a stable bound across later clones");
    BlockEmissionPublication noOp, stale;
    { CloneMeasuredWindow zero;
      noOp = owner.merge.UpdateCommittedRuntimeEmission(*owner.storage, owner.id, emissions.back());
      stale = owner.storage->TryReplaceEmission(versions[0], owner.id, 1); }
    Check(noOp.Status == BlockEmissionPublicationStatus::Unchanged &&
              noOp.PreviousCatalog == versions.back() && noOp.CurrentCatalog == versions.back() &&
              stale.Status == BlockEmissionPublicationStatus::Conflict && !stale.PreviousCatalog &&
              !stale.CurrentCatalog && !observation::Snapshot().attempts,
          "no-op preserves the exact current owner and stale predecessor conflicts");
    owner.CheckDescriptor();
    // Keep the exact original for the refusal sweep, release all new epoch owners.
    auto old = versions[0];
    owner.storage.reset();
    // The no-op receipt also owns the current candidate.
    versions = {};
    Check(noOp.CurrentCatalog && observation::Snapshot().live > 0,
          "no-op receipt keeps the last clone owner until its own release");

    noOp = {};
    Check(!observation::Snapshot().live && !observation::Snapshot().blocks,
          "the three observed candidates retire in the same allocation epoch");
    report["retired_chain"] = CloneCounts(observation::Snapshot());

    const auto firstSource = BoundDefinitionPublication(IndependentCloneInput(*old));
    report["refusals"] = CloneJson::array();
    for (size_t prefix = 0; prefix < firstAttempts; ++prefix)
    {
      UBlockDefinitionStorage trial(originalStorage);
      bool refused = false;
      BlockEmissionPublication failed;
      {
        observation::Scope measured(prefix);
        try { failed = trial.TryReplaceEmission(old, owner.id, 6); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      const auto counts = observation::Snapshot();
      Check(refused && counts.refusals && counts.attempts == prefix + 1 &&
                !counts.live && !counts.blocks && counts.peak <= firstSource.requested_heap_upper &&
                trial.GetCatalogSnapshot() == old && old->RetainedPublicationSourceUpper() == initialTag &&
                old->ById.at(owner.id).Lighting.Emission == 14 &&
                !failed.PreviousCatalog && !failed.CurrentCatalog,
            "each actual prefix preserves the exact predecessor and retires the failed candidate");
      report["refusals"].push_back({{"prefix", prefix}, {"allocation", CloneCounts(counts)}});
    }
    {
      UBlockDefinitionStorage trial(originalStorage);
      const auto retry = trial.TryReplaceEmission(old, owner.id, 6);
      Check(retry.Status == BlockEmissionPublicationStatus::Published && retry.PreviousCatalog == old &&
                retry.CurrentCatalog == trial.GetCatalogSnapshot() &&
                retry.CurrentCatalog->RetainedPublicationSourceUpper() == firstSource.requested_heap_upper,
            "the same predecessor succeeds after the refusal sweep");
    }

    // Legal load-factor changes can make a nested table rehash on copy.
    auto unsupportedRows = old->ById;
    auto &groups = unsupportedRows.at(extraId).DigGroups;
    groups.max_load_factor(groups.load_factor()*0.5f);
    UBlockDefinitionStorage unsupported;
    unsupported.ReplaceAll(std::move(unsupportedRows), old->NameToId);
    const auto unqualified = unsupported.GetCatalogSnapshot();
    const auto &sourceGroups = unqualified->ById.at(extraId).DigGroups;
    const auto rejectedSource = InspectDefinitionClonePublication(*unqualified);
    const auto preparedSource = BoundPreparedDefinitionPublication(unqualified->ById, unqualified->NameToId);
    const auto fallback = unsupported.TryReplaceEmission(unqualified, owner.id, 6);
    Check(!rejectedSource.supported && preparedSource.supported && !preparedSource.overflow &&
              unqualified->RetainedPublicationSourceUpper() == preparedSource.retained_catalog_upper &&
              sourceGroups.load_factor() > sourceGroups.max_load_factor() &&
              fallback.Status == BlockEmissionPublicationStatus::Published &&
              fallback.PreviousCatalog == unqualified &&
              fallback.CurrentCatalog == unsupported.GetCatalogSnapshot() &&
              fallback.CurrentCatalog->RetainedPublicationSourceUpper() == 0 &&
              fallback.CurrentCatalog->ById.at(extraId).DigGroups.bucket_count() > sourceGroups.bucket_count(),
          "a real bucket-growth copy publishes normally without a source tag");
    report["unsupported_nested_rehash"] = {{"old_buckets", sourceGroups.bucket_count()},
        {"new_buckets", fallback.CurrentCatalog->ById.at(extraId).DigGroups.bucket_count()},
        {"source_load", sourceGroups.load_factor()}, {"source_max_load", sourceGroups.max_load_factor()},
        {"prepared_predecessor_tag", unqualified->RetainedPublicationSourceUpper()},
        {"published_tag", fallback.CurrentCatalog->RetainedPublicationSourceUpper()}};
    report["first_clone_refusal_prefix_count"] = firstAttempts;
    report["status"] = "PASS_SCOPED_EXACT_PREDECESSOR_SOURCE";
  }
  catch (const std::exception &error)
  {
    UBlockDefinitionStorage::ReleaseThreadReads();
    report["failure"] = error.what();
  }
  const bool written = CloneWriteExclusive(reportPath, report);
  std::cout << report.at("status").get<std::string>() << " " << reportPath << std::endl;
  return written && report.at("status") == "PASS_SCOPED_EXACT_PREDECESSOR_SOURCE" ? 0 : 1;
}

} // namespace cutum::block_emission_publication_fixture
