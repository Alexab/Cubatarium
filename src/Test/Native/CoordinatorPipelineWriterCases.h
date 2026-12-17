#pragma once
#include "Test/Native/CoordinatorPhysicalWriterCases.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/GlIncludes.h"
#include <thread>

namespace cutum
{
struct CoordinatorPipelineWriterProbe
{
  using Native=ColumnRecordNativeWriterProbe;
  using Callbacks=CoordinatorPhysicalWriterProbe;
  using Json=Native::Json;
  using Clock=std::chrono::steady_clock;
  struct Fixture
  {
    URenderBackendBundle backends; // Outlives the world's borrowed mesher.
    Native::Fixture physical;
    int selected{};
    Clock::time_point started=Clock::now();
    Json gl,prepared;
    const ColumnRecord *accepted_record{};
    ColumnRecordBirthSource before_birth;
    unsigned before_progress{};
    ColumnVisualState before_visual=ColumnRecord{}.visual;
    int operation_kicks{},operation_finishes{};
    bool worker_idle_confirmed{};
  };
  static bool Implemented(int n){return n==36||n==37;}
  static bool Full(const Fixture &f){return f.selected==36;}
  static double Seconds(const Fixture &f){return std::chrono::duration<double>(Clock::now()-f.started).count();}
  static void InTime(const Fixture &f){Native::Require(Seconds(f)<=10.0,"original ten-second pipeline completion bound");}
  static Json QueryGl()
  {
    const auto &caps=GetActiveRenderBackendCaps();GLint major=0,minor=0,invocations=0,ssbo_bindings=0;
    glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
    if(major>4||(major==4&&minor>=3))
    {
      glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS,&invocations);
      glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS,&ssbo_bindings);
    }
    const auto *glsl=glGetString(GL_SHADING_LANGUAGE_VERSION);
    const auto error=glGetError();
    return {{"probed",caps.ProbeCompleted},{"version",caps.GlVersion},{"renderer",caps.GlRenderer},
      {"glsl",glsl?reinterpret_cast<const char *>(glsl):""},{"major",major},{"minor",minor},
      {"compute",caps.HasCompute},{"ssbo",caps.HasSsbo},{"force_cpu",caps.ForceCpuBackends},
      {"max_compute_invocations",invocations},{"max_ssbo_bindings",ssbo_bindings},{"query_error",error}};
  }
  static Json Inspect(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *record=w.GetColumnRecords().Find({0,0});const auto source=w.GetColumnRecords().ReadBirthSource();
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord);
    const auto published=cache.GetMeshPublishRevs(p.coord);const auto *pipeline=cache.GetGpuMeshPipeline();
    const auto current_binding=cache.GetPublishedRenderLightBinding(p.coord);const auto old=p.predecessor.lock();
    const bool predecessor=cache.GetPublishCount(p.coord)==p.publication&&mesh.HasDrawableGreedyMesh(p.coord)&&
      (!Full(f)||(old&&current_binding&&old->IsLive()&&!p.predecessor.owner_before(current_binding)&&!current_binding.owner_before(p.predecessor)));
    const bool data=chunk&&w.GetBlockWorld().GetBlock({8,-48,8})==8&&w.GetBlockWorld().GetBlock({8,-40,8})==8&&chunk->GetLightFieldRevision()==p.current_light;
    return {{"data_preserved",data},{"predecessor_preserved",predecessor},{"publication",cache.GetPublishCount(p.coord)},
      {"current",w.HasCurrentChunkSlicePublication(p.coord)},{"inputs_current",cache.IsPublishedMeshCurrentForInputs(p.coord,w.GetBlockWorld())},
      {"drawable",mesh.HasDrawableGreedyMesh(p.coord)},{"lit_face",cache.ChunkHasLitDrawableFace(p.coord)},
      {"dirty",mesh.IsChunkMeshDirty(p.coord)},{"inflight",mesh.HasInflightMeshBuild(p.coord)},
      {"cpu_owner",cache.HasCpuMeshBuildInFlight(p.coord)},{"completed",cache.GetMeshCompletedSize()},
      {"worker_idle_confirmed",f.worker_idle_confirmed},
      {"queued",mesh.IsPendingGpuQueued(p.coord)},{"pending_gpu",mesh.IsPendingGpuApply(p.coord)},
      {"queued_count",mesh.GetPendingGpuQueuedCount()},{"kicked_count",mesh.GetPendingGpuKickedCount()},
      {"pipeline_ready",pipeline&&pipeline->IsReady()},{"gpu_live_draw",cache.HasLiveGpuDraw(p.coord)},
      {"gpu_token",cache.QueryLiveGpuResidencyToken(p.coord)},{"record_present",record!=nullptr},
      {"accepted_record_preserved",!f.accepted_record||record==f.accepted_record},
      {"progress",record?record->publish_progress_frames:0},{"visual",record?static_cast<unsigned>(record->visual):static_cast<unsigned>(ColumnRecord{}.visual)},
      {"birth_unchanged",source.Same(f.before_birth)},{"birth_known",source.Known()},
      {"producer_kind",static_cast<unsigned>(source.producer.View().kind)},{"producer_declarations",source.producer_declarations},
      {"published_geom",published.geom_rev},{"current_geom",mesh.GetChunkMeshRevision(p.coord)},
      {"published_light",published.light_rev},{"current_light",chunk?chunk->GetLightFieldRevision():0},
      {"actual_profile",w.GetLightingPipeline().GetMode()==LightingMode::Full?"full":"flat"},
      {"backend",f.backends.Mesher?f.backends.Mesher->BackendName():""},
      {"selected_backend",static_cast<unsigned>(f.backends.Selection.Mesher)}};
  }
  static void Configure(Fixture &f,int selected)
  {
    Native::Require(Implemented(selected),"original O37/O38 pipeline membership");f.selected=selected;f.gl=QueryGl();
    const auto &caps=GetActiveRenderBackendCaps();
    Native::Require(caps.ProbeCompleted&&!caps.GlVersion.empty()&&!caps.GlRenderer.empty()&&f.gl["query_error"]==GL_NO_ERROR,"actual queried GL context/caps");
    if(Full(f))Native::Require(!caps.ForceCpuBackends&&caps.HasCompute&&caps.HasSsbo&&
        (f.gl["major"].get<int>()>4||(f.gl["major"]==4&&f.gl["minor"].get<int>()>=3))&&
        f.gl["max_compute_invocations"].get<int>()>0&&f.gl["max_ssbo_bindings"].get<int>()>0,"actual compute/SSBO GL4.3 driver,not inferred GPU availability");
    else Native::Require(caps.ForceCpuBackends,"actual forced CPU fallback selection");
    Native::Configure(f.physical,Full(f)?LightingMode::Full:LightingMode::Flat);
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    Callbacks::Install(w);
    auto settings=cache.GetRenderSettings();settings.AsyncMeshing=true;settings.GpuPackedMeshing=true;w.SetRenderSettings(settings);
    Native::Require(URenderBackendFactory::BindOnce(f.backends,caps)&&f.backends.Mesher,"actual normal backend factory binding");
    Native::Require(f.backends.Selection.Mesher==(Full(f)?MesherBackendKind::GpuGreedy:MesherBackendKind::CpuGreedy),"actual requested GPU/CPU fallback backend");
    mesh.SetMesherBackend(f.backends.Mesher.get());cache.SetRenderDistanceChunks(4);cache.SetMeshRebuildFocus(p.coord,4);
    // Native setup already changed a real voxel and calculated its light.
    // Notify those actual new geometry inputs;equivalent repair hints may
    // legitimately choose the light-only path instead of creating a worker.
    mesh.MarkTerrainChunkMeshDirtySeamed({0,0,0},-48,-33,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
    f.prepared=Inspect(f);f.prepared["phase"]="actual_geometry_admitted";
    size_t ticks=0;
    while(!cache.GetMeshCompletedSize()&&ticks<2048)
    {
      InTime(f);UFrameDeadline::Get().BeginFrame(50);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,cache.HasCpuMeshBuildInFlight(p.coord)?0:1,false,0,0.0,true);
      ++ticks;std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Native::Require(cache.GetMeshCompletedSize()>0,"real completed CPU result before observation");
    f.worker_idle_confirmed=cache.WaitForAsyncMeshIdleFor(std::chrono::milliseconds(1000));
    Native::Require(f.worker_idle_confirmed,"actual bounded worker quiescence before observation");
    f.prepared=Inspect(f);f.prepared["phase"]="actual_worker_completed";
    if(Full(f))mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),1);
    f.accepted_record=w.GetColumnRecords().Find({0,0});f.before_birth=w.GetColumnRecords().ReadBirthSource();
    if(f.accepted_record){f.before_progress=f.accepted_record->publish_progress_frames;f.before_visual=f.accepted_record->visual;}
    f.prepared=Inspect(f);f.prepared["worker_ticks"]=ticks;
    Native::Require(f.prepared["data_preserved"]&&f.prepared["predecessor_preserved"]&&f.prepared["worker_idle_confirmed"],"real retained predecessor/data and quiescent worker");
    if(Full(f))Native::Require(f.prepared["queued"]&&f.prepared["pipeline_ready"]&&!bool(f.prepared["cpu_owner"])&&f.prepared["completed"]==0&&f.prepared["kicked_count"]==0,"real ready untouched GPU queue before kick");
    else Native::Require(!bool(f.prepared["pending_gpu"])&&f.prepared["completed"].get<size_t>()==1&&!bool(f.prepared["gpu_live_draw"]),"real completed CPU fallback result,not GPU input");
    InTime(f);
  }
  static void Operation(Fixture &f)
  {
    InTime(f);auto &w=f.physical.world;auto &mesh=w.GetMeshService();UFrameDeadline::Get().BeginFrame(50);
    const int kicks=mesh.GetLastGpuKickN(),finishes=mesh.GetLastGpuFinishN();
    if(Full(f))mesh.ConsumeGpuApplyBacklog(w.GetBlockWorld(),w.GetBlockRegistry(),1,1,50.0);
    else mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),1);
    f.operation_kicks=mesh.GetLastGpuKickN()-kicks;f.operation_finishes=mesh.GetLastGpuFinishN()-finishes;
  }
  static bool OperationComplete(Fixture &f,const Json &state)
  {
    if(!bool(state["data_preserved"])||!bool(state["accepted_record_preserved"])||bool(state["cpu_owner"]))return false;
    if(!Full(f))return state["current"]&&state["inputs_current"]&&state["drawable"]&&state["lit_face"]&&
      !bool(state["pending_gpu"])&&!bool(state["gpu_live_draw"])&&state["gpu_token"]==0&&state["progress"]==f.before_progress&&f.operation_kicks==0&&f.operation_finishes==0&&
      state["publication"].get<uint32_t>()>f.physical.publication;
    const auto expected=(f.before_visual==ColumnVisualState::NeedRelight||f.before_visual==ColumnVisualState::NeedRemesh||f.before_visual==ColumnVisualState::Ready)?ColumnVisualState::Publishing:f.before_visual;
    return f.operation_kicks>0&&state["pending_gpu"]&&state["progress"].get<unsigned>()>f.before_progress&&
      state["visual"]==static_cast<unsigned>(expected)&&state["predecessor_preserved"];
  }
  static Json Finish(Fixture &f)
  {
    return Finish(f,[](auto &&consume){consume();});
  }
  template<class Observe>
  static Json Finish(Fixture &f,Observe &&observe)
  {
    auto &w=f.physical.world;auto &mesh=w.GetMeshService();size_t ticks=0;
    if(Full(f))while(ticks<2048&&(!w.HasCurrentChunkSlicePublication(f.physical.coord)||mesh.GetCache().GetPublishCount(f.physical.coord)<=f.physical.publication))
    {
      InTime(f);UFrameDeadline::Get().BeginFrame(50);observe([&]{mesh.ConsumeGpuApplyBacklog(w.GetBlockWorld(),w.GetBlockRegistry(),4,4,50.0);});
      ++ticks;std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Json result=Inspect(f);result["ticks"]=ticks;
    result["complete"]=bool(result["data_preserved"])&&bool(result["accepted_record_preserved"])&&bool(result["current"])&&bool(result["inputs_current"])&&
      !bool(result["dirty"])&&!bool(result["cpu_owner"])&&!bool(result["pending_gpu"])&&result["publication"].get<uint32_t>()>f.physical.publication&&
      (Full(f)?(bool(result["gpu_live_draw"])&&result["gpu_token"].get<uint64_t>()!=0):!bool(result["gpu_live_draw"]));
    InTime(f);return result;
  }
  static Json RunNative(int selected,LightingMode active_mode)
  {
    Json out={{"schema","b05-original-pipeline-native.v1"},{"status","FAIL"},{"selected_case",selected},{"B05_complete",false}};
    try
    {
      Native::Require(Implemented(selected)&&active_mode==(selected==36?LightingMode::Full:LightingMode::Flat),"actual original requested native lighting profile");
      Callbacks::Regime regime(false);Native::Deadline deadline;Fixture f;
      try{Configure(f,selected);}catch(...){out["gl"]=f.gl;out["before"]=f.prepared;throw;}
      out["gl"]=f.gl;out["before"]=f.prepared;
      Operation(f);out["operation"]=Inspect(f);out["operation_kicks"]=f.operation_kicks;out["operation_finishes"]=f.operation_finishes;
      Native::Require(OperationComplete(f,out["operation"]),"actual original GPU progress or CPU fallback operation");
      out["consumer"]=Finish(f);Native::Require(out["consumer"]["complete"],"actual original current pipeline consumer");
      out["physical_seconds"]=Seconds(f);out["profile"]=Full(f)?"full":"flat";out["status"]="PASS_SCOPED_ORIGINAL_PIPELINE_NATIVE_FULL51_AND_B05_OPEN";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
