#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/WorldStreaming.h"
#include <algorithm>
#include <optional>

namespace cutum
{
// One owner-thread interval. All input counts are additional distinct keys
// (no discount for overlap with live work). Re-read before each interval.
// Includes allocator requests only. Shells are in the two owning objects.
struct TerrainQueueStorage
{
  const UWorldStreaming *owner{};
  size_t seeds{}, shores{}, faces{}, retained{}, transient{};
  size_t shore_slots{}, face_slots{};

  bool Covers(const TerrainQueueStorage &next) const noexcept
  {
    return owner && owner==next.owner && seeds>=next.seeds && shores>=next.shores &&
        faces>=next.faces && retained>=next.retained && transient>=next.transient;
  }

  static std::optional<TerrainQueueStorage> Read(const UWorldStreaming &s,
      std::optional<size_t> new_seeds, std::optional<size_t> new_shores,
      std::optional<size_t> new_faces) noexcept
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    if (!StlSourceStorage::SupportedProfile() || !new_seeds || !new_shores || !new_faces)
      return std::nullopt;
    const auto &c=s.GetEmergeCoordinator();
    TerrainQueueStorage p;
    p.owner=&s;
    const auto count=[](const auto &queue,const auto &index,size_t incoming,size_t &total) {
      if (queue.size()!=index.size() || incoming>SIZE_MAX-queue.size()) return false;
      total=queue.size()+incoming;
      return true;
    };
    if (!count(s.DeferredPhysicsSeedQueue,s.DeferredPhysicsSeedBySection,*new_seeds,p.seeds) ||
        !count(s.DeferredShoreSealQueue,s.DeferredShoreSealQueued,*new_shores,p.shores) ||
        !count(c.PendingFaceDebtRepairs_,c.PendingFaceDebtRepairSet_,*new_faces,p.faces) ||
        s.DeferredIntraChunkSealNeeded.size()>s.DeferredShoreSealQueue.size()) return std::nullopt;

    StlSourceStorage bytes;
    size_t overlap=0;
    const auto nodes=[&](size_t n,size_t width) {
      if (n>=SIZE_MAX/width) return false;
      bytes.Add((n+1)*width); // includes list sentinel
      return true;
    };
    const auto buffer=[&](size_t n,size_t width) {
      const auto request=NameStorageBufferRequest(n,width,bytes.bytes);
      bytes.Add(request);
      overlap=std::max(overlap,request);
    };
    const auto index=[&](const auto &table,size_t n,size_t *slots) {
      using Value=typename std::decay_t<decltype(table)>::value_type;
      if (table.max_load_factor()!=1.0f ||
          !nodes(n,sizeof(std::_List_node<Value,void *>))) return false;
      size_t buckets=table.bucket_count();
      if (buckets<8 || (buckets & (buckets-1))) return false;
      // Only single-element insertion, erase and clear. The pinned MSVC
      // hash grows eightfold below 512 buckets, then by powers of two.
      while (buckets<n)
      {
        const size_t growth=buckets<512 ? 8 : 2;
        if (buckets>SIZE_MAX/growth) return false;
        buckets*=growth;
      }
      buffer(buckets,2*sizeof(void*));
      if (slots)
      {
        // Membership is inserted before FIFO push and does not shrink
        // its buckets on erase or clear. Even a failed push can leave a
        // larger map. Two slots per bucket cover the next power of two
        // with one spare slot, one temporary face requeue and float
        // rounding at high load. Rotation can touch every block.
        static_assert(sizeof(glm::ivec3)==12 && sizeof(void*)==8);
        if (buckets>SIZE_MAX/2) return false;
        *slots=2*buckets;
        bytes.Add(sizeof(std::_Container_proxy));
        buffer(*slots,sizeof(void*));
        if (*slots>SIZE_MAX/sizeof(glm::ivec3)) return false;
        bytes.Add(*slots*sizeof(glm::ivec3));
      }
      return true;
    };
    // An intra request can upgrade any previously shore-only column.
    if (!nodes(p.seeds,sizeof(std::_List_node<DeferredPhysicsSeed,void *>)) ||
        !index(s.DeferredPhysicsSeedBySection,p.seeds,nullptr) ||
        !index(s.DeferredShoreSealQueued,p.shores,&p.shore_slots) ||
        !index(s.DeferredIntraChunkSealNeeded,p.shores,nullptr) ||
        !index(c.PendingFaceDebtRepairSet_,p.faces,&p.face_slots)) return std::nullopt;
    p.retained=bytes.bytes.requested;
    // Serial owner. Only one old bucket array or map overlaps its replacement.
    bytes.Add(overlap);
    if (!bytes.bytes.supported || bytes.bytes.overflow) return std::nullopt;
    p.transient=bytes.bytes.requested;
    return p;
#else
    return std::nullopt;
#endif
  }
};
}
