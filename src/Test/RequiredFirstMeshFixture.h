#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Mesh/EditMeshRemeshPolicy.h"

namespace cutum::required_first_mesh_fixture
{
using Native = ColumnRecordNativeWriterProbe;
using Json = nlohmann::json;
struct Fixture
{
  Native::Fixture physical;
  std::string kind;
  std::vector<glm::ivec3> coords;
  std::vector<uint32_t> publications;
  std::vector<uint64_t> revisions;
  glm::ivec3 center{0,-3,0};
  BlockId block{8};
};
inline bool Required(glm::ivec3 coord)
{
  return std::max(std::abs(coord.x), std::abs(coord.z)) <= 4;
}
inline void Configure(Fixture &f, const std::string &kind)
{
  Native::Require(kind=="horizontal"||kind=="vertical"||kind=="cross"||
                  kind=="focus"||kind=="beyond-focus"||kind=="render"||
                  kind=="outside"||kind=="batch"||kind=="remesh", "finite required FirstMesh case");
  f.kind=kind;
  Native::Configure(f.physical,LightingMode::Flat);
  Native::Require(Native::Finish(f.physical)["complete"],"actual baseline publication");
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  cache.SetRenderDistanceChunks(4);cache.SetMeshRebuildFocus({0,0,0},4);
  if(kind=="focus"||kind=="beyond-focus")cache.SetMeshRebuildFocus({0,0,0},5);
  if(kind=="render")cache.SetMeshRebuildFocus({0,0,0},3);
  if(kind=="cross")
  {
    auto defs=w.GetBlockRegistry().GetDefinitionsShared();
    const auto old=defs->GetCatalogSnapshot();auto blocks=old->ById;auto names=old->NameToId;
    BlockDefinition plant;plant.Name="required_cross";plant.Physics=BlockPhysicsProfile::Solid();
    plant.Physics.Movement.Occupancy=0.0f;plant.Render.Style=BlockRenderStyle::Cross;
    blocks[10]=plant;names[plant.Name]=10;defs->ReplaceAll(std::move(blocks),std::move(names));f.block=10;
  }
  if(kind=="batch")
  {
    for(int x : {-4,-3,-2,-1,1,2,3,4})f.coords.emplace_back(x,-3,1);
    for(int x=5;x<13;++x)f.coords.emplace_back(x,-3,1);
  }
  else if(kind=="focus")f.coords.emplace_back(-5,-3,0);
  else if(kind=="beyond-focus")f.coords.emplace_back(-6,-3,0);
  else if(kind=="render")f.coords.emplace_back(-4,-3,0);
  else f.coords.emplace_back(kind=="outside"?5:(kind=="vertical"?1:3),-3,0);
  if(kind=="vertical")f.center.y=-6;
  for(auto coord:f.coords)w.GetBlockWorld().SetBlock(coord*16+glm::ivec3(8,8,8),f.block);
  w.GetLightingPipeline().FillAllLoadedChunks(w.GetBlockWorld());
  for(auto coord:f.coords)
  {
    w.NoteChunkSliceLightCalculationSettled(coord);
    if(kind=="cross"||kind=="remesh")
    {
      mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);
      Native::Require(cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())&&cache.HasPublishedSectionDraw(coord),"actual current predecessor");
      Native::Require(mesh.HasDrawableGreedyMesh(coord)==(kind=="remesh"),"actual cross-only or greedy predecessor disposition");
      w.GetBlockWorld().SetBlock(coord*16+glm::ivec3(9,8,8),f.block);
    }
    cache.MarkDirtyPriority(coord,MeshRevisionBumpReason::PriorityWorldCoreRepair);
    int32_t index=-1,size=0;const auto queue=cache.GetDirtyQueueTrace(coord,index,size);
    Native::Require(mesh.IsChunkMeshDirty(coord)&&(kind=="remesh"?queue==3:queue==1),"actual ordinary Remesh or FirstMesh admission");
    Native::Require(!cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld()),"actual unpublished geometry");
    f.publications.push_back(cache.GetPublishCount(coord));f.revisions.push_back(mesh.GetChunkMeshRevision(coord));
  }
}
inline int Operation(Fixture &f)
{
  return f.physical.world.GetMeshService().DropRemeshDirtyBeyondRadius(f.center,1,2,false);
}
inline Json Inspect(Fixture &f)
{
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  int required=0,outside=0;bool data=true,prior=true,revisions=true;
  for(size_t n=0;n<f.coords.size();++n)
  {
    const auto coord=f.coords[n];data&=w.GetBlockWorld().GetBlock(coord*16+glm::ivec3(8,8,8))==f.block;
    if(f.kind=="cross"||f.kind=="remesh")data&=w.GetBlockWorld().GetBlock(coord*16+glm::ivec3(9,8,8))==f.block;
    prior&=cache.GetPublishCount(coord)==f.publications[n]&&(!f.publications[n]||cache.HasPublishedSectionDraw(coord));
    revisions&=mesh.GetChunkMeshRevision(coord)==f.revisions[n];
    if(mesh.IsChunkMeshDirty(coord)){if(Required(coord)||f.kind=="focus")++required;else ++outside;}
  }
  return {{"data_preserved",data},{"predecessor_preserved",prior},{"mesh_revisions_unchanged",revisions},
          {"required_owners",required},{"outside_owners",outside}};
}
inline Json PhysicsImmediate(const std::string &kind)
{
  Json out = {{"status", "FAIL"}, {"mode", kind}};
  try
  {
    Native::Deadline deadline;
    Native::Fixture f;
    Native::Configure(f, kind == "flat" ? LightingMode::Flat : LightingMode::Full);
    auto &w = f.world;
    auto &mesh = w.GetMeshService();
    auto &cache = mesh.GetCache();
    auto &data = w.GetBlockWorld();
    std::unordered_set<glm::ivec3, IVec3Hash> touched;
    PhysicsImmediateBatch batch;
    const auto publish = [&](glm::ivec3 pos)
    {
      mesh.MarkBlocksChunkDirtyBatchFromEdit(data, &w.GetBlockRegistry(), {pos}, touched,
                                             true, false, false, nullptr, kind == "baseline" ? nullptr : &batch);
    };
    const auto start = cache.GetPublishCount(f.coord);
    publish({8,-40,8});
    const auto first = cache.GetPublishCount(f.coord);
    Native::Require(first > start && cache.IsPublishedMeshCurrentForInputs(f.coord, data),
                    "first physical publication");
    for (int n = 0; n < 16; ++n)
      publish({8,-40,8});
    const auto repeats = cache.GetPublishCount(f.coord) - first;
    out["repeat_publications"] = repeats;
    Native::Require(repeats == (kind == "baseline" ? 16 : 0), "duplicate publication count");
    data.SetBlock({9,-40,8}, 8);
    Native::Settle(f);
    const auto before_change = cache.GetPublishCount(f.coord);
    publish({9,-40,8});
    Native::Require(cache.GetPublishCount(f.coord) > before_change &&
                        cache.IsPublishedMeshCurrentForInputs(f.coord, data),
                    "changed inputs must republish");
    if (kind != "baseline")
    {
      out["reused"] = batch.reused;
      Native::Require(batch.reused == 16, "every unchanged publication reused");
      const auto changed = cache.GetPublishCount(f.coord);
      PhysicsImmediateBatch fresh;
      mesh.MarkBlocksChunkDirtyBatchFromEdit(data, &w.GetBlockRegistry(), {{9,-40,8}}, touched,
                                             true, false, false, nullptr, &fresh);
      Native::Require(cache.GetPublishCount(f.coord) > changed, "next tick has no reuse");
      PhysicsImmediateBatch full;
      for (int n=1; n<=32; ++n)
        full.Record({n,0,0}, 1, 1);
      const auto before_overflow = cache.GetPublishCount(f.coord);
      for (int n=0; n<2; ++n)
        mesh.MarkBlocksChunkDirtyBatchFromEdit(data, &w.GetBlockRegistry(), {{9,-40,8}}, touched,
                                               true, false, false, nullptr, &full);
      Native::Require(cache.GetPublishCount(f.coord) == before_overflow + 2,
                      "full batch falls back to actual builds");
      const glm::ivec3 peer(1,-3,0);
      publish({15,-40,8});
      Native::Require(touched.count(peer) && !cache.GetPublishCount(peer),
                      "empty boundary neighbor never counted as a publication");
      if (kind == "flat")
      {
        data.SetBlock({16,-40,8}, 8);
        w.GetLightingPipeline().FillAllLoadedChunks(data);
        w.NoteChunkSliceLightCalculationSettled(peer);
        publish({15,-40,8});
        Native::Require(cache.IsPublishedMeshCurrentForInputs(peer, data) &&
                            cache.IsPublishedMeshCurrentForInputs(f.coord, data),
                        "late boundary peer and center both published");
        const auto peer_before = cache.GetPublishCount(peer);
        publish({15,-40,8});
        Native::Require(peer_before > 0 && cache.GetPublishCount(peer) == peer_before,
                        "current peer reused after successful retry");
      }
    }
    out["status"] = "PASS";
  }
  catch (const std::exception &e) {out["exception"] = e.what();}
  return out;
}

