#pragma once
#include "WorldGen/Core/WorldGenPublicationHistory.h"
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

  static std::optional<WorldGenVersionBounds> Read()
  {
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
    for (size_t i=0;i<f.used;++i)
      if (!feature({f.entries[i].root.lock(),f.entries[i].source})) return std::nullopt;
    return out;
  }
};
}
