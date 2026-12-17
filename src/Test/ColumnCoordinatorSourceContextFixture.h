#pragma once
#include "World/Streaming/IdleLightBand.h"
#include "World/Streaming/ColumnDirectFlow.h"
#include "World/Streaming/ColumnRecordPhase.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "Test/ColumnCoordinatorActualWriterFixture.h"

namespace cutum {
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunCoordinatorSourceContexts(const std::filesystem::path &report)
{
  (void)report;Json out={{"schema","b05.coordinator-contexts.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"C06_complete",false},{"B05_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try {
    const glm::ivec3 coord(0),block(1),data(1000,1,-1000);const glm::ivec2 key(0);
    const auto prepare=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);w.BlockWorld.SetBlock(block,8);
      w.BlockWorld.SetBlock(data,8);CallbackRootSourceProbe::Install(w);};
    const auto intact=[&](UWorld &w){return w.BlockWorld.GetBlock(block)==8&&w.BlockWorld.GetBlock(data)==8;};
    const auto queries=[&](UColumnRecordStore &store,bool common,bool semantic){
      const auto before=store.ReadBirthSource();auto stale=before;++stale.revision;
      const auto clock=before.clock.lock();const auto refs=clock.use_count();bool okay=true;size_t requests;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=store.ReadBirthSource();
        okay&=s.Same(before)&&s.Known()==common&&s.ProducerAttemptsUpper().has_value()==semantic&&
          store.IsProducerSourceCurrent(s)==semantic&&!store.IsProducerSourceCurrent(stale)&&clock.use_count()==refs;}
        requests=observation::Snapshot().attempts;}
      Require(okay&&requests==0&&clock.use_count()==refs,"coordinator passive8 queries preserve allocation and owner counts");return requests;};
    UWorld world(nullptr,nullptr);prepare(world);auto &store=world.ColumnRecords;
    using Domain=ColumnCoordinatorRecordDomain;
    using Cell=MemberCallbackCell;
    const auto &coordinator=world.Streaming->GetEmergeCoordinator();
    const auto read=[&]{return coordinator.ReadRecordDomain(world);};
    const auto initial=read();
    using Delivery=ColumnDeliveryRecordDomain;
    using Budget=MeshDeliveryBudget;
    const auto deliverySource=Delivery::Read(world);
    MeshWorkAdmission normal{},second{},extra{};
    second.mode=MeshWorkAdmission::Mode::HoleDrain;second.max_drain=9;
    extra.mode=MeshWorkAdmission::Mode::DeepBacklog;extra.max_drain=11;
    const auto tick=Delivery::Tick(4,normal,4,3,normal,second,extra);
    const auto create=Delivery::Warmup(true,INT_MAX,deliverySource.admission,false);
    const auto load=Delivery::Warmup(false,16,normal,false);
    const auto entry=Delivery::Warmup(false,16,normal,true);
    const auto tick_limit=deliverySource.Upper(tick);
    const auto schedule=Budget::Rebuild(0,1,normal,true,false);
    Require(tick.notices==20&&tick.refresh==16&&tick.awaiting==16&&tick.baked==2&&
            tick.sync==2&&tick.completions==36&&tick_limit&&tick_limit->calls==3820&&
            tick_limit->keys==1468&&tick_limit->bytes==1469*304,"tick distinct admissions");
    Require(create.notices==32&&create.refresh==32&&create.awaiting==32&&create.baked==8&&
            create.sync==8&&!create.completions&&load.notices==8&&load.refresh==4&&load.awaiting==8&&
            load.completions==128&&entry.notices==12&&entry.refresh==8&&entry.awaiting==12&&
            entry.completions==128&&schedule.baked&&!schedule.sync&&!schedule.awaiting&&
            !schedule.completions,"warmup and schedule-only stages");
    Require(Budget::Warmup(true,INT_MAX)==INT_MAX&&Budget::Warmup(true,INT_MIN)==8&&
            Budget::Warmup(false,INT_MIN)==16&&Budget::Warmup(false,INT_MAX)==64&&
            Budget::Sum(INT_MAX,1)==INT_MAX&&Budget::Sum(INT_MIN,-1)==INT_MIN&&
            Budget::Consume(-1,second).completions==9&&!Budget::Async(INT_MIN).notices&&
            deliverySource.Upper(Budget::Async(INT_MAX))&&!deliverySource.Upper({UINT64_MAX}),
            "checked delivery arithmetic");
    auto changed=deliverySource;changed.admission.max_drain^=1;
    Require(!changed.Same(deliverySource),"admission changed");
    size_t delivery_allocations;
    bool projected=true;
    {observation::Scope refuse(0);
      for(int i=0;i<8;++i)projected&=deliverySource.Same(Delivery::Read(world))&&deliverySource.Upper(entry).has_value();
      delivery_allocations=observation::Snapshot().attempts;}
    Require(projected&&!delivery_allocations,"passive delivery source");
    out["delivery_domain"]={{"tick_calls",tick_limit->calls},{"tick_keys",tick_limit->keys},
        {"tick_bytes",tick_limit->bytes},{"completions",tick.completions},{"create_notices",create.notices},
        {"load_notices",load.notices},{"entry_notices",entry.notices},{"allocations",delivery_allocations}};

