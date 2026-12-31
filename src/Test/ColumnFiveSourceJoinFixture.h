#pragma once
#include "Test/WorldStorageLayout.h"
#include "Test/TerrainUnionProtocolFixture.h"
#include "Test/ColumnRelightProducerBoundFixture.h"
#include "World/Streaming/ColumnFlowExecutor.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunFiveSourceJoin(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C08_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  TerrainPublicEditContext context;RetrySampleFixtureViews::SlotRestore restore;
  try
  {
    context.Init();UPipelineAdmission::Get().SetWorkSlotCap(8);
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual five-source content");
    const auto root=std::filesystem::path(report.string()+".data");UWorld world(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,root);
    auto settings=world.GetProceduralSettings();settings.AsyncChunkIo=true;settings.AsyncRelight=true;settings.RelightThreadCount=1;world.SetProceduralSettings(settings);world.InitStreamerCallbacks();
    glm::ivec3 focus=UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());focus.y=0;const int radius=world.Streaming->GetColumnWorkRetentionRadius(world,focus);
    world.Streaming->GetStreamer()->SetRequiredDataDomain(focus,0,false);
    const auto read=[&](glm::ivec2 key){return world.Streaming->ReadColumnCoarseProducerBound(world,key,focus,radius);};
    const auto current=[&](glm::ivec2 key){const auto s=read(key);Require(s.ColumnsUpper()&&world.Streaming->IsColumnCoarseProducerBoundCurrent(world,key,focus,radius,s),"actual same-context five-source bound");return s;};
    const glm::ivec2 interest(focus.x,focus.z),generation(-30,40),second(-29,39),light(-31,41),disk(-32,42);
    const auto idle=current(interest);const auto independent=[&](const ColumnCoarseProducerBound &s){
      std::array<uint64_t,5> parts{*s.guard.InterestColumnsUpper(),*s.terrain.ColumnsUpper(),s.terrain.handoff.generation_enabled?*s.terrain.handoff.generation.PendingColumnsUpper():0,*s.relight.ColumnsUpper(),*s.terrain.handoff.io.CoarseGuardColumnsUpper()};uint64_t sum=0;for(auto n:parts){Require(n<UINT64_MAX-sum,"independent checked source sum");sum+=n;}Require(s.Components()==parts&&s.ColumnsUpper()==sum,"production join equals five actual accepted producer values");return Json{{"parts_I_T_G_R_IO",parts},{"upper",sum}};};
    Require(idle.guard.InterestColumnsUpper()==ColumnInterestDomain::Read(focus,radius).ColumnsUpper()&&idle.terrain.handoff.generation.PendingColumnsUpper()==2048&&idle.terrain.handoff.io.CoarseGuardColumnsUpper()==544,"real future producer caps independent of idle observed counts");
    pass("F01",independent(idle));
    const auto terrain_cell=glm::ivec3(interest.x*CHUNK_SIZE+1,1,interest.y*CHUNK_SIZE+1),light_cell=glm::ivec3(light.x*CHUNK_SIZE+1,1,light.y*CHUNK_SIZE+1);
    Require(world.AddObject("stone",BlockCenter(terrain_cell))&&world.AddObject("stone",BlockCenter(light_cell)),"actual admitted terrain sources");
    auto *scheduler=world.Streaming->GetChunkScheduler();scheduler->SetMetadataCapacity(2);
    Require(scheduler->RequestLoad({generation.x,0,generation.y},20,world.GetProceduralSettings())&&scheduler->RequestLoad({second.x,0,second.y},20,world.GetProceduralSettings()),"actual two pending generation guards");
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});world.LightingPipeline=std::make_unique<UFullLightingPipeline>();world.GetLightingPipeline();world.EnsureAsyncRelightBuilder();
    TerrainReadAdmissionSourceProbe::Gate relight_gate,io_gate;TerrainReadAdmissionSourceProbe::Resume resume_relight{relight_gate},resume_io{io_gate};
    RetentionRelightWorkerGate parked{relight_gate};world.AsyncRelight->InspectJobPools(parked);const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(relight_gate.entered.load()!=parked.workers&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));Require(parked.workers&&relight_gate.entered.load()==parked.workers,"actual relight workers parked");
    Require(world.EnqueueAsyncTerrainColumnRelight(light_cell.x,light_cell.z,0,15,true,true,true,false,"five-source-join"),"actual accepted registered relight input");
    CooperativeTerrainHandoffSourceProbe::Disk(world,{disk.x,0,disk.y});auto &io=TerrainReadAdmissionSourceProbe::ActualIo(world);TerrainReadAdmissionSourceProbe::Park(io,io_gate);
    Require(world.Persistence->RequestAsyncTerrainColumnLoad(world,{disk.x,0,disk.y},91001)==TerrainColumnRead::Pending,"actual parked IO input");
    unsigned seen=0;Json guards=Json::array();
    for(auto key:{interest,generation,second,light,disk})
    {
      const auto s=current(key);seen|=s.guard.owners;Require(s.guard.owners&&world.Streaming->HasColumnWorkRetentionOwner(world,key,focus,radius),"actual common guard agrees with real numeric context");
      world.SetColumnEmergeState({key.x,0,key.y},ColumnEmergeState::VoxelsReady);Require(world.GetColumnRecords().Find(key),"actual record writer");guards.push_back({{"column",{key.x,key.y}},{"owners",s.guard.owners},{"bound",independent(s)}});
    }
    Require(seen==31,"all five actual guard families witnessed");UColumnFlowExecutor flow;const auto retired=world.Streaming->RetireUnownedColumnRecords(world,flow,focus,radius,32);
    Require(retired.retired==0,"real retirement preserves every actually protected record");for(auto key:{interest,generation,second,light,disk})Require(world.GetColumnRecords().Find(key),"protected actual records retained");
    pass("F02",{{"actual_guard_mask",seen},{"guards",guards},{"real_retirement_count",retired.retired}});
    const auto active=current(light);const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();size_t attempts;bool passive=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read(light);passive&=s.ColumnsUpper()==active.ColumnsUpper()&&world.Streaming->IsColumnCoarseProducerBoundCurrent(world,light,focus,radius,s)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
    Require(passive&&!attempts&&world.BlockWorld.GetBlock(light_cell)==8,"eight composite queries allocate0 and preserve source/data");
    pass("F03",{{"queries",8},{"query_allocations",attempts},{"owners_and_data_preserved",true}});
    scheduler->SetMetadataCapacity(1);Require(!read(generation).ColumnsUpper()&&scheduler->IsPending({generation.x,0,generation.y})&&scheduler->IsPending({second.x,0,second.y}),"actual cap decrease rejects full join without dropping pending guards");scheduler->SetMetadataCapacity(2);current(generation);
    const auto completed=world.AsyncRelight->GetCompletedCapacity();world.AsyncRelight->SetCompletedCapacity(0);
    Require(!read(light).ColumnsUpper()&&world.IsAsyncRelightColumnInFlight(light),"actual lossless mode refuses full numeric join and preserves job");world.AsyncRelight->SetCompletedCapacity(completed);current(light);
    pass("F04",{{"generation_cap_decrease_preserved_work",true},{"relight_lossless_preserved_work",true},{"actual_positive_restore",true}});
    const auto before=current(light);size_t rejects=0;const auto reject=[&](const ColumnCoarseProducerBound &s){Require(!world.Streaming->IsColumnCoarseProducerBoundCurrent(world,light,focus,radius,s),"forged/mixed source rejected");++rejects;};
    auto bad=before;bad.covered&=~1u;Require(!bad.ColumnsUpper(),"missing source is not zero");reject(bad);
    bad=before;bad.bound=false;reject(bad);bad=before;++bad.guard.frame;Require(!bad.ColumnsUpper(),"mixed frames reject");reject(bad);
    bad=before;++bad.relight.input_revision;Require(!bad.ColumnsUpper(),"mixed manager revisions reject");reject(bad);
    bad=before;++bad.terrain.handoff.streaming_revision;Require(!bad.ColumnsUpper(),"mixed streaming revision rejects");reject(bad);
    bad=before;bad.relight.world=nullptr;Require(!bad.ColumnsUpper(),"missing world source rejects");reject(bad);
    bad=before;++bad.guard.column.x;reject(bad);bad=before;++bad.guard.focus.x;reject(bad);bad=before;++bad.guard.radius;reject(bad);
    bad=before;++bad.terrain.retained.upper;reject(bad);bad=before;bad.terrain.handoff.generation.state_capacity=SIZE_MAX;Require(!bad.ColumnsUpper(),"checked whole sum rejects numeric sentinel");reject(bad);
    bad=before;bad.terrain.handoff.io.reads.plan_limit=SIZE_MAX;bad.terrain.handoff.io.reads.owner_limit=SIZE_MAX;Require(!bad.ColumnsUpper(),"IO component overflow rejects");reject(bad);
    UWorld foreign(nullptr,nullptr);Require(!foreign.Streaming->IsColumnCoarseProducerBoundCurrent(foreign,light,focus,radius,before)&&!foreign.Streaming->ReadColumnCoarseProducerBound(world,light,focus,radius).ColumnsUpper(),"foreign actual world/service refuses");
    Require(!world.Streaming->IsColumnCoarseProducerBoundCurrent(world,light,focus+glm::ivec3(1,0,0),radius,before)&&!world.Streaming->IsColumnCoarseProducerBoundCurrent(world,light,focus,radius+1,before),"actual different caller context refuses");
    pass("F05",{{"packet_rejections",rejects},{"mixed_sources_rejected",true},{"foreign_context_rejected",true},{"overflow_rejected",true}});
    world.AdvanceStreamingFrameEpoch();Require(!world.Streaming->IsColumnCoarseProducerBoundCurrent(world,light,focus,radius,before),"actual frame advance expires old source");current(light);
    const auto pre_cancel=current(generation);scheduler->CancelAllPending(std::chrono::milliseconds(0));Require(!world.Streaming->IsColumnCoarseProducerBoundCurrent(world,generation,focus,radius,pre_cancel),"actual generation cancel rejects old snapshot");
    world.AsyncRelight->CancelPending();world.ReleaseInactiveAsyncRelightColumn(light);relight_gate.release.store(true);Require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),"actual relight cancellation completes");
    world.Persistence->CancelAsyncTerrainColumnLoad(world,{disk.x,0,disk.y});io_gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(5)),"actual IO cancellation completes");io.NoteLoadCancellation();io.DiscardCancelledLoads();
    current(interest);Require(!scheduler->IsPending({generation.x,0,generation.y})&&!world.IsAsyncRelightColumnInFlight(light)&&!world.Persistence->HasTerrainColumnIoOwner({disk.x,0,disk.y}),"actual guard release/cancel ACK completes");
    ColumnCoarseProducerBound expired;{UWorld temporary(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(temporary,root/"temporary");temporary.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);expired=temporary.Streaming->ReadColumnCoarseProducerBound(temporary,{0,0},{0,0,0},0);Require(expired.ColumnsUpper().has_value(),"actual temporary join");}
    Require(expired.guard.clock.expired()&&!expired.ColumnsUpper(),"real manager destruction expires borrowed join");
    const auto layout=ReadTerrainCreatorSourceLayout();Require(layout["manager_bytes"]==(1064+64)&&layout["world_bytes"]==test::world_layout::World&&layout["record_payload_bytes"]==240&&sizeof(Session)==test::world_layout::CooperativeSession,"exact Release world, record and session layouts");
    pass("F06",{{"actual_frame_cancel_ack",true},{"actual_expired_manager",true},{"source_bytes",sizeof(ColumnCoarseProducerBound)},{"new_owned_fields",0},{"new_heap_owners",0},{"base_layout",layout}});
    out["status"]="PASS_SAME_CONTEXT_FIVE_SOURCE_COARSE_BOUND_T07";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
