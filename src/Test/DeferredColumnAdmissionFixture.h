#pragma once
#include "Test/ColumnMetadataIoQueueBoundFixture.h"

namespace cutum
{
struct DeferredAdmissionAllocationWitness
{
  inline static UWorld *World{};
  inline static UWorldPersistence *Persistence{};
  inline static uint64_t Expected{};
  inline static size_t Queries{};
  inline static bool Good{},Seen{};
  static void Observe(size_t) noexcept
  {
    Seen=true;
    for(int i=0;i<8;++i)
    {
      const auto s=Persistence->ReadDeferredColumnAdmissionSource(*World);
      Good&=s.ColumnsUpper()==Expected&&Persistence->IsDeferredColumnAdmissionSourceCurrent(*World,s);++Queries;
    }
  }
  static void Start(UWorld &world,UWorldPersistence &persistence,uint64_t expected)
  {World=&world;Persistence=&persistence;Expected=expected;Queries=0;Good=true;Seen=false;observation::BeforeAttempt=&Observe;}
  static void Stop() noexcept {observation::BeforeAttempt=nullptr;World=nullptr;Persistence=nullptr;}
  ~DeferredAdmissionAllocationWitness(){Stop();}
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunDeferredAdmission(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K03_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  DeferredAdmissionAllocationWitness witness;
  try
  {
    UWorld world(nullptr,nullptr);auto &p=*world.Persistence;const glm::ivec2 col(100,100);
    const auto read=[&](){return p.ReadDeferredColumnAdmissionSource(world);};
    const auto current=[&](uint64_t upper){const auto s=read();Require(s.ColumnsUpper()==upper&&p.IsDeferredColumnAdmissionSourceCurrent(world,s),"actual prewrite deferred certificate");return s;};
    const auto empty=current(0);size_t refusals=0,attempts=0;
    DeferredAdmissionAllocationWitness::Start(world,p,1);
    {observation::Scope deny(0);for(int i=0;i<8;++i){try{p.DeferFarRelightColumn(col,-70,-41,true,"deferred-admission-refusal");}catch(const std::bad_alloc &){++refusals;}}attempts=observation::Snapshot().attempts;}
    DeferredAdmissionAllocationWitness::Stop();
    Require(refusals==8&&attempts==8&&DeferredAdmissionAllocationWitness::Good&&DeferredAdmissionAllocationWitness::Seen&&p.GetTerrainRelightQueueSizes().deferred_columns==0,"real refused node allocation has prior input certificate");
    current(1);Require(!p.IsDeferredColumnAdmissionSourceCurrent(world,empty),"actual refused admission invalidates old revision");
    const auto refused_queries=DeferredAdmissionAllocationWitness::Queries;
    DeferredAdmissionAllocationWitness::Start(world,p,1);p.DeferFarRelightColumn(col,-70,-41,true,"deferred-admission-retry");DeferredAdmissionAllocationWitness::Stop();
    Require(DeferredAdmissionAllocationWitness::Good&&DeferredAdmissionAllocationWitness::Seen&&p.GetTerrainRelightQueueSizes().deferred_columns==1,"exact accepted retry publishes before real allocation");
    current(1);for(int i=0;i<16;++i)p.DeferFarRelightColumn(col,-90,-30,true,"deferred-admission-merge");current(2);
    const auto info=p.GetTerrainColumnRelightQueueInfo(col*CHUNK_SIZE);Require(info.deferred_far&&info.min_world_y==-90&&info.max_world_y==-30,"actual repeated input merges original retained band");
    pass("D02",{{"refused_allocations",refusals},{"refused_preallocation_queries",refused_queries},{"successful_preallocation_queries",DeferredAdmissionAllocationWitness::Queries},{"repeated_merges",16},{"merge_upper",2},{"retained_columns",1},{"retained_band",{-90,-30}}});
    const auto stable=current(2);const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();size_t query_attempts;bool passive=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read();passive&=s.Same(stable)&&p.IsDeferredColumnAdmissionSourceCurrent(world,s)&&clock.use_count()==refs;}query_attempts=observation::Snapshot().attempts;}
    Require(passive&&!query_attempts,"eight passive cached deferred queries allocate0 and preserve owners");
    size_t rejects=0;const auto reject=[&](DeferredColumnAdmissionSource s){Require(!p.IsDeferredColumnAdmissionSourceCurrent(world,s),"altered deferred source rejected");++rejects;};
    auto bad=stable;bad.bound=false;reject(bad);bad=stable;++bad.upper;reject(bad);bad=stable;bad.upper=UINT64_MAX;Require(!bad.ColumnsUpper(),"missing numeric source is not zero");reject(bad);
    bad=stable;++bad.revision;reject(bad);bad=stable;++bad.frame;reject(bad);bad=stable;++bad.folder_revision;reject(bad);bad=stable;++bad.input_revision;reject(bad);bad=stable;bad.revision=UINT64_MAX;Require(!bad.ColumnsUpper(),"exhausted revision rejects");reject(bad);
    UWorld foreign(nullptr,nullptr);Require(!foreign.Persistence->IsDeferredColumnAdmissionSourceCurrent(foreign,stable),"actual foreign world rejected");
    DeferredColumnAdmissionState arithmetic;arithmetic.BeforeInput(0,UINT64_MAX-1);Require(arithmetic.ColumnsUpper()==UINT64_MAX-1,"checked finite predecessor boundary");arithmetic.BeforeInput(UINT64_MAX-1,1);Require(!arithmetic.ColumnsUpper(),"checked input sum rejects sentinel");arithmetic.BeforeInput(0,1);Require(!arithmetic.ColumnsUpper(),"unknown state stays unknown without actual clear");arithmetic.Cleared();Require(arithmetic.ColumnsUpper()==0,"actual state clear establishes empty");
    p.ClearDeferredFarRelightColumn(col,"deferred-admission-last-owner");current(0);Require(!p.IsDeferredColumnAdmissionSourceCurrent(world,stable),"actual erase invalidates old source");
    world.AdvanceStreamingFrameEpoch();Require(!p.IsDeferredColumnAdmissionSourceCurrent(world,empty),"actual frame advance expires old source");
    DeferredColumnAdmissionSource expired;{UWorld temporary(nullptr,nullptr);expired=temporary.Persistence->ReadDeferredColumnAdmissionSource(temporary);Require(expired.ColumnsUpper()==0,"actual empty temporary source");}
    Require(expired.clock.expired()&&!expired.ColumnsUpper(),"actual manager destruction expires source");
    pass("D03",{{"queries",8},{"query_allocations",query_attempts},{"packet_rejections",rejects},{"actual_erase_frame_foreign_expired",true},{"checked_overflow_unknown_and_clear",true}});
    UColumnFlowExecutor flow;
    const auto sweep=[&](size_t budget,bool limited){return world.Streaming->RetireUnownedColumnRecords(world,flow,{0,0,0},0,budget,limited);};
    const auto fill=[&](){p.ClearPendingRelights("deferred-admission-fill-reset");for(int i=0;i<80;++i)p.DeferFarRelightColumn({100+i,100},-70,-41,true,"deferred-admission-bulk");current(80);};
    fill();const auto zero=sweep(0,true);Require(!zero.deferred_history_completed&&!zero.deferred_post_sweep_upper&&zero.deferred_prewrite_upper==80&&p.GetTerrainRelightQueueSizes().deferred_columns==80,"zero budget does not invent completed history");
    const auto partial=sweep(4,false);Require(!partial.deferred_history_completed&&!partial.deferred_post_sweep_upper&&partial.deferred_prewrite_upper==80&&p.GetTerrainRelightQueueSizes().deferred_columns==76,"ordinary partial sweep uses predecessor certificate");
    const auto bounded=sweep(4,true);Require(bounded.deferred_history_completed&&bounded.deferred_post_sweep_upper&&*bounded.deferred_post_sweep_upper<=bounded.deferred_limit&&*bounded.deferred_post_sweep_upper<=80&&p.GetTerrainRelightQueueSizes().deferred_columns<=*bounded.deferred_post_sweep_upper,"successful bounded-history phase proves conditional post ceiling");
    fill();bool threw=false,returned=false;size_t throw_attempts;
    {observation::Scope deny(0);try{const auto ignored=sweep(4,true);(void)ignored;returned=true;}catch(const std::bad_alloc &){threw=true;}throw_attempts=observation::Snapshot().attempts;}
    Require(threw&&!returned&&throw_attempts&&p.GetTerrainRelightQueueSizes().deferred_columns==80&&read().ColumnsUpper()==80,"throwing sweep supplies no completed result and preserves admitted work");
    p.ClearPendingRelights("deferred-admission-finished");current(0);
    pass("D04",{{"initial_columns",80},{"zero_completed",zero.deferred_history_completed},{"partial_completed",partial.deferred_history_completed},{"partial_visited",partial.deferred_visited},{"bounded_completed",bounded.deferred_history_completed},{"bounded_policy_limit",bounded.deferred_limit},{"bounded_post_upper",*bounded.deferred_post_sweep_upper},{"bounded_visited",bounded.deferred_visited},{"throw_allocations",throw_attempts},{"throw_retained_columns",80},{"actual_clear_restores_empty",true}});
    Require(sizeof(UWorldPersistence)==1136&&sizeof(DeferredColumnAdmissionState)==16&&sizeof(UWorld)==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&sizeof(UChunkManager)==(1064+64)&&sizeof(ColumnRecord)==240,"measured fixed state16 plus subsequent marker state16 and original record/world sizes and relocated memo table");
    pass("D01",{{"persistence_before",1104},{"persistence_after",sizeof(UWorldPersistence)},{"new_persistent_bytes",16},{"subsequent_marker_state_bytes",16},{"state_bytes",sizeof(DeferredColumnAdmissionState)},{"source_bytes",sizeof(DeferredColumnAdmissionSource)},{"retirement_result_bytes",sizeof(UWorldStreaming::RecordRetirementResult)},{"new_heap_owners",0},{"new_record_fields",0}});
    out["status"]="PASS_K03_DEFERRED_PREWRITE_AND_CONDITIONAL_POST_SWEEP_ONLY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
