#include "Core/StallTimer.h"
#include "App/ResourcePackBootstrap.h"
#include "Game/Physics/ThrowTuningIo.h"
#include "App/PackRebuildCaller.h"
#include "App/CatalogRebuildProfile.h"
#include "Diagnostics/MemoryAccounting/CatalogLoaderCalls.h"
#include "App/CatalogApplyEntry.h"
#include <fstream>
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Core/UiPump.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <unordered_set>

#include <glm/glm.hpp>

#include "App/Core.h"
#include "App/CreatureQaAssetRoot.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Items/ItemDefinitionStorage.h"
#include "Core/Platform/Log.h"
#include "App/ResourcePackSelectionUtil.h"
#include "Core/ColorUtil.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/CreaturePackMerge.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"

namespace cutum
{

namespace
{

std::string FileStamp(const std::filesystem::path &path)
{
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(path, ec);
  return ec ? std::string("?") : std::to_string(time.time_since_epoch().count());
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

/// Cheap identity of a pack set: selection plus every resolved pack's root and
/// the timestamps of its folder and manifest. Not a content hash on purpose.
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

} // namespace

void UResourcePackBootstrap::InitPlaceholderCache(UCore &core)
{
  const glm::vec3 bg = ParseHexColor(core.ResourcePacks.PlaceholderBackground,
                                     glm::vec3(0.42f, 0.29f, 0.62f));
  core.PlaceholderCacheInstance = std::make_shared<UPlaceholderTextureCache>(
      core.ExeDir / ".placeholder_cache",
      core.ResourcePacks.PlaceholderTileSize, bg,
      static_cast<size_t>(core.ResourcePacks.PlaceholderCacheMaxEntries));
}

void UResourcePackBootstrap::RebuildBlockTexturesFromMergeRegistry(UCore &core)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Textures);
  if (!core.BlockMergeRegistryInstance || !core.BlockDefinitionsInstance ||
      !core.TextureBaseStorageInstance || !core.TextureCubeStorageInstance)
  {
    return;
  }
  if (core.WorldInstance)
  {
    // Timed wait — infinite WaitIdle deadlocks Create when a mesh worker is
    // stuck or cancelled in-flight without completing.
    (void)core.WorldInstance->GetMeshService().WaitForAsyncMeshIdleFor(
        std::chrono::milliseconds(2000));
  }
  StallStageMark("rebuildtex.begin(wait mesh idle)");
  core.BlockMergeRegistryInstance->PopulateBlockDefinitionStorage(
      *core.BlockDefinitionsInstance);
  StallStageMark("rebuildtex.PopulateBlockDefinitionStorage");
  core.BlockMergeRegistryInstance->PopulateTextureBaseStorage(
      *core.TextureBaseStorageInstance);
  StallStageMark("rebuildtex.PopulateTextureBaseStorage");
  core.TextureCubeStorageInstance->SetBlockDefinitions(
      core.BlockDefinitionsInstance);
  core.TextureCubeStorageInstance->BuildFromDescriptors(
      core.BlockMergeRegistryInstance->GetCubeDescriptors());
  StallStageMark("rebuildtex.BuildFromDescriptors");
}

void UResourcePackBootstrap::PatchRuntimeBlockTextures(
    UCore &core, const RuntimeOverlayFlushResult &flush)
{
  if (!core.BlockMergeRegistryInstance || !core.BlockDefinitionsInstance ||
      !core.TextureBaseStorageInstance || !core.TextureCubeStorageInstance)
  {
    return;
  }
  if (flush.PatchedDescriptors.empty() && flush.RemovedBlockIds.empty())
  {
    return;
  }
  if (core.WorldInstance)
  {
    (void)core.WorldInstance->GetMeshService().WaitForAsyncMeshIdleFor(
        std::chrono::milliseconds(2000));
  }
  core.BlockMergeRegistryInstance->PopulateBlockDefinitionStorage(
      *core.BlockDefinitionsInstance);
  if (!flush.PatchedDescriptors.empty())
  {
    core.BlockMergeRegistryInstance->RegisterMissingTextureStems(
        *core.TextureBaseStorageInstance, flush.PatchedDescriptors);
  }
  core.TextureCubeStorageInstance->SetBlockDefinitions(
      core.BlockDefinitionsInstance);
  core.TextureCubeStorageInstance->PatchDescriptors(flush.PatchedDescriptors,
                                                   flush.RemovedBlockIds);
}

