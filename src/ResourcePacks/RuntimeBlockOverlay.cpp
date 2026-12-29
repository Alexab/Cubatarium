#include "ResourcePacks/RuntimeBlockOverlay.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/GenerationString.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "ResourcePacks/BlockCatalogMerger.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <optional>
#include <shared_mutex>
#include <type_traits>

namespace cutum
{

namespace
{

template <class PublishDefinition>
void PublishOverlayBlockBinding(
    const std::string &name, MergedCubeDesc &&descriptor,
    std::unordered_map<std::string, BlockId> &names,
    std::unordered_map<BlockId, std::string> &ids,
    std::vector<MergedCubeDesc> &descriptors,
    PublishDefinition publishDefinition)
{
  const BlockId id = descriptor.Id;
  try
  {
    names.emplace(name, id);
    ids.emplace(id, name);
    descriptors.push_back(std::move(descriptor));
    publishDefinition();
  }
  catch (...)
  {
    if (!descriptors.empty() && descriptors.back().Id == id)
    {
      descriptors.pop_back();
    }
    ids.erase(id);
    names.erase(name);
    throw;
  }
}

} // namespace

BlockId URuntimeBlockOverlay::NextRuntimeBlockId(
    const std::vector<MergedCubeDesc> &descriptors) noexcept
{
  // Runtime descriptors are appended in increasing ID order after the pack IDs.
  const uint32_t next =
      descriptors.empty() ? kRuntimeBlockIdMin
                          : uint32_t{descriptors.back().Id} + 1;
  if (next > (std::numeric_limits<BlockId>::max)())
  {
    return BLOCK_AIR;
  }
  return std::max(kRuntimeBlockIdMin, static_cast<BlockId>(next));
}

void URuntimeBlockOverlay::ApplyOverlayEntriesForRebuild(
    UBlockMergeRegistry &registry,
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource &source)
{
  source.BeginRuntimeIdsOperation();
  const auto runtimeBegin = source.BeforeTail(MergeTailStep::RuntimeBegin);
  source.AfterTail(runtimeBegin, true);
  for (const auto &rt : registry.RuntimeOverlay)
  {
    source.VisitRuntimeOverlay();
    if (registry.BlocksByName.find(rt.first.Name) !=
        registry.BlocksByName.end())
    {
      continue;
    }
    const auto admission = source.BeforeRuntimeRow(rt.first, rt.second);
    try
    {
      UBlockMergeRegistry::MergedEntry entry;
      entry.Definition = rt.first;
      entry.Stems = rt.second;
      entry.OwnerPackId = "runtime";
      source.BeforeRow(rt.first.Name, entry);
      registry.BlocksByName[rt.first.Name] = entry;
    }
    catch (...)
    {
      source.AfterTail(admission, false);
      throw;
    }
    source.AfterTail(admission, true);
  }
  source.EndRuntimeOverlay();
  if (!registry.RuntimeOverlay.empty())
  {
    UBlockCatalogMerger::ResolveTextureAtlas(registry, sorted, &source);
  }
}

BlockId URuntimeBlockOverlay::CreateSyntheticBlock(
    UBlockMergeRegistry &registry, const std::string &name)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Overlay);
  if (name.empty() || IsReservedBlockName(name))
  {
    return BLOCK_AIR;
  }
  const auto separator = name.find(kQualifiedBlockSeparator);
  const auto local = std::string_view(name).substr(
      separator == std::string::npos ? 0 : separator + 2);
  // Generation callers retain name admission before a catalog mutation.
  std::optional<UGenerationString> generationName;
  if (ActiveBufferBudget.budget)
  {
    generationName.emplace(std::initializer_list<std::string_view>{local});
  }
  const auto tier = std::find(UBlockMergeRegistry::kTierAWorldgenNames.begin(),
                              UBlockMergeRegistry::kTierAWorldgenNames.end(),
                              local);
  if (tier != UBlockMergeRegistry::kTierAWorldgenNames.end())
  {
    const auto index = static_cast<size_t>(
        tier - UBlockMergeRegistry::kTierAWorldgenNames.begin());
    if (!registry.TierAMissingLogged[index])
    {
      registry.TierAMissingLogged[index] = true;
      std::cerr << "BlockMergeRegistry: CRITICAL missing Tier A block '" << name
                << "'" << std::endl;
    }
    return BLOCK_AIR;
  }

  const BlockId nextId = NextRuntimeBlockId(registry.CubeDescs);
  if (nextId == BLOCK_AIR)
  {
    return BLOCK_AIR;
  }

  MutableMergeRebuildSource source(
      registry, MutableMergeRebuildSource::Purpose::Mutation,
      MutableMergeSourceCertificate::Kind::Synthetic);
  UBlockMergeRegistry::MergedEntry entry;
  entry.Definition.Name = name;
  entry.Definition.Id = nextId;
  entry.Definition.Physics = BlockPhysicsProfile::Solid();
  entry.Definition.Types = {"unknown"};
  entry.OwnerPackId = "synthetic";
  for (int face = 0; face < 6; ++face)
  {
    if (registry.PlaceholderCache)
    {
      entry.Stems[static_cast<size_t>(face)] =
          registry.PlaceholderCache->GetOrCreateStem(
              name, face, registry.PlaceholderTileSize);
    }
  }
  MergedCubeDesc desc;
  desc.Name = name;
  desc.Id = nextId;
  desc.Stems = entry.Stems;
  desc.AnimFrames = std::max(1, entry.Definition.Animation.FrameCount);

  static_assert(
      std::is_nothrow_move_assignable_v<UBlockMergeRegistry::MergedEntry>);
  source.BeforeRowMove(name, entry);
  source.BeforeBinding(name, desc);
  PublishOverlayBlockBinding(
      name, std::move(desc), registry.NameToId, registry.IdToName,
      registry.CubeDescs,
      [&] { registry.BlocksByName.insert_or_assign(name, std::move(entry)); });
  registry.LongestBoundNameBytes =
      std::max(registry.LongestBoundNameBytes, name.size());
  source.Commit();
  return nextId;
}

