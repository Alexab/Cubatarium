#pragma once
#include "World/Streaming/DirtyStreamingReserve.h"

namespace cutum
{
inline nlohmann::json RunDirtyTraversal()
{
  using Json=nlohmann::json;
  auto require=[](bool ok,const char *why){if(!ok) throw std::runtime_error(why);};
  Json out={{"admissions",Json::array()}};
  UBlockWorld world;
  auto service=std::make_unique<UWorldMeshService>();
  auto &mesh=*service;
  auto &chunks=world.GetChunkManager();
  const glm::ivec3 k(-2,-3,1);
  auto query=[&](glm::ivec3 center,int radius,bool expected,glm::ivec3 nearest){
    mesh.BeginHoleQueryFrame(center);
    glm::ivec3 found{};
    bool hit=false;
    require(mesh.HasMissingGreedyMeshInHorizontalRadius(world,center,radius,nullptr,&hit)==expected &&
            !hit,"missing presence");
    require(mesh.FindNearestMissingGreedyMesh(world,center,radius,found)==expected &&
            (!expected || found==nearest),"nearest rank");
    require(mesh.HasMissingGreedyMeshInHorizontalRadius(world,center,radius,nullptr,&hit)==expected &&
            hit==(radius>=0),"same-frame lookup");
  };
  auto admit=[&](int low,int high,int expected){
    const auto region=DirtyStreamingReserve::Terrain(k,low,high,false);
    const auto pre=mesh.GetCache().GetDirtyStorageSourceSnapshot();
    const auto limit=DirtyStreamingReserve::Missing(mesh,region,chunks.GetResidentChunkCount());
    auto allowed=[&](glm::ivec3 coord) noexcept {
      const auto *chunk=chunks.GetChunk(coord);
      return region.Contains(coord) && chunk && !chunk->IsAirOnly();
    };
    ChunkDirtyIngress::Witness watch(allowed,limit);
    int marked;
    {
      ChunkDirtyIngress::Scope scope(watch);
      marked=mesh.MarkMissingSlicesDirtyPriority(world,k,low,high);
    }
    const auto post=mesh.GetCache().GetDirtyStorageSourceSnapshot();
    require(limit && marked==expected && watch.valid && watch.calls[ChunkDirtyIngress::First]==expected &&
            post.heap.requested<=limit->retained,"missing admissions");
    out["admissions"].push_back({{"height",*region.Size()},{"resident",chunks.GetResidentChunkCount()},
      {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
      {"count",limit->coordinates},{"actual",post.heap.requested},{"upper",limit->retained},
      {"marked",marked},{"calls",watch.calls}});
  };
  const int low=k.y*CHUNK_SIZE;
  query(k,0,false,k);
  admit(low,low+15,0);
  world.SetBlock(k*CHUNK_SIZE,8);
  auto *chunk=chunks.GetChunk(k);
  require(chunk!=nullptr,"negative section");
  const auto incarnation=chunk->GetIncarnation();
  chunk->SetBlockLocal({},BLOCK_AIR);
  int tested=0;
  for(int z=0;z<CHUNK_SIZE;++z)
    for(int y=0;y<CHUNK_SIZE;++y)
      for(int x=0;x<CHUNK_SIZE;++x)
      {
        const glm::ivec3 local(x,y,z);
        chunk->SetBlockLocal(local,8);
        require(chunk->GetNonAirCount()==1,"single block");
        query(k,0,true,k);
        chunk->SetBlockLocal(local,BLOCK_AIR);
        require(chunk->IsAirOnly(),"clear last block");
        query(k,0,false,k);
        ++tested;
      }
  out["positions"]=tested;
  admit(low,low+15,0);
  chunk->SetBlockLocal(glm::ivec3(1),8);
  query(k,-1,false,k);
  query({INT_MAX,k.y,k.z},INT_MAX,false,k);
  query({INT_MIN,k.y,k.z},INT_MAX,true,k);
  query({k.x,INT_MAX,k.z},INT_MAX,false,k);
  query({k.x,INT_MIN,k.z},INT_MAX,false,k);
  query({k.x,0,k.z},0,true,k);
  admit(low+1,low,0);
  admit(low-CHUNK_SIZE,low+CHUNK_SIZE,1);
  const auto rev=mesh.GetChunkMeshRevision(k);
  admit(low,low+15,1);
  require(rev && mesh.GetChunkMeshRevision(k)==rev && mesh.IsChunkMeshDirty(k),"revision retained");
  mesh.RemoveChunk(k);
  chunks.RemoveChunk(k);
  query(k,0,false,k);
  world.SetBlock(k*CHUNK_SIZE+glm::ivec3(15),8);
  require(chunks.GetChunk(k) && chunks.GetChunk(k)->GetIncarnation()!=incarnation,"fresh incarnation");
  query(k,0,true,k);
  require(mesh.EnqueueColumnMissingDigSeamBelow(world,(k+glm::ivec3(0,1,0))*CHUNK_SIZE,1,low)==1 &&
          mesh.GetDigSeamPendingCount()==1,"sparse dig seam");
  admit(low,low+15,1);
  mesh.RemoveChunk(k);
  chunks.RemoveChunk(k);
  for(int distance:{1,20})
  {
    glm::ivec3 center(100*distance,-2,0);
    for(auto offset:{glm::ivec3(-distance,-1,0),glm::ivec3(distance,0,0),
                     glm::ivec3(0,0,-distance),glm::ivec3(0,0,distance)})
      world.SetBlock((center+offset)*CHUNK_SIZE+glm::ivec3(3),8);
    query(center,distance-1,false,k);
    query(center,distance,true,center+glm::ivec3(0,0,-distance));
  }
  out["status"]="PASS_DIRTY_TRAVERSAL";
  return out;
}
}
