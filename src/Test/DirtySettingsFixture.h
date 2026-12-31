#pragma once
#include "Render/Mesh/DirtyMotionDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtySettings(int selected)
{
  using D=DirtySettingsDomain;
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"selected",selected},{"status","FAIL"},{"passes",Json::array()}};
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
    auto &blocks=w.GetBlockWorld();
    const auto target=f.physical.coord;
    const auto pin=target+glm::ivec3(4,0,1);
    blocks.SetBlock(pin*CHUNK_SIZE+glm::ivec3(1),8);
    mesh.MarkDirtyPriority(pin);
    Probe::Native::Require(cache.PrioritizeScreenRayRepair(pin) &&
        !cache.Dirty.Contains(target),"pin before settings");
    D::Inputs overflow{};
    overflow.back()=INT_MAX;
    overflow.front()=1;
    Probe::Native::Require(!D::Read(cache.Dirty,overflow),"reject settings overflow");
    auto settings=cache.GetRenderSettings();
    const bool gpu=Probe::Full(f);
    const auto held=[&]{return gpu?cache.IsPendingGpuQueued(target):cache.GetMeshCompletedSize()==1;};
    if(gpu)
    {
      settings.GpuPackedMeshing=false;
      mesh.SetRenderSettings(settings);
      Probe::Native::Require(cache.PackedSettingsRetirementPending_ && held(),"queued packed transition");
    }
    else settings.AsyncMeshing=false;

    auto attempt=[&](bool deny,bool policy){
      const auto pre=cache.GetDirtyStorageSourceSnapshot();
      D::Witness watch;
      size_t refusals=0;
      bool ok=true;
      {
        D::Scope scope(watch);
        if(deny)
        {
          observation::Scope rejected(0);
          if(gpu) ok=cache.ConfigureCapturePolicy(blocks);
          else {mesh.SetRenderSettings(settings);ok=!cache.CpuSettingsRetirementPending_;}
          refusals=observation::State.refusals;
        }
        else ok=cache.ConfigureCapturePolicy(blocks);
      }
      const auto post=cache.GetDirtyStorageSourceSnapshot();
      Probe::Native::Require(watch.valid && watch.limit && ok!=deny && watch.committed==ok &&
          watch.refused==deny && (refusals!=0)==deny && held()==deny &&
          cache.Dirty.Contains(target)==ok && cache.HasScreenRayRepairPin(pin) &&
          watch.limit->original==pre.heap.requested && post.heap.requested<=watch.limit->storage.retained,
          "settings transfer and live retry owner");
      const auto &limit=*watch.limit;
      out["passes"].push_back({{"policy",policy},{"sources",watch.sources},{"staged",watch.staged},
          {"refusals",refusals},{"checks",watch.checks},{"held",held()},{"dirty",cache.Dirty.Contains(target)},
          {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
          {"coordinates",limit.storage.coordinates},{"before",limit.original},{"actual",post.heap.requested},
          {"retained",limit.storage.retained},{"transient",limit.storage.transient},{"both",limit.simultaneous}});
    };
    attempt(true,false);
    attempt(false,false);
    Probe::Native::Require(!cache.CpuSettingsRetirementPending_ && !cache.PackedSettingsRetirementPending_,
                           "settings pending cleared");

    // Exercise both path inventories, including one cached legacy section.
    const auto legacy=target+glm::ivec3(3,0,1);
    blocks.SetBlock(legacy*CHUNK_SIZE+glm::ivec3(1),8);
    cache.Cache.try_emplace(legacy);
    const auto paths=cache.Cache.size()+cache.GreedyCache.size();
    auto member=[&](glm::ivec3 k) noexcept {
      return cache.Cache.count(k)!=0 || cache.GreedyCache.count(k)!=0;
    };
    ChunkDirtyIngress::Witness path(member,ChunkDirtyStorageDomain::Read(cache.Dirty,paths,0));
    settings.GreedyMeshing=false;
    {
      ChunkDirtyIngress::Scope observe(path);
      mesh.SetRenderSettings(settings);
    }
    path.Check(cache.Dirty);
    Probe::Native::Require(path.valid && path.limit && cache.Dirty.Contains(legacy) &&
        cache.Dirty.Contains(target) && cache.HasScreenRayRepairPin(pin),"legacy and greedy paths");
    out["paths"]={paths,path.calls,path.limit->coordinates,path.limit->retained,
                  cache.GetDirtyStorageSourceSnapshot().heap.requested};
    if(gpu)
    {
      Probe::Native::Require(cache.CaptureStore.LightInputsPolicy()==MeshLightInputs::PhysicalField,
                             "physical capture before path transition");
      attempt(false,true);
      Probe::Native::Require(cache.CaptureStore.LightInputsPolicy()==MeshLightInputs::Baked,
                             "legacy capture after path transition");
    }
    out["status"]="PASS_DIRTY_SETTINGS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