bool UResourcePackBootstrap::RegisterRuntimeBlock(
    UCore &core, const BlockDefinition &def,
    const std::array<std::string, 6> &textureStems)
{
  if (!core.BlockMergeRegistryInstance || !core.WorldInstance)
  {
    return false;
  }
  const BlockId id =
      core.BlockMergeRegistryInstance->RegisterRuntimeBlock(def, textureStems);
  core.RuntimeBlockFlushPending = true;
  FlushRuntimeBlockOverlay(core);
  if (id == BLOCK_AIR &&
      core.BlockMergeRegistryInstance->GetNameToId().count(def.Name) == 0)
  {
    return false;
  }
  const BlockId resolved =
      core.BlockMergeRegistryInstance->ResolveName(def.Name);
  if (resolved == BLOCK_AIR)
  {
    return false;
  }
  return true;
}

BlockEmissionPublication UResourcePackBootstrap::SetRuntimeBlockEmission(
    UCore &core, BlockId id, int emission)
{
  if (!core.WorldInstance || !core.BlockDefinitionsInstance ||
      !core.BlockMergeRegistryInstance || core.RuntimeBlockBatchDepth > 0 ||
      core.RuntimeBlockFlushPending)
  {
    BlockEmissionPublication refused;
    refused.Id = id;
    refused.Emission = emission;
    return refused;
  }
  auto publication = core.BlockMergeRegistryInstance->UpdateCommittedRuntimeEmission(
      *core.BlockDefinitionsInstance, id, emission);
  if (publication.Status == BlockEmissionPublicationStatus::Published)
    core.WorldInstance->OnBlockRegistryEmissionChanged(publication);
  return publication;
}

void UResourcePackBootstrap::BeginRuntimeBlockBatch(UCore &core)
{
  ++core.RuntimeBlockBatchDepth;
}

void UResourcePackBootstrap::EndRuntimeBlockBatch(UCore &core)
{
  core.RuntimeBlockBatchDepth = std::max(0, core.RuntimeBlockBatchDepth - 1);
  FlushRuntimeBlockOverlay(core);
}

void UResourcePackBootstrap::FlushRuntimeBlockOverlay(UCore &core)
{
  if (!core.RuntimeBlockFlushPending || core.RuntimeBlockBatchDepth > 0 ||
      !core.BlockMergeRegistryInstance)
  {
    return;
  }
  const RuntimeOverlayFlushResult flush =
      core.BlockMergeRegistryInstance->FlushRuntimeOverlay();
  core.RuntimeBlockFlushPending = false;
  PatchRuntimeBlockTextures(core, flush);
  if (core.WorldInstance)
  {
    core.WorldInstance->OnBlockRegistryRuntimeOverlayChanged(&flush);
  }
}

