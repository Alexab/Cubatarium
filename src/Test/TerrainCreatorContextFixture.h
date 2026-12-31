#pragma once
#include "Test/WorldStorageLayout.h"
#include "Test/ColumnTerrainPublicAdmissionFixture.h"
#include "Test/TerrainCreatorSourceLayoutFixture.h"

namespace cutum
{
struct TerrainCreatorContextStateTest
{
  static nlohmann::json Run()
  {
    using Kind=TerrainCreationProducerKind;using Cell=TerrainCreationCell;
    const auto require=[](bool v,const char *why){if(!v)throw std::runtime_error(why);};
    TerrainCreationState state;
    {
      auto outer=state.BeginProducer(Kind::PublicEdit);require(state.GetProducer()==Kind::PublicEdit,"actual state outer context");
      state.Declare(Cell::Geometry,true);
      try{auto inner=state.BeginProducer(Kind::Unsupported);state.Declare(Cell::DecodedAir,true);throw std::bad_alloc{};}
      catch(const std::bad_alloc &){}
      require(state.GetProducer()==Kind::PublicEdit&&state.HasUnscopedColdCreation()&&state.GetProducerMask()==1,"nested refusal restores parent and keeps unknown evidence");
    }
    require(state.GetProducer()==Kind::None&&state.Get(Cell::Geometry)==1&&state.Get(Cell::DecodedAir)==1,"outer exit preserves declarations");
    const auto epoch=state.GetEpoch();
    {auto outer=state.BeginProducer(Kind::PublicEdit);state.Cleared();require(state.GetEpoch()!=epoch&&state.GetProducer()==Kind::None&&!state.HasUnscopedColdCreation(),"real state clear retires context");}
    require(state.GetProducer()==Kind::None&&!state.HasUnscopedColdCreation()&&state.GetProducerMask()==0,"retired scope cannot restore into new epoch");
    TerrainCreationState exhausted;exhausted.Revision=UINT64_MAX;
    {auto scope=exhausted.BeginProducer(Kind::PublicEdit);require(exhausted.HasOverflow()&&exhausted.GetRevision()==UINT64_MAX,"context revision exhaustion cannot wrap");}
    exhausted.Cleared();require(exhausted.HasOverflow()&&exhausted.GetProducer()==Kind::None,"clearing cannot conceal exhausted revision");
    TerrainCreationState epoch_exhausted;epoch_exhausted.Epoch=UINT64_MAX;
    {auto a=epoch_exhausted.BeginProducer(Kind::PublicEdit);{auto b=epoch_exhausted.BeginProducer(Kind::Io);epoch_exhausted.Cleared();}
      require(epoch_exhausted.HasOverflow()&&epoch_exhausted.GetProducer()==Kind::None,"exhausted clear cannot restore nested prior context");}
    require(epoch_exhausted.GetProducer()==Kind::None,"exhausted outer scope remains retired");
    TerrainCreationState pending_unknown;
    {auto outer=pending_unknown.BeginProducer(Kind::Unsupported);
      {auto inner=pending_unknown.BeginProducer(Kind::PublicEdit);
        require(pending_unknown.GetProducer()==Kind::PublicEdit&&(pending_unknown.GetProducerMask()&0x40)&&!pending_unknown.HasUnscopedColdCreation(),
          "known child cannot hide unsupported pending ancestor before any cold creation");}
      require(pending_unknown.GetProducer()==Kind::Unsupported&&(pending_unknown.GetProducerMask()&0x40),"unsupported ancestor stays visible after child exit");}
    require(pending_unknown.GetProducer()==Kind::None&&pending_unknown.GetProducerMask()==0&&!pending_unknown.HasUnscopedColdCreation(),"no-write unsupported scope retires without inventing cold history");
    return {{"nested_exception_parent_restored",true},{"clear_old_scope_retired",true},{"revision_exhaustion_rejected",true},{"epoch_exhaustion_rejected",true},
      {"pending_unsupported_ancestor_preserved",true},
      {"state_bytes",sizeof(TerrainCreationState)},{"source_bytes",sizeof(TerrainCreationSource)},{"scope_stack_bytes",sizeof(TerrainCreationProducerScope)}};
  }
};

inline nlohmann::json RunTerrainCreatorContext(const std::filesystem::path &report)
{
  using Json=nlohmann::json;using Kind=TerrainCreationProducerKind;
  Json out={{"schema","terrain-creator-context-public.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"numeric_components_complete",4},{"K02_complete",false},{"M06_complete",false}};
  TerrainPublicEditContext context;
  const auto require=[](bool v,const char *why){if(!v)throw std::runtime_error(why);};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const auto baseline=ReadTerrainCreatorSourceLayout();
    require(baseline["state_bytes"]==48&&baseline["source_bytes"]==72&&baseline["manager_bytes"]==(1064+64)&&baseline["block_world_bytes"]==test::world_layout::BlockWorld&&baseline["world_bytes"]==test::world_layout::World&&baseline["streamer_bytes"]==test::world_layout::Streamer&&baseline["record_payload_bytes"]==240,"priced Release prewrite-bound owner layouts");
    pass("A01",TerrainCreatorContextStateTest::Run());
    context.Init();out["GL"]={{"version",reinterpret_cast<const char*>(glGetString(GL_VERSION))},{"renderer",reinterpret_cast<const char*>(glGetString(GL_RENDERER))}};
    require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual creator context content");
    UWorld w(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(w,std::filesystem::path(report.string()+".data"));
    auto &manager=w.GetBlockWorld().GetChunkManager();const glm::ivec3 cell(-1009,1,1601);
    const auto initial=manager.ReadTerrainCreationSource();require(initial.ProducerContextComplete()&&initial.ColumnsUpper()==0,"actual empty installed source and separate context coverage");
    size_t witnessed=0,queries=0;bool supported=true;const auto clock=manager.GetInputRevisionIdentity();const auto refs=clock.use_count();
    manager.SetBeforeChunkAllocationFn([&]{++witnessed;bool okay=true;size_t allocations=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=manager.ReadTerrainCreationSource();okay&=s.ProducerContextComplete()&&s.producer_kind==Kind::PublicEdit&&(s.producer_mask&1)&&manager.IsTerrainCreationSourceCurrent(s)&&clock.use_count()==refs;}
        allocations=observation::Snapshot().attempts;}
      supported&=okay&&allocations==0;queries+=8;
    });
    require(w.AddObject("stone",BlockCenter(cell))&&w.GetBlockWorld().GetBlock(cell)==8&&supported&&witnessed==1&&queries==8,"actual public producer context precedes geometry allocation");
    manager.SetBeforeChunkAllocationFn({});const auto tagged=manager.ReadTerrainCreationSource();
    require(manager.ReadTerrainAdmittedColumnSource().ColumnsUpper()&&manager.IsTerrainAdmittedColumnSourceCurrent(manager.ReadTerrainAdmittedColumnSource()),"actual public edit supplies current prewrite numeric input");
    require(tagged.producer_kind==Kind::None&&tagged.ProducerContextComplete()&&(tagged.producer_mask&1)&&!manager.IsTerrainCreationSourceCurrent(initial),"actual scope retires while retaining known producer evidence");
    // Both an allocation refusal and its retry go through the real public API.
    const auto second=cell+glm::ivec3(32,0,0);manager.SetBeforeChunkAllocationFn([&]{const auto s=manager.ReadTerrainCreationSource();require(s.producer_kind==Kind::PublicEdit&&s.ProducerContextComplete(),"actual refused producer still declared before allocation");throw std::bad_alloc{};});
    bool refused=false;try{(void)w.AddObject("stone",BlockCenter(second));}catch(const std::bad_alloc &){refused=true;}
    manager.SetBeforeChunkAllocationFn({});require(refused&&manager.ReadTerrainCreationSource().producer_kind==Kind::None&&manager.ReadTerrainCreationSource().ProducerContextComplete()&&w.GetBlockWorld().GetBlock(cell)==8&&w.GetBlockWorld().GetBlock(second)==BLOCK_AIR,"actual failed public write preserves previous data and retires scope");
    require(w.AddObject("stone",BlockCenter(second))&&w.GetBlockWorld().GetBlock(second)==8,"actual public retry succeeds without new unknown context");
    const auto before_existing=manager.ReadTerrainCreationSource();manager.EnsureChunk({FloorDiv(cell.x,CHUNK_SIZE),1,FloorDiv(cell.z,CHUNK_SIZE)});
    require(manager.ReadTerrainCreationSource().ProducerContextComplete()&&manager.ReadTerrainCreationSource().declarations[0]==before_existing.declarations[0]+1,"unscoped new Y slice in existing column adds no unknown horizontal owner");
    pass("A02",{{"actual_public_cold_witnesses",witnessed},{"passive_queries",queries},{"query_allocations",0},{"actual_refusal_and_retry",true},{"existing_column_new_slice_supported",true},{"active_scope_retired",true}});
    const auto raw=second+glm::ivec3(32,0,0);w.GetBlockWorld().SetBlock(raw,8);const auto unscoped=manager.ReadTerrainCreationSource();
    require(unscoped.Complete()&&unscoped.ColumnsUpper()&&!unscoped.ProducerContextComplete()&&unscoped.unscoped_cold_creation&&w.GetBlockWorld().GetBlock(raw)==8,"raw cold write preserves legacy data/source but cannot claim admitted context");
    auto missing=tagged;missing.producer_mask&=~TerrainCreationSource::ProducerContextCovered;require(missing.Complete()&&!missing.ProducerContextComplete(),"missing context coverage does not erase installed source semantics");
    w.GetBlockWorld().Clear();const auto cleared=manager.ReadTerrainCreationSource();require(cleared.ProducerContextComplete()&&cleared.ColumnsUpper()==0&&!manager.IsTerrainCreationSourceCurrent(unscoped),"real world clear retires unknown interval,not a diagnostic reset");
    pass("A03",{{"raw_geometry_retained",true},{"raw_future_context_rejected",true},{"installed_semantics_preserved",true},{"missing_context_rejected",true},{"actual_clear_retires_interval",true}});
    UWorld air(nullptr,nullptr);const glm::ivec3 ac(-13,-3,19);UBlockRegistry registry(nullptr);const auto slice=TerrainCreationSourceProbe::Air(registry,ac);
    auto &am=air.GetBlockWorld().GetChunkManager();bool air_refused=false;
    {observation::Scope fail(0);try{(void)am.InstallLoadedAirSlice(slice,{{ac.x,0,ac.z},7},7,false);}catch(const std::bad_alloc &){air_refused=true;}}
    const auto partial=am.ReadTerrainCreationSource();require(air_refused&&partial.Complete()&&partial.ColumnsUpper()==1&&partial.unscoped_cold_creation&&!partial.ProducerContextComplete()&&!am.HasLoadedAirSlice(ac),"actual AIR allocation refusal records unsupported caller before allocation");
    require(am.InstallLoadedAirSlice(slice,{{ac.x,0,ac.z},7},7,false)&&am.HasLoadedAirSlice(ac)&&am.ReadTerrainCreationSource().ColumnsUpper()==2&&!am.ReadTerrainCreationSource().ProducerContextComplete(),"actual AIR retry preserves input without inventing IO admission context");
    pass("A04",{{"actual_air_preallocation_refusal",true},{"actual_air_retry",true},{"actual_air_installed_upper",2},{"raw_air_context_rejected",true},{"installed_semantics_preserved",true}});
    {
      const auto folder=std::filesystem::path(report.string()+".prefab");require(std::filesystem::create_directories(folder),"fresh actual creator prefab input");
      {std::ofstream f(folder/"one.json");f<<Json{{"name","one"},{"blocks",Json::array({{{"dx",0},{"dy",0},{"dz",0},{"type","stone"}}})}}.dump();require(bool(f),"write only owned immutable prefab input");}
      UObjectLibrary library;library.Load(folder.string(),w.GetBlockRegistry());const auto input=library.GetShared("one");require(input&&input->voxels.size()==1,"actual held library definition");
      struct BorrowedLibrary {UWorld &world;UObjectLibrary *previous;~BorrowedLibrary(){world.SetObjectLibrary(previous);}} borrow{w,w.GetObjectLibrary()};w.SetObjectLibrary(&library);
      struct HookReset {UChunkManager &manager;~HookReset(){manager.SetBeforeChunkAllocationFn({});}} hook_reset{manager};
      size_t prefab_witnesses=0;bool prefab_supported=true;const auto input_refs=input.use_count();
      manager.SetBeforeChunkAllocationFn([&]{++prefab_witnesses;const auto s=manager.ReadTerrainCreationSource();const auto numeric=manager.ReadTerrainAdmittedColumnSource();prefab_supported&=s.ProducerContextComplete()&&s.producer_kind==Kind::PublicEdit&&(s.producer_mask&1)&&numeric.ColumnsUpper()&&manager.IsTerrainAdmittedColumnSourceCurrent(numeric);});
      const auto target=cell+glm::ivec3(128,0,0);
      require(w.PlaceObject("one",target)&&w.GetBlockWorld().GetBlock(target)==8&&prefab_witnesses==1&&prefab_supported&&input.use_count()==input_refs&&manager.ReadTerrainCreationSource().producer_kind==Kind::None,
        "actual PUBLIC prefab context precedes allocation and retains no input owner");
      manager.SetBeforeChunkAllocationFn({});
      UWorld bare(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(bare);bare.SetLightingRelightDeferred(true);auto &bm=bare.GetBlockWorld().GetChunkManager();
      bool unsupported=false;bm.SetBeforeChunkAllocationFn([&]{const auto s=bm.ReadTerrainCreationSource();unsupported=s.Complete()&&!s.ProducerContextComplete()&&s.producer_kind==Kind::Unsupported&&s.unscoped_cold_creation;});
      require(!bare.GetStreamingService()->HasStreamer()&&bare.AddObject("stone",BlockCenter(cell))&&bare.GetBlockWorld().GetBlock(cell)==8&&unsupported&&bm.ReadTerrainCreationSource().producer_kind==Kind::None,
        "actual no-streamer PUBLIC write preserves data but cannot invent admission context");
      bm.SetBeforeChunkAllocationFn({});
      pass("A05",{{"actual_public_prefab_witnesses",prefab_witnesses},{"prefab_context_before_allocation",prefab_supported},{"immutable_input_not_retained",true},{"no_streamer_actual_write_preserved",true},{"no_streamer_context_unsupported",unsupported},{"scopes_retired",true}});
    }
    out["layout"]=baseline;out["status"]="PASS_CREATOR_CONTEXT_CORE_PUBLIC_ONLY_OTHER_PRODUCERS_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
