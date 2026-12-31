#pragma once
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"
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
  size_t detachedRegistries{},registryBytes{},detachedImages{},imageBytes{};
  size_t packTotal{},featureTotal{},refTotal{},factoryTotal{};
  size_t parentAliases{},detachedAliases{};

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

  using RegistryRef=std::weak_ptr<const UBiomeDefinitionRegistry>;
  static std::optional<WorldGenVersionBounds> Read(const RegistryRef *aliases=nullptr,size_t aliasCount=0)
  {
    if ((aliasCount && !aliases) || aliasCount>WorldGenPublicationHistory::Capacity)
      return std::nullopt;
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
    StlSourceStorage packBodies,featureBodies,refBodies,factories;
    std::array<PackPublicationHistory::Entry,History::Capacity> retired;
    size_t count{};
    if (!history->Packs.ReadRetained(retired.data(),retired.size(),count,false) ||
        activePack.root!=UWorldGenPack::GetSnapshot()) return std::nullopt;
    // The caller already collapsed repeated keys and excluded active aliases.
    // A registry can be retained by an old pack or solely by external handles.
    // Match while classifying the same history row, without keeping it alive.
    std::array<bool,History::Capacity> matched{};
    const auto classify=[&](const std::shared_ptr<const UBiomeDefinitionRegistry> &registry,
                            bool detached) {
      if (!registry) return true;
      bool found=false;
      for (size_t j=0;j<aliasCount;++j)
      {
        const auto &weak=aliases[j];
        if (registry.owner_before(weak) || weak.owner_before(registry)) continue;
        if (found || matched[j] || weak.lock().get()!=registry.get()) return false;
        found=matched[j]=true;
        if (detached) ++out.detachedAliases;
        else ++out.parentAliases;
      }
      return true;
    };
    auto pack=[&](const CatalogInputSourcePublication<WorldGenPack> &publication){
      const auto p=ReadPackRegistryInputFamily(publication).Current();
      if (!p.supported || p.overflow) return false;
      ++out.packs;
      packBodies.Add(p.requested_heap_upper);
      factories.SharedObject<const WorldGenPack>();
      if (publication.root->BiomeRegistry) factories.SharedObject<const UBiomeDefinitionRegistry>();
      if (publication.root->BiomeMapImage) factories.SharedObject<WorldGenBiomeMapImage>();
      out.packBytes=std::max(out.packBytes,p.requested_heap_upper);
      out.decoderBytes=std::max(out.decoderBytes,p.decoder_request_bytes);
      return true;
    };
    if (!pack(activePack)) return std::nullopt;
    StlSourceStorage registries,images;
    for (size_t i=0;i<count;++i)
    {
      const auto &entry=retired[i];
      if (auto root=entry.pack.lock())
      {
        if (!classify(root->BiomeRegistry,false) || !pack({root,entry.source})) return std::nullopt;
        continue;
      }
      // One registry and optional image are freshly allocated per publish.
      // Count their live allocation once even if many key aliases survive.
      const auto registry=entry.registry.lock();
      const auto image=entry.image.lock();
      if (!registry && !image) return std::nullopt;
      if (registry)
      {
        if (!classify(registry,true) || !entry.registryBody.supported || entry.registryBody.overflow)
          return std::nullopt;
        registries.SharedObject<const UBiomeDefinitionRegistry>();
        registries.Add(entry.registryBody.requested);
        ++out.detachedRegistries;
      }
      if (image)
      {
        const auto decoded=image->DecodedRequestBytes();
        if (!image->Data() || !decoded || decoded<image->ByteCount()) return std::nullopt;
        images.SharedObject<WorldGenBiomeMapImage>();
        images.Add(decoded);
        ++out.detachedImages;
      }
    }
    if (out.parentAliases+out.detachedAliases!=aliasCount ||
        !registries.bytes.supported || registries.bytes.overflow ||
        !images.bytes.supported || images.bytes.overflow) return std::nullopt;
    out.registryBytes=registries.bytes.requested;
    out.imageBytes=images.bytes.requested;

    // Features and slots rotate independently. The largest two components
    // need not have been active together. This pair bounds every combination
    // without treating the cross product as additional retained objects.
    CatalogInputSourcePublication<WorldGenRefsCatalog> largest;
    size_t refBytes{};
    auto reference=[&](const CatalogInputSourcePublication<WorldGenRefsCatalog> &publication){
      const auto body=publication.source.ReadFor(publication.root,Kind::Refs);
      if (!body.supported || body.overflow) return false;
      if (!out.refs || body.requested>refBytes) {largest=publication;refBytes=body.requested;}
      refBodies.Add(body.requested);
      factories.SharedObject<WorldGenRefsCatalog>();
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
      if (!p.supported || p.overflow || p.requested_heap_upper<refBytes) return false;
      // The reference was selected for the maximum pair. It has already
      // been charged exactly once by the independent reference traversal.
      featureBodies.Add(p.requested_heap_upper-refBytes);
      factories.SharedObject<ObjectFeatureConfig>();
      if (publication.root->Diagnostics.Snapshot()) factories.SharedObject<ObjectFeatureDiagnosticCatalog>();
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
    for (const auto *part:{&packBodies,&featureBodies,&refBodies,&factories})
      if (!part->bytes.supported || part->bytes.overflow) return std::nullopt;
    out.packTotal=packBodies.bytes.requested;
    out.featureTotal=featureBodies.bytes.requested;
    out.refTotal=refBodies.bytes.requested;
    out.factoryTotal=factories.bytes.requested;
    if (!boundary.Current()) return std::nullopt;
    return out;
  }
};
}
