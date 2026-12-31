#pragma once
#include "App/CatalogApplyEntry.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/MergeRebuildOperationSource.h"

namespace cutum
{
// The two selection setters intentionally advance the idle registry stamp.
// The registry lock then owns the handoff through both manifest phases.
struct PackMergeTransition
{
  using Kind=MutableMergeSourceCertificate::Kind;
  uintptr_t registry{},prior{},input{};
  uint64_t generation{},priorGeneration{},inputGeneration{};
  size_t payload{},cacheBytes{},familyUpper{};

  static PackMergeTransition Prepare(const CatalogApplyEntry &entry,uintptr_t registryId,
      const BlockMergeInputFamilySnapshot &primary,const BlockMergeInputFamilySnapshot &worldgen,
      uintptr_t inputId,const PlaceholderRetainedSourceSnapshot &cache) noexcept
  {
    const auto &start=entry.mergeOrigin;
    const auto &a=primary.current,&b=worldgen.current;
    if (!registryId || start.registry!=registryId || !inputId || start.generation>UINT64_MAX-3 ||
        !a.Qualified() || !b.Qualified() || a.kind!=Kind::Primary || b.kind!=Kind::Worldgen ||
        a.generation!=start.generation+1 || b.generation!=start.generation+2 ||
        a.primary_payload_upper!=b.primary_payload_upper || !cache.known || cache.overflow ||
        primary.cache_identity!=start.child || worldgen.cache_identity!=start.child) return {};
    const bool separate=start.child && start.child!=inputId;
    if (entry.wrappers.caches!=(separate ? 2u : 1u)) return {};
    for (size_t i=0;i<entry.wrappers.caches;++i)
    {
      if (i && start.caches[0]==start.caches[i]) return {};
      if (start.caches[i]==inputId)
      {
        if (start.revisions[i]!=cache.generation) return {};
      }
      else if (!separate || start.caches[i]!=start.child ||
               start.revisions[i]!=start.childGeneration) return {};
    }
    const auto &old=worldgen.cache;
    if (start.child && (!primary.cache.known || primary.cache.overflow || !old.known || old.overflow ||
        primary.cache.generation!=start.childGeneration || old.generation!=start.childGeneration ||
        primary.cache.structural_heap_upper!=old.structural_heap_upper ||
        primary.cache.pixel_heap_upper!=old.pixel_heap_upper ||
        (!separate && (old.generation!=cache.generation ||
         old.structural_heap_upper!=cache.structural_heap_upper || old.pixel_heap_upper!=cache.pixel_heap_upper))))
      return {};
    NameStorageEnvelope sum{cache.structural_heap_upper,true,false};
    NameStorageAdd(sum,cache.pixel_heap_upper);
    if (separate)
    {
      NameStorageAdd(sum,old.structural_heap_upper);
      NameStorageAdd(sum,old.pixel_heap_upper);
    }
    const auto bytes=sum.requested;
    NameStorageAdd(sum,b.Qualified());
    const auto &family=entry.profile.families[static_cast<size_t>(CatalogInputFamily::BlockMerge)];
    if (sum.overflow || !sum.supported || !family.supported || family.overflow ||
        entry.profile.supplied_families!=CatalogOwnerProfileBinding::AllFamilies) return {};
    return {registryId,start.child,inputId,b.generation,start.childGeneration,cache.generation,
            b.Qualified(),bytes,(std::max)(family.requested_heap_upper,sum.requested)};
  }

  bool Matches(const MergeManifestAdmission &phase) const noexcept
  {
    return familyUpper && phase.registry==registry && phase.generation==generation &&
        phase.entry_registry==payload && phase.prior_cache==prior && phase.input_cache==input &&
        phase.prior_generation==priorGeneration && phase.input_generation==inputGeneration &&
        (phase.phase!=MergeManifestPhase::ActiveAssignment || phase.cache_domain==cacheBytes);
  }
  bool Committed(const BlockMergeInputFamilySnapshot &end) const noexcept
  {
    return familyUpper && end.current.Qualified() && end.current.kind==Kind::Rebuild &&
        end.current.generation==generation+1 && end.cache_identity==input &&
        end.cache.known && !end.cache.overflow && end.cache.generation>=inputGeneration;
  }
};
}