inline Json Run(const std::string &kind,int prefix)
{
  Json out={{"schema","required-first-mesh.v1"},{"status","FAIL"},{"case",kind},{"prefix",prefix},
            {"stable_flat_startup_qualified",false},{"B03_complete",false}};
  try
  {
    Native::Require(prefix>=-1&&prefix<64,"finite required FirstMesh cutoff");Native::Deadline deadline;Fixture f;Configure(f,kind);
    out["before"]=Inspect(f);size_t attempts{},refusals{};bool propagated=false;int dropped=0;
    if(prefix<0){observation::Scope measured;dropped=Operation(f);attempts=observation::Snapshot().attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));try{dropped=Operation(f);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;out["dropped"]=dropped;out["after"]=Inspect(f);
    if(prefix<0)Native::Require(attempts<64,"finite actual maintenance allocations");
    else Native::Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"actual original maintenance cutoff");
    Native::Require(out["after"]["data_preserved"]&&out["after"]["predecessor_preserved"]&&out["after"]["mesh_revisions_unchanged"],"maintenance preserves actual data/publication/revisions");
    if(prefix>=0)Operation(f);
    const bool prunable=kind=="beyond-focus"||kind=="outside"||kind=="remesh";
    if(kind=="batch")
    {
      if(prefix<0)Native::Require(dropped==6&&out["after"]["required_owners"]==8&&out["after"]["outside_owners"]==2,"six outside drops retain all8 actual required FirstMesh owners");
      if(prefix<0)Native::Require(Operation(f)==2,"second bounded outside retirement");
      else for(int tick=0;tick<3&&Inspect(f)["outside_owners"]!=0;++tick)
        Native::Require(Operation(f)<=6,"original retry drop cap");
      out["retry"]=Inspect(f);Native::Require(out["retry"]["required_owners"]==8&&out["retry"]["outside_owners"]==0,"identical retry preserves required owners");
    }
    else
    {
      out["retry"]=Inspect(f);
      Native::Require(prunable?(out["retry"]["required_owners"]==0&&out["retry"]["outside_owners"]==0):(out["retry"]["required_owners"]==1),"required FirstMesh survives eye-shell pruning;original outside/remesh retirement remains");
      if(prefix<0)Native::Require(dropped==(prunable?1:0),"exact original single-key drop disposition");
    }
    auto &w=f.physical.world;
    for(auto coord:f.coords)
    {
      w.GetMeshService().RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);
      Native::Require(w.HasCurrentChunkSlicePublication(coord),"actual current successor after maintenance");
    }
    out["actual_current_successors"]=f.coords.size();
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_REQUIRED_FIRST_MESH_REQUIRES_NATIVE_AND_FULL_B03";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
