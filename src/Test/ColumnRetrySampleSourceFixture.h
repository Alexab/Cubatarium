#pragma once
#include "Test/ColumnMetadataOwnerSourceFixture.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "Core/Jobs/PipelineAdmission.h"

namespace cutum
{
struct RetrySampleFixtureViews
{
  using Json=nlohmann::json;
  static Json Shape(const RelightJobSpec &job)
  {
    const auto coords=[](const std::vector<glm::ivec3> &v){Json out=Json::array();for(const auto c:v)out.push_back({c.x,c.y,c.z});return out;};
    return {{"positions",coords(job.block_positions)},{"known_air",coords(job.known_air_output_sections)},
      {"samples",coords(job.light_sample_output_sections)},{"min_y",job.min_world_y},{"max_y",job.max_world_y},
      {"sky",job.include_skylight},{"block",job.include_block_light},{"frontier",job.frontier_iterations},
      {"finalize",job.finalize_pending_gate},{"visible",job.visible_draw_gate_repair},{"column",job.column_center_only},
      {"include_air",job.include_known_air_outputs},{"terrain_lifetime",job.follows_terrain_column_lifetime}};
  }
  struct SlotRestore
  {
    size_t cap{UPipelineAdmission::Get().ReadReservations().work_slot_limit};
    ~SlotRestore(){UPipelineAdmission::Get().SetWorkSlotCap(cap);}
  };
  struct Completed
  {
    const Json &expected;size_t seen{};bool same{true},complete{true};
    void RelightResult(const RelightComputeResult &result)
    {++seen;same&=Shape(result.retry_spec)==expected;complete&=result.inputs_complete&&bool(result.content_certificate);}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRetrySample(const std::filesystem::path &report)
{
  (void)report;using Views=RetrySampleFixtureViews;
  Json out={{"schema","column-retry-sample-m03.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"M03_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 focus(0);UColumnFlowExecutor flow;
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;
      w.ProceduralTemplate.AsyncChunkIo=false;w.ProceduralTemplate.RelightThreadCount=1;w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});w.EnsureAsyncRelightBuilder();};
    const auto epoch=[](UWorld &w){return w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();};
    const auto seed=[&](UWorld &w,glm::ivec3 c,bool geometry){if(geometry)w.BlockWorld.SetBlock(c*CHUNK_SIZE+glm::ivec3(1),8);
      else {const auto air=TerrainCreationSourceProbe::Air(*w.BlockRegistry,c);Require(w.BlockWorld.GetChunkManager().InstallLoadedAirSlice(air,{{c.x,0,c.z},7},7,false),"actual codec AIR seed");}};
    const auto request=[&](UWorld &w,glm::ivec3 c,uint64_t retain=8){w.GetRenderDemandStore().RequestLightSample(c,epoch(w),w.GetStreamingFrameEpoch(),retain);
      const auto pos=c*CHUNK_SIZE+glm::ivec3(1);Require(w.EnqueueAsyncTerrainColumnRelight(pos.x,pos.z,-48,-33,true,true,true,false,"m03-actual-world"),"actual world terrain request");return w.GetLastAssignedAsyncRelightJobIdForObservation();};
    const auto deferred=[&](UWorld &w,glm::ivec3 c,uint64_t retain=8){Views::SlotRestore restore;UPipelineAdmission::Get().SetWorkSlotCap(0);const auto id=request(w,c,retain);w.CancelAsyncRelightWork();Require(w.DeferredRelightRetries.FindJob(id)!=nullptr,"real refused/cancelled request transferred into world retry owner");return id;};
    const auto read=[&](UWorld &w,uint64_t id){return w.Streaming->ReadColumnRetrySampleSource(w,id,focus,0);};
    const auto current=[&](UWorld &w,uint64_t id,unsigned owners){const auto s=read(w,id);Require(s.Known()&&s.covered==63&&s.owners==owners&&w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,s),"actual retry member and shared guard source");return s;};
    const auto sweep=[&](UWorld &w){return w.Streaming->RetireUnownedColumnRecords(w,flow,focus,0,32);};
    const auto queries=[&](UWorld &w,uint64_t id,bool known){const auto before=read(w,id);auto stale=before;++stale.frame;const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool okay=before.Known()==known;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=read(w,id);okay&=s.Same(before)&&w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,s)==known&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,stale)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight passive retry queries allocate0 and preserve strong owners");return attempts;};

