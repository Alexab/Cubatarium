#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
#include "Diagnostics/MemoryAccounting/HeadlessDefinitionSourceEnvelope.h"
#include "Blocks/BlockDefinitionStorage.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{

bool ComputeFluidPermeable(BlockId id, const BlockDefinition &def) noexcept
{
  if (id == BLOCK_AIR || def.Physics.IsLiquid)
  {
    return false;
  }
  if (def.Physics.FluidPermeable.has_value())
  {
    return def.Physics.FluidPermeable.value();
  }
  if (def.Physics.Movement.Occupancy >= 1.0f)
  {
    return false;
  }
  return def.Render.Style == BlockRenderStyle::Cross ||
         def.Render.Style == BlockRenderStyle::Cutout;
}

uint16_t BuildFastFlagsForDefinition(BlockId id,
                                     const BlockDefinition &def) noexcept
{
  uint16_t flags = kBlockFlagDefined;
  if (def.Physics.Movement.Occupancy >= 1.0f)
  {
    flags |= kBlockFlagBlocksMovement;
  }
  if (def.Render.Transparent)
  {
    flags |= kBlockFlagTransparent;
  }
  else
  {
    flags |= kBlockFlagOpaque;
  }
  if (def.Physics.IsLiquid)
  {
    flags |= kBlockFlagLiquid;
  }
  if (def.Physics.Floodable)
  {
    flags |= kBlockFlagFloodable;
  }
  if (ComputeFluidPermeable(id, def))
  {
    flags |= kBlockFlagFluidPermeable;
  }
  if (def.Physics.Falling)
  {
    flags |= kBlockFlagFalling;
  }
  if (def.Physics.Flammable)
  {
    flags |= kBlockFlagFlammable;
  }
  return flags;
}

} // namespace

void BlockDefinitionCatalog::RebuildFastTables()
{
  DenseById.clear();
  FastFlags.Clear();
  HasOverflowIds = false;
  if (ById.empty())
  {
    FastTablesBuilt = true;
    return;
  }

  BlockId maxDenseId = BLOCK_AIR;
  bool anyDense = false;
  for (const auto &entry : ById)
  {
    if (entry.first == BLOCK_AIR)
    {
      continue;
    }
    if (entry.first <= kDenseTableMaxId)
    {
      maxDenseId = std::max(maxDenseId, entry.first);
      anyDense = true;
    }
    else
    {
      HasOverflowIds = true;
    }
  }

  if (anyDense)
  {
    const size_t tableSize = static_cast<size_t>(maxDenseId) + 1;
    DenseById.assign(tableSize, nullptr);
    // Unknown non-air IDs fail closed as solid + opaque.
    FastFlags.Flags.assign(tableSize, static_cast<uint16_t>(
                                          kBlockFlagBlocksMovement |
                                          kBlockFlagOpaque));
    FastFlags.Flags[BLOCK_AIR] = kBlockFlagTransparent;
    FastFlags.Emission.assign(tableSize, 0);
    FastFlags.RenderStyle.assign(
        tableSize, static_cast<uint8_t>(BlockRenderStyle::UCube));

    for (const auto &entry : ById)
    {
      const BlockId id = entry.first;
      if (id == BLOCK_AIR || id >= tableSize)
      {
        continue;
      }
      const BlockDefinition &def = entry.second;
      DenseById[id] = &def;
      FastFlags.Flags[id] = BuildFastFlagsForDefinition(id, def);
      FastFlags.Emission[id] =
          static_cast<uint8_t>(std::clamp(def.Lighting.Emission, 0, 15));
      FastFlags.RenderStyle[id] = static_cast<uint8_t>(def.Render.Style);
    }
  }
  FastTablesBuilt = true;
}

std::shared_ptr<const BlockDefinitionCatalog>
UBlockDefinitionStorage::MakeInitialCatalog()
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Definitions);
  const auto source = BoundInitialDefinitionCatalog();
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  catalog->RebuildFastTables();
  catalog->Publication.Bind(
      source.supported && !source.overflow ? source.requested_heap_upper : 0);
  return catalog;
}

std::shared_ptr<const BlockDefinitionCatalog>
UBlockDefinitionStorage::GetCatalogSnapshot() const
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

const BlockDefinitionCatalog *UBlockDefinitionStorage::GetCatalogFast() const
{
  const std::shared_ptr<const BlockDefinitionCatalog> &keep = ThreadSnapshot();
  return keep.get();
}

