#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"

namespace cutum
{
struct RelitPlannerCases
{
  using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
  struct Fixture
  {
    Native::Enclosure physical;std::string kind;ColumnRecordBirthSource birth_before;
    Json setup;bool owned_before{},pending_before{};int last_invocations{},last_consume{};double last_exec_ms{};
  };
  static void Configure(Fixture &f,const std::string &kind,LightingMode mode)
  {
    Native::Require(kind=="current"||kind=="stale"||kind=="owned"||kind=="pending"||kind=="partial","finite actual relit planner case");
    f.kind=kind;Json base;Native::ConfigureEnclosure(f.physical,"relit-dark",mode,base);
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();
    if(kind=="stale"||kind=="owned"||kind=="pending")Native::OpenEnclosureRoof(p,kind=="pending");
    if(kind=="owned")mesh.MarkDirtyPriority(p.coord,MeshRevisionBumpReason::PriorityRelitInstallRepair);
    f.owned_before=mesh.IsChunkMeshDirty(p.coord);f.pending_before=w.IsPendingLightBeforeMesh({0,0});
    Native::Require(f.owned_before==(kind=="owned"),"real pre-existing Dirty owner only in owned case");
    Native::Require(f.pending_before==(kind=="pending"&&mode==LightingMode::Full),"actual Full lighting gate or Flat noncreating disposition");
    f.birth_before=w.GetColumnRecords().ReadBirthSource();
    Native::Require(w.GetColumnRecords().Size()==size_t(f.pending_before),"only actual upstream pending may create a setup record");
    UChunkMeshCache::LitApplyMeshProbe probe{};mesh.FillLitApplyMeshProbe(p.coord,probe);
    Native::Require(probe.has_drawable&&probe.fully_dark==(mode==LightingMode::Full),"actual closed predecessor profile");
    f.setup={{"kind",kind},{"baked_capture",mesh.GetCache().GetCaptureStore().LightInputsPolicy()==MeshLightInputs::Baked},
      {"private_field_binding",bool(mesh.GetCache().GetPublishedRenderLightBinding(p.coord))},{"roof_open",p.roof_open},
      {"fully_dark",probe.fully_dark},{"published_light",p.published_light},{"current_light",p.current_light},
      {"stale_dark",mesh.ChunkHasStaleDarkFaces(p.coord,w.GetBlockWorld())},{"owned_before",f.owned_before},
      {"pending_before",f.pending_before},{"upstream_record",w.GetColumnRecords().Find({0,0})!=nullptr},
      {"finalize",kind=="pending"},{"primary_only",kind=="pending"},{"visible",kind!="partial"}};
  }
  static void Operation(Fixture &f)
  {
    const auto &s=f.physical.world.GetPhysicsTelemetry();f.last_invocations=s.MarkRelitInvokedN;
    f.last_consume=s.MarkRelitPathPrimaryConsumeN;f.last_exec_ms=s.MarkRelitExecMs;
    Native::NotifyEnclosure(f.physical,f.kind=="pending",f.kind=="pending",f.kind!="partial");
  }
  static Json Inspect(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *record=w.GetColumnRecords().Find({0,0});const auto source=w.GetColumnRecords().ReadBirthSource();
    const auto &origin=source.producer.View();const auto &stats=w.GetPhysicsTelemetry();
    const auto *batches=cache.DebugGetChunkBatches(p.coord);const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord);
    const bool prior=batches&&!batches->empty()&&batches->front().vertices.data()==p.vertices&&batches->front().indices.data()==p.indices&&
      Native::EnclosureMeshDigest(p)==p.predecessor_digest&&cache.GetPublishCount(p.coord)==p.publication&&mesh.HasDrawableGreedyMesh(p.coord);
    const bool data=chunk&&chunk->GetLightFieldRevision()==p.current_light&&w.GetBlockWorld().GetBlock({8,-40,8})==8&&w.GetBlockWorld().GetBlock({8,-24,8})==(p.roof_open?0:8);
    const bool full=p.mode==LightingMode::Full;const bool partial=f.kind=="partial";
    const bool executable=mesh.IsChunkMeshDirty(p.coord)||mesh.IsRemeshAfterApplyPending(p.coord)||mesh.HasInflightMeshBuild(p.coord)||mesh.IsPendingGpuApply(p.coord);
    const bool provenance=source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&origin.world==&w&&origin.owner==&mesh&&origin.input&&
      origin.kind==(full?ColumnRecordProducerKind::RelitSnapshot:ColumnRecordProducerKind::RelitTerminal)&&
      origin.position==(full?p.coord:glm::ivec3(0))&&origin.light_revision==(full?p.current_light:0);
    const bool hot_unchanged=source.producer_declarations==f.birth_before.producer_declarations&&source.producer.Same(f.birth_before.producer)&&source.revision==f.birth_before.revision;
    const bool entered=stats.MarkRelitExecMs>f.last_exec_ms;
    const bool honest=!record||!record->publish_progress_frames||mesh.IsChunkMeshDirty(p.coord)||mesh.IsRemeshAfterApplyPending(p.coord);
    const bool retained=!f.owned_before||mesh.IsChunkMeshDirty(p.coord);
    const bool source_ok=partial?(!record&&source.ProducerAttemptsUpper().value_or(UINT64_MAX)==0):
      (record&&(f.pending_before?hot_unchanged:provenance));
    const bool stale_owner=!(full&&p.roof_open)||executable;
    const bool complete=source_ok&&data&&prior&&retained&&honest&&stale_owner&&
      stats.MarkRelitInvokedN==f.last_invocations+1&&entered==!partial&&
      (f.kind!="pending"||stats.MarkRelitPathPrimaryConsumeN>f.last_consume)&&
      (!f.pending_before||w.IsPendingLightBeforeMesh({0,0}));
    return {{"complete",complete},{"data_preserved",data},{"predecessor_preserved",prior},{"accepted_owner_preserved",retained},
      {"actual_provenance",provenance},{"upstream_birth_unchanged",hot_unchanged},{"record_present",record!=nullptr},
      {"producer_kind",static_cast<unsigned>(origin.kind)},{"declarations",source.producer_declarations},
      {"entered_execute",entered},{"consume_path_entries",stats.MarkRelitPathPrimaryConsumeN-f.last_consume},
      {"dirty",mesh.IsChunkMeshDirty(p.coord)},{"executable_owner",executable},{"progress_honest",honest},
      {"publish_progress",record?record->publish_progress_frames:0},{"stall_frames",record?record->prefer_kick_stall_frames:0},
      {"pending",w.IsPendingLightBeforeMesh({0,0})},{"publication",cache.GetPublishCount(p.coord)},
      {"current_light",p.current_light},{"published_light",p.published_light}};
  }
  static Json Consume(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    if(p.roof_open)for(int cy=-4;cy<=-2;++cy)mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{0,cy,0});
    if(f.kind=="pending")Native::NotifyEnclosure(p,true,true,true);
    bool current=true;for(int cy=-4;cy<=-2;++cy)current&=w.HasCurrentChunkSlicePublication({0,cy,0});
    const auto emerge=w.GetColumnEmergeState({0,0,0});
    const bool terminal=f.kind!="pending"||(!w.IsPendingLightBeforeMesh({0,0})&&emerge==ColumnEmergeState::Meshing);
    return {{"complete",current&&terminal&&cache.GetPublishCount(p.coord)==p.publication+unsigned(p.roof_open)},
      {"current_publication",current},{"terminal_pending_cleared",terminal},{"pending",w.IsPendingLightBeforeMesh({0,0})},{"emerge_state",static_cast<unsigned>(emerge)},
      {"publication",cache.GetPublishCount(p.coord)},{"published_light",cache.GetMeshPublishRevs(p.coord).light_rev},
      {"current_light",p.current_light},{"data_preserved",w.GetBlockWorld().GetBlock({8,-40,8})==8}};
  }
};
}
