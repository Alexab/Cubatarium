#pragma once
#include "Test/Native/RelitGpuQueueReadiness.h"

namespace cutum
{
// Real setup/operation/consumer shared by the allocation-prefix executable and
// the canonical application. No allocation observer or refused clock lives here.
struct RelitGpuRepairCases
{
  using Native=ColumnRecordNativeWriterProbe;using Ready=RelitGpuQueueReadiness;
  using Json=nlohmann::json;using Clock=std::chrono::steady_clock;
  struct Fixture
  {
    Ready::Fixture scene;std::string kind,path;bool full{};
    Clock::time_point deadline=Clock::now()+std::chrono::seconds(8);
    Json setup,before;ColumnRecordBirthSource birth;
    int last_invocations{},last_consume{};double last_exec_ms{};
  };
  static bool IsRepair(const Fixture &f){return f.kind.rfind("open-sky",0)==0;}
  static void Tick(Fixture &f,int drain,int schedule,bool skip_gpu)
  {
    Native::Require(Clock::now()<f.deadline,"G05 original physical deadline");
    auto &w=f.scene.physical.world;UFrameDeadline::Get().BeginFrame(50);
    w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),drain,schedule,false,0,0.0,skip_gpu);
  }
  static void Operation(Fixture &f)
  {
    const auto &stats=f.scene.physical.world.GetPhysicsTelemetry();f.last_invocations=stats.MarkRelitInvokedN;
    f.last_consume=stats.MarkRelitPathPrimaryConsumeN;f.last_exec_ms=stats.MarkRelitExecMs;
    UFrameDeadline::Get().BeginFrame(50);
    Native::NotifyEnclosure(f.scene.physical,f.path=="consume",f.path=="consume",true);
  }
  static bool CompleteWorker(Fixture &f)
  {
    auto &p=f.scene.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    size_t ticks=0;
    while(!cache.GetMeshCompletedSize()&&Clock::now()<f.deadline&&ticks<2048)
    {
      Tick(f,0,cache.HasInflightMeshBuild(p.coord)?0:1,true);++ticks;
      if(!f.full&&!cache.HasInflightMeshBuild(p.coord)&&!mesh.IsChunkMeshDirty(p.coord)&&w.HasCurrentChunkSlicePublication(p.coord))break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    f.setup["last_worker_ticks"]=ticks;
    return cache.GetMeshCompletedSize()>0;
  }
  static void ConsumeToCurrent(Fixture &f,uint32_t prior_publication)
  {
    auto &p=f.scene.physical;auto &w=p.world;auto &cache=w.GetMeshService().GetCache();size_t ticks=0;int kicks=0;
    while(Clock::now()<f.deadline&&ticks<2048&&
      (!w.HasCurrentChunkSlicePublication(p.coord)||(f.full&&cache.GetPublishCount(p.coord)<=prior_publication)))
    {
      Tick(f,4,4,false);kicks+=w.GetMeshService().GetLastGpuKickN();++ticks;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    f.setup["last_consume_ticks"]=ticks;f.setup["last_consume_kicks"]=kicks;
    Native::Require(w.HasCurrentChunkSlicePublication(p.coord)&&(!f.full||cache.GetPublishCount(p.coord)>prior_publication),
      "G05 actual current consumer within original deadline");
  }
  static void Configure(Fixture &f,const std::string &kind,const std::string &path,LightingMode mode)
  {
    Native::Require(kind=="queued"||kind=="stall-first"||kind=="stall-limit"||kind=="stall-kick"||
      kind=="open-sky"||kind=="open-sky-repeat"||kind=="open-sky-live"||kind=="open-sky-sla","G05 finite actual state");
    Native::Require(path=="standard"||path=="consume","G05 finite actual notification path");
    f.kind=kind;f.path=path;f.full=mode==LightingMode::Full;auto &p=f.scene.physical;auto &w=p.world;
    Native::ConfigureEnclosure(p,"relit-dark",mode,f.setup["physical"]);
    auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();auto settings=cache.GetRenderSettings();
    settings.AsyncMeshing=true;settings.GpuPackedMeshing=true;w.SetRenderSettings(settings);
    const auto &caps=GetActiveRenderBackendCaps();
    Native::Require(URenderBackendFactory::BindOnce(f.scene.backends,caps)&&f.scene.backends.Mesher,"G05 actual backend factory");
    mesh.SetMesherBackend(f.scene.backends.Mesher.get());cache.SetRenderDistanceChunks(4);cache.SetMeshRebuildFocus(p.coord,4);
    const auto *glsl=glGetString(GL_SHADING_LANGUAGE_VERSION);
    f.setup["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted},
      {"glsl",glsl?reinterpret_cast<const char *>(glsl):""},{"force_cpu",caps.ForceCpuBackends},
      {"compute",caps.HasCompute},{"ssbo",caps.HasSsbo},{"backend",f.scene.backends.Mesher->BackendName()}};
    mesh.MarkDirtyPriority(p.coord,MeshRevisionBumpReason::PriorityRelitInstallRepair);
    const bool completed=CompleteWorker(f);f.setup["worker_completed"]=Ready::State(f.scene);
    Native::Require(completed||(!f.full&&w.HasCurrentChunkSlicePublication(p.coord)&&!mesh.IsChunkMeshDirty(p.coord)),
      "G05 real worker or Flat current no-work counterpart");
    const bool stall=kind.rfind("stall-",0)==0;
    if(stall&&completed)
    {
      Tick(f,0,1,true);f.setup["before_requeue"]=Ready::State(f.scene);
      cache.RequeueDirtyPriority(p.coord,MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    f.setup["before_apply"]=Ready::State(f.scene);
    if(completed)mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),1);
    f.setup["initial_queue"]=Ready::State(f.scene);
    if(f.full)Native::Require(f.setup["initial_queue"]["queued"].get<bool>()&&f.setup["initial_queue"]["pipeline_ready"].get<bool>(),
      "G05 real ready GPU queue prerequisite");
    else Native::Require(!completed&&!mesh.IsPendingGpuApply(p.coord)&&w.HasCurrentChunkSlicePublication(p.coord),
      "G05 honest Flat noncreating queue counterpart");
    if(kind=="stall-limit"||kind=="stall-kick")
      for(int n=0;n<(kind=="stall-limit"?7:8);++n)Operation(f);
    if(IsRepair(f))
    {
      ConsumeToCurrent(f,p.publication);Operation(f);f.setup["current_before_enter"]=Ready::OpenSkyState(f.scene);
      Native::Require(f.setup["current_before_enter"]["current"].get<bool>(),"G05 real current predecessor before enter");
      w.BeginEnterLitGate();f.setup["after_enter"]=Ready::OpenSkyState(f.scene);
      if(kind!="open-sky")Operation(f);
      if(f.full&&kind!="open-sky")Native::Require(mesh.IsChunkMeshDirty(p.coord),"G05 actual first OpenSky admission prerequisite");
      if(kind=="open-sky-live"&&f.full)
      {
        Native::Require(CompleteWorker(f),"G05 real repair worker completed");
        mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),1);
        Native::Require(mesh.IsPendingGpuQueued(p.coord)&&!cache.HasCpuMeshBuildInFlight(p.coord),"G05 real repair GPU owner prerequisite");
      }
      if(kind=="open-sky-sla")
      {
        Tick(f,0,0,true);f.setup["before_wait"]=Ready::OpenSkyState(f.scene);
        Native::Require(!mesh.HasInflightMeshBuild(p.coord)&&!mesh.IsPendingGpuApply(p.coord)&&!cache.HasCpuMeshBuildInFlight(p.coord),
          "G05 Dirty-only SLA has no live pipeline");
        const auto start=Clock::now();std::this_thread::sleep_for(std::chrono::milliseconds(3100));
        f.setup["real_wait_ms"]=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
      }
    }
    f.before=Ready::OpenSkyState(f.scene);f.birth=w.GetColumnRecords().ReadBirthSource();
    Native::Require(!cache.HasCpuMeshBuildInFlight(p.coord)&&cache.GetMeshCompletedSize()==0,
      "G05 measured operation has no active or completed CPU worker");
  }
  static Json Inspect(Fixture &f)
  {
    auto &p=f.scene.physical;auto &w=p.world;auto &mesh=w.GetMeshService();Json out=Ready::OpenSkyState(f.scene);
    const bool prior=out["publication"]==f.before["publication"]&&
      (f.before["gpu_resident"].get<bool>()?(out["gpu_resident"].get<bool>()&&out["gpu_token"]==f.before["gpu_token"]):
       out["predecessor_preserved"].get<bool>());
    const bool owner=(!f.before["dirty"].get<bool>()||out["dirty"].get<bool>())&&
      (!f.before["queued"].get<bool>()||out["queued"].get<bool>());
    const auto source=w.GetColumnRecords().ReadBirthSource();
    const auto &stats=w.GetPhysicsTelemetry();
    const bool entered=stats.MarkRelitExecMs>f.last_exec_ms;
    const int consume_entries=stats.MarkRelitPathPrimaryConsumeN-f.last_consume;
    const bool path_observed=stats.MarkRelitInvokedN==f.last_invocations+1&&entered&&consume_entries==int(f.path=="consume");
    const bool source_ok=source.Known()&&source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&
      w.GetColumnRecords().IsProducerSourceCurrent(source);
    bool disposition=false;
    if(!f.full)disposition=out["current"].get<bool>()&&!out["fully_dark"].get<bool>()&&!out["dirty"].get<bool>()&&
      !out["pending_gpu"].get<bool>()&&out["progress"]==0&&out["stall"]==0&&out["demand"]["open_sky_event"]==0;
    else if(!IsRepair(f))
    {
      disposition=out["queued"].get<bool>()&&out["inflight"].get<bool>()&&out["progress"]==0;
      if(f.kind=="queued")disposition=disposition&&!out["dirty"].get<bool>()&&out["stall"]==0;
      else if(f.kind=="stall-kick")disposition=disposition&&out["dirty"].get<bool>()&&out["stall"]==8&&
        out["prefer_kick_calls"].get<int>()>f.before["prefer_kick_calls"].get<int>();
      else disposition=disposition&&out["dirty"].get<bool>()&&out["stall"].get<unsigned>()>=unsigned(f.kind=="stall-limit"?8:1);
    }
    else if(f.kind=="open-sky"||f.kind=="open-sky-sla")
      disposition=out["dirty"].get<bool>()&&out["progress"].get<unsigned>()>f.before["progress"].get<unsigned>()&&
        out["visual_attempt"].get<uint64_t>()>f.before["visual_attempt"].get<uint64_t>()&&out["demand"]["open_sky_pending"].get<bool>();
    else disposition=out["progress"]==f.before["progress"]&&out["visual_attempt"]==f.before["visual_attempt"]&&
      out["visual_deadline"]==f.before["visual_deadline"]&&out["source_geom"]==f.before["source_geom"]&&
      (f.kind=="open-sky-live"?(out["queued"].get<bool>()&&out["inflight"].get<bool>()):out["dirty"].get<bool>());
    out["predecessor_preserved"]=prior;out["accepted_owner_preserved"]=owner;out["source_current"]=source_ok;
    out["entered_execute"]=entered;out["consume_path_entries"]=consume_entries;out["actual_path_observed"]=path_observed;
    out["data_and_field_preserved"]=out["data_preserved"].get<bool>()&&out["meshed_light"]==f.before["meshed_light"];
    out["complete"]=prior&&owner&&source_ok&&path_observed&&out["data_and_field_preserved"].get<bool>()&&disposition;
    return out;
  }
  static void RequirePositive(Fixture &f,const Json &out)
  {
    Native::Require(out["complete"].get<bool>(),"G05 actual positive operation disposition");
    if(f.full&&!IsRepair(f))
    {
      const unsigned expected=f.kind=="queued"?0:(f.kind=="stall-first"?1:8);
      Native::Require(out["stall"]==expected,"G05 exact original stall position");
      Native::Require(out["prefer_kick_calls"].get<int>()==f.before["prefer_kick_calls"].get<int>()+int(f.kind=="stall-kick"),
        "G05 only ninth notification PreferKicks");
    }
  }
  static Json Consume(Fixture &f)
  {
    ConsumeToCurrent(f,f.before["publication"].get<uint32_t>());Json out=Ready::OpenSkyState(f.scene);
    bool complete=out["current"].get<bool>()&&out["data_preserved"].get<bool>()&&!out["dirty"].get<bool>()&&
      !out["inflight"].get<bool>()&&!out["pending_gpu"].get<bool>();
    if(f.full)complete=complete&&out["gpu_resident"].get<bool>()&&out["gpu_live_draw"].get<bool>()&&
      out["gpu_token"].get<uint64_t>()!=0&&out["publication"].get<uint32_t>()>f.before["publication"].get<uint32_t>();
    if(f.full&&IsRepair(f))complete=complete&&out["demand"]["open_sky_published"].get<bool>()&&!out["demand"]["open_sky_pending"].get<bool>();
    out["complete"]=complete;return out;
  }
};
}
