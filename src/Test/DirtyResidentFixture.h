#pragma once
#include "World/Streaming/DirtyResidentDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtyResident(int selected)
{
  using D=DirtyResidentDomain;
  using H=D::History;
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"selected",selected},{"status","FAIL"},{"rows",Json::array()}};
  try
  {
    Probe::Callbacks::Regime regime(false);
    Probe::Native::Deadline deadline;
    Probe::Fixture f;
    Probe::Configure(f,selected);
    out["gl"]=f.gl;
    auto &w=f.physical.world;
    auto &mesh=w.GetMeshService();
    auto &cache=mesh.GetCache();
    auto &dirty=cache.Dirty;
    auto &blocks=w.GetBlockWorld();
    auto &chunks=blocks.GetChunkManager();
    glm::ivec3 key(-4,-3,-5);
    const auto point=[](glm::ivec3 k){return k*CHUNK_SIZE+glm::ivec3(1);};
    blocks.SetBlock(point(key),8);
    blocks.SetBlock(point(key+glm::ivec3(0,0,1)),8);
    const auto n=chunks.GetResidentChunkCount();
    const auto initial=dirty.GetStorageSourceSnapshot();
    const auto profile=H::Read(dirty,std::array<H::Interval,2>{{{n,0},{n,0}}});
    const auto undersized=H::Read(dirty,std::array<H::Interval,1>{{{n-1,0}}});
    const auto reserve=H::Read(dirty,std::array<H::Interval,1>{{{n,1}}});
    UChunkDirtySet other;
    const auto foreign=H::Read(other,std::array<H::Interval,1>{{{n,0}}});
    Probe::Native::Require(profile && undersized && reserve && foreign &&
        !D::Covers(*profile,*reserve) && !D::Covers(*profile,*foreign),"profile controls");
    {
      D::Batch denied(w,*undersized);
      Probe::Native::Require(!denied.Check(),"undersized");
    }
    out["profile"]={n,initial.cells[0].elements,initial.cells[1].elements,
                    initial.cells[8].elements,initial.cells[9].elements,
                    profile->storage.coordinates,profile->storage.retained,profile->storage.transient};
    const auto advance=[&]{
      mesh.RemoveChunk(key);
      chunks.RemoveChunk(key);
      --key.x;
      blocks.SetBlock(point(key),8);
    };
    {
      D::Batch stale(w,*profile);
      Probe::Native::Require(stale.Check(),"initial binding");
      advance();
      Probe::Native::Require(n==chunks.GetResidentChunkCount() && !stale.Check(),"stale binding");
    }
    for(int pass=0;pass<32;++pass)
    {
      if(pass) advance();
      D::Batch batch(w,*profile);
      Probe::Native::Require(batch.Check() && batch.count==n,"rebind");
      const auto p=point(key);
      const auto tickets=mesh.MarkMissingSlicesDirtyPriority(blocks,key,-48,-33);
      mesh.MarkColumnMeshDirty(p.x,p.z,-48,-33);
      mesh.MarkTerrainChunkMeshDirtySeamedPriority(key,-48,-33,true);
      mesh.MarkTerrainChunkMeshDirtySeamed(key,-48,-33,true);
      mesh.MarkDirty(key);
      mesh.MarkDirtyPriority(key);
      mesh.RequeueDirtyPriority(key,MeshRevisionBumpReason::PriorityDirtyEnqueued);
      cache.MarkDirty(key);
      cache.MarkDirtyPriority(key);
      mesh.MarkAllDirtyFromWorld(blocks);
      (void)dirty.begin();
      Probe::Native::Require(batch.Check() && dirty.Contains(key) && tickets==1,"resident routes");
      const auto post=dirty.GetStorageSourceSnapshot();
      const auto &limit=*batch.watch.limit;
      out["rows"].push_back({key.x,batch.revision,batch.count,batch.watch.calls,
          limit.coordinates,limit.retained,post.heap.requested,dirty.GetCount(),tickets});
    }
    {
      D::Batch missing(w,*profile);
      Probe::Native::Require(missing.Check(),"before pin");
      auto absent=key+glm::ivec3(0,0,100);
      dirty.PrioritizeRemesh(absent);
      Probe::Native::Require(!missing.Check(),"foreign pin");
      dirty.Erase(absent);
    }
    out["status"]="PASS_DIRTY_RESIDENT";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
