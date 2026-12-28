#pragma once
#include "Diagnostics/MemoryAccounting/CatalogWorkerSources.h"
#include "Diagnostics/MemoryAccounting/CatalogThreadSources.h"
#include "Diagnostics/MemoryAccounting/CatalogMeshSources.h"
#include "World/Lighting/LightFieldOwnerSource.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include "Blocks/BlockRegistry.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"

namespace cutum
{
// One synchronous traversal on the owning thread, with stable launcher and
// world members. No shared handle may survive this projection. Call again
// before admission if a catalog, active world or service has been replaced.
class CatalogRootSources
{
  enum class Kind {Core,Application,Geometry,GuiIcon,ObjectIcon,Preview,Viewmodel,
      ItemLab,ItemLabScene,World,Registry};
  struct Identity {Kind kind;const void *address;};
  std::vector<Identity> seen;
  std::vector<const UWorld *> worlds;
  CatalogMeshSources mesh;
  std::optional<UAsyncRelightBuilder::DispatchStorage> relightDispatch;
  std::optional<UAsyncChunkIO::DispatchStorage> ioDispatch;
  std::vector<std::weak_ptr<const void>> resources;
  std::vector<CatalogInputVersionSource> publications;
  struct Cache
  {
    std::weak_ptr<const UPlaceholderTextureCache> owner;
    uint64_t generation;
  };
  std::vector<Cache> caches;
  std::vector<std::weak_ptr<const UBiomeDefinitionRegistry>> retired;
  std::weak_ptr<const UBiomeDefinitionRegistry> active;
  bool valid=true, captured=false;
  size_t registries{}, featureValues{};

  bool Enter(Kind kind,const void *p)
  {
    if (!p) return false;
    for (auto v:seen) if (v.kind==kind && v.address==p) return false;
    seen.push_back({kind,p});
    return true;
  }
  template<class T> bool Shared(const std::shared_ptr<T> &p)
  {
    if (!p || !p.use_count())
    {
      if (p || p.use_count()) valid=false;
      return false;
    }
    for (const auto &weak:resources)
    {
      const auto other=weak.lock();
      const bool same=!weak.owner_before(p) && !p.owner_before(weak);
      if (!other || same!=(other.get()==p.get())) valid=false;
      if (same || other.get()==p.get()) return false;
    }
    resources.emplace_back(p);
    return true;
  }
public:
  using Selected=std::array<CatalogInputVersionSource,4>;
  struct PublicationBounds
  {
    std::array<size_t,4> count{},upper{},decoder{};
    size_t cacheCount{},cacheUpper{},backing{};
    std::array<uintptr_t,2> cacheIds{};
    std::array<uint64_t,2> cacheRevisions{};
  };
  // Shared() admits each physical owner once, including aliases reached
  // from the launcher, world, render components and UI. Bound a single
  // version per family, never sum overlapping base and cube resources.
  std::optional<PublicationBounds> Publications(const Selected &selected) const
  {
    if (!valid) return std::nullopt;
    constexpr CatalogInputFamily families[]={CatalogInputFamily::BlockMerge,CatalogInputFamily::PrefabLibrary,
        CatalogInputFamily::CpuTexture,CatalogInputFamily::GpuPublication};
    PublicationBounds out;
    std::array<bool,4> found{};
    for (const auto &source:publications)
    {
      const auto body=source.Current();
      if (!body.supported || body.overflow) return std::nullopt;
      size_t i=0;
      while (i<selected.size() && families[i]!=source.InputFamily()) ++i;
      if (i==selected.size()) return std::nullopt;
      ++out.count[i];
      out.upper[i]=std::max(out.upper[i],body.requested_heap_upper);
      out.decoder[i]=std::max(out.decoder[i],body.decoder_request_bytes);
      const auto &s=selected[i];
      if (s.InputFamily()==families[i] && source.SameObjects(s) &&
          source.SameControl(s) && source.Stamp()==s.Stamp()) found[i]=true;
    }
    for (bool match:found) if (!match) return std::nullopt;
    for (const auto &entry:caches)
    {
      const auto owner=entry.owner.lock();
      if (!owner) return std::nullopt;
      const auto body=owner->GetRetainedSourceSnapshot();
      if (!body.known || body.overflow || body.generation!=entry.generation ||
          body.pixel_heap_upper>SIZE_MAX-body.structural_heap_upper) return std::nullopt;
      if (out.cacheCount<out.cacheIds.size())
      {
        out.cacheIds[out.cacheCount]=reinterpret_cast<uintptr_t>(owner.get());
        out.cacheRevisions[out.cacheCount]=body.generation;
      }
      ++out.cacheCount;
      out.cacheUpper=std::max(out.cacheUpper,body.Qualified());
    }
    // A standalone core cache can outlive a registry cache swap.
    out.upper[0]=std::max(out.upper[0],out.cacheUpper);
    StlSourceStorage storage;
    storage.VectorBacking(publications);
    storage.VectorBacking(caches);
    if (!storage.bytes.supported || storage.bytes.overflow) return std::nullopt;
    out.backing=storage.bytes.requested;
    return out;
  }
  size_t catalogs{}, blockStorages{}, activeSlots{};
  size_t Registries() const { return registries; }
  size_t Resources() const {return resources.size()+registries;}
  size_t Escaped() const {return retired.size();}
  const auto &EscapedRegistries() const {return retired;}
  size_t Worlds() const {return worlds.size();}
  auto SingleWorldRelight() const
  {
    return worlds.size()==1 ? relightDispatch : std::nullopt;
  }
  const CatalogMeshSources &Mesh() const {return mesh;}
  bool Valid() const {return valid;}

