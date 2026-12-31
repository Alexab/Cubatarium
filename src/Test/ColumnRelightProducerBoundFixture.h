#pragma once
#include "World/Streaming/DirtyRelightDomain.h"
#include "Test/ColumnRelightIdBoundaryFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRelightProducerBound(const std::filesystem::path &report)
{
  using Install=ColumnRelightInstallDomain;
  (void)report;using Views=RetrySampleFixtureViews;Views::SlotRestore restore;
  Json out={{"schema","column-relight-producer-bound.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"K02_complete",false},{"M06_complete",false}};
  try
  {
    UPipelineAdmission::Get().SetWorkSlotCap(8);const glm::ivec3 coord(-24,-3,34);
    const auto configure=[&](UWorld &w,bool builder=true){TerrainIoInstallSourceProbe::Registry(w);
      w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;
      w.ProceduralTemplate.AsyncChunkIo=false;w.ProceduralTemplate.AsyncRelight=true;w.ProceduralTemplate.RelightThreadCount=1;
      w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      w.LightingPipeline=std::make_unique<UFullLightingPipeline>();w.GetLightingPipeline();
      w.BlockWorld.SetBlock(coord*CHUNK_SIZE+glm::ivec3(1),8);if(builder)w.EnsureAsyncRelightBuilder();};
    const auto read=[](UWorld &w){return w.Streaming->ReadColumnRelightProducerSource(w);};
    const auto current=[&](UWorld &w){const auto s=read(w);Require(s.Known()&&s.ColumnsUpper()&&w.Streaming->IsColumnRelightProducerSourceCurrent(w,s),"actual same-call relight producer source");return s;};
    const auto request=[&](UWorld &w,glm::ivec3 c){const auto p=c*CHUNK_SIZE+glm::ivec3(1);
      Require(w.EnqueueAsyncTerrainColumnRelight(p.x,p.z,-48,-33,true,true,true,false,"k02-producer-bound"),"actual terrain relight accepted");return w.NextAsyncRelightJobId;};
    const auto guard=[&](UWorld &w,glm::ivec3 c){const auto s=w.Streaming->ReadColumnRetentionOwnerSource(w,{c.x,c.z},{0,0,0},0);
      Require(s.Known(),"actual shared coarse guard source");return (s.owners&8)!=0;};
    const auto queries=[&](UWorld &w){const auto before=current(w);const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
      bool okay=true;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=read(w);okay&=s.Same(before)&&w.Streaming->IsColumnRelightProducerSourceCurrent(w,s)&&clock.use_count()==refs;}
        attempts=observation::Snapshot().attempts;}
      Require(okay&&attempts==0&&clock.use_count()==refs,"passive source/currentness queries allocate0 and preserve strong owners");return attempts;};
    const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    {
      UWorld w(nullptr,nullptr);configure(w,false);const auto absent=current(w);
      Require(!absent.builder&&absent.ColumnsUpper()==137&&absent.reserved_predecessor==0,"absent builder still bounds future positive constructor admission");
      w.EnsureAsyncRelightBuilder();Require(!w.Streaming->IsColumnRelightProducerSourceCurrent(w,absent),"real builder creation invalidates prior owner binding");
      const auto idle=current(w);Require(idle.ColumnsUpper()==137&&idle.completed_capacity>0&&idle.completed_capacity<=128,"idle actual builder still has future envelope137");
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};
      RetentionRelightWorkerGate parked{gate};w.AsyncRelight->InspectJobPools(parked);
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      while(gate.entered.load()!=1&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
      Require(parked.workers==1&&gate.entered.load()==1,"actual bound worker parked");
      request(w,coord);Require(guard(w,coord)&&current(w).ColumnsUpper()==137,"actual queued job guards its own column within producer ceiling");
      UPipelineAdmission::Get().SetWorkSlotCap(0);const auto lowered=current(w);
      Require(lowered.reserved_predecessor==1&&lowered.ColumnsUpper()==130,"preexisting work survives configured cap decrease");const auto attempts=queries(w);
      const auto refused_id=request(w,coord+glm::ivec3(1,0,0));Require(!guard(w,coord+glm::ivec3(1,0,0))&&guard(w,coord),"slot-refused exact request is separate from active coarse guard");
      w.CancelAsyncRelightWork();Require(w.DeferredRelightRetries.Size()==2&&w.DeferredRelightRetries.FindJob(refused_id),"actual cancellation preserves both admitted requests");
      gate.release.store(true);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),"actual bound worker cancellation finishes");
      UPipelineAdmission::Get().SetWorkSlotCap(8);Require(!guard(w,coord),"last active owner released by real cancel");
      pass("Q01",{{"absent_upper",137},{"idle_upper",137},{"work_limit",8},{"completed_envelope",128},{"returned_envelope",1},
        {"lowered_work_limit",0},{"retained_work_slots",1},{"lowered_upper",130},{"queries",8},{"query_allocations",attempts},{"cancelled_exact_requests",2}});
    }
    {
      UWorld w(nullptr,nullptr);configure(w);request(w,coord);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual completed bound job");
      Require(guard(w,coord)&&w.AsyncRelight->GetCompletedSize()==1&&current(w).ColumnsUpper()==137,"ready owner guards column after worker credit releases");
      const auto ready=Install::Read(w);
      Require(ready.owners.completed.Count()==1&&ready.Upper(w,1),"ready and active relight input envelopes");
      auto completed=w.AsyncRelight->DrainCompleted(1);Require(completed.size()==1&&completed[0].inputs_complete,"actual completed packet delivered");
      w.ReturnedRelightResult.emplace(std::move(completed.front()));Require(guard(w,coord)&&w.AsyncRelight->GetInFlightCount()==0&&current(w).ColumnsUpper()==137,"single returned owner protects actual center");
      const auto install=Install::Read(w);
      const auto limit=install.Upper(w,1);
      const auto zero=install.Upper(w,0);
      Require(limit&&limit->examined==1&&limit->targets>=1&&limit->positions==1&&
              zero&&!zero->calls&&!zero->keys&&!ready.Upper(w,1),"ready to returned ownership transition");
      bool passive=true;size_t allocations;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)passive&=install.Upper(w,1).has_value()&&
          DirtyRelightDomain::Drain(w,install,1).has_value();
        allocations=observation::Snapshot().attempts;}
      Require(passive&&!allocations,"passive install reads");
      auto missing=install;missing.producer.covered=0;
      auto stale=install;++stale.mesh_epoch;
      Require(!missing.Upper(w,1)&&!stale.Upper(w,1),"missing producer or stale mesh owner");
      Require(!DirtyRelightDomain::Drain(w,missing,1)&&!DirtyRelightDomain::Drain(w,stale,1)&&
              !DirtyRelightDomain::Drain(w,install,-1)&&
              !DirtyRelightDomain::Footprint(UINT64_MAX,0,-48,-33,0)&&
              !DirtyRelightDomain::Footprint(0,UINT64_MAX,-48,-33,0)&&
              !DirtyRelightDomain::Footprint(1,1,1,0,0),"unsupported Dirty light inputs");
      const auto edge=DirtyRelightDomain::Footprint(0,INT_MAX,-48,-33,0);
      Require(edge&&edge->sections==INT_MAX&&
              !DirtyRelightDomain::Footprint(0,uint64_t(INT_MAX)+1,-48,-33,0)&&
              !DirtyRelightDomain::Footprint(0,UINT64_MAX,-48,-33,-40),
              "empty clipped band signed endpoint and nonempty multiplication overflow");
      out["dirty_ground_endpoint"]=edge->sections;
      auto input=*install.owners.obligations.Upper();
      input.known=false;
      Require(!Install::Project(w.ColumnRecords,input,1),"unknown capture input");
      input.known=true;input.positions=UINT64_MAX/8;
      Require(!Install::Project(w.ColumnRecords,input,INT_MAX),"aggregate install overflow");
      Require(Install::ApplyCap(INT_MIN,false,20)==0&&Install::ApplyCap(1,true,19)==1&&
              Install::ApplyCap(1,true,20)==3&&Install::Earned(INT_MAX,INT_MAX)==INT_MAX&&
              Install::Ready(SIZE_MAX,true)==INT_MAX&&Install::Ready(1,true)==2,"signed cap boundaries");
      Install::Witness witness{&w,&install};
      int applied=0;
      Json passes=Json::array();
      Install::ForEntry([&]{
        const auto snapshot=Install::Read(w);
        const auto cap=snapshot.Upper(w,3);
        Require(cap.has_value(),"fresh entry drain projection");
        Install::Witness active{&w,&snapshot};
        const auto limit=DirtyRelightDomain::Drain(w,snapshot,3);
        const auto &cache=w.GetMeshService().GetCache();
        const auto pre=cache.GetDirtyStorageSourceSnapshot();
        Require(limit.has_value(),"fresh Dirty light projection");
        // Even counting duplicate admissions separately must fit this route.
        size_t requests=0;
        const auto admit=[&](glm::ivec3) noexcept {return ++requests<=limit->coordinates;};
        ChunkDirtyIngress::Witness watch(admit,limit);
        {Install::Scope observe(active);ChunkDirtyIngress::Scope ingress(watch);
          applied+=w.DrainAsyncRelightResults(1,true,false);}
        const auto post=cache.GetDirtyStorageSourceSnapshot();
        Require(watch.valid&&post.Complete()&&post.owner==limit->owner&&post.heap.requested<=limit->retained,
                "same owner relight admission under storage ceiling");
        const auto &settings=w.GetProceduralSettings();
        out["dirty_drains"].push_back({{"targets",cap->targets},{"positions",cap->positions},
          {"profile",{settings.MinHeight,settings.MaxHeight,settings.SeaLevel}},
          {"pre",{pre.cells[0].elements,pre.cells[1].elements,pre.cells[8].elements,pre.cells[9].elements}},
          {"coordinates",limit->coordinates},{"requests",requests},{"actual",post.heap.requested},
          {"bound",limit->retained},{"outputs",active.outputs},{"grounds",active.grounds}});
        Require(active.valid&&active.examined<=cap->examined&&w.ColumnRecords.Size()<=cap->nodes,
                "entry pass respects fresh retained bound");
        if(passes.empty()){witness=active;witness.source=&install;}
        passes.push_back({{"prior",*snapshot.predecessor.TypedNodesUpper()},{"keys",cap->keys},
          {"bound",cap->nodes},{"live",w.ColumnRecords.Size()},{"examined",active.examined}});
      });
      Require(passes.size()==2&&passes[0]["examined"]==1&&passes[1]["examined"]==0&&
              passes[1]["prior"]==passes[0]["live"],"second entry drain observes first transfer");
      out["entry_passes"]=passes;
      Require(applied==1&&!guard(w,coord)&&witness.valid&&witness.examined==1&&
              !witness.rejected&&witness.outputs&&witness.outputs<=limit->targets&&
              witness.grounds==1&&witness.plans<=1&&!install.Upper(w,1)&&
              w.ColumnRecords.Size()<=limit->nodes,"actual returned consumer installs and releases last coarse owner");
      out["install_domain"]={{"ready",ready.owners.completed.Count()},
        {"returned",install.owners.obligations.Count()},{"examined",witness.examined},
        {"outputs",witness.outputs},{"grounds",witness.grounds},{"plans",witness.plans},
        {"targets",limit->targets},{"positions",limit->positions},{"boundary",limit->boundary},
        {"frontier",limit->frontier},{"calls",limit->calls},{"keys",limit->keys},
        {"previous",*install.predecessor.TypedNodesUpper()},{"nodes",limit->nodes},
        {"bytes",limit->bytes},{"allocations",allocations}};
      w.SetRelightCompletedCapacity(1);const auto first=request(w,coord);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"first actual overflow candidate completes");
      const auto other=coord+glm::ivec3(1,0,0);w.BlockWorld.SetBlock(other*CHUNK_SIZE+glm::ivec3(1),8);
      request(w,other);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"second actual overflow candidate completes");
      Require(w.AsyncRelight->GetCompletedSize()==1&&w.AsyncRelight->GetCompletedDiscardedOverflow()>0&&!guard(w,coord)&&guard(w,other),"real bounded overflow removes old registered guard");
      w.AsyncRelight->TransferOverflowJobs(w.DeferredRelightRetries);
      const auto *retry=w.DeferredRelightRetries.FindJob(first);const glm::ivec3 anchor(coord.x*CHUNK_SIZE+1,-48,coord.z*CHUNK_SIZE+1);
      Require(retry&&retry->column_center_only&&retry->block_positions.front()==anchor,"real overflow request transferred with exact original center");
      Require(current(w).ColumnsUpper()==137,"actual small completed cap does not replace future positive128 ceiling");
      pass("Q02",{{"completed_guard",true},{"returned_guard",true},{"actual_consumer_released",true},{"real_overflow_transferred",true},{"retained_completed",1},{"producer_upper",137}});
    }
    {
      UWorld w(nullptr,nullptr);configure(w);request(w,coord);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual mode-gate result completes");
      w.SetRelightCompletedCapacity(0);const auto automatic=current(w);Require(automatic.completed_capacity>0,"World setter0 means positive automatic capacity");
      w.AsyncRelight->SetCompletedCapacity(0);const auto lossless=read(w);
      Require(!lossless.Known()&&!lossless.ColumnsUpper()&&!w.Streaming->IsColumnRelightProducerSourceCurrent(w,automatic)&&guard(w,coord)&&w.AsyncRelight->GetCompletedSize()==1,
        "actual generic lossless mode rejects numeric qualification without removing accepted work");
      w.AsyncRelight->SetCompletedCapacity(1);Require(current(w).ColumnsUpper()==137&&guard(w,coord),"restored positive mode requalifies real retained result");
      pass("Q03",{{"world_zero_actual_capacity",automatic.completed_capacity},{"generic_zero_rejected",true},{"accepted_result_preserved",true},{"positive_restore",true}});
    }
    {
      UWorld w(nullptr,nullptr),foreign(nullptr,nullptr);configure(w);configure(foreign);const auto before=current(w);const auto attempts=queries(w);
      auto missing=before;missing.covered&=~4u;Require(!missing.Known()&&!missing.ColumnsUpper(),"missing source contribution rejects bound");
      auto overflow=before;overflow.work_limit=SIZE_MAX;Require(!overflow.Known()&&!overflow.ColumnsUpper(),"checked work envelope overflow rejects bound");
      Require(!foreign.Streaming->IsColumnRelightProducerSourceCurrent(foreign,before)&&!foreign.Streaming->ReadColumnRelightProducerSource(w).Known(),"actual foreign world or unowned service rejects");
      UPipelineAdmission::Get().SetWorkSlotCap(7);Require(!w.Streaming->IsColumnRelightProducerSourceCurrent(w,before),"actual changed cap rejects stale packet");UPipelineAdmission::Get().SetWorkSlotCap(8);
      w.AdvanceStreamingFrameEpoch();Require(!w.Streaming->IsColumnRelightProducerSourceCurrent(w,before),"actual frame advance rejects stale source");
      const auto prior=Install::Read(w);
      Require(prior.Upper(w,3)&&!prior.Upper(foreign,3),"same-world install source");
      w.AdvanceStreamingFrameEpoch();Require(!prior.Upper(w,3),"frame change expires install source");
      const auto pre_job=current(w);request(w,coord);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual source identity job finishes");
      Require(!w.Streaming->IsColumnRelightProducerSourceCurrent(w,pre_job),"actual new job ID rejects old source");
      const auto pre_cancel=current(w);w.CancelAsyncRelightWork();Require(!w.Streaming->IsColumnRelightProducerSourceCurrent(w,pre_cancel),"actual cancel epoch rejects old source");
      std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);configure(*replaced,false);const auto expired=current(*replaced);const auto *address=&*replaced;replaced.reset();
      Require(expired.clock.expired()&&!expired.Known()&&!expired.ColumnsUpper(),"real owner destruction expires borrowed bound");
      replaced.emplace(nullptr,nullptr);configure(*replaced,false);Require(&*replaced==address&&!replaced->Streaming->IsColumnRelightProducerSourceCurrent(*replaced,expired),"actual same-address replacement rejects expired source");
      pass("Q04",{{"queries",8},{"query_allocations",attempts},{"missing_rejected",true},{"overflow_rejected",true},{"foreign_rejected",true},
        {"cap_frame_ID_epoch_stale_rejected",true},{"expired_same_address_rejected",true},{"source_bytes",sizeof(ColumnRelightProducerSource)},{"new_per_record_fields",0},{"new_owner_fields",0}});
    }
    out["status"]="PASS_CURRENT_RELIGHT_COARSE_COMPONENT_TERRAIN_AND_K02_JOIN_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
