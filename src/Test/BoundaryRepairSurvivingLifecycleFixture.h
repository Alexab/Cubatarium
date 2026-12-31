#pragma once
#include "Test/BoundaryRepairLifecycleFixture.h"
#include <optional>

namespace cutum::boundary_repair_surviving_lifecycle_fixture
{
using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
inline void Settle(Native::Fixture &f,const std::vector<glm::ivec3> &coords,Json *proof=nullptr)
{
  auto &w=f.world;
  if(f.mode==LightingMode::Flat)w.GetLightingPipeline().FillAllLoadedChunks(w.GetBlockWorld());
  else
  {
    RelightJobSpec spec;spec.min_world_y=-48;spec.max_world_y=-33;
    auto snapshot=UChunkRelightSnapshot::CaptureSections(w.GetBlockWorld(),spec,coords);
    snapshot.SetInputCatalog(w.GetBlockRegistry().GetDefinitionsCatalogSnapshot());
    const auto result=snapshot.Compute(w.GetBlockRegistry());
    if(proof)
    {
      *proof=Json{{"inputs_complete",result.inputs_complete},{"read_set",Json::array()}};
      for(const auto &stamp:result.read_set)(*proof)["read_set"].push_back({{"coord",{stamp.coord.x,stamp.coord.y,stamp.coord.z}},{"incarnation",stamp.incarnation}});
    }
    Native::Require(result.inputs_complete&&result.chunks.size()==coords.size(),"real surviving-world Full field computation");
    for(const auto &chunk:result.chunks)InstallComputedLight(w.GetBlockWorld(),chunk,true,true);
    Native::Require(w.GetBlockWorld().RecordLightCalculation(result,w.GetBlockRegistry().GetDefinitionsCatalogSnapshot())==coords.size(),"real surviving-world Full light certificates");
  }
  for(auto coord:coords)
  {w.NoteChunkSliceLightCalculationSettled(coord);Native::Require(w.HasCurrentChunkSliceLightSettlement(coord),"actual section settlement");}
}
inline Json LastOwner(const std::string &profile)
{
  Json out={{"schema","m05-c05-surviving-lifecycle.v1"},{"case","last-owner"},{"profile",profile},{"stage","entry"},{"status","FAIL"},{"C05_complete",false}};
  try
  {
    const auto started=std::chrono::steady_clock::now();Native::Deadline deadline;
    std::optional<Native::Fixture> storage;storage.emplace();
    Native::Configure(*storage,profile=="full"?LightingMode::Full:LightingMode::Flat);Native::Require(Native::Finish(*storage)["complete"],"actual owned predecessor");
    auto &w=storage->world;auto &cache=w.GetMeshService().GetCache();
    w.GetBlockWorld().SetBlock({9,-40,8},8);Native::Settle(*storage);
    cache.QueueMeshDependencyInvalidation(storage->coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);cache.QueueStaleLightRemesh(storage->coord,"last_owned_boundary_input");
    const auto source=w.GetColumnRecords().ReadBirthSource();const auto *address=&w;
    std::weak_ptr<SectionRenderLightBinding> binding=cache.GetPublishedRenderLightBinding(storage->coord);
    Native::Require(cache.GetMeshDependencyInvalidationBacklogN()==1&&cache.GetStaleLightRemeshBacklogN()==1&&source.Known()&&(profile=="flat"||!binding.expired()),"actual queued last-world owner and borrowed source/binding");
    out["before"]={{"dependency",1},{"stale_light",1},{"source_current",w.GetColumnRecords().IsBirthSourceCurrent(source)},{"full_binding_borrowed",profile=="full"}};out["stage"]="preconditions_verified";
    storage.reset();out["stage"]="operation_completed";
    size_t requests=0;bool rejected=true;
    {observation::Scope denied(0);for(int n=0;n<8;++n)rejected=rejected&&!source.Known()&&!source.NodeBytesUpper()&&!source.ProducerAttemptsUpper();requests=observation::Snapshot().attempts;}
    out["after"]={{"clock_expired",source.clock.expired()},{"binding_expired",binding.expired()},{"expired_queries_rejected",rejected},{"query_requests",requests}};
    Native::Require(source.clock.expired()&&binding.expired()&&rejected&&requests==0,"actual last owner releases binding and expires allocation-free borrowed source");
    storage.emplace();auto &next=storage->world;
    const bool same=&next==address,foreign=!next.GetColumnRecords().IsBirthSourceCurrent(source);
    Native::Require(same&&foreign,"same-address reconstructed world rejects retired source");
    Native::Configure(*storage,profile=="full"?LightingMode::Full:LightingMode::Flat);Native::Require(Native::Finish(*storage)["complete"],"actual replacement current publication");
    out["consumer"]={{"same_address",same},{"old_source_rejected",foreign},{"current",next.HasCurrentChunkSlicePublication(storage->coord)},{"new_source_current",next.GetColumnRecords().IsBirthSourceCurrent(next.GetColumnRecords().ReadBirthSource())}};
    out["physical_seconds"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();Native::Require(out["physical_seconds"].get<double>()<=10,"original ten-second surviving lifecycle bound");
    out["status"]="PASS_ACTUAL_LAST_BOUNDARY_OWNER_AND_SAME_ADDRESS_REPLACEMENT_C05_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json Run(const std::string &kind,const std::string &profile)
{
  const auto &caps=GetActiveRenderBackendCaps();
  if(kind=="last-owner")
  {auto out=LastOwner(profile);out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};return out;}
  Json out={{"schema","m05-c05-surviving-lifecycle.v1"},{"case",kind},{"profile",profile},{"stage","entry"},{"status","FAIL"},{"C05_complete",false}};
  out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
  try
  {
    Native::Require(kind=="peer-remove"||kind=="target-remove-independent"||kind=="retarget"||kind=="quiesce"||kind=="entry"||kind=="terminal-cancel","finite surviving lifecycle membership");
    Native::Require(profile=="flat"||profile=="full","finite lighting profile");
    const auto started=std::chrono::steady_clock::now();Native::Deadline deadline;Native::Fixture f;
    auto seconds=[&](){return std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();};
    Native::Configure(f,profile=="full"?LightingMode::Full:LightingMode::Flat);Native::Require(Native::Finish(f)["complete"],"initial current physical target");
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto target=f.coord;const glm::ivec3 peer(-1,-3,0),other(6,-3,0);
    const auto peer_block=peer*16+glm::ivec3(8),other_block=other*16+glm::ivec3(8);
    w.GetBlockWorld().SetBlock(peer_block,8);w.GetBlockWorld().SetBlock(other_block,8);
    if(profile=="full")
    {
      Settle(f,{target,peer});Settle(f,{other},&out["independent_light_input"]);
      for(const auto &stamp:out["independent_light_input"]["read_set"])
        Native::Require(stamp["coord"]!=Json::array({target.x,target.y,target.z})&&stamp["coord"]!=Json::array({peer.x,peer.y,peer.z}),"independent Full calculation excludes target and peer inputs");
    }
    else Settle(f,{target,peer,other});
    for(auto coord:{target,peer,other})
    {mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);Native::Require(w.HasCurrentChunkSlicePublication(coord),"real current three-chunk scene");}
    const auto other_publication=cache.GetPublishCount(other);const auto epoch=cache.GetCaptureStore().WorldEpoch();
    w.GetBlockWorld().SetBlock({9,-40,8},8);Settle(f,{target,peer});
    for(auto coord:{target,peer})
    {cache.QueueMeshDependencyInvalidation(coord,MeshRevisionBumpReason::PriorityLightDependencyRepair);cache.QueueStaleLightRemesh(coord,"surviving_boundary_actual_input");}
    auto capture=[&]()
    {
      auto section=[&](glm::ivec3 coord)
      {
        const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);const auto *d=w.GetRenderDemandStore().Find(coord);
        const auto binding=cache.GetPublishedRenderLightBinding(coord);Json stamps=Json::array();
        if(binding)for(const auto &stamp:binding->GeometryInputs().stamps)stamps.push_back({{"coord",{stamp.coord.x,stamp.coord.y,stamp.coord.z}},{"incarnation",stamp.incarnation}});
        return Json{{"present",chunk!=nullptr},{"incarnation",chunk?chunk->GetIncarnation():0},{"dependency",cache.HasPendingMeshDependencyInvalidation(coord)},
          {"stale_light",cache.HasPendingStaleLightRemesh(coord)},{"drawable",mesh.HasDrawableGreedyMesh(coord)},{"current",w.HasCurrentChunkSlicePublication(coord)},
          {"publication",cache.GetPublishCount(coord)},{"owner",CoordinatorPhysicalWriterProbe::DeliveryOwners(w,coord)},
          {"demand_epoch",d?d->world_epoch:0},{"demand_incarnation",d?d->incarnation:0},{"binding_stamps",stamps},{"binding_epoch",binding?binding->WorldEpoch():0}};
      };
      return Json{{"target",section(target)},{"peer",section(peer)},{"epoch",cache.GetCaptureStore().WorldEpoch()},
        {"target_data",w.GetBlockWorld().GetBlock({8,-40,8})},{"edited_data",w.GetBlockWorld().GetBlock({9,-40,8})},{"new_target_data",w.GetBlockWorld().GetBlock({10,-40,8})},
        {"peer_data",w.GetBlockWorld().GetBlock(peer_block)},{"new_peer_data",w.GetBlockWorld().GetBlock(peer_block+glm::ivec3(1,0,0))},
        {"independent_data",w.GetBlockWorld().GetBlock(other_block)==8},{"independent_publication",cache.GetPublishCount(other)==other_publication},
        {"independent_current",w.HasCurrentChunkSlicePublication(other)},{"quiesced",w.IsBackgroundQuiesceFinished()},{"entry_active",w.IsEnterLitGateActive()}};
    };
    const auto boundary_before=BoundaryProjectionProbe::Capture(w,target);
    out["before"]=capture();Native::Require(out["before"]["target"]["dependency"]&&out["before"]["target"]["stale_light"]&&out["before"]["peer"]["dependency"]&&out["before"]["peer"]["stale_light"]&&out["before"]["independent_current"],"two accepted queue owners and independent current publication");
    out["stage"]="preconditions_verified";
    if(kind=="peer-remove"||kind=="target-remove-independent")
    {const auto removed=kind=="peer-remove"?peer:target;mesh.RemoveChunk(removed);w.GetBlockWorld().GetChunkManager().RemoveChunk(removed);}
    else if(kind=="retarget")
    {
      w.SetSpawnPoint({1608,-40,1608});mesh.SetMeshRebuildFocus(UChunkManager::WorldToChunk(w.GetPreferredLoadFocusBlock()),2,1);UFrameDeadline::Get().BeginFrame(50);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,0,false,0,0.0,true);
    }
    else if(kind=="quiesce")w.QuiesceBackgroundWork(std::chrono::milliseconds(0));
    else if(kind=="terminal-cancel")mesh.CancelAsyncMeshWork();
    else w.BeginEnterLitGate();
    const auto boundary_absent=BoundaryProjectionProbe::Capture(w,target);
    out["after"]=capture();out["stage"]="operation_completed";const auto &a=out["after"];
    auto owned=[](const Json &s){return s["dependency"].get<bool>()||s["stale_light"].get<bool>()||s["owner"]["accepted_work_owned"].get<bool>();};
    bool gate=a["epoch"]==epoch&&a["independent_data"]&&a["independent_publication"]&&a["independent_current"];
    if(kind=="peer-remove")gate=gate&&!a["peer"]["present"]&&!a["peer"]["dependency"]&&!a["peer"]["stale_light"]&&owned(a["target"])&&a["target_data"]==8&&a["edited_data"]==8;
    else if(kind=="target-remove-independent")gate=gate&&!a["target"]["present"]&&!a["target"]["dependency"]&&!a["target"]["stale_light"]&&owned(a["peer"])&&a["peer_data"]==8;
    else gate=gate&&owned(a["target"])&&owned(a["peer"])&&a["target_data"]==8&&a["edited_data"]==8&&a["peer_data"]==8;
    if(kind=="quiesce")gate=gate&&a["quiesced"];if(kind=="entry")gate=gate&&a["entry_active"];
    out["transition_gate"]=gate;
    if(kind=="peer-remove")w.GetBlockWorld().SetBlock(peer_block+glm::ivec3(1,0,0),8);
    if(kind=="target-remove-independent")w.GetBlockWorld().SetBlock({10,-40,8},8);
    if(kind=="retarget")w.SetSpawnPoint({8,-40,8});
    if(kind=="quiesce")w.ResumeAfterSessionSave();if(kind=="entry")w.EndEnterLitGate();
    Settle(f,{target,peer});
    if(kind=="peer-remove")mesh.MarkDirty(peer,MeshRevisionBumpReason::PriorityLightDependencyRepair);
    if(kind=="target-remove-independent")mesh.MarkDirty(target,MeshRevisionBumpReason::PriorityLightDependencyRepair);
    bool complete=false;unsigned rounds=0;
    for(;rounds<8;++rounds)
    {
      Native::Require(seconds()<=10,"original ten-second surviving lifecycle bound");UFrameDeadline::Get().BeginFrame(50);
      mesh.SetMeshRebuildFocus(UChunkManager::WorldToChunk(w.GetPreferredLoadFocusBlock()),2,1);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);
      if(w.HasCurrentChunkSlicePublication(target)&&w.HasCurrentChunkSlicePublication(peer)){complete=true;++rounds;break;}
    }
    if(kind=="peer-remove")out["projection"]=BoundaryProjectionProbe::Transition(w,target,boundary_before,boundary_absent);
    out["consumer"]=capture();out["recovery_rounds"]=rounds;out["physical_seconds"]=seconds();auto &c=out["consumer"];
    complete=complete&&c["independent_data"]&&c["independent_publication"]&&c["independent_current"]&&!c["quiesced"]&&!c["entry_active"];
    if(kind=="peer-remove")complete=complete&&c["peer"]["incarnation"]!=out["before"]["peer"]["incarnation"]&&c["peer_data"]==0&&c["new_peer_data"]==8;
    if(kind=="target-remove-independent")complete=complete&&c["target"]["incarnation"]!=out["before"]["target"]["incarnation"]&&c["target_data"]==0&&c["edited_data"]==0&&c["new_target_data"]==8;
    out["consumer_gate"]=complete;Native::Require(seconds()<=10,"original ten-second surviving lifecycle bound");
    out["status"]=gate&&complete?"PASS_ACTUAL_SURVIVING_BOUNDARY_LIFECYCLE_C05_OPEN":"FAIL_ACTUAL_SURVIVING_BOUNDARY_LIFECYCLE";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
