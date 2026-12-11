#pragma once
#include "Test/Native/CoordinatorCoverageWriterCases.h"

namespace cutum::coordinator_coverage_writer_fixture
{
using Shared=CoordinatorCoverageWriterProbe;using Json=Shared::Json;
struct Witness
{
  UColumnRecordStore &records;size_t attempts{},nodes{};std::array<size_t,8192> sizes{};
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes==304){const auto s=w->records.ReadBirthSource();if(s.has_last&&!w->records.Find(s.last.column))++w->nodes;}
  }
  struct Scope{explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}};
};
inline Json RunSatisfiedAckControls()
{
  using Native=Shared::Native;
  Json out={{"status","FAIL"},{"controls",Json::array()},{"B05_complete",false}};
  try
  {
    Shared::Regime regime(2);Native::Deadline deadline;Native::Fixture f;
    Native::Configure(f,LightingMode::Flat);Native::Require(Native::Finish(f)["complete"],"actual Flat physical predecessor");
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &store=w.GetRenderDemandStore();const auto coord=f.coord;
    auto *record=store.Find(coord);Native::Require(record,"actual publication demand record exists");
    const auto before=*record;const auto physical=mesh.GetCache().GetMeshPublishRevs(coord);
    Native::Require(w.HasCurrentChunkSlicePublication(coord)&&physical.geom_rev>0&&physical.light_rev>0&&
      before.published_geom_rev==physical.geom_rev&&before.published_light_rev==physical.light_rev&&
      before.desired_geom_rev==0&&before.desired_light_rev==0&&!before.has_active_attempt&&before.published_coverage_gen==0,
      "actual current publication with inactive absent desire and unknown coverage");
    auto check=[&](const char *name,bool passed){out["controls"].push_back({{"name",name},{"passed",passed}});Native::Require(passed,name);};
    check("actual_current_zero_desire_precondition",true);
    Witness watch{w.GetColumnRecords()};DemandResult result;
    {Witness::Scope observed(watch);result=store.NoteDemand(coord,physical.geom_rev,physical.light_rev,0,0,before.world_epoch,before.incarnation);}
    record=store.Find(coord);
    check("satisfied_ack_without_allocation_attempt_or_coverage",result==DemandResult::AlreadySatisfied&&watch.attempts==0&&
      record->desired_geom_rev==physical.geom_rev&&record->desired_light_rev==physical.light_rev&&
      record->active_attempt_id==before.active_attempt_id&&record->active_stage==before.active_stage&&!record->has_active_attempt&&
      record->published_geom_rev==before.published_geom_rev&&record->published_light_rev==before.published_light_rev&&
      record->desired_coverage_gen==before.desired_coverage_gen&&record->published_coverage_gen==before.published_coverage_gen&&
      record->face_debt_mask==before.face_debt_mask&&record->world_epoch==before.world_epoch&&record->incarnation==before.incarnation);
    check("repeated_satisfied_request_idempotent",store.NoteDemand(coord,physical.geom_rev,physical.light_rev,0,0,before.world_epoch,before.incarnation)==DemandResult::AlreadySatisfied&&!record->has_active_attempt);
    w.GetBlockWorld().SetBlock({10,-40,8},8);Native::Settle(f);
    mesh.MarkTerrainChunkMeshDirtySeamed({0,0,0},-48,-33,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
    const auto newer=mesh.GetChunkMeshRevision(coord);
    result=store.NoteDemand(coord,newer,physical.light_rev,0,0,before.world_epoch,before.incarnation);record=store.Find(coord);
    check("real_newer_geometry_is_not_satisfied",newer>physical.geom_rev&&result!=DemandResult::AlreadySatisfied&&record->desired_geom_rev==newer&&record->has_active_attempt);
    const auto active=*record;
    result=store.NoteDemand(coord,physical.geom_rev,physical.light_rev,0,0,before.world_epoch,before.incarnation);
    check("older_satisfied_request_preserves_newer_active_desire",result==DemandResult::AlreadySatisfied&&record->desired_geom_rev==active.desired_geom_rev&&record->desired_light_rev==active.desired_light_rev&&record->has_active_attempt&&record->active_attempt_id==active.active_attempt_id);
    Native::Require(store.NoteInstallResult(coord,InstallResult::RejectedRetryable,0,0,active.active_attempt_id),"normal retryable rejection retires actual active request");
    const auto inactive=*record;result=store.NoteDemand(coord,physical.geom_rev,physical.light_rev,0,0,before.world_epoch,before.incarnation);
    check("older_satisfied_request_preserves_newer_inactive_desire",!inactive.has_active_attempt&&result==DemandResult::AlreadySatisfied&&!record->has_active_attempt&&record->desired_geom_rev==inactive.desired_geom_rev&&record->desired_light_rev==inactive.desired_light_rev&&record->active_attempt_id==inactive.active_attempt_id);
    mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);
    out["recovery_operands"]={{"current",w.HasCurrentChunkSlicePublication(coord)},
      {"data",w.GetBlockWorld().GetBlock({10,-40,8})},{"published_geometry",mesh.GetCache().GetMeshPublishRevs(coord).geom_rev},
      {"newer_geometry",newer},{"work_geometry",mesh.GetChunkMeshRevision(coord)},
      {"desired_geometry",record->desired_geom_rev},{"published_demand_geometry",record->published_geom_rev},
      {"desired_light",record->desired_light_rev},{"published_light",record->published_light_rev},
      {"desired_coverage",record->desired_coverage_gen},{"published_coverage",record->published_coverage_gen},
      {"active",record->has_active_attempt},{"dirty",mesh.IsChunkMeshDirty(coord)},
      {"inputs_current",mesh.GetCache().IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},
      {"settled",w.HasCurrentChunkSliceLightSettlement(coord)}};
    check("actual_rebuild_restores_current_data",w.HasCurrentChunkSlicePublication(coord)&&w.GetBlockWorld().GetBlock({10,-40,8})==8&&
      mesh.GetCache().GetMeshPublishRevs(coord).geom_rev==mesh.GetChunkMeshRevision(coord)&&mesh.GetChunkMeshRevision(coord)>=newer);
    out["observed_allocations"]=watch.attempts;out["original_geometry"]=physical.geom_rev;out["newer_geometry"]=newer;
    out["status"]="PASS_ACTUAL_SATISFIED_ACK7_CONTROLS_FULL_B05_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-coverage-positive-allocation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix==-1,"only registered original coverage positives before frozen physical denials");
    Shared::Regime regime(Shared::RegimeFor(selected));Shared::Native::Deadline deadline;Shared::Fixture f;
    try{Shared::Configure(f,selected);}catch(...){out["setup_state"]=Shared::Report(Shared::Capture(f));out["bootstrap_rounds"]=f.bootstrap_rounds;out["bootstrap_operands"]=f.bootstrap_operands;throw;}
    out["bootstrap_operands"]=f.bootstrap_operands;
    out["before"]=Shared::Report(f.before);out["bootstrap_rounds"]=f.bootstrap_rounds;out["regime"]=f.regime;out["face_toward_publisher"]=f.face;
    out["publisher"]={f.publisher.x,f.publisher.y,f.publisher.z};out["target"]={0,0,0};out["delta"]={f.delta.x,f.delta.y,f.delta.z};
    Witness watch{f.world.GetColumnRecords()};{Witness::Scope observed(watch);Shared::Operation(f);}
    out["attempts"]=watch.attempts;out["record_node_requests"]=watch.nodes;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite complete actual coverage ordinary request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    out["first"]=Shared::Report(f.first);out["after"]=Shared::Report(f.after);out["frame_between"]=f.frame_between;
    out["hot_birth_preserved"]=f.world.GetColumnRecords().ReadBirthSource().Same(f.before_birth);
    Shared::Native::Require(watch.nodes==0&&out["hot_birth_preserved"]&&Shared::OperationComplete(f),"actual original coverage source/hot dominance/neighbor/vertical effect");
    out["consumer"]=Shared::Finish(f);Shared::Native::Require(out["consumer"]["complete"],"actual original current successor or retained unknown/insufficient rejection");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);out["profile"]="flat";
    out["status"]="PASS_MEASURED_ORIGINAL_COVERAGE_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
