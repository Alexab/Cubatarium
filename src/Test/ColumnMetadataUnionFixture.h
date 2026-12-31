#pragma once
#include "Test/WorldStorageLayout.h"
#include "World/Streaming/ColumnLiveDomain.h"
#include "Test/MemberCallbackStorageFixture.h"
#include "Test/MarkerColumnAdmissionFixture.h"
#include "Test/ColumnFiveSourceJoinFixture.h"
#include "Test/TerrainCreatorGenerationContextFixture.h"
#include "World/Streaming/ColumnRetryProducerBound.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunMetadataUnion(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K03_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  TerrainPublicEditContext context;RetrySampleFixtureViews::SlotRestore restore;
  try
  {
    context.Init();UPipelineAdmission::Get().SetWorkSlotCap(8);
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual full metadata content");
    UWorld world(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,std::filesystem::path(report.string()+".data"));
    glm::ivec3 focus=UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());focus.y=0;constexpr int radius=0;
    world.Streaming->GetStreamer()->SetRequiredDataDomain(focus,0,false);auto &p=*world.Persistence;
    const glm::ivec3 load(-31,0,41),save(-32,0,42),deferred(-34,0,44),target(-60,0,50);
    CooperativeTerrainHandoffSourceProbe::Disk(world,save);
    Require(TerrainCreatorGenerationContextProbe::LoadStored(world,save)==TerrainColumnRead::Loaded&&world.BlockWorld.GetChunkManager().HasDecodedTerrainSlice(save),"actual complete stored predecessor before public edit/save");
    auto settings=world.GetProceduralSettings();settings.AsyncChunkIo=true;world.SetProceduralSettings(settings);world.InitStreamerCallbacks();world.Streaming->GetStreamer()->SetRequiredDataDomain(focus,0,false);
    p.ClearPendingRelights("metadata-union-decoded-predecessor-setup");
    const auto read=[&](glm::ivec3 col){return p.ReadColumnMetadataProducerBound(world,col,focus,radius);};
    const auto current=[&](glm::ivec3 col){const auto s=read(col);Require(s.BookkeepingColumnsUpper()&&s.MarkerEntriesUpper()&&p.IsColumnMetadataProducerBoundCurrent(world,col,focus,radius,s),"actual complete metadata/marker union");return s;};
    const auto independent=[&](const ColumnMetadataProducerBound &s){
      const auto &io=s.coarse.terrain.handoff.io;std::array<uint64_t,6> parts{io.reads.io_enabled?io.reads.plan_limit:0,io.reads.io_enabled?io.saves.batch_limit:0,io.reads.io_enabled?io.saves.marker_limit:0,*s.deferred.ColumnsUpper(),s.queue.shared_fifo_limit,s.queue.visible_limit};
      uint64_t sum=0;for(auto n:parts){Require(n<UINT64_MAX-sum,"independent checked metadata sum");sum+=n;}
      Require(s.MetadataComponents()==parts&&s.MetadataColumnsUpper()==sum&&s.MarkerColumnsUpper()==s.markers.ColumnsUpper()&&s.MarkerEntriesUpper()==4*(*s.markers.ColumnsUpper())&&s.BookkeepingColumnsUpper()==sum+*s.markers.ColumnsUpper(),"production union equals actual six source operands and one marker shell source");
      return Json{{"parts_read_save_veto_deferred_fifo_visible",parts},{"metadata_upper",sum},{"marker_columns_upper",*s.MarkerColumnsUpper()},{"marker_entries_upper",*s.MarkerEntriesUpper()},{"bookkeeping_upper",*s.BookkeepingColumnsUpper()}};};
    const auto idle=current(load);Require(idle.MetadataColumnsUpper()==648&&idle.MarkerColumnsUpper()==0,"idle known future source caps");
    pass("U01",independent(idle));
    const auto cell=save*CHUNK_SIZE+glm::ivec3(2,1,1);Require(world.AddObject("stone",BlockCenter(cell)),"actual public admitted save geometry");
    const auto stamp=world.BlockWorld.GetChunkManager().CaptureTerrainSaveState({save.x,0,save.z});p.ClearPendingRelights("metadata-union-owned-input-setup");
    CooperativeTerrainHandoffSourceProbe::Disk(world,load);auto &io=TerrainReadAdmissionSourceProbe::ActualIo(world);TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
    Require(p.RequestAsyncTerrainColumnLoad(world,load,94001)==TerrainColumnRead::Pending&&!p.TrySaveTerrainColumnForUnload(world,save),"real parked read/save/veto inputs");
    Require(current(save).queue.metadata.owners==6,"complete decoded predecessor/public edit admits actual save batch and veto");
    std::vector<glm::ivec2> protected_keys;
    for(int i=0;i<96;++i){const glm::ivec3 c(100+i,0,100);uint8_t outcome=0;Require(p.EnqueueVisibleRelight(c.x*CHUNK_SIZE,c.z*CHUNK_SIZE,0,15,c,0,{},&outcome)&&outcome==1,"actual shared FIFO96");protected_keys.push_back({c.x,c.z});}
    const glm::ivec2 target_key(target.x*CHUNK_SIZE,target.z*CHUNK_SIZE);uint8_t outcome=0;
    Require(p.EnqueueVisibleRelight(target_key.x,target_key.y,0,15,target,0,protected_keys,&outcome)&&outcome==9,"actual visible reserve");
    p.CancelTerrainColumnRelight(protected_keys[0]*CHUNK_SIZE);Require(TerrainReadAdmissionSourceProbe::PrioritizeMetadataRelight(world,target,0),"actual visible/FIFO transfer");
    p.EnqueueBoundaryDependencyRelight(world,target_key.x,target_key.y,0,15);p.NoteVisibleFirstMeshRelight(target_key,0,15);
    p.DeferFarRelightColumn({deferred.x,deferred.z},0,15,true,"metadata-union-deferred");
    unsigned seen=0;Json owners=Json::array();
    for(auto col:{load,save,deferred,target})
    {
      const auto s=current(col);seen|=s.queue.metadata.owners;Require(s.queue.metadata.owners&&p.HasTerrainColumnMetadataOwner(col),"actual metadata guard owns accepted input");
      const auto storage = p.ReadRelightQueueStorage(world,s.queue,s.deferred,s.markers);
      Require(storage && storage->retained_upper, "relight storage during real IO overlap");
      out["storage_overlap"] = {{"upper",storage->retained_upper},{"lanes",s.queue.metadata.lanes}};
      owners.push_back({{"column",{col.x,col.z}},{"owner_bits",s.queue.metadata.owners},{"bound",independent(s)}});
    }
    Require(seen==63&&current(target).queue.metadata.marker_kinds==15,"all six actual metadata guards and four marker kinds");
    out["pending_io"] = {{"read",TerrainReadAdmissionSourceProbe::View(p,world)},
                         {"save",TerrainSaveAdmissionSourceProbe::View(p,world)}};
    const auto active=current(load);const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();const auto credits=active.coarse.terrain.handoff.io.saves.io.owners[1].use_count();bool passive=true;size_t attempts;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read(load);passive&=s.BookkeepingColumnsUpper()==active.BookkeepingColumnsUpper()&&p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,s)&&clock.use_count()==refs&&active.coarse.terrain.handoff.io.saves.io.owners[1].use_count()==credits;}attempts=observation::Snapshot().attempts;}
    Require(passive&&!attempts,"eight passive complete union reads allocate0 and preserve credits");
    pass("U02",{{"actual_metadata_guard_mask",seen},{"actual_marker_mask",15},{"owners",owners},{"queries",8},{"query_allocations",attempts},{"strong_credit_owners_preserved",true}});
    size_t rejects=0;const auto reject=[&](ColumnMetadataProducerBound s){Require(!p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,s),"mixed/altered full union rejected");++rejects;};
    auto bad=active;bad.covered=7;Require(!bad.BookkeepingColumnsUpper(),"missing marker source not zero");reject(bad);
    bad=active;bad.bound=false;reject(bad);bad=active;bad.coarse.bound=false;reject(bad);bad=active;bad.queue.bound=false;reject(bad);
    bad=active;++bad.deferred.frame;Require(!bad.MetadataComponents(),"mixed frames reject");reject(bad);bad=active;++bad.markers.context.folder_revision;Require(!bad.MetadataComponents(),"mixed folders reject");reject(bad);
    bad=active;++bad.queue.metadata.input_revision;Require(!bad.MetadataComponents(),"mixed manager revisions reject");reject(bad);
    bad=active;++bad.coarse.guard.column.x;Require(!bad.MetadataComponents(),"mixed call columns reject");reject(bad);
    bad=active;++bad.deferred.upper;reject(bad);bad=active;bad.deferred.upper=UINT64_MAX-2;Require(!bad.MetadataColumnsUpper(),"whole metadata sum overflow rejects");reject(bad);
    bad=active;bad.markers.context.upper=(UINT64_MAX-1)/4+1;Require(!bad.BookkeepingColumnsUpper(),"marker product overflow rejects");reject(bad);
    UWorld foreign(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(foreign,std::filesystem::path(report.string()+".foreign.data"));bad=active;bad.deferred.clock=foreign.BlockWorld.GetChunkManager().GetInputRevisionIdentity();Require(!bad.MetadataComponents(),"foreign manager clock rejects");reject(bad);
    Require(!foreign.Persistence->ReadColumnMetadataProducerBound(foreign,load,focus,radius).BookkeepingColumnsUpper()&&!foreign.Persistence->IsColumnMetadataProducerBoundCurrent(foreign,load,focus,radius,active),"missing real ingress and foreign service stay unqualified");
    Require(!p.IsColumnMetadataProducerBoundCurrent(world,load,focus+glm::ivec3(1,0,0),radius,active)&&!p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius+1,active),"different actual retention caller context rejects");
    pass("U03",{{"packet_rejections",rejects},{"missing_ingress_unknown",true},{"foreign_clock_world_service_and_call_context_rejected",true},{"sum_product_overflow_rejected",true}});
    const glm::ivec3 manual(-35,0,45);world.GetChunkStorage().MarkColumnSavePending(manual);
    Require(!read(load).BookkeepingColumnsUpper()&&p.HasTerrainColumnMetadataOwner(save)&&world.GetChunkStorage().IsColumnSavePending(manual),"unknown mixed provenance retains real save/veto");
    world.GetChunkStorage().ClearColumnSavePending(manual);Require(!read(load).BookkeepingColumnsUpper()&&p.HasTerrainColumnMetadataOwner(save),"mixed provenance remains unknown while real save marker lives");
    p.CancelAsyncTerrainColumnLoad(world,load);gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(10)),"actual IO worker completion");io.NoteLoadCancellation();io.DiscardCancelledLoads();auto acks=io.DrainSaves();
    Require(acks.size()==2&&acks[0].success&&acks[1].success&&p.HasTerrainColumnMetadataOwner(save)&&!read(load).BookkeepingColumnsUpper(),"returned genuine ACKs retain original batch/veto while unknown");
    TerrainSaveAdmissionSourceProbe::RestoreActualSaveAcks(world,acks);TerrainSaveAdmissionSourceProbe::Finish(world);Require(io.WaitIdleFor(std::chrono::seconds(10)),"actual post-ACK IO settles before phase queries");current(load);
    Require(!p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,active)&&world.BlockWorld.GetBlock(cell)==8&&stamp==world.BlockWorld.GetChunkManager().CaptureTerrainSaveState({save.x,0,save.z}),"actual ACK/cancel expires prior snapshot and preserves original edit/stamp");
    pass("U05",{{"mixed_provenance_unknown_retained",true},{"actual_returned_ack_owned",true},{"actual_ack_cancel_restores_positive",true},{"original_edit_and_stamp_preserved",true}});
    UColumnFlowExecutor flow;const auto sweep=[&](size_t budget,bool limited){return world.Streaming->RetireUnownedColumnRecords(world,flow,focus,radius,budget,limited);};
    const auto fill=[&](){p.ClearPendingRelights("metadata-union-phase-reset");for(int i=0;i<80;++i){const glm::ivec2 c(100+i,100);p.DeferFarRelightColumn(c,0,15,true,"metadata-union-phase");p.NoteVisibleFirstMeshRelight(c*CHUNK_SIZE,0,15);}const auto s=current(load);Require(s.deferred.ColumnsUpper()==80&&s.markers.ColumnsUpper()==80,"real admitted phase predecessors");};
    fill();const auto before=current(load);const auto zero=sweep(0,true);const auto after_zero=current(load);
    Require(!zero.deferred_history_completed&&!zero.marker_history_completed&&after_zero.deferred.upper==80&&after_zero.markers.context.upper==80&&p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,before),"zero budget does not publish history proof");
    const auto partial=sweep(4,false);const auto after_partial=current(load);Require(!partial.deferred_history_completed&&!partial.marker_history_completed&&after_partial.deferred.upper==80&&after_partial.markers.context.upper==80,"partial ordinary pass retains pre-admission ceilings");
    const auto bounded=sweep(4,true);const auto after=current(load);
    Require(bounded.deferred_history_completed&&bounded.marker_history_completed&&after.deferred.upper==bounded.deferred_post_sweep_upper&&after.markers.context.upper==bounded.marker_post_sweep_upper&&after.deferred.upper<=bounded.deferred_limit&&after.markers.context.upper<=bounded.related_limit&&after.deferred.upper<80&&after.markers.context.upper<80,"real completed phases publish to cached actual owners");
    Require(!p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,after_partial)&&after.deferred.revision>after_partial.deferred.revision&&after.markers.context.revision>after_partial.markers.context.revision,"actual phase publication invalidates predecessor revisions");
    const auto post_detail=independent(after);
    const glm::ivec2 newcomer(500,500);p.DeferFarRelightColumn(newcomer,0,15,true,"metadata-union-after-tightening");p.NoteVisibleFirstMeshRelight(newcomer*CHUNK_SIZE,0,15);current(load);
    fill();bool threw=false,returned=false;size_t throw_attempts;
    {observation::Scope deny(0);try{const auto ignored=sweep(4,true);(void)ignored;returned=true;}catch(const std::bad_alloc &){threw=true;}throw_attempts=observation::Snapshot().attempts;}
    const auto kept=current(load);Require(threw&&!returned&&throw_attempts&&kept.deferred.upper==80&&kept.markers.context.upper==80&&p.GetTerrainRelightQueueSizes().deferred_columns==80&&p.GetTerrainRelightQueueSizes().marker_columns==80,"throw supplies no completed cached phase and preserves all admitted work");
    p.ClearPendingRelights("metadata-union-finished");const auto cleared=current(load);Require(cleared.deferred.upper==0&&cleared.markers.context.upper==0,"actual clear restores known empty owners");
    pass("U04",{{"initial_columns_per_store",80},{"zero_published",false},{"partial_published",false},{"actual_cached_post",post_detail},{"actual_deferred_policy_limit",bounded.deferred_limit},{"actual_marker_policy_limit",bounded.related_limit},{"cached_revisions_advanced",true},{"future_input_after_tightening",true},{"throw_allocations",throw_attempts},{"throw_retained_per_store",80}});
    const auto pre_frame=current(load);world.AdvanceStreamingFrameEpoch();Require(!p.IsColumnMetadataProducerBoundCurrent(world,load,focus,radius,pre_frame),"actual frame advance expires full source");current(load);
    Require(sizeof(UWorldPersistence)==test::world_layout::Persistence&&sizeof(UTerrainRelightMarkers)==112&&sizeof(ColumnCountAdmissionState)==16&&sizeof(UWorld)==test::world_layout::World&&sizeof(UChunkManager)==(1064+64)&&sizeof(ColumnRecord)==240,"exact Release world and column storage layouts");
    pass("U06",{{"source_bytes",sizeof(ColumnMetadataProducerBound)},{"persistence_bytes",sizeof(UWorldPersistence)},{"retirement_result_bytes",sizeof(UWorldStreaming::RecordRetirementResult)},{"new_owned_fields",0},{"new_heap_owners",0},{"same_io_snapshot_reused_once",true},{"actual_frame_stale_rejected",true}});
    {
      auto &w=foreign;
      auto &stream=*w.Streaming;
      stream.GetStreamer()->SetRequiredDataDomain(focus,0,false);
      w.EnsureAsyncRelightBuilder();
      const auto phase=[&](uint64_t id,std::optional<uint64_t> index={}){
        return stream.ReadColumnRetryProducerBound(w,id,focus,0,index);};
      const auto valid=[&](uint64_t id,const ColumnRetryProducerBound &s){
        return stream.IsColumnRetryProducerBoundCurrent(w,id,focus,0,s);};
      auto &detail=out["retry_union"];
      const auto initial=phase(0);
      Require(valid(0,initial)&&initial.RequestSlotsUpper()==97&&initial.PhaseUpper()->targets==0,
              "idle future admission and successor slot");
      const glm::ivec3 section(-71,0,81);
      CooperativeTerrainHandoffSourceProbe::Disk(w,section);
      Require(TerrainCreatorGenerationContextProbe::LoadStored(w,section)==TerrainColumnRead::Loaded,
              "retry terrain predecessor");
      w.Persistence->ClearPendingRelights("retry-union-setup");
      UPipelineAdmission::Get().SetWorkSlotCap(0);
      const auto mesh_epoch=w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      auto &demand=w.GetRenderDemandStore();
      demand.RequestLightSample(section,mesh_epoch,w.GetStreamingFrameEpoch(),1);
      const auto block=section*CHUNK_SIZE+glm::ivec3(1);
      Require(w.EnqueueAsyncTerrainColumnRelight(block.x,block.z,0,15,true,true,true,false,
              "retry-union"),"real terrain relight admission");
      const auto id=w.GetLastAssignedAsyncRelightJobIdForObservation();
      const auto refused=phase(0);
      Require(!valid(0,initial)&&valid(0,refused)&&refused.owners.obligations.Count()==1,
              "discarded producer before transfer");
      w.CancelAsyncRelightWork();
      const auto resident=phase(id,0);
      detail={{"resident",resident.bound},{"owners",resident.selected.guard.owners},
              {"samples",resident.selected.samples},{"metadata",resident.context.bound}};
      Require(valid(id,resident)&&!valid(0,refused)&&resident.selected.active&&
              resident.selected.coord==section&&(resident.selected.guard.owners&4),
              "coarse owner and selected sample");
      w.BlockWorld.GetChunkManager().RemoveChunk(section);
      w.Persistence->EnqueueTerrainColumnRelight(block.x-1,block.z-1,true,0,15);
      const auto queued=phase(id,0);
      Require(valid(id,queued)&&(queued.selected.guard.owners&8)&&!valid(id,resident),
              "real metadata FIFO joined");
      w.Persistence->CancelTerrainColumnRelight({block.x-1,block.z-1});
      const auto held=phase(id,0);
      detail["held_mask"]=held.selected.guard.owners;
      Require(valid(id,held)&&!valid(id,queued)&&held.selected.guard.owners==32&&
              held.PhaseUpper()->targets==10&&held.PhaseUpper()->samples==5,
              "sample alone protects two targets through successor overlap");
      bool stable=true;
      size_t allocs=0;
      {
        observation::Scope deny(0);
        for(int i=0;i<8;++i)stable&=valid(id,held)&&phase(id,0).RequestSlotsUpper()==97;
        allocs=observation::Snapshot().attempts;
      }
      Require(stable&&!allocs,"passive phase queries");
      auto altered=held;
      altered.context.coarse.bound=false;
      Require(!valid(id,altered)&&!altered.PhaseUpper(),"missing coarse source");
      altered=held;altered.context.queue.bound=false;
      Require(!valid(id,altered)&&!altered.PhaseUpper(),"missing metadata source");
      altered=held;altered.context=active;
      Require(!valid(id,altered)&&!altered.PhaseUpper(),"foreign world");
      altered=held;++altered.selected.guard.world_epoch;
      Require(!valid(id,altered)&&!valid(id+1,held)&&!phase(id+1).PhaseUpper()&&
              !phase(0).PhaseUpper()&&!phase(id,1).PhaseUpper(),"epoch, member and index mismatch");
      altered=held;altered.owners.completed.Join(held.owners.obligations);
      Require(!valid(id,altered),"aliased completed input");
      altered=held;
      RelightCaptureInputDomain huge;huge.known=true;huge.targets=UINT64_MAX/3;
      altered.owners.obligations.Retain(huge);
      Require(!altered.PhaseUpper()&&!valid(id,altered),"successor sum overflow");
      UColumnFlowExecutor retry_flow;
      using Sweep=ColumnSweepDomain;
      const auto retire=[&](){
        Sweep::Report result;
        Sweep::Run(stream,w,retry_flow,focus,0,4,false,1,id,result);
        Require(result.qualified&&result.returned&&!result.tightened&&result.before.retry>0,
                "retry predecessor retained across ordinary pass");
        out["sweep_retry"].push_back({result.retry_visits,result.retry_retired,result.before.retry});
        return result;
      };
      w.DeferredRelightRetries.Suspend();
      const auto paused=phase(id,0);
      Require(valid(id,paused)&&!valid(id,held)&&paused.selected.guard.suspended&&
              retire().retry_visits==0,"suspension protects predecessor");
      w.DeferredRelightRetries.Resume();
      Require(!valid(id,paused)&&retire().retry_retired==0,"resumed sample still held");
      w.AdvanceStreamingFrameEpoch();
      Require(!valid(id,held)&&phase(id,0).selected.active&&retire().retry_retired==0,
              "inclusive final sample frame");
      w.AdvanceStreamingFrameEpoch();
      const auto expired=phase(id,0);
      Require(valid(id,expired)&&expired.selected.guard.CanRetire()&&!expired.selected.active&&
              retire().retry_retired==1&&!valid(id,expired)&&!phase(id).PhaseUpper(),
              "expired protection releases exact owner");
      const auto cleared_phase=phase(0);
      Require(valid(0,cleared_phase)&&cleared_phase.PhaseUpper()->targets==0,"last owner release");
      auto &passes=out["sweep"];
      const auto run=[&](size_t budget,bool limited,Sweep::Report &result){
        Sweep::Run(stream,w,retry_flow,focus,0,budget,limited,1,0,result);
        Require(result.qualified&&result.returned,"actual sweep input and return");
      };
      const auto fields=[](const Sweep::Limits &v){
        return Json::array({v.coarse,v.indexed,v.deferred,v.markers,v.retry,v.records,
                            v.boundary,v.ingress,v.Upper().value()});
      };
      const auto note=[&](const char *name,const Sweep::Report &s){
        passes[name]={{"before",fields(s.before)},{"after",fields(s.after)},
          {"returned",s.returned},{"tightened",s.tightened},{"visits",s.record_visits},
          {"limits",{s.deferred_limit,s.related_limit}},{"live",w.GetColumnRecords().Size()}};
      };
      auto &storage=*w.Persistence;
      const auto populate=[&](){
        storage.ClearPendingRelights("sweep-fixture");
        w.SetColumnEmergeState({focus.x,0,focus.z},ColumnEmergeState::VoxelsReady);
        for(int i=0;i<80;++i)
        {
          const glm::ivec2 remote(400+i,400);
          storage.DeferFarRelightColumn(remote,0,15,true,"sweep-before");
          storage.NoteVisibleFirstMeshRelight(remote*CHUNK_SIZE,0,15);
          w.SetColumnEmergeState({500+i,0,500},ColumnEmergeState::VoxelsReady);
        }
      };
      populate();
      Sweep::Report zero,partial,complete,failed,cap;
      run(0,true,zero);note("zero",zero);
      Require(!zero.tightened&&zero.record_visits==0&&zero.before.records>=81,"zero predecessor");
      auto source=phase(0);
      auto jobs=retry_flow.ReadRecordDomain(w,1,focus,0);
      const auto project=[&](){return Sweep::Read(w,retry_flow,focus,0,1,source,jobs);};
      Require(project().has_value(),"complete source");
      source.context.covered=0;
      Require(!project(),"missing metadata");
      source=phase(0);jobs.predecessor.store=&world.GetColumnRecords();
      Require(!project(),"foreign predecessor");
      jobs=retry_flow.ReadRecordDomain(w,1,focus,0);
      auto excess=zero.before;excess.ingress=UINT64_MAX;
      Require(!excess.Upper(),"overflow rejected");
      run(4,false,partial);note("partial",partial);
      Require(!partial.tightened&&partial.record_visits==4&&!project(),"ordinary pass expires source");
      run(4,true,complete);note("complete",complete);
      Require(complete.tightened&&complete.after.records<complete.before.records&&
              w.GetColumnRecords().Size()<=complete.after.records&&
              w.GetColumnRecords().Find({focus.x,focus.z}),"completed history and retained focus");
      w.SetColumnEmergeState({720,0,720},ColumnEmergeState::VoxelsReady);
      Require(w.GetColumnRecords().Find({720,720}),"fresh admission");
      populate();
      bool interrupted=false;
      try
      {
        observation::Scope stop(0);
        Sweep::Run(stream,w,retry_flow,focus,0,4,true,1,0,failed);
      }
      catch(const std::bad_alloc &){interrupted=true;}
      Require(interrupted&&failed.qualified&&!failed.returned&&!failed.tightened&&
              failed.after.records==failed.before.records,"throw keeps predecessor");
      note("failed",failed);
      run(SIZE_MAX,true,cap);note("cap",cap);
      Require(cap.tightened&&cap.after.records>=w.GetColumnRecords().Size(),"capped sweep");
      for(int i=0;i<96;++i)Require(w.EnqueueAsyncPlayerRelight({block},0),"actual root admission");
      Require(!w.EnqueueAsyncPlayerRelight({block},0),"world request limit");
      w.CancelAsyncRelightWork();
      const auto last_id=w.GetLastAssignedAsyncRelightJobIdForObservation();
      const auto full=phase(last_id);
      Require(valid(last_id,full)&&full.owners.obligations.Count()==96&&full.RequestSlotsUpper()==97&&
              full.PhaseUpper()->positions==480&&w.DeferredRelightRetries.Size()==96,
              "saturation covers every admitted predecessor without deleting any");
      // Keep every real saturated retry while pricing a simultaneous
      // coordinator pass, then invalidate the source by a fresh birth.
      CallbackRootSourceProbe::Install(w);
      stream.GetStreamer()->SetRequiredDataDomain(focus,0,false);
      const auto root=phase(last_id);
      const auto current_jobs=retry_flow.ReadRecordDomain(w,1,focus,0);
      const auto delivery=ColumnDeliveryRecordDomain::Read(w);
      const auto &admit=delivery.admission;
      const auto tick=ColumnDeliveryRecordDomain::Tick(4,admit,4,3,admit,admit,admit);
      const auto schedule=MeshScheduleBudget::Rebuild(300,901,4,50,-1,true);
      const auto price=[&](const ColumnRetryProducerBound &candidate){
        return Sweep::WithIngress(w,retry_flow,focus,0,1,candidate,current_jobs,6,3,tick,schedule);
      };
      const auto base=Sweep::Read(w,retry_flow,focus,0,1,root,current_jobs);
      Require(base&&root.owners.obligations.Count()==96,"saturated guarded source");
      const auto combined=price(root);
      Require(combined&&combined->phase&&combined->direct,"installed mesh, lighting and direct sources");
      const auto frame=BoundaryProjection::Read(w,focus,1,focus,8);
      Require(bool(frame),"boundary source");
      const auto projectLive=[&](const ColumnRetryProducerBound &candidate,const BoundaryProjection::Stamp &stamp){
        return ColumnLiveDomain::Read(w,retry_flow,focus,0,1,candidate,current_jobs,6,3,tick,schedule,stamp,8);
      };
      const auto live=projectLive(root,frame->stamp);
      Require(live&&ColumnLiveDomain::Sum(live->parts)==combined->bound.Upper(),"seven current column sources");
      const auto &store=w.GetColumnRecords();
      const auto actual=store.GetAllocationSnapshot();
      const auto pre=store.ReadBirthSource();
      Require(live->node_bytes==304&&live->allocated_bytes==actual.live_bytes&&
              actual.live_allocations==pre.live_nodes+1&&actual.live_bytes==304*(pre.live_nodes+1)&&
              live->pending_bytes==304*(pre.reserved_nodes-pre.live_nodes)&&
              live->total_bytes==304*(*combined->bound.Upper()+1)&&
              live->total_bytes==live->allocated_bytes+live->pending_bytes+live->additional_bytes,
              "current map requests, reservation and one sentinel");
      auto wrong_layout=current_jobs;
      wrong_layout.predecessor.node_request_bytes=0;
      Require(!ColumnLiveDomain::Read(w,retry_flow,focus,0,1,root,wrong_layout,6,3,tick,schedule,frame->stamp,8),
              "unsupported map node layout");
      out["map_requests"]={{"unit",live->node_bytes},{"live",pre.live_nodes},{"reserved",pre.reserved_nodes},
        {"allocated",actual.live_bytes},{"allocations",actual.live_allocations},{"pending",live->pending_bytes},
        {"additional",live->additional_bytes},{"total",live->total_bytes},{"layout_rejected",true}};
      const auto rejectLive=[&](auto change){
        auto bad=root;
        change(bad);
        Require(!projectLive(bad,frame->stamp),"incomplete live column source");
      };
      rejectLive([](auto &s){s.context.coarse.terrain.handoff.io.resident.covered=0;});
      rejectLive([](auto &s){s.context.coarse.covered&=~4u;});
      rejectLive([](auto &s){s.context.coarse.terrain.handoff.io_owner=false;});
      rejectLive([](auto &s){s.context.coarse.terrain.handoff.covered=0;});
      rejectLive([](auto &s){s.context.coarse.terrain.retained.creation.unscoped_cold_creation=true;});
      rejectLive([](auto &s){s.bound=false;});
      rejectLive([](auto &s){++s.selected.guard.frame;});
      rejectLive([](auto &s){s.context.coarse.terrain.retained.upper=UINT64_MAX;});
      auto stale=frame->stamp;
      ++stale.epoch;
      Require(!projectLive(root,stale),"expired boundary epoch");
      stale=frame->stamp;
      ++stale.published;
      Require(!projectLive(root,stale),"changed boundary publisher");
      auto giant=live->parts;
      giant[0]=UINT64_MAX-1;giant[1]=2;
      Require(!ColumnLiveDomain::Sum(giant),"union overflow");
      giant={};giant[0]=SIZE_MAX/304;
      Require(!ColumnLiveDomain::Sum(giant),"sentinel overflow");
      --giant[0];
      Require(ColumnLiveDomain::Sum(giant)==giant[0],"last representable column");
      out["live_domain"]={{"parts",live->parts},{"total",*ColumnLiveDomain::Sum(live->parts)},
        {"terrain",*root.context.coarse.terrain.Components()},{"coarse",*root.context.coarse.Components()},
        {"ordinary",root.context.coarse.terrain.handoff.admission.ordinary_threshold},
        {"io",*root.context.coarse.terrain.handoff.io.IoOwnerColumnsUpper()},
        {"output",root.context.coarse.terrain.handoff.generation.source.columns_sum}};
      auto alias=root;alias.owners.completed.Join(root.owners.obligations);
      Require(!price(alias),"overlapping completed alias");
      auto omission=root;omission.context.coarse.bound=false;
      Require(!price(omission),"missing coarse admission");
      w.SetColumnEmergeState({901,0,901},ColumnEmergeState::VoxelsReady);
      Require(!projectLive(root,frame->stamp)&&!price(root)&&w.GetColumnRecords().Find({901,901}),"fresh birth expires projection");
      out["transient"]={{"base",fields(*base)},{"joined",fields(combined->bound)},
        {"phase",combined->phase},{"direct",combined->direct},{"retry_count",root.owners.obligations.Count()},
        {"alias_rejected",true},{"omission_rejected",true},{"birth_expired",true}};
      detail["queries"]=8;detail["allocations"]=allocs;
      detail["phase_targets"]=held.PhaseUpper()->targets;
      detail["full_positions"]=full.PhaseUpper()->positions;
      detail["slots"]=*full.RequestSlotsUpper();
      detail["passed"]=true;
    }
    {
      // A new world keeps the earlier retry saturation and cutoff cases independent.
      auto fresh=std::make_unique<UWorld>(nullptr,nullptr);
      auto &w=*fresh;
      CooperativeTerrainHandoffSourceProbe::Configure(w,std::filesystem::path(report.string()+".history.data"));
      auto &stream=*w.Streaming;
      stream.GetStreamer()->SetRequiredDataDomain(focus,0,false);
      w.EnsureAsyncRelightBuilder();
      auto &storage=*w.Persistence;
      UColumnFlowExecutor executor;
      auto &records=w.GetColumnRecords();
      const glm::ivec2 anchor(focus.x,focus.z);
      w.SetColumnEmergeState(focus,ColumnEmergeState::VoxelsReady);
      Require(records.Size()==1,"isolated focus owner");
      constexpr int batch=96,rounds=48;
      constexpr size_t deferred_limit=1+32,related_limit=2*deferred_limit;
      const auto key=[](int n){return glm::ivec2((n%2?1:-1)*(2000+n),-6000-n);};
      const auto project=[](const ColumnSweepDomain::Limits &v){
        return Json::array({v.coarse,v.indexed,v.deferred,v.markers,v.retry,v.records,
                            v.boundary,v.ingress,v.Upper().value()});
      };
      bool extended=false;
      for(int round=0;round<rounds;++round)
      {
        w.AdvanceStreamingFrameEpoch();
        const size_t start=records.Size();
        Require(start<=related_limit,"previous history bound");
        for(int i=0;i<batch;++i)
        {
          const auto c=key(round*batch+i);
          Require(!records.Find(c),"fresh remote column");
          w.SetColumnEmergeState({c.x,0,c.y},ColumnEmergeState::VoxelsReady);
          if(i%2==0)storage.DeferFarRelightColumn(c,0,15,true,"record-history");
          storage.NoteVisibleFirstMeshRelight(c*CHUNK_SIZE,0,15);
        }
        const auto before=records.GetAllocationSnapshot();
        Require(records.Size()==start+batch&&before.live_bytes==304*(start+batch+1),"actual ingress requests");
        ColumnSweepDomain::Report s;
        ColumnSweepDomain::Run(stream,w,executor,focus,0,32,true,1,0,s);
        const auto counts=storage.GetTerrainRelightQueueSizes();
        const auto after=records.GetAllocationSnapshot();
        Require(s.qualified&&s.returned&&s.tightened,"complete default pressure sweep");
        Require(s.deferred_limit==deferred_limit&&counts.deferred_columns<=deferred_limit&&
                s.related_limit==deferred_limit+counts.deferred_columns&&counts.marker_columns<=s.related_limit,
                "independent focus and metadata limits");
        // A retired deferred column also drops its record before the
        // record rotation starts. Each deferred key here has one record.
        const size_t prior_deferred=round==0?0:out.at("history").back().at("deferred").get<size_t>();
        const size_t early=prior_deferred+batch/2-counts.deferred_columns;
        const size_t entering=start+batch-early;
        out["in_progress"]={{"round",round},{"before",project(s.before)},{"after",project(s.after)},
          {"early",early},{"entering",entering},{"visits",s.record_visits},{"limit",s.related_limit},
          {"live",records.Size()},{"focus",records.Find(anchor)!=nullptr},{"bytes",after.live_bytes}};
        Require(s.before.records==start+batch,"original predecessor before both lanes");
        Require(early<=start+batch&&s.record_visits>=std::min(size_t{32},entering)&&
                s.record_visits<=entering&&records.Size()<=entering&&entering-records.Size()<=s.record_visits,
                "disjoint early removal and record visits");
        Require(s.after.records==s.related_limit&&records.Size()<=s.after.records&&records.Find(anchor)&&
                after.live_bytes==304*(records.Size()+1),"bounded history with live focus");
        size_t protected_count=0;
        for(int n=0;n<(round+1)*batch;++n)
        {
          const auto c=key(n);
          if(storage.HasTerrainColumnMetadataOwner({c.x,0,c.y}))
          {
            Require(records.Find(c)!=nullptr,"all retained metadata keys protected");
            ++protected_count;
          }
          if(n<(round-1)*batch)Require(!records.Find(c),"old remote history expired");
        }
        Require(protected_count==counts.deferred_columns,"all remaining deferred owners accounted");
        extended|=s.record_visits>32;
        out.erase("in_progress");
        out["history"].push_back({{"early",early},{"entering",entering},{"start",start},{"before",project(s.before)},{"after",project(s.after)},
          {"visits",s.record_visits},{"deferred",protected_count},{"markers",counts.marker_columns},
          {"live",records.Size()},{"bytes",{before.live_bytes,after.live_bytes}}});
      }
      Require(extended,"actual continuation beyond one batch");
      storage.ClearPendingRelights("record-history-finished");
      for(int i=0;i<3;++i)
      {
        ColumnSweepDomain::Report s;
        ColumnSweepDomain::Run(stream,w,executor,focus,0,32,true,1,0,s);
        Require(s.qualified&&s.tightened&&s.related_limit==deferred_limit,"release remote metadata");
      }
      Require(records.Size()==1&&records.Find(anchor)&&records.GetAllocationSnapshot().live_bytes==608,
              "only focus and sentinel remain");
      out["history_final_bytes"]=records.GetAllocationSnapshot().live_bytes;
    }
    out["revision"] = TerrainSaveAdmissionSourceProbe::CheckEditDuringDelivery(world,save);
    out["status"]="PASS_K03_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
