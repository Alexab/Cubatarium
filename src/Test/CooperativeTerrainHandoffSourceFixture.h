#pragma once
#include "Test/CooperativeTerrainWorkerSourceFixture.h"
#include "World/Streaming/WorldStreaming.h"

namespace cutum
{
struct CooperativeTerrainHandoffSourceProbe
{
  using Json=nlohmann::json;
  using Rect=TerrainColumnRectangle;
  static void Require(bool okay,const char *why){if(!okay)throw std::runtime_error(why);}
  static CooperativeTerrainHandoffSource View(UWorld &world)
  {
    auto &streaming=*world.Streaming;const auto s=streaming.ReadCooperativeTerrainHandoffSource(world);
    if(!s.ColumnsUpper()||!streaming.IsCooperativeTerrainHandoffSourceCurrent(world,s))
      throw std::runtime_error("actual handoff source "+Json{{"complete",s.Complete()},{"covered",s.covered},{"callbacks",s.callbacks_known},
        {"ingress",s.ingress.Complete()},{"admission",s.admission.supported},{"io",s.io.Complete()},{"cooperative",s.cooperative},
        {"input",s.input.Complete()},{"direct",s.direct.Complete()},{"worker",s.worker.Complete()},
        {"generation",!s.generation_enabled||s.generation.OutputSourcesComplete()}}.dump());
    return s;
  }
  static void Ready(UWorld &world)
  {if(world.Persistence->ReadTerrainIoInstallSource(world).reads.io_enabled)TerrainIoInstallSourceProbe::Wait(world);}
  static void ReadyGeneration(UChunkLoadScheduler &scheduler)
  {
    struct Idle {
      bool idle{true};
      void Pool(const char *,const UJobThreadPool &pool,size_t)
      {const auto s=pool.GetSnapshot();idle&=!s.pending&&!s.active;}
    };
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    for(;;){Idle state;scheduler.InspectJobPools(state);if(state.idle)return;
      Require(std::chrono::steady_clock::now()<end,"actual retained-ready generation pool finite completion");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  }
  static void Configure(UWorld &world,const std::filesystem::path &root)
  {
    CooperativeTerrainInputSourceProbe::Configure(world);Require(std::filesystem::create_directories(root),"fresh handoff fixture folder");
    world.SetWorldFolderPath(root.string());world.InitStreamerCallbacks();world.AllowProceduralFill=true;Ready(world);
  }
  static void Disk(UWorld &world,glm::ivec3 coord)
  {
    UChunk frame(coord);frame.SetBlockLocal({1,1,1},8);
    Require(world.GetChunkStorage().SaveChunk(coord,frame,world.GetWorldFolderPath(),*world.BlockRegistry),"actual owned handoff disk frame");
  }
  static Json Run(const std::filesystem::path &report)
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual handoff fixture content");
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    UWorld world(nullptr,nullptr);Configure(world,root/"main");auto &streamer=*world.Streaming->GetStreamer();
    const glm::ivec3 edit(-2000,15,2000);world.BlockWorld.SetBlock(edit,8);
    streamer.SetRequiredDataDomain({-20,0,30},0,true);
    const auto initial=streamer.GetTerrainIngressSource();
    const std::array<bool,3> boundary{streamer.TerrainIngress.State.predecessor_columns==1,
      world.BlockWorld.GetBlock(edit)==8&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==1,
      initial.ColumnsUpper()==1&&streamer.IsTerrainIngressSourceCurrent(initial)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-handoff-k05.v1"},{"status","FAIL"},
      {"exception","actual pretransition terrain predecessor source boundary"},{"boundary_checks",boundary},{"boundary_data_preserved",boundary[1]},{"N12_complete",false}};
    streamer.SetRequiredDataDomain({-20,0,30},0,true);Require(streamer.GetTerrainIngressSource().Same(initial),"unchanged real required lease does not recapture live N0");

    // Real default disk consumer uses its entry reserve above the threshold.
    streamer.SetKeepPrefetchMargin(0);streamer.SetRenderDistance(1);const auto limit=streamer.GetTerrainColumnAdmissionLimit();
    Require(limit==50,"actual small entry admission threshold");
    for(size_t i=1;i<limit;++i)world.BlockWorld.GetChunkManager().EnsureChunk({100+static_cast<int>(i),0,100});
    const glm::ivec3 disk(-20,0,30);Disk(world,disk);streamer.SetRequiredDataDomain(disk,0,false);streamer.SetRequiredDataDomain(disk,0,true);
    Require(streamer.GetTerrainIngressSource().predecessor_columns==limit,"real changed lease captures old full resident input before disk write");
    UFrameDeadline::Get().BeginFrame(0);streamer.EnsureDataColumns({disk},1);
    Require(world.BlockWorld.GetBlock(disk*CHUNK_SIZE+glm::ivec3(1))==8&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==limit+1&&
      streamer.GetTerrainIngressSource().ColumnsUpper()==limit+1,"actual default entry disk writer declares before exceeding ordinary threshold");
    const auto entry_disk=View(world);Require(*entry_disk.ColumnsUpper()>=limit+1,"complete supported default handoff includes entry disk output");

    // Keep the genuine world-owned session across the real handoff method.
    world.BeginCooperativeCreate("unused-handoff-create",false);auto &op=*world.CoopSession;
    op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    op.AdvanceParallelGeneration(world,4);CooperativeTerrainWorkerSourceProbe::Wait(op);
    auto escaped=op.ParallelGen->Completed.DrainAll();Require(escaped.size()==8,"actual cooperative returned families for handoff");
    const auto startup=View(world);Require(startup.blocks_streaming&&startup.input.predecessor_columns==limit+1&&startup.direct.ColumnsUpper()==49&&startup.worker.outputs.leased==8,"startup join includes actual predecessor direct and all escaped outputs");
    op.BeginPrepareEnter();const auto handoff=View(world);
    Require(!handoff.blocks_streaming&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,startup)&&world.BlockWorld.GetBlock(edit)==8,"real cooperative handoff preserves source data and rejects old phase packet");
    const auto before_retarget=streamer.GetTerrainIngressSource();streamer.SetRequiredDataDomain({-71,0,91},2,true);
    const auto retarget=View(world);Require(retarget.worker.outputs.leased==8&&!streamer.IsTerrainIngressSourceCurrent(before_retarget)&&retarget.ingress.predecessor_columns==world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"required center retarget snapshots predecessor and retains all old escaped families");
    world.SetSpawnPoint({501.f,3.f,-701.f});op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,1);
    Require(!op.Gen.GenChunkScheduleIndex&&View(world).worker.outputs.leased==8,"real generation focus retarget cannot retire old physical outputs");
    escaped.front().buffer.Clear();escaped.front().cooperativeSourceLease.reset();op.AdvanceParallelGeneration(world,1);CooperativeTerrainWorkerSourceProbe::Wait(op);
    Require(op.Gen.GenChunkScheduleIndex==1&&View(world).worker.outputs.leased==8,"last old-family retirement admits exactly one new output after retarget");
    escaped.clear();op.ParallelGen->Completed.DrainAll().clear();op.Cancel();Require(View(world).worker.outputs.leased==0,"real old and new result retirement removes only physical output source");

