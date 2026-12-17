#pragma once
#include "World/Streaming/DirtyResidentDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtyRetire(int selected)
{
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"selected",selected},{"status","FAIL"},{"rows",Json::array()}};
  try
  {
    Probe::Callbacks::Regime regime(false);
    Probe::Native::Deadline deadline;
    bool valid=true;
    for(int mode=0;mode<3;++mode)
    {
      Probe::Fixture f;
      Probe::Configure(f,selected);
      out["gl"]=f.gl;
      auto &w=f.physical.world;
      auto &mesh=w.GetMeshService();
      auto &cache=mesh.GetCache();
      auto &dirty=cache.Dirty;
      auto &blocks=w.GetBlockWorld();
      auto &chunks=blocks.GetChunkManager();
      auto k=f.physical.coord;
      const auto peer=k+glm::ivec3(0,1,0);
      const auto side=k+glm::ivec3(1,0,0);
      const auto absent=k+glm::ivec3(9,0,0);
      const auto before=chunks.GetChunk(k)->GetIncarnation();
      const bool gpu=Probe::Full(f);
      Probe::Native::Require(gpu?cache.IsPendingGpuQueued(k):cache.GetMeshCompletedSize()==1,
                             "original delivery");
      for(auto key:{k,peer,side}) cache.RequestRemeshAfterApply(key);
      const auto owners=BoundaryOwnerDomain::PriorityOwners(cache);
      const auto region=DirtyStreamingReserve::Terrain(k,-48,-33,true);
      DirtyStreamingReserve reserve{257,false};
      auto limit=DirtyResidentDomain::Intake(w,region,reserve);
      auto tooLarge=region;
      tooLarge.first=INT_MIN;
      tooLarge.last=INT_MAX;
      Probe::Native::Require(limit && !DirtyResidentDomain::Intake(w,tooLarge,reserve) &&
          !DirtyResidentDomain::Intake(w,region,{size_t(INT_MAX)+1,false}),"intake limits");
      const auto pre=dirty.GetStorageSourceSnapshot();
      const auto allowed=[&](glm::ivec3 key) noexcept {
        return key==k || key==side || key==peer || chunks.HasChunk(key) || region.Contains(key);
      };
      ChunkDirtyIngress::Witness observed(allowed,limit->storage);
      {
        ChunkDirtyIngress::Scope scope(observed);
        reserve.Apply(mesh);
        observed.Check(dirty);
        for(auto key:{k,peer,side})
        {
          (void)cache.PrioritizeVisibleLightRepairRemesh(key);
          Probe::Native::Require(cache.PrioritizeScreenRayRepair(key) &&
              cache.HasScreenRayRepairPin(key) && !dirty.Contains(key),"pin source");
        }
        Probe::Native::Require(!cache.PrioritizeScreenRayRepair(absent),"no owner");
      }
      observed.Check(dirty);
      Probe::Native::Require(observed.valid,"priority storage");
      out["intake"].push_back({{"owners",owners},{"calls",observed.calls},
          {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
          {"resident",chunks.GetResidentChunkCount()},{"region",*region.Size()},
          {"coordinates",limit->storage.coordinates},{"reserve",limit->reserve},
          {"retained",limit->storage.retained},{"actual",dirty.GetStorageSourceSnapshot().heap.requested}});
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      if(mode==0) mesh.RemoveChunk(k);
      if(mode==1) mesh.RemoveColumn(k,k.y,k.y);
      if(mode==2) cache.MarkAllDirty();
      chunks.RemoveChunk(k);
      const bool raa=cache.IsRemeshAfterApplyPending(k);
      const bool pending=cache.IsPendingGpuApply(k);
      const bool held=cache.IsGpuExtractInFlight(k) || cache.HasPendingCaptureWork(k) ||
                      cache.HasInflightMeshBuild(k);
      const bool pin=cache.HasScreenRayRepairPin(k);
      const bool repin=cache.PrioritizeScreenRayRepair(k);
      const bool changed=epoch!=cache.GetCaptureStore().WorldEpoch();
      bool neighbors=true;
      for(auto key:{peer,side})
        neighbors=neighbors && cache.IsRemeshAfterApplyPending(key)==(mode!=2) &&
                  cache.HasScreenRayRepairPin(key)==(mode!=2);
      cache.ReconcileRemeshAfterApply(blocks);
      const bool reinserted=dirty.Contains(k);
      blocks.SetBlock(k*CHUNK_SIZE+glm::ivec3(1),8);
      const auto after=chunks.GetChunk(k)->GetIncarnation();
      mesh.MarkDirtyPriority(k);
      const bool fresh=before!=after && dirty.Contains(k) && !cache.HasScreenRayRepairPin(k);
      out["rows"].push_back({{"mode",mode},{"key",{k.x,k.y,k.z}},{"gpu",gpu},
          {"raa",raa},{"pending",pending},{"held",held},{"pin",pin},{"repin",repin},
          {"changed",changed},{"neighbors",neighbors},{"reinserted",reinserted},
          {"before",before},{"after",after},{"fresh",fresh}});
      valid=valid && !raa && !pending && !held && !pin && !repin && !reinserted &&
            neighbors && changed==(mode==2) && fresh;
    }
    if(valid) out["status"]="PASS_DIRTY_RETIRE";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
