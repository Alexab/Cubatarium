#pragma once
#include "Test/ColumnMetadataQueueBoundFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunMetadataIoQueueBound(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K03_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 load(-31,0,41),save(-32,0,42),queued(-33,0,43);
    UWorld world(nullptr,nullptr);auto &p=*world.Persistence;
    const auto read=[&](glm::ivec3 col){return p.ReadColumnMetadataIoQueueBound(world,col);};
    const auto current=[&](glm::ivec3 col,size_t upper){const auto s=read(col);Require(s.IndexedColumnsUpper()==upper&&p.IsColumnMetadataIoQueueBoundCurrent(world,col,s),"actual same-world IO and queue bound");return s;};
    Require(current(load,104).Components()==std::array<size_t,5>{0,0,0,96,8},"actual disabled known-empty IO is explicit zero");
    TerrainReadAdmissionSourceProbe::Configure(world,std::filesystem::path(report.string()+".data"));
    const auto enabled=current(load,648);Require(enabled.Components()==std::array<size_t,5>{32,256,256,96,8},"actual five producer caps");
    pass("J01",{{"disabled_parts",{0,0,0,96,8}},{"enabled_parts",{32,256,256,96,8}},{"indexed_upper",648}});
    TerrainReadAdmissionSourceProbe::BadFrame(world,load);TerrainSaveAdmissionSourceProbe::Install(world,save,true);
    const auto cell=save*CHUNK_SIZE+glm::ivec3(1,-4*CHUNK_SIZE+1,1);
    const auto stamp=world.BlockWorld.GetChunkManager().CaptureTerrainSaveState({save.x,-4,save.z});
    auto &io=TerrainReadAdmissionSourceProbe::ActualIo(world);TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
    Require(p.RequestAsyncTerrainColumnLoad(world,load,93001)==TerrainColumnRead::Pending&&!p.TrySaveTerrainColumnForUnload(world,save),"real read and save inputs retain credit");
    const auto queued_key=glm::ivec2(queued.x*CHUNK_SIZE,queued.z*CHUNK_SIZE);uint8_t outcome=0;
    Require(p.EnqueueVisibleRelight(queued_key.x,queued_key.y,-64,-49,queued,0,{},&outcome),"actual queued input");
    const auto active=current(load,648);Require(active.queue.metadata.lanes[0]==1&&active.queue.metadata.lanes[1]==1&&active.queue.metadata.lanes[2]==1&&active.queue.metadata.lanes[4]==1,"all indexed active source owners");
    Require(current(load,648).queue.metadata.owners==1&&current(save,648).queue.metadata.owners==6&&current(queued,648).queue.metadata.owners==16,"actual metadata guards agree with each live owner");
    Require(!p.IsColumnMetadataIoQueueBoundCurrent(world,load,enabled),"actual admission expires idle snapshot");
    const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();const auto write_refs=active.io.saves.io.owners[1].use_count();bool passive=true;size_t attempts;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read(load);passive&=s.IndexedColumnsUpper()==648&&p.IsColumnMetadataIoQueueBoundCurrent(world,load,s)&&clock.use_count()==refs&&active.io.saves.io.owners[1].use_count()==write_refs;}attempts=observation::Snapshot().attempts;}
    Require(passive&&!attempts,"eight passive IO queue reads allocate0 and preserve credits");
    pass("J02",{{"actual_lanes",active.queue.metadata.lanes},{"actual_owner_bits",{1,6,16}},{"queries",8},{"query_allocations",attempts},{"strong_credit_owners_preserved",true}});
    size_t rejects=0;const auto reject=[&](ColumnMetadataIoQueueBound s){Require(!p.IsColumnMetadataIoQueueBoundCurrent(world,load,s),"mixed or missing IO queue source rejected");++rejects;};
    auto bad=active;bad.bound=false;reject(bad);bad=active;bad.io.reads.covered=0;Require(!bad.IndexedColumnsUpper(),"missing source not zero");reject(bad);
    bad=active;++bad.io.reads.folder_revision;Require(!bad.IndexedColumnsUpper(),"mixed folder rejects");reject(bad);
    bad=active;++bad.io.saves.storage_revision;Require(!bad.IndexedColumnsUpper(),"mixed storage revision rejects");reject(bad);
    bad=active;++bad.io.resident.revision;Require(!bad.IndexedColumnsUpper(),"mixed manager revision rejects");reject(bad);
    bad=active;bad.io.reads.world=nullptr;reject(bad);bad=active;bad.queue.shared_fifo_limit=97;reject(bad);
    bad=active;++bad.queue.metadata.frame;reject(bad);bad=active;++bad.queue.metadata.ground.x;reject(bad);
    bad=active;bad.io.saves.batch_limit=SIZE_MAX;Require(!bad.IndexedColumnsUpper(),"whole sum rejects overflow");reject(bad);
    UWorld foreign(nullptr,nullptr);Require(!foreign.Persistence->IsColumnMetadataIoQueueBoundCurrent(foreign,load,active),"foreign actual world rejects");
    const glm::ivec3 manual(-34,0,44);world.GetChunkStorage().MarkColumnSavePending(manual);
    Require(!read(load).IndexedColumnsUpper()&&world.GetChunkStorage().IsColumnSavePending(manual)&&p.HasTerrainColumnMetadataOwner(manual)&&p.HasTerrainColumnMetadataOwner(save),"unauthenticated veto stays retained but numeric source unknown");
    world.GetChunkStorage().ClearColumnSavePending(manual);
    Require(!read(load).IndexedColumnsUpper()&&world.GetChunkStorage().IsColumnSavePending(save)&&p.HasTerrainColumnMetadataOwner(save),"mixed provenance remains unknown while real save marker is pending");
    pass("J03",{{"packet_rejections",rejects},{"actual_unauthenticated_veto_unknown_retained",true},{"mixed_provenance_unknown_until_actual_ack",true}});
    p.CancelAsyncTerrainColumnLoad(world,load);gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(10)),"actual IO worker completion");
    io.NoteLoadCancellation();io.DiscardCancelledLoads();auto acks=io.DrainSaves();Require(acks.size()==2&&acks[0].success&&acks[1].success,"genuine geometry and light ACKs returned");
    const auto returned=read(save);Require(returned.queue.metadata.owners==6&&!returned.IndexedColumnsUpper(),"returned unconsumed ACKs preserve batch and veto with mixed provenance unknown");
    TerrainSaveAdmissionSourceProbe::RestoreActualSaveAcks(world,acks);TerrainSaveAdmissionSourceProbe::Finish(world);
    Require(current(save,648).queue.metadata.owners==0&&current(load,648).queue.metadata.owners==0&&world.BlockWorld.GetBlock(cell)==8&&stamp==world.BlockWorld.GetChunkManager().CaptureTerrainSaveState({save.x,-4,save.z}),"only actual ACK/cancel release ends IO guard with original edit preserved");
    p.CancelTerrainColumnRelight(queued_key);current(queued,648);
    ColumnMetadataIoQueueBound expired;{UWorld temporary(nullptr,nullptr);expired=temporary.Persistence->ReadColumnMetadataIoQueueBound(temporary,{0,0,0});Require(expired.IndexedColumnsUpper()==104,"actual temporary composite");}
    Require(expired.queue.metadata.clock.expired()&&!expired.IndexedColumnsUpper(),"destroyed manager expires composite");
    Require(sizeof(UWorld)==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&sizeof(UChunkManager)==(1064+64)&&sizeof(ColumnRecord)==240,"accepted core layouts plus priced relight request provenance");
    pass("J04",{{"actual_returned_ack_guard",6},{"actual_ack_cancel_consumed",true},{"exact_positive_restore_after_actual_ack",true},{"resident_edit_and_stamp_preserved",true},{"actual_expired_manager",true},{"source_bytes",sizeof(ColumnMetadataIoQueueBound)},{"new_owned_fields",0},{"new_heap_owners",0},{"deferred_marker_total_qualified",false}});
    out["status"]="PASS_K03_FIVE_INDEXED_IO_QUEUE_PRODUCER_BOUNDS_ONLY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
