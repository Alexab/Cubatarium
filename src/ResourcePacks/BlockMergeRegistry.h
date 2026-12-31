#ifndef BLOCKMERGEREGISTRY_H
#define BLOCKMERGEREGISTRY_H

#include "Blocks/BlockDefinition.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/ResourceBlockSource.h"
#include "ResourcePacks/TextureOverrideSource.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "Diagnostics/MemoryAccounting/CatalogNameBuffer.h"
#include <array>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{
struct MergeAtlasSourceFrame;
struct MergeAtlasObserver;
struct MergeTailObserver;

class UBlockDefinitionStorage;
class UTextureBaseStorage;
struct BlockEmissionPublication;
struct DefinitionPublicationInput;

struct MergedCubeDesc
{
  std::string Name;
  BlockId Id{BLOCK_AIR};
  std::array<std::string, 6> Stems{};
  int AnimFrames{1};
};

struct RuntimeOverlayFlushResult
{
  std::vector<MergedCubeDesc> PatchedDescriptors;
  std::vector<BlockId> RemovedBlockIds;
};

// Source-declared live payload only. Parser/operation peaks, object/control
// storage and shared placeholder children are deliberately separate owners.
struct MutableMergeSourceCertificate
{
  size_t retained_payload_upper{},primary_payload_upper{},worldgen_payload_upper{};
  uint64_t generation{};
  enum class Kind : uint8_t { Initial, Primary, Worldgen, Rebuild, Unfed, RuntimeRegister, Synthetic, RuntimeFlush, RuntimeUnregister } kind{Kind::Unfed};
  bool known{},overflow{};
  size_t Qualified() const noexcept {return known&&!overflow?retained_payload_upper:0;}
};
// Caller-owned point-in-time value. All scalars share ONE owner read epoch;
// no retained owner/callback/index and no object layout increase.
struct MutableMergeRetainedSourceSnapshot
{
  MutableMergeSourceCertificate current;
  size_t runtime_rows{},runtime_child_source_upper{};
};
// Current per-version input source. Cache payload is a distinct child of M;
// read all three identities/generations under the same catalog read epoch.
struct BlockMergeInputFamilySnapshot
{
  MutableMergeSourceCertificate current;
  PlaceholderRetainedSourceSnapshot cache;
  uintptr_t cache_identity{};
};
// Aggregate after the existing actual-M identity gate; never multiply one
// owner's declaration by the number of aliases or previous publications.
struct MutableMergeSourceAggregate
{
  size_t owners{},known{},unknown{},payload_upper{};bool overflow{};
  void Append(const MutableMergeSourceCertificate &value) noexcept {
    if(owners==SIZE_MAX){overflow=true;return;}++owners;
    overflow=overflow||value.overflow;
    if(!value.known||value.overflow){++unknown;return;}++known;
    if(value.retained_payload_upper>SIZE_MAX-payload_upper){overflow=true;return;}
    payload_upper+=value.retained_payload_upper;
  }
  size_t Qualified() const noexcept {return !unknown&&!overflow?payload_upper:0;}
};
// Current live component declarations, not old peaks. Container shapes are
// available in O(1) from private known-lineage capacities/bucket counts.
struct MutableMergeRetainedComponents
{
  size_t packs{},block_keys{},block_rows{},names_text{},ids_text{},descriptor_children{};
  size_t overlay_children{},overlay_copy_children{},removed_text{};
};
struct MutableMergeRebuildSource;
struct MergeRebuildOperationReceipt;
struct MergeManifestObserver;
struct MergeOperationPhaseObserver;
struct MergePendingSourceObserver;
struct MergeOverrideApplyObserver;

struct BlockMergeSourceLayout
{
  size_t pending{},block{},merged_node{},name_node{},id_node{},memo_node{},owner_node{},descriptor{};
  bool supported{};
};

class UBlockMergeRegistry
{
public:
  UBlockMergeRegistry();
  static BlockMergeSourceLayout SourceLayout() noexcept;
  void Rebuild(const std::vector<ResourcePackManifest> &packs,
               std::shared_ptr<UPlaceholderTextureCache> placeholder,
               int placeholderTileSize,
               const MergePendingSourceObserver *pendingObserver=nullptr,
               MergeRebuildOperationReceipt *operationSource=nullptr,
               const MergeManifestObserver *operationObserver=nullptr,
               const MergeOperationPhaseObserver *phaseObserver=nullptr,
               const MergeAtlasObserver *atlasObserver=nullptr,
               const MergeTailObserver *tailObserver=nullptr);

  BlockId ResolveName(const std::string &name);
  BlockId ResolveBlockName(const std::string &name);
  BlockId LookupBlockName(const std::string &name) const;

