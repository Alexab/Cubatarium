#include "App/ResourcePackBootstrap.h"
#include "App/CatalogApplyEntry.h"
#include "App/CatalogRebuildProfile.h"
#include "App/Core.h"
#include "App/CoreDependencies.h"
#include "App/CreatureQaAssetRoot.h"
#include "App/LegacyConfigAdapter.h"
#include "App/PackRebuildCaller.h"
#include "App/ResourcePackSelectionUtil.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/ColorUtil.h"
#include "Core/Platform/Log.h"
#include "Core/StallTimer.h"
#include "Core/UiPump.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Diagnostics/MemoryAccounting/CatalogLoaderCalls.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Game/Physics/ThrowTuningIo.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/CreaturePackMerge.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <glm/glm.hpp>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <unordered_set>

namespace cutum
{

namespace
{

std::string FileStamp(const std::filesystem::path &path)
{
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(path, ec);
  return ec ? std::string("?")
            : std::to_string(time.time_since_epoch().count());
}

std::string JoinIds(const std::vector<std::string> &ids)
{
  std::string out;
  for (const std::string &id : ids)
  {
    out += id;
    out += ',';
  }
  return out;
}

std::string PackSetKey(const ResourcePackSelection &selection,
                       const std::vector<ResourcePackManifest> &packs)
{
  std::string key = JoinIds(selection.Primary) + "|" +
                    JoinIds(selection.Secondary) + "|" +
                    selection.WorldgenOwner;
  for (const ResourcePackManifest &pack : packs)
  {
    key += "|" + pack.Id + "@" + pack.Root.string() + "#" +
           FileStamp(pack.Root) + "/" + FileStamp(pack.Root / "pack.json");
  }
  return key;
}

bool HasPlaceholderStem(const UBlockMergeRegistry &registry,
                        const std::string &name)
{
  for (const MergedCubeDesc &desc : registry.GetCubeDescriptors())
  {
    if (desc.Name != name)
    {
      continue;
    }
    for (const std::string &stem : desc.Stems)
    {
      if (stem.rfind("__ph_", 0) == 0)
      {
        return true;
      }
    }
    return false;
  }
  return true;
}

bool ValidateMergedCatalog(const UBlockMergeRegistry &registry,
                           const ResourcePackSelection &selection)
{
  if (registry.GetCubeDescriptors().empty())
  {
    std::cerr << "ApplyResourcePacks: zero blocks after merge" << std::endl;
    return false;
  }

  static const char *kTierA[] = {
      "bedrock", "stone", "dirt", "grass",    "sand",      "sandstone",
      "gravel",  "snow",  "clay", "ice",      "hellrock",  "water",
      "lava",    "fire",  "wood", "tree_log", "tree_bark", "tree_leaves"};
  for (const char *name : kTierA)
  {
    if (registry.GetNameToId().count(name) == 0)
    {
      std::cerr << "ApplyResourcePacks: missing tier A block '" << name << "'"
                << std::endl;
      return false;
    }
  }

  const bool minetestPrimary =
      std::find(selection.Primary.begin(), selection.Primary.end(),
                "minetest_default_16") != selection.Primary.end();
  if (minetestPrimary)
  {
    static const char *kDecorStems[] = {"stone", "tree_bark", "tree_log"};
    for (const char *name : kDecorStems)
    {
      if (HasPlaceholderStem(registry, name))
      {
        std::cerr << "ApplyResourcePacks: placeholder texture stem for '"
                  << name << "'" << std::endl;
        return false;
      }
    }
  }

  return true;
}

void WriteCatalogApplyEntryDiagnostics(const char *dir,
                                       const CatalogApplyEntry &entry,
                                       bool reuse, bool current, bool soleApply)
{
  std::ofstream trace(std::filesystem::path(dir) / "apply-entry.txt",
                      std::ios::app);
  const auto &live = entry.live;
  const auto &ext = entry.external;
  const auto &cb = entry.callbackOwners;
  std::ofstream callbacks(std::filesystem::path(dir) / "callback-owners.txt",
                          std::ios::app);
  callbacks << entry.builds.revision << ' ' << current << ' ' << cb.cells.size()
            << ' ' << cb.memberBytes << ' ' << cb.generatorBytes << ' '
            << cb.worldBytes << ' ' << cb.widgets.checked << ' '
            << cb.widgets.total << ' ' << cb.actions.wrappers << ' '
            << cb.actions.captured << ' ' << cb.actions.runner << ' '
            << cb.actions.executing << ' ' << cb.actions.additional << ' '
            << cb.total << '\n';
  const auto &jobs = entry.producers;
  const auto &domain = entry.domain;
  std::ofstream owners(std::filesystem::path(dir) / "owner-domain.txt",
                       std::ios::app);
  owners << entry.builds.revision << ' ' << current << ' ' << jobs.generation
         << ' ' << jobs.mesh << ' ' << jobs.capture << ' ' << jobs.relight
         << ' ' << jobs.io << ' ' << domain.cooperative_workers << ' '
         << domain.pool_workers << ' ' << domain.constructing_workers << ' '
         << domain.calling_threads << ' ' << jobs.weakBytes << ' '
         << entry.profile.registry_name_threads << ' '
         << entry.profile.runtime_text_copies << ' ' << domain.shared_work_slots
         << ' ' << domain.cooperative_scheduling_locals << ' '
         << domain.mesh_completed_slots << ' ' << domain.relight_completed_slots
         << ' ' << domain.save_receipts << ' ' << domain.cooperative_sessions
         << ' ' << entry.total << '\n';
  std::ofstream external(std::filesystem::path(dir) / "external.txt",
                         std::ios::app);
  external << entry.builds.revision << ' ' << ext.packs << ' ' << ext.features
           << ' ' << ext.refs << ' ' << ext.registries << ' ' << ext.images
           << ' ' << ext.diagnostics << ' ' << ext.documents << ' '
           << live.retiredCount << ' ' << ext.parentAliases << ' '
           << ext.detachedAliases << ' ' << live.Total() << '\n';
  const auto &w = entry.wrappers;
  std::ofstream wrappers(std::filesystem::path(dir) / "apply-wrappers.txt",
                         std::ios::app);
  wrappers << w.revision << ' ' << w.registry << ' ' << w.storages << ' '
           << w.catalogs << ' ' << w.caches << ' ' << w.merge << ' ' << w.gpu
           << ' ' << w.cacheUnit << ' ' << w.storageUnit << ' '
           << w.independentBase << ' ' << w.Total(entry.domain.resource_roots)
           << '\n';
  std::ofstream versions(std::filesystem::path(dir) / "apply-live.txt",
                         std::ios::app);
  versions << reuse << ' ' << live.packs << ' ' << live.features << ' '
           << live.refs << ' ' << live.factories << ' ' << live.diagnostics
           << ' ' << live.registries << ' ' << live.images << ' '
           << live.prefabCount << ' ' << live.retiredCount << ' '
           << live.prefabFactory << ' ' << live.retiredPayload << ' '
           << live.documents << ' ' << live.documentFactories << ' '
           << live.libraryFactory << ' ' << live.Total() << '\n';
  trace << static_cast<int>(entry.source) << ' ' << reuse << ' ' << soleApply
        << ' ' << entry.builds.revision << ' ' << entry.threadEpoch << ' '
        << entry.domain.worlds << ' ' << entry.total << ' ' << entry.callbacks
        << ' ' << entry.profile.supplied_families << ' '
        << entry.profile.runtime_history_known;
  for (auto count : entry.slots)
  {
    trace << ' ' << count;
  }
  for (const auto &family : entry.profile.families)
  {
    trace << ' ' << family.requested_heap_upper;
  }
  trace << ' ' << entry.stage << ' ' << current << ' '
        << entry.separateDefinition << ' ' << entry.definitions << ' '
        << entry.gpuDefinition << ' ' << entry.otherDefinitions;
  for (auto revision : entry.revisions)
  {
    trace << ' ' << revision;
  }
  trace << '\n';
}

void WritePackRebuildDiagnostics(
    const char *dir, const CatalogApplyEntry &entry,
    const PackRebuildCaller &caller,
    const PackRebuildCaller::CallerProfile &profile,
    const PackMergeTransition &transition,
    const CatalogRebuildProfile &source,
    const MergeRebuildOperationReceipt &operation,
    const BlockMergeInputFamilySnapshot &primary,
    const BlockMergeInputFamilySnapshot &worldgen,
    const BlockMergeInputFamilySnapshot &successor,
    const UBlockingWorkPump::Source &progress, size_t joined, bool ready,
    bool returned, size_t qualified, size_t packCount,
    const ForwardedPackInputs &outer)
{
  std::ofstream binding(std::filesystem::path(dir) / "rebuild-profile.txt",
                        std::ios::app);
  binding << source.rows << ' ' << source.families << ' ' << source.slots << ' '
          << source.text << ' ' << source.world << ' ' << source.registry << ' '
          << source.actual << ' ' << source.retained << ' ' << qualified << ' '
          << entry.worldHistory.known << ' ' << entry.worldHistory.textUpper
          << ' ' << entry.checkedRows << ' '
          << entry.domain.constructing_workers << ' '
          << entry.domain.calling_threads;
  for (auto owner : entry.worldHistory.owners)
  {
    binding << ' ' << bool(owner);
  }
  binding << '\n';
  std::ofstream history(std::filesystem::path(dir) / "merge-history.txt",
                        std::ios::app);
  history << entry.mergeOrigin.generation << ' ' << primary.current.generation
          << ' ' << worldgen.current.generation << ' '
          << successor.current.generation << ' ' << transition.payload << ' '
          << transition.cacheBytes << ' ' << transition.familyUpper << ' '
          << operation.entry_registry << ' ' << operation.cache_entry_peak
          << ' ' << caller.completed << ' ' << transition.Committed(successor)
          << ' ' << entry.wrappers.caches << ' ' << bool(transition.prior)
          << ' ' << (transition.prior == transition.input) << '\n';
  const auto &p = entry.publications;
  const auto end = UBlockingWorkPump::ReadSource();
  std::ofstream draw(std::filesystem::path(dir) / "pack-progress.txt",
                     std::ios::app);
  draw << progress.epoch << ' ' << end.epoch << ' ' << progress.bytes << ' '
       << end.bytes << ' ' << progress.calls << ' ' << end.calls << ' '
       << progress.frames << ' ' << end.frames << '\n';
  std::ofstream preflight(std::filesystem::path(dir) / "pack-preflight.txt",
                          std::ios::app);
  preflight << profile.upper << ' ' << profile.before.total << ' '
            << profile.distinct.total << ' ' << profile.live << ' '
            << profile.wrappers << ' ' << profile.progress << ' '
            << profile.library << ' ' << profile.gpu << ' '
            << profile.independentCpu << ' ' << profile.definitions << ' '
            << profile.callbacks << ' ' << profile.shared << '\n';
  std::ofstream join(std::filesystem::path(dir) / "pack-join.txt",
                     std::ios::app);
  join << ready << ' ' << returned << ' ' << operation.coverage << ' '
       << operation.Qualified() << ' ' << operation.QualifiedPrefix() << ' '
       << profile.before.total << ' ' << p.library << ' ' << p.cpu << ' '
       << p.gpu << ' ' << p.sharedBase << ' ' << entry.otherDefinitions << ' '
       << entry.callbacks << ' ' << joined << '\n';
  std::ofstream trace(std::filesystem::path(dir) / "pack-call.txt",
                      std::ios::app);
  trace << caller.Complete() << ' ' << operation.QualifiedManifest() << ' '
        << operation.input_extra << ' ' << packCount;
  for (const auto &row : caller.terms)
  {
    trace << ' ' << row.core << ' ' << row.borrowed << ' ' << row.local << ' '
          << row.registry << ' ' << row.total << ' ' << row.alias << ' '
          << row.world << ' ' << row.forwarded;
  }
  trace << ' ' << bool(outer.selection) << ' ' << bool(outer.ids) << ' '
        << bool(outer.text);
  trace << '\n';
}

struct PackConstructionAudit
{
  const CatalogApplyEntry &Start;
  unsigned Boundaries{}, Prefabs{}, Rebinds{}, Textures{};
  uint32_t Packs{}, Models{};
  uint64_t RefreshEpoch{};
  size_t WorkersAdded{};
  bool Merged{}, Valid{}, Success{};

