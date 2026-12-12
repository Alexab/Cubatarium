#pragma once
#include "Test/TerrainGridTextKeysFixture.h"
#include <new>

namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunGridConfiguration(const std::filesystem::path &report,bool baseline)
{
  Json out={{"status","FAIL"},{"C08_complete",false}};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual configuration source content");
    struct WideProvider final:IObjectFeaturePlacementStrategy
    {
      mutable size_t calls{};
      std::optional<WorldGenWriteExtent> InputWriteExtent(const WorldGenWriteInputView &,const ObjectFeatureRule &)const override{++calls;return WorldGenWriteExtent{0,32,0,0};}
      std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{0,32,0,0};}
      bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}
    };
    auto provider=std::make_shared<WideProvider>();const auto mode=static_cast<ObjectFeatureRuleMode>(247);
    Require(UObjectFeatureTypeRegistry::Register("grid_configuration_source",mode)&&UObjectFeaturePlacementStrategyRegistry::Register(mode,provider),"real configured feature provider");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh configuration source fixture");
    CooperativeTerrainWorkerSourceProbe::LoadGate(root/"features.json","grid_configuration_source",mode);
    UWorld world(nullptr,nullptr),foreign(nullptr,nullptr);Configure(world);Configure(foreign);
    auto settings=CooperativeTerrainWorkerSourceProbe::Rich(world.GetProceduralSettings());settings.AsyncChunkGeneration=false;world.SetProceduralSettings(settings);
    const glm::ivec3 edit(-2000,15,2000);world.BlockWorld.SetBlock(edit,8);
    ComposableWorldGenConfig narrow;narrow.TerrainMode=ComposableTerrainMode::NoiseHeightmap;narrow.Decoration=false;
    const auto context=[&](UBlockWorld &target,UBlockRegistry &registry){auto ctx=CooperativeTerrainDirectSourceProbe::Context(target,registry,settings);ctx.ObjectFeatures=&world.GetResolvedObjectFeatures();return ctx;};
    world.WorldGen=std::make_unique<UComposableWorldGenerator>(context(world.BlockWorld,*world.BlockRegistry),narrow);
    Session op;op.BeginLoad(world,"unused-config-source");op.InitGenerationGrid(world,true);
    auto *actual=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(actual&&op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49,"actual narrow configuration prepared");
    const auto address=actual;
    const auto rebuild=[&](UBlockWorld &target,UBlockRegistry &registry,const ComposableWorldGenConfig &config)
    {
      auto ctx=context(target,registry);auto *storage=static_cast<UComposableWorldGenerator*>(world.WorldGen.release());
      Require(storage==address,"same actual owned allocation");storage->~UComposableWorldGenerator();
      try{actual=new(storage) UComposableWorldGenerator(std::move(ctx),config);world.WorldGen.reset(actual);}
      catch(...){::operator delete(storage);throw;}
      Require(actual==address,"actual builtin producer address deliberately reused");
    };
    auto wide=narrow;wide.Decoration=true;const auto first=op.ReadTerrainGenerationPlanSource(world);
    rebuild(world.BlockWorld,*world.BlockRegistry,wide);const auto changed=op.ReadTerrainGenerationPlanSource(world);
    out["same_address_config_stale"]=changed.InputColumnsUpper()==49;out["config_rejected"]=!changed.InputColumnsUpper();
    op.AdvanceGeneration(world,0);const auto expanded=op.ReadTerrainGenerationPlanSource(world);
    Require(expanded.InputColumnsUpper()==63&&provider->calls>0,"actual changed config expands admitted grid to63");
    rebuild(world.BlockWorld,*world.BlockRegistry,narrow);op.AdvanceGeneration(world,0);
    auto &mask=const_cast<WorldGenStageMask&>(actual->GetStageMask());const auto prior_mask=mask;mask.Set(WorldGenStageId::Decoration,true);
    const auto changed_mask=op.ReadTerrainGenerationPlanSource(world);out["mask_stale"]=changed_mask.InputColumnsUpper()==49;out["mask_rejected"]=!changed_mask.InputColumnsUpper();mask=prior_mask;
    rebuild(foreign.BlockWorld,*world.BlockRegistry,narrow);const auto wrong_world=op.ReadTerrainGenerationPlanSource(world);
    out["foreign_world_stale"]=wrong_world.InputColumnsUpper()==49;out["foreign_world_rejected"]=!wrong_world.InputColumnsUpper();
    rebuild(world.BlockWorld,*world.BlockRegistry,narrow);op.AdvanceGeneration(world,0);
    rebuild(world.BlockWorld,*foreign.BlockRegistry,narrow);const auto wrong_registry=op.ReadTerrainGenerationPlanSource(world);
    out["foreign_registry_stale"]=wrong_registry.InputColumnsUpper()==49;out["foreign_registry_rejected"]=!wrong_registry.InputColumnsUpper();
    rebuild(world.BlockWorld,*world.BlockRegistry,narrow);op.AdvanceGeneration(world,0);
    Require(world.BlockWorld.GetBlock(edit)==8&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==1&&!foreign.BlockWorld.HasAnyNonAir(),"configuration probes preserve actual predecessor and foreign world");
    out["expanded_upper"]=expanded.InputColumnsUpper().value_or(UINT64_MAX);out["same_address_rebuilds"]=6;
    if(baseline)
    {
      Require(out["same_address_config_stale"]==true&&out["mask_stale"]==true&&out["foreign_world_stale"]==true&&out["foreign_registry_stale"]==true,"all four baseline input binding gaps reproduced");
      out["status"]="EXPECTED_CONFIGURATION_MASK_AND_CONTEXT_BINDING_DIAGNOSTIC";
    }
    else
    {
      Require(out["config_rejected"]==true&&out["mask_rejected"]==true&&out["foreign_world_rejected"]==true&&out["foreign_registry_rejected"]==true,"actual changed configuration/mask/references reject stale source");
      Require(!op.IsTerrainGenerationPlanSourceCurrent(world,first),"actual publication retires original snapshot");
      auto &config=const_cast<ComposableWorldGenConfig&>(actual->GetConfig());
      const auto current=op.ReadTerrainGenerationPlanSource(world);Require(current.InputColumnsUpper()==49,"restored actual config source");
      std::array<bool ComposableWorldGenConfig::*,16> fields{&ComposableWorldGenConfig::UseBiomeSurface,&ComposableWorldGenConfig::Fluids,&ComposableWorldGenConfig::Ravines,&ComposableWorldGenConfig::Valleys,
          &ComposableWorldGenConfig::Lakes,&ComposableWorldGenConfig::Caves,&ComposableWorldGenConfig::Ores,&ComposableWorldGenConfig::Vegetation,&ComposableWorldGenConfig::GroundCover,&ComposableWorldGenConfig::Decoration,
          &ComposableWorldGenConfig::Structures,&ComposableWorldGenConfig::LavaPools,&ComposableWorldGenConfig::FirePatch,&ComposableWorldGenConfig::Geology,&ComposableWorldGenConfig::Aquifers,&ComposableWorldGenConfig::CaveFeatures};
      const auto calls=provider->calls;const auto owners=provider.use_count();const auto feature_owners=UObjectFeatureConfigStorage::GetSnapshot().use_count();size_t allocations;bool all=true;
      {observation::Scope deny(0);
        for(const auto field:fields){const bool saved=config.*field;config.*field=!saved;all&=!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper();config.*field=saved;all&=op.IsTerrainGenerationPlanSourceCurrent(world,current);}
        const auto terrain=config.TerrainMode;config.TerrainMode=ComposableTerrainMode::Density3D;all&=!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper();config.TerrainMode=terrain;
        const auto height=config.HeightPreset;config.HeightPreset=HeightPreset::BetaRetro;all&=!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper();config.HeightPreset=height;
        auto &actual_mask=const_cast<WorldGenStageMask&>(actual->GetStageMask());const auto bits=actual_mask.Bits;
        for(unsigned bit=0;bit<32;++bit){actual_mask.Bits=bits^(uint32_t{1}<<bit);all&=!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper();actual_mask.Bits=bits;all&=op.IsTerrainGenerationPlanSourceCurrent(world,current);}
        for(int i=0;i<8;++i){const auto s=op.ReadTerrainGenerationPlanSource(world);all&=s.InputColumnsUpper()==49&&op.IsTerrainGenerationPlanSourceCurrent(world,s);}
        allocations=observation::Snapshot().attempts;}
      Require(all&&!allocations&&provider->calls==calls&&provider.use_count()==owners&&UObjectFeatureConfigStorage::GetSnapshot().use_count()==feature_owners,"all18 config fields/all32 stage bits/eight passive queries allocate0 and preserve provider/owners");
      const auto passive_calls=provider->calls-calls;
      auto forged=current;forged.capture.configuration[0]^=1;
      Require(!op.IsTerrainGenerationPlanSourceCurrent(world,forged),"forged configuration snapshot rejects");
      rebuild(world.BlockWorld,*world.BlockRegistry,narrow);
      Require(op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper()==49&&op.IsTerrainGenerationPlanSourceCurrent(world,current),"same-address equivalent semantic inputs retain valid conservative source");
      rebuild(world.BlockWorld,*world.BlockRegistry,wide);Require(!op.ReadTerrainGenerationPlanSource(world).InputColumnsUpper(),"actual changed source rejected again before preparation");
      op.AdvanceGeneration(world,0);const auto final=op.ReadTerrainGenerationPlanSource(world);
      Require(final.InputColumnsUpper()==63&&op.IsTerrainGenerationPlanSourceCurrent(world,final)&&!op.IsTerrainGenerationPlanSourceCurrent(world,current)&&world.BlockWorld.GetBlock(edit)==8,"actual expanded configuration publication and original predecessor preserved");
      out["cases"]={{"Y01",true},{"Y02",true},{"Y03",true},{"Y04",true},{"Y05",true},{"Y06",true}};
      out["configuration_fields_checked"]=18;out["stage_bits_checked"]=32;out["passive_queries"]=8;out["query_allocations"]=allocations;out["passive_provider_calls"]=passive_calls;
      out["layout"]={{"configuration_key_bytes",sizeof(final.capture.configuration)},{"capture_bytes",sizeof(CooperativeTerrainGenerationPlanCapture)},{"source_bytes",sizeof(CooperativeTerrainGenerationPlanSource)},{"session_bytes",sizeof(Session)},{"prior_capture_bytes",536},{"prior_source_bytes",664},{"prior_session_bytes",1944},{"new_heap_owners",0}};
      Require(sizeof(CooperativeTerrainGenerationPlanCapture)==536+16&&sizeof(CooperativeTerrainGenerationPlanSource)==664+16&&sizeof(Session)==1944+16,"only fixed16-byte key repriced in each containing value");
      out["status"]="PASS_EXACT_CONFIG_MASK_WORLD_REGISTRY_GRID_BINDING";
    }
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
