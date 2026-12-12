#pragma once
#include "Render/Mesh/ChunkDirtyIngress.h"
#include "World/Streaming/DependencyStampBuilder.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::Reconcile(int selected)
{
  using Probe = CoordinatorPipelineWriterProbe;
  using Ingress = ChunkDirtyIngress;
  using Json = nlohmann::json;
  auto require = [](bool ok, const char *why) { if (!ok) throw std::runtime_error(why); };
  Json out={{"selected",selected},{"passes",Json::array()},{"prefixes",Json::array()}};
  auto run = [&](UChunkMeshCache &c, UBlockWorld &world, bool after, size_t cutoff = SIZE_MAX,
                 bool measure = false) {
    auto &dirty = c.Dirty;
    auto size = [&] { return after ? c.RemeshAfterApply.size() : c.ActiveMeshSourceRevision.size(); };
    const auto sources = size();
    const auto pre = dirty.GetStorageSourceSnapshot();
    // Both loops introduce only the key at the current iterator. Validate
    // membership before erasure even on the failed insert and coalescing paths.
    auto contains = [&](glm::ivec3 k) noexcept {
      return (after ? c.RemeshAfterApply.count(k) : c.ActiveMeshSourceRevision.count(k)) != 0;
    };
    Ingress::Witness watch(contains,ChunkDirtyStorageDomain::Read(dirty,sources,0));
    auto pass = [&] {
      Ingress::Scope observing(watch);
      if (after) c.ReconcileRemeshAfterApply(world);
      else c.ReconcileMeshReservations(world);
    };
    size_t attempts=0, refused=0;
    if (measure)
    {
      observation::Scope scope(cutoff);
      pass();
      attempts=observation::State.attempts;
      refused=observation::State.refusals;
    }
    else pass();
    watch.Check(dirty);
    require(watch.valid && watch.limit && refused==size_t(cutoff!=SIZE_MAX),"source, storage or refusal");
    out["passes"].push_back({{"raa",after},{"before",sources},{"left",size()},
        {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
        {"count",watch.limit->coordinates},{"actual",dirty.GetStorageSourceSnapshot().heap.requested},
        {"upper",watch.limit->retained},{"calls",watch.calls},{"refused",refused}});
    return attempts;
  };

  const glm::ivec3 key(0,-3,0);
  UBlockWorld world;
  world.SetBlock(key*CHUNK_SIZE+glm::ivec3(1),8);
  require(world.GetChunkManager().HasChunk(key),"signed section");
  auto trial = [&](bool after, bool drawable, size_t cutoff) {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    if (drawable)
    {
      auto &batches=c.GreedyCache[key].batches;
      batches.emplace_back();
      batches.back().vertices.resize(3);
      batches.back().indices.resize(3);
    }
    auto &d=c.GetRenderDemandStore();
    d.NoteDemand(key,37,2,0,1.0,c.CaptureStore.WorldEpoch(),ChunkIncarnationAt(world,key));
    const auto attempt=DemandActiveAttemptId(d,key);
    require(attempt && c.HasDrawableGreedyMesh(key)==drawable,"initial attempt");
    if (after) c.RequestRemeshAfterApply(key);
    else c.ActiveMeshSourceRevision.emplace(key,37);
    const auto attempts=run(c,world,after,cutoff,true);
    if (cutoff!=SIZE_MAX)
    {
      require(!c.Dirty.Contains(key) && DemandActiveAttemptId(d,key)==attempt &&
              (after ? c.IsRemeshAfterApplyPending(key) : c.ActiveMeshSourceRevision.at(key)==37),
              "exact retry owner");
      run(c,world,after);
    }
    require(c.ActiveMeshSourceRevision.empty() && !c.IsRemeshAfterApplyPending(key) &&
            c.Dirty.GetCount()==1 && c.Dirty.Contains(key) && c.Dirty.IsFirstMesh(key)!=drawable &&
            DemandActiveAttemptId(d,key)==(after?attempt:0) && d.Find(key)->desired_geom_rev==37,
            "completed transfer");
    return attempts;
  };
  for (int kind=0;kind<3;++kind)
  {
    auto attempts=trial(kind==2,kind==1,SIZE_MAX);
    require(attempts>0,"expected allocations");
    for(size_t i=0;i<attempts;++i)
      require(trial(kind==2,kind==1,i)==i+1,"allocation prefix");
    out["prefixes"].push_back(attempts);
  }
  {
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    auto &d=c.GetRenderDemandStore();
    d.NoteDemand(key,39,2,0,1.0,c.CaptureStore.WorldEpoch(),ChunkIncarnationAt(world,key)+1);
    auto attempt=DemandActiveAttemptId(d,key);
    c.ActiveMeshSourceRevision.emplace(key,37);
    c.ActiveMeshSourceRevision.emplace(key-glm::ivec3(3,0,0),38);
    run(c,world,false);
    require(attempt && DemandActiveAttemptId(d,key)==attempt && c.ActiveMeshSourceRevision.empty() &&
            c.Dirty.GetCount()==1 && c.Dirty.Contains(key),"absent and other incarnation");
    c.RequestRemeshAfterApply(key);
    run(c,world,true);
    require(c.RemeshAfterApply.empty() && c.Dirty.GetCount()==1,"existing ticket");
    for(int i=1;i<=13;++i)
    {
      auto k=key+glm::ivec3(i,0,0);
      world.SetBlock(k*CHUNK_SIZE+glm::ivec3(1),8);
      c.RequestRemeshAfterApply(k);
    }
    run(c,world,true);
    require(c.RemeshAfterApply.size()==1 && c.Dirty.GetCount()==13,"limited transfer");
    run(c,world,true);
    require(c.RemeshAfterApply.empty() && c.Dirty.GetCount()==14,"next tick");
  }
  Probe::Callbacks::Regime regime(false);
  Probe::Native::Deadline deadline;
  Probe::Fixture f;
  Probe::Configure(f,selected);
  auto &w=f.physical.world;
  auto &cache=w.GetMeshService().GetCache();
  auto target=f.physical.coord;
  const auto reservations=cache.ActiveMeshSourceRevision.size();
  cache.RequestRemeshAfterApply(target);
  run(cache,w.GetBlockWorld(),false);
  run(cache,w.GetBlockWorld(),true);
  require(cache.ActiveMeshSourceRevision.size()==reservations && !cache.Dirty.Contains(target) &&
          cache.IsRemeshAfterApplyPending(target) &&
          (Probe::Full(f)?cache.IsPendingGpuQueued(target):cache.GetMeshCompletedSize()==1),
          "running owner protected");
  out["gl"]=f.gl;
  out["status"]="PASS_DIRTY_RECONCILE";
  return out;
}
}
