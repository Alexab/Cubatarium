#pragma once
#include "Test/BoundaryProjectionFixture.h"
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Test/Native/CoordinatorPhysicalWriterCases.h"

namespace cutum::boundary_repair_lifecycle_fixture
{
using Native=ColumnRecordNativeWriterProbe;
using Json=nlohmann::json;
inline Json Run(const std::string &kind,const std::string &profile)
{
  Json out={{"schema","m05-c05-boundary-queue-lifecycle.v1"},{"status","FAIL"},
    {"case",kind},{"profile",profile},{"stage","entry"},{"C05_complete",false}};
  const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
  try
  {
    Native::Require(kind=="cache-reset"||kind=="world-replace"||kind=="target-remove"||kind=="cancel-keep","finite lifecycle membership");
    Native::Require(profile=="flat"||profile=="full","original supported physical profiles");
    const auto started=std::chrono::steady_clock::now();Native::Deadline deadline;Native::Fixture f;
    auto seconds=[&](){return std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();};
    Native::Configure(f,profile=="flat"?LightingMode::Flat:LightingMode::Full);
    Native::Require(Native::Finish(f)["complete"],"actual initial current physical publication");
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();const auto coord=f.coord;
    const auto *world_address=&w;const auto old_incarnation=w.GetBlockWorld().GetChunkManager().GetChunk(coord)->GetIncarnation();
    const auto old_epoch=cache.GetCaptureStore().WorldEpoch();
    // Real geometry and calculated-light input change,followed by the same
    // public queue notifications used by mesh publication/dependency repair.
    w.GetBlockWorld().SetBlock({9,-40,8},8);Native::Settle(f);
    Native::Require(!cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld()),"actual input change invalidates predecessor");
    cache.QueueMeshDependencyInvalidation(coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);
    cache.QueueStaleLightRemesh(coord,"boundary_lifecycle_actual_input_change");
    const auto old_source=w.GetColumnRecords().ReadBirthSource();
    auto capture=[&]()
    {
      const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
      return Json{{"dependency",cache.GetMeshDependencyInvalidationBacklogN()},{"stale_light",cache.GetStaleLightRemeshBacklogN()},
        {"stale_target",cache.HasPendingStaleLightRemesh(coord)},{"epoch",cache.GetCaptureStore().WorldEpoch()},
        {"incarnation",chunk?chunk->GetIncarnation():0},{"present",chunk!=nullptr},
        {"dirty",mesh.IsChunkMeshDirty(coord)},{"drawable",mesh.HasDrawableGreedyMesh(coord)},
        {"current",w.HasCurrentChunkSlicePublication(coord)},{"publication",cache.GetPublishCount(coord)},
        {"old_source_current",w.GetColumnRecords().IsBirthSourceCurrent(old_source)},
        {"same_world_address",&w==world_address},{"old_voxel",w.GetBlockWorld().GetBlock({8,-40,8})},
        {"edited_voxel",w.GetBlockWorld().GetBlock({9,-40,8})},{"new_voxel",w.GetBlockWorld().GetBlock({10,-40,8})}};
    };
    const auto boundary_before=BoundaryProjectionProbe::Capture(w,coord);
    out["before"]=capture();Native::Require(out["before"]["dependency"]==1&&out["before"]["stale_light"]==1&&
      out["before"]["drawable"]&&out["before"]["old_voxel"]==8&&out["before"]["edited_voxel"]==8,"actual two queue owners and retained predecessor before transition");
    out["stage"]="preconditions_verified";bool replaced=true;
    if(kind=="cache-reset")cache.MarkAllDirtyFromWorld(w.GetBlockWorld(),true);
    else if(kind=="world-replace")replaced=w.TryAbandonTerrainForWorldReplace();
    else if(kind=="target-remove")
    {mesh.RemoveChunk(coord);w.GetBlockWorld().GetChunkManager().RemoveChunk(coord);}
    else mesh.CancelAsyncInFlightKeepDirty();
    const auto boundary_absent=BoundaryProjectionProbe::Capture(w,coord);
    out["after"]=capture();out["operation_accepted"]=replaced;out["stage"]="operation_completed";
    const auto &a=out["after"];
    const bool retired=a["dependency"]==0&&a["stale_light"]==0;
    bool gate=replaced;
    if(kind=="cancel-keep")gate=gate&&a["dependency"]==1&&a["stale_light"]==1&&a["old_voxel"]==8&&a["edited_voxel"]==8&&a["drawable"];
    else gate=gate&&retired;
    if(kind=="cache-reset")gate=gate&&a["epoch"].get<uint64_t>()>old_epoch&&a["incarnation"]==old_incarnation&&a["old_source_current"]==out["before"]["old_source_current"]&&a["dirty"]&&a["old_voxel"]==8&&a["edited_voxel"]==8;
    if(kind=="world-replace")gate=gate&&a["epoch"].get<uint64_t>()>old_epoch&&!a["present"]&&!a["old_source_current"]&&!a["drawable"]&&a["old_voxel"]==0&&a["edited_voxel"]==0;
    if(kind=="target-remove")gate=gate&&!a["present"]&&!a["drawable"]&&a["old_voxel"]==0;
    out["transition_gate"]=gate;
    if(kind=="world-replace"||kind=="target-remove")w.GetBlockWorld().SetBlock({10,-40,8},8);
    Native::Settle(f);
    if(profile=="full"&&cache.GetCaptureStore().WorldEpoch()!=old_epoch)
    {
      const auto light=w.GetBlockWorld().CaptureRenderLightSnapshot(coord);
      Native::Require(light&&f.bindings.BeginWorld(cache.GetCaptureStore().WorldEpoch(),light->GeometryInputs().world_geometry_identity,16,8u*SectionLightVolume::CellCount,8),"actual Full provider handoff to new world epoch");
      out["provider_world_handoff"]=true;
    }
    else out["provider_world_handoff"]=false;
    mesh.MarkDirty(coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);
    bool current=false;unsigned rounds=0;
    for(;rounds<8;++rounds)
    {
      Native::Require(seconds()<=10,"original ten-second lifecycle completion bound");UFrameDeadline::Get().BeginFrame(50);
      mesh.SetMeshRebuildFocus({coord.x,0,coord.z},2,1);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);
      if(w.HasCurrentChunkSlicePublication(coord)){current=true;++rounds;break;}
    }
    if(kind=="world-replace")out["projection"]=BoundaryProjectionProbe::Transition(w,coord,boundary_before,boundary_absent);
    out["consumer"]=capture();out["recovery_rounds"]=rounds;out["physical_seconds"]=seconds();
    out["consumer_owner"]=CoordinatorPhysicalWriterProbe::DeliveryOwners(w,coord);
    out["consumer_policy"]=CoordinatorPhysicalWriterProbe::MeshConsumerPolicy(w);
    bool consumer=current&&out["consumer"]["same_world_address"];
    if(kind=="world-replace"||kind=="target-remove")consumer=consumer&&out["consumer"]["incarnation"]!=old_incarnation&&out["consumer"]["new_voxel"]==8&&out["consumer"]["old_voxel"]==0&&out["consumer"]["edited_voxel"]==0;
    else consumer=consumer&&out["consumer"]["old_voxel"]==8&&out["consumer"]["edited_voxel"]==8;
    out["consumer_gate"]=consumer;Native::Require(seconds()<=10,"original ten-second lifecycle completion bound");
    out["status"]=gate&&consumer?"PASS_ACTUAL_BOUNDARY_QUEUE_LIFECYCLE_C05_OPEN":"FAIL_ACTUAL_BOUNDARY_QUEUE_LIFECYCLE";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
