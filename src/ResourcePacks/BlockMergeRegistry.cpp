#include "Core/UiPump.h"
#include "Core/StallTimer.h"
#include "Core/PortableHash.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Memory/GenerationString.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Render/Textures/TextureBase.h"
#include "ResourcePacks/BlockCatalogMerger.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "ResourcePacks/CatalogFingerprint.h"
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include "ResourcePacks/RuntimeBlockOverlay.h"
#include <algorithm>
#include <shared_mutex>
#include <type_traits>

namespace cutum
{

namespace
{

std::unordered_map<std::string, BlockId>
MergeSnapshotNameToId(const UBlockMergeRegistry *merge)
{
  return merge ? merge->SnapshotNameToId()
               : std::unordered_map<std::string, BlockId>{};
}

BlockId MergeLookupBlockName(const UBlockMergeRegistry *merge,
                             const std::string &name)
{
  return merge ? merge->LookupBlockName(name) : BLOCK_AIR;
}

BlockId MergeResolveName(UBlockMergeRegistry *merge, const std::string &name)
{
  return merge ? merge->ResolveName(name) : BLOCK_AIR;
}

const std::string *MergeGetTypeNameById(const UBlockMergeRegistry *merge,
                                        BlockId id)
{
  return merge ? merge->GetTypeNameById(id) : nullptr;
}

bool MergeHasBlockId(const UBlockMergeRegistry *merge, BlockId id)
{
  return merge ? merge->HasBlockId(id) : false;
}

constexpr BlockMergeLookupHooks kMergeLookupHooks{
    &MergeSnapshotNameToId,
    &MergeLookupBlockName,
    &MergeResolveName,
    &MergeGetTypeNameById,
    &MergeHasBlockId,
    &UBlockMergeRegistry::GetCallingThreadNameInputSourceSnapshot,
};

struct BlockMergeLookupHooksRegistrar
{
  BlockMergeLookupHooksRegistrar() noexcept
  {
    UBlockRegistry::RegisterMergeLookupHooks(&kMergeLookupHooks);
  }
};

const BlockMergeLookupHooksRegistrar kAutoRegisterMergeLookupHooks{};

} // namespace

const std::array<std::string_view, 18> UBlockMergeRegistry::kTierAWorldgenNames =
    {"bedrock", "stone", "dirt", "grass",    "sand",      "sandstone",
     "gravel",  "snow",  "clay", "ice",      "hellrock",  "water",
     "lava",    "fire",  "wood", "tree_log", "tree_bark", "tree_leaves"};

MutableMergeSourceCertificate
UBlockMergeRegistry::InitialMutableSource() noexcept
{
  MutableMergeSourceCertificate out;
  StlSourceStorage input;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  input.Add(sizeof(std::_List_node<decltype(BlocksByName)::value_type, void *>));
  input.Add(sizeof(std::_List_node<decltype(NameToId)::value_type, void *>));
  input.Add(sizeof(std::_List_node<decltype(IdToName)::value_type, void *>));
  input.Add(
      sizeof(std::_List_node<decltype(RuntimeOverlayRemoved)::value_type, void *>));
  for (int table = 0; table < 4; ++table)
  {
    input.Buffer(8, 2 * sizeof(void *));
  }
#endif
  out.retained_payload_upper = input.bytes.requested;
  out.known = MutableMergeRebuildSource::Supported() && input.bytes.supported &&
              !input.bytes.overflow;
  out.overflow = input.bytes.overflow;
  out.kind = MutableMergeSourceCertificate::Kind::Initial;
  return out;
}

UBlockMergeRegistry::UBlockMergeRegistry()
    : MutableSource(InitialMutableSource())
{
  UBlockRegistry::RegisterMergeLookupHooks(&kMergeLookupHooks);
}

void UBlockMergeRegistry::SetPrimaryPackIds(const std::vector<std::string> &ids)
{
  std::unique_lock lock(CatalogMutex);
  const auto entry = MutableSource;
  MutableMergeRebuildSource source(*this);
  const auto next = source.TextVectorCopy(&PrimaryPackIds, ids);
  size_t whole = entry.retained_payload_upper;
  source.Replace(whole, entry.primary_payload_upper, next);
  PrimaryPackIds = ids;
  if (entry.known && !entry.overflow && source.math.supported &&
      !source.math.overflow && entry.generation != UINT64_MAX)
  {
    MutableSource = entry;
    MutableSource.primary_payload_upper = next;
    MutableSource.retained_payload_upper = whole;
    MutableSource.generation = entry.generation + 1;
    MutableSource.kind = MutableMergeSourceCertificate::Kind::Primary;
  }
}

void UBlockMergeRegistry::SetWorldgenOwnerPackId(const std::string &id)
{
  std::unique_lock lock(CatalogMutex);
  const auto entry = MutableSource;
  MutableMergeRebuildSource source(*this);
  const auto next = source.TextCopy(&WorldgenOwnerPackId, id);
  size_t whole = entry.retained_payload_upper;
  source.Replace(whole, entry.worldgen_payload_upper, next);
  WorldgenOwnerPackId = id;
  if (entry.known && !entry.overflow && source.math.supported &&
      !source.math.overflow && entry.generation != UINT64_MAX)
  {
    MutableSource = entry;
    MutableSource.worldgen_payload_upper = next;
    MutableSource.retained_payload_upper = whole;
    MutableSource.generation = entry.generation + 1;
    MutableSource.kind = MutableMergeSourceCertificate::Kind::Worldgen;
  }
}

void UBlockMergeRegistry::Rebuild(
    const std::vector<ResourcePackManifest> &packs,
    std::shared_ptr<UPlaceholderTextureCache> placeholder,
    int placeholderTileSize, const MergePendingSourceObserver *pendingObserver,
    MergeRebuildOperationReceipt *operationSource,
    const MergeManifestObserver *operationObserver,
    const MergeOperationPhaseObserver *phaseObserver,
    const MergeAtlasObserver *atlasObserver,
    const MergeTailObserver *tailObserver)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Merge);
  std::unique_lock lock(CatalogMutex);
  if (operationSource)
  {
    *operationSource = {};
  }
  MutableMergeRebuildSource source(*this);
  source.SetPhaseObserver(phaseObserver);
  source.BeginWholeOperation();
  source.SetAtlasObserver(atlasObserver);
  source.SetTailObserver(tailObserver);
  source.BeginAtlasOperation(placeholder);
  source.BeginManifestOperation(packs, operationSource);
  source.BeforePacks(packs);
  BlockFileSource = {};
  OverrideFileSource = {};
  TierAMissingLogged.fill(false);
  const auto activeAdmission =
      source.BeforeManifestPhase(MergeManifestPhase::ActiveAssignment);
  if (operationObserver && operationObserver->before)
  {
    operationObserver->before(operationObserver->context, activeAdmission);
  }
  try
  {
    ActivePacks = packs;
  }
  catch (...)
  {
    if (operationObserver && operationObserver->after)
    {
      operationObserver->after(operationObserver->context, activeAdmission,
                               false);
    }
    throw;
  }
  source.CommitManifestPhase(activeAdmission);
  if (operationObserver && operationObserver->after)
  {
    operationObserver->after(operationObserver->context, activeAdmission, true);
  }
  PlaceholderCache = std::move(placeholder);
  source.AfterPlaceholderSwap();
  PlaceholderTileSize = placeholderTileSize;
  BlocksByName.clear();
  NameToId.clear();
  LongestBoundNameBytes = 0;
  IdToName.clear();
  CubeDescs.clear();

  static_assert(std::is_nothrow_move_constructible_v<ResourcePackManifest>);
  static_assert(std::is_nothrow_move_assignable_v<ResourcePackManifest>);
  auto sorted = [&]
  {
    const auto admission =
        source.BeforeManifestPhase(MergeManifestPhase::SortedCopy);
    if (operationObserver && operationObserver->before)
    {
      operationObserver->before(operationObserver->context, admission);
    }
    try
    {
      std::vector<ResourcePackManifest> value(packs);
      source.CommitManifestPhase(admission);
      if (operationObserver && operationObserver->after)
      {
        operationObserver->after(operationObserver->context, admission, true);
      }
      return value;
    }
    catch (...)
    {
      if (operationObserver && operationObserver->after)
      {
        operationObserver->after(operationObserver->context, admission, false);
      }
      throw;
    }
  }();
  std::sort(sorted.begin(), sorted.end(),
            [](const ResourcePackManifest &a, const ResourcePackManifest &b)
            { return a.EffectivePriority < b.EffectivePriority; });

  source.BeginLoadPending(sorted.size());
  source.BeginRowDefinitionsOverrides();
  UBlockingWorkPump::Pump("Merging block catalog", 0.0f);
  MergeBlockCatalog(sorted, &source, pendingObserver);
  BlockFileSource.complete = true;
  StallStageMark("merge.MergeBlockCatalog");
  UBlockingWorkPump::Pump("Resolving block definitions", 0.25f);
  ResolveBlockDefinitions(sorted, &source);
  StallStageMark("merge.ResolveBlockDefinitions");
  UBlockingWorkPump::Pump("Applying texture overrides", 0.5f);
  ApplyTextureOverrides(sorted, &source,
                        pendingObserver ? pendingObserver->override_apply
                                        : nullptr);
  OverrideFileSource.complete = true;
  StallStageMark("merge.ApplyTextureOverrides");
  UBlockingWorkPump::Pump("Resolving texture atlas", 0.75f);
  ResolveTextureAtlas(sorted, &source);
  StallStageMark("merge.ResolveTextureAtlas");

  URuntimeBlockOverlay::ApplyOverlayEntriesForRebuild(*this, sorted, source);
  AssignRuntimeIds(&source);
  source.RetireIdTemporaries();
  RuntimeOverlayDirty = false;
  source.Commit();
  source.CompleteWholeOperation();
}