  void Check()
  {
    Valid = Valid && Start.MatchesConstruction(false, Merged, Prefabs, Rebinds,
                                               Textures, false, Packs, Models,
                                               RefreshEpoch);
  }

  ~PackConstructionAudit() noexcept
  {
    try
    {
      const auto *dir = std::getenv("CUBA_CATALOG_ROOT_SOURCE");
      if (!dir || !*dir)
      {
        return;
      }
      const bool idle = Start.MatchesConstruction(
          false, Merged, Prefabs, Rebinds, Textures, true, Packs, Models,
          RefreshEpoch);
      const auto end = CatalogBuildLifetime::Read();
      std::ofstream ingress(std::filesystem::path(dir) / "ingress.txt",
                            std::ios::app);
      ingress << Start.builds.revision << ' ' << Start.builds.candidateRevision
              << ' ' << end.applyEntry << ' ' << end.applyExit << ' '
              << end.candidateRevision << ' ' << end.depth << ' '
              << end.conflicts - Start.builds.conflicts << ' '
              << end.SameInterval(Start.builds) << ' ' << end.Idle();
      for (size_t i = 0; i < end.candidates.size(); ++i)
      {
        ingress << ' ' << end.candidates[i] - Start.builds.candidates[i];
      }
      ingress << '\n';
      std::ofstream trace(std::filesystem::path(dir) / "construction.txt",
                          std::ios::app);
      trace << Start.builds.revision << ' ' << Merged << ' ' << Boundaries
            << ' ' << Prefabs << ' ' << Rebinds << ' ' << Textures << ' '
            << Valid << ' ' << Success << ' ' << idle << ' ' << Packs << ' '
            << Models;
      for (size_t i = 0; i < end.started.size(); ++i)
      {
        trace << ' ' << end.started[i] - Start.builds.started[i];
      }
      trace << ' ' << end.revision - Start.builds.revision << ' '
            << CatalogThreadLifetime::Read().epoch - Start.threadEpoch << ' '
            << WorkersAdded << '\n';
    }
    catch (...)
    {
    }
  }
};

} // namespace

void UResourcePackBootstrap::InitPlaceholderCache(
    const ResourcePackBootstrapDeps &deps)
{
  const glm::vec3 bg = ParseHexColor(deps.ResourcePacks.PlaceholderBackground,
                                     glm::vec3(0.42f, 0.29f, 0.62f));
  PlaceholderCache = std::make_shared<UPlaceholderTextureCache>(
      deps.ExeDir / ".placeholder_cache",
      deps.ResourcePacks.PlaceholderTileSize, bg,
      static_cast<size_t>(deps.ResourcePacks.PlaceholderCacheMaxEntries));
}

void UResourcePackBootstrap::InitCreatureAndSkinAssets(
    const ResourcePackBootstrapDeps &deps,
    std::shared_ptr<UCreatureTextureStorage> &creatureTextures) const
{
  auto creatureDefinitions = std::make_shared<UCreatureDefinitionStorage>();
  const auto creatureModels = CreatureModelsRoot(deps.WorkDir);
  creatureDefinitions->Load((creatureModels / "creatures").string());
  CreatureBoneSkeletonCache::Instance().SetCreaturesRoot(
      (creatureModels / "creatures").string());
  CreatureGltfCache::Instance().SetCreaturesRoot(
      (creatureModels / "creatures").string());
  deps.World->SetCreatureDefinitionStorage(creatureDefinitions);
  StallStageMark("LoadConfig.creature-defs");

  auto skinDefinitions = std::make_shared<USkinDefinitionStorage>();
  skinDefinitions->Load((creatureModels / "skins").string());
  deps.World->SetSkinDefinitionStorage(skinDefinitions);
  StallStageMark("LoadConfig.skin-defs");

  if (!creatureTextures)
  {
    creatureTextures = UCreatureTextureStorage::Create();
  }
  creatureTextures->LoadFromCreatureAndSkinRoots(
      (creatureModels / "creatures").string(),
      (creatureModels / "skins").string());
  StallStageMark("LoadConfig.creature-textures");
}

void UResourcePackBootstrap::RebuildBlockTexturesFromMergeRegistry(
    const ResourcePackBootstrapDeps &deps)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Textures);
  if (!deps.BlockMergeRegistry || !deps.BlockDefinitions || !deps.TextureBase ||
      !deps.TextureCube)
  {
    return;
  }
  if (deps.World)
  {
    (void)deps.World->GetMeshService().WaitForAsyncMeshIdleFor(
        std::chrono::milliseconds(2000));
  }
  StallStageMark("rebuildtex.begin(wait mesh idle)");
  deps.BlockMergeRegistry->PopulateBlockDefinitionStorage(
      *deps.BlockDefinitions);
  StallStageMark("rebuildtex.PopulateBlockDefinitionStorage");
  deps.BlockMergeRegistry->PopulateTextureBaseStorage(*deps.TextureBase);
  StallStageMark("rebuildtex.PopulateTextureBaseStorage");
  deps.TextureCube->SetBlockDefinitions(deps.BlockDefinitions);
  deps.TextureCube->BuildFromDescriptors(
      deps.BlockMergeRegistry->GetCubeDescriptors());
  StallStageMark("rebuildtex.BuildFromDescriptors");
}

