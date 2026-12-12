#pragma once
#include "World/Streaming/DirtyRebuildDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtyRebuild(int selected)
{
  using Probe=CoordinatorPipelineWriterProbe;
  using Domain=DirtyRebuildDomain;
  using Budget=MeshScheduleBudget;
  using Ingress=ChunkDirtyIngress;
  using Json=nlohmann::json;
  auto require=[](bool ok,const char *why){if(!ok) throw std::runtime_error(why);};
  Json out={{"selected",selected},{"passes",Json::array()}};
  static_assert(Budget::OuterRadius(INT_MAX)==INT_MAX && Budget::OuterRadius(2)==3);
  {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    UBlockWorld world;
    glm::ivec3 a(0,-3,0),b(1,-3,0);
    for(auto k:{a,b}) world.SetBlock(k*CHUNK_SIZE+glm::ivec3(1),8);
    auto &root=c.DeferredSynchronousMeshes;
    {
      observation::Scope denied(0);
      for(auto k:{a,b})
        require(!c.TryAdmitSynchronousMesh(*world.GetChunkManager().GetChunk(k),false,true),"first refusal");
      c.AdmitDeferredSynchronousMeshes(world,0);
      require(!root.Empty() && root.next->chunk->GetCoord()==a,"zero service");
      c.AdmitDeferredSynchronousMeshes(world,1);
      require(root.next->chunk->GetCoord()==b && observation::State.refusals==3,"retry rotation");
    }
    c.AdmitDeferredSynchronousMeshes(world,1);
    require(c.Dirty.Contains(b) && !c.Dirty.Contains(a),"peer service");
    c.AdmitDeferredSynchronousMeshes(world,1);
    require(root.Empty() && c.Dirty.Contains(a),"retry admitted");
    out["retry"]={3,c.Dirty.GetCount()};
    c.SetMeshRebuildFocus(a,3,1);
    c.EnterLitQuiesce=true;
    c.DirtyAdmitRemaining=0;
    int refresh=0;
    c.OnSoftDeferHeld=[&](glm::ivec3){++refresh;};
    for(int i=1;i<=10;++i)
    {
      const auto k=a+glm::ivec3(0,i,0);
      c.SoftDeferHeld.insert(k);
      c.SoftDeferHeldAge.emplace(k,0);
    }
    const auto sources=BoundaryOwnerDomain::RebuildQueues(c);
    Budget measured;
    const auto held=[](glm::ivec3 k) noexcept {return !k.x && !k.z && k.y>=-2 && k.y<=7;};
    Ingress::Witness watch(held,ChunkDirtyStorageDomain::Read(c.Dirty,sources[6],0));
    {
      Ingress::Scope observing(watch);
      Budget::Scope accounting(measured);
      c.RequeueSoftDeferHeld();
    }
    watch.Check(c.Dirty);
    require(watch.valid && c.Dirty.GetCount()==12 && refresh==8 && c.SoftDeferHeld.empty() &&
            c.SoftDeferHeldAge.empty() && measured.visits[size_t(Budget::Pass::Held)]==8,
            "held admission and refresh differ");
    out["held"]={sources[6],refresh,c.Dirty.GetCount(),watch.calls};
  }

  Probe::Callbacks::Regime regime(false);
  Probe::Native::Deadline deadline;
  Probe::Fixture f;
  Probe::Configure(f,selected);
  auto &w=f.physical.world;
  auto &mesh=w.GetMeshService();
  auto &cache=mesh.GetCache();
  const auto &coordinator=w.GetStreamingService()->GetEmergeCoordinator();
  auto run=[&](int n,bool force,int visible,bool skip){
    UFrameDeadline::Get().BeginFrame(50);
    const auto source=coordinator.ReadGpuRecordDomain(w);
    const auto limit=Domain::Read(w,source,n,n,force,visible,skip);
    auto stale=source;
    ++stale.revision;
    require(limit && !Domain::Read(w,stale,n,n,force,visible,skip) &&
            !Domain::Read(w,source,-1,n,force,visible,skip) &&
            !Domain::Read(w,source,INT_MAX,n,true,visible,skip),"supported pre-call projection");
    const auto &v=*limit;
    const auto pre=cache.GetDirtyStorageSourceSnapshot();
    const auto within=[&](glm::ivec3) noexcept {return cache.Dirty.GetCount()<=v.storage.coordinates;};
    Ingress::Witness watch(within,v.storage);
    Budget measured;
    {
      Ingress::Scope observing(watch);
      Budget::Scope accounting(measured);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),n,n,force,visible,0.0,skip);
    }
    watch.Check(cache.Dirty);
    require(watch.valid && measured.valid && measured.resident_scan<=v.passes.resident_scan,
            "rebuild storage or resident bound");
    for(size_t i=0;i<Budget::Count;++i)
      require(measured.visits[i]<=v.passes.visits[i],"walk exceeded pass bound");
    out["passes"].push_back({{"n",n},{"force",force},{"visible",visible},{"skip",skip},
      {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
      {"queues",v.queues},{"resident",v.resident},{"deferred",v.deferred},{"workers",v.workers},
      {"direct",v.direct},{"deliveries",v.deliveries},{"cost",v.per_delivery},{"additional",v.additional},
      {"coordinates",v.storage.coordinates},{"actual",cache.GetDirtyStorageSourceSnapshot().heap.requested},
      {"upper",v.storage.retained},{"calls",watch.calls},{"visits",measured.visits},{"caps",v.passes.visits},
      {"scan",measured.resident_scan},{"scan_limit",v.passes.resident_scan}});
  };
  run(0,false,0,true);
  run(1,false,1,false);
  const auto peer=f.physical.coord+glm::ivec3(2,0,0);
  w.GetBlockWorld().SetBlock(peer*CHUNK_SIZE+glm::ivec3(1),8);
  cache.MarkDirtyPriority(peer);
  require(cache.Dirty.Contains(peer),"sync lane available");
  run(2,true,0,false);
  cache.SetMeshRebuildFocus(f.physical.coord,16,2);
  for(int i=0;i<110;++i)
  {
    const auto k=f.physical.coord+glm::ivec3(i%11-5,0,i/11+1);
    w.GetBlockWorld().SetBlock(k*CHUNK_SIZE+glm::ivec3(1),8);
    if(i%2==0) cache.MarkDirtyPriority(k);
    else cache.MarkDirty(k);
    if(i==0) cache.PrioritizeScreenRayRepair(k);
  }
  require(cache.Dirty.GetCount()>96 && cache.Dirty.GetFirstMeshCount() &&
          cache.Dirty.GetRemeshCount(),"loaded lanes");
  run(3,false,0,false);
  out["gl"]=f.gl;
  out["status"]="PASS_DIRTY_REBUILD";
  return out;
}
}
