#pragma once
#include "World/Streaming/ColumnGpuRecordDomain.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"
#include "World/Streaming/DirtyDeliveryDomain.h"

namespace cutum::coordinator_pipeline_writer_fixture
{
using Shared=CoordinatorPipelineWriterProbe;
using Json=Shared::Json;
struct Witness
{
  UWorld &world;UColumnRecordStore &records;UChunkEmergeCoordinator &owner;uint64_t epoch{};
  std::thread::id thread=std::this_thread::get_id();
  std::array<size_t,8192> sizes{};size_t attempts{},foreign{},nodes{};bool semantic{true};
  ColumnRecordProducerKind expected;ColumnRecordBirthCell api;
  bool recovery_sources{};
  int capture_at{-1};bool have_point{};Shared::Callbacks::PipelinePoint point;
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(std::this_thread::get_id()!=w->thread){++w->foreign;return;}
    if(w->capture_at>=0&&w->attempts==static_cast<size_t>(w->capture_at))
    {w->point=Shared::Callbacks::PipelineAllocationPoint(w->world,{0,-3,0});w->have_point=true;}
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes!=304||w->records.Find({0,0}))return;
    const auto s=w->records.ReadBirthSource();if(!s.has_last||s.last.column!=glm::ivec2(0))return;
    ++w->nodes;const auto &p=s.producer.View();const auto *chunk=w->world.GetBlockWorld().GetChunkManager().GetChunk(p.position);
    const bool source_matches=w->recovery_sources?
      p.kind>=ColumnRecordProducerKind::CoordinatorSoftHeld&&p.kind<=ColumnRecordProducerKind::CoordinatorNeighborDebt:
      s.last.api==w->api&&p.kind==w->expected;
    w->semantic&=s.Known()&&s.last_producer_valid&&s.ProducerAttemptsUpper().has_value()&&source_matches&&
      p.world==&w->world&&p.owner==&w->owner&&p.input&&p.position==glm::ivec3(0,-3,0)&&p.items==1&&p.protocol&&p.epoch==w->epoch&&
      p.frame==s.frame&&p.input_revision==s.input_revision&&p.source_revision+1==s.revision&&chunk&&
      p.incarnation==chunk->GetIncarnation()&&p.light_revision==chunk->GetLightFieldRevision();
  }
  struct Scope
  {
    explicit Scope(Witness &w){std::lock_guard lock(observation::StateMutex);Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){std::lock_guard lock(observation::StateMutex);observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
inline Json Run(int selected,int prefix,bool checkDeferred=false)
{
  Json out={{"schema","b05-original-pipeline-positive-allocation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix>=-1,"original O37/O38 membership and registered refusal prefix");
    Shared::Callbacks::Regime regime(false);Shared::Native::Deadline deadline;Shared::Fixture f;
    MeshScheduleBudget scheduled;
    try{MeshScheduleBudget::Scope scope(scheduled);Shared::Configure(f,selected);}catch(...){out["gl"]=f.gl;out["before"]=f.prepared;throw;}
    out["gl"]=f.gl;out["before"]=f.prepared;out["pending_gpu_layout"]=Shared::Callbacks::PendingGpuLayout();
    Shared::Native::Require(out["pending_gpu_layout"]["same_fixed_footprint"],"GPU kick notice uses existing packet padding");
    auto &w=f.physical.world;
    auto &owner=const_cast<UWorldStreaming *>(w.GetStreamingService())->GetEmergeCoordinator();
    if(prefix<0)
    {
      using Cell=MemberCallbackCell;
      const auto source=w.GetStreamingService()->GetEmergeCoordinator().ReadRecordDomain(w);
      const auto limit=source.Upper(selected==36?Cell::GpuProgress:Cell::LitCommitted,f.physical.coord);
      if(bool(limit)!=(selected!=3))throw std::runtime_error("coordinator world or callback binding");
      out["record_domain"]={{"installed",source.installed},{"calls",limit?limit->calls:0},
                            {"keys",limit?limit->keys:0},{"bytes",limit?limit->bytes:0}};
    }
    const auto packetSource=owner.ReadGpuRecordDomain(w);
    if(prefix<0)
    {
      const auto phase=Shared::Full(f)?MeshDeliveryBudget::Consume(1,packetSource.delivery.admission):
                                       MeshDeliveryBudget::Async(1);
      const auto upper=packetSource.Upper(phase);
      const auto priorWork=scheduled.Upper();
      out["schedule_inputs"]={{"passes",scheduled.visits},{"attempts",priorWork?priorWork->schedule:0}};
      Shared::Native::Require(priorWork&&priorWork->schedule>0&&priorWork->rebuild==1&&
          scheduled.visits[size_t(MeshScheduleBudget::Pass::Immediate)]==1&&
          !MeshScheduleBudget::witness,"one immediate predecessor and actual worker schedule attempts");
      size_t reads=0;bool same=true;
      {observation::Scope refuse(0);
        for(int i=0;i<8;++i)same&=packetSource.Same(owner.ReadGpuRecordDomain(w));
        reads=observation::Snapshot().attempts;}
      Shared::Native::Require(upper&&same&&!reads&&packetSource.queued==size_t(Shared::Full(f))&&
          !packetSource.dispatched&&!packetSource.kicked&&!packetSource.waiting&&!packetSource.handoff,
          "actual packed queue owner and allocation-free current reads");
      out["gpu_source"]={{"queued",packetSource.queued},{"reserved",packetSource.reserved},
          {"minimum",packetSource.minimum},{"passes",phase.gpu_passes},{"attempts",upper->kick_attempts},
          {"reads",reads},{"revision",packetSource.revision}};
    }
    using Delivery=DirtyDeliveryDomain;
    const auto route=Shared::Full(f)?Delivery::Path::Consume:Delivery::Path::Async;
    const auto limit=Delivery::Read(w,packetSource,route,1);
    auto stale=packetSource;
    ++stale.revision;
    auto missing=packetSource;
    missing.valid=false;
    Shared::Native::Require(limit&&!Delivery::Read(w,stale,route,1)&&
        !Delivery::Read(w,missing,route,1)&&!Delivery::Read(w,packetSource,route,-1)&&
        !Delivery::Read(w,packetSource,route,INT_MAX),"same-call Dirty delivery inputs");
    bool passive=true;
    {
      observation::Scope denied(0);
      for(int i=0;i<8;++i)passive&=Delivery::Read(w,packetSource,route,1).has_value();
      passive&=observation::Snapshot().attempts==0;
    }
    Shared::Native::Require(passive,"Dirty delivery projection allocates zero");
    const auto &cache=w.GetMeshService().GetCache();
    const auto checked=[&](const Delivery::Limits &bounds,auto &&invoke)
    {
      const auto before=cache.GetDirtyStorageSourceSnapshot();
      uint64_t requests{};
      const auto charge=[&](glm::ivec3) noexcept {return ++requests<=bounds.additional;};
      ChunkDirtyIngress::Witness ingress(charge,bounds.storage);
      {ChunkDirtyIngress::Scope scope(ingress);invoke();}
      const auto after=cache.GetDirtyStorageSourceSnapshot();
      Shared::Native::Require(ingress.valid&&before.Complete()&&after.Complete()&&
          before.owner==bounds.storage.owner&&after.owner==before.owner&&
          after.heap.requested<=bounds.storage.retained,"same cache delivery footprint");
      for(size_t i=0;i<after.Count;++i)
      {
        const auto &cell=after.cells[i],&max=bounds.storage.cells[i];
        Shared::Native::Require(cell.elements<=max.elements&&cell.capacity<=max.capacity&&
            cell.requested<=max.requested&&cell.buffer_requested<=max.buffer_requested,
            "delivery cell escaped its predicted storage");
      }
      out["dirty_delivery"].push_back({{"additional",bounds.additional},{"requests",requests},
          {"retries",bounds.retries},{"deferred",bounds.deferred},{"packets",bounds.packets},
          {"deliveries",bounds.deliveries},{"per_delivery",bounds.per_delivery},
          {"pre",{before.cells[0].elements,before.cells[1].elements,before.cells[8].elements,before.cells[9].elements}},
          {"coordinates",bounds.storage.coordinates},{"actual",after.heap.requested},{"bound",bounds.storage.retained}});
    };
    const auto &profile=w.GetProceduralSettings();
    out["dirty_profile"]={profile.MinHeight,profile.MaxHeight,profile.SeaLevel};
    out["dirty_credit"]={packetSource.cap,packetSource.minimum,packetSource.delivery.admission.max_drain};
    Witness watch{w,w.GetColumnRecords(),owner,w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()};
    watch.expected=Shared::Full(f)?ColumnRecordProducerKind::CoordinatorPublishProgress:ColumnRecordProducerKind::CoordinatorLitCommitted;
    watch.api=Shared::Full(f)?ColumnRecordBirthCell::Publish:ColumnRecordBirthCell::Raw;
    watch.capture_at=prefix;
    Witness recovery{w,w.GetColumnRecords(),owner,w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()};
    recovery.expected=watch.expected;recovery.api=watch.api;recovery.recovery_sources=true;
    const auto before_owner=Shared::Callbacks::DeliveryOwners(w,f.physical.coord);bool propagated=false;size_t refusals=0;
    out["initial_allocation_point"]=Shared::Callbacks::ReportPipelinePoint(Shared::Callbacks::PipelineAllocationPoint(w,f.physical.coord));
    if(prefix<0){checked(*limit,[&]{Witness::Scope observed(watch);Shared::Operation(f);});}
    else
    {
      checked(*limit,[&]{observation::Scope denied(static_cast<size_t>(prefix));Witness::Scope observed(watch);
        try{Shared::Operation(f);}catch(const std::bad_alloc &){propagated=true;}});
      refusals=observation::Snapshot().refusals;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
      out["allocation_point_captured"]=watch.have_point;out["allocation_point"]=Shared::Callbacks::ReportPipelinePoint(watch.point);
      out["attempts"]=watch.attempts;out["request_sizes"]=Json::array();for(size_t n=0;n<std::min(watch.attempts,watch.sizes.size());++n)out["request_sizes"].push_back(watch.sizes[n]);
      out["refusal_operation"]=Shared::Inspect(f);out["before_owner"]=before_owner;out["refusal_owner"]=Shared::Callbacks::DeliveryOwners(w,f.physical.coord);
      const auto &s=out["refusal_operation"];const auto &owned=out["refusal_owner"];
      out["accepted_before_retry"]=s["data_preserved"]&&s["accepted_record_preserved"]&&
        (s["predecessor_preserved"]||(s["current"]&&s["publication"].get<uint32_t>()>f.physical.publication))&&
        owned["accepted_work_owned"]&&owned["incarnation"]==before_owner["incarnation"]&&owned["world_epoch"]==before_owner["world_epoch"];
      Shared::Native::Require(refusals>0&&!watch.foreign&&out["accepted_before_retry"],"actual original pipeline refusal preserves real data/predecessor/identity/owner");
      unsigned rounds=0;auto &mesh=w.GetMeshService();
      for(;rounds<8;++rounds)
      {
        Shared::InTime(f);UFrameDeadline::Get().BeginFrame(50);
        {Witness::Scope observed(recovery);
          mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),8);
          if(Shared::Full(f))mesh.ConsumeGpuApplyBacklog(w.GetBlockWorld(),w.GetBlockRegistry(),4,4,50.0);
          mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,false,0,50.0,false);}
        Shared::Native::Require(mesh.GetCache().WaitForAsyncMeshIdleFor(std::chrono::milliseconds(1000)),"normal recovery worker completes within original physical deadline");
        const auto state=Shared::Inspect(f);
        if(state["current"]&&!bool(state["cpu_owner"])&&!bool(state["pending_gpu"])&&state["publication"].get<uint32_t>()>f.physical.publication){++rounds;break;}
        if(Shared::Full(f))std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      out["recovery_rounds"]=rounds;out["recovery_owner"]=Shared::Callbacks::DeliveryOwners(w,f.physical.coord);
      out["recovery_source_before_node"]=recovery.semantic;out["recovery_foreign_requests"]=recovery.foreign;out["recovery_record_node_requests"]=recovery.nodes;
    }
    out["operation"]=Shared::Inspect(f);out["operation_kicks"]=f.operation_kicks;out["operation_finishes"]=f.operation_finishes;
    out["source_before_node"]=watch.semantic;out["record_node_requests"]=watch.nodes;out["foreign_requests"]=watch.foreign;out["attempts"]=watch.attempts;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite actual pipeline ordinary request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    Shared::Native::Require(!watch.foreign&&watch.semantic&&(prefix>=0||(watch.nodes==size_t(!f.accepted_record)&&Shared::OperationComplete(f,out["operation"]))),"actual main-thread pipeline operation/source/normal callback effects");
    out["consumer"]=Shared::Finish(f,[&](auto &&consume){
      const auto fresh=Delivery::Read(w,owner.ReadGpuRecordDomain(w),Delivery::Path::Consume,4);
      Shared::Native::Require(fresh.has_value(),"fresh finish projection");
      checked(*fresh,consume);
    });Shared::Native::Require(out["consumer"]["complete"],"actual current GPU/CPU physical consumer");
    if(prefix>=0)
    {
      out["progress_preserved"]=Shared::Full(f)?out["consumer"]["progress"].get<unsigned>()>=f.before_progress+2:
        out["consumer"]["progress"].get<unsigned>()==f.before_progress;
      Shared::Native::Require(recovery.semantic&&out["progress_preserved"],"original kick and finish progress or actual no-GPU fallback preserved");
    }
    if(prefix<0)
    {
      const auto retired=owner.ReadGpuRecordDomain(w);
      Shared::Native::Require(retired.valid&&!retired.queued&&!retired.dispatched&&!retired.kicked&&
          !retired.waiting&&!retired.handoff&&!retired.reserved&&!retired.Same(packetSource),
          "consumer retires packet and previous source expires");
      out["gpu_source"]["retired"]=retired.reserved;
    }
    if(checkDeferred&&prefix<0)
    {
      auto &mesh=w.GetMeshService();
      const auto coord=f.physical.coord;
      size_t failures{};
      {
        observation::Scope denied(0);
        mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);
        failures=observation::Snapshot().refusals;
      }
      const auto lane=[&]{
        int32_t index{},size{};
        return cache.GetDirtyQueueTrace(coord,index,size);
      };
      Shared::Native::Require(failures&&cache.IsChunkMeshDirty(coord)&&lane()==0,"refused immediate ticket is deferred");
      for(int budget:{0,1})
      {
        const auto fresh=Delivery::Read(w,owner.ReadGpuRecordDomain(w),Delivery::Path::Async,budget);
        Shared::Native::Require(fresh.has_value(),"deferred retry projection");
        checked(*fresh,[&]{mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),budget);});
        Shared::Native::Require(cache.IsChunkMeshDirty(coord)&&lane()==budget&&
            out["dirty_delivery"].back()["requests"]==budget,"exact deferred admission by drain budget");
      }
      mesh.GetCache().RemoveChunk(coord);
      Shared::Native::Require(!cache.IsChunkMeshDirty(coord),"retire accepted deferred ticket");
      out["deferred_refusals"]=failures;
      out["deferred_retired"]=true;
    }
    out["physical_seconds"]=Shared::Seconds(f);out["profile"]=Shared::Full(f)?"full":"flat";
    out["gpu_progress_emitted"]=out["operation"]["progress"].get<unsigned>()>f.before_progress&&f.operation_kicks>0;
    out["status"]=prefix<0?"PASS_MEASURED_ORIGINAL_PIPELINE_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN":"PASS_ORIGINAL_PIPELINE_REFUSAL_CURRENT_PROGRESS_RECOVERY_FULL817_NATIVE_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
