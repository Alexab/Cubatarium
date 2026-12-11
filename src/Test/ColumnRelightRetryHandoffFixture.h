#pragma once
#include "Test/ColumnRetrySampleSourceFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRelightRetryHandoff(const std::filesystem::path &report)
{
  (void)report;using Views=RetrySampleFixtureViews;
  Json out={{"schema","column-relight-retry-handoff.v1"},{"status","FAIL"},
    {"K02_complete",false},{"M06_complete",false},{"cases",Json::array()}};
  try
  {
    const glm::ivec3 coord(-24,-3,34);const glm::ivec2 col(coord.x,coord.z);
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);
      w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;
      w.ProceduralTemplate.AsyncChunkIo=false;w.ProceduralTemplate.RelightThreadCount=1;
      w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());
      w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      w.BlockWorld.SetBlock(coord*CHUNK_SIZE+glm::ivec3(1),8);w.EnsureAsyncRelightBuilder();};
    const auto defer=[&](UWorld &w){auto &admission=UPipelineAdmission::Get();const auto cap=admission.ReadReservations().work_slot_limit;
      admission.SetWorkSlotCap(0);const auto pos=coord*CHUNK_SIZE+glm::ivec3(1);
      const auto accepted=w.EnqueueAsyncTerrainColumnRelight(pos.x,pos.z,-48,-33,true,true,true,false,"k02-real-retry-handoff");
      admission.SetWorkSlotCap(cap);Require(accepted,"actual terrain request preserved on shared credit refusal");
      const auto id=w.GetLastAssignedAsyncRelightJobIdForObservation();w.CancelAsyncRelightWork();
      Require(w.DeferredRelightRetries.Size()==1&&w.DeferredRelightRetries.FindJob(id)&&w.AsyncRelightColumnsInFlight.empty(),
        "actual cancellation transfers exact request and clears index before retry");return id;};
    size_t normal_attempts=0;Json prefixes=Json::array(),duplicates=Json::array();
    const auto attempt=[&](size_t prefix,bool observe=true)
    {
      Json detail;
      {
        Views::SlotRestore restore;UPipelineAdmission::Get().SetWorkSlotCap(1);
        UWorld w(nullptr,nullptr);configure(w);const auto original_id=defer(w);
        const auto shape=Views::Shape(*w.DeferredRelightRetries.FindJob(original_id));
        TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};
        RetentionRelightWorkerGate parked{gate};w.AsyncRelight->InspectJobPools(parked);
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(gate.entered.load()!=parked.workers&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        Require(parked.workers==1&&gate.entered.load()==1,"actual relight worker parked");
        bool threw=false;observation::Counts observed;
        if(observe)
        {observation::Scope refuse(prefix);try{w.DrainAsyncRelightResults(1,false,false);}catch(const std::bad_alloc &){threw=true;}
          observed=observation::Snapshot();}
        else w.DrainAsyncRelightResults(1,false,false);
        const auto world_n=w.DeferredRelightRetries.Size(),builder_n=w.AsyncRelight->GetOutstandingRequestCount();
        const bool original_retained=w.DeferredRelightRetries.FindJob(original_id)!=nullptr;
        if(original_retained)Require(Views::Shape(*w.DeferredRelightRetries.FindJob(original_id))==shape,"retained original exact shape");
        const bool active_guard=w.IsAsyncRelightColumnInFlight(col);
        const auto pending=w.AsyncRelight->GetQueuedJobCount();
        w.CancelAsyncRelightWork();
        bool exact=true;size_t checked=0;
        // Every transferred obligation is read from the real queue, not reconstructed.
        w.DeferredRelightRetries.Drain(w.DeferredRelightRetries.Size(),[&](const RelightJobSpec &job){
          ++checked;exact&=Views::Shape(job)==shape;return true;});
        Require(exact&&checked==world_n+builder_n,"cancellation preserves each actual request shape");
        gate.release.store(true);Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),"cancelled actual worker retires");
        Require(UPipelineAdmission::Get().WorkSlotsInUse()==0,"actual cancellation refunds all shared credits");
        detail={{"prefix",prefix},{"attempts",observed.attempts},{"refusals",observed.refusals},{"threw",threw},
          {"world_requests",world_n},{"builder_requests",builder_n},{"logical_owners",world_n+builder_n},
          {"original_retained",original_retained},{"active_guard",active_guard},{"queued_jobs",pending},
          {"exact_cancelled_requests",checked},{"shape_preserved",exact},{"credits_refunded",true}};
      }
      Require(observation::Snapshot().live==0&&observation::Snapshot().blocks==0,"all observed backing freed before next epoch");
      return detail;
    };
    // Warm process-lifetime runtime tuning/diagnostic owners outside observation.
    // Each measured attempt still uses a new world and an actually cleared index.
    attempt(SIZE_MAX,false);
    const auto normal=attempt(SIZE_MAX);normal_attempts=normal["attempts"].get<size_t>();
    Require(normal_attempts>0&&normal["logical_owners"]==1&&normal["world_requests"]==0&&normal["builder_requests"]==1&&normal["active_guard"]==true,
      "actual unrestricted retry transfers one exact executable owner and binds column");
    out["cases"].push_back({{"id","R01"},{"passed",true},{"detail",normal}});
    for(size_t i=0;i<normal_attempts;++i)
    {auto row=attempt(i);Require(row["refusals"].get<size_t>()>0,"each measured allocation prefix really refuses");
      if(row["logical_owners"]!=1)duplicates.push_back(row);prefixes.push_back(std::move(row));}
    out["cases"].push_back({{"id","R02"},{"passed",duplicates.empty()},
      {"detail",{{"measured_prefixes",normal_attempts},{"prefixes",prefixes},{"ownership_gaps",duplicates}}}});
    {
      Views::SlotRestore restore;UWorld w(nullptr,nullptr);configure(w);const auto id=defer(w);
      const auto shape=Views::Shape(*w.DeferredRelightRetries.FindJob(id));
      UPipelineAdmission::Get().SetWorkSlotCap(0);w.DrainAsyncRelightResults(1,false,false);
      Require(w.DeferredRelightRetries.Size()==1&&w.DeferredRelightRetries.FindJob(id)&&w.AsyncRelight->GetOutstandingRequestCount()==0,
        "zero credits keeps exact original without a second owner");
      UPipelineAdmission::Get().SetWorkSlotCap(1);w.DrainAsyncRelightResults(1,false,false);
      Require(w.AsyncRelight->WaitIdleFor(std::chrono::seconds(10)),"real retry computes");
      Views::Completed completed{shape};w.AsyncRelight->InspectCompletedCatalogRoots(completed);
      Require(completed.seen==1&&completed.same&&completed.complete,"real completed successor preserves exact request and proof");
      Require(w.DrainAsyncRelightResults(1,false,false)==1&&w.BlockWorld.HasCompleteLightSamplingCalculation(coord,w.BlockRegistry->GetDefinitionsCatalogSnapshot()),
        "actual result consumer installs complete current calculation");
      out["cases"].push_back({{"id","R03"},{"passed",true},{"detail",{{"slot_refusal",true},{"completed_exact",true},{"current_install",true}}}});
    }
    out["status"]=duplicates.empty()?"PASS_ACTUAL_RETRY_HANDOFF_NUMERIC_BOUND_OPEN":"OBSERVED_ACTUAL_RETRY_OWNERSHIP_GAP";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