BlockMergeInputFamilySnapshot
UBlockMergeRegistry::GetInputFamilySourceSnapshot() const
{
  std::shared_lock lock(CatalogMutex);
  return {MutableSource,
          PlaceholderCache ? PlaceholderCache->GetRetainedSourceSnapshot()
                           : PlaceholderRetainedSourceSnapshot{},
          reinterpret_cast<uintptr_t>(PlaceholderCache.get())};
}

BlockMergeSourceLayout UBlockMergeRegistry::SourceLayout() noexcept
{
  BlockMergeSourceLayout out;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  out.supported = true;
  out.pending = sizeof(PendingBlock);
  out.block = sizeof(ResourcePackBlock);
  out.merged_node =
      sizeof(std::_List_node<decltype(BlocksByName)::value_type, void *>);
  out.name_node =
      sizeof(std::_List_node<decltype(NameToId)::value_type, void *>);
  out.id_node = sizeof(std::_List_node<decltype(IdToName)::value_type, void *>);
  out.memo_node = sizeof(std::_List_node<std::pair<const std::string, bool>, void *>);
  out.owner_node = sizeof(
      std::_List_node<std::pair<const std::string, const ResourcePackManifest *>,
                      void *>);
  out.descriptor = sizeof(MergedCubeDesc);
#endif
  return out;
}