std::vector<std::string> UResourcePackBootstrap::NormalizeEnabledPackIds(
    const UCore &core, const std::vector<std::string> &requested) const
{
  const auto installed = core.ListInstalledResourcePacks();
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
    UCore &core, const std::vector<std::string> &enabledIds)
{
  ResourcePackSelection selection;
  selection.Primary = enabledIds;
  if (selection.WorldgenOwner.empty() && !selection.Primary.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  return ApplyResourcePacks(core, selection, {nullptr, &enabledIds});
}

bool UResourcePackBootstrap::ApplyResourcePacks(
    UCore &core, const ResourcePackSelection &selectionIn, ForwardedPackInputs outer)
{
  const auto entry=CatalogApplyScope::Read(core);
  // Declared before the Apply lifetime so the final check sees all local
  // owners retired, including on an early return. Never log under merge lock.
  struct Construction
  {
    const CatalogApplyEntry &start;
    unsigned boundaries{}, prefabs{}, rebinds{}, textures{};
    uint32_t packs{}, models{};
    uint64_t refreshEpoch{};
    size_t workersAdded{};
    bool merged{}, valid{}, success{};
    void Check()
    {
      valid=valid && start.MatchesConstruction(false,merged,prefabs,rebinds,textures,false,packs,models,refreshEpoch);
    }
    ~Construction() noexcept
    {
      try
      {
        const auto *dir=std::getenv("CUBA_CATALOG_ROOT_SOURCE");
        if (!dir || !*dir) return;
        const bool idle=start.MatchesConstruction(false,merged,prefabs,rebinds,textures,true,packs,models,refreshEpoch);
        const auto end=CatalogBuildLifetime::Read();
        std::ofstream ingress(std::filesystem::path(dir)/"ingress.txt",std::ios::app);
        ingress << start.builds.revision << ' ' << start.builds.candidateRevision << ' '
                << end.applyEntry << ' ' << end.applyExit << ' ' << end.candidateRevision << ' '
                << end.depth << ' ' << end.conflicts-start.builds.conflicts << ' '
                << end.SameInterval(start.builds) << ' ' << end.Idle();
        for (size_t i=0;i<end.candidates.size();++i)
          ingress << ' ' << end.candidates[i]-start.builds.candidates[i];
        ingress << '\n';
        std::ofstream trace(std::filesystem::path(dir)/"construction.txt",std::ios::app);
        trace << start.builds.revision << ' ' << merged << ' ' << boundaries << ' '
              << prefabs << ' ' << rebinds << ' ' << textures << ' ' << valid << ' '
              << success << ' ' << idle << ' ' << packs << ' ' << models;
        for (size_t i=0;i<end.started.size();++i)
          trace << ' ' << end.started[i]-start.builds.started[i];
        trace << ' ' << end.revision-start.builds.revision << ' '
              << CatalogThreadLifetime::Read().epoch-start.threadEpoch << ' ' << workersAdded << '\n';
      }
      catch (...) {} // Diagnostics cannot change the result of applying packs.
    }
  } construction{entry};
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Apply);
  const auto refresh=[&] {
    CatalogRefreshPools before;
    core.WorldInstance->GetMeshService().GetCache().InspectJobPools(before);
    CatalogLoaderCalls calls(CatalogLoaderCalls::Source::Pipeline);
    core.WorldInstance->OnBlockRegistryChanged();
    CatalogRefreshPools after;
    core.WorldInstance->GetMeshService().GetCache().InspectJobPools(after);
    if (after.Extends(before,entry.threadEpoch))
    {
      construction.refreshEpoch=after.threads.epoch;
      construction.workersAdded=after.threads.workers-before.threads.workers;
    }
    else construction.valid=false;
    construction.packs=calls.Count();
    construction.valid=construction.valid && calls.Known();
    construction.Check();
  };
  if (!core.BlockMergeRegistryInstance)
  {
    CubatariumLogError("Packs", "ApplyResourcePacks: no BlockMergeRegistry");
    return false;
  }
  ResourcePackSelection selection =
      NormalizeResourcePackSelection(core, *this, selectionIn);
  if (selection.Primary.empty())
  {
    CubatariumLogError("Packs", "ApplyResourcePacks: no packs available");
    std::cerr << "UCore::ApplyResourcePacks: no packs available" << std::endl;
    return false;
  }

  StallStageMark("packs.begin");
  UResourcePackResolver resolver;
  const auto packs = resolver.Resolve(selection, core.WorkDir, core.ExeDir);
  StallStageMark("packs.Resolve");
  if (packs.empty())
  {
    CubatariumLogError(
        "Packs",
        "ApplyResourcePacks: no packs resolved workDir=" + core.WorkDir.string() +
            " exeDir=" + core.ExeDir.string() + " primary0=" +
            (selection.Primary.empty() ? std::string{} : selection.Primary.front()));
    std::cerr << "UCore::ApplyResourcePacks: no packs resolved" << std::endl;
    return false;
  }

  const std::string key = PackSetKey(selection, packs);
  static const bool force_reapply = std::getenv("CUBA_PACK_REAPPLY") != nullptr;
  const bool reuse = !force_reapply && !LastAppliedKey.empty() && key == LastAppliedKey &&
      !core.BlockMergeRegistryInstance->HasRuntimeOverlay() &&
      !core.BlockMergeRegistryInstance->GetCubeDescriptors().empty();
  const bool current=CatalogApplyScope::ResourcesCurrent(core,entry);
  const bool soleApply=current && entry.SoleApply();
  construction.valid=soleApply;
  if (const auto *dir=std::getenv("CUBA_CATALOG_ROOT_SOURCE"); dir && *dir)
  {
    std::ofstream trace(std::filesystem::path(dir)/"apply-entry.txt",std::ios::app);
    const auto &live=entry.live;
    const auto &ext=entry.external;
    const auto &cb=entry.callbackOwners;
    std::ofstream callbacks(std::filesystem::path(dir)/"callback-owners.txt",std::ios::app);
    callbacks << entry.builds.revision << ' ' << current << ' ' << cb.cells.size() << ' '
              << cb.memberBytes << ' ' << cb.generatorBytes << ' ' << cb.worldBytes << ' '
              << cb.widgets.checked << ' ' << cb.widgets.total << ' ' << cb.actions.wrappers << ' '
              << cb.actions.captured << ' ' << cb.actions.runner << ' ' << cb.actions.executing << ' '
              << cb.actions.additional << ' ' << cb.total << '\n';
    const auto &jobs=entry.producers;
    const auto &domain=entry.domain;
    std::ofstream owners(std::filesystem::path(dir)/"owner-domain.txt",std::ios::app);
    owners << entry.builds.revision << ' ' << current << ' ' << jobs.generation << ' ' << jobs.mesh
           << ' ' << jobs.capture << ' ' << jobs.relight << ' ' << jobs.io << ' ' << domain.cooperative_workers
           << ' ' << domain.pool_workers << ' ' << domain.constructing_workers << ' ' << domain.calling_threads
           << ' ' << jobs.weakBytes << ' ' << entry.profile.registry_name_threads << ' '
           << entry.profile.runtime_text_copies << ' ' << domain.shared_work_slots << ' '
           << domain.cooperative_scheduling_locals << ' ' << domain.mesh_completed_slots << ' '
           << domain.relight_completed_slots << ' ' << domain.save_receipts << ' '
           << domain.cooperative_sessions << ' ' << entry.total << '\n';
    std::ofstream external(std::filesystem::path(dir)/"external.txt",std::ios::app);
    external << entry.builds.revision << ' ' << ext.packs << ' ' << ext.features << ' '
             << ext.refs << ' ' << ext.registries << ' ' << ext.images << ' '
             << ext.diagnostics << ' ' << ext.documents << ' ' << live.retiredCount << ' '
             << ext.parentAliases << ' ' << ext.detachedAliases << ' ' << live.Total() << '\n';
    const auto &w=entry.wrappers;
    std::ofstream wrappers(std::filesystem::path(dir)/"apply-wrappers.txt",std::ios::app);
    wrappers << w.revision << ' ' << w.registry << ' ' << w.storages << ' ' << w.catalogs << ' '
             << w.caches << ' ' << w.merge << ' ' << w.gpu << ' ' << w.cacheUnit << ' '
             << w.storageUnit << ' ' << w.independentBase << ' ' << w.Total(entry.domain.resource_roots) << '\n';
    std::ofstream versions(std::filesystem::path(dir)/"apply-live.txt",std::ios::app);
    versions << reuse << ' ' << live.packs << ' ' << live.features << ' ' << live.refs << ' '
             << live.factories << ' ' << live.diagnostics << ' ' << live.registries << ' '
             << live.images << ' ' << live.prefabCount << ' ' << live.retiredCount << ' '
             << live.prefabFactory << ' ' << live.retiredPayload << ' ' << live.documents << ' '
             << live.documentFactories << ' ' << live.libraryFactory << ' ' << live.Total() << '\n';
    trace << static_cast<int>(entry.source) << ' ' << reuse << ' ' << soleApply << ' '
          << entry.builds.revision << ' ' << entry.threadEpoch << ' ' << entry.domain.worlds
          << ' ' << entry.total << ' ' << entry.callbacks << ' ' << entry.profile.supplied_families
          << ' ' << entry.profile.runtime_history_known;
    for (auto count:entry.slots) trace << ' ' << count;
    for (const auto &family:entry.profile.families) trace << ' ' << family.requested_heap_upper;
    trace << ' ' << entry.stage << ' ' << current << ' ' << entry.separateDefinition << ' '
          << entry.definitions << ' ' << entry.gpuDefinition << ' ' << entry.otherDefinitions;
    for (auto revision:entry.revisions) trace << ' ' << revision;
    trace << '\n';
  }
  if (reuse)
  {
    // Same packs as the last full apply: catalog, textures, prefabs, items and
    // creature overlays are already current. Only re-announce to the world.
    core.ActivePackSelection = selection;
    core.ActiveResourcePacksEnabled = selection.AllIds();
    if (core.WorldInstance)
    {
      core.WorldInstance->SetBlockMergeRegistry(core.BlockMergeRegistryInstance);
      refresh();
      core.WorldInstance->SetCatalogFingerprint(LastAppliedFingerprint);
    }
    CubatariumLogInfo("Packs", "ApplyResourcePacks: unchanged pack set, reused");
    StallStageMark("packs.reuse");
    construction.success=true;
    return true;
  }

  // A full apply is starting: until it finishes, nothing may be reused.
  LastAppliedKey.clear();
  if (!core.PlaceholderCacheInstance)
  {
    InitPlaceholderCache(core);
  }

  core.BlockMergeRegistryInstance->SetPrimaryPackIds(selection.Primary);
  const auto primary=core.BlockMergeRegistryInstance->GetInputFamilySourceSnapshot();
  core.BlockMergeRegistryInstance->SetWorldgenOwnerPackId(
      selection.WorldgenOwner);
  {
    std::optional<PackRebuildCaller::WorldPacks> world;
    if (const auto *w = core.WorldInstance.get())
      world.emplace(PackRebuildCaller::WorldPacks{w->GetResourcePacksEnabled(),
          w->GetResourcePacksPrimary(), w->GetResourcePacksSecondary(),
          w->GetWorldgenOwnerPackId(), w->GetCatalogFingerprint()});
    PackRebuildCaller caller{core.ResourcePacks, core.ActiveResourcePacksEnabled,
        core.PendingNewWorldResourcePacks, core.ActivePackSelection,
        core.PendingNewWorldPackSelection, selectionIn, selection, LastAppliedKey,
        LastAppliedFingerprint, key, outer, world ? &*world : nullptr};
    const auto worldgen=core.BlockMergeRegistryInstance->GetInputFamilySourceSnapshot();
    const auto transition=PackMergeTransition::Prepare(entry,
        reinterpret_cast<uintptr_t>(core.BlockMergeRegistryInstance.get()),primary,worldgen,
        reinterpret_cast<uintptr_t>(core.PlaceholderCacheInstance.get()),
        core.PlaceholderCacheInstance->GetRetainedSourceSnapshot());
    caller.transition=&transition;
    const auto observer = caller.Observer(&entry);
    const auto progress=UBlockingWorkPump::ReadSource();
    const bool ready=transition.familyUpper && soleApply && entry.SoleApply() &&
        CatalogApplyScope::ResourcesCurrent(core,entry);
    const auto profile=ready ? caller.Prepare(entry,progress.bytes) : PackRebuildCaller::CallerProfile{};
    const auto source=CatalogRebuildProfile::Prepare(entry,profile,transition,ready);
    MergeRebuildOperationReceipt operation;
    core.BlockMergeRegistryInstance->Rebuild(
        packs, core.PlaceholderCacheInstance,
        core.ResourcePacks.PlaceholderTileSize, nullptr, &operation, &observer);
    const auto successor=core.BlockMergeRegistryInstance->GetInputFamilySourceSnapshot();
    const bool returned=ready && transition.Committed(successor) && operation.Qualified() &&
        progress.Current() && entry.MatchesApply(true) &&
        CatalogApplyScope::ResourcesCurrent(core,entry);
    const auto joined=returned ? caller.JoinedUpper(profile,entry,operation,progress.bytes) : 0;
    construction.boundaries=caller.boundaries;
    construction.merged=true;
    const auto qualified=source.Complete(operation,joined);
    construction.valid=qualified && caller.boundaries==4;
    if (const auto *dir = std::getenv("CUBA_CATALOG_ROOT_SOURCE"); dir && *dir)
    {
      // Emit only after leaving the registry lock and both copy windows.
      std::ofstream binding(std::filesystem::path(dir)/"rebuild-profile.txt",std::ios::app);
      binding << source.rows << ' ' << source.families << ' ' << source.slots << ' ' << source.text
              << ' ' << source.world << ' ' << source.registry << ' ' << source.actual << ' '
              << source.retained << ' ' << qualified << ' ' << entry.worldHistory.known << ' '
              << entry.worldHistory.textUpper << ' ' << entry.checkedRows << ' '
              << entry.domain.constructing_workers << ' ' << entry.domain.calling_threads;
      for (auto owner:entry.worldHistory.owners) binding << ' ' << bool(owner);
      binding << '\n';
      std::ofstream history(std::filesystem::path(dir)/"merge-history.txt",std::ios::app);
      history << entry.mergeOrigin.generation << ' ' << primary.current.generation << ' '
              << worldgen.current.generation << ' ' << successor.current.generation << ' '
              << transition.payload << ' ' << transition.cacheBytes << ' ' << transition.familyUpper
              << ' ' << operation.entry_registry << ' ' << operation.cache_entry_peak << ' '
              << caller.completed << ' ' << transition.Committed(successor) << ' '
              << entry.wrappers.caches << ' ' << bool(transition.prior) << ' '
              << (transition.prior==transition.input) << '\n';
      const auto &p=entry.publications;
      const auto end=UBlockingWorkPump::ReadSource();
      std::ofstream draw(std::filesystem::path(dir)/"pack-progress.txt",std::ios::app);
      draw << progress.epoch << ' ' << end.epoch << ' ' << progress.bytes << ' ' << end.bytes
           << ' ' << progress.calls << ' ' << end.calls << ' ' << progress.frames << ' ' << end.frames << '\n';
      std::ofstream preflight(std::filesystem::path(dir)/"pack-preflight.txt",std::ios::app);
      preflight << profile.upper << ' ' << profile.before.total << ' ' << profile.distinct.total
                << ' ' << profile.live << ' ' << profile.wrappers << ' ' << profile.progress
                << ' ' << profile.library << ' ' << profile.gpu << ' ' << profile.independentCpu
                << ' ' << profile.definitions << ' ' << profile.callbacks << ' ' << profile.shared << '\n';
      std::ofstream join(std::filesystem::path(dir)/"pack-join.txt",std::ios::app);
      join << ready << ' ' << returned << ' ' << operation.coverage << ' ' << operation.Qualified()
           << ' ' << operation.QualifiedPrefix() << ' ' << profile.before.total << ' ' << p.library
           << ' ' << p.cpu << ' ' << p.gpu << ' ' << p.sharedBase << ' ' << entry.otherDefinitions
           << ' ' << entry.callbacks << ' ' << joined << '\n';
      std::ofstream trace(std::filesystem::path(dir) / "pack-call.txt", std::ios::app);
      trace << caller.Complete() << ' ' << operation.QualifiedManifest() << ' '
            << operation.input_extra << ' ' << packs.size();
      for (const auto &row : caller.terms)
        trace << ' ' << row.core << ' ' << row.borrowed << ' ' << row.local << ' '
              << row.registry << ' ' << row.total << ' ' << row.alias << ' '
              << row.world << ' ' << row.forwarded;
      trace << ' ' << bool(outer.selection) << ' ' << bool(outer.ids) << ' ' << bool(outer.text);
      trace << '\n';
    }
  }
  StallStageMark("packs.MergeRegistry.Rebuild");
  core.ActivePackSelection = selection;
  core.ActiveResourcePacksEnabled = selection.AllIds();

  {
    const BlockId bark =
        core.BlockMergeRegistryInstance->LookupBlockName("tree_bark");
    CubatariumLogInfo(
        "Packs",
        "after Rebuild descriptors=" +
            std::to_string(
                core.BlockMergeRegistryInstance->GetCubeDescriptors().size()) +
            " tree_bark_id=" + std::to_string(bark) +
            " objectsPath=" + core.ObjectsPath.string());
  }

  // Refresh registry maps from the rebuilt merge catalog before loading
  // prefabs — otherwise GetPackBlockIdByTypeName can miss names if the
  // world registry was never rebound after MergeRegistry::Rebuild.
  if (core.WorldInstance)
  {
    core.WorldInstance->SetBlockMergeRegistry(core.BlockMergeRegistryInstance);
    if (core.BlockDefinitionsInstance)
    {
      core.BlockMergeRegistryInstance->PopulateBlockDefinitionStorage(
          *core.BlockDefinitionsInstance);
      core.WorldInstance->GetBlockRegistry().SetDefinitions(
          core.BlockDefinitionsInstance);
    }
    core.WorldInstance->GetBlockRegistry().Reload();
    const BlockId bark_via_registry =
        core.WorldInstance->GetBlockRegistry().GetPackBlockIdByTypeName(
            "tree_bark");
    CubatariumLogInfo("Packs",
                      "registry tree_bark_id=" +
                          std::to_string(bark_via_registry));
  }

  StallStageMark("packs.RegistryReload");
  if (core.ObjectLibraryInstance && core.WorldInstance)
  {
    core.ObjectLibraryInstance->LoadMerged(
        core.ObjectsPath, packs, core.WorldInstance->GetBlockRegistry());
    ++construction.prefabs;
    construction.Check();
    core.ObjectLibraryInstance->RebindBlockIds(
        core.WorldInstance->GetBlockRegistry());
    ++construction.rebinds;
    construction.Check();
    if (!core.ObjectLibraryInstance->ValidateCriticalPrefabs())
    {
      CubatariumLogError(
          "Packs",
          "ApplyResourcePacks: decoration prefabs failed validation objectsPath=" +
              core.ObjectsPath.string() + " loadedObjects=" +
              std::to_string(core.ObjectLibraryInstance->ListNames().size()));
      std::cerr << "ApplyResourcePacks: decoration prefabs failed validation"
                << std::endl;
      LastAppliedKey.clear();
      return false;
    }
    core.WorldInstance->SetObjectLibrary(core.ObjectLibraryInstance.get());
  }

  StallStageMark("packs.ObjectLibrary");
  if (core.ItemDefinitionsInstance)
  {
    const auto itemsPath = core.WorkDir / "content" / "items";
    core.ItemDefinitionsInstance->Load(itemsPath.string());
    for (const auto &pack : packs)
    {
      core.ItemDefinitionsInstance->LoadOverlay(
          (pack.Root / "items").string());
    }
    const auto presetsPath =
        core.WorkDir / "content" / "item_visual_presets.json";
    core.ItemDefinitionsInstance->LoadVisualPresets(presetsPath.string());
    LoadThrowTuningFile(
        (core.WorkDir / "content" / "physics" / "throw.json").string());
    if (core.WorldInstance)
    {
      core.WorldInstance->SetItemDefinitionStorage(
          core.ItemDefinitionsInstance.get());
    }
  }

  StallStageMark("packs.Items");
  RebuildBlockTexturesFromMergeRegistry(core);
  ++construction.textures;
  construction.Check();
  StallStageMark("packs.RebuildTextures#1");

  std::cout << "Resource packs: applied " << packs.size() << " pack(s)";
  for (const auto &p : packs)
  {
    std::cout << " [" << p.Id << "]";
  }
  std::cout << " ("
            << core.BlockMergeRegistryInstance->GetCubeDescriptors().size()
            << " block types)" << std::endl;

  if (core.WorldInstance)
  {
    // The textures were just rebuilt from this very catalog. Rebuild them a
    // second time only if the registry change actually replaced the block
    // definitions (this used to run unconditionally and cost as much as the
    // first pass).
    const auto catalog_before =
        core.BlockDefinitionsInstance->GetCatalogSnapshot();
    refresh();
    StallStageMark("packs.OnBlockRegistryChanged");
    if (core.BlockDefinitionsInstance->GetCatalogSnapshot() != catalog_before)
    {
      RebuildBlockTexturesFromMergeRegistry(core);
      ++construction.textures;
      construction.Check();
      StallStageMark("packs.RebuildTextures#2");
    }
  }
  {
    CatalogLoaderCalls calls(CatalogLoaderCalls::Source::Creature);
    ReloadCreatureCatalog(core, packs);
    construction.models=calls.Count();
    construction.valid=construction.valid && calls.Known();
    construction.Check();
  }
  StallStageMark("packs.ReloadCreatureCatalog");
  std::string fingerprint;
  if (core.BlockMergeRegistryInstance)
  {
    fingerprint = core.BlockMergeRegistryInstance->ComputeCatalogFingerprint();
    if (core.WorldInstance)
    {
      core.WorldInstance->SetCatalogFingerprint(fingerprint);
    }
  }

  if (!ValidateMergedCatalog(*core.BlockMergeRegistryInstance, selection))
  {
    CubatariumLogError("Packs", "ApplyResourcePacks: ValidateMergedCatalog failed");
    LastAppliedKey.clear();
    return false;
  }
  LastAppliedKey = key;
  LastAppliedFingerprint = fingerprint;

  StallStageMark("packs.Validate");
  construction.success=true;
  return true;
}

