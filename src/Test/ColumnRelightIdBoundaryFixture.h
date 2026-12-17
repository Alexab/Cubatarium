#pragma once
#include "World/Streaming/ColumnRelightInstallDomain.h"
#include "Test/ColumnRelightRetryHandoffFixture.h"
#include "World/Lighting/FullLightingPipeline.h"
#include <limits>

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRelightIdBoundary(const std::filesystem::path &report)
{
  (void)report;using Views=RetrySampleFixtureViews;const auto last=(std::numeric_limits<uint64_t>::max)();
  Json out={{"schema","column-relight-world-id.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"K02_complete",false},{"M06_complete",false}};
  try
  {
    const glm::ivec3 coord(-24,-3,34);const auto pos=coord*CHUNK_SIZE+glm::ivec3(1);
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);
      w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;
      w.ProceduralTemplate.AsyncChunkIo=false;w.ProceduralTemplate.AsyncRelight=true;w.ProceduralTemplate.RelightThreadCount=1;
      w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      w.LightingPipeline=std::make_unique<UFullLightingPipeline>();w.GetLightingPipeline();
      w.BlockWorld.SetBlock(pos,8);w.EnsureAsyncRelightBuilder();};
    const auto request=[&](UWorld &w,glm::ivec3 c){const auto p=c*CHUNK_SIZE+glm::ivec3(1);
      return w.EnqueueAsyncTerrainColumnRelight(p.x,p.z,-48,-33,true,true,true,false,"k02-world-id-boundary");};
    bool all=true;const auto result=[&](const char *id,bool passed,Json detail){all&=passed;
      out["cases"].push_back({{"id",id},{"passed",passed},{"detail",std::move(detail)}});};
    {
      UWorld w(nullptr,nullptr);configure(w);w.NextAsyncRelightJobId=last;
      bool room=false;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);room=w.HasAsyncRelightAdmissionRoom();attempts=observation::Snapshot().attempts;}
      Require(attempts==0&&w.AsyncRelight->GetOutstandingRequestCount()==0,"empty actual ID-boundary source read allocates0");
      result("I01",!room,{{"room",room},{"query_allocations",attempts},{"counter",w.NextAsyncRelightJobId}});
    }
    {
      Views::SlotRestore restore;UPipelineAdmission::Get().SetWorkSlotCap(3);
      UWorld w(nullptr,nullptr);configure(w);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};
      RetentionRelightWorkerGate parked{gate};w.AsyncRelight->InspectJobPools(parked);
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      while(gate.entered.load()!=1&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
      Require(parked.workers==1&&gate.entered.load()==1,"actual ID-boundary worker parked");
      Require(request(w,coord),"real ordinary ID request");const auto first=w.NextAsyncRelightJobId;
      w.NextAsyncRelightJobId=last-1;const auto next=coord+glm::ivec3(1,0,0);
      Require(request(w,next)&&w.NextAsyncRelightJobId==last,"last representable actual job is admitted");
      const auto third=coord+glm::ivec3(2,0,0);const bool terrain=request(w,third);
      const bool chunk=w.EnqueueAsyncChunkRelight(coord+glm::ivec3(3,0,0),true,true,2);
      const bool guards=w.IsAsyncRelightColumnInFlight({coord.x,coord.z})&&w.IsAsyncRelightColumnInFlight({next.x,next.z});
      const auto count=w.AsyncRelight->GetOutstandingRequestCount();const auto serial=w.NextAsyncRelightJobId;
      const bool unchanged_ids=w.AsyncRelightColumnsInFlight.at({coord.x,coord.z})==first&&w.AsyncRelightColumnsInFlight.at({next.x,next.z})==last;
      w.CancelAsyncRelightWork();gate.release.store(true);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),"actual ID-boundary cancel completes");
      result("I02",!terrain&&!chunk&&serial==last&&count==2&&guards&&unchanged_ids,
        {{"first_actual_id",first},{"last_actual_id",last},{"terrain_admitted",terrain},{"chunk_admitted",chunk},
         {"counter_after",serial},{"outstanding",count},{"both_column_guards",guards},{"original_ids_preserved",unchanged_ids}});
    }
    {
      UWorld w(nullptr,nullptr),reference(nullptr,nullptr);configure(w);configure(reference);
      w.NextAsyncRelightJobId=last;reference.ProceduralTemplate.AsyncRelight=false;
      Require(w.GetLightingPipeline().AllowsAsyncRelight(),"actual Full pipeline allows async before boundary fallback");
      reference.RelightPlayerEdit({pos},-48);w.RelightPlayerEdit({pos},-48);
      const auto *actual=w.BlockWorld.GetChunkManager().GetChunk(coord);const auto *expected=reference.BlockWorld.GetChunkManager().GetChunk(coord);
      Require(actual&&expected,"actual geometry retained during player fallback");
      size_t samples=0;bool same=true;
      for(int y=0;y<CHUNK_SIZE;++y)for(int z=0;z<CHUNK_SIZE;++z)for(int x=0;x<CHUNK_SIZE;++x)
      {const glm::ivec3 p(x,y,z);same&=actual->GetSkyLightLocal(p)==expected->GetSkyLightLocal(p);
        same&=actual->GetBlockLightLocal(p)==expected->GetBlockLightLocal(p);samples+=2;}
      const auto outstanding=w.AsyncRelight->GetOutstandingRequestCount();
      const bool sync=w.PlayerRelightMeshBurstFrames==3&&w.PhysicsTelemetryData.FullRelightMs>0;
      result("I03",same&&samples==8192&&outstanding==0&&w.NextAsyncRelightJobId==last&&sync,
        {{"light_samples",samples},{"same_as_async_disabled",same},{"synchronous_path_completed",sync},
         {"outstanding",outstanding},{"counter_after",w.NextAsyncRelightJobId}});
    }
    {
      Views::SlotRestore restore;UWorld w(nullptr,nullptr);configure(w);UPipelineAdmission::Get().SetWorkSlotCap(0);
      Require(request(w,coord),"real refused terrain request");const auto id=w.NextAsyncRelightJobId;
      w.CancelAsyncRelightWork();const auto *original=w.DeferredRelightRetries.FindJob(id);
      Require(original&&w.DeferredRelightRetries.Size()==1,"actual cancelled retry exists");const auto shape=Views::Shape(*original);
      UPipelineAdmission::Get().SetWorkSlotCap(1);w.NextAsyncRelightJobId=last;w.DrainAsyncRelightResults(1,false,false);
      const bool retained=w.DeferredRelightRetries.FindJob(id)==original&&Views::Shape(*original)==shape;
      result("I04",retained&&w.NextAsyncRelightJobId==last&&w.AsyncRelight->GetOutstandingRequestCount()==0,
        {{"original_retained",retained},{"counter_after",w.NextAsyncRelightJobId},{"outstanding",w.AsyncRelight->GetOutstandingRequestCount()}});
    }
    {
      UWorld w(nullptr,nullptr);configure(w);Require(request(w,coord),"actual request for returned stale result");
      Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual returned-result computation");
      auto completed=w.AsyncRelight->DrainCompleted(1);Require(completed.size()==1&&completed[0].inputs_complete,"actual completed result,not an injected request");
      w.ReturnedRelightResult.emplace(std::move(completed.front()));const auto shape=Views::Shape(w.ReturnedRelightResult->retry_spec);
      const auto original_id=w.ReturnedRelightResult->job_id;w.BlockWorld.SetBlock(pos,0);w.NextAsyncRelightJobId=last;
      using Install=ColumnRelightInstallDomain;
      const auto input=Install::Read(w);
      Install::Witness stale{&w,&input};
      {Install::Scope observe(stale);w.DrainAsyncRelightResults(1,false,false);}
      Require(stale.valid&&stale.examined==1&&stale.rejected==1&&!stale.plans&&input.Upper(w,1),
              "stale returned result consumes one attempt without losing the source");
      out["stale_install"]={{"examined",stale.examined},{"rejected",stale.rejected},{"plans",stale.plans}};
      const bool retained=w.ReturnedRelightResult&&w.ReturnedRelightResult->job_id==original_id&&Views::Shape(w.ReturnedRelightResult->retry_spec)==shape;
      result("I05",retained&&w.NextAsyncRelightJobId==last&&w.AsyncRelight->GetOutstandingRequestCount()==0,
        {{"returned_original_retained",retained},{"counter_after",w.NextAsyncRelightJobId},{"outstanding",w.AsyncRelight->GetOutstandingRequestCount()}});
    }
    out["status"]=all?"PASS_WORLD_RELIGHT_ID_BOUNDARY_NUMERIC_JOIN_OPEN":"OBSERVED_WORLD_RELIGHT_ID_WRAP";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
