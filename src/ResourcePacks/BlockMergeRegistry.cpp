#include "Core/UiPump.h"
#include "Core/StallTimer.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include "ResourcePacks/MergeAtlasSourceFrame.h"
#include "Core/Memory/GenerationString.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Textures/TextureBase.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "ResourcePacks/CatalogFingerprint.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <shared_mutex>
#include <type_traits>
#include <unordered_set>

namespace cutum
{

namespace fs = std::filesystem;

namespace
{
BlockId NextRuntimeBlockId(const std::vector<MergedCubeDesc> &descriptors) noexcept
{
  // Runtime descriptors are appended in increasing ID order after the pack IDs.
  const uint32_t next = descriptors.empty() ? kRuntimeBlockIdMin : uint32_t{descriptors.back().Id} + 1;
  if (next > (std::numeric_limits<BlockId>::max)())
    return BLOCK_AIR;
  return std::max(kRuntimeBlockIdMin, static_cast<BlockId>(next));
}

template<class PublishDefinition>
void PublishBlockBinding(const std::string &name, MergedCubeDesc &&descriptor,
                         std::unordered_map<std::string, BlockId> &names,
                         std::unordered_map<BlockId, std::string> &ids,
                         std::vector<MergedCubeDesc> &descriptors,
                         PublishDefinition publishDefinition)
{
  // The caller holds the catalog lock and supplies an unused name and ID.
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
      descriptors.pop_back();
    ids.erase(id);
    names.erase(name);
    throw;
  }
}
} // namespace

const std::array<std::string_view,18> UBlockMergeRegistry::kTierAWorldgenNames =
    {"bedrock", "stone", "dirt", "grass",    "sand",      "sandstone",
     "gravel",  "snow",  "clay", "ice",      "hellrock",  "water",
     "lava",    "fire",  "wood", "tree_log", "tree_bark", "tree_leaves"};

MutableMergeSourceCertificate UBlockMergeRegistry::InitialMutableSource() noexcept
{
  // Runs as the first member initializer, before the four default hashes.
  // Exact typed fixed requests; the M object/control belongs to its owner.
  MutableMergeSourceCertificate out;StlSourceStorage input;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL==0
  input.Add(sizeof(std::_List_node<decltype(BlocksByName)::value_type,void*>));
  input.Add(sizeof(std::_List_node<decltype(NameToId)::value_type,void*>));
  input.Add(sizeof(std::_List_node<decltype(IdToName)::value_type,void*>));
  input.Add(sizeof(std::_List_node<decltype(RuntimeOverlayRemoved)::value_type,void*>));
  for(int table=0;table<4;++table)input.Buffer(8,2*sizeof(void*));
#endif
  out.retained_payload_upper=input.bytes.requested;
  out.known=MutableMergeRebuildSource::Supported()&&input.bytes.supported&&!input.bytes.overflow;
  out.overflow=input.bytes.overflow;out.kind=MutableMergeSourceCertificate::Kind::Initial;return out;
}
UBlockMergeRegistry::UBlockMergeRegistry():MutableSource(InitialMutableSource()) {}

void UBlockMergeRegistry::SetPrimaryPackIds(const std::vector<std::string> &ids)
{
  std::unique_lock lock(CatalogMutex);const auto entry=MutableSource;
  MutableMergeRebuildSource source(*this); // invalidates before assignment
  const auto next=source.TextVectorCopy(&PrimaryPackIds,ids);
  size_t whole=entry.retained_payload_upper;source.Replace(whole,entry.primary_payload_upper,next);
  PrimaryPackIds=ids;
  if(entry.known&&!entry.overflow&&source.math.supported&&!source.math.overflow&&entry.generation!=UINT64_MAX){
    MutableSource=entry;MutableSource.primary_payload_upper=next;MutableSource.retained_payload_upper=whole;
    MutableSource.generation=entry.generation+1;MutableSource.kind=MutableMergeSourceCertificate::Kind::Primary;}
}
void UBlockMergeRegistry::SetWorldgenOwnerPackId(const std::string &id)
{
  std::unique_lock lock(CatalogMutex);const auto entry=MutableSource;
  MutableMergeRebuildSource source(*this);
  const auto next=source.TextCopy(&WorldgenOwnerPackId,id);
  size_t whole=entry.retained_payload_upper;source.Replace(whole,entry.worldgen_payload_upper,next);
  WorldgenOwnerPackId=id;
  if(entry.known&&!entry.overflow&&source.math.supported&&!source.math.overflow&&entry.generation!=UINT64_MAX){
    MutableSource=entry;MutableSource.worldgen_payload_upper=next;MutableSource.retained_payload_upper=whole;
    MutableSource.generation=entry.generation+1;MutableSource.kind=MutableMergeSourceCertificate::Kind::Worldgen;}
}

