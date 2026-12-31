#pragma once
#include "World/Streaming/ColumnLiveDomain.h"
#include "Test/TerrainGridConfigurationFixture.h"
#include "Test/ColumnTerrainPublicAdmissionFixture.h"

namespace cutum
{
inline std::optional<uint64_t> CheckedTerrainUnionTerms(const std::array<uint64_t,6> &parts) noexcept
{
  uint64_t sum=0;for(auto n:parts){if(n>=UINT64_MAX-sum)return std::nullopt;sum+=n;}return sum;
}
// Candidate evaluation only. Each operand comes from the existing real owner;
// no numeric bound is reconstructed from current resident counts or attempts.
inline std::optional<std::array<uint64_t,6>> CooperativeTerrainInputSourceProbe::ReadTerrainUnionCandidate(UWorld &world) noexcept
{
  try
  {
    if(!world.Streaming)return std::nullopt;
    const auto h=world.Streaming->ReadCooperativeTerrainHandoffSource(world);
    const auto r=world.BlockWorld.GetChunkManager().ReadTerrainAdmittedColumnSource();
    const auto retained=r.ColumnsUpper(),handoff=h.ColumnsUpper();if(!retained||!handoff)return std::nullopt;
    std::array<uint64_t,6> parts{*retained,*handoff,h.inactive_empty?0:(h.admission.entry_reserve?h.admission.required_columns:0),0,0,0};
    CooperativeTerrainGenerationPlanSource pending;GenerationColumnSourceBank::AdmittedSummary scheduler,worker;
    if(h.cooperative)
    {
      if(!world.CoopSession)return std::nullopt;
      pending=world.CoopSession->ReadTerrainGenerationPlanSource(world);const auto g=pending.InputColumnsUpper();
      if(!g||pending.epoch!=h.input.epoch||pending.frame!=h.frame||pending.manager_revision!=r.creation.input_revision)return std::nullopt;parts[3]=*g;
      if(h.worker.initialized&&h.worker.outputs.leased)
      {
        if(!world.BlockRegistry||!world.CoopSession->WorkerSources)return std::nullopt;
        GenerationInputEnvironment env;env.mutable_revision=ReadWorldGenMutableInputRevision();env.registry=world.BlockRegistry->GetLifetimeIdentity();env.definitions=world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        worker=world.CoopSession->WorkerSources->bank.ReadAdmitted(env);const auto q=worker.ColumnsUpper();
        if(!q||worker.revision!=h.worker.outputs.revision||worker.leased!=h.worker.outputs.leased||!world.CoopSession->WorkerSources->bank.IsAdmittedCurrent(worker,env)||env.mutable_revision!=ReadWorldGenMutableInputRevision())return std::nullopt;
        parts[5]=*q;
      }
    }
    if(h.generation_enabled)
    {
      auto *owner=world.Streaming->GetChunkScheduler();if(!owner)return std::nullopt;scheduler=owner->GetAdmittedGenerationOutputSourceSnapshot();const auto q=scheduler.ColumnsUpper();
      if(!q||scheduler.revision!=h.generation.source.revision||scheduler.leased!=h.generation.source.leased||!owner->IsAdmittedGenerationOutputSourceCurrent(scheduler))return std::nullopt;parts[4]=*q;
    }
    if(!CheckedTerrainUnionTerms(parts)||!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,h)||!world.BlockWorld.GetChunkManager().IsTerrainAdmittedColumnSourceCurrent(r)||
       (h.cooperative&&!world.CoopSession->IsTerrainGenerationPlanSourceCurrent(world,pending)))return std::nullopt;
    return parts;
  }
  catch(...){return std::nullopt;}
}

