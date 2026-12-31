#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Test/OrdinaryNewObservation.h"

namespace cutum::mesh_dependency_retirement_fixture
{
using Native=ColumnRecordNativeWriterProbe;
using Json=nlohmann::json;
struct Fixture
{
  Native::Fixture physical;
  std::string kind;
  std::vector<glm::ivec3> coords;
  std::vector<uint32_t> publications;
  std::vector<const void *> vertices;
  std::vector<uint64_t> revisions;
};
inline void Configure(Fixture &f,const std::string &kind)
{
  Native::Require(kind=="current"||kind=="stale"||kind=="batch","finite dependency retirement case");
  f.kind=kind;Native::Configure(f.physical,LightingMode::Flat);Native::Require(Native::Finish(f.physical)["complete"],"real current initial publication");
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  const int count=kind=="batch"?21:1;
  for(int n=0;n<count;++n)
  {
    const glm::ivec3 coord(n*3,-3,0);f.coords.push_back(coord);
    if(n)w.GetBlockWorld().SetBlock(coord*16+glm::ivec3(8,8,8),8);
  }
  if(kind=="batch")
  {
    w.GetLightingPipeline().FillAllLoadedChunks(w.GetBlockWorld());
    for(auto coord:f.coords){w.NoteChunkSliceLightCalculationSettled(coord);mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);}
  }
  for(auto coord:f.coords)
  {
    Native::Require(cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())&&mesh.HasDrawableGreedyMesh(coord),"actual current dependency prerequisite");
    const auto *batches=cache.DebugGetChunkBatches(coord);Native::Require(batches&&!batches->empty()&&!batches->front().vertices.empty(),"actual retained CPU predecessor");
    f.publications.push_back(cache.GetPublishCount(coord));f.vertices.push_back(batches->front().vertices.data());f.revisions.push_back(mesh.GetChunkMeshRevision(coord));
  }
  if(kind=="stale")
  {
    w.GetBlockWorld().SetBlock({9,-40,8},8);
    Native::Require(!cache.IsPublishedMeshCurrentForInputs(f.coords.front(),w.GetBlockWorld()),"actual geometry change invalidates publication proof");
  }
  for(auto coord:f.coords)
  {
    cache.QueueMeshDependencyInvalidation(coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);
    cache.QueueMeshDependencyInvalidation(coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);
  }
  Native::Require(cache.GetMeshDependencyInvalidationBacklogN()==count,"actual repeated notification coalesces by key");
}
inline void Operation(Fixture &f)
{
  auto &w=f.physical.world;
  w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,0,false,0,0.0,true);
}
inline Json Inspect(Fixture &f)
{
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  bool retained=true,data=true,current=true,work=false,revisions=true;
  for(size_t n=0;n<f.coords.size();++n)
  {
    const auto coord=f.coords[n];const auto *batches=cache.DebugGetChunkBatches(coord);
    retained&=cache.GetPublishCount(coord)==f.publications[n]&&batches&&!batches->empty()&&batches->front().vertices.data()==f.vertices[n]&&mesh.HasDrawableGreedyMesh(coord);
    data&=w.GetBlockWorld().GetBlock(coord*16+glm::ivec3(8,8,8))==8;
    current&=cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld());
    work|=mesh.IsChunkMeshDirty(coord)||mesh.IsRemeshAfterApplyPending(coord)||mesh.HasInflightMeshBuild(coord)||mesh.IsPendingGpuApply(coord);
    revisions&=mesh.GetChunkMeshRevision(coord)==f.revisions[n];
  }
  data&=w.GetBlockWorld().GetBlock({8,-48,8})==8&&w.GetBlockWorld().GetBlock({8,-40,8})==8;
  if(f.kind=="stale")data&=w.GetBlockWorld().GetBlock({9,-40,8})==8;
  return {{"data_preserved",data},{"predecessor_preserved",retained},{"all_current",current},{"executable_owner",work},
    {"mesh_revisions_unchanged",revisions},{"backlog",cache.GetMeshDependencyInvalidationBacklogN()},
    {"redundant_repair_skips",cache.GetRedundantRepairSkipCount()}};
}
inline Json Run(const std::string &kind,int prefix)
{
  Json out={{"schema","mesh-dependency-retirement.v1"},{"status","FAIL"},{"case",kind},{"prefix",prefix},
    {"G03_complete",false},{"G04_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(prefix>=-1&&prefix<64,"finite dependency cutoff");Native::Deadline deadline;Fixture f;Configure(f,kind);
    out["before"]=Inspect(f);size_t attempts{},refusals{};bool propagated=false;
    if(prefix<0){observation::Scope measured;Operation(f);attempts=observation::Snapshot().attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));try{Operation(f);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;out["after"]=Inspect(f);
    if(prefix<0)Native::Require(attempts<64,"finite original dependency allocation membership");
    else Native::Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"real original dependency cutoff reached");
    Native::Require(out["after"]["data_preserved"]&&out["after"]["predecessor_preserved"],"dependency operation preserves real data and predecessor");
    if(kind=="batch"&&prefix<0)Native::Require(out["after"]["backlog"]==17&&out["after"]["mesh_revisions_unchanged"]&&!out["after"]["executable_owner"],"current dependency retirement charges original4-row progress budget");
    if(kind=="current"&&prefix<0)Native::Require(out["after"]["backlog"]==0&&out["after"]["mesh_revisions_unchanged"]&&!out["after"]["executable_owner"],"current dependency retires without new mesh work");
    for(int tick=0;tick<6&&f.physical.world.GetMeshService().GetCache().GetMeshDependencyInvalidationBacklogN();++tick)Operation(f);
    out["retry"]=Inspect(f);Native::Require(out["retry"]["data_preserved"]&&out["retry"]["backlog"]==0,"identical bounded dependency retry retires debt");
    if(kind=="stale")Native::Require(out["retry"]["executable_owner"]||out["retry"]["all_current"],"stale geometry retains actual work or current successor");
    else Native::Require(out["retry"]["predecessor_preserved"]&&out["retry"]["mesh_revisions_unchanged"]&&!out["retry"]["executable_owner"],"settled current publications remain unchanged");
    if(kind=="stale")
    {
      auto &w=f.physical.world;w.GetMeshService().RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),f.coords.front());
      Native::Require(w.HasCurrentChunkSlicePublication(f.coords.front()),"real stale dependency successor publication");out["actual_current_successor"]=true;
    }
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_DEPENDENCY_RETIREMENT_REQUIRES_NATIVE_AND_FULL_B03";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