void UBlockMergeRegistry::Rebuild(
    const std::vector<ResourcePackManifest> &packs,
    std::shared_ptr<UPlaceholderTextureCache> placeholder,
    int placeholderTileSize,const MergePendingSourceObserver *pendingObserver,
    MergeRebuildOperationReceipt *operationSource,const MergeManifestObserver *operationObserver,
    const MergeOperationPhaseObserver *phaseObserver,const MergeAtlasObserver *atlasObserver,const MergeTailObserver *tailObserver)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Merge);
  std::unique_lock lock(CatalogMutex);
  if(operationSource)*operationSource={};
  MutableMergeRebuildSource source(*this);
  source.SetPhaseObserver(phaseObserver);
  source.BeginWholeOperation(); // Actual full-operation entry declaration.
  source.SetAtlasObserver(atlasObserver);
  source.SetTailObserver(tailObserver);
  source.BeginAtlasOperation(placeholder); // Actual atlas/cache entry declaration.
  source.BeginManifestOperation(packs,operationSource); // Actual entry/input feed before owned assignment.
  source.BeforePacks(packs); // declared before copy/retained-capacity growth
  BlockFileSource={}; // Fresh phase; no previous tag/history multiplication.
  OverrideFileSource={};
  TierAMissingLogged.fill(false);
  const auto activeAdmission=source.BeforeManifestPhase(MergeManifestPhase::ActiveAssignment);
  if(operationObserver&&operationObserver->before)operationObserver->before(operationObserver->context,activeAdmission);
  try {ActivePacks=packs;}
  catch(...) {
    if(operationObserver&&operationObserver->after)operationObserver->after(operationObserver->context,activeAdmission,false);
    throw;
  }
  source.CommitManifestPhase(activeAdmission);
  if(operationObserver&&operationObserver->after)operationObserver->after(operationObserver->context,activeAdmission,true);
  PlaceholderCache = std::move(placeholder);
  source.AfterPlaceholderSwap();
  PlaceholderTileSize = placeholderTileSize;
  BlocksByName.clear();
  NameToId.clear();
  LongestBoundNameBytes = 0;
  IdToName.clear();
  CubeDescs.clear();

  // Pinned single-thread sort moves manifest-owned buffers without allocating.
  static_assert(std::is_nothrow_move_constructible_v<ResourcePackManifest>);
  static_assert(std::is_nothrow_move_assignable_v<ResourcePackManifest>);
  auto sorted=[&] {
    const auto admission=source.BeforeManifestPhase(MergeManifestPhase::SortedCopy);
    if(operationObserver&&operationObserver->before)operationObserver->before(operationObserver->context,admission);
    try {
      std::vector<ResourcePackManifest> value(packs);
      source.CommitManifestPhase(admission);
      if(operationObserver&&operationObserver->after)operationObserver->after(operationObserver->context,admission,true);
      return value;
    } catch(...) {
      if(operationObserver&&operationObserver->after)operationObserver->after(operationObserver->context,admission,false);
      throw;
    }
  }();
  std::sort(sorted.begin(), sorted.end(),
            [](const ResourcePackManifest &a, const ResourcePackManifest &b)
            { return a.EffectivePriority < b.EffectivePriority; });

  source.BeginLoadPending(sorted.size()); // Actual loader/pending operation declaration.
  source.BeginRowDefinitionsOverrides(); // Actual ordered IIb operation declaration.
  UBlockingWorkPump::Pump("Merging block catalog", 0.0f);
  MergeBlockCatalog(sorted,&source,pendingObserver);
  BlockFileSource.complete=true; // Only this leaf phase, not whole Rebuild.
  StallStageMark("merge.MergeBlockCatalog");
  UBlockingWorkPump::Pump("Resolving block definitions", 0.25f);
  ResolveBlockDefinitions(sorted,&source);
  StallStageMark("merge.ResolveBlockDefinitions");
  UBlockingWorkPump::Pump("Applying texture overrides", 0.5f);
  ApplyTextureOverrides(sorted,&source,pendingObserver?pendingObserver->override_apply:nullptr);
  OverrideFileSource.complete=true; // Separate operation input receipt. Full retained source commits last.
  StallStageMark("merge.ApplyTextureOverrides");
  UBlockingWorkPump::Pump("Resolving texture atlas", 0.75f);
  ResolveTextureAtlas(sorted,&source);
  StallStageMark("merge.ResolveTextureAtlas");

  source.BeginRuntimeIdsOperation(); // Actual runtime/IDs producer declaration.
  const auto runtimeBegin=source.BeforeTail(MergeTailStep::RuntimeBegin);
  source.AfterTail(runtimeBegin,true);
  for (const auto &rt : RuntimeOverlay)
  {
    source.VisitRuntimeOverlay();
    if (BlocksByName.find(rt.first.Name) != BlocksByName.end())
    {
      continue;
    }
    const auto admission=source.BeforeRuntimeRow(rt.first,rt.second);
    try {
      MergedEntry entry;
      entry.Definition=rt.first;entry.Stems=rt.second;entry.OwnerPackId="runtime";
      source.BeforeRow(rt.first.Name,entry);BlocksByName[rt.first.Name]=entry;
    }catch(...){source.AfterTail(admission,false);throw;}
    source.AfterTail(admission,true);
  }
  source.EndRuntimeOverlay();
  if (!RuntimeOverlay.empty())
  {
    ResolveTextureAtlas(sorted,&source);
  }

  AssignRuntimeIds(&source);
  source.RetireIdTemporaries();
  RuntimeOverlayDirty = false;
  source.Commit();
  source.CompleteWholeOperation(); // Only after every temporary phase and final commit.
}

BlockMergeInputFamilySnapshot UBlockMergeRegistry::GetInputFamilySourceSnapshot() const
{
  std::shared_lock lock(CatalogMutex);
  return {MutableSource,PlaceholderCache?PlaceholderCache->GetRetainedSourceSnapshot():PlaceholderRetainedSourceSnapshot{},
    reinterpret_cast<uintptr_t>(PlaceholderCache.get())};
}