void UResourcePackBootstrap::PatchRuntimeBlockTextures(
    const ResourcePackBootstrapDeps &deps,
    const RuntimeOverlayFlushResult &flush)
{
  if (!deps.BlockMergeRegistry || !deps.BlockDefinitions || !deps.TextureBase ||
      !deps.TextureCube)
  {
    return;
  }
  if (flush.PatchedDescriptors.empty() && flush.RemovedBlockIds.empty())
  {
    return;
  }
  if (deps.World)
  {
    (void)deps.World->GetMeshService().WaitForAsyncMeshIdleFor(
        std::chrono::milliseconds(2000));
  }
  deps.BlockMergeRegistry->PopulateBlockDefinitionStorage(
      *deps.BlockDefinitions);
  if (!flush.PatchedDescriptors.empty())
  {
    deps.BlockMergeRegistry->RegisterMissingTextureStems(
        *deps.TextureBase, flush.PatchedDescriptors);
  }
  deps.TextureCube->SetBlockDefinitions(deps.BlockDefinitions);
  deps.TextureCube->PatchDescriptors(flush.PatchedDescriptors,
                                     flush.RemovedBlockIds);
}

bool UResourcePackBootstrap::RegisterRuntimeBlock(
    const ResourcePackBootstrapDeps &deps, const BlockDefinition &def,
    const std::array<std::string, 6> &textureStems)
{
  if (!deps.BlockMergeRegistry || !deps.World)
  {
    return false;
  }
  const BlockId id =
      deps.BlockMergeRegistry->RegisterRuntimeBlock(def, textureStems);
  RuntimeBlockFlushPending = true;
  FlushRuntimeBlockOverlay(deps);
  if (id == BLOCK_AIR &&
      deps.BlockMergeRegistry->GetNameToId().count(def.Name) == 0)
  {
    return false;
  }
  const BlockId resolved = deps.BlockMergeRegistry->ResolveName(def.Name);
  return resolved != BLOCK_AIR;
}

