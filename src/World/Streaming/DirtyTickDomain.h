#pragma once
#include "Render/Mesh/DirtySourceChain.h"
#include "World/Streaming/DirtyRebuildDomain.h"
#include "Render/Mesh/DirtyMotionDomain.h"

namespace cutum
{
// Optional world-thread accounting. Inputs change during the tick, so take
// the next bound at the transfer boundary, never from an observed high-water mark.
struct DirtyTickDomain
{
  enum Stage { Direct, Reserve, Cancel, PreGpu, Rebuild, SecondGpu, Async, ExtraGpu };
  struct Interval
  {
    Stage stage{};
    size_t before{}, after{}, resident{}, request{}, prior{}, additional{}, coordinates{};
    size_t retained{}, transient{};
    size_t ceiling{}, reserve_max{}, retained_max{}, transient_max{}, simultaneous{};
    std::array<size_t,ChunkDirtyIngress::Count> calls{};
    int drain{}, schedule{};
  };
  struct Report
  {
    std::array<Interval,32> rows{};
    ChunkDirtyStorageSource origin{};
    size_t used{}, peak{};
    bool valid{true}, finished{};
  };
  inline static thread_local Report *observer{};
  struct Scope
  {
    Report *prior=observer;
    explicit Scope(Report &out) { observer=&out; }
    ~Scope() { observer=prior; }
    Scope(const Scope &)=delete;
  };

  struct Frame
  {
    using Ingress=ChunkDirtyIngress;
    Report &out;
    UWorld &world;
    const UChunkDirtySet &dirty;
    DirtySourceChain chain;
    DirtyMotionDomain::Inputs cancellation{};
    const size_t resident;
    const uint64_t epoch;
    const std::shared_ptr<const uint64_t> geometry;
    const uint64_t revision;
    std::optional<Ingress::Witness> watch;
    std::optional<Ingress::Scope> observe;
    DirtyMotionDomain::Witness motion{};
    std::optional<DirtyMotionDomain::Scope> moving;
    struct Membership
    {
      const UBlockWorld &world;
      std::optional<glm::ivec3> sync;
      bool direct{};
      bool operator()(glm::ivec3 key) const noexcept
      {
        return !direct || (sync && *sync==key) || world.GetChunkManager().HasChunk(key);
      }
    } membership;

    Frame(Report &report,UWorld &w,const UChunkDirtySet &queue)
      :out(report),world(w),dirty(queue),chain(queue),
       resident(w.GetBlockWorld().GetChunkManager().GetResidentChunkCount()),
       epoch(w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()),
       geometry(w.GetBlockWorld().GetChunkManager().GetGeometryInputRevisionIdentity()),
       revision(geometry ? *geometry : UINT64_MAX),
       membership{w.GetBlockWorld(),{},false}
    {
      if (revision==UINT64_MAX || out.used || out.finished || Ingress::observer || DirtyMotionDomain::observer)
        out.valid=false;
      out.origin=chain.origin;
      Begin(Direct);
    }
    Frame(const Frame &)=delete;
    ~Frame()
    {
      End();
      out.finished=out.valid && chain.Complete() && chain.intervals==out.used;
    }

    void End()
    {
      if (!out.used || !out.valid) return;
      auto &row=out.rows[out.used-1];
      if (moving)
      {
        moving.reset();
        if (motion.sources!=cancellation || !motion.valid || !motion.limit || (!motion.committed && !motion.refused))
        { out.valid=false; return; }
        row.transient=motion.limit->simultaneous;
        watch.emplace(membership,motion.limit->storage);
      }
      observe.reset();
      if (!watch || !watch->limit) { out.valid=false; return; }
      watch->Check(dirty);
      const auto &limit=*watch->limit;
      row.after=dirty.GetStorageSourceSnapshot().heap.requested;
      row.calls=watch->calls;
      row.retained=limit.retained;
      if (row.stage!=Cancel) row.transient=limit.transient;
      row.coordinates=limit.coordinates;
      if (row.coordinates<row.prior) out.valid=false;
      else row.additional=row.coordinates-row.prior;
      out.peak=std::max(out.peak,row.transient);
      row.ceiling=chain.limit.coordinates;
      row.reserve_max=chain.reserve;
      row.retained_max=chain.limit.retained;
      row.transient_max=chain.limit.transient;
      row.simultaneous=chain.simultaneous;
      out.valid=out.valid && chain.End(dirty) && row.transient<=row.simultaneous && watch->valid && row.after<=row.retained &&
          row.retained<=row.transient &&
          geometry==world.GetBlockWorld().GetChunkManager().GetGeometryInputRevisionIdentity() &&
          revision==*geometry &&
          resident==world.GetBlockWorld().GetChunkManager().GetResidentChunkCount() &&
          epoch==world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      watch.reset();
    }

    void Begin(Stage stage,int drain=0,int schedule=0,size_t reserve=0)
    {
      End();
      if (!out.valid || out.used==out.rows.size()) { out.valid=false; return; }
      const auto &cache=world.GetMeshService().GetCache();
      const auto *stream=world.GetStreamingService();
      if (!stream || !BoundaryOwnerDomain::StableMeshPolicy(cache,world.GetBlockWorld(),LightingMode::Full,LightingMode::Flat,MeshLightInputs::PhysicalField,MeshLightInputs::Baked))
      { out.valid=false; return; }
      const auto &owner=stream->GetEmergeCoordinator();
      if (!owner.ReadRecordDomain(world).installed) { out.valid=false; return; }
      auto &row=out.rows[out.used++];
      row.stage=stage;
      row.drain=drain;
      row.schedule=schedule;
      row.request=reserve;
      row.resident=resident;
      const auto pre=dirty.GetStorageSourceSnapshot();
      row.before=pre.heap.requested;
      if (out.used>1 && out.rows[out.used-2].after!=row.before) out.valid=false;
      for (size_t i:{0,1,8,9}) row.prior+=pre.cells[i].elements;
      membership.direct=stage==Direct;
      std::optional<ChunkDirtyStorageDomain> limit;
      if (stage==Cancel)
      {
        cancellation=BoundaryOwnerDomain::CancellationOwners(cache);
        auto plan=DirtyMotionDomain::Read(dirty,cancellation);
        if (!plan || !chain.Begin(dirty,plan->storage,0)) { out.valid=false; return; }
        motion={};
        moving.emplace(motion);
        return;
      }
      if (stage==Direct)
      {
        // The installed coordinator checks residency. Outside-radius
        // cancellation can also return the single synchronous delivery.
        membership.sync=BoundaryOwnerDomain::SyncKey(cache);
        if (resident<INT_MAX)
          limit=ChunkDirtyStorageDomain::Read(dirty,resident+size_t(bool(membership.sync)),0);
      }
      else if (stage==Reserve)
        limit=ChunkDirtyStorageDomain::Read(dirty,0,reserve);
      else
      {
        auto source=owner.ReadGpuRecordDomain(world);
        if (stage==Rebuild)
        {
          if (auto bounds=DirtyRebuildDomain::Read(world,source,drain,schedule,false,0,true))
            limit=bounds->storage;
        }
        else
        {
          using D=DirtyDeliveryDomain;
          if (auto bounds=D::Read(world,source,stage==Async?D::Path::Async:D::Path::Consume,drain))
            limit=bounds->storage;
        }
      }
      if (!chain.Begin(dirty,limit,reserve)) { out.valid=false; return; }
      watch.emplace(membership,limit);
      observe.emplace(*watch);
    }
  };
};
}
