#include "ResourcePacks/BlockCatalogMerger.h"
#include "Core/UiPump.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "ResourcePacks/MergeAtlasSourceFrame.h"
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include "ResourcePacks/RuntimeBlockOverlay.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace cutum
{

namespace fs = std::filesystem;

namespace
{

template <class PublishDefinition>
void PublishMergedBlockBinding(const std::string &name,
                               MergedCubeDesc &&descriptor,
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

void UBlockCatalogMerger::MergeBlockCatalog(
    UBlockMergeRegistry &registry,
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source,
    const MergePendingSourceObserver *pendingObserver)
{
  std::vector<UBlockMergeRegistry::PendingBlock> pending;

  MergePendingBlockSource pendingSource;
  for (const auto &pack : sorted)
  {
    ResourceBlockLoadedRowsSource loadedSource;
    MutableMergeRebuildSource::LoadBridge bridge;
    if (source)
    {
      bridge = source->BeginLoader(pendingSource.Live(pending));
    }
    const auto consumer = bridge.Consumer();
    auto blocks = UResourcePack::LoadBlocks(
        pack, &registry.BlockFileSource, nullptr, &loadedSource,
        source ? &consumer : nullptr);
    pendingSource.BeginPack(blocks, loadedSource);
    for (auto &block : blocks)
    {
      const auto append = pendingSource.Before(pending, block, pack);
      const auto whole = source ? source->BeforeParentOperation(append)
                                : MergeOperationPhaseAdmission{};
      if (pendingObserver && pendingObserver->before)
      {
        pendingObserver->before(pendingObserver->context, append);
      }
      try
      {
        UBlockMergeRegistry::PendingBlock pb;
        pb.LocalName = block.Definition.Name;
        pb.RegistryName = block.Definition.Name;
        pb.Block = std::move(block);
        pb.Pack = &pack;
        if (pack.MergeMode == PackMergeMode::Duplicate)
        {
          pb.RegistryName = MakeQualifiedBlockName(pack.Id, pb.LocalName);
        }
        pending.push_back(std::move(pb));
      }
      catch (...)
      {
        if (source)
        {
          source->CompleteParentOperation(whole, false);
        }
        if (pendingObserver && pendingObserver->after)
        {
          pendingObserver->after(pendingObserver->context, append, false,
                                 pending.size(), pending.capacity(),
                                 pending.data());
        }
        throw;
      }
      pendingSource.Commit(pending, append);
      if (source)
      {
        source->CompleteParentOperation(whole, true);
      }
      if (pendingObserver && pendingObserver->after)
      {
        pendingObserver->after(pendingObserver->context, append, true,
                               pending.size(), pending.capacity(),
                               pending.data());
      }
    }
    pendingSource.EndPack();
  }

  if (source)
  {
    const auto complete = pendingSource.Complete(pending.size());
    source->CheckBlocks(complete);
    source->EndLoadPending(complete);
    source->BeginPendingMap(pendingSource.Live(pending));
  }
  const auto *mapObserver = pendingObserver ? pendingObserver->map : nullptr;
  size_t admitted = 0;
  const auto publish = [&](const UBlockMergeRegistry::PendingBlock &pb,
                           [[maybe_unused]] const UBlockMergeRegistry::MergedEntry *old)
  {
    const auto row =
        source ? source->BeforeMapRow(pb, old) : MergePendingMapAdmission{};
    const auto whole = source ? source->BeforeMapOperation(row)
                              : MergeOperationPhaseAdmission{};
    if (mapObserver && mapObserver->before)
    {
      mapObserver->before(mapObserver->context, row);
    }
    try
    {
      UBlockMergeRegistry::MergedEntry entry;
      entry.Definition = pb.Block.Definition;
      entry.Definition.Name = pb.RegistryName;
      entry.Stems = pb.Block.TextureStems;
      entry.OwnerPackId = pb.Pack->Id;
      entry.IsQualifiedDuplicate = pb.RegistryName != pb.LocalName;
      if (source)
      {
        source->BeforeRow(pb.RegistryName, entry);
      }
      registry.BlocksByName[pb.RegistryName] = entry;
    }
    catch (...)
    {
      if (source)
      {
        source->AfterII(whole, false);
      }
      if (mapObserver && mapObserver->after)
      {
        mapObserver->after(mapObserver->context, row, false,
                           registry.BlocksByName.size(),
                           registry.BlocksByName.bucket_count());
      }
      throw;
    }
    ++admitted;
    if (source)
    {
      source->CommitMapRow(row);
      source->AfterII(whole, true);
    }
    if (mapObserver && mapObserver->after)
    {
      mapObserver->after(mapObserver->context, row, true,
                         registry.BlocksByName.size(),
                         registry.BlocksByName.bucket_count());
    }
  };
  for (const auto &pb : pending)
  {
    const auto existing = registry.BlocksByName.find(pb.RegistryName);
    if (existing != registry.BlocksByName.end() && !pb.Pack->Id.empty() &&
        existing->second.OwnerPackId == pb.Pack->Id &&
        pb.RegistryName == pb.LocalName)
    {
      continue;
    }
    if (existing != registry.BlocksByName.end())
    {
      if (pb.Pack->MergeMode == PackMergeMode::SkipExisting)
      {
        continue;
      }
      if (pb.Pack->MergeMode == PackMergeMode::Override)
      {
        publish(pb, &existing->second);
        continue;
      }
      if (pb.Pack->MergeMode == PackMergeMode::Duplicate)
      {
        if (registry.BlocksByName.find(pb.RegistryName) !=
            registry.BlocksByName.end())
        {
          continue;
        }
      }
    }
    if (registry.BlocksByName.find(pb.RegistryName) !=
        registry.BlocksByName.end())
    {
      continue;
    }
    publish(pb, nullptr);
  }
  if (source)
  {
    source->EndPendingMap(admitted);
  }
}

void UBlockCatalogMerger::ResolveBlockDefinitions(
    UBlockMergeRegistry &registry,
    const std::vector<ResourcePackManifest> & /*sorted*/,
    MutableMergeRebuildSource *source)
{
  for (auto &pair : registry.BlocksByName)
  {
    const auto admission =
        source ? source->BeforeDefinitionOperation(pair.second, pair.first)
               : MergeOperationPhaseAdmission{};
    try
    {
      if (source)
      {
        source->AssignName(pair.second, pair.first);
      }
      else
      {
        pair.second.Definition.Name = pair.first;
      }
    }
    catch (...)
    {
      if (source)
      {
        source->AfterII(admission, false);
      }
      throw;
    }
    if (source)
    {
      source->AfterII(admission, true);
    }
  }
  if (source)
  {
    source->definition_phase = true;
    source->EndDefinitionOperation();
  }
}

void UBlockCatalogMerger::ApplyTextureOverrides(
    UBlockMergeRegistry &registry,
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source,
    const MergeOverrideApplyObserver *observer)
{
  size_t applied = 0;
  for (const auto &pack : sorted)
  {
    const auto before = registry.OverrideFileSource;
    MutableMergeRebuildSource::OverrideLoadBridge bridge;
    if (source)
    {
      bridge = source->BeginOverrideLoader();
    }
    const auto consumer = bridge.Consumer();
    const auto overrides = UResourcePack::LoadTextureOverrideMap(
        pack, &registry.OverrideFileSource, nullptr,
        source ? &consumer : nullptr);
    const auto map = ReadMergeOverrideMapSource(
        before, registry.OverrideFileSource, overrides.empty());
    if (source)
    {
      source->CheckOverrides();
      source->ObserveOverrideMap(map);
    }
    for (const auto &[blockName, faceOverrides] : overrides)
    {
      auto it = registry.BlocksByName.find(blockName);
      if (it == registry.BlocksByName.end())
      {
        continue;
      }
      for (const auto &ov : faceOverrides)
      {
        for (int face : ov.Faces)
        {
          if (face < 0 || face >= 6)
          {
            continue;
          }
          const auto index = static_cast<size_t>(face);
          const auto admission =
              source ? source->BeforeOverrideFace(map, it->second, index,
                                                  blockName, ov.Stem)
                     : MergeOverrideApplyAdmission{};
          const auto whole = source
                                 ? source->BeforeOverrideFaceOperation(admission)
                                 : MergeOperationPhaseAdmission{};
          if (observer && observer->before)
          {
            observer->before(observer->context, admission);
          }
          try
          {
            if (source)
            {
              source->AssignStem(it->second, index, ov.Stem);
            }
            else
            {
              it->second.Stems[index] = ov.Stem;
            }
          }
          catch (...)
          {
            if (source)
            {
              source->AfterII(whole, false);
            }
            if (observer && observer->after)
            {
              observer->after(observer->context, admission, false,
                              it->second.Stems[index]);
            }
            throw;
          }
          ++applied;
          if (source)
          {
            source->CommitOverrideFace(admission);
            source->AfterII(whole, true);
          }
          if (observer && observer->after)
          {
            observer->after(observer->context, admission, true,
                            it->second.Stems[index]);
          }
        }
      }
    }
  }
  if (source)
  {
    source->CheckOverrides();
    source->EndOverrideApply(applied);
    source->EndOverrideOperation(sorted.size());
  }
}

std::string UBlockCatalogMerger::ResolveStemInPack(
    const UBlockMergeRegistry & /*registry*/, const std::string &stem,
    const ResourcePackManifest &pack,
    std::unordered_map<std::string, bool> &memo, MergeAtlasSourceFrame *atlas)
{
  std::optional<MergeAtlasSourceFrame::LookupScope> lookup;
  if (atlas)
  {
    lookup.emplace(*atlas);
  }
  const auto returned = [&](const std::string &text)
  {
    if (atlas)
    {
      atlas->BeforeReturn(text.size());
    }
    std::string result(text);
    if (atlas)
    {
      atlas->Returned(result);
    }
    return result;
  };
  if (stem.empty() || stem.find('/') != std::string::npos)
  {
    return returned(stem);
  }
  const auto joinedLength = [](const std::string &a, const std::string &b)
  {
    const auto maxLen = std::string{}.max_size();
    if (a.size() >= maxLen || b.size() > maxLen - a.size() - 1)
    {
      throw std::length_error("atlas lookup text length overflow");
    }
    return a.size() + 1 + b.size();
  };
  const auto joined = [&](char separator)
  {
    std::string value;
    value.reserve(joinedLength(pack.Id, stem));
    value.append(pack.Id).append(1, separator).append(stem);
    return value;
  };
  if (atlas)
  {
    atlas->BeforeKey(joinedLength(pack.Id, stem));
  }
  const std::string key = joined('\n');
  if (atlas)
  {
    atlas->Key(key);
  }
  auto hit = memo.find(key);
  if (hit == memo.end())
  {
    if (atlas)
    {
      atlas->BeforeFile(pack, stem);
    }
    const bool present = fs::exists(UResourcePack::TexturePath(pack, stem));
    if (atlas)
    {
      atlas->After(true);
      atlas->BeforeMemo(memo, key);
    }
    const auto inserted = memo.emplace(key, present);
    hit = inserted.first;
    if (atlas)
    {
      atlas->MemoInserted(memo, key, inserted.second);
    }
  }
  if (hit->second)
  {
    if (atlas)
    {
      atlas->BeforeReturn(joinedLength(pack.Id, stem));
    }
    auto result = joined('/');
    if (atlas)
    {
      atlas->Returned(result);
    }
    return result;
  }
  return returned(std::string{});
}

void UBlockCatalogMerger::ResolveTextureAtlas(
    UBlockMergeRegistry &registry,
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source)
{
  MergeAtlasSourceFrame atlas(source);
  atlas.BeforeContainers();
  std::unordered_map<std::string, const ResourcePackManifest *> packById;
  std::unordered_map<std::string, bool> stemExists;
  atlas.Containers(packById, stemExists);
  for (const auto &pack : sorted)
  {
    const bool fresh = atlas.BeforeOwner(packById, pack.Id);
    packById[pack.Id] = &pack;
    atlas.Owner(packById, pack.Id, fresh);
  }

  size_t processed = 0;
  for (auto &pair : registry.BlocksByName)
  {
    if ((++processed & 63u) == 0)
    {
      UBlockingWorkPump::Pump("Resolving block textures",
                              static_cast<float>(processed) /
                                  static_cast<float>(registry.BlocksByName.size()));
    }
    const auto packIt = packById.find(pair.second.OwnerPackId);
    if (packIt == packById.end())
    {
      continue;
    }
    const ResourcePackManifest &ownerPack = *packIt->second;
    for (int face = 0; face < 6; ++face)
    {
      const auto faceIdx = static_cast<size_t>(face);
      MergeAtlasSourceFrame::FaceScope faceSource(atlas, faceIdx);
      atlas.BeforeRaw(pair.second.Stems[faceIdx]);
      const std::string rawStem = pair.second.Stems[faceIdx];
      atlas.Raw(rawStem);
      std::string resolved =
          ResolveStemInPack(registry, rawStem, ownerPack, stemExists, &atlas);
      if (resolved.empty())
      {
        for (const auto &pack : sorted)
        {
          if (pack.Id == ownerPack.Id)
          {
            continue;
          }
          resolved =
              ResolveStemInPack(registry, rawStem, pack, stemExists, &atlas);
          if (!resolved.empty())
          {
            break;
          }
        }
      }
      if (!resolved.empty())
      {
        atlas.BeforeAssign(pair.second, faceIdx, resolved);
        if (source)
        {
          source->AssignStem(pair.second, faceIdx, resolved);
        }
        else
        {
          pair.second.Stems[faceIdx] = resolved;
        }
        atlas.After(true);
      }
      else if (registry.PlaceholderCache)
      {
        if (!pair.second.PlaceholderWarned[faceIdx])
        {
          atlas.BeforeWarning(pair.first, pair.second.OwnerPackId, rawStem);
          std::cerr << "BlockMergeRegistry: placeholder texture stem for '"
                    << pair.first << "' face " << face
                    << " (owner=" << pair.second.OwnerPackId
                    << ", stem=" << rawStem << ")" << std::endl;
          pair.second.PlaceholderWarned[faceIdx] = true;
          atlas.After(true);
        }
        const auto consumer = atlas.Consumer();
        auto replacement = registry.PlaceholderCache->GetOrCreateStem(
            pair.first, face, registry.PlaceholderTileSize,
            atlas.source ? &consumer : nullptr);
        atlas.BeforeAssign(pair.second, faceIdx, replacement, true);
        if (source)
        {
          source->AssignStemMove(pair.second, faceIdx, std::move(replacement));
        }
        else
        {
          pair.second.Stems[faceIdx] = std::move(replacement);
        }
        atlas.After(true);
      }
    }
  }
  if (source)
  {
    source->atlas_phase = true;
  }
  atlas.Finish();
}

void UBlockCatalogMerger::AssignRuntimeIds(UBlockMergeRegistry &registry,
                                           MutableMergeRebuildSource *source)
{
  const bool tail = source && source->TailActive();
  const auto clear =
      tail ? source->BeforeTail(MergeTailStep::IdsClear) : MergeTailAdmission{};
  if (source)
  {
    source->BeforeClearBindings();
  }
  registry.NameToId.clear();
  registry.LongestBoundNameBytes = 0;
  registry.IdToName.clear();
  registry.CubeDescs.clear();
  if (tail)
  {
    source->AfterTail(clear, true);
  }

  const auto registerBlock =
      [&registry, source, tail](const std::string &name,
                                UBlockMergeRegistry::MergedEntry &entry,
                                BlockId id) -> bool
  {
    if (registry.IdToName.count(id))
    {
      const auto warning = tail ? source->BeforeIdWarning(name)
                                : MergeTailAdmission{};
      std::cerr << "BlockMergeRegistry: duplicate block id " << id << " for '"
                << name << "' and '" << registry.IdToName.at(id) << "'"
                << std::endl;
      if (tail)
      {
        source->AfterTail(warning, true);
      }
      return false;
    }
    MergedCubeDesc desc;
    const auto copy = tail ? source->BeforeDescriptorCopy(name, entry)
                           : MergeTailAdmission{};
    try
    {
      desc.Name = name;
      desc.Id = id;
      desc.Stems = entry.Stems;
      desc.AnimFrames = std::max(1, entry.Definition.Animation.FrameCount);
    }
    catch (...)
    {
      if (tail)
      {
        source->AfterTail(copy, false);
      }
      throw;
    }
    if (tail)
    {
      source->DescriptorCopied(desc);
      source->AfterTail(copy, true);
    }
    const auto publish =
        tail ? source->BeforeIdBinding(name, id) : MergeTailAdmission{};
    if (source)
    {
      source->BeforeBinding(name, desc);
    }
    try
    {
      PublishMergedBlockBinding(
          name, std::move(desc), registry.NameToId, registry.IdToName,
          registry.CubeDescs, [&] { entry.Definition.Id = id; });
    }
    catch (...)
    {
      if (tail)
      {
        source->AfterTail(publish, false);
        source->DescriptorRetired();
      }
      throw;
    }
    if (tail)
    {
      source->AfterTail(publish, true);
      source->DescriptorRetired();
    }
    registry.LongestBoundNameBytes =
        std::max(registry.LongestBoundNameBytes, name.size());
    return true;
  };

  for (auto &pair : registry.BlocksByName)
  {
    if (!UBlockMergeRegistry::IsPackOwnedEntry(pair.second))
    {
      continue;
    }
    const BlockId id = pair.second.Definition.Id;
    if (id >= kPackBlockIdMin && id <= kPackBlockIdMax)
    {
      registerBlock(pair.first, pair.second, id);
    }
  }

  std::vector<std::string> missingPackIds;
  for (const auto &pair : registry.BlocksByName)
  {
    if (!UBlockMergeRegistry::IsPackOwnedEntry(pair.second) ||
        registry.NameToId.count(pair.first))
    {
      continue;
    }
    const auto append = tail ? source->BeforeMissingAppend(missingPackIds,
                                                           pair.first)
                             : MergeTailAdmission{};
    try
    {
      missingPackIds.push_back(pair.first);
    }
    catch (...)
    {
      if (tail)
      {
        source->AfterTail(append, false);
      }
      throw;
    }
    if (tail)
    {
      source->MissingAppended(missingPackIds);
      source->AfterTail(append, true);
    }
  }
  const auto sort = tail ? source->BeforeTail(MergeTailStep::MissingSort)
                         : MergeTailAdmission{};
  std::sort(missingPackIds.begin(), missingPackIds.end());
  if (tail)
  {
    source->AfterTail(sort, true);
  }

  BlockId fallbackId = kPackBlockIdMin;
  for (const auto &idPair : registry.IdToName)
  {
    fallbackId =
        std::max(fallbackId, static_cast<BlockId>(idPair.first + 1));
  }
  for (const std::string &name : missingPackIds)
  {
    while (registry.IdToName.count(fallbackId))
    {
      ++fallbackId;
    }
    if (fallbackId > kPackBlockIdMax)
    {
      const auto warning = tail ? source->BeforeIdWarning(name)
                                : MergeTailAdmission{};
      std::cerr << "BlockMergeRegistry: no pack id available for '" << name
                << "'" << std::endl;
      if (tail)
      {
        source->AfterTail(warning, true);
      }
      continue;
    }
    const auto warning = tail ? source->BeforeIdWarning(name)
                              : MergeTailAdmission{};
    std::cerr << "BlockMergeRegistry: missing stable id for '" << name
              << "', assigned fallback " << fallbackId << std::endl;
    if (tail)
    {
      source->AfterTail(warning, true);
    }
    registerBlock(name, registry.BlocksByName[name], fallbackId);
    ++fallbackId;
  }

  for (auto &pair : registry.BlocksByName)
  {
    if (UBlockMergeRegistry::IsPackOwnedEntry(pair.second) ||
        registry.NameToId.count(pair.first))
    {
      continue;
    }
    const BlockId runtimeId =
        URuntimeBlockOverlay::NextRuntimeBlockId(registry.CubeDescs);
    if (runtimeId == BLOCK_AIR)
    {
      break;
    }
    registerBlock(pair.first, pair.second, runtimeId);
  }
  if (source)
  {
    source->binding_phase = true;
  }
  if (tail)
  {
    const auto finish = source->BeforeTail(MergeTailStep::IdsFinish);
    source->AfterTail(finish, true);
    source->EndIdsOperation();
  }
}

} // namespace cutum