void UBlockMergeRegistry::MergeBlockCatalog(
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source,
    const MergePendingSourceObserver *pendingObserver)
{
  UBlockCatalogMerger::MergeBlockCatalog(*this, sorted, source, pendingObserver);
}

void UBlockMergeRegistry::ResolveBlockDefinitions(
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source)
{
  UBlockCatalogMerger::ResolveBlockDefinitions(*this, sorted, source);
}

void UBlockMergeRegistry::ApplyTextureOverrides(
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source,
    const MergeOverrideApplyObserver *observer)
{
  UBlockCatalogMerger::ApplyTextureOverrides(*this, sorted, source, observer);
}

std::string UBlockMergeRegistry::ResolveStemInPack(
    const std::string &stem, const ResourcePackManifest &pack,
    std::unordered_map<std::string, bool> &memo,
    MergeAtlasSourceFrame *atlas) const
{
  return UBlockCatalogMerger::ResolveStemInPack(*this, stem, pack, memo, atlas);
}

void UBlockMergeRegistry::ResolveTextureAtlas(
    const std::vector<ResourcePackManifest> &sorted,
    MutableMergeRebuildSource *source)
{
  UBlockCatalogMerger::ResolveTextureAtlas(*this, sorted, source);
}

void UBlockMergeRegistry::AssignRuntimeIds(MutableMergeRebuildSource *source)
{
  UBlockCatalogMerger::AssignRuntimeIds(*this, source);
}

bool UBlockMergeRegistry::IsPackOwnedEntry(const MergedEntry &entry)
{
  return entry.OwnerPackId != "runtime" && entry.OwnerPackId != "synthetic";
}

std::string UBlockMergeRegistry::ComputeCatalogFingerprint() const
{
  std::shared_lock lock(CatalogMutex);
  const std::string payload =
      BuildCatalogFingerprintPayload(ActivePacks, NameToId);
  return std::to_string(Fnv1a64(payload));
}

BlockId UBlockMergeRegistry::CreateSyntheticBlock(const std::string &name)
{
  return URuntimeBlockOverlay::CreateSyntheticBlock(*this, name);
}

