#pragma once
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"
#include "WorldGen/Core/WorldGenVersionBounds.h"
#include <optional>
#include <algorithm>

namespace cutum
{
// Borrow the producer's version records for a single stable owner-thread
// operation. A record is weak. Only the real holder keeps a version alive.
// No global registry, fixed version limit or historical high-water mark.
enum class CatalogHolder { Escaped, Callback, Construction };
struct CatalogHeldInput
{
  CatalogInputVersionSource source;
  CatalogHolder holder;
};

struct CatalogInputHistory
{
  using Family=CatalogInputFamily;
  using CurrentInputs=std::array<CatalogInputVersionSource,static_cast<size_t>(Family::Count)>;
  CatalogOwnerProfileBinding binding;
  CatalogOwnerSourceDomain domain;
  size_t escaped{},callbacks{},construction{},aliases{};

  // The range covers additional owners only. An existing member, active
  // publication or job must not be charged again for a borrowed alias.
  // Never infer caller, history or owner-row coverage from a complete mask
  // of input families. Those require independent admission evidence.
  template<class Range>
  static std::optional<CatalogInputHistory> Read(const CurrentInputs &current,
      const Range &extra,const CatalogOwnerSourceDomain &members)
  {
    CatalogInputHistory out;
    out.domain=members;
    // A previous publication can remain readable while a callback owns it.
    // Verify that the selected active pack and features have not rotated.
    const auto active=[&](const CatalogInputVersionSource &now) {
      const auto &prior=current[static_cast<size_t>(now.InputFamily())];
      return prior.SameObjects(now) && prior.SameControl(now) && prior.Stamp()==now.Stamp();
    };
    const auto pack=ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot());
    const auto features=ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),
                                                   UWorldGenRefs::GetInputSourceSnapshot());
    if (pack.InputFamily()!=Family::PackRegistry || features.InputFamily()!=Family::FeaturesRefs ||
        !active(pack) || !active(features)) return std::nullopt;
    CatalogSourcedInputProfiles selected;
    for (size_t i=0;i<current.size();++i)
      if (selected.Add(Family(i),current[i])!=CatalogSourcedInputProfiles::Result::Added)
        return std::nullopt;
    if (!selected.SupplyCurrent(out.binding)) return std::nullopt;

    // Compare identity and control, never just names or payload sizes.
    // The short extra-owner range needs no allocation or owning copies.
    for (size_t i=0;i<extra.size();++i)
    {
      const auto &entry=extra[i];
      const auto &source=entry.source;
      const auto family=source.InputFamily();
      const auto index=static_cast<size_t>(family);
      if (index>=current.size() || entry.holder>CatalogHolder::Construction) return std::nullopt;
      const auto payload=source.Current();
      if (!payload.supported || payload.overflow) return std::nullopt;
      const auto same=[&](const CatalogInputVersionSource &other) {
        return family==other.InputFamily() && source.SameObjects(other) &&
               source.SameControl(other) && source.Stamp()==other.Stamp();
      };
      bool duplicate=false;
      for (const auto &primary:current)
      {
        if (!source.SharesIdentity(primary)) continue;
        if (!same(primary)) return std::nullopt;
        duplicate=true;
      }
      for (size_t j=0;j<extra.size();++j)
      {
        if (j==i || !source.SharesIdentity(extra[j].source)) continue;
        if (!same(extra[j].source)) return std::nullopt;
        // A constructor wins over callback and escaped aliases regardless
        // of traversal order. Equal roles use the first occurrence.
        if (extra[j].holder>entry.holder || (extra[j].holder==entry.holder && j<i))
          duplicate=true;
      }
      if (duplicate) {++out.aliases;continue;}
      auto &maximum=out.binding.families[index];
      maximum.requested_heap_upper=std::max(maximum.requested_heap_upper,payload.requested_heap_upper);
      // Decoder requests are already in the transitive payload, just as
      // managed documents already include their retirement arena.
      maximum.decoder_request_bytes=std::max(maximum.decoder_request_bytes,payload.decoder_request_bytes);
      auto &slots=entry.holder==CatalogHolder::Construction ? out.construction :
                  entry.holder==CatalogHolder::Callback ? out.callbacks : out.escaped;
      if (!Add(slots,family==Family::FeaturesRefs ? 2 : 1)) return std::nullopt;
    }
    auto &d=out.domain;
    if (!Add(d.escaped_root_slots,out.escaped) || !Add(d.escaped_root_slots,out.callbacks) ||
        !Add(d.construction_root_slots,out.construction) || BoundCatalogOwnerSource(d).overflow)
      return std::nullopt;
    const auto text=BoundCatalogRuntimeTextCopies(d);
    if (text.overflow) return std::nullopt;
    out.binding.runtime_text_copies=text.copies;
    out.binding.registry_name_threads=text.name_threads;
    return out;
  }
  // Application path. The extra range contains only holders outside the
  // queue and worker slots counted by members. Preserve all coverage flags.
  template<class Range>
  static std::optional<CatalogInputHistory> ReadObserved(const CurrentInputs &current,
      const Range &extra,const CatalogOwnerSourceDomain &members)
  {
    auto result=Read(current,extra,members);
    if (!result) return std::nullopt;
    const auto bounds=WorldGenVersionBounds::Read();
    if (!bounds) return std::nullopt;
    result->binding.detached_diagnostic_bytes=bounds->detachedBytes;
    // Untyped external slots have no identity to disprove an overlap.
    if (members.escaped_root_slots && (bounds->detachedRegistries || bounds->detachedImages))
      return std::nullopt;
    result->binding.detached_registry_bytes=bounds->registryBytes;
    result->binding.detached_image_bytes=bounds->imageBytes;
    auto &families=result->binding.families;
    auto &pack=families[static_cast<size_t>(Family::PackRegistry)];
    auto &pair=families[static_cast<size_t>(Family::FeaturesRefs)];
    pack.requested_heap_upper=std::max(pack.requested_heap_upper,bounds->packBytes);
    pack.decoder_request_bytes=std::max(pack.decoder_request_bytes,bounds->decoderBytes);
    pair.requested_heap_upper=std::max(pair.requested_heap_upper,bounds->pairBytes);
    return result;
  }
private:
  static bool Add(size_t &n,size_t delta)
  {
    if (delta>SIZE_MAX-n) return false;
    n+=delta;
    return true;
  }
};
}
