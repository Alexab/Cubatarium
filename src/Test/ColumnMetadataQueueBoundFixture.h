#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "Test/ColumnMetadataOwnerSourceFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunMetadataQueueBound(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K03_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    UWorld world(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(world);auto &p=*world.Persistence;
    const glm::ivec3 target(-60,0,50);const glm::ivec2 key(target.x*CHUNK_SIZE,target.z*CHUNK_SIZE);
    const auto read=[&](){return p.ReadColumnMetadataQueueBound(world,target);};
    const auto current=[&](){const auto s=read();Require(s.QueuedColumnsUpper()==104&&s.shared_fifo_limit==96&&s.visible_limit==8&&p.IsColumnMetadataQueueBoundCurrent(world,target,s),"actual shared96 plus visible8 producer ceilings");return s;};
    const auto idle=current();Require(idle.metadata.lanes[4]==0&&idle.metadata.lanes[5]==0,"idle count is not future ceiling");
    const auto storage = [&](const char *phase) {
      const auto q = current();
      const auto d = p.ReadDeferredColumnAdmissionSource(world);
      const auto m = p.ReadMarkerColumnAdmissionSource(world);
      std::optional<UWorldPersistence::RelightQueueStorage> result;
      size_t allocations;
      {
        observation::Scope deny(0);
        result = p.ReadRelightQueueStorage(world, q, d, m);
        allocations = observation::Snapshot().attempts;
      }
      Require(result && !allocations, phase);
      const auto &s = *result;
      Require(s.retained_upper && s.markers >= q.metadata.markers[2], "live PMR covered");
      out["storage"][phase] = {
        {"fifo",s.fifo},{"keys",s.keys},{"visible",s.visible},{"deferred",s.deferred},
        {"markers",s.markers},{"upper",s.retained_upper},{"allocations",allocations},
        {"deferred_node",s.deferred_node},{"marker_node",s.marker_node},
        {"key_buckets",s.key_buckets},{"visible_buckets",s.visible_buckets},
        {"d",*d.ColumnsUpper()},{"m",*m.ColumnsUpper()},
        {"lanes",q.metadata.lanes},{"live",q.metadata.markers}};
    };
    storage("idle");
    std::vector<glm::ivec2> protected_keys;
    for(int i=0;i<96;++i)
    {
      const glm::ivec3 col(100+i,0,100);uint8_t outcome=0;
      Require(p.EnqueueVisibleRelight(col.x*CHUNK_SIZE,col.z*CHUNK_SIZE,-64,-49,col,0,{},&outcome)&&outcome==1,"real shared FIFO admission");
      protected_keys.push_back({col.x,col.z});current();
    }
    Require(!p.IsColumnMetadataQueueBoundCurrent(world,target,idle),"real admission rejects old snapshot");
    for(int i=0;i<8;++i)
    {
      uint8_t outcome=0;Require(p.EnqueueVisibleRelight(key.x-i*CHUNK_SIZE,key.y,-64,-49,target,32,protected_keys,&outcome)&&outcome==9,"real exact reservation admission");current();
    }
    auto full=current();Require(full.metadata.lanes[4]==96&&full.metadata.lanes[5]==8&&full.metadata.fifo_entries==96,"actual full shared FIFO and side lane");
    storage("full");
    const auto d0 = p.ReadDeferredColumnAdmissionSource(world);
    const auto m0 = p.ReadMarkerColumnAdmissionSource(world);
    auto invalid = d0;
    invalid.upper = UINT64_MAX;
    Require(!p.ReadRelightQueueStorage(world,idle,d0,m0) &&
            !p.ReadRelightQueueStorage(world,full,invalid,m0) &&
            !p.ReadRelightQueueStorage(world,full,d0,{}), "stale and missing inputs");
    p.EnqueueBoundaryDependencyRelight(world,key.x,key.y,-64,-49);
    p.NoteVisibleFirstMeshRelight(key,-64,-49);
    storage("shared");
    Require(current().metadata.markers[0] > current().metadata.markers[1],
            "marker kinds share PMR nodes");
    pass("L01",{{"idle_upper",*idle.QueuedColumnsUpper()},{"actual_shared_keys",full.metadata.lanes[4]},{"actual_deque_entries",full.metadata.fifo_entries},{"actual_visible_reservations",full.metadata.lanes[5]},{"producer_upper",*full.QueuedColumnsUpper()}});
    uint8_t outcome=0;Require(!p.EnqueueVisibleRelight(-90*CHUNK_SIZE,50*CHUNK_SIZE,-64,-49,target,32,protected_keys,&outcome)&&outcome==2,"farther ninth reservation refused");
    Require(p.EnqueueVisibleRelight(key.x,key.y,-80,-33,target,32,protected_keys),"real repeated target merges band");
    const auto info=p.GetTerrainColumnRelightQueueInfo(key);Require(info.min_world_y==-80&&info.max_world_y==-33,"original accepted merged band retained");
    Require(p.PrioritizeTerrainColumnRelight(protected_keys[0]*CHUNK_SIZE)&&p.PrioritizeTerrainColumnRelight(protected_keys[1]*CHUNK_SIZE),"real shared priority transfer");current();
    p.PromoteTerrainColumnRelight(protected_keys[2]*CHUNK_SIZE);current();
    p.CancelTerrainColumnRelight(protected_keys[0]*CHUNK_SIZE);
    Require(TerrainReadAdmissionSourceProbe::PrioritizeMetadataRelight(world,target,0),"real visible to FIFO promotion");
    const auto promoted=current();Require(promoted.metadata.owners==(16|32)&&promoted.metadata.lanes[4]==96&&promoted.metadata.lanes[5]==1&&promoted.metadata.lanes[3]==7,"promotion retains one exact reserve and moves seven expired neighbors to DeferredFar");
    storage("promoted");
    const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool passive=true;size_t attempts;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=read();passive&=s.QueuedColumnsUpper()==104&&p.IsColumnMetadataQueueBoundCurrent(world,target,s)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
    Require(passive&&!attempts,"eight passive queue source reads allocate0 and preserve owners");
    pass("L02",{{"farther_ninth_refused",true},{"merged_band",{-80,-33}},{"priority_transfers",3},{"actual_overlap_owner_bits",promoted.metadata.owners},{"visible_after_promotion",promoted.metadata.lanes[5]},{"expired_neighbors_preserved_deferred",promoted.metadata.lanes[3]},{"queries",8},{"query_allocations",attempts},{"owners_preserved",true}});
    size_t rejects=0;const auto reject=[&](ColumnMetadataQueueBound s){Require(!p.IsColumnMetadataQueueBoundCurrent(world,target,s),"forged queue bound rejected");++rejects;};
    auto bad=promoted;bad.covered=1;Require(!bad.QueuedColumnsUpper(),"missing queue coverage not zero");reject(bad);
    bad=promoted;bad.bound=false;reject(bad);bad=promoted;++bad.shared_fifo_limit;reject(bad);bad=promoted;++bad.visible_limit;reject(bad);
    bad=promoted;bad.shared_fifo_limit=SIZE_MAX;Require(!bad.QueuedColumnsUpper(),"queue sum overflow rejects");reject(bad);
    bad=promoted;++bad.metadata.input_revision;reject(bad);bad=promoted;++bad.metadata.frame;reject(bad);bad=promoted;++bad.metadata.ground.x;reject(bad);
    bad=promoted;bad.metadata.lanes[4]=97;Require(!bad.QueuedColumnsUpper(),"inconsistent shared queue refuses source");reject(bad);
    bad=promoted;bad.metadata.lanes[5]=9;Require(!bad.QueuedColumnsUpper(),"inconsistent side queue refuses source");reject(bad);
    bad=promoted;bad.metadata.fifo_entries=97;Require(!bad.QueuedColumnsUpper(),"inconsistent physical queue refuses source");reject(bad);
    UWorld foreign(nullptr,nullptr);Require(!foreign.Persistence->IsColumnMetadataQueueBoundCurrent(foreign,target,promoted),"actual foreign world rejected");
    Require(!foreign.Persistence->ReadRelightQueueStorage(foreign,promoted,
        p.ReadDeferredColumnAdmissionSource(world),p.ReadMarkerColumnAdmissionSource(world)),
        "foreign queue storage rejected");
    world.AdvanceStreamingFrameEpoch();Require(!p.IsColumnMetadataQueueBoundCurrent(world,target,promoted),"actual frame advance expires old source");
    const auto pre_cancel=current();p.CancelTerrainColumnRelight(key);Require(!p.IsColumnMetadataQueueBoundCurrent(world,target,pre_cancel),"actual cancellation rejects old source");current();
    ColumnMetadataQueueBound expired;{UWorld temporary(nullptr,nullptr);expired=temporary.Persistence->ReadColumnMetadataQueueBound(temporary,{0,0,0});Require(expired.QueuedColumnsUpper()==104,"actual temporary queue source");}
    Require(expired.metadata.clock.expired()&&!expired.QueuedColumnsUpper(),"real manager destruction expires source");
    pass("L03",{{"packet_rejections",rejects},{"actual_frame_cancel_foreign_expired",true},{"restored_positive",true}});
    p.ClearPendingRelights("k03-queue-bound-finished");const auto cleared=current();Require(!cleared.metadata.lanes[4]&&!cleared.metadata.lanes[5],"actual queue retirement");
    storage("cleared");
    for (int i=0; i<12; ++i)
      p.DeferFarRelightColumn({300+i,400},-48,-33,false,"q08-fill");
    p.DeferFarRelightColumn({300,400},16,31,false,"q08-merge");
    storage("merged");
    const auto before = p.ReadDeferredColumnAdmissionSource(world);
    p.ClearDeferredFarRelightColumn({300,400},"q08-retire");
    storage("partial");
    Require(!p.ReadRelightQueueStorage(world,current(),before,
        p.ReadMarkerColumnAdmissionSource(world)), "old deferred source rejected");
    p.ClearPendingRelights("q08-reset");
    storage("reset");
    const auto pending = [&](const char *phase, size_t count) {
      const auto &ranges = world.PendingLightBeforeMesh;
      const auto &scan = world.PendingLightRepairScan;
      Require(ranges.size() == count && scan.size() == count, "one scan entry per pending range");
      for (auto it = scan.begin(); it != scan.end(); ++it)
      {
        const auto &range = ranges.at(*it);
        Require(range.repair_scan_entry == it && range.Contains(-4) &&
                !range.Contains(-3) && range.Contains(-2), "sparse signed pending sections");
      }
      StlSourceStorage table, list;
      size_t attempts;
      {
        observation::Scope deny(0);
        table.Hash(ranges);
        list.List(scan);
        attempts = observation::Snapshot().attempts;
      }
      Require(table.bytes.supported && list.bytes.supported && !attempts, "passive pending accounting");
      const auto queue = p.ReadRelightQueueStorage(world,current(),
          p.ReadDeferredColumnAdmissionSource(world),p.ReadMarkerColumnAdmissionSource(world));
      Require(queue.has_value(), "same-world retained queue envelope");
      out["pending"][phase] = {{"columns",count},{"buckets",ranges.bucket_count()},
        {"table",table.bytes.requested},{"scan",list.bytes.requested},{"attempts",attempts},
        {"fifo",current().metadata.fifo_entries},{"queue_upper",queue->retained_upper}};
    };
    pending("empty",0);
    for (int i=0; i<96; ++i)
    {
      const glm::ivec3 col(100+i,0,100);
      Require(p.EnqueueVisibleRelight(col.x*CHUNK_SIZE,col.z*CHUNK_SIZE,-64,-49,col,0,{}),
              "pending FIFO admission");
      world.NotePendingLightBeforeMesh(col,-64,-49,"q08-lower");
      world.NotePendingLightBeforeMesh(col,-32,-17,"q08-upper");
    }
    pending("filled",96);
    world.NotePendingLightBeforeMesh({100,0,100},-32,-17,"q08-repeat");
    pending("repeat",96);
    for (int i=0; i<96; ++i)
    {
      const glm::ivec2 col(100+i,100);
      world.RetirePendingLightBeforeMesh(col);
      p.CancelTerrainColumnRelight(col*CHUNK_SIZE);
      if (i==47) pending("half",48);
    }
    pending("retired",0);
    Require(sizeof(UWorld)==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&sizeof(UChunkManager)==(1064+64)&&sizeof(ColumnRecord)==240,"accepted core layouts plus priced relight request provenance");
    pass("L04",{{"source_bytes",sizeof(ColumnMetadataQueueBound)},{"metadata_source_bytes",sizeof(ColumnMetadataOwnerSource)},{"new_owned_fields",0},{"new_heap_owners",0},{"actual_clear",true},{"deferred_marker_total_qualified",false}});
    out["status"]="PASS_K03_SHARED_FIFO_VISIBLE_PRODUCER_BOUNDS_ONLY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
