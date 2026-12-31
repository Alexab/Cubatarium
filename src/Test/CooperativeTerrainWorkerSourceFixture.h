#pragma once
#include "Test/CooperativeTerrainDirectSourceFixture.h"
#include "World/Core/CooperativeParallelGenState.h"
#include "Diagnostics/MemoryAccounting/AllocatorOwnerCensus.h"
#include "Diagnostics/MemoryAccounting/PopulationScratchBudget.h"
#include <condition_variable>
#include <cstdio>

namespace cutum
{
struct CooperativeTerrainWorkerSourceProbe
{
  using Json=nlohmann::json;using Session=UWorldCooperativeSession;
  static Json RunCreatorRecovery(const std::filesystem::path &report);
  static Json RunCreatorContexts(const std::filesystem::path &report);
  static Json RunQueuedPublication(const std::filesystem::path &report);
  inline static std::atomic<const char *> DiagnosticStage{"not started"};
  inline static std::atomic<const char *> DiagnosticWorker{"not started"};
  struct TerminalDiagnostic
  {
    std::terminate_handler previous{std::set_terminate([]{
      std::fprintf(stderr,"K04 terminate stage=%s worker=%s\n",DiagnosticStage.load(),DiagnosticWorker.load());
      try{if(const auto e=std::current_exception())std::rethrow_exception(e);}
      catch(const std::exception &e){std::fprintf(stderr,"K04 terminal exception=%s\n",e.what());}catch(...){std::fputs("K04 nonstandard terminal exception\n",stderr);}
      std::fflush(stderr);std::abort();})};
    ~TerminalDiagnostic(){std::set_terminate(previous);}
  };
  static void Require(bool okay,const char *why){if(!okay)throw std::runtime_error(why);}
  static Json ScratchCleanupRefusal(bool destructor)
  {
    TerminalDiagnostic diagnostic;DiagnosticStage=destructor?"deterministic actual scratch destructor refusal":"deterministic actual explicit metadata release refusal";
    UBlockWorld scratch,edited;edited.SetBlock({1,1,1},8);
    const auto baseline=scratch.GetChunkManager().GetMetadataAllocationSnapshot().live_bytes;
    std::optional<UPopulationScratchBudget> scope;scope.emplace(scratch.GetChunkManager(),BufferBudgetContext{});
    for(int i=0;i<64;++i)scratch.SetBlock({i*CHUNK_SIZE,-40,0},8);
    const auto full=scratch.GetChunkManager().GetMetadataAllocationSnapshot().live_bytes;bool refused=false;size_t attempts=SIZE_MAX;
    if(destructor)
    {
      {observation::Scope deny(0);scope.reset();attempts=observation::Snapshot().attempts;}
    }
    else
    {
      scratch.Clear();{observation::Scope deny(0);try{scratch.GetChunkManager().ReleaseEmptyMetadataStorage();}catch(const std::bad_alloc &){refused=true;}attempts=observation::Snapshot().attempts;}
      scope.reset();
    }
    const auto after=scratch.GetChunkManager().GetMetadataAllocationSnapshot().live_bytes;
    Require(full>baseline&&after==baseline&&edited.GetBlock({1,1,1})==8,"deterministic scratch cleanup preserves data and returns metadata to baseline");
    Require(destructor?!attempts:refused&&attempts,"actual destructor must allocate0;explicit fresh-container release control must actually refuse");
    return {{"schema","cooperative-scratch-cleanup-refusal.v1"},{"status",destructor?"PASS_ACTUAL_DESTRUCTOR_ALLOCATION_FREE":"EXPECTED_EXPLICIT_RELEASE_ALLOCATION_REFUSAL"},
      {"destructor",destructor},{"baseline_bytes",baseline},{"full_bytes",full},{"after_bytes",after},{"refused",refused},{"allocation_attempts",attempts},{"edited_block",8},{"K06_accepted",false}};
  }
  static Json ScratchCleanupRollback()
  {
    TerminalDiagnostic diagnostic;DiagnosticStage="scratch preparation rollback and denied cleanup";
    UBlockWorld scratch,edited;edited.SetBlock({1,1,1},8);auto &manager=scratch.GetChunkManager();
    const auto baseline=manager.GetMetadataAllocationSnapshot().live_bytes;const auto metadata=manager.GetMetadataAllocationResource();const auto refs=metadata.use_count();
    size_t requests=0,prepared=0;
    {observation::Scope measured;{
      UBlockWorld exemplar;auto &actual=exemplar.GetChunkManager();const auto initial=actual.GetMetadataAllocationSnapshot().live_bytes;
      const auto before=observation::Snapshot().attempts;std::optional<UPopulationScratchBudget> scope;scope.emplace(actual,BufferBudgetContext{});
      requests=observation::Snapshot().attempts-before;prepared=actual.GetMetadataAllocationSnapshot().live_bytes-initial;scope.reset();}}
    Require(requests&&prepared==baseline&&!observation::Snapshot().live&&!observation::Snapshot().blocks,"fixed prepared backing is visible in actual metadata resource and all temporary requests retire");
    for(size_t cutoff=0;cutoff<requests;++cutoff)
    {
      bool refused=false;{observation::Scope deny(cutoff);try{UPopulationScratchBudget scope(manager,{});}catch(const std::bad_alloc &){refused=true;}}
      Require(refused&&manager.GetMetadataAllocationSnapshot().live_bytes==baseline&&metadata.use_count()==refs&&!ActiveScopedSharedResource&&
        !observation::Snapshot().live&&!observation::Snapshot().blocks,"every actual preparation refusal rolls back backing,field resource and owners");
      {UPopulationScratchBudget retry(manager,{});scratch.SetBlock({0,0,0},8);}
      Require(manager.GetMetadataAllocationSnapshot().live_bytes==baseline,"the same scratch manager retries after every refused preparation prefix");
    }
    auto budget=std::make_shared<UBufferAllocationBudget>(256*1024);auto peer=std::make_shared<BufferBudgetJob>();budget->Reserve(*peer,64*1024);size_t cleanup_attempts=0;
    for(int i=0;i<8;++i)
    {
      auto job=std::make_shared<BufferBudgetJob>();std::optional<UPopulationScratchBudget> scope;scope.emplace(manager,BufferBudgetContext{budget,job});
      const std::weak_ptr<UConcurrentAllocationCountingResource> fields=scope->GetFieldAllocationResource();scratch.SetBlock({i*CHUNK_SIZE,-40,0},8);
      Require(budget->UsedBytes()>64*1024,"actual populated scratch owns quota before cleanup");
      {observation::Scope deny(0);scope.reset();cleanup_attempts+=observation::Snapshot().attempts;}
      Require(!cleanup_attempts&&manager.GetMetadataAllocationSnapshot().live_bytes==baseline&&metadata.use_count()==refs&&fields.expired()&&
        budget->UsedBytes()==64*1024&&!ActiveScopedSharedResource&&edited.GetBlock({1,1,1})==8,"denied cleanup frees actual backing and fields before returning quota while preserving unrelated data");
    }
    budget->Release(*peer,64*1024);Require(!budget->UsedBytes()&&budget->PeakBytes()<=256*1024,"unchanged scratch and peer quota limits");
    return {{"schema","cooperative-scratch-cleanup-rollback.v1"},{"status","PASS_PREPARATION_ROLLBACK_AND_ALLOCATION_FREE_CLEANUP"},
      {"preparation_requests",requests},{"refused_prefixes",requests},{"prepared_metadata_bytes",prepared},{"baseline_bytes",baseline},{"after_bytes",manager.GetMetadataAllocationSnapshot().live_bytes},
      {"cleanup_cycles",8},{"cleanup_allocation_attempts",cleanup_attempts},{"quota_final_bytes",0},{"quota_limit_bytes",256*1024},{"strong_owners_unchanged",true},{"edited_block",8},{"K06_accepted",false}};
  }
  static void Wait(Session &op){Require(op.ParallelGen&&op.ParallelGen->Pool.WaitIdleFor(std::chrono::seconds(15)),"actual cooperative workers finite idle");}
  static CooperativeTerrainWorkerSource View(Session &op,const UWorld &world,uint64_t upper)
  {const auto s=op.ReadTerrainWorkerSource(world);Require(s.OutputColumnsUpper()==upper&&op.IsTerrainWorkerSourceCurrent(world,s),"actual same-call cooperative worker source");return s;}
  struct Gate
  {
    std::mutex mutex;std::condition_variable cv;size_t entered{};bool released{},timeout{};
    void Pause(){std::unique_lock lock(mutex);if(released)return;++entered;cv.notify_all();if(!cv.wait_for(lock,std::chrono::seconds(15),[&]{return released;})){timeout=true;released=true;cv.notify_all();}}
    void WaitFor(size_t n){std::unique_lock lock(mutex);Require(cv.wait_for(lock,std::chrono::seconds(15),[&]{return entered>=n;}),"actual worker checkpoint entered");}
    void Release(){std::lock_guard lock(mutex);released=true;cv.notify_all();}
  };
  struct Resume {Gate &gate;Session *session{};~Resume(){gate.Release();if(session&&session->ParallelGen)(void)session->ParallelGen->Pool.WaitIdleFor(std::chrono::seconds(15));}};
  struct FeatureGate final:IObjectFeaturePlacementStrategy
  {
    Gate &gate;std::atomic<bool> wrong_seed{false};explicit FeatureGate(Gate &g):gate(g){}
    std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{};}
    bool Place(WorldGenContext &ctx,int,int,int,const ObjectFeatureRule &)const override
    {if(ctx.Settings.Seed!=41)const_cast<FeatureGate*>(this)->wrong_seed=true;gate.Pause();return false;}
  };
  static ProceduralSettings Rich(const ProceduralSettings &base)
  {
    auto s=base;s.Generator=ProceduralGenerator::Overworld;s.Seed=41;s.MinHeight=0;s.MaxHeight=64;s.SeaLevel=0;
    s.WorldGenProfileVersion=3;s.TerrainBackendMode=TerrainBackend::Heightmap;s.Ravines.enabled=false;s.FillWater=s.FillLava=s.FillFire=false;
    s.EnableTrees=s.EnableGroundCover=s.EnableStructures=s.EnableOres=s.EnableCaves=false;s.EnableDecoration=true;return s;
  }
  static void LoadGate(const std::filesystem::path &path,const char *name,ObjectFeatureRuleMode mode)
  {
    Json biomes=Json::array();for(int i=0;i<=static_cast<int>(BiomeId::DeepDark);++i)biomes.push_back(BiomeIdToString(static_cast<BiomeId>(i)));
    {std::ofstream out(path);out<<Json{{"decoration",Json::array({{{"mode",name},{"object","probe"},{"biomes",biomes},{"spacing",1},{"chance_per_column",1},{"weight",1}}})}};}
    Require(UObjectFeatureConfigStorage::LoadFromFile(path),"actual authored gate catalog loads");
    const auto source=UObjectFeatureConfigStorage::GetSnapshot();
    Require(source&&source->Decoration.size()==1&&source->Decoration.front().Mode==mode&&source->Decoration.front().BiomeKeys.size()==biomes.size(),"actual authored gate rule adopted before worker admission");
  }
  static Json Run(const std::filesystem::path &report)
  {
    TerminalDiagnostic diagnostic;DiagnosticStage="initial";
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"production worker fixture content");
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));Require(std::filesystem::create_directories(root),"fresh worker evidence folder");
    UObjectLibrary objects;UWorld world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(world);world.ObjectLibrary=&objects;
    const auto simple=world.GetProceduralSettings();const glm::ivec3 edit(-2000,15,2000);world.BlockWorld.SetBlock(edit,8);
    Session op;op.BeginLoad(world,"unused-worker-source");op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,4);Wait(op);
    UBlockWorld sample;op.ParallelGen->Completed.InspectValues([&](const auto &result){result.buffer.ApplyTo(sample);});
    const auto actual=op.WorkerSources->bank.Read();const auto first=op.ReadTerrainWorkerSource(world);
    Require(first.DeclaredOutputColumnsUpper()==8,"actual completed outputs have declared future footprints");
    const bool data=sample.HasAnyNonAir()&&world.BlockWorld.GetBlock(edit)==8;
    const std::array<bool,3> boundary{actual.leased==8&&actual.known==8&&op.ParallelGen->Completed.Size()==8&&op.Gen.GenChunkScheduleIndex==8,
      data,first.OutputColumnsUpper()==8&&op.IsTerrainWorkerSourceCurrent(world,first)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-worker-k04.v1"},{"status","FAIL"},{"boundary_checks",boundary},{"boundary_data_preserved",data},{"exception","actual cooperative retained output source boundary"},{"N12_complete",false}};
    Session inactive;View(inactive,world,0);

    auto returned=op.ParallelGen->Completed.DrainAll();View(op,world,8);const auto *old_root=op.WorkerSources.get();
    op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,1);
    Require(op.Gen.GenChunkScheduleIndex==0&&op.WorkerSources.get()==old_root&&View(op,world,8).outputs.leased==8,"eight escaped physical families defer ninth after actual new grid");
    returned.front().buffer.Clear();returned.front().cooperativeSourceLease.reset();View(op,world,7);op.AdvanceParallelGeneration(world,1);Wait(op);
    Require(op.Gen.GenChunkScheduleIndex==1&&View(op,world,8).outputs.leased==8&&!op.IsTerrainWorkerSourceCurrent(world,first),"one real retirement admits one successor without stale source reuse");

    const auto base_source=returned[1].buffer.GetGenerationColumnWriteSource();const glm::ivec3 outside((base_source.max_x+2)*CHUNK_SIZE,15,(base_source.max_z+2)*CHUNK_SIZE);
    auto budget=std::make_shared<UBufferAllocationBudget>(128*1024*1024,true);auto job=std::make_shared<BufferBudgetJob>();UChunkBuffer copied;
    {UBufferBudgetScope scope({budget,job});copied=returned[1].buffer;}
    const std::weak_ptr<GenerationColumnSourceLease> copied_loan=returned[1].cooperativeSourceLease;
    returned[1].buffer.Clear();returned[1].cooperativeSourceLease.reset();Require(!copied_loan.expired()&&op.WorkerSources->bank.Read().leased==8,"copy under another budget retains original cooperative physical credit");
    copied.SetBlock(outside,8);Require(!op.ReadTerrainWorkerSource(world).OutputColumnsUpper()&&!op.ReadTerrainWorkerSource(world).DeclaredOutputColumnsUpper()&&copied.GetBlock(outside)==8,"out-of-domain cooperative copy invalidates family without dropping data");
    copied.Clear();Require(copied_loan.expired()&&!budget->UsedBytes()&&!budget->LiveRequestedBytes()&&View(op,world,7).outputs.unknown==0,"last copied storage release retires family and budget");
    for(int kind=0;kind<6;++kind)
    {
      UChunkBuffer changed(returned[2].buffer);const auto source=changed.GetGenerationColumnWriteSource();const glm::ivec3 cell((source.max_x+2)*CHUNK_SIZE,15,(source.max_z+2)*CHUNK_SIZE),column=UChunkManager::WorldToChunk(cell);
      switch(kind){case 0:changed.SetBlock(cell,8);break;case 1:changed.SetFluidPacked(cell,1);break;case 2:changed.SetLightPacked(cell,1);break;
        case 3:changed.SetChunkLightData(column,{});break;case 4:changed.SetChunkWeatherState(column,0.5f,1.0);break;case 5:changed.SetWorldGenOwnerChunk(column,*world.BlockRegistry);break;}
      Require(!changed.GetGenerationColumnWriteSource().Supported()&&!op.ReadTerrainWorkerSource(world).OutputColumnsUpper(),"all six actual public writer paths veto cooperative family source");
      returned[2].cooperativeSourceLease->Publish(returned[2].buffer.GetGenerationColumnWriteSource(),true);
      Require(op.WorkerSources->bank.Read().unknown==1,"later inner declaration cannot clear copy invalidation");
    }
    returned.clear();auto successors=op.ParallelGen->Completed.DrainAll();successors.clear();Require(op.WorkerSources->bank.Read().leased==0&&View(op,world,0).outputs.unknown==0,"all escaped families retire after last value");

    // An actual rich output retains its birth extent after later library changes.
    CooperativeTerrainDirectSourceProbe::Prefab(objects,*world.BlockRegistry,root/"wide",true);auto rich=Rich(simple);rich.FillFire=true;rich.EnableDecoration=false;rich.Seed=12345;
    world.SetProceduralSettings(rich);op.InitGenerationGrid(world,false);op.AdvanceParallelGeneration(world,4);Wait(op);View(op,world,192);
    auto wide=op.ParallelGen->Completed.DrainAll();for(const auto &value:wide)Require(value.buffer.GetGenerationColumnWriteSource().columns_upper==24,"actual configured wide worker declaration");
    CooperativeTerrainDirectSourceProbe::Prefab(objects,*world.BlockRegistry,root/"narrow",false);world.SetProceduralSettings(simple);op.InitGenerationGrid(world,false);op.AdvanceParallelGeneration(world,1);
    Require(!op.Gen.GenChunkScheduleIndex&&View(op,world,192).outputs.leased==8,"current narrow extent cannot replace eight older wide output sources");
    wide.front().buffer.Clear();wide.front().cooperativeSourceLease.reset();op.AdvanceParallelGeneration(world,1);Wait(op);View(op,world,169);wide.clear();op.ParallelGen->Completed.DrainAll().clear();View(op,world,0);

    struct Empty final:IUChunkPopulator{ChunkPopulateResult Populate(const ChunkPopulateRequest &r)override{ChunkPopulateResult result;result.coord=r.chunkCoord;result.token=r.token;return result;}} empty;
    op.InitGenerationGrid(world,false);Require(op.EnsureParallelGenerationInfrastructure(world),"actual empty-output dispatch infrastructure");
    {ChunkPopulateRequest request;request.chunkCoord={0,0,0};request.outputSource=GenerationColumnSourceObserver(GenerationColumnSourceLease::TryCreate(op.WorkerSources,false));
      EnqueueCooperativePopulate(op.ParallelGen->Pool,&empty,request,&op.ParallelGen->Completed);}
    Wait(op);auto empty_results=op.ParallelGen->Completed.DrainAll();Require(empty_results.size()==1&&View(op,world,0).outputs.empty==1,"actual explicit empty result is known0 while physically owned");
    Require(op.ReadTerrainWorkerSource(world).DeclaredOutputColumnsUpper()==0,"actual explicit empty admission has a known zero footprint");
    const std::weak_ptr<GenerationColumnSourceLease> empty_loan=empty_results.front().cooperativeSourceLease;UChunkBuffer moved_empty(std::move(empty_results.front().buffer)),copied_empty(moved_empty);empty_results.clear();
    Require(!empty_loan.expired()&&View(op,world,0).outputs.leased==1,"moved and copied empty buffers retain physical loan after result retires");
    Require(op.ReadTerrainWorkerSource(world).DeclaredOutputColumnsUpper()==0,"moved and copied empty owners keep declared zero");
    copied_empty.SetBlock({40000,15,40000},8);Require(!op.ReadTerrainWorkerSource(world).OutputColumnsUpper()&&copied_empty.GetBlock({40000,15,40000})==8,"first later empty-buffer writer binds and invalidates source before use");
    Require(!op.ReadTerrainWorkerSource(world).DeclaredOutputColumnsUpper(),"late empty payload write cannot reuse known zero");
    copied_empty.Clear();moved_empty.Clear();Require(empty_loan.expired()&&View(op,world,0).outputs.leased==0,"last empty buffer owner retires source family");

    // Real producer checkpoint: known active declarations plus queued no-output inputs.
    Gate gate;Resume resume{gate,&op};const auto mode=static_cast<ObjectFeatureRuleMode>(196);auto strategy=std::make_shared<FeatureGate>(gate);
    Require(UObjectFeatureTypeRegistry::Register("cooperative_source_gate",mode)&&UObjectFeaturePlacementStrategyRegistry::Register(mode,strategy),"register actual declared fixture feature");
    LoadGate(root/"gate-features.json","cooperative_source_gate",mode);auto captured=UObjectFeatureConfigStorage::GetSnapshot();std::weak_ptr<const ObjectFeatureConfig> weak_features=captured;
    using Storage=CooperativeSettingsStorage;
    const auto idle=Storage::Read();
    Require(idle.Fits(0)&&!idle.bytes&&!idle.Fits(SIZE_MAX),"idle and overflow limits");
    { Storage::Scheduling scheduling;Require(!Storage::Read().Stable(),"reject scheduling locals"); }
    Require(!idle.Current(),"reject earlier interval");
    auto gated=Rich(simple);gated.SeedText.assign(4096,'g');world.SetProceduralSettings(gated);op.InitGenerationGrid(world,false);op.AdvanceParallelGeneration(world,4);gate.WaitFor(op.ParallelGen->Pool.GetWorkerCount());
    const auto heldText=Storage::Read();
    const auto perRequest=ReadRuntimeTextInputSource(ProceduralSettings(gated)).payload.requested;
    const auto active=op.ReadTerrainWorkerSource(world);
    if(!(heldText.Fits(active.workers)&&active.active+active.pending+active.ready==8&&
        heldText.holders==active.active+active.pending&&perRequest>=4096&&heldText.bytes==heldText.holders*perRequest))
      return {{"status","FAIL"},{"exception","live settings mismatch"},{"holders",heldText.holders},
          {"bytes",heldText.bytes},{"per_request",perRequest},{"active",active.active},{"pending",active.pending},
          {"ready",active.ready},{"scheduling",heldText.scheduling},{"revision",heldText.revision}};
    if(!(active.Complete()&&active.active==active.workers&&active.pending>0&&active.outputs.leased==8&&
      active.outputs.known==active.active+active.ready&&active.outputs.preparing==active.pending&&active.outputs.known+active.outputs.preparing==8&&
      active.outputs.columns_max==1&&active.OutputColumnsUpper()==active.outputs.known))
      return {{"schema","cooperative-terrain-worker-k04.v1"},{"status","FAIL"},{"N12_complete",false},{"exception","actual active prewrite-known and queued preparing0 source"},
        {"active_checkpoint",{{"complete",active.Complete()},{"upper_supported",bool(active.OutputColumnsUpper())},{"upper",active.OutputColumnsUpper().value_or(UINT64_MAX)},
          {"leased",active.outputs.leased},{"known",active.outputs.known},{"preparing",active.outputs.preparing},{"unknown",active.outputs.unknown},{"empty",active.outputs.empty},
          {"sum",active.outputs.columns_sum},{"max",active.outputs.columns_max},{"overflow",active.outputs.overflow},{"revision",active.outputs.revision},
          {"workers",active.workers},{"pending",active.pending},{"active",active.active},{"ready",active.ready},{"inflight",active.inflight},
          {"queue_rows",active.queue_rows},{"queue_index",active.queue_index},{"covered",active.covered},{"installed_known",active.installed_known},{"installed_count",active.installed.CheckedCount().value_or(UINT64_MAX)}}}};
    const uint64_t active_upper=*active.OutputColumnsUpper();
    Require(active.outputs.preparing>0&&!active.DeclaredOutputColumnsUpper(),"actual queued Preparing payloads cannot qualify a future footprint as zero");
    size_t active_queries=SIZE_MAX;bool active_queries_okay=true;const auto active_root_owners=op.WorkerSources.use_count();const auto active_input_owners=captured.use_count();
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainWorkerSource(world);active_queries_okay&=s.OutputColumnsUpper()==active_upper&&!s.DeclaredOutputColumnsUpper()&&op.IsTerrainWorkerSourceCurrent(world,s);}active_queries=observation::Snapshot().attempts;}
    Require(active_queries_okay&&!active_queries&&op.WorkerSources.use_count()==active_root_owners&&captured.use_count()==active_input_owners,"eight active and queued source queries allocate0 and preserve physical/input owners");
    auto newer=simple;newer.Seed=999;world.SetProceduralSettings(newer);Require(UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json"),"publish later catalog while actual jobs retain captured input");
    Require(heldText.Current(),"replacing world settings preserves queued strings");
    gate.Release();Wait(op);Require(!gate.timeout&&!strategy->wrong_seed&&View(op,world,8).outputs.known==8&&!weak_features.expired(),"actual queued jobs preserve old settings and captured content");
    Require(!heldText.Current()&&Storage::Read().Fits(0)&&!Storage::Read().bytes,"results release settings");
    Require(op.ReadTerrainWorkerSource(world).DeclaredOutputColumnsUpper()==8,"same captured queued requests now publish all admitted footprints");
    captured.reset();ReleaseCallingThreadCatalogReads();Require(weak_features.expired(),"actual completed outputs retain no captured content payload");
    op.ParallelGen->Completed.DrainAll().clear();View(op,world,0);

    // Production dispatch retries an actual ordinary-new refusal with the same captured input.
    DiagnosticStage="retry infrastructure";
    struct RefuseOnce final:UPipelineChunkPopulator
    {Gate &gate;std::atomic<int> calls{0};std::atomic<bool> wrong{false};RefuseOnce(UBlockRegistry &r,UObjectLibrary *o,Gate &g):UPipelineChunkPopulator(r,o,{}),gate(g){}
      ChunkPopulateResult Populate(const ChunkPopulateRequest &r)override{const int n=++calls;if(r.settings.Seed!=41)wrong=true;if(n==1){gate.Pause();DiagnosticWorker="inside ordinary-new refusal";observation::Scope deny(0);return UPipelineChunkPopulator::Populate(r);}DiagnosticWorker="normal retry or second request";return UPipelineChunkPopulator::Populate(r);}};
    Gate retry_gate;Resume retry_resume{retry_gate,&op};auto retry_settings=simple;retry_settings.Seed=41;retry_settings.SeedText=std::string(4096,'r');world.SetProceduralSettings(retry_settings);op.InitGenerationGrid(world,false);Require(op.EnsureParallelGenerationInfrastructure(world),"actual retry infrastructure");
    auto retry=std::make_unique<RefuseOnce>(*world.BlockRegistry,&objects,retry_gate);auto *retry_ptr=retry.get();op.ParallelGen->Populator=std::move(retry);op.AdvanceParallelGeneration(world,1);retry_gate.WaitFor(1);
    const auto retryText=Storage::Read();
    Require(retryText.Stable()&&retryText.holders>=1&&retryText.holders<=2&&retryText.bytes==retryText.holders*
        ReadRuntimeTextInputSource(ProceduralSettings(retry_settings)).payload.requested,"retry owns original text");
    DiagnosticStage="retry concurrent setting change";world.SetProceduralSettings(newer);DiagnosticStage="retry worker completion";retry_gate.Release();Wait(op);Require(retry_ptr->calls>=3&&!retry_ptr->wrong&&!retry_gate.timeout,"same immutable captured request retries real ordinary allocation refusal");
    auto retried=op.ParallelGen->Completed.DrainAll();Require(retried.size()==2&&op.WorkerSources->bank.Read().known==2,"actual returned retry outputs publish final source");retried.clear();
    Require(!retryText.Current()&&Storage::Read().Fits(0),"retry releases text");
    DiagnosticStage="submission refusal preparation";op.InitGenerationGrid(world,false);Require(op.EnsureParallelGenerationInfrastructure(world),"fresh default producer after retry");const auto before_index=op.Gen.GenChunkScheduleIndex;bool refused=false;
    {observation::Scope deny(0);try{op.AdvanceParallelGeneration(world,1);}catch(const std::bad_alloc &){refused=true;}}
    Require(refused&&op.Gen.GenChunkScheduleIndex==before_index&&!op.WorkerSources->bank.Read().leased,"submission refusal releases ticket and preserves actual grid demand");
    {auto loan=GenerationColumnSourceLease::TryCreate(op.WorkerSources,true);ChunkPopulateRequest invalid;invalid.chunkCoord={INT_MAX,0,0};invalid.outputSource=GenerationColumnSourceObserver(loan);bool rejected=false;
      try{EnqueueCooperativePopulate(op.ParallelGen->Pool,op.ParallelGen->Populator.get(),invalid,&op.ParallelGen->Completed);}catch(const std::length_error &){rejected=true;}
      Require(rejected&&!op.ParallelGen->Completed.Size()&&!op.ParallelGen->Pool.GetPendingJobCount(),"actual invalid worker coordinate rejected before submission");}
    Require(!op.WorkerSources->bank.Read().leased,"unsubmitted invalid input retires all caller credits");
    {auto exhausted=std::make_shared<GenerationResultSourceOwner>();exhausted->bank.Slots[0].serial=UINT64_MAX;
      Require(!GenerationColumnSourceLease::TryCreate(exhausted,true)&&exhausted->bank.Read().overflow&&!exhausted->bank.Read().leased,"actual exhausted slot serial refuses without wrapping");
      auto revision=std::make_shared<GenerationResultSourceOwner>();revision->bank.Revision=UINT64_MAX;
      Require(!GenerationColumnSourceLease::TryCreate(revision,true)&&revision->bank.Read().overflow&&!revision->bank.Read().leased,"actual exhausted bank revision refuses without wrapping");}

    DiagnosticStage="post-refusal install and retirement";
    // Successful actual consumer records the declaration before installation.
    op.AdvanceParallelGeneration(world,1);Wait(op);op.Gen.GenChunkScheduleIndex=op.Gen.GenChunkQueue.size();op.AdvanceParallelGeneration(world,1);Wait(op);
    const auto installed=op.ReadTerrainWorkerSource(world);Require(installed.Complete()&&installed.outputs.leased==0&&*installed.installed.CheckedCount()>0&&installed.OutputColumnsUpper()==installed.installed.CheckedCount(),"actual applied worker domain remains after last result release");
    Require(installed.DeclaredOutputColumnsUpper()==installed.installed.CheckedCount(),"installed predecessor survives physical output retirement");
    const auto old_installed=*installed.OutputColumnsUpper();op.Cancel();View(op,world,old_installed);Require(!op.IsTerrainWorkerSourceCurrent(world,installed),"cancel preserves installed domain and invalidates old active packet");
    op.BeginSave(world,"unused-worker-source");View(op,world,0);Require(!op.IsTerrainWorkerSourceCurrent(world,installed),"new operation epoch cannot reuse prior output source");

    // Actual queue/state destruction while a physical worker remains active.
    Gate cancel_gate;Resume cancel_resume{cancel_gate};const auto cancel_mode=static_cast<ObjectFeatureRuleMode>(197);auto cancel_strategy=std::make_shared<FeatureGate>(cancel_gate);
    Require(UObjectFeatureTypeRegistry::Register("cooperative_cancel_gate",cancel_mode)&&UObjectFeaturePlacementStrategyRegistry::Register(cancel_mode,cancel_strategy),"register actual cancel feature");
    LoadGate(root/"cancel-features.json","cooperative_cancel_gate",cancel_mode);world.SetProceduralSettings(gated);auto retiring=std::make_unique<Session>();retiring->BeginLoad(world,"unused-worker-source");retiring->InitGenerationGrid(world,false);retiring->AdvanceParallelGeneration(world,4);cancel_gate.WaitFor(retiring->ParallelGen->Pool.GetWorkerCount());
    const auto pending=retiring->ReadTerrainWorkerSource(world);retiring->Cancel();const auto cancelled=retiring->ReadTerrainWorkerSource(world);Require(cancelled.outputs.leased==cancelled.workers&&cancelled.pending==0&&!retiring->IsTerrainWorkerSourceCurrent(world,pending),"actual queued cancellation retires only queued credits");
    const auto cancelText=Storage::Read();
    Require(cancelText.Stable()&&cancelText.holders==cancelled.workers&&cancelText.bytes==cancelled.workers*perRequest,"active text survives pending cancellation");
    std::weak_ptr<GenerationResultSourceOwner> retired_root=retiring->WorkerSources;std::thread retire([owner=std::move(retiring)]()mutable{owner.reset();});cancel_gate.Release();retire.join();Require(!cancel_gate.timeout&&retired_root.expired(),"real pool joins before completion/populator destruction and all credits retire");
    Require(!cancelText.Current()&&Storage::Read().Fits(0)&&!Storage::Read().bytes,"last active copy retired");
    Require(UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json"),"restore current fixture content after captured jobs finish");world.SetProceduralSettings(simple);

    size_t factory=0,model=0;AllocatorOwnerCensus::Snapshot census;std::weak_ptr<GenerationColumnSourceLease> weak_loan;std::weak_ptr<GenerationResultSourceOwner> weak_root;
    {observation::Scope measured;AllocatorOwnerCensus observed(16);const auto baseline=observation::Snapshot().live;
      auto source=std::make_shared<GenerationResultSourceOwner>();auto loan=GenerationColumnSourceLease::TryCreate(source,true);weak_root=source;weak_loan=loan;
      factory=observation::Snapshot().live-baseline;observed.CooperativeRoot(source);observed.CooperativeLease(loan);census=observed.Result(true);model=census.additional_requests;
      Require(census.supported&&factory==model&&census.blocks[8]==1&&census.blocks[11]==1,"actual new source-loan factory requests exactly covered once by protocol12");
      observed.Clear();loan.reset();source.reset();observed.WeakCooperativeRoot(weak_root);observed.WeakCooperativeLease(weak_loan);const auto expired=observed.Result(true);
      Require(expired.supported&&expired.additional_requests==factory&&expired.weak_only[8]==1&&expired.weak_only[11]==1,"weak observers retain only exact coallocations after last payload");weak_root.reset();weak_loan.reset();}
    Require(!observation::Snapshot().live&&!observation::Snapshot().blocks,"new controls and diagnostic storage retire0");
    op.BeginSave(world,"unused-worker-source");const auto good=View(op,world,0);auto missing=good;missing.covered&=~4u;auto zero=good;zero.epoch=0;auto overflow=good;overflow.outputs.overflow=true;auto forged=good;forged.physical_limit=9;
    Require(!missing.Complete()&&!missing.DeclaredOutputColumnsUpper()&&!zero.Complete()&&!overflow.OutputColumnsUpper()&&!overflow.DeclaredOutputColumnsUpper()&&!op.IsTerrainWorkerSourceCurrent(world,forged),"missing zero overflow and forged worker source reject");
    UWorld other(nullptr,nullptr);Require(!op.IsTerrainWorkerSourceCurrent(other,good),"foreign world worker source rejects");
    CooperativeTerrainWorkerSource expired;Session detached;{UWorld ephemeral(nullptr,nullptr);detached.BeginSave(ephemeral,"unused-worker-source");expired=View(detached,ephemeral,0);}Require(!expired.Complete()&&!expired.DeclaredOutputColumnsUpper()&&expired.clock.expired(),"expired manager cannot qualify old worker source");detached.Cancel();
    const auto identity=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto strong=identity.use_count();size_t attempts=SIZE_MAX;bool okay=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainWorkerSource(world);okay&=s.OutputColumnsUpper()==0&&s.DeclaredOutputColumnsUpper()==0&&op.IsTerrainWorkerSourceCurrent(world,s);}attempts=observation::Snapshot().attempts;}
    Require(okay&&!attempts&&identity.use_count()==strong&&world.BlockWorld.GetBlock(edit)==8,"eight passive worker source queries allocate0 and preserve owners/data");
    op.Cancel();
    return {{"schema","cooperative-terrain-worker-k04.v1"},{"status","PASS_SCOPED_N12_II_K04_WORKER_OUTPUT_SOURCE"},{"boundary_checks",boundary},{"boundary_data_preserved",data},
      {"cases",{{"P1",true},{"P2",true},{"P3",true},{"P4",true},{"P5",true},{"P6",true},{"P7",true},{"P8_original_consumers_pending",true}}},
      {"physical_limit",8},{"flat_ready_columns",8},{"old_wide_sum",192},{"old_new_sum",169},{"all_six_copy_writers",true},{"actual_retry_captured_seed",41},
      {"factory_bytes",factory},{"factory_model",model},{"allocator_protocol_kinds",AllocatorSourceKinds},{"source_query_count",8},{"source_query_requests",attempts},
      {"active_source_query_count",8},{"active_source_query_requests",active_queries},
      {"active_workers",active.workers},{"active_jobs",active.active},{"active_ready",active.ready},{"active_pending",active.pending},
      {"settings",{{"per_request",perRequest},{"held",heldText.bytes},{"retry",retryText.bytes},
          {"cancelled",cancelText.bytes},{"end",Storage::Read().bytes},{"stale_rejected",true}}},
      {"active_known",active.outputs.known},{"active_preparing",active.outputs.preparing},{"active_upper",active_upper},
      {"declared_future_output_checks",{{"completed_eight",true},{"actual_preparing_rejected",true},{"same_captured_completion",true},{"unknown_copy_rejected_data_retained",true},{"explicit_empty_move_copy_zero",true},{"late_empty_write_rejected",true},{"installed_predecessor_retained",true},{"missing_overflow_expired_rejected",true},{"passive_query_allocations",active_queries},{"whole_terrain_bound_qualified",false}}},
      {"empty_buffer_move_copy_late_write_last_owner",true},{"buffer_inline_bytes",sizeof(UChunkBuffer)},{"result_inline_bytes",sizeof(ChunkPopulateResult)},
      {"new_per_column_fields",0},{"entry_handoff_source_qualified",false},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
