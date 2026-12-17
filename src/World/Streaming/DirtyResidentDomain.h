#pragma once
#include "World/Streaming/DirtyRebuildDomain.h"
#include "Render/Mesh/DirtyHistoryDomain.h"
#include "Render/Mesh/ChunkDirtyIngress.h"

namespace cutum
{
// Reuse one predeclared envelope across arbitrarily many intervals. Each
// new projection includes the actual carried keys, pins and backing. A
// replacement is admissible only when its whole projection still fits.
// No summation of lifetime arrivals, no extrapolation from past peaks.
struct DirtyResidentDomain
{
  using History=DirtyHistoryDomain;
  using Ingress=ChunkDirtyIngress;

  // Charge the union before direct mesh intake. Overlap between resident
  // sections, the signed seam and priority owners only reduces demand.
  // Rebind after ownership changes. This does not cover publication itself.
  static std::optional<History> Intake(const UWorld &world, Ingress::Region terrain,
                                       DirtyStreamingReserve reserve)
  {
    const auto &cache=world.GetMeshService().GetCache();
    const auto owners=BoundaryOwnerDomain::PriorityOwners(cache);
    std::array<History::Interval,10> inputs{};
    inputs[0]={world.GetBlockWorld().GetChunkManager().GetResidentChunkCount(),reserve.requested};
    inputs[1]={terrain.Size(),0};
    for(size_t i=0;i<owners.size();++i) inputs[i+2]={owners[i],0};
    return History::Read(BoundaryOwnerDomain::DirtyOwner(cache),inputs);
  }

  static bool Covers(const History &profile, const History &next) noexcept
  {
    const auto &a=profile.storage, &b=next.storage;
    if (!a.owner || a.owner!=b.owner || next.reserve>profile.reserve ||
        b.coordinates>a.coordinates || b.retained>a.retained ||
        b.transient>a.transient || next.simultaneous>profile.simultaneous)
      return false;
    for (size_t i=0;i<a.Count;++i)
    {
      const auto &x=a.cells[i], &y=b.cells[i];
      if (y.elements>x.elements || y.capacity>x.capacity ||
          y.requested>x.requested || y.buffer_requested>x.buffer_requested)
        return false;
    }
    return true;
  }

  struct Batch
  {
    const UWorld &world;
    const UChunkDirtySet &dirty;
    const UChunkManager &chunks;
    const size_t count;
    const std::shared_ptr<const uint64_t> identity;
    const uint64_t revision, epoch;
    struct Membership
    {
      const UChunkManager &chunks;
      bool operator()(glm::ivec3 key) const noexcept { return chunks.HasChunk(key); }
    } member;
    Ingress::Witness watch;
    Ingress::Scope scope;

    explicit Batch(const UWorld &w,const History &profile)
      : world(w),dirty(BoundaryOwnerDomain::DirtyOwner(w.GetMeshService().GetCache())),
        chunks(w.GetBlockWorld().GetChunkManager()),count(chunks.GetResidentChunkCount()),
        identity(chunks.GetGeometryInputRevisionIdentity()),revision(identity?*identity:UINT64_MAX),
        epoch(w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()),member{chunks},
        watch(member,Project(profile)),scope(watch) {}
    Batch(const Batch &)=delete;

    bool Check()
    {
      watch.Check(dirty);
      return watch.valid=watch.valid && Current();
    }

  private:
    bool Current() const
    {
      const auto *stream=world.GetStreamingService();
      const auto &cache=world.GetMeshService().GetCache();
      return identity && revision!=UINT64_MAX && revision==*identity &&
          identity==chunks.GetGeometryInputRevisionIdentity() &&
          count==chunks.GetResidentChunkCount() && epoch==cache.GetCaptureStore().WorldEpoch() &&
          &dirty==&BoundaryOwnerDomain::DirtyOwner(cache) && stream &&
          stream->GetEmergeCoordinator().ReadRecordDomain(world).installed;
    }

    std::optional<ChunkDirtyStorageDomain> Project(const History &profile) const
    {
      if (!Current()) return std::nullopt;
      const auto actual=History::Read(dirty,std::array<History::Interval,1>{{{count,0}}});
      if (!actual || !Covers(profile,*actual)) return std::nullopt;
      return actual->storage;
    }
  };
};
}