BlockMergeSourceLayout UBlockMergeRegistry::SourceLayout() noexcept
{
  BlockMergeSourceLayout out;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  out.supported=true;out.pending=sizeof(PendingBlock);out.block=sizeof(ResourcePackBlock);
  out.merged_node=sizeof(std::_List_node<decltype(BlocksByName)::value_type,void*>);
  out.name_node=sizeof(std::_List_node<decltype(NameToId)::value_type,void*>);
  out.id_node=sizeof(std::_List_node<decltype(IdToName)::value_type,void*>);
  out.memo_node=sizeof(std::_List_node<std::pair<const std::string,bool>,void*>);
  out.owner_node=sizeof(std::_List_node<std::pair<const std::string,const ResourcePackManifest*>,void*>);
  out.descriptor=sizeof(MergedCubeDesc);
#endif
  return out;
}

void UBlockMergeRegistry::MergeBlockCatalog(
    const std::vector<ResourcePackManifest> &sorted,MutableMergeRebuildSource *source,
    const MergePendingSourceObserver *pendingObserver)
{
  // sorted is immutable and outlives every pending row in this call.
  std::vector<PendingBlock> pending;

  MergePendingBlockSource pendingSource;
  for (const auto &pack : sorted)
  {
    ResourceBlockLoadedRowsSource loadedSource;
    MutableMergeRebuildSource::LoadBridge bridge;
    if(source)bridge=source->BeginLoader(pendingSource.Live(pending));
    const auto consumer=bridge.Consumer();
    auto blocks=UResourcePack::LoadBlocks(pack,&BlockFileSource,nullptr,&loadedSource,source?&consumer:nullptr);
    pendingSource.BeginPack(blocks,loadedSource);
    for (auto &block : blocks)
    {
      const auto append=pendingSource.Before(pending,block,pack);
      const auto whole=source?source->BeforeParentOperation(append):MergeOperationPhaseAdmission{};
      if (pendingObserver && pendingObserver->before)
        pendingObserver->before(pendingObserver->context,append);
      try
      {
        PendingBlock pb;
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
        if(source)source->CompleteParentOperation(whole,false);
        if (pendingObserver && pendingObserver->after)
          pendingObserver->after(pendingObserver->context,append,false,pending.size(),pending.capacity(),pending.data());
        throw;
      }
      pendingSource.Commit(pending,append);
      if(source)source->CompleteParentOperation(whole,true);
      if (pendingObserver && pendingObserver->after)
        pendingObserver->after(pendingObserver->context,append,true,pending.size(),pending.capacity(),pending.data());
    }
    pendingSource.EndPack();
  }

  if (source)
  {
    const auto complete=pendingSource.Complete(pending.size());
    source->CheckBlocks(complete);
    source->EndLoadPending(complete);
    source->BeginPendingMap(pendingSource.Live(pending));
  }
  const auto *mapObserver=pendingObserver?pendingObserver->map:nullptr;
  size_t admitted=0;
  const auto publish=[&](const PendingBlock &pb,[[maybe_unused]] const MergedEntry *old) {
    const auto row=source?source->BeforeMapRow(pb,old):MergePendingMapAdmission{};
    const auto whole=source?source->BeforeMapOperation(row):MergeOperationPhaseAdmission{};
    if (mapObserver&&mapObserver->before)
      mapObserver->before(mapObserver->context,row);
    try
    {
      MergedEntry entry;
      entry.Definition = pb.Block.Definition;
      entry.Definition.Name = pb.RegistryName;
      entry.Stems = pb.Block.TextureStems;
      entry.OwnerPackId = pb.Pack->Id;
      entry.IsQualifiedDuplicate = pb.RegistryName != pb.LocalName;
      if(source)source->BeforeRow(pb.RegistryName,entry);
      BlocksByName[pb.RegistryName] = entry;
    }
    catch (...)
    {
      if(source)source->AfterII(whole,false);
      if (mapObserver&&mapObserver->after)
        mapObserver->after(mapObserver->context,row,false,BlocksByName.size(),BlocksByName.bucket_count());
      throw;
    }
    ++admitted;
    if (source)
      source->CommitMapRow(row);
    if(source)source->AfterII(whole,true);
    if (mapObserver&&mapObserver->after)
      mapObserver->after(mapObserver->context,row,true,BlocksByName.size(),BlocksByName.bucket_count());
  };
  for (const auto &pb : pending)
  {
    const auto existing = BlocksByName.find(pb.RegistryName);
    if (existing != BlocksByName.end() && !pb.Pack->Id.empty() &&
        existing->second.OwnerPackId == pb.Pack->Id &&
        pb.RegistryName == pb.LocalName)
    {
      continue;
    }
    if (existing != BlocksByName.end())
    {
      if (pb.Pack->MergeMode == PackMergeMode::SkipExisting)
      {
        continue;
      }
      if (pb.Pack->MergeMode == PackMergeMode::Override)
      {
        publish(pb,&existing->second);
        continue;
      }
      if (pb.Pack->MergeMode == PackMergeMode::Duplicate)
      {
        if (BlocksByName.find(pb.RegistryName) != BlocksByName.end())
        {
          continue;
        }
      }
    }
    if (BlocksByName.find(pb.RegistryName) != BlocksByName.end())
    {
      continue;
    }
    publish(pb,nullptr);
  }
  if (source)
    source->EndPendingMap(admitted);
}