  void Content(const WorldGenContentSnapshot &s)
  {
    if (captured) valid=false;
    captured=true;
    const auto expected=s.Pack ? s.Pack->BiomeRegistry : nullptr;
    if (expected!=s.Biomes || expected.owner_before(s.Biomes) || s.Biomes.owner_before(expected))
      valid=false;
    active=s.Biomes;
    activeSlots=size_t(bool(s.Pack))+bool(s.Features)+bool(s.Refs);
  }
  // An escaped key aliases the registry allocation. A value-equal string
  // outside that registry cannot certify the lifetime of the owner.
  void Alias(const BiomeKeyRef &key,
      const std::vector<std::weak_ptr<const UBiomeDefinitionRegistry>> &candidates)
  {
    const auto &p=key.OwnerForCensus();
    if (!captured) valid=false;
    if (!p) {if (p.use_count()) valid=false;return;}
    if (!p.use_count())
    {
      for (int i=0;i<=int(BiomeId::DeepDark);++i)
        if (BiomeKeyRefForId(BiomeId(i)).OwnerForCensus().get()==p.get()) return;
      if (BiomeKeyRefForId(BiomeId::Invalid).OwnerForCensus().get()!=p.get()) valid=false;
      return;
    }
    for (const auto &weak:candidates)
    {
      if (weak.owner_before(p) || p.owner_before(weak)) continue;
      const auto owner=weak.lock();
      if (!owner || owner->Key(owner->Find(*p))!=p.get()) {valid=false;return;}
      if (!active.owner_before(p) && !p.owner_before(active)) return;
      for (const auto &v:retired) if (!v.owner_before(p) && !p.owner_before(v)) return;
      retired.push_back(weak);
      return;
    }
    valid=false;
  }
  std::optional<LightFieldOwnerSource> Fields() const
  {
    LightFieldOwnerSource fields;
    for (const auto *world:worlds)
      if (!fields.Add(world->GetBlockWorld().GetChunkManager())) return std::nullopt;
    return fields;
  }
  std::optional<CatalogThreadSources> Threads() const
  {
    const auto before=CatalogThreadLifetime::Read();
    const auto members=Domain();
    if (!members) return std::nullopt;
    return CatalogThreadSources::Join(*members,before,CatalogThreadLifetime::Read());
  }
  std::optional<CatalogOwnerSourceDomain> Domain() const
  {
    if (!valid || !captured || featureValues!=worlds.size()) return std::nullopt;
    for (const auto &v:resources) if (v.expired()) return std::nullopt;
    for (const auto &v:retired) if (v.expired()) return std::nullopt;
    const auto services=CatalogWorkerSources::Read(worlds);
    if (!services || services->worlds!=worlds.size()) return std::nullopt;
    auto d=services->Domain();
    if (!d) return std::nullopt;
    d->resource_roots=Resources();
    const auto fields=Fields();
    if (!fields || fields->worlds!=d->worlds) return std::nullopt;
    d->installed_fields=fields->fields;
    d->world_memos=fields->worlds;
    if (mesh.caches!=d->worlds || !mesh.Bind(*d,UPipelineAdmission::Get().ReadReservations()))
      return std::nullopt;
    d->escaped_root_slots=Escaped();
    if (BoundCatalogOwnerSource(*d).overflow) return std::nullopt;
    return d;
  }
  template<class T> void Core(const T *p)
  {if (Enter(Kind::Core,p)) p->InspectCatalogDomain(*this);}
  template<class T> void Application(const T *p)
  {if (Enter(Kind::Application,p)) p->InspectCatalogDomain(*this);}
  template<class T> void Geometry(const T *p)
  {if (Enter(Kind::Geometry,p)) {p->InspectCatalogDomain(*this);mesh.BackendRoots(*p);}}
  template<class T> void GuiIcon(const T *p)
  {if (Enter(Kind::GuiIcon,p)) p->InspectCatalogDomain(*this);}
  template<class T> void ObjectIcon(const T *p)
  {if (Enter(Kind::ObjectIcon,p)) p->InspectCatalogDomain(*this);}
  template<class T> void Preview(const T *p)
  {if (Enter(Kind::Preview,p)) p->InspectCatalogDomain(*this);}
  template<class T> void Viewmodel(const T *p)
  {if (Enter(Kind::Viewmodel,p)) p->InspectCatalogDomain(*this);}
  template<class T> void ItemLab(const T *p)
  {if (Enter(Kind::ItemLab,p)) p->InspectCatalogDomain(*this);}
  template<class T> void ItemLabScene(const T *p)
  {if (Enter(Kind::ItemLabScene,p)) p->InspectCatalogDomain(*this);}
  void World(const UWorld *p)
  {
    if (!Enter(Kind::World,p)) return;
    worlds.push_back(p);
    mesh.WorldMemo(*p);
    p->InspectCatalogDomain(*this);
  }
  void Registry(const UBlockRegistry *p)
  {
    if (!Enter(Kind::Registry,p)) return;
    ++registries;
    p->InspectCatalogMembers(*this);
  }
  template<class T> void BlockStorage(const std::shared_ptr<T> &p,const char *)
  {
    if (!Shared(p)) return;
    ++blockStorages;
    if (Shared(p->GetCatalogSnapshot())) ++catalogs;
  }
  template<class T> void Merge(const std::shared_ptr<T> &p)
  {
    if (!Shared(p)) return;
    publications.push_back(ReadBlockMergeInputFamily(p));
    p->InspectCatalogMembers(*this);
  }
  template<class T> void Placeholder(const T &p)
  {if (Shared(p)) caches.push_back({p,p->GetRetainedSourceSnapshot().generation});}
  template<class T> void Library(const T &p)
  {if (Shared(p)) publications.push_back(ReadPrefabLibraryInputFamily(p));}
  template<class T> void TextureBases(const T &p)
  {if (Shared(p)) publications.push_back(ReadCpuTextureInputFamily(p));}
  template<class T> void TextureCubes(const T &p)
  {if (Shared(p)) publications.push_back(ReadGpuPublicationInputFamily(p));}
  void FeaturesValue(const ObjectFeatureConfig &) {++featureValues;}
  // Service inputs are read once by CatalogWorkerSources on this world range.
  template<class T> void MeshService(const T *p) {if (p) mesh.Cache(p->GetCache());}
  template<class T> void Streaming(const T &) {}
  void Persistence(const UWorldPersistence *p)
  {
    if (!p) ioDispatch=UAsyncChunkIO::DispatchStorage{};
    else if (!worlds.empty() && worlds.back()->HasBlockRegistry())
      ioDispatch=p->InspectIoDispatch(worlds.back()->GetBlockRegistry());
    else ioDispatch.reset();
  }
  auto SingleWorldIo() const { return worlds.size()==1 ? ioDispatch : std::nullopt; }
  void Relight(const UAsyncRelightBuilder *builder)
  {
    if (builder) relightDispatch=builder->InspectDispatchStorage();
    else relightDispatch=UAsyncRelightBuilder::DispatchStorage{};
  }
  template<class T> void Coop(const T &) {}
  template<class T> void RelightResult(const T &) {}
};
}
