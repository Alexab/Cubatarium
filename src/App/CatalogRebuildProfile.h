#pragma once
#include "App/PackRebuildCaller.h"

namespace cutum
{
// The launcher has one world and one synchronous Apply caller. This is a
// source envelope for that interval, never a memory reservation or RSS limit.
struct CatalogRebuildProfile
{
  using Family=CatalogInputFamily;
  using Binding=CatalogOwnerProfileBinding;
  size_t retained{},registry{},text{},world{},actual{},slots{};
  uint64_t rows{},families{};

  static CatalogRebuildProfile Prepare(const CatalogApplyEntry &entry,
      const PackRebuildCaller::CallerProfile &caller,const PackMergeTransition &merge,
      bool current) noexcept
  {
    auto domain=entry.domain;
    auto profile=entry.profile;
    const auto &h=entry.worldHistory;
    if (!current || !caller.upper || !merge.familyUpper || !h.known ||
        h.owners[CatalogWorldHistory::Template]!=entry.callbackOwners.world ||
        !entry.callbackOwners.world || h.owners[CatalogWorldHistory::Generator]!=entry.callbackOwners.generator ||
        bool(h.owners[CatalogWorldHistory::Plan])!=bool(domain.cooperative_sessions) ||
        (entry.producers.generation && !h.owners[CatalogWorldHistory::Streaming]) ||
        h.revision!=entry.revisions[6] || !h.revision || !entry.builds.Idle() ||
        domain.worlds!=1 || domain.calling_threads!=1 || domain.constructing_workers ||
        domain.construction_root_slots || entry.checkedRows!=Binding::AllRows ||
        profile.supplied_families!=Binding::AllFamilies || profile.runtime_history_known ||
        profile.covered_rows || !entry.live.Total() || !caller.actions.Covered(caller.callbacks))
      return {};
    auto &m=profile.families[static_cast<size_t>(Family::BlockMerge)];
    auto &runtime=profile.families[static_cast<size_t>(Family::RuntimeText)];
    const auto &world=profile.families[static_cast<size_t>(Family::WorldInputs)];
    if (world.requested_heap_upper!=h.worldBytes || merge.familyUpper<m.requested_heap_upper ||
        merge.cacheBytes>SIZE_MAX-merge.payload || merge.familyUpper<merge.payload+merge.cacheBytes)
      return {};
    // Validate the updated registry against the two setter generations.
    // Other versions and job reservations came from the idle projection.
    m.requested_heap_upper=merge.familyUpper;
    runtime.requested_heap_upper=(std::max)(runtime.requested_heap_upper,h.textUpper);
    const auto copies=BoundCatalogRuntimeTextCopies(domain);
    if (copies.overflow || copies.copies!=profile.runtime_text_copies ||
        copies.name_threads!=profile.registry_name_threads) return {};
    domain.caller_domain_known=true;
    domain.source_profile_known=true;
    const auto counts=BoundCatalogOwnerSource(domain);
    if (!counts.supported || counts.overflow || counts.catalog_root_slots!=entry.total) return {};
    profile.covered_rows=entry.checkedRows;
    profile.runtime_history_known=true;
    // Caller includes the world's owner label. The registry and cache are
    // the same entry subsequently charged by the operation receipt.
    const auto label=h.requests[CatalogWorldHistory::Template][3];
    if (label>h.textUpper || label>caller.distinct.world) return {};
    RetainedCatalogEnvelope actual{caller.upper,0,true,false};
    const auto registry=merge.payload+merge.cacheBytes;
    for (auto part:{registry,h.worldBytes,h.textUpper-label})
      detail::CandidateAdd(actual.requested_heap_upper,part,actual.overflow);
    const auto bound=BindCatalogOwnerProfiles(counts,profile,actual,0);
    if (!bound.supported || bound.overflow || bound.requested_heap_upper<actual.requested_heap_upper)
      return {};
    return {bound.requested_heap_upper,registry,runtime.requested_heap_upper,h.worldBytes,
            actual.requested_heap_upper,entry.total,profile.covered_rows,profile.supplied_families};
  }

  size_t Complete(const MergeRebuildOperationReceipt &op,size_t joined) const noexcept
  {
    const auto operation=op.Qualified();
    if (!retained || !joined || !operation || operation<registry || retained<registry ||
        op.entry_registry>registry || op.cache_entry_peak!=registry-op.entry_registry ||
        operation>SIZE_MAX-(retained-registry)) return 0;
    const auto total=retained-registry+operation;
    return total>=joined ? total : 0;
  }
};
}
