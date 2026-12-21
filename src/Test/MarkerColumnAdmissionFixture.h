#pragma once
#include "Test/WorldStorageLayout.h"
#include "Test/DeferredColumnAdmissionFixture.h"

namespace cutum
{
struct MarkerAdmissionAllocationWitness
{
  inline static UWorld *World{};
  inline static UWorldPersistence *Persistence{};
  inline static size_t Queries{};
  inline static bool Good{},Seen{};
  static void Observe(size_t) noexcept
  {
    Seen=true;
    for(int i=0;i<8;++i)
    {
      const auto s=Persistence->ReadMarkerColumnAdmissionSource(*World);
      Good&=s.ColumnsUpper()==1&&s.MarkerEntriesUpper()==4&&Persistence->IsMarkerColumnAdmissionSourceCurrent(*World,s);++Queries;
    }
  }
  static void Start(UWorld &world,UWorldPersistence &persistence)
  {World=&world;Persistence=&persistence;Queries=0;Good=true;Seen=false;observation::BeforeAttempt=&Observe;}
  static void Stop() noexcept {observation::BeforeAttempt=nullptr;World=nullptr;Persistence=nullptr;}
  ~MarkerAdmissionAllocationWitness(){Stop();}
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunMarkerAdmission(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K03_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  MarkerAdmissionAllocationWitness witness;
  try
  {
    UWorld world(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(world);auto &p=*world.Persistence;const glm::ivec2 col(100,100),key=col*CHUNK_SIZE;
    const auto read=[&](){return p.ReadMarkerColumnAdmissionSource(world);};
    const auto current=[&](uint64_t upper){const auto s=read();Require(s.ColumnsUpper()==upper&&s.MarkerEntriesUpper()==4*upper&&p.IsMarkerColumnAdmissionSourceCurrent(world,s),"actual shared-column marker admission source");return s;};
    const auto empty=current(0);size_t refusals=0,attempts;
    MarkerAdmissionAllocationWitness::Start(world,p);
    {observation::Scope deny(0);for(int i=0;i<8;++i){try{p.NoteVisibleFirstMeshRelight(key,-70,-41);}catch(const std::bad_alloc &){++refusals;}}attempts=observation::Snapshot().attempts;}
    MarkerAdmissionAllocationWitness::Stop();
    Require(refusals==8&&attempts==8&&MarkerAdmissionAllocationWitness::Good&&MarkerAdmissionAllocationWitness::Seen&&p.GetTerrainRelightQueueSizes().marker_columns==0,"real refused marker node retains prewrite certificate");
    current(1);const auto refused_queries=MarkerAdmissionAllocationWitness::Queries;
    MarkerAdmissionAllocationWitness::Start(world,p);p.NoteVisibleFirstMeshRelight(key,-70,-41);MarkerAdmissionAllocationWitness::Stop();
    Require(MarkerAdmissionAllocationWitness::Good&&MarkerAdmissionAllocationWitness::Seen,"actual marker retry observed before allocation");
    const auto successful_queries=MarkerAdmissionAllocationWitness::Queries;
    for(int i=0;i<16;++i)p.NoteVisibleFirstMeshRelight(key,-90,-30);current(1);
    const auto band=p.GetTerrainColumnRelightQueueInfo(key);Require(band.min_world_y==-90&&band.max_world_y==-30&&p.GetTerrainRelightQueueSizes().marker_columns==1,"same column/band does not multiply owner shell");
    Require(!p.IsMarkerColumnAdmissionSourceCurrent(world,empty),"real input invalidates prior source");
    pass("M02",{{"refused_allocations",refusals},{"refused_preallocation_queries",refused_queries},{"successful_preallocation_queries",successful_queries},{"merges",16},{"shared_column_upper",1},{"four_kind_entry_upper",4},{"retained_band",{-90,-30}}});
    const auto stable=current(1);const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool passive=true;size_t query_attempts;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read();passive&=s.Same(stable)&&p.IsMarkerColumnAdmissionSourceCurrent(world,s)&&clock.use_count()==refs;}query_attempts=observation::Snapshot().attempts;}
    Require(passive&&!query_attempts,"eight passive marker source queries allocate0");
    size_t rejects=0;const auto reject=[&](MarkerColumnAdmissionSource s){Require(!p.IsMarkerColumnAdmissionSourceCurrent(world,s),"altered marker packet rejected");++rejects;};
    auto bad=stable;bad.owner=nullptr;reject(bad);bad=stable;bad.marker_kinds=3;Require(!bad.MarkerEntriesUpper(),"missing marker kind is not zero");reject(bad);
    bad=stable;bad.context.bound=false;reject(bad);bad=stable;++bad.context.upper;reject(bad);bad=stable;bad.context.upper=(UINT64_MAX-1)/4+1;Require(!bad.MarkerEntriesUpper(),"checked marker product overflow");reject(bad);
    bad=stable;++bad.context.revision;reject(bad);bad=stable;++bad.context.input_revision;reject(bad);bad=stable;++bad.context.frame;reject(bad);bad=stable;++bad.context.folder_revision;reject(bad);bad=stable;bad.context.revision=UINT64_MAX;reject(bad);
    UWorld foreign(nullptr,nullptr);Require(!foreign.Persistence->IsMarkerColumnAdmissionSourceCurrent(foreign,stable),"actual foreign marker world rejected");
    world.AdvanceStreamingFrameEpoch();Require(!p.IsMarkerColumnAdmissionSourceCurrent(world,stable),"actual frame advance expires old source");current(1);
    p.RetireTerrainRelightMarkers(col);current(0);Require(!p.GetTerrainRelightQueueSizes().marker_columns,"actual last stale marker retires its shell");
    MarkerColumnAdmissionSource expired;{UWorld temporary(nullptr,nullptr);expired=temporary.Persistence->ReadMarkerColumnAdmissionSource(temporary);Require(expired.MarkerEntriesUpper()==0,"actual temporary marker source");}
    Require(expired.context.clock.expired()&&!expired.MarkerEntriesUpper(),"actual manager destruction expires marker owner");
    pass("M05",{{"queries",8},{"query_allocations",query_attempts},{"packet_rejections",rejects},{"actual_frame_foreign_expired_last_owner",true},{"restored_positive",true}});
    std::vector<glm::ivec2> protected_keys;
    for(int i=0;i<96;++i){const glm::ivec3 c(100+i,0,100);uint8_t outcome=0;Require(p.EnqueueVisibleRelight(c.x*CHUNK_SIZE,c.z*CHUNK_SIZE,-64,-49,c,0,{},&outcome)&&outcome==1,"actual full96 shared FIFO");protected_keys.push_back({c.x,c.z});}
    const glm::ivec3 target(-60,0,50);const glm::ivec2 target_key(target.x*CHUNK_SIZE,target.z*CHUNK_SIZE);uint8_t outcome=0;
    Require(p.EnqueueVisibleRelight(target_key.x,target_key.y,-64,-49,target,0,protected_keys,&outcome)&&outcome==9,"actual visible reserve");
    p.CancelTerrainColumnRelight(protected_keys[0]*CHUNK_SIZE);Require(TerrainReadAdmissionSourceProbe::PrioritizeMetadataRelight(world,target,0),"actual FIFO successor creates queued/draw-gate bands");
    p.EnqueueBoundaryDependencyRelight(world,target_key.x,target_key.y,-64,-49);p.NoteVisibleFirstMeshRelight(target_key,-64,-49);
    const auto all=p.ReadColumnMetadataOwnerSource(world,target);Require(all.owners==48&&all.marker_kinds==15&&p.GetTerrainRelightQueueSizes().marker_columns==96,"four actual kinds share one target node with overlapping real owners");current(96);
    p.RetireTerrainRelightMarkers({target.x,target.z});Require(p.ReadColumnMetadataOwnerSource(world,target).marker_kinds==15,"actual FIFO/visible owners retain all four markers");
    p.CancelTerrainColumnRelight(target_key);Require(!p.ReadColumnMetadataOwnerSource(world,target).marker_kinds,"actual last owner cancellation retires markers");
    p.ClearPendingRelights("marker-admission-transfer-finished");current(0);
    UTerrainRelightMarkers direct;const auto sentinel=direct.GetAllocationSnapshot().live_bytes;direct.SetBand({0,0},RelightBandKind::Queued,{-1,1});const auto node=direct.GetAllocationSnapshot().live_bytes-sentinel;
    direct.SetBand({0,0},RelightBandKind::DrawGate,{-2,2});direct.MergeBand({0,0},RelightBandKind::FirstMesh,{-3,3});direct.MarkBoundary({0,0});
    Require(direct.ColumnCount()==1&&direct.MarkerCount()==4&&direct.AdmittedColumnsUpper()==1,"one primitive node owns all four bits");
    direct.EraseBand({0,0},RelightBandKind::Queued);direct.EraseBand({0,0},RelightBandKind::DrawGate);direct.EraseBand({0,0},RelightBandKind::FirstMesh);Require(direct.ColumnCount()==1&&direct.MarkerCount()==1,"last boundary bit retains shared node");direct.EraseBoundary({0,0});Require(!direct.ColumnCount()&&direct.AdmittedColumnsUpper()==0,"last primitive bit retires source");
    pass("M03",{{"actual_marker_mask",15},{"actual_protecting_owner_bits",48},{"actual_shared_map_columns",96},{"primitive_four_bits_one_node",true},{"individual_last_bit_retirement",true},{"marker_sentinel_bytes",sentinel},{"marker_node_bytes",node}});
    UColumnFlowExecutor flow;const auto sweep=[&](size_t budget,bool limited){return world.Streaming->RetireUnownedColumnRecords(world,flow,{0,0,0},0,budget,limited);};
    const auto fill=[&](){p.ClearPendingRelights("marker-admission-fill-reset");for(int i=0;i<80;++i)p.NoteVisibleFirstMeshRelight({(100+i)*CHUNK_SIZE,100*CHUNK_SIZE},-70,-41);current(80);};
    fill();const auto zero=sweep(0,true);Require(!zero.marker_history_completed&&!zero.marker_post_sweep_upper&&zero.marker_prewrite_upper==80&&p.GetTerrainRelightQueueSizes().marker_columns==80,"zero budget does not invent marker post proof");
    const auto partial=sweep(4,false);Require(!partial.marker_history_completed&&!partial.marker_post_sweep_upper&&partial.marker_prewrite_upper==80&&p.GetTerrainRelightQueueSizes().marker_columns==76,"partial ordinary marker sweep retains predecessor proof");
    const auto bounded=sweep(4,true);Require(bounded.marker_history_completed&&bounded.marker_post_sweep_upper&&*bounded.marker_post_sweep_upper<=bounded.related_limit&&*bounded.marker_post_sweep_upper<80&&p.GetTerrainRelightQueueSizes().marker_columns<=*bounded.marker_post_sweep_upper,"successful bounded-history marker phase proves post limit");
    fill();bool threw=false,returned=false;size_t throw_attempts;
    {observation::Scope deny(0);try{const auto ignored=sweep(4,true);(void)ignored;returned=true;}catch(const std::bad_alloc &){threw=true;}throw_attempts=observation::Snapshot().attempts;}
    Require(threw&&!returned&&throw_attempts&&p.GetTerrainRelightQueueSizes().marker_columns==80&&read().ColumnsUpper()==80,"throwing marker sweep preserves admitted work and supplies no completed result");
    p.ClearPendingRelights("marker-admission-finished");current(0);
    pass("M04",{{"initial_columns",80},{"zero_completed",zero.marker_history_completed},{"partial_completed",partial.marker_history_completed},{"partial_visited",partial.marker_visited},{"bounded_completed",bounded.marker_history_completed},{"bounded_policy_limit",bounded.related_limit},{"bounded_post_upper",*bounded.marker_post_sweep_upper},{"bounded_visited",bounded.marker_visited},{"throw_allocations",throw_attempts},{"throw_retained_columns",80},{"actual_clear_restores_empty",true}});
    Require(sizeof(UTerrainRelightMarkers)==112&&sizeof(UWorldPersistence)==test::world_layout::Persistence&&sizeof(ColumnCountAdmissionState)==16&&sizeof(UWorld)==test::world_layout::World&&sizeof(ColumnRecord)==240,"exact Release marker, persistence, world and column storage layouts");
    pass("M01",{{"marker_owner_before",96},{"marker_owner_after",sizeof(UTerrainRelightMarkers)},{"persistence_before",1120},{"persistence_after",sizeof(UWorldPersistence)},{"new_persistent_bytes",16},{"state_bytes",sizeof(ColumnCountAdmissionState)},{"source_bytes",sizeof(MarkerColumnAdmissionSource)},{"retirement_result_bytes",sizeof(UWorldStreaming::RecordRetirementResult)},{"new_heap_owners",0},{"new_record_fields",0}});
    out["status"]="PASS_K03_FOUR_KIND_MARKER_PREWRITE_AND_POST_SWEEP_ONLY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
