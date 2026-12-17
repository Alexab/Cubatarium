#pragma once
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/DirtyStreamingReserve.h"
#include "World/Streaming/CooperativeDirtyPatch.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace cutum::chunk_dirty_storage_owner_fixture
{
inline int Run(const char *path)
{
  if(std::filesystem::exists(path))return 2;
  using Json=nlohmann::json;Json report={{"schema","chunk-dirty-storage-owner-p1.v1"},
    {"global_cardinality_qualified",false}};int code=1;
  const auto require=[](bool value,const char *message){if(!value){observation::State.fail_after=SIZE_MAX;throw std::runtime_error(message);}};
  try
  {
    // World and all unrelated owners predate this epoch. Only the actual
    // cache's Dirty reserve requests are new, and are checked independently.
    auto world=std::make_unique<UWorld>(nullptr,nullptr);auto &cache=world->GetMeshService().GetCache();
    const auto before=cache.GetDirtyStorageSourceSnapshot();
    require(before.Complete()&&!cache.GetDirtyCount(),"actual empty cache Dirty source");
    ChunkDirtyStorageSource after;size_t observed{},new_buffers{},replaced_buffers{};bool queries{};
    {observation::Scope epoch;cache.ReserveDirtyCapacity(4096);after=cache.GetDirtyStorageSourceSnapshot();
      observed=observation::State.live;
      for(size_t i=0;i<after.Count;++i)
      {
        require(!after.cells[i].elements&&!before.cells[i].elements,"reserve leaves logical demand empty");
        if(after.cells[i].capacity!=before.cells[i].capacity)
        {new_buffers+=after.cells[i].buffer_requested;replaced_buffers+=before.cells[i].buffer_requested;}
      }
      const auto attempts=observation::State.attempts,refusals=observation::State.refusals;
      observation::State.fail_after=attempts;
      const auto repeated=cache.GetDirtyStorageSourceSnapshot();
      queries=repeated.Complete()&&repeated.owner==after.owner&&repeated.heap.requested==after.heap.requested&&
        observation::State.attempts==attempts&&observation::State.refusals==refusals;
      observation::State.fail_after=SIZE_MAX;
      require(after.Complete()&&after.owner==before.owner&&queries&&!cache.GetDirtyCount()&&
        observed==new_buffers&&new_buffers>replaced_buffers&&
        after.heap.requested==before.heap.requested-replaced_buffers+new_buffers,
        "actual cache retained Dirty source equals independent reserve requests");}
    world.reset();require(!observation::State.live&&!observation::State.blocks,"actual world destruction retires new Dirty buffers0");
    auto live=std::make_unique<UWorld>(nullptr,nullptr);
    auto &service=live->GetMeshService();
    auto &target=service.GetCache();
    const glm::ivec3 a{-4,-2,7}, b{4,2,-7};
    const auto check=[&](const ChunkDirtyStorageDomain &limit) {
      const auto actual=target.GetDirtyStorageSourceSnapshot();
      require(actual.Complete()&&actual.owner==limit.owner&&actual.heap.requested<=limit.retained,
              "same cache projection");
      for(size_t i=0;i<actual.Count;++i)
      {
        const auto &x=actual.cells[i], &y=limit.cells[i];
        require(x.capacity<=y.capacity&&x.elements<=y.elements&&x.requested<=y.requested&&
                x.buffer_requested<=y.buffer_requested,"actual reserve and demand within interval");
      }
    };
    URuntimeTuning tuning;
    const auto initial=DirtyStreamingReserve::Select(tuning,0,0);
    require(!initial.Project(service,std::nullopt)&&!target.PrioritizeScreenRayRepair(a),
            "missing coordinate bound or absent ray target");
    const auto birth=initial.Project(service,2).value();
    service.MarkDirtyPriority(a);
    service.MarkDirtyPriority(a);
    service.MarkDirtyPriority(b);
    require(target.GetDirtyCount()==2&&target.PrioritizeScreenRayRepair(a)&&
            target.HasScreenRayRepairPin(a),"signed priority and duplicate");
    check(birth);
    struct Row {int base,thrash,threshold,pressure,pending,expected;bool busy;};
    const Row routes[]={
      {1,320,12,0,0,1,false}, {800,240,12,1,0,240,true},
      {800,240,12,0,11,800,false}, {1200,320,12,0,12,320,true},
      {1200,320,12,0,11,1200,false}, {1200,280,12,2,0,280,true},
      {2000,480,12,0,13,480,true}, {2000,480,0,0,30,2000,false},
      {1200,0,12,2,15,1200,true}, {100,320,12,1,0,100,true},
      {0,320,12,2,12,0,true}, {-1,320,12,0,0,0,false}};
    for(const auto &row:routes)
    {
      tuning.DirtySoftCap=row.base;
      tuning.DirtyThrashSoftCap=row.thrash;
      tuning.DirtyThrashAsyncMin=row.threshold;
      const auto policy=DirtyStreamingReserve::Select(tuning,row.pressure,row.pending);
      require(policy.requested==static_cast<size_t>(row.expected)&&policy.under_pressure==row.busy,
              "reserve policy and pruning pressure");
      const auto limit=policy.Project(service,0).value();
      const auto pre=target.GetDirtyStorageSourceSnapshot();
      policy.Apply(service);
      check(limit);
      const auto post=target.GetDirtyStorageSourceSnapshot();
      require(limit.coordinates==2&&target.GetDirtyCount()==2&&target.HasScreenRayRepairPin(a)&&
              post.cells[0].capacity==std::max(pre.cells[0].capacity,policy.requested),
              "reserve retains priority and prior allocation");
      report["profiles"].push_back({row.base,row.thrash,row.threshold,row.pressure,row.pending,
          policy.requested,policy.under_pressure,pre.cells[0].capacity,post.cells[0].capacity,
          limit.coordinates,post.heap.requested,limit.retained});
    }
    const auto end=initial.Project(service,0).value();
    target.RemoveChunk(a);
    require(!target.HasScreenRayRepairPin(a)&&target.GetDirtyCount()==1&&target.IsChunkMeshDirty(b),
            "remove only one signed target and its pin");
    check(end);
    target.RemoveChunk(b);
    check(end);
    const auto empty=initial.Project(service,0).value();
    require(!empty.coordinates&&!target.GetDirtyCount()&&empty.cells[0].capacity>=2000,
            "empty live cache retains its earlier capacity");
    service.MarkDirtyPriority(a);
    require(target.GetDirtyCount()==1&&!target.HasScreenRayRepairPin(a),"fresh ticket after removal");
    target.RemoveChunk(a);
    report["retained_capacity"]=empty.cells[0].capacity;
    report["signed_retirement_reentry"]=true;
    using Ingress = ChunkDirtyIngress;
    const auto terrain=[&](glm::ivec3 center,int low,int high,bool neighbors,int mode) {
      const auto region=DirtyStreamingReserve::Terrain(center,low,high,neighbors);
      const auto limit=DirtyStreamingReserve{}.Project(service,region.Size());
      Ingress::Witness watch(region,limit);
      const auto start=target.GetDirtyCount();
      {
        Ingress::Scope scope(watch);
        if(mode==0) service.MarkTerrainChunkMeshDirtySeamed(center,low,high,neighbors);
        if(mode==1) service.MarkTerrainChunkMeshDirtySeamedPriority(center,low,high,neighbors);
        if(mode==2) service.MarkColumnMeshDirty(center.x*CHUNK_SIZE,center.z*CHUNK_SIZE,low,high);
      }
      require(watch.valid&&limit&&region.Size(),"signed terrain ingress");
      check(*limit);
      const auto calls=watch.calls[Ingress::First]+watch.calls[Ingress::Remesh];
      require(calls==*region.Size(),"each signed slice admitted");
      report["terrain"].push_back({low,high,neighbors,mode,start,calls,limit->coordinates,
                                  target.GetDirtyCount(),limit->retained,
                                  target.GetDirtyStorageSourceSnapshot().heap.requested});
    };
    terrain(a,-17,16,false,0);
    terrain(a,-17,16,true,1);
    terrain(a,-17,16,true,1);
    terrain(b,-1,0,true,2);
    terrain(b,2,1,false,0);
    require(!DirtyStreamingReserve::Terrain(a,INT_MIN,INT_MAX,true).Size(),
            "full signed terrain fanout cannot fit the supported count");
    report["terrain_overflow_rejected"]=true;
    auto creation=std::make_unique<UWorld>(nullptr,nullptr);
    auto &mesh=creation->GetMeshService();
    auto &cache2=mesh.GetCache();
    auto &blocks=creation->GetBlockWorld();
    auto &manager=blocks.GetChunkManager();
    manager.SetBlock({-320,0,-320},static_cast<BlockId>(1));
    manager.SetBlock({320,16,320},static_cast<BlockId>(1));
    const glm::ivec3 pin{42,4,43}, removed{-2,-2,-2};
    mesh.MarkDirtyPriority(pin);
    require(cache2.PrioritizeScreenRayRepair(pin)&&cache2.GetDirtyCount()==1,"existing first pin");
    const CooperativeDirtyPatch patch(-16,31,-16,15,-64,-1);
    const auto pass=CooperativeDirtyPass::Read(*creation,patch,{2000,false});
    require(pass.Current(*creation)&&!pass.Current(*live)&&patch.Coordinates()==80&&
            pass.limit->coordinates==83&&manager.GetResidentChunkCount()==2,"physical plus seam union");
    require(!CooperativeDirtyPatch(INT_MIN,INT_MAX,INT_MIN,INT_MAX,-64,0).Coordinates()&&
            CooperativeDirtyPatch(-16,31,-16,15,0,-1).Coordinates()==40&&
            CooperativeDirtyPatch(-16,31,-16,15,32,-1).Coordinates()==0,"large and clipped patch");
    const auto belongs=[&](glm::ivec3 key) noexcept {return pass.Contains(*creation,key);};
    Ingress::Witness repeated(belongs,pass.limit);
    size_t stable{};
    {
      Ingress::Scope scope(repeated);
      cache2.MarkAllDirtyFromWorld(blocks,false);
      require(cache2.GetDirtyCount()==3,"visit physical positions outside patch");
      for(int frame=0;frame<128;++frame)
      {
        if(frame)
        {
          cache2.RemoveChunk(removed);
          require(cache2.GetDirtyCount()==82,"retire one seam target");
        }
        DirtyStreamingReserve{frame%2?size_t{320}:size_t{2000},false}.Apply(mesh);
        pass.patch.Apply(mesh);
        const auto now=cache2.GetDirtyStorageSourceSnapshot();
        if(!frame)stable=now.heap.requested;
        require(pass.Current(*creation)&&repeated.valid&&cache2.GetDirtyCount()==83&&
                cache2.HasScreenRayRepairPin(pin)&&now.heap.requested==stable&&
                stable<=pass.limit->retained,"sustained same-region reentry and retained capacity");
      }
    }
    const auto calls=repeated.calls[Ingress::First]+repeated.calls[Ingress::Remesh];
    require(calls==2+128*216,"physical and overlapping seam requests");
    Ingress::Witness outside(belongs,pass.limit);
    {Ingress::Scope scope(outside);mesh.MarkDirtyPriority({72,0,81});}
    require(!outside.valid,"uncounted external coordinate");
    manager.SetBlock({640,32,640},static_cast<BlockId>(1));
    require(!pass.Current(*creation),"resident revision invalidates projection");
    report["cooperative"]={{"frames",128},{"requests",calls},{"coordinates",pass.limit->coordinates},
      {"retained",stable},{"bound",pass.limit->retained},{"patch",*patch.Coordinates()},
      {"revision_rejected",true},{"outside_rejected",true}};
    report.update({{"status","PASS_SCOPED_ACTUAL_CACHE_DIRTY_BRIDGE"},{"failures",0},
      {"cells",after.Count},{"present",after.present},{"before",before.heap.requested},{"after",after.heap.requested},
      {"ordinary_new_buffers",observed},{"replaced_old_buffers",replaced_buffers},
      {"no_demand",true},{"metadata_requests",0},{"retired",true}});code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report.update({{"status","FAIL"},{"failures",1},{"exception",error.what()}});}
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return out?code:2;
}
}
