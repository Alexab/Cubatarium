#pragma once
#include "Render/Mesh/DirtyMotionDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json RunDirtyMotion(int selected)
{
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"status","FAIL"},{"selected",selected},{"passes",Json::array()}};
  try
  {
    Probe::Callbacks::Regime regime(false);
    Probe::Native::Deadline deadline;
    Probe::Fixture f;
    Probe::Configure(f,selected);
    out["gl"]=f.gl;
    auto &w=f.physical.world;
    auto &cache=w.GetMeshService().GetCache();
    const auto target=f.physical.coord;
    const glm::ivec3 pin=target+glm::ivec3(5,0,0);
    w.GetBlockWorld().SetBlock(pin*CHUNK_SIZE+glm::ivec3(1),8);
    cache.MarkDirtyPriority(pin);
    Probe::Native::Require(cache.PrioritizeScreenRayRepair(pin)&&cache.HasScreenRayRepairPin(pin)&&
                          !cache.IsChunkMeshDirty(target),"independent pin before movement");
    const auto held=[&]{return Probe::Full(f)?cache.IsPendingGpuQueued(target):
                                           cache.GetMeshCompletedSize()==1;};
    const auto run=[&](glm::ivec3 focus,bool deny,bool transfer){
      const auto pre=cache.GetDirtyStorageSourceSnapshot();
      DirtyMotionDomain::Witness watch;
      size_t refusals{};
      {
        DirtyMotionDomain::Scope observe(watch);
        if(deny)
        {
          observation::Scope rejected(0);
          cache.CancelAsyncInFlightKeepDirty(focus,0);
          refusals=observation::Snapshot().refusals;
        }
        else cache.CancelAsyncInFlightKeepDirty(focus,0);
      }
      const auto post=cache.GetDirtyStorageSourceSnapshot();
      Probe::Native::Require(watch.valid&&watch.limit&&watch.refused==deny&&watch.committed!=deny&&
          (refusals>0)==deny&&watch.limit->original==pre.heap.requested&&
          (watch.staged!=0)==transfer&&held()!=transfer&&cache.IsChunkMeshDirty(target)==transfer&&
          cache.HasScreenRayRepairPin(pin),"owned predecessor, protected pin and exact retry");
      const auto &limit=*watch.limit;
      out["passes"].push_back({{"sources",watch.sources},{"staged",watch.staged},{"checks",watch.checks},
        {"refusals",refusals},{"held",held()},{"dirty",cache.IsChunkMeshDirty(target)},
        {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
        {"original",limit.original},{"actual",post.heap.requested},{"coordinates",limit.storage.coordinates},
        {"retained",limit.storage.retained},{"transient",limit.storage.transient},{"both",limit.simultaneous}});
    };
    run(target,false,false);
    run(pin,true,false);
    run(pin,false,true);
    Probe::Native::Require(cache.ParkDirtyWithinHorizontalRadius(pin,0)==1&&
        cache.IsChunkMeshDirty(target)&&!cache.HasScreenRayRepairPin(pin),"park only protected focus");
    cache.RemoveChunk(target);
    cache.RemoveChunk(pin);
    Probe::Native::Require(!cache.IsChunkMeshDirty(target)&&!cache.IsChunkMeshDirty(pin),"retire moved work");
    out["status"]="PASS_DIRTY_MOTION";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