    // Real synchronous default generator callback (not a synthetic writer).
    const glm::ivec3 generated(-81,0,101);streamer.SetRequiredDataDomain(generated,0,true);const auto pre_sync=streamer.GetTerrainIngressSource();
    UFrameDeadline::Get().BeginFrame(0);streamer.EnsureDataColumns({generated},1);
    const auto sync=streamer.GetTerrainIngressSource();Require(sync.revision>pre_sync.revision&&sync.installed.Contains(generated.x,generated.z)&&
      world.BlockWorld.GetBlock(generated*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"actual default synchronous generation publishes before real data write");

    // A real scheduler result captured before retarget installs afterwards.
    auto *scheduler=world.Streaming->GetChunkScheduler();Require(scheduler!=nullptr,"actual default streaming scheduler");
    const glm::ivec3 scheduled(-91,0,111);Require(scheduler->RequestLoad(scheduled,1,world.GetProceduralSettings()),"actual handoff generation request");
    scheduler->Tick(world.BlockWorld,0,1,0.0,false,std::nullopt,nullptr,streamer.PrepareTerrainIngress());
    ReadyGeneration(*scheduler);
    const auto queued=View(world);Require(queued.generation.source.known==1&&queued.generation.ready==1,"actual old ready generation output in default handoff source");
    const auto declared=queued.generation.DeclaredOutputColumnsUpper();
    Require(declared&&*declared==queued.generation.source.columns_sum&&*declared>0,"actual scheduler retained output supplies declared footprint");
    auto preparing=queued.generation;--preparing.source.known;++preparing.source.preparing;
    auto reservation_gap=queued.generation;++reservation_gap.retained;
    auto unknown_output=queued.generation;--unknown_output.source.known;++unknown_output.source.unknown;
    auto missing_output=queued.generation;missing_output.covered&=~1u;
    auto overflow_output=queued.generation;overflow_output.source.overflow=true;
    auto invalid_empty=queued.generation;invalid_empty.source.empty=invalid_empty.source.leased+1;
    Require(!preparing.DeclaredOutputColumnsUpper()&&!reservation_gap.DeclaredOutputColumnsUpper()&&
      !unknown_output.DeclaredOutputColumnsUpper()&&!missing_output.DeclaredOutputColumnsUpper()&&
      !overflow_output.DeclaredOutputColumnsUpper()&&!invalid_empty.DeclaredOutputColumnsUpper(),
      "scheduler preparing,physical reservation gap,unknown,missing,overflow and invalid counters reject future footprint");
    size_t declared_queries=0;bool declared_passive=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i)declared_passive&=scheduler->GetGenerationOwnerSourceSnapshot().DeclaredOutputColumnsUpper()==declared;declared_queries=observation::Snapshot().attempts;}
    Require(declared_passive&&!declared_queries,"actual scheduler declared-footprint queries allocate0");
    streamer.SetRequiredDataDomain({-121,0,141},0,true);const auto pre_commit=streamer.GetTerrainIngressSource();
    scheduler->Tick(world.BlockWorld,1,0,0.0,false,streamer.GetTerrainColumnAdmissionLimit(),streamer.GetEntryTerrainReserve(),streamer.PrepareTerrainIngress());
    // At a full ordinary ring this old result correctly remains ready. Its
    // eventual actual consumer uses a real required lease for that location.
    if(scheduler->GetCompletedReadyCount())
    {streamer.SetRequiredDataDomain(scheduled,0,true);scheduler->Tick(world.BlockWorld,1,0,0.0,false,streamer.GetTerrainColumnAdmissionLimit(),streamer.GetEntryTerrainReserve(),streamer.PrepareTerrainIngress());}
    Require(!scheduler->GetCompletedReadyCount()&&streamer.GetTerrainIngressSource().revision>pre_commit.revision&&
      streamer.GetTerrainIngressSource().installed.Contains(scheduled.x,scheduled.z)&&world.BlockWorld.GetBlock(scheduled*CHUNK_SIZE+glm::ivec3(0,3,0))==9,
      "actual scheduler preinstall declaration retains old captured output across real retarget and admission");
    Require(scheduler->GetGenerationOwnerSourceSnapshot().DeclaredOutputColumnsUpper()==0,"actual committed scheduler result retires its physical footprint");

    // Actual signed decoded and absent IO share the same ingress boundary.
    Json async_detail;
    {
      UWorld async(nullptr,nullptr);TerrainIoInstallSourceProbe::Configure(async,root/"async");
      async.SetProceduralSettings(async.GetProceduralSettings());async.InitStreamerCallbacks();auto &as=*async.Streaming->GetStreamer();
      const glm::ivec3 ground(-7,0,5);TerrainIoInstallSourceProbe::Frames(async,ground,1,true);as.SetRequiredDataDomain(ground,0,true);
      Require(async.Persistence->RequestAsyncTerrainColumnLoad(async,ground,4242)==TerrainColumnRead::Pending,"actual signed async entry request");TerrainIoInstallSourceProbe::Wait(async);
      const auto old_io=View(async);Require(old_io.io.reads.io.admitted[0]==4,"actual four retained IO slices represented before retarget");
      as.SetRequiredDataDomain({-17,0,15},0,true);const auto pre_io=as.GetTerrainIngressSource();
      async.Persistence->TickAsyncChunkIo(async,4,1000.0);TerrainIoInstallSourceProbe::Wait(async);
      const auto done=as.GetTerrainIngressSource();Require(done.revision>=pre_io.revision+4&&done.installed.Contains(ground.x,ground.z)&&
        async.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({ground.x,-1,ground.z})&&async.BlockWorld.GetChunkManager().HasLoadedAirSlice({ground.x,-4,ground.z}),"actual decoded and absent IO publish own column before install after retarget");
      async_detail={{"old_physical_reads",4},{"ingress_columns",done.ColumnsUpper().value_or(UINT64_MAX)},{"default_upper",View(async).ColumnsUpper().value_or(UINT64_MAX)}};
    }

    const RequiredDataLease extreme{{INT_MIN,0,INT_MAX},INT_MAX};
    Require(extreme.RetentionRadiusAround({INT_MAX,0,INT_MIN},1)==INT_MAX&&RequiredDataLease{{-10,0,20},2}.RetentionRadiusAround({5,0,-8},3)==30,"independent required center retention is exact or conservatively saturated without signed overflow");
    auto good=View(world);auto missing=good;missing.covered&=~2u;auto zero=good;zero.ingress.epoch=0;
    auto overflow=good;overflow.ingress.predecessor_columns=UINT64_MAX;
    Require(!missing.Complete()&&!zero.Complete()&&!overflow.ColumnsUpper(),"missing epoch and checked full sum overflow reject");
    auto forged=good;++forged.ingress.predecessor_columns;
    auto forged_epoch=good;++forged_epoch.ingress.epoch;
    Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,forged)&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,forged_epoch),"actual forged predecessor and nonzero epoch cannot bind current handoff");
    UWorld foreign(nullptr,nullptr);Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(foreign,good),"foreign world cannot bind handoff source");
    CooperativeTerrainHandoffSource expired;std::optional<UWorld> replacement;replacement.emplace(nullptr,nullptr);
    Configure(*replacement,root/"retiring");replacement->Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
    expired=View(*replacement);const auto *old_address=&*replacement;replacement.reset();
    Require(expired.clock.expired()&&!expired.Complete(),"passive handoff packet retains no retired world or manager");
    replacement.emplace(nullptr,nullptr);Configure(*replacement,root/"replacement");replacement->Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
    Require(&*replacement==old_address&&View(*replacement).Complete()&&!replacement->Streaming->IsCooperativeTerrainHandoffSourceCurrent(*replacement,expired),"actual same-address supported world cannot reuse expired handoff packet");replacement.reset();
    TerrainIngressState unknown;unknown.BeginTransition(&unknown,world.BlockWorld.GetChunkManager(),{},false);unknown.Publish(world.BlockWorld.GetChunkManager(),std::nullopt);
    Require(!unknown.Read(world.BlockWorld.GetChunkManager()).ColumnsUpper(),"unmodeled producer invalidates ingress before source use");
    TerrainIngressState unaddressable;unaddressable.BeginTransition(&unaddressable,world.BlockWorld.GetChunkManager(),{},false);
    unaddressable.Publish(world.BlockWorld.GetChunkManager(),Rect{INT_MAX,INT_MAX,0,0});Require(!unaddressable.Read(world.BlockWorld.GetChunkManager()).Complete(),"unaddressable declared ingress rejects");
    const auto identity=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=identity.use_count();size_t attempts=SIZE_MAX;bool okay=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadCooperativeTerrainHandoffSource(world);okay&=s.ColumnsUpper()==good.ColumnsUpper()&&world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,s);}attempts=observation::Snapshot().attempts;}
    Require(okay&&!attempts&&identity.use_count()==refs&&world.BlockWorld.GetBlock(edit)==8,"eight default complete handoff queries allocate0 and preserve owner/data");
    size_t state_requests=SIZE_MAX;
    {observation::Scope deny(0);TerrainIngressState state;state.BeginTransition(&state,world.BlockWorld.GetChunkManager(),{},false);state.Publish(world.BlockWorld.GetChunkManager(),Rect{0,0,0,0});okay=state.Read(world.BlockWorld.GetChunkManager()).Complete();state_requests=observation::Snapshot().attempts;}
    Require(okay&&!state_requests,"fixed ingress metadata construction and declaration allocate0");
    const glm::ivec3 custom(-151,0,171);streamer.SetRequiredDataDomain(custom,0,true);
    streamer.SetCallbacks([&](glm::ivec3 coord,uint64_t){UChunk frame(coord);frame.SetBlockLocal({1,1,1},8);UBinaryChunkSerializer codec;
      const auto decoded=codec.Deserialize(codec.Serialize(coord,frame).bytes,coord,*world.BlockRegistry);
      Require(ApplyTerrainSliceLoad(world.BlockWorld,coord,&decoded,nullptr,{coord,123},123,false),"actual custom codec frame installs a complete owned column");
      return TerrainColumnRead::Loaded;},nullptr,nullptr,nullptr);
    UFrameDeadline::Get().BeginFrame(0);streamer.EnsureDataColumns({custom},1);
    Require(world.BlockWorld.GetBlock(custom*CHUNK_SIZE+glm::ivec3(1))==8&&!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"actual custom callback keeps data and rejects default source");
    world.InitStreamerCallbacks();Require(!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"restoring a default callback cannot erase unknown prior ingress");
    return {{"schema","cooperative-terrain-handoff-k05.v1"},{"status","PASS_FOCUSED_K05_REQUIRES_AFFECTED_CONSUMERS_AND_COMMITTED_WITNESS"},{"boundary_checks",boundary},
      {"boundary_data_preserved",true},{"cases",{{"H1",true},{"H2",true},{"H3",true},{"H4",true},{"H5",true},{"H6",true}}},
      {"declared_future_output_checks",{{"actual_scheduler_columns",*declared},{"snapshot_rejection_controls",6},{"queries",8},{"query_allocations",declared_queries},{"actual_commit_retirement",true},{"whole_terrain_bound_qualified",false}}},
      {"entry_threshold",limit},{"entry_actual_columns",limit+1},{"cooperative_escaped_families",8},{"async",async_detail},
      {"query_count",8},{"query_requests",attempts},{"fixed_state_requests",state_requests},{"fixed_state_bytes",sizeof(TerrainIngressState)},{"parent_streamer_bytes",sizeof(UChunkStreamer)},
      {"forged_stale_expired_controls",true},
      {"new_per_column_fields",0},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
