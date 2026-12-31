#pragma once
#include "Test/WorldStorageLayout.h"
#include "World/Streaming/DirtyRelightDomain.h"
#include "Test/BoundaryProjectionFixture.h"
#include "World/Streaming/BoundaryOwnerDomain.h"
#include "World/Streaming/ColumnRelitRecordDomain.h"
#include "World/Streaming/ColumnWorldRecordDomain.h"
#include "Test/ColumnFlowActualWriterFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunFlowSourceContexts(const std::filesystem::path &report)
{
  (void)report;
  Json out={{"schema","column-flow-source-contexts-b04.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"B04_complete",false},{"M04_complete",false},{"N14_complete",false},
    {"whole_N_qualified",false},{"full_supported_ABI_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 data(1000,1,-1000);const glm::ivec2 key(-20,30);
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);w.BlockWorld.SetBlock(data,8);};
    const auto item_for=[&](glm::ivec2 col){ColumnWorkItem i{};i.column=col;i.kind=ColumnWorkKind::FirstMesh;
      i.cy=-3;i.priority=71;i.scan_full_focus=true;return i;};
    const auto epoch=[](UWorld &w){return w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();};
    const auto intact=[&](UWorld &w,const ColumnWorkItem &i){const auto *r=w.ColumnRecords.FindFlowIntents(i.column,epoch(w));
      if(!r)return false;const auto &v=r->flow_intent[static_cast<size_t>(i.kind)];
      return w.BlockWorld.GetBlock(data)==8&&v.pending&&v.cy==i.cy&&v.priority==i.priority&&v.scan_full_focus==i.scan_full_focus;};
    const auto queries=[&](UColumnRecordStore &store,bool common,bool semantic){
      const auto before=store.ReadBirthSource();auto stale=before;stale.revision=before.revision==UINT64_MAX?0:before.revision+1;
      const auto clock=before.clock.lock();const auto refs=clock.use_count();size_t attempts=SIZE_MAX;bool okay=true;
      {observation::Scope refuse(0);for(int n=0;n<8;++n){const auto s=store.ReadBirthSource();
        okay&=s.Same(before)&&s.Known()==common&&s.ProducerAttemptsUpper().has_value()==semantic&&
          store.IsProducerSourceCurrent(s)==semantic&&!store.IsProducerSourceCurrent(stale)&&clock.use_count()==refs;}
        attempts=observation::Snapshot().attempts;}
      Require(okay&&attempts==0&&clock.use_count()==refs,"eight passive source/context reads allocate0 and preserve strong owners");return attempts;};
    UWorld world(nullptr,nullptr);configure(world);UColumnFlowExecutor flow;const auto item=item_for(key);
    flow.EnqueueForWorld(world,item);auto &store=world.ColumnRecords;const auto born=store.ReadBirthSource();const auto &p=born.producer.View();
    const auto protocol=ColumnRecordProducerProtocol::FlowItem(item,epoch(world),store.GetFlowIntentGeneration());
    Require(intact(world,item)&&born.ProducerAttemptsUpper()==1&&store.IsProducerSourceCurrent(born)&&
      p.kind==ColumnRecordProducerKind::FlowWorldIntent&&p.world==&world&&p.owner==&flow&&p.input==&item&&
      p.position==glm::ivec3(key.x,item.cy,key.y)&&p.epoch==epoch(world)&&p.incarnation==store.GetFlowIntentGeneration()&&
      p.frame==world.GetStreamingFrameEpoch()&&p.input_revision==born.input_revision&&p.protocol==protocol.value&&p.items==1,
      "actual F04 immutable invocation binds real executor/input/context");
    const auto active_queries=queries(store,true,true);pass("K01",{{"actual_F04_source",true},{"data_and_exact_intent",true},{"query_requests",active_queries},{"queries_per_state",8}});

    UWorld foreign(nullptr,nullptr);configure(foreign);UColumnFlowExecutor foreign_flow;const auto fi=item_for(key);
    foreign_flow.EnqueueForWorld(foreign,fi);const auto foreign_source=foreign.ColumnRecords.ReadBirthSource();
    Json rejected=Json::array();
    const auto reject=[&](const char *name,auto mutate){auto changed=born;mutate(changed);
      Require(!store.IsProducerSourceCurrent(changed)&&store.ReadBirthSource().Same(born)&&intact(world,item),
        "forged source cannot bind current real store/executor/input");rejected.push_back(name);};
    reject("store",[&](auto &s){s.store=&foreign.ColumnRecords;});
    reject("world",[&](auto &s){s.world=&foreign;});
    reject("manager",[&](auto &s){s.manager=&foreign.BlockWorld.GetChunkManager();});
    reject("clock",[&](auto &s){s.clock=foreign_source.clock;});
    reject("frame",[](auto &s){++s.frame;});reject("input_revision",[](auto &s){++s.input_revision;});
    reject("physical_store_epoch",[](auto &s){++s.epoch;});reject("declaration_revision",[](auto &s){++s.revision;});
    reject("missing_cell",[](auto &s){s.covered&=~1u;});reject("bound",[](auto &s){s.bound=false;});
    reject("overflow",[](auto &s){s.overflow=true;});reject("missing_producer",[](auto &s){s.producer={};});
    reject("foreign_actual_producer",[&](auto &s){s.producer=foreign_source.producer;});
    reject("producer_count",[](auto &s){++s.producer_declarations;});reject("last_valid",[](auto &s){s.last_producer_valid=false;});
    reject("column",[](auto &s){++s.last.column.x;});reject("kind",[](auto &s){s.last.value^=1;});
    reject("cy",[](auto &s){++s.last.secondary;});reject("priority",[](auto &s){++s.last.priority;});
    reject("scan_scope",[](auto &s){s.last.scan_full_focus=!s.last.scan_full_focus;});
    reject("work_epoch",[](auto &s){++s.last.epoch;});reject("live_nodes",[](auto &s){++s.live_nodes;});
    reject("declaration_count",[](auto &s){++s.declarations[1];});
    Require(rejected.size()==23,"fixed complete23 context forgeries");pass("K02",{{"rejected_contexts",rejected},{"data_and_source_unchanged",true}});

    world.AdvanceStreamingFrameEpoch();Require(!store.IsProducerSourceCurrent(born),"actual next frame rejects old snapshot");
    const auto next=item_for({-21,31});flow.EnqueueForWorld(world,next);const auto after_frame=store.ReadBirthSource();
    Require(store.IsProducerSourceCurrent(after_frame)&&after_frame.producer.View().frame==world.GetStreamingFrameEpoch(),"new actual invocation binds current frame");
    world.BlockWorld.SetBlock(data+glm::ivec3(1,0,0),8);Require(!store.IsProducerSourceCurrent(after_frame),"actual block/input mutation rejects old snapshot");
    const auto newest=item_for({-22,32});flow.EnqueueForWorld(world,newest);const auto after_input=store.ReadBirthSource();
    Require(store.IsProducerSourceCurrent(after_input)&&after_input.producer.View().input_revision==after_input.input_revision,"actual new source binds changed input");
    store.Erase(key);store.NoteFlowIntent(item,epoch(world),born.producer);const auto reused=store.ReadBirthSource();
    Require(reused.Known()&&!reused.ProducerAttemptsUpper().has_value()&&!reused.last_producer_valid&&intact(world,item),"actual old immutable origin cannot qualify same-key new declaration");
    const auto reused_queries=queries(store,true,false);store.Clear();const auto cleared=store.ReadBirthSource();
    Require(!store.IsProducerSourceCurrent(reused)&&cleared.ProducerAttemptsUpper()==0&&store.IsProducerSourceCurrent(cleared)&&
      store.Size()==0&&store.GetAllocationSnapshot().live_bytes==304&&world.BlockWorld.GetBlock(data)==8,
      "actual node retirement resets declaration interval,not resident data or future producer envelope");
    const auto empty_queries=queries(store,true,true);pass("K03",{{"actual_frame_input_invalidation",true},{"new_current_invocations",true},
      {"same_key_old_origin_rejected_data_retained",true},{"unknown_query_requests",reused_queries},{"actual_clear_interval_and_data",true},{"empty_query_requests",empty_queries}});

    UWorld receiver(nullptr,nullptr);configure(receiver);receiver.ColumnRecords.NoteFlowIntent(item,epoch(receiver),born.producer);
    const auto foreign_received=receiver.ColumnRecords.ReadBirthSource();
    Require(intact(receiver,item)&&foreign_received.Known()&&!foreign_received.ProducerAttemptsUpper().has_value()&&!foreign_received.last_producer_valid,
      "real foreign-world origin never qualifies semantic zero or removes data");
    const auto foreign_queries=queries(receiver.ColumnRecords,true,false);
    UWorld missing(nullptr,nullptr);configure(missing);missing.ColumnRecords.NoteFlowIntent(item,epoch(missing));
    const auto absent=missing.ColumnRecords.ReadBirthSource();Require(intact(missing,item)&&absent.Known()&&!absent.ProducerAttemptsUpper().has_value(),"real default source remains unknown despite physical data");
    const auto missing_queries=queries(missing.ColumnRecords,true,false);pass("K04",{{"actual_foreign_origin_rejected",true},{"actual_missing_origin_unknown",true},
      {"data_and_intent_retained",true},{"foreign_query_requests",foreign_queries},{"missing_query_requests",missing_queries}});

    {
      UWorld w(nullptr,nullptr);configure(w);UColumnFlowExecutor consumer;consumer.BindDecideWorld(&w);consumer.EnqueueForWorld(w,item);
      ColumnWorkItem old_ticket;Require(consumer.Scheduler().GetLiveTicket(key,old_ticket),"actual initial executable ticket");
      consumer.SetColumnJobStage(w,key,ColumnJobStage::Meshing);const auto generation=w.ColumnRecords.GetFlowIntentGeneration();
      consumer.Clear();Require(w.ColumnRecords.GetFlowIntentGeneration()>generation&&w.ColumnRecords.Find(key)&&
        !w.ColumnRecords.FindFlowIntents(key,epoch(w))&&w.ColumnRecords.GetFlowJobStage(key)==ColumnJobStage::Absent&&
        consumer.Scheduler().LiveCount()==0&&w.BlockWorld.GetBlock(data)==8,"normal Flow Clear retires executable domain without erasing physical data");
      consumer.BindDecideWorld(&w);const auto new_item=item_for({-23,33});consumer.EnqueueForWorld(w,new_item);
      const auto s=w.ColumnRecords.ReadBirthSource();ColumnWorkItem current;
      Require(s.producer.View().incarnation==w.ColumnRecords.GetFlowIntentGeneration()&&s.producer.View().epoch==epoch(w)&&
        consumer.Scheduler().GetLiveTicket(new_item.column,current)&&current.generation>old_ticket.generation&&
        !w.ColumnRecords.FindFlowIntents(new_item.column,epoch(w)+1),"real new source/ticket uses current generation/epoch;wrong epoch lookup rejects");
      consumer.RetireWorld(&w);Require(consumer.Scheduler().LiveCount()==0&&!w.ColumnRecords.FindFlowIntents(new_item.column,epoch(w)),"actual retire invalidates new domain");
      pass("K05",{{"actual_clear_and_rebind",true},{"physical_data_retained",true},{"wrong_epoch_rejected",true},
        {"old_ticket_generation",old_ticket.generation},{"new_ticket_generation",current.generation},{"actual_retire",true}});
    }
    Json exhausted=Json::array();
    for(unsigned mode=0;mode<4;++mode)
    {
      UWorld w(nullptr,nullptr);configure(w);UColumnFlowExecutor producer;
      if(mode==0)w.StreamingFrameEpoch=UINT64_MAX;
      if(mode==1)w.ColumnRecords.Birth.revision=UINT64_MAX;
      if(mode==2)w.ColumnRecords.FlowIntentGeneration=UINT64_MAX;
      if(mode==3)w.ColumnRecords.FlowIntentGeneration=0;
      producer.EnqueueForWorld(w,item);const auto s=w.ColumnRecords.ReadBirthSource();
      Require(intact(w,item)&&!s.ProducerAttemptsUpper().has_value()&&!w.ColumnRecords.IsProducerSourceCurrent(s),"actual exhausted context keeps data but cannot qualify semantic source");
      if(mode==1)Require(w.ColumnRecords.Birth.revision==UINT64_MAX,"exhausted declaration revision never wraps");
      const auto n=queries(w.ColumnRecords,mode>=2,false);exhausted.push_back({{"mode",mode},{"data_and_intent_retained",true},{"semantic_known",false},{"query_requests",n}});
    }
    UColumnRecordStore unbound;const auto unbound_empty=queries(unbound,false,false);unbound.GetOrCreate(key);
    Require(unbound.GetAllocationSnapshot().live_bytes==608&&!unbound.ReadBirthSource().Known()&&!unbound.ReadBirthSource().ProducerAttemptsUpper().has_value(),"real unbound physical node is not world producer source");
    const auto unbound_node=queries(unbound,false,false);pass("K06",{{"actual_exhausted_states",exhausted},{"unbound_empty_query_requests",unbound_empty},{"unbound_node_query_requests",unbound_node},{"unbound_not_supported_zero",true}});

    ColumnRecordBirthSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);configure(*replaced);
    {UColumnFlowExecutor producer;producer.EnqueueForWorld(*replaced,item);expired=replaced->ColumnRecords.ReadBirthSource();}
    const auto *address=&*replaced;replaced.reset();Require(expired.clock.expired()&&!expired.Known()&&!expired.ProducerAttemptsUpper().has_value(),"actual destruction expires borrowed source without strong world pin");
    size_t expired_requests=SIZE_MAX;bool expired_ok=true;
    {observation::Scope refuse(0);for(int n=0;n<8;++n)expired_ok&=!expired.Known()&&!expired.AttemptsUpper().has_value()&&
      !expired.ProducerAttemptsUpper().has_value()&&!expired.NodeBytesUpper().has_value();expired_requests=observation::Snapshot().attempts;}
    Require(expired_ok&&expired_requests==0,"eight expired queries allocate0 without dereferencing old input/world");
    replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&!replaced->ColumnRecords.IsProducerSourceCurrent(expired),"actual same-address replacement cannot bind old source");replaced.reset();
    pass("K07",{{"actual_destruction_expires",true},{"same_address_replacement_rejected",true},{"expired_query_requests",expired_requests},{"queries_per_state",8}});

    {
      UWorld w(nullptr,nullptr);configure(w);
      UColumnFlowExecutor consumer;
      const glm::ivec3 center(0),edge(INT_MAX,0,INT_MIN);
      Require(!consumer.ReadRecordDomain(w,1,center,1).Upper(),"unbound executor");
      consumer.BindDecideWorld(&w);
      const auto read=[&](int n){return consumer.ReadRecordDomain(w,n,center,1);};
      const auto valid=[&](const ColumnFlowRecordDomain &s){
        return consumer.IsRecordDomainCurrent(w,1,center,1,s);};
      const auto before=read(1);
      Require(valid(before)&&!consumer.IsRecordDomainCurrent(foreign,1,center,1,before),
              "current world only");
      const std::array<int,8> requests{INT_MIN,-1,0,1,2,3,4,INT_MAX};
      const std::array<int,8> expected{0,0,0,4,8,12,16,16};
      Json rows=Json::array();
      for(size_t i=0;i<requests.size();++i)
      {
        const auto n=requests[i];
        const auto source=read(n);
        const auto limits=source.Upper();
        const uint64_t probes=expected[i],dispatch=std::min<uint64_t>(probes,std::max(0,n));
        Require(limits&&limits->probes==probes&&limits->dispatches==dispatch&&
                limits->truth==9&&limits->stage==9+dispatch&&limits->work==dispatch&&
                limits->enqueue==257&&limits->transfer==257+2*probes&&
                limits->calls==532+2*probes+2*dispatch&&limits->bytes==304*(11+probes),
                "replay, promotion, preparation, transfer and stage bounds");
        Require(consumer.DrainBudget(w,n,center,1)==0,"empty drain at signed request limits");
        rows.push_back({{"requested",n},{"probes",limits->probes},{"calls",limits->calls}});
      }
      bool passive=true;size_t allocations=0;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)passive&=valid(before)&&valid(read(1));
        allocations=observation::Snapshot().attempts;}
      Require(passive&&!allocations,"passive drain and stage reads");
      auto changed=before;++changed.generation;Require(!valid(changed),"generation");
      changed=before;++changed.mesh_epoch;Require(!valid(changed),"mesh epoch");
      changed=before;changed.scheduler=&flow.Scheduler();Require(!valid(changed),"scheduler alias");
      changed=before;changed.predecessor.untyped_nodes=true;Require(!valid(changed),"untyped source");
      Require(!consumer.ReadRecordDomain(w,1,center,INT_MAX).Upper(),"ring arithmetic overflow");
      const auto corner=consumer.ReadRecordDomain(w,0,edge,1);
      Require(corner.Upper()&&corner.Upper()->truth==4&&
              consumer.ReadRecordDomain(w,0,edge,INT_MIN).Upper()->truth==0,
              "clipped corner and empty negative ring");
      consumer.SetColumnJobStage(w,{INT_MAX,INT_MIN},ColumnJobStage::Meshing);
      consumer.SetColumnJobStage(w,{INT_MIN,INT_MAX},ColumnJobStage::PendingLight);
      int pending=0,meshing=0,gpu=0,ready=0;
      consumer.CountFocusRingJobStages(edge,1,pending,meshing,gpu,ready);
      Require(!pending&&meshing==1&&!gpu&&!ready&&!valid(before),"opposite corner excluded");
      consumer.SyncFocusRingColumnJobStages(w,edge,1);
      Require(w.ColumnRecords.Size()==2&&consumer.GetColumnJobStage({INT_MAX,INT_MIN})==ColumnJobStage::Absent&&
              consumer.GetColumnJobStage({INT_MIN,INT_MAX})==ColumnJobStage::PendingLight,
              "absent stage sync creates no keys and preserves opposite corner");
      const auto cy=FloorDiv(w.GetProceduralSettings().MinHeight,CHUNK_SIZE);
      w.BlockWorld.SetBlock({1,cy*CHUNK_SIZE+1,1},8);
      const auto sync=read(1);
      consumer.SyncFocusRingColumnJobStages(w,center,1);
      Require(sync.Upper()&&w.ColumnRecords.Find({0,0})&&w.ColumnRecords.Size()==3&&
              w.ColumnRecords.GetAllocationSnapshot().live_bytes<=sync.Upper()->bytes&&!valid(sync),
              "actual resident truth and stage share one new key");
      const auto after=read(1);w.AdvanceStreamingFrameEpoch();Require(!valid(after),"frame change");
      const auto previous=read(1);consumer.Clear();consumer.BindDecideWorld(&w);
      Require(!valid(previous)&&valid(read(1)),"retirement and rebind");
      consumer.BindDecideWorld(&missing);
      Require(!consumer.ReadRecordDomain(missing,1,center,1).Upper(),"untyped predecessor");
      consumer.RetireWorld(&missing);
      out["drain_domain"]={{"rows",rows},{"corner",corner.Upper()->truth},{"allocations",allocations},
                           {"sync_nodes",w.ColumnRecords.Size()},{"passed",true}};
    }
    {
      using Domain=ColumnFlowRecordDomain;
      UWorld w(nullptr,nullptr);configure(w);
      UColumnFlowExecutor consumer;consumer.BindDecideWorld(&w);
      const glm::ivec3 center(0),edge(INT_MIN,0,INT_MAX);
      w.NotePendingLightBeforeMesh({1,0,0},-64,-49,"derived");
      w.NoteColumnRepairNeeded({0,1});
      std::vector<glm::ivec2> keys;
      Require(w.CollectPendingLightFocusColumns(center,1,keys,1)==1&&keys[0]==glm::ivec2(1,0)&&
              w.CollectStickyRemeshFocusColumns(center,1,keys,1)==1&&keys[0]==glm::ivec2(0,1)&&
              !w.HasPendingLightBeforeMeshNear(edge,INT_MAX)&&
              !w.CollectPendingLightFocusColumns(edge,INT_MAX,keys,1)&&
              !w.CollectStickyRemeshFocusColumns(edge,1,keys,1),"signed collector distances");
      const auto read=[&](int n){return consumer.ReadRecordDomain(w,n,center,1);};
      Json rows=Json::array();
      for(int n:{INT_MIN,-1,0,1,17,INT_MAX})
      {
        const auto bounds=read(n).DerivedUpper();
        Require(bounds&&bounds->pending==9&&bounds->void_notes==24&&
                bounds->repair_notes==bounds->sticky+16&&bounds->bytes==304*(bounds->nodes+1),
                "derived caller limits");
        rows.push_back({{"n",n},{"pending_limit",Domain::PendingLimit(n)},{"sticky",bounds->sticky},
                        {"calls",bounds->calls},{"recovery",bounds->recovery}});
      }
      const auto before=read(INT_MAX);
      const auto upper=before.DerivedUpper();
      bool valid=true;size_t allocations=0;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)valid&=read(INT_MAX).DerivedUpper().has_value();
        allocations=observation::Snapshot().attempts;}
      Require(valid&&!allocations&&!consumer.IsRecordDomainCurrent(w,0,center,1,before)&&
              consumer.ReadRecordDomain(w,1,center,-1).DerivedUpper()->recovery==1&&
              Domain::Priority(INT_MAX+100LL)==INT_MAX,"passive and fallback limits");
      consumer.TickDerived(w,center,1,false,false,true,false,false,0,INT_MAX,INT_MAX);
      Require(consumer.HasRepairTicket({1,0})&&w.ColumnRecords.Find({0,0})&&
              !consumer.IsRecordDomainCurrent(w,INT_MAX,center,1,before)&&
              w.ColumnRecords.GetAllocationSnapshot().live_bytes<=upper->bytes,
              "real pending recovery and first mesh");
      const auto prior=w.ColumnRecords.Size();
      const auto external=item_for({5,5});
      consumer.EnqueueForWorld(w,external);consumer.EnqueueForWorld(w,external);
      Require(w.ColumnRecords.Size()==prior+1&&consumer.HasRepairTicket({5,5})&&
              Domain::ExternalCalls(true)==3&&Domain::ExternalCalls(false)==1,"one external key");
      out["derived_domain"]={{"rows",rows},{"allocations",allocations},{"external_keys",1},
                             {"passed",true}};
      consumer.RetireWorld(&w);
    }
    {
      using Kind=ColumnRecordProducerKind;
      UWorld w(nullptr,nullptr);configure(w);
      UColumnFlowExecutor consumer;consumer.BindDecideWorld(&w);
      const glm::ivec3 center(0);
      const auto read=[&]{return w.ReadWorldRecordDomain(1);};
      const auto empty=read();
      Require(empty.FocusUpper()&&!empty.FocusUpper()->calls&&
              !empty.SingleUpper(Kind::PlanEntry)&&!empty.Same(foreign.ReadWorldRecordDomain(1)),
              "empty world input and foreign producer");
      for(auto kind:{Kind::WorldEmerge,Kind::WorldPending,Kind::WorldRenderReady,
                     Kind::WorldSettledRepair,Kind::WorldFocusRepair})
      {
        const auto limit=empty.SingleUpper(kind);
        Require(limit&&limit->keys==1&&limit->bytes==608&&
                limit->calls==(kind==Kind::WorldFocusRepair?1:3),"one world key");
      }
      w.NotePendingLightBeforeMesh(center,-64,-49,"world-domain");
      w.NotePendingLightBeforeMesh(center,-64,-17,"world-domain-expand");
      Require(w.ColumnRecords.Size()==1&&w.ColumnRecords.GetAllocationSnapshot().live_bytes==
              empty.SingleUpper(Kind::WorldPending)->bytes&&!empty.Same(read()),
              "lighting and pending expansion reuse one record");
      w.CountUnfinishedVisualNear(center,1);
      const auto input=read();
      const auto focus=input.FocusUpper();
      const auto flow_source=consumer.ReadRecordDomain(w,4,center,1);
      const auto joined=input.WithDerived(flow_source);
      Require(input.pending==1&&input.unfinished==w.UnfinishedVisualCache.unfinished_keys.size()&&
              focus&&focus->keys==input.unfinished+3&&focus->calls==4*focus->visits&&
              joined&&joined->calls==flow_source.DerivedUpper()->calls+72&&
              joined->nodes==flow_source.DerivedUpper()->nodes+24&&
              !foreign.ReadWorldRecordDomain(1).WithDerived(flow_source)&&
              !w.ReadWorldRecordDomain(-1).FocusUpper()->calls&&!w.AdmitUnfinishedVisualDemand(0),
              "focus and nested world notes");
      auto bad=input;bad.unfinished=UINT64_MAX;Require(!bad.FocusUpper(),"key sum overflow");
      bad=input;bad.unfinished=UINT64_MAX/4;Require(!bad.FocusUpper(),"slice product overflow");
      bad=input;bad.predecessor.untyped_nodes=true;Require(!bad.FocusUpper(),"unknown predecessor");
      bad=input;bad.pending=UINT64_MAX;
      Require(bad.FocusUpper()->keys==input.unfinished+123,"bounded near pending ring");
      bool passive=true;size_t allocations=0;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)passive&=input.Same(read())&&read().FocusUpper().has_value()&&
                                    read().WithDerived(flow_source).has_value();
        allocations=observation::Snapshot().attempts;}
      Require(passive&&!allocations,"passive world limits");
      const auto admitted=w.AdmitUnfinishedVisualDemand(1);
      Require(w.ColumnRecords.GetAllocationSnapshot().live_bytes<=focus->bytes,
              "pre-call focus upper covers actual record storage");
      w.AdvanceStreamingFrameEpoch();
      Require(!input.Same(read())&&!read().WithDerived(flow_source),"old world frame");
      out["world_domain"]={{"unfinished",input.unfinished},{"pending",input.pending},
        {"min_y",input.min_y},{"max_y",input.max_y},{"keys",focus->keys},{"visits",focus->visits},
        {"calls",focus->calls},{"bytes",focus->bytes},{"admitted",admitted},
        {"joined_calls",joined->calls},{"joined_nodes",joined->nodes},
        {"allocations",allocations},{"passed",true}};
      consumer.RetireWorld(&w);
    }
    {
      using Domain=ColumnRelitRecordDomain;
      UWorld w(nullptr,nullptr);configure(w);
      auto &store=w.GetColumnRecords();
      const glm::ivec3 ground(0),slice(0,-4,0);
      const glm::ivec2 col(0);
      const std::vector<glm::ivec3> chunks{slice,slice,{0,-3,0},{1,-4,0}};
      const std::vector<glm::ivec2> grounds{col,col,{4,5}};
      const auto input=store.ReadBirthSource();
      const auto bound=Domain::BatchUpper(store,chunks,grounds,true,false,true);
      Require(bound&&bound->keys==7&&bound->snapshots==4&&bound->terminals==3&&
              bound->dirty==8&&bound->flow==4&&bound->calls==63&&bound->bytes==2432,
              "repeated slices, seam and orphan");
      const auto empty=Domain::BatchUpper(store,{},grounds,true,false,false);
      const auto partial=Domain::BatchUpper(store,chunks,grounds,false,true,false);
      Require(empty&&empty->calls==9&&empty->keys==3&&partial&&!partial->calls&&!partial->keys,
              "empty finalize and partial primary path");
      Require(!Domain::Project(store,UINT64_MAX,1,true,true,true)&&
              !Domain::Project(store,1,UINT64_MAX,true,false,true)&&
              !Domain::BatchUpper(missing.GetColumnRecords(),chunks,grounds,true,true,true),
              "arithmetic and unknown source");
      const auto top=RepairChunkBlockOrigin(INT_MAX/CHUNK_SIZE);
      Require(top&&Domain::LastBlock(*top)==INT_MAX,"inclusive top block");
      const auto invoked=w.GetPhysicsTelemetry().MarkRelitInvokedN;
      const std::vector<glm::ivec2> mixed{col,{INT_MAX,INT_MIN}};
      w.MarkRelitChunksForMesh(chunks,true,mixed,true,false,true);
      w.MarkRelitChunksForMesh({slice,{0,INT_MAX,0}},true,grounds,true,false,true);
      Require(!Domain::BatchUpper(store,chunks,mixed,true,false,true)&&
              invoked==w.GetPhysicsTelemetry().MarkRelitInvokedN&&input.Same(store.ReadBirthSource()),
              "unsupported batch never partially installs");
      LitApplyColumnInput in{};in.column=col;in.is_primary=true;in.finalize_gate=true;
      ColumnChunkSnapshot snapshot{};snapshot.coord=slice;
      in.relit_chunks={snapshot,snapshot};
      const auto planned=PlanColumnInstall(in);
      const auto plan_bound=Domain::PlanUpper(store,planned,col,ground,true);
      Require(plan_bound&&plan_bound->keys==1&&plan_bound->dirty<=4&&plan_bound->bytes==608,
              "planner projected before execution");
      auto wrong=planned;wrong.mark_dirty.push_back({1,-4,0});
      const auto projected=BoundaryOwnerDomain::Relit(planned,col,ground);
      auto overlap=planned;
      overlap.mark_dirty_priority={slice};overlap.mark_dirty={slice};
      overlap.request_raa={slice};overlap.prefer_kick_gpu={slice};
      const auto shared=BoundaryOwnerDomain::Relit(overlap,col,ground);
      Require(projected&&shared&&shared->columns==1&&shared->visits==4&&
              !BoundaryOwnerDomain::Relit(wrong,col,ground),"actual plan and overlapping same-key inputs");
      using Projection=BoundaryProjection;
      using Spatial=BoundarySpatialDomain;
      const auto actual=Projection::Plan(planned,col,ground);
      const auto both=Projection::Changes(chunks,chunks);
      const auto seam=Spatial::Seamed(ground,-64,-49,true);
      const auto fluid=Spatial::FluidColumns(ground,true);
      auto joint=Projection::Join(actual,both);
      for(const auto part:{Spatial::Direct(slice),seam,seam,fluid})
        joint=Projection::Join(joint,part);
      Require(joint&&!Projection::Join(joint,std::nullopt)&&
              !Projection::Join(joint,Projection::Bounds{UINT64_MAX,0,0})&&
              !Projection::Plan(wrong,col,ground)&&
              Projection::Removal(INT_MIN,INT_MAX).sections==(uint64_t{1}<<32)&&
              !Projection::Removal(1,0).sections,"checked joint boundary inputs");
      const auto &settings=w.GetProceduralSettings();
      const auto batch=Projection::RelitBatch(w,chunks,grounds);
      const auto empty_band=Projection::RelitBatch(w,{},grounds);
      const auto frame=Projection::Read(w,slice,0,slice,8);
      Require(frame&&batch&&empty_band&&!Projection::RelitBatch(w,chunks,mixed),
              "boundary batch and current frame");
      const auto complete=Projection::Join(Projection::Join(joint,batch),
        Projection::Join(frame->Total(),Projection::Removal(slice.y,slice.y)));
      Require(complete.has_value(),"simultaneous seven-family boundary projection");
      out["boundary_complete"]={{"batch",BoundaryProjectionProbe::Values(*batch)},
        {"grounds",grounds.size()},{"profile",{settings.MinHeight,settings.MaxHeight,settings.SeaLevel}},
        {"empty",BoundaryProjectionProbe::Values(*empty_band)},
        {"frame",BoundaryProjectionProbe::Describe(*frame)},
        {"upper",BoundaryProjectionProbe::Values(*complete)}};
      out["boundary_union"]={{"plan",BoundaryProjectionProbe::Values(*actual)},
        {"batch_size",chunks.size()},{"dual",BoundaryProjectionProbe::Values(*both)},
        {"joined",BoundaryProjectionProbe::Values(*joint)}};
      out["boundary_plan"]={{"sections",projected->sections},{"dirty",plan_bound->dirty},
        {"kick",planned.prefer_kick_gpu.size()},{"raa",planned.request_raa.size()},
        {"overlap",shared->visits},{"columns",shared->columns}};
      using Light=DirtyRelightDomain;
      const auto full=Light::Batch(w,chunks,grounds),empty_light=Light::Batch(w,{},grounds);
      Require(full&&empty_light&&!Light::Batch(w,chunks,mixed)&&!Light::Plan(w,wrong,col,ground)&&
              full->coordinates==batch->sections&&empty_light->coordinates==empty_band->sections,
              "Dirty projection includes duplicate, seam and orphan inputs");
      w.ExecuteLitApplyPlan(wrong,col,ground,true,false);
      Require(!Domain::PlanUpper(store,wrong,col,ground,true)&&input.Same(store.ReadBirthSource()),
              "cross-column plan cannot partially install");
      wrong=planned;wrong.enqueue_first_mesh=true;wrong.first_mesh_column={1,0};
      Require(!Domain::PlanUpper(store,wrong,col,ground,true),"first mesh belongs to band");
      bool passive=true;size_t allocations=0;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)passive&=Domain::BatchUpper(store,chunks,grounds,true,false,true).has_value()&&
                                    Domain::PlanUpper(store,planned,col,ground,true).has_value();
        allocations=observation::Snapshot().attempts;}
      Require(passive&&!allocations,"passive relit domain");
      w.BlockWorld.SetBlock({1,-63,1},8);
      const auto direct=Light::Plan(w,planned,col,ground);
      Require(direct.has_value(),"actual light plan projected before mutation");
      ChunkDirtyIngress::Witness watch({slice,slice.y,slice.y,false},direct);
      {ChunkDirtyIngress::Scope ingress(watch);w.ExecuteLitApplyPlan(planned,col,ground,true,false);}
      const auto installed=w.GetMeshService().GetCache().GetDirtyStorageSourceSnapshot();
      Require(watch.valid&&installed.Complete()&&installed.owner==direct->owner&&
              installed.heap.requested<=direct->retained,"actual light plan Dirty backing");
      out["dirty_light"]={{"batch",full->coordinates},{"empty",empty_light->coordinates},
        {"plan",direct->coordinates},{"calls",watch.calls},{"actual",installed.heap.requested},
        {"bound",direct->retained}};
      Require(store.Find(col)&&store.Size()==1&&store.GetAllocationSnapshot().live_bytes<=plan_bound->bytes&&
              !store.IsBirthSourceCurrent(input),"actual plan entry and state handoff share one key");
      const auto fresh=Domain::BatchUpper(store,chunks,grounds,true,false,true);
      Require(fresh&&fresh->nodes==bound->nodes+1,"refresh after plan");
      out["relit_domain"]={{"calls",bound->calls},{"keys",bound->keys},{"snapshots",bound->snapshots},
        {"dirty",bound->dirty},{"bytes",bound->bytes},{"plan_calls",plan_bound->calls},
        {"allocations",allocations},{"passed",true}};
    }
    UColumnRecordStore bytes;const auto sentinel=bytes.GetAllocationSnapshot().live_bytes;bytes.GetOrCreate(key);
    const auto node=bytes.GetAllocationSnapshot().live_bytes-sentinel;const auto fixed=UColumnRecordStore::GetBirthSourceInlineBytes();const auto root=GetRootStorageLayout();
    Require(sentinel==304&&node==304&&fixed==344&&root.supported&&root.objects[0]==test::world_layout::World&&root.coallocated[0]==test::world_layout::CoallocatedWorld&&
      sizeof(ColumnRecord)==240&&sizeof(ColumnFlowIntent)==16,"actual supported current host source/world/record pricing unchanged");
    pass("K08",{{"record_sentinel_bytes",sentinel},{"record_node_bytes",node},{"fixed_store_source_bytes",fixed},
      {"world_bytes",root.objects[0]},{"world_coallocated_bytes",root.coallocated[0]},{"record_payload_bytes",sizeof(ColumnRecord)},
      {"intent_slot_bytes",sizeof(ColumnFlowIntent)},{"new_per_record_fields",0},{"new_heap_owners",0},{"full_supported_ABI_qualified",false}});
    out["status"]="PASS_ORIGINAL_B04_C06_CONTEXTS_REQUIRES_GENUINE_OMISSION_AND_FULL_B04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
