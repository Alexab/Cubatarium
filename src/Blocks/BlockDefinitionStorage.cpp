#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
#include "Diagnostics/MemoryAccounting/HeadlessDefinitionSourceEnvelope.h"
#include "Blocks/BlockDefinitionStorage.h"
#include <cstdlib>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace fs = std::filesystem;
using json = nlohmann::json;

std::shared_ptr<const BlockDefinitionCatalog>
UBlockDefinitionStorage::MakeInitialCatalog()
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Definitions);
  const auto source = BoundInitialDefinitionCatalog();
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  catalog->Publication.Bind(source.supported && !source.overflow ? source.requested_heap_upper : 0);
  return catalog;
}

std::shared_ptr<const BlockDefinitionCatalog>
UBlockDefinitionStorage::GetCatalogSnapshot() const
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

uint64_t UBlockDefinitionStorage::NextRevision()
{
  static std::atomic<uint64_t> counter{1};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

UBlockDefinitionStorage::ReadCaches &UBlockDefinitionStorage::ThreadReads()
{thread_local ReadCaches caches;return caches;}

std::array<std::shared_ptr<const BlockDefinitionCatalog>,3> UBlockDefinitionStorage::GetThreadReadSnapshots()
{const auto &caches=ThreadReads();return {caches.byId,caches.byName,caches.fast};}

size_t UBlockDefinitionStorage::ThreadReadInlineBytes() {return sizeof(ReadCaches);}

void UBlockDefinitionStorage::ReleaseThreadReads() noexcept
{ThreadReads()=ReadCaches{};}

const std::shared_ptr<const BlockDefinitionCatalog> &
UBlockDefinitionStorage::ThreadSnapshot() const
{
  // Keep the RCU snapshot alive for this thread until it is refreshed so
  // pointers returned by Get* stay valid for synchronous reads (same pattern
  // as UObjectLibrary::Get). The catalog is only re-fetched when the storage
  // publishes a new one: GetById sits on per-block hot paths (chunk commit).
  auto &cache=ThreadReads();
  const uint64_t revision = Revision.load(std::memory_order_acquire);
  if (cache.owner != this || cache.revision != revision)
  {
    cache.fast = std::atomic_load_explicit(&Active, std::memory_order_acquire);
    cache.owner = this;
    cache.revision = revision;
  }
  return cache.fast;
}

void UBlockDefinitionStorage::Publish(
    std::shared_ptr<const BlockDefinitionCatalog> catalog)
{
  std::atomic_store_explicit(&Active, std::move(catalog),
                             std::memory_order_release);
  Revision.store(NextRevision(), std::memory_order_release);
}

const BlockDefinition *UBlockDefinitionStorage::GetById(BlockId Id) const
{
  // Keep the RCU snapshot alive for this thread until the next Get* call so
  // returned pointers remain valid for synchronous reads (same pattern as
  // UObjectLibrary::Get).
  auto &keep=ThreadReads().byId;
  keep = GetCatalogSnapshot();
  if (!keep)
  {
    return nullptr;
  }
  const auto it = keep->ById.find(Id);
  if (it != keep->ById.end())
  {
    return &it->second;
  }
  return nullptr;
}

const BlockDefinition *UBlockDefinitionStorage::GetByIdFast(BlockId Id) const
{
  const std::shared_ptr<const BlockDefinitionCatalog> &keep = ThreadSnapshot();
  if (!keep)
  {
    return nullptr;
  }
  const auto it = keep->ById.find(Id);
  return it != keep->ById.end() ? &it->second : nullptr;
}

const BlockDefinition *
UBlockDefinitionStorage::GetByName(const std::string &Name) const
{
  auto &keep=ThreadReads().byName;
  keep = GetCatalogSnapshot();
  if (!keep)
  {
    return nullptr;
  }
  const auto it = keep->NameToId.find(Name);
  if (it == keep->NameToId.end())
  {
    return nullptr;
  }
  const auto byId = keep->ById.find(it->second);
  if (byId == keep->ById.end())
  {
    return nullptr;
  }
  return &byId->second;
}

void UBlockDefinitionStorage::Load(const std::string &modelsPath)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Definitions);
  // Initial source exists before this Load candidate's first allocation.
  const auto initialSource = BoundInitialDefinitionCatalog();
  HeadlessDefinitionSourceState source(initialSource);
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  size_t sourceUpper=initialSource.supported && !initialSource.overflow ? initialSource.requested_heap_upper : 0;
  try
  {
    for (const auto &entry : fs::directory_iterator(modelsPath))
    {
      if (entry.path().extension() != ".json")
      {
        continue;
      }
      std::ifstream file(entry.path());
      if (!file.is_open())
      {
        continue;
      }
      CatalogJsonDocument d;
      CatalogJsonSourceShape fileSource;
      try
      {
        d = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Definitions,true,&fileSource);
      }
      catch (const json::exception &e)
      {
        std::cerr << "UBlockDefinitionStorage: parse error " << entry.path()
                  << ": " << e.what() << std::endl;
        continue;
      }
      // Same-file, read-only source handoff BEFORE def's empty DigGroups,
      // decoded strings, Types growth, or either fresh catalog map insertion.
      const auto declaration = source.Admit(fileSource);
      sourceUpper = declaration.supported && !declaration.overflow
          ? declaration.requested_heap_upper : 0;
      BlockDefinition def;
      def.Name = d.value("name", "");
      def.Id = static_cast<BlockId>(d.value("id", 0));
      if (def.Name.empty() || def.Id == BLOCK_AIR)
      {
        continue;
      }
      if (d.contains("animation"))
      {
        def.Animation = ParseAnimationFromJson(d["animation"]);
      }
      if (d.contains("physics"))
      {
        def.Physics = ParsePhysicsFromJson(d["physics"]);
      }
      else
      {
        def.Physics = BlockPhysicsProfile::Solid();
      }
      if (d.contains("render"))
      {
        def.Render = ParseRenderFromJson(d["render"]);
      }
      if (d.contains("types") && d["types"].is_array())
      {
        for (const auto &t : d["types"])
        {
          if (t.is_string())
          {
            def.Types.push_back(t.get<std::string>());
          }
        }
      }
      if (d.contains("physics") && d["physics"].is_object() &&
          d["physics"].contains("preset") && d["physics"]["preset"].is_string())
      {
        ApplyRenderPresetDefaults(def.Render,
                                  d["physics"]["preset"].get<std::string>());
      }
      catalog->ById[def.Id] = def;
      catalog->NameToId[def.Name] = def.Id;
    }
  }
  catch (const fs::filesystem_error &ex)
  {
    std::cerr << "UBlockDefinitionStorage::Load: " << ex.what() << std::endl;
  }
  catalog->Publication.Bind(sourceUpper);
  Publish(std::shared_ptr<const BlockDefinitionCatalog>(std::move(catalog)));
}

