#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "Test/OrdinaryNewObservation.h"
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
} // namespace cutum::block_emission_publication_fixture