struct TerrainUnionAirBoundary
{
  inline static thread_local UWorld *World{};
  inline static thread_local const CooperativeTerrainInputSourceProbe::TerrainUnionObserver *Observer{};
  inline static thread_local glm::ivec3 Coord{};
  inline static thread_local TerrainCreationProducerKind Kind{};
  inline static thread_local bool Seen{},Good{},Reading{};
  inline static thread_local size_t NestedRequests{},Queries{};
  static void Observe(size_t) noexcept
  {
    if(Reading){++NestedRequests;return;}if(!World||Seen)return;Reading=true;
    try
    {
      auto &m=World->GetBlockWorld().GetChunkManager();const auto creation=m.ReadTerrainCreationSource();
      if(creation.declarations[1]&&!m.HasLoadedAirSlice(Coord))
      {
        // OrdinaryNewObservation invokes this while holding StateMutex.
        // Match existing AIR witnesses:read only,never Scope or Snapshot here.
        Seen=true;Good=creation.producer_kind==Kind&&creation.ProducerContextComplete();
        for(int i=0;i<8;++i){const auto parts=CooperativeTerrainInputSourceProbe::ReadTerrainUnionCandidate(*World);const auto expected=parts?CheckedTerrainUnionTerms(*parts):std::nullopt;Good&=expected.has_value();if(Observer&&*Observer)Good&=(*Observer)(*World)==expected;++Queries;}
      }
    }
    catch(...){Good=false;}
    Reading=false;
  }
  static void Start(UWorld &world,glm::ivec3 coord,TerrainCreationProducerKind kind,const CooperativeTerrainInputSourceProbe::TerrainUnionObserver &observer)
  {World=&world;Observer=&observer;Coord=coord;Kind=kind;Seen=Good=Reading=false;NestedRequests=Queries=0;observation::BeforeAttempt=&Observe;}
  static void Stop() noexcept{observation::BeforeAttempt=nullptr;World=nullptr;Observer=nullptr;}
};

