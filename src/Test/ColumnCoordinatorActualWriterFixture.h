#pragma once
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"
#include "Test/ColumnCoordinatorRecordWriterFixture.h"
#include "Test/Native/CoordinatorPhysicalWriterCases.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Math/ChunkMeshFace.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "World/Lighting/RelightInputValidation.h"

namespace cutum::coordinator_actual_writer_fixture
{
using Json=nlohmann::json;
inline bool Implemented(int n){return n==0||n==1||n==3||n==4||(n>=9&&n<=35);}
struct Witness
{
  UWorld &world;UColumnRecordStore &records;UChunkRenderDemandStore &demands;
  UChunkEmergeCoordinator &owner;glm::ivec3 coord;
  ColumnRecordProducerKind kind;ColumnRecordBirthCell api;int value{};
  uint64_t epoch{},incarnation{},light{};
  std::array<size_t,1024> sizes{};size_t attempts{},nodes{};
  bool common{true},semantic{true};
  uint8_t record_debt_seen{},peer_debt_seen{},overlay_debt_seen{},intent_mask_seen{};
  uint64_t intent_epoch_seen{},intent_generation_seen{};
  std::array<ColumnFlowIntent,4> intents_seen{};
  bool accepted_intents_consistent{true};
  static bool Covers(const ColumnFlowIntent &current,const ColumnFlowIntent &accepted) noexcept
  {
    return current.pending&&current.priority>=accepted.priority&&
        (current.cy==accepted.cy||current.cy==kColumnWorkWholeColumnCy)&&
        (current.scan_full_focus||!accepted.scan_full_focus);
  }
  bool AcceptedIntentsPreserved() const noexcept
  {
    if(!accepted_intents_consistent)return false;
    if(!intent_mask_seen)return true;
    const auto *record=records.Find({coord.x,coord.z});
    if(!record||record->flow_intent_epoch!=intent_epoch_seen||
        record->flow_intent_generation!=intent_generation_seen)return false;
    for(unsigned n=0;n<4;++n)if((intent_mask_seen&(1u<<n))&&!Covers(record->flow_intent[n],intents_seen[n]))return false;
    return true;
  }
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;
    ++w->attempts;
    auto &store=w->records;const glm::ivec2 col(w->coord.x,w->coord.z);
    const auto *record=store.Find(col);
    if(record)
    {
      w->record_debt_seen=static_cast<uint8_t>(w->record_debt_seen|record->face_debt_mask);
      for(unsigned n=0;n<4;++n)if(record->flow_intent[n].pending)
      {
        if(!w->intent_mask_seen){w->intent_epoch_seen=record->flow_intent_epoch;w->intent_generation_seen=record->flow_intent_generation;}
        w->accepted_intents_consistent&=record->flow_intent_epoch==w->intent_epoch_seen&&record->flow_intent_generation==w->intent_generation_seen;
        if(w->intent_mask_seen&(1u<<n))w->accepted_intents_consistent&=Covers(record->flow_intent[n],w->intents_seen[n]);
        w->intents_seen[n]=record->flow_intent[n];w->intent_mask_seen=static_cast<uint8_t>(w->intent_mask_seen|(1u<<n));
      }
    }
    if(const auto *demand=w->demands.Find(w->coord))
    {
      w->peer_debt_seen=static_cast<uint8_t>(w->peer_debt_seen|demand->peer_face_debt_mask);
      w->overlay_debt_seen=static_cast<uint8_t>(w->overlay_debt_seen|demand->overlay_face_debt_mask);
    }
    if(bytes!=304||record)return;
    const auto source=store.ReadBirthSource();if(!source.has_last||source.last.column!=col)return;
    ++w->nodes;
    w->common&=source.Known()&&source.world==&w->world&&source.store==&store&&
        source.last.api==w->api&&source.last.value==w->value;
    const auto &p=source.producer.View();
    w->semantic&=source.ProducerAttemptsUpper().has_value()&&
        source.ProducerAttemptsUpper()==source.AttemptsUpper()&&source.last_producer_valid&&
        p.kind==w->kind&&p.world==&w->world&&p.owner==&w->owner&&p.input&&p.position==w->coord&&
        p.items==1&&p.protocol!=0&&p.frame==source.frame&&p.input_revision==source.input_revision&&
        p.source_revision+1==source.revision&&p.epoch==w->epoch&&
        p.incarnation==w->incarnation&&p.light_revision==w->light;
  }
  struct Scope
  {
    explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
struct Regime
{
  bool authority=ChunkDemandAuthorityEnabled(),cutover=ChunkDemandCutoverEnabled();
  explicit Regime(int n){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=n!=0;ChunkDemandCutoverEnabled()=n==2;}
  ~Regime(){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=authority;ChunkDemandCutoverEnabled()=cutover;}
};
inline Json Run(int selected,int prefix=-1,bool consume=false,bool aligned=false,bool drain=false,bool bind=false,bool context=false,bool worker_wait=false,bool peer_edit=false,bool consume_retained=false,bool frame_admit=false,bool edit_halo=false)
{
  Json out={{"schema","column-coordinator-actual-writers-b05.v1"},{"status","FAIL"},
    {"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false},
    {"M04_complete",false},{"N14_complete",false},{"whole_N_qualified",false},
    {"physical_publication_consumer_qualified",false}};
  if(selected<0)
  {
    out["cases"]=Json::array();bool complete=true,failed=false;
    for(int n=0;n<51;++n){auto row=Run(n,-1);failed|=row["status"]=="FAIL";complete&=row.value("implemented",false);out["cases"].push_back(std::move(row));}
    out["status"]=failed?"FAIL":(complete?"PASS_ALL51_OPERATIONS_REQUIRES_ORIGINAL_CUTOFFS_AND_FULL_B05":"INCOMPLETE_ORIGINAL51_OPERATIONS");
    return out;
  }
  if(selected>=51||prefix<-1){out["exception"]="original finite O01-O51 index/prefix";return out;}
  out["implemented"]=Implemented(selected);
  if(!Implemented(selected)){out["status"]="INCOMPLETE_ORIGINAL_PHYSICAL_OPERATION";return out;}
  const auto require=[](bool b,const char *s){if(!b)throw std::runtime_error(s);};
  try
  {
    const bool hold=selected<9,debt=selected>=9&&selected<=11,mask_case=selected>=12;
    const int regime=hold?2:(debt?selected-9:(selected-12)/8);
    static constexpr uint8_t masks[]={0,1,2,4,8,16,32,63};
    const uint8_t mask=mask_case?masks[(selected-12)%8]:0;
    Regime restored_regime(regime);SectionRenderLightBindings bindings;
    size_t binding_calls=0,binding_results=0;
    UWorld world(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(world);
    const auto mode=selected==1?LightingMode::Flat:LightingMode::Full;
    const glm::ivec3 coord=hold?glm::ivec3(0):glm::ivec3(-20,peer_edit?-2:-3,30);
    const glm::ivec2 column(coord.x,coord.z),retained(70,70);
    const glm::ivec3 target(coord.x*16+1,coord.y*16+1,coord.z*16+1),data(1000,target.y,-1000);
    if(aligned)
    {
      require(consume,"aligned variant restricted to actual consumers");
      auto procedural=world.GetProceduralSettings();
      procedural.MinHeight=hold?-16:-64;procedural.MaxHeight=hold?31:(peer_edit?15:-17);procedural.SeaLevel=hold?-8:-40;
      world.SetProceduralSettings(procedural,false);
      world.SetSpawnPoint(glm::vec3(target));
    }
    else if(!hold)world.GetBlockWorld().SetVerticalProfile({-64,-17,-40});
    size_t resident_context_count=0;
    if(context)
    {
      require(bind&&drain&&aligned,"resident input context restricted to binding consumer variant");
      const int y_radius=peer_edit?2:1;
      const int horizontal_radius=edit_halo?3:2;
      require(!edit_halo||(peer_edit&&frame_admit),"extended halo requires full actual edit/admission route");
      for(int dx=-horizontal_radius;dx<=horizontal_radius;++dx)for(int dz=-horizontal_radius;dz<=horizontal_radius;++dz)for(int dy=-y_radius;dy<=y_radius;++dy)
      {
        const auto block=(coord+glm::ivec3(dx,dy,dz))*16+glm::ivec3(8);
        world.GetBlockWorld().SetBlock(block,8);world.GetBlockWorld().SetBlock(block,0);
        require(world.GetBlockWorld().GetChunkManager().HasChunk(coord+glm::ivec3(dx,dy,dz)),"actual initialized context chunk resident");
        ++resident_context_count;
      }
    }
    if(hold&&context)
    {
      // Real terrain for every horizontal cell; allocating air/light inputs
      // alone is not the streamer's completed-terrain authority.
      for(int x=-2*CHUNK_SIZE;x<3*CHUNK_SIZE;++x)
        for(int z=-2*CHUNK_SIZE;z<3*CHUNK_SIZE;++z)
          world.GetBlockWorld().SetBlock({x,world.GetProceduralSettings().MinHeight,z},8);
    }
    world.GetBlockWorld().SetBlock(target,8);world.GetBlockWorld().SetBlock(data,8);
    auto settings=world.GetRenderSettings();settings.Lighting=mode;settings.LightingModeExplicit=true;
    settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;world.SetRenderSettings(settings);
    require(world.GetLightingPipeline().GetMode()==mode,"actual requested operation pipeline");
    CallbackRootSourceProbe::Install(world);world.SetLightingRelightDeferred(selected==4);
    CallbackRootSourceProbe::PrepareCoordinatorEvents(world,selected!=3);
    auto &store=world.GetColumnRecords();auto &cache=world.GetMeshService().GetCache();
    auto &owner=const_cast<UWorldStreaming *>(world.GetStreamingService())->GetEmergeCoordinator();
    const ColumnRecord *old_record=nullptr;
    if(!hold)
    {
      world.SetColumnEmergeState({retained.x,0,retained.y},ColumnEmergeState::VoxelsReady);old_record=store.Find(retained);
      require(old_record&&old_record->emerge==ColumnEmergeState::VoxelsReady,"actual unrelated accepted record before operation");
    }
    require(!store.Find(column)&&!cache.IsSoftDeferHeld(coord)&&CallbackRootSourceProbe::CoordinatorDebtCounts(world)==std::array<size_t,2>{0,0},"actual cold target and empty original queue");
    const auto *chunk=world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    require(chunk!=nullptr,"real operation target chunk exists");
    const auto epoch=cache.GetCaptureStore().WorldEpoch();
    if(bind&&mode==LightingMode::Full)
    {
      require(drain&&aligned,"binding variant requires actual aligned consumer");
      cache.SetPrepareRenderLightFn([&](uint64_t source_epoch,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light){
        ++binding_calls;auto result=bindings.PrepareForWorld(source_epoch,geometry,light);
        if(result)++binding_results;return result;
      });
    }
    if(prefix<0)
    {
      using Cell=MemberCallbackCell;
      const auto source=world.GetStreamingService()->GetEmergeCoordinator().ReadRecordDomain(world);
      const auto limit=source.Upper(hold?Cell::SoftHeld:(debt?Cell::FaceDebt:Cell::FaceMask),coord,mask);
      if(bool(limit)!=(selected!=3))throw std::runtime_error("coordinator world or callback binding");
      out["record_domain"]={{"installed",source.installed},{"calls",limit?limit->calls:0},
                            {"keys",limit?limit->keys:0},{"bytes",limit?limit->bytes:0}};
    }
    const bool creating=(hold&&selected<2)||debt||(mask_case&&mask&&regime==0);
    const auto kind=hold?ColumnRecordProducerKind::CoordinatorSoftHeld:
        (debt?ColumnRecordProducerKind::CoordinatorFaceDebt:ColumnRecordProducerKind::CoordinatorFaceMask);
    const auto api=hold?ColumnRecordBirthCell::Raw:(debt?ColumnRecordBirthCell::FaceDebt:ColumnRecordBirthCell::FaceMask);
    auto &demand_store=world.GetRenderDemandStore();
    Witness watch{world,store,demand_store,owner,coord,kind,api,hold?0:(debt?-1:int(mask)),epoch,chunk->GetIncarnation(),chunk->GetLightFieldRevision()};
    bool held=false,hot_source_preserved=true,mask_union_preserved=true,propagated=false;
    const auto invoke=[&]{
      if(hold)held=cache.HoldSoftDeferFirstMesh(coord);
      else if(debt)cache.NoteFaceDebt(coord);
      else cache.NoteFaceDebtOverlayMask(coord,mask);
      const auto before=store.ReadBirthSource();
      if(hold)held=cache.HoldSoftDeferFirstMesh(coord)&&held;
      else if(debt)cache.NoteFaceDebt(coord);
      else cache.NoteFaceDebtOverlayMask(coord,mask);
      hot_source_preserved&=store.ReadBirthSource().Same(before);
      if(mask_case&&mask==63)
      {
        for(unsigned bit=0;bit<6;++bit)
        {
          cache.NoteFaceDebtOverlayMask(coord,static_cast<uint8_t>(1u<<bit));
          const auto *record=store.Find(column);const auto *demand=world.GetRenderDemandStore().Find(coord);
          mask_union_preserved&=regime==0?(record&&record->face_debt_mask==63):(demand&&demand->overlay_face_debt_mask==63);
        }
      }
    };
    const auto data_ok=[&]{return world.GetBlockWorld().GetBlock(target)==8&&world.GetBlockWorld().GetBlock(data)==8&&
        (!old_record||(store.Find(retained)==old_record&&old_record->emerge==ColumnEmergeState::VoxelsReady));};
    bool preserved_on_refusal=true,accepted_target_preserved=true,accepted_intents_preserved=true;
    uint8_t record_debt_after{},peer_debt_after{},overlay_debt_after{};
    size_t attempts=0,refusals=0;
    if(prefix<0){Witness::Scope observed(watch);invoke();}
    else
    {
      {observation::Scope denied(static_cast<size_t>(prefix));Witness::Scope observed(watch);
        try{invoke();}catch(const std::bad_alloc &){propagated=true;}}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
      if(const auto *accepted=store.Find(column))record_debt_after=accepted->face_debt_mask;
      if(const auto *accepted=demand_store.Find(coord)){peer_debt_after=accepted->peer_face_debt_mask;overlay_debt_after=accepted->overlay_face_debt_mask;}
      accepted_target_preserved=(record_debt_after&watch.record_debt_seen)==watch.record_debt_seen&&
          (peer_debt_after&watch.peer_debt_seen)==watch.peer_debt_seen&&
          (overlay_debt_after&watch.overlay_debt_seen)==watch.overlay_debt_seen;
      accepted_intents_preserved=watch.AcceptedIntentsPreserved();
      preserved_on_refusal=data_ok()&&accepted_target_preserved&&accepted_intents_preserved;invoke();
    }
    const auto *record=store.Find(column);const auto *demand=world.GetRenderDemandStore().Find(coord);
    const auto queue=CallbackRootSourceProbe::CoordinatorDebtCounts(world);
    bool complete=data_ok()&&hot_source_preserved&&mask_union_preserved&&watch.common&&watch.semantic&&preserved_on_refusal;
    if(prefix<0)complete&=watch.nodes==size_t(creating);
    if(hold)
    {
      complete&=held&&cache.IsSoftDeferHeld(coord)&&cache.GetSoftDeferHeldCount()==1;
      if(selected<2)
      {
        const auto *intent=store.FindFlowIntents(column,epoch);complete&=record&&intent&&record->visual_obligation==VisualObligation::SoftDeferOwned&&record->visual_attempt_id!=0&&record->visual_deadline_ms>0;
        if(intent)for(unsigned n=0;n<4;++n){const auto &slot=intent->flow_intent[n];const bool first=n==static_cast<unsigned>(ColumnWorkKind::FirstMesh);complete&=slot.pending==first;if(first)complete&=slot.cy==coord.y&&slot.priority==100&&!slot.scan_full_focus;}
      }
      else complete&=!record&&store.ReadBirthSource().AttemptsUpper()==0;
      complete&=world.GetColumnFlowExecutor().Scheduler().LiveCount()==0;
    }
    else if(debt)
    {
      complete&=record&&record->face_debt_mask==63&&record->face_debt_frames>=2&&queue==std::array<size_t,2>{1,1}&&CallbackRootSourceProbe::CoordinatorOwnsDebt(world,coord);
      if(regime==0)complete&=!demand;
      else complete&=demand&&demand->face_debt_mask==63&&demand->peer_face_debt_mask==63&&demand->world_epoch==epoch&&demand->incarnation==chunk->GetIncarnation();
    }
    else if(mask==0)complete&=!record&&!demand&&queue==std::array<size_t,2>{0,0};
    else
    {
      complete&=queue==std::array<size_t,2>{1,1}&&CallbackRootSourceProbe::CoordinatorOwnsDebt(world,coord);
      if(regime==0)complete&=record&&record->face_debt_mask==mask&&record->face_debt_frames>=2&&!demand;
      else complete&=!record&&demand&&demand->overlay_face_debt_mask==mask&&demand->face_debt_mask==mask&&demand->world_epoch==epoch&&demand->incarnation==chunk->GetIncarnation();
    }
    if(demand)
    {
      complete&=demand->desired_coverage_gen==0&&demand->published_coverage_gen==0;
      for(auto value:demand->waiting_peer_gen)complete&=value==0;
    }
    require(watch.attempts<watch.sizes.size(),"finite actual operation request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);
    if(hold)
    {
      const auto *intent=store.FindFlowIntents(column,epoch);Json slots=Json::array();
      if(intent)for(unsigned n=0;n<4;++n){const auto &s=intent->flow_intent[n];slots.push_back({
        {"kind",n},{"first_mesh",n==static_cast<unsigned>(ColumnWorkKind::FirstMesh)},
        {"pending",s.pending},{"cy",s.cy},{"priority",s.priority},{"scan_full_focus",s.scan_full_focus}});}
      out["hold_intent"]={{"present",intent!=nullptr},{"slots",std::move(slots)},
        {"epoch",intent?intent->flow_intent_epoch:0},{"expected_epoch",epoch},
        {"generation",intent?intent->flow_intent_generation:0},{"expected_generation",store.GetFlowIntentGeneration()},
        {"visual_owned",record&&record->visual_obligation==VisualObligation::SoftDeferOwned},
        {"visual_attempt",record?record->visual_attempt_id:0},{"visual_deadline_ms",record?record->visual_deadline_ms:0},
        {"scheduler_live",world.GetColumnFlowExecutor().Scheduler().LiveCount()}};
    }
    out["profile"]=mode==LightingMode::Full?"full":"flat";out["regime"]=regime;out["mask"]=mask;
    out["passed"]=complete;out["expected_cold_nodes"]=int(creating);out["observed_node_requests"]=watch.nodes;
    out["common_source_before_node"]=watch.common;out["semantic_source_before_node"]=watch.semantic;
    out["request_sizes"]=prefix<0?sizes:Json::array();out["baseline_requests"]=prefix<0?watch.attempts:0;
    out["attempt_request_sizes"]=sizes;
    out["data_preserved"]=data_ok();out["hot_source_preserved"]=hot_source_preserved;out["mask_union_preserved"]=mask_union_preserved;
    out["consumer"]={{"queue",queue[0]},{"set",queue[1]},{"queue_owns_input",CallbackRootSourceProbe::CoordinatorOwnsDebt(world,coord)},
      {"record_present",record!=nullptr},{"record_face_mask",record?int(record->face_debt_mask):0},
      {"demand_present",demand!=nullptr},{"demand_face_mask",demand?int(demand->face_debt_mask):0},
      {"desired_coverage",demand?demand->desired_coverage_gen:0},{"no_fake_unknown_peer_generation",true},
      {"held",cache.IsSoftDeferHeld(coord)}};
    out["refusal"]={{"prefix",prefix},{"attempts",attempts},{"ordinary_refusals",refusals},{"bad_alloc_propagated",propagated},{"accepted_data_preserved",preserved_on_refusal},
      {"accepted_target_debt_preserved_before_retry",accepted_target_preserved},
      {"accepted_intents_preserved_before_retry",accepted_intents_preserved},
      {"observed_record_debt",watch.record_debt_seen},{"observed_peer_debt",watch.peer_debt_seen},{"observed_overlay_debt",watch.overlay_debt_seen},
      {"observed_intent_mask",watch.intent_mask_seen},{"observed_intent_epoch",watch.intent_epoch_seen},{"observed_intent_generation",watch.intent_generation_seen},
      {"record_debt_after_refusal",record_debt_after},{"peer_debt_after_refusal",peer_debt_after},{"overlay_debt_after_refusal",overlay_debt_after}};
    out["same_input_retry_complete"]=complete;
    if(complete)out["status"]="PASS_SCOPED_ORIGINAL_B05_OPERATION_REQUIRES_FULL51_CUTOFFS_PHYSICAL_CONSUMERS_AND_B05";
    if(consume)
    {
      require(complete,"accepted original operation or unchanged-input retry before actual consumer observation");
      if(hold&&aligned)
      {
        require(drain&&bind&&context&&worker_wait&&consume_retained&&frame_admit,
                "hold continuation requires complete normal consumer route");
        out["hold_before_transition"]=cache.IsSoftDeferHeld(coord);
        if(selected==3)CallbackRootSourceProbe::PrepareCoordinatorEvents(world,true);
        if(selected==4)world.SetLightingRelightDeferred(false);
        out["hold_transition"]={{"coordinator_binding_restored",selected==3},
          {"relight_deferral_lifted",selected==4},{"held_after_transition",cache.IsSoftDeferHeld(coord)}};
      }
      CallbackRootSourceProbe::ConsumeCoordinatorDebt(world,8);
      const auto counts=CallbackRootSourceProbe::CoordinatorDebtCounts(world);
      const auto *after_record=store.Find(column);const auto *after_demand=demand_store.Find(coord);
      out["actual_consumer_after"]={{"queue",counts[0]},{"set",counts[1]},
        {"queue_owns_input",CallbackRootSourceProbe::CoordinatorOwnsDebt(world,coord)},
        {"column_debt",after_record?int(after_record->face_debt_mask):0},
        {"demand_debt",after_demand?int(after_demand->face_debt_mask):0},
        {"data_preserved",data_ok()},{"publication",cache.GetPublishCount(coord)}};
      require(data_ok(),"actual consumer preserves original voxel/record data");
      const auto renderable=world.GetColumnRenderableState(column);
      const auto focus=world.GetPreferredLoadFocusBlock();
      out["consumer_fixture"]={{"aligned",aligned},{"resident_context",context},{"focus",{focus.x,focus.y,focus.z}},
        {"edit_halo",edit_halo},{"actual_context_chunks",resident_context_count},
        {"min_height",world.GetProceduralSettings().MinHeight},
        {"max_height",world.GetProceduralSettings().MaxHeight},
        {"sea_level",world.GetProceduralSettings().SeaLevel}};
      out["continuation_prerequisites"]={
        {"terrain_complete",world.IsTerrainColumnCompleteFast({coord.x,0,coord.z})},
        {"column_record_present",store.Find(column)!=nullptr},
        {"stage",static_cast<int>(renderable.stage)},
        {"reason",static_cast<int>(renderable.reason)},
        {"draw_ok",renderable.draw_ok},{"repair_ticket",renderable.has_repair_ticket},
        {"stable_face_debt_only",renderable.stable_face_debt_only}};
      const int unfinished=world.CountUnfinishedVisualNear({coord.x,0,coord.z},0);
      const int admitted=world.AdmitUnfinishedVisualDemand(1);
      out["unfinished_continuation"]={{"census",unfinished},{"admitted",admitted},
        {"dirty",cache.IsChunkMeshDirty(coord)},{"inflight",cache.HasInflightMeshBuild(coord)},
        {"capture",cache.HasPendingCaptureWork(coord)},{"held",cache.IsSoftDeferHeld(coord)},
        {"data_preserved",data_ok()},{"publication",cache.GetPublishCount(coord)}};
      require(data_ok(),"actual census/admission preserves accepted data");
      out["admission_owner"]=CallbackRootSourceProbe::CoordinatorContinuationOwner(world,coord);
      if(drain)
      {
        require(aligned,"actual drain requires aligned scene");
        GLint major=0,minor=0;glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
        const auto *renderer=glGetString(GL_RENDERER);
        out["actual_gl"]={{"major",major},{"minor",minor},
          {"renderer",renderer?reinterpret_cast<const char *>(renderer):""},{"query_error",glGetError()}};
        require(major>=3&&renderer,"actual GL before physical mesh consumer");
        const auto light_inputs=[&](glm::ivec3 input){
          auto &blocks=world.GetBlockWorld();const auto catalog=world.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
          Json domains=Json::array();
          for(const auto domain:{LightDomain::Sky,LightDomain::Block})
          {
            const auto context=blocks.GetRecordedLightInputContext(input,domain);
            Json row={{"domain",domain==LightDomain::Sky?"sky":"block"},
              {"present",bool(context)},
              {"state",static_cast<int>(blocks.GetLightCalculationState(input,domain,catalog))}};
            if(context)
            {
              Json unknown=Json::array(),stale=Json::array();size_t unknown_count=0,stale_count=0;
              for(const auto &stamp:context->read_set)
              {
                if(stamp.incarnation==0&&stamp.missingEvidence!=MissingChunkEvidence::KnownAir)
                {++unknown_count;if(unknown.size()<256)unknown.push_back({stamp.coord.x,stamp.coord.y,stamp.coord.z});}
                if(!blocks.InputStampStillMatches(stamp))
                {++stale_count;if(stale.size()<256)stale.push_back({stamp.coord.x,stamp.coord.y,stamp.coord.z});}
              }
              row["job"]=context->job_id;row["read_count"]=context->read_set.size();
              row["inputs_complete"]=context->inputs_complete;row["reported_unknown"]=context->unknown_input_chunks;
              row["input_validation"]=static_cast<int>(ValidateRelightInputs(*context,blocks,catalog));
              row["unknown_count"]=unknown_count;row["unknown_coords"]=std::move(unknown);
              row["stale_count"]=stale_count;row["stale_coords"]=std::move(stale);
              row["frontier_unfinished"]=context->frontier_unfinished;
            }
            domains.push_back(std::move(row));
          }
          return domains;
        };
        const auto demand_operands=[&](glm::ivec3 input){
          const auto *r=demand_store.Find(input);
          const auto *c=world.GetBlockWorld().GetChunkManager().GetChunk(input);
          return Json{{"coord",{input.x,input.y,input.z}},{"present",r!=nullptr},
            {"chunk_present",c!=nullptr},{"air",c&&c->IsAirOnly()},
            {"identity_current",r&&c&&r->world_epoch==epoch&&r->incarnation==c->GetIncarnation()},
            {"desired_geometry",r?r->desired_geom_rev:0},{"published_geometry",r?r->published_geom_rev:0},
            {"desired_light",r?r->desired_light_rev:0},{"published_light",r?r->published_light_rev:0},
            {"desired_coverage",r?r->desired_coverage_gen:0},{"published_coverage",r?r->published_coverage_gen:0},
            {"face_mask",r?int(r->face_debt_mask):0},{"peer_mask",r?int(r->peer_face_debt_mask):0},
            {"overlay_mask",r?int(r->overlay_face_debt_mask):0},
            {"waiting",r?Json(r->waiting_peer_gen):Json::array()},
            {"active_attempt",r&&r->has_active_attempt},
            {"active_stage",r?static_cast<int>(r->active_stage):0},
            {"settled",world.HasCurrentChunkSliceLightSettlement(input)},
            {"snapshot",bool(world.GetBlockWorld().CaptureRenderLightSnapshot(input))},
            {"has_settled_light",r&&r->has_settled_light},
            {"settled_light_rev",r?r->settled_light_rev:0},
            {"field_light_rev",c?c->GetLightFieldRevision():0},
            {"queued_debt",CallbackRootSourceProbe::CoordinatorOwnsDebt(world,input)},
            {"continuation_owner",CallbackRootSourceProbe::CoordinatorContinuationOwner(world,input)},
            {"stable_debt",world.HasStablePublishedFaceDebt(input)},
            {"mesh_satisfying_ready",world.GetMeshService().HasMeshSatisfyingColumnReady(input)},
            {"greedy",cache.HasGreedyMesh(input)},{"publication",cache.GetPublishCount(input)},
            {"delivery_owners",CoordinatorPhysicalWriterProbe::DeliveryOwners(world,input)},
            {"light_input_contexts",light_inputs(input)}};
        };
        const auto publication_operands=[&]{
          const auto light=world.GetBlockWorld().CaptureRenderLightSnapshot(coord);
          const auto binding=cache.GetPublishedRenderLightBinding(coord);
          const auto revisions=cache.GetMeshPublishRevs(coord);
          Json peers=Json::array(),peer_demands=Json::array();
          for(int face=0;face<6;++face){
            const auto peer=coord+ChunkMeshFaceNeighborDelta(face);
            peers.push_back(world.GetBlockWorld().GetChunkManager().HasChunk(peer));
            peer_demands.push_back(demand_operands(peer));
          }
          return Json{{"snapshot",bool(light)},{"volume",light&&bool(light->Volume())},
            {"settled",world.HasCurrentChunkSliceLightSettlement(coord)},
            {"field_light",chunk->GetLightFieldRevision()},
            {"published_light",revisions.light_rev},{"published_geometry",revisions.geom_rev},
            {"current_geometry",world.GetMeshService().GetChunkMeshRevision(coord)},
            {"greedy",cache.HasGreedyMesh(coord)},{"drawable",world.GetMeshService().HasDrawableGreedyMesh(coord)},
            {"current_publication",world.HasCurrentChunkSlicePublication(coord)},
            {"current_inputs",cache.IsPublishedMeshCurrentForInputs(coord,world.GetBlockWorld())},
            {"live_binding",binding&&binding->IsLive()},{"binding_installed",bind&&mode==LightingMode::Full},
            {"binding_calls",binding_calls},{"binding_results",binding_results},
            {"peers_loaded",std::move(peers)},
            {"target_demand",demand_operands(coord)},{"peer_demands",std::move(peer_demands)},
            {"mesh_policy",CoordinatorPhysicalWriterProbe::MeshConsumerPolicy(world)}};
        };
        out["publication_before"]=publication_operands();
        if(peer_edit)
        {
          require(context&&worker_wait&&(selected==10||selected==11),"real peer edit recovery restricted to original coverage cases");
          out["peer_edits"]=Json::array();
          for(int face=0;face<6;++face)
          {
            const auto block=(coord+ChunkMeshFaceNeighborDelta(face))*16+glm::ivec3(8);
            const bool edited=world.ReplaceBlockAt(block,"stone");
            out["peer_edits"].push_back({{"face",face},{"block",{block.x,block.y,block.z}},{"accepted",edited}});
            require(edited&&world.GetBlockWorld().GetBlock(block)==8,"actual peer edit admitted and retained");
          }
        }
        const auto started=std::chrono::steady_clock::now();
        out["drain_stages"]=Json::array();bool published=false;
        for(int round=0;round<32;++round)
        {
          const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
          require(seconds<=10.0,"bounded actual consumer duration");
          UFrameDeadline::Get().BeginFrame(50);
          const int frame_census=frame_admit?world.CountUnfinishedVisualNear({coord.x,0,coord.z},2):-1;
          const int frame_admitted=frame_admit?world.AdmitUnfinishedVisualDemand(8):-1;
          world.DrainTerrainRelightQueueBudget(1);
          const auto inflight_before=world.GetAsyncRelightInFlightCount();
          const bool worker_idle=worker_wait?world.WaitForPendingRelightJobsFor(std::chrono::milliseconds(50)):false;
          const auto completed_before=world.GetRelightCompletedSize();
          world.DrainAsyncRelightResults(4,true,true);
          world.GetColumnFlowExecutor().DrainBudget(world,1,{coord.x,0,coord.z},0);
          CallbackRootSourceProbe::ConsumeCoordinatorDebt(world,8);
          const auto mesh_before=CoordinatorPhysicalWriterProbe::DeliveryOwners(world,coord);
          world.GetMeshService().RebuildDirtyChunksWithStats(world.GetBlockWorld(),world.GetBlockRegistry(),8,8,true,8,50.0,!consume_retained);
          published=world.HasCurrentChunkSlicePublication(coord)&&
            cache.IsPublishedMeshCurrentForInputs(coord,world.GetBlockWorld())&&
            world.GetMeshService().HasDrawableGreedyMesh(coord);
          auto stage=CallbackRootSourceProbe::CoordinatorContinuationOwner(world,coord);
          stage["worker_wait_enabled"]=worker_wait;stage["worker_idle"]=worker_idle;
          stage["retained_consumer_enabled"]=consume_retained;
          stage["mesh_before"]=mesh_before;
          stage["frame_census"]=frame_census;stage["frame_admitted"]=frame_admitted;
          stage["inflight_before"]=inflight_before;stage["completed_before"]=completed_before;
          stage["inflight_after"]=world.GetAsyncRelightInFlightCount();
          stage["completed_after"]=world.GetRelightCompletedSize();
          stage["round"]=round+1;stage["current_drawable"]=published;
          stage["publication"]=cache.GetPublishCount(coord);stage["dirty"]=cache.IsChunkMeshDirty(coord);
          stage["capture"]=cache.HasPendingCaptureWork(coord);stage["held"]=cache.IsSoftDeferHeld(coord);
          stage["data_preserved"]=data_ok();out["drain_stages"].push_back(std::move(stage));
          out["drain_stages"].back()["publication_operands"]=publication_operands();
          require(data_ok(),"actual continuation preserves accepted data");
          if(published)break;
        }
        out["actual_current_drawable"]=published;
        out["publication_after"]=publication_operands();
        if(peer_edit)
        {
          bool edits_preserved=true;
          for(int face=0;face<6;++face)edits_preserved&=world.GetBlockWorld().GetBlock((coord+ChunkMeshFaceNeighborDelta(face))*16+glm::ivec3(8))==8;
          out["peer_edits_preserved"]=edits_preserved;require(edits_preserved,"real peer voxels retained after recovery");
        }
      }
      out["status"]="MEASURED_ACTUAL_CALLBACK_CONSUMER_PHYSICAL_PUBLICATION_NOT_QUALIFIED";
    }
  }
  catch(const std::exception &error){out["status"]="FAIL";out["exception"]=error.what();}
  return out;
}
}