    const auto packets=coordinator.ReadGpuRecordDomain(world);
    const auto projectedGpu=packets.Upper(tick);
    Require(projectedGpu&&tick.gpu_passes==4&&entry.gpu_passes==3&&load.gpu_passes==2&&
            !create.gpu_passes&&schedule.gpu_passes==1&&projectedGpu->packets>16&&
            projectedGpu->counter_attempts==4*projectedGpu->packets&&
            projectedGpu->finish_attempts==64&&projectedGpu->kick_attempts==projectedGpu->counter_attempts&&
            projectedGpu->records.calls==tick_limit->calls+64*projectedGpu->publications&&
            projectedGpu->records.keys==tick_limit->keys+25*projectedGpu->publications,
            "GPU full counter pass, shared finish attempts, kick retries and one predecessor");
    auto invalid=packets;invalid.valid=false;
    Require(!invalid.Upper(tick),"missing queue ownership");
    invalid=packets;invalid.reserved=0;invalid.queued=1;
    Require(!invalid.Upper(tick),"unreserved packet");
    invalid=packets;invalid.reserved=invalid.cap+1;
    Require(!invalid.Upper(tick),"cap changed below retained bytes");
    invalid=packets;invalid.reserved=invalid.minimum;invalid.handoff=true;
    Require(invalid.Upper(tick)&&!packets.Same(invalid),"handoff holds one packet");
    invalid.waiting=true;Require(!invalid.Upper(tick),"exclusive publication owner");
    invalid.handoff=false;Require(bool(invalid.Upper(tick)),"waiting retains its credit");
    invalid.revision=UINT64_MAX;Require(!invalid.Upper(tick),"exhausted packet revision");
    auto overflowPasses=tick;overflowPasses.gpu_passes=UINT64_MAX;
    Require(!packets.Upper(overflowPasses),"checked aggregate packet count");
    bool refusedCredit=false;
    {observation::Scope refuse(0);
      try{auto credit=MeshGpuPacketBudget::Reserve(packets.minimum);}
      catch(const std::bad_alloc &){refusedCredit=true;}}
    Require(refusedCredit&&packets.Same(coordinator.ReadGpuRecordDomain(world)),"rollback GPU credit allocation");
    {auto credit=MeshGpuPacketBudget::Reserve(packets.minimum);
      Require(credit&&credit->Held()&&UPipelineAdmission::Get().GpuPendingBytes()==packets.reserved+packets.minimum,
              "same GPU credit retry");}
    Require(packets.Same(coordinator.ReadGpuRecordDomain(world)),"retire retry credit");
    out["gpu_domain"]={{"cap",packets.cap},{"minimum",packets.minimum},{"packets",projectedGpu->packets},
      {"passes",tick.gpu_passes},{"attempts",projectedGpu->counter_attempts},{"finish",projectedGpu->finish_attempts},
      {"calls",projectedGpu->records.calls},{"keys",projectedGpu->records.keys},{"bytes",projectedGpu->records.bytes},
      {"credit_refusal",refusedCredit}};
    using Schedule=MeshScheduleBudget;
    using Pass=Schedule::Pass;
    const auto asyncPlan=Schedule::Rebuild(300,901,4,50,-1,true);
    const auto work=asyncPlan.Upper();
    const auto withSchedule=packets.Upper(tick,asyncPlan);
    Require(work&&work->prune==608&&work->schedule==1465&&work->rebuild==12&&
            asyncPlan.resident_scan==901&&asyncPlan.visits[size_t(Pass::Deferred)]==50&&
            withSchedule&&withSchedule->records.calls==projectedGpu->records.calls+608*4+1465*5+12*86&&
            withSchedule->records.keys==projectedGpu->records.keys+608+1465*2+12*35,
            "all scheduler attempts and sync follow-ups with one packet predecessor");
    UColumnFlowExecutor executor;
    executor.BindDecideWorld(&world);
    const auto flow=executor.ReadRecordDomain(world,1,coord,1);
    const auto focus=world.ReadWorldRecordDomain(1);
    const auto light=ColumnRelightInstallDomain::Read(world);
    const auto project=[&](const auto &f,const auto &g,const auto &s){
      return ColumnRecordPhase::Upper(store,focus,f,6,g,tick,s,light,world,executor,3);};
    const auto total=project(flow,packets,asyncPlan);
    const auto priorNodes=focus.predecessor.TypedNodesUpper();
    const auto derived=focus.WithDerived(executor.ReadRecordDomain(world,6,coord,1));
    const auto drain=flow.Upper();
    const auto lit=light.Upper(world,3);
    const auto nearLimit=focus.FocusUpper();
    Require(total&&priorNodes&&derived&&drain&&lit&&nearLimit&&
            total->retained==*priorNodes&&total->keys==nearLimit->keys+derived->keys+
              drain->nodes-*priorNodes+withSchedule->records.keys+lit->keys&&
            total->calls==nearLimit->calls+derived->calls+drain->calls+withSchedule->records.calls+lit->calls&&
            total->bytes==304*(total->keys+*priorNodes+1),"same current phase and one sentinel");
    auto otherFrame=flow;++otherFrame.predecessor.frame;
    auto oldPackets=packets;++oldPackets.revision;
    Require(!project(otherFrame,packets,asyncPlan)&&!project(flow,oldPackets,asyncPlan)&&
            !project(flow,packets,Schedule::Rebuild(SIZE_MAX,7,1,1,1,true))&&
            !project(flow,packets,Schedule::Rebuild(std::nullopt,7,1,1,1,true)),
            "mixed phase, stale packet revision, overflow and missing input");
    size_t phaseRequests;bool phaseValid=true;
    {observation::Scope refuse(0);
      for(int q=0;q<8;++q)phaseValid&=project(flow,packets,asyncPlan).has_value();
      phaseRequests=observation::Snapshot().attempts;}
    Require(phaseValid&&!phaseRequests,"passive phase pricing");
    out["phase"]={{"previous",*priorNodes},{"keys",total->keys},{"nodes",total->nodes},
      {"bytes",total->bytes},{"calls",total->calls},{"allocations",phaseRequests},
      {"increments",{nearLimit->keys,derived->keys,drain->nodes-*priorNodes,withSchedule->records.keys,lit->keys}},
      {"attempts",{nearLimit->calls,derived->calls,drain->calls,withSchedule->records.calls,lit->calls}}};
    const auto syncPlan=Schedule::Rebuild(3,std::nullopt,1,1,-1,false);
    Require(syncPlan.Upper()->rebuild==1&&!syncPlan.resident_scan&&
            Schedule::Rebuild(2,7,0,0,0,true).Upper()->rebuild==0&&
            Schedule::Rebuild(2,7,0,0,-1,true).Upper()->rebuild==2&&
            !packets.Upper(tick,Schedule::Rebuild(std::nullopt,7,1,1,1,true))&&
            !packets.Upper(tick,Schedule::Rebuild(3,std::nullopt,1,1,1,true))&&
            !packets.Upper(tick,Schedule::Rebuild(SIZE_MAX,7,1,1,1,true)),
            "zero explicit sync, implicit floor, missing or overflowed inputs");
    Schedule accumulated;
    for(int n=0;n<Budget::Passes(true);++n)
      accumulated.Include(Pass::Sync,300,Budget::Warmup(true,2));
    Require(accumulated.Upper()->rebuild==64&&packets.Upper(create,accumulated)&&
            DirtyRemeshScanCap(INT_MAX)==INT_MAX&&DirtyRemeshScanCap(INT_MIN)==48&&
            Schedule::Horizontal({INT_MAX,0,INT_MIN},{INT_MIN,0,INT_MAX})==INT_MAX&&
            Schedule::Axis(INT_MIN,INT_MAX)==INT_MAX&&ChunkRepairAxisDistance(INT_MIN,INT_MAX)==4294967295LL,
            "warmup multiplicity, signed coordinate and scan arithmetic");
    Schedule captured;
    size_t schedule_allocations;
    bool stopped=false;
    {observation::Scope refuse(0);Schedule::Scope monitor(captured);
      Schedule::Walk walk(Pass::Remesh,2);
      stopped=walk.Next()&&walk.Next()&&!walk.Next();
      schedule_allocations=observation::Snapshot().attempts;}
    Require(stopped&&!schedule_allocations&&captured.Upper()->schedule==2&&!Schedule::witness,
            "retained visits consume the bounded walk without allocation");
    const auto capture=asyncPlan.CaptureUpper(1,UMeshCaptureWorker::kMaxOutstanding,8);
    Require(capture&&capture->drains==1470&&capture->commits==11760&&capture->retries==192&&
            !asyncPlan.CaptureUpper(UINT64_MAX,64,8)&&!asyncPlan.CaptureUpper(1,0,8)&&
            !asyncPlan.CaptureUpper(1,UINT64_MAX,8)&&
            Schedule::Limit(Pass::Held,384)==8&&Schedule::Limit(Pass::Held,1)==1,
            "capture nested drain/retry limits and independent held refresh");
    out["capture_bounds"]={{"drains",capture->drains},{"commits",capture->commits},{"retries",capture->retries}};
    out["schedule_domain"]={{"passes",asyncPlan.visits},{"resident",asyncPlan.resident_scan},
        {"prune",work->prune},{"attempts",work->schedule},{"rebuild",work->rebuild},
        {"keys",withSchedule->records.keys},{"calls",withSchedule->records.calls},
        {"bytes",withSchedule->records.bytes},{"create_builds",accumulated.Upper()->rebuild}};
    constexpr std::array<unsigned,14> expected{0,0,6,4,6,1,0,1,0,2,5,0,0,0};
    static_assert(Domain::End-Domain::First==expected.size());
    Json rows=Json::array();
    for(size_t i=0;i<expected.size();++i)
    {
      const auto cell=Cell(Domain::First+i);
      const auto limit=initial.Upper(cell,coord);
      Require(limit&&limit->calls==expected[i]&&limit->keys==(i==10?5u:unsigned(expected[i]!=0))&&
              limit->bytes==304*(limit->keys+1),"callback slot projection");
      rows.push_back({{"cell",size_t(cell)},{"calls",limit->calls},{"keys",limit->keys},{"bytes",limit->bytes}});
    }
    const auto corner=initial.Upper(Cell::FirstCoverage,{INT_MIN,0,INT_MAX});
    const auto edge=initial.Upper(Cell::FirstCoverage,{0,INT_MAX,INT_MIN});
    const auto zero=initial.Upper(Cell::FaceMask,coord,0);
    Require(corner&&corner->keys==3&&edge&&edge->keys==4&&zero&&!zero->calls&&
            !initial.Upper(Cell::Load,coord)&&!initial.Upper(Cell::Count,coord),"signed corner, edge, empty mask, unsupported slot");
    auto bad=initial;bad.mesh_epoch=UINT64_MAX;Require(!bad.Upper(Cell::SoftHeld,coord),"exhausted epoch");
    bad=initial;bad.predecessor.reserved_nodes=SIZE_MAX/304-2;
    bad.predecessor.live_nodes=bad.predecessor.reserved_nodes;
    bad.predecessor.declarations[0]=bad.predecessor.reserved_nodes;
    Require(bad.predecessor.TypedNodesUpper()&&!bad.Upper(Cell::FirstCoverage,coord),"checked sentinel and five-key overflow");
    bool valid=true;size_t allocations=0;
    {observation::Scope refuse(0);
      for(int i=0;i<8;++i)valid&=initial.Same(read())&&read().Upper(Cell::FirstCoverage,coord).has_value();
      allocations=observation::Snapshot().attempts;}
    Require(valid&&!allocations,"passive callback reads");
    out["coordinator_domain"]={{"rows",rows},{"corner",corner->keys},{"edge",edge->keys},{"allocations",allocations}};
    Require(world.GetMeshService().GetCache().HoldSoftDeferFirstMesh(coord),"actual installed coordinator Hold callback");
    Require(!deliverySource.Same(Delivery::Read(world))&&!initial.Same(read())&&store.GetAllocationSnapshot().live_bytes==
            initial.Upper(Cell::SoftHeld,coord)->bytes,"actual held record and intent coalesce");
    const auto born=store.ReadBirthSource();const auto &origin=born.producer.View();
    Require(intact(world)&&born.ProducerAttemptsUpper()==1&&store.IsProducerSourceCurrent(born)&&
      origin.kind==ColumnRecordProducerKind::CoordinatorSoftHeld&&origin.world==&world&&
      origin.owner==&world.Streaming->GetEmergeCoordinator()&&origin.input&&origin.position==coord&&
      origin.frame==world.GetStreamingFrameEpoch()&&origin.input_revision==born.input_revision,
      "actual E01 source binds coordinator invocation");
    pass("K01",{{"actual_callback",true},{"passive_requests",queries(store,true,true)},{"queries_per_state",8}});
    UWorld foreign(nullptr,nullptr);prepare(foreign);foreign.GetMeshService().GetCache().HoldSoftDeferFirstMesh(coord);
    Require(!coordinator.ReadRecordDomain(foreign).installed,"foreign world binding");
    const auto fs=foreign.ColumnRecords.ReadBirthSource();Json rejected=Json::array();
    const auto reject=[&](const char *name,auto mutate){auto changed=born;mutate(changed);
      Require(!store.IsProducerSourceCurrent(changed)&&store.ReadBirthSource().Same(born)&&intact(world),"coordinator forged context rejected without changing accepted source/data");rejected.push_back(name);};
    reject("store",[&](auto &s){s.store=&foreign.ColumnRecords;});reject("world",[&](auto &s){s.world=&foreign;});
    reject("manager",[&](auto &s){s.manager=&foreign.BlockWorld.GetChunkManager();});reject("clock",[&](auto &s){s.clock=fs.clock;});
    reject("frame",[](auto &s){++s.frame;});reject("input_revision",[](auto &s){++s.input_revision;});
    reject("epoch",[](auto &s){++s.epoch;});reject("revision",[](auto &s){++s.revision;});
    reject("missing_cell",[](auto &s){s.covered&=~1u;});reject("bound",[](auto &s){s.bound=false;});
    reject("overflow",[](auto &s){s.overflow=true;});reject("missing_producer",[](auto &s){s.producer={};});
    reject("foreign_actual_owner",[&](auto &s){s.producer=fs.producer;});reject("producer_count",[](auto &s){++s.producer_declarations;});
    reject("last_valid",[](auto &s){s.last_producer_valid=false;});reject("column",[](auto &s){++s.last.column.x;});
    reject("input_value",[](auto &s){s.last.value^=1;});reject("secondary",[](auto &s){++s.last.secondary;});
    reject("priority",[](auto &s){++s.last.priority;});reject("scan_scope",[](auto &s){s.last.scan_full_focus=!s.last.scan_full_focus;});
    reject("work_epoch",[](auto &s){++s.last.epoch;});reject("live_nodes",[](auto &s){++s.live_nodes;});
    reject("declaration_count",[](auto &s){++s.declarations[0];});Require(rejected.size()==23,"fixed23 context controls");
    pass("K02",{{"rejected",rejected},{"accepted_source_unchanged",true}});
    const auto previous=read();
    const auto retainedSource=world.ReadWorldRecordDomain(1);
    const auto retainedFlow=executor.ReadRecordDomain(world,1,coord,1);
    const auto retainedGpu=coordinator.ReadGpuRecordDomain(world);
    const auto retainedLight=ColumnRelightInstallDomain::Read(world);
    const auto afterBirth=[&]{return ColumnRecordPhase::Upper(store,retainedSource,retainedFlow,
      6,retainedGpu,tick,asyncPlan,retainedLight,world,executor,3);};
    const auto joined=afterBirth();
    Require(joined&&joined->retained==1&&joined->bytes==304*(joined->keys+2)&&
            !project(flow,packets,asyncPlan),"one retained predecessor after real callback");
    out["phase"]["after_birth"]={{"retained",joined->retained},{"keys",joined->keys},{"bytes",joined->bytes}};
    {
      using Driver=ColumnStreamingDriver;
      using Series=ColumnRecordPhase::Sequence;
      static_assert(Driver::BaseApply(INT_MAX,INT_MAX)==16&&Driver::BaseApply(INT_MIN,INT_MIN)==4);
      static_assert(Driver::BaseApply(20,4)==10&&Driver::BaseApply(1,2)==4);
      static_assert(Driver::HasGpuWork(UINT64_MAX,1)&&Driver::HasGpuWork(0,UINT64_MAX)&&
                    !Driver::HasGpuWork(0,0));
      constexpr auto largest=Driver::Upper(INT_MAX,true,INT_MAX);
      constexpr auto smallest=Driver::Upper(INT_MIN,true,INT_MIN);
      static_assert(largest.light_attempts==22ull*INT_MAX&&largest.light_drains==uint64_t(INT_MAX)+2);
      static_assert(smallest.light_attempts==26&&smallest.rounds==1);
      unsigned stopped=0;
      const int prefix=Driver::Run(INT_MAX,[]{return true;},[&]{++stopped;},
          [&]{stopped*=2;},[&]{++stopped;});
      Require(prefix==1&&stopped==3,"first round survives deadline");
      const auto initialSource=store.ReadBirthSource();
      Series series(initialSource,2),missingPart(initialSource,1),overflowSeries(initialSource,1);
      Require(!series.Finish(store)&&!missingPart.Include(initialSource,std::nullopt,store)&&
          !missingPart.Finish(store),"incomplete driver sequence");
      auto excess=*joined;excess.nodes=UINT64_MAX;excess.keys=UINT64_MAX-excess.retained;
      Require(!overflowSeries.Include(initialSource,excess,store),"driver byte overflow");
      Json history=Json::array();
      int order=0;
      ColumnRecordBirthSource beforeRound;
      std::optional<ColumnRecordPhase::Limits> quote;
      const int rounds=Driver::Run(2,[]{return false;},[&]{
        Require(order%3==0,"prepare before queues");
        beforeRound=store.ReadBirthSource();++order;
      },[&]{
        Require(order%3==1,"async before mesh");
        quote=ColumnRecordPhase::Upper(store,world.ReadWorldRecordDomain(1),
          executor.ReadRecordDomain(world,1,coord,1),6,coordinator.ReadGpuRecordDomain(world),
          tick,asyncPlan,ColumnRelightInstallDomain::Read(world),world,executor,Driver::TickApply);
        Require(quote.has_value(),"fresh round budget");++order;
      },[&]{
        Require(order%3==2,"mesh after async");
        const glm::ivec3 position(10+order,0,0);
        Require(world.GetMeshService().GetCache().HoldSoftDeferFirstMesh(position)&&
                series.Include(beforeRound,quote,store),"actual distinct held columns");
        history.push_back({{"before",quote->retained},{"after",store.Size()},
                           {"keys",quote->keys},{"calls",quote->calls}});
        ++order;
      });
      const auto combined=series.Finish(store);
      Require(rounds==2&&order==6&&combined&&combined->retained==1&&store.Size()==3&&
              combined->nodes==combined->keys+1,"retention across fresh driver rounds");
      Series staleSeries(initialSource,1);
      Require(!staleSeries.Include(beforeRound,quote,store),"intervening owner change");
      out["driver"]={{"rounds",history},{"calls",combined->calls},{"nodes",combined->nodes},
        {"bytes",combined->bytes},{"prefix",prefix},{"max_attempts",largest.light_attempts},
        {"min_attempts",smallest.light_attempts},{"entry_drains",largest.light_drains}};
    }
    world.AdvanceStreamingFrameEpoch();
    Require(!afterBirth()&&!previous.Same(read()),"frame change");Require(!store.IsProducerSourceCurrent(born),"actual frame advance invalidates old E01 source");
    const glm::ivec3 next(1,0,0);world.BlockWorld.SetBlock(next*16+block,8);
    world.GetMeshService().GetCache().HoldSoftDeferFirstMesh(next);const auto current=store.ReadBirthSource();
    Require(store.IsProducerSourceCurrent(current),"new actual callback binds current frame/input");
    world.BlockWorld.SetBlock(data+glm::ivec3(1,0,0),8);Require(!store.IsProducerSourceCurrent(current),"actual voxel mutation invalidates old E01 source");
    pass("K03",{{"actual_frame_input_invalidation",true}});
    UWorld receiver(nullptr,nullptr);prepare(receiver);receiver.ColumnRecords.GetOrCreate(key,fs.producer);
    Require(intact(receiver)&&receiver.ColumnRecords.Find(key)&&!receiver.ColumnRecords.ReadBirthSource().ProducerAttemptsUpper().has_value(),"real foreign coordinator producer retains node/data but not qualification");
    const auto foreign_queries=queries(receiver.ColumnRecords,true,false);
    UWorld missing(nullptr,nullptr);prepare(missing);missing.ColumnRecords.GetOrCreate(key);
    Require(intact(missing)&&!missing.ColumnRecords.ReadBirthSource().ProducerAttemptsUpper().has_value(),"missing actual source not semantic zero");
    pass("K04",{{"foreign_requests",foreign_queries},{"missing_requests",queries(missing.ColumnRecords,true,false)}});
    Json guards=Json::array();
    for(unsigned mode=0;mode<12;++mode){UWorld w(nullptr,nullptr);prepare(w);std::shared_ptr<const uint64_t> exhausted;
      auto kind=ColumnRecordProducerKind::CoordinatorSoftHeld;
      if(mode==0)CallbackRootSourceProbe::PrepareCoordinatorEvents(w,false);
      if(mode==0)Require(!w.Streaming->GetEmergeCoordinator().ReadRecordDomain(w).installed,"disabled policy");
      if(mode==2)w.ColumnRecords.Birth.world=&foreign;
      if(mode==3)w.ColumnRecords.Birth.manager=&foreign.BlockWorld.GetChunkManager();
      if(mode==4)w.ColumnRecords.Birth.frame=nullptr;
      if(mode==5)w.StreamingFrameEpoch=UINT64_MAX;
      if(mode==6)w.ColumnRecords.Birth.clock.reset();
      if(mode==7){exhausted=std::make_shared<const uint64_t>(UINT64_MAX);w.ColumnRecords.Birth.clock=exhausted;}
      if(mode==8)w.ColumnRecords.Birth.revision=0;
      if(mode==9)w.ColumnRecords.Birth.revision=UINT64_MAX;
      if(mode==10)w.ColumnRecords.Birth.overflow=true;
      if(mode==11)kind=ColumnRecordProducerKind::FlowWorldIntent;
      bool rejected_guard=true;size_t requests;const auto before=w.ColumnRecords.GetAllocationSnapshot().live_bytes;
      {observation::Scope refuse(0);for(int n=0;n<8;++n){const auto producer=CallbackRootSourceProbe::CoordinatorProducer(mode==1?foreign:w,w,coord,kind);
        rejected_guard&=producer.View().kind==ColumnRecordProducerKind::Unknown;}
        requests=observation::Snapshot().attempts;}
      Require(rejected_guard&&requests==0&&intact(w)&&w.ColumnRecords.GetAllocationSnapshot().live_bytes==before,"actual coordinator factory guard rejects without source/data allocation");
      guards.push_back({{"mode",mode},{"rejected",true},{"query_requests",requests}});
    }pass("K05",{{"factory_states",guards},{"queries_per_state",8}});
    ColumnRecordBirthSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);prepare(*replaced);
    replaced->GetMeshService().GetCache().HoldSoftDeferFirstMesh(coord);expired=replaced->ColumnRecords.ReadBirthSource();
    const auto *address=&*replaced;replaced.reset();Require(expired.clock.expired()&&!expired.Known(),"real coordinator source expires without strong world pin");
    bool okay=true;size_t requests;{observation::Scope refuse(0);for(int n=0;n<8;++n)okay&=!expired.Known()&&!expired.ProducerAttemptsUpper().has_value()&&!expired.NodeBytesUpper().has_value();requests=observation::Snapshot().attempts;}
    replaced.emplace(nullptr,nullptr);Require(okay&&requests==0&&&*replaced==address&&!replaced->ColumnRecords.IsProducerSourceCurrent(expired),"expired8 queries and same-address replacement reject old source");replaced.reset();
    pass("K06",{{"actual_destruction_and_replacement",true},{"expired_query_requests",requests}});
    {
      using Direct=ColumnDirectFlow;
      UWorld local(nullptr,nullptr);prepare(local);
      auto &records=local.GetColumnRecords();
      const auto start=records.ReadBirthSource();
      UColumnFlowExecutor consumer;consumer.BindDecideWorld(&local);
      const auto price=Direct::Read(local,start,coord);
      const auto signedBand=Direct::Project(start,1,coord,-17,16);
      Require(price&&signedBand&&signedBand->cells==25&&signedBand->slices==4&&
              signedBand->lanes[Direct::Ownership]==300&&signedBand->lanes[Direct::VoidNote]==100&&
              !Direct::Project(start,INT_MAX,coord,0,1)&&!Direct::Project(start,1,coord,1,0)&&
              !Direct::Project(start,20000,coord,INT_MIN,INT_MAX)&&
              !Direct::Read(world,start,coord),"focus cells, signed Y, invalid or unsupported source");
      Direct::Witness observed;
      {Direct::Scope watch(observed);
        Direct::Begin(local,coord);
        for(int i=0;i<2;++i)
          Direct::Submit(Direct::Single,consumer,local,key,ColumnWorkKind::FirstMesh,120);
      }
      const auto existing=records.ReadBirthSource();
      Require(observed.valid&&observed.requests[Direct::Single]==2&&records.Size()==1&&
              existing.ProducerAttemptsUpper()&&*existing.ProducerAttemptsUpper()<=6&&
              !Direct::Read(local,start,coord),"same-key repeated intent and current source");
      consumer.SetColumnJobStage(local,key,ColumnJobStage::Meshing);
      Require(records.GetFlowJobStage(key)==ColumnJobStage::Meshing,"real stage before retirement");
      consumer.ForgetColumnWork({9,9});
      const auto absent=records.ReadBirthSource();
      Require(absent.Same(existing),"absent retirement skips store writes");
      consumer.ForgetColumnWork(key);
      const auto retired=records.ReadBirthSource();
      Require(retired.ProducerAttemptsUpper()&&retired.TypedNodesUpper()==1&&
              retired.Same(existing)&&*retired.ProducerAttemptsUpper()==1&&
              records.GetFlowJobStage(key)==ColumnJobStage::Absent,"existing retirement reuses node");
      const auto lowBand=IdleLightBand::Read(INT_MIN/CHUNK_SIZE,INT_MIN,INT_MAX,true,INT_MIN);
      const auto highBand=IdleLightBand::Read(INT_MAX/CHUNK_SIZE,INT_MIN,INT_MAX,true,INT_MAX);
      const auto normalBand=IdleLightBand::Read(0,-128,47,true,0);
      Require(lowBand&&lowBand->low==INT_MIN&&highBand&&highBand->high==INT_MAX&&
              normalBand&&normalBand->low==-64&&normalBand->high==47&&
              !IdleLightBand::Read(INT_MAX,-128,47,true,0)&&
              !IdleLightBand::Read(0,1,-1,false,0)&&
              !IdleLightBand::Distance({INT_MAX,0},{INT_MIN,0,0},INT_MAX)&&
              !IdleLightBand::Distance({INT_MIN,0},{INT_MIN,0,0},0)&&
              IdleLightBand::Distance({-3,1},{0,0,1},3)==3&&
              IdleLightBand::ShortRange(-32,32)&&!IdleLightBand::ShortRange(INT_MIN,INT_MAX),
              "checked idle region and distance");
      local.NotePendingLightBeforeMesh(coord,0,15,"idle-range");
      const bool pending=local.IsPendingLightBeforeMesh(key);
      local.ProceduralTemplate.AsyncRelight=false;
      Require(pending&&!local.DrainIdleFocusPendingLight({0,INT_MIN,0},1,1)&&
              !local.DrainIdleFocusPendingLightSync({0,INT_MAX,0},1,1)&&
              local.IsPendingLightBeforeMesh(key),"unrepresentable idle focus retains pending owner");
      out["idle"]={{"min",lowBand->low},{"max",highBand->high},{"normal",{normalBand->low,normalBand->high}},
                   {"retained",local.IsPendingLightBeforeMesh(key)}};
      out["direct_control"]={{"lanes",signedBand->lanes},{"keys",signedBand->keys},
        {"calls",signedBand->calls},{"bytes",signedBand->bytes},{"before",start.live_nodes},
        {"submitted",*existing.ProducerAttemptsUpper()},{"missing",*absent.ProducerAttemptsUpper()},
        {"retired",*retired.ProducerAttemptsUpper()},{"retained",retired.live_nodes}};
    }
    out["status"]="PASS_SCOPED_B05_COORDINATOR_CONTEXTS_REQUIRES_C06_JOIN_AND_C08";
  }catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
