#pragma once
#include "App/ApplicationActionLifetime.h"
#include "App/CatalogCallbackOwners.h"
#include "World/Core/CatalogWorldHistory.h"
#include "Diagnostics/MemoryAccounting/LiveCatalogCharge.h"
#include "Diagnostics/MemoryAccounting/CatalogWrapperCharge.h"
#include "Diagnostics/MemoryAccounting/CatalogOwnerProfileBinding.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Core/Jobs/CatalogThreadLifetime.h"
#include <string_view>

namespace cutum
{
class UCore;

// RefreshBlockRegistry can create the two mesh pools on first use. A
// replacement or unrelated launch invalidates the original thread domain.
struct CatalogRefreshPools
{
  struct Slot {const void *pool{}; size_t workers{};};
  std::array<Slot,2> slots{};
  CatalogThreadLifetime threads{CatalogThreadLifetime::Read()};
  bool known{true};
  template<class T> void Pool(std::string_view kind,const T &pool,size_t cap)
  {
    const bool mesh=kind=="mesh";
    auto &slot=slots[mesh ? 0 : 1];
    const auto workers=pool.GetWorkerCount();
    if ((!mesh && kind!="capture") || cap!=(mesh ? 8u : 1u) || slot.pool ||
        !workers || workers>cap) {known=false;return;}
    slot={&pool,workers};
  }
  bool Extends(const CatalogRefreshPools &before,uint64_t epoch) const
  {
    if (!known || !before.known || !threads.known || !before.threads.known ||
        !threads.callers || threads.callers!=before.threads.callers ||
        before.threads.epoch!=epoch || threads.epoch<epoch ||
        threads.workers<before.threads.workers ||
        (slots[0].pool && slots[0].pool==slots[1].pool)) return false;
    size_t launched{},added{};
    for (size_t i=0;i<slots.size();++i)
    {
      const auto &old=before.slots[i], &now=slots[i];
      if (old.pool && (old.pool!=now.pool || old.workers!=now.workers)) return false;
      if (!old.pool && now.pool) {++launched;added+=now.workers;}
    }
    return threads.epoch-epoch==launched && threads.workers-before.threads.workers==added;
  }
};

// Current terms only. No owning handles survive the launcher traversal.
// The first Apply runs during LoadConfig, before GUI and catalog publication.
struct CatalogApplyEntry
{
  enum class Source { Missing, Bootstrap, Incomplete, Members };
  Source source{Source::Missing};
  WorldGenBuildLifetime::State builds;
  uint64_t threadEpoch{};
  CatalogOwnerProfileBinding profile;
  CatalogWorldHistory worldHistory;
  uint64_t checkedRows{};
  struct MergeOrigin
  {
    uintptr_t registry{},child{};
    uint64_t generation{},childGeneration{};
    std::array<uintptr_t,2> caches{};
    std::array<uint64_t,2> revisions{};
  } mergeOrigin;
  CatalogOwnerSourceDomain domain;
  std::array<size_t,static_cast<size_t>(CatalogOwnerRow::Count)> slots{};
  size_t total{}, callbacks{};
  std::array<uint64_t,8> revisions{};
  size_t definitions{}, gpuDefinition{}, otherDefinitions{};
  struct Publications
  {
    std::array<uint64_t,4> versions{};
    std::array<uintptr_t,4> identities{};
    size_t library{},cpu{},gpu{};
    bool sharedBase{};
  } publications;
  ExecutingApplicationAction::PackSources actionPacks;
  CatalogCallbackOwners callbackOwners;
  LiveCatalogCharge live;
  struct External
  {
    size_t packs{},features{},refs{},registries{},images{},diagnostics{},documents{};
    size_t parentAliases{},detachedAliases{};
    bool Matches(const LiveCatalogCharge &charge,size_t slots,size_t capacity) const
    {
      if (!packs || !features || !refs || packs-1>capacity || features-1>capacity ||
          refs-1>capacity || registries>capacity-(packs-1) || images>capacity-(packs-1) ||
          diagnostics>capacity-(features-1)) return false;
      return parentAliases==slots && parentAliases<packs && detachedAliases<=registries &&
          bool(registries)==bool(charge.registries) && bool(images)==bool(charge.images) &&
          bool(diagnostics)==bool(charge.diagnostics) && bool(documents)==bool(charge.documentFactories) &&
          charge.Total()!=0;
    }
  } external;
  CatalogWrapperCharge wrappers;
  bool separateDefinition{};
  unsigned stage{};