void UResourcePackBootstrap::ReloadCreatureCatalog(
    UCore &core, const std::vector<ResourcePackManifest> &packs)
{
  if (!core.WorldInstance || !core.CreatureTextureStorageInstance)
  {
    return;
  }
  auto defs = core.WorldInstance->GetCreatureDefinitionStorage();
  if (!defs)
  {
    return;
  }
  if (ApplyCreaturePackOverlays(
      *defs, *core.CreatureTextureStorageInstance,
      core.WorldInstance->GetSkinDefinitionStorage().get(),
      CreatureModelsRoot(core.WorkDir) / "creatures", CreatureModelsRoot(core.WorkDir) / "skins",
      packs))
    core.WorldInstance->OnCreatureCatalogChanged();
}

void UResourcePackBootstrap::ApplyResourcePacksAfterWorldDataLoaded(UCore &core)
{
  ResourcePackSelection selection;
  selection.Primary = core.WorldInstance->GetResourcePacksPrimary();
  selection.Secondary = core.WorldInstance->GetResourcePacksSecondary();
  selection.WorldgenOwner = core.WorldInstance->GetWorldgenOwnerPackId();
  if (selection.Primary.empty())
  {
    selection.Primary = core.WorldInstance->GetResourcePacksEnabled();
  }
  if (selection.Primary.empty())
  {
    selection = core.GetDefaultResourcePackSelection();
    core.WorldInstance->SetResourcePackSelection(
        selection.Primary, selection.Secondary, selection.WorldgenOwner);
  }
  const std::string storedFingerprint =
      core.WorldInstance->GetCatalogFingerprint();
  ApplyResourcePacks(core, selection, {nullptr, nullptr, &storedFingerprint});
  if (core.BlockMergeRegistryInstance && !storedFingerprint.empty())
  {
    const std::string currentFingerprint =
        core.BlockMergeRegistryInstance->ComputeCatalogFingerprint();
    if (storedFingerprint != currentFingerprint)
    {
      std::cerr << "WARNING: block catalog fingerprint mismatch for world '"
                << core.WorldInstance->GetWorldName()
                << "'. Blocks/textures may not match the saved terrain."
                << std::endl;
    }
  }
}

} // namespace cutum
