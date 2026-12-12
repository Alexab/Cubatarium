#pragma once
#include "Test/ColumnRetrySampleSourceFixture.h"
#include "Core/Memory/RootStorageSource.h"

namespace cutum
{
struct RecordBirthAllocationWitness
{
  const UColumnRecordStore &store;
  ColumnRecordBirthInput expected;
  const void *world{},*manager{};
  uint64_t frame{},prior_revision{},expected_count{};
  size_t seen{};bool input_before{true},declaration_before{true};
  static inline RecordBirthAllocationWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w||bytes!=304)return;
    ++w->seen;const auto s=w->store.ReadBirthSource();
    w->input_before&=s.reserved_nodes==s.live_nodes+1&&
        s.AdmissionBytesUpper()==(s.live_nodes+2)*304&&!s.TypedNodesUpper();
    w->input_before&=s.has_last&&s.last.Same(w->expected)&&s.world==w->world&&s.manager==w->manager&&
      s.last_frame==w->frame&&s.revision>w->prior_revision&&!w->store.Find(w->expected.column);
    w->declaration_before&=s.declarations[static_cast<unsigned>(w->expected.api)]==w->expected_count;
  }
  struct Scope
  {
    explicit Scope(RecordBirthAllocationWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRecordBirth(const std::filesystem::path &report)
{
  (void)report;using Cell=ColumnRecordBirthCell;using Watch=RecordBirthAllocationWitness;
  Json out={{"schema","column-record-birth-common-m04-i.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"B01_complete",false},{"B02_complete",false},{"M04_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const auto source=[](UWorld &w){return w.GetColumnRecords().ReadBirthSource();};
    const auto current=[&](UWorld &w,uint64_t upper){const auto s=source(w);Require(s.Known()&&s.covered==2047&&s.AttemptsUpper()==upper&&w.GetColumnRecords().IsBirthSourceCurrent(s),"actual bound common record birth source");return s;};
    const auto queries=[&](UWorld &w,bool known){const auto before=source(w);auto stale=before;++stale.revision;const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool okay=before.Known()==known;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=source(w);okay&=s.Same(before)&&w.GetColumnRecords().IsBirthSourceCurrent(s)==known&&!w.GetColumnRecords().IsBirthSourceCurrent(stale)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight current/stale birth queries allocate0 and preserve strong owners");return attempts;};
    UWorld boundary_world(nullptr,nullptr);auto &boundary_store=boundary_world.GetColumnRecords();const glm::ivec3 data(-1000,1,1000);boundary_world.BlockWorld.SetBlock(data,8);
    const glm::ivec2 retained(-1,1),fresh(-2,2);boundary_store.SetEmerge(retained,ColumnEmergeState::Lighting);const auto before=boundary_store.ReadBirthSource();
    Watch watch{boundary_store,{fresh,Cell::Raw},&boundary_world,&boundary_world.BlockWorld.GetChunkManager(),boundary_world.GetStreamingFrameEpoch(),before.revision,1};
    {Watch::Scope observed(watch);boundary_store.GetOrCreate(fresh).pending_light=true;}
    const auto initial=source(boundary_world);const auto bytes=boundary_store.GetAllocationSnapshot().live_bytes;
    const std::array<bool,3> boundary{boundary_world.BlockWorld.GetBlock(data)==8&&boundary_store.Find(retained)&&boundary_store.Find(retained)->emerge==ColumnEmergeState::Lighting&&boundary_store.Find(fresh)&&boundary_store.Find(fresh)->pending_light,
      watch.seen==1&&watch.input_before&&boundary_store.Size()==2&&bytes==304*3,
      initial.Known()&&initial.covered==2047&&initial.declarations[0]==1&&initial.declarations[3]==1&&initial.AttemptsUpper()==2&&initial.NodeBytesUpper()==bytes&&watch.declaration_before};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[0];out["boundary_covered"]=initial.covered;
    Require(boundary==std::array<bool,3>{true,true,true},"actual before-insertion record source boundary");
    pass("D1",{{"actual_source_before_node",true},{"observed_node_requests",watch.seen},{"physical_records",2},{"physical_node_and_sentinel_bytes",bytes},{"source_upper",2},{"input_world_bound",true}});

    const auto input=[](unsigned api,glm::ivec2 key){ColumnRecordBirthInput s;s.column=key;s.api=static_cast<Cell>(api);
      if(s.api==Cell::Intent){s.value=static_cast<int>(ColumnWorkKind::RemeshSeam);s.secondary=-3;s.priority=71;s.epoch=17;s.scan_full_focus=true;}
      if(s.api==Cell::Stage)s.value=static_cast<int>(ColumnJobStage::Meshing);
      if(s.api==Cell::Emerge)s.value=static_cast<int>(ColumnEmergeState::Lighting);
      if(s.api==Cell::Desired)s.value=static_cast<int>(ColumnDesiredStage::RemeshSeam);
      if(s.api==Cell::Visual)s.value=static_cast<int>(ColumnVisualState::NeedRelight);
      if(s.api==Cell::FaceDebt)s.value=2;
      if(s.api==Cell::FaceMask)s.value=3;
      if(s.api==Cell::ClearDebt)s.value=-1;
      return s;};
    const auto invoke=[&](UColumnRecordStore &store,const ColumnRecordBirthInput &s){switch(s.api){
      case Cell::Raw:store.GetOrCreate(s.column).pending_light=true;break;
      case Cell::Intent:{ColumnWorkItem item{};item.column=s.column;item.kind=static_cast<ColumnWorkKind>(s.value);item.cy=s.secondary;item.priority=s.priority;item.scan_full_focus=s.scan_full_focus;store.NoteFlowIntent(item,s.epoch);break;}
      case Cell::Stage:store.SetFlowJobStage(s.column,static_cast<ColumnJobStage>(s.value));break;
      case Cell::Emerge:store.SetEmerge(s.column,static_cast<ColumnEmergeState>(s.value));break;
      case Cell::Desired:store.SetDesired(s.column,static_cast<ColumnDesiredStage>(s.value));break;
      case Cell::Visual:store.SetVisual(s.column,static_cast<ColumnVisualState>(s.value));break;
      case Cell::Publish:store.NotePublishProgress(s.column);break;
      case Cell::Stall:store.NotePreferKickStall(s.column);break;
      case Cell::FaceDebt:store.NoteFaceDebt(s.column,s.value);break;
      case Cell::FaceMask:store.ApplyFaceDebtMask(s.column,static_cast<uint8_t>(s.value));break;
      case Cell::ClearDebt:store.ClearFaceDebt(s.column,s.value);break;
      default:Require(false,"known actual store API");}};
    const auto fields=[&](const UColumnRecordStore &store,const ColumnRecordBirthInput &s){const auto *r=store.Find(s.column);if(!r)return false;switch(s.api){
      case Cell::Raw:return r->pending_light;
      case Cell::Intent:{const auto &i=r->flow_intent[static_cast<size_t>(s.value)];return r->flow_intent_epoch==s.epoch&&i.pending&&i.cy==s.secondary&&i.priority==s.priority&&i.scan_full_focus;}
      case Cell::Stage:return store.GetFlowJobStage(s.column)==ColumnJobStage::Meshing;
      case Cell::Emerge:return r->emerge==ColumnEmergeState::Lighting;
      case Cell::Desired:return r->desired==static_cast<ColumnDesiredStage>(s.value);
      case Cell::Visual:return r->visual==ColumnVisualState::NeedRelight;
      case Cell::Publish:return r->publish_progress_frames==1;
      case Cell::Stall:return r->prefer_kick_stall_frames==1;
      case Cell::FaceDebt:return r->face_debt_mask==4&&r->face_debt_frames==1;
      case Cell::FaceMask:return r->face_debt_mask==3&&r->face_debt_frames==1;
      case Cell::ClearDebt:return r->face_debt_mask==0&&r->face_debt_frames==0;
      default:return false;}};
    UWorld matrix(nullptr,nullptr);auto &store=matrix.GetColumnRecords();Json api_rows=Json::array();
    for(unsigned api=0;api<11;++api){const auto s=input(api,{-100-static_cast<int>(api),100});const auto prior=source(matrix);Watch observed{store,s,&matrix,&matrix.BlockWorld.GetChunkManager(),matrix.GetStreamingFrameEpoch(),prior.revision,1};size_t calls=0;
      {Watch::Scope witness(observed);invoke(store,s);calls=observed.seen;}
      Require(calls==1&&observed.seen==1&&observed.input_before&&observed.declaration_before&&fields(store,s),"all11 real cold APIs declare exact input before one node allocation");const auto cold=current(matrix,api+1);
      size_t hot_calls=SIZE_MAX;{observation::Scope refuse(0);invoke(store,s);hot_calls=observation::Snapshot().attempts;}
      Require(!hot_calls&&source(matrix).Same(cold)&&store.Size()==api+1,"actual existing key writes coalesce without a new declaration or allocation");
      api_rows.push_back({{"api",api},{"cold_requests",calls},{"before_input",observed.input_before},{"before_declaration",observed.declaration_before},{"hot_requests",hot_calls}});}
    const auto noops=source(matrix);store.SetFlowJobStage({300,300},ColumnJobStage::Absent);store.ApplyFaceDebtMask({301,301},0);
    Require(!store.Find({300,300})&&!store.Find({301,301})&&source(matrix).Same(noops),"original missing Absent and zero-mask branches stay noncreating");
    pass("D2",{{"actual_api_rows",api_rows},{"api_count",11},{"physical_nodes",11},{"noncreating_branches",2},{"missing_clear_debt_creates",true}});

    Json refusal_rows=Json::array();
    for(unsigned api=0;api<11;++api){UWorld w(nullptr,nullptr);w.BlockWorld.SetBlock(data,8);auto &r=w.GetColumnRecords();r.GetOrCreate(retained).pending_light=true;const auto s=input(api,{-200-static_cast<int>(api),200});const auto prior=source(w);const auto initial_bytes=r.GetAllocationSnapshot().live_bytes;bool refused=false;size_t attempts=0;
      Watch observed{r,s,&w,&w.BlockWorld.GetChunkManager(),w.GetStreamingFrameEpoch(),prior.revision,prior.declarations[api]+1};{observation::Scope fail(0);Watch::Scope witness(observed);try{invoke(r,s);}catch(const std::bad_alloc &){refused=true;}attempts=observation::Snapshot().attempts;}
      Require(refused&&attempts==1&&observed.seen==1&&observed.input_before&&observed.declaration_before&&!r.Find(s.column)&&r.Find(retained)->pending_light&&r.GetAllocationSnapshot().live_bytes==initial_bytes&&w.BlockWorld.GetBlock(data)==8,"each actual node refusal preserves old owner/data and pre-insertion declaration");
      Require(current(w,2).last.Same(s),"refused real producer input remains conservative");invoke(r,s);Require(fields(r,s)&&current(w,3).NodeBytesUpper()>=r.GetAllocationSnapshot().live_bytes&&r.Size()==2,"same actual API retry succeeds without losing prior owner");
      Require(prior.AdmissionBytesUpper(true)==initial_bytes+304&&
              source(w).AdmissionBytesUpper()==initial_bytes+304&&
              source(w).reserved_nodes==2&&!source(w).TypedNodesUpper(),
              "only the successful retry retains one reservation");
      r.Erase(s.column);
      Require(source(w).AdmissionBytesUpper()==initial_bytes&&source(w).AttemptsUpper()==3,
              "retirement releases one slot without forgetting attempts");
      refusal_rows.push_back({{"api",api},{"prefixes",1},{"before_allocation",true},{"old_data_retained",true},{"retry_source_upper",3},{"actual_nodes",2},
                              {"retry_bytes",initial_bytes+304},{"after_erase_bytes",*source(w).AdmissionBytesUpper()}});}
    pass("D3",{{"actual_api_refusals",refusal_rows},{"node_prefixes_total",11},{"same_input_retries",11},{"old_data_preserved",true}});

    auto old=source(matrix);store.Erase({-100,100});Require(store.Size()==10&&source(matrix).AttemptsUpper()==11&&!store.IsBirthSourceCurrent(old),"real erase retires node without erasing conservative declaration interval");store.GetOrCreate({-100,100});current(matrix,12);old=source(matrix);store.Clear();Require(current(matrix,0).epoch!=old.epoch&&!store.IsBirthSourceCurrent(old)&&store.GetAllocationSnapshot().live_bytes==304,"real clear resets declarations only after all nodes retire");
    UColumnRecordStore unbound;unbound.GetOrCreate({1,1});Require(!unbound.ReadBirthSource().Known()&&!unbound.ReadBirthSource().AttemptsUpper()&&unbound.GetAllocationSnapshot().live_bytes==608,"unbound allocator bytes never qualify world producer source");
    old=current(matrix,0);matrix.AdvanceStreamingFrameEpoch();Require(!store.IsBirthSourceCurrent(old),"actual frame change rejects old source");old=current(matrix,0);matrix.BlockWorld.SetBlock({1,1,1},8);Require(!store.IsBirthSourceCurrent(old),"actual input revision change rejects old context");
    old=source(matrix);size_t forged=0;const auto reject=[&](ColumnRecordBirthSource x){Require(!store.IsBirthSourceCurrent(x),"forged common birth source rejects");++forged;};auto x=old;x.store=&unbound;reject(x);x=old;x.world=&boundary_world;reject(x);x=old;x.manager=&boundary_world;reject(x);x=old;++x.frame;reject(x);x=old;++x.input_revision;reject(x);x=old;++x.epoch;reject(x);x=old;++x.revision;reject(x);x=old;++x.declarations[0];reject(x);x=old;++x.last.column.x;reject(x);x=old;x.covered&=~1u;Require(!x.Known(),"missing actual source row rejects");reject(x);x=old;x.declarations[0]=UINT64_MAX;x.declarations[1]=1;Require(!x.AttemptsUpper(),"checked declaration sum overflow cannot qualify zero");reject(x);
    ColumnRecordBirthSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);expired=replaced->GetColumnRecords().ReadBirthSource();const auto *address=&*replaced;replaced.reset();Require(expired.clock.expired()&&!expired.Known(),"actual world destruction expires borrowed source");replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&!replaced->GetColumnRecords().IsBirthSourceCurrent(expired),"actual same-address replacement rejects old binding");replaced.reset();
    const auto saved_revision=store.Birth.revision;store.Birth.revision=UINT64_MAX;store.GetOrCreate({700,700});Require(store.Birth.revision==UINT64_MAX&&!source(matrix).Known()&&store.Find({700,700}),"actual exhausted source does not wrap or remove accepted data");const auto unknown_queries=queries(matrix,false);store.Birth.revision=saved_revision;store.Clear();current(matrix,0);
    pass("D4",{{"real_erase_recreate_clear",true},{"unbound_source_qualified",false},{"forged_controls",forged},{"frame_input_expired_replacement",true},{"actual_exhaustion_no_wrap",true},{"unknown_query_requests",unknown_queries}});

    const auto cleared=source(matrix);
    Require(cleared.TypedNodesUpper()==0&&cleared.AdmissionBytesUpper()==304&&
            cleared.AdmissionBytesUpper(true)==608,"fresh sentinel and one future call");
    auto excess=cleared;
    excess.reserved_nodes=excess.live_nodes=excess.declarations[0]=SIZE_MAX/304-1;
    Require(excess.AdmissionBytesUpper()&&!excess.AdmissionBytesUpper(true),
            "checked next-call overflow");
    unsigned mapped=0;
    using Kind=ColumnRecordProducerKind;
    for(unsigned i=1;i<static_cast<unsigned>(Kind::Count);++i)
    {
      const auto api=ColumnRecordProducerApi(static_cast<Kind>(i));
      Require(api&&*api<Cell::Count&&*api!=Cell::Visual,"actual typed entry");
      ++mapped;
    }
    Require(mapped==28&&!ColumnRecordProducerApi(Kind::Unknown)&&!ColumnRecordProducerApi(Kind::Count),
            "finite producer set");
    out["admission"]={{"typed_kinds",mapped},{"api_count",11},{"node_overflow_rejected",true},
                      {"producer_bytes",sizeof(ColumnRecordProducerData)},{"empty_next_bytes",608}};
    const auto active_queries=queries(boundary_world,true),empty_queries=queries(matrix,true);UColumnRecordStore bytes_store;const auto base=bytes_store.GetAllocationSnapshot().live_bytes;bytes_store.GetOrCreate({1,1});const auto node=bytes_store.GetAllocationSnapshot().live_bytes-base;
    const auto root=GetRootStorageLayout();const auto fixed=UColumnRecordStore::GetBirthSourceInlineBytes();
    out["layout_before_gate"]={{"node",node},{"sentinel",base},{"fixed_source",fixed},
      {"root_supported",root.supported},{"root_objects",root.objects},{"root_coallocated",root.coallocated},
      {"world_expected",19728+fixed},{"world_coallocated_expected",19744+fixed}};
#if defined(_WIN64) && defined(_MSVC_STL_VERSION)
    out["layout_before_gate"]["compiler"]=_MSC_VER;
    out["layout_before_gate"]["stl_version"]=_MSVC_STL_VERSION;
    out["layout_before_gate"]["stl_update"]=_MSVC_STL_UPDATE;
    out["layout_before_gate"]["iterator_debug_level"]=_ITERATOR_DEBUG_LEVEL;
    out["layout_before_gate"]["independent_world_coallocation_size"]=sizeof(std::_Ref_count_obj2<UWorld>);
#endif
    Require(base==304&&node==304&&root.supported&&root.objects[0]==19728+fixed&&root.coallocated[0]==19744+fixed,"fixed source state priced in actual world/root coallocation with unchanged304-byte nodes");
    pass("D5",{{"queries_per_state",8},{"active_and_stale_query_requests",active_queries},{"empty_and_stale_query_requests",empty_queries},{"record_node_bytes",node},{"record_sentinel_bytes",base},{"fixed_store_source_bytes",fixed},{"world_bytes",root.objects[0]},{"world_coallocated_bytes",root.coallocated[0]},{"prior_world_bytes",19728},{"prior_world_coallocated_bytes",19744},{"new_per_record_fields",0},{"new_heap_owners",0}});
    out["status"]="PASS_FOCUSED_M04_I_COMMON_SOURCE_REQUIRES_AFFECTED_CONTROL_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
