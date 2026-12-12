#pragma once
#include "Test/DirectTerrainWorldSourceFixture.h"
#include "World/Objects/ObjectUtil.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunTerrainBoundCoverage(const std::filesystem::path &report)
{
  Json out={{"schema","column-terrain-bound-coverage.v1"},{"status","FAIL"},
    {"numeric_components_complete",4},{"K02_complete",false},{"M06_complete",false}};
  try
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual generation content for owned streamer");
    UWorld w(nullptr,nullptr);const auto root=std::filesystem::path(report.string()+".data");
    CooperativeTerrainHandoffSourceProbe::Configure(w,root);auto &streamer=*w.Streaming->GetStreamer();
    streamer.SetKeepPrefetchMargin(0);streamer.SetRequiredDataDomain({0,0,0},0,false);
    const auto before=CooperativeTerrainHandoffSourceProbe::View(w);const auto value=before.ColumnsUpper();
    Require(value&&*value>0&&*value<=4096,"finite fixture source profile,not a production admission quota");
    const auto direct_before=ReadDirectTerrainWorldSource(w);
    Require(direct_before.ColumnsUpper()==0&&w.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==0,"actual cold direct predecessor");
    auto authored=std::make_shared<WorldObjectDefinition>();authored->Name="terrain-coverage";
    const size_t count=static_cast<size_t>(*value)+1;authored->voxels.reserve(count);
    for(size_t i=0;i<count;++i)authored->voxels.push_back({{static_cast<int>(i)*CHUNK_SIZE,0,0},8,{}});
    const std::shared_ptr<const WorldObjectDefinition> input=authored;authored.reset();
    const size_t future_default_call_upper=input->voxels.size();
    const auto strong=input.use_count();const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
    bool passive=true;size_t allocations=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i)
      {const auto s=ReadDirectTerrainWorldSource(w);passive&=s.ColumnsUpper()==0&&IsDirectTerrainWorldSourceCurrent(w,s)&&input->voxels.size()==future_default_call_upper&&input.use_count()==strong&&clock.use_count()==refs;}
      allocations=observation::Snapshot().attempts;}
    Require(passive&&allocations==0,"passive pre-write source and immutable input reads allocate0,preserve owners");
    const glm::ivec3 anchor(-200001,1,160001);
    const auto placed=PlaceObjectAt(w.BlockWorld,*w.BlockRegistry,*input,anchor,false);
    Require(placed.placedCount==count,"actual default writer executes complete immutable prefab input");
    size_t values=0,guards=0;
    for(size_t i=0;i<count;++i)
    {
      const auto p=anchor+glm::ivec3(static_cast<int>(i)*CHUNK_SIZE,0,0);values+=w.BlockWorld.GetBlock(p)==8;
      const auto c=UChunkManager::WorldToChunk(p);const auto s=w.Streaming->ReadColumnRetentionOwnerSource(w,{c.x,c.z},{0,0,0},0);
      Require(s.Known()&&w.Streaming->IsColumnRetentionOwnerSourceCurrent(w,{c.x,c.z},{0,0,0},0,s),"actual current terrain coarse guard source");guards+=(s.owners&2)!=0;
    }
    const auto after=CooperativeTerrainHandoffSourceProbe::View(w);const auto direct_after=ReadDirectTerrainWorldSource(w);
    Require(values==count&&guards==count&&w.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==count,"actual values and distinct guarded terrain columns");
    Require(after.ColumnsUpper()==value&&guards>*value,"expected fresh handoff-only component misses direct input contribution");
    Require(direct_after.ColumnsUpper()==count&&IsDirectTerrainWorldSourceCurrent(w,direct_after)&&!IsDirectTerrainWorldSourceCurrent(w,direct_before),"actual direct source covers installed result and invalidates predecessor packet");
    out["detail"]={{"handoff_before",*value},{"handoff_after",*after.ColumnsUpper()},
      {"pending_prefab_voxels_before_writes",future_default_call_upper},{"actual_placed",placed.placedCount},
      {"actual_values",values},{"actual_terrain_guards",guards},{"actual_resident_columns",count},
      {"direct_before",0},{"direct_after",*direct_after.ColumnsUpper()},{"prewrite_queries",8},{"query_allocations",allocations},
      {"immutable_input_preserved",input->voxels.size()==future_default_call_upper&&input.use_count()==strong},
      {"expected_handoff_scope_counterexample",true},{"whole_terrain_bound_qualified",false}};
    out["status"]="OBSERVED_EXPECTED_TERRAIN_COMPONENT_SCOPE_COUNTEREXAMPLE";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
