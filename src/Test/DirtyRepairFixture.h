#pragma once
#include "Render/Mesh/DirtyRepairDomain.h"
#include "Render/Mesh/ChunkDirtyIngress.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::RepairDrains()
{
  using Domain=DirtyRepairDomain;
  using Ingress=ChunkDirtyIngress;
  using Json=nlohmann::json;
  auto require=[](bool ok,const char *reason){if(!ok) throw std::runtime_error(reason);};
  Json out={{"passes",Json::array()}};
  UBlockWorld world;
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  UBlockRegistry registry(nullptr);
  const auto key=[](int i){return glm::ivec3(i,-3,1);};
  for(int i=0;i<9;++i) world.SetBlock(key(i)*CHUNK_SIZE+glm::ivec3(1),8);
  auto publish=[&](UChunkMeshCache &c,int i){
    auto &mesh=c.GreedyCache[key(i)];
    mesh.PublishCount=1;
    mesh.batches.emplace_back();
    mesh.batches.back().vertices.resize(3);
    mesh.batches.back().indices.resize(3);
  };
  enum Source { Dependency,Refresh,Stale };
  auto run=[&](UChunkMeshCache &c,Source source,int request,bool deny=false){
    auto &q=c.Dirty;
    auto size=[&]{
      if(source==Dependency) return c.PendingMeshDependencyInvalidations_.size();
      if(source==Refresh) return c.PublishedLightRefreshQueue_.size();
      return c.PendingStaleLightRemeshes_.size();
    };
    const auto n=size(), published=c.GreedyCache.size();
    const auto pre=q.GetStorageSourceSnapshot();
    auto limit=source==Dependency ? Domain::Dependencies(q,n) :
        source==Refresh ? Domain::Refresh(q,n,request) :
        Domain::Stale(q,n,published,c.MeshFocusValid,request);
    auto contains=[&](glm::ivec3 k) noexcept {
      if(source==Dependency) return c.PendingMeshDependencyInvalidations_.count(k)>0;
      if(source==Refresh) return c.PublishedLightRefreshPending_.count(k)>0;
      return c.PendingStaleLightRemeshes_.count(k)>0;
    };
    Ingress::Witness watch(contains,limit);
    auto drain=[&]{
      Ingress::Scope observing(watch);
      if(source==Dependency) c.DrainMeshDependencyInvalidations(world,request);
      if(source==Refresh) c.DrainPublishedLightRefresh(world,registry,request);
      if(source==Stale) c.DrainStaleLightRemeshDebt(world,registry,request);
    };
    size_t refused=0;
    if(deny)
    {
      observation::Scope scope(0);
      drain();
      refused=observation::State.refusals;
    }
    else drain();
    watch.Check(q);
    require(watch.valid && limit && refused==size_t(deny),"repair source, storage or allocation");
    require(c.PublishedLightRefreshQueue_.size()==c.PublishedLightRefreshPending_.size(),"refresh index");
    out["passes"].push_back({{"source",int(source)},{"request",request},{"before",n},{"after",size()},
        {"published",published},{"frame",q.GetScheduleFrame()},{"refused",refused},{"calls",watch.calls},
        {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
        {"count",limit->coordinates},{"queued",q.GetCount()},
        {"actual",q.GetStorageSourceSnapshot().heap.requested},{"upper",limit->retained}});
  };
  {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    for(int i=0;i<8;++i)
    {
      publish(c,i);
      c.QueueMeshDependencyInvalidation(key(i));
      c.QueueMeshDependencyInvalidation(key(i));
    }
    run(c,Dependency,0,true);
    require(c.PendingMeshDependencyInvalidations_.size()==8 && c.Dirty.empty(),"dependency refusal");
    run(c,Dependency,0);
    require(c.Dirty.GetCount()==4 && c.PendingMeshDependencyInvalidations_.size()==4,"minimum service");
    run(c,Dependency,INT_MAX);
    require(c.Dirty.GetCount()==8 && c.PendingMeshDependencyInvalidations_.empty(),"remaining peers");
    c.QueueMeshDependencyInvalidation(key(2));
    run(c,Dependency,1);
    require(c.Dirty.GetCount()==8 && c.PendingMeshDependencyInvalidations_.empty(),"covered");
  }
  {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    for(int i=0;i<3;++i)
    {
      publish(c,i);
      auto &ticket=c.PublishedLightRefreshPending_[key(i)];
      ticket.position=c.PublishedLightRefreshQueue_.insert(c.PublishedLightRefreshQueue_.end(),key(i));
      ticket.publication_count=i==2?0:1;
      ticket.world_epoch=c.CaptureStore.WorldEpoch();
    }
    run(c,Refresh,0);
    run(c,Refresh,1,true);
    require(c.PublishedLightRefreshQueue_.size()==3 && c.PublishedLightRefreshQueue_.front()==key(1)
            && c.Dirty.empty(),"rotate refused refresh");
    run(c,Refresh,1);
    require(c.Dirty.Contains(key(1)) && !c.Dirty.Contains(key(0)),"next peer");
    run(c,Refresh,INT_MAX);
    require(c.Dirty.Contains(key(0)) && c.Dirty.GetCount()==2 &&
            c.PublishedLightRefreshQueue_.empty(),"stale publication discarded");
  }
  {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    require(!Domain::Stale(c.Dirty,SIZE_MAX,1,true,1) &&
            !Domain::Stale(c.Dirty,1,INT_MAX,true,1),"overflow");
    c.SetMeshRebuildFocus(key(0),2,1);
    c.DirtyAdmitRemaining=0;
    c.Dirty.AdvanceScheduleFrame();
    for(int i:{0,1,8})
    {
      publish(c,i);
      const auto *chunk=world.GetChunkManager().GetChunk(key(i));
      require(chunk && chunk->GetIncarnation(),"resident incarnation");
      c.GetRenderDemandStore().NoteLightCalculationSettled(key(i),c.CaptureStore.WorldEpoch(),
          chunk->GetIncarnation(),chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
      c.GreedyCache.at(key(i)).ProvisionalLightPreview=true;
      if(i!=1) c.QueueStaleLightRemesh(key(i),"fixture");
    }
    run(c,Stale,0);
    run(c,Stale,1);
    require(c.PendingStaleLightRemeshes_.size()==3 && c.Dirty.empty(),"ring discovery");
    run(c,Stale,1,true);
    for(int i=2;i<=4;++i)
    {
      c.Dirty.AdvanceScheduleFrame();
      run(c,Stale,1);
      require(c.Dirty.GetCount()==size_t(i==4),"visible reserve");
    }
    c.Dirty.AdvanceScheduleFrame();
    c.DirtyAdmitRemaining=1;
    run(c,Stale,1);
    require(c.Dirty.Contains(key(0)) && c.Dirty.Contains(key(1)) && c.Dirty.GetCount()==2 &&
            c.HasPendingStaleLightRemesh(key(8)) && !c.DirtyAdmitRemaining,"visible service and distant debt");
  }
  out["status"]="PASS_DIRTY_REPAIRS";
  return out;
}
}
