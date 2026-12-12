#pragma once
#include "WorldGen/Core/WorldGenPublicationHistory.h"
#include "WorldGen/Core/WorldGenBuildLifetime.h"
#include "WorldGen/Core/CatalogInputFamilySource.h"
#include <algorithm>
#include <optional>

namespace cutum
{
// Rebuild at each stable owner boundary. Jobs already have owner slots.
// Count each live publication once regardless of how many closures pin it.
struct WorldGenVersionBounds
{
  size_t packs{},features{},refs{};
  size_t packBytes{},decoderBytes{},pairBytes{};
  size_t detachedDiagnostics{},detachedBytes{};

  // Peak expired-only make_shared storage between owner samples, separate
  // from live payloads and from inline stack/static storage. Each source and
  // its weak root share a single control. Prune runs before live sampling.
  static NameStorageEnvelope WeakReserve(bool defaultFactories) noexcept
  {
    StlSourceStorage row;
    row.SharedObject<const WorldGenPack>();
    row.SharedObject<const UBiomeDefinitionRegistry>();
    row.SharedObject<WorldGenBiomeMapImage>();
    row.SharedObject<ObjectFeatureConfig>();
    row.SharedObject<ObjectFeatureDiagnosticCatalog>();
    row.SharedObject<WorldGenRefsCatalog>();
    auto total=row.bytes;
    total.supported=total.supported && defaultFactories;
    for (size_t i=1;i<WorldGenPublicationHistory::Capacity;++i)
      NameStorageAdd(total,row.bytes.requested);
    return total;
  }

  static std::optional<WorldGenVersionBounds> Read()
  {
    const auto boundary=WorldGenBuildLifetime::Read();
    if (!boundary.Idle()) return std::nullopt;
    using History=WorldGenPublicationHistory;
    using Kind=ImmutableCatalogInputSource::Kind;
    const auto activeFeatures=UObjectFeatureConfigStorage::GetInputSourceSnapshot();
    const auto activeRefs=UWorldGenRefs::GetInputSourceSnapshot();
    const auto activePack=UWorldGenPack::GetInputSourceSnapshot();
    std::scoped_lock guard(History::FeatureMutex(),History::RefMutex());
    auto *history=History::Current;
    if (!history || activeFeatures.root!=UObjectFeatureConfigStorage::GetSnapshot() ||
        activeRefs.root!=UWorldGenRefs::GetSnapshot()) return std::nullopt;
    WorldGenVersionBounds out;
    std::array<PackPublicationHistory::Entry,History::Capacity> retired;
    size_t count{};
    if (!history->Packs.Read(retired.data(),retired.size(),count) ||
        activePack.root!=UWorldGenPack::GetSnapshot()) return std::nullopt;
    auto pack=[&](const CatalogInputSourcePublication<WorldGenPack> &publication){
      const auto p=ReadPackRegistryInputFamily(publication).Current();
      if (!p.supported || p.overflow) return false;
      ++out.packs;
      out.packBytes=std::max(out.packBytes,p.requested_heap_upper);
      out.decoderBytes=std::max(out.decoderBytes,p.decoder_request_bytes);
      return true;
    };
    if (!pack(activePack)) return std::nullopt;
    for (size_t i=0;i<count;++i)
      if (!pack({retired[i].pack.lock(),retired[i].source})) return std::nullopt;

    // Features and slots rotate independently. The largest two components
    // need not have been active together. This pair bounds every combination
    // without treating the cross product as additional retained objects.
    CatalogInputSourcePublication<WorldGenRefsCatalog> largest;
    size_t refBytes{};
    auto reference=[&](const CatalogInputSourcePublication<WorldGenRefsCatalog> &publication){
      const auto body=publication.source.ReadFor(publication.root,Kind::Refs);
      if (!body.supported || body.overflow) return false;
      if (!out.refs || body.requested>refBytes) {largest=publication;refBytes=body.requested;}
      ++out.refs;
      return true;
    };
    auto &r=history->RefRows;
    auto &f=history->FeatureRows;
    if (r.lost || f.lost || !reference(activeRefs)) return std::nullopt;
    r.Prune();
    f.Prune();
    for (size_t i=0;i<r.used;++i)
      if (!reference({r.entries[i].root.lock(),r.entries[i].source})) return std::nullopt;
    auto feature=[&](const CatalogInputSourcePublication<ObjectFeatureConfig> &publication){
      const auto p=ReadFeaturesRefsInputFamily(publication,largest).Current();
      if (!p.supported || p.overflow) return false;
      ++out.features;
      out.pairBytes=std::max(out.pairBytes,p.requested_heap_upper);
      return true;
    };
    if (!feature(activeFeatures)) return std::nullopt;
    StlSourceStorage detached;
    for (size_t i=0;i<f.used;++i)
    {
      const auto &entry=f.entries[i];
      if (auto root=entry.root.lock())
      {
        if (!feature({root,entry.source})) return std::nullopt;
        continue;
      }
      const auto child=entry.child.lock();
      if (!child) return std::nullopt;
      const std::weak_ptr<const ObjectFeatureConfig> empty;
      if (entry.root.owner_before(empty) || empty.owner_before(entry.root)) return std::nullopt;
      // Each successfully compiled feature config creates its own revision.
      // External aliases of that revision do not publish additional entries.
      const auto payload=child->InputSourcePayload();
      if (!payload.supported || payload.overflow) return std::nullopt;
      detached.SharedObject<ObjectFeatureDiagnosticCatalog>();
      detached.Add(payload.requested);
      ++out.detachedDiagnostics;
    }
    if (!detached.bytes.supported || detached.bytes.overflow) return std::nullopt;
    out.detachedBytes=detached.bytes.requested;
    if (!boundary.Current()) return std::nullopt;
    return out;
  }
};
}
