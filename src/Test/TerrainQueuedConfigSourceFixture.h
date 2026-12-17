#pragma once
#include "Test/CooperativeTerrainInputSourceFixture.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include "WorldGen/Core/WorldGenStageMask.h"
#include <tuple>

namespace cutum
{
inline nlohmann::json RunTerrainQueuedConfigSource()
{
  using Json=nlohmann::json;
  Json out={{"status","FAIL"},{"cases",Json::array()},{"queued_plan_complete",false},{"C08_complete",false}};
  const auto require=[](bool good,const char *why){if(!good)throw std::runtime_error(why);};
  const auto values=[](const ComposableWorldGenConfig &c){return std::tuple(c.TerrainMode,c.HeightPreset,c.UseBiomeSurface,c.Fluids,c.Ravines,c.Valleys,c.Lakes,c.Caves,c.Ores,c.Vegetation,c.GroundCover,c.Decoration,c.Structures,c.LavaPools,c.FirePatch,c.Geology,c.Aquifers,c.CaveFeatures);};
  try
  {
    require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual factory content");
    UWorld owner(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(owner);
    const auto content=CaptureWorldGenContentSnapshot();UWorldGenContentPinScope pin(content);
    size_t queries=0,allocations=0,comparisons=0;
    for(size_t index=0;index<UWorldGeneratorRegistry::Count();++index)for(bool density:{false,true})for(bool enabled:{false,true})
    {
      const auto &descriptor=UWorldGeneratorRegistry::Get(index);ProceduralSettings settings;descriptor.ApplyDefaults(settings);
      settings.SeedText=std::string(4096,'q');settings.TerrainBackendMode=density?TerrainBackend::Density3D:TerrainBackend::Heightmap;
      settings.FillWater=settings.FillLava=settings.FillFire=enabled;settings.EnableCaves=settings.EnableTrees=settings.EnableOres=enabled;
      settings.EnableGroundCover=settings.EnableDecoration=settings.EnableStructures=enabled;settings.Ravines.enabled=enabled;
      const auto text=settings.SeedText;ComposableWorldGenConfig input;require(UWorldGeneratorRegistry::ReadComposableConfiguration(settings,input),"all six actual descriptors supported");
      bool passive=true;size_t requests;
      {observation::Scope deny(0);for(int i=0;i<8;++i){ComposableWorldGenConfig next;passive&=UWorldGeneratorRegistry::ReadComposableConfiguration(settings,next)&&values(next)==values(input);++queries;}requests=observation::Snapshot().attempts;}
      allocations+=requests;require(passive&&!requests&&settings.SeedText==text&&settings.Generator==descriptor.Id,"pure configuration reader preserves input and allocates0");
      UBlockWorld scratch;WorldGenContext context(scratch,owner.GetBlockRegistry(),settings);
      auto pipeline=UWorldGeneratorRegistry::Create(std::move(context));const auto *actual=dynamic_cast<const UComposableWorldGenerator*>(pipeline.get());
      require(actual&&values(actual->GetConfig())==values(ApplyPackPipelineMask(input)),"actual factory and input descriptor use the same complete configuration");++comparisons;
      out["cases"].push_back({{"generator",int(descriptor.Id)},{"density",density},{"enabled",enabled},{"all_configuration_members_equal",true},{"queries",8},{"query_allocations",requests}});
    }
    ProceduralSettings invalid;invalid.Generator=static_cast<ProceduralGenerator>(999);ComposableWorldGenConfig unchanged;const auto before=values(unchanged);
    require(!UWorldGeneratorRegistry::ReadComposableConfiguration(invalid,unchanged)&&values(unchanged)==before,"unknown descriptor rejects without overwriting result");
    UBlockWorld scratch;auto fallback=UWorldGeneratorRegistry::Create(WorldGenContext(scratch,owner.GetBlockRegistry(),invalid));
    const auto *actual_fallback=dynamic_cast<const UComposableWorldGenerator*>(fallback.get());auto ordinary=invalid;ordinary.Generator=ProceduralGenerator::Overworld;
    ComposableWorldGenConfig expected;require(UWorldGeneratorRegistry::ReadComposableConfiguration(ordinary,expected)&&actual_fallback&&values(actual_fallback->GetConfig())==values(ApplyPackPipelineMask(expected)),"original unknown-selector Overworld factory fallback preserved");
    require(comparisons==24&&queries==192&&!allocations,"complete six-generator two-backend two-toggle matrix");
    out["comparisons"]=comparisons;out["queries"]=queries;out["query_allocations"]=allocations;
    out["unknown_descriptor_rejected"]=true;out["original_unknown_factory_fallback_preserved"]=true;
    out["descriptor_bytes"]=sizeof(WorldGeneratorDescriptor);out["config_bytes"]=sizeof(ComposableWorldGenConfig);
    out["status"]="PASS_SHARED_ACTUAL_FACTORY_CONFIG_ONLY_QUEUED_DOMAIN_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
