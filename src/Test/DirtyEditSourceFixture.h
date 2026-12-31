#pragma once
#include "Test/TerrainIoInstallSourceFixture.h"
#include "World/Streaming/DirtyEditDomain.h"

namespace cutum
{
inline nlohmann::json RunDirtyEditSource()
{
  using Json=nlohmann::json;
  using Domain=DirtyEditDomain;
  using Probe=TerrainIoInstallSourceProbe;
  Json out={{"status","FAIL"},{"cases",Json::array()}};
  try
  {
    Probe::Require(!Domain::Direct(SIZE_MAX,true,true,true)&&
                   Domain::Direct(INT_MAX/27,true,true,false)&&
                   !Domain::Direct(size_t(INT_MAX/27)+1,true,true,false),"checked edit fanout");
    const auto run=[&](const char *name,const std::vector<glm::ivec3> &blocks,
                       bool neighbors,bool ring,bool patch,bool immediate)
    {
      auto world=std::make_unique<UWorld>(nullptr,nullptr);
      auto &mesh=world->GetMeshService();
      const auto &cache=mesh.GetCache();
      auto &data=world->GetBlockWorld();
      mesh.SetPreferGpuStorePatch(patch);
      if (immediate)
      {
        Probe::Registry(*world);
        for (auto block:blocks) data.SetBlock(block,8);
      }
      auto *registry=immediate ? &world->GetBlockRegistry() : nullptr;
      const auto limit=Domain::Batch(*world,registry,blocks,neighbors,ring);
      Probe::Require(limit.has_value(),"current edit projection");
      const auto checked=[&](const Domain::Limits &bounds,auto invoke) {
        const auto pre=cache.GetDirtyStorageSourceSnapshot();
        size_t requests{};
        const auto admit=[&](glm::ivec3) noexcept {
          return ++requests<=bounds.direct+bounds.immediate*bounds.per_delivery;
        };
        ChunkDirtyIngress::Witness watch(admit,bounds.storage);
        {ChunkDirtyIngress::Scope observe(watch);invoke();}
        const auto now=cache.GetDirtyStorageSourceSnapshot();
        Probe::Require(watch.valid&&now.Complete()&&now.owner==bounds.storage.owner&&
                       now.heap.requested<=bounds.storage.retained,"edit owner and ingress");
        for(size_t i=0;i<now.Count;++i)
        {
          const auto &a=now.cells[i],&b=bounds.storage.cells[i];
          Probe::Require(a.elements<=b.elements&&a.capacity<=b.capacity&&a.requested<=b.requested&&
                         a.buffer_requested<=b.buffer_requested,"edit retained cell");
        }
        return Json{{"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
          {"direct",bounds.direct},{"hot",bounds.immediate},{"unit",bounds.per_delivery},
          {"requests",requests},{"coordinates",bounds.storage.coordinates},
          {"actual",now.heap.requested},{"bound",bounds.storage.retained}};
      };
      std::unordered_set<glm::ivec3,IVec3Hash> touched;
      mesh.InvalidateEditMeshNeighborhood(blocks);
      if(blocks.front().x==INT_MIN)
        Probe::Require(!cache.GetChunkMeshRevision({INT_MAX/16,0,0})&&
                       cache.GetChunkMeshRevision({INT_MIN/16,0,0}),"no wrapped inflight invalidation");
      auto row=checked(*limit,[&]{
        mesh.MarkBlocksChunkDirtyBatchFromEdit(data,registry,blocks,touched,neighbors,ring);
      });
      row["name"]=name;
      row["keys"]=Json::array();
      for(auto key:touched)
      {
        row["keys"].push_back({key.x,key.y,key.z});
        if(!immediate) Probe::Require(cache.IsChunkMeshDirty(key),"queued edit key retained");
      }
      row["selected"]=mesh.GetLastEditImmediateN();
      row["seams"]=mesh.GetDigSeamPendingCount();
      if(immediate)
      {
        Probe::Require(mesh.GetLastEditImmediateN()>=2&&mesh.GetDigSeamPendingCount()>0,
                       "burst defers one hot candidate");
        mesh.ResetImmediateMeshStats();
        const auto seam=Domain::Seam(*world);
        Probe::Require(seam&&seam->direct==1,"one subsequent seam");
        const auto count=mesh.GetDigSeamPendingCount();
        row["drain"]=checked(*seam,[&]{mesh.TickDigSeamDrain(data,*registry,nullptr);});
        Probe::Require(mesh.GetLastDigSeamRemeshN()==1&&mesh.GetDigSeamPendingCount()+1==count,
                       "one seam consumed");
      }
      out["cases"].push_back(row);
    };
    run("center",{{8,-40,8}},false,false,false,false);
    run("corner",{{-16,-32,15},{-16,-32,15}},true,false,false,false);
    run("face",{{15,-40,8}},true,false,false,false);
    run("ring",{{-1,-33,0},{0,-33,0}},true,true,true,false);
    run("edge",{{INT_MIN,8,8}},true,false,true,false);
    run("burst",{{8,-40,8},{24,-40,8}},true,false,true,true);
    out["status"]="PASS_DIRTY_EDIT_AND_SEAM";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