void UBlockMergeRegistry::ResolveBlockDefinitions(
    const std::vector<ResourcePackManifest> & /*sorted*/,MutableMergeRebuildSource *source)
{
  for (auto &pair : BlocksByName)
  {
    const auto admission=source?source->BeforeDefinitionOperation(pair.second,pair.first):MergeOperationPhaseAdmission{};
    try {if(source)source->AssignName(pair.second,pair.first);else pair.second.Definition.Name=pair.first;}
    catch(...) {if(source)source->AfterII(admission,false);throw;}
    if(source)source->AfterII(admission,true);
  }
  if(source){source->definition_phase=true;source->EndDefinitionOperation();}
}

void UBlockMergeRegistry::ApplyTextureOverrides(
    const std::vector<ResourcePackManifest> &sorted,MutableMergeRebuildSource *source,
    const MergeOverrideApplyObserver *observer)
{
  size_t applied=0;
  for (const auto &pack : sorted)
  {
    const auto before=OverrideFileSource;
    MutableMergeRebuildSource::OverrideLoadBridge bridge;
    if(source)bridge=source->BeginOverrideLoader();
    const auto consumer=bridge.Consumer();
    const auto overrides=UResourcePack::LoadTextureOverrideMap(pack,&OverrideFileSource,nullptr,source?&consumer:nullptr);
    const auto map=ReadMergeOverrideMapSource(before,OverrideFileSource,overrides.empty());
    if (source)
    {
      source->CheckOverrides();
      source->ObserveOverrideMap(map);
    }
    for (const auto &[blockName,faceOverrides] : overrides)
    {
      // Exact borrowed key, including any authored namespace. No string
      // qualification or temporary name is constructed by this lookup.
      auto it=BlocksByName.find(blockName);
      if (it==BlocksByName.end())
        continue;
      for (const auto &ov : faceOverrides)
      {
        for (int face : ov.Faces)
        {
          if (face<0 || face>=6)
            continue;
          const auto index=static_cast<size_t>(face);
          const auto admission=source?source->BeforeOverrideFace(map,it->second,index,blockName,ov.Stem):MergeOverrideApplyAdmission{};
          const auto whole=source?source->BeforeOverrideFaceOperation(admission):MergeOperationPhaseAdmission{};
          if (observer&&observer->before)
            observer->before(observer->context,admission);
          try
          {
            if (source)
              source->AssignStem(it->second,index,ov.Stem);
            else
              it->second.Stems[index]=ov.Stem;
          }
          catch (...)
          {
            if(source)source->AfterII(whole,false);
            if (observer&&observer->after)
              observer->after(observer->context,admission,false,it->second.Stems[index]);
            throw;
          }
          ++applied;
          if (source)
            source->CommitOverrideFace(admission);
          if(source)source->AfterII(whole,true);
          if (observer&&observer->after)
            observer->after(observer->context,admission,true,it->second.Stems[index]);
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

std::string
UBlockMergeRegistry::ResolveStemInPack(const std::string &stem,
                                       const ResourcePackManifest &pack,
                                       std::unordered_map<std::string,bool> &memo,MergeAtlasSourceFrame *atlas) const
{
  std::optional<MergeAtlasSourceFrame::LookupScope> lookup;
  if(atlas)lookup.emplace(*atlas);
  const auto returned=[&](const std::string &text){
    if(atlas)atlas->BeforeReturn(text.size());std::string result(text);if(atlas)atlas->Returned(result);return result;};
  if (stem.empty())
  {
    return returned(stem);
  }
  if (stem.find('/') != std::string::npos)
  {
    return returned(stem);
  }
  const auto joinedLength=[](const std::string &a,const std::string &b){const auto max=std::string{}.max_size();
    if(a.size()>=max||b.size()>max-a.size()-1)throw std::length_error("atlas lookup text length overflow");return a.size()+1+b.size();};
  const auto joined=[&](char separator){std::string value;value.reserve(joinedLength(pack.Id,stem));value.append(pack.Id).append(1,separator).append(stem);return value;};
  if(atlas)atlas->BeforeKey(joinedLength(pack.Id,stem));
  const std::string key=joined('\n');
  if(atlas)atlas->Key(key);
  auto hit = memo.find(key);
  if(hit==memo.end())
  {
    if(atlas)atlas->BeforeFile(pack,stem);
    const bool present=fs::exists(UResourcePack::TexturePath(pack,stem));
    if(atlas)atlas->After(true);
    if(atlas)atlas->BeforeMemo(memo,key);
    const auto inserted=memo.emplace(key,present);hit=inserted.first;
    if(atlas)atlas->MemoInserted(memo,key,inserted.second);
  }
  const bool exists=hit->second;
  if (exists)
  {
    if(atlas)atlas->BeforeReturn(joinedLength(pack.Id,stem));
    auto result=joined('/');if(atlas)atlas->Returned(result);return result;
  }
  return returned(std::string{});
}

void UBlockMergeRegistry::ResolveTextureAtlas(
    const std::vector<ResourcePackManifest> &sorted,MutableMergeRebuildSource *source)
{
  MergeAtlasSourceFrame atlas(source);
  atlas.BeforeContainers();
  // Borrow only during this call; persistent entries keep owned IDs/stems.
  std::unordered_map<std::string, const ResourcePackManifest *> packById;
  std::unordered_map<std::string, bool> stem_exists;
  atlas.Containers(packById,stem_exists);
  for (const auto &pack : sorted)
  {
    const bool fresh=atlas.BeforeOwner(packById,pack.Id);
    packById[pack.Id] = &pack;
    atlas.Owner(packById,pack.Id,fresh);
  }

  size_t processed = 0;
  for (auto &pair : BlocksByName)
  {
    if ((++processed & 63u) == 0)
    {
      UBlockingWorkPump::Pump("Resolving block textures",
                              static_cast<float>(processed) /
                                  static_cast<float>(BlocksByName.size()));
    }
    const auto packIt = packById.find(pair.second.OwnerPackId);
    if (packIt == packById.end())
    {
      continue;
    }
    const ResourcePackManifest &ownerPack = *packIt->second;
    for (int face = 0; face < 6; ++face)
    {
      MergeAtlasSourceFrame::FaceScope faceSource(atlas,static_cast<size_t>(face));
      atlas.BeforeRaw(pair.second.Stems[static_cast<size_t>(face)]);
      const std::string rawStem = pair.second.Stems[static_cast<size_t>(face)];
      atlas.Raw(rawStem);
      std::string resolved = ResolveStemInPack(rawStem, ownerPack,stem_exists,&atlas);
      if (resolved.empty())
      {
        for (const auto &pack : sorted)
        {
          if (pack.Id == ownerPack.Id)
          {
            continue;
          }
          resolved = ResolveStemInPack(rawStem, pack,stem_exists,&atlas);
          if (!resolved.empty())
          {
            break;
          }
        }
      }
      if (!resolved.empty())
      {
        atlas.BeforeAssign(pair.second,static_cast<size_t>(face),resolved);
        if(source)source->AssignStem(pair.second,static_cast<size_t>(face),resolved);
        else pair.second.Stems[static_cast<size_t>(face)] = resolved;
        atlas.After(true);
      }
      else if (PlaceholderCache)
      {
        if (!pair.second.PlaceholderWarned[static_cast<size_t>(face)])
        {
          atlas.BeforeWarning(pair.first,pair.second.OwnerPackId,rawStem);
          std::cerr << "BlockMergeRegistry: placeholder texture stem for '"
                    << pair.first << "' face " << face
                    << " (owner=" << pair.second.OwnerPackId
                    << ", stem=" << rawStem << ")" << std::endl;
          pair.second.PlaceholderWarned[static_cast<size_t>(face)]=true;
          atlas.After(true);
        }
        const auto consumer=atlas.Consumer();
        auto replacement=PlaceholderCache->GetOrCreateStem(pair.first,face,PlaceholderTileSize,atlas.source?&consumer:nullptr);
        atlas.BeforeAssign(pair.second,static_cast<size_t>(face),replacement,true);
        if(source)source->AssignStemMove(pair.second,static_cast<size_t>(face),std::move(replacement));
        else pair.second.Stems[static_cast<size_t>(face)]=std::move(replacement);
        atlas.After(true);
      }
    }
  }
  if(source)source->atlas_phase=true;
  atlas.Finish();
}

void UBlockMergeRegistry::AssignRuntimeIds(MutableMergeRebuildSource *source)
{
  const bool tail=source&&source->TailActive();
  const auto clear=tail?source->BeforeTail(MergeTailStep::IdsClear):MergeTailAdmission{};
  if(source)source->BeforeClearBindings();
  NameToId.clear();
  LongestBoundNameBytes = 0;
  IdToName.clear();
  CubeDescs.clear();
  if(tail)source->AfterTail(clear,true);

  const auto registerBlock = [this,source,tail](const std::string &name, MergedEntry &entry,
                                    BlockId id) -> bool
  {
    if (IdToName.count(id))
    {
      const auto warning=tail?source->BeforeIdWarning(name):MergeTailAdmission{};
      std::cerr << "BlockMergeRegistry: duplicate block id " << id << " for '"
                << name << "' and '" << IdToName.at(id) << "'" << std::endl;
      if(tail)source->AfterTail(warning,true);
      return false;
    }
    MergedCubeDesc desc;
    const auto copy=tail?source->BeforeDescriptorCopy(name,entry):MergeTailAdmission{};
    try {desc.Name=name;desc.Id=id;desc.Stems=entry.Stems;desc.AnimFrames=std::max(1,entry.Definition.Animation.FrameCount);}
    catch(...){if(tail)source->AfterTail(copy,false);throw;}
    if(tail){source->DescriptorCopied(desc);source->AfterTail(copy,true);}
    const auto publish=tail?source->BeforeIdBinding(name,id):MergeTailAdmission{};
    if(source)source->BeforeBinding(name,desc);
    try {PublishBlockBinding(name,std::move(desc),NameToId,IdToName,CubeDescs,[&]{entry.Definition.Id=id;});}
    catch(...){if(tail){source->AfterTail(publish,false);source->DescriptorRetired();}throw;}
    if(tail){source->AfterTail(publish,true);source->DescriptorRetired();}
    LongestBoundNameBytes = std::max(LongestBoundNameBytes, name.size());
    return true;
  };

  for (auto &pair : BlocksByName)
  {
    if (!IsPackOwnedEntry(pair.second))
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
  for (const auto &pair : BlocksByName)
  {
    if (!IsPackOwnedEntry(pair.second))
    {
      continue;
    }
    if (NameToId.count(pair.first))
    {
      continue;
    }
    const auto append=tail?source->BeforeMissingAppend(missingPackIds,pair.first):MergeTailAdmission{};
    try {missingPackIds.push_back(pair.first);}
    catch(...){if(tail)source->AfterTail(append,false);throw;}
    if(tail){source->MissingAppended(missingPackIds);source->AfterTail(append,true);}
  }
  const auto sort=tail?source->BeforeTail(MergeTailStep::MissingSort):MergeTailAdmission{};
  std::sort(missingPackIds.begin(), missingPackIds.end());
  if(tail)source->AfterTail(sort,true);

  BlockId fallbackId = kPackBlockIdMin;
  for (const auto &idPair : IdToName)
  {
    fallbackId = std::max(fallbackId, static_cast<BlockId>(idPair.first + 1));
  }
  for (const std::string &name : missingPackIds)
  {
    while (IdToName.count(fallbackId))
    {
      ++fallbackId;
    }
    if (fallbackId > kPackBlockIdMax)
    {
      const auto warning=tail?source->BeforeIdWarning(name):MergeTailAdmission{};
      std::cerr << "BlockMergeRegistry: no pack id available for '" << name
                << "'" << std::endl;
      if(tail)source->AfterTail(warning,true);
      continue;
    }
    const auto warning=tail?source->BeforeIdWarning(name):MergeTailAdmission{};
    std::cerr << "BlockMergeRegistry: missing stable id for '" << name
              << "', assigned fallback " << fallbackId << std::endl;
    if(tail)source->AfterTail(warning,true);
    registerBlock(name, BlocksByName[name], fallbackId);
    ++fallbackId;
  }

  for (auto &pair : BlocksByName)
  {
    if (IsPackOwnedEntry(pair.second) || NameToId.count(pair.first))
    {
      continue;
    }
    const BlockId runtimeId = NextRuntimeBlockId(CubeDescs);
    if (runtimeId == BLOCK_AIR)
      break;
    registerBlock(pair.first, pair.second, runtimeId);
  }
  if(source)source->binding_phase=true;
  if(tail){const auto finish=source->BeforeTail(MergeTailStep::IdsFinish);source->AfterTail(finish,true);source->EndIdsOperation();}
}

bool UBlockMergeRegistry::IsPackOwnedEntry(const MergedEntry &entry)
{
  return entry.OwnerPackId != "runtime" && entry.OwnerPackId != "synthetic";
}

std::string UBlockMergeRegistry::ComputeCatalogFingerprint() const
{
  std::shared_lock lock(CatalogMutex);
  const std::string payload=BuildCatalogFingerprintPayload(ActivePacks,NameToId);
  return std::to_string(std::hash<std::string>{}(payload));
}

BlockId UBlockMergeRegistry::CreateSyntheticBlock(const std::string &name)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Overlay);
  if (name.empty() || IsReservedBlockName(name))
  {
    return BLOCK_AIR;
  }
  const auto separator = name.find(kQualifiedBlockSeparator);
  const auto local = std::string_view(name).substr(separator == std::string::npos ? 0 : separator + 2);
  // Generation callers retain name admission before a catalog mutation.
  // Ordinary disk readers can examine the borrowed suffix directly.
  std::optional<UGenerationString> generation_name;
  if (ActiveBufferBudget.budget)
    generation_name.emplace(std::initializer_list<std::string_view>{local});
  const auto tier = std::find(kTierAWorldgenNames.begin(), kTierAWorldgenNames.end(), local);
  if (tier != kTierAWorldgenNames.end())
  {
    const auto index=static_cast<size_t>(tier-kTierAWorldgenNames.begin());
    if (!TierAMissingLogged[index])
    {
      TierAMissingLogged[index]=true;
      std::cerr << "BlockMergeRegistry: CRITICAL missing Tier A block '" << name
                << "'" << std::endl;
    }
    return BLOCK_AIR;
  }

  const BlockId nextId = NextRuntimeBlockId(CubeDescs);
  if (nextId == BLOCK_AIR)
    return BLOCK_AIR;

  MutableMergeRebuildSource source(*this,MutableMergeRebuildSource::Purpose::Mutation,MutableMergeSourceCertificate::Kind::Synthetic);
  MergedEntry entry;
  entry.Definition.Name = name;
  entry.Definition.Id = nextId;
  entry.Definition.Physics = BlockPhysicsProfile::Solid();
  entry.Definition.Types = {"unknown"};
  entry.OwnerPackId = "synthetic";
  for (int face = 0; face < 6; ++face)
  {
    if (PlaceholderCache)
    {
      entry.Stems[static_cast<size_t>(face)] =
          PlaceholderCache->GetOrCreateStem(name, face, PlaceholderTileSize);
    }
  }
  MergedCubeDesc desc;
  desc.Name = name;
  desc.Id = nextId;
  desc.Stems = entry.Stems;
  desc.AnimFrames = std::max(1, entry.Definition.Animation.FrameCount);

  // Publish the definition after its index and descriptor backing is ready.
  static_assert(std::is_nothrow_move_assignable_v<MergedEntry>);
  source.BeforeRowMove(name,entry);source.BeforeBinding(name,desc);
  PublishBlockBinding(name, std::move(desc), NameToId, IdToName, CubeDescs,
                      [&] { BlocksByName.insert_or_assign(name, std::move(entry)); });
  LongestBoundNameBytes = std::max(LongestBoundNameBytes, name.size());
  source.Commit();
  return nextId;
}

std::optional<BlockId> UBlockMergeRegistry::FindBoundBlockName(const std::string &name) const
{
  constexpr std::string_view separator(kQualifiedBlockSeparator);
  const auto delimiter = name.find(separator);
  const auto owner_bytes = WorldgenOwnerPackId.size();
  const bool generation = bool(ActiveBufferBudget.budget);
  const bool qualification_can_match = owner_bytes <= LongestBoundNameBytes &&
      separator.size() <= LongestBoundNameBytes - owner_bytes &&
      name.size() <= LongestBoundNameBytes - owner_bytes - separator.size();
  if (delimiter == std::string::npos && owner_bytes && (generation || qualification_can_match))
  {
    const UGenerationString qualified({WorldgenOwnerPackId, separator, name});
    const auto qualifiedIt = NameToId.find(qualified.Get());
    if (qualifiedIt != NameToId.end())
    {
      return qualifiedIt->second;
    }
  }
  const auto it = NameToId.find(name);
  if (it != NameToId.end())
  {
    return it->second;
  }
  if (delimiter != std::string::npos)
  {
    const auto suffix = std::string_view(name).substr(delimiter + separator.size());
    if (generation || suffix.size() <= LongestBoundNameBytes)
    {
      const UGenerationString local({suffix});
      const auto localIt = NameToId.find(local.Get());
      if (localIt != NameToId.end())
        return localIt->second;
    }
  }
  return std::nullopt;
}

BlockId UBlockMergeRegistry::LookupBlockName(const std::string &name) const
{
  if (name.empty())
    return BLOCK_AIR;
  std::shared_lock lock(CatalogMutex);
  return FindBoundBlockName(name).value_or(BLOCK_AIR);
}

BlockId UBlockMergeRegistry::ResolveBlockName(const std::string &name)
{
  std::unique_lock lock(CatalogMutex);
  if (name.empty())
  {
    return BLOCK_AIR;
  }
  if (const auto bound = FindBoundBlockName(name))
    return *bound;
  return CreateSyntheticBlock(name);
}

BlockId UBlockMergeRegistry::ResolveName(const std::string &name)
{
  return ResolveBlockName(name);
}

BlockId UBlockMergeRegistry::RegisterRuntimeBlock(
    const BlockDefinition &def, const std::array<std::string, 6> &stems)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(CatalogMutex);
  if (def.Name.empty() || IsReservedBlockName(def.Name))
  {
    return BLOCK_AIR;
  }
  MutableMergeRebuildSource source(*this,MutableMergeRebuildSource::Purpose::Mutation,MutableMergeSourceCertificate::Kind::RuntimeRegister);
  RuntimeOverlay.erase(std::remove_if(RuntimeOverlay.begin(),
                                      RuntimeOverlay.end(), [&](const auto &p)
                                      { const bool remove=p.first.Name==def.Name;if(remove)source.BeforeOverlayErase(p);return remove; }),
                       RuntimeOverlay.end());
  source.BeforeOverlayAppend(def,stems);
  RuntimeOverlay.push_back({def, stems});
  source.BeforeRemovedErase(def.Name);
  RuntimeOverlayRemoved.erase(def.Name);
  RuntimeOverlayDirty = true;
  source.Commit();
  if (NameToId.count(def.Name))
  {
    return NameToId.at(def.Name);
  }
  return BLOCK_AIR;
}

RuntimeOverlayFlushResult UBlockMergeRegistry::FlushRuntimeOverlay()
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(CatalogMutex);
  RuntimeOverlayFlushResult result;
  if (!RuntimeOverlayDirty)
  {
    return result;
  }
  MutableMergeRebuildSource source(*this,MutableMergeRebuildSource::Purpose::Mutation,MutableMergeSourceCertificate::Kind::RuntimeFlush);
  if (!PlaceholderCache)
  {
    RuntimeOverlayDirty = false;
    source.BeforeRemovedClear();RuntimeOverlayRemoved.clear();
    source.Commit();return result;
  }

  for (const std::string &name : RuntimeOverlayRemoved)
  {
    const auto idIt = NameToId.find(name);
    if (idIt != NameToId.end())
    {
      result.RemovedBlockIds.push_back(idIt->second);
    }
  }

  std::vector<ResourcePackManifest> sorted = ActivePacks;
  std::sort(sorted.begin(), sorted.end(),
            [](const ResourcePackManifest &a, const ResourcePackManifest &b)
            { return a.EffectivePriority < b.EffectivePriority; });

  for (const auto &rt : RuntimeOverlay)
  {
    MergedEntry entry;
    entry.Definition = rt.first;
    entry.Stems = rt.second;
    entry.OwnerPackId = "runtime";
    source.BeforeRow(rt.first.Name,entry);
    BlocksByName[rt.first.Name] = entry;
  }
  if (!RuntimeOverlay.empty())
  {
    ResolveTextureAtlas(sorted,&source);
  }
  AssignRuntimeIds(&source);

  for (const auto &rt : RuntimeOverlay)
  {
    const auto idIt = NameToId.find(rt.first.Name);
    if (idIt == NameToId.end())
    {
      continue;
    }
    for (const MergedCubeDesc &desc : CubeDescs)
    {
      if (desc.Id == idIt->second)
      {
        result.PatchedDescriptors.push_back(desc);
        break;
      }
    }
  }

  RuntimeOverlayDirty = false;
  source.BeforeRemovedClear();RuntimeOverlayRemoved.clear();
  source.Commit();return result;
}

BlockEmissionPublication UBlockMergeRegistry::UpdateCommittedRuntimeEmission(
    UBlockDefinitionStorage &storage, BlockId id, int emission)
{
  BlockEmissionPublication refused;
  refused.Id = id;
  refused.Emission = emission;
  std::unique_lock lock(CatalogMutex);
  if (RuntimeOverlayDirty || id == BLOCK_AIR || emission < 0 || emission > 15)
    return refused;
  const auto name = IdToName.find(id);
  if (name == IdToName.end())
    return refused;
  const auto merged = BlocksByName.find(name->second);
  if (merged == BlocksByName.end() || merged->second.OwnerPackId != "runtime" ||
      merged->second.Definition.Id != id)
    return refused;
  const auto authored = std::find_if(
      RuntimeOverlay.begin(), RuntimeOverlay.end(),
      [&name](const auto &entry) { return entry.first.Name == name->second; });
  if (authored == RuntimeOverlay.end())
    return refused;

  const auto expected = storage.GetCatalogSnapshot();
  const auto current = expected->ById.find(id);
  const auto previous = authored->first.Lighting.Emission;
  if (current == expected->ById.end() ||
      current->second.Name != name->second ||
      current->second.Lighting.Emission != previous ||
      merged->second.Definition.Lighting.Emission != previous)
  {
    refused.Status = BlockEmissionPublicationStatus::Conflict;
    return refused;
  }
  auto result = storage.TryReplaceEmission(expected, id, emission);
  if (result.Status == BlockEmissionPublicationStatus::Published)
  {
    // The storage clone is the only fallible step. Merge readers remain
    // excluded until both authoring records have the committed scalar.
    merged->second.Definition.Lighting.Emission = emission;
    authored->first.Lighting.Emission = emission;
  }
  return result;
}

void UBlockMergeRegistry::UnregisterRuntimeBlock(const std::string &name)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Overlay);
  std::unique_lock lock(CatalogMutex);
  MutableMergeRebuildSource source(*this,MutableMergeRebuildSource::Purpose::Mutation,MutableMergeSourceCertificate::Kind::RuntimeUnregister);
  RuntimeOverlay.erase(std::remove_if(RuntimeOverlay.begin(),
                                      RuntimeOverlay.end(), [&](const auto &p)
                                      { const bool remove=p.first.Name==name;if(remove)source.BeforeOverlayErase(p);return remove; }),
                       RuntimeOverlay.end());
  source.BeforeRowErase(name);
  BlocksByName.erase(name);
  source.BeforeRemovedInsert(name);
  RuntimeOverlayRemoved.insert(name);
  RuntimeOverlayDirty = true;source.Commit();
}

