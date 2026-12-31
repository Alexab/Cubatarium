#pragma once
#include "Test/TerrainQueuedPublicationFixture.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunUnscheduledGrid(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C08_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual grid content");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh grid fixture");
    UObjectLibrary objects;UWorld world(nullptr,nullptr);Configure(world);world.ObjectLibrary=&objects;
    Session op;op.BeginLoad(world,"unused-grid-source");op.InitGenerationGrid(world,true);
    const auto first=op.ReadTerrainGenerationPlanSource(world);
    out["initial"]={{"upper",first.InputColumnsUpper().value_or(UINT64_MAX)},{"capture_known",first.capture.known},{"known",first.known},{"rows",first.direct_rows},{"worker_rows",first.worker_rows}};
    Require(first.InputColumnsUpper()==49&&first.direct_rows==9409&&first.worker_rows==49&&first.Remaining()==9409&&op.IsTerrainGenerationPlanSourceCurrent(world,first)&&!world.BlockWorld.HasAnyNonAir(),"actual direct grid publishes before first sample");
    pass("G01",out["initial"]);
    const auto owners=UObjectFeatureConfigStorage::GetSnapshot().use_count();bool passive=true;size_t allocations;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainGenerationPlanSource(world);passive&=s.InputColumnsUpper()==49&&op.IsTerrainGenerationPlanSourceCurrent(world,s);}allocations=observation::Snapshot().attempts;}
    Require(passive&&!allocations&&owners==UObjectFeatureConfigStorage::GetSnapshot().use_count()&&!world.BlockWorld.HasAnyNonAir(),"passive source queries allocate0 and preserve owners and world");
    op.AdvanceGeneration(world,1);const auto partial=op.ReadTerrainGenerationPlanSource(world);
    Require(partial.InputColumnsUpper()==49&&partial.Remaining()==9408&&!op.IsTerrainGenerationPlanSourceCurrent(world,first)&&world.BlockWorld.HasAnyNonAir(),"actual first sample consumes only its real cursor");
    pass("G02",{{"queries",8},{"allocations",allocations},{"remaining",partial.Remaining()}});
    auto external=world.GetProceduralSettings();external.Seed+=7;world.SetProceduralSettings(external,false);
    Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"retained direct settings define actual pipeline input");
    external.AsyncChunkGeneration=true;world.SetProceduralSettings(external,false);
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"route change rejects direct cache");
    op.AdvanceParallelGeneration(world,0);const auto prepared=op.ReadTerrainGenerationPlanSource(world);
    Require(prepared.InputColumnsUpper()==49&&prepared.worker&&prepared.Remaining()==49&&op.ParallelGen&&op.Gen.GenChunkScheduleIndex==0,"actual worker preparation publishes before dispatch");
    pass("G03",{{"retained_direct_settings",true},{"route_change_rejected",true},{"worker_prepared_upper",49}});
    op.AdvanceParallelGeneration(world,1);CooperativeTerrainWorkerSourceProbe::Wait(op);
    const auto worker=op.ReadTerrainGenerationPlanSource(world);auto &bank=op.WorkerSources->bank;
    const auto output=bank.ReadAdmitted(op.ParallelGen->Populator->ReadQueuedInputEnvironment());
    Require(worker.InputColumnsUpper()==49&&worker.Remaining()<49&&worker.Remaining()>0&&output.ColumnsUpper()&&output.leased>0,"unscheduled suffix and physical worker outputs remain separate");
    auto retained=op.ParallelGen->Completed.DrainAll();Require(!retained.empty(),"actual completed original outputs retained");
    pass("G04",{{"remaining",worker.Remaining()},{"physical_outputs",output.leased},{"physical_upper",output.columns}});
    external.Seed++;world.SetProceduralSettings(external,false);
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"worker settings change rejects cache without discarding output");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual worker refresh captures changed settings");
    Require(UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json"),"actual feature content replacement");
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"feature replacement rejects stale weak content key");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual refresh captures new feature input");
    CooperativeTerrainDirectSourceProbe::Prefab(objects,*world.BlockRegistry,root/"prefab",false);
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"actual library mutation rejects plan and retains outputs");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49&&bank.ReadAdmitted(op.ParallelGen->Populator->ReadQueuedInputEnvironment()).ColumnsUpper()==output.columns,"refreshed suffix and finalized original outputs qualified independently");
    struct AddedProvider final:IObjectFeaturePlacementStrategy
    {bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}};
    Require(UObjectFeaturePlacementStrategyRegistry::Register(static_cast<ObjectFeatureRuleMode>(245),std::make_shared<AddedProvider>()),"actual provider registry addition");
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"provider version change rejects plan without losing results");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual refresh after provider addition");
    op.ParallelGen->Populator=std::make_unique<UPipelineChunkPopulator>(*world.BlockRegistry,&objects,std::string{});
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"actual producer replacement rejects old cache");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual replacement producer prepares source");
    external.SeedText=std::string(8192,'g');world.SetProceduralSettings(external,false);size_t refused;
    {observation::Scope deny(0);op.PublishGenerationPlanSource(world,&world.GetProceduralSettings());refused=observation::Snapshot().attempts;}
    Require(refused==1&&!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"actual metadata copy refusal rejects only proof and preserves results");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual preparation recovers metadata source");
    pass("G05",{{"settings_content_library_provider_changes_rejected",true},{"producer_replacement_rejected",true},{"metadata_refusal_attempts",refused},{"actual_refresh",true},{"original_output_owners",output.leased}});
    const auto current=op.ReadTerrainGenerationPlanSource(world);auto forged=current;++forged.frame;
    Require(!op.IsTerrainGenerationPlanSourceCurrent(world,forged),"forged frame rejects");forged=current;++forged.capture.envelope.max_x;
    Require(!op.IsTerrainGenerationPlanSourceCurrent(world,forged),"forged domain rejects");
    forged=current;{UBlockWorld temporary;forged.clock=temporary.GetChunkManager().GetInputRevisionIdentity();}
    Require(!forged.InputColumnsUpper()&&!op.IsTerrainGenerationPlanSourceCurrent(world,forged),"actual expired manager clock rejects");
    op.Gen.PlanSource.known=false;Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"absent published input rejects");
    op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual preparation restores absent input");
    UWorld foreign(nullptr,nullptr);Configure(foreign);Require(!op.ReadTerrainGenerationPlanSource(foreign).InputColumnsUpper()&&!op.IsTerrainGenerationPlanSourceCurrent(foreign,current),"foreign world rejects");
    op.InitGenerationGrid(world,true);Require(!op.IsTerrainGenerationPlanSourceCurrent(world,current)&&!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"actual retarget invalidates cache without losing original outputs");
    op.AdvanceParallelGeneration(world,0);const auto restored=op.ReadTerrainGenerationPlanSource(world);Require(restored.InputColumnsUpper()==49,"actual retarget preparation restores source");
    world.RenderDistanceChunks=INT_MAX;bool invalid=false;try{op.InitGenerationGrid(world,true);}catch(const std::length_error &){invalid=true;}
    Require(invalid&&!op.Gen.GridReady&&!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&bank.Read().leased==output.leased,"actual invalid grid rejects and preserves owned outputs");world.RenderDistanceChunks=1;
    retained.clear();Require(bank.Read().leased==0,"original escaped outputs release only at actual final owner");
    external.AsyncChunkGeneration=false;world.SetProceduralSettings(external);op.BeginLoad(world,"unused-grid-finish");op.InitGenerationGrid(world,true);
    CooperativeTerrainDirectSourceProbe::Finish(op,world);const auto empty=op.ReadTerrainGenerationPlanSource(world);
    Require(empty.InputColumnsUpper()==0&&empty.Remaining()==0&&op.IsTerrainGenerationPlanSourceCurrent(world,empty),"actual finite direct completion publishes explicit empty suffix");
    op.BeginLoad(world,"unused-grid-new-operation");op.InitGenerationGrid(world,true);
    Require(!op.IsTerrainGenerationPlanSourceCurrent(world,empty)&&op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"new actual operation rejects old completed snapshot");
    auto *actual=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(actual!=nullptr,"actual direct callback control producer");
    const auto callback=actual->GetContext().OnColumnMeshDirty;actual->GetContext().OnColumnMeshDirty=[](int,int,int,int){};
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"changed unknown callback rejects prepared cache");actual->GetContext().OnColumnMeshDirty=callback;
    Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"original actual callback restores coherent source");
    const auto label=actual->GetContext().WorldgenOwnerPackId;actual->GetContext().WorldgenOwnerPackId="unqualified-custom-owner";
    Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"changed owner label rejects prepared cache");actual->GetContext().WorldgenOwnerPackId=label;
    Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"original owner label restores coherent source");
    pass("G06",{{"foreign_forged_expired_missing_retarget_invalid_operation_rejected",true},{"changed_callback_and_owner_label_rejected",true},{"retained_outputs_released_by_owner",true},{"actual_completed_suffix",0}});
    out["layout"]={{"capture_bytes",sizeof(CooperativeTerrainGenerationPlanCapture)},{"source_bytes",sizeof(CooperativeTerrainGenerationPlanSource)},{"session_bytes",sizeof(Session)},{"prior_session_bytes",1280},{"settings_key_bytes",sizeof(PipelineSettingsKey)},{"weak_keys_per_capture",6},{"text_key_fixed_bytes",sizeof(op.Gen.PlanTextKeys)},{"retained_text_requests",op.ReadGenerationPlanTextStorage().requests},{"retained_text_bytes",op.ReadGenerationPlanTextStorage().payload.requested}};
    Require(sizeof(Session)==1280+sizeof(CooperativeTerrainGenerationPlanCapture)+sizeof(op.Gen.PlanTextKeys),"fixed capture plus four private text values are entire session growth");
    const auto weak=GetPipelineWeakShellLayout();Require(weak.supported,"actual default weak factories supported");
    out["layout"]["weak_control_requests"]=weak.requests;out["layout"]["weak_control_upper_bytes"]=weak.per_thread_upper;
    out["layout"]["temporary_settings_copies"]=2;out["layout"]["temporary_settings_value_bytes"]=sizeof(ProceduralSettings);
    out["layout"]["temporary_text_bytes_per_copy"]=RuntimeSettingsTextCapacityBytes(external);
    pass("G07",out["layout"]);
    out["status"]="PASS_REAL_UNSCHEDULED_GRID_SOURCE_FULL_TERRAIN_UNION_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
