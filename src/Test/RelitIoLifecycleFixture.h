#pragma once
#include "Test/RelitIoFinalizeFixture.h"

namespace cutum::relit_io_lifecycle_fixture
{
using Finalize=relit_io_finalize_fixture::Fixture;using Native=ColumnRecordNativeWriterProbe;
using Shared=RelitTrustedStickyCases;using Probe=TerrainReadAdmissionSourceProbe;using Install=TerrainIoInstallSourceProbe;
using Json=nlohmann::json;using Path=std::filesystem::path;
inline UWorldPersistence &Persistence(UWorld &w){return Native::Persistence(w);}
inline void Wait(UWorld &w)
{
  auto &io=Probe::ActualIo(w);Native::Require(io.WaitIdleFor(std::chrono::seconds(5))&&
    io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5)),"actual lifecycle workers finish within original deadline");
}
inline Json View(UWorld &w,glm::ivec3 ground)
{
  auto &p=Persistence(w);Json x={{"present",p.IsTerrainColumnDiskLoadPending(ground)},
    {"plans",Probe::PendingOwnerCount(w)},{"restore_tickets",Probe::PendingRestoreCount(w)},
    {"physical_reads",Probe::ActualIo(w).GetOutstandingLoadCount()},{"install_source",Install::View(w)}};
  if(x["present"])
  {
    const auto &s=Probe::PendingOwner(w,ground);x["node"]=reinterpret_cast<uintptr_t>(&s);x["demand"]=s.demand_id;
    x["remaining"]=s.remaining_results;x["consumed_slices"]=s.consumed_slices.size();x["installed_air"]=s.installed_terrain.GetAirInstallCount();
    x["restore_visits"]=s.restore_visits_remaining;x["cancellation"]=reinterpret_cast<uintptr_t>(s.cancellation.get());
    x["cancelled"]=s.cancellation&&s.cancellation->load();x["requested_at_ticks"]=s.requested_at.time_since_epoch().count();
  }
  return x;
}
inline bool SameOwner(const Json &a,const Json &b)
{return a["present"]&&b["present"]&&a["node"]==b["node"]&&a["demand"]==b["demand"]&&a["requested_at_ticks"]==b["requested_at_ticks"];}
inline void Stage(UWorld &w,std::vector<AsyncChunkLoadResult> &results)
{
  auto &p=Persistence(w);auto &io=Probe::ActualIo(w);
  for(auto &result:results)
  {
    const glm::ivec3 ground(result.coord.x,0,result.coord.z);
    Native::Require(result.success&&result.decodedBuffer&&result.decodedBuffer->HasDecodedTerrainFrame(result.coord),"actual validated lifecycle worker result");
    io.RequeueLoads(&result,1);const auto tick=p.TickAsyncChunkIo(w,1,1e-12);
    Native::Require(tick.applied_slices_n==1&&tick.apply_time_budget_hit&&p.IsTerrainColumnDiskLoadPending(ground),
      "ordinary one-slice time budget retains actual completed owner");
  }
  results.clear();
}
inline bool AllLoaded(UWorld &w,glm::ivec3 ground,bool decoded)
{
  bool all=true;const auto &manager=w.GetBlockWorld().GetChunkManager();
  for(int cy=-4;cy<=-1;++cy)all&=decoded?manager.HasDecodedTerrainSlice({ground.x,cy,ground.z}):manager.HasLoadedTerrainSlice({ground.x,cy,ground.z});
  return all;
}
inline void Ready32(const Path &root,Json &out)
{
  UWorld w(nullptr,nullptr);Install::Configure(w,root);auto &p=Persistence(w);auto &io=Probe::ActualIo(w);
  for(int x=0;x<34;++x)Install::Frames(w,{x,0,0});
  Native::Require(p.RequestAsyncTerrainColumnLoad(w,{31,0,0},9031)==TerrainColumnRead::Pending,"actual reserved-column preload");
  Wait(w);p.TickAsyncChunkIo(w,16,1000.0);
  Native::Require(!p.IsTerrainColumnDiskLoadPending({31,0,0})&&AllLoaded(w,{31,0,0},true),"reserved resident owns an actual validated base,not an overwritten local edit");
  out["actual_resident_preload"]=View(w,{31,0,0});
  for(int x=0;x<31;++x)Native::Require(p.RequestAsyncTerrainColumnLoad(w,{x,0,0},10000+x)==TerrainColumnRead::Pending,"actual31 cold pending owners");
  Native::Require(p.RequestAsyncTerrainColumnLoad(w,{31,0,0},10031)==TerrainColumnRead::Pending,"actual resident reserved32nd owner");
  w.GetBlockWorld().SetBlock({32*16+1,-63,1},8);
  Native::Require(p.RequestAsyncTerrainColumnLoad(w,{32,0,0},10032)==TerrainColumnRead::Deferred&&Probe::PendingOwnerCount(w)==32,"actual33rd owner deferred at32");
  Wait(w);auto returned=io.DrainLoads();Native::Require(returned.size()==128,"actual128 worker results for32 signed profiles");Stage(w,returned);
  Native::Require(Probe::PendingOwnerCount(w)==32&&!io.GetOutstandingLoadCount(),"all32 completed owners retained after actual result credits retire");
  std::array<Json,34> owners;std::vector<int> active;Json completed=Json::array(),ticks=Json::array();
  for(int x=0;x<32;++x){owners[x]=View(w,{x,0,0});Native::Require(owners[x]["remaining"]==0&&owners[x]["consumed_slices"]==4,"actual completed four-slice owner");active.push_back(x);}
  out["at_ready32"]={{"plans",32},{"owners",Json::array()},{"actual_returned_results",128},{"admission33_deferred",true}};
  for(int x=0;x<32;++x)out["at_ready32"]["owners"].push_back(owners[x]);
  const auto finish=[&](size_t limit,double budget,const std::vector<int> &expected,bool time_hit){
    const auto tick=p.TickAsyncChunkIo(w,limit,budget);std::vector<int> retired,remaining;
    for(int x:active)
    {
      const auto now=View(w,{x,0,0});
      if(now["present"]){Native::Require(SameOwner(owners[x],now),"surviving ready node demand and request time unchanged");remaining.push_back(x);}
      else {retired.push_back(x);completed.push_back(x);}
    }
    Native::Require(retired==expected&&retired.size()<=limit&&(!time_hit||tick.apply_time_budget_hit),"actual ready completion obeys count and time budgets");
    ticks.push_back({{"count_limit",limit},{"budget_ms",budget},{"observed_completed_set",retired},{"time_budget_hit",tick.apply_time_budget_hit},{"remaining",remaining.size()}});active=remaining;
  };
  finish(1,1e-12,{0},false);finish(2,1000.0,{1,2},false);
  Native::Require(p.RequestAsyncTerrainColumnLoad(w,{33,0,0},10033)==TerrainColumnRead::Pending,"real newcomer admitted after old capacity retires");
  Wait(w);auto newcomer=io.DrainLoads();Native::Require(newcomer.size()==4,"real newcomer4 worker results");Stage(w,newcomer);
  owners[33]=View(w,{33,0,0});active.push_back(33);Native::Require(owners[33]["remaining"]==0,"newcomer is actually completed while older owners remain");
  finish(2,1e-12,{3},true);
  for(int x=4;x<32;x+=2)finish(2,1000.0,{x,x+1},false);
  finish(2,1000.0,{33},false);
  Native::Require(active.empty()&&!Probe::PendingOwnerCount(w)&&!io.GetOutstandingLoadCount(),"all real ready owners and credits retired");
  for(int x=0;x<34;++x)
  {
    Native::Require(w.GetBlockWorld().GetBlock({x*16+1,-63,1})==8,"original or pre-existing resident data retained through ready32 service");
    if(x!=32)Native::Require(AllLoaded(w,{x,0,0},true),"all actual requested four-slice profiles complete");
  }
  out["budget_ticks"]=ticks;out["completed_sets_in_expected_order"]=completed;
  out["actual_completion_log_order_required"]=true;out["newcomer"]=owners[33];out["final"]=View(w,{33,0,0});
}
inline void EmptyFrames(UWorld &w,const Path &root,glm::ivec3 ground)
{
  auto &storage=Persistence(w).GetChunkStorage();
  for(int cy=-4;cy<=-1;++cy){const glm::ivec3 coord(ground.x,cy,ground.z);UChunk empty(coord);
    Native::Require(storage.SaveChunk(coord,empty,root.string(),w.GetBlockRegistry()),"actual saved empty signed frame");}
}
inline void CancelComplete(const Path &root,Json &out)
{
  Json cases=Json::array();
  for(const std::string mode:{"owned-air","edited","pre-existing"})
  {
    UWorld w(nullptr,nullptr);const auto folder=root/mode;Install::Configure(w,folder);auto &p=Persistence(w);auto &io=Probe::ActualIo(w);const glm::ivec3 ground(-5,0,3);
    EmptyFrames(w,folder,ground);
    if(mode=="pre-existing")
    {
      Native::Require(p.RequestAsyncTerrainColumnLoad(w,ground,4100)==TerrainColumnRead::Pending,"actual preload demand");Wait(w);p.TickAsyncChunkIo(w,16,1000.0);
      Native::Require(!p.IsTerrainColumnDiskLoadPending(ground)&&AllLoaded(w,ground,true),"actual completed preload supplies pre-existing AIR");
    }
    Native::Require(p.RequestAsyncTerrainColumnLoad(w,ground,4242)==TerrainColumnRead::Pending,"actual completed-cancel demand");Wait(w);
    auto returned=io.DrainLoads();Native::Require(returned.size()==4,"actual4 empty frame results");auto replay=relit_io_finalize_fixture::Replay(returned.front());auto credit=replay.readCredit;auto cancellation=replay.cancellation;
    Stage(w,returned);const auto before=View(w,ground);Native::Require(before["remaining"]==0&&before["installed_air"]==(mode=="pre-existing"?0:4)&&before["physical_reads"]==1,"actual complete owner and one escaped physical credit");
    if(mode=="edited")w.GetBlockWorld().SetBlock({-79,-63,49},8);
    p.CancelAsyncTerrainColumnLoad(w,ground);const auto cancelled=View(w,ground);
    Native::Require(cancellation->load()&&!cancelled["present"]&&cancelled["physical_reads"]==1,"actual cancel publishes old flag and retires only pending owner");
    if(mode=="owned-air")Native::Require(cancelled["install_source"]["resident_columns"]==0&&cancelled["install_source"]["resident_air"]==0,"completed cancellation retires exactly owned unchanged AIR4");
    else Native::Require(AllLoaded(w,ground,mode=="pre-existing")&&w.GetBlockWorld().GetBlock({-79,-63,49})==(mode=="edited"?8:0),"actual pre-existing or edited terrain remains authoritative");
    io.RequeueLoads(&replay,1);p.TickAsyncChunkIo(w,16,1000.0);const auto late=View(w,ground);
    Native::Require(!late["present"]&&late["physical_reads"]==1&&late["install_source"]["resident_air"]==cancelled["install_source"]["resident_air"]&&
      late["install_source"]["resident_geometry"]==cancelled["install_source"]["resident_geometry"]&&w.GetBlockWorld().GetBlock({-79,-63,49})==(mode=="edited"?8:0),"late exact old result cannot reinstall cancelled data or change edits");
    credit.reset();const auto final=View(w,ground);Native::Require(final["physical_reads"]==0,"last actual escaped read credit retires independently");
    cases.push_back({{"mode",mode},{"before_cancel",before},{"after_cancel",cancelled},{"old_cancellation_published",true},{"after_late_replay",late},{"after_last_credit",final}});
  }
  out["actual_subcases"]=cases;
}
inline void FolderSwitch(const Path &root,Json &out)
{
  UWorld w(nullptr,nullptr);const auto old_folder=root/"old",new_folder=root/"new";Install::Configure(w,old_folder);const glm::ivec3 ground(-5,0,3);
  auto &p=Persistence(w);auto &io=Probe::ActualIo(w);Install::Frames(w,ground,1);
  std::array<Path,4> old_paths;std::array<std::string,4> original;
  for(size_t n=0;n<4;++n){old_paths[n]=p.GetChunkStorage().ChunkFilePath(old_folder.string(),{-5,int(n)-4,3},ChunkDiskFormat::Binary);original[n]=relit_invalid_restore_fixture::Read(old_paths[n]);}
  Native::Require(p.RequestAsyncTerrainColumnLoad(w,ground,4242)==TerrainColumnRead::Pending,"actual old-folder demand");Wait(w);auto returned=io.DrainLoads();
  Native::Require(returned.size()==4,"actual old-folder4 results");const auto bottom=std::find_if(returned.begin(),returned.end(),[](const auto &x){return x.coord.y==-4;});Native::Require(bottom!=returned.end(),"actual old bottom geometry result");
  auto replay=relit_io_finalize_fixture::Replay(*bottom);auto credit=replay.readCredit;auto cancellation=replay.cancellation;Stage(w,returned);
  const auto before=View(w,ground);const auto source=p.ReadTerrainIoInstallSource(w);Native::Require(before["remaining"]==0&&before["installed_air"]==3,"old completed owner retains actual3 AIR and geometry");
  Native::Require(std::filesystem::create_directories(new_folder),"fresh own new-folder destination");p.SetWorldFolderPath(new_folder.string());
  Native::Require(cancellation->load()&&!p.IsTerrainIoInstallSourceCurrent(w,source)&&!p.IsTerrainColumnDiskLoadPending(ground),"actual folder switch cancels completed old owner and invalidates source");
  Native::Require(w.GetBlockWorld().GetBlock({-79,-63,49})==8,"folder metadata switch preserves authoritative old resident geometry");
  for(int cy=-4;cy<=-1;++cy)w.GetBlockWorld().GetChunkManager().RemoveChunk({ground.x,cy,ground.z});
  Install::Frames(w,ground,2);Wait(w);Native::Require(p.RequestAsyncTerrainColumnLoad(w,ground,4242)==TerrainColumnRead::Pending,"same real coordinate and demand ID admitted in new folder");
  const auto admitted=View(w,ground);Native::Require(admitted["demand"]==before["demand"]&&admitted["cancellation"]!=before["cancellation"],"new actual cancellation distinguishes identical demand ID");Wait(w);
  Probe::ActualIo(w).RequeueLoads(&replay,1);p.TickAsyncChunkIo(w,16,1000.0);const auto complete=View(w,ground);
  Native::Require(!complete["present"]&&complete["physical_reads"]==1&&AllLoaded(w,ground,true)&&
    w.GetBlockWorld().GetBlock({-79,-63,49})==0&&w.GetBlockWorld().GetBlock({-78,-63,49})==8,"new actual frames own retired residency;old late replay cannot modify them while its alias remains");
  for(size_t n=0;n<4;++n)Native::Require(relit_invalid_restore_fixture::Read(old_paths[n])==original[n],"old owned binary frames unchanged by switch and replay");
  credit.reset();const auto final=View(w,ground);Native::Require(final["physical_reads"]==0,"last old physical alias released after new completion");
  out={{"before_switch",before},{"new_admission",admitted},{"old_cancellation_published",true},{"old_source_invalidated",true},
    {"new_complete_with_old_alias",complete},{"last_release",final},{"new_bottom_local_x",2},{"old_bottom_local_x_absent",true},{"old_binary_frames_unchanged",true},
    {"old_resident_data_preserved_at_folder_switch",true},{"actual_old4_resident_sections_retired_before_new_read",true}};
}
struct MeshSnapshot{const void *vertices{},*indices{};uint64_t publication{},digest{};};
inline MeshSnapshot Mesh(UWorld &w,glm::ivec3 coord)
{
  auto &cache=w.GetMeshService().GetCache();const auto *batches=cache.DebugGetChunkBatches(coord);
  Native::Require(batches&&!batches->empty()&&!batches->front().vertices.empty(),"actual lifecycle rendered predecessor");uint64_t digest=14695981039346656037ull;
  const auto mix=[&](uint32_t bits){for(unsigned n=0;n<4;++n){digest^=(bits>>(n*8))&255u;digest*=1099511628211ull;}};
  for(const auto &batch:*batches)
  {
    mix(batch.blockId);mix(static_cast<uint32_t>(batch.vertices.size()));mix(static_cast<uint32_t>(batch.indices.size()));
    for(const auto &v:batch.vertices)for(float value:{v.px,v.py,v.pz,v.faceIndex,v.u,v.v,v.skyLight,v.blockLight,v.wetness,v.lightPreview})
    {uint32_t bits{};std::memcpy(&bits,&value,sizeof(bits));mix(bits);}for(uint32_t index:batch.indices)mix(index);
  }
  return {batches->front().vertices.data(),batches->front().indices.data(),cache.GetPublishCount(coord),digest};
}
inline bool SameMesh(const MeshSnapshot &a,const MeshSnapshot &b)
{return a.vertices==b.vertices&&a.indices==b.indices&&a.publication==b.publication&&a.digest==b.digest;}
inline Json LightState(UWorld &w,int x)
{
  auto &p=Persistence(w);size_t sections=0;const auto catalog=w.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  for(int cy=-4;cy<=-2;++cy)sections+=w.GetBlockWorld().HasCompleteLightSamplingCalculation({x,cy,0},catalog)?1:0;
  return {{"column",x},{"current_sections",sections},{"current_column_coverage",w.HasCurrentColumnLightCoverage({x,0},-64,-17)},
    {"strict_complete",p.IsColumnLightComplete({x,0})},{"pending",w.IsPendingLightBeforeMesh({x,0})},{"sticky",w.IsColumnStickyRemesh({x,0})}};
}
inline void OptionalWithdrawal(const Path &root,Json &out)
{
  Shared::Fixture f;Json physical;Native::ConfigureEnclosure(f.physical,"relit-dark",LightingMode::Full,physical);auto &w=f.physical.world;auto &p=Persistence(w);
  auto settings=w.GetProceduralSettings();settings.AsyncRelight=false;w.SetProceduralSettings(settings,false);Native::EnableFixturePersistence(f.physical,root);Shared::Drain(f);
  const std::array<glm::ivec3,6> walls{{{3,-3,0},{5,-3,0},{4,-4,0},{4,-2,0},{4,-3,-1},{4,-3,1}}};
  for(const auto &section:walls)for(int y=0;y<16;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)w.GetBlockWorld().SetBlock(section*16+glm::ivec3(x,y,z),8);
  w.GetBlockWorld().SetBlock({4*16+8,-40,8},8);
  for(int x:{0,4})
  {
    Json trace={{"before_public_relight",LightState(w,x)}};
    w.RelightTerrainColumn(x*16,0,-64,-17,false);
    trace["after_public_relight"]=LightState(w,x);
    for(int cy=-4;cy<=-2;++cy)w.GetMeshService().RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{x,cy,0});
    trace["after_actual_mesh_publication"]=LightState(w,x);
    Native::Require(w.HasCurrentColumnLightCoverage({x,0},-64,-17),"actual current calculation precedes saved-source notification");
    w.NotePendingLightBeforeMesh({x,0,0},-64,-17,"two-real-columns-current-calculation");Native::NotifyCalculatedColumn(w,{x,-3,0});
    trace["after_actual_finalized_source_notification"]=LightState(w,x);const bool complete=p.IsColumnLightComplete({x,0});
    const bool admitted=complete&&p.RequestAsyncTerrainColumnSave(w,{x,0,0});trace["save_admission"]=admitted;
    out["source_save_steps"].push_back(trace);
    Native::Require(complete&&admitted,"actual two-column complete save admission");Shared::Drain(f);
  }
  const auto predecessor_a=Mesh(w,{0,-3,0}),predecessor_b=Mesh(w,{4,-3,0});const int trusted_before=w.GetPhysicsTelemetry().DiskLightTrustedN;
  Native::Require(p.IsColumnLightComplete({0,0})&&p.IsColumnLightComplete({4,0}),"both actual saved metadata and Full coverage complete");
  for(int x:{0,4}){for(int cy=-4;cy<=-2;++cy)w.GetBlockWorld().GetChunkManager().RemoveChunk({x,cy,0});w.ClearColumnEmergeState({x,0});
    w.GetStreamingService()->GetStreamer()->InvalidateTerrainSliceEvidence({x,0,0});
    Native::Require(!w.IsTerrainColumnCompleteFast({x,0,0}),"missing terrain before optional reload");
    Native::Require(p.RequestAsyncTerrainColumnLoad(w,{x,0,0},4242+x)==TerrainColumnRead::Pending,"actual two-column saved load admitted");}
  Wait(w);auto &io=Probe::ActualIo(w);auto returned=io.DrainLoads();Native::Require(returned.size()==6&&
    std::count_if(returned.begin(),returned.end(),[](const auto &r){return r.columnLight&&r.columnLight->size()==3;})==2,"actual6 returned slices with two saved3 receipt owners");
  io.RequeueLoads(std::move(returned));returned.clear();p.TickAsyncChunkIo(w,16,1000.0);
  Native::Require(w.IsTerrainColumnCompleteFast({0,0,0})&&w.IsTerrainColumnCompleteFast({4,0,0}),
    "installed terrain visible before optional restore round completes");
  const auto first_a=View(w,{0,0,0}),first_b=View(w,{4,0,0});out["after_first_restore_pass"]={{"A",first_a},{"B",first_b}};
  Native::Require(first_a["remaining"]==0&&first_b["remaining"]==0&&first_a["restore_visits"]==1&&first_b["restore_visits"]==4&&
    first_b["restore_tickets"]==4&&w.GetPhysicsTelemetry().DiskLightTrustedN==trusted_before,"single real restore pass retains actual round counts1 and4");
  p.CancelAsyncTerrainColumnLoad(w,{0,0,0});const auto withdrawn=View(w,{4,0,0});out["after_actual_A_cancel"]=withdrawn;
  Native::Require(SameOwner(first_b,withdrawn)&&withdrawn["restore_visits"]==4&&withdrawn["restore_tickets"]==3&&withdrawn["plans"]==1,
    "actual cancellation withdraws other column ticket without editing retained owner count");
  p.TickAsyncChunkIo(w,16,1000.0);const auto bounded=View(w,{4,0,0});out["after_B_restore2"]=bounded;
  Native::Require(SameOwner(first_b,bounded)&&bounded["restore_visits"]==1&&bounded["restore_tickets"]==1&&
    !w.HasCurrentColumnLightCoverage({4,0},-64,-17)&&!p.IsColumnLightComplete({4,0})&&w.GetPhysicsTelemetry().DiskLightTrustedN==trusted_before,
    "shrunk actual optional queue clamps round4 to1 after two visits,never grants early readiness");
  Native::Require(SameMesh(predecessor_a,Mesh(w,{0,-3,0}))&&SameMesh(predecessor_b,Mesh(w,{4,-3,0})),"both actual immutable predecessors retained through cancellation and partial restore");
  p.TickAsyncChunkIo(w,16,1000.0);const auto complete=View(w,{4,0,0});out["after_B_restore1_and_finalize"]=complete;
  Native::Require(!complete["present"]&&complete["restore_tickets"]==0&&complete["plans"]==0&&complete["physical_reads"]==0&&
    w.HasCurrentColumnLightCoverage({4,0},-64,-17)&&p.IsColumnLightComplete({4,0})&&w.GetPhysicsTelemetry().DiskLightTrustedN==trusted_before+1,
    "actual last restore permits Full trust and retires completed owner without empty-queue hold");
  const auto publication_state=[&]{
    Json slices=Json::array();auto &cache=w.GetMeshService().GetCache();
    for(int cy=-4;cy<=-2;++cy)
    {
      const glm::ivec3 coord(4,cy,0);const auto revisions=cache.GetMeshPublishRevs(coord);
      auto &mesh=w.GetMeshService();const auto *demand=w.GetRenderDemandStore().Find(coord);
      Json slice={{"coord",{4,cy,0}},{"current",w.HasCurrentChunkSlicePublication(coord)},
        {"publication",cache.GetPublishCount(coord)},{"published_geom",revisions.geom_rev},{"published_light",revisions.light_rev},
        {"actual_light",w.GetBlockWorld().GetChunkManager().GetChunk(coord)->GetLightFieldRevision()},
        {"registry_geom_revision",mesh.GetChunkMeshRevision(coord)},{"mesh_satisfies_ready",mesh.HasMeshSatisfyingColumnReady(coord)},
        {"dirty",mesh.IsChunkMeshDirty(coord)},{"provisional",cache.HasProvisionalLightPreview(coord)},
        {"remesh_after_apply",mesh.IsRemeshAfterApplyPending(coord)},{"mesh_inflight",mesh.HasInflightMeshBuild(coord)},
        {"gpu_apply",mesh.IsPendingGpuApply(coord)},{"gpu_extract",mesh.IsGpuExtractInFlight(coord)},
        {"capture_pending",cache.HasPendingCaptureWork(coord)},
        {"current_light_settlement",w.HasCurrentChunkSliceLightSettlement(coord)},
        {"published_inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},{"demand_present",demand!=nullptr}};
      if(demand)slice["demand"]={{"desired_geom",demand->desired_geom_rev},{"published_geom",demand->published_geom_rev},
        {"desired_light",demand->desired_light_rev},{"published_light",demand->published_light_rev},
        {"desired_coverage",demand->desired_coverage_gen},{"published_coverage",demand->published_coverage_gen}};
      slices.push_back(std::move(slice));
    }
    const auto *record=w.GetColumnRecords().Find({4,0});
    return Json{{"slices",slices},{"light",LightState(w,4)},{"record_present",record!=nullptr},
      {"legal_dark_settled",record&&record->legal_dark_settled},{"cancelled_A_predecessor_unchanged",SameMesh(predecessor_a,Mesh(w,{0,-3,0}))}};
  };
  out["consumer_before_current_field_notification"]=publication_state();
  Native::NotifyCalculatedColumn(w,{4,-3,0});out["consumer_after_current_field_notification"]=publication_state();
  for(int cy=-4;cy<=-2;++cy)w.GetMeshService().RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{4,cy,0});
  out["consumer_after_actual_mesh_publication"]=publication_state();
  const int retired=w.ClearPendingLightAfterMeshCommitted(8);bool current=true;
  for(int cy=-4;cy<=-2;++cy)current&=w.HasCurrentChunkSlicePublication({4,cy,0});
  const bool sticky_retired=!w.IsColumnStickyRemesh({4,0});
  const bool published_again=w.GetMeshService().GetCache().GetPublishCount({4,-3,0})>predecessor_b.publication;
  const bool predecessor_a_preserved=SameMesh(predecessor_a,Mesh(w,{0,-3,0}));
  const bool data_a=w.GetBlockWorld().GetBlock({8,-40,8})==8,data_b=w.GetBlockWorld().GetBlock({72,-40,8})==8;
  const bool consumed=current&&sticky_retired&&published_again&&predecessor_a_preserved&&data_a&&data_b;
  out["consumer"]={{"complete",consumed},{"all3_current_publications",current},{"sticky_retired",sticky_retired},
    {"B_published_again",published_again},{"A_predecessor_preserved",predecessor_a_preserved},{"A_data_preserved",data_a},{"B_data_preserved",data_b},
    {"maintenance_retired",retired},{"both_predecessors_retained_until_publication",true},
    {"cancelled_column_geometry_and_predecessor_preserved",predecessor_a_preserved&&data_a},
    {"trusted_delta",w.GetPhysicsTelemetry().DiskLightTrustedN-trusted_before},{"after_actual_maintenance",publication_state()}};
  Native::Require(consumed,
    "actual remaining-column current3 publication and real maintenance retirement preserve cancelled geometry/predecessor");
}
inline Json Run(const std::string &kind,const Path &report)
{
  Json out={{"schema","b03-c04-real-io-lifecycle.v1"},{"status","FAIL"},{"case",kind},{"details",Json::object()},
    {"C04_complete",false},{"C06_complete",false},{"B03_complete",false}};const auto start=std::chrono::steady_clock::now();
  try
  {
    Native::Deadline deadline;const Path root(report.string()+".data");auto &details=out["details"];
    if(kind=="ready32-fairness")Ready32(root,details);
    else if(kind=="cancel-complete")CancelComplete(root,details);
    else if(kind=="folder-switch-complete")FolderSwitch(root,details);
    else if(kind=="optional-withdrawal")OptionalWithdrawal(root,details);
    else Native::Require(false,"finite registered lifecycle selector");
    out["elapsed_ms"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    Native::Require(double(out["elapsed_ms"])<10000,"original lifecycle physical completion deadline");
    out["status"]="PASS_REAL_LIFECYCLE_REQUIRES_LOG_JOIN_DEPENDENCIES_AND_C04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