    UWorld boundary_world(nullptr,nullptr);configure(boundary_world);const glm::ivec3 boundary_coord(-10,-3,20);seed(boundary_world,boundary_coord,false);
    const auto boundary_id=deferred(boundary_world,boundary_coord);const auto before_shape=Views::Shape(*boundary_world.DeferredRelightRetries.FindJob(boundary_id));
    boundary_world.BlockWorld.GetChunkManager().RemoveChunk(boundary_coord);const auto held=sweep(boundary_world);const auto initial=read(boundary_world,boundary_id);
    const auto *actual=boundary_world.DeferredRelightRetries.FindJob(boundary_id);
    const std::array<bool,3> boundary{actual&&Views::Shape(*actual)==before_shape&&actual->known_air_output_sections==std::vector<glm::ivec3>{boundary_coord}&&actual->light_sample_output_sections==std::vector<glm::ivec3>{boundary_coord},
      held.retry_visited==1&&held.retry_retired==0&&boundary_world.GetRenderDemandStore().HasLightSampleDemand(boundary_coord,epoch(boundary_world),boundary_world.GetStreamingFrameEpoch()),
      initial.Known()&&initial.covered==63&&initial.owners==48&&initial.protected_outputs==std::array<size_t,2>{1,1}&&boundary_world.Streaming->IsColumnRetrySampleSourceCurrent(boundary_world,boundary_id,focus,0,initial)};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[0]&&boundary[1];out["boundary_covered"]=initial.covered;
    Require(boundary==std::array<bool,3>{true,true,true},"actual retry sample guard boundary");
    const auto active_queries=queries(boundary_world,boundary_id,true);
    pass("R01",{{"actual_world_request",true},{"original_exact_shape_retained",true},{"actual_air_and_sample_outputs",{1,1}},{"owner_bits",48},
      {"retry_retired",held.retry_retired},{"column_record_after_sweep",boundary_world.GetColumnRecords().Find({boundary_coord.x,boundary_coord.z})!=nullptr},{"query_requests",active_queries}});

