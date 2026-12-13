#pragma once
#include "World/Streaming/RelightFifoPolicy.h"
#include "Test/ColumnRetentionOwnerSourceFixture.h"
#include "Test/TerrainSaveAdmissionSourceFixture.h"
#include "Test/TerrainIoInstallSourceFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunMetadata(const std::filesystem::path &report)
{
  Json out={{"schema","column-metadata-owner-m02.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"M02_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 focus(0);UColumnFlowExecutor flow;
    const auto ground=[](glm::ivec2 col){return glm::ivec3(col.x,0,col.y);};
    const auto block=[](glm::ivec2 col){return col*CHUNK_SIZE;};
    const auto read=[&](UWorld &w,glm::ivec2 col){return w.Persistence->ReadColumnMetadataOwnerSource(w,ground(col));};
    const auto current=[&](UWorld &w,glm::ivec2 col,unsigned owners){const auto s=read(w,col);
      Require(s.Known()&&s.covered==63&&s.owners==owners&&s.MustRetain()==bool(owners)&&
        w.Persistence->IsColumnMetadataOwnerSourceCurrent(w,ground(col),s)&&w.Persistence->HasTerrainColumnMetadataOwner(ground(col))==bool(owners),"actual shared metadata source");return s;};
    const auto birth=[&](UWorld &w,glm::ivec2 col){w.SetColumnEmergeState(ground(col),ColumnEmergeState::VoxelsReady);Require(w.GetColumnRecords().Find(col)!=nullptr,"actual emerge record birth");};
    const auto sweep=[&](UWorld &w){return w.Streaming->RetireUnownedColumnRecords(w,flow,focus,0,32);};
    const auto queries=[&](UWorld &w,glm::ivec2 col,bool known){const auto before=read(w,col);const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool okay=before.Known()==known;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=read(w,col);okay&=s.Same(before)&&w.Persistence->IsColumnMetadataOwnerSourceCurrent(w,ground(col),s)==known&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight passive metadata queries allocate0 and preserve strong owners");return attempts;};
    const auto fill=[&](UWorld &w){std::vector<glm::ivec2> protected_columns;
      for(int i=0;i<96;++i){const glm::ivec2 col(100+i,100);const auto key=block(col);uint8_t outcome=0;
        Require(w.Persistence->EnqueueVisibleRelight(key.x,key.y,-64,-49,ground(col),0,{},&outcome)&&outcome==1,"actual FIFO admission within original96");protected_columns.push_back(col);}
      Require(w.Persistence->GetTerrainRelightQueueSizes().fifo_keys==96,"actual full96 FIFO");return protected_columns;};

    {
      UWorld w(nullptr,nullptr);
      TerrainIoInstallSourceProbe::Registry(w);
      auto &p = *w.Persistence;
      const auto keys = fill(w);
      const glm::ivec2 rim(-5,4), outside(-6,4);
      for (auto col : {rim, outside})
      {
        birth(w,col);
        p.DeferFarRelightColumn(col,-70,-41,true,"rim-retry");
        w.NotePendingLightBeforeMesh(ground(col),-70,-41,"rim-retry");
      }
      const int radius = DeferredRelightServiceRadius(5);
      Require(p.AdmitDeferredFarRelightColumns(w,focus,radius)==0,
              "full FIFO retains deferred work");
      current(w,rim,8);
      for (auto key : keys)
        p.CancelTerrainColumnRelight(block(key));
      Require(p.AdmitDeferredFarRelightColumns(w,focus,RelightMissPinMaxHoriz())==0,
              "pin alone excludes first streaming rim");
      Require(p.AdmitDeferredFarRelightColumns(w,focus,radius)==1,
              "retry enters available FIFO on first streaming rim");
      current(w,outside,8);
      current(w,rim,16);
      const auto info=p.GetTerrainColumnRelightQueueInfo(block(rim));
      Require(info.in_deque && info.min_world_y==-70 && info.max_world_y==-41,
              "rim transfer preserves vertical coverage");
      p.ClearPendingRelights("rim-retry-finished");
      for (int i=0; i<122; ++i)
        p.DeferFarRelightColumn({100+i,100},-70,-41,true,"rim-scratch");
      const auto source = p.ReadDeferredColumnAdmissionSource(w);
      for (int reach : {RelightMissPinMaxHoriz(), radius})
      {
        const size_t bytes = size_t(2*reach+1)*(2*reach+1)*sizeof(glm::ivec2);
        for (bool refuse : {true,false})
        {
          bool failed = false;
          int admitted = 0;
          observation::Counts sample;
          {
            observation::Scope observe(refuse ? 0 : SIZE_MAX);
            try { admitted = p.AdmitDeferredFarRelightColumns(w,focus,reach); }
            catch (const std::bad_alloc &) { failed = true; }
            sample = observation::Snapshot();
          }
          Require(failed == refuse && !admitted && sample.max_request == bytes &&
                      sample.attempts == 1 && sample.peak == (refuse ? 0 : bytes) &&
                      !sample.live && !sample.blocks &&
                      p.IsDeferredColumnAdmissionSourceCurrent(w,source) &&
                      p.GetTerrainRelightQueueSizes().deferred_columns == 122,
                  "bounded retry candidate scratch retires without mutating distant work");
        }
        out["rim_scratch"].push_back({{"radius",reach},{"bytes",bytes},{"refusal_preserved",true}});
      }
      p.ClearPendingRelights("rim-scratch-finished");
    }
    UWorld boundary_world(nullptr,nullptr);auto protected_columns=fill(boundary_world);auto &bp=*boundary_world.Persistence;
    const glm::ivec2 boundary_col(-40,50);const auto boundary_key=block(boundary_col);uint8_t boundary_outcome=0;
    Require(bp.EnqueueVisibleRelight(boundary_key.x,boundary_key.y,-64,-49,ground(boundary_col),0,protected_columns,&boundary_outcome)&&boundary_outcome==9,"actual visible reserve admission");
    bp.NoteVisibleFirstMeshRelight(boundary_key,-64,-49);birth(boundary_world,boundary_col);bp.RetireTerrainRelightMarkers(boundary_col);sweep(boundary_world);
    const auto boundary_info=bp.GetTerrainColumnRelightQueueInfo(boundary_key);const auto initial=read(boundary_world,boundary_col);
    const std::array<bool,3> boundary{boundary_info.deferred_visible&&!boundary_info.in_deque&&boundary_world.GetColumnRecords().Find(boundary_col)!=nullptr,
      bp.HasTerrainColumnMetadataOwner(ground(boundary_col))&&bp.GetTerrainRelightQueueSizes().marker_entries==97,
      initial.Known()&&initial.covered==63&&initial.owners==32&&initial.marker_kinds==4&&bp.IsColumnMetadataOwnerSourceCurrent(boundary_world,ground(boundary_col),initial)};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[0]&&boundary[1];out["boundary_covered"]=initial.covered;
    Require(boundary==std::array<bool,3>{true,true,true},"actual visible metadata guard boundary");
    const auto visible_queries=queries(boundary_world,boundary_col,true);
    pass("Q1",{{"actual_fifo_keys",96},{"actual_visible_only_owner",32},{"actual_first_mesh_marker",4},{"record_and_marker_preserved",true},{"query_requests",visible_queries}});
    bp.ClearPendingRelights("m02-boundary-finished");

    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    size_t read_queries=0,save_queries=0,returned_acks=0;Json save_states=Json::array();
    {
      UWorld w(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(w,root/"read");auto &p=*w.Persistence;auto &io=TerrainReadAdmissionSourceProbe::ActualIo(w);
      const glm::ivec2 col(-10,20);TerrainReadAdmissionSourceProbe::BadFrame(w,ground(col));birth(w,col);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      Require(p.RequestAsyncTerrainColumnLoad(w,ground(col),92001)==TerrainColumnRead::Pending,"actual cold read admitted");current(w,col,1);read_queries=queries(w,col,true);
      Require(sweep(w).retired==0&&w.GetColumnRecords().Find(col),"actual read plan retains empty record");p.CancelAsyncTerrainColumnLoad(w,ground(col));gate.release.store(true);TerrainIoInstallSourceProbe::ReleaseCancelled(w);current(w,col,0);
      Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(col),"real cancel and physical ACK permit last retirement");
    }
    for(int geometry=0;geometry<2;++geometry)
    {
      UWorld w(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(w,root/(geometry?"save-geometry":"save-air"));auto &p=*w.Persistence;auto &io=TerrainReadAdmissionSourceProbe::ActualIo(w);
      const glm::ivec2 col(-11-geometry,21);TerrainSaveAdmissionSourceProbe::Install(w,ground(col),bool(geometry));birth(w,col);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      Require(!p.TrySaveTerrainColumnForUnload(w,ground(col)),"real unload save waits for ACK");auto pending=current(w,col,2|4);
      Require(pending.lanes[1]==1&&pending.lanes[2]==1&&pending.save_veto_provenance_known&&sweep(w).retired==0,"real batch and authenticated veto retain record");save_queries+=queries(w,col,true);
      gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(10)),"actual save completion");auto acks=io.DrainSaves();Require(acks.size()==2&&acks[0].success&&acks[1].success,"genuine frame and light ACKs returned");returned_acks+=acks.size();current(w,col,2|4);
      Require(sweep(w).retired==0&&w.GetColumnRecords().Find(col),"returned unconsumed ACKs preserve metadata ownership");TerrainSaveAdmissionSourceProbe::RestoreActualSaveAcks(w,acks);TerrainSaveAdmissionSourceProbe::Finish(w);current(w,col,0);
      Require(sweep(w).retired==0&&w.GetColumnRecords().Find(col),"actual resident data still retains record after save ACK");w.BlockWorld.GetChunkManager().RemoveChunk({col.x,-4,col.y});
      Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(col),"real last data retirement permits sweep after ACK");
      save_states.push_back({{"geometry",bool(geometry)},{"batch_and_veto",6},{"returned_real_acks",2},{"last_owner_retired",true}});
    }
    size_t unknown_queries=0;
    {
      UWorld w(nullptr,nullptr);const glm::ivec2 col(-13,22);birth(w,col);auto &storage=w.GetChunkStorage();storage.MarkColumnSavePending(ground(col));const auto s=read(w,col);
      Require(!s.Known()&&!s.save_veto_provenance_known&&s.owners==4&&s.MustRetain()&&w.Persistence->HasTerrainColumnMetadataOwner(ground(col)),"real public unauthenticated veto stays retained but unknown");unknown_queries=queries(w,col,false);Require(sweep(w).retired==0,"unknown veto still protects real record");storage.ClearColumnSavePending(ground(col));current(w,col,0);Require(sweep(w).retired==1,"actual last public veto removal permits sweep");
    }
    pass("Q2",{{"real_read_cancel_ack",true},{"read_query_requests",read_queries},{"save_states",save_states},{"returned_real_acks",returned_acks},{"save_query_requests",save_queries},{"unauthenticated_veto_unknown_retained",true},{"unknown_query_requests",unknown_queries}});

    {
      UWorld w(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(w);auto &p=*w.Persistence;const glm::ivec2 col(-14,23);const auto key=block(col);birth(w,col);
      p.EnqueueBoundaryDependencyRelight(w,key.x,key.y,-64,-49);p.NoteVisibleFirstMeshRelight(key,-64,-49);auto s=current(w,col,16);
      Require(s.marker_kinds==13&&s.markers[0]==3&&s.markers[1]==1,"actual queued first-mesh and boundary markers");p.RetireTerrainRelightMarkers(col);Require(sweep(w).retired==0&&read(w,col).marker_kinds==13,"actual FIFO protects attached markers and record");
      p.CancelTerrainColumnRelight(key);current(w,col,0);Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(col),"actual FIFO cancel and last retirement");
      const glm::ivec2 deferred(-15,24);const auto dk=block(deferred);birth(w,deferred);p.DeferFarRelightColumn(deferred,-70,-41,true,"m02-actual-deferred");p.NoteVisibleFirstMeshRelight(dk,-70,-41);current(w,deferred,8);
      p.RetireTerrainRelightMarkers(deferred);Require(read(w,deferred).marker_kinds==4&&w.GetColumnRecords().Find(deferred),"actual deferred protects marker before deferred retirement");const auto retired=sweep(w);
      Require(retired.deferred_visited==1&&!w.GetColumnRecords().Find(deferred)&&!read(w,deferred).marker_kinds&&!p.IsColumnLightComplete(deferred),"real deferred sweep clears stale marker and disk-light qualification");
      const glm::ivec2 stale(-16,25);birth(w,stale);p.NoteVisibleFirstMeshRelight(block(stale),-64,-49);current(w,stale,0);Require(read(w,stale).marker_kinds==4,"actual stale marker has no independent work guard");
      Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(stale)&&!read(w,stale).marker_kinds,"stale marker-only record retires normally");
      pass("Q3",{{"fifo_attached_marker_kinds",13},{"deferred_guard",8},{"deferred_before_marker_record_retirement",true},{"marker_only_independent_work_owner",false},{"all_last_owner_retirements",true}});
    }
    {
      UWorld w(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(w);auto &p=*w.Persistence;const auto protected_keys=fill(w);const glm::ivec2 center(-60,50);
      for(int i=0;i<8;++i){const glm::ivec2 col(center.x-i,center.y);const auto key=block(col);uint8_t outcome=0;Require(p.EnqueueVisibleRelight(key.x,key.y,-64,-49,ground(center),32,protected_keys,&outcome)&&outcome==9,"actual original8 visible reservations");}
      const auto target=block(center);Require(p.EnqueueVisibleRelight(target.x,target.y,-80,-33,ground(center),32,protected_keys),"same actual visible target merges");auto s=current(w,center,32);const auto merged=p.GetTerrainColumnRelightQueueInfo(target);
      Require(s.lanes[4]==96&&s.lanes[5]==8&&merged.min_world_y==-80&&merged.max_world_y==-33,"coalesced exact visible band and original96/8 capacities");
      const auto refused=block({-90,50});uint8_t outcome=0;Require(!p.EnqueueVisibleRelight(refused.x,refused.y,-64,-49,ground(center),32,protected_keys,&outcome)&&outcome==2&&read(w,center).lanes[5]==8,"farther ninth actual target refused without growing8");
      const glm::ivec2 closer_target(-60,51),victim(-67,50);const auto nk=block(closer_target);Require(p.EnqueueVisibleRelight(nk.x,nk.y,-64,-49,ground(center),32,protected_keys,&outcome)&&outcome==14,"actual nearer visible target replaces farther reservation");
      Require(current(w,victim,8).lanes[5]==8&&p.GetTerrainColumnRelightQueueInfo(block(victim)).deferred_far,"real displaced accepted band remains deferred");
      p.CancelTerrainColumnRelight(block(protected_keys[0]));Require(TerrainReadAdmissionSourceProbe::PrioritizeMetadataRelight(w,ground(closer_target),0),"actual reserved target promotion through real consumer");
      birth(w,closer_target);s=current(w,closer_target,16|32);Require(s.marker_kinds==3&&s.lanes[4]==96,"actual promoted target has FIFO and reserved owner with queued/draw-gate bands");
      p.EnqueueBoundaryDependencyRelight(w,nk.x,nk.y,-64,-49);p.NoteVisibleFirstMeshRelight(nk,-64,-49);s=current(w,closer_target,16|32);Require(s.marker_kinds==15,"all four actual marker kinds coexist");
      p.RetireTerrainRelightMarkers(closer_target);Require(sweep(w).retired==0&&w.GetColumnRecords().Find(closer_target)&&read(w,closer_target).marker_kinds==15,"actual overlapping visible/FIFO protects all marker kinds and record");
      p.CancelTerrainColumnRelight(nk);current(w,closer_target,0);Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(closer_target)&&!read(w,closer_target).marker_kinds,"actual promoted visible cancellation and last owner retirement");p.ClearPendingRelights("m02-visible-finished");
      pass("Q4",{{"actual_fifo_capacity",96},{"actual_visible_capacity",8},{"same_target_merged_band",{-80,-33}},{"farther_ninth_refused",true},{"nearer_replacement_outcome",14},{"displaced_band_remains_deferred",true},{"actual_promoted_owner_bits",48},{"all_four_marker_kinds",15},{"last_owner_retirement",true}});
    }
    {
      UWorld w(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(w);auto &p=*w.Persistence;const glm::ivec2 col(-20,30);const auto key=block(col);birth(w,col);
      p.DeferFarRelightColumn(col,-70,-41,true,"m02-transfer");w.NotePendingLightBeforeMesh(ground(col),-70,-41,"m02-transfer");current(w,col,8);
      Require(p.AdmitDeferredFarRelightColumns(w,ground(col),0)==1,"actual deferred-to-FIFO admission");current(w,col,16);const auto info=p.GetTerrainColumnRelightQueueInfo(key);
      Require(info.in_deque&&!info.deferred_far&&info.min_world_y==-70&&info.max_world_y==-41&&sweep(w).retired==0,"actual FIFO successor keeps accepted merged band and record");p.ClearPendingRelights("m02-fifo-transfer-finished");sweep(w);
      const auto protected_keys=fill(w);const glm::ivec2 visible(-21,31);const auto vk=block(visible);p.DeferFarRelightColumn(visible,-90,-41,true,"m02-visible-transfer");uint8_t outcome=0;
      Require(p.EnqueueVisibleRelight(vk.x,vk.y,-64,-49,ground(visible),0,protected_keys,&outcome)&&outcome==9,"actual deferred-to-visible transfer");current(w,visible,32);const auto visible_info=p.GetTerrainColumnRelightQueueInfo(vk);
      Require(!visible_info.deferred_far&&visible_info.min_world_y==-90&&visible_info.max_world_y==-41,"actual reserved successor keeps predecessor band");p.ClearPendingRelights("m02-reserve-transfer-finished");
    }
    {
      UWorld w(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(w,root/"overlap");auto &p=*w.Persistence;auto &io=TerrainReadAdmissionSourceProbe::ActualIo(w);const glm::ivec2 col(-22,32);const auto key=block(col);birth(w,col);TerrainReadAdmissionSourceProbe::BadFrame(w,ground(col));
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);Require(p.RequestAsyncTerrainColumnLoad(w,ground(col),92002)==TerrainColumnRead::Pending,"actual overlapping read plan");
      auto credit=TerrainSaveAdmissionSourceProbe::HoldAuthenticatedVeto(w,ground(col));
      p.DeferFarRelightColumn(col,-64,-49,true,"m02-overlap");p.EnqueueTerrainColumnRelight(key.x,key.y,true,-64,-49);p.NoteVisibleFirstMeshRelight(key,-64,-49);auto s=current(w,col,1|4|8|16);
      Require(w.GetColumnRecords().Size()==1&&sweep(w).retired==0&&w.GetColumnRecords().Find(col),"multiple actual metadata owners retain one record");
      p.CancelAsyncTerrainColumnLoad(w,ground(col));gate.release.store(true);TerrainIoInstallSourceProbe::ReleaseCancelled(w);current(w,col,4|8|16);Require(!p.IsColumnMetadataOwnerSourceCurrent(w,ground(col),s)&&sweep(w).retired==0,"actual read removal leaves other owners and rejects prior source");
      w.GetChunkStorage().ClearColumnSavePending(ground(col));credit.reset();current(w,col,8|16);p.ClearDeferredFarRelightColumn(col,"m02-overlap-predecessor-retired");current(w,col,16);
      p.RetireTerrainRelightMarkers(col);Require(sweep(w).retired==0&&read(w,col).marker_kinds==5,"last FIFO successor still protects accepted markers");p.CancelTerrainColumnRelight(key);current(w,col,0);Require(sweep(w).retired==1&&!w.GetColumnRecords().Find(col),"only actual last owner permits record retirement");
      pass("Q5",{{"actual_transfer_kinds",2},{"deferred_fifo_band",{-70,-41}},{"deferred_visible_band",{-90,-41}},{"overlap_owner_bits",29},{"overlap_real_records",1},{"owner_removal_sequence",{29,28,24,16,0}},{"last_owner_retired",true}});
    }

    UWorld empty(nullptr,nullptr);const glm::ivec2 col(50,-50);const auto empty_queries=queries(empty,col,true);auto old=current(empty,col,0);size_t forged_controls=0;
    const auto reject=[&](ColumnMetadataOwnerSource x){Require(!empty.Persistence->IsColumnMetadataOwnerSourceCurrent(empty,ground(col),x),"forged metadata source rejects");++forged_controls;};
    auto x=old;x.world=&boundary_world;reject(x);x=old;x.persistence=&boundary_world;reject(x);x=old;x.storage=&boundary_world;reject(x);x=old;++x.ground.x;reject(x);x=old;++x.input_revision;reject(x);x=old;++x.frame;reject(x);x=old;++x.folder_revision;reject(x);x=old;++x.storage_identity;reject(x);x=old;++x.storage_revision;reject(x);x=old;++x.lanes[3];reject(x);x=old;++x.fifo_entries;reject(x);x=old;++x.markers[0];reject(x);x=old;x.covered&=~32u;Require(!x.Known()&&x.MustRetain(),"missing actual source conservatively retains");reject(x);x=old;x.owners=64;reject(x);x=old;x.marker_kinds=16;reject(x);x=old;x.owned_service=false;reject(x);x=old;x.save_veto_provenance_known=false;reject(x);x=old;x.block_origin_representable=false;reject(x);
    Require(!boundary_world.Persistence->IsColumnMetadataOwnerSourceCurrent(boundary_world,ground(col),old),"actual foreign world/persistence rejects");empty.AdvanceStreamingFrameEpoch();Require(!empty.Persistence->IsColumnMetadataOwnerSourceCurrent(empty,ground(col),old),"actual next frame rejects old source");
    old=current(empty,col,0);const auto saved_frame=empty.StreamingFrameEpoch;empty.StreamingFrameEpoch=UINT64_MAX;Require(!read(empty,col).Known()&&read(empty,col).MustRetain(),"actual exhausted frame refuses qualification");empty.StreamingFrameEpoch=saved_frame;
    empty.Persistence->SetWorldFolderPath((root/"changed-empty-folder").string());Require(!empty.Persistence->IsColumnMetadataOwnerSourceCurrent(empty,ground(col),old),"actual folder transition rejects predecessor");
    UWorldPersistence rogue(&empty);Require(!rogue.ReadColumnMetadataOwnerSource(empty,ground(col)).Known(),"same-context lookalike is not owned persistence");
    size_t signed_cases=0;const int low=(std::numeric_limits<int>::min)(),high=(std::numeric_limits<int>::max)();const int min_col=low/CHUNK_SIZE,max_col=high/CHUNK_SIZE;
    for(const auto key:{glm::ivec2(min_col,max_col),glm::ivec2(max_col,min_col)}){const auto s=current(empty,key,0);Require(s.block_origin_representable,"signed representable block origins");++signed_cases;}
    for(const auto key:{glm::ivec2(min_col-1,0),glm::ivec2(max_col+1,0),glm::ivec2(low,high),glm::ivec2(high,low)}){const auto s=read(empty,key);Require(!s.block_origin_representable&&!s.Known()&&s.MustRetain()&&!empty.Persistence->HasTerrainColumnMetadataOwner(ground(key)),"unrepresentable origin cannot qualify and preserves production behavior without overflow");++signed_cases;}
    ColumnMetadataOwnerSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);expired=read(*replaced,col);const auto *address=&*replaced;replaced.reset();Require(expired.clock.expired()&&!expired.Known()&&expired.MustRetain(),"actual destruction expires borrowed metadata source");replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&!replaced->Persistence->IsColumnMetadataOwnerSourceCurrent(*replaced,ground(col),expired),"actual same-address replacement rejects old metadata source");replaced.reset();
    UColumnRecordStore records;const auto base=records.GetAllocationSnapshot().live_bytes;records.GetOrCreate({9,9});const auto node=records.GetAllocationSnapshot().live_bytes-base;Require(base==304&&node==304,"original record304-byte model unchanged");
    pass("Q6",{{"queries_per_state",8},{"empty_query_requests",empty_queries},{"forged_controls",forged_controls},{"signed_origin_cases",signed_cases},{"real_frame_folder_foreign_expired_replacement",true},{"record_sentinel_bytes",base},{"record_node_bytes",node},{"new_per_record_fields",0}});
    out["status"]="PASS_FOCUSED_M02_REQUIRES_AFFECTED_CONTROL_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
