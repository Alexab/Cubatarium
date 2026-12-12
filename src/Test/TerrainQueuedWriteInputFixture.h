#pragma once
#include "Test/CooperativeTerrainDirectSourceFixture.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include <tuple>

namespace cutum
{
inline nlohmann::json RunTerrainQueuedWriteInput(const std::filesystem::path &report)
{
  using Json=nlohmann::json;using Extent=WorldGenWriteExtent;
  Json out={{"status","FAIL"},{"cases",Json::array()},{"queued_plan_complete",false},{"C08_complete",false}};
  const auto require=[](bool good,const char *why){if(!good)throw std::runtime_error(why);};
  const auto fields=[](const Extent &e){return std::tuple(e.min_x,e.max_x,e.min_z,e.max_z);};
  const auto equal=[&](const std::optional<WorldGenWriteExtents> &a,const std::optional<WorldGenWriteExtents> &b){return bool(a)==bool(b)&&(!a||(fields(a->synchronous_sample)==fields(b->synchronous_sample)&&fields(a->worker_sample)==fields(b->worker_sample)));};
  try
  {
    require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual input extent content");
    UWorld owner(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(owner);UObjectLibrary objects;
    const auto root=std::filesystem::path(report.string()+".data");require(std::filesystem::create_directories(root),"fresh input extent fixture");
    CooperativeTerrainDirectSourceProbe::Prefab(objects,owner.GetBlockRegistry(),root/"wide",true);
    const auto wide_root=objects.GetShared("fire_patch");const auto content=CaptureWorldGenContentSnapshot();UWorldGenContentPinScope pin(content);
    const std::string label="default";size_t comparisons=0,queries=0,allocations=0;
    for(size_t index=0;index<UWorldGeneratorRegistry::Count();++index)for(bool density:{false,true})for(bool enabled:{false,true})
    {
      ProceduralSettings settings;UWorldGeneratorRegistry::Get(index).ApplyDefaults(settings);settings.WorldGenProfileVersion=3;
      settings.SeedText=std::string(4096,'w');settings.TerrainBackendMode=density?TerrainBackend::Density3D:TerrainBackend::Heightmap;
      settings.FillWater=settings.FillLava=settings.FillFire=enabled;settings.EnableCaves=settings.EnableTrees=settings.EnableOres=enabled;
      settings.EnableGroundCover=settings.EnableDecoration=settings.EnableStructures=enabled;settings.Ravines.enabled=enabled;
      UBlockWorld scratch;WorldGenContext context(scratch,owner.GetBlockRegistry(),settings,&objects);context.WorldgenOwnerPackId=label;
      auto pipeline=UWorldGeneratorRegistry::Create(std::move(context));const auto *actual=dynamic_cast<const UComposableWorldGenerator*>(pipeline.get());require(actual,"actual configured pipeline");
      const auto &ctx=actual->GetContext();const WorldGenWriteInputView input{ctx.Settings,ctx.Registry,ctx.Objects,*content.Features,ctx.WorldgenOwnerPackId};
      const auto original=GetWorldGenWriteExtents(*actual);require(bool(original),"supported actual default factory extent");
      const auto borrowed=GetWorldGenWriteExtents(input,actual->GetConfig(),actual->GetStageMask());require(equal(original,borrowed),"actual-context and borrowed-input extent equality");
      const auto feature_owners=content.Features.use_count(),prefab_owners=wide_root.use_count();bool passive=true;size_t requests;
      {observation::Scope deny(0);for(int i=0;i<8;++i){const auto current=GetWorldGenWriteExtents(input,actual->GetConfig(),actual->GetStageMask());passive&=equal(current,original);++queries;}requests=observation::Snapshot().attempts;}
      allocations+=requests;require(passive&&!requests&&content.Features.use_count()==feature_owners&&wide_root.use_count()==prefab_owners,"borrowed extent queries allocate0 and preserve captured owners");
      require(original->synchronous_sample.CheckedMaxSampleColumns()==borrowed->synchronous_sample.CheckedMaxSampleColumns()&&original->worker_sample.CheckedAlignedChunkColumns()==borrowed->worker_sample.CheckedAlignedChunkColumns(),"same checked direct and worker footprint arithmetic");++comparisons;
      out["cases"].push_back({{"generator",int(settings.Generator)},{"density",density},{"enabled",enabled},{"matching_extent",true},{"queries",8},{"query_allocations",requests}});
    }
    ProceduralSettings settings;settings.WorldGenProfileVersion=3;settings.EnableDecoration=true;
    UBlockWorld scratch;WorldGenContext context(scratch,owner.GetBlockRegistry(),settings,&objects);context.WorldgenOwnerPackId=label;
    WorldGenWriteInputView captured{context.Settings,context.Registry,context.Objects,*content.Features,context.WorldgenOwnerPackId};
    const auto wide=GetPrefabWriteExtent(captured,"fire_patch",4);
    require(fields(wide)==fields(GetPrefabWriteExtent(context,"fire_patch",4))&&wide.min_x==-38&&wide.max_x==28&&wide.min_z==-20&&wide.max_z==24,"real wide prefab and surface-search extent");
    require(fields(GetPrefabWriteExtent(captured,"missing_prefab"))==fields(Extent{}),"missing actual prefab has known empty contribution");
    struct Legacy final:IObjectFeaturePlacementStrategy
    {std::optional<Extent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return Extent{-18,9,-3,20};}bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}};
    struct InputAware final:IObjectFeaturePlacementStrategy
    {std::optional<Extent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return Extent{-18,9,-3,20};}std::optional<Extent> InputWriteExtent(const WorldGenWriteInputView &,const ObjectFeatureRule &)const override{return Extent{-18,9,-3,20};}bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}};
    const auto legacy_mode=static_cast<ObjectFeatureRuleMode>(240),input_mode=static_cast<ObjectFeatureRuleMode>(241);
    require(UObjectFeaturePlacementStrategyRegistry::Register(legacy_mode,std::make_shared<Legacy>())&&UObjectFeaturePlacementStrategyRegistry::Register(input_mode,std::make_shared<InputAware>()),"actual legacy and input-aware providers registered");
    ObjectFeatureConfig features;ObjectFeatureRule rule;rule.Mode=legacy_mode;features.Decoration.push_back(rule);context.ObjectFeatures=&features;
    const WorldGenWriteInputView legacy{context.Settings,context.Registry,context.Objects,features,context.WorldgenOwnerPackId};
    require(bool(GetObjectFeatureWriteExtent(context,ObjectFeaturePool::Decoration))&&!GetObjectFeatureWriteExtent(legacy,ObjectFeaturePool::Decoration),"legacy provider still works but unknown input domain cannot become zero");
    features.Decoration.front().Mode=input_mode;const auto known=GetObjectFeatureWriteExtent(legacy,ObjectFeaturePool::Decoration);
    require(known&&fields(*known)==fields(*GetObjectFeatureWriteExtent(context,ObjectFeaturePool::Decoration)),"explicit input provider matches actual-context extent");
    features.Decoration.front().Mode=static_cast<ObjectFeatureRuleMode>(242);
    require(fields(*GetObjectFeatureWriteExtent(legacy,ObjectFeaturePool::Decoration))==fields(Extent{})&&fields(*GetObjectFeatureWriteExtent(context,ObjectFeaturePool::Decoration))==fields(Extent{}),"missing mode preserves original skip policy");
    // This view is borrowed input, not a certificate for a mutable library.
    // Old numeric values and held immutable definitions survive replacement;
    // future queue publication still needs a library-version binding.
    CooperativeTerrainDirectSourceProbe::Prefab(objects,owner.GetBlockRegistry(),root/"narrow",false);
    const auto narrow=GetPrefabWriteExtent(captured,"fire_patch",4);
    require(narrow.min_x==-4&&narrow.max_x==4&&wide.min_x==-38&&wide_root->voxels.size()==4&&objects.GetShared("fire_patch")!=wide_root,"old numeric/root input retained while current library has its new domain");
    const auto file=root/"later-features.json";{std::ofstream f(file);f<<R"({"decoration":[{"mode":"object","object":"fire_patch","spacing":1,"chance_per_column":1}]})";}
    require(UObjectFeatureConfigStorage::LoadFromFile(file),"later actual feature catalog publication");const auto later=CaptureWorldGenContentSnapshot();require(later.Features!=content.Features,"captured and later catalog identities differ");
    const WorldGenWriteInputView newer{context.Settings,context.Registry,context.Objects,*later.Features,context.WorldgenOwnerPackId};
    require(&captured.Features==content.Features.get()&&&newer.Features==later.Features.get(),"views use explicitly supplied effective catalog,never global reread");
    require(UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json"),"restore actual global feature content");
    require(comparisons==24&&queries==192&&!allocations,"complete input extent comparison matrix");
    out["comparisons"]=comparisons;out["queries"]=queries;out["query_allocations"]=allocations;
    out["controls"]={{"wide_prefab_surface_search",true},{"missing_prefab_empty",true},{"legacy_provider_input_unknown",true},{"input_provider_matches",true},{"missing_mode_skip_preserved",true},{"old_numeric_and_immutable_root_retained",true},{"explicit_captured_catalog",true},{"library_version_binding_complete",false}};
    out["layout"]={{"borrowed_view_bytes",sizeof(WorldGenWriteInputView)},{"strategy_interface_bytes",sizeof(IObjectFeaturePlacementStrategy)},{"descriptor_bytes",sizeof(WorldGeneratorDescriptor)},{"config_bytes",sizeof(ComposableWorldGenConfig)}};
    out["status"]="PASS_BORROWED_WRITE_INPUT_ONLY_QUEUE_PUBLICATION_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
