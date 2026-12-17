#pragma once
#include "Test/ColumnTerrainBoundCoverageFixture.h"
#include <GL/glew.h>
#include <GLFW/glfw3.h>

namespace cutum
{
struct TerrainPublicEditContext
{
  GLFWwindow *window{};bool initialized{};
  ~TerrainPublicEditContext(){if(window)glfwDestroyWindow(window);if(initialized)glfwTerminate();}
  void Init()
  {
    initialized=glfwInit()==GLFW_TRUE;if(!initialized)throw std::runtime_error("actual public-edit GLFW init");
    glfwDefaultWindowHints();glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);
    window=glfwCreateWindow(32,32,"terrain public edit admission",nullptr,nullptr);if(!window)throw std::runtime_error("actual public-edit GL context");
    glfwMakeContextCurrent(window);glewExperimental=GL_TRUE;if(glewInit()!=GLEW_OK)throw std::runtime_error("actual public-edit GLEW init");
    for(int i=0;i<16&&glGetError()!=GL_NO_ERROR;++i){}
  }
};
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunTerrainPublicAdmission(const std::filesystem::path &report)
{
  Json out={{"schema","column-terrain-public-admission.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"numeric_components_complete",4},{"K02_complete",false},{"M06_complete",false}};
  TerrainPublicEditContext context;
  try
  {
    context.Init();const auto *version=glGetString(GL_VERSION),*renderer=glGetString(GL_RENDERER);
    Require(version&&renderer&&glfwGetCurrentContext()==context.window,"actual current GL strings");
    out["GL"]={{"version",reinterpret_cast<const char*>(version)},{"renderer",reinterpret_cast<const char*>(renderer)}};
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual public edit content");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root/"prefabs"),"fresh owned public input folder");
    const auto write=[&](const char *name,std::initializer_list<glm::ivec3> offsets){Json blocks=Json::array();for(const auto p:offsets)blocks.push_back({{"dx",p.x},{"dy",p.y},{"dz",p.z},{"type","stone"}});
      std::ofstream f(root/"prefabs"/(std::string(name)+".json"));f<<Json{{"name",name},{"blocks",blocks}}.dump();Require(bool(f),"write only owned prefab input");};
    write("two_columns",{{0,0,0},{16,0,0}});write("one",{{0,0,0}});write("same_column",{{0,0,0},{1,0,0}});
    UObjectLibrary library;UWorld w(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(w,root/"world");
    auto &streamer=*w.Streaming->GetStreamer();streamer.SetKeepPrefetchMargin(0);streamer.SetRequiredDataDomain({0,0,0},0,false);
    library.Load((root/"prefabs").string(),*w.BlockRegistry);w.SetObjectLibrary(&library);
    const auto two=library.GetShared("two_columns"),one=library.GetShared("one"),same=library.GetShared("same_column");
    Require(two&&one&&same&&two->voxels.size()==2&&one->voxels.size()==1&&same->voxels.size()==2,"actual immutable library inputs");
    const auto limit=streamer.GetTerrainColumnAdmissionLimit();Require(limit>1&&limit<=4096,"finite actual fixture admission profile");
    for(size_t i=0;i<limit-1;++i)w.BlockWorld.SetBlock({(-100+static_cast<int>(i))*CHUNK_SIZE+1,1,1601},8);
    const auto count=[&]{return w.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount();};
    Require(count()==limit-1&&w.GetFreeTerrainColumnsForEdit()==1,"real preexisting columns leave one free slot");
    const glm::ivec3 anchor(-199999,1,160001);const auto original=ReadDirectTerrainWorldSource(w);const auto strong=two.use_count();
    bool passive=true;size_t attempts=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i)passive&=w.GetFreeTerrainColumnsForEdit()==1&&IsDirectTerrainWorldSourceCurrent(w,original)&&two.use_count()==strong;
      attempts=observation::Snapshot().attempts;}
    Require(passive&&attempts==0,"passive real admission/source/input reads allocate0 and preserve owner");
    Require(!w.PlaceObject("two_columns",anchor)&&count()==limit-1&&ReadDirectTerrainWorldSource(w).Same(original)&&two.use_count()==strong,
      "PUBLIC oversized prefab rejects before all writes and preserves exact source/input");
    Require(w.BlockWorld.GetBlock(anchor)==BLOCK_AIR&&w.BlockWorld.GetBlock(anchor+glm::ivec3(16,0,0))==BLOCK_AIR,"no partial oversized placement");
    const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    pass("P01",{{"ordinary_limit",limit},{"predecessor",limit-1},{"free",1},{"cold_prefab_voxels",2},{"whole_rejected",true},{"creation_source_unchanged",true},{"input_preserved",true}});
    bool refused=false;size_t refusal_attempts=0;
    {observation::Scope fail(0);try{(void)w.PlaceObject("two_columns",anchor);}catch(const std::bad_alloc &){refused=true;}refusal_attempts=observation::Snapshot().attempts;}
    Require(refused&&refusal_attempts>0&&ReadDirectTerrainWorldSource(w).Same(original)&&count()==limit-1&&two.use_count()==strong,"actual preflight allocation refusal preserves input and predecessor");
    Require(!w.PlaceObject("two_columns",anchor)&&ReadDirectTerrainWorldSource(w).Same(original),"retry same oversized request honestly rejects");
    Require(w.PlaceObject("one",anchor)&&w.BlockWorld.GetBlock(anchor)==8&&count()==limit&&w.GetFreeTerrainColumnsForEdit()==0,"PUBLIC fitting prefab fills one actual column");
    pass("P02",{{"new_columns",1},{"resident",count()},{"ordinary_limit",limit},{"free_after",0},{"actual_value",8}});
    // A real removal leaves one slot for the distinct-column coalescing case.
    w.BlockWorld.GetChunkManager().RemoveChunk(UChunkManager::WorldToChunk(anchor));
    Require(w.GetFreeTerrainColumnsForEdit()==1&&w.PlaceObject("same_column",anchor)&&count()==limit&&w.BlockWorld.GetBlock(anchor)==8&&w.BlockWorld.GetBlock(anchor+glm::ivec3(1,0,0))==8,
      "two real voxel writes consume one horizontal column");
    const auto full=ReadDirectTerrainWorldSource(w);const auto existing=anchor+glm::ivec3(0,1,0);
    Require(w.GetFreeTerrainColumnsForEdit()==0&&w.PlaceObject("same_column",existing)&&count()==limit&&w.BlockWorld.GetBlock(existing)==8&&w.BlockWorld.GetBlock(existing+glm::ivec3(1,0,0))==8&&ReadDirectTerrainWorldSource(w).creation.declarations==full.creation.declarations,
      "PUBLIC prefab at full admission writes AIR in existing column without new column");
    pass("P03",{{"two_voxels_new_columns",1},{"full_existing_column_allowed",true},{"existing_new_columns",0},{"resident",count()},{"ordinary_limit",limit}});
    const auto cold=anchor+glm::ivec3(64,3,0),inside=anchor+glm::ivec3(4,3,4);
    Require(WorldPosToBlock(BlockCenter(cold))==cold&&WorldPosToBlock(BlockCenter(inside))==inside,"actual engine block/world coordinate round trip");
    Require(!w.AddObject("stone",BlockCenter(cold))&&w.BlockWorld.GetBlock(cold)==BLOCK_AIR&&count()==limit,"PUBLIC single-cell cold target refused at full admission");
    Require(w.AddObject("stone",BlockCenter(inside))&&w.BlockWorld.GetBlock(inside)==8&&count()==limit,"PUBLIC single-cell existing column accepted at full admission");
    pass("P04",{{"cold_rejected",true},{"existing_allowed",true},{"actual_value",8},{"resident",count()},{"ordinary_limit",limit}});
    w.SetStreamingEnabled(false);Require(!w.GetFreeTerrainColumnsForEdit(),"disabled real streaming is optional unknown,not supported zero");w.SetStreamingEnabled(true);
    UWorld bare(nullptr,nullptr);Require(!bare.GetFreeTerrainColumnsForEdit(),"absent real streamer is optional unknown,not supported zero");
    pass("P05",{{"disabled_optional_unknown",true},{"absent_optional_unknown",true},{"closed_terrain_qualified",false}});
    pass("P06",{{"passive_queries",8},{"query_allocations",attempts},{"actual_preflight_refusal",true},{"refusal_attempts",refusal_attempts},{"source_and_input_preserved",true},{"honest_retry_rejection",true}});
    // The world's pointer is borrowed; detach before the actual library dies.
    w.SetObjectLibrary(nullptr);out["status"]="PASS_EXISTING_PUBLIC_TERRAIN_ADMISSION_CALLER_CLOSURE_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
