#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainDirectSourceProbe::RunCreatorDirectBaseline(const std::filesystem::path &)
{
  TerrainPublicEditContext context;context.Init();
  Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual direct creator input content");
  UWorld world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(world);
  Session op;op.BeginCreate(world,"unused-cooperative-direct-creator",false);op.InitGenerationGrid(world,true);
  Require(op.Gen.GenColumnIndex==0&&!op.Gen.GenColumnQueue.empty(),"actual first direct input before processing");
  auto &manager=world.BlockWorld.GetChunkManager();size_t witnesses=0;
  manager.SetBeforeChunkAllocationFn([&]{++witnesses;throw std::bad_alloc{};});
  bool refused=false;try{op.AdvanceGeneration(world,1);}catch(const std::bad_alloc &){refused=true;}
  manager.SetBeforeChunkAllocationFn({});
  Require(refused&&witnesses==1&&manager.GetResidentTerrainColumnCount()==0&&op.Gen.GenDoneColumns==0,"real first cold allocation refusal before generated data commit");
  const bool preserved=op.Gen.GenColumnIndex==0;
  Json result={{"status",preserved?"PASS_DIRECT_CURRENT_SAMPLE_RETAINED":"OBSERVED_DIRECT_CURRENT_SAMPLE_SKIPPED"},
    {"actual_refusal",refused},{"allocation_witnesses",witnesses},{"sample_index_after",op.Gen.GenColumnIndex},
    {"completed_samples",op.Gen.GenDoneColumns},{"resident_columns",manager.GetResidentTerrainColumnCount()},
    {"current_sample_preserved",preserved},{"C06_complete",false}};
  if(preserved)
  {
    const auto &entry=op.Gen.GenColumnQueue.front();const glm::ivec3 cell(entry.X,3,entry.Z);
    op.AdvanceGeneration(world,1);
    Require(op.Gen.GenColumnIndex==1&&op.Gen.GenDoneColumns==1&&world.BlockWorld.GetBlock(cell)==9,"same actual first direct sample retries after allocation refusal");
    const auto source=manager.ReadTerrainCreationSource();Require(source.producer_kind==TerrainCreationProducerKind::None&&source.ProducerContextComplete(),"known scope retires on refusal and successful retry");
    result["same_sample_retry"]=true;result["scope_retired"]=true;
  }
  op.Cancel();return result;
}
inline nlohmann::json CooperativeTerrainDirectSourceProbe::RunCreatorDirect(const std::filesystem::path &report)
{
  const auto refusal=RunCreatorDirectBaseline(report);Require(refusal["status"]=="PASS_DIRECT_CURRENT_SAMPLE_RETAINED","direct sample retained after actual refusal");
  TerrainPublicEditContext context;context.Init();using Kind=TerrainCreationProducerKind;
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C06_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};pass("D01",refusal);
  for(int mode=0;mode<3;++mode)
  {
    UWorld w(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(w);Session op;
    if(mode==0)op.BeginCreate(w,"unused-direct-known",false);else op.BeginLoad(w,"unused-direct-input");
    if(mode==1){Require(op.ScanChunkFilesBatch(0),"actual completed empty input scan");UNullProgressSink sink;op.HandlePhaseLoadChunks(w,sink,0);}
    op.InitGenerationGrid(w,true);const auto &entry=op.Gen.GenColumnQueue.front();const glm::ivec3 cell(entry.X,3,entry.Z);auto &m=w.BlockWorld.GetChunkManager();size_t witnesses=0,queries=0;bool okay=true;
    m.SetBeforeChunkAllocationFn([&]{++witnesses;if(mode<2)okay&=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);else {const auto s=m.ReadTerrainCreationSource();okay&=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();}});
    op.AdvanceGeneration(w,1);m.SetBeforeChunkAllocationFn({});Require(witnesses==1&&okay&&w.BlockWorld.GetBlock(cell)==9,"actual known or incomplete input classification before direct cold write");
    Require(m.ReadTerrainCreationSource().producer_kind==Kind::None,"direct context ends before return");pass(mode==0?"D02":mode==1?"D03":"D03_incomplete",{{"actual_cell",9},{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"ordinary_query_allocations",0},{"expected_known",mode<2}});op.Cancel();
  }
  Json foreign=Json::array();
  for(int mode=0;mode<4;++mode)
  {
    UWorld w(nullptr,nullptr),other(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(w);CooperativeTerrainInputSourceProbe::Configure(other);Session op;op.BeginCreate(w,"unused-direct-foreign",false);
    const auto settings=w.GetProceduralSettings();ComposableWorldGenConfig config;config.TerrainMode=ComposableTerrainMode::Flat;
    struct Derived final:UComposableWorldGenerator{using UComposableWorldGenerator::UComposableWorldGenerator;};
    if(mode==0)w.WorldGen=std::make_unique<TerrainCreatorGenerationContextProbe::CustomGenerator>(Context(w.BlockWorld,*w.BlockRegistry,settings));
    else if(mode==1)w.WorldGen=std::make_unique<Derived>(Context(w.BlockWorld,*w.BlockRegistry,settings),config);
    else if(mode==2)w.WorldGen=std::make_unique<UComposableWorldGenerator>(Context(other.BlockWorld,*other.BlockRegistry,settings),config);
    else w.WorldGen=std::make_unique<UComposableWorldGenerator>(Context(w.BlockWorld,*other.BlockRegistry,settings),config);
    op.InitGenerationGrid(w,true);const auto &entry=op.Gen.GenColumnQueue.front();const glm::ivec3 cell(entry.X,3,entry.Z);auto &target=mode==2?other.BlockWorld:w.BlockWorld;auto &m=target.GetChunkManager();bool unknown=true;size_t witnesses=0;
    m.SetBeforeChunkAllocationFn([&]{++witnesses;const auto s=m.ReadTerrainCreationSource();unknown&=!s.ProducerContextComplete()&&s.producer_kind!=(Kind::Cooperative);});
    op.AdvanceGeneration(w,1);m.SetBeforeChunkAllocationFn({});Require(witnesses&&unknown&&target.GetBlock(cell)==(mode==0?8:9),"actual custom derived foreign-world or registry producer retains data without supported context");
    foreign.push_back({{"kind",mode},{"unsupported_before_creation",true},{"actual_data_retained",true}});op.Cancel();
  }
  pass("D04",foreign);
  for(int mode=0;mode<2;++mode)
  {
    UWorld w(nullptr,nullptr),owner(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(w);CooperativeTerrainInputSourceProbe::Configure(owner);Session op;if(mode)op.BeginCreate(owner,"unused-foreign-input",false);
    op.InitGenerationGrid(w,true);const auto &entry=op.Gen.GenColumnQueue.front();const glm::ivec3 cell(entry.X,3,entry.Z);auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();});
    op.AdvanceGeneration(w,1);m.SetBeforeChunkAllocationFn({});Require(unknown&&w.BlockWorld.GetBlock(cell)==9,"missing or foreign actual operation cannot qualify current generation");op.Cancel();
  }
  pass("D05",{{"missing_operation_rejected",true},{"foreign_operation_rejected",true},{"actual_data_retained",true}});
  {
    UWorld w(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(w);const glm::ivec3 edit(40000,3,40000);w.BlockWorld.SetBlock(edit,8);auto &m=w.BlockWorld.GetChunkManager();Session op;op.BeginCreate(w,"unused-sticky-input",false);op.InitGenerationGrid(w,true);bool sticky=false;
    m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();sticky=s.producer_kind==Kind::Cooperative&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});op.AdvanceGeneration(w,1);m.SetBeforeChunkAllocationFn({});
    Require(sticky&&w.BlockWorld.GetBlock(edit)==8&&!m.ReadTerrainCreationSource().ProducerContextComplete(),"known cooperative scope never erases earlier raw cold history");op.Cancel();pass("D06",{{"earlier_unknown_history_preserved",true},{"old_data_retained",true}});
  }
  pass("D07",{{"input_source_bytes",sizeof(CooperativeTerrainInputSource)},{"direct_source_bytes",sizeof(CooperativeTerrainDirectSource)},{"scope_value_bytes",sizeof(TerrainCreationProducerScope)},{"session_bytes",sizeof(Session)},{"base",ReadTerrainCreatorSourceLayout()}});
  out["status"]="PASS_COOPERATIVE_DIRECT_CREATOR_CONTEXT_ONLY";return out;
}
}
