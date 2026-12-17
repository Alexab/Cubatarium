#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/OrdinaryNewObservation.h"
#include "Blocks/BlockRegistry.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "World/Core/BlockWorld.h"
#include "World/Objects/ObjectLibrary.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Features/ObjectFeaturePlacer.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
using namespace cutum;using Json=nlohmann::json;namespace fs=std::filesystem;
void Require(bool value,const char *why)
{if(!value){observation::State.fail_after=SIZE_MAX;throw std::runtime_error(why);}}
Json View(const GenerationColumnWriteSource &s)
{return {{"supported",s.Supported()},{"declared",s.declared},{"violated",s.violated},{"overflow",s.overflow},
  {"bounds",{s.min_x,s.max_x,s.min_z,s.max_z}},{"columns_upper",s.columns_upper}};}
struct Fixture
{
  std::shared_ptr<UBlockDefinitionStorage> definitions=std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry;UObjectLibrary objects;UPipelineChunkPopulator populator;
  Fixture():registry(nullptr,definitions),populator(registry,&objects,{})
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&
      UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&
      UWorldGenPack::LoadPackId("default"),"same production content inputs as original write-extents fixture");
    BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
    definitions->ReplaceAll({{7,stone}},{{"stone",7},{"bedrock",7},{"dirt",7},{"grass",7}});Load(true);
  }
  void Load(bool wide)
  {
    const auto directory=fs::temp_directory_path()/("cubatarium-generation-column-source-"+
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(fs::create_directory(directory),"isolated authored prefab directory");const auto file=directory/"fire_patch.json";
    std::ofstream out(file);out<<(wide?
      R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"},{"dx":-34,"dy":0,"dz":-16,"type":"stone"},{"dx":24,"dy":0,"dz":20,"type":"stone"}]})":
      R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"}]})");out.close();
    objects.Load(directory.string(),registry);fs::remove(file);fs::remove(directory);
    Require(objects.GetShared("fire_patch")!=nullptr,"actual authored prefab load");
  }
  ChunkPopulateRequest Request(ProceduralGenerator mode=ProceduralGenerator::Overworld)
  {
    // Same deterministic fire-patch seed/origin as the accepted original
    // generation-write-extents fixture; authored offsets cross signed XZ.
    ChunkPopulateRequest r{};r.chunkCoord={0,0,0};r.token={r.chunkCoord,17};r.settings.Generator=mode;
    auto &s=r.settings;s.MinHeight=0;s.MaxHeight=64;s.SeaLevel=0;s.TerrainBackendMode=TerrainBackend::Heightmap;
    s.WorldGenProfileVersion=3;s.Ravines.enabled=false;
    s.FillWater=s.FillLava=false;s.FillFire=true;
    s.EnableTrees=s.EnableGroundCover=s.EnableDecoration=s.EnableStructures=s.EnableOres=s.EnableCaves=false;
    r.content=CaptureWorldGenContentSnapshot();return r;
  }
};
Json Installed(const UChunkBuffer &buffer)
{
  UBlockWorld world;buffer.ApplyTo(world);const auto s=buffer.GetGenerationColumnWriteSource();bool contained=true;
  world.GetChunkManager().ForEachTerrainDataColumn([&](glm::ivec3 c){contained=contained&&s.Contains(c);});
  return {{"columns",world.GetChunkManager().GetResidentTerrainColumnCount()},{"contained",contained},{"source",View(s)}};
}
}
int main(int argc,char **argv)
{
  if(argc!=2||fs::exists(argv[1]))return 2;Json report={{"schema","generation-column-source-n10-i.v1"},
    {"boundary_checks",Json::array()},{"cases",Json::array()},{"whole_N_qualified",false}};int code=1;
  try
  {
    Fixture fixture;auto request=fixture.Request();auto original=fixture.populator.Populate(request);
    const auto installed=Installed(original.buffer);const auto source=original.buffer.GetGenerationColumnWriteSource();
    const bool output=!original.discarded&&original.coord==request.chunkCoord&&original.token.sequence==request.token.sequence&&
      installed["columns"].get<size_t>()>1;
    const bool independent=original.buffer.HasGeometryPayload()&&original.buffer.GetOwnedAllocationBytes()>0;
    const bool declared=source.Supported()&&source.columns_upper==24&&installed["contained"].get<bool>()&&
      installed["columns"].get<size_t>()<=source.columns_upper;
    report["boundary_checks"]={output,independent,declared};report["boundary"]=installed;
    Require(output&&independent&&declared,"actual pre-write generation source boundary");
    const auto pass=[&](const char *id,Json detail){report["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    Json variants=Json::array();variants.push_back({{"mode","Overworld"},{"installed",installed}});
    for(auto mode:{ProceduralGenerator::Flat,ProceduralGenerator::Heightmap})
    {
      auto r=fixture.Request(mode);r.chunkCoord={-2,0,-1};r.token={r.chunkCoord,17};
      auto result=fixture.populator.Populate(r);const auto actual=Installed(result.buffer);
      const auto s=result.buffer.GetGenerationColumnWriteSource();Require(s.Supported()&&s.columns_upper==1&&
        actual["contained"].get<bool>()&&actual["columns"].get<size_t>()<=1,"actual Flat/LegacyHash worker source");
      variants.push_back({{"mode",mode==ProceduralGenerator::Flat?"Flat":"LegacyHash"},{"installed",actual}});
    }
    pass("G01",variants);

    auto huge=WorldGenWriteExtent{};huge.min_x=(std::numeric_limits<int64_t>::min)();
    const auto overflow=GenerationColumnWriteSource::From({},huge),foreign=GenerationColumnWriteSource::From({INT_MAX,0,0},WorldGenWriteExtent{});
    Require(!GenerationColumnWriteSource::From({},std::nullopt).Supported()&&overflow.overflow&&!overflow.Supported()&&
      foreign.overflow&&!foreign.Supported()&&!UChunkBuffer{}.GetGenerationColumnWriteSource().Supported(),"unknown/overflow never zero qualified bound");
    struct Unmodeled final:IObjectFeaturePlacementStrategy
    {bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &) const override{return false;}};
    const auto mode=static_cast<ObjectFeatureRuleMode>(193);
    Require(UObjectFeaturePlacementStrategyRegistry::Register(mode,std::make_shared<Unmodeled>()),"register actual unmodeled source strategy");
    auto unknownRequest=fixture.Request();auto features=std::make_shared<ObjectFeatureConfig>();ObjectFeatureRule rule;rule.Mode=mode;features->Decoration.push_back(rule);
    unknownRequest.settings.EnableDecoration=true;unknownRequest.content.Features=features;
    auto unknown=fixture.populator.Populate(unknownRequest);
    Require(!unknown.buffer.GetGenerationColumnWriteSource().Supported()&&unknown.buffer.HasGeometryPayload()&&
      Installed(unknown.buffer)["columns"].get<size_t>()>0,"actual unknown strategy leaves data intact and source unknown");
    pass("G02",{{"overflow",View(overflow)},{"invalid_owner",View(foreign)},{"actual_unmodeled",View(unknown.buffer.GetGenerationColumnWriteSource())},{"data_preserved",true}});

    const glm::ivec3 outside((source.max_x+1)*CHUNK_SIZE,4,source.min_z*CHUNK_SIZE);Json guards=Json::array();
    for(int kind=0;kind<6;++kind)
    {
      UChunkBuffer changed(original.buffer);const auto coord=UChunkManager::WorldToChunk(outside);
      switch(kind)
      {
      case 0:changed.SetBlock(outside,7);break;
      case 1:changed.SetFluidPacked(outside,1);break;
      case 2:changed.SetLightPacked(outside,0);break;
      case 3:changed.SetChunkLightData(coord,{});break;
      case 4:changed.SetChunkWeatherState(coord,0.5f,11.0);break;
      case 5:changed.SetWorldGenOwnerChunk(coord,fixture.registry);break;
      }
      Require(!changed.GetGenerationColumnWriteSource().Supported()&&original.buffer.GetGenerationColumnWriteSource().Supported(),"actual writer invalidates only edited copy source");
      if(kind==0){UBlockWorld world;changed.ApplyTo(world);Require(world.GetBlock(outside)==7,"out-of-domain data not dropped");}
      if(kind==1)Require(changed.GetFluidPacked(outside)==1,"out-of-domain fluid staging not dropped");
      guards.push_back({{"writer",kind},{"source",View(changed.GetGenerationColumnWriteSource())}});
    }
    UChunkBuffer copied(original.buffer),moved(std::move(copied));Require(moved.GetGenerationColumnWriteSource().Supported()&&
      !copied.GetGenerationColumnWriteSource().Supported(),"source travels with moved actual storage");moved.Clear();Require(!moved.GetGenerationColumnWriteSource().Supported(),"clear retires declaration");
    {observation::Scope refuse(0);for(int i=0;i<8;++i)Require(original.buffer.GetGenerationColumnWriteSource().Supported(),"fixed source query");
      Require(!observation::State.attempts&&!observation::State.refusals,"source metadata requests0");}
    auto budget=std::make_shared<UBufferAllocationBudget>(128*1024*1024,true);auto job=std::make_shared<BufferBudgetJob>();size_t bytes{};
    {observation::Scope measured;{UBufferBudgetScope active({budget,job});UChunkBuffer owned(original.buffer);bytes=owned.GetOwnedAllocationBytes();
      Require(bytes==observation::State.live&&bytes==budget->LiveRequestedBytes()&&budget->UsedBytes()>=bytes&&owned.GetGenerationColumnWriteSource().Supported(),
        "actual enlarged storage shell and all requests are charged exactly");}
      Require(!budget->UsedBytes()&&!budget->LiveRequestedBytes()&&!observation::State.live&&!observation::State.blocks,"actual source+buffer retirement0");}
    pass("G03",{{"guards",guards},{"metadata_queries",8},{"query_requests",0},{"ordinary_and_budget_bytes",bytes},{"retired",true},{"buffer_inline",sizeof(UChunkBuffer)},{"result_inline",sizeof(ChunkPopulateResult)}});

    fixture.Load(false);auto nextRequest=fixture.Request();nextRequest.token.sequence=18;auto next=fixture.populator.Populate(nextRequest);
    const auto nextSource=next.buffer.GetGenerationColumnWriteSource();const auto retained=Installed(original.buffer);
    Require(nextSource.Supported()&&nextSource.columns_upper==1&&source.columns_upper==24&&
      original.buffer.GetGenerationColumnWriteSource().columns_upper==24&&retained==installed,"old result retains original input bound across actual prefab replacement");
    pass("G04",{{"old",View(source)},{"new",View(nextSource)},{"old_output_unchanged",true},{"actual_omission_boundary_checked",true}});
    report.update({{"status","PASS_SCOPED_N10_I_PRODUCER_SOURCE_REQUIRES_OWNER_JOIN"},{"failures",0},{"N10_complete",false}});code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report.update({{"status","FAIL"},{"failures",1},{"exception",error.what()}});}
  std::ofstream out(argv[1],std::ios::binary);out<<report.dump(2)<<'\n';out.close();std::cout<<report["status"]<<'\n';return out?code:2;
}
