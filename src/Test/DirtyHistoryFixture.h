#pragma once
#include "Render/Mesh/DirtyHistoryDomain.h"
#include "Render/Mesh/ChunkDirtyIngress.h"
#include "World/Mesh/InitialMeshIntake.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtyHistory(int selected)
{
  using D=DirtyHistoryDomain;
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"selected",selected},{"status","FAIL"},{"checks",0}};
  try
  {
    Probe::Callbacks::Regime regime(false);
    Probe::Native::Deadline deadline;
    Probe::Fixture f;
    Probe::Configure(f,selected);
    out["gl"]=f.gl;
    auto &w=f.physical.world;
    auto &mesh=w.GetMeshService();
    auto &dirty=mesh.GetCache().Dirty;
    auto &blocks=w.GetBlockWorld();
    auto &chunks=blocks.GetChunkManager();
    const glm::ivec3 center(-5,-3,-5);
    for(int dx=-1;dx<=1;++dx)
      blocks.SetBlock((center+glm::ivec3(dx,0,0))*CHUNK_SIZE+glm::ivec3(1),8);
    const auto residents=chunks.GetResidentChunkCount();
    const ChunkDirtyIngress::Region seam{center,-4,-2,true};
    const auto pre=dirty.GetStorageSourceSnapshot();
    std::array<D::Interval,5> plan{{{residents,0},{seam.Size(),0},{513,256},{1,0},{0,129}}};
    auto h=D::Read(dirty,plan);
    Probe::Native::Require(h.has_value(),"history");
    auto bad=plan;
    bad[1].additional.reset();
    Probe::Native::Require(!D::Read(dirty,bad),"missing additional");
    bad=plan;
    bad[4].reserve.reset();
    Probe::Native::Require(!D::Read(dirty,bad),"missing reserve");
    bad=plan;
    bad[2].additional=INT_MAX;
    Probe::Native::Require(!D::Read(dirty,bad),"overflow");
    auto resident=[&](glm::ivec3 key) noexcept {return chunks.GetChunk(key)!=nullptr;};
    ChunkDirtyIngress::Witness startup(resident,h->storage);
    {
      ChunkDirtyIngress::Scope scope(startup);
      Probe::Native::Require(InitialMeshIntake::Enqueue(chunks,mesh)==residents,"startup count");
    }
    Probe::Native::Require(startup.valid && startup.calls[0]>=3 && startup.calls[0]<=residents,"resident pass");
    ChunkDirtyIngress::Witness terrain(seam,h->storage);
    {
      ChunkDirtyIngress::Scope scope(terrain);
      mesh.MarkTerrainChunkMeshDirtySeamed(center,-48,-33,true);
    }
    Probe::Native::Require(terrain.valid && terrain.calls[0]>=3,"terrain");
    size_t checks=0;
    auto check=[&]{
      terrain.Check(dirty);
      Probe::Native::Require(terrain.valid,"cell history");
      ++checks;
    };
    dirty.ReserveCapacity(256);
    check();
    const auto key=[](int j){return glm::ivec3(-1000-j,-3,4);};
    for(int j=0;j<513;++j)
    {
      if(j%2) dirty.MarkDirtyPriority(key(j));
      else dirty.MarkDirty(key(j));
      check();
    }
    (void)dirty.begin();
    check();
    const auto full=dirty.GetStorageSourceSnapshot();
    UChunkDirtySet staged(dirty);
    ChunkDirtyIngress::Witness wrong(seam,h->storage);
    wrong.Check(staged);
    Probe::Native::Require(!wrong.valid,"foreign owner");
    auto copy=h->storage;
    copy.owner=&staged;
    ChunkDirtyIngress::Witness stagedCheck(seam,copy);
    stagedCheck.Check(staged);
    staged.PrioritizeRemesh(key(513));
    stagedCheck.Check(staged);
    const auto both=full.heap.requested+staged.GetStorageSourceSnapshot().heap.requested;
    Probe::Native::Require(stagedCheck.valid && both<=h->simultaneous,"staged copy");
    dirty=std::move(staged);
    check();
    dirty.Clear();
    check();
    const auto empty=dirty.GetStorageSourceSnapshot();
    dirty.ReserveCapacity(129);
    check();
    for(int j=0;j<513;++j)
    {
      dirty.MarkDirty(key(j));
      check();
    }
    (void)dirty.begin();
    check();
    const auto last=dirty.GetStorageSourceSnapshot();
    out["checks"]=checks;
    out["inputs"]={residents,startup.calls,terrain.calls,h->additional,h->reserve};
    out["pre"]={pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements};
    out["limits"]={h->storage.coordinates,h->storage.retained,h->storage.transient,h->simultaneous};
    out["bytes"]={full.heap.requested,both,empty.heap.requested,last.heap.requested};
    for(size_t i=0;i<last.Count;++i)
      out["cells"].push_back({full.cells[i].capacity,empty.cells[i].capacity,last.cells[i].capacity,
                              last.cells[i].elements,h->storage.cells[i].capacity,h->storage.cells[i].buffer_requested});
    out["status"]="PASS_DIRTY_HISTORY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