  void SetWorldgenOwnerPackId(const std::string &packId);
  const std::string &GetWorldgenOwnerPackId() const
  {
    return WorldgenOwnerPackId;
  }
  void SetPrimaryPackIds(const std::vector<std::string> &ids);

  bool HasBlock(const std::string &name) const;

  BlockId RegisterRuntimeBlock(const BlockDefinition &def,
                               const std::array<std::string, 6> &stems);
  RuntimeOverlayFlushResult FlushRuntimeOverlay();
  /// Update an already committed runtime block without rebuilding descriptors.
  BlockEmissionPublication UpdateCommittedRuntimeEmission(
      UBlockDefinitionStorage &storage, BlockId id, int emission);
  /// True while runtime-registered blocks exist (they are not pack content).
  bool HasRuntimeOverlay() const
  {
    return !RuntimeOverlay.empty() || !RuntimeOverlayRemoved.empty();
  }
  void UnregisterRuntimeBlock(const std::string &name);

  void RegisterMissingTextureStems(
      UTextureBaseStorage &out,
      const std::vector<MergedCubeDesc> &descriptors) const;

  void PopulateBlockDefinitionStorage(UBlockDefinitionStorage &out) const;
  void PopulateTextureBaseStorage(UTextureBaseStorage &out) const;

  bool HasBlockId(BlockId id) const;
  const std::string *GetTypeNameById(BlockId id) const
  {
    auto &cached_name=CallingThreadMutableTypeName();
    std::shared_lock lock(CatalogMutex);
    const auto it=IdToName.find(id);
    if(it==IdToName.end())return nullptr;
    return &cached_name.Assign(it->second);
  }
  // Calling-thread borrowed source;no catalog lookup or publication is made.
  static const std::string &CallingThreadTypeNameForStorage() noexcept {return CallingThreadMutableTypeName().Value();}
  static RuntimeTextInputSourceSnapshot GetCallingThreadNameInputSourceSnapshot() noexcept
  {return ReadRuntimeLabelInputSource(CallingThreadTypeNameForStorage());}
  static void ReleaseCallingThreadTypeName() noexcept
  {CallingThreadMutableTypeName().Clear();}

  const std::vector<MergedCubeDesc> &GetCubeDescriptors() const
  {
    return CubeDescs;
  }
  const std::unordered_map<std::string, BlockId> &GetNameToId() const
  {
    return NameToId;
  }
  std::unordered_map<std::string, BlockId> SnapshotNameToId() const;

  std::string ComputeCatalogFingerprint() const;

  // Last block-file phase prefix only. Never qualifies the current mutable
  // payload: prior spare backing, overrides/YAML and public writers are unfed.
  ResourceBlockSourceReceipt GetBlockFileSource() const {
    std::shared_lock lock(CatalogMutex);return BlockFileSource;
  }
  TextureOverrideSourceReceipt GetOverrideFileSource() const {
    std::shared_lock lock(CatalogMutex);return OverrideFileSource;
  }
  MutableMergeSourceCertificate GetMutableSourceCertificate() const {
    std::shared_lock lock(CatalogMutex);return MutableSource;
  }
  MutableMergeRetainedSourceSnapshot GetMergeRetainedSourceSnapshot() const {
    std::shared_lock lock(CatalogMutex);
    return {MutableSource,RuntimeOverlay.size(),
      MutableSource.known&&!MutableSource.overflow?MutableComponents.overlay_children:0};
  }
  BlockMergeInputFamilySnapshot GetInputFamilySourceSnapshot() const;
  size_t RetainedMutableSourceUpper() const {
    return GetMutableSourceCertificate().Qualified();
  }