BlockId URuntimeBlockOverlay::RegisterRuntimeBlock(
    UBlockMergeRegistry &registry, const BlockDefinition &def,
    const std::array<std::string, 6> &stems)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(registry.CatalogMutex);
  if (def.Name.empty() || IsReservedBlockName(def.Name))
  {
    return BLOCK_AIR;
  }
  MutableMergeRebuildSource source(
      registry, MutableMergeRebuildSource::Purpose::Mutation,
      MutableMergeSourceCertificate::Kind::RuntimeRegister);
  registry.RuntimeOverlay.erase(
      std::remove_if(registry.RuntimeOverlay.begin(),
                     registry.RuntimeOverlay.end(),
                     [&](const auto &p)
                     {
                       const bool remove = p.first.Name == def.Name;
                       if (remove)
                       {
                         source.BeforeOverlayErase(p);
                       }
                       return remove;
                     }),
      registry.RuntimeOverlay.end());
  source.BeforeOverlayAppend(def, stems);
  registry.RuntimeOverlay.push_back({def, stems});
  source.BeforeRemovedErase(def.Name);
  registry.RuntimeOverlayRemoved.erase(def.Name);
  registry.RuntimeOverlayDirty = true;
  source.Commit();
  if (registry.NameToId.count(def.Name))
  {
    return registry.NameToId.at(def.Name);
  }
  return BLOCK_AIR;
}