BlockEmissionPublication UResourcePackBootstrap::SetRuntimeBlockEmission(
    const ResourcePackBootstrapDeps &deps, BlockId id, int emission)
{
  if (!deps.World || !deps.BlockDefinitions || !deps.BlockMergeRegistry ||
      RuntimeBlockBatchDepth > 0 || RuntimeBlockFlushPending)
  {
    BlockEmissionPublication refused;
    refused.Id = id;
    refused.Emission = emission;
    return refused;
  }
  auto publication = deps.BlockMergeRegistry->UpdateCommittedRuntimeEmission(
      *deps.BlockDefinitions, id, emission);
  if (publication.Status == BlockEmissionPublicationStatus::Published)
  {
    deps.World->OnBlockRegistryEmissionChanged(publication);
  }
  return publication;
}

void UResourcePackBootstrap::BeginRuntimeBlockBatch()
{
  ++RuntimeBlockBatchDepth;
}

void UResourcePackBootstrap::EndRuntimeBlockBatch(
    const ResourcePackBootstrapDeps &deps)
{
  RuntimeBlockBatchDepth = std::max(0, RuntimeBlockBatchDepth - 1);
  FlushRuntimeBlockOverlay(deps);
}

void UResourcePackBootstrap::FlushRuntimeBlockOverlay(
    const ResourcePackBootstrapDeps &deps)
{
  if (!RuntimeBlockFlushPending || RuntimeBlockBatchDepth > 0 ||
      !deps.BlockMergeRegistry)
  {
    return;
  }
  const RuntimeOverlayFlushResult flush =
      deps.BlockMergeRegistry->FlushRuntimeOverlay();
  RuntimeBlockFlushPending = false;
  PatchRuntimeBlockTextures(deps, flush);
  if (deps.World)
  {
    deps.World->OnBlockRegistryRuntimeOverlayChanged(&flush);
  }
}