  // Quiescent diagnostic walk; outer read lock also excludes synthetic writes.
  template<class Inspector> void InspectCatalogMembers(Inspector &out) const {
    std::shared_lock lock(CatalogMutex);
    out.Placeholder(PlaceholderCache);
  }
  template<class Inspector> void InspectStorage(Inspector &out,
      ResourceBlockSourceReceipt *source=nullptr,TextureOverrideSourceReceipt *overrides=nullptr,
      MutableMergeSourceCertificate *retained=nullptr) const {
    std::shared_lock lock(CatalogMutex);
    // Same owner/phase as EVERY payload field below; caller aggregates only
    // after this one read epoch. Existing source-only callers use nullptr.
    if(source)*source=BlockFileSource;
    if(overrides)*overrides=OverrideFileSource;
    if(retained)*retained=MutableSource;
    out.Vector(ActivePacks);for(const auto &pack:ActivePacks) out.Manifest(pack);
    out.Vector(PrimaryPackIds);for(const auto &name:PrimaryPackIds) out.Text(name);
    out.Text(WorldgenOwnerPackId);out.Map(BlocksByName);out.Map(NameToId);out.Map(IdToName);
    for(const auto &entry:BlocksByName) {
      out.Text(entry.first);out.Definition(entry.second.Definition);out.Text(entry.second.OwnerPackId);
      for(const auto &stem:entry.second.Stems) out.Text(stem);
    }
    for(const auto &entry:NameToId) out.Text(entry.first);
    for(const auto &entry:IdToName) out.Text(entry.second);
    out.Vector(CubeDescs);for(const auto &desc:CubeDescs) out.Descriptor(desc);
    out.Vector(RuntimeOverlay);for(const auto &entry:RuntimeOverlay) {
      out.Definition(entry.first);for(const auto &stem:entry.second) out.Text(stem);
    }
    out.Map(RuntimeOverlayRemoved);for(const auto &name:RuntimeOverlayRemoved) out.Text(name);
    out.Placeholder(PlaceholderCache);
  }

private:
  friend class UBlockCatalogMerger;
  friend class URuntimeBlockOverlay;
  friend struct MutableMergeRebuildSource;
  static MutableMergeSourceCertificate InitialMutableSource() noexcept;
  void InvalidateMutableSource() noexcept {MutableSource.known=false;MutableSource.kind=MutableMergeSourceCertificate::Kind::Unfed;}
  friend DefinitionPublicationInput InspectDefinitionPublication(const UBlockMergeRegistry &merge);
  DefinitionPublicationInput InspectDefinitionPublicationLocked() const;
  friend struct RuntimeNameStorageProbe;
  using MergeName=CatalogNameBuffer::Local<CatalogNameBuffer::Source::Merge>;
  static MergeName &CallingThreadMutableTypeName() noexcept {thread_local MergeName name;return name;}
  struct PendingBlock
  {
    std::string RegistryName;
    std::string LocalName;
    ResourcePackBlock Block;
    const ResourcePackManifest *Pack{nullptr};
  };
  struct MergedEntry
  {
    BlockDefinition Definition;
    std::array<std::string, 6> Stems{};
    size_t RetainedSourceUpper{};
    std::string OwnerPackId;
    bool IsQualifiedDuplicate{false};
    // Bounded by current entries;no retained asset-name history after reload.
    std::array<bool,6> PlaceholderWarned{};
  };

  void MergeBlockCatalog(const std::vector<ResourcePackManifest> &sorted,
      MutableMergeRebuildSource *source,const MergePendingSourceObserver *pendingObserver);
  void ResolveBlockDefinitions(const std::vector<ResourcePackManifest> &sorted, MutableMergeRebuildSource *source=nullptr);
  void ResolveTextureAtlas(const std::vector<ResourcePackManifest> &sorted, MutableMergeRebuildSource *source=nullptr);
  void ApplyTextureOverrides(const std::vector<ResourcePackManifest> &sorted,
      MutableMergeRebuildSource *source,const MergeOverrideApplyObserver *observer);
  void RegisterTextureSources(UTextureBaseStorage &out) const;

  std::string ResolveStemInPack(const std::string &stem,
                                const ResourcePackManifest &pack,
                                std::unordered_map<std::string,bool> &memo,
                                MergeAtlasSourceFrame *atlas=nullptr) const;
  void AssignRuntimeIds(MutableMergeRebuildSource *source=nullptr);
  std::optional<BlockId> FindBoundBlockName(const std::string &name) const;
  BlockId CreateSyntheticBlock(const std::string &name);
  static bool IsPackOwnedEntry(const MergedEntry &entry);

  // Initialized before any default hash/list allocation. No payload census.
  MutableMergeSourceCertificate MutableSource;
  MutableMergeRetainedComponents MutableComponents;
  ResourceBlockSourceReceipt BlockFileSource;
  TextureOverrideSourceReceipt OverrideFileSource;
  std::vector<ResourcePackManifest> ActivePacks;
  std::vector<std::string> PrimaryPackIds;
  std::string WorldgenOwnerPackId;
  std::unordered_map<std::string, MergedEntry> BlocksByName;
  std::unordered_map<std::string, BlockId> NameToId;
  size_t LongestBoundNameBytes{0};
  std::unordered_map<BlockId, std::string> IdToName;
  std::vector<MergedCubeDesc> CubeDescs;
  std::vector<std::pair<BlockDefinition, std::array<std::string, 6>>>
      RuntimeOverlay;
  std::unordered_set<std::string> RuntimeOverlayRemoved;
  bool RuntimeOverlayDirty{false};
  std::shared_ptr<UPlaceholderTextureCache> PlaceholderCache;
  int PlaceholderTileSize{16};
  mutable std::shared_mutex CatalogMutex;
  static const std::array<std::string_view,18> kTierAWorldgenNames;
  // Protected by CatalogMutex; one flag per canonical name per catalog epoch.
  std::array<bool,18> TierAMissingLogged{};
};

} // namespace cutum

#endif