RuntimeOverlayFlushResult
URuntimeBlockOverlay::FlushRuntimeOverlay(UBlockMergeRegistry &registry)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(registry.CatalogMutex);
  RuntimeOverlayFlushResult result;
  if (!registry.RuntimeOverlayDirty)
  {
    return result;
  }
  MutableMergeRebuildSource source(
      registry, MutableMergeRebuildSource::Purpose::Mutation,
      MutableMergeSourceCertificate::Kind::RuntimeFlush);
  if (!registry.PlaceholderCache)
  {
    registry.RuntimeOverlayDirty = false;
    source.BeforeRemovedClear();
    registry.RuntimeOverlayRemoved.clear();
    source.Commit();
    return result;
  }

  for (const std::string &name : registry.RuntimeOverlayRemoved)
  {
    const auto idIt = registry.NameToId.find(name);
    if (idIt != registry.NameToId.end())
    {
      result.RemovedBlockIds.push_back(idIt->second);
    }
  }

  std::vector<ResourcePackManifest> sorted = registry.ActivePacks;
  std::sort(sorted.begin(), sorted.end(),
            [](const ResourcePackManifest &a, const ResourcePackManifest &b)
            { return a.EffectivePriority < b.EffectivePriority; });

  for (const auto &rt : registry.RuntimeOverlay)
  {
    UBlockMergeRegistry::MergedEntry entry;
    entry.Definition = rt.first;
    entry.Stems = rt.second;
    entry.OwnerPackId = "runtime";
    source.BeforeRow(rt.first.Name, entry);
    registry.BlocksByName[rt.first.Name] = entry;
  }
  if (!registry.RuntimeOverlay.empty())
  {
    UBlockCatalogMerger::ResolveTextureAtlas(registry, sorted, &source);
  }
  UBlockCatalogMerger::AssignRuntimeIds(registry, &source);

  for (const auto &rt : registry.RuntimeOverlay)
  {
    const auto idIt = registry.NameToId.find(rt.first.Name);
    if (idIt == registry.NameToId.end())
    {
      continue;
    }
    for (const MergedCubeDesc &desc : registry.CubeDescs)
    {
      if (desc.Id == idIt->second)
      {
        result.PatchedDescriptors.push_back(desc);
        break;
      }
    }
  }

  registry.RuntimeOverlayDirty = false;
  source.BeforeRemovedClear();
  registry.RuntimeOverlayRemoved.clear();
  source.Commit();
  return result;
}

BlockEmissionPublication URuntimeBlockOverlay::UpdateCommittedRuntimeEmission(
    UBlockMergeRegistry &registry, UBlockDefinitionStorage &storage, BlockId id,
    int emission)
{
  BlockEmissionPublication refused;
  refused.Id = id;
  refused.Emission = emission;
  std::unique_lock lock(registry.CatalogMutex);
  if (registry.RuntimeOverlayDirty || id == BLOCK_AIR || emission < 0 ||
      emission > 15)
  {
    return refused;
  }
  const auto name = registry.IdToName.find(id);
  if (name == registry.IdToName.end())
  {
    return refused;
  }
  const auto merged = registry.BlocksByName.find(name->second);
  if (merged == registry.BlocksByName.end() ||
      merged->second.OwnerPackId != "runtime" ||
      merged->second.Definition.Id != id)
  {
    return refused;
  }
  const auto authored = std::find_if(
      registry.RuntimeOverlay.begin(), registry.RuntimeOverlay.end(),
      [&name](const auto &entry) { return entry.first.Name == name->second; });
  if (authored == registry.RuntimeOverlay.end())
  {
    return refused;
  }

  const auto expected = storage.GetCatalogSnapshot();
  const auto current = expected->ById.find(id);
  const auto previous = authored->first.Lighting.Emission;
  if (current == expected->ById.end() || current->second.Name != name->second ||
      current->second.Lighting.Emission != previous ||
      merged->second.Definition.Lighting.Emission != previous)
  {
    refused.Status = BlockEmissionPublicationStatus::Conflict;
    return refused;
  }
  auto result = storage.TryReplaceEmission(expected, id, emission);
  if (result.Status == BlockEmissionPublicationStatus::Published)
  {
    merged->second.Definition.Lighting.Emission = emission;
    authored->first.Lighting.Emission = emission;
  }
  return result;
}

void URuntimeBlockOverlay::UnregisterRuntimeBlock(
    UBlockMergeRegistry &registry, const std::string &name)
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(registry.CatalogMutex);
  MutableMergeRebuildSource source(
      registry, MutableMergeRebuildSource::Purpose::Mutation,
      MutableMergeSourceCertificate::Kind::RuntimeUnregister);
  registry.RuntimeOverlay.erase(
      std::remove_if(registry.RuntimeOverlay.begin(),
                     registry.RuntimeOverlay.end(),
                     [&](const auto &p)
                     {
                       const bool remove = p.first.Name == name;
                       if (remove)
                       {
                         source.BeforeOverlayErase(p);
                       }
                       return remove;
                     }),
      registry.RuntimeOverlay.end());
  source.BeforeRowErase(name);
  registry.BlocksByName.erase(name);
  source.BeforeRemovedInsert(name);
  registry.RuntimeOverlayRemoved.insert(name);
  registry.RuntimeOverlayDirty = true;
  source.Commit();
}

} // namespace cutum