    Json variants=Json::array();
    for(int variant=0;variant<3;++variant)
    {
      UWorld w(nullptr,nullptr);configure(w);const glm::ivec3 c(-11-variant,-3,21);seed(w,c,variant==0);
      if(variant==2)
      {
        request(w,c);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"real AIR solve completes");auto results=w.AsyncRelight->DrainCompleted(1);
        Require(results.size()==1&&results[0].inputs_complete&&results[0].chunks.size()==1&&results[0].content_certificate,"real current AIR result with complete certificate");
        Require(InstallComputedLight(w.BlockWorld,results[0].chunks[0],true,true)&&w.BlockWorld.RecordLightCalculation(results[0],w.BlockRegistry->GetDefinitionsCatalogSnapshot())==1,"actual qualified AIR field installation and proof");
        Require(w.BlockWorld.HasCompleteLightSamplingCalculation(c,w.BlockRegistry->GetDefinitionsCatalogSnapshot()),"actual AIR calculation complete before producer isolates AIR branch");w.ReleaseInactiveAsyncRelightColumn({c.x,c.z});w.ClearPendingLightBeforeMesh({c.x,c.z});
      }
      const auto id=deferred(w,c);const auto *job=w.DeferredRelightRetries.FindJob(id);Require(job!=nullptr,"actual variant retry exists");
      const size_t air_n=job->known_air_output_sections.size(),sample_n=job->light_sample_output_sections.size();
      Require(air_n==size_t(variant!=0)&&sample_n==size_t(variant!=2),"actual geometry/overlap/complete-AIR producer shapes");
      w.BlockWorld.GetChunkManager().RemoveChunk(c);const unsigned sample_bits=variant==0?32u:variant==1?48u:16u;current(w,id,sample_bits);
      Require(sweep(w).retry_retired==0&&w.DeferredRelightRetries.FindJob(id),"actual sample guard protects without terrain or metadata owner");
      w.GetRenderDemandStore().Remove(c);Require(current(w,id,0).CanRetire()&&sweep(w).retry_retired==1&&w.DeferredRelightRetries.Empty(),"actual last sample removal retires original terrain retry");
      variants.push_back({{"variant",variant},{"air_outputs",air_n},{"sample_outputs",sample_n},{"owner_bits",sample_bits},{"last_owner_retired",true}});
    }
    UWorld coarse(nullptr,nullptr);configure(coarse);const glm::ivec3 coarse_coord(-15,-3,25);seed(coarse,coarse_coord,true);const auto coarse_id=deferred(coarse,coarse_coord);coarse.GetRenderDemandStore().Remove(coarse_coord);
    current(coarse,coarse_id,4);Require(sweep(coarse).retry_retired==0,"real resident data independently protects retry");coarse.BlockWorld.GetChunkManager().RemoveChunk(coarse_coord);
    const auto bk=glm::ivec2(coarse_coord.x,coarse_coord.z)*CHUNK_SIZE;coarse.Persistence->EnqueueTerrainColumnRelight(bk.x,bk.y,true,-48,-33);current(coarse,coarse_id,8);
    Require(sweep(coarse).retry_retired==0,"real metadata FIFO independently protects retry");coarse.Persistence->CancelTerrainColumnRelight(bk);Require(sweep(coarse).retry_retired==1,"actual last metadata owner permits retry retirement");
    pass("R02",{{"actual_variants",variants},{"independent_coarse_and_metadata_guards",true},{"all_last_owner_retirements",true}});

    {
      UWorld w(nullptr,nullptr);configure(w);const glm::ivec3 c(-16,-3,26);seed(w,c,true);const auto id=deferred(w,c);const auto *original=w.DeferredRelightRetries.FindJob(id);const auto shape=Views::Shape(*original);
      Views::SlotRestore restore;auto &admission=UPipelineAdmission::Get();admission.SetWorkSlotCap(0);w.DrainAsyncRelightResults(1,false,false);
      Require(w.DeferredRelightRetries.FindJob(id)==original&&Views::Shape(*original)==shape&&admission.WorkSlotsInUse()==0,"actual world retry drain refuses without replacing exact request");
      admission.SetWorkSlotCap(1);bool refused=false;size_t refused_attempts=0;
      {observation::Scope fail(0);try{w.DrainAsyncRelightResults(1,false,false);}catch(const std::bad_alloc &){refused=true;}refused_attempts=observation::Snapshot().attempts;}
      Require(refused&&refused_attempts&&w.DeferredRelightRetries.FindJob(id)==original&&Views::Shape(*original)==shape&&admission.WorkSlotsInUse()==0&&!w.AsyncRelight->HasPendingWork(),"actual resubmit allocation refusal retains original and refunds work slot");
      admission.SetWorkSlotCap(restore.cap);w.DrainAsyncRelightResults(1,false,false);Require(w.DeferredRelightRetries.Empty()&&w.GetLastAssignedAsyncRelightJobIdForObservation()>id,"real world resubmit transfers to a new executable owner");
      Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual resubmitted worker completes");Views::Completed observed{shape};w.AsyncRelight->InspectCompletedCatalogRoots(observed);
      Require(observed.seen==1&&observed.same&&observed.complete,"actual completed result preserves original exact request and complete proof");
      Require(w.DrainAsyncRelightResults(1,false,false)==1&&w.BlockWorld.HasCompleteLightSamplingCalculation(c,w.BlockRegistry->GetDefinitionsCatalogSnapshot()),"real world result consumer installs complete current sample calculation");
      pass("R03",{{"real_slot_refusal",true},{"real_ordinary_refusal",true},{"ordinary_attempts",refused_attempts},{"failed_attempt_work_slots",0},{"completed_shape_identical",true},{"real_world_install",true}});
    }
    {
      UWorld w(nullptr,nullptr);configure(w);const glm::ivec3 c(-17,-3,27);seed(w,c,true);TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};RetentionRelightWorkerGate parked{gate};w.AsyncRelight->InspectJobPools(parked);
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(gate.entered.load()!=parked.workers&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));Require(parked.workers&&gate.entered.load()==parked.workers,"actual workers parked before cancellation");
      const auto id=request(w,c);Require(w.IsAsyncRelightColumnInFlight({c.x,c.z}),"real queued request registered before cancellation");w.CancelAsyncRelightWork();Require(w.DeferredRelightRetries.Size()==1&&w.DeferredRelightRetries.FindJob(id),"real before-start cancel transfers exact request");
      w.CancelAsyncRelightWork();Require(w.DeferredRelightRetries.Size()==1,"repeated cancel transfer cannot duplicate request");gate.release.store(true);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"cancelled actual workers retire");Require(w.TryAbandonTerrainForWorldReplace()&&w.DeferredRelightRetries.Empty(),"actual replacement clears cancelled request");
    }
    {
      UWorld w(nullptr,nullptr);configure(w);const auto capacity=w.AsyncRelight->GetCompletedCapacity();w.AsyncRelight->SetCompletedCapacity(2);std::vector<uint64_t> ids;std::vector<glm::ivec3> coords;
      for(int i=0;i<4;++i){const glm::ivec3 c(-20-i,-3,30);seed(w,c,true);ids.push_back(request(w,c));coords.push_back(c);}
      Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10))&&w.AsyncRelight->GetCompletedSize()==2&&w.AsyncRelight->GetCompletedDiscardedOverflow()==2,"four actual completed requests overflow original real queue at lower capacity2");
      w.AsyncRelight->TransferOverflowJobs(w.DeferredRelightRetries);Require(w.DeferredRelightRetries.Size()==2,"two exact overflowed requests transferred");w.AsyncRelight->SetCompletedCapacity(1);w.AsyncRelight->TransferOverflowJobs(w.DeferredRelightRetries);
      Require(w.DeferredRelightRetries.Size()==3&&w.AsyncRelight->GetCompletedDiscardedOverflow()==3,"actual shrink transfers one further exact request");w.CancelAsyncRelightWork();w.CancelAsyncRelightWork();Require(w.DeferredRelightRetries.Size()==4,"real overflow/resize/cancel joins each original exactly once");
      out["transferred_request_observations"]=Json::array();
      for(size_t i=0;i<ids.size();++i){const auto *job=w.DeferredRelightRetries.FindJob(ids[i]);if(job)out["transferred_request_observations"].push_back({{"id",ids[i]},{"shape",Views::Shape(*job)}});
        const glm::ivec3 expected_anchor(coords[i].x*CHUNK_SIZE+1,-48,coords[i].z*CHUNK_SIZE+1);
        Require(job&&job->block_positions==std::vector<glm::ivec3>{expected_anchor}&&job->min_world_y==-48&&job->max_world_y==-33&&job->light_sample_output_sections==std::vector<glm::ivec3>{coords[i]}&&job->known_air_output_sections.empty()&&job->include_skylight&&job->include_block_light&&job->finalize_pending_gate&&job->column_center_only&&job->follows_terrain_column_lifetime,"actual transferred request retains original producer shape");w.BlockWorld.GetChunkManager().RemoveChunk(coords[i]);current(w,ids[i],32);}
      Require(sweep(w).retry_visited==4&&w.DeferredRelightRetries.Size()==4,"all actual samples still protect transferred requests");Require(w.TryAbandonTerrainForWorldReplace()&&w.DeferredRelightRetries.Empty()&&w.GetRenderDemandStore().GetLightSampleQueueSize()==0&&UPipelineAdmission::Get().WorkSlotsInUse()==0,"real replacement releases last retry/sample/work owners");w.AsyncRelight->SetCompletedCapacity(capacity);
      pass("R04",{{"before_start_cancel_once",true},{"actual_completed_requests",4},{"initial_overflow",2},{"resize_overflow_total",3},{"joined_exact_requests",4},{"repeated_transfer_duplicates",0},{"samples_protected_all",true},{"last_owner_work_slots",0}});
    }
    {
      UWorld w(nullptr,nullptr);configure(w);const glm::ivec3 c(-25,-3,35);seed(w,c,true);const auto id=deferred(w,c,3);w.BlockWorld.GetChunkManager().RemoveChunk(c);auto old=current(w,id,32);
      Require(w.GetStreamingFrameEpoch()==0&&w.GetRenderDemandStore().HasLightSampleDemand(c,epoch(w),0),"actual frame0 sample lease");for(int i=0;i<3;++i)w.AdvanceStreamingFrameEpoch();current(w,id,32);Require(sweep(w).retry_retired==0,"exact through-frame endpoint still protects");
      w.AdvanceStreamingFrameEpoch();Require(current(w,id,0).CanRetire()&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,old),"next frame expiry and stale packet rejection");w.GetRenderDemandStore().RequestLightSample(c,epoch(w),w.GetStreamingFrameEpoch(),2);current(w,id,32);
      const auto first_lease=w.GetRenderDemandStore().Find(c)->light_sample_lease.id;w.GetRenderDemandStore().RemoveGeometry(c);Require(w.GetRenderDemandStore().Find(c)->light_sample_lease.id==first_lease&&read(w,id).owners==32,"geometry retirement preserves independent sample lease");
      old=current(w,id,32);w.GetRenderDemandStore().Remove(c);current(w,id,0);w.GetRenderDemandStore().RequestLightSample(c,epoch(w),w.GetStreamingFrameEpoch(),2);
      Require(w.GetRenderDemandStore().Find(c)->light_sample_lease.id!=first_lease&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,old),"real same-coordinate recreation has fresh producer identity and rejects old packet");
      old=current(w,id,32);const auto old_epoch=epoch(w);w.GetRenderDemandStore().BindIdentity(c,old_epoch+1,19);current(w,id,0);w.GetMeshService().GetCache().GetCaptureStore().BumpWorldEpoch();Require(epoch(w)==old_epoch+1&&!w.GetRenderDemandStore().HasLightSampleDemand(c,epoch(w),w.GetStreamingFrameEpoch())&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,old),"actual identity/cache epoch cannot inherit old lease");
      w.GetRenderDemandStore().RequestLightSample(c,epoch(w),w.GetStreamingFrameEpoch(),2);current(w,id,32);w.StreamingFrameEpoch=UINT64_MAX-1;w.GetRenderDemandStore().RequestLightSample(c,epoch(w),w.GetStreamingFrameEpoch(),8);
      Require(w.GetRenderDemandStore().Find(c)->light_sample_lease.through_frame==UINT64_MAX&&current(w,id,32).Known(),"actual producer saturates through-frame without wrapping");w.AdvanceStreamingFrameEpoch();w.AdvanceStreamingFrameEpoch();Require(w.StreamingFrameEpoch==UINT64_MAX&&w.GetRenderDemandStore().HasLightSampleDemand(c,epoch(w),UINT64_MAX)&&!read(w,id).Known()&&sweep(w).retry_retired==0,"actual exhausted frame remains guarded and cannot qualify source");
      Require(w.TryAbandonTerrainForWorldReplace(),"real exhausted-frame fixture replacement");pass("R05",{{"frame0",true},{"through_frame_endpoint",3},{"first_expired_frame",4},{"renewal_and_remove_geometry",true},{"fresh_recreated_lease",true},{"actual_epoch_change",true},{"saturating_through_frame",true},{"exhausted_frame_qualified",false}});
    }
    {
      Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual resume content");
      UWorld w(nullptr,nullptr);configure(w);const glm::ivec3 c(-26,-3,36);seed(w,c,true);const auto id=deferred(w,c);w.BlockWorld.GetChunkManager().RemoveChunk(c);const auto old=current(w,id,32);w.QuiesceBackgroundWork(std::chrono::milliseconds(0));
      Require(read(w,id).Known()&&read(w,id).suspended&&!read(w,id).CanRetire()&&sweep(w).retry_visited==0&&w.DrainAsyncRelightResults(1,false,false)==0&&w.DeferredRelightRetries.FindJob(id),"actual quiesce suspends both retirement and drain without losing request");
      w.ResumeAfterSessionSave();Require(!w.DeferredRelightRetries.IsSuspended()&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,old),"actual resume restores real queue and invalidates prior context");
      Views::SlotRestore restore;UPipelineAdmission::Get().SetWorkSlotCap(0);w.DrainAsyncRelightResults(1,false,false);Require(w.DeferredRelightRetries.FindJob(id),"actual resumed producer refusal preserves retry");const auto active=queries(w,id,true),unknown=queries(w,UINT64_MAX-1,false);
      auto packet=read(w,id);size_t forged=0;const auto reject=[&](ColumnRetrySampleSource x){Require(!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,x),"forged retry source rejects");++forged;};
      auto x=packet;x.world=&boundary_world;reject(x);x=packet;x.streaming=&boundary_world;reject(x);x=packet;x.queue=&boundary_world;reject(x);x=packet;x.job=&boundary_world;reject(x);x=packet;x.mesh=&boundary_world;reject(x);x=packet;x.demand=&boundary_world;reject(x);x=packet;++x.job_id;reject(x);x=packet;++x.frame;reject(x);x=packet;++x.world_epoch;reject(x);x=packet;++x.lease_serial;reject(x);x=packet;++x.retry_count;reject(x);x=packet;++x.positions;reject(x);x=packet;++x.air_outputs;reject(x);x=packet;++x.sample_outputs;reject(x);x=packet;++x.protected_outputs[1];reject(x);x=packet;x.covered&=~16u;Require(!x.Known()&&!x.CanRetire(),"missing source cannot authorize retirement");reject(x);x=packet;x.owners=64;reject(x);x=packet;x.peers_known=false;reject(x);x=packet;x.suspended=!x.suspended;reject(x);x=packet;x.member=false;reject(x);
      Require(w.TryAbandonTerrainForWorldReplace()&&w.DeferredRelightRetries.Empty()&&w.GetPendingLightBeforeMeshCount()==0&&w.GetRenderDemandStore().GetLightSampleQueueSize()==0&&!w.Streaming->IsColumnRetrySampleSourceCurrent(w,id,focus,0,packet),"actual world replacement clears old jobs/demand/pending and rejects retired member");const auto empty=queries(w,0,true);
      w.EnqueueAsyncPlayerRelight({{-400,-47,560}},-48);const auto explicit_id=w.GetLastAssignedAsyncRelightJobIdForObservation();w.CancelAsyncRelightWork();Require(current(w,explicit_id,1).Known()&&sweep(w).retry_retired==0&&w.DeferredRelightRetries.FindJob(explicit_id),"actual explicit non-terrain world request retains its own lifetime");Require(w.TryAbandonTerrainForWorldReplace(),"actual explicit fixture replacement");
      ColumnRetrySampleSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);configure(*replaced);seed(*replaced,c,true);const auto replacement_id=deferred(*replaced,c);expired=read(*replaced,replacement_id);const auto *address=&*replaced;replaced.reset();Require(expired.clock.expired()&&!expired.Known()&&!expired.CanRetire(),"actual destroyed world expires borrowed retry source");replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&!replaced->Streaming->IsColumnRetrySampleSourceCurrent(*replaced,replacement_id,focus,0,expired),"actual same-address replacement rejects old retry member");replaced.reset();
      UColumnRecordStore records;const auto base=records.GetAllocationSnapshot().live_bytes;records.GetOrCreate({9,9});const auto node=records.GetAllocationSnapshot().live_bytes-base;Require(base==304&&node==304,"original column record304-byte model unchanged");
      pass("R06",{{"real_quiesce_resume_clear",true},{"explicit_nonterrain_retained",true},{"destroyed_same_address_rejects",true},{"queries_per_state",8},{"stale_queries_per_state",8},{"active_query_requests",active},{"stale_query_requests",active},{"empty_query_requests",empty},{"unknown_query_requests",unknown},{"forged_controls",forged},{"record_node_bytes",node},{"record_sentinel_bytes",base},{"new_per_record_fields",0}});
    }
    {
      UWorld w(nullptr,nullptr);
      configure(w);
      w.ProceduralTemplate.MaxHeight=-1;
      w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      const glm::ivec3 base(-35,-3,45),air(-35,-2,45),geometry(-35,-1,45);
      seed(w,base,true);seed(w,air,false);seed(w,geometry,true);
      auto &demand=w.GetRenderDemandStore();
      demand.RequestLightSample(air,epoch(w),0,2);
      demand.RequestLightSample(geometry,epoch(w),0,3);
      Views::SlotRestore restore;
      UPipelineAdmission::Get().SetWorkSlotCap(0);
      Require(w.EnqueueAsyncTerrainColumnRelight(base.x*CHUNK_SIZE+1,base.z*CHUNK_SIZE+1,
          -48,-33,true,true,true,false,"k04-5-band"),"terrain band admission");
      const auto id=w.GetLastAssignedAsyncRelightJobIdForObservation();
      w.CancelAsyncRelightWork();
      for(auto c:{base,air,geometry})w.BlockWorld.GetChunkManager().RemoveChunk(c);
      const auto select=[&](uint64_t i){return w.Streaming->ReadColumnRetryLeaseBound(w,id,focus,0,i);};
      const auto valid=[&](const ColumnRetryLeaseBound &s){
        return w.Streaming->IsColumnRetryLeaseBoundCurrent(w,id,focus,0,s);};
      const auto all=w.Streaming->ReadColumnRetryLeaseBound(w,id,focus,0);
      const auto first=select(0),overlap=select(1),last=select(2);
      auto &detail=out["lease_bound"];
      detail={{"air",all.air},{"samples",all.samples},{"targets",all.targets},
              {"protected",all.guard.protected_outputs},{"owners",all.guard.owners}};
      Require(valid(all)&&all.ReferencesUpper()==3&&all.air==1&&all.samples==2&&all.targets==4&&
              all.guard.protected_outputs==std::array<size_t,2>{1,2}&&all.guard.owners==48,
              "both out-of-band leases protect three references");
      Require(valid(first)&&valid(overlap)&&valid(last)&&first.coord==air&&overlap.coord==air&&
              last.coord==geometry&&first.active&&overlap.active&&last.active&&first.through==2&&
              last.through==3&&first.lease==overlap.lease&&last.lease!=first.lease&&
              !select(3).ReferencesUpper()&&!select(UINT64_MAX).ReferencesUpper(),
              "indexed AIR and geometry sample references");
      auto forged=first;
      ++forged.targets;
      Require(!valid(forged)&&!boundary_world.Streaming->IsColumnRetryLeaseBoundCurrent(
          boundary_world,boundary_id,focus,0,first),"foreign and altered target context");
      demand.RequestLightSample(air,epoch(w),0,5);
      const auto renewed=select(0);
      Require(valid(renewed)&&renewed.lease==first.lease&&renewed.through==5&&
              renewed.guard.lease_serial==first.guard.lease_serial&&!valid(first)&&!valid(overlap),
              "renewal invalidates both selected references without changing serial");
      bool passive=true;
      size_t attempts=0;
      {
        observation::Scope refuse(0);
        for(int i=0;i<8;++i)passive&=select(0).Same(renewed)&&valid(renewed)&&!valid(first);
        attempts=observation::Snapshot().attempts;
      }
      Require(passive&&!attempts,"lease reads allocate nothing");
      w.DeferredRelightRetries.Suspend();
      const auto suspended=select(0);
      Require(!valid(renewed)&&valid(suspended)&&suspended.guard.suspended&&
              sweep(w).retry_visited==0,"suspended retry remains accounted");
      w.DeferredRelightRetries.Resume();
      Require(!valid(suspended),"resume rejects suspended context");
      for(int frame=1;frame<=6;++frame)
      {
        w.AdvanceStreamingFrameEpoch();
        const auto a=select(0),g=select(2);
        Require(valid(a)&&valid(g)&&a.active==(frame<=5)&&g.active==(frame<=3)&&
                a.guard.CanRetire()==(frame==6),"inclusive lease endpoints and final expiry");
        if(frame<6)Require(sweep(w).retry_retired==0,"active sample retains retry");
      }
      const auto expired=select(0);
      demand.Remove(air);
      demand.RequestLightSample(air,epoch(w),6,2);
      const auto recreated=select(0);
      Require(valid(recreated)&&recreated.active&&recreated.lease!=expired.lease&&!valid(expired),
              "recreated lease has fresh identity");
      demand.Remove(air);
      Require(!valid(recreated)&&sweep(w).retry_retired==1&&!select(0).ReferencesUpper(),
              "last active demand removed");
      Require(w.EnqueueAsyncPlayerRelight({},-48),"empty player edit queued");
      const auto edit=w.GetLastAssignedAsyncRelightJobIdForObservation();
      w.CancelAsyncRelightWork();
      const auto empty=w.Streaming->ReadColumnRetryLeaseBound(w,edit,focus,0);
      detail["empty_owners"]=empty.guard.owners;
      Require(empty.ReferencesUpper()==0&&empty.guard.owners==3&&sweep(w).retry_retired==0,
              "empty player edit retains independent lifetime");
      auto copy=*w.DeferredRelightRetries.FindJob(edit);
      w.GetMeshService().GetCache().GetCaptureStore().BumpWorldEpoch();
      Require(!w.Streaming->IsColumnRetryLeaseBoundCurrent(w,edit,focus,0,empty)&&
              !w.Streaming->ReadColumnRetryLeaseBound(w,edit,focus,0).ReferencesUpper(),
              "prior world edit cannot qualify");
      Require(w.TryAbandonTerrainForWorldReplace(),"release prior edit");
      w.DeferredRelightRetries.Append(std::vector<RelightJobSpec>{copy});
      Require(w.DeferredRelightRetries.FindJob(edit)&&
              !w.Streaming->ReadColumnRetryLeaseBound(w,edit,focus,0).ReferencesUpper(),
              "generic copy cannot qualify");
      detail["allocation_attempts"]=attempts;
      detail["through_frames"]={first.through,renewed.through,last.through};
      detail["passed"]=true;
    }
    out["status"]="PASS_FOCUSED_M03_REQUIRES_AFFECTED_TWO_CONTROLS_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