std::vector<std::string> UResourcePackBootstrap::NormalizeEnabledPackIds(
    const ResourcePackBootstrapDeps &deps,
    const std::vector<std::string> &requested) const
{
  const auto installed = deps.Core.ListInstalledResourcePacks();
  std::unordered_set<std::string> installedIds;
  for (const auto &pack : installed)
  {
    installedIds.insert(pack.Id);
  }
  std::vector<std::string> result;
  std::unordered_set<std::string> seen;
  for (const auto &id : requested)
  {
    if (seen.count(id) != 0)
    {
      continue;
    }
    if (installedIds.count(id) != 0)
    {
      seen.insert(id);
      result.push_back(id);
    }
    else
    {
      std::cerr << "UCore: resource pack not installed, skipping: " << id
                << std::endl;
    }
  }
  return result;
}

bool UResourcePackBootstrap::ApplyResourcePacks(
    const ResourcePackBootstrapDeps &deps,
    const std::vector<std::string> &enabledIds)
{
  ResourcePackSelection selection;
  selection.Primary = enabledIds;
  if (selection.WorldgenOwner.empty() && !selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  return ApplyResourcePacks(deps, selection, {nullptr, &enabledIds});
}

bool UResourcePackBootstrap::ApplyResourcePacks(
    const ResourcePackBootstrapDeps &deps,
    const ResourcePackSelection &selectionIn, ForwardedPackInputs outer)
{
  const auto entry = CatalogApplyScope::Read(deps.Core);
  PackConstructionAudit construction{entry};
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Apply);
  const auto refresh = [&]
  {
    CatalogRefreshPools before;
    deps.World->GetMeshService().GetCache().InspectJobPools(before);
    CatalogLoaderCalls calls(CatalogLoaderCalls::Source::Pipeline);
    deps.World->OnBlockRegistryChanged();
    CatalogRefreshPools after;
    deps.World->GetMeshService().GetCache().InspectJobPools(after);
    if (after.Extends(before, entry.threadEpoch))
    {
      construction.RefreshEpoch = after.threads.epoch;
      construction.WorkersAdded = after.threads.workers - before.threads.workers;
    }
    else
    {
      construction.Valid = false;
    }
    construction.Packs = calls.Count();
    construction.Valid = construction.Valid && calls.Known();
    construction.Check();
  };

  if (!deps.BlockMergeRegistry)
  {
    CubatariumLogError("Packs", "ApplyResourcePacks: no BlockMergeRegistry");
    return false;
  }
  ResourcePackSelection selection =
      NormalizeResourcePackSelection(deps, *this, selectionIn);
  if (selection.Primary.empty())
  {
    CubatariumLogError("Packs", "ApplyResourcePacks: no packs available");
    std::cerr << "UCore::ApplyResourcePacks: no packs available" << std::endl;
    return false;
  }

  StallStageMark("packs.begin");
  UResourcePackResolver resolver;
  const auto packs = resolver.Resolve(selection, deps.WorkDir, deps.ExeDir);
  StallStageMark("packs.Resolve");
  if (packs.empty())
  {
    CubatariumLogError(
        "Packs",
        "ApplyResourcePacks: no packs resolved workDir=" +
            deps.WorkDir.string() + " exeDir=" + deps.ExeDir.string() +
            " primary0=" +
            (selection.Primary.empty() ? std::string{}
                                       : selection.Primary.front()));
    std::cerr << "UCore::ApplyResourcePacks: no packs resolved" << std::endl;
    return false;
  }

  const std::string key = PackSetKey(selection, packs);
  static const bool forceReapply = std::getenv("CUBA_PACK_REAPPLY") != nullptr;
  const bool reuse = !forceReapply && !LastAppliedKey.empty() &&
                     key == LastAppliedKey &&
                     !deps.BlockMergeRegistry->HasRuntimeOverlay() &&
                     !deps.BlockMergeRegistry->GetCubeDescriptors().empty();
  const bool current = CatalogApplyScope::ResourcesCurrent(deps.Core, entry);
  const bool soleApply = current && entry.SoleApply();
  construction.Valid = soleApply;
  if (const auto *dir = std::getenv("CUBA_CATALOG_ROOT_SOURCE"); dir && *dir)
  {
    WriteCatalogApplyEntryDiagnostics(dir, entry, reuse, current, soleApply);
  }
  if (reuse)
  {
    ActivePackSelection = selection;
    ActiveResourcePacksEnabled = selection.AllIds();
    if (deps.World)
    {
      deps.World->SetBlockMergeRegistry(deps.BlockMergeRegistry);
      refresh();
      deps.World->SetCatalogFingerprint(LastAppliedFingerprint);
    }
    CubatariumLogInfo("Packs",
                      "ApplyResourcePacks: unchanged pack set, reused");
    StallStageMark("packs.reuse");
    construction.Success = true;
    return true;
  }

  LastAppliedKey.clear();
  if (!PlaceholderCache)
  {
    InitPlaceholderCache(deps);
  }

  deps.BlockMergeRegistry->SetPrimaryPackIds(selection.Primary);
  const auto primary = deps.BlockMergeRegistry->GetInputFamilySourceSnapshot();
  deps.BlockMergeRegistry->SetWorldgenOwnerPackId(selection.WorldgenOwner);
  {
    std::optional<PackRebuildCaller::WorldPacks> world;
    if (const auto *w = deps.World.get())
    {
      world.emplace(PackRebuildCaller::WorldPacks{
          w->GetResourcePacksEnabled(), w->GetResourcePacksPrimary(),
          w->GetResourcePacksSecondary(), w->GetWorldgenOwnerPackId(),
          w->GetCatalogFingerprint()});
    }
    PackRebuildCaller caller{deps.ResourcePacks,
                             ActiveResourcePacksEnabled,
                             deps.PendingNewWorldResourcePacks,
                             ActivePackSelection,
                             deps.PendingNewWorldPackSelection,
                             selectionIn,
                             selection,
                             LastAppliedKey,
                             LastAppliedFingerprint,
                             key,
                             outer,
                             world ? &*world : nullptr};
    const auto worldgen =
        deps.BlockMergeRegistry->GetInputFamilySourceSnapshot();
    const auto transition = PackMergeTransition::Prepare(
        entry, reinterpret_cast<uintptr_t>(deps.BlockMergeRegistry.get()),
        primary, worldgen, reinterpret_cast<uintptr_t>(PlaceholderCache.get()),
        PlaceholderCache->GetRetainedSourceSnapshot());
    caller.transition = &transition;
    const auto observer = caller.Observer(&entry);
    const auto progress = UBlockingWorkPump::ReadSource();
    const bool ready = transition.familyUpper && soleApply &&
                       entry.SoleApply() &&
                       CatalogApplyScope::ResourcesCurrent(deps.Core, entry);
    const auto profile =
        ready ? caller.Prepare(entry, progress.bytes)
              : PackRebuildCaller::CallerProfile{};
    const auto source =
        CatalogRebuildProfile::Prepare(entry, profile, transition, ready);
    MergeRebuildOperationReceipt operation;
    deps.BlockMergeRegistry->Rebuild(
        packs, PlaceholderCache, deps.ResourcePacks.PlaceholderTileSize,
        nullptr, &operation, &observer);
    const auto successor =
        deps.BlockMergeRegistry->GetInputFamilySourceSnapshot();
    const bool returned =
        ready && transition.Committed(successor) && operation.Qualified() &&
        progress.Current() && entry.MatchesApply(true) &&
        CatalogApplyScope::ResourcesCurrent(deps.Core, entry);
    const auto joined =
        returned ? caller.JoinedUpper(profile, entry, operation, progress.bytes)
                 : 0;
    construction.Boundaries = caller.boundaries;
    construction.Merged = true;
    const auto qualified = source.Complete(operation, joined);
    construction.Valid = qualified && caller.boundaries == 4;
    if (const auto *dir = std::getenv("CUBA_CATALOG_ROOT_SOURCE"); dir && *dir)
    {
      WritePackRebuildDiagnostics(dir, entry, caller, profile, transition,
                                  source, operation, primary, worldgen,
                                  successor, progress, joined, ready, returned,
                                  qualified, packs.size(), outer);
    }
  }
  StallStageMark("packs.MergeRegistry.Rebuild");
  ActivePackSelection = selection;
  ActiveResourcePacksEnabled = selection.AllIds();

  {
    const BlockId bark = deps.BlockMergeRegistry->LookupBlockName("tree_bark");
    CubatariumLogInfo(
        "Packs",
        "after Rebuild descriptors=" +
            std::to_string(
                deps.BlockMergeRegistry->GetCubeDescriptors().size()) +
            " tree_bark_id=" + std::to_string(bark) +
            " objectsPath=" + deps.ObjectsPath.string());
  }

  if (deps.World)
  {
    deps.World->SetBlockMergeRegistry(deps.BlockMergeRegistry);
    if (deps.BlockDefinitions)
    {
      deps.BlockMergeRegistry->PopulateBlockDefinitionStorage(
          *deps.BlockDefinitions);
      deps.World->GetBlockRegistry().SetDefinitions(deps.BlockDefinitions);
    }
    deps.World->GetBlockRegistry().Reload();
    const BlockId barkViaRegistry =
        deps.World->GetBlockRegistry().GetPackBlockIdByTypeName("tree_bark");
    CubatariumLogInfo("Packs", "registry tree_bark_id=" +
                                   std::to_string(barkViaRegistry));
  }

  StallStageMark("packs.RegistryReload");
  if (deps.ObjectLibrary && deps.World)
  {
    deps.ObjectLibrary->LoadMerged(deps.ObjectsPath, packs,
                                   deps.World->GetBlockRegistry());
    ++construction.Prefabs;
    construction.Check();
    deps.ObjectLibrary->RebindBlockIds(deps.World->GetBlockRegistry());
    ++construction.Rebinds;
    construction.Check();
    if (!deps.ObjectLibrary->ValidateCriticalPrefabs())
    {
      CubatariumLogError(
          "Packs",
          "ApplyResourcePacks: decoration prefabs failed validation "
          "objectsPath=" +
              deps.ObjectsPath.string() + " loadedObjects=" +
              std::to_string(deps.ObjectLibrary->ListNames().size()));
      std::cerr << "ApplyResourcePacks: decoration prefabs failed validation"
                << std::endl;
      LastAppliedKey.clear();
      return false;
    }
    deps.World->SetObjectLibrary(deps.ObjectLibrary.get());
  }

  StallStageMark("packs.ObjectLibrary");
  if (deps.ItemDefinitions)
  {
    const auto itemsPath = deps.WorkDir / "content" / "items";
    deps.ItemDefinitions->Load(itemsPath.string());
    for (const auto &pack : packs)
    {
      deps.ItemDefinitions->LoadOverlay((pack.Root / "items").string());
    }
    const auto presetsPath =
        deps.WorkDir / "content" / "item_visual_presets.json";
    deps.ItemDefinitions->LoadVisualPresets(presetsPath.string());
    LoadThrowTuningFile(
        (deps.WorkDir / "content" / "physics" / "throw.json").string());
    if (deps.World)
    {
      deps.World->SetItemDefinitionStorage(deps.ItemDefinitions.get());
    }
  }

  StallStageMark("packs.Items");
  RebuildBlockTexturesFromMergeRegistry(deps);
  ++construction.Textures;
  construction.Check();
  StallStageMark("packs.RebuildTextures#1");

  std::cout << "Resource packs: applied " << packs.size() << " pack(s)";
  for (const auto &p : packs)
  {
    std::cout << " [" << p.Id << "]";
  }
  std::cout << " (" << deps.BlockMergeRegistry->GetCubeDescriptors().size()
            << " block types)" << std::endl;

  if (deps.World)
  {
    const auto catalogBefore = deps.BlockDefinitions->GetCatalogSnapshot();
    refresh();
    StallStageMark("packs.OnBlockRegistryChanged");
    if (deps.BlockDefinitions->GetCatalogSnapshot() != catalogBefore)
    {
      RebuildBlockTexturesFromMergeRegistry(deps);
      ++construction.Textures;
      construction.Check();
      StallStageMark("packs.RebuildTextures#2");
    }
  }
  {
    CatalogLoaderCalls calls(CatalogLoaderCalls::Source::Creature);
    ReloadCreatureCatalog(deps, packs);
    construction.Models = calls.Count();
    construction.Valid = construction.Valid && calls.Known();
    construction.Check();
  }
  StallStageMark("packs.ReloadCreatureCatalog");
  std::string fingerprint;
  if (deps.BlockMergeRegistry)
  {
    fingerprint = deps.BlockMergeRegistry->ComputeCatalogFingerprint();
    if (deps.World)
    {
      deps.World->SetCatalogFingerprint(fingerprint);
    }
  }

  if (!ValidateMergedCatalog(*deps.BlockMergeRegistry, selection))
  {
    CubatariumLogError("Packs",
                       "ApplyResourcePacks: ValidateMergedCatalog failed");
    LastAppliedKey.clear();
    return false;
  }
  LastAppliedKey = key;
  LastAppliedFingerprint = fingerprint;

  StallStageMark("packs.Validate");
  construction.Success = true;
  return true;
}

