#pragma once
#include "Test/RelitInvalidRestoreFixture.h"
#include "Test/TerrainIoInstallSourceFixture.h"

namespace cutum::relit_io_finalize_fixture
{
using Shared=RelitTrustedStickyCases;using Native=ColumnRecordNativeWriterProbe;
using Probe=TerrainReadAdmissionSourceProbe;using Install=TerrainIoInstallSourceProbe;
using Json=nlohmann::json;using Path=std::filesystem::path;
struct Fixture
{
  Shared::Fixture physical;glm::ivec3 ground{0};std::string kind;Json setup;
  UWorld &World(){return physical.physical.world;}
  UWorldPersistence &Persistence(){return Native::Persistence(World());}
};
struct Watch
{
  std::array<size_t,4096> sizes{};size_t attempts{};static inline Watch *Active{};
  static void Observe(size_t bytes) noexcept
  {if(auto *w=Active){if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;}}
  struct Scope{explicit Scope(Watch &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){Active=nullptr;observation::BeforeAttempt=nullptr;}};
};
struct Parked
{
  UAsyncChunkIO &io;Probe::Gate gate;
  explicit Parked(UAsyncChunkIO &actual):io(actual)
  {
    try{Probe::Park(io,gate);}
    catch(...){gate.release.store(true);io.WaitIdleFor(std::chrono::seconds(5));io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5));throw;}
  }
  void Release()
  {
    gate.release.store(true);Native::Require(io.WaitIdleFor(std::chrono::seconds(5))&&
      io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5)),"actual parked IO and metadata workers retire");
  }
  ~Parked(){gate.release.store(true);io.WaitIdleFor(std::chrono::seconds(5));io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5));}
};
inline AsyncChunkLoadResult Replay(const AsyncChunkLoadResult &source)
{
  // Exact replay of an actual escaped result, not a new token, credit, decode
  // or asserted success. Copy the real decoded buffer through its own copy API.
  AsyncChunkLoadResult copy;copy.readCredit=source.readCredit;copy.coord=source.coord;copy.demandId=source.demandId;
  copy.token=source.token;copy.cancellation=source.cancellation;copy.payload=source.payload;
  if(source.decodedBuffer)copy.decodedBuffer=std::make_unique<UChunkBuffer>(*source.decodedBuffer);
  copy.columnLight=source.columnLight;copy.format=source.format;copy.success=source.success;
  copy.injectedInvalidFrame=source.injectedInvalidFrame;copy.submittedAt=source.submittedAt;
  copy.workerStartedAt=source.workerStartedAt;copy.workerFinishedAt=source.workerFinishedAt;
  copy.formatDetectMs=source.formatDetectMs;copy.fileOpenMs=source.fileOpenMs;copy.fileReadMs=source.fileReadMs;copy.deserializeMs=source.deserializeMs;
  Native::Require(copy.readCredit==source.readCredit&&copy.cancellation==source.cancellation&&copy.demandId==source.demandId&&
    copy.token.sequence==source.token.sequence&&copy.token.coord==source.token.coord,
    "replay retains exact actual credit cancellation demand and token");
  return copy;
}
inline Json Pending(Fixture &f)
{
  auto &w=f.World();auto &p=f.Persistence();const bool present=p.IsTerrainColumnDiskLoadPending(f.ground);
  Json x={{"present",present},{"plans",Probe::PendingOwnerCount(w)},{"restore_tickets",Probe::PendingRestoreCount(w)},
    {"physical_reads",Probe::ActualIo(w).GetOutstandingLoadCount()}};
  if(present)
  {
    const auto &s=Probe::PendingOwner(w,f.ground);
    x["node"]=reinterpret_cast<uintptr_t>(&s);x["demand"]=s.demand_id;x["remaining"]=s.remaining_results;
    x["restore_visits"]=s.restore_visits_remaining;x["consumed_slices"]=s.consumed_slices.size();
    x["installed_air"]=s.installed_terrain.GetAirInstallCount();x["cancellation"]=reinterpret_cast<uintptr_t>(s.cancellation.get());
    x["cancelled"]=s.cancellation&&s.cancellation->load();x["token"]=s.token.sequence;
    x["retry_generation"]=s.retry_generation;x["actual_read_failed"]=s.had_disk_read_failure;
  }
  return x;
}
inline void Stage(Fixture &f,std::vector<AsyncChunkLoadResult> &results)
{
  auto &w=f.World();auto &p=f.Persistence();auto &io=Probe::ActualIo(w);const bool trusted=f.kind=="trusted";
  std::stable_sort(results.begin(),results.end(),[&](const auto &a,const auto &b){
    const auto valid=[](const auto &r){return r.success&&r.decodedBuffer&&r.decodedBuffer->HasDecodedTerrainFrame(r.coord);};
    return f.kind=="retry"?valid(a)>valid(b):bool(a.columnLight)<bool(b.columnLight);});
  AsyncChunkLoadResult replay;
  if(trusted)
  {
    Native::Require(std::count_if(results.begin(),results.end(),[](const auto &x){return x.columnLight&&x.columnLight->size()==3;})==1,
      "exactly one actual worker result carries the saved3 receipts");replay=Replay(results.back());
  }
  Json steps=Json::array();
  for(auto &result:results)
  {
    io.RequeueLoads(&result,1);const auto metrics=p.TickAsyncChunkIo(w,1,1e-12);
    Native::Require(metrics.applied_slices_n==1&&metrics.apply_time_budget_hit&&p.IsTerrainColumnDiskLoadPending(f.ground),
      "actual one-slice time budget retains completed owner before finalization");steps.push_back(Pending(f));
  }
  results.clear();f.setup["actual_slice_budget_steps"]=steps;
  const auto complete=Pending(f);Native::Require(complete["remaining"]==0&&complete["consumed_slices"]==(f.kind=="retry"?4:3),"all real results consumed under original budgets");
  if(trusted)
  {
    Native::Require(complete["restore_tickets"]==1&&complete["restore_visits"]==1&&
      !w.HasCurrentColumnLightCoverage({0,0},-64,-17),"single existing restore pass leaves the actual third receipt pending");
    io.RequeueLoads(&replay,1);const auto metrics=p.TickAsyncChunkIo(w,1,1e-12);const auto after=Pending(f);
    Native::Require(metrics.applied_slices_n==1&&metrics.apply_time_budget_hit&&after["present"]&&
      after["node"]==complete["node"]&&after["demand"]==complete["demand"]&&after["remaining"]==0&&
      after["consumed_slices"]==complete["consumed_slices"]&&after["installed_air"]==complete["installed_air"]&&
      after["restore_tickets"]==0&&after["restore_visits"]==0&&w.HasCurrentColumnLightCoverage({0,0},-64,-17),
      "actual complete-result replay preserves sole owner and permits only the next bounded restore pass");
    f.setup["actual_duplicate_complete_step"]=after;f.setup["L1_restore_budget_observed"]=true;f.setup["L3_complete_duplicate_observed"]=true;
  }
  Native::Require(io.GetOutstandingLoadCount()==0&&io.CompletedLoadsEmpty(),"all actual result credits retired before finalization operation");
}
inline void Configure(Fixture &f,const std::string &kind,const Path &report)
{
  Native::Require(kind=="trusted"||kind=="recovery"||kind=="retry","finite registered finalization case");
  f.kind=kind;const Path root(report.string()+".data");auto &w=f.World();auto &p=f.Persistence();
  if(kind=="retry")
  {
    f.ground={-5,0,3};Install::Configure(w,root);Install::Frames(w,f.ground);
    UChunkStorageService paths;const auto frame=paths.ChunkFilePath(root.string(),{-5,-4,3},ChunkDiskFormat::Binary);
    const auto bytes=relit_invalid_restore_fixture::Read(frame);relit_invalid_restore_fixture::Write(frame,"X");
    Native::Require(p.RequestAsyncTerrainColumnLoad(w,f.ground,4242)==TerrainColumnRead::Pending,"actual corrupt-frame demand admitted");Install::Wait(w);
    auto results=Probe::ActualIo(w).DrainLoads();Json returned=Json::array();size_t valid=0;
    for(const auto &x:results)
    {
      const bool decoded=x.success&&x.decodedBuffer&&x.decodedBuffer->HasDecodedTerrainFrame(x.coord);valid+=decoded?1:0;
      returned.push_back({{"coord",{x.coord.x,x.coord.y,x.coord.z}},{"read_success",x.success},{"validated_frame",decoded}});
    }
    f.setup["actual_worker_returns"]=returned;
    Native::Require(results.size()==4&&valid==3,"actual3 validated AIR results and one real invalid decoded frame");
    relit_invalid_restore_fixture::Write(frame,bytes);f.setup["actual_failed_frame_repaired_before_finalizer"]=true;Stage(f,results);
    Native::Require(Probe::PendingOwner(w,f.ground).installed_terrain.GetAirInstallCount()==3,"sole completed owner retains actual3 AIR install receipts");
  }
  else
  {
    relit_invalid_restore_fixture::Save(f.physical,root,false,f.setup["actual_source_save"]);
    if(kind=="recovery")Native::Require(std::filesystem::remove(UChunkStorageService::ColumnLightFilePath(root.string(),{0,0,0})),"remove only actual owned optional cache");
    auto &manager=w.GetBlockWorld().GetChunkManager();
    for(int cy=-4;cy<=-2;++cy)manager.RemoveChunk({0,cy,0});w.ClearColumnEmergeState({0,0});
    Native::Require(p.RequestAsyncTerrainColumnLoad(w,f.ground,4242)==TerrainColumnRead::Pending,"actual saved Full column load admitted");Install::Wait(w);
    auto results=Probe::ActualIo(w).DrainLoads();Native::Require(results.size()==3&&std::all_of(results.begin(),results.end(),[](const auto &x){return x.success;}),"actual3 saved binary slice results");Stage(f,results);
    const auto state=Shared::State(f.physical);Native::Require(state["data_preserved"]&&state["predecessor_preserved"]&&
      bool(state["current_column_light"])==(kind=="trusted")&&bool(state["disk_light_complete"])==(kind=="trusted")&&!bool(state["sticky"]),
      "actual ready owner has correct current trust input before finalization");f.setup["before_finalization"]=state;
  }
  f.setup["completed_pending_owner"]=Pending(f);Native::Require(f.setup["completed_pending_owner"]["remaining"]==0,"completed actual owner retained before operation");
}
inline void Consume(Fixture &f,Json &out)
{
  auto &w=f.World();auto &p=f.Persistence();
  if(f.kind=="retry")
  {
    for(int n=0;n<16&&p.IsTerrainColumnDiskLoadPending(f.ground);++n)
    {Native::Require(Probe::ActualIo(w).WaitIdleFor(std::chrono::seconds(5)),"actual repaired retry workers finish");p.TickAsyncChunkIo(w,16,1000.0);}
    const auto &manager=w.GetBlockWorld().GetChunkManager();bool all=true;
    for(int cy=-4;cy<=-1;++cy)all&=manager.HasDecodedTerrainSlice({f.ground.x,cy,f.ground.z});
    Native::Require(!p.IsTerrainColumnDiskLoadPending(f.ground)&&all&&w.GetBlockWorld().GetBlock({-79,-63,49})==8,
      "actual repaired retry consumes all4 valid slices without losing AIR installs");
    out["consumer"]={{"complete",true},{"all4_actual_decoded_slices",all},{"actual_bottom_geometry",true},{"after",Pending(f)}};
  }
  else
  {
    if(f.kind=="recovery")
    {
      Native::Require(p.IsTerrainColumnRelightQueued({0,0})&&!p.IsColumnLightComplete({0,0})&&!w.IsColumnStickyRemesh({0,0}),
        "actual untrusted finalization hands off to real FIFO,never false sticky trust");
      UFrameDeadline::Get().BeginFrame(50);p.DrainTerrainColumnRelights(w,1);
    }
    Native::Require(w.HasCurrentColumnLightCoverage({0,0},-64,-17),"actual trusted restore or ordinary recovery current coverage");
    f.physical.physical.current_light=w.GetBlockWorld().GetChunkManager().GetChunk(f.physical.physical.coord)->GetLightFieldRevision();
    out["consumer"]=Shared::Consume(f.physical);Native::Require(out["consumer"]["complete"],"actual finalization current3 publication and real maintenance retirement");
  }
}
inline Json Run(const std::string &kind,int prefix,const Path &report)
{
  Json out={{"schema","b03-c04-real-finalization-prefix.v1"},{"status","FAIL"},{"case",kind},{"prefix",prefix},
    {"C04_complete",false},{"C06_complete",false},{"B03_complete",false}};
  const auto started=std::chrono::steady_clock::now();
  try
  {
    Native::Require(prefix>=-1,"finite nonnegative observed cutoff or positive selector");Native::Deadline deadline;Fixture f;
    try{Configure(f,kind,report);}catch(...){out["setup"]=f.setup;throw;}
    out["setup"]=f.setup;const auto before=Pending(f);out["before_operation"]=before;
    auto &w=f.World();auto &p=f.Persistence();Parked parked(Probe::ActualIo(w));Watch watch;size_t attempts{},refusals{};bool propagated=false;
    AsyncChunkIoTickMetrics metrics;
    if(prefix<0){Watch::Scope observed(watch);metrics=p.TickAsyncChunkIo(w,16,1000.0);attempts=watch.attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{metrics=p.TickAsyncChunkIo(w,16,1000.0);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["after_operation"]=Pending(f);out["selected_loads"]=metrics.selected_loads_n;out["processed_loads"]=metrics.processed_loads_n;
    if(prefix<0)
    {
      Native::Require(attempts<watch.sizes.size(),"complete first positive finalization request membership fits observer capacity");
      Json sizes=Json::array();for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
      Native::Require(!metrics.selected_loads_n&&!metrics.processed_loads_n,"positive operation finalizes retained owner without result reread");
    }
    else Native::Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"actual observed finalization refusal reached");
    const auto &after=out["after_operation"];
    if(after["present"])
      Native::Require(after["node"]==before["node"]&&after["installed_air"]==before["installed_air"]&&
        (kind=="retry"||after["demand"]==before["demand"]),"refused finalizer retains exact sole pending node and installed terrain");
    if(kind=="retry")Native::Require(after["present"]&&after["installed_air"]==3,"actual retry preserves sole owner for all3 AIR receipts while workers parked");
    else
    {
      const auto state=Shared::State(f.physical);out["after_operation_state"]=state;
      Native::Require(state["data_preserved"]&&state["predecessor_preserved"]&&
        (bool(after["present"])||bool(state["executable_owner"])||p.IsTerrainColumnRelightQueued({0,0})),
        "actual refused finalizer retains data predecessor and pending or durable executable successor");
    }
    p.TickAsyncChunkIo(w,16,1000.0);out["after_identical_tick_retry"]=Pending(f);
    if(kind=="retry")Native::Require(out["after_identical_tick_retry"]["installed_air"]==3,"identical Tick retry keeps actual AIR install receipts");
    else Native::Require(!p.IsTerrainColumnDiskLoadPending(f.ground),"identical Tick retry completes original pending finalizer");
    parked.Release();Consume(f,out);out["final_owners"]=Pending(f);
    out["elapsed_ms"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    Native::Require(double(out["elapsed_ms"])<10000,"original physical finalization completion deadline");
    out["status"]="PASS_REAL_FINALIZATION_CASE_REQUIRES_ALL_PREFIXES_LIFECYCLE_AND_C04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
