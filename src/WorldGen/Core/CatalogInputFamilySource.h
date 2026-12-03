#pragma once
#include "WorldGen/Core/CatalogOwnerProfileBinding.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include <array>
#include <cstdint>
#include <memory>
namespace cutum
{
struct CatalogInputSourceStamp
{
  uint64_t revision{},child_revision{};uintptr_t child_identity{};
  bool operator==(const CatalogInputSourceStamp &v) const noexcept
  {return revision==v.revision&&child_revision==v.child_revision&&child_identity==v.child_identity;}
};
struct CatalogInputSourceObservation
{
  CatalogInputSourceStamp stamp;
  RetainedCatalogEnvelope payload;
};
inline RetainedCatalogEnvelope ComposeBlockMergeInputPayload(size_t root,size_t child,bool known,bool overflow) noexcept
{
  NameStorageEnvelope n{root,known&&!overflow,overflow};NameStorageAdd(n,child);
  return {n.requested,0,n.supported&&!n.overflow,n.overflow};
}
class CatalogInputVersionSource;
inline CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &root);

// One typed input version,not a declaration of the whole live-owner domain.
// No strong payload lease or allocation history is retained. The weak key is
// control identity only;callers keep their actual typed inputs quiescent for
// capture/validation/binding. Arbitrary invalid alias pointers are not inputs.
class CatalogInputVersionSource
{
  friend CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &);
  std::weak_ptr<const void> Control;
  const void *Target{};
  CatalogInputFamily Family{CatalogInputFamily::Count};
  CatalogInputSourceObservation Captured;
  CatalogInputSourceObservation (*Reader)(const void *){};
  static CatalogInputSourceObservation ReadMerge(const void *p)
  {
    const auto s=static_cast<const UBlockMergeRegistry *>(p)->GetInputFamilySourceSnapshot();
    const bool child=bool(s.cache_identity);
    NameStorageEnvelope cache{s.cache.structural_heap_upper,!child||s.cache.known,s.cache.overflow};
    if(child)NameStorageAdd(cache,s.cache.pixel_heap_upper);
    CatalogInputSourceObservation out;out.stamp={s.current.generation,child?s.cache.generation:0,s.cache_identity};
    out.payload=ComposeBlockMergeInputPayload(s.current.retained_payload_upper,child?cache.requested:0,
      s.current.known&&(!child||cache.supported),s.current.overflow||(child&&cache.overflow));return out;
  }
  void CaptureBlockMerge(const std::shared_ptr<const UBlockMergeRegistry> &root)
  {
    if(!root)return;Control=root;Target=root.get();Family=CatalogInputFamily::BlockMerge;Reader=ReadMerge;Captured=Reader(Target);
  }
public:
  CatalogInputFamily InputFamily() const noexcept {return Family;}
  const void *ObjectIdentity() const noexcept {return Target;}
  CatalogInputSourceStamp Stamp() const noexcept {return Captured.stamp;}
  bool SameControl(const CatalogInputVersionSource &other) const noexcept
  {return !Control.owner_before(other.Control)&&!other.Control.owner_before(Control);}
  RetainedCatalogEnvelope Current(const CatalogInputSourceStamp &expected) const
  {
    auto owner=Control.lock();if(!Reader||!owner||owner.get()!=Target||!(expected==Captured.stamp))return {};
    const auto now=Reader(owner.get());
    if(!(now.stamp==Captured.stamp)||!now.payload.supported||now.payload.overflow||
      !Captured.payload.supported||Captured.payload.overflow||now.payload.requested_heap_upper!=Captured.payload.requested_heap_upper)
      return {0,0,false,now.payload.overflow||Captured.payload.overflow};
    return now.payload;
  }
  RetainedCatalogEnvelope Current() const {return Current(Captured.stamp);}
};
inline CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &root)
{
  CatalogInputVersionSource out;
  out.CaptureBlockMerge(root); // Actual typed per-version source capture.
  return out;
}

// Bounded stack metadata for one selected input version per named family.
// The producer factories establish tags;caller-supplied scalar maxima do not.
// Admission of every live root/version and object/control term is A03/A04.
class CatalogSourcedInputProfiles
{
  std::array<CatalogInputVersionSource,static_cast<size_t>(CatalogInputFamily::Count)> Profiles;
  uint64_t Members{};bool Conflict{},SourceOverflow{};
public:
  enum class Result {Added,Alias,Rejected};
  Result Add(CatalogInputFamily expected,const CatalogInputVersionSource &source)
  {
    const auto i=static_cast<size_t>(expected);
    const auto now=source.Current();SourceOverflow=SourceOverflow||now.overflow;
    if(i>=Profiles.size()||source.InputFamily()!=expected||!now.supported){Conflict=true;return Result::Rejected;}
    const auto bit=uint64_t{1}<<i;
    if(Members&bit){const auto &old=Profiles[i];
      if(old.ObjectIdentity()==source.ObjectIdentity()&&old.SameControl(source)&&old.Stamp()==source.Stamp()&&old.Current().supported)
        return Result::Alias;
      Conflict=true;return Result::Rejected;}
    for(size_t j=0;j<Profiles.size();++j)if((Members&(uint64_t{1}<<j))&&
      (Profiles[j].ObjectIdentity()==source.ObjectIdentity()||Profiles[j].SameControl(source))){Conflict=true;return Result::Rejected;}
    Profiles[i]=source;Members|=bit;return Result::Added;
  }
  uint64_t CurrentFamilies() const
  {
    if(Conflict)return 0;uint64_t out=0;
    for(size_t i=0;i<Profiles.size();++i)if((Members&(uint64_t{1}<<i))&&Profiles[i].Current().supported)out|=uint64_t{1}<<i;
    return out;
  }
  bool SupplyCurrent(CatalogOwnerProfileBinding &binding,bool *overflow=nullptr) const
  {
    binding.supplied_families=0;binding.families={};if(overflow)*overflow=SourceOverflow;if(Conflict)return false;
    for(size_t i=0;i<Profiles.size();++i)if(Members&(uint64_t{1}<<i)){
      const auto now=Profiles[i].Current();if(overflow)*overflow=*overflow||now.overflow;if(!now.supported||now.overflow)return false;
      binding.Supply(static_cast<CatalogInputFamily>(i),now);}
    return binding.supplied_families==CatalogOwnerProfileBinding::AllFamilies;
  }
};
inline CatalogCandidateEnvelope BindSourcedCatalogOwnerProfiles(const CatalogOwnerSourceEnvelope &counts,
    const CatalogOwnerProfileBinding &owner_rows,const CatalogSourcedInputProfiles &inputs,
    const RetainedCatalogEnvelope &actual_union,size_t new_source_requests,
    bool new_source_supported=true,bool new_source_overflow=false)
{
  auto binding=owner_rows;
  bool overflow=false;
  if(!inputs.SupplyCurrent(binding,&overflow))return {0,0,false,overflow||new_source_overflow};
  return BindCatalogOwnerProfiles(counts,binding,actual_union,new_source_requests,new_source_supported,new_source_overflow);
}
} // namespace cutum