uint64_t UBlockDefinitionStorage::NextRevision()
{
  static std::atomic<uint64_t> counter{1};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

UBlockDefinitionStorage::ReadCaches &UBlockDefinitionStorage::ThreadReads()
{
  thread_local ReadCaches caches;
  return caches;
}

std::array<std::shared_ptr<const BlockDefinitionCatalog>, 3>
UBlockDefinitionStorage::GetThreadReadSnapshots()
{
  const auto &caches = ThreadReads();
  return {caches.byId, caches.byName, caches.fast};
}

size_t UBlockDefinitionStorage::ThreadReadInlineBytes()
{
  return sizeof(ReadCaches);
}

void UBlockDefinitionStorage::ReleaseThreadReads() noexcept
{
  ThreadReads() = ReadCaches{};
}

const std::shared_ptr<const BlockDefinitionCatalog> &
UBlockDefinitionStorage::ThreadSnapshot() const
{
  // Keep the RCU snapshot alive for this thread until it is refreshed so
  // pointers returned by Get* stay valid for synchronous reads (same pattern
  // as UObjectLibrary::Get). The catalog is only re-fetched when the storage
  // publishes a new one: GetByIdFast sits on per-block hot paths.
  auto &cache = ThreadReads();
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
  auto &keep = ThreadReads().byId;
  keep = GetCatalogSnapshot();
  if (!keep)
  {
    return nullptr;
  }
  return keep->FindFast(Id);
}

const BlockDefinition *UBlockDefinitionStorage::GetByIdFast(BlockId Id) const
{
  const std::shared_ptr<const BlockDefinitionCatalog> &keep = ThreadSnapshot();
  if (!keep)
  {
    return nullptr;
  }
  return keep->FindFast(Id);
}

const BlockDefinition *
UBlockDefinitionStorage::GetByName(const std::string &Name) const
{
  auto &keep = ThreadReads().byName;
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
  return keep->FindFast(it->second);
}

void UBlockDefinitionStorage::Load(const std::string &modelsPath)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Definitions);
  // Initial source exists before this Load candidate's first allocation.
  const auto initialSource = BoundInitialDefinitionCatalog();
  HeadlessDefinitionSourceState source(initialSource);
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  size_t sourceUpper = initialSource.supported && !initialSource.overflow
                           ? initialSource.requested_heap_upper
                           : 0;
  BlockJsonParseOptions parseOptions;
  parseOptions.AllowUnboundedId = true;
  parseOptions.RequireTextures = false;
  parseOptions.AllowReservedName = true;
  parseOptions.ApplyCrossPassabilityFallback = false;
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
        d = ParseAndCloseCatalogFileJson(file, CatalogJsonKind::Definitions,
                                         true, &fileSource);
      }
      catch (const json::exception &e)
      {
        std::cerr << "UBlockDefinitionStorage: parse error " << entry.path()
                  << ": " << e.what() << std::endl;
        continue;
      }
      // Same-file, read-only source handoff BEFORE def's decoded strings,
      // Types growth, or either fresh catalog map insertion.
      const auto declaration = source.Admit(fileSource);
      sourceUpper = declaration.supported && !declaration.overflow
                        ? declaration.requested_heap_upper
                        : 0;
      ParsedBlockJson parsed = ParseBlockFromJson(d, parseOptions);
      if (!parsed.Valid)
      {
        continue;
      }
      const BlockId id = parsed.Definition.Id;
      const std::string name = parsed.Definition.Name;
      catalog->ById[id] = std::move(parsed.Definition);
      catalog->NameToId[name] = id;
    }
  }
  catch (const fs::filesystem_error &ex)
  {
    std::cerr << "UBlockDefinitionStorage::Load: " << ex.what() << std::endl;
  }
  catalog->RebuildFastTables();
  catalog->Publication.Bind(sourceUpper);
  Publish(std::shared_ptr<const BlockDefinitionCatalog>(std::move(catalog)));
}

void UBlockDefinitionStorage::ReplaceAll(
    std::unordered_map<BlockId, BlockDefinition> newById,
    std::unordered_map<std::string, BlockId> newNameToId)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Definitions);
  // Argument materialization has already happened. Count its owned backings
  // for the retained version without treating them as new body allocations.
  const auto source = BoundPreparedDefinitionPublication(newById, newNameToId);
  PublishReplacement(std::move(newById), std::move(newNameToId),
                     source.supported && !source.overflow
                         ? source.retained_catalog_upper
                         : 0);
}

void UBlockDefinitionStorage::PublishReplacement(
    std::unordered_map<BlockId, BlockDefinition> &&newById,
    std::unordered_map<std::string, BlockId> &&newNameToId,
    std::size_t sourceUpper)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Replacement);
  auto catalog = std::make_shared<BlockDefinitionCatalog>();
  catalog->ById = std::move(newById);
  catalog->NameToId = std::move(newNameToId);
  catalog->RebuildFastTables();
  catalog->Publication.Bind(sourceUpper);
  Publish(std::shared_ptr<const BlockDefinitionCatalog>(std::move(catalog)));
}

BlockEmissionPublication UBlockDefinitionStorage::TryReplaceEmission(
    const std::shared_ptr<const BlockDefinitionCatalog> &expected, BlockId id,
    int emission)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Definitions);
  BlockEmissionPublication publication;
  publication.Id = id;
  publication.Emission = emission;
  if (!expected || id == BLOCK_AIR || emission < 0 || emission > 15)
  {
    return publication;
  }
  if (GetCatalogSnapshot() != expected)
  {
    publication.Status = BlockEmissionPublicationStatus::Conflict;
    return publication;
  }
  const auto found = expected->ById.find(id);
  if (found == expected->ById.end() || found->second.Id != id)
  {
    return publication;
  }
  const auto name = expected->NameToId.find(found->second.Name);
  if (name == expected->NameToId.end() || name->second != id)
  {
    return publication;
  }

  publication.PreviousEmission = found->second.Lighting.Emission;
  if (publication.PreviousEmission == emission)
  {
    publication.Status = BlockEmissionPublicationStatus::Unchanged;
    publication.PreviousCatalog = expected;
    publication.CurrentCatalog = expected;
    return publication;
  }

  // Qualify the new requests from the actual immutable copy operands.
  const auto source =
      BoundDefinitionPublication(InspectDefinitionClonePublication(*expected));
  auto successor = std::make_shared<BlockDefinitionCatalog>(*expected);
  successor->ById.at(id).Lighting.Emission = emission;
  successor->RebuildFastTables();
  successor->GeometryLineage = expected->GeometryLineage;
  successor->Publication.Bind(
      source.supported && !source.overflow ? source.requested_heap_upper : 0);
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