  // Checked against the actual launcher world. The thread and text rows
  // are factors, not additional retained roots. No admission flags are set.
  struct ProducerCounts
  {
    size_t generation{},mesh{},capture{},relight{},io{},weakBytes{};
  } producers;
  template<class Workers>
  bool RowsMatch(const Workers &w,uint64_t *coverage=nullptr) const
  {
    if (coverage) *coverage=0;
    const auto &d=domain;
    const auto o=BoundCatalogOwnerSource(d);
    const auto text=BoundCatalogRuntimeTextCopies(d);
    const auto weak=BoundPipelineWeakShells(o.thread_upper,true,true);
    const auto threads=CatalogThreadLifetime::Read();
    const auto &p=producers;
    const auto &by=w.workersByPool;
    if (o.overflow || text.overflow || !weak.supported || weak.overflow ||
        !d.completed_capacities_positive || !d.thread_domain_known || !d.calling_threads ||
        !threads.known || threads.epoch!=threadEpoch || threads.callers!=d.calling_threads ||
        threads.workers!=d.pool_workers+d.constructing_workers || !CatalogThreadLifetime::Calling() ||
        p.weakBytes!=weak.requested_upper || profile.registry_name_threads!=text.name_threads ||
        profile.runtime_text_copies!=text.copies || profile.supplied_families!=CatalogOwnerProfileBinding::AllFamilies ||
        profile.detached_diagnostic_bytes!=live.diagnostics ||
        profile.detached_registry_bytes!=live.registries || profile.detached_image_bytes!=live.images ||
        !builds.Idle() || d.construction_root_slots || d.worlds!=1 || d.world_memos!=1 ||
        !d.resource_roots || !wrappers.Total(d.resource_roots) || !actionPacks.Covered(callbacks))
      return false;
    const auto &documents=profile.families[static_cast<size_t>(CatalogInputFamily::ManagedFiles)];
    for (const auto &family:profile.families) if (!family.supported || family.overflow) return false;
    if (!live.Total() || documents.requested_heap_upper!=live.documents+live.documentFactories ||
        p.generation>4 || p.mesh>8 || p.capture>1 || p.relight>4 || p.io>6 || w.cooperative>4 ||
        p.generation!=by[0] || p.mesh!=by[1] || p.capture!=by[2] || p.relight!=by[3] ||
        by[4]>4 || by[5]>1 || by[6]>1 || p.io!=by[4]+by[5]+by[6] || w.cooperative!=by[7] ||
        p.generation+p.mesh+p.capture+p.relight+p.io+w.cooperative!=w.workers ||
        bool(p.mesh)!=bool(w.mesh_capacity) || bool(p.relight)!=bool(w.relight_capacity) ||
        w.worlds!=d.worlds || w.workers!=d.pool_workers || w.work_limit!=d.shared_work_slots ||
        w.cooperative!=d.cooperative_workers || w.scheduling!=d.cooperative_scheduling_locals ||
        w.mesh_returned>SIZE_MAX-w.mesh_capacity || w.relight_returned>SIZE_MAX-w.relight_capacity ||
        w.mesh_capacity+w.mesh_returned!=d.mesh_completed_slots ||
        w.relight_capacity+w.relight_returned!=d.relight_completed_slots ||
        w.receipt_limit!=d.save_receipts || w.sessions!=d.cooperative_sessions ||
        d.persistence_owners!=d.worlds || !w.Domain()) return false;

    // Independent row-by-row comparison prevents compensating changes
    // between different producers from preserving a valid-looking sum.
    const decltype(slots) expected{
      3,d.resource_roots,2*d.worlds,external.parentAliases,
      4*w.work_limit,11*o.thread_upper,0,0,
      4*(3*w.cooperative+w.scheduling),2*d.mesh_completed_slots,d.relight_completed_slots,
      2*d.installed_fields+d.world_memos,d.mesh_geometry_cells+d.mesh_light_cells+2*d.binding_leases,
      d.capture_snapshots+2*(d.awaiting_results+d.pending_gpu),2*d.backend_leases,d.no_surface_proofs,
      w.receipt_limit+w.worlds+w.sessions,0};
    if (total!=o.catalog_root_slots) return false;
    uint64_t checked{};
    for (size_t i=0;i<slots.size();++i)
    {
      if (expected[i]!=slots[i]) return false;
      checked|=uint64_t{1}<<i;
    }
    if (coverage) *coverage=checked;
    return true;
  }