void UBlockDefinitionStorage::ReplaceAll(
    std::unordered_map<BlockId, BlockDefinition> newById,
    std::unordered_map<std::string, BlockId> newNameToId)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Definitions);
  // Argument materialization has already happened. Count its owned backings
  // for the retained version without treating them as new body allocations.
  const auto source = BoundPreparedDefinitionPublication(newById, newNameToId);
  PublishReplacement(std::move(newById), std::move(newNameToId),
                     source.supported && !source.overflow ? source.retained_catalog_upper : 0);
}

void UBlockDefinitionStorage::PublishReplacement(
    std::unordered_map<BlockId, BlockDefinition> &&newById,
    std::unordered_map<std::string, BlockId> &&newNameToId,
    std::size_t sourceUpper)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Replacement);
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  catalog->ById = std::move(newById);
  catalog->NameToId = std::move(newNameToId);
  catalog->Publication.Bind(sourceUpper);
  Publish(std::shared_ptr<const BlockDefinitionCatalog>(std::move(catalog)));
}

BlockEmissionPublication UBlockDefinitionStorage::TryReplaceEmission(
    const std::shared_ptr<const BlockDefinitionCatalog> &expected, BlockId id,
    int emission)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Definitions);
  BlockEmissionPublication publication;
  publication.Id = id;
  publication.Emission = emission;
  if (!expected || id == BLOCK_AIR || emission < 0 || emission > 15)
    return publication;
  if (GetCatalogSnapshot() != expected)
  {
    publication.Status = BlockEmissionPublicationStatus::Conflict;
    return publication;
  }
  const auto found = expected->ById.find(id);
  if (found == expected->ById.end() || found->second.Id != id)
    return publication;
  const auto name = expected->NameToId.find(found->second.Name);
  if (name == expected->NameToId.end() || name->second != id)
    return publication;

  publication.PreviousEmission = found->second.Lighting.Emission;
  if (publication.PreviousEmission == emission)
  {
    publication.Status = BlockEmissionPublicationStatus::Unchanged;
    publication.PreviousCatalog = expected;
    publication.CurrentCatalog = expected;
    return publication;
  }

  // Qualify the new requests from the actual immutable copy operands.
  const auto source = BoundDefinitionPublication(InspectDefinitionClonePublication(*expected));
  auto successor = std::make_shared<BlockDefinitionCatalog>(*expected);
  successor->ById.at(id).Lighting.Emission = emission;
  successor->GeometryLineage = expected->GeometryLineage;
  successor->Publication.Bind(source.supported && !source.overflow ? source.requested_heap_upper : 0);
  std::shared_ptr<const BlockDefinitionCatalog> current(std::move(successor));
  auto observed = expected;
  if (!std::atomic_compare_exchange_strong_explicit(
          &Active, &observed, current, std::memory_order_acq_rel,
          std::memory_order_acquire))
  {
    publication.Status = BlockEmissionPublicationStatus::Conflict;
    return publication;
  }
  Revision.store(NextRevision(), std::memory_order_release);
  publication.Status = BlockEmissionPublicationStatus::Published;
  publication.PreviousCatalog = expected;
  publication.CurrentCatalog = std::move(current);
  return publication;
}

} // namespace cutum
