#pragma once
#include "Test/TerrainUnscheduledGridFixture.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunGridTextKeys(const std::filesystem::path &report,bool baseline)
{
  Json out={{"status","FAIL"},{"C08_complete",false}};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual text key content");
    struct TextProvider final:IObjectFeaturePlacementStrategy
    {
      mutable size_t input_calls{};
      std::optional<WorldGenWriteExtent> InputWriteExtent(const WorldGenWriteInputView &input,const ObjectFeatureRule &)const override
      {
        ++input_calls;const bool wide=input.Settings.SeedText.compare(0,4,"wide")==0||input.Settings.WorldGenPackId.compare(0,4,"wide")==0||input.Settings.WorldGenPresetId.compare(0,4,"wide")==0||input.WorldgenOwnerPackId.compare(0,4,"wide")==0;
        return WorldGenWriteExtent{0,wide?32:0,0,0};
      }
      std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &ctx,const ObjectFeatureRule &)const override
      {return WorldGenWriteExtent{0,ctx.Settings.SeedText.compare(0,4,"wide")==0?32:0,0,0};}
      bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}
    };
    auto provider=std::make_shared<TextProvider>();const auto mode=static_cast<ObjectFeatureRuleMode>(246);
    Require(UObjectFeatureTypeRegistry::Register("grid_text_source",mode)&&UObjectFeaturePlacementStrategyRegistry::Register(mode,provider),"real text-dependent input provider");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh text-key fixture");
    CooperativeTerrainWorkerSourceProbe::LoadGate(root/"features.json","grid_text_source",mode);
    UWorld world(nullptr,nullptr);Configure(world);auto settings=CooperativeTerrainWorkerSourceProbe::Rich(world.GetProceduralSettings());
    settings.AsyncChunkGeneration=false;settings.SeedText.clear();settings.WorldGenPackId.clear();settings.WorldGenPresetId.clear();world.SetProceduralSettings(settings);
    Session op;op.BeginLoad(world,"unused-text-key");op.InitGenerationGrid(world,true);
    const auto narrow=op.ReadTerrainGenerationPlanSource(world);Require(narrow.InputColumnsUpper()==49&&provider->input_calls>0,"actual provider contributes to prepared grid");
    auto *actual=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(actual!=nullptr,"actual retained text-key generator");
    actual->GetContext().Settings.SeedText="wide";const auto changed=op.ReadTerrainGenerationPlanSource(world);
    out["direct_stale_cache_observed"]=changed.InputColumnsUpper()==49;out["direct_change_rejected"]=!changed.InputColumnsUpper();
    op.AdvanceGeneration(world,0);const auto expanded=op.ReadTerrainGenerationPlanSource(world);
    Require(expanded.InputColumnsUpper()&&*expanded.InputColumnsUpper()>49,"actual new provider text expands prepared area");
    settings.AsyncChunkGeneration=true;world.SetProceduralSettings(settings,false);op.AdvanceParallelGeneration(world,0);
    const auto worker=op.ReadTerrainGenerationPlanSource(world);Require(worker.InputColumnsUpper()==49,"actual narrow worker preparation");
    settings.SeedText="wide";world.SetProceduralSettings(settings,false);const auto worker_changed=op.ReadTerrainGenerationPlanSource(world);
    out["worker_stale_cache_observed"]=worker_changed.InputColumnsUpper()==49;out["worker_change_rejected"]=!worker_changed.InputColumnsUpper();
    out["actual_expanded_direct_upper"]=expanded.InputColumnsUpper().value_or(UINT64_MAX);
    out["provider_calls"]=provider->input_calls;
    if(baseline)
    {
      Require(out["direct_stale_cache_observed"]==true&&out["worker_stale_cache_observed"]==true,"before-fix diagnostic must reproduce both real stale sources");
      out["status"]="EXPECTED_STALE_TEXT_KEY_DIAGNOSTIC";
    }
    else
    {
      Require(out["direct_change_rejected"]==true&&out["worker_change_rejected"]==true,"changed actual text must reject stale cache");
      settings.AsyncChunkGeneration=false;world.SetProceduralSettings(settings);op.InitGenerationGrid(world,true);
      actual=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(actual!=nullptr,"actual final direct text producer");
      auto &ctx=actual->GetContext();Json fields=Json::array();size_t denied_queries=0;
      for(size_t field=0;field<4;++field)
      {
        ctx.Settings.SeedText.clear();ctx.Settings.WorldGenPackId.clear();ctx.Settings.WorldGenPresetId.clear();ctx.WorldgenOwnerPackId.clear();
        op.AdvanceGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual narrow exact-key preparation");
        std::array<std::string*,4> values{&ctx.Settings.SeedText,&ctx.Settings.WorldGenPackId,&ctx.Settings.WorldGenPresetId,&ctx.WorldgenOwnerPackId};
        const auto scalar=MakePipelineSettingsKey(ctx.Settings);*values[field]="wide"+std::string(4096+field,'a'+char(field));
        const auto calls=provider->input_calls;
        Require(MakePipelineSettingsKey(ctx.Settings)==scalar&&!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&provider->input_calls==calls,"same-scalar text change rejects without extent recomputation");
        op.AdvanceGeneration(world,0);const auto published=op.ReadTerrainGenerationPlanSource(world);Require(published.InputColumnsUpper()==63,"exact actual changed text expands direct grid");
        const auto prepared_calls=provider->input_calls;size_t queries;bool okay=true;
        {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainGenerationPlanSource(world);okay&=s.InputColumnsUpper()==63&&op.IsTerrainGenerationPlanSourceCurrent(world,s);}queries=observation::Snapshot().attempts;}
        Require(okay&&!queries&&provider->input_calls==prepared_calls,"long exact text passive queries allocate0 and call no extent provider");denied_queries+=8;
        const auto storage=op.ReadGenerationPlanTextStorage();Require(storage.payload.supported&&!storage.payload.overflow&&storage.requests[field]>4096,"actual retained text allocation measured");
        values[field]->reserve(16384);Require(op.IsTerrainGenerationPlanSourceCurrent(world,published)&&op.ReadGenerationPlanTextStorage().requests==storage.requests,"source text spare capacity does not change semantics or retained key capacity");
        fields.push_back({{"field",field},{"expanded_upper",63},{"query_allocations",queries},{"requests",storage.requests}});
      }
      const auto retained_storage=op.ReadGenerationPlanTextStorage();const auto resident=world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount();
      ctx.Settings.SeedText="wide"+std::string(5000,'s');ctx.Settings.WorldGenPackId="wide"+std::string(5001,'p');ctx.Settings.WorldGenPresetId="wide"+std::string(5002,'r');ctx.WorldgenOwnerPackId="wide"+std::string(5003,'o');
      Json refusals=Json::array();
      for(size_t cutoff=0;cutoff<4;++cutoff)
      {
        size_t attempts;{observation::Scope deny(cutoff);op.PublishGenerationPlanSource(world);attempts=observation::Snapshot().attempts;}
        Require(attempts==cutoff+1&&!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&op.ReadGenerationPlanTextStorage().requests==retained_storage.requests&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==resident,"each exact key copy refusal leaves original metadata measurable and actual terrain unchanged");
        refusals.push_back({{"cutoff",cutoff},{"attempts",attempts}});
      }
      op.AdvanceGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==63,"actual retry recovers all four exact keys");
      const auto all=op.ReadGenerationPlanTextStorage();size_t sum=0;for(auto n:all.requests){Require(n>5000,"all four long text keys own measured requests");sum+=n;}
      Require(all.payload.supported&&all.payload.requested==sum,"exact four-key retained storage total");
      settings.AsyncChunkGeneration=true;settings.SeedText.clear();settings.WorldGenPackId.clear();settings.WorldGenPresetId.clear();world.SetProceduralSettings(settings,false);
      op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual worker narrow inputs");Json workers=Json::array();
      for(size_t field=0;field<3;++field)
      {
        settings.SeedText.clear();settings.WorldGenPackId.clear();settings.WorldGenPresetId.clear();world.SetProceduralSettings(settings,false);op.AdvanceParallelGeneration(world,0);
        std::array<std::string*,3> values{&settings.SeedText,&settings.WorldGenPackId,&settings.WorldGenPresetId};*values[field]="wide"+std::string(4096,'w');
        world.SetProceduralSettings(settings,false);const auto calls=provider->input_calls;
        Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()&&provider->input_calls==calls,"actual worker changed settings text rejects cache");
        op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==63,"actual worker preparation captures exact text");workers.push_back(field);
      }
      settings.SeedText.clear();settings.WorldGenPackId.clear();settings.WorldGenPresetId.clear();world.SetProceduralSettings(settings,false);
      op.ParallelGen->Populator=std::make_unique<UPipelineChunkPopulator>(*world.BlockRegistry,nullptr,"wide"+std::string(4096,'l'));
      op.AdvanceParallelGeneration(world,0);Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==63&&op.Gen.PlanTextKeys[3]==dynamic_cast<UPipelineChunkPopulator*>(op.ParallelGen->Populator.get())->GetQueuedInputOwnerLabel(),"actual retained worker owner label is captured without world-label substitution");
      const auto worker_calls=provider->input_calls;bool passive=true;size_t worker_queries;
      {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainGenerationPlanSource(world);passive&=s.InputColumnsUpper()==63&&op.IsTerrainGenerationPlanSourceCurrent(world,s);}worker_queries=observation::Snapshot().attempts;}
      Require(passive&&!worker_queries&&provider->input_calls==worker_calls,"worker exact keys passive reads allocate0 and run no extent provider");
      op.InitGenerationGrid(world,true);Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"retarget requires actual text-key publication");
      op.BeginLoad(world,"unused-reset-text");Require(op.ReadGenerationPlanTextStorage().payload.requested==0,"operation reset retires all exact-key heap storage");
      out["direct_fields"]=fields;out["copy_refusals"]=refusals;out["worker_fields"]=workers;out["passive_queries"]=denied_queries+8;out["worker_query_allocations"]=worker_queries;
      out["layout"]={{"text_key_fixed_bytes",sizeof(op.Gen.PlanTextKeys)},{"capture_bytes",sizeof(CooperativeTerrainGenerationPlanCapture)},{"source_bytes",sizeof(CooperativeTerrainGenerationPlanSource)},{"session_bytes",sizeof(Session)},{"all_long_requests",all.requests},{"all_long_bytes",all.payload.requested},{"temporary_key_fixed_bytes",sizeof(op.Gen.PlanTextKeys)},{"key_heap_requests_at_most",4},{"reset_text_bytes",op.ReadGenerationPlanTextStorage().payload.requested}};
      Require(sizeof(Session)==1280+sizeof(CooperativeTerrainGenerationPlanCapture)+sizeof(op.Gen.PlanTextKeys),"full fixed session delta repriced");
      out["status"]="PASS_EXACT_TEXT_KEYS_DIRECT_WORKER_REFUSAL_AND_PRICE";
    }
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
