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
      Json rows=Json::array();
      for(size_t i=0;i<report.used;++i)
      {
        const auto &v=report.rows[i];
        rows.push_back({{"stage",int(v.stage)},{"before",v.before},{"after",v.after},
            {"request",v.request},{"resident",v.resident},{"prior",v.prior},{"additional",v.additional},
            {"coordinates",v.coordinates},{"retained",v.retained},{"transient",v.transient},
            {"calls",v.calls},{"drain",v.drain},{"schedule",v.schedule}});
      }
      out["ticks"].push_back({{"pressure",pass},{"peak",report.peak},{"rows",rows},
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
