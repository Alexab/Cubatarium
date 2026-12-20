#pragma once
#include "Test/ColumnRetrySampleSourceFixture.h"
#include <thread>

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRelightRequestAdmission(
    const std::filesystem::path &report)
{
  (void)report;using Views=RetrySampleFixtureViews;using Entry=RelightRequestAdmission::Path;
  Json out={{"schema","relight-request-admission-k04-3.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"K04_complete",false},{"whole_queue_qualified",false}};
  try
  {
    Views::SlotRestore restore;
    const glm::ivec3 coord(-24,-3,34),pos=coord*CHUNK_SIZE+glm::ivec3(1);
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);
      w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;
      w.ProceduralTemplate.AsyncChunkIo=false;w.ProceduralTemplate.RelightThreadCount=1;
      w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      w.BlockWorld.SetBlock(pos,8);w.EnsureAsyncRelightBuilder();};
    const auto matches=[](UWorld &w,const RelightJobSpec &job){return job.GetAdmission().Matches(
      &w,w.AsyncRelight.get(),w.BlockWorld.GetChunkManager().GetInputRevisionIdentity(),
      w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),job.job_id);};
    size_t query_pairs=0;
    const auto queries=[&](UWorld &w,const RelightJobSpec &job){
      const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
      const auto &source=job.GetAdmission();bool okay=true;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){okay&=source.Known()&&matches(w,job)&&
        source.WorldAdmissionLimit()==std::optional<uint64_t>(96)&&clock.use_count()==refs;}
        attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight admission queries allocate0 and preserve strong owners");query_pairs+=8;
    };
    Json states = Json::array();
    const auto check = [&](UWorld &world, const char *phase, uint64_t count,
                           uint64_t targets, uint64_t ready) {
      const auto owners = world.ReadRelightOwnerInputs();
      Require(owners && owners->obligations.Count()==count &&
              owners->obligations.Upper()->targets==targets &&
              owners->completed.Upper()->targets==ready &&
              owners->workers.Count()==0 &&
              owners->PhysicalUpper().Upper()->targets==targets+ready,phase);
      states.push_back({{"phase",phase},{"requests",count},{"targets",targets},{"ready",ready}});
    };
    UWorld roots(nullptr,nullptr);configure(roots);const auto roots_base=roots.NextAsyncRelightJobId;UPipelineAdmission::Get().SetWorkSlotCap(0);
    Require(roots.EnqueueAsyncPlayerRelight({pos},-48)&&
      roots.EnqueueAsyncTerrainColumnRelight(pos.x,pos.z,-48,-33,true,true,true,false,"k04-3-admission")&&
      roots.EnqueueAsyncChunkRelight(coord,true,true,2),"all three real world producers accepted");
    roots.CancelAsyncRelightWork();Require(roots.DeferredRelightRetries.Size()==3,"actual three refused roots transferred");
    for(uint64_t id=roots_base+1;id<=roots_base+3;++id){const auto *job=roots.DeferredRelightRetries.FindJob(id);
      Require(job&&matches(roots,*job)&&job->GetAdmission().RootJobId()==id&&
        job->GetAdmission().EntryPath()==Entry::NewWorld&&!job->GetAdmission().PredecessorJobId(),"three actual root certificates");queries(roots,*job);}
    const auto original=*roots.DeferredRelightRetries.FindJob(roots_base+1);
    Require(!original.GetAdmission().Matches(nullptr,roots.AsyncRelight.get(),roots.BlockWorld.GetChunkManager().GetInputRevisionIdentity(),
      roots.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),original.job_id),"foreign world rejected");
    const auto clock=roots.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
    const auto epoch=roots.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    Require(!original.GetAdmission().Matches(&roots,nullptr,clock,epoch,original.job_id)&&
      !original.GetAdmission().Matches(&roots,roots.AsyncRelight.get(),{},epoch,original.job_id)&&
      !original.GetAdmission().Matches(&roots,roots.AsyncRelight.get(),clock,epoch+1,original.job_id)&&
      !original.GetAdmission().Matches(&roots,roots.AsyncRelight.get(),clock,epoch,original.job_id+1),"foreign builder/lifetime/world epoch/ID rejected");
    out["cases"].push_back({{"id","three-world-roots"},{"roots",3},{"context_controls",5}});

    UWorld saturated(nullptr,nullptr);configure(saturated);const auto saturation_base=saturated.NextAsyncRelightJobId;
    for(int i=0;i<96;++i)Require(saturated.EnqueueAsyncPlayerRelight({pos},-48),"actual world root96 gate accepts within bound");
    Require(!saturated.EnqueueAsyncPlayerRelight({pos},-48)&&saturated.NextAsyncRelightJobId==saturation_base+96&&
      saturated.AsyncRelight->GetOutstandingRequestCount()==96,"97th real world request refused without new ID or work loss");
    check(saturated,"discarded",96,864,0);
    saturated.CancelAsyncRelightWork();size_t retained=0;
    check(saturated,"suspended debt transfer",96,864,0);
    bool passive = true;
    {
      observation::Scope deny(0);
      for (int i=0;i<8;++i)
      {
        const auto owners=saturated.ReadRelightOwnerInputs();
        passive &= owners && owners->PhysicalUpper().Upper()->targets==864;
      }
      passive &= observation::Snapshot().attempts==0;
    }
    Require(passive,"aggregate reads allocate zero");
    saturated.DeferredRelightRetries.Drain(96,[&](const RelightJobSpec &job){++retained;
      Require(matches(saturated,job)&&job.GetAdmission().RootJobId()==job.job_id,"all96 exact actual roots retain provenance");return true;});
    check(saturated,"drained",0,0,0);
    saturated.DeferredRelightRetries.Append(std::vector<RelightJobSpec>{original});
    Require(!saturated.ReadRelightOwnerInputs(),"copied generic input cannot qualify");
    saturated.DeferredRelightRetries.Clear();
    check(saturated,"generic clear",0,0,0);
    Require(retained==96,"all96 original obligations preserved");
    UAsyncRelightBuilder generic(1);RelightRetryQueue generic_queue;
    for(int i=0;i<97;++i){auto spec=original;spec.job_id=uint64_t(i)+100;
      generic.EnqueueJob(roots.BlockWorld,std::move(spec),*roots.BlockRegistry);}
    Require(generic.GetOutstandingRequestCount()==97,"generic builder is not given a new96 quota");
    generic.TransferDiscardedJobs(generic_queue);size_t unknown=0;
    generic_queue.Drain(97,[&](const RelightJobSpec &job){++unknown;
      Require(!job.GetAdmission().Known()&&!job.GetAdmission().WorldAdmissionLimit(),"generic copied roots cannot inherit world limit");return true;});
    Require(unknown==97,"all generic accepted requests preserved");
    out["cases"].push_back({{"id","actual-world96-generic97"},{"retained_world",retained},{"retained_generic",unknown}});

    for(int mode=0;mode<2;++mode)
    {
      RelightRetryQueue q;
      if(mode){std::list<RelightJobSpec> list;list.push_back(original);q.Append(list);Require(list.empty(),"public splice transfers all work");}
      else q.Append(std::vector<RelightJobSpec>{original});
      const auto *job=q.FindJob(original.job_id);Require(job&&!job->GetAdmission().Known()&&Views::Shape(*job)==Views::Shape(original),
        "public retry append preserves exact payload but cannot copy world qualification");
    }
    {
      UAsyncRelightBuilder b(1);auto captured=UChunkRelightSnapshot::Capture(roots.BlockWorld,original);
      b.Enqueue(std::move(captured),*roots.BlockRegistry);RelightRetryQueue q;b.TransferDiscardedJobs(q);
      Require(q.FindJob(original.job_id)&&!q.FindJob(original.job_id)->GetAdmission().Known(),"generic snapshot enqueue strips copied provenance");
    }
    {
      UPipelineAdmission::Get().SetWorkSlotCap(1);UAsyncRelightBuilder b(1);
      Require(b.SubmitDeferredJob(roots.BlockWorld,original,1000,*roots.BlockRegistry)&&b.WaitIdleFor(std::chrono::seconds(10)),"real generic deferred execution");
      auto ready=b.DrainCompleted(1);Require(ready.size()==1&&!ready[0].retry_spec.GetAdmission().Known()&&
        Views::Shape(ready[0].retry_spec)==Views::Shape(original),"generic deferred execution preserves work but strips inherited provenance");
    }
    out["cases"].push_back({{"id","generic-entry-controls"},{"public_append_modes",2},{"generic_builder_modes",3}});

    UWorld retry(nullptr,nullptr);configure(retry);const auto root_id=retry.NextAsyncRelightJobId+1;UPipelineAdmission::Get().SetWorkSlotCap(0);
    Require(retry.EnqueueAsyncPlayerRelight({pos},-48),"actual refused world root");retry.CancelAsyncRelightWork();
    const auto *first=retry.DeferredRelightRetries.FindJob(root_id);Require(first&&matches(retry,*first),"cancelled original world root");
    const auto shape=Views::Shape(*first);const auto first_epoch=first->GetAdmission().BuilderEpoch();
    retry.DrainAsyncRelightResults(1,false,false);
    Require(retry.DeferredRelightRetries.FindJob(root_id)==first&&retry.NextAsyncRelightJobId==root_id,"shared slot refusal preserves root and ID");queries(retry,*first);
    UPipelineAdmission::Get().SetWorkSlotCap(1);retry.DrainAsyncRelightResults(1,false,false);
    Require(retry.DeferredRelightRetries.Empty()&&retry.NextAsyncRelightJobId==root_id+1&&retry.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"actual deferred successor admitted and completed");
    auto ready=retry.AsyncRelight->DrainCompleted(1);Require(ready.size()==1&&ready[0].inputs_complete,"real computed successor result");
    auto &successor=ready[0].retry_spec;const auto &admission=successor.GetAdmission();
    Require(matches(retry,successor)&&admission.EntryPath()==Entry::DeferredSuccessor&&admission.RootJobId()==root_id&&
      admission.PredecessorJobId()==root_id&&admission.CurrentJobId()==root_id+1&&admission.BuilderEpoch()!=first_epoch&&
      Views::Shape(successor)==shape,"deferred successor inherits original root,exact inputs and current builder epoch");queries(retry,successor);
    retry.ReturnedRelightResult.emplace(std::move(ready[0]));retry.BlockWorld.SetBlock(pos,0);
    check(retry,"returned",1,9,0);
    UPipelineAdmission::Get().SetWorkSlotCap(0);retry.DrainAsyncRelightResults(1,false,false);
    out["returned_transfer_observation"]={{"next_id",retry.NextAsyncRelightJobId},{"builder_requests",retry.AsyncRelight->GetOutstandingRequestCount()},
      {"world_requests",retry.DeferredRelightRetries.Size()},{"returned",retry.ReturnedRelightResult.has_value()}};
    Require(!retry.ReturnedRelightResult&&retry.NextAsyncRelightJobId==root_id+2&&
      retry.AsyncRelight->GetOutstandingRequestCount()+retry.DeferredRelightRetries.Size()==1,
      "stale returned owner transfers to exact refused successor before original release");
    retry.CancelAsyncRelightWork();const auto *last=retry.DeferredRelightRetries.FindJob(root_id+2);
    Require(last&&matches(retry,*last)&&Views::Shape(*last)==shape&&last->GetAdmission().EntryPath()==Entry::ReturnedSuccessor&&
      last->GetAdmission().RootJobId()==root_id&&last->GetAdmission().PredecessorJobId()==root_id+1,
      "actual returned successor remains same root through refusal/cancel/transfer");queries(retry,*last);
    out["cases"].push_back({{"id","real-successor-chain"},{"root",root_id},{"job_ids",{root_id,root_id+1,root_id+2}},{"same_payload",true},{"builder_epoch_advanced",true}});

    const auto expected = RelightCaptureInputDomain::Read(retry.BlockWorld.GetVerticalProfile(), *last);
    const auto id = last->job_id;
    auto &queue = retry.DeferredRelightRetries;
    queue.Suspend();
    check(retry,"suspended",1,9,0);
    bool called = false;
    queue.Drain(1, [&](const auto &){ called=true; return true; });
    Require(!called && retry.ReadDeferredRelightInput(id).known, "suspension retains actual input");
    queue.Resume();
    queue.Drain(1, [](const auto &){return false;});
    try { queue.Drain(1, [](const auto &) -> bool {throw std::bad_alloc{};}); }
    catch (const std::bad_alloc &) {called=true;}
    Require(called && queue.FindJob(id)==last, "refusal and exception preserve original member");
    const auto profile = retry.BlockWorld.GetVerticalProfile();
    retry.BlockWorld.SetVerticalProfile(WorldVerticalProfile(-48,31));
    Require(!retry.ReadRelightOwnerInputs(),"aggregate rejects a changed profile");
    Require(!retry.ReadDeferredRelightInput(id).known, "changed vertical range expires input");
    retry.BlockWorld.SetVerticalProfile(profile);
    bool valid = true;
    size_t attempts;
    {
      observation::Scope deny(0);
      for (int i=0;i<8;++i)
      {
        const auto input=retry.ReadDeferredRelightInput(id);
        valid &= input.known && input.positions==1 && input.targets==9 &&
            input.all_reads==expected.all_reads && input.columns==expected.columns &&
            input.immediate_reads==expected.immediate_reads && !retry.ReadDeferredRelightInput(id+1).known;
      }
      attempts=observation::Snapshot().attempts;
    }
    Require(valid && !attempts, "actual retained request bounds survive transfers without allocation");
    queue.Drain(1, [](const auto &){return true;});
    Require(!retry.ReadDeferredRelightInput(id).known, "removed member cannot supply a bound");
    const auto terrain_id = roots_base+2;
    Require(roots.ReadDeferredRelightInput(terrain_id).targets==1, "terrain center-only source");
    const auto retired=roots.DeferredRelightRetries.RetireTerrainColumns(3,[](const auto &){return true;});
    Require(retired.retired==1 && !roots.ReadDeferredRelightInput(terrain_id).known &&
            roots.ReadDeferredRelightInput(roots_base+1).known, "only terrain member retired");
    check(roots,"terrain retired",2,18,0);
    roots.DeferredRelightRetries.Clear();
    Require(!roots.ReadDeferredRelightInput(roots_base+1).known, "clear invalidates source");
    UWorld overflow(nullptr,nullptr);configure(overflow);
    UPipelineAdmission::Get().SetWorkSlotCap(2);
    overflow.AsyncRelight->SetCompletedCapacity(1);
    Require(overflow.EnqueueAsyncPlayerRelight({pos,pos},-48),"first real delivery");
    const auto victim=overflow.NextAsyncRelightJobId;
    Require(overflow.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)) &&
            overflow.EnqueueAsyncPlayerRelight({pos},-48) &&
            overflow.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)), "serial completed overflow");
    check(overflow,"overflow and completed",2,27,9);
    overflow.AsyncRelight->TransferOverflowJobs(overflow.DeferredRelightRetries);
    check(overflow,"overflow splice",2,27,9);
    const auto retained_input=overflow.ReadDeferredRelightInput(victim);
    auto delivered=overflow.AsyncRelight->DrainCompleted(1);
    Require(retained_input.known && retained_input.positions==2 && retained_input.targets==18 &&
            delivered.size()==1, "overflow preserves duplicate input envelope");
    check(overflow,"completion delivered",1,18,0);
    const auto &result=delivered.front();
    const auto *bound=result.retry_spec.GetAdmission().InputFor(result.input_profile);
    Require(bound && bound->targets==9 && result.read_set.size()<=bound->all_reads &&
            !result.chunks.empty() && result.chunks.size()<=bound->targets &&
            result.retry_spec.GetAdmission().BuilderEpoch()==result.submitEpoch,
            "completed owner retains original envelope and submit epoch");
    UPipelineAdmission::Get().SetWorkSlotCap(0);
    Require(overflow.EnqueueAsyncPlayerRelight({glm::ivec3(INT_MAX,0,0)},-48),"unsupported input retained on slot refusal");
    overflow.CancelAsyncRelightWork();
    Require(overflow.DeferredRelightRetries.FindJob(overflow.NextAsyncRelightJobId) &&
            !overflow.ReadDeferredRelightInput(overflow.NextAsyncRelightJobId).known,
            "unsupported halo does not qualify or drop work");
    Require(!overflow.ReadRelightOwnerInputs(),"unsupported input invalidates sum");
    {
      UWorld writes(nullptr, nullptr);
      configure(writes);
      UPipelineAdmission::Get().SetWorkSlotCap(1);
      const auto root = writes.NextAsyncRelightJobId + 1;
      Require(writes.EnqueueAsyncPlayerRelight({pos}, -48), "stale-read root accepted");
      for (int attempt = 0; attempt < 2; ++attempt)
      {
        Require(writes.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)), "stale-read result ready");
        writes.BlockWorld.SetBlock(pos, attempt == 0 ? 0 : 8);
        writes.DrainAsyncRelightResults(1, false, false);
        Require(!writes.ReturnedRelightResult && writes.NextAsyncRelightJobId == root + 1,
                "only first stale read immediately allocates a successor");
      }
      const auto *held = writes.DeferredRelightRetries.FindJob(root + 1);
      Require(held && matches(writes, *held) && held->retry_timing.stale_reads == 2 &&
              held->GetAdmission().RootJobId() == root && writes.ReadDeferredRelightInput(root + 1).known &&
              !writes.AsyncRelight->GetOutstandingRequestCount(), "second stale read has one qualified deferred owner");
      const auto payload = Views::Shape(*held);
      UPipelineAdmission::Get().SetWorkSlotCap(0);
      std::this_thread::sleep_until(held->retry_timing.not_before);
      writes.DrainAsyncRelightResults(1, false, false);
      Require(writes.DeferredRelightRetries.FindJob(root + 1) == held &&
              writes.NextAsyncRelightJobId == root + 1, "refusal retains stale predecessor and ID");
      UPipelineAdmission::Get().SetWorkSlotCap(1);
      writes.DrainAsyncRelightResults(1, false, false);
      Require(writes.DeferredRelightRetries.Empty() && writes.NextAsyncRelightJobId == root + 2 &&
              writes.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)), "stale read admitted once after delay");
      // A quick worker can finish and install during that same drain.
      auto done = writes.AsyncRelight->DrainCompleted(1);
      if (!done.empty())
      {
        const auto &job = done.front().retry_spec;
        Require(matches(writes, job) && job.GetAdmission().RootJobId() == root &&
                job.GetAdmission().PredecessorJobId() == root + 1 &&
                job.retry_timing.stale_reads == 2 && Views::Shape(job) == payload,
                "deferred stale read keeps exact request lineage");
      }
      out["stale_reads"]={{"rejections",2},{"refusal_retained",true},{"successors",2}};
    }
    out["owner_inputs"]={{"states",states},{"queue_bytes",sizeof(RelightQueueInputs)},
      {"builder_bytes",sizeof(UAsyncRelightBuilder)},{"queries",8},{"allocations",0}};
    out["transport"]={{"overflow_targets",retained_input.targets},{"completed_targets",bound->targets},
      {"reads",result.read_set.size()},{"read_bound",bound->all_reads},{"queries",8},{"allocations",attempts},
      {"retired",retired.retired},{"unsupported_preserved",true}};
    RelightRequestAdmission expired;
    {UWorld w(nullptr,nullptr);configure(w);Require(w.EnqueueAsyncPlayerRelight({pos},-48),"real expiring root");w.CancelAsyncRelightWork();expired=w.DeferredRelightRetries.FindJob(w.NextAsyncRelightJobId)->GetAdmission();}
    Require(!expired.Known(),"borrowed admission expires after actual world lifetime");
    out["status"]="PASS";out["query_pairs"]=query_pairs;out["query_attempts"]=0;
    out["layout"]={{"admission",sizeof(RelightRequestAdmission)},{"spec",sizeof(RelightJobSpec)},
      {"snapshot",sizeof(UChunkRelightSnapshot)},{"result",sizeof(RelightComputeResult)},{"world",sizeof(UWorld)}};
  }
  catch(const std::exception &e){out["exception"]=e.what();}
  return out;
}
} // namespace cutum