inline nlohmann::json CooperativeTerrainInputSourceProbe::RunTerrainUnion(const std::filesystem::path &report,const TerrainUnionObserver &observe)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"production_union_complete",false},{"C08_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  TerrainPublicEditContext context;
  try
  {
    context.Init();Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual union input content");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh union fixture");
    UWorld world(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,root/"world");auto &manager=world.BlockWorld.GetChunkManager();
    auto &streamer=*world.Streaming->GetStreamer();streamer.SetKeepPrefetchMargin(0);streamer.SetRequiredDataDomain({0,0,0},0,false);
    bool agreement=true;const auto value=[&](UWorld &w)->std::optional<uint64_t>{const auto p=ReadTerrainUnionCandidate(w);const auto expected=p?CheckedTerrainUnionTerms(*p):std::nullopt;const auto actual=observe?observe(w):expected;agreement&=actual==expected;return actual;};
    const auto handoff=[&](UWorld &w,const char *label){
      auto &stream=*w.GetStreamingService();
      const auto terrain=stream.ReadTerrainAdmittedUnionSource(w);
      const auto &lease=terrain.handoff.admission.required;
      auto center=lease.center;center.y=0;
      const auto source=stream.ReadColumnRetryProducerBound(w,0,center,lease.radius);
      const auto birth=w.GetColumnRecords().ReadBirthSource();
      const auto boundary=BoundaryProjection::Read(w,center,1,center,0);
      const auto parts=boundary?ColumnLiveDomain::Handoff(w,source,birth,boundary->stamp):std::nullopt;
      if(!parts||!terrain.Components()||source.context.coarse.terrain.Components()!=terrain.Components())
        throw std::runtime_error(Json{{"handoff",label},{"index",out["handoffs"].size()},
          {"radius",lease.radius},{"terrain",bool(terrain.Components())},{"source",source.bound},
          {"coarse",bool(source.context.coarse.Components())},{"phase",bool(source.PhaseUpper())},
          {"birth",bool(birth.TypedNodesUpper())},{"boundary",bool(boundary)}}.dump());
      const auto &h=terrain.handoff;
      out["handoffs"].push_back({{"label",label},{"parts",*parts},{"total",*ColumnLiveDomain::Sum(*parts)},
        {"terrain",*terrain.Components()},{"frame",h.frame},{"entry",h.entry_phase},
        {"quiesced",h.quiesce_finished},{"streaming_revision",h.streaming_revision},
        {"records",*birth.TypedNodesUpper()},{"revision",birth.revision}});
      return source;
    };
    const auto snapshot=[&](UWorld &w){if(observe)handoff(w,"terrain");const auto p=ReadTerrainUnionCandidate(w);Require(bool(p)&&value(w).has_value(),"all actual candidate operands known");return Json{{"parts_R_H_E_G_Qs_Qc",*p},{"upper",*value(w)}};};
    const auto initial=snapshot(world);const glm::ivec3 edit(1,15,1);size_t witnesses=0,queries=0;bool known=true,refuse=true;
    manager.SetBeforeChunkAllocationFn([&]{++witnesses;size_t allocations;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto n=value(world);known&=bool(n)&&*n>=1;++queries;}allocations=observation::Snapshot().attempts;}known&=!allocations;if(refuse)throw std::bad_alloc{};});
    bool refused=false;try{(void)world.AddObject("stone",BlockCenter(edit));}catch(const std::bad_alloc &){refused=true;}
    Require(refused&&known&&witnesses==1&&!manager.GetResidentTerrainColumnCount()&&world.BlockWorld.GetBlock(edit)==BLOCK_AIR,"actual default public preallocation refusal preserves input and old terrain");
    const auto rejected=snapshot(world);refuse=false;Require(world.AddObject("stone",BlockCenter(edit)),"actual public retry accepted");manager.SetBeforeChunkAllocationFn({});
    Require(known&&witnesses==2&&queries==16&&world.BlockWorld.GetBlock(edit)==8&&snapshot(world)["upper"]==rejected["upper"],"real retry uses same finite admitted expression without attempt growth");
    pass("CANDIDATE_PUBLIC",{{"initial",initial},{"refused",rejected},{"after_retry",snapshot(world)},{"cold_witnesses",witnesses},{"passive_queries",queries},{"query_allocations",0}});

    world.BeginCooperativeCreate("unused-union-create",false);auto &op=*world.CoopSession;op.InitGenerationGrid(world,true);
    const auto before_direct=snapshot(world);Require(before_direct["parts_R_H_E_G_Qs_Qc"][3]==49,"actual queued direct grid is a distinct future operand");
    witnesses=queries=0;known=true;manager.SetBeforeChunkAllocationFn([&]{++witnesses;size_t allocations;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto n=value(world);known&=n&&*n>=*manager.ReadTerrainAdmittedColumnSource().ColumnsUpper();++queries;}allocations=observation::Snapshot().attempts;}known&=!allocations;});
    op.AdvanceGeneration(world,1);CooperativeTerrainDirectSourceProbe::Finish(op,world);manager.SetBeforeChunkAllocationFn({});
    Require(known&&witnesses>0&&queries==witnesses*8&&op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==0&&world.BlockWorld.GetBlock(edit)==8,"actual complete direct grid covered before every cold allocation");
    const auto after_direct=snapshot(world);Require(after_direct["parts_R_H_E_G_Qs_Qc"][3]==0,"actual completed selected suffix contributes zero");
    pass("CANDIDATE_DIRECT",{{"before",before_direct},{"after",after_direct},{"cold_witnesses",witnesses},{"passive_queries",queries},{"query_allocations",0},{"actual_columns_consistency_only",manager.GetResidentTerrainColumnCount()}});

    struct InputGate final:IObjectFeaturePlacementStrategy
    {
      CooperativeTerrainWorkerSourceProbe::Gate &gate;explicit InputGate(CooperativeTerrainWorkerSourceProbe::Gate &g):gate(g){}
      std::optional<WorldGenWriteExtent> InputWriteExtent(const WorldGenWriteInputView &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{};}
      std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{};}
      bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{gate.Pause();return false;}
    };
    CooperativeTerrainWorkerSourceProbe::Gate gate;CooperativeTerrainWorkerSourceProbe::Resume resume{gate,&op};const auto mode=static_cast<ObjectFeatureRuleMode>(248);
    Require(UObjectFeatureTypeRegistry::Register("whole_terrain_input_gate",mode)&&UObjectFeaturePlacementStrategyRegistry::Register(mode,std::make_shared<InputGate>(gate)),"actual candidate gated provider");
    CooperativeTerrainWorkerSourceProbe::LoadGate(root/"gate.json","whole_terrain_input_gate",mode);
    auto settings=CooperativeTerrainWorkerSourceProbe::Rich(world.GetProceduralSettings());settings.AsyncChunkGeneration=true;world.SetProceduralSettings(settings);
    op.BeginCreate(world,"unused-union-worker",false);op.InitGenerationGrid(world,true);Require(!value(world),"unprepared selected worker grid is unknown");
    op.AdvanceParallelGeneration(world,0);streamer.SetRequiredDataDomain({-9,0,-13},2,true);const auto prepared=snapshot(world);Require(prepared["parts_R_H_E_G_Qs_Qc"][2]==25&&prepared["parts_R_H_E_G_Qs_Qc"][3]==49,"actual entry reserve and worker plan are separate operands");
    op.AdvanceParallelGeneration(world,4);gate.WaitFor(op.ParallelGen->Pool.GetWorkerCount());const auto active=snapshot(world);
    Require(op.WorkerSources->bank.Read().preparing>0&&active["parts_R_H_E_G_Qs_Qc"][5].get<uint64_t>()>=8,"real Preparing outputs retain actual planned input in candidate");
    const auto owners=op.WorkerSources.use_count();size_t passive_allocations;bool passive=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i)passive&=value(world).has_value();passive_allocations=observation::Snapshot().attempts;}
    Require(passive&&!passive_allocations&&op.WorkerSources.use_count()==owners,"gated candidate queries allocate0 and preserve physical owner");
    gate.Release();CooperativeTerrainWorkerSourceProbe::Wait(op);auto escaped=op.ParallelGen->Completed.DrainAll();Require(escaped.size()==8,"original physical output families escaped");const auto returned=snapshot(world);
    op.InitGenerationGrid(world,true);Require(!value(world),"real retarget awaits new grid preparation");op.AdvanceParallelGeneration(world,0);const auto retarget=snapshot(world);
    Require(retarget["parts_R_H_E_G_Qs_Qc"][5]==8&&world.BlockWorld.GetBlock(edit)==8,"old outputs remain independently counted across grid retarget");
    escaped.clear();Require(snapshot(world)["parts_R_H_E_G_Qs_Qc"][5]==0,"last actual output owner alone retires physical source");
    pass("CANDIDATE_WORKER",{{"prepared",prepared},{"active",active},{"returned",returned},{"retarget",retarget},{"passive_queries",8},{"query_allocations",passive_allocations},{"old_data_preserved",true}});
    op.Cancel();
    auto *scheduler=world.Streaming->GetChunkScheduler();const glm::ivec3 scheduled(-91,0,111);streamer.SetRequiredDataDomain(scheduled,0,true);
    Require(scheduler&&scheduler->RequestLoad(scheduled,1,world.GetProceduralSettings()),"actual queued scheduler input");
    scheduler->Tick(world.BlockWorld,0,1,0,false,std::nullopt,nullptr,streamer.PrepareTerrainIngress());CooperativeTerrainHandoffSourceProbe::ReadyGeneration(*scheduler);
    const auto ready=snapshot(world);Require(ready["parts_R_H_E_G_Qs_Qc"][4].get<uint64_t>()>0,"actual physical scheduler output is a nonzero candidate operand");
    size_t scheduler_queries=0,scheduler_witnesses=0;bool scheduler_known=true;
    manager.SetBeforeChunkAllocationFn([&]{++scheduler_witnesses;size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){scheduler_known&=value(world).has_value();++scheduler_queries;}attempts=observation::Snapshot().attempts;}scheduler_known&=!attempts;});
    scheduler->Tick(world.BlockWorld,1,0,0,false,streamer.GetTerrainColumnAdmissionLimit(),streamer.GetEntryTerrainReserve(),streamer.PrepareTerrainIngress());manager.SetBeforeChunkAllocationFn({});
    Require(scheduler_known&&scheduler_witnesses>0&&scheduler_queries==8*scheduler_witnesses&&!scheduler->GetCompletedReadyCount()&&manager.HasResidentTerrainColumn(scheduled),"actual scheduler consumer is covered before cold allocation");
    pass("CANDIDATE_SCHEDULER",{{"ready",ready},{"installed",snapshot(world)},{"cold_witnesses",scheduler_witnesses},{"passive_queries",scheduler_queries},{"query_allocations",0}});

    {
      std::fprintf(stderr,"terrain union candidate: async geometry and AIR\n");
      UWorld async(nullptr,nullptr);TerrainIoInstallSourceProbe::Configure(async,root/"async");async.SetProceduralSettings(async.GetProceduralSettings());async.InitStreamerCallbacks();
      const glm::ivec3 ground(-7,0,5);TerrainIoInstallSourceProbe::Frames(async,ground,1,true);async.Streaming->GetStreamer()->SetRequiredDataDomain(ground,0,true);
      Require(async.Persistence->RequestAsyncTerrainColumnLoad(async,ground,4242)==TerrainColumnRead::Pending,"actual asynchronous signed input");TerrainIoInstallSourceProbe::Wait(async);const auto pending=snapshot(async);
      auto &m=async.BlockWorld.GetChunkManager();size_t cold=0,read_queries=0;bool read_known=true;
      m.SetBeforeChunkAllocationFn([&]{++cold;size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){read_known&=value(async).has_value();++read_queries;}attempts=observation::Snapshot().attempts;}read_known&=!attempts;});
      TerrainUnionAirBoundary::Start(async,{ground.x,-4,ground.z},TerrainCreationProducerKind::Io,observe);
      struct ResetAir{~ResetAir(){TerrainUnionAirBoundary::Stop();}} reset;
      async.Persistence->TickAsyncChunkIo(async,4,1000.0);TerrainIoInstallSourceProbe::Wait(async);TerrainUnionAirBoundary::Stop();m.SetBeforeChunkAllocationFn({});
      Require(read_known&&cold>0&&read_queries==8*cold&&TerrainUnionAirBoundary::Seen&&TerrainUnionAirBoundary::Good&&!TerrainUnionAirBoundary::NestedRequests&&m.HasLoadedAirSlice({ground.x,-4,ground.z})&&m.HasDecodedTerrainSlice({ground.x,-1,ground.z}),"actual decoded geometry and absent AIR are covered before both allocation paths");
      pass("CANDIDATE_IO",{{"pending",pending},{"installed",snapshot(async)},{"geometry_queries",read_queries},{"air_queries",TerrainUnionAirBoundary::Queries},{"query_allocations",0},{"air_nested_requests",TerrainUnionAirBoundary::NestedRequests}});
    }

    Json disks=Json::array();UNullProgressSink sink;const glm::ivec3 disk_coord(-7,0,5);
    for(int spatial=0;spatial<2;++spatial)for(int air=0;air<2;++air)
    {
      std::fprintf(stderr,"terrain union candidate: cooperative spatial=%d air=%d\n",spatial,air);
      UWorld disk(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(disk,root/("disk-"+std::to_string(spatial)+"-"+std::to_string(air)));disk.Streaming->GetStreamer()->SetRequiredDataDomain(disk_coord,0,true);
      UChunk frame(disk_coord);if(!air)frame.SetBlockLocal({1,1,1},8);
      Require(disk.GetChunkStorage().SaveChunk(disk_coord,frame,disk.GetWorldFolderPath(),*disk.BlockRegistry),"actual owned cooperative input frame");
      if(spatial){Require(disk.GetChunkStorage().WriteStorageMarker(disk.GetWorldFolderPath()),"actual spatial marker");disk.HasPersistedSave=UWorld::HasPersistedTerrainOnDisk(disk.GetWorldFolderPath());Require(disk.HasPersistedSave,"actual persisted spatial input");}
      disk.BeginCooperativeLoad(disk.GetWorldFolderPath());auto &load=*disk.CoopSession;
      Require(!value(disk),"unsealed real load input is unknown");
      if(spatial){load.Spatial.SpatialStreamingLoad=true;load.Spatial.SpatialCenter=disk_coord;load.Spatial.SpatialRadius=0;Require(load.ScanChunkFilesBatch(0),"actual spatial branch seals legacy0");load.HandlePhaseLoadChunks(disk,sink,0);}
      else {load.ChunkScanCursor=std::filesystem::directory_iterator(std::filesystem::path(disk.GetWorldFolderPath())/"chunks");Require(load.ScanChunkFilesBatch(1000),"actual complete file input");}
      auto &m=disk.BlockWorld.GetChunkManager();size_t cold=0,read_queries=0;bool read_known=true;
      m.SetBeforeChunkAllocationFn([&]{++cold;size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){read_known&=value(disk).has_value();++read_queries;}attempts=observation::Snapshot().attempts;}read_known&=!attempts;});
      TerrainUnionAirBoundary::Start(disk,disk_coord,TerrainCreationProducerKind::Cooperative,observe);
      struct ResetAir{~ResetAir(){TerrainUnionAirBoundary::Stop();}} reset;
      if(spatial)load.HandlePhaseSpatialChunks(disk,sink,1);else load.HandlePhaseLoadChunks(disk,sink,1);
      TerrainUnionAirBoundary::Stop();m.SetBeforeChunkAllocationFn({});
      Require(m.HasDecodedTerrainSlice(disk_coord)&&value(disk).has_value(),"actual cooperative install and finite candidate");
      Require(air?TerrainUnionAirBoundary::Seen&&TerrainUnionAirBoundary::Good&&!TerrainUnionAirBoundary::NestedRequests:read_known&&cold==1&&read_queries==8&&disk.BlockWorld.GetBlock(disk_coord*CHUNK_SIZE+glm::ivec3(1))==8,"actual legacy/spatial geometry or AIR preallocation candidate");
      disks.push_back({{"spatial",bool(spatial)},{"air",bool(air)},{"installed",snapshot(disk)},{"geometry_queries",read_queries},{"air_queries",TerrainUnionAirBoundary::Queries},{"query_allocations",0}});load.Cancel();
    }
    pass("CANDIDATE_DISK",disks);
    UWorld empty(nullptr,nullptr);Require(value(empty)==0,"explicit inactive empty candidate");empty.Streaming.reset();Require(!value(empty),"missing actual streaming owner is unknown");
    if(observe)
    {
      UWorld next(nullptr,nullptr);
      CooperativeTerrainHandoffSourceProbe::Configure(next,root/"phases");
      auto &stream=*next.Streaming;
      const auto center=UChunkManager::WorldToChunk(next.GetPreferredLoadFocusBlock());
      stream.GetStreamer()->SetRequiredDataDomain(center,0,false);
      Require(next.AddObject("stone",BlockCenter(edit)),"preexisting public terrain");
      auto prior=handoff(next,"before-frame");
      const auto advance=[&](const char *name){
        const auto &g=prior.selected.guard;
        Require(!stream.IsColumnRetryProducerBoundCurrent(next,0,g.focus,g.radius,prior),
                "expired handoff input remains current");
        Require(next.GetBlockWorld().GetBlock(edit)==8,"retained terrain across handoff");
        prior=handoff(next,name);
      };
      next.AdvanceStreamingFrameEpoch();advance("frame");
      next.SetEnterSessionPhase(EnterSessionPhase::CooperativeLoad);advance("entry");
      next.SetEnterSessionPhase(EnterSessionPhase::GpuWarmup);advance("warmup");
      next.SetEnterSessionPhase(EnterSessionPhase::Done);advance("entered");
      stream.QuiesceBackgroundWork(next,std::chrono::milliseconds(0));advance("paused");
      next.EnsureStreamingActiveAfterBackgroundQuiesce();advance("resumed");
      UBackgroundQuiesceState background;
      next.BeginBackgroundQuiesce(background);
      advance("quiesce-begin");
      for(int tick=0;tick<32;++tick)
      {
        const bool done=next.TickBackgroundQuiesce(background,std::chrono::milliseconds(0));
        if(!done) CooperativeTerrainLifecycleSourceProbe::ReadyAllIo(next);
        prior=handoff(next,"quiesce-tick");
        out["handoffs"].back()["phase"]=int(background.phase);
        Require(next.GetBlockWorld().GetBlock(edit)==8,"budgeted quiesce retained edit");
        if(done)break;
      }
      Require(next.IsBackgroundQuiesceFinished(),"budgeted quiesce completion");
      next.EnsureStreamingActiveAfterBackgroundQuiesce();advance("quiesce-resume");
      Require(stream.TryRetireTerrainWorkForWorldReplace(),"terrain replacement retirement");
      advance("retired");
    }
    if(observe)
    {
      std::optional<UWorld> slot;
      auto &old=slot.emplace(nullptr,nullptr);
      CooperativeTerrainHandoffSourceProbe::Configure(old,root/"departing");
      old.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
      auto workerSettings=old.GetProceduralSettings();
      workerSettings.AsyncChunkGeneration=true;
      old.SetProceduralSettings(workerSettings);
      old.BeginCooperativeCreate("unused-replacement",false);
      auto &session=*old.CoopSession;
      session.InitGenerationGrid(old,true);
      session.AdvanceParallelGeneration(old,4);
      CooperativeTerrainWorkerSourceProbe::Wait(session);
      auto retained=session.ParallelGen->Completed.DrainAll();
      Require(retained.size()==8,"eight returned result families");
      const auto source=handoff(old,"departing");
      const auto birth=old.GetColumnRecords().ReadBirthSource();
      const auto frame=BoundaryProjection::Read(old,glm::ivec3(0),1,glm::ivec3(0),0);
      Require(bool(frame),"departing boundary");
      const auto departure=ColumnLiveDomain::Depart(old,source,birth,frame->stamp);
      Require(departure&&!departure->Remaining(),"no overlap authorization while old world lives");
      const auto bank=source.context.coarse.terrain.handoff.worker.root;
      const auto address=&old;
      slot.reset();
      auto &fresh=slot.emplace(nullptr,nullptr);
      Require(&fresh==address&&birth.clock.expired()&&!bank.expired(),"same address, distinct lifetime");
      CooperativeTerrainHandoffSourceProbe::Configure(fresh,root/"replacement");
      fresh.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
      Require(fresh.AddObject("stone",BlockCenter(edit)),"new world public terrain");
      Require(!ColumnLiveDomain::Handoff(fresh,source,birth,frame->stamp),"expired world rejected");
      const auto measure=[&](size_t expected){
        const auto now=handoff(fresh,"replacement");
        const auto current=fresh.GetColumnRecords().ReadBirthSource();
        const auto boundary=BoundaryProjection::Read(fresh,glm::ivec3(0),1,glm::ivec3(0),0);
        Require(bool(boundary),"replacement boundary");
        const auto joined=ColumnLiveDomain::Replacement(fresh,now,current,boundary->stamp,*departure);
        Require(joined&&departure->Remaining()==expected&&fresh.GetBlockWorld().GetBlock(edit)==8,
                "fresh terrain and unreleased old columns");
        out["overlap"].push_back({{"old",expected},{"parts",*joined},{"total",*ColumnLiveDomain::Sum(*joined)}});
      };
      measure(8);
      retained.pop_back();measure(7);
      auto loan=GenerationColumnSourceLease::TryCreate(bank.lock(),true);
      Require(loan&&!departure->Remaining(),"unpublished replacement slot rejected");
      loan.reset();
      Require(!departure->Remaining(),"equal counts cannot hide a new admission");
      retained.clear();
      Require(bank.expired(),"no hidden result owner");
      measure(0);
    }
    const glm::ivec3 raw(160001,1,160001);world.BlockWorld.SetBlock(raw,8);
    Require(world.BlockWorld.GetBlock(raw)==8&&!value(world),"raw cold data is preserved and cannot be repaired by a passive census");
    Require(!CheckedTerrainUnionTerms({UINT64_MAX-1,1,0,0,0,0})&&!CheckedTerrainUnionTerms({UINT64_MAX,0,0,0,0,0})&&CheckedTerrainUnionTerms({1,2,3,4,5,6})==21,"independent checked candidate sum controls");
    Require(agreement,"production source agrees with independently collected admitted operands");
    out["status"]=observe?"PASS_PRODUCTION_TERRAIN_UNION_CANDIDATE_CASES":"PASS_ACTUAL_TERRAIN_UNION_CANDIDATE_PRODUCTION_BINDING_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
