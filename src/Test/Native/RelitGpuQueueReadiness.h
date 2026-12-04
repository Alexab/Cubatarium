#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/GlIncludes.h"
#include <chrono>
#include <thread>

namespace cutum
{
struct RelitGpuQueueReadiness
{
  using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
  using Clock=std::chrono::steady_clock;
  struct Fixture
  {
    URenderBackendBundle backends; // Outlives the world's non-owning mesher.
    Native::Enclosure physical;
  };
  static Json State(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;const auto &mesh=w.GetMeshService();const auto &cache=mesh.GetCache();
    UChunkMeshCache::LitApplyMeshProbe probe{};mesh.FillLitApplyMeshProbe(p.coord,probe);
    const auto *pipeline=cache.GetGpuMeshPipeline();const auto pub=cache.GetMeshPublishRevs(p.coord);
    const auto *record=w.GetColumnRecords().Find({0,0});const auto source=w.GetColumnRecords().ReadBirthSource();
    const auto work=cache.ObserveSectionWork(p.coord);
    const auto *batches=cache.DebugGetChunkBatches(p.coord);
    const bool prior=batches&&!batches->empty()&&batches->front().vertices.data()==p.vertices&&
      batches->front().indices.data()==p.indices&&Native::EnclosureMeshDigest(p)==p.predecessor_digest&&
      cache.GetPublishCount(p.coord)==p.publication;
    return {{"pipeline_ready",pipeline&&pipeline->IsReady()},{"queued",mesh.IsPendingGpuQueued(p.coord)},
      {"pending_gpu",mesh.IsPendingGpuApply(p.coord)},{"queued_count",mesh.GetPendingGpuQueuedCount()},
      {"kicked_count",mesh.GetPendingGpuKickedCount()},{"dirty",mesh.IsChunkMeshDirty(p.coord)},
      {"inflight",mesh.HasInflightMeshBuild(p.coord)},{"cpu_owner",cache.HasCpuMeshBuildInFlight(p.coord)},
      {"scheduled_this_frame",cache.WasScheduledThisFrame(p.coord)},{"work_owner",work.owner},
      {"work_next",work.next_transition},{"redundant_repair_skips",cache.GetRedundantRepairSkipCount()},
      {"raa",mesh.IsRemeshAfterApplyPending(p.coord)},{"completed",cache.GetMeshCompletedSize()},
      {"publication",cache.GetPublishCount(p.coord)},{"source_geom",mesh.GetChunkMeshRevision(p.coord)},
      {"published_geom",pub.geom_rev},{"published_light",pub.light_rev},{"meshed_light",probe.meshed_light_rev},
      {"fully_dark",probe.fully_dark},{"drawable",probe.has_drawable},{"gpu_resident",probe.gpu_resident},
      {"gpu_live_draw",cache.HasLiveGpuDraw(p.coord)},{"gpu_token",cache.QueryLiveGpuResidencyToken(p.coord)},
      {"current",w.HasCurrentChunkSlicePublication(p.coord)},{"predecessor_preserved",prior},
      {"data_preserved",w.GetBlockWorld().GetBlock({8,-40,8})==8&&w.GetBlockWorld().GetBlock({8,-24,8})==8},
      {"record_present",record!=nullptr},{"producer_kind",static_cast<unsigned>(source.producer.View().kind)},
      {"declarations",source.producer_declarations},{"stall",record?record->prefer_kick_stall_frames:0},
      {"progress",record?record->publish_progress_frames:0},
      {"prefer_kick_calls",w.GetPhysicsTelemetry().MarkRelitPreferKickN},
      {"skip_inflight_calls",w.GetPhysicsTelemetry().MarkRelitSkipInflightN}};
  }
  static Json OpenSkyState(Fixture &f)
  {
    auto &w=f.physical.world;Json out=State(f);const auto *demand=w.GetRenderDemandStore().Find(f.physical.coord);
    const auto *record=w.GetColumnRecords().Find({0,0});size_t intents=0;
    if(record)for(const auto &intent:record->flow_intent)intents+=intent.pending;
    out["enter_gate"]=w.IsEnterLitGateActive();out["pending_light"]=w.IsPendingLightBeforeMesh({0,0});
    out["column_lit_ready"]=w.IsColumnLitReady({0,0,0});
    out["emerge"]=static_cast<unsigned>(w.GetColumnEmergeState({0,0,0}));out["flow_intents"]=intents;
    out["legal_dark"]=record&&record->legal_dark_settled;
    out["visual_obligation"]=record?static_cast<unsigned>(record->visual_obligation):0;
    out["visual_attempt"]=record?record->visual_attempt_id:0;out["visual_deadline"]=record?record->visual_deadline_ms:0.0;
    if(demand)out["demand"]={{"desired_geom",demand->desired_geom_rev},{"published_geom",demand->published_geom_rev},
      {"desired_light",demand->desired_light_rev},{"published_light",demand->published_light_rev},
      {"retained",demand->retained_awaiting_successor},{"epoch",demand->world_epoch},{"incarnation",demand->incarnation},
      {"open_sky_event",demand->open_sky_repair_event_id},{"open_sky_pending",demand->open_sky_repair_pending},
      {"open_sky_published",demand->open_sky_repair_published},{"open_sky_target",demand->open_sky_repair_target_light_rev},
      {"open_sky_baseline",demand->open_sky_repair_baseline_geom_rev}};
    return out;
  }
  static Json Run(const std::string &kind,const std::string &profile,bool observe_open_sky=false,bool partial_column=false,bool verify_handoff=false)
  {
    Json out={{"schema","b03-real-gpu-queue-readiness.v1"},{"status","OBSERVED_NOT_ACCEPTED"},
      {"case",kind},{"profile",profile},{"G05_complete",false},{"C04_complete",false},{"B03_complete",false}};
    const auto started=Clock::now();const auto deadline=started+std::chrono::seconds(8);
    try
    {
      Native::Require((kind=="normal"||kind=="completed-repair")&&(profile=="full"||profile=="flat"),"finite actual GPU readiness selector");
      Native::Deadline frame;Fixture fixture;auto &p=fixture.physical;auto &w=p.world;
      Json setup;Native::ConfigureEnclosure(p,"relit-dark",profile=="full"?LightingMode::Full:LightingMode::Flat,setup);
      if(partial_column)
      {
        auto procedural=w.GetProceduralSettings();procedural.MaxHeight=-1;
        w.SetProceduralSettings(procedural,false);
        Native::ComputeEnclosure(p);
      }
      auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
      auto settings=cache.GetRenderSettings();settings.AsyncMeshing=true;settings.GpuPackedMeshing=true;
      w.SetRenderSettings(settings);const auto &caps=GetActiveRenderBackendCaps();
      Native::Require(URenderBackendFactory::BindOnce(fixture.backends,caps)&&fixture.backends.Mesher,"real backend factory binding");
      mesh.SetMesherBackend(fixture.backends.Mesher.get());cache.SetRenderDistanceChunks(4);cache.SetMeshRebuildFocus(p.coord,4);
      const auto *glsl=glGetString(GL_SHADING_LANGUAGE_VERSION);
      out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted},
        {"glsl",glsl?reinterpret_cast<const char *>(glsl):""},{"compute",caps.HasCompute},{"ssbo",caps.HasSsbo},{"force_cpu",caps.ForceCpuBackends}};
      out["backend"]=fixture.backends.Mesher->BackendName();out["physical_setup"]=setup;out["initial"]=State(fixture);
      mesh.MarkDirtyPriority(p.coord,MeshRevisionBumpReason::PriorityRelitInstallRepair);
      size_t ticks=0;
      while(ticks<2048&&Clock::now()<deadline&&cache.GetMeshCompletedSize()==0)
      {
        UFrameDeadline::Get().BeginFrame(50);
        mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,
          cache.HasInflightMeshBuild(p.coord)?0:1,false,0,0.0,true);
        ++ticks;std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if(profile=="flat"&&!cache.GetMeshCompletedSize()&&!cache.HasInflightMeshBuild(p.coord)&&
          !mesh.IsChunkMeshDirty(p.coord)&&w.HasCurrentChunkSlicePublication(p.coord))break;
      }
      out["worker_ticks"]=ticks;out["worker_completed"]=State(fixture);
      const bool had_worker=cache.GetMeshCompletedSize()>0;
      const bool skipped_current=profile=="flat"&&!had_worker&&!cache.HasInflightMeshBuild(p.coord)&&
        !mesh.IsChunkMeshDirty(p.coord)&&w.HasCurrentChunkSlicePublication(p.coord);
      Native::Require(had_worker||skipped_current,"actual completed worker or genuine Flat current no-work disposition");
      out["worker_skipped_current"]=skipped_current;
      if(kind=="completed-repair"&&had_worker)
      {
        UFrameDeadline::Get().BeginFrame(50);
        mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,1,false,0,0.0,true);
        out["before_requeue"]=State(fixture);
        cache.RequeueDirtyPriority(p.coord,MeshRevisionBumpReason::PriorityRelitInstallRepair);
      }
      out["before_apply"]=State(fixture);
      if(had_worker)mesh.DrainAsyncMeshResults(w.GetBlockWorld(),w.GetBlockRegistry(),1);
      out["applied_result"]=had_worker;
      out["after_apply"]=State(fixture);out["queue_ready"]=mesh.IsPendingGpuQueued(p.coord)&&out["after_apply"]["pipeline_ready"].get<bool>();
      Json notifications=Json::array();
      for(int n=0;n<(kind=="completed-repair"?9:1);++n)
      {
        Native::NotifyEnclosure(p,false,false,true);notifications.push_back(State(fixture));
      }
      out["notifications"]=std::move(notifications);size_t consume_ticks=0;int kick_calls=0;
      while(consume_ticks<2048&&Clock::now()<deadline&&
        (!w.HasCurrentChunkSlicePublication(p.coord)||(had_worker&&cache.GetPublishCount(p.coord)==p.publication)))
      {
        UFrameDeadline::Get().BeginFrame(50);
        mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),4,4,false,0,0.0,false);
        kick_calls+=mesh.GetLastGpuKickN();++consume_ticks;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      out["consume_ticks"]=consume_ticks;out["observed_kick_calls"]=kick_calls;out["consumer"]=State(fixture);
      if(observe_open_sky)
      {
        Json observations;observations["before"]=OpenSkyState(fixture);w.BeginEnterLitGate();
        observations["after_enter"]=OpenSkyState(fixture);
        UFrameDeadline::Get().BeginFrame(50);w.RelightTerrainColumn(0,0,-64,-17,true);
        observations["after_relight"]=OpenSkyState(fixture);
        out["open_sky_observation"]=observations;
        if(verify_handoff)
        {
          const auto &before=observations["before"];const auto &after=observations["after_relight"];
          Native::Require(profile=="full"&&out["queue_ready"].get<bool>()&&before["current"].get<bool>()&&
            before["gpu_live_draw"].get<bool>()&&before["gpu_token"].get<uint64_t>()!=0&&before["fully_dark"].get<bool>()&&
            before["source_geom"]==before["published_geom"]&&before["column_lit_ready"].get<bool>(),
            "G05 handoff actual current GPU dark predecessor prerequisite");
          Native::Require(after["demand"]["open_sky_pending"].get<bool>()&&after["demand"]["open_sky_event"].get<uint64_t>()!=0&&
            after["visual_attempt"].get<uint64_t>()!=0&&after["visual_deadline"].get<double>()>0&&
            after["data_preserved"].get<bool>()&&after["publication"]==before["publication"]&&
            after["gpu_token"]==before["gpu_token"],"G05 handoff actual reserved attempt and retained GPU predecessor");
          Native::Require(after["dirty"].get<bool>()&&after["progress"].get<unsigned>()>before["progress"].get<unsigned>(),
            "G05 same-call OpenSky reservation must admit real Dirty and publish progress");
        }
        UFrameDeadline::Get().BeginFrame(50);Native::NotifyEnclosure(p,false,false,true);
        observations["immediate_notification"]=OpenSkyState(fixture);
        out["open_sky_observation"]=observations;
        if(verify_handoff)
        {
          const auto &after=observations["after_relight"];const auto &repeat=observations["immediate_notification"];
          Native::Require(repeat["dirty"].get<bool>()&&repeat["visual_attempt"]==after["visual_attempt"]&&
            repeat["visual_deadline"]==after["visual_deadline"]&&repeat["progress"]==after["progress"]&&
            repeat["source_geom"]==after["source_geom"]&&repeat["publication"]==after["publication"]&&
            repeat["gpu_token"]==after["gpu_token"]&&repeat["data_preserved"].get<bool>(),
            "G05 immediate repeat preserves the existing Dirty owner and reserved attempt");
        }
        if(profile=="full"&&!verify_handoff)
        {
          const auto wait_begin=Clock::now();std::this_thread::sleep_for(std::chrono::milliseconds(3100));
          observations["real_wait_ms"]=std::chrono::duration<double,std::milli>(Clock::now()-wait_begin).count();
          UFrameDeadline::Get().BeginFrame(50);Native::NotifyEnclosure(p,false,false,true);
          observations["after_real_SLA"]=OpenSkyState(fixture);
        }
        if(partial_column||verify_handoff)
        {
          size_t repair_ticks=0;const auto before_publication=observations["before"]["publication"].get<uint32_t>();
          while(repair_ticks<2048&&Clock::now()<deadline&&
            (!w.HasCurrentChunkSlicePublication(p.coord)||cache.GetPublishCount(p.coord)<=before_publication))
          {
            UFrameDeadline::Get().BeginFrame(50);
            mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),4,4,false,0,0.0,false);
            ++repair_ticks;std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          observations["repair_consumer_ticks"]=repair_ticks;
          observations["repair_consumer"]=OpenSkyState(fixture);
        }
        out["open_sky_observation"]=std::move(observations);
        if(verify_handoff)
        {
          const auto &before=out["open_sky_observation"]["before"];
          const auto &after=out["open_sky_observation"]["repair_consumer"];
          Native::Require(after["current"].get<bool>()&&after["gpu_live_draw"].get<bool>()&&after["gpu_resident"].get<bool>()&&
            after["gpu_token"].get<uint64_t>()!=0&&after["publication"].get<uint32_t>()>before["publication"].get<uint32_t>()&&
            !after["dirty"].get<bool>()&&!after["inflight"].get<bool>()&&!after["pending_gpu"].get<bool>()&&
            after["data_preserved"].get<bool>(),"G05 admitted repair reaches a real current GPU successor and retires work");
          out["status"]="PASS_SAME_CALL_OPEN_SKY_HANDOFF_NOT_G05_ACCEPTANCE";
        }
      }
    }
    catch(const std::exception &error){out["exception"]=error.what();if(verify_handoff)out["status"]="FAIL";}
    out["elapsed_ms"]=std::chrono::duration<double,std::milli>(Clock::now()-started).count();return out;
  }
};
}