void UResourcePackBootstrap::ReloadCreatureCatalog(
    const ResourcePackBootstrapDeps &deps,
    const std::vector<ResourcePackManifest> &packs)
{
  if (!deps.World || !deps.CreatureTextures)
  {
    return;
  }
  auto defs = deps.World->GetCreatureDefinitionStorage();
  if (!defs)
  {
    return;
  }
  if (ApplyCreaturePackOverlays(
          *defs, *deps.CreatureTextures,
          deps.World->GetSkinDefinitionStorage().get(),
          CreatureModelsRoot(deps.WorkDir) / "creatures",
          CreatureModelsRoot(deps.WorkDir) / "skins", packs))
  {
    deps.World->OnCreatureCatalogChanged();
  }
}

void UResourcePackBootstrap::ApplyResourcePacksAfterWorldDataLoaded(
    const ResourcePackBootstrapDeps &deps)
{
  ResourcePackSelection selection;
  selection.Primary = deps.World->GetResourcePacksPrimary();
  selection.Secondary = deps.World->GetResourcePacksSecondary();
  selection.WorldgenOwner = deps.World->GetWorldgenOwnerPackId();
  if (selection.Primary.empty())
  {
    selection.Primary = deps.World->GetResourcePacksEnabled();
  }
  if (selection.Primary.empty())
  {
    selection = deps.Core.GetDefaultResourcePackSelection();
    deps.World->SetResourcePackSelection(selection.Primary, selection.Secondary,
                                         selection.WorldgenOwner);
  }
  const std::string storedFingerprint = deps.World->GetCatalogFingerprint();
  ApplyResourcePacks(deps, selection, {nullptr, nullptr, &storedFingerprint});
  if (deps.BlockMergeRegistry && !storedFingerprint.empty())
  {
    const std::string currentFingerprint =
        deps.BlockMergeRegistry->ComputeCatalogFingerprint();
    if (storedFingerprint != currentFingerprint)
    {
      std::cerr << "WARNING: block catalog fingerprint mismatch for world '"
                << deps.World->GetWorldName()
                << "'. Blocks/textures may not match the saved terrain."
                << std::endl;
    }
  }
}

