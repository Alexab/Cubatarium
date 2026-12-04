#pragma once
#include "Test/ColumnRecordBirthSourceFixture.h"

namespace cutum
{
// Test-only observation of the actual ordinary allocation boundary. No
// production callback, queue owner or publication is supplied by this fixture.
struct WorldRecordWriterAllocationWitness
{
  UWorld &world;glm::ivec2 column;
  std::array<size_t,64> sizes{};size_t attempts{},node_requests{};
  bool source_before{true};
  static inline WorldRecordWriterAllocationWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;
    ++w->attempts;
    auto &store=w->world.GetColumnRecords();
    const auto source=store.ReadBirthSource();
    if(bytes==304&&source.has_last&&source.last.column==w->column&&!store.Find(w->column))
    {
      ++w->node_requests;
      w->source_before&=source.Known()&&source.world==&w->world&&source.store==&store&&
        source.manager==&w->world.GetBlockWorld().GetChunkManager()&&source.last.api==ColumnRecordBirthCell::Emerge&&
        source.last_frame==w->world.GetStreamingFrameEpoch()&&source.AttemptsUpper()>store.Size();
    }
  }
  struct Scope
  {
    explicit Scope(WorldRecordWriterAllocationWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunWorldRecordWriters(const std::filesystem::path &report,int selected,int prefix)
{
  (void)report;using Watch=WorldRecordWriterAllocationWitness;
  Json out={{"schema","column-record-world-writers-b03.v1"},{"status","FAIL"},
    {"scenarios",Json::array()},{"B03_complete",false},{"M04_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  try
  {
    Require(selected>=-1&&selected<8&&prefix>=-1&&prefix<64&&(selected>=0||prefix<0),"finite isolated World writer scenario/prefix");
    out["selected_scenario"]=selected;out["selected_prefix"]=prefix;out["isolated_case"]=selected>=0;
    const glm::ivec2 target(-20,30),retained(90,-90);const glm::ivec3 ground(target.x,0,target.y),data(1000,1,-1000);
    const char *names[]={"emerge-cold","emerge-cold-valid-cache","emerge-existing-valid-cache","render-ready-existing-valid-cache",
      "pending-cold","pending-cold-valid-cache","pending-expand","pending-expand-clamped-valid-cache"};
    const auto cache_case=[](int kind){return kind==1||kind==2||kind==3||kind==5||kind==7;};
    const auto setup=[&](UWorld &w,int kind){TerrainIoInstallSourceProbe::Registry(w);w.BlockWorld.SetBlock(data,8);
      auto &r=w.GetColumnRecords().GetOrCreate(retained);r.pending_light=true;
      ColumnWorkItem intent{};intent.column=retained;intent.kind=ColumnWorkKind::RemeshSeam;intent.cy=-3;intent.priority=71;intent.scan_full_focus=true;
      w.GetColumnRecords().NoteFlowIntent(intent,17);
      if(kind==2||kind==3)w.SetColumnEmergeState(ground,ColumnEmergeState::VoxelsReady);
      if(kind==6||kind==7)w.NotePendingLightBeforeMesh(ground,-64,-49,"b03-existing-band");
      if(cache_case(kind)){w.CountUnfinishedVisualNear(ground,0);Require(w.UnfinishedVisualCache.valid&&w.UnfinishedVisualCache.dirty_cols.empty(),"real production readiness cache is valid before admission");}
    };
    const auto invoke=[&](UWorld &w,int kind){if(kind<4)w.SetColumnEmergeState(ground,kind==3?ColumnEmergeState::RenderReady:ColumnEmergeState::Lighting);
      else w.NotePendingLightBeforeMesh(ground,kind==7?-1000:-64,kind==7?1000:-17,"b03-actual-band");};
    const auto preserved=[&](const UWorld &w,int kind){const auto *r=w.GetColumnRecords().Find(retained);if(!r||!r->pending_light||w.BlockWorld.GetBlock(data)!=8)return false;
      const auto &i=r->flow_intent[static_cast<size_t>(ColumnWorkKind::RemeshSeam)];
      if(!i.pending||i.cy!=-3||i.priority!=71||!i.scan_full_focus||r->flow_intent_epoch!=17)return false;
      if(kind==6||kind==7){const auto it=w.PendingLightBeforeMesh.find(target);if(it==w.PendingLightBeforeMesh.end()||!it->second.Contains(-4))return false;
        size_t scan=0;for(auto key:w.PendingLightRepairScan)scan+=key==target;if(scan!=1)return false;}
      return true;};
    const auto consistent=[&](const UWorld &w){int lighting=0,meshing=0,render=0;for(const auto &row:w.ColumnEmergeStates){lighting+=row.second==ColumnEmergeState::Lighting;meshing+=row.second==ColumnEmergeState::Meshing;render+=row.second==ColumnEmergeState::RenderReady;}
      if(lighting!=w.ColumnLightingTelemetryN||meshing!=w.ColumnMeshingTelemetryN||render!=w.ColumnRenderReadyTelemetryN)return false;
      const auto it=w.ColumnEmergeStates.find(target);const auto *r=w.GetColumnRecords().Find(target);
      return it==w.ColumnEmergeStates.end()?(!r||r->emerge==ColumnEmergeState::Empty):(r&&r->emerge==it->second);};
    const auto complete=[&](const UWorld &w,int kind){const auto *r=w.GetColumnRecords().Find(target);const auto state=kind==3?ColumnEmergeState::RenderReady:ColumnEmergeState::Lighting;
      if(!r||r->emerge!=state||w.GetColumnEmergeState(ground)!=state||!consistent(w)||!preserved(w,kind))return false;
      if(cache_case(kind)){if(!w.UnfinishedVisualCache.valid)return false;bool dirty=false;for(auto key:w.UnfinishedVisualCache.dirty_cols)dirty|=key==target;if(!dirty)return false;}
      if(kind>=4){const auto it=w.PendingLightBeforeMesh.find(target);if(it==w.PendingLightBeforeMesh.end())return false;
        const int lo=kind==7?w.ProceduralTemplate.MinHeight:std::max(-64,w.ProceduralTemplate.MinHeight);
        const int hi=kind==7?w.ProceduralTemplate.MaxHeight:std::min(-17,w.ProceduralTemplate.MaxHeight);
        for(int cy=FloorDiv(lo,CHUNK_SIZE);cy<=FloorDiv(hi,CHUNK_SIZE);++cy)if(!it->second.Contains(cy))return false;
        size_t scan=0;for(auto key:w.PendingLightRepairScan)scan+=key==target;
        if(scan!=1||r->legal_dark_settled||r->visual_obligation!=VisualObligation::LightRepair)return false;}
      return true;};
    size_t prefixes=0,failures=0;bool all=true;
    for(int kind=selected<0?0:selected;kind<(selected<0?8:selected+1);++kind)
    {
      size_t requests=0,nodes=0;std::array<size_t,64> sizes{};bool baseline=true;
      if(prefix<0){UWorld w(nullptr,nullptr);setup(w,kind);Watch watch{w,target};{Watch::Scope observed(watch);invoke(w,kind);}requests=watch.attempts;nodes=watch.node_requests;sizes=watch.sizes;baseline=complete(w,kind)&&watch.source_before;}
      Require(requests<64,"finite observed B03 operation allocation prefix count");Json rows=Json::array();
      for(size_t cutoff=prefix<0?0:static_cast<size_t>(prefix);cutoff<(prefix<0?0:static_cast<size_t>(prefix+1));++cutoff)
      {
        bool propagated=false,old_kept=false,after_consistent=false,retried=false,source_before=false;size_t attempts=0,refusals=0,node_requests=0;
        {
          UWorld w(nullptr,nullptr);setup(w,kind);Watch watch{w,target};
          {observation::Scope deny(cutoff);Watch::Scope observed(watch);try{invoke(w,kind);}catch(const std::bad_alloc &){propagated=true;}const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;}
          old_kept=preserved(w,kind);after_consistent=consistent(w);source_before=watch.source_before;node_requests=watch.node_requests;
          invoke(w,kind);retried=complete(w,kind);
        }
        const bool refused=refusals>0;const bool passed=refused&&attempts>=cutoff+1&&old_kept&&after_consistent&&source_before&&retried;all&=passed;++prefixes;failures+=!passed;
        rows.push_back({{"prefix",cutoff},{"refused",refused},{"ordinary_refusals",refusals},{"bad_alloc_propagated",propagated},{"attempts",attempts},{"retained_data_and_intent",old_kept},{"state_and_telemetry_consistent",after_consistent},{"source_before_node",source_before},{"node_requests",node_requests},{"same_input_retry_complete",retried},{"passed",passed}});
      }
      all&=baseline;Json request_sizes=Json::array();for(size_t i=0;i<requests;++i)request_sizes.push_back(sizes[i]);
      out["scenarios"].push_back({{"id",kind},{"name",names[kind]},{"baseline_measured",prefix<0},{"baseline_complete",baseline},{"baseline_requests",requests},{"request_sizes",request_sizes},{"baseline_record_node_requests",nodes},{"prefixes",rows}});
    }
    out["allocation_prefixes"]=prefixes;out["failed_prefixes"]=failures;out["checked_rows_passed"]=all;out["C02_complete"]=false;
    if(all)out["status"]="PASS_FOCUSED_C02_CASE_REQUIRES_ISOLATED_SET_AND_FULL_B03";
    else out["exception"]="actual World state or accepted range does not complete consistently after original allocation refusal and identical retry";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