DefinitionPublicationInput UBlockMergeRegistry::InspectDefinitionPublicationLocked() const
{
  // These inspector visits count source fields without adding heap owners.
  DefinitionPublicationInspector inspector;
  inspector.Map(NameToId);
  for (const auto &entry : BlocksByName)
    inspector.Definition(entry.second.Definition);
  for (const auto &entry : RuntimeOverlay)
    inspector.Definition(entry.first);
  return inspector.Finish();
}

void UBlockMergeRegistry::PopulateBlockDefinitionStorage(
    UBlockDefinitionStorage &out) const
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::Definitions);
  std::shared_lock lock(CatalogMutex);
  std::size_t sourceUpper = 0;
  if constexpr (StlSourceStorage::SupportedProfile())
  {
    // The same lock protects this source inspection and the subsequent copies.
    const auto envelope = BoundDefinitionPublication(InspectDefinitionPublicationLocked());
    if (envelope.supported && !envelope.overflow)
      sourceUpper = envelope.requested_heap_upper;
  }

  std::unordered_map<BlockId, BlockDefinition> byId;
  byId.reserve(NameToId.size());
  for (const auto &pair : BlocksByName)
  {
    const auto indexed = NameToId.find(pair.first);
    if (indexed == NameToId.end())
      continue;
    const BlockId id = indexed->second;
    const auto entry=byId.insert_or_assign(id,pair.second.Definition).first;
    entry->second.Id = id;
  }
  // Keep the existing move/copy construction of the two publication arguments.
  out.PublishReplacement(decltype(byId)(std::move(byId)),
                         decltype(NameToId)(NameToId), sourceUpper);
}