  using Kind=WorldGenBuildLifetime::Kind;
  bool MatchesConstruction(bool merging, bool merged, unsigned prefabs=0,
                           unsigned rebinds=0, unsigned textures=0, bool retired=false,
                           uint32_t packs=0, uint32_t models=0, uint64_t refreshEpoch=0) const
  {
    if ((source != Source::Members && source != Source::Bootstrap) || !builds.Idle()) return false;
    if (prefabs>1 || rebinds>prefabs || textures>2 || (textures && prefabs!=rebinds) ||
        (!merged && (prefabs || textures || models)) || (merging && (merged || retired || packs)) ||
        packs>2 || (models && !textures)) return false;
    const auto now=WorldGenBuildLifetime::Read();
    const auto threads=CatalogThreadLifetime::Read();
    const uint64_t transitions=1+retired+merging+2*(uint64_t(models)+packs+merged+prefabs+rebinds+2*textures);
    if (!now.SameInterval(builds) || now.depth!=unsigned(!retired)+unsigned(merging) ||
        (retired && now.applyExit!=now.candidateRevision) ||
        now.revision<=builds.revision ||
        now.revision-builds.revision!=transitions ||
        !threads.known || (refreshEpoch ? refreshEpoch : threadEpoch)!=threads.epoch ||
        !CatalogThreadLifetime::Calling()) return false;
    for (size_t i=0;i<now.active.size();++i)
    {
      const auto kind=static_cast<Kind>(i);
      const unsigned starts=kind==Kind::Apply ? 1 : kind==Kind::Merge ? (merging || merged) :
          kind==Kind::Pack ? packs : kind==Kind::Managed ? models :
          kind==Kind::Prefabs ? prefabs : kind==Kind::Rebind ? rebinds :
          (kind==Kind::Textures || kind==Kind::Publish) ? textures : 0;
      const bool active=(kind==Kind::Apply && !retired) || (kind==Kind::Merge && merging);
      if (now.active[i]!=size_t(active) || now.started[i]<builds.started[i] ||
          now.started[i]-builds.started[i]!=starts) return false;
    }
    return true;
  }
  bool MatchesApply(bool mergeReturned) const {return MatchesConstruction(false,mergeReturned);}
  bool SoleApply() const { return MatchesApply(false); }
};

// The launcher owns the referenced handles until this scope retires. A
// worker, nested launcher or unrelated core cannot borrow the outer view.
class CatalogApplyScope
{
  inline static thread_local const CatalogApplyScope *Current{};
  const CatalogApplyScope *previous{Current};
  const UCore *core;
  const void *view;
  using Reader=bool (*)(const void *,CatalogApplyEntry &);
  using Validator=bool (*)(const void *,const CatalogApplyEntry &);
  Reader reader;
  Validator validator;
public:
  CatalogApplyScope(const UCore &owner,const void *roots,Reader read,Validator validate=nullptr)
      :core(&owner),view(roots),reader(read),validator(validate) { Current=this; }
  ~CatalogApplyScope() { Current=previous; }
  CatalogApplyScope(const CatalogApplyScope &)=delete;
  CatalogApplyScope &operator=(const CatalogApplyScope &)=delete;
  static bool ResourcesCurrent(const UCore &owner,const CatalogApplyEntry &entry)
  {
    const auto *scope=Current;
    return scope && !scope->previous && scope->core==&owner && scope->view && scope->validator &&
        (entry.source==CatalogApplyEntry::Source::Bootstrap || entry.source==CatalogApplyEntry::Source::Members) &&
        scope->validator(scope->view,entry);
  }
  static CatalogApplyEntry Read(const UCore &owner)
  {
    const auto *scope=Current;
    if (!scope || scope->previous || scope->core!=&owner || !scope->view || !scope->reader ||
        !CatalogThreadLifetime::Calling()) return {};
    CatalogApplyEntry entry;
    entry.builds=WorldGenBuildLifetime::Read();
    entry.source=CatalogApplyEntry::Source::Incomplete;
    if (!entry.builds.Idle()) return entry;
    try
    {
      if (scope->reader(scope->view,entry) && entry.builds.Current()) return entry;
    }
    catch (const std::bad_alloc &) { /* Missing observation cannot grant admission. */ }
    const auto stage=entry.stage;
    entry={};
    entry.stage=stage;
    entry.source=CatalogApplyEntry::Source::Incomplete;
    return entry;
  }
};
}
