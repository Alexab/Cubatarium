#pragma once
#include "Test/CooperativeTerrainHandoffSourceFixture.h"
#include "Blocks/BlockDefinitionStorage.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainWorkerSourceProbe::RunQueuedPublication(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"queued_plan_complete",false},{"C08_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual queued source content");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh queued source fixture");
    UObjectLibrary objects;UWorld world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(world);world.ObjectLibrary=&objects;
    Gate gate;Session op;Resume resume{gate,&op};
    struct InputGate final:IObjectFeaturePlacementStrategy
    {
      Gate &gate;std::atomic<bool> wrong_seed{false};explicit InputGate(Gate &g):gate(g){}
      std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{};}
      std::optional<WorldGenWriteExtent> InputWriteExtent(const WorldGenWriteInputView &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{};}
      bool Place(WorldGenContext &ctx,int,int,int,const ObjectFeatureRule &)const override
      {if(ctx.Settings.Seed!=41)const_cast<InputGate*>(this)->wrong_seed=true;gate.Pause();return false;}
    };
    const auto mode=static_cast<ObjectFeatureRuleMode>(244);auto strategy=std::make_shared<InputGate>(gate);
    Require(UObjectFeatureTypeRegistry::Register("queued_input_gate",mode)&&UObjectFeaturePlacementStrategyRegistry::Register(mode,strategy),"input-aware actual feature registered");
    LoadGate(root/"gate.json","queued_input_gate",mode);const auto captured=UObjectFeatureConfigStorage::GetSnapshot();
    auto settings=Rich(world.GetProceduralSettings());settings.SeedText=std::string(4096,'p');world.SetProceduralSettings(settings);
    op.BeginLoad(world,"unused-queued-input-source");op.InitGenerationGrid(world,false);op.AdvanceParallelGeneration(world,4);gate.WaitFor(op.ParallelGen->Pool.GetWorkerCount());
    auto &bank=op.WorkerSources->bank;auto &populator=*op.ParallelGen->Populator;
    const auto environment=populator.ReadQueuedInputEnvironment();const auto active=bank.ReadAdmitted(environment);const auto actual=bank.Read();
    Require(active.ColumnsUpper()&&active.leased==8&&active.planned>0&&actual.preparing>0&&active.columns>=8&&bank.IsAdmittedCurrent(active,environment),"actual queued Preparing physical slots have predispatch footprints");
    pass("P01",{{"leased",active.leased},{"planned",active.planned},{"finalized",active.finalized},{"actual_known",actual.known},{"actual_preparing",actual.preparing},{"admitted_columns",active.columns},{"old_current_output_columns",actual.columns_sum}});
    const auto roots=op.WorkerSources.use_count(),features=captured.use_count();size_t queries=0;bool passive=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto env=populator.ReadQueuedInputEnvironment();const auto s=bank.ReadAdmitted(env);passive&=s.Same(active)&&bank.IsAdmittedCurrent(s,env);}queries=observation::Snapshot().attempts;}
    Require(passive&&!queries&&op.WorkerSources.use_count()==roots&&captured.use_count()==features&&!world.BlockWorld.HasAnyNonAir(),"eight pending input queries allocate0,preserve original owners and world");
    pass("P02",{{"queries",8},{"query_allocations",queries},{"owners_and_world_preserved",true}});
    Require(UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json"),"later actual global content publication");
    Require(UObjectFeatureConfigStorage::GetSnapshot()!=captured&&bank.IsAdmittedCurrent(active,populator.ReadQueuedInputEnvironment()),"old captured request content remains valid after global catalog replacement");
    CooperativeTerrainDirectSourceProbe::Prefab(objects,*world.BlockRegistry,root/"new-prefab",false);
    const auto invalidated=bank.ReadAdmitted(populator.ReadQueuedInputEnvironment());
    Require(!invalidated.ColumnsUpper()&&!bank.IsAdmittedCurrent(active,populator.ReadQueuedInputEnvironment())&&bank.Read().leased==8,"mutable library change rejects active proof without dropping original jobs");
    pass("P03",{{"captured_content_replacement_supported",true},{"library_version_change_rejected",true},{"physical_jobs_retained",8}});
    gate.Release();Wait(op);const auto completed=bank.ReadAdmitted(populator.ReadQueuedInputEnvironment());
    Require(!gate.timeout&&!strategy->wrong_seed&&completed.ColumnsUpper()==8&&completed.finalized==8&&completed.planned==0,"same original jobs finish with actual envelopes and no plan contribution");
    for(const auto &slot:bank.Slots)Require(!slot.live||(slot.plan.environment.registry.expired()&&slot.plan.environment.definitions.expired()),"finished physical results retain no plan weak input keys");
    auto escaped=op.ParallelGen->Completed.DrainAll();op.InitGenerationGrid(world,false);
    Require(op.EnsureParallelGenerationInfrastructure(world)&&bank.ReadAdmitted(op.ParallelGen->Populator->ReadQueuedInputEnvironment()).ColumnsUpper()==8,"old escaped output domain survives grid replacement");
    escaped.clear();Require(bank.Read().leased==0,"last actual escaped family retires physical source");
    pass("P04",{{"same_captured_seed",41},{"finished_actual_columns",8},{"planned_after_finish",0},{"weak_input_keys_retired",true},{"old_grid_output_preserved",true},{"last_owner_released",true}});

    UWorld scheduled(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(scheduled,root/"scheduler");
    auto *scheduler=scheduled.Streaming->GetChunkScheduler();auto *streamer=scheduled.Streaming->GetStreamer();const glm::ivec3 coord(-31,0,42);
    streamer->SetRequiredDataDomain(coord,0,true);Require(scheduler&&scheduler->RequestLoad(coord,1,scheduled.GetProceduralSettings()),"actual scheduler request admitted");
    scheduler->Tick(scheduled.BlockWorld,0,1,0,false,std::nullopt,nullptr,streamer->PrepareTerrainIngress());CooperativeTerrainHandoffSourceProbe::ReadyGeneration(*scheduler);
    const auto ready=scheduler->GetAdmittedGenerationOutputSourceSnapshot();Require(ready.ColumnsUpper()&&ready.leased==1&&ready.finalized==1&&scheduler->IsAdmittedGenerationOutputSourceCurrent(ready),"actual scheduler ready result and original ticket remain qualified");
    scheduler->Tick(scheduled.BlockWorld,1,0,0,false,streamer->GetTerrainColumnAdmissionLimit(),streamer->GetEntryTerrainReserve(),streamer->PrepareTerrainIngress());
    Require(scheduler->GetAdmittedGenerationOutputSourceSnapshot().ColumnsUpper()==0&&scheduled.BlockWorld.HasAnyNonAir(),"actual original scheduler consumer installs and retires result");
    pass("P05",{{"actual_scheduler_ready_columns",ready.columns},{"actual_install_and_retirement",true}});

    UPipelineChunkPopulator producer(*world.BlockRegistry,&objects,{});ChunkPopulateRequest request;request.chunkCoord={0,0,0};request.settings=world.GetProceduralSettings();request.settings.Generator=ProceduralGenerator::Flat;
    request.settings.SeedText=std::string(8192,'r');request.content=CaptureWorldGenContentSnapshot();
    const auto good=producer.ReadQueuedInputSource(request);Require(good.Complete(),"same actual request input supported");size_t refused_requests;GenerationQueuedInputSource refused;
    {observation::Scope deny(0);refused=producer.ReadQueuedInputSource(request);refused_requests=observation::Snapshot().attempts;}
    Require(!refused.Complete()&&refused_requests==1&&request.settings.SeedText.size()==8192,"metadata settings refusal returns unknown and preserves original request without recovery allocation");
    auto missing=request;missing.content={};Require(!producer.ReadQueuedInputSource(missing).Complete(),"missing captured content is not zero");
    struct Foreign:UPipelineChunkPopulator{using UPipelineChunkPopulator::UPipelineChunkPopulator;};Foreign foreign(*world.BlockRegistry,&objects,{});
    Require(!foreign.ReadQueuedInputSource(request).Complete(),"unknown derived producer cannot claim actual default input");
    bool constructor_refused=false;size_t constructor_requests;
    {observation::Scope deny(0);try{UObjectLibrary unavailable;}catch(const std::bad_alloc &){constructor_refused=true;}constructor_requests=observation::Snapshot().attempts;}
    Require(constructor_refused&&constructor_requests==1&&!std::is_nothrow_default_constructible_v<UObjectLibrary>,"library member allocation refusal preserves original throwing constructor semantics");
    {auto other=request.content;other.Features=std::make_shared<ObjectFeatureConfig>();UWorldGenContentPinScope pin(other);Require(!producer.ReadQueuedInputSource(request).Complete(),"foreign active content pin cannot qualify different request");}
    pass("P06",{{"metadata_refusal_attempts",refused_requests},{"original_request_preserved",true},{"missing_and_unknown_producer_rejected",true},{"library_constructor_refusal_caught",constructor_refused},{"library_constructor_requests",constructor_requests},{"foreign_pin_rejected",true}});
    auto loan=GenerationColumnSourceLease::TryCreate(op.WorkerSources,true);Require(bool(loan),"actual free physical source slot");bank.PublishPlan(loan->ticket,good);
    const auto live=bank.ReadAdmitted(good.environment);Require(live.ColumnsUpper()==1,"actual published plan with no actual output is finite1");
    auto wrong=loan->ticket;++wrong.serial;bank.PublishPlan(wrong,{});Require(bank.IsAdmittedCurrent(live,good.environment),"foreign ticket cannot overwrite plan");
    auto absent=good.environment;absent.mutable_revision=0;Require(!bank.ReadAdmitted(absent).ColumnsUpper(),"missing environment rejects");
    Require(!bank.ReadAdmitted(ready.environment).ColumnsUpper(),"foreign actual registry environment rejects active input");
    GenerationInputEnvironment expired;{UBlockRegistry registry(nullptr);UPipelineChunkPopulator temporary(registry,nullptr,{});expired=temporary.ReadQueuedInputEnvironment();}
    Require(!expired.Complete()&&!bank.ReadAdmitted(expired).ColumnsUpper(),"expired registry environment rejects");
    auto exhausted=good.environment;exhausted.mutable_revision=UINT64_MAX;Require(!bank.ReadAdmitted(exhausted).ColumnsUpper(),"exhausted revision not supported");
    auto forged=live;++forged.columns;Require(!bank.IsAdmittedCurrent(forged,good.environment),"forged numeric snapshot rejects");
    bank.ReturnedNoStorage(loan->ticket);Require(!bank.IsAdmittedCurrent(live,good.environment)&&bank.ReadAdmitted(good.environment).ColumnsUpper()==0,"actual empty finalization invalidates plan snapshot");loan.reset();Require(bank.Read().leased==0,"actual empty owner retires");
    pass("P07",{{"wrong_ticket_missing_exhausted_forged_stale_rejected",true},{"explicit_empty_and_last_owner",true}});
    struct LegacySlot{uint64_t serial{},columns{};uint8_t state{};bool live{},trusted{};};
    struct LegacyBank{std::mutex mutex;std::array<LegacySlot,8> slots;bool overflow{};uint64_t revision{};};
    Require(sizeof(GenerationColumnSourceBank)==sizeof(LegacyBank)+8*sizeof(GenerationQueuedInputSource)&&sizeof(GenerationQueuedInputSource)==72&&sizeof(GenerationColumnSourceBank::Slot)==96,"fixed eight-slot metadata repriced exactly");
    out["layout"]={{"legacy_bank_bytes",sizeof(LegacyBank)},{"bank_bytes",sizeof(GenerationColumnSourceBank)},{"bank_added_bytes",sizeof(GenerationColumnSourceBank)-sizeof(LegacyBank)},{"slot_bytes",sizeof(GenerationColumnSourceBank::Slot)},{"planned_source_bytes",sizeof(GenerationQueuedInputSource)},{"environment_bytes",sizeof(GenerationInputEnvironment)},{"admitted_snapshot_bytes",sizeof(GenerationColumnSourceBank::AdmittedSummary)},{"root_bytes",sizeof(GenerationResultSourceOwner)},{"lease_bytes",sizeof(GenerationColumnSourceLease)},{"request_bytes",sizeof(ChunkPopulateRequest)},{"result_bytes",sizeof(ChunkPopulateResult)},{"buffer_bytes",sizeof(UChunkBuffer)},{"mutable_revision_static_bytes",sizeof(WorldGenMutableInputRevision)},{"temporary_settings_value_bytes",sizeof(ProceduralSettings)},{"temporary_settings_text_bytes",RuntimeSettingsTextCapacityBytes(request.settings)},{"max_planned_weak_keys",16}};
#if defined(_WIN64) && defined(_MSVC_STL_VERSION)
    out["layout"]["registry_weak_control_bytes"]=sizeof(std::_Ref_count_obj2<const unsigned char>);
    out["layout"]["definition_weak_control_bytes"]=sizeof(std::_Ref_count_obj2<BlockDefinitionCatalog>);
    out["layout"]["bank_weak_control_upper_bytes"]=8*(sizeof(std::_Ref_count_obj2<const unsigned char>)+sizeof(std::_Ref_count_obj2<BlockDefinitionCatalog>));
#endif
    pass("P08",{{"fixed_bank_added_bytes",576},{"new_heap_control_blocks",0},{"weak_keys_bounded_and_clear_at_finalization",true},{"physical_capacity",8}});
    out["status"]="PASS_REAL_QUEUED_INPUT_PUBLICATION_UNSCHEDULED_GRID_AND_JOIN_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
