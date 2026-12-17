#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"
namespace cutum
{
inline nlohmann::json CooperativeTerrainWorkerSourceProbe::RunCreatorContexts(const std::filesystem::path &)
{
  TerrainPublicEditContext context;context.Init();
  Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual worker creator content");
  using Kind=TerrainCreationProducerKind;Json out={{"status","FAIL"},{"cases",Json::array()},{"C06_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  const auto prepare=[&](UWorld &w,Session &op){CooperativeTerrainInputSourceProbe::Configure(w);op.BeginCreate(w,"unused-worker-creator",false);op.InitGenerationGrid(w,true);op.AdvanceParallelGeneration(w,1);Wait(op);Require(op.ParallelGen->Completed.Size()==2,"two actual ready physical worker results");};
  {
    UWorld w(nullptr,nullptr);Session op;prepare(w,op);auto &m=w.BlockWorld.GetChunkManager();size_t witnesses=0,queries=0;bool okay=true;
    m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);});op.AdvanceParallelGeneration(w,1);m.SetBeforeChunkAllocationFn({});
    Require(witnesses==2&&queries==16&&okay&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete(),"owned cooperative context before both cold allocations,scope retired");op.Cancel();pass("W01",{{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"ordinary_query_allocations",0},{"scope_retired",true}});
  }
  Json invalid=Json::array();
  for(int mode=0;mode<4;++mode)
  {
    UWorld w(nullptr,nullptr),other(nullptr,nullptr);Session op,other_op;prepare(w,op);auto values=op.ParallelGen->Completed.DrainAll();const auto coord=values.front().coord;std::optional<glm::ivec3> outside;
    if(mode==0){UChunkBuffer copy=values.front().buffer;values.front().buffer=std::move(copy);}
    if(mode==1){const auto s=values.front().buffer.GetGenerationColumnWriteSource();outside=glm::ivec3((s.max_x+2)*CHUNK_SIZE,3,(s.max_z+2)*CHUNK_SIZE);values.front().buffer.SetBlock(*outside,8);}
    if(mode==2){prepare(other,other_op);auto foreign=other_op.ParallelGen->Completed.DrainAll();values.front().cooperativeSourceLease=foreign.front().cooperativeSourceLease;}
    if(mode==3)values.front().cooperativeSourceLease.reset();
    op.ParallelGen->Completed.PushRange(std::move(values));auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;size_t witnesses=0;
    m.SetBeforeChunkAllocationFn([&]{if(++witnesses==1){const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();}});op.AdvanceParallelGeneration(w,1);m.SetBeforeChunkAllocationFn({});
    Require(witnesses>=2&&unknown&&w.BlockWorld.GetBlock(coord*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"copy mutated foreign or missing lease retains actual data under unsupported install context");
    if(outside)Require(w.BlockWorld.GetBlock(*outside)==8,"out-of-domain actual modified data preserved");invalid.push_back({{"kind",mode},{"unsupported_before_creation",true},{"actual_data_retained",true}});op.Cancel();other_op.Cancel();
  }
  pass("W02",Json::array({invalid[0],invalid[1]}));pass("W03",Json::array({invalid[2],invalid[3]}));
  {
    UWorld w(nullptr,nullptr);Session op;prepare(w,op);auto values=op.ParallelGen->Completed.DrainAll();const auto coord=values.front().coord;w.Streaming->GetChunkGenTokens().Bump(coord);op.ParallelGen->Completed.PushRange(std::move(values));op.AdvanceParallelGeneration(w,1);
    Require(w.BlockWorld.GetBlock(coord*CHUNK_SIZE+glm::ivec3(0,3,0))==0&&w.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==1,"actual stale selected output creates no cold terrain");op.Cancel();
    UWorld cancelled(nullptr,nullptr);Session cancelled_op;prepare(cancelled,cancelled_op);const auto before=cancelled.BlockWorld.GetChunkManager().ReadTerrainCreationSource();cancelled_op.Cancel();Require(cancelled.BlockWorld.GetChunkManager().ReadTerrainCreationSource().Same(before)&&!cancelled.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"actual cancellation consumes no terrain install context");pass("W04",{{"actual_stale_output_not_installed",true},{"actual_cancel_creates_no_context",true}});
  }
  {
    UWorld w(nullptr,nullptr);Session op;prepare(w,op);glm::ivec3 coord;bool first=true;op.ParallelGen->Completed.InspectValues([&](const auto &r){if(first){coord=r.coord;first=false;}});auto escaped=op.ParallelGen->Completed.DrainAll();w.SetSpawnPoint({4000.f,3.f,-4000.f});op.InitGenerationGrid(w,true);Require(op.EnsureParallelGenerationInfrastructure(w),"actual same-world successor infrastructure");op.ParallelGen->Completed.PushRange(std::move(escaped));auto &m=w.BlockWorld.GetChunkManager();size_t queries=0,witnesses=0;bool okay=true;
    m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);});op.AdvanceParallelGeneration(w,1);m.SetBeforeChunkAllocationFn({});Require(okay&&witnesses==2&&queries==16&&w.BlockWorld.GetBlock(coord*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"original ready buffers stay bound across real same-world focus retarget");op.Cancel();pass("W05",{{"original_output_retained_after_retarget",true},{"passive_queries",queries}});
  }
  {
    UWorld w(nullptr,nullptr);Session op;prepare(w,op);auto &m=w.BlockWorld.GetChunkManager();bool known=false,refused=false;size_t queries=0;std::optional<observation::Scope> recovery;
    m.SetBeforeChunkAllocationFn([&]{known=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);recovery.emplace(0);throw std::bad_alloc{};});try{op.AdvanceParallelGeneration(w,1);}catch(const std::bad_alloc &){refused=true;}const auto requests=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
    Require(refused&&known&&requests==0&&op.ParallelGen->Completed.Size()==2&&op.WorkerSources->bank.Read().leased==2&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete(),"known cooperative refusal preserves J01 physical ownership and retires scope");op.AdvanceParallelGeneration(w,1);Require(m.GetResidentTerrainColumnCount()==2,"same actual retained worker outputs retry");op.Cancel();pass("W06",{{"known_before_refusal",known},{"ordinary_recovery_allocations",requests},{"same_outputs_retry",true},{"scope_retired",true}});
  }
  struct LegacyObserverLayout {std::weak_ptr<GenerationResultSourceOwner> owner;uint64_t serial{};uint8_t index{};bool unknown_sent{};std::shared_ptr<GenerationColumnSourceLease> lifetime;};
  const auto sizes=UAsyncChunkIO::ReadLoadDeliveryLayout();pass("W07",{{"observer_bytes",sizeof(GenerationColumnSourceObserver)},{"legacy_observer_layout_model_bytes",sizeof(LegacyObserverLayout)},{"buffer_storage_bytes",sizes[3]},{"lease_bytes",sizeof(GenerationColumnSourceLease)},{"input_source_bytes",sizeof(CooperativeTerrainInputSource)},{"worker_source_bytes",sizeof(CooperativeTerrainWorkerSource)},{"scope_value_bytes",sizeof(TerrainCreationProducerScope)},{"session_bytes",sizeof(Session)},{"base",ReadTerrainCreatorSourceLayout()}});
  out["status"]="PASS_COOPERATIVE_WORKER_CREATOR_CONTEXT_ONLY";return out;
}
}
