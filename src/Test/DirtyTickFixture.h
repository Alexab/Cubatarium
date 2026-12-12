#pragma once
#include "World/Streaming/DirtyTickDomain.h"
#include "World/Streaming/StreamingPressure.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum
{
inline nlohmann::json RunDirtyTick(int selected)
{
  using D=DirtyTickDomain;
  using Probe=CoordinatorPipelineWriterProbe;
  using Json=nlohmann::json;
  Json out={{"selected",selected},{"status","FAIL"},{"ticks",Json::array()}};
  try
  {
    Probe::Callbacks::Regime regime(false);
    Probe::Native::Deadline deadline;
    {
      UChunkDirtySet q,other;
      using Storage=ChunkDirtyStorageDomain;
      const auto require=[](bool ok){Probe::Native::Require(ok,"source chain control");};
      DirtySourceChain missing(q),foreign(q),overflow(q),gap(q),chain(q);
      require(!missing.Begin(q,std::nullopt,0));
      require(!foreign.Begin(q,Storage::Read(other,1,0),0));
      require(!overflow.Begin(q,Storage::Read(q,1,0),SIZE_MAX));
      require(chain.Begin(q,Storage::Read(q,1,4096),4096));
      q.ReserveCapacity(4096);
      q.PrioritizeRemesh({-1,-3,4});
      require(chain.End(q));
      require(!gap.Begin(q,Storage::Read(q,1,0),0));
      require(chain.Begin(q,Storage::Read(q,1,0),0));
      UChunkDirtySet staged(q);
      staged.MarkDirtyPriority({5,-3,4});
      q=std::move(staged);
      require(chain.End(q));
      require(chain.Begin(q,Storage::Read(q,0,0),0));
      q.Clear();
      require(chain.End(q) && chain.Complete() && chain.limit.coordinates==2 &&
              chain.intervals==3 && chain.reserve==4096);
      out["mixed"]={chain.intervals,chain.limit.coordinates,chain.reserve,
                    chain.limit.retained,chain.limit.transient,chain.simultaneous};
    }
    Probe::Fixture f;
    Probe::Configure(f,selected);
    out["gl"]=f.gl;
    auto &w=f.physical.world;
    auto &owner=const_cast<UWorldStreaming *>(w.GetStreamingService())->GetEmergeCoordinator();
    auto &mesh=w.GetMeshService();
    const auto &cache=mesh.GetCache();
    D::Report invalid;
    invalid.used=1;
    { D::Frame rejected(invalid,w,BoundaryOwnerDomain::DirtyOwner(cache)); }
    Probe::Native::Require(!invalid.valid && !invalid.finished,"reject nonfresh frame");
    for(int pass=0;pass<2;++pass)
    {
      const auto peer=f.physical.coord+glm::ivec3(pass+1,0,1);
      const auto point=peer*CHUNK_SIZE+glm::ivec3(1);
      w.GetBlockWorld().SetBlock(point,8);
      mesh.MarkDirtyPriority(peer);
      StreamingPressureCaps pressure;
      w.GetPhysicsTelemetryMutable().StreamPressure=pass;
      owner.BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);
      UFrameDeadline::Get().BeginFrame(50);
      D::Report report;
      {
        D::Scope watch(report);
        owner.TickMeshEmerge(w,pressure);
      }
      Json rows=Json::array(), origin=Json::array();
      for(const auto &cell:report.origin.cells)
        origin.push_back({cell.elements,cell.capacity});
      for(size_t i=0;i<report.used;++i)
      {
        const auto &v=report.rows[i];
        rows.push_back({{"stage",int(v.stage)},{"before",v.before},{"after",v.after},
            {"request",v.request},{"resident",v.resident},{"prior",v.prior},{"additional",v.additional},
            {"coordinates",v.coordinates},{"retained",v.retained},{"transient",v.transient},
            {"chain",{v.ceiling,v.reserve_max,v.retained_max,v.transient_max,v.simultaneous}},
            {"calls",v.calls},{"drain",v.drain},{"schedule",v.schedule}});
      }
      out["ticks"].push_back({{"origin",origin},{"pressure",pass},{"peak",report.peak},{"rows",rows},
                              {"valid",report.valid},{"finished",report.finished}});
      Probe::Native::Require(report.finished && report.valid && report.used && report.peak &&
           w.GetBlockWorld().GetBlock(point)==8,"complete mesh tick and preserved sparse block");
    }
    auto &blocks=w.GetBlockWorld();
    auto &chunks=blocks.GetChunkManager();
    const auto key=f.physical.coord+glm::ivec3(8,0,8);
    const auto point=key*CHUNK_SIZE+glm::ivec3(3);
    blocks.SetBlock(point,8);
    const auto count=chunks.GetResidentChunkCount();
    const auto first=chunks.GetChunk(key)->GetIncarnation();
    D::Report replacement;
    {
      D::Frame interval(replacement,w,BoundaryOwnerDomain::DirtyOwner(cache));
      Probe::Native::Require(replacement.valid && replacement.used==1,"live geometry before replacement");
      chunks.RemoveChunk(key);
      blocks.SetBlock(point,8);
    }
    const auto second=chunks.GetChunk(key)->GetIncarnation();
    Probe::Native::Require(first!=second && count==chunks.GetResidentChunkCount() &&
        !replacement.valid && !replacement.finished,"same-count successor must rebind");
    out["replacement"]={first,second,count,chunks.GetResidentChunkCount(),replacement.valid};
    mesh.MarkDirtyPriority(key);
    StreamingPressureCaps pressure;
    owner.BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);
    UFrameDeadline::Get().BeginFrame(50);
    D::Report rebound;
    {
      D::Scope watch(rebound);
      owner.TickMeshEmerge(w,pressure);
    }
    const auto *current=chunks.GetChunk(key);
    Probe::Native::Require(rebound.valid && rebound.finished && rebound.used && rebound.peak &&
        current && current->GetIncarnation()==second && blocks.GetBlock(point)==8,
        "successor rebound with current geometry");
    out["rebound"]={second,rebound.used,rebound.peak};
    out["status"]="PASS_DIRTY_TICK";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
