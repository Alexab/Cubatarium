#pragma once
#include "WorldGen/Core/PackPublicationHistory.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include <array>
#include <atomic>

namespace cutum
{
// Desktop observation storage. Overflow invalidates this interval only.
// At an owner boundary resolve the actual pair from a worker snapshot:
// feature and reference catalogs can rotate independently.
class WorldGenPublicationHistory
{
  using Features=UObjectFeatureConfigStorage;
  using Refs=UWorldGenRefs;
public:
  static constexpr size_t Capacity=8;
  struct Sample
  {
    ImmutableCatalogInputSource pack,features,refs;
    size_t oldPacks{},oldFeatures{},oldRefs{};
  };

  WorldGenPublicationHistory()
  {
    std::scoped_lock guard(Features::ActiveSourceMutex,Refs::ActiveSourceMutex);
    if (!Current) Current=this;
  }
  ~WorldGenPublicationHistory()
  {
    std::scoped_lock guard(Features::ActiveSourceMutex,Refs::ActiveSourceMutex);
    if (Current==this) Current=nullptr;
  }
  WorldGenPublicationHistory(const WorldGenPublicationHistory &)=delete;
  WorldGenPublicationHistory &operator=(const WorldGenPublicationHistory &)=delete;
  static constexpr size_t ObserverBytes() noexcept
  { return sizeof(Current)+PackPublicationHistory::ObserverBytes(); }

  static bool Read(const WorldGenContentSnapshot &snap,Sample &out)
  {
    std::scoped_lock guard(Features::ActiveSourceMutex,Refs::ActiveSourceMutex);
    out={};
    if (!Current || !snap.Pack || snap.Biomes!=snap.Pack->BiomeRegistry ||
        snap.Biomes.owner_before(snap.Pack->BiomeRegistry) ||
        snap.Pack->BiomeRegistry.owner_before(snap.Biomes)) return false;
    Sample s;
    std::array<PackPublicationHistory::Entry,Capacity> retired;
    if (!Current->Packs.Read(retired.data(),Capacity,s.oldPacks)) return false;
    const auto active=UWorldGenPack::GetInputSourceSnapshot();
    s.pack=active.source;
    for (size_t i=0;i<s.oldPacks;++i)
      if (retired[i].pack.lock()==snap.Pack) s.pack=retired[i].source;
    using Kind=ImmutableCatalogInputSource::Kind;
    const auto packBody=s.pack.ReadFor(snap.Pack,Kind::Pack);
    if (!packBody.supported || packBody.overflow ||
        !Current->FeatureRows.Resolve(snap.Features,Features::ActiveSource,Kind::Features,s.features,s.oldFeatures) ||
        !Current->RefRows.Resolve(snap.Refs,Refs::ActiveSource,Kind::Refs,s.refs,s.oldRefs)) return false;
    out=s;
    return true;
  }
private:
  friend struct WorldGenVersionBounds;
  static std::mutex &FeatureMutex() {return Features::ActiveSourceMutex;}
  static std::mutex &RefMutex() {return Refs::ActiveSourceMutex;}
  friend class UObjectFeatureConfigStorage;
  friend class UWorldGenRefs;
  template<class T> struct Rows
  {
    struct Entry {std::weak_ptr<const T> root; ImmutableCatalogInputSource source;};
    std::array<Entry,Capacity> entries{};
    size_t used{};
    bool lost{};
    void Prune() noexcept
    {
      size_t live=0;
      for (size_t i=0;i<used;++i)
        if (!entries[i].root.expired())
        {
          if (live!=i) entries[live]=std::move(entries[i]);
          ++live;
        }
      while (used>live) entries[--used]={};
    }
    void Retire(std::shared_ptr<const T> old,const ImmutableCatalogInputSource &source) noexcept
    {
      Entry entry{old,source};
      old.reset();
      if (lost || entry.root.expired()) return;
      Prune();
      if (used==Capacity) lost=true;
      else entries[used++]=std::move(entry);
    }
    bool Resolve(const std::shared_ptr<const T> &root,const ImmutableCatalogInputSource &active,
                 ImmutableCatalogInputSource::Kind kind,ImmutableCatalogInputSource &result,size_t &count)
    {
      if (lost || !root) return false;
      Prune();
      count=used;
      result=active;
      for (size_t i=0;i<used;++i)
        if (entries[i].root.lock()==root) result=entries[i].source;
      const auto body=result.ReadFor(root,kind);
      return body.supported && !body.overflow;
    }
  };
  // Called under the corresponding publication lock. Attach and detach take both.
  template<class T> static void Publish(std::shared_ptr<const T> &active,
      ImmutableCatalogInputSource &source,std::shared_ptr<const T> next,
      const ImmutableCatalogInputSource &nextSource,Rows<T> WorldGenPublicationHistory::*member) noexcept
  {
    auto old=std::atomic_exchange_explicit(&active,std::move(next),std::memory_order_acq_rel);
    if (Current) (Current->*member).Retire(std::move(old),source);
    source=nextSource;
  }
  static inline WorldGenPublicationHistory *Current{};
  std::array<PackPublicationHistory::Entry,Capacity> PackRows{};
  PackPublicationHistory Packs{PackRows.data(),Capacity};
  Rows<ObjectFeatureConfig> FeatureRows;
  Rows<WorldGenRefsCatalog> RefRows;
};
}
