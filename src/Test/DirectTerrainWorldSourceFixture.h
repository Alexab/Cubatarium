#pragma once
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"
#include "World/Streaming/DirectTerrainWorldSource.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunDirect(const std::filesystem::path &report)
{
  Json out={{"schema","direct-terrain-world-source-e06.v1"},{"status","FAIL"},{"cases",Json::array()},{"E06_complete",false},{"N13_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const auto view=[&](UWorld &w){const auto s=ReadDirectTerrainWorldSource(w);Require(s.ColumnsUpper().has_value()&&IsDirectTerrainWorldSourceCurrent(w,s),"actual current direct world contribution");return s;};
    const auto queries=[&](UWorld &w){const auto prior=view(w);const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool okay=true;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=ReadDirectTerrainWorldSource(w);okay&=s.Same(prior)&&IsDirectTerrainWorldSourceCurrent(w,s)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight passive direct queries allocate0 and preserve strong owners");return attempts;};
    UWorld world(nullptr,nullptr);const glm::ivec3 edit(-2000,15,2000);world.BlockWorld.SetBlock(edit,8);auto &manager=world.BlockWorld.GetChunkManager();
    const auto initial=ReadDirectTerrainWorldSource(world);const std::array<bool,3> boundary{initial.creation.declarations==std::array<uint64_t,2>{1,0}&&initial.creation.covered==3,
      world.BlockWorld.GetBlock(edit)==8&&manager.GetResidentTerrainColumnCount()==1&&!world.Streaming->HasStreamer(),
      initial.ColumnsUpper()==1&&IsDirectTerrainWorldSourceCurrent(world,initial)};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[1];out["boundary_covered"]=initial.covered;
    Require(boundary==std::array<bool,3>{true,true,true},"actual direct world-owned source boundary");
    Require(!initial.peer_handoff_complete&&!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"known nonstreaming direct contribution is not a known peer/global bound");
    const auto inactive_queries=queries(world);pass("H1",{{"nonstreaming_direct_upper",1},{"peer_handoff_complete",false},{"query_requests",inactive_queries}});

    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual handoff content");
    CooperativeTerrainHandoffSourceProbe::Configure(world,root/"main");auto &streamer=*world.Streaming->GetStreamer();
    Require(!IsDirectTerrainWorldSourceCurrent(world,initial)&&view(world).creation.epoch==initial.creation.epoch&&view(world).ColumnsUpper()==1&&world.BlockWorld.GetBlock(edit)==8,"real registry/streamer initialization keeps direct data and interval");
    auto old=view(world);world.SetStreamingEnabled(false);Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==1,"real streaming disable preserves direct contribution");old=view(world);world.SetStreamingEnabled(true);
    Require(!IsDirectTerrainWorldSourceCurrent(world,old),"real streaming enable changes association");old=view(world);world.SetEnterSessionPhase(EnterSessionPhase::CooperativeLoad);Require(!IsDirectTerrainWorldSourceCurrent(world,old),"actual entry phase changes association");world.SetEnterSessionPhase(EnterSessionPhase::Done);
    pass("H2",{{"direct_upper_after_init_and_switches",1},{"creation_epoch_preserved",true},{"actual_entry_and_streaming_changes",true}});

    streamer.SetRequiredDataDomain({-20,0,30},0,true);old=view(world);const auto old_interval=old.creation;
    streamer.SetRequiredDataDomain({-71,0,91},2,true);const auto retarget=view(world);
    Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&retarget.creation.Same(old_interval)&&retarget.admission.required.center==glm::ivec3(-71,0,91)&&retarget.admission.required.radius==2,"actual retarget retains direct interval without getter recapture");
    streamer.SetRequiredDataDomain({-71,0,91},2,true);Require(view(world).Same(retarget),"unchanged real required lease changes nothing");
    pass("H3",{{"direct_upper_after_retarget",1},{"unchanged_lease_does_not_recapture",true},{"predecessor_retained",true}});

    world.BeginCooperativeCreate("unused-direct-e06-create",false);auto &op=*world.CoopSession;op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    op.AdvanceParallelGeneration(world,4);CooperativeTerrainWorkerSourceProbe::Wait(op);auto escaped=op.ParallelGen->Completed.DrainAll();Require(escaped.size()==8,"actual eight escaped cooperative families");
    old=view(world);const auto startup=View(world);const auto direct_upper=old.ColumnsUpper();
    Require(startup.worker.outputs.leased==8&&startup.direct.ColumnsUpper()==49&&old.peer_handoff_complete&&*direct_upper>=manager.GetResidentTerrainColumnCount()&&world.BlockWorld.GetBlock(edit)==8,"independent direct and existing N12 sources retain all actual owners");
    op.BeginPrepareEnter();Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==direct_upper&&View(world).worker.outputs.leased==8,"real cooperative handoff does not retire direct or escaped owners");
    old=view(world);streamer.SetRequiredDataDomain({-121,0,141},1,true);Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==direct_upper&&View(world).worker.outputs.leased==8,"retarget with live old output owners keeps both contributions");
    pass("H4",{{"direct_upper",*direct_upper},{"existing_N12_direct_envelope",49},{"escaped_families",8},{"handoff_and_retarget_preserve_all_contributions",true}});

    op.Cancel();old=view(world);world.Streaming->QuiesceBackgroundWork(world,std::chrono::milliseconds(0));Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==direct_upper&&world.BlockWorld.GetBlock(edit)==8,"real quiesce preserves direct data and invalidates context");
    old=view(world);world.Persistence->AbortAsyncChunkIoFor(world,std::chrono::milliseconds(0));Require(!IsDirectTerrainWorldSourceCurrent(world,old),"actual abort invalidates equal-count context");
    UBackgroundQuiesceState background;world.BeginBackgroundQuiesce(background);int quiesce_ticks=0;
    while(!world.TickBackgroundQuiesce(background,std::chrono::milliseconds(0))&&++quiesce_ticks<32)ReadyAllIo(world);
    Require(quiesce_ticks<32&&world.IsBackgroundQuiesceFinished(),"actual budgeted quiesce reaches the real resume precondition");
    old=view(world);world.EnsureStreamingActiveAfterBackgroundQuiesce();Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==direct_upper,"actual resume keeps direct contribution");
    old=view(world);Require(world.Streaming->TryRetireTerrainWorkForWorldReplace()&&!IsDirectTerrainWorldSourceCurrent(world,old)&&view(world).ColumnsUpper()==direct_upper&&world.BlockWorld.GetBlock(edit)==8,"real world-retirement context changes with direct data retained");world.EnsureStreamingActiveAfterBackgroundQuiesce();
    UWorld unknown(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(unknown,root/"unknown");unknown.BlockWorld.SetBlock(edit,8);unknown.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
    unknown.Streaming->GetStreamer()->SetCallbacks(nullptr,nullptr,nullptr,nullptr);const auto unknown_direct=view(unknown);
    Require(unknown_direct.ColumnsUpper()==1&&!unknown_direct.peer_handoff_complete&&!unknown.Streaming->ReadCooperativeTerrainHandoffSource(unknown).ColumnsUpper()&&unknown.BlockWorld.GetBlock(edit)==8,"unknown peer ingress remains explicit;direct contribution is not a global/peer bound");
    ReadyAllIo(unknown);const auto unknown_queries=queries(unknown);pass("H5",{{"quiesce_abort_resume_retirement",true},{"budgeted_quiesce_ticks",quiesce_ticks},{"unknown_peer_direct_upper",1},{"unknown_peer_handoff_complete",false},{"unknown_query_requests",unknown_queries}});

    const auto bank=std::weak_ptr<GenerationResultSourceOwner>(op.WorkerSources);old=view(world);const auto clear_epoch=old.creation.epoch;world.BlockWorld.Clear();const auto cleared=view(world);
    Require(!IsDirectTerrainWorldSourceCurrent(world,old)&&cleared.ColumnsUpper()==0&&cleared.creation.epoch!=clear_epoch&&op.ReadTerrainWorkerSource(world).outputs.leased==8&&!manager.GetResidentTerrainColumnCount(),"actual clear retires installed direct data while escaped worker families remain separate");
    escaped.clear();Require(op.ReadTerrainWorkerSource(world).outputs.leased==0&&!bank.expired(),"actual last escaped retirement frees credits without discarding still-owned session bank");
    DirectTerrainWorldSource expired;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);replaced->BlockWorld.SetBlock({1,1,1},8);expired=view(*replaced);const auto *address=&*replaced;replaced.reset();Require(expired.creation.clock.expired()&&!expired.Complete(),"world destruction expires direct source without strong lifetime pin");
    replaced.emplace(nullptr,nullptr);Require(&*replaced==address&&view(*replaced).ColumnsUpper()==0&&!IsDirectTerrainWorldSourceCurrent(*replaced,expired),"actual same-address replacement has a new known direct0");replaced.reset();
    pass("H6",{{"clear_direct_upper",0},{"clear_escaped_families_retained",8},{"escaped_after_last_retirement",0},{"bank_still_owned_by_session",true},{"same_address_replacement_rejects",true}});

    old=view(world);world.AdvanceStreamingFrameEpoch();Require(!IsDirectTerrainWorldSourceCurrent(world,old),"actual next frame rejects old direct packet");
    old=view(world);auto forged=old;forged.world=&unknown;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"foreign world source rejects");
    forged=old;forged.manager=&unknown;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged manager source rejects");
    forged=old;++forged.creation.declarations[0];Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged actual declaration rejects");forged=old;++forged.creation.epoch;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged clear epoch rejects");
    forged=old;++forged.frame;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged frame rejects");forged=old;forged.registry=&unknown;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged registry rejects");
    forged=old;++forged.admission.required.radius;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged required lease rejects");forged=old;forged.covered&=~64u;Require(!forged.Complete(),"missing actual world-owned row rejects");forged=old;forged.peer_handoff_complete=!forged.peer_handoff_complete;Require(!IsDirectTerrainWorldSourceCurrent(world,forged),"forged peer status rejects");
    const auto saved_frame=world.StreamingFrameEpoch;world.StreamingFrameEpoch=UINT64_MAX;world.AdvanceStreamingFrameEpoch();Require(!ReadDirectTerrainWorldSource(world).ColumnsUpper()&&world.StreamingFrameEpoch==UINT64_MAX,"real exhausted frame cannot wrap into qualification");world.StreamingFrameEpoch=saved_frame+1;
    const auto saved_revision=world.Streaming->TerrainLifecycleRevision;world.Streaming->TerrainLifecycleRevision=UINT64_MAX;world.Streaming->NoteTerrainLifecycleTransition();Require(!ReadDirectTerrainWorldSource(world).ColumnsUpper(),"real exhausted streaming association rejects");world.Streaming->TerrainLifecycleRevision=saved_revision+1;
    const auto saved_operation=op.TerrainLifecycleRevision;op.TerrainLifecycleRevision=UINT64_MAX;op.CancelBackgroundWorkers();Require(!ReadDirectTerrainWorldSource(world).ColumnsUpper(),"real exhausted operation association rejects");op.TerrainLifecycleRevision=saved_operation+1;
    ReadyAllIo(world);const auto active_queries=queries(world);UWorld empty(nullptr,nullptr);const auto empty_queries=queries(empty);
    pass("H7",{{"forged_controls",9},{"actual_exhaustion_controls",3},{"active_query_requests",active_queries},{"empty_query_requests",empty_queries},{"queries_per_state",8},{"new_per_column_fields",0}});
    out["status"]="PASS_FOCUSED_DIRECT_E06_REQUIRES_AFFECTED_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
