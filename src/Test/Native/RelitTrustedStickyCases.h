#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include <chrono>
#include <thread>

namespace cutum
{
struct RelitTrustedStickyCases
{
  using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
  struct Fixture
  {
    Native::Enclosure physical;std::string path;ColumnRecordBirthSource before;
    uint64_t incarnation_before{},incarnation_after{};bool sticky_before{};
    int invocations{},consume_entries{};double execute_ms{};Json setup;
  };
  static void Drain(Fixture &f)
  {
    auto &w=f.physical.world;auto &p=Native::Persistence(w);
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    do
    {
      p.SaveColumnLightFlagsIfDirty();p.TickAsyncChunkIo(w,16,5.0);
      if(p.IsAsyncChunkIoQuiescent())return;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }while(std::chrono::steady_clock::now()<end);
    Native::Require(false,"actual fixture IO completion within finite deadline");
  }
  static Json State(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord);
    const auto source=w.GetColumnRecords().ReadBirthSource();const auto *record=w.GetColumnRecords().Find({0,0});
    const auto *batches=cache.DebugGetChunkBatches(p.coord);
    const bool predecessor=batches&&!batches->empty()&&batches->front().vertices.data()==p.vertices&&
      batches->front().indices.data()==p.indices&&Native::EnclosureMeshDigest(p)==p.predecessor_digest&&cache.GetPublishCount(p.coord)==p.publication;
    const bool work=mesh.IsChunkMeshDirty(p.coord)||mesh.IsRemeshAfterApplyPending(p.coord)||mesh.HasInflightMeshBuild(p.coord)||mesh.IsPendingGpuApply(p.coord);
    const bool data=chunk&&w.GetBlockWorld().GetBlock({8,-40,8})==8&&w.GetBlockWorld().GetBlock({8,-24,8})==8;
    const bool current=chunk&&w.HasCurrentChunkSlicePublication(p.coord);
    const auto published=cache.GetMeshPublishRevs(p.coord);const auto &stats=w.GetPhysicsTelemetry();
    return {{"data_preserved",data},{"predecessor_preserved",predecessor},{"sticky",w.IsColumnStickyRemesh({0,0})},
      {"pending",w.IsPendingLightBeforeMesh({0,0})},{"dirty",mesh.IsChunkMeshDirty(p.coord)},{"executable_owner",work},
      {"record_present",record!=nullptr},{"source_current",w.GetColumnRecords().IsProducerSourceCurrent(source)},
      {"producer_known",source.ProducerAttemptsUpper().has_value()},{"producer_kind",static_cast<unsigned>(source.producer.View().kind)},
      {"last_birth_column",{source.last.column.x,source.last.column.y}},{"last_birth_api",static_cast<unsigned>(source.last.api)},
      {"all_declarations",source.AttemptsUpper().value_or(UINT64_MAX)},{"valid_producer_declarations",source.producer_declarations},
      {"lighting_deferred",w.IsLightingRelightDeferred()},{"current_column_light",w.HasCurrentColumnLightCoverage({0,0},-64,-17)},
      {"declarations",source.producer_declarations},{"birth_unchanged",source.Same(f.before)},
      {"incarnation",chunk?chunk->GetIncarnation():0},{"epoch",cache.GetCaptureStore().WorldEpoch()},
      {"current_light",chunk?chunk->GetLightFieldRevision():0},{"publication",cache.GetPublishCount(p.coord)},
      {"published_light",published.light_rev},{"published_geom",published.geom_rev},{"current_publication",current},
      {"progress",record?record->publish_progress_frames:0},{"stall",record?record->prefer_kick_stall_frames:0},
      {"mark_relit_entries",stats.MarkRelitInvokedN-f.invocations},{"consume_entries",stats.MarkRelitPathPrimaryConsumeN-f.consume_entries},
      {"entered_execute",stats.MarkRelitExecMs>f.execute_ms},{"disk_light_complete",Native::Persistence(w).IsColumnLightComplete({0,0})}};
  }
  static void Configure(Fixture &f,const std::string &path,LightingMode mode,const std::filesystem::path &root,Json &trace)
  {
    Native::Require(path=="standard"||path=="consume","finite actual trusted sticky path");f.path=path;
    Json physical;Native::ConfigureEnclosure(f.physical,"relit-dark",mode,physical);auto &p=f.physical;auto &w=p.world;
    Native::EnableFixturePersistence(p,root);auto &io=Native::Persistence(w);Drain(f);
    trace["physical"]=physical;trace["streamer_and_io_configured"]=true;
    // Let the real finalized calculation/installation authorize saved light.
    w.NotePendingLightBeforeMesh({0,0,0},-64,-17,"trusted-sticky-source-save");
    Native::NotifyEnclosure(p,true,true,true);Drain(f);
    trace["source_before_save"]=State(f);
    Native::Require(io.IsColumnLightComplete({0,0}),"actual finalized source authorizes light-complete metadata");
    Native::Require(io.RequestAsyncTerrainColumnSave(w,{0,0,0}),"actual complete source column save admission");Drain(f);
    trace["source_save_acknowledged"]=io.IsAsyncChunkIoQuiescent();
    trace["after_save_ack"]=State(f);
    f.incarnation_before=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord)->GetIncarnation();
    // Real resident retirement precedes the public read. Keep the immutable
    // rendered predecessor so admission cannot be mistaken for publication.
    for(int cy=-4;cy<=-2;++cy)w.GetBlockWorld().GetChunkManager().RemoveChunk({0,cy,0});
    trace["after_resident_retirement"]=State(f);
    w.ClearColumnEmergeState({0,0});
    trace["before_actual_load"]=State(f);
    const auto admitted=io.RequestAsyncTerrainColumnLoad(w,{0,0,0},4242);
    trace["load_admission"]=static_cast<unsigned>(admitted);
    Native::Require(admitted==TerrainColumnRead::Pending,"actual saved-column async load admitted");Drain(f);
    trace["after_actual_load"]=State(f);
    Native::Require(!io.IsTerrainColumnDiskLoadPending({0,0,0}),"actual load finalization completed");
    f.incarnation_after=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord)->GetIncarnation();
    Native::Require(f.incarnation_after!=f.incarnation_before,"actual reload creates a new current chunk incarnation");
    f.sticky_before=w.IsColumnStickyRemesh({0,0});
    Native::Require(mode!=LightingMode::Full||f.sticky_before,"actual Full trusted disk producer creates sticky task");
    Native::ComputeEnclosure(p);trace["after_current_calculation"]=State(f);
    Native::Require(!f.sticky_before||w.IsColumnStickyRemesh({0,0}),"real sticky task retained for actual notification");
    f.before=w.GetColumnRecords().ReadBirthSource();
    f.setup={{"path",path},{"profile",mode==LightingMode::Full?"full":"flat"},{"sticky_before",f.sticky_before},
      {"actual_saved_then_loaded",true},{"incarnation_changed",true},{"physical",physical},
      {"load_state",trace["after_actual_load"]},{"before_notification",State(f)}};
    trace["configured"]=true;
  }
  static void Operation(Fixture &f)
  {
    const auto &s=f.physical.world.GetPhysicsTelemetry();f.invocations=s.MarkRelitInvokedN;
    f.consume_entries=s.MarkRelitPathPrimaryConsumeN;f.execute_ms=s.MarkRelitExecMs;
    Native::NotifyEnclosure(f.physical,true,f.path=="consume",true);
  }
  static Json Inspect(Fixture &f)
  {
    Json x=State(f);const bool retained=!f.sticky_before||bool(x["sticky"])||bool(x["current_publication"])||bool(x["executable_owner"]);
    const bool path=f.path=="consume"?int(x["consume_entries"])==1:int(x["consume_entries"])==0;
    x["accepted_owner_preserved"]=retained;x["actual_path_observed"]=path;
    x["complete"]=bool(x["data_preserved"])&&bool(x["predecessor_preserved"])&&retained&&path&&bool(x["entered_execute"])&&
      int(x["mark_relit_entries"])==1&&bool(x["birth_unchanged"]);
    return x;
  }
  static Json Consume(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    for(int cy=-4;cy<=-2;++cy)mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{0,cy,0});
    const int retired=w.ClearPendingLightAfterMeshCommitted(8);bool all_current=true;
    for(int cy=-4;cy<=-2;++cy)all_current&=w.HasCurrentChunkSlicePublication({0,cy,0});
    Json x=State(f);x["all_current_publications"]=all_current;x["maintenance_retired"]=retired;
    x["complete"]=all_current&&!w.IsColumnStickyRemesh({0,0})&&bool(x["data_preserved"])&&
      cache.GetPublishCount(p.coord)>p.publication&&cache.GetMeshPublishRevs(p.coord).light_rev==p.current_light;
    return x;
  }
};
}
