#pragma once
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"
#include "Test/TerrainCreationSourceFixture.h"
#include "Test/TerrainReadAdmissionSourceFixture.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Lighting/AsyncRelightBuilder.h"

namespace cutum
{
struct RetentionRelightWorkerGate
{
  TerrainReadAdmissionSourceProbe::Gate &gate;
  size_t workers{};
  void Pool(const char *,const UJobThreadPool &pool,size_t)
  {
    auto &actual=const_cast<UJobThreadPool &>(pool);
    for(size_t i=0;i<actual.GetWorkerCount();++i)
      actual.Enqueue([&g=gate]{g.Run();});
    workers+=actual.GetWorkerCount();
  }
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRetention(const std::filesystem::path &report)
{
  Json out={{"schema","column-retention-owner-m01.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"M01_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 focus(0);constexpr int radius=0;
    const auto source=[&](UWorld &w,glm::ivec2 col){return w.Streaming->ReadColumnRetentionOwnerSource(w,col,focus,radius);};
    const auto current=[&](UWorld &w,glm::ivec2 col,unsigned owners){const auto s=source(w,col);
      Require(s.Known()&&s.covered==31&&s.owners==owners&&s.MustRetain()==bool(owners)&&
        w.Streaming->IsColumnRetentionOwnerSourceCurrent(w,col,focus,radius,s)&&
        w.Streaming->HasColumnWorkRetentionOwner(w,col,focus,radius)==bool(owners),"actual shared coarse owner source");return s;};
    UColumnFlowExecutor flow;
    const auto sweep=[&](UWorld &w){return w.Streaming->RetireUnownedColumnRecords(w,flow,focus,radius,32);};
    const auto birth=[&](UWorld &w,glm::ivec2 col){w.SetColumnEmergeState({col.x,0,col.y},ColumnEmergeState::VoxelsReady);
      Require(w.GetColumnRecords().Find(col)!=nullptr,"actual emerge writer creates real record");};
    const auto queries=[&](UWorld &w,glm::ivec2 col){const auto before=source(w,col);
      const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
      bool okay=before.Known();size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=source(w,col);
        okay&=s.Same(before)&&w.Streaming->IsColumnRetentionOwnerSourceCurrent(w,col,focus,radius,s)&&clock.use_count()==refs;}
        attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight passive coarse queries allocate0 and preserve strong owners");return attempts;};

    UWorld world(nullptr,nullptr);const glm::ivec2 col(-10,20);const glm::ivec3 edit(col.x*CHUNK_SIZE+1,1,col.y*CHUNK_SIZE+1);
    world.BlockWorld.SetBlock(edit,8);birth(world,col);const auto retained=sweep(world);const auto initial=source(world,col);
    const std::array<bool,3> boundary{world.BlockWorld.GetBlock(edit)==8&&world.GetColumnRecords().Find(col)!=nullptr,
      world.Streaming->HasColumnWorkRetentionOwner(world,col,focus,radius)&&retained.retired==0,
      initial.Known()&&initial.covered==31&&initial.owners==2&&world.Streaming->IsColumnRetentionOwnerSourceCurrent(world,col,focus,radius,initial)};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[0];out["boundary_covered"]=initial.covered;
    Require(boundary==std::array<bool,3>{true,true,true},"actual resident retention guard boundary");
    pass("G1",{{"actual_record_survived",true},{"actual_block",8},{"owners",initial.owners},{"covered",initial.covered}});

    UWorld empty(nullptr,nullptr);size_t interest_cases=0;
    const auto interest=[&](glm::ivec2 key,glm::ivec3 center,int r,bool expected){
      const auto s=empty.Streaming->ReadColumnRetentionOwnerSource(empty,key,center,r);
      Require(s.Known()&&s.owners==unsigned(expected)&&
        empty.Streaming->HasColumnWorkRetentionOwner(empty,key,center,r)==expected&&
        empty.Streaming->IsColumnRetentionOwnerSourceCurrent(empty,key,center,r,s),"actual signed interest predicate");++interest_cases;};
    interest({0,0},{0,99,0},0,true);interest({1,0},{0,0,0},0,false);
    interest({-5,7},{-3,0,5},2,true);interest({-6,7},{-3,0,5},2,false);
    interest({0,0},{0,0,0},-9,true);interest({0,1},{0,0,0},-9,false);
    const int low=(std::numeric_limits<int>::min)(),high=(std::numeric_limits<int>::max)();
    interest({low,high},{low,0,high},0,true);interest({high,low},{low,0,high},high,false);
    interest({-1,high},{low,0,high},high,true);interest({0,high},{low,0,high},high,false);
    pass("G2",{{"signed_interest_cases",interest_cases},{"negative_radius_clamped",true},{"int_endpoints",true}});

    const auto active_queries=queries(world,col);world.BlockWorld.GetChunkManager().RemoveChunk(UChunkManager::WorldToChunk(edit));
    Require(!world.Streaming->IsColumnRetentionOwnerSourceCurrent(world,col,focus,radius,initial),"actual terrain removal invalidates source");
    current(world,col,0);Require(sweep(world).retired==1&&!world.GetColumnRecords().Find(col),"actual last geometry retirement permits real record sweep");
    UBlockRegistry air_registry(nullptr);const glm::ivec3 air_coord(-11,-3,21);const glm::ivec2 air_col(air_coord.x,air_coord.z);
    const auto air=TerrainCreationSourceProbe::Air(air_registry,air_coord);auto &manager=world.BlockWorld.GetChunkManager();
    Require(manager.InstallLoadedAirSlice(air,{{air_col.x,0,air_col.y},7},7,false),"actual codec AIR install");birth(world,air_col);
    current(world,air_col,2);Require(sweep(world).retired==0&&world.GetColumnRecords().Find(air_col)&&manager.HasLoadedAirSlice(air_coord),"real AIR protects record without geometry");
    manager.RemoveChunk(air_coord);current(world,air_col,0);Require(sweep(world).retired==1&&!world.GetColumnRecords().Find(air_col),"actual last AIR removal permits record retirement");
    pass("G3",{{"geometry_and_codec_air",2},{"last_owner_real_retirement",true},{"active_query_requests",active_queries}});

    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual generation content");
    {
      UWorld generation(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(generation,root/"generation");
      auto *scheduler=generation.Streaming->GetChunkScheduler();Require(scheduler!=nullptr,"actual world-owned generation scheduler");
      const glm::ivec2 key(-30,40);birth(generation,key);
      Require(scheduler->RequestLoad({key.x,0,key.y},20,generation.GetProceduralSettings()),"real requested generation state");
      current(generation,key,4);const auto requested_queries=queries(generation,key);
      Require(sweep(generation).retired==0&&generation.GetColumnRecords().Find(key),"actual pending generation protects empty record");
      scheduler->CancelAllPending(std::chrono::milliseconds(0));current(generation,key,0);
      Require(sweep(generation).retired==1&&!generation.GetColumnRecords().Find(key),"actual generation cancellation permits record retirement");
      pass("G4",{{"real_requested_state",true},{"real_cancel_and_retirement",true},{"query_requests",requested_queries}});
    }
    {
      UWorld relight(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(relight,root/"relight");relight.EnsureAsyncRelightBuilder();
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};
      RetentionRelightWorkerGate parked{gate};relight.AsyncRelight->InspectJobPools(parked);
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      while(gate.entered.load()!=parked.workers&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
      Require(parked.workers&&gate.entered.load()==parked.workers,"actual relight workers parked within bounded deadline");
      const glm::ivec2 key(-31,41);const glm::ivec3 block(key.x*CHUNK_SIZE+1,-63,key.y*CHUNK_SIZE+1);
      relight.BlockWorld.SetBlock(block,8);birth(relight,key);
      Require(relight.EnqueueAsyncTerrainColumnRelight(block.x,block.z,-64,-49,true,true,true,false,"m01-real-owner"),"actual relight request accepted");
      Require(relight.IsAsyncRelightColumnInFlight(key),"actual registered relight job owns column");current(relight,key,2|8);
      relight.BlockWorld.GetChunkManager().RemoveChunk(UChunkManager::WorldToChunk(block));current(relight,key,8);
      const auto relight_queries=queries(relight,key);Require(sweep(relight).retired==0&&relight.GetColumnRecords().Find(key),"accepted real relight protects record after terrain removal");
      relight.AsyncRelight->CancelPending();relight.ReleaseInactiveAsyncRelightColumn(key);current(relight,key,0);
      gate.release.store(true);Require(relight.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),"cancelled relight workers retire");
      Require(sweep(relight).retired==1&&!relight.GetColumnRecords().Find(key),"actual last coarse relight owner removal permits record retirement");
      pass("G5",{{"actual_accepted_job",true},{"parked_real_workers",parked.workers},{"terrain_removed_while_owned",true},
        {"cancel_and_last_owner_retirement",true},{"query_requests",relight_queries},{"no_injected_job_ids",true}});
    }
    {
      UWorld io_world(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(io_world,root/"io");
      const glm::ivec3 ground(-32,0,42);const glm::ivec2 key(ground.x,ground.z);TerrainReadAdmissionSourceProbe::BadFrame(io_world,ground);birth(io_world,key);
      auto &p=*io_world.Persistence;auto &io=TerrainReadAdmissionSourceProbe::ActualIo(io_world);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      Require(p.RequestAsyncTerrainColumnLoad(io_world,ground,91001)==TerrainColumnRead::Pending,"actual owned cold read plan accepted");
      current(io_world,key,16);const auto io_queries=queries(io_world,key);
      Require(!io_world.BlockWorld.GetChunkManager().HasResidentTerrainColumn(ground)&&sweep(io_world).retired==0&&io_world.GetColumnRecords().Find(key),"actual IO protects otherwise empty record");
      p.CancelAsyncTerrainColumnLoad(io_world,ground);gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(5)),"actual cancelled IO workers retire");
      io.NoteLoadCancellation();io.DiscardCancelledLoads();Require(io.GetOutstandingLoadCount()==0,"actual cancellation ACK retires physical read");current(io_world,key,0);
      Require(sweep(io_world).retired==1&&!io_world.GetColumnRecords().Find(key),"actual last IO plan retirement permits record sweep");
      pass("G6",{{"actual_cold_read_plan",true},{"actual_cancel_ack",true},{"last_owner_real_retirement",true},{"query_requests",io_queries},{"old_world_enumeration",false}});
    }

    const auto empty_queries=queries(empty,{50,-50});auto old=current(empty,{50,-50},0);size_t rejected=0;
    const auto reject=[&](ColumnRetentionOwnerSource forged){Require(!empty.Streaming->IsColumnRetentionOwnerSourceCurrent(empty,{50,-50},focus,radius,forged),"forged coarse source rejects");++rejected;};
    auto forged=old;forged.world=&world;reject(forged);forged=old;forged.manager=&world;reject(forged);
    forged=old;forged.streaming=&world;reject(forged);forged=old;forged.persistence=&world;reject(forged);
    forged=old;++forged.column.x;reject(forged);forged=old;++forged.focus.y;reject(forged);forged=old;++forged.radius;reject(forged);
    forged=old;++forged.input_revision;reject(forged);forged=old;++forged.frame;reject(forged);forged=old;++forged.streaming_revision;reject(forged);
    forged=old;forged.covered&=~2u;Require(!forged.Known()&&forged.MustRetain(),"missing row conservatively retains");reject(forged);
    forged=old;forged.owners=32;reject(forged);forged=old;forged.owned_service=false;reject(forged);
    Require(!world.Streaming->IsColumnRetentionOwnerSourceCurrent(world,{50,-50},focus,radius,old),"actual foreign world rejects");
    empty.AdvanceStreamingFrameEpoch();Require(!empty.Streaming->IsColumnRetentionOwnerSourceCurrent(empty,{50,-50},focus,radius,old),"actual next frame rejects old source");
    const auto saved_frame=empty.StreamingFrameEpoch;empty.StreamingFrameEpoch=UINT64_MAX;
    Require(!source(empty,{50,-50}).Known()&&source(empty,{50,-50}).MustRetain(),"exhausted frame cannot qualify");empty.StreamingFrameEpoch=saved_frame;
    const auto saved_revision=empty.Streaming->TerrainLifecycleRevision;empty.Streaming->TerrainLifecycleRevision=UINT64_MAX;
    Require(!source(empty,{50,-50}).Known(),"exhausted streaming revision cannot qualify");empty.Streaming->TerrainLifecycleRevision=saved_revision;
    UWorldStreaming rogue;Require(!rogue.ReadColumnRetentionOwnerSource(empty,{50,-50},focus,radius).Known(),"actual lookalike service is not owned world service");
    ColumnRetentionOwnerSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);expired=source(*replaced,{50,-50});const auto *address=&*replaced;
    replaced.reset();Require(expired.clock.expired()&&!expired.Known()&&expired.MustRetain(),"actual destruction expires borrowed source");
    replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&!replaced->Streaming->IsColumnRetentionOwnerSourceCurrent(*replaced,{50,-50},focus,radius,expired),"actual same-address replacement rejects old source");replaced.reset();
    UColumnRecordStore records;const auto base=records.GetAllocationSnapshot().live_bytes;records.GetOrCreate({9,9});
    const auto node=records.GetAllocationSnapshot().live_bytes-base;Require(base==304&&node==304,"original record sentinel and per-node304-byte model unchanged");
    pass("G7",{{"queries_per_state",8},{"empty_query_requests",empty_queries},{"forged_controls",rejected},{"actual_frame_foreign_expired_replacement",true},
      {"record_sentinel_bytes",base},{"record_node_bytes",node},{"record_payload_bytes",sizeof(ColumnRecord)},{"new_per_record_fields",0}});
    out["status"]="PASS_FOCUSED_M01_REQUIRES_AFFECTED_CONTROL_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
