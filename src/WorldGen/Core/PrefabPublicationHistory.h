#pragma once
#include "World/Objects/ObjectLibrary.h"
#include <array>
#include <mutex>

namespace cutum
{
// Observe retired definitions only. A map node is the unique publication
// owner. Reader aliases (including TLS) do not create additional entries.
class PrefabPublicationHistory
{
  struct Entry
  {
    std::weak_ptr<const WorldObjectDefinition> owner;
    size_t bytes{};
  };
public:
  static constexpr size_t Capacity=128;
  struct Sample
  {
    uint64_t revision{};
    size_t count{},total{},largest{},factory{},weakReserve{};
    bool Current() const noexcept { return revision && revision==Read().revision; }
  };
  explicit PrefabPublicationHistory(size_t limit=Capacity) noexcept : Limit(std::min(limit,Capacity))
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (!Active) { Active=this; Advance(); }
  }
  ~PrefabPublicationHistory()
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (Active==this) Active=nullptr;
  }
  PrefabPublicationHistory(const PrefabPublicationHistory &)=delete;
  PrefabPublicationHistory &operator=(const PrefabPublicationHistory &)=delete;
  static Sample Read() noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (!Active || Active->Incomplete || !Clock) return {};
    Active->Prune();
    StlSourceStorage factory;
    factory.SharedObject<WorldObjectDefinition>();
    if (!factory.bytes.supported || factory.bytes.overflow || !factory.bytes.requested ||
        factory.bytes.requested>SIZE_MAX/Capacity) return {};
    Sample sample;
    sample.factory=factory.bytes.requested;
    sample.weakReserve=Active->Limit*sample.factory;
    sample.count=Active->Used;
    for (size_t i=0;i<sample.count;++i)
    {
      const auto bytes=Active->Entries[i].bytes;
      if (bytes>SIZE_MAX-sample.total) return {};
      sample.total+=bytes;
      sample.largest=std::max(sample.largest,bytes);
    }
    sample.revision=Clock;
    return sample;
  }
private:
  friend class UObjectLibrary;
  static void Advance() noexcept { if (Clock) ++Clock; }
  void Prune() noexcept
  {
    for (size_t i=0;i<Used;)
    {
      if (!Entries[i].owner.expired()) { ++i; continue; }
      if (i!=--Used) Entries[i]=std::move(Entries[Used]);
      Entries[Used]={};
      Advance();
    }
  }
  // Called at the commit point, after all potentially throwing preparation.
  // Release the outgoing map reference before testing for external readers.
  static void Retire(PrefabStoredDefinition &slot) noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (Active) Active->RetireLocked(slot);
  }
  template<class Index> static void RetireIndex(Index &index) noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (Active) for (auto &entry:index) Active->RetireLocked(entry.second);
  }
  void RetireLocked(PrefabStoredDefinition &slot) noexcept
  {
    if (!slot.definition || Incomplete) return;
    const auto body=slot.source.ReadFor(slot.definition,ImmutableCatalogInputSource::Kind::Prefab);
    std::weak_ptr<const WorldObjectDefinition> owner=slot.definition;
    slot.definition.reset();
    if (owner.expired()) return;
    if (Used==Limit) Prune();
    Advance();
    if (!body.supported || body.overflow || Used==Limit)
    {
      Incomplete=true;
      return;
    }
    Entries[Used++]={std::move(owner),body.requested};
  }
  static inline std::mutex Lock;
  static inline PrefabPublicationHistory *Active{};
  static inline uint64_t Clock{1};
  std::array<Entry,Capacity> Entries{};
  size_t Limit{},Used{};
  bool Incomplete{};
};
}
