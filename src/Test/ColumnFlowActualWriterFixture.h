#pragma once
#include "Test/ColumnFlowRecordWriterFixture.h"
#include "Test/TerrainSaveAdmissionSourceFixture.h"
#include "World/Streaming/ColumnDesiredStage.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include "Core/FrameDeadline.h"

namespace cutum
{
struct FlowActualBirthWitness
{
  UWorld &world;UColumnFlowExecutor &flow;glm::ivec2 column;
  ColumnRecordProducerKind expected;uint64_t epoch{};
  const ColumnWorkItem *item{};
  std::array<size_t,1024> sizes{};size_t attempts{},nodes{};
  bool common{true},semantic{true};
  static inline FlowActualBirthWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;
    ++w->attempts;
    auto &store=w->world.GetColumnRecords();
    if(bytes!=304||store.Find(w->column))return;
    const auto source=store.ReadBirthSource();
    if(!source.has_last||source.last.column!=w->column)return;
    ++w->nodes;
    w->common&=source.Known()&&source.world==&w->world&&source.store==&store&&
        source.manager==&w->world.GetBlockWorld().GetChunkManager();
    const auto &p=source.producer.View();
    w->semantic&=source.TypedNodesUpper()==source.live_nodes+1&&
        source.AdmissionBytesUpper()==304*(source.live_nodes+2)&&
        source.ProducerAttemptsUpper().has_value()&&
        source.ProducerAttemptsUpper()==source.AttemptsUpper()&&source.last_producer_valid&&
        p.kind==w->expected&&p.world==&w->world&&p.owner==&w->flow&&p.input&&
        p.position.x==w->column.x&&p.position.z==w->column.y&&p.items==1&&
        p.frame==source.frame&&p.input_revision==source.input_revision&&
        p.source_revision+1==source.revision&&
        p.epoch==w->epoch&&
        p.incarnation==store.GetFlowIntentGeneration();
    if(w->item)
    {
      const auto &item=*w->item;
      const auto protocol=ColumnRecordProducerProtocol::FlowItem(item,p.epoch,store.GetFlowIntentGeneration());
      w->semantic&=p.input==w->item&&p.position.y==item.cy&&p.protocol==protocol.value&&
          source.last.api==ColumnRecordBirthCell::Intent&&source.last.value==static_cast<int>(item.kind)&&
          source.last.secondary==item.cy&&source.last.priority==item.priority&&
          source.last.scan_full_focus==item.scan_full_focus;
    }
  }
  struct Scope
  {
    explicit Scope(FlowActualBirthWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunFlowRecordWriters(
    const std::filesystem::path &report,int selected,int prefix)
{
  using Watch=FlowActualBirthWitness;
  static constexpr const char *names[]={"stage-cold-hot","retire-live-and-missing","truth-missing",
    "truth-real-geometry","truth-decoded-air","inactive-relight","inactive-first-mesh","inactive-seam",
    "inactive-promote","active-relight","active-first-mesh","active-seam","active-promote",
    "default1024-all4-pressure-partial-replay","actual-drain-world-work","actual-derived-focus",
    "staging-world-retarget-replay","actual-clear-generation-rebind","actual-unbound-deferred-transfer"};
  Json out={{"schema","column-flow-record-writers-b04.v1"},{"status","FAIL"},
    {"selected_case",selected},{"selected_prefix",prefix},{"B04_complete",false},
    {"M04_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  if(selected<0)
  {
    out["cases"]=Json::array();bool all=true;
    for(int id=0;id<19;++id){auto row=RunFlowRecordWriters(report,id,-1);all&=row["status"]!="FAIL";out["cases"].push_back(std::move(row));}
    if(all)out["status"]="PASS_ACTUAL_B04_POSITIVES_REQUIRES_ORIGINAL_CUTOFFS_AND_FULL_B04";
    return out;
  }
  struct Deadline
  {
    UFrameDeadline saved=UFrameDeadline::Get();
    Deadline(){UFrameDeadline::Get().BeginFrame(5000);}
    ~Deadline(){UFrameDeadline::Get()=saved;}
  } deadline;
  try
  {
    Require(selected<19&&prefix>=-1,"finite original B04 operation id/prefix");out["case_name"]=names[selected];
    UWorld world(nullptr,nullptr);UColumnFlowExecutor flow;std::unique_ptr<UWorld> other;
    const glm::ivec2 target(-20,30),retained(70,70);const glm::ivec3 ground(target.x,0,target.y),data(1000,-63,-1000);
    const auto configure=[&](UWorld &w){TerrainIoInstallSourceProbe::Registry(w);w.ProceduralTemplate.MinHeight=-64;
      w.ProceduralTemplate.MaxHeight=-49;w.BlockWorld.SetVerticalProfile(w.ProceduralTemplate.GetVerticalProfile());w.BlockWorld.SetBlock(data,8);};
    configure(world);world.SetColumnEmergeState({retained.x,0,retained.y},ColumnEmergeState::VoxelsReady);
    std::array<ColumnWorkItem,4> items{};
    for(unsigned k=0;k<4;++k){auto &i=items[k];i.column=target;i.kind=static_cast<ColumnWorkKind>(k);
      i.cy=-4+static_cast<int>(k);i.priority=61+static_cast<int>(k);i.scan_full_focus=k%2!=0;}
    const auto epoch=[&](UWorld &w){return w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();};
    const auto intent_ok=[&](UWorld &w,const ColumnWorkItem &i){const auto *r=w.GetColumnRecords().FindFlowIntents(i.column,epoch(w));
      if(!r)return false;const auto &v=r->flow_intent[static_cast<size_t>(i.kind)];
      return v.pending&&v.cy==i.cy&&v.priority==i.priority&&v.scan_full_focus==i.scan_full_focus;};
    const auto input_kind=selected>=5&&selected<=8?selected-5:selected>=9&&selected<=12?selected-9:1;
    const auto &input=items[static_cast<size_t>(input_kind)];
    uint64_t old_generation=world.GetColumnRecords().GetFlowIntentGeneration(),old_ticket_generation=0;
    if(selected==1||selected==14||selected==16||selected==17)
    {
      flow.BindDecideWorld(&world);flow.EnqueueForWorld(world,input);ColumnWorkItem live;
      Require(flow.Scheduler().GetLiveTicket(target,live),"actual setup ticket accepted");old_ticket_generation=live.generation;
      if(selected==1)flow.SetColumnJobStage(world,target,ColumnJobStage::Meshing);
    }
    if(selected>=9&&selected<=13)flow.BindDecideWorld(&world);
    if(selected==13)
    {
      for(size_t n=0;n<UColumnFlowScheduler::kMaxLiveTickets;++n)
      {
        ColumnWorkItem blocker{};blocker.column={10000+static_cast<int>(n),10000};blocker.kind=ColumnWorkKind::FirstMesh;
        blocker.cy=-4;blocker.priority=-100;flow.EnqueueForWorld(world,blocker);
      }
      Require(flow.Scheduler().LiveCount()==1024&&UColumnFlowScheduler::kMaxLiveTickets==1024,"actual default1024 capacity setup");
    }
    const auto full_memory=flow.Scheduler().GetAllocationSnapshot();
    const auto initial_records=world.GetColumnRecords().GetAllocationSnapshot();
    const auto intact=[&]{
      const auto &queue=flow.Scheduler();
      const auto mem=queue.GetAllocationSnapshot();
      if(queue.LiveCount()!=1024||queue.HeapCount()!=1024||mem.live_bytes!=full_memory.live_bytes||
         mem.live_allocations!=full_memory.live_allocations||mem.peak_bytes!=full_memory.peak_bytes)return false;
      for(int n=0;n<1024;++n)
      {
        ColumnWorkItem ticket;
        if(!queue.GetLiveTicket({10000+n,10000},ticket)||ticket.kind!=ColumnWorkKind::FirstMesh||
           ticket.cy!=-4||ticket.priority!=-100||ticket.scan_full_focus||ticket.generation!=uint64_t(n+1))return false;
      }
      return true;
    };
    if(selected==3)world.BlockWorld.SetBlock({target.x*CHUNK_SIZE,-64,target.y*CHUNK_SIZE},8);
    if(selected==4)TerrainSaveAdmissionSourceProbe::Install(world,ground,false);
    if(selected==16){other=std::make_unique<UWorld>(nullptr,nullptr);configure(*other);}
    if(selected==18)
    {
      flow.Enqueue(items[3]);ColumnWorkItem live;Require(flow.Scheduler().GetLiveTicket(target,live)&&
        !world.GetColumnRecords().Find(target),"real pre-binding ticket has no fabricated world record");old_ticket_generation=live.generation;
    }
    UWorld &observed=selected==16?*other:world;
    ColumnRecordProducerKind expected=ColumnRecordProducerKind::FlowStage;
    if(selected==3)expected=ColumnRecordProducerKind::FlowTruth;
    if(selected>=5&&selected<=8||selected==16)expected=ColumnRecordProducerKind::FlowWorldIntent;
    if(selected>=9&&selected<=13||selected==15)expected=ColumnRecordProducerKind::FlowEnqueue;
    if(selected==18)expected=ColumnRecordProducerKind::FlowTransfer;
    Watch watch{observed,flow,target,expected,epoch(observed)};
    if(selected>=5&&selected<=12||selected==16)watch.item=&input;
    int last_drained=-1;bool forgot=false;size_t refusals=0,attempts=0;bool propagated=false;
    const auto invoke=[&]{
      switch(selected)
      {
      case 0:flow.SetColumnJobStage(world,target,ColumnJobStage::Meshing);break;
      case 1:forgot=flow.ForgetColumnWork(target);flow.ForgetColumnWork({-999,999});break;
      case 2:case 3:case 4:flow.SyncColumnJobStageFromWorld(world,target);break;
      case 5:case 6:case 7:case 8:flow.EnqueueForWorld(world,input);break;
      case 9:case 10:case 11:case 12:flow.Enqueue(input);break;
      case 13:for(const auto &item:items){watch.item=&item;flow.Enqueue(item);}break;
      case 14:last_drained=flow.DrainBudget(world,1,ground,0);break;
      case 15:flow.TickDerived(world,ground,0,false,true,true,false,false,0,0,1);break;
      case 16:flow.EnqueueForWorld(*other,input);break;
      case 17:flow.Clear();break;
      case 18:
      {
        UFrameDeadline::Get().BeginFrame(0.001);
        const auto limit=std::chrono::steady_clock::now()+std::chrono::milliseconds(10);
        while(!UFrameDeadline::Get().Exhausted()&&std::chrono::steady_clock::now()<limit){}
        Require(UFrameDeadline::Get().Exhausted(),"actual deadline input exhausted");
        last_drained=flow.DrainBudget(world,1,ground,0);break;
      }
      }
    };
    const auto data_ok=[&]{return world.BlockWorld.GetBlock(data)==8&&
      world.GetColumnRecords().Find(retained)&&world.GetColumnRecords().Find(retained)->emerge==ColumnEmergeState::VoxelsReady&&
      (!other||other->BlockWorld.GetBlock(data)==8);};
    const auto accepted_owner=[&]{
      if(selected==13)
      {
        const auto &records=world.GetColumnRecords();
        const auto source=records.ReadBirthSource();
        return propagated&&intact()&&!records.Find(target)&&source.TypedNodesUpper()==records.Size()&&
          records.GetAllocationSnapshot().live_bytes==initial_records.live_bytes&&
          flow.Scheduler().CapacityRefusedCount()==0&&watch.item==&items[0]&&watch.semantic&&
          items[0].column==target&&items[0].cy==-4&&items[0].priority==61&&!items[0].scan_full_focus;
      }
      if(selected==14||selected==18)
      {
        const auto kind=selected==18?ColumnWorkKind::PromoteRelight:ColumnWorkKind::FirstMesh;
        const auto *r=world.GetColumnRecords().FindFlowIntents(target,epoch(world));
        return flow.HasTicketForWorld(world,target,kind)||(r&&r->flow_intent[static_cast<size_t>(kind)].pending);
      }
      return true;
    };
    bool retained_after_refusal=true;
    if(prefix<0){Watch::Scope observed_scope(watch);invoke();}
    else
    {
      {observation::Scope deny(static_cast<size_t>(prefix));Watch::Scope observed_scope(watch);
        try{invoke();}catch(const std::bad_alloc &){propagated=true;}}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
      retained_after_refusal=data_ok()&&accepted_owner();
      invoke();
    }
    Require(watch.attempts<watch.sizes.size(),"finite actual operation request array");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);
    out["baseline_requests"]=prefix<0?watch.attempts:0;out["request_sizes"]=prefix<0?sizes:Json::array();
    out["observed_node_requests"]=watch.nodes;out["common_source_before_node"]=watch.common;
    out["semantic_source_before_node"]=watch.semantic;out["data_preserved"]=data_ok();
    out["refusal"]={{"prefix",prefix},{"attempts",attempts},{"ordinary_refusals",refusals},
      {"bad_alloc_propagated",propagated},{"accepted_owner_and_data_preserved",retained_after_refusal}};
    bool complete=data_ok();Json consumer=Json::object();ColumnWorkItem live{};
    auto &store=world.GetColumnRecords();
    switch(selected)
    {
    case 0:{const auto before=store.ReadBirthSource();complete&=store.GetFlowJobStage(target)==ColumnJobStage::Meshing;
      flow.SetColumnJobStage(world,target,ColumnJobStage::PendingLight);complete&=before.Same(store.ReadBirthSource())&&store.GetFlowJobStage(target)==ColumnJobStage::PendingLight;break;}
    case 1:complete&=forgot&&!flow.Scheduler().ContainsColumn(target)&&store.GetFlowJobStage(target)==ColumnJobStage::Absent&&
      store.Find(target)&&!store.Find({-999,999});break;
    case 2:case 4:complete&=!store.Find(target)&&store.GetFlowJobStage(target)==ColumnJobStage::Absent;
      if(selected==4)complete&=world.BlockWorld.GetChunkManager().HasResidentTerrainColumn(ground);break;
    case 3:complete&=store.Find(target)&&world.BlockWorld.GetBlock({target.x*CHUNK_SIZE,-64,target.y*CHUNK_SIZE})==8&&
      store.GetFlowJobStage(target)==ColumnJobStage::PendingLight;break;
    case 5:case 6:case 7:case 8:complete&=intent_ok(world,input)&&flow.Scheduler().LiveCount()==0;break;
    case 9:case 10:case 11:case 12:
      complete&=flow.Scheduler().GetLiveTicket(target,live)&&live.kind==input.kind&&live.cy==input.cy&&live.priority==input.priority&&
        live.scan_full_focus==input.scan_full_focus&&live.generation>0&&!store.FindFlowIntents(target,epoch(world))->flow_intent[static_cast<size_t>(input.kind)].pending;
      consumer["ticket_generation"]=live.generation;break;
    case 13:
    {
      for(const auto &i:items)complete&=intent_ok(world,i);
      const auto pressure=flow.ReadRecordDomain(world,0,ground,0);
      Require(flow.IsRecordDomainCurrent(world,0,ground,0,pressure)&&
              pressure.Upper()->replay==256&&pressure.Upper()->probes==0&&
              pressure.Upper()->nodes==store.Size()+2,"full scheduler replay bounds");
      const auto &scheduler=flow.Scheduler();
      const auto occupied=store.GetAllocationSnapshot();
      Require(intact()&&scheduler.CapacityRefusedCount()==4&&
              occupied.live_allocations==initial_records.live_allocations+1&&
              occupied.live_bytes==initial_records.live_bytes+304,"one current record, no overflow tickets");
      constexpr size_t batch=ColumnFlowRecordDomain::ReplayKeys;
      const size_t limit=(store.Size()+batch-1)/batch;
      const auto advance=[&](bool blocked){
        size_t passes=0;
        while(passes<limit&&(blocked?scheduler.CapacityRefusedCount()==4:!scheduler.ContainsColumn(target)))
        {
          Require(flow.DrainBudget(world,0,ground,0)==0,"replay without dispatch");
          ++passes;
          Require(store.GetAllocationSnapshot().live_bytes==occupied.live_bytes&&
                  flow.IsRecordDomainCurrent(world,0,ground,0,pressure),"same replay backing");
        }
        Require(passes>0,"successor needs real cursor visit");
        return passes;
      };
      const auto blocked_passes=advance(true);
      Require(intact()&&scheduler.CapacityRefusedCount()==8,"all original tickets survive repeated refusal");
      for(const auto &i:items)Require(intent_ok(world,i),"pending scope after repeated refusal");
      out["pressure"]={{"accepted",scheduler.LiveCount()},{"checked_generations",1024},
        {"refused",scheduler.CapacityRefusedCount()},{"record_bytes",occupied.live_bytes-initial_records.live_bytes},
        {"keys",store.Size()},{"batch",batch},{"limit",limit},{"blocked_passes",blocked_passes}};
      ColumnWorkItem released;Require(flow.Scheduler().DrainOne(released)&&released.column!=target,"release real blocker");
      out["pressure"]["first_passes"]=advance(false);
      Require(flow.Scheduler().GetLiveTicket(target,live),"actual bounded replay reaches target");
      const auto first=live;const auto *r=store.FindFlowIntents(target,epoch(world));
      const bool partial=live.kind==ColumnWorkKind::FirstMesh&&live.cy==kColumnWorkWholeColumnCy&&live.priority==62&&live.scan_full_focus&&
        r&&!r->flow_intent[0].pending&&!r->flow_intent[1].pending&&intent_ok(world,items[2])&&intent_ok(world,items[3]);
      complete&=partial;Require(flow.Scheduler().DrainOne(released)&&released.column==target,"actual first transferred target drains");
      Require(flow.IsRecordDomainCurrent(world,0,ground,0,pressure)&&
              store.GetAllocationSnapshot().live_bytes<=pressure.Upper()->bytes,
              "same physical keys across partial replay");
      out["pressure"]["remaining_passes"]=advance(false);
      Require(flow.Scheduler().GetLiveTicket(target,live),"remaining kinds reach real scheduler");
      r=store.FindFlowIntents(target,epoch(world));bool none=r!=nullptr;if(r)for(const auto &i:r->flow_intent)none&=!i.pending;
      complete&=none&&live.kind==ColumnWorkKind::PromoteRelight&&live.cy==kColumnWorkWholeColumnCy&&live.priority==64&&live.scan_full_focus&&live.generation>first.generation;
      Require(first.generation==1026&&live.generation==1028&&scheduler.LiveCount()==1024&&
              scheduler.HeapCount()==1024&&scheduler.CapacityRefusedCount()==8,"exact successors without duplicates");
      consumer={{"default_capacity",1024},{"partial_only_transferred_kinds_cleared",partial},{"first_generation",first.generation},
        {"replay_upper",pressure.Upper()->replay},{"predecessor_nodes",pressure.predecessor.reserved_nodes},
        {"remaining_generation",live.generation},{"all4_transferred",none}};break;
    }
    case 14:complete&=last_drained==1&&store.Find(target)&&store.Find(target)->desired!=ColumnDesiredStage::None&&
      store.GetFlowJobStage(target)==ColumnJobStage::Meshing&&world.GetColumnEmergeState(ground)==ColumnEmergeState::Meshing;
      consumer["actual_drained"]=last_drained;break;
    case 15:complete&=store.Find(target)&&store.Find(target)->desired!=ColumnDesiredStage::None&&
      flow.HasTicketForWorld(world,target,ColumnWorkKind::FirstMesh);break;
    case 16:
      complete&=flow.HasTicketForWorld(world,target,input.kind)&&!flow.HasTicketForWorld(*other,target,input.kind)&&intent_ok(*other,input);
      flow.BindDecideWorld(other.get());complete&=store.GetFlowIntentGeneration()>old_generation&&!store.FindFlowIntents(target,epoch(world));
      for(int pass=0;pass<2&&!flow.HasTicketForWorld(*other,target,input.kind);++pass)flow.DrainBudget(*other,0,ground,0);
      complete&=flow.HasTicketForWorld(*other,target,input.kind)&&!flow.HasTicketForWorld(world,target,input.kind);flow.RetireWorld(other.get());break;
    case 17:
      complete&=flow.Scheduler().LiveCount()==0&&store.Find(target)&&!store.FindFlowIntents(target,epoch(world))&&
        store.GetFlowIntentGeneration()>old_generation;flow.BindDecideWorld(&world);flow.EnqueueForWorld(world,input);
      complete&=flow.Scheduler().GetLiveTicket(target,live)&&live.generation>old_ticket_generation;
      consumer={{"old_ticket_generation",old_ticket_generation},{"new_ticket_generation",live.generation},
        {"old_flow_generation",old_generation},{"new_flow_generation",store.GetFlowIntentGeneration()}};break;
    case 18:complete&=last_drained==0&&flow.Scheduler().GetLiveTicket(target,live)&&live.kind==ColumnWorkKind::PromoteRelight&&
      live.generation>old_ticket_generation&&store.Find(target)&&world.GetPhysicsTelemetry().ColumnFlowDeferredN>0;
      consumer={{"old_ticket_generation",old_ticket_generation},{"deferred_ticket_generation",live.generation},{"actual_drained",last_drained}};break;
    }
    const bool cold=selected==0||selected==3||selected>=5&&selected<=13||selected==15||selected==16||selected==18;
    const bool node_count=prefix<0?watch.nodes==static_cast<size_t>(cold):watch.nodes<=static_cast<size_t>(cold);
    const bool prefix_ok=prefix<0||(refusals>0&&attempts>=static_cast<size_t>(prefix+1)&&retained_after_refusal);
    out["consumer"]=consumer;out["same_input_retry_complete"]=complete;out["expected_cold_nodes"]=cold?1:0;
    out["passed"]=complete&&prefix_ok&&node_count&&watch.common&&watch.semantic;
    if(out["passed"]==true)out["status"]="PASS_SCOPED_ACTUAL_B04_CASE_REQUIRES_FULL_SET_AND_B04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