void UBlockMergeRegistry::PopulateTextureBaseStorage(
    UTextureBaseStorage &out) const
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::CpuStorage);
  std::shared_lock lock(CatalogMutex);
  UTextureBaseStorage prepared;
  RegisterTextureSources(prepared);
  out.Swap(prepared);
}

void UBlockMergeRegistry::RegisterTextureSources(UTextureBaseStorage &out) const
{
  for (const auto &pack : ActivePacks)
  {
    UResourcePack::RegisterTextures(pack, out);
  }
  if (PlaceholderCache)
  {
    PlaceholderCache->RegisterAll(out);
  }
}

void UBlockMergeRegistry::RegisterMissingTextureStems(
    UTextureBaseStorage &out,
    const std::vector<MergedCubeDesc> &descriptors) const
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::CpuStorage);
  std::shared_lock lock(CatalogMutex);
  const auto &have=out.GetBaseTextures();
  bool anyMissing=false;
  for (const MergedCubeDesc &desc : descriptors)
  {
    for (const std::string &stem : desc.Stems)
    {
      if (!stem.empty() && !have.count(stem))
      {
        anyMissing=true;
        break;
      }
    }
    if(anyMissing)break;
  }
  if (!anyMissing)
  {
    return;
  }
  UTextureBaseStorage prepared;
  RegisterTextureSources(prepared);
  out.MergePrepared(std::move(prepared));
}

std::unordered_map<std::string, BlockId>
UBlockMergeRegistry::SnapshotNameToId() const
{
  std::shared_lock lock(CatalogMutex);
  return NameToId;
}

bool UBlockMergeRegistry::HasBlock(const std::string &name) const
{
  std::shared_lock lock(CatalogMutex);
  return BlocksByName.find(name) != BlocksByName.end();
}

bool UBlockMergeRegistry::HasBlockId(BlockId id) const
{
  std::shared_lock lock(CatalogMutex);
  return IdToName.find(id) != IdToName.end();
}

} // namespace cutum
