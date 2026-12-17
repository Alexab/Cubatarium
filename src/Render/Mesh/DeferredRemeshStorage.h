#pragma once
#include "Render/Mesh/DeferredRemeshRing.h"
#include "Render/Mesh/DirtyDeferredDomain.h"
#include <climits>

namespace cutum
{
// Source for the main-thread owner only. Zero incoming means no new keys,
// not an unknown producer. Count repeated keys independently before coalescing.
struct DeferredRemeshStorage
{
  struct Table
  {
    size_t count{}, buckets{}, bytes{};
  };
  struct Limits
  {
    Table deferred, after;
    size_t slots{}, bytes{}, transient{}, transfers{}, combined{};
    ChunkDirtyStorageDomain dirty;
  };
  const void *owner{};
  const UChunkDirtySet *dirty{};
  Table deferred, after;
  size_t slots{}, bytes{};

  template<class Set>
  static std::optional<Table> ReadTable(const Set &set) noexcept
  {
    StlSourceStorage storage;
    storage.Hash(set);
    if (!storage.bytes.supported || storage.bytes.overflow ||
        set.max_load_factor()!=1.0f || set.bucket_count()<8) return std::nullopt;
    return Table{set.size(),set.bucket_count(),storage.bytes.requested};
  }

  template<class Cache>
  static std::optional<DeferredRemeshStorage> Read(const Cache &cache) noexcept
  {
    auto a=ReadTable(cache.RemeshDeferredSet_), b=ReadTable(cache.RemeshAfterApply.Storage());
    const auto &ring=cache.RemeshDeferredRing_;
    if (!a || !b || ring.size()!=a->count || ring.size()>ring.allocated() ||
        (ring.allocated() && ring.allocated()!=DeferredRemeshRing::Capacity)) return std::nullopt;
    StlSourceStorage total;
    total.Buffer(ring.allocated(),sizeof(glm::ivec3));
    total.Add(a->bytes);
    total.Add(b->bytes);
    if (total.bytes.overflow) return std::nullopt;
    return DeferredRemeshStorage{&cache,&cache.Dirty,*a,*b,ring.allocated(),total.bytes.requested};
  }

  // Before one batch, including transient overlap of one rehash at a time.
  // Caller supplies the number of possible new RAA keys independently of
  // the FIFO cap. Drains may return any of them to Dirty.
  template<class Cache>
  std::optional<Limits> Project(const Cache &cache,std::optional<size_t> incoming,
      std::optional<size_t> raa, int drain, bool reconcile) const noexcept
  {
    const auto now=Read(cache);
    if (!now || owner!=&cache || dirty!=&cache.Dirty || now->bytes!=bytes ||
        now->deferred.count!=deferred.count || now->after.count!=after.count ||
        now->slots!=slots || now->deferred.buckets!=deferred.buckets ||
        now->after.buckets!=after.buckets || !incoming || !raa || after.count>INT_MAX ||
        *raa>INT_MAX-after.count || deferred.count>DeferredRemeshRing::Capacity)
      return std::nullopt;
    Limits out{};
    size_t overlap=0;
    auto grow=[&](Table old,size_t n,Table &next) {
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
      size_t buckets=old.buckets;
      while (buckets<n)
      {
        StlSourceStorage buffer;
        buffer.Buffer(buckets,2*sizeof(void*));
        overlap=std::max(overlap,buffer.bytes.requested);
        buckets*=buckets<512 ? 8 : 2;
      }
      StlSourceStorage total;
      total.Buffer(buckets,2*sizeof(void*));
      using AfterValue = PendingRemeshAfterApply::Table::value_type;
      const size_t node = &next == &out.after ? sizeof(std::_List_node<AfterValue,void *>)
                                              : sizeof(std::_List_node<glm::ivec3,void *>);
      total.Add((n+1)*node);
      next={n,buckets,total.bytes.requested};
      return !total.bytes.overflow && total.bytes.supported && next.bytes>=old.bytes;
#else
      return false;
#endif
    };
    const auto n=deferred.count+std::min(*incoming,size_t(DeferredRemeshRing::Capacity)-deferred.count);
    if (!grow(deferred,n,out.deferred) || !grow(after,after.count+*raa,out.after))
      return std::nullopt;
    out.slots=n ? DeferredRemeshRing::Capacity : slots;
    StlSourceStorage total;
    total.Buffer(out.slots,sizeof(glm::ivec3));
    total.Add(out.deferred.bytes);
    total.Add(out.after.bytes);
    out.bytes=total.bytes.requested;
    total.Add(overlap);
    out.transient=total.bytes.requested;
    out.transfers=DirtyDeferredDomain::Budget(n,drain)+(reconcile?out.after.count:0);
    auto projection=ChunkDirtyStorageDomain::Read(*dirty,out.transfers,0);
    if (!projection) return std::nullopt;
    out.dirty=*projection;
    total.Add(out.dirty.transient);
    if (total.bytes.overflow) return std::nullopt;
    out.combined=total.bytes.requested;
    return out;
  }
};
}