std::optional<BlockId>
UBlockMergeRegistry::FindBoundBlockName(const std::string &name) const
{
  constexpr std::string_view separator(kQualifiedBlockSeparator);
  const auto delimiter = name.find(separator);
  const auto ownerBytes = WorldgenOwnerPackId.size();
  const bool generation = bool(ActiveBufferBudget.budget);
  const bool qualificationCanMatch =
      ownerBytes <= LongestBoundNameBytes &&
      separator.size() <= LongestBoundNameBytes - ownerBytes &&
      name.size() <= LongestBoundNameBytes - ownerBytes - separator.size();
  if (delimiter == std::string::npos && ownerBytes &&
      (generation || qualificationCanMatch))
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
    const auto suffix =
        std::string_view(name).substr(delimiter + separator.size());
    if (generation || suffix.size() <= LongestBoundNameBytes)
    {
      const UGenerationString local({suffix});
      const auto localIt = NameToId.find(local.Get());
      if (localIt != NameToId.end())
      {
        return localIt->second;
      }
    }
  }
  return std::nullopt;
}

BlockId UBlockMergeRegistry::LookupBlockName(const std::string &name) const
{
  if (name.empty())
  {
    return BLOCK_AIR;
  }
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
  {
    return *bound;
  }
  return CreateSyntheticBlock(name);
}

BlockId UBlockMergeRegistry::ResolveName(const std::string &name)
{
  return ResolveBlockName(name);
}

BlockId UBlockMergeRegistry::RegisterRuntimeBlock(
    const BlockDefinition &def, const std::array<std::string, 6> &stems)
{
  return URuntimeBlockOverlay::RegisterRuntimeBlock(*this, def, stems);
}

RuntimeOverlayFlushResult UBlockMergeRegistry::FlushRuntimeOverlay()
{
  return URuntimeBlockOverlay::FlushRuntimeOverlay(*this);
}

BlockEmissionPublication UBlockMergeRegistry::UpdateCommittedRuntimeEmission(
    UBlockDefinitionStorage &storage, BlockId id, int emission)
{
  return URuntimeBlockOverlay::UpdateCommittedRuntimeEmission(*this, storage,
                                                              id, emission);
}

void UBlockMergeRegistry::UnregisterRuntimeBlock(const std::string &name)
{
  URuntimeBlockOverlay::UnregisterRuntimeBlock(*this, name);
}

DefinitionPublicationInput
UBlockMergeRegistry::InspectDefinitionPublicationLocked() const
{
  DefinitionPublicationInspector inspector;
  inspector.Map(NameToId);
  for (const auto &entry : BlocksByName)
  {
    inspector.Definition(entry.second.Definition);
  }
  for (const auto &entry : RuntimeOverlay)
  {
    inspector.Definition(entry.first);
  }
  return inspector.Finish();
}

void UBlockMergeRegistry::PopulateBlockDefinitionStorage(
    UBlockDefinitionStorage &out) const
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::Definitions);
  std::shared_lock lock(CatalogMutex);
  std::size_t sourceUpper = 0;
  if constexpr (StlSourceStorage::SupportedProfile())
  {
    const auto envelope =
        BoundDefinitionPublication(InspectDefinitionPublicationLocked());
    if (envelope.supported && !envelope.overflow)
    {
      sourceUpper = envelope.requested_heap_upper;
    }
  }

  std::unordered_map<BlockId, BlockDefinition> byId;
  byId.reserve(NameToId.size());
  for (const auto &pair : BlocksByName)
  {
    const auto indexed = NameToId.find(pair.first);
    if (indexed == NameToId.end())
    {
      continue;
    }
    const BlockId id = indexed->second;
    const auto entry = byId.insert_or_assign(id, pair.second.Definition).first;
    entry->second.Id = id;
  }
  out.PublishReplacement(decltype(byId)(std::move(byId)),
                         decltype(NameToId)(NameToId), sourceUpper);
}

void UBlockMergeRegistry::PopulateTextureBaseStorage(
    UTextureBaseStorage &out) const
{
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::CpuStorage);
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
  const CatalogBuildLifetime candidateScope(
      CatalogBuildLifetime::Candidate::CpuStorage);
  std::shared_lock lock(CatalogMutex);
  const auto &have = out.GetBaseTextures();
  bool anyMissing = false;
  for (const MergedCubeDesc &desc : descriptors)
  {
    for (const std::string &stem : desc.Stems)
    {
      if (!stem.empty() && !have.count(stem))
      {
        anyMissing = true;
        break;
      }
    }
    if (anyMissing)
    {
      break;
    }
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
