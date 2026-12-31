#pragma once
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"
#include "Test/Native/CoordinatorCoverageWriterCases.h"
#include "Test/CoordinatorPhysicalWriterFixture.h"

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
inline Json RecoverRejected(Shared::Fixture &f)
{
  auto &w=f.world;auto &mesh=w.GetMeshService();
  coordinator_physical_writer_fixture::Witness recovery{w,w.GetColumnRecords(),Shared::Owner(w),mesh.GetCache().GetCaptureStore().WorldEpoch()};
  auto out=Shared::RecoverRejectedShared(f,recovery);
  out["source_before_node"]=recovery.semantic;out["record_node_requests"]=recovery.nodes;
  out["complete"]=bool(out["complete"])&&recovery.semantic;return out;
}
inline Json RunRejectedRecoveryControls()
{
  Json out={{"schema","b05-rejected-coverage-normal-consumers.v1"},{"status","FAIL"},{"cases",Json::array()},{"B05_complete",false}};
  try
  {
    for(int selected:{45,46})
    {
      Shared::Regime regime(Shared::RegimeFor(selected));Shared::Native::Deadline deadline;Shared::Fixture f;Shared::Configure(f,selected);
      Json row={{"selected_case",selected},{"before",Shared::Report(f.before)}};
      Shared::Operation(f);row["rejected"]=Shared::Report(f.after);row["strict_original_rejection_complete"]=Shared::OperationComplete(f);
      Shared::Native::Require(row["strict_original_rejection_complete"],"original unknown/insufficient source rejection unchanged");
      row["consumer"]=RecoverRejected(f);row["physical_seconds"]=Shared::Seconds(f);out["cases"].push_back(row);
      if(selected==46&&!bool(row["consumer"]["complete"]))
      {
        // Observe continuation without replacing the original eight-quanta verdict.
        out["o47_extra_quanta_measurement"]=RecoverRejected(f);
        out["o47_total_physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);
      }
      Shared::Native::Require(row["consumer"]["complete"],"actual existing debt/mesh consumers resolve target after unknown/insufficient rejection");Shared::InTime(f);
    }
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_ORIGINAL_REJECTIONS2_NORMAL_RECOVERY_CONTROLS_REFUSALS60_NATIVE_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json RunRepairConsumerRefusalControl()
{
  Json out={{"schema","b05-repair-consumer-first-refusal.v1"},{"status","FAIL"},{"B05_complete",false}};
  try
  {
    Shared::Regime regime(2);Shared::Native::Deadline deadline;Shared::Fixture f;Shared::Configure(f,45);Shared::Operation(f);
    out["strict_original_rejection_complete"]=Shared::OperationComplete(f);
    Shared::Native::Require(out["strict_original_rejection_complete"],"actual unknown rejection before consumer refusal");
    out["before"]=Shared::Report(Shared::Capture(f));out["debt_before"]=Shared::DebtRepairState(f);
    bool propagated=false;
    {observation::Scope denied(0);try{Shared::ConsumeDebtRepairs(f,125);}catch(const std::bad_alloc &){propagated=true;}}
    out["ordinary_refusals"]=observation::Snapshot().refusals;out["bad_alloc_propagated"]=propagated;
    out["refusal"]=Shared::Report(Shared::Capture(f));out["debt_refusal"]=Shared::DebtRepairState(f);
    Shared::Native::Require(out["ordinary_refusals"].get<size_t>()>0&&!propagated&&out["debt_refusal"]["queue_integrity"]&&
      out["debt_refusal"]["target_queued"]&&out["refusal"]["data_preserved"]&&out["refusal"]["accepted_record_preserved"],
      "real refused consumer retains executable queue/set owner and accepted data quietly");
    out["consumer"]=RecoverRejected(f);Shared::Native::Require(out["consumer"]["complete"],"normal consumers complete after actual allocation storage recovers");
    out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);
    out["status"]="PASS_REAL_REPAIR_CONSUMER_FIRST_REFUSAL_OWNER_AND_NORMAL_RECOVERY_FULL_CONSUMER_DENIALS_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-coverage-positive-allocation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    static constexpr int original_counts[]={29,39,39,39,44,43,43,28,32,79,80,43,43};
    Shared::Native::Require(Shared::Implemented(selected)&&(prefix==-1||(selected>=38&&selected<=50&&prefix>=0&&prefix<original_counts[selected-38])),"original coverage positives or registered O39-O47 refusals");
    Shared::Regime regime(Shared::RegimeFor(selected));Shared::Native::Deadline deadline;Shared::Fixture f;
    try{Shared::Configure(f,selected);}catch(...){out["setup_state"]=Shared::Report(Shared::Capture(f));out["bootstrap_rounds"]=f.bootstrap_rounds;out["bootstrap_operands"]=f.bootstrap_operands;throw;}
    out["bootstrap_operands"]=f.bootstrap_operands;
    out["before"]=Shared::Report(f.before);out["bootstrap_rounds"]=f.bootstrap_rounds;out["regime"]=f.regime;out["face_toward_publisher"]=f.face;
    out["publisher"]={f.publisher.x,f.publisher.y,f.publisher.z};out["target"]={0,0,0};out["delta"]={f.delta.x,f.delta.y,f.delta.z};
    if(prefix<0)
    {
      using Cell=MemberCallbackCell;
      const auto source=f.world.GetStreamingService()->GetEmergeCoordinator().ReadRecordDomain(f.world);
      const auto limit=source.Upper(Cell::FirstCoverage,f.publisher);
      if(bool(limit)!=(selected!=3))throw std::runtime_error("coordinator world or callback binding");
      out["record_domain"]={{"installed",source.installed},{"calls",limit?limit->calls:0},
                            {"keys",limit?limit->keys:0},{"bytes",limit?limit->bytes:0}};
    }
    Witness watch{f.world.GetColumnRecords()};
    if(prefix<0){Witness::Scope observed(watch);Shared::Operation(f);}
    else
    {
      auto &w=f.world;auto &mesh=w.GetMeshService();using Owners=CoordinatorPhysicalWriterProbe;
      const auto before_owner=Owners::DeliveryOwners(w,f.publisher);bool propagated=false;
      {observation::Scope denied(static_cast<size_t>(prefix));Witness::Scope observed(watch);
        try{Shared::Operation(f);}catch(const std::bad_alloc &){propagated=true;}}
      out["ordinary_refusals"]=observation::Snapshot().refusals;out["bad_alloc_propagated"]=propagated;
      out["before_owner"]=before_owner;out["refusal_owner"]=Owners::DeliveryOwners(w,f.publisher);
      out["refusal_operation"]=Shared::Report(Shared::Capture(f));
      out["attempts"]=watch.attempts;out["request_sizes"]=Json::array();
      for(size_t n=0;n<std::min(watch.attempts,watch.sizes.size());++n)out["request_sizes"].push_back(watch.sizes[n]);
      if(Shared::Pair(f))
      {
        out["operation_steps"]=f.operation_steps;out["frame_between"]=f.frame_between;
        out["first"]=Shared::Report(f.first);
        out["second_owner"]=Owners::DeliveryOwners(w,f.second);
        out["target_owner"]=Owners::DeliveryOwners(w,f.target);
        out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);
        out["record_node_requests"]=watch.nodes;
        Shared::Native::Require((f.operation_steps&18)==18&&(selected!=48||f.frame_between),"actual pair continuation not yet executed;do not replay producer/frame");
        Shared::Native::Require(out["ordinary_refusals"].get<size_t>()>0&&out["refusal_operation"]["data_preserved"]&&
          out["refusal_operation"]["accepted_record_preserved"]&&out["refusal_owner"]["accepted_work_owned"]&&out["second_owner"]["accepted_work_owned"],"actual pair refusal data and both owners");
        coordinator_physical_writer_fixture::Witness recovery{w,w.GetColumnRecords(),Shared::Owner(w),mesh.GetCache().GetCaptureStore().WorldEpoch()};
        bool complete=false;unsigned rounds=0;
        for(;rounds<32;++rounds)
        {
          Shared::InTime(f);UFrameDeadline::Get().BeginFrame(50);
          {coordinator_physical_writer_fixture::Witness::Scope observed(recovery);
            Shared::ConsumeDebtRepairs(f,125);mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);}
          const auto state=Shared::Capture(f);const auto data=Shared::DataOperands(f);
          const auto second=Owners::DeliveryOwners(w,f.second);
          const unsigned expected=selected==47?f.before.target_frames+1:
            (f.first.target_frames>f.before.target_frames?f.first.target_frames+1:f.before.target_frames+1);
          complete=state.accepted_record&&state.publisher_current&&state.publisher_drawable&&state.target_current&&
            state.publisher_publication>f.before.publisher_publication&&state.target_publication>f.before.target_publication&&
            w.HasCurrentChunkSlicePublication(f.second)&&mesh.HasDrawableGreedyMesh(f.second)&&second["publication"].get<unsigned>()>1&&
            state.target_frames==expected&&state.target_coalesced&&data["target_voxel"]==8&&data["corner_voxel"]==8&&
            data["corner_record_same"]&&data["corner_voxels_ready"]&&data["corner_current"]&&data["corner_inputs_current"];
          out["after"]=Shared::Report(state);out["data_after"]=data;out["second_after_owner"]=second;
          if(complete){++rounds;break;}
        }
        out["recovery_rounds"]=rounds;out["recovery_source_before_node"]=recovery.semantic;
        Shared::Native::Require(complete&&recovery.semantic,"actual pair normal recovery/current owners/frame admission");
        out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);
        out["status"]="PASS_ORIGINAL_PAIR_REFUSAL_NORMAL_RECOVERY_FULL_B05_OPEN";return out;
      }
      const auto &owned=out["refusal_owner"];const auto &state=out["refusal_operation"];
      out["hot_birth_preserved"]=w.GetColumnRecords().ReadBirthSource().Same(f.before_birth);
      out["accepted_before_retry"]=state["data_preserved"]&&state["accepted_record_preserved"]&&owned["accepted_work_owned"]&&
        owned["incarnation"]==before_owner["incarnation"]&&owned["world_epoch"]==before_owner["world_epoch"]&&
        (selected!=40||state["other_y_mask"].get<unsigned>()==63);
      Shared::Native::Require(out["ordinary_refusals"].get<size_t>()>0&&out["accepted_before_retry"]&&watch.nodes==0&&out["hot_birth_preserved"],
        "original O39-O45 real refusal retains data/record/identity/executable owner and hot source");
      if(Shared::Vertical(f))
      {
        out["vertical_recovery"]=RecoverRejected(f);f.after=Shared::Capture(f);
        out["after"]=Shared::Report(f.after);
        Shared::Native::Require(out["vertical_recovery"]["complete"]&&
          f.after.target_frames==f.before.target_frames&&
          (f.before.target_peer_mask&(1u<<f.face))!=0&&(f.after.target_peer_mask&(1u<<f.face))==0,
          "actual vertical debt/current successor without horizontal admission");
        out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);
        out["status"]="PASS_ORIGINAL_VERTICAL_REFUSAL_NORMAL_RECOVERY_FULL_B05_OPEN";return out;
      }
      if(Shared::Rejected(f))
      {
        out["rejected_recovery"]=RecoverRejected(f);const auto &recovery=out["rejected_recovery"];
        out["recovery_rounds"]=recovery["rounds"];out["recovery_owner"]=recovery["after_owner"];
        out["recovery_source_before_node"]=recovery["source_before_node"];out["recovery_record_node_requests"]=recovery["record_node_requests"];
        out["recovery_complete"]=recovery["complete"];f.after=Shared::Capture(f);
        Shared::Native::Require(out["recovery_complete"],"original unknown/insufficient refusal resolves actual debt and current successor through normal consumers");
      }
      else
      {
        coordinator_physical_writer_fixture::Witness recovery{w,w.GetColumnRecords(),Shared::Owner(w),mesh.GetCache().GetCaptureStore().WorldEpoch()};
        unsigned rounds=0;bool complete=false;
        for(;rounds<8;++rounds)
        {
          Shared::InTime(f);UFrameDeadline::Get().BeginFrame(50);
          {coordinator_physical_writer_fixture::Witness::Scope observed(recovery);
            mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);}
          f.after=Shared::Capture(f);const auto *record=w.GetColumnRecords().Find({f.publisher.x,f.publisher.z});
          complete=f.after.data&&f.after.accepted_record&&f.after.publisher_drawable&&f.after.publisher_current&&
            (selected==38||(f.after.publisher_coverage>0&&f.after.target_current&&f.after.target_publication>f.before.target_publication));
          if(selected<=39)complete=complete&&record&&record->face_debt_mask==0;
          else if(selected==40)complete=complete&&record&&record->face_debt_mask!=0&&f.after.other_y_mask==63;
          else complete=complete&&f.after.target_frames>f.before.target_frames&&f.after.target_coalesced;
          if(complete){++rounds;break;}
        }
        out["recovery_rounds"]=rounds;out["recovery_owner"]=Owners::DeliveryOwners(w,f.publisher);
        out["after"]=Shared::Report(f.after);out["recovery_source_before_node"]=recovery.semantic;out["recovery_record_node_requests"]=recovery.nodes;
        out["recovery_complete"]=complete;
        Shared::Native::Require(complete&&recovery.semantic,"original O39-O45 normal bounded consumers restore current publication/debt and applicable target successor");
      }
    }
    out["attempts"]=watch.attempts;out["record_node_requests"]=watch.nodes;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite complete actual coverage ordinary request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    out["first"]=Shared::Report(f.first);out["after"]=Shared::Report(f.after);out["frame_between"]=f.frame_between;out["operation_steps"]=f.operation_steps;
    if(prefix<0)out["hot_birth_preserved"]=f.world.GetColumnRecords().ReadBirthSource().Same(f.before_birth);
    Shared::Native::Require(watch.nodes==0&&out["hot_birth_preserved"]&&(prefix<0?Shared::OperationComplete(f):out["recovery_complete"].get<bool>()),"actual original coverage source/hot dominance/neighbor/vertical effect");
    out["consumer"]=prefix<0?Shared::Finish(f):Json{{"complete",out["recovery_complete"]},{"publisher_current",f.world.HasCurrentChunkSlicePublication(f.publisher)}};Shared::Native::Require(out["consumer"]["complete"],"actual original current successor or retained unknown/insufficient rejection");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);out["profile"]="flat";
    out["status"]=prefix<0?"PASS_MEASURED_ORIGINAL_COVERAGE_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN":(selected==38?"PASS_ORIGINAL_O39_COVERAGE_REFUSAL_NORMAL_RECOVERY_FULL581_NATIVE_OPEN":(selected==39?"PASS_ORIGINAL_O40_COVERAGE_REFUSAL_NORMAL_RECOVERY_FULL552_NATIVE_OPEN":(Shared::Rejected(f)?"PASS_ORIGINAL_REJECTED_COVERAGE_REFUSAL_NORMAL_RECOVERY_FULL817_NATIVE_OPEN":"PASS_ORIGINAL_KNOWN_COVERAGE_REFUSAL_NORMAL_RECOVERY_FULL817_NATIVE_OPEN")));
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