ResourcePackSelection UResourcePackBootstrap::ResolveDefaultPackSelection(
    const ResourcePacksConfig &packs)
{
  ResourcePackSelection selection;
  if (!packs.DefaultPrimary.empty())
  {
    selection.Primary = packs.DefaultPrimary;
    selection.Secondary = packs.DefaultSecondary;
  }
  else if (!packs.DefaultEnabled.empty())
  {
    selection.Primary = packs.DefaultEnabled;
  }
  else
  {
    selection = DefaultResourcePackSelection();
  }
  if (selection.WorldgenOwner.empty() && !selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  return selection;
}

std::vector<std::string> UResourcePackBootstrap::PeekWorldResourcePacks(
    const std::filesystem::path &worldFolder)
{
  if (worldFolder.empty())
  {
    return {};
  }
  std::ifstream file(worldFolder / "world_data.json");
  if (!file.is_open())
  {
    return {};
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  try
  {
    return ReadLegacyWorldEnabledPacks(nlohmann::json::parse(buffer.str()));
  }
  catch (const nlohmann::json::exception &e)
  {
    std::cerr << "PeekWorldResourcePacks: " << e.what() << std::endl;
    return {};
  }
}

ResourcePackSelection
UResourcePackBootstrap::GetCurrentWorldPackSelection(const UWorld *world)
{
  ResourcePackSelection selection;
  if (!world || world->GetWorldName().empty())
  {
    return selection;
  }
  selection.Primary = world->GetResourcePacksPrimary();
  selection.Secondary = world->GetResourcePacksSecondary();
  selection.WorldgenOwner = world->GetWorldgenOwnerPackId();
  if (selection.Primary.empty())
  {
    selection.Primary = world->GetResourcePacksEnabled();
  }
  if (selection.WorldgenOwner.empty() && !selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  return selection;
}

bool UResourcePackBootstrap::ApplyResourcePacksInMemory(
    const ResourcePackBootstrapDeps &deps,
    const ResourcePackSelection &selectionIn)
{
  if (!deps.World || deps.World->GetWorldName().empty())
  {
    return false;
  }
  ResourcePackSelection selection = selectionIn;
  if (selection.WorldgenOwner.empty() && !selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  const bool ok = ApplyResourcePacks(deps, selection, {&selectionIn});
  ResourcePacksReady = ok;
  if (!ok)
  {
    return false;
  }
  deps.World->SetResourcePackSelection(selection.Primary, selection.Secondary,
                                       selection.WorldgenOwner);
  return true;
}

} // namespace cutum
